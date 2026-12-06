/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * GFM 仕様の例ごとの方言とレンダラのテスト補助（tests/support/test_gfm.h）。公開 API だけを使う。
 */
#include "support/test_gfm.h"

#include <amark/error.h>
#include <amark/extension.h>
#include <amark/gfm.h>
#include <amark/slice.h>
#include <amark/syntax.h>
#include <amark/syntax_html.h>
#include <amark/syntax_markdown.h>

#include <stddef.h>
#include <string.h>

/* 例ごとに足し引きする 5 つの規則（プリセットの順）。語と生成関数の対応 */
typedef struct test_gfm_rule
{
    const char *word; /* 例の開始行の語 */
    const char *name; /* 規則の拡張名 */
    amark_error_t (*create)(amark_extension_t **ext);
} test_gfm_rule_t;

/*
 * 規則の生成関数を呼ぶだけのファイル内の関数。動的構成の MSVC では dllimport の関数のアドレスが定数でないため
 * （C4232）、静的な表には公開関数ではなくこれらのアドレスを置く
 */
static amark_error_t test_gfm_table_create(amark_extension_t **ext)
{
    return amark_syntax_table_create(ext);
}

static amark_error_t test_gfm_task_list_item_create(amark_extension_t **ext)
{
    return amark_syntax_task_list_item_create(ext);
}

static amark_error_t test_gfm_strikethrough_create(amark_extension_t **ext)
{
    return amark_syntax_strikethrough_create(ext);
}

static amark_error_t test_gfm_extended_autolink_create(amark_extension_t **ext)
{
    return amark_syntax_extended_autolink_create(ext);
}

static amark_error_t test_gfm_tagfilter_create(amark_extension_t **ext)
{
    return amark_syntax_tagfilter_create(ext);
}

static const test_gfm_rule_t test_gfm_rules[] = {
    {"table", AMARK_SYNTAX_TABLE_NAME, test_gfm_table_create},
    {"disabled", AMARK_SYNTAX_TASK_LIST_ITEM_NAME, test_gfm_task_list_item_create},
    {"strikethrough", AMARK_SYNTAX_STRIKETHROUGH_NAME, test_gfm_strikethrough_create},
    {"autolink", AMARK_SYNTAX_EXTENDED_AUTOLINK_NAME, test_gfm_extended_autolink_create},
    {"tagfilter", AMARK_SYNTAX_TAGFILTER_NAME, test_gfm_tagfilter_create},
};

#define TEST_GFM_RULE_COUNT (sizeof(test_gfm_rules) / sizeof(test_gfm_rules[0]))

/* 語の区切り */
static int test_gfm_is_space(char c)
{
    return (c == ' ') || (c == '\t');
}

/* info の語を test_gfm_rules の位置のビットの集合にして *rules に書く。未知の語があれば -1 */
static int test_gfm_info_rules(const char *info, unsigned int *rules)
{
    unsigned int found = 0;
    const char *p = info;

    while (*p != '\0')
    {
        const char *word;
        size_t len;
        size_t i;

        while (test_gfm_is_space(*p))
        {
            p++;
        }
        if (*p == '\0')
        {
            break;
        }

        word = p;
        while ((*p != '\0') && !test_gfm_is_space(*p))
        {
            p++;
        }
        len = (size_t)(p - word);

        for (i = 0; i < TEST_GFM_RULE_COUNT; i++)
        {
            if ((strlen(test_gfm_rules[i].word) == len) && (memcmp(test_gfm_rules[i].word, word, len) == 0))
            {
                break;
            }
        }
        if (i == TEST_GFM_RULE_COUNT)
        {
            return -1;
        }
        found |= 1u << i;
    }

    *rules = found;

    return 0;
}

int test_gfm_dialect_for_info(const char *info, amark_dialect_t **dialect)
{
    amark_dialect_t *created = NULL;
    unsigned int rules = 0;
    size_t i;
    amark_error_t err;

    if ((info == NULL) || (dialect == NULL) || (test_gfm_info_rules(info, &rules) != 0))
    {
        return -1;
    }

    err = amark_gfm_dialect_create(&created);
    for (i = 0; (err == AMARK_OK) && (i < TEST_GFM_RULE_COUNT); i++)
    {
        err = amark_dialect_remove_extension(created, amark_slice_from_cstr(test_gfm_rules[i].name));
    }
    for (i = 0; (err == AMARK_OK) && (i < TEST_GFM_RULE_COUNT); i++)
    {
        amark_extension_t *ext = NULL;

        if ((rules & (1u << i)) == 0)
        {
            continue;
        }
        err = test_gfm_rules[i].create(&ext);
        if (err == AMARK_OK)
        {
            err = amark_dialect_add_extension(created, ext);
            if (err != AMARK_OK)
            {
                /* 追加に失敗した拡張の所有は呼び出し側に残る */
                amark_extension_destroy(ext);
            }
        }
    }
    if (err == AMARK_OK)
    {
        err = amark_dialect_freeze(created);
    }
    if (err != AMARK_OK)
    {
        amark_dialect_destroy(created);
        return -1;
    }

    *dialect = created;

    return 0;
}

int test_gfm_html_renderer_create(const amark_dialect_t *dialect, amark_html_renderer_t **renderer)
{
    amark_html_options_t opts;
    amark_html_renderer_t *created = NULL;
    amark_error_t err;

    if ((dialect == NULL) || (renderer == NULL))
    {
        return -1;
    }

    amark_html_options_init(&opts);
    opts.allow_raw_html = true;
    opts.allow_dangerous_urls = true;
    err = amark_html_renderer_create(&opts, &created);
    if (err == AMARK_OK)
    {
        err = amark_syntax_html_register(created, dialect);
    }
    if (err != AMARK_OK)
    {
        amark_html_renderer_destroy(created);
        return -1;
    }

    *renderer = created;

    return 0;
}

int test_gfm_markdown_renderer_create(const amark_dialect_t *dialect, const amark_markdown_options_t *opts,
                                      amark_markdown_renderer_t **renderer)
{
    amark_markdown_renderer_t *created = NULL;
    amark_error_t err;

    if ((dialect == NULL) || (renderer == NULL))
    {
        return -1;
    }

    err = amark_markdown_renderer_create(opts, &created);
    if (err == AMARK_OK)
    {
        err = amark_syntax_markdown_register(created, dialect);
    }
    if (err != AMARK_OK)
    {
        amark_markdown_renderer_destroy(created);
        return -1;
    }

    *renderer = created;

    return 0;
}
