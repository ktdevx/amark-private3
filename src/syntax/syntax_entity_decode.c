/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 規則の層の共有部品 EntityAndEscape: 文字参照の照合と復号、バックスラッシュエスケープと文字参照の解決
 * （CommonMark 0.31.2 の 2.4 Backslash escapes と 2.5 Entity and numeric character references）。
 * - 名前付き: `&` + `[A-Za-z][A-Za-z0-9]{0,31}` + `;` を生成物の表 amark_syntax_entities から二分探索で引く
 * - 10 進: `&#` + 1〜7 桁 + `;`。16 進: `&#x` / `&#X` + 1〜6 桁 + `;`
 * - 数値の値が 0、サロゲート、0x10FFFF 超なら U+FFFD（要件 6.2）。成立しなければ出力を変えない（要件 6.3）
 * 出力は amark_utf8_encode で符号化した妥当なスカラー値と、入力のバイトの写しだけからなる（要件 11.4）。
 */
#include "syntax/syntax_internal.h"

#include <amark/buffer.h>
#include <amark/error.h>
#include <amark/slice.h>
#include <amark/utf8.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* 10 進・16 進の数値参照の最大桁数 */
#define ENTITY_MAX_DECIMAL_DIGITS 7u
#define ENTITY_MAX_HEX_DIGITS 6u

/* 置換文字 */
#define ENTITY_REPLACEMENT 0xFFFDu

/* 復号した文字（高々 2 コードポイント）の UTF-8 の最大バイト数 */
#define ENTITY_MAX_OUTPUT 8u

static bool entity_is_alpha(char c)
{
    return ((c >= 'A') && (c <= 'Z')) || ((c >= 'a') && (c <= 'z'));
}

static bool entity_is_digit(char c)
{
    return (c >= '0') && (c <= '9');
}

/* c が 16 進数の数字なら値を *value に書いて真 */
static bool entity_hex_value(char c, uint32_t *value)
{
    if (entity_is_digit(c))
    {
        *value = (uint32_t)(c - '0');
        return true;
    }

    if ((c >= 'a') && (c <= 'f'))
    {
        *value = (uint32_t)(c - 'a') + 10u;
        return true;
    }

    if ((c >= 'A') && (c <= 'F'))
    {
        *value = (uint32_t)(c - 'A') + 10u;
        return true;
    }

    return false;
}

/* 名前 name（長さ len）を表から二分探索で引く。なければ NULL */
static const amark_syntax_entity_t *entity_lookup(const char *name, size_t len)
{
    size_t low = 0;
    size_t high = amark_syntax_entity_count;

    while (low < high)
    {
        size_t mid = low + ((high - low) / 2u);
        const amark_syntax_entity_t *entity = &amark_syntax_entities[mid];
        size_t common = (entity->name_len < len) ? entity->name_len : len;
        int order = memcmp(entity->name, name, common);

        if (order == 0)
        {
            if (entity->name_len == len)
            {
                return entity;
            }

            order = (entity->name_len < len) ? -1 : 1;
        }

        if (order < 0)
        {
            low = mid + 1u;
        }
        else
        {
            high = mid;
        }
    }

    return NULL;
}

/* cp（妥当なスカラー値）を UTF-8 で dst に符号化し、書いたバイト数を *len に加える */
static void entity_encode(uint32_t cp, char *dst, size_t *len)
{
    size_t written = 0;

    /* cp は表の値か、範囲を確かめた数値なので符号化は失敗しない */
    if (amark_utf8_encode(cp, dst + *len, &written) == AMARK_OK)
    {
        *len += written;
    }
}

/*
 * p（'&' の次）から end までで名前付き参照を照合する。成立すれば復号した文字を dst に書いて *dst_len に
 * 長さを、参照の '&' の後のバイト数を戻り値に返す。不成立なら 0
 */
static size_t entity_match_named(const char *p, const char *end, char *dst, size_t *dst_len)
{
    size_t avail = (size_t)(end - p);
    size_t len = 0;
    const amark_syntax_entity_t *entity;

    if ((avail == 0) || !entity_is_alpha(p[0]))
    {
        return 0;
    }

    while ((len < avail) && (len < AMARK_SYNTAX_ENTITY_MAX_NAME) &&
           (entity_is_alpha(p[len]) || entity_is_digit(p[len])))
    {
        len++;
    }

    if ((len >= avail) || (p[len] != ';'))
    {
        return 0;
    }

    entity = entity_lookup(p, len);
    if (entity == NULL)
    {
        return 0;
    }

    entity_encode(entity->code_points[0], dst, dst_len);
    if (entity->code_points[1] != 0)
    {
        entity_encode(entity->code_points[1], dst, dst_len);
    }

    return len + 1u;
}

/*
 * p（'&#' の次）から end までで数値参照を照合する。成立すれば復号した文字を dst に書いて *dst_len に長さを、
 * '&#' の後のバイト数を戻り値に返す。不成立なら 0
 */
