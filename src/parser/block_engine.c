/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * ブロック段階: 開いているブロックのスタック、1 行の処理、ブロックを開く操作、ブロックのクローズ、
 * ブロック記録。
 *
 * 開いているブロックは配列のスタックに持ち（文書が底）、継続判定・開始判定・クローズはスタックを反復して
 * 行う（深さに比例する再帰を使わない、15.4）。1 行の処理は「1 行の処理（ブロック段階）」の順に従う:
 * 外側から継続判定（CLOSE ならそのブロックを閉じて行を終える）→ 最後に継続したブロックが RAW でなければ、
 * 深さの上限に達するまで優先順位の順の開始判定（コンテナが開けば新しい位置で最初の構文から繰り返す）→
 * 未一致のブロックのクローズ（ブロックが開いた行では最初の open の直前に閉じ済み）→ 空行の判定（継続判定と
 * 開始判定の後の位置で評価する）→ 内容の追加 → 行の後のクローズ。
 * 文脈関数の失敗（契約違反を含む）は context_error に記録し、コールバックがそれを無視しても解析を失敗させる。
 * 解析中の状態はノードに書かず、ノードのポインタをキーとするブロック記録の表に持つ（8.6）。
 */
#include "parser/parser_internal.h"

#include <amark/memory.h>

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* 開いているブロックのスタックの最初の容量 */
#define AMARK_BLOCK_ENGINE_INITIAL_CAPACITY 8u

/* ブロックの内容の扱い。構文を持たない底の文書は子のブロックを持つ */
static amark_block_content_t amark_block_engine_content_of(const amark_open_block_t *block)
{
    return (block->syntax == NULL) ? AMARK_BLOCK_CONTENT_BLOCKS : block->syntax->content;
}

/* 構文の状態の後片付けを呼ぶ（ブロックごとに 1 回だけ呼び出し側が保証する） */
static void amark_block_engine_destroy_state(const amark_block_syntax_t *syntax, void *state)
{
    if ((syntax != NULL) && (syntax->destroy_state != NULL))
    {
        syntax->destroy_state(state, syntax->user_data);
    }
}

/* 開いているブロックが保持する内容と行の位置の配列を解放する */
static void amark_block_engine_release_block(amark_open_block_t *block)
{
    amark_buffer_deinit(&block->content);
    amark_free(block->line_ends);
    block->line_ends = NULL;
    block->line_count = 0;
    block->line_cap = 0;
}

static void amark_block_engine_destroy_record(amark_block_record_t *record)
{
    amark_buffer_deinit(&record->inline_content);
    amark_free(record);
}

/* node のブロック記録を作って表に登録する。失敗時は何も残さない */
static amark_error_t amark_block_engine_create_record(amark_block_engine_t *engine, const amark_node_t *node,
                                                      amark_block_record_t **record)
{
    amark_block_record_t *created;
    amark_error_t err;

    created = (amark_block_record_t *)amark_malloc(sizeof(*created));
    if (created == NULL)
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    created->last_line_blank = false;
    created->inline_target = false;
    amark_buffer_init(&created->inline_content);

    err = amark_parser_map_insert_pointer(&engine->records, node, created, NULL);
    if (err != AMARK_OK)
    {
        amark_block_engine_destroy_record(created);
        return err;
    }

    *record = created;

    return AMARK_OK;
}

/* スタックに 1 段を積む空きを用意する。失敗時はスタックを変えない */
static amark_error_t amark_block_engine_reserve_stack(amark_block_engine_t *engine)
{
    size_t new_cap;
    amark_open_block_t *grown;

    if (engine->depth < engine->stack_cap)
    {
        return AMARK_OK;
    }

    if (engine->stack_cap == 0)
    {
        new_cap = AMARK_BLOCK_ENGINE_INITIAL_CAPACITY;
    }
    else
    {
        if (engine->stack_cap > ((SIZE_MAX / sizeof(*engine->stack)) / 2))
        {
            return AMARK_ERROR_OVERFLOW;
        }

        new_cap = engine->stack_cap * 2;
    }

    grown = (amark_open_block_t *)amark_realloc(engine->stack, new_cap * sizeof(*engine->stack));
    if (grown == NULL)
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    engine->stack = grown;
    engine->stack_cap = new_cap;

    return AMARK_OK;
}

