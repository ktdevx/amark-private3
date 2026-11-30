/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * テスト補助 test_spec_examples（spec.txt の例の抽出器）のテスト。手書きの 2 例の文字列から、例の番号・
 * 節名・入力・期待 HTML が取り出され、→ がタブに戻ること、例の中の # の行で節名が変わらないこと、
 * 書式の誤りと空ポインタで -1 を返し出力先を変えないこと、例のない入力、存在しないファイルの扱いを
 * 確かめる。固定した spec.txt（コンパイル定義 AMARK_CMARK_SPEC_PATH）から 652 例が取り出され、最初と
 * 最後の例の節名と内容が上流と一致することも確かめる（commonmark の要件 8.1、8.2）。
 */
#include <naos/naos.h>

#include "support/test_spec_examples.h"

#include <stddef.h>
#include <string.h>

/* 文字列リテラル（NUL を含んでよい）とその長さ */
#define LIT(s) (s), (sizeof(s) - 1)

/* 32 個の ` */
#define TEST_FENCE "````````````````````````````````"

/* 失敗時に出力先が変わらないことを確かめるための番兵 */
static test_spec_examples_item_t test_sentinel_item;

/* 手書きの 2 例。2 つ目の例の中に # の行があり、→ は入力と期待 HTML の両方にある */
static const char test_two_examples[] = "---\n"
                                        "title: test\n"
                                        "...\n"
                                        "\n"
                                        "# Intro\n"
                                        "\n"
                                        "## Tabs\n"
                                        "\n" TEST_FENCE " example\n"
                                        "\xE2\x86\x92"
                                        "foo\n"
                                        ".\n"
                                        "<pre><code>foo\xE2\x86\x92"
                                        "bar\n"
                                        "</code></pre>\n" TEST_FENCE "\n"
                                        "\n"
                                        "Some prose. `#not a heading`\n"
                                        "#hashtag is not a heading\n"
                                        "\n"
                                        "##  ATX headings  \n"
                                        "\n" TEST_FENCE " example\n"
                                        "# foo\n"
                                        "a\xE2\x86\x92\xE2\x86\x92"
                                        "b\n"
                                        ".\n"
                                        "<h1>foo</h1>\n" TEST_FENCE "\n";

/* 例の各項目が期待どおりであることを確かめる */
static void test_check_item(const test_spec_examples_item_t *item, int number, const char *section,
                            const char *markdown, size_t markdown_len, const char *html, size_t html_len)
{
    NAOS_CHECK_INT_EQ(number, item->number);
    NAOS_CHECK_STR_EQ(section, item->section);
    NAOS_CHECK_MEM_EQ(markdown, markdown_len, item->markdown, item->markdown_len);
    NAOS_CHECK_MEM_EQ(html, html_len, item->html, item->html_len);

    /* 長さのある文字列も NUL 終端である */
    NAOS_CHECK_INT_EQ('\0', item->markdown[item->markdown_len]);
    NAOS_CHECK_INT_EQ('\0', item->html[item->html_len]);
}

/* data の解析が失敗し、出力先が変わらないことを確かめる */
static void test_check_parse_fails(const char *data, size_t len)
{
    test_spec_examples_item_t *examples = &test_sentinel_item;
    size_t count = 12345u;

    NAOS_CHECK_INT_EQ(-1, test_spec_examples_parse(data, len, &examples, &count));
    NAOS_CHECK_PTR_EQ(&test_sentinel_item, examples);
    NAOS_CHECK_UINT_EQ(12345u, count);
}

/* ---- テスト ---- */

NAOS_TEST(parse_extracts_two_examples)
{
    test_spec_examples_item_t *examples = NULL;
    size_t count = 0;

    NAOS_REQUIRE_INT_EQ(0, test_spec_examples_parse(LIT(test_two_examples), &examples, &count));
    NAOS_REQUIRE_UINT_EQ(2u, count);
    NAOS_REQUIRE_NOT_NULL(examples);

    test_check_item(&examples[0], 1, "Tabs", LIT("\tfoo\n"), LIT("<pre><code>foo\tbar\n</code></pre>\n"));

    /* 節名は # と空白を除いて前後の空白を取り除く。例の中の "# foo" で節名は変わらない */
    test_check_item(&examples[1], 2, "ATX headings", LIT("# foo\na\t\tb\n"), LIT("<h1>foo</h1>\n"));

    test_spec_examples_free(examples, count);
}

NAOS_TEST(parse_keeps_section_across_examples)
{
    /* 2 つ目の例の前に見出しがなければ、同じ節名を引き継ぐ。見出しの前の例の節名は空文字列 */
    static const char data[] = TEST_FENCE " example\n"
                                          "a\n"
                                          ".\n"
                                          "<p>a</p>\n" TEST_FENCE "\n"
                                          "# Head\n" TEST_FENCE " example\n"
                                          ".\n" TEST_FENCE "\n" TEST_FENCE " example\n"
                                          "b\n"
                                          ".\n"
                                          "<p>b</p>\n" TEST_FENCE "\n";
    test_spec_examples_item_t *examples = NULL;
    size_t count = 0;

    NAOS_REQUIRE_INT_EQ(0, test_spec_examples_parse(LIT(data), &examples, &count));
    NAOS_REQUIRE_UINT_EQ(3u, count);

    test_check_item(&examples[0], 1, "", LIT("a\n"), LIT("<p>a</p>\n"));
    test_check_item(&examples[1], 2, "Head", LIT(""), LIT(""));
    test_check_item(&examples[2], 3, "Head", LIT("b\n"), LIT("<p>b</p>\n"));

    test_spec_examples_free(examples, count);
}

