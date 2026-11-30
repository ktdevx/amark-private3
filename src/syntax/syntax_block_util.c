/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 規則の層の共有部品 BlockUtil: ブロックの規則が共有する、現在位置からの空白の桁の扱い（字下げの桁の
 * 先読み、指定桁までの空白の読み飛ばし、行の残りの取り出し）。parser-core の公開 API（amark/block_syntax.h の
 * 行の問い合わせと読み進め）だけを使う。桁はタブを次の 4 の倍数の桁まで進める規則で数え、部分消費中の
 * タブでは get_column が消費済みの桁を含むため、残りの幅は同じ式（4 - 桁 % 4）で求まる。
 */
#include "syntax/syntax_internal.h"

#include <amark/block_syntax.h>
#include <amark/slice.h>

#include <stddef.h>

/* タブの桁の間隔 */
#define AMARK_SYNTAX_TAB_STOP 4u

size_t amark_syntax_peek_space_columns(const amark_block_context_t *ctx, size_t limit)
{
    amark_slice_t line = amark_block_context_get_line(ctx);
    size_t offset = amark_block_context_get_offset(ctx);
    size_t column = amark_block_context_get_column(ctx);
    size_t count = 0;

    while ((count < limit) && (offset < line.len))
    {
        size_t width;

        if (line.data[offset] == ' ')
        {
            width = 1;
        }
        else if (line.data[offset] == '\t')
        {
            width = AMARK_SYNTAX_TAB_STOP - (column % AMARK_SYNTAX_TAB_STOP);
        }
        else
        {
            break;
        }

        count += width;
        column += width;
        offset++;
    }

    return (count < limit) ? count : limit;
}

void amark_syntax_skip_space_columns(amark_block_context_t *ctx, size_t columns)
{
    size_t spaces = amark_syntax_peek_space_columns(ctx, columns);

    /* 先読みした空白の桁の範囲だけを進めるため、空白でない文字を読み進めない */
    if (spaces > 0)
    {
        amark_block_context_advance_columns(ctx, spaces);
    }
}

amark_slice_t amark_syntax_rest_of_line(const amark_block_context_t *ctx)
{
    amark_slice_t line = amark_block_context_get_line(ctx);
    size_t offset = amark_block_context_get_offset(ctx);

    if (offset >= line.len)
    {
        return amark_slice_make(NULL, 0);
    }

    return amark_slice_make(line.data + offset, line.len - offset);
}