/*
 * 連結されていない node を tip の子として追加し、syntax のブロックとして積み、ブロック記録を作る。
 * node と state の所有は成否にかかわらず引き取る（失敗時は状態の後片付けを呼んでからノードを破棄する）
 */
static amark_error_t amark_block_engine_push(amark_block_engine_t *engine, const amark_block_syntax_t *syntax,
                                             amark_node_t *node, void *state)
{
    amark_open_block_t *block;
    amark_block_record_t *record = NULL;
    amark_error_t err;

    err = amark_block_engine_reserve_stack(engine);
    if (err == AMARK_OK)
    {
        err = amark_block_engine_create_record(engine, node, &record);
    }

    if (err == AMARK_OK)
    {
        err = amark_node_append_child(engine->stack[engine->depth - 1].node, node);
        if (err != AMARK_OK)
        {
            (void)amark_parser_map_remove_pointer(&engine->records, node);
            amark_block_engine_destroy_record(record);
        }
    }

    if (err != AMARK_OK)
    {
        amark_block_engine_destroy_state(syntax, state);
        amark_node_destroy(node);
        return err;
    }

    block = &engine->stack[engine->depth];
    block->node = node;
    block->syntax = syntax;
    block->state = state;
    block->record = record;
    amark_buffer_init(&block->content);
    block->line_ends = NULL;
    block->line_count = 0;
    block->line_cap = 0;
    block->close_after_line = false;
    engine->depth++;

    return AMARK_OK;
}

/*
 * 最も内側のブロック（文書でない）を閉じる。フォールバック段落は閉じる準備をし、行が残らなければ
 * ノードを取り除いて破棄する。INLINE の内容はインライン対象として記録に移し、構文の finalize を呼び、
 * 最後に状態の後片付けを 1 回だけ呼ぶ。エラーでもブロックはスタックから除かれ、状態は後片付けされる
 */
static amark_error_t amark_block_engine_close_top(amark_block_engine_t *engine)
{
    amark_open_block_t block = engine->stack[engine->depth - 1];
    amark_block_content_t content = amark_block_engine_content_of(&block);
    amark_slice_t finalize_content = amark_slice_make(NULL, 0);
    bool keep = true;
    amark_error_t err = AMARK_OK;

    engine->depth--;

    if (block.syntax == &amark_paragraph_syntax)
    {
        err = amark_paragraph_close(&block, &keep);
    }

    if ((err == AMARK_OK) && !keep)
    {
        amark_block_record_t *record =
            (amark_block_record_t *)amark_parser_map_remove_pointer(&engine->records, block.node);

        amark_block_engine_destroy_record(record);
        amark_node_unlink(block.node);
        amark_node_destroy(block.node);
    }

    if ((err == AMARK_OK) && keep && (content == AMARK_BLOCK_CONTENT_INLINE))
    {
        /* 内容の所有を記録へ移す（確保しない） */
        amark_buffer_deinit(&block.record->inline_content);
        block.record->inline_content = block.content;
        block.record->inline_target = true;
        amark_buffer_init(&block.content);
        finalize_content = amark_buffer_as_slice(&block.record->inline_content);
    }
    else if (content == AMARK_BLOCK_CONTENT_RAW)
    {
        /* 蓄えた行（各行の末尾に \n） */
        finalize_content = amark_buffer_as_slice(&block.content);
    }

    if ((err == AMARK_OK) && keep && (block.syntax->finalize != NULL))
    {
        /* 開始判定の中から閉じられる場合に備えて、呼び出し前の時点に戻す */
        amark_block_context_phase_t prev_phase = engine->ctx.phase;
        const amark_open_block_t *prev_closing = engine->closing;

        engine->ctx.phase = AMARK_BLOCK_CONTEXT_PHASE_FINALIZE;
        engine->closing = &block;
        err = block.syntax->finalize(&engine->ctx, block.node, block.state, finalize_content, block.syntax->user_data);
        engine->closing = prev_closing;
        engine->ctx.phase = prev_phase;
        if (err == AMARK_OK)
        {
            err = engine->context_error;
        }
    }

    amark_block_engine_destroy_state(block.syntax, block.state);
    amark_block_engine_release_block(&block);

    return err;
}

