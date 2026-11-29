/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * ブロック文脈の公開関数: ブロック段階の内部状態への薄い窓口。行の問い合わせと読み進めは、文脈が
 * 開始判定または継続判定に渡されている間だけ有効で、行カーソル（block_line.c）の規則に従う。
 * それ以外の時点の呼び出しと NULL の文脈は構文の契約違反であり、問い合わせは無い値（空のスライス、
 * 0、-1、false）を返し、読み進めは何もしない。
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
