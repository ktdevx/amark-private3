/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 規則: tagfilter（GFM 0.29-gfm の 6.11 Disallowed Raw HTML (extension)）。拡張名は AMARK_SYNTAX_TAGFILTER_NAME。
 * 記述子は本ソースの静的な定数で、拡張名だけを持ち、構文・ノード種別・後処理・状態を持たない出力だけの規則である。
 * したがって方言に足しても解析結果と Markdown 出力は変わらない（要件 7.5）。方言に入っていることで、
 * amark/syntax_html.h の登録関数が生 HTML と HTML ブロックの出力を変える（要件 7.1）。
 * タグの照合 amark_syntax_tagfilter_matches は syntax_tagfilter_scan.c に置く。
 */
#include <amark/error.h>
#include <amark/extension.h>
#include <amark/slice.h>
#include <amark/syntax.h>

#include <stddef.h>

static const amark_extension_desc_t tagfilter_desc = {
    {AMARK_SYNTAX_TAGFILTER_NAME, sizeof(AMARK_SYNTAX_TAGFILTER_NAME) - 1}, /* name */
    NULL,                                                                   /* node_kinds */
    0,                                                                      /* node_kind_count */
    NULL,                                                                   /* block_syntaxes */
    0,                                                                      /* block_syntax_count */
    NULL,                                                                   /* inline_syntaxes */
    0,                                                                      /* inline_syntax_count */
    NULL,                                                                   /* paragraph_processors */
    0,                                                                      /* paragraph_processor_count */
    NULL,                                                                   /* postprocessors */
    0,                                                                      /* postprocessor_count */
    NULL,                                                                   /* state_create */
    NULL,                                                                   /* state_destroy */
    NULL                                                                    /* user_data */
};

amark_error_t amark_syntax_tagfilter_create(amark_extension_t **ext)
{
    if (ext == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    return amark_extension_create(&tagfilter_desc, ext);
}