/* スタックの深さが depth になるまで内側から閉じる（depth は 1 以上。文書は閉じない） */
static amark_error_t amark_block_engine_close_to(amark_block_engine_t *engine, size_t depth)
{
    amark_error_t err;

    while (engine->depth > depth)
    {
        err = amark_block_engine_close_top(engine);
        if (err != AMARK_OK)
        {
            return err;
        }
    }

    return AMARK_OK;
}

/* block が種別 kind の子を受け入れるか（構文の can_contain、なければ node-tree の規則） */
static bool amark_block_engine_accepts(const amark_open_block_t *block, const amark_node_kind_t *kind)
{
    if ((block->syntax != NULL) && (block->syntax->can_contain != NULL))
    {
        return block->syntax->can_contain(block->node, block->state, kind, block->syntax->user_data);
    }

    return amark_node_kind_can_contain(amark_node_get_kind(block->node), kind);
}

/*
 * 行の残り rest でフォールバック段落を開く。tip から外側へ段落を受け入れる最初のブロックを探して、
 * それより内側のブロックを閉じ、その子として段落を開いて rest を 1 行目として加える（4.2）
 */
static amark_error_t amark_block_engine_open_paragraph(amark_block_engine_t *engine, amark_slice_t rest)
{
    const amark_node_kind_t *kind = amark_node_kind_get_standard(AMARK_NODE_PARAGRAPH);
    size_t target = engine->depth - 1;
    amark_node_t *node = NULL;
    amark_error_t err;

    /* 文書は段落を受け入れるので target は 0 で止まる */
    while ((target > 0) && !amark_block_engine_accepts(&engine->stack[target], kind))
    {
        target--;
    }

    err = amark_block_engine_close_to(engine, target + 1);
    if (err != AMARK_OK)
    {
        return err;
    }

    err = amark_node_create(AMARK_NODE_PARAGRAPH, &node);
    if (err != AMARK_OK)
    {
        return err;
    }

    err = amark_block_engine_push(engine, &amark_paragraph_syntax, node, NULL);
    if (err != AMARK_OK)
    {
        return err;
    }

    return amark_paragraph_add_line(&engine->stack[engine->depth - 1], rest);
}

/*
 * 行の残りを tip の内容の扱いに従って加える（6.3、6.5）。RAW は行の残り（部分消費中のタブの残りの桁を
 * スペースで補う）と \n を蓄え、INLINE は 1 行として加える。BLOCKS と NONE は、行が空行でなければ
 * 受け入れる最も内側のブロックの下にフォールバック段落を開いて加え（4.2、4.6）、空行なら何も加えない
 */
static amark_error_t amark_block_engine_add_content(amark_block_engine_t *engine, bool blank)
{
    amark_open_block_t *tip = &engine->stack[engine->depth - 1];
    amark_error_t err;

    switch (amark_block_engine_content_of(tip))
    {
    case AMARK_BLOCK_CONTENT_RAW:
        err = amark_block_line_append_rest(&engine->line, &tip->content);
        if (err == AMARK_OK)
        {
            err = amark_buffer_append_char(&tip->content, '\n');
        }
        return err;

    case AMARK_BLOCK_CONTENT_INLINE:
        return amark_paragraph_add_line(tip, amark_block_line_rest(&engine->line));

    default:
        break;
    }

    if (blank)
    {
        return AMARK_OK;
    }

    return amark_block_engine_open_paragraph(engine, amark_block_line_rest(&engine->line));
}

