/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * インライン段階: インライン対象の内容を解析して対象のノードの子にする（9.1〜9.6、4.4）。
 *
 * 内容を先頭から読み、方言の凍結時に作ったトリガー表（バイト値ごとのインライン構文の一覧）に一覧がない
 * バイトの連続は、まとめて 1 回で保留テキストに加える。一覧があるバイトでは、一覧の順（優先順位の順）に
 * 構文の parse を呼び、handled が真で位置が進んだ最初の構文を採用する。採用されなかった呼び出しは、
 * その間に追加したノードとテキストを取り消して位置を戻す。どの構文も採用されなければ、そのバイトは
 * 次のテキストの連続の先頭になる。保留テキストはノードの追加の直前と内容の終わりにだけ 1 つの text
 * ノードとして確定する。
 *
 * 取り消しの手間は、取り消される呼び出しが追加した量に比例させる（15.1）: 末尾のスペースの数を
 * 保持して除去を定数時間にし、取り消しでは書き換わった範囲だけを戻す。呼び出しの中の最初の確定では、
 * 呼び出し前の保留テキストのうち最後のスペースでない文字までを別の text ノードにし、取り消しでも
 * そのノードを残す（その部分は呼び出しの間に変わらず、末尾のスペースの除去も届かないので、
 * 後でまとめられる木は変わらない）。これにより、取り消される呼び出しのたびに呼び出し前の保留テキストを
 * 複製し直さない。
 *
 * インライン文脈の公開関数もここに置く。文脈はインライン構文のコールバックの中だけで有効で、それ以外の
 * 時点の呼び出しと NULL の文脈は構文の契約違反であり、問い合わせは無い値（空のスライス、0、NULL）を返し、
 * 操作は何もしない。エラーを返す関数の契約違反と確保の失敗は、コールバックの中ならインライン段階に
 * 記録して解析を失敗させる。
 *
 * インライン対象を文書順に見つけて 1 つずつここへ渡すのはパーサ（parser.c）で、隣接するテキストの
 * まとめも全対象の解析の後にパーサが行う。各バイトはトリガーでなければ 1 回だけ走査され、トリガーなら
 * そのトリガーを持つ構文の数の定数倍の手間で済む（15.1）。再帰を使わない（15.4）。
 */
#include "parser/parser_internal.h"

#include <amark/memory.h>
#include <amark/node.h>
#include <amark/utf8.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* 保留テキストの領域の最初の容量 */
#define AMARK_INLINE_PENDING_INITIAL_CAPACITY 64u

/* ---- 保留テキスト ---- */

/* 保留テキストを確定済みの分ごと空にする（領域は保つ） */
static void amark_inline_engine_clear_pending(amark_inline_engine_t *engine)
{
    engine->pending_len = 0;
    engine->pending_start = 0;
    engine->pending_spaces = 0;
}

/* 保留テキストの領域を、さらに additional バイト追記できる大きさにする */
static amark_error_t amark_inline_engine_reserve(amark_inline_engine_t *engine, size_t additional)
{
    size_t cap = engine->pending_cap;
    char *grown;

    if (additional <= (cap - engine->pending_len))
    {
        return AMARK_OK;
    }

    if (additional > (SIZE_MAX - engine->pending_len))
    {
        return AMARK_ERROR_OVERFLOW;
    }

    if (cap == 0)
    {
        cap = AMARK_INLINE_PENDING_INITIAL_CAPACITY;
    }

    while (cap < (engine->pending_len + additional))
    {
        cap = (cap > (SIZE_MAX / 2)) ? (engine->pending_len + additional) : (cap * 2);
    }

    grown = (char *)amark_realloc(engine->pending, cap);
    if (grown == NULL)
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    engine->pending = grown;
    engine->pending_cap = cap;

    return AMARK_OK;
}

/*
 * 保留テキストに text[0, len) を追記し、末尾のスペースの数を更新する（追記した分だけを見る）。
 * len が 0 なら何もしない
 */