static size_t entity_match_numeric(const char *p, const char *end, char *dst, size_t *dst_len)
{
    size_t avail = (size_t)(end - p);
    size_t pos = 0;
    size_t digits = 0;
    size_t max_digits = ENTITY_MAX_DECIMAL_DIGITS;
    uint32_t base = 10u;
    uint32_t value = 0;

    if ((avail > 0) && ((p[0] == 'x') || (p[0] == 'X')))
    {
        base = 16u;
        max_digits = ENTITY_MAX_HEX_DIGITS;
        pos = 1;
    }

    /* 最大桁数を超えた数字が続けば不成立（値は 0xFFFFFF / 9999999 以下なので uint32_t に収まる） */
    while ((pos < avail) && (digits <= max_digits))
    {
        uint32_t digit = 0;

        if (base == 16u)
        {
            if (!entity_hex_value(p[pos], &digit))
            {
                break;
            }
        }
        else
        {
            if (!entity_is_digit(p[pos]))
            {
                break;
            }
            digit = (uint32_t)(p[pos] - '0');
        }

        if (digits < max_digits)
        {
            value = (value * base) + digit;
        }
        digits++;
        pos++;
    }

    if ((digits == 0) || (digits > max_digits) || (pos >= avail) || (p[pos] != ';'))
    {
        return 0;
    }

    if ((value == 0) || ((value >= 0xD800u) && (value <= 0xDFFFu)) || (value > 0x10FFFFu))
    {
        value = ENTITY_REPLACEMENT;
    }

    entity_encode(value, dst, dst_len);

    return pos + 1u;
}

/* text の offset（'&'）からの文字参照を照合し、成立すれば dst に復号して長さを返す。不成立なら 0 */
static size_t entity_match(amark_slice_t text, size_t offset, char dst[ENTITY_MAX_OUTPUT], size_t *dst_len)
{
    const char *p = text.data + offset;
    const char *end = text.data + text.len;
    size_t matched;

    *dst_len = 0;

    if (((size_t)(end - p) < 2u) || (p[0] != '&'))
    {
        return 0;
    }

    if (p[1] == '#')
    {
        matched = entity_match_numeric(p + 2, end, dst, dst_len);
        return (matched == 0) ? 0 : (matched + 2u);
    }

    matched = entity_match_named(p + 1, end, dst, dst_len);
    return (matched == 0) ? 0 : (matched + 1u);
}

amark_error_t amark_syntax_decode_entity(amark_slice_t text, size_t offset, amark_buffer_t *out, size_t *consumed)
{
    char decoded[ENTITY_MAX_OUTPUT];
    size_t decoded_len = 0;
    size_t matched;
    amark_error_t error;

    if ((out == NULL) || (consumed == NULL) || (offset > text.len) || ((text.len > 0) && (text.data == NULL)))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    *consumed = 0;

    matched = entity_match(text, offset, decoded, &decoded_len);
    if (matched == 0)
    {
        return AMARK_OK;
    }

    /* 1 回の追記で書き、失敗すれば out を変えない */
    error = amark_buffer_append(out, decoded, decoded_len);
    if (error != AMARK_OK)
    {
        return error;
    }

    *consumed = matched;

    return AMARK_OK;
}

/* text の [start, end) をそのまま out に追記する（0 バイトなら何もしない） */
static amark_error_t entity_copy(amark_slice_t text, size_t start, size_t end, amark_buffer_t *out)
{
    if (start == end)
    {
        return AMARK_OK;
    }

    return amark_buffer_append(out, text.data + start, end - start);
}

amark_error_t amark_syntax_unescape(amark_slice_t text, amark_buffer_t *out)
{
    size_t run_start = 0;
    size_t i = 0;
    amark_error_t error;

    if ((out == NULL) || ((text.len > 0) && (text.data == NULL)))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    while (i < text.len)
    {
        char c = text.data[i];
        size_t consumed = 0;

        if ((c == '\\') && ((i + 1u) < text.len) && amark_syntax_is_ascii_punctuation((unsigned char)text.data[i + 1u]))
        {
            /* `\` を除き、続く句読点を写しの始まりにする（句読点は参照を始めない） */
            error = entity_copy(text, run_start, i, out);
            if (error != AMARK_OK)
            {
                return error;
            }

            run_start = i + 1u;
            i += 2u;
            continue;
        }

        if (c == '&')
        {
            /* 写しの途中までを先に書いてから参照を復号する */
            error = entity_copy(text, run_start, i, out);
            if (error != AMARK_OK)
            {
                return error;
            }

            run_start = i;

            error = amark_syntax_decode_entity(text, i, out, &consumed);
            if (error != AMARK_OK)
            {
                return error;
            }

            if (consumed > 0)
            {
                i += consumed;
                run_start = i;
                continue;
            }
        }

        i++;
    }

    return entity_copy(text, run_start, i, out);
}