/* 構文 syntax が方言のいずれかの拡張に含まれるなら true（start を持たない構文を含む） */
static bool amark_block_engine_dialect_has(const amark_dialect_t *dialect, const amark_block_syntax_t *syntax)
{
    size_t i;
    size_t j;

    for (i = 0; i < dialect->extension_count; i++)
    {
        const amark_extension_t *ext = dialect->extensions[i];

        for (j = 0; j < ext->block_syntax_count; j++)
        {
            if (ext->block_syntaxes[j] == syntax)
            {
                return true;
            }
        }
    }

    return false;
}

void amark_block_engine_record_error(amark_block_engine_t *engine, amark_error_t err)
{
    if ((engine->ctx.phase != AMARK_BLOCK_CONTEXT_PHASE_NONE) && (engine->context_error == AMARK_OK))
    {
        engine->context_error = err;
    }
}

/* open の失敗: 引き取った node と state を後片付けし、失敗を記録して err を返す */
static amark_error_t amark_block_engine_reject_open(amark_block_engine_t *engine, const amark_block_syntax_t *syntax,
                                                    amark_node_t *node, void *state, amark_error_t err)
{
    amark_block_engine_destroy_state(syntax, state);
    amark_node_destroy(node);
    amark_block_engine_record_error(engine, err);

    return err;
}

amark_error_t amark_block_engine_open(amark_block_engine_t *engine, const amark_block_syntax_t *syntax,
                                      amark_node_t *node, void *state)
{
    const amark_node_kind_t *kind = amark_node_get_kind(node);
    size_t target;
    amark_error_t err;

    /* 契約: 方言に含まれる構文、1 回の開始判定で開ける数、葉を開いた後には開かない（5.8、15.2） */
    if (!amark_block_engine_dialect_has(engine->dialect, syntax) ||
        (engine->start_opened >= (size_t)AMARK_BLOCK_OPEN_MAX_PER_START) ||
        ((engine->start_opened > 0) &&
         (amark_block_engine_content_of(&engine->stack[engine->last_opened]) != AMARK_BLOCK_CONTENT_BLOCKS)))
    {
        return amark_block_engine_reject_open(engine, syntax, node, state, AMARK_ERROR_INVALID_ARGUMENT);
    }

    /* 新しいブロックが開く行は遅延継続にならないので、最初の open の直前に未一致のブロックを閉じる（6.1） */
    if (!engine->unmatched_closed)
    {
        engine->unmatched_closed = true;
        err = amark_block_engine_close_to(engine, engine->matched + 1);
        if (err != AMARK_OK)
        {
            return amark_block_engine_reject_open(engine, syntax, node, state, err);
        }
    }

    /* 追加先から外側へ、受け入れる最初のブロックを探す（5.6、5.7） */
    target = engine->container;
    while (!amark_block_engine_accepts(&engine->stack[target], kind))
    {
        if (target == 0)
        {
            return amark_block_engine_reject_open(engine, syntax, node, state, AMARK_ERROR_INVALID_CHILD);
        }

        target--;
    }

    err = amark_block_engine_close_to(engine, target + 1);
    if (err != AMARK_OK)
    {
        return amark_block_engine_reject_open(engine, syntax, node, state, err);
    }

    if (engine->matched > target)
    {
        engine->matched = target;
    }

    engine->container = target;

    /* push は失敗時に state と node を後片付けする */
    err = amark_block_engine_push(engine, syntax, node, state);
    if (err != AMARK_OK)
    {
        amark_block_engine_record_error(engine, err);
        return err;
    }

    engine->start_opened++;
    engine->last_opened = engine->depth - 1;
    if (syntax->content == AMARK_BLOCK_CONTENT_BLOCKS)
    {
        /* この開始判定で続けて開くブロックは、開いたコンテナの子になる */
        engine->container = engine->last_opened;
    }

    return AMARK_OK;
}