static amark_error_t amark_inline_engine_append_pending(amark_inline_engine_t *engine, const char *text, size_t len)
{
    size_t spaces = 0;
    amark_error_t err;

    if (len == 0)
    {
        return AMARK_OK;
    }

    err = amark_inline_engine_reserve(engine, len);
    if (err != AMARK_OK)
    {
        return err;
    }

    memcpy(engine->pending + engine->pending_len, text, len);
    engine->pending_len += len;
    if (engine->pending_len > engine->call_dirty_end)
    {
        engine->call_dirty_end = engine->pending_len;
    }

    while ((spaces < len) && (text[len - 1 - spaces] == ' '))
    {
        spaces++;
    }

    engine->pending_spaces = (spaces == len) ? (engine->pending_spaces + len) : spaces;

    return AMARK_OK;
}

/* 保留テキストの [start, end) を text ノードにして追加先の末尾に追加する */
static amark_error_t amark_inline_engine_add_text(amark_inline_engine_t *engine, size_t start, size_t end,
                                                  amark_node_t **added)
{
    amark_node_t *text = NULL;
    amark_error_t err;

    err = amark_node_create(AMARK_NODE_TEXT, &text);
    if (err != AMARK_OK)
    {
        return err;
    }

    err = amark_node_set_literal(text, amark_slice_make(engine->pending + start, end - start));
    if (err == AMARK_OK)
    {
        err = amark_node_append_child(engine->target, text);
    }

    if (err != AMARK_OK)
    {
        amark_node_destroy(text);
        return err;
    }

    if (added != NULL)
    {
        *added = text;
    }

    return AMARK_OK;
}

/*
 * 保留テキストが空でなければ、1 つの text ノードとして追加先の末尾に追加する。コールバックの外では
 * 領域を空にする。コールバックの中では確定した分を pending_start で飛ばすだけにし（取り消しのため）、
 * その呼び出しの最初の確定なら、呼び出し前の保留テキストの最後のスペースでない文字までを先に別の
 * text ノード call_base にする（取り消しでも残す）
 */
amark_error_t amark_inline_engine_flush(amark_inline_engine_t *engine)
{
    amark_error_t err;

    if (engine->pending_start == engine->pending_len)
    {
        return AMARK_OK;
    }

    if (engine->ctx.phase == AMARK_INLINE_CONTEXT_PHASE_NONE)
    {
        err = amark_inline_engine_add_text(engine, engine->pending_start, engine->pending_len, NULL);
        if (err == AMARK_OK)
        {
            amark_inline_engine_clear_pending(engine);
        }

        return err;
    }

    if (!engine->call_flushed)
    {
        size_t base_end = engine->call_len - engine->call_spaces;

        engine->call_flushed = true;
        if (base_end > engine->call_start)
        {
            err = amark_inline_engine_add_text(engine, engine->call_start, base_end, &engine->call_base);
            if (err != AMARK_OK)
            {
                return err;
            }

            engine->pending_start = base_end;
        }
    }

    if (engine->pending_start < engine->pending_len)
    {
        err = amark_inline_engine_add_text(engine, engine->pending_start, engine->pending_len, NULL);
        if (err != AMARK_OK)
        {
            return err;
        }
    }

    engine->pending_start = engine->pending_len;
    engine->pending_spaces = 0;

    return AMARK_OK;
}

/* ---- 構文の呼び出し ---- */

/* 文脈関数の失敗 err を記録する（最初の 1 つだけを保つ）。コールバックの外なら記録しない */
void amark_inline_engine_record_error(amark_inline_engine_t *engine, amark_error_t err)
{
    if ((engine->ctx.phase != AMARK_INLINE_CONTEXT_PHASE_NONE) && (engine->context_error == AMARK_OK))
    {
        engine->context_error = err;
    }
}

