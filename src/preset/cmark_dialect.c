/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * CommonMark 方言プリセット: 規則の生成関数の表、方言の生成、簡易パース。構文のロジックを持たず、規則の公開 API
 * （amark/syntax.h）と parser-core の公開 API だけを使う（規則の層の内部ヘッダと記述子を参照しない）。
 * 可変のグローバル状態を持たない。
 */
#include <amark/cmark.h>
#include <amark/dialect.h>
#include <amark/error.h>
#include <amark/extension.h>
#include <amark/node.h>
#include <amark/parser.h>
#include <amark/syntax.h>

#include <stddef.h>

typedef amark_error_t (*cmark_rule_create_fn_t)(amark_extension_t **ext);

/* プリセットが含む規則の生成関数（この順に方言へ追加する） */
static const cmark_rule_create_fn_t cmark_rules[] = {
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
};

#define CMARK_RULE_COUNT (sizeof(cmark_rules) / sizeof(cmark_rules[0]))

const char *amark_cmark_spec_version(void)
{
    return AMARK_CMARK_SPEC_VERSION;
}

amark_error_t amark_cmark_dialect_create(amark_dialect_t **dialect)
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

    for (i = 0; i < CMARK_RULE_COUNT; i++)
    {
        amark_extension_t *ext = NULL;

        err = cmark_rules[i](&ext);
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

amark_error_t amark_cmark_parse(const char *data, size_t len, const amark_parser_options_t *opts, amark_node_t **doc)
{
    amark_dialect_t *dialect = NULL;
    amark_node_t *result = NULL;
    amark_error_t err;

    if ((doc == NULL) || ((len > 0) && (data == NULL)))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    err = amark_cmark_dialect_create(&dialect);
    if (err != AMARK_OK)
    {
        return err;
    }

    /* 文書は標準種別のノードだけからなり方言を参照しないため、方言を先に破棄してよい（parser-core の C1） */
    err = amark_parser_parse(dialect, data, len, opts, &result);
    amark_dialect_destroy(dialect);
    if (err != AMARK_OK)
    {
        return err;
    }

    *doc = result;

    return AMARK_OK;
}
