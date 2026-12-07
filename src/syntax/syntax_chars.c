/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 規則の層の共有部品 CharClass: ASCII 句読点の判定、内容の位置の直前・直後の文字の復号、デリミタの並びの
 * flanking の判定、大文字小文字の畳み込み。Unicode の句読点・空白の判定は共有モジュール
 * base/unicode_class.h に委ね、ここでは定義しない。前後の文字は foundation の amark_utf8_decode /
 * amark_utf8_decode_previous で復号し、独自の後方の復号を持たない（入力は parser-core が正規化した妥当な
 * UTF-8）。内容の先頭と末尾は CommonMark の規則どおり行末（'\n'）として扱う。
 */
#include "syntax/syntax_internal.h"

#include <amark/error.h>
#include <amark/slice.h>
#include <amark/utf8.h>

bool amark_syntax_is_ascii_punctuation(uint32_t c)
{
    return (c < 0x80u) && amark_unicode_is_punctuation(c);
}

uint32_t amark_syntax_char_before(amark_slice_t text, size_t offset)
{
    uint32_t cp;
    size_t consumed;

    if ((offset == 0) || (offset > text.len))
    {
        return '\n';
    }

    /* 不正な並びでも cp は U+FFFD になる（妥当な入力では起きない） */
    (void)amark_utf8_decode_previous(text, offset, &cp, &consumed);
    return cp;
}

uint32_t amark_syntax_char_at(amark_slice_t text, size_t offset)
{
    uint32_t cp;
    size_t consumed;

    if (offset >= text.len)
    {
        return '\n';
    }

    /* 不正な並びでも cp は U+FFFD になる（妥当な入力では起きない） */
    (void)amark_utf8_decode(amark_slice_make(text.data + offset, text.len - offset), &cp, &consumed);
    return cp;
}

void amark_syntax_flanking(amark_slice_t text, size_t offset, size_t run_len, bool *left, bool *right,
                           bool *before_punct, bool *after_punct)
{
    uint32_t before = amark_syntax_char_before(text, offset);
    uint32_t after = amark_syntax_char_at(text, offset + run_len);
    bool b_space = amark_unicode_is_whitespace(before);
    bool b_punct = amark_unicode_is_punctuation(before);
    bool a_space = amark_unicode_is_whitespace(after);
    bool a_punct = amark_unicode_is_punctuation(after);

    if (left != NULL)
    {
        *left = !a_space && (!a_punct || b_space || b_punct);
    }

    if (right != NULL)
    {
        *right = !b_space && (!b_punct || a_space || a_punct);
    }

    if (before_punct != NULL)
    {
        *before_punct = b_punct;
    }

    if (after_punct != NULL)
    {
        *after_punct = a_punct;
    }
}

size_t amark_syntax_case_fold(uint32_t c, uint32_t folded[AMARK_SYNTAX_CASE_FOLD_MAX])
{
    size_t low = 0;
    size_t high = amark_syntax_case_fold_count;

    while (low < high)
    {
        size_t mid = low + ((high - low) / 2u);
        const amark_syntax_case_fold_entry_t *entry = &amark_syntax_case_folds[mid];

        if (c < entry->from)
        {
            high = mid;
        }
        else if (c > entry->from)
        {
            low = mid + 1u;
        }
        else
        {
            size_t i;

            for (i = 0; i < entry->count; i++)
            {
                folded[i] = entry->to[i];
            }

            return entry->count;
        }
    }

    folded[0] = c;
    return 1;
}