amark_error_t amark_block_engine_add_start_content(amark_block_engine_t *engine, amark_slice_t text)
{
    amark_open_block_t *block;
    amark_error_t err = AMARK_ERROR_INVALID_ARGUMENT;

    if ((engine->start_opened > 0) && ((text.len == 0) || (text.data != NULL)))
    {
        block = &engine->stack[engine->last_opened];

        switch (amark_block_engine_content_of(block))
        {
        case AMARK_BLOCK_CONTENT_RAW:
            err = amark_buffer_append(&block->content, text.data, text.len);
            break;

        case AMARK_BLOCK_CONTENT_INLINE:
            err = amark_paragraph_append_line(block, text);
            break;

        default:
            break;
        }
    }

    if (err != AMARK_OK)
    {
        amark_block_engine_record_error(engine, err);
    }

    return err;
}

void amark_block_engine_close_after_line(amark_block_engine_t *engine)
{
    size_t index;

    if (engine->ctx.phase == AMARK_BLOCK_CONTEXT_PHASE_START)
    {
        if (engine->start_opened == 0)
        {
            return;
        }

        index = engine->last_opened;
    }
    else if (engine->ctx.phase == AMARK_BLOCK_CONTEXT_PHASE_CONTINUE)
    {
        index = engine->continuing;
    }
    else
    {
        return;
    }

    engine->stack[index].close_after_line = true;
    if (index < engine->close_after_from)
    {
        engine->close_after_from = index;
    }
}

/*
 * 外側から継続判定を行い、最後に継続したブロックの添字を engine->matched に書く（6.1）。NO で止まり、
 * 位置を判定前に戻す。CLOSE はそのブロックを閉じて *consumed を true にする（6.2）
 */
static amark_error_t amark_block_engine_continue_blocks(amark_block_engine_t *engine, bool *consumed)
{
    size_t i;
    amark_error_t err;

    *consumed = false;
    engine->matched = 0;

    for (i = 1; i < engine->depth; i++)
    {
        const amark_open_block_t *block = &engine->stack[i];
        amark_block_continue_result_t result = AMARK_BLOCK_CONTINUE_NO;
        amark_block_line_t saved = engine->line; /* 位置・桁・部分消費をまとめて保存する */

        if (block->syntax->continue_line != NULL)
        {
            amark_block_context_phase_t prev_phase = engine->ctx.phase;

            engine->ctx.phase = AMARK_BLOCK_CONTEXT_PHASE_CONTINUE;
            engine->continuing = i;
            err = block->syntax->continue_line(&engine->ctx, block->node, block->state, block->syntax->user_data,
                                               &result);
            engine->ctx.phase = prev_phase;
            if (err == AMARK_OK)
            {
                err = engine->context_error;
            }

            if (err != AMARK_OK)
            {
                return err;
            }
        }

        if (result == AMARK_BLOCK_CONTINUE_CLOSE)
        {
            *consumed = true;
            return amark_block_engine_close_to(engine, i);
        }

        if (result != AMARK_BLOCK_CONTINUE_YES)
        {
            engine->line = saved;
            break;
        }

        engine->matched = i;
    }

    return AMARK_OK;
}

/* 構文 syntax の開始判定を現在の位置で呼ぶか（start_chars による絞り込み。空行では start_chars の構文を呼ばない） */
static bool amark_block_engine_start_applies(amark_block_engine_t *engine, const amark_block_syntax_t *syntax)
{
    size_t first;
    char c;

    if (syntax->start_chars == NULL)
    {
        return true;
    }

    first = amark_block_line_first_nonspace(&engine->line);
    if (first >= engine->line.text.len)
    {
        return false;
    }

    c = engine->line.text.data[first];

    return (c != '\0') && (strchr(syntax->start_chars, c) != NULL);
}

/*
 * 構文 syntax の開始判定を 1 回呼び、結果と開いたブロックの整合を検査する（契約違反は
 * AMARK_ERROR_INVALID_ARGUMENT）。NONE なら判定前の位置に戻す（5.5）
 */
