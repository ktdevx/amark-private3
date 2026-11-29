/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 行カーソル: 処理中の 1 行と、その中の現在位置。空行の判定（現在の位置から行末までがスペースとタブだけ、
 * 4.1）と行の残りの取り出しを提供する。
 */
#include "parser/parser_internal.h"

#include <stddef.h>

void amark_block_line_set(amark_block_line_t *line, amark_slice_t text)
{
    line->text = text;
    line->offset = 0;
}

bool amark_block_line_is_blank(const amark_block_line_t *line)
{
    size_t i;

    for (i = line->offset; i < line->text.len; i++)
    {
        char c = line->text.data[i];

        if ((c != ' ') && (c != '\t'))
        {
            return false;
        }
    }

    return true;
}

amark_slice_t amark_block_line_rest(const amark_block_line_t *line)
{
    if (line->offset == 0)
    {
        return line->text; /* data が NULL の空行で NULL にオフセットを足さない */
    }

    return amark_slice_make(line->text.data + line->offset, line->text.len - line->offset);
}