/* 構文を呼ぶ前に、取り消しのための保留テキストの状態を記録する */
static void amark_inline_engine_begin_call(amark_inline_engine_t *engine)
{
    if (engine->pending_start == engine->pending_len)
    {
        amark_inline_engine_clear_pending(engine);
    }

    engine->call_start = engine->pending_start;
    engine->call_len = engine->pending_len;
    engine->call_spaces = engine->pending_spaces;
    engine->call_low = engine->pending_len;
    engine->call_dirty_end = 0;
    engine->call_base = NULL;
    engine->call_flushed = false;
    engine->call_delimiter_count = engine->delimiter_count;
    engine->call_bracket_low = engine->bracket_count;
    engine->call_closed_bracket = false;
}

/*
 * 採用されなかった呼び出しの取り消し: 呼び出しが追加した子（call_base があればその後ろ、なければ
 * 呼び出し前の最後の子 saved_last の後ろ）を破棄し、呼び出しが積んだデリミタとブラケット（その text ノードは
 * 破棄した子に含まれる）をスタックから除き、保留テキストを呼び出し前に戻す。ブラケットの取り除きと無効化は
 * 戻さない（スタックは呼び出しの間の最小の高さまで下げるだけで、その下の要素は呼び出しの間に変わらない）。
 * ブラケットの閉じは木を組み替えるので戻せず、閉じた呼び出しは取り消しの前に契約違反とする。呼び出し前の
 * 保留テキストのうち書き換わりうるのは、末尾のスペースの除去で短くなった後に追記で上書きされた
 * [call_low, min(call_len, call_dirty_end)) だけで、そこは元はスペースだったのでスペースで戻す
 * （手間は呼び出しが追記した量に比例する）
 */
static void amark_inline_engine_undo(amark_inline_engine_t *engine, amark_node_t *saved_last)
{
    amark_node_t *node;
    size_t end = (engine->call_dirty_end < engine->call_len) ? engine->call_dirty_end : engine->call_len;
    size_t i;

    if (engine->call_base != NULL)
    {
        node = amark_node_get_next(engine->call_base);
    }
    else
    {
        node = (saved_last != NULL) ? amark_node_get_next(saved_last) : amark_node_get_first_child(engine->target);
    }

    while (node != NULL)
    {
        amark_node_t *next = amark_node_get_next(node);

        amark_node_destroy(node);
        node = next;
    }

    /* デリミタは積むときに末尾へ加わるだけで、parse の中では処理されないので、高さを戻せばよい */
    engine->delimiter_count = engine->call_delimiter_count;
    amark_inline_brackets_pop(engine, engine->call_bracket_low);

    for (i = engine->call_low; i < end; i++)
    {
        engine->pending[i] = ' ';
    }

    engine->pending_len = engine->call_len;
    engine->pending_spaces = engine->call_spaces;
    engine->pending_start = (engine->call_base != NULL) ? (engine->call_len - engine->call_spaces) : engine->call_start;
}

/*
 * 現在の位置のトリガー文字で、試行順の構文 entries[first, last) を順に呼ぶ。最初に採用された構文で
 * 止めて *adopted を true にし、どれも採用されなければ位置を戻したまま *adopted を false にする。
 * 構文のエラーと文脈関数の失敗を返す
 */
static amark_error_t amark_inline_engine_try_syntaxes(amark_inline_engine_t *engine, size_t first, size_t last,
                                                      bool *adopted)
{
    size_t i;
    amark_error_t err;

    *adopted = false;

    for (i = first; i < last; i++)
    {
        const amark_inline_syntax_t *syntax = engine->dialect->inline_entries[i].part.inline_syntax;
        amark_node_t *saved_last = amark_node_get_last_child(engine->target);
        size_t saved_offset = engine->offset;
        bool handled = false;

        amark_inline_engine_begin_call(engine);

        engine->ctx.phase = AMARK_INLINE_CONTEXT_PHASE_PARSE;
        engine->current_extension = engine->dialect->inline_entries[i].extension_index;
        err = syntax->parse(&engine->ctx, syntax->user_data, &handled);
        engine->current_extension = AMARK_EXTENSION_INDEX_NONE;
        engine->ctx.phase = AMARK_INLINE_CONTEXT_PHASE_NONE;

        if (err == AMARK_OK)
        {
            err = engine->context_error;
        }

        if (err != AMARK_OK)
        {
            return err;
        }

        if (handled && (engine->offset > saved_offset))
        {
            if (engine->pending_start == engine->pending_len)
            {
                amark_inline_engine_clear_pending(engine);
            }

            *adopted = true;
            return AMARK_OK;
        }

        /* ブラケットを閉じた呼び出しは取り消せないので、採用されなければ契約違反として解析を失敗させる */
        if (engine->call_closed_bracket)
        {
            return AMARK_ERROR_INVALID_ARGUMENT;
        }

        amark_inline_engine_undo(engine, saved_last);
        engine->offset = saved_offset;
    }

    return AMARK_OK;
}

