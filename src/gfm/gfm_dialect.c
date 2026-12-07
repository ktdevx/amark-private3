/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * GFM 方言プリセット: 規則の生成関数の表と方言の生成。構文のロジックを持たず、規則の公開 API（amark/syntax.h）と
 * parser-core の公開 API だけを使う（規則の層の内部ヘッダと記述子を参照しない）。CommonMark 方言プリセット
 * （amark/cmark.h）には依存せず、CommonMark の 17 規則を同じ順で自分の表に持つ。可変のグローバル状態を持たない。
 */
#include <amark/dialect.h>
#include <amark/error.h>
#include <amark/extension.h>
#include <amark/gfm.h>
#include <amark/syntax.h>

#include <stddef.h>

typedef amark_error_t (*gfm_rule_create_fn_t)(amark_extension_t **ext);

/* プリセットが含む規則の生成関数（この順に方言へ追加する） */
static const gfm_rule_create_fn_t gfm_rules[] = {
    /* CommonMark の 17 規則（amark_cmark_dialect_create と同じ順） */
    amark_syntax_thematic_break_create,
    amark_syntax_atx_heading_create,
    amark_syntax_setext_heading_create,
    amark_syntax_indented_code_create,
    amark_syntax_fenced_code_create,
    amark_syntax_html_block_create,
    amark_syntax_link_reference_definition_create,
    amark_syntax_block_quote_create,
    amark_syntax_list_create,
    amark_syntax_backslash_escape_create,
    amark_syntax_entity_create,
    amark_syntax_code_span_create,
    amark_syntax_emphasis_create,
    amark_syntax_link_create,
    amark_syntax_autolink_create,
    amark_syntax_html_inline_create,
    amark_syntax_line_break_create,
    /* GFM の 6 規則（設計の順） */
    amark_syntax_table_create,
    amark_syntax_task_list_item_create,
    amark_syntax_strikethrough_create,
    amark_syntax_extended_autolink_create,
    amark_syntax_tagfilter_create,
    amark_syntax_strong_merge_create,
};

#define GFM_RULE_COUNT (sizeof(gfm_rules) / sizeof(gfm_rules[0]))

const char *amark_gfm_spec_version(void)
{
    return AMARK_GFM_SPEC_VERSION;
}

const char *amark_gfm_reference_version(void)
{
    return AMARK_GFM_REFERENCE_VERSION;
}

amark_error_t amark_gfm_dialect_create(amark_dialect_t **dialect)
{
    amark_dialect_t *result = NULL;
    amark_error_t err;
    size_t i;

    if (dialect == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    err = amark_dialect_create(&result);
    if (err != AMARK_OK)
    {
        return err;
    }

    for (i = 0; i < GFM_RULE_COUNT; i++)
    {
        amark_extension_t *ext = NULL;

        err = gfm_rules[i](&ext);
        if (err != AMARK_OK)
        {
            amark_dialect_destroy(result);
            return err;
        }

        /* 追加に失敗した拡張は呼び出し側（ここ）に残るため破棄する。追加済みの拡張は方言とともに破棄される */
        err = amark_dialect_add_extension(result, ext);
        if (err != AMARK_OK)
        {
            amark_extension_destroy(ext);
            amark_dialect_destroy(result);
            return err;
        }
    }

    *dialect = result;

    return AMARK_OK;
}