static amark_error_t amark_block_engine_call_start(amark_block_engine_t *engine, const amark_block_syntax_t *syntax,
                                                   amark_block_start_result_t *result)
{
    amark_block_line_t saved = engine->line;
    amark_block_context_phase_t prev_phase = engine->ctx.phase;
    bool valid;
    amark_error_t err;

    *result = AMARK_BLOCK_START_NONE;
    engine->start_opened = 0;

    engine->ctx.phase = AMARK_BLOCK_CONTEXT_PHASE_START;
    err = syntax->start(&engine->ctx, syntax->user_data, result);
    engine->ctx.phase = prev_phase;
    if (err == AMARK_OK)
    {
        err = engine->context_error;
    }

    if (err != AMARK_OK)
    {
        return err;
    }

    switch (*result)
    {
    case AMARK_BLOCK_START_NONE:
        valid = (engine->start_opened == 0);
        engine->line = saved;
        break;

    case AMARK_BLOCK_START_CONTAINER:
        valid = (engine->start_opened > 0) &&
                (amark_block_engine_content_of(&engine->stack[engine->last_opened]) == AMARK_BLOCK_CONTENT_BLOCKS);
        break;

    case AMARK_BLOCK_START_LEAF:
    case AMARK_BLOCK_START_LINE_DONE:
        valid = (engine->start_opened > 0);
        break;

    default:
        valid = false;
        break;
    }

    return valid ? AMARK_OK : AMARK_ERROR_INVALID_ARGUMENT;
}

/*
 * 開始判定（5.1〜5.3、15.2）。追加先の深さ（文書を除く）が上限未満の間、凍結時の順に start_chars で
 * 絞り込んだ構文を呼び、最初に開いた構文を採用する。コンテナなら新しい位置で最初の構文から繰り返す。
 * 葉なら試行を終え、行全体を処理した（LINE_DONE）なら *line_done を true にする
 */
static amark_error_t amark_block_engine_try_starts(amark_block_engine_t *engine, bool *line_done)
{
    const amark_dialect_t *dialect = engine->dialect;
    amark_block_start_result_t result;
    size_t i;
    amark_error_t err;

    *line_done = false;

    while (engine->container < engine->max_nesting_depth)
    {
        result = AMARK_BLOCK_START_NONE;

        for (i = 0; i < dialect->block_start_count; i++)
        {
            const amark_block_syntax_t *syntax = dialect->block_starts[i].part.block;

            if (!amark_block_engine_start_applies(engine, syntax))
            {
                continue;
            }

            err = amark_block_engine_call_start(engine, syntax, &result);
            if (err != AMARK_OK)
            {
                return err;
            }

            if (result != AMARK_BLOCK_START_NONE)
            {
                break;
            }
        }

        if (result != AMARK_BLOCK_START_CONTAINER)
        {
            *line_done = (result == AMARK_BLOCK_START_LINE_DONE);
            return AMARK_OK;
        }
    }

    return AMARK_OK;
}

/* close_after_line の印が付いた最も外側のブロックから内側をすべて閉じる */
static amark_error_t amark_block_engine_close_marked(amark_block_engine_t *engine)
{
    size_t i;

    for (i = engine->close_after_from; i < engine->depth; i++)
    {
        if (engine->stack[i].close_after_line)
        {
            return amark_block_engine_close_to(engine, i);
        }
    }

    return AMARK_OK;
}