/*
 * 内容を先頭から終わりまで読む。トリガーでないバイトと、どの構文も採用しなかったトリガー文字は、
 * テキストの連続 [text_start, offset) として、構文を呼ぶ直前と終わりにまとめて保留テキストへ加える
 */
static amark_error_t amark_inline_engine_scan(amark_inline_engine_t *engine)
{
    const amark_dialect_t *dialect = engine->dialect;
    const char *data = engine->content.data;
    size_t len = engine->content.len;
    size_t text_start = 0;
    amark_error_t err;

    while (engine->offset < len)
    {
        unsigned char c = (unsigned char)data[engine->offset];
        size_t first = dialect->inline_offsets[c];
        size_t last = dialect->inline_offsets[c + 1];
        bool adopted = false;

        if (first == last)
        {
            engine->offset++;
            continue;
        }

        err = amark_inline_engine_append_pending(engine, data + text_start, engine->offset - text_start);
        if (err != AMARK_OK)
        {
            return err;
        }

        err = amark_inline_engine_try_syntaxes(engine, first, last, &adopted);
        if (err != AMARK_OK)
        {
            return err;
        }

        text_start = engine->offset;
        if (!adopted)
        {
            engine->offset++;
        }
    }

    return amark_inline_engine_append_pending(engine, data + text_start, len - text_start);
}

/*
 * 内容の終わりの処理: 保留テキストを確定し、残ったブラケットの開きをテキストのまま除き（11.6）、スタックの
 * すべてのデリミタを処理する（10.2〜10.5）。内容の終わりに行う処理はすべてここに置き、同じ対象の解析の
 * 一部として、次の対象へ進む前に完了させる（9.1）
 */
static amark_error_t amark_inline_engine_finish_target(amark_inline_engine_t *engine)
{
    amark_error_t err = amark_inline_engine_flush(engine);

    if (err != AMARK_OK)
    {
        return err;
    }

    amark_inline_brackets_pop(engine, 0);

    return amark_inline_delimiters_process(engine, 0);
}

void amark_inline_engine_init(amark_inline_engine_t *engine, const amark_dialect_t *dialect,
                              amark_definition_table_t *definitions, const amark_node_t *document,
                              size_t max_bracket_depth)
{
    size_t i;

    engine->dialect = dialect;
    engine->definitions = definitions;
    engine->document = document;
    engine->ctx.engine = engine;
    engine->ctx.phase = AMARK_INLINE_CONTEXT_PHASE_NONE;
    engine->target = NULL;
    engine->content = amark_slice_make(NULL, 0);
    engine->offset = 0;
    engine->pending = NULL;
    engine->pending_len = 0;
    engine->pending_cap = 0;
    engine->pending_start = 0;
    engine->pending_spaces = 0;
    engine->call_start = 0;
    engine->call_len = 0;
    engine->call_spaces = 0;
    engine->call_low = 0;
    engine->call_dirty_end = 0;
    engine->call_base = NULL;
    engine->call_flushed = false;
    engine->call_delimiter_count = 0;
    engine->call_bracket_low = 0;
    engine->call_closed_bracket = false;
    engine->delimiters = NULL;
    engine->delimiter_count = 0;
    engine->delimiter_cap = 0;
    engine->groups = NULL;
    engine->group_count = 0;
    engine->group_cap = 0;
    engine->process_stamp = 0;
    engine->max_bracket_depth = max_bracket_depth;
    engine->extension_states = NULL;
    engine->current_extension = AMARK_EXTENSION_INDEX_NONE;
    engine->bracket_chunks = NULL;
    engine->bracket_chunk_count = 0;
    engine->bracket_chunk_cap = 0;
    engine->bracket_count = 0;
    for (i = 0; i < AMARK_BRACKET_FLAG_BITS; i++)
    {
        engine->bracket_watermarks[i] = 0;
    }

    engine->context_error = AMARK_OK;
}

