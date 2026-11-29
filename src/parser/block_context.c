/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * ブロック文脈の公開関数: ブロック段階の内部状態への薄い窓口。行の問い合わせと読み進めは、文脈が
 * 開始判定または継続判定に渡されている間だけ有効で、行カーソル（block_line.c）の規則に従う。
 * 構造の問い合わせ・ブロックを開く操作・開始中の内容の追加は開始判定の中だけで有効で、構造の操作は
 * ブロック段階（block_engine.c）の内部関数に委ねる。それ以外の時点の呼び出しと NULL の文脈は構文の
 * 契約違反であり、問い合わせは無い値（空のスライス、0、-1、false、NULL）を返し、読み進めは何もしない。
 * 定義テーブルの取得はすべての時点（開始・継続・クローズ時の処理）で有効である。
 * エラーを返す関数の契約違反は、コールバックの中ならブロック段階に記録して解析を失敗させる。
 */
#include "parser/parser_internal.h"

#include <stddef.h>

/* 行の問い合わせと読み進めが有効な時点（開始・継続）なら、その行カーソルを返す。それ以外は NULL */
static amark_block_line_t *amark_block_context_line(const amark_block_context_t *ctx)
{
    if ((ctx == NULL) || (ctx->engine == NULL))
    {
        return NULL;
    }

    if ((ctx->phase != AMARK_BLOCK_CONTEXT_PHASE_START) && (ctx->phase != AMARK_BLOCK_CONTEXT_PHASE_CONTINUE))
    {
        return NULL;
    }

    return &ctx->engine->line;
}

amark_slice_t amark_block_context_get_line(const amark_block_context_t *ctx)
{
    const amark_block_line_t *line = amark_block_context_line(ctx);

    if (line == NULL)
    {
        return amark_slice_make(NULL, 0);
    }

    return line->text;
}

size_t amark_block_context_get_offset(const amark_block_context_t *ctx)
{
    const amark_block_line_t *line = amark_block_context_line(ctx);

    return (line == NULL) ? 0 : line->offset;
}

size_t amark_block_context_get_column(const amark_block_context_t *ctx)
{
    const amark_block_line_t *line = amark_block_context_line(ctx);

    return (line == NULL) ? 0 : line->column;
}

size_t amark_block_context_get_indent(const amark_block_context_t *ctx)
{
    amark_block_line_t *line = amark_block_context_line(ctx);

    return (line == NULL) ? 0 : amark_block_line_indent(line);
}

size_t amark_block_context_get_first_nonspace(const amark_block_context_t *ctx)
{
    amark_block_line_t *line = amark_block_context_line(ctx);

    return (line == NULL) ? 0 : amark_block_line_first_nonspace(line);
}

int amark_block_context_peek(const amark_block_context_t *ctx)
{
    const amark_block_line_t *line = amark_block_context_line(ctx);

    return (line == NULL) ? -1 : amark_block_line_peek(line);
}

bool amark_block_context_is_blank(const amark_block_context_t *ctx)
{
    amark_block_line_t *line = amark_block_context_line(ctx);

    return (line != NULL) && amark_block_line_is_blank(line);
}

void amark_block_context_advance(amark_block_context_t *ctx, size_t bytes)
{
    amark_block_line_t *line = amark_block_context_line(ctx);

    if (line != NULL)
    {
        amark_block_line_advance(line, bytes);
    }
}

void amark_block_context_advance_columns(amark_block_context_t *ctx, size_t columns)
{
    amark_block_line_t *line = amark_block_context_line(ctx);

    if (line != NULL)
    {
        amark_block_line_advance_columns(line, columns);
    }
}

void amark_block_context_skip_to_nonspace(amark_block_context_t *ctx)
{
    amark_block_line_t *line = amark_block_context_line(ctx);

    if (line != NULL)
    {
        amark_block_line_skip_to_nonspace(line);
    }
}

/* 開始判定の中なら、その文脈のブロック段階を返す。それ以外は NULL */
static amark_block_engine_t *amark_block_context_start_engine(const amark_block_context_t *ctx)
{
    if ((ctx == NULL) || (ctx->engine == NULL) || (ctx->phase != AMARK_BLOCK_CONTEXT_PHASE_START))
    {
        return NULL;
    }

    return ctx->engine;
}

/* 文脈関数の契約違反を、コールバックの中なら解析の失敗として記録し、AMARK_ERROR_INVALID_ARGUMENT を返す */
static amark_error_t amark_block_context_violation(amark_block_context_t *ctx)
{
    if ((ctx != NULL) && (ctx->engine != NULL))
    {
        amark_block_engine_record_error(ctx->engine, AMARK_ERROR_INVALID_ARGUMENT);
    }

    return AMARK_ERROR_INVALID_ARGUMENT;
}

amark_node_t *amark_block_context_get_container(const amark_block_context_t *ctx)
{
    const amark_block_engine_t *engine = amark_block_context_start_engine(ctx);

    return (engine == NULL) ? NULL : engine->stack[engine->container].node;
}

amark_error_t amark_block_context_open(amark_block_context_t *ctx, const amark_block_syntax_t *syntax,
                                       amark_node_t *node, void *state)
{
    amark_block_engine_t *engine = amark_block_context_start_engine(ctx);
    const amark_node_t *document = ((ctx != NULL) && (ctx->engine != NULL)) ? ctx->engine->document : NULL;

    if ((engine == NULL) || (syntax == NULL) || (node == NULL) || (amark_node_get_parent(node) != NULL) ||
        (node == document))
    {
        /*
         * 所有は成否にかかわらず引き取る。ただし親を持つノードと解析中の文書は木の一部なので破棄せず、
         * 構文の状態だけを後片付けする
         */
        if ((syntax != NULL) && (syntax->destroy_state != NULL))
        {
            syntax->destroy_state(state, syntax->user_data);
        }

        if ((node != NULL) && (amark_node_get_parent(node) == NULL) && (node != document))
        {
            amark_node_destroy(node);
        }

        return amark_block_context_violation(ctx);
    }

    return amark_block_engine_open(engine, syntax, node, state);
}

amark_error_t amark_block_context_add_content(amark_block_context_t *ctx, amark_slice_t text)
{
    amark_block_engine_t *engine = amark_block_context_start_engine(ctx);

    if (engine == NULL)
    {
        return amark_block_context_violation(ctx);
    }

    return amark_block_engine_add_start_content(engine, text);
}

void amark_block_context_close_after_line(amark_block_context_t *ctx)
{
    if ((ctx != NULL) && (ctx->engine != NULL))
    {
        amark_block_engine_close_after_line(ctx->engine);
    }
}

amark_definition_table_t *amark_block_context_get_definitions(amark_block_context_t *ctx)
{
    /* すべてのブロック側コールバックで有効。コールバックの外（段階 NONE）と NULL の文脈では無い値 */
    if ((ctx == NULL) || (ctx->engine == NULL) || (ctx->phase == AMARK_BLOCK_CONTEXT_PHASE_NONE))
    {
        return NULL;
    }

    return ctx->engine->definitions;
}