amark_error_t amark_block_engine_init(amark_block_engine_t *engine, const amark_dialect_t *dialect,
                                      const amark_parser_options_t *opts, amark_node_t *document)
{
    amark_open_block_t *bottom;
    amark_block_record_t *record = NULL;
    amark_error_t err;

    engine->dialect = dialect;
    engine->max_nesting_depth = opts->max_nesting_depth;
    engine->document = document;
    engine->stack = NULL;
    engine->depth = 0;
    engine->stack_cap = 0;
    amark_parser_map_init(&engine->records, (size_t)(uintptr_t)engine);
    amark_block_line_set(&engine->line, amark_slice_make(NULL, 0));
    engine->ctx.engine = engine;
    engine->ctx.phase = AMARK_BLOCK_CONTEXT_PHASE_NONE;
    engine->matched = 0;
    engine->container = 0;
    engine->unmatched_closed = false;
    engine->continuing = 0;
    engine->close_after_from = SIZE_MAX;
    engine->start_opened = 0;
    engine->last_opened = 0;
    engine->context_error = AMARK_OK;
    engine->closing = NULL;

    err = amark_block_engine_reserve_stack(engine);
    if (err != AMARK_OK)
    {
        return err;
    }

    err = amark_block_engine_create_record(engine, document, &record);
    if (err != AMARK_OK)
    {
        amark_block_engine_deinit(engine);
        return err;
    }

    bottom = &engine->stack[0];
    bottom->node = document;
    bottom->syntax = NULL;
    bottom->state = NULL;
    bottom->record = record;
    amark_buffer_init(&bottom->content);
    bottom->line_ends = NULL;
    bottom->line_count = 0;
    bottom->line_cap = 0;
    bottom->close_after_line = false;
    engine->depth = 1;

    return AMARK_OK;
}

amark_error_t amark_block_engine_process_line(amark_block_engine_t *engine, amark_slice_t line)
{
    bool consumed = false;
    bool line_done = false;
    bool blank;
    amark_error_t err;

    amark_block_line_set(&engine->line, line);
    engine->unmatched_closed = false;
    engine->close_after_from = SIZE_MAX;
    engine->start_opened = 0;

    /* 外側から継続判定。CLOSE はそのブロックを閉じて行を終える */
    err = amark_block_engine_continue_blocks(engine, &consumed);
    if ((err != AMARK_OK) || consumed)
    {
        return err;
    }

    /* 最後に継続したブロックが RAW なら開始判定を行わない（6.4） */
    engine->container = engine->matched;
    if (amark_block_engine_content_of(&engine->stack[engine->matched]) != AMARK_BLOCK_CONTENT_RAW)
    {
        err = amark_block_engine_try_starts(engine, &line_done);
        if (err != AMARK_OK)
        {
            return err;
        }
    }

    /* ブロックが開かなかった行では、ここで未一致のブロックを内側から閉じる（6.1） */
    if (!engine->unmatched_closed)
    {
        engine->unmatched_closed = true;
        err = amark_block_engine_close_to(engine, engine->matched + 1);
        if (err != AMARK_OK)
        {
            return err;
        }
    }

    /* 空行は継続判定と開始判定を終えた位置から行末までがスペースとタブだけの行（4.1） */
    blank = amark_block_line_is_blank(&engine->line);

    if (!line_done)
    {
        err = amark_block_engine_add_content(engine, blank);
        if (err != AMARK_OK)
        {
            return err;
        }
    }

    return amark_block_engine_close_marked(engine);
}

amark_error_t amark_block_engine_finish(amark_block_engine_t *engine)
{
    return amark_block_engine_close_to(engine, 1);
}

const amark_block_record_t *amark_block_engine_find_record(const amark_block_engine_t *engine, const amark_node_t *node)
{
    return (const amark_block_record_t *)amark_parser_map_find_pointer(&engine->records, node);
}

void amark_block_engine_deinit(amark_block_engine_t *engine)
{
    size_t cursor = 0;
    const void *key;
    void *value;

    /* 閉じられずに残ったブロックの状態を内側から後片付けする（文書は状態を持たない） */
    while (engine->depth > 0)
    {
        amark_open_block_t *block = &engine->stack[engine->depth - 1];

        amark_block_engine_destroy_state(block->syntax, block->state);
        amark_block_engine_release_block(block);
        engine->depth--;
    }

    amark_free(engine->stack);
    engine->stack = NULL;
    engine->stack_cap = 0;

    while (amark_parser_map_next(&engine->records, &cursor, &key, &value))
    {
        amark_block_engine_destroy_record((amark_block_record_t *)value);
    }

    amark_parser_map_deinit(&engine->records);
}