amark_error_t amark_inline_engine_parse(amark_inline_engine_t *engine, amark_node_t *target, amark_slice_t content)
{
    amark_error_t err;

    engine->target = target;
    engine->content = content;
    engine->offset = 0;
    amark_inline_engine_clear_pending(engine);
    amark_inline_delimiters_reset(engine);
    amark_inline_brackets_reset(engine);
    engine->context_error = AMARK_OK;

    err = amark_inline_engine_scan(engine);
    if (err == AMARK_OK)
    {
        err = amark_inline_engine_finish_target(engine);
    }

    engine->target = NULL;
    engine->content = amark_slice_make(NULL, 0);
    engine->offset = 0;
    amark_inline_engine_clear_pending(engine);
    amark_inline_delimiters_reset(engine);
    amark_inline_brackets_reset(engine);

    return err;
}

void amark_inline_engine_deinit(amark_inline_engine_t *engine)
{
    amark_free(engine->pending);
    engine->pending = NULL;
    engine->pending_cap = 0;
    amark_inline_engine_clear_pending(engine);
    amark_inline_delimiters_deinit(engine);
    amark_inline_brackets_deinit(engine);
    engine->call_base = NULL;
    engine->target = NULL;
}

/* ---- インライン文脈の公開関数 ---- */

/* コールバックの中なら、その文脈のインライン段階を返す。それ以外（NULL の文脈を含む）は NULL */
amark_inline_engine_t *amark_inline_context_engine(const amark_inline_context_t *ctx)
{
    if ((ctx == NULL) || (ctx->engine == NULL) || (ctx->phase == AMARK_INLINE_CONTEXT_PHASE_NONE))
    {
        return NULL;
    }

    return ctx->engine;
}

/*
 * 出力の文脈関数（保留テキスト・ノード・デリミタへの書き込み、読み進め）が使えるのは parse の中だけで、
 * そのときのインライン段階を返す。デリミタ処理器の create の中の呼び出しは契約違反として記録して NULL を
 * 返す（コールバックの外の呼び出しと NULL の文脈も NULL）
 */
amark_inline_engine_t *amark_inline_context_output_engine(const amark_inline_context_t *ctx)
{
    amark_inline_engine_t *engine = amark_inline_context_engine(ctx);

    if ((engine != NULL) && (ctx->phase != AMARK_INLINE_CONTEXT_PHASE_PARSE))
    {
        amark_inline_engine_record_error(engine, AMARK_ERROR_INVALID_ARGUMENT);
        return NULL;
    }

    return engine;
}

amark_slice_t amark_inline_context_get_content(const amark_inline_context_t *ctx)
{
    const amark_inline_engine_t *engine = amark_inline_context_engine(ctx);

    return (engine == NULL) ? amark_slice_make(NULL, 0) : engine->content;
}

size_t amark_inline_context_get_offset(const amark_inline_context_t *ctx)
{
    const amark_inline_engine_t *engine = amark_inline_context_engine(ctx);

    return (engine == NULL) ? 0 : engine->offset;
}

void amark_inline_context_advance(amark_inline_context_t *ctx, size_t bytes)
{
    amark_inline_engine_t *engine = amark_inline_context_output_engine(ctx);
    size_t rest;

    if (engine == NULL)
    {
        return;
    }

    rest = engine->content.len - engine->offset;
    engine->offset += (bytes < rest) ? bytes : rest;
}

