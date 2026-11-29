/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * ブラケットスタック（11.1〜11.6、15.3）。
 *
 * 構文が amark_inline_context_push_bracket で登録した開き（"[" や "![" など）は、text ノードとして木に
 * 置かれ、スタックの深さが解析オプションの上限未満ならスタックに積まれる。構文は閉じの文字で最も上の開きを
 * 問い合わせ、閉じる（後ろの兄弟をノードの子へ移し、その範囲のデリミタを処理し、開きのテキストをノードに
 * 置き換える）か、一致させずに取り除く（開きのテキストを残す）。内容の終わりに残った開きはテキストのまま
 * 除く。
 *
 * 無効化（11.4）はフラグのビットごとの水位線で行う: deactivate はビット b の水位線を今の高さにするだけで
 * （スタックの深さによらない時間）、番号が水位線より下でビット b を持つ開きが無効になる。スタックの高さを
 * 下げるときに水位線もその高さまでに下げるので、後から同じ番号に積んだ開きは有効のままになる。
 *
 * 開きの要素は塊ごとに確保し、インライン段階の後片付けまで動かさない（構文が持つハンドルが、後から積んだ
 * 開きで変わらない）。スタックの深さは上限で抑えられ、確保量はその深さに比例する（15.3、15.5）。再帰を
 * 使わない。
 */
#include "parser/parser_internal.h"

#include <amark/memory.h>
#include <amark/node.h>
#include <amark/utf8.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* 塊へのポインタの配列の最初の容量 */
#define AMARK_INLINE_BRACKET_INITIAL_CHUNKS 4u

/* フラグに使えるビットの範囲の外のビット */
#define AMARK_INLINE_BRACKET_INVALID_FLAGS (~((1u << AMARK_BRACKET_FLAG_BITS) - 1u))

/* スタックの index 番目の要素 */
static amark_inline_bracket_t *amark_inline_bracket_slot(const amark_inline_engine_t *engine, size_t index)
{
    return &engine->bracket_chunks[index / AMARK_INLINE_BRACKET_CHUNK][index % AMARK_INLINE_BRACKET_CHUNK];
}

/* スタックの bracket_count 番目の要素の領域を用意する（塊を確保し、その前に塊の配列を伸ばす） */
static amark_error_t amark_inline_bracket_reserve(amark_inline_engine_t *engine)
{
    size_t chunk = engine->bracket_count / AMARK_INLINE_BRACKET_CHUNK;
    amark_inline_bracket_t *items;

    if (chunk < engine->bracket_chunk_count)
    {
        return AMARK_OK;
    }

    if (engine->bracket_chunk_count == engine->bracket_chunk_cap)
    {
        size_t cap =
            (engine->bracket_chunk_cap == 0) ? AMARK_INLINE_BRACKET_INITIAL_CHUNKS : (engine->bracket_chunk_cap * 2);
        amark_inline_bracket_t **grown;

        if (cap > (SIZE_MAX / sizeof(*engine->bracket_chunks)))
        {
            return AMARK_ERROR_OVERFLOW;
        }

        grown = (amark_inline_bracket_t **)amark_realloc(engine->bracket_chunks, cap * sizeof(*grown));
        if (grown == NULL)
        {
            return AMARK_ERROR_NO_MEMORY;
        }

        engine->bracket_chunks = grown;
        engine->bracket_chunk_cap = cap;
    }

    items = (amark_inline_bracket_t *)amark_malloc(AMARK_INLINE_BRACKET_CHUNK * sizeof(*items));
    if (items == NULL)
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    engine->bracket_chunks[engine->bracket_chunk_count] = items;
    engine->bracket_chunk_count++;

    return AMARK_OK;
}

void amark_inline_brackets_reset(amark_inline_engine_t *engine)
{
    size_t i;

    engine->bracket_count = 0;
    for (i = 0; i < AMARK_BRACKET_FLAG_BITS; i++)
    {
        engine->bracket_watermarks[i] = 0;
    }
}

void amark_inline_brackets_pop(amark_inline_engine_t *engine, size_t height)
{
    size_t i;

    if (height >= engine->bracket_count)
    {
        return;
    }

    engine->bracket_count = height;
    for (i = 0; i < AMARK_BRACKET_FLAG_BITS; i++)
    {
        if (engine->bracket_watermarks[i] > height)
        {
            engine->bracket_watermarks[i] = height;
        }
    }

    if (height < engine->call_bracket_low)
    {
        engine->call_bracket_low = height;
    }
}

