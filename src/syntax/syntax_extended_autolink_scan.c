/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 規則の層の共有部品 AutolinkScan: gfm の拡張オートリンクを始められる位置の判定、`www.` とスキーム付きの URL の
 * 走査（valid domain と extended autolink path validation）、`@` の左右を読むメールアドレスの走査。規則は
 * syntax_internal.h の AutolinkScan の節のとおり。
 *
 * どの関数も確保せず、読んだ範囲の長さに比例する時間で動く。URL の括弧は候補を読むときに 1 回だけ数え、末尾の
 * `)` を除くたびに `)` の数を減らす（数え直さない）。末尾の `&` と英数字と `;` の並びを探す後ろ向きの読みは、
 * 成立すれば読んだ文字をすべて除き、成立しなければ除去を終えるので、除去全体でも候補の長さに比例する。
 */
#include "syntax/syntax_internal.h"

#include <amark/error.h>
#include <amark/slice.h>
#include <amark/utf8.h>

#include "base/unicode_class.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ドメインの `.`（`www.` の `.` を含む）がこの数より多ければ、最後の 2 区間の `_` を許す（cmark-gfm と同じ対策） */
#define AUTOLINK_UNDERSCORE_DOT_LIMIT 10u

/* GFM 仕様の whitespace character（スペース、タブ、LF、VT、FF、CR）なら真 */
static bool autolink_is_space(char c)
{
    return (c == ' ') || (c == '\t') || (c == '\n') || (c == '\v') || (c == '\f') || (c == '\r');
}

/* ASCII の英数字なら真 */
static bool autolink_is_alnum(char c)
{
    return ((c >= '0') && (c <= '9')) || ((c >= 'a') && (c <= 'z')) || ((c >= 'A') && (c <= 'Z'));
}

/*
 * text の pos に区間の文字があればそのバイト数、なければ 0 を返す。区間の文字は ASCII の英数字、`_`、`-` と、
 * ascii_only が偽なら Unicode の空白でも句読点でもない ASCII でない文字（不正な UTF-8 の並びは区間の文字ではない）
 */
static size_t autolink_segment_char_len(amark_slice_t text, size_t pos, bool ascii_only)
{
    unsigned char c;
    uint32_t cp = 0;
    size_t consumed = 0;

    if (pos >= text.len)
    {
        return 0;
    }

    c = (unsigned char)text.data[pos];
    if (c < 0x80u)
    {
        return (autolink_is_alnum((char)c) || (c == '_') || (c == '-')) ? 1u : 0u;
    }

    if (ascii_only ||
        (amark_utf8_decode(amark_slice_make(text.data + pos, text.len - pos), &cp, &consumed) != AMARK_OK) ||
        amark_unicode_is_whitespace(cp) || amark_unicode_is_punctuation(cp))
    {
        return 0;
    }

    return consumed;
}

/* ASCII の英字を小文字にする */
static char autolink_to_lower(char c)
{
    return ((c >= 'A') && (c <= 'Z')) ? (char)(c - 'A' + 'a') : c;
}

/* text の offset から prefix（小文字）が大文字小文字を区別せずに続くなら真 */
static bool autolink_has_prefix_ci(amark_slice_t text, size_t offset, const char *prefix, size_t len)
{
    size_t i;

    if ((text.len - offset) < len)
    {
        return false;
    }

    for (i = 0; i < len; i++)
    {
        if (autolink_to_lower(text.data[offset + i]) != prefix[i])
        {
            return false;
        }
    }

    return true;
}

/* ドメインの区間を読んだ結果 */
typedef struct autolink_domain
{
    size_t end;               /* 最後の区間の終わり */
    size_t dots;              /* 区間を区切った `.` の数 */
    bool last_has_underscore; /* 最後の区間が `_` を含む */
    bool prev_has_underscore; /* 最後から 2 番目の区間が `_` を含む（区間が 1 個なら偽） */
} autolink_domain_t;

/*
 * pos から「1 個以上の区間の文字の区間」を `.` で区切った並びを読む。`.` は直後が区間の文字のときだけ読む（末尾の
 * `.` や `..` の手前で終わる）。区間の文字は autolink_segment_char_len のとおり。最初の区間が空なら偽
 */
static bool autolink_scan_segments(amark_slice_t text, size_t pos, bool ascii_only, autolink_domain_t *domain)
{
    bool underscore = false;
    bool prev_underscore = false;
    size_t dots = 0;
    size_t start = pos;

    for (;;)
    {
        for (;;)
        {
            size_t len = autolink_segment_char_len(text, pos, ascii_only);

            if (len == 0)
            {
                break;
            }

            underscore = underscore || (text.data[pos] == '_');
            pos += len;
        }

        if (pos == start)
        {
            return false;
        }

        if ((pos < text.len) && (text.data[pos] == '.') && (autolink_segment_char_len(text, pos + 1, ascii_only) > 0))
        {
            prev_underscore = underscore;
            underscore = false;
            dots++;
            pos++;
            continue;
        }

        break;
    }

    domain->end = pos;
    domain->dots = dots;
    domain->last_has_underscore = underscore;
    domain->prev_has_underscore = prev_underscore;
    return true;
}

/* 末尾で除く句読点（`?!.,:*_~`）なら真 */
static bool autolink_is_trailing_punctuation(char c)
{
    return (c == '?') || (c == '!') || (c == '.') || (c == ',') || (c == ':') || (c == '*') || (c == '_') || (c == '~');
}

/*
 * [floor, end) の候補の末尾（end - 1 が `;`）が `&`、1 個以上の英数字、`;` の並びなら、その `&` の位置を返す。
 * そうでなければ end を返す。floor より前は読まない
 */