amark_node_t *amark_inline_context_get_block(const amark_inline_context_t *ctx)
{
    const amark_inline_engine_t *engine = amark_inline_context_engine(ctx);

    return (engine == NULL) ? NULL : engine->target;
}

amark_error_t amark_inline_context_append_text(amark_inline_context_t *ctx, amark_slice_t text)
{
    amark_inline_engine_t *engine = amark_inline_context_output_engine(ctx);
    amark_error_t err;

    if (engine == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    /* 木に入る文字列は妥当な UTF-8 で NUL を含まない（3.7）。検査は追記する長さに比例する */
    if (((text.len > 0) && (text.data == NULL)) || ((text.len > 0) && (memchr(text.data, '\0', text.len) != NULL)) ||
        (amark_utf8_validate(text, NULL) != AMARK_OK))
    {
        amark_inline_engine_record_error(engine, AMARK_ERROR_INVALID_ARGUMENT);
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    err = amark_inline_engine_append_pending(engine, text.data, text.len);
    if (err != AMARK_OK)
    {
        amark_inline_engine_record_error(engine, err);
    }

    return err;
}

amark_error_t amark_inline_context_append_node(amark_inline_context_t *ctx, amark_node_t *node)
{
    amark_inline_engine_t *engine = amark_inline_context_engine(ctx);
    amark_error_t err;

    /* 親を持つノードと解析中の文書は木の一部なので、所有を引き取れず破棄しない */
    if ((node != NULL) && ((amark_node_get_parent(node) != NULL) ||
                           ((ctx != NULL) && (ctx->engine != NULL) && (node == ctx->engine->document))))
    {
        if (engine != NULL)
        {
            amark_inline_engine_record_error(engine, AMARK_ERROR_INVALID_ARGUMENT);
        }

        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    /* create の中の呼び出しは契約違反（記録される）で、所有は移るので破棄する */
    engine = amark_inline_context_output_engine(ctx);
    if ((engine == NULL) || (node == NULL))
    {
        amark_node_destroy(node);
        if (engine != NULL)
        {
            amark_inline_engine_record_error(engine, AMARK_ERROR_INVALID_ARGUMENT);
        }

        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    err = amark_inline_engine_flush(engine);
    if (err == AMARK_OK)
    {
        err = amark_node_append_child(engine->target, node);
    }

    if (err != AMARK_OK)
    {
        amark_node_destroy(node);
        amark_inline_engine_record_error(engine, err);
        return err;
    }

    return AMARK_OK;
}

size_t amark_inline_context_trim_trailing_spaces(amark_inline_context_t *ctx)
{
    amark_inline_engine_t *engine = amark_inline_context_output_engine(ctx);
    size_t removed;

    if (engine == NULL)
    {
        return 0;
    }

    /* 末尾のスペースの数を保持しているので、長さを縮めるだけ（定数時間） */
    removed = engine->pending_spaces;
    engine->pending_len -= removed;
    engine->pending_spaces = 0;
    if (engine->pending_len < engine->call_low)
    {
        engine->call_low = engine->pending_len;
    }

    return removed;
}

amark_definition_table_t *amark_inline_context_get_definitions(amark_inline_context_t *ctx)
{
    amark_inline_engine_t *engine = amark_inline_context_engine(ctx);

    return (engine == NULL) ? NULL : engine->definitions;
}

void *amark_inline_context_get_state(amark_inline_context_t *ctx)
{
    const amark_inline_engine_t *engine = amark_inline_context_engine(ctx);

    if (engine == NULL)
    {
        return NULL;
    }

    return amark_parser_extension_state(engine->extension_states, engine->current_extension);
}

const amark_extension_t *amark_inline_context_get_extension(const amark_inline_context_t *ctx)
{
    const amark_inline_engine_t *engine = amark_inline_context_engine(ctx);

    if ((engine == NULL) || (engine->current_extension >= engine->dialect->extension_count))
    {
        return NULL;
    }

    return engine->dialect->extensions[engine->current_extension];
}
