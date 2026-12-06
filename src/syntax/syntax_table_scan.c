/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 規則の層の共有部品 TableScan: gfm の表の 1 行のセル分割、区切り行の判定と列の揃えの取り出し、セルの内容の
 * `\|` の復元。分割の規則は syntax_internal.h の TableScan の節のとおり（cmark-gfm 0.29.0.gfm.14 と同じく、
 * `\` の直後の `|` は `\\|` でも区切りにならず、コードスパンの中かどうかは見ない）。分割と判定は行を先頭から
 * 1 回だけ読み、確保しない。公開 API（amark/buffer.h、amark/slice.h、amark/syntax_node.h の揃えの値）だけを使う。
 */
#include "syntax/syntax_internal.h"

#include <amark/buffer.h>
#include <amark/error.h>
#include <amark/slice.h>
#include <amark/syntax_node.h>

#include <stdbool.h>
#include <stddef.h>

/* 行の中のセルを先頭から順に取り出す走査の状態 */
typedef struct table_cursor
{
    const char *data; /* 行の先頭 */
    size_t pos;       /* 次のセルの先頭（行の枠を除いた範囲の中） */
    size_t end;       /* 行の枠を除いた範囲の終わり */
    bool done;        /* 最後のセルを取り出し済み */
} table_cursor_t;

/* GFM 仕様の whitespace character（スペース、タブ、LF、VT、FF、CR）なら真 */
static bool table_is_space(char c)
{
    return (c == ' ') || (c == '\t') || (c == '\n') || (c == '\v') || (c == '\f') || (c == '\r');
}

/* data[index] が `\` の直後でない `|` なら真（index は 0 以上で行の範囲内） */
static bool table_is_separator(const char *data, size_t index)
{
    return (data[index] == '|') && ((index == 0) || (data[index - 1] != '\\'));
}

/*
 * line の走査を始める。行の前後の空白と行の枠の `|` を除いた範囲を cursor に設定する。行が空白だけ、または
 * `|` 1 個だけならセルは 0 個（cursor->done を真にする）
 */
static void table_cursor_init(table_cursor_t *cursor, amark_slice_t line)
{
    size_t begin = 0;
    size_t end = line.len;

    while ((begin < end) && table_is_space(line.data[begin]))
    {
        begin++;
    }

    while ((end > begin) && table_is_space(line.data[end - 1]))
    {
        end--;
    }

    cursor->data = line.data;
    cursor->done = (begin == end) || ((end - begin == 1) && (line.data[begin] == '|'));

    if (!cursor->done)
    {
        /* 先頭の `|`（行の最初の文字なので `\` の直後ではない） */
        if (line.data[begin] == '|')
        {
            begin++;
        }

        /* 末尾の `|`（`\` の直後でないもの。先頭の枠として除いた `|` は数えない） */
        if ((end > begin) && table_is_separator(line.data, end - 1))
        {
            end--;
        }
    }

    cursor->pos = begin;
    cursor->end = end;
}

/* 次のセルの前後の空白を除いた範囲を span に書いて真を返す。セルが残っていなければ偽 */
static bool table_cursor_next(table_cursor_t *cursor, amark_syntax_table_cell_span_t *span)
{
    size_t start = cursor->pos;
    size_t stop = cursor->pos;

    if (cursor->done)
    {
        return false;
    }

    while ((stop < cursor->end) && !table_is_separator(cursor->data, stop))
    {
        stop++;
    }

    if (stop < cursor->end)
    {
        cursor->pos = stop + 1;
    }
    else
    {
        cursor->done = true;
    }

    while ((start < stop) && table_is_space(cursor->data[start]))
    {
        start++;
    }

    while ((stop > start) && table_is_space(cursor->data[stop - 1]))
    {
        stop--;
    }

    span->start = start;
    span->end = stop;

    return true;
}

size_t amark_syntax_table_split_row(amark_slice_t line, amark_syntax_table_cell_span_t *spans, size_t capacity)
{
    table_cursor_t cursor;
    amark_syntax_table_cell_span_t span;
    size_t count = 0;

    table_cursor_init(&cursor, line);

    while (table_cursor_next(&cursor, &span))
    {
        if ((spans != NULL) && (count < capacity))
        {
            spans[count] = span;
        }

        count++;
    }

    return count;
}

/* span が区切り行のセル（`:`? `-`+ `:`?）なら真を返し、その揃えを *alignment に書く */
static bool table_scan_marker(const char *data, amark_syntax_table_cell_span_t span, unsigned char *alignment)
{
    size_t i = span.start;
    bool left = false;
    bool right = false;
    size_t dashes = 0;

    if ((i < span.end) && (data[i] == ':'))
    {
        left = true;
        i++;
    }

    while ((i < span.end) && (data[i] == '-'))
    {
        dashes++;
        i++;
    }

    if ((i < span.end) && (data[i] == ':'))
    {
        right = true;
        i++;
    }

    if ((dashes == 0) || (i != span.end))
    {
        return false;
    }

    if (left && right)
    {
        *alignment = (unsigned char)AMARK_SYNTAX_TABLE_ALIGN_CENTER;
    }
    else if (left)
    {
        *alignment = (unsigned char)AMARK_SYNTAX_TABLE_ALIGN_LEFT;
    }
    else if (right)
    {
        *alignment = (unsigned char)AMARK_SYNTAX_TABLE_ALIGN_RIGHT;
    }
    else
    {
        *alignment = (unsigned char)AMARK_SYNTAX_TABLE_ALIGN_NONE;
    }

    return true;
}

size_t amark_syntax_table_scan_delimiter_row(amark_slice_t line, unsigned char *alignments, size_t capacity)
{
    table_cursor_t cursor;
    amark_syntax_table_cell_span_t span;
    size_t count = 0;

    table_cursor_init(&cursor, line);

    while (table_cursor_next(&cursor, &span))
    {
        unsigned char alignment;

        /* 空のセルは `-` を含まないので不成立になる */
        if (!table_scan_marker(line.data, span, &alignment))
        {
            return 0;
        }

        if ((alignments != NULL) && (count < capacity))
        {
            alignments[count] = alignment;
        }

        count++;
    }

    return count;
}

amark_error_t amark_syntax_table_unescape_cell(amark_slice_t cell, amark_buffer_t *out)
{
    size_t original;
    size_t run = 0;
    size_t i;
    amark_error_t error = AMARK_OK;

    if ((out == NULL) || ((cell.len > 0) && (cell.data == NULL)))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    original = amark_buffer_as_slice(out).len;

    /* `|` の直前の `\` を除き、その間の並びをまとめて追記する */
    for (i = 0; (i + 1 < cell.len) && (error == AMARK_OK); i++)
    {
        if ((cell.data[i] == '\\') && (cell.data[i + 1] == '|'))
        {
            error = amark_buffer_append(out, cell.data + run, i - run);
            run = i + 1;
            i++;
        }
    }

    if ((error == AMARK_OK) && (run < cell.len))
    {
        error = amark_buffer_append(out, cell.data + run, cell.len - run);
    }

    if (error != AMARK_OK)
    {
        (void)amark_buffer_truncate(out, original);
    }

    return error;
}
