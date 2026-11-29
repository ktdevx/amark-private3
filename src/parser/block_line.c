/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 行カーソル: 処理中の 1 行の中の現在位置（バイト位置と桁）、タブの部分消費、最初の空白でない位置と
 * 字下げ（遅延計算）、空行の判定（現在の位置から行末までがスペースとタブだけ、4.1）、行の残りの取り出し。
 *
 * 桁はタブ以外の文字（コードポイント）ごとに 1 つ進み（UTF-8 の継続バイトは桁を進めない）、タブは次の
 * 4 の倍数の桁へ進む（3.6）。部分消費中は column + partial_tab が次のタブ位置なので、タブの残りの幅は
 * 部分消費の有無にかかわらず「4 - column % 4」で求まる。
 */
#include "parser/parser_internal.h"

#include <stddef.h>
#include <stdint.h>

/* タブ位置の間隔（桁） */
#define AMARK_BLOCK_LINE_TAB_STOP 4u

/* 桁 column にあるタブが進める桁数（部分消費中なら未消費の桁数） */
static size_t amark_block_line_tab_width(size_t column)
{
    return AMARK_BLOCK_LINE_TAB_STOP - (column % AMARK_BLOCK_LINE_TAB_STOP);
}

/* UTF-8 の継続バイト（10xxxxxx）なら true */
static bool amark_block_line_is_continuation(char c)
{
    return (((unsigned char)c) & 0xC0u) == 0x80u;
}

/* 現在の位置から最初の空白でない位置とその桁を計算する（計算済みなら何もしない） */
static void amark_block_line_compute_nonspace(amark_block_line_t *line)
{
    size_t i = line->offset;
    size_t column = line->column;

    if (line->nonspace_valid)
    {
        return;
    }

    while (i < line->text.len)
    {
        char c = line->text.data[i];

        if (c == ' ')
        {
            column++;
        }
        else if (c == '\t')
        {
            column += amark_block_line_tab_width(column);
        }
        else
        {
            break;
        }

        i++;
    }

    line->first_nonspace = i;
    line->nonspace_column = column;
    line->nonspace_valid = true;
}

/*
 * 位置が変わった後に呼ぶ。最初の空白でない位置を越えて進んだら計算結果を捨てる。手前（空白の上）に
 * とどまる間は、最初の空白でない位置とその桁（行頭からの絶対値）は変わらない
 */
static void amark_block_line_moved(amark_block_line_t *line)
{
    if (line->nonspace_valid && (line->offset > line->first_nonspace))
    {
        line->nonspace_valid = false;
    }
}

void amark_block_line_set(amark_block_line_t *line, amark_slice_t text)
{
    line->text = text;
    line->offset = 0;
    line->column = 0;
    line->partial_tab = 0;
    line->nonspace_valid = false;
    line->first_nonspace = 0;
    line->nonspace_column = 0;
}

size_t amark_block_line_first_nonspace(amark_block_line_t *line)
{
    amark_block_line_compute_nonspace(line);

    return line->first_nonspace;
}

size_t amark_block_line_indent(amark_block_line_t *line)
{
    amark_block_line_compute_nonspace(line);

    return line->nonspace_column - line->column;
}

bool amark_block_line_is_blank(amark_block_line_t *line)
{
    amark_block_line_compute_nonspace(line);

    return line->first_nonspace == line->text.len;
}

int amark_block_line_peek(const amark_block_line_t *line)
{
    if (line->offset >= line->text.len)
    {
        return -1;
    }

    return (int)(unsigned char)line->text.data[line->offset];
}

void amark_block_line_advance(amark_block_line_t *line, size_t bytes)
{
    while ((bytes > 0) && (line->offset < line->text.len))
    {
        char c = line->text.data[line->offset];

        if (c == '\t')
        {
            line->column += amark_block_line_tab_width(line->column);
        }
        else if (!amark_block_line_is_continuation(c))
        {
            line->column++;
        }

        line->partial_tab = 0;
        line->offset++;
        bytes--;
    }

    amark_block_line_moved(line);
}

void amark_block_line_advance_columns(amark_block_line_t *line, size_t columns)
{
    while ((columns > 0) && (line->offset < line->text.len))
    {
        char c = line->text.data[line->offset];

        if (c == '\t')
        {
            size_t width = amark_block_line_tab_width(line->column);

            if (width > columns)
            {
                /* タブの途中で止まる: 位置はタブに置いたまま、未消費の桁を記録する */
                line->column += columns;
                line->partial_tab = width - columns;
                columns = 0;
            }
            else
            {
                line->column += width;
                line->partial_tab = 0;
                line->offset++;
                columns -= width;
            }
        }
        else
        {
            /* 1 文字（多バイト文字は継続バイトまで）を 1 桁として進める */
            line->offset++;
            while ((line->offset < line->text.len) && amark_block_line_is_continuation(line->text.data[line->offset]))
            {
                line->offset++;
            }

            line->column++;
            columns--;
        }
    }

    amark_block_line_moved(line);
}

void amark_block_line_skip_to_nonspace(amark_block_line_t *line)
{
    amark_block_line_compute_nonspace(line);

    line->offset = line->first_nonspace;
    line->column = line->nonspace_column;
    line->partial_tab = 0;
}

amark_slice_t amark_block_line_rest(const amark_block_line_t *line)
{
    if (line->offset == 0)
    {
        return line->text; /* data が NULL の空行で NULL にオフセットを足さない */
    }

    return amark_slice_make(line->text.data + line->offset, line->text.len - line->offset);
}

amark_error_t amark_block_line_append_rest(const amark_block_line_t *line, amark_buffer_t *out)
{
    amark_slice_t rest = amark_block_line_rest(line);
    size_t i;
    amark_error_t err;

    if (line->partial_tab == 0)
    {
        return amark_buffer_append_slice(out, rest);
    }

    /* 部分消費中: rest の先頭はタブ。未消費の桁（1〜3）をスペースで補い、タブの次から続ける */
    if (rest.len - 1 > SIZE_MAX - line->partial_tab)
    {
        return AMARK_ERROR_OVERFLOW;
    }

    err = amark_buffer_reserve(out, line->partial_tab + (rest.len - 1));
    if (err != AMARK_OK)
    {
        return err;
    }

    for (i = 0; i < line->partial_tab; i++)
    {
        (void)amark_buffer_append_char(out, ' ');
    }

    (void)amark_buffer_append(out, rest.data + 1, rest.len - 1);

    return AMARK_OK;
}