void amark_inline_brackets_deinit(amark_inline_engine_t *engine)
{
    size_t i;

    for (i = 0; i < engine->bracket_chunk_count; i++)
    {
        amark_free(engine->bracket_chunks[i]);
    }

    amark_free(engine->bracket_chunks);
    engine->bracket_chunks = NULL;
    engine->bracket_chunk_count = 0;
    engine->bracket_chunk_cap = 0;
    amark_inline_brackets_reset(engine);
}

/* bracket が engine のスタックにある開きか */
static bool amark_inline_bracket_on_stack(const amark_inline_engine_t *engine, const amark_inline_bracket_t *bracket)
{
    return (bracket != NULL) && (bracket->engine == engine) && (bracket->index < engine->bracket_count) &&
           (amark_inline_bracket_slot(engine, bracket->index) == bracket);
}

/* ---- インライン文脈の公開関数 ---- */

amark_error_t amark_inline_context_push_bracket(amark_inline_context_t *ctx, size_t len, unsigned flags, bool *pushed)
{
    amark_inline_engine_t *engine = amark_inline_context_output_engine(ctx);
    amark_slice_t opener;
    amark_inline_bracket_t *bracket;
    amark_node_t *text = NULL;
    bool stack;
    amark_error_t err;

    if (pushed != NULL)
    {
        *pushed = false;
    }

    if (engine == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    /* 開きの文字は木に入るので、それ自体で妥当な UTF-8 であること（多バイト文字を分けない） */
    if ((len == 0) || (len > (engine->content.len - engine->offset)) ||
        ((flags & AMARK_INLINE_BRACKET_INVALID_FLAGS) != 0) ||
        (amark_utf8_validate(amark_slice_make(engine->content.data + engine->offset, len), NULL) != AMARK_OK))
    {
        amark_inline_engine_record_error(engine, AMARK_ERROR_INVALID_ARGUMENT);
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    opener = amark_slice_make(engine->content.data + engine->offset, len);

    /* 深さの上限に達していれば積まずにテキストだけを置く（15.3）。積む領域は木を変える前に用意する */
    stack = engine->bracket_count < engine->max_bracket_depth;
    if (stack)
    {
        err = amark_inline_bracket_reserve(engine);
        if (err != AMARK_OK)
        {
            amark_inline_engine_record_error(engine, err);
            return err;
        }
    }

    /* 保留テキストを確定してから、開きの文字を text ノードとして置く（11.1） */
    err = amark_inline_engine_flush(engine);
    if (err == AMARK_OK)
    {
        err = amark_node_create(AMARK_NODE_TEXT, &text);
    }

    if (err == AMARK_OK)
    {
        err = amark_node_set_literal(text, opener);
        if (err == AMARK_OK)
        {
            err = amark_node_append_child(engine->target, text);
        }

        if (err != AMARK_OK)
        {
            amark_node_destroy(text);
        }
    }

    if (err != AMARK_OK)
    {
        amark_inline_engine_record_error(engine, err);
        return err;
    }

    engine->offset += len;

    if (stack)
    {
        bracket = amark_inline_bracket_slot(engine, engine->bracket_count);
        bracket->engine = engine;
        bracket->text = text;
        bracket->flags = flags;
        bracket->content_offset = engine->offset;
        bracket->delimiter_height = engine->delimiter_count;
        bracket->index = engine->bracket_count;
        engine->bracket_count++;
    }

    if (pushed != NULL)
    {
        *pushed = stack;
    }

    return AMARK_OK;
}

amark_inline_bracket_t *amark_inline_context_get_top_bracket(amark_inline_context_t *ctx)
{
    const amark_inline_engine_t *engine = amark_inline_context_engine(ctx);

    if ((engine == NULL) || (engine->bracket_count == 0))
    {
        return NULL;
    }

    return amark_inline_bracket_slot(engine, engine->bracket_count - 1);
}

unsigned amark_inline_bracket_get_flags(const amark_inline_bracket_t *bracket)
{
    return (bracket == NULL) ? 0u : bracket->flags;
}

bool amark_inline_bracket_is_active(const amark_inline_bracket_t *bracket)
{
    size_t b;

    if (bracket == NULL)
    {
        return false;
    }

    /* フラグのいずれかのビットの水位線より下にあれば無効（11.4） */
    for (b = 0; b < AMARK_BRACKET_FLAG_BITS; b++)
    {
        if (((bracket->flags & (1u << b)) != 0) && (bracket->index < bracket->engine->bracket_watermarks[b]))
        {
            return false;
        }
    }

    return true;
}

size_t amark_inline_bracket_get_content_offset(const amark_inline_bracket_t *bracket)
{
    return (bracket == NULL) ? 0 : bracket->content_offset;
}

amark_error_t amark_inline_context_close_bracket(amark_inline_context_t *ctx, amark_inline_bracket_t *bracket,
                                                 amark_node_t *node)
{
    amark_inline_engine_t *engine = amark_inline_context_engine(ctx);
    amark_node_t *child;
    size_t index;
    size_t height;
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

    /* create の中の呼び出しは契約違反（記録される）。所有は移るので、拒否するときは破棄する */
    engine = amark_inline_context_output_engine(ctx);
    if ((engine == NULL) || (node == NULL) || !amark_inline_bracket_on_stack(engine, bracket))
    {
        amark_node_destroy(node);
        if (engine != NULL)
        {
            amark_inline_engine_record_error(engine, AMARK_ERROR_INVALID_ARGUMENT);
        }

        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    /* ここから木を組み替えるので、この呼び出しは取り消せない（採用されなければ契約違反） */
    engine->call_closed_bracket = true;

    err = amark_inline_engine_flush(engine);
    if (err != AMARK_OK)
    {
        amark_node_destroy(node);
        amark_inline_engine_record_error(engine, err);
        return err;
    }

    /* 開きの後ろの兄弟を順に node の子へ移す（node はまだ根なので、移動の循環の検査は定数時間） */
    child = amark_node_get_next(bracket->text);
    while (child != NULL)
    {
        amark_node_t *next = amark_node_get_next(child);

        err = amark_node_append_child(node, child);
        if (err != AMARK_OK)
        {
            amark_node_destroy(node);
            amark_inline_engine_record_error(engine, err);
            return err;
        }

        child = next;
    }

    /* 開きのテキストを node に置き換える（11.3） */
    err = amark_node_insert_after(bracket->text, node);
    if (err != AMARK_OK)
    {
        amark_node_destroy(node);
        amark_inline_engine_record_error(engine, err);
        return err;
    }

    amark_node_destroy(bracket->text);
    bracket->text = NULL;

    /* 開きとそれより上のブラケットを除き、開きより上のデリミタを node の子の範囲で処理する */
    index = bracket->index;
    height = bracket->delimiter_height;
    amark_inline_brackets_pop(engine, index);

    err = amark_inline_delimiters_process(engine, height);
    if (err != AMARK_OK)
    {
        amark_inline_engine_record_error(engine, err);
        return err;
    }

    return AMARK_OK;
}

void amark_inline_context_remove_bracket(amark_inline_context_t *ctx, amark_inline_bracket_t *bracket)
{
    amark_inline_engine_t *engine = amark_inline_context_output_engine(ctx);

    if (engine == NULL)
    {
        return;
    }

    if (!amark_inline_bracket_on_stack(engine, bracket))
    {
        amark_inline_engine_record_error(engine, AMARK_ERROR_INVALID_ARGUMENT);
        return;
    }

    /* 開きの text ノードはテキストとして残る（11.5） */
    amark_inline_brackets_pop(engine, bracket->index);
}

void amark_inline_context_deactivate_brackets(amark_inline_context_t *ctx, unsigned flags)
{
    amark_inline_engine_t *engine = amark_inline_context_output_engine(ctx);
    size_t b;

    if (engine == NULL)
    {
        return;
    }

    if ((flags & AMARK_INLINE_BRACKET_INVALID_FLAGS) != 0)
    {
        amark_inline_engine_record_error(engine, AMARK_ERROR_INVALID_ARGUMENT);
        return;
    }

    /* ビットごとに水位線を今の高さにするだけ（スタックの深さによらない時間、11.4） */
    for (b = 0; b < AMARK_BRACKET_FLAG_BITS; b++)
    {
        if ((flags & (1u << b)) != 0)
        {
            engine->bracket_watermarks[b] = engine->bracket_count;
        }
    }
}
