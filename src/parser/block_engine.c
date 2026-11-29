/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * ブロック段階: 開いているブロックのスタック、1 行の処理、ブロックのクローズ、ブロック記録。
 *
 * 開いているブロックは配列のスタックに持ち（文書が底）、継続判定とクローズはスタックを反復して
 * 行う（深さに比例する再帰を使わない、15.4）。1 行の処理は、外側から継続判定 → 継続しなかった
 * ブロックを内側から閉じる → 内容の追加（tip が INLINE なら行として加え、それ以外で行が空行で
 * なければ、受け入れる最も内側のブロックの下にフォールバック段落を開く）の順に行う。
 * 解析中の状態はノードに書かず、ノードのポインタをキーとするブロック記録の表に持つ（8.6）。
 */
#include "parser/parser_internal.h"

#include <amark/memory.h>

#include <stddef.h>
#include <stdint.h>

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

    if ((err == AMARK_OK) && keep && (block.syntax->finalize != NULL))
    {
        /* 開始判定の中から閉じられる場合に備えて、呼び出し前の時点に戻す */
        amark_block_context_phase_t prev_phase = engine->ctx.phase;

        engine->ctx.phase = AMARK_BLOCK_CONTEXT_PHASE_FINALIZE;
        err = block.syntax->finalize(&engine->ctx, block.node, block.state, finalize_content, block.syntax->user_data);
        engine->ctx.phase = prev_phase;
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
 * 行の残りを tip に加える。tip が INLINE（フォールバック段落）なら 1 行として加える。それ以外で
 * 行が空行でなければフォールバック段落を開く。空行は何も加えない
 */
static amark_error_t amark_block_engine_add_content(amark_block_engine_t *engine, bool blank)
{
    amark_open_block_t *tip = &engine->stack[engine->depth - 1];
    amark_slice_t rest = amark_block_line_rest(&engine->line);

    if (tip->syntax == &amark_paragraph_syntax)
    {
        return amark_paragraph_add_line(tip, rest);
    }

    if (blank)
    {
        return AMARK_OK;
    }

    return amark_block_engine_open_paragraph(engine, rest);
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
    size_t matched = 0; /* 最後に継続したブロックの添字（文書は常に継続する） */
    size_t i;
    bool blank;
    amark_error_t err;

    amark_block_line_set(&engine->line, line);

    /* 外側から継続判定。NO で止まり、それより内側は未一致。CLOSE はそのブロックを閉じて行を終える */
    for (i = 1; i < engine->depth; i++)
    {
        const amark_open_block_t *block = &engine->stack[i];
        amark_block_continue_result_t result = AMARK_BLOCK_CONTINUE_NO;
        amark_block_line_t saved = engine->line; /* 位置・桁・部分消費をまとめて保存する */

        if (block->syntax->continue_line != NULL)
        {
            amark_block_context_phase_t prev_phase = engine->ctx.phase;

            engine->ctx.phase = AMARK_BLOCK_CONTEXT_PHASE_CONTINUE;
            err = block->syntax->continue_line(&engine->ctx, block->node, block->state, block->syntax->user_data,
                                               &result);
            engine->ctx.phase = prev_phase;
            if (err != AMARK_OK)
            {
                return err;
            }
        }

        if (result == AMARK_BLOCK_CONTINUE_CLOSE)
        {
            return amark_block_engine_close_to(engine, i);
        }

        if (result != AMARK_BLOCK_CONTINUE_YES)
        {
            engine->line = saved;
            break;
        }

        matched = i;
    }

    /* 空行は継続判定を終えた位置から行末までがスペースとタブだけの行（4.1） */
    blank = amark_block_line_is_blank(&engine->line);

    err = amark_block_engine_close_to(engine, matched + 1);
    if (err != AMARK_OK)
    {
        return err;
    }

    return amark_block_engine_add_content(engine, blank);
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