NAOS_TEST(parse_without_examples_returns_empty)
{
    test_spec_examples_item_t *examples = &test_sentinel_item;
    size_t count = 12345u;

    NAOS_CHECK_INT_EQ(0, test_spec_examples_parse(LIT("# Only prose\n\ntext\n"), &examples, &count));
    NAOS_CHECK_NULL(examples);
    NAOS_CHECK_UINT_EQ(0u, count);

    examples = &test_sentinel_item;
    count = 12345u;
    NAOS_CHECK_INT_EQ(0, test_spec_examples_parse(NULL, 0, &examples, &count));
    NAOS_CHECK_NULL(examples);
    NAOS_CHECK_UINT_EQ(0u, count);

    /* NULL の解放は何もしない */
    test_spec_examples_free(NULL, 0);
}

NAOS_TEST(parse_rejects_malformed_input)
{
    /* 区切りの "." がないまま終了行が来る */
    test_check_parse_fails(LIT(TEST_FENCE " example\na\n" TEST_FENCE "\n"));

    /* 終了行のない例（区切りの前と後） */
    test_check_parse_fails(LIT(TEST_FENCE " example\na\n"));
    test_check_parse_fails(LIT(TEST_FENCE " example\na\n.\n<p>a</p>\n"));

    /* 区切りの後の 2 つ目の "." */
    test_check_parse_fails(LIT(TEST_FENCE " example\na\n.\n.\n" TEST_FENCE "\n"));

    /* 例の中で次の例が始まる */
    test_check_parse_fails(LIT(TEST_FENCE " example\na\n" TEST_FENCE " example\n.\n" TEST_FENCE "\n"));
}

NAOS_TEST(parse_rejects_null_arguments)
{
    test_spec_examples_item_t *examples = &test_sentinel_item;
    size_t count = 12345u;

    NAOS_CHECK_INT_EQ(-1, test_spec_examples_parse(NULL, 1, &examples, &count));
    NAOS_CHECK_PTR_EQ(&test_sentinel_item, examples);
    NAOS_CHECK_UINT_EQ(12345u, count);

    NAOS_CHECK_INT_EQ(-1, test_spec_examples_parse(LIT(test_two_examples), NULL, &count));
    NAOS_CHECK_INT_EQ(-1, test_spec_examples_parse(LIT(test_two_examples), &examples, NULL));
    NAOS_CHECK_PTR_EQ(&test_sentinel_item, examples);
    NAOS_CHECK_UINT_EQ(12345u, count);

    NAOS_CHECK_INT_EQ(-1, test_spec_examples_load(NULL, &examples, &count));
    NAOS_CHECK_PTR_EQ(&test_sentinel_item, examples);
}

NAOS_TEST(load_missing_file_fails)
{
    test_spec_examples_item_t *examples = &test_sentinel_item;
    size_t count = 12345u;

    NAOS_CHECK_INT_EQ(-1, test_spec_examples_load(AMARK_CMARK_SPEC_PATH ".missing", &examples, &count));
    NAOS_CHECK_PTR_EQ(&test_sentinel_item, examples);
    NAOS_CHECK_UINT_EQ(12345u, count);
}

NAOS_TEST(load_pinned_spec_has_652_examples)
{
    test_spec_examples_item_t *examples = NULL;
    size_t count = 0;
    size_t i;

    NAOS_REQUIRE_INT_EQ(0, test_spec_examples_load(AMARK_CMARK_SPEC_PATH, &examples, &count));
    NAOS_REQUIRE_UINT_EQ(652u, count);

    test_check_item(&examples[0], 1, "Tabs", LIT("\tfoo\tbaz\t\tbim\n"),
                    LIT("<pre><code>foo\tbaz\t\tbim\n</code></pre>\n"));
    test_check_item(&examples[651], 652, "Textual content", LIT("Multiple     spaces\n"),
                    LIT("<p>Multiple     spaces</p>\n"));

    /* 番号は 1 から連続し、→ はどの例にも残らない */
    for (i = 0; i < count; i++)
    {
        NAOS_CHECK_INT_EQ((int)(i + 1), examples[i].number);
        NAOS_CHECK_NULL(strstr(examples[i].markdown, "\xE2\x86\x92"));
        NAOS_CHECK_NULL(strstr(examples[i].html, "\xE2\x86\x92"));
    }

    test_spec_examples_free(examples, count);
}

/* clang-format off */
NAOS_SUITE(spec_examples,
    NAOS_ADD_TEST(parse_extracts_two_examples),
    NAOS_ADD_TEST(parse_keeps_section_across_examples),
    NAOS_ADD_TEST(parse_without_examples_returns_empty),
    NAOS_ADD_TEST(parse_rejects_malformed_input),
    NAOS_ADD_TEST(parse_rejects_null_arguments),
    NAOS_ADD_TEST(load_missing_file_fails),
    NAOS_ADD_TEST(load_pinned_spec_has_652_examples)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(spec_examples)
)
/* clang-format on */
