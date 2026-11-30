/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * Unicode 16.0.0 の句読点・空白の判定（非公開の共有モジュール UnicodeClass）。ASCII は表を引かずに判定し、
 * 0x80 以上は生成物 src/base/unicode_class_data.c の昇順の表を二分探索する（対数時間）。可変の状態を持たない。
 */
#include "base/unicode_class.h"

/* ASCII 句読点（!"#$%&'()*+,-./:;<=>?@[\]^_`{|}~）なら真。ASCII の句読点は一般カテゴリ P か S に属する */
static bool unicode_is_ascii_punctuation(uint32_t c)
{
    return ((c >= 0x21u) && (c <= 0x2Fu)) || ((c >= 0x3Au) && (c <= 0x40u)) || ((c >= 0x5Bu) && (c <= 0x60u)) ||
           ((c >= 0x7Bu) && (c <= 0x7Eu));
}

/* c を含む区間が ranges（first の昇順で重ならない count 個）にあれば真 */
static bool unicode_in_ranges(const amark_unicode_range_t *ranges, size_t count, uint32_t c)
{
    size_t low = 0;
    size_t high = count;

    while (low < high)
    {
        size_t mid = low + ((high - low) / 2u);

        if (c < ranges[mid].first)
        {
            high = mid;
        }
        else if (c > ranges[mid].last)
        {
            low = mid + 1u;
        }
        else
        {
            return true;
        }
    }

    return false;
}

/* c が chars（昇順で重複のない count 個）にあれば真 */
static bool unicode_in_chars(const uint32_t *chars, size_t count, uint32_t c)
{
    size_t low = 0;
    size_t high = count;

    while (low < high)
    {
        size_t mid = low + ((high - low) / 2u);

        if (c < chars[mid])
        {
            high = mid;
        }
        else if (c > chars[mid])
        {
            low = mid + 1u;
        }
        else
        {
            return true;
        }
    }

    return false;
}

bool amark_unicode_is_punctuation(uint32_t c)
{
    if (c < 0x80u)
    {
        return unicode_is_ascii_punctuation(c);
    }

    return unicode_in_ranges(amark_unicode_punctuation_ranges, amark_unicode_punctuation_range_count, c);
}

bool amark_unicode_is_whitespace(uint32_t c)
{
    if (c < 0x80u)
    {
        /* Zs の U+0020 と、タブ・LF・FF・CR */
        return (c == 0x20u) || (c == 0x09u) || (c == 0x0Au) || (c == 0x0Cu) || (c == 0x0Du);
    }

    return unicode_in_chars(amark_unicode_whitespace_chars, amark_unicode_whitespace_char_count, c);
}