static size_t autolink_entity_like_start(amark_slice_t text, size_t floor, size_t end)
{
    size_t pos = end - 1;

    while ((pos > floor) && autolink_is_alnum(text.data[pos - 1]))
    {
        pos--;
    }

    if ((pos < end - 1) && (pos > floor) && (text.data[pos - 1] == '&'))
    {
        return pos - 1;
    }

    return end;
}

/*
 * 候補 [floor, end) の末尾を、変化がなくなるまで除く。opening と closing は候補全体の `(` と `)` の数。
 * floor より前は除かない。除いた後の終わりを返す
 */
static size_t autolink_trim_trailing(amark_slice_t text, size_t floor, size_t end, size_t opening, size_t closing)
{
    while (end > floor)
    {
        char c = text.data[end - 1];

        if (autolink_is_trailing_punctuation(c))
        {
            end--;
        }
        else if (c == ')')
        {
            if (closing <= opening)
            {
                break;
            }

            closing--;
            end--;
        }
        else if (c == ';')
        {
            size_t start = autolink_entity_like_start(text, floor, end);

            if (start == end)
            {
                break;
            }

            end = start;
        }
        else
        {
            break;
        }
    }

    return end;
}

bool amark_syntax_autolink_can_start(amark_slice_t text, size_t offset)
{
    char c;

    if (offset > text.len)
    {
        return false;
    }

    if (offset == 0)
    {
        return true;
    }

    c = text.data[offset - 1];
    return autolink_is_space(c) || (c == '*') || (c == '_') || (c == '~') || (c == '(');
}

size_t amark_syntax_scan_extended_url(amark_slice_t text, size_t offset, bool *is_www)
{
    autolink_domain_t domain;
    size_t domain_start;
    size_t prefix_end;
    size_t trim_floor;
    size_t end;
    size_t opening = 0;
    size_t closing = 0;
    bool www = false;

    if (is_www != NULL)
    {
        *is_www = false;
    }

    if (offset >= text.len)
    {
        return 0;
    }

    /* 接頭辞。`www.` は小文字だけで、ドメインは `www` の区間から読む */
    if (((text.len - offset) >= 4) && (text.data[offset] == 'w') && (text.data[offset + 1] == 'w') &&
        (text.data[offset + 2] == 'w') && (text.data[offset + 3] == '.'))
    {
        www = true;
        domain_start = offset;
        prefix_end = offset + 4;
    }
    else if (autolink_has_prefix_ci(text, offset, "http://", 7))
    {
        domain_start = offset + 7;
        prefix_end = domain_start;
    }
    else if (autolink_has_prefix_ci(text, offset, "https://", 8))
    {
        domain_start = offset + 8;
        prefix_end = domain_start;
    }
    else if (autolink_has_prefix_ci(text, offset, "ftp://", 6))
    {
        domain_start = offset + 6;
        prefix_end = domain_start;
    }
    else
    {
        return 0;
    }

    /*
     * valid domain: `.` が 1 個以上で、最後の 2 区間に `_` を含まない。ただし `.` が AUTOLINK_UNDERSCORE_DOT_LIMIT
     * より多ければ `_` を許す（`_` は始められる位置を作る文字でもあるので、常に禁じると `www._` の繰り返しで開始
     * 位置ごとにドメインを末尾まで読み直し、呼び出し側が入力長の 2 乗の時間になる）
     */
    if (!autolink_scan_segments(text, domain_start, false, &domain) || (domain.dots == 0))
    {
        return 0;
    }

    if ((domain.last_has_underscore || domain.prev_has_underscore) && (domain.dots <= AUTOLINK_UNDERSCORE_DOT_LIMIT))
    {
        return 0;
    }

    /* 空白でも `<` でもない文字を読み、括弧を 1 回だけ数える（ドメインは括弧を含まない） */
    end = domain.end;
    while ((end < text.len) && !autolink_is_space(text.data[end]) && (text.data[end] != '<'))
    {
        if (text.data[end] == '(')
        {
            opening++;
        }
        else if (text.data[end] == ')')
        {
            closing++;
        }

        end++;
    }

    /*
     * 末尾の除去は接頭辞の後の最初の文字の直後までに留める。ドメインは `_` で終わりうる（`_` を許した場合）ので、
     * その `_` は除けるようにする。それ以外ではドメインの末尾の文字は除去の対象にならない
     */
    trim_floor = prefix_end + autolink_segment_char_len(text, prefix_end, false);
    end = autolink_trim_trailing(text, trim_floor, end, opening, closing);

    if (is_www != NULL)
    {
        *is_www = www;
    }

    return end;
}

bool amark_syntax_scan_extended_email(amark_slice_t text, size_t at, size_t lower_bound, size_t *start, size_t *end)
{
    autolink_domain_t domain;
    size_t left = at;
    char last;

    if ((at >= text.len) || (text.data[at] != '@') || (lower_bound > at))
    {
        return false;
    }

    /* 左: 英数字と `.-_+` を lower_bound まで */
    while (left > lower_bound)
    {
        char c = text.data[left - 1];

        if (!autolink_is_alnum(c) && (c != '.') && (c != '-') && (c != '_') && (c != '+'))
        {
            break;
        }

        left--;
    }

    if (left == at)
    {
        return false;
    }

    /* 右: 区間を `.` で区切った並び。末尾の `.` は読まない。直後が `@` なら次の `@` に譲る */
    if (!autolink_scan_segments(text, at + 1, true, &domain) || (domain.dots == 0))
    {
        return false;
    }

    if ((domain.end < text.len) && (text.data[domain.end] == '@'))
    {
        return false;
    }

    last = text.data[domain.end - 1];
    if ((last == '-') || (last == '_'))
    {
        return false;
    }

    if (start != NULL)
    {
        *start = left;
    }

    if (end != NULL)
    {
        *end = domain.end;
    }

    return true;
}
