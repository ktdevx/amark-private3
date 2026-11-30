/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 規則の層の共有部品 LinkScan: リンクのラベルの走査と妥当性の判定と正規化、リンクの宛先と title の走査
 * （CommonMark 0.31.2 の 6.3 Links の link label、link destination、link title）。リンク参照定義
 * （syntax_link_reference_definition.c）とリンク（syntax_link.c）が共有する。
 * - エスケープは `\` と続く ASCII 句読点の 2 バイトとして読み飛ばす（解決は amark_syntax_unescape が行う）
 * - ラベルの走査は内容が AMARK_SYNTAX_MAX_LABEL_LENGTH 文字を超えた時点で打ち切り（要件 5.8、9.1）、
 *   宛先の括弧は AMARK_SYNTAX_MAX_PAREN_DEPTH 段を超えたら不成立とする（要件 9.5）
 * - どの走査も開始位置から読み進めた分に比例する仕事で終わる
 */
#include "syntax/syntax_internal.h"

#include <amark/buffer.h>
#include <amark/error.h>
#include <amark/slice.h>
#include <amark/utf8.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* text の位置 i が `\` で、続くバイトが ASCII 句読点（エスケープ）なら真 */
static bool link_is_escape(amark_slice_t text, size_t i)
{
    return (text.data[i] == '\\') && ((i + 1u) < text.len) &&
           amark_syntax_is_ascii_punctuation((unsigned char)text.data[i + 1u]);
}

/* 行末（LF、CR）のバイトなら真 */
static bool link_is_line_ending(char c)
{
    return (c == '\n') || (c == '\r');
}

/* ラベルの空白（スペース、タブ、行末）のバイトなら真 */
static bool link_is_label_space(char c)
{
    return (c == ' ') || (c == '\t') || link_is_line_ending(c);
}

/* UTF-8 の継続バイト（10xxxxxx）でなければ真（文字の先頭として数える） */
static bool link_starts_char(char c)
{
    return (((unsigned char)c) & 0xC0u) != 0x80u;
}

size_t amark_syntax_scan_link_label(amark_slice_t text, size_t offset)
{
    size_t i;
    size_t chars = 0;

    if ((text.data == NULL) || (offset >= text.len) || (text.data[offset] != '['))
    {
        return 0;
    }

    i = offset + 1u;
    while (i < text.len)
    {
        char c = text.data[i];

        if (c == ']')
        {
            return (i + 1u) - offset;
        }

        if (c == '[')
        {
            return 0;
        }

        if (link_is_escape(text, i))
        {
            chars += 2u;
            i += 2u;
        }
        else
        {
            if (link_starts_char(c))
            {
                chars++;
            }

            i++;
        }

        /* 内容が上限を超えたら閉じを探さずに打ち切る */
        if (chars > AMARK_SYNTAX_MAX_LABEL_LENGTH)
        {
            return 0;
        }
    }

    return 0;
}

bool amark_syntax_is_valid_label(amark_slice_t label)
{
    size_t i = 0;
    size_t chars = 0;
    bool has_content = false;

    if ((label.len > 0) && (label.data == NULL))
    {
        return false;
    }

    while (i < label.len)
    {
        char c = label.data[i];

        if ((c == '[') || (c == ']'))
        {
            return false;
        }

        if (link_is_escape(label, i))
        {
            has_content = true;
            chars += 2u;
            i += 2u;
        }
        else
        {
            if (!link_is_label_space(c))
            {
                has_content = true;
            }

            if (link_starts_char(c))
            {
                chars++;
            }

            i++;
        }

        if (chars > AMARK_SYNTAX_MAX_LABEL_LENGTH)
        {
            return false;
        }
    }

    return has_content;
}

amark_error_t amark_syntax_normalize_label(amark_slice_t label, amark_buffer_t *out)
{
    size_t original_len;
    size_t i = 0;
    bool started = false;
    bool pending_space = false;
    amark_error_t error = AMARK_OK;

    if ((out == NULL) || ((label.len > 0) && (label.data == NULL)))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    original_len = out->len;

    while ((i < label.len) && (error == AMARK_OK))
    {
        uint32_t cp;
        size_t consumed;
        uint32_t folded[AMARK_SYNTAX_CASE_FOLD_MAX];
        size_t count;
        size_t k;

        /* 空白の並びは、前後に空白でない文字があるときだけ 1 個のスペースにする */
        if (link_is_label_space(label.data[i]))
        {
            pending_space = started;
            i++;
            continue;
        }

        if (pending_space)
        {
            error = amark_buffer_append_char(out, ' ');
            pending_space = false;
            if (error != AMARK_OK)
            {
                break;
            }
        }

        /* 不正な並びでも cp は U+FFFD、consumed は 1 以上になる（妥当な入力では起きない） */
        (void)amark_utf8_decode(amark_slice_make(label.data + i, label.len - i), &cp, &consumed);
        count = amark_syntax_case_fold(cp, folded);
        for (k = 0; (k < count) && (error == AMARK_OK); k++)
        {
            error = amark_buffer_append_codepoint(out, folded[k]);
        }

        started = true;
        i += consumed;
    }

    if (error != AMARK_OK)
    {
        /* 途中までの出力を残さない（長さを縮めるだけなので失敗しない） */
        (void)amark_buffer_truncate(out, original_len);
    }

    return error;
}

/* 山括弧の形の宛先を offset（'<'）から走査する */
static bool link_scan_bracketed_destination(amark_slice_t text, size_t offset, size_t *end, amark_slice_t *raw)
{
    size_t i = offset + 1u;

    while (i < text.len)
    {
        char c = text.data[i];

        if (link_is_escape(text, i))
        {
            i += 2u;
            continue;
        }

        if (c == '>')
        {
            *end = i + 1u;
            *raw = amark_slice_make(text.data + offset + 1u, i - (offset + 1u));
            return true;
        }

        if ((c == '<') || link_is_line_ending(c))
        {
            return false;
        }

        i++;
    }

    return false;
}

/* 括弧の釣り合う形の宛先を offset から走査する */
static bool link_scan_plain_destination(amark_slice_t text, size_t offset, size_t *end, amark_slice_t *raw)
{
    size_t i = offset;
    size_t depth = 0;

    while (i < text.len)
    {
        unsigned char c = (unsigned char)text.data[i];

        if (link_is_escape(text, i))
        {
            i += 2u;
            continue;
        }

        if (c == '(')
        {
            depth++;
            if (depth > AMARK_SYNTAX_MAX_PAREN_DEPTH)
            {
                return false;
            }
        }
        else if (c == ')')
        {
            if (depth == 0)
            {
                break;
            }

            depth--;
        }
        else if ((c <= 0x20u) || (c == 0x7Fu))
        {
            /* ASCII の制御文字とスペースで終わる */
            break;
        }

        i++;
    }

    if ((i == offset) || (depth != 0))
    {
        return false;
    }

    *end = i;
    *raw = amark_slice_make(text.data + offset, i - offset);
    return true;
}

bool amark_syntax_scan_link_destination(amark_slice_t text, size_t offset, size_t *end, amark_slice_t *raw,
                                        bool *bracketed)
{
    size_t scanned_end;
    amark_slice_t scanned_raw;

    if ((end == NULL) || (raw == NULL) || (bracketed == NULL) || (text.data == NULL) || (offset >= text.len))
    {
        return false;
    }

    if (text.data[offset] == '<')
    {
        if (!link_scan_bracketed_destination(text, offset, &scanned_end, &scanned_raw))
        {
            return false;
        }

        *bracketed = true;
    }
    else
    {
        if (!link_scan_plain_destination(text, offset, &scanned_end, &scanned_raw))
        {
            return false;
        }

        *bracketed = false;
    }

    *end = scanned_end;
    *raw = scanned_raw;
    return true;
}

bool amark_syntax_scan_link_title(amark_slice_t text, size_t offset, size_t *end, amark_slice_t *raw)
{
    char open;
    char close;
    size_t i;

    if ((end == NULL) || (raw == NULL) || (text.data == NULL) || (offset >= text.len))
    {
        return false;
    }

    open = text.data[offset];
    if ((open != '"') && (open != '\'') && (open != '('))
    {
        return false;
    }

    close = (open == '(') ? ')' : open;

    i = offset + 1u;
    while (i < text.len)
    {
        char c = text.data[i];

        if (link_is_escape(text, i))
        {
            i += 2u;
            continue;
        }

        if (c == close)
        {
            *end = i + 1u;
            *raw = amark_slice_make(text.data + offset + 1u, i - (offset + 1u));
            return true;
        }

        if ((open == '(') && (c == '('))
        {
            return false;
        }

        if (link_is_line_ending(c))
        {
            /* 行末（CR LF は 1 つ）の後がスペースとタブだけで再び行末なら空行を含む */
            if ((c == '\r') && ((i + 1u) < text.len) && (text.data[i + 1u] == '\n'))
            {
                i++;
            }

            i++;
            while ((i < text.len) && ((text.data[i] == ' ') || (text.data[i] == '\t')))
            {
                i++;
            }

            if ((i < text.len) && link_is_line_ending(text.data[i]))
            {
                return false;
            }

            continue;
        }

        i++;
    }

    return false;
}
