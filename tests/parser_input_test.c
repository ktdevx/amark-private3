/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 入力の前処理のテスト。構文を含まない方言で一括パースし、フォールバックの段落の内容（ダンプ）で
 * 前処理の結果を観測する。LF・CR LF・単独の CR の行末と混在、行末なしの最終行、NUL の置換、
 * 不正な UTF-8 の代表例（過長、サロゲート、範囲外、途切れ、孤立した継続バイト）が最大部分列ごとに
 * 1 つの U+FFFD になり解析が成功すること、先頭の BOM だけが除かれること、木の全文字列が UTF-8 として
 * 妥当であることを確かめる。分割供給で同じ結果になることは分割供給のテストで確かめる。
 */
#include <amark/dialect.h>
#include <amark/error.h>
#include <amark/memory.h>
#include <amark/node.h>
#include <amark/node_iter.h>
#include <amark/parser.h>
#include <amark/slice.h>
#include <amark/utf8.h>

#include <naos/naos.h>

#include "support/test_allocator.h"
#include "support/test_tree_dump.h"

#include <stddef.h>
#include <string.h>

/* U+FFFD の UTF-8 */
#define R "\xEF\xBF\xBD"

/* 文字列リテラル（NUL を含んでよい）とその長さ */
#define LIT(s) (s), (sizeof(s) - 1)

/* ---- 補助 ---- */

/*
 * root の部分木の全ノードの文字列の値（literal・info・url・title）が UTF-8 として妥当なら true。
 * 文書順の反復で走査する
 */
static bool test_tree_is_valid_utf8(amark_node_t *root)
{
    amark_node_iter_t iter;

    amark_node_iter_init(&iter, root);
    while (amark_node_iter_next(&iter) != AMARK_NODE_ITER_DONE)
    {
        amark_node_t *node = amark_node_iter_get_node(&iter);

        if (amark_node_iter_get_event(&iter) != AMARK_NODE_ITER_ENTER)
        {
            continue;
        }

        if ((amark_utf8_validate(amark_node_get_literal(node), NULL) != AMARK_OK) ||
            (amark_utf8_validate(amark_node_get_info(node), NULL) != AMARK_OK) ||
            (amark_utf8_validate(amark_node_get_url(node), NULL) != AMARK_OK) ||
            (amark_utf8_validate(amark_node_get_title(node), NULL) != AMARK_OK))
        {
            return false;
        }
    }

    return true;
}

/*
 * 構文を含まない方言で data（len バイト）を一括パースし、成功すること、木の文字列が妥当な UTF-8 で
 * あること、ダンプが expected と一致することを確かめる。方言と文書は破棄する
 */
static void test_expect_parse(const char *data, size_t len, const char *expected)
{
    amark_dialect_t *dialect = NULL;
    amark_node_t *doc = NULL;
    char *dump;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(dialect, data, len, NULL, &doc));
    NAOS_REQUIRE_NOT_NULL(doc);

    NAOS_CHECK_TRUE(test_tree_is_valid_utf8(doc));
    dump = test_tree_dump_create(doc);
    NAOS_REQUIRE_NOT_NULL(dump);
    NAOS_CHECK_STR_EQ(expected, dump);
    test_tree_dump_free(dump);

    amark_node_destroy(doc);
    amark_dialect_destroy(dialect);
}

NAOS_SETUP(install_allocator)
{
    test_allocator_install();
}

NAOS_TEARDOWN(restore_default)
{
    /* どのテストも後片付けの後に生存ブロックを残さない */
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
    test_allocator_uninstall();
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_allocator_set(NULL));
}

/* ---- 行末（3.1、3.2） ---- */

NAOS_TEST(line_endings)
{
    /* 各行末が 1 つの行末になり、行の内容に CR が残らない */
    test_expect_parse(LIT("a\nb"), "(document (paragraph (text \"a\\nb\")))");
    test_expect_parse(LIT("a\r\nb"), "(document (paragraph (text \"a\\nb\")))");
    test_expect_parse(LIT("a\rb"), "(document (paragraph (text \"a\\nb\")))");

    /* 混在: LF、CR LF、単独の CR が並んでも 1 つずつ数える */
    test_expect_parse(LIT("a\nb\r\nc\rd"), "(document (paragraph (text \"a\\nb\\nc\\nd\")))");

    /* 空行の区切りで行末の数を観測する（CR LF は 1 つ、CR CR LF と LF CR は 2 つ） */
    test_expect_parse(LIT("a\r\n\r\nb\n\nc\r\rd"),
                      "(document (paragraph (text \"a\")) (paragraph (text \"b\")) (paragraph (text \"c\")) "
                      "(paragraph (text \"d\")))");
    test_expect_parse(LIT("a\r\r\nb"), "(document (paragraph (text \"a\")) (paragraph (text \"b\")))");
    test_expect_parse(LIT("a\n\rb"), "(document (paragraph (text \"a\")) (paragraph (text \"b\")))");
}

NAOS_TEST(final_line_without_line_ending)
{
    /* 行末なしの最終行は、行末がある場合と同じ */
    test_expect_parse(LIT("abc"), "(document (paragraph (text \"abc\")))");
    test_expect_parse(LIT("abc\n"), "(document (paragraph (text \"abc\")))");
    test_expect_parse(LIT("abc\r"), "(document (paragraph (text \"abc\")))");
    test_expect_parse(LIT("abc\r\n"), "(document (paragraph (text \"abc\")))");
    test_expect_parse(LIT("a\nb"), "(document (paragraph (text \"a\\nb\")))");
    test_expect_parse(LIT("a\nb\r\n"), "(document (paragraph (text \"a\\nb\")))");
    test_expect_parse(LIT("a\n\nb"), "(document (paragraph (text \"a\")) (paragraph (text \"b\")))");
}

/* ---- NUL（3.3） ---- */

NAOS_TEST(nul_is_replaced)
{
    test_expect_parse(LIT("a\0b"), "(document (paragraph (text \"a" R "b\")))");
    test_expect_parse(LIT("\0"), "(document (paragraph (text \"" R "\")))");
    test_expect_parse(LIT("\0\0\n\0"), "(document (paragraph (text \"" R R "\\n" R "\")))");
    /* NUL だけの行は空行ではない */
    test_expect_parse(LIT("a\n\0\nb"), "(document (paragraph (text \"a\\n" R "\\nb\")))");
}

/* ---- 不正な UTF-8（3.4） ---- */

NAOS_TEST(invalid_utf8_is_replaced_per_maximal_subpart)
{
    /* 過長（C0 は先頭バイトになれないので各バイトが 1 つの部分列） */
    test_expect_parse(LIT("\xC0\x80"), "(document (paragraph (text \"" R R "\")))");
    test_expect_parse(LIT("x\xE0\x80\x80y"), "(document (paragraph (text \"x" R R R "y\")))");
    test_expect_parse(LIT("\xF0\x80\x80\x80"), "(document (paragraph (text \"" R R R R "\")))");

    /* サロゲート */
    test_expect_parse(LIT("\xED\xA0\x80"), "(document (paragraph (text \"" R R R "\")))");

    /* 範囲外（U+10FFFF を超える） */
    test_expect_parse(LIT("\xF4\x90\x80\x80"), "(document (paragraph (text \"" R R R R "\")))");
    test_expect_parse(LIT("\xF5\x80"), "(document (paragraph (text \"" R R "\")))");

    /* 途切れ: 先頭バイトと続く継続バイトの組で 1 つ */
    test_expect_parse(LIT("\xE3\x81"), "(document (paragraph (text \"" R "\")))");
    test_expect_parse(LIT("\xE3\x81"
                          "a"),
                      "(document (paragraph (text \"" R "a\")))");
    test_expect_parse(LIT("a\xF0\x9F\x98"), "(document (paragraph (text \"a" R "\")))");
    test_expect_parse(LIT("\xE3\x81\nb"), "(document (paragraph (text \"" R "\\nb\")))");
    test_expect_parse(LIT("\xE3\x81\r\nb"), "(document (paragraph (text \"" R "\\nb\")))");
    test_expect_parse(LIT("\xE3\x81\xE3\x81\x82"), "(document (paragraph (text \"" R "\xE3\x81\x82\")))");

    /* 孤立した継続バイト: 1 バイトずつ */
    test_expect_parse(LIT("\x80"), "(document (paragraph (text \"" R "\")))");
    test_expect_parse(LIT("a\x80\xBF"
                          "b"),
                      "(document (paragraph (text \"a" R R "b\")))");

    /* 先頭バイトになれないバイト */
    test_expect_parse(LIT("\xFF\xFE"), "(document (paragraph (text \"" R R "\")))");

    /* 妥当な多バイト文字はそのまま */
    test_expect_parse(LIT("\xE3\x81\x82\xF0\x9F\x98\x80\n\xC3\xA9"),
                      "(document (paragraph (text \"\xE3\x81\x82\xF0\x9F\x98\x80\\n\xC3\xA9\")))");
}

/* ---- BOM（3.5） ---- */

NAOS_TEST(leading_bom_only_is_removed)
{
    test_expect_parse(LIT("\xEF\xBB\xBF"
                          "a"),
                      "(document (paragraph (text \"a\")))");
    test_expect_parse(LIT("\xEF\xBB\xBF"), "(document)");
    test_expect_parse(LIT("\xEF\xBB\xBF\n"), "(document)");
    test_expect_parse(LIT("\xEF\xBB\xBF"
                          "  a"),
                      "(document (paragraph (text \"a\")))");

    /* 2 つ目の BOM と、先頭以外の BOM は内容として残る */
    test_expect_parse(LIT("\xEF\xBB\xBF\xEF\xBB\xBF"
                          "a"),
                      "(document (paragraph (text \"\xEF\xBB\xBF"
                      "a\")))");
    test_expect_parse(LIT("a\n\xEF\xBB\xBF"
                          "b"),
                      "(document (paragraph (text \"a\\n\xEF\xBB\xBF"
                      "b\")))");
    test_expect_parse(LIT("x\xEF\xBB\xBF"), "(document (paragraph (text \"x\xEF\xBB\xBF\")))");

    /* 先頭 3 バイトが揃わない BOM は BOM ではなく、不正な UTF-8 として置き換わる */
    test_expect_parse(LIT("\xEF\xBB"
                          "x"),
                      "(document (paragraph (text \"" R "x\")))");
    test_expect_parse(LIT("\xEF\xBB"), "(document (paragraph (text \"" R "\")))");
    test_expect_parse(LIT("\xEF"), "(document (paragraph (text \"" R "\")))");
}

/* ---- 出力の全文字列が UTF-8 として妥当（3.7） ---- */

NAOS_TEST(all_output_strings_are_valid_utf8)
{
    amark_dialect_t *dialect = NULL;
    char all_bytes[512];
    char noise[4096];
    unsigned long seed = 12345u;
    size_t round;
    size_t i;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));

    /* 0x00〜0xFF の全バイトを 2 周並べる（行末・NUL・不正なバイトをすべて含む） */
    for (i = 0; i < sizeof(all_bytes); i++)
    {
        all_bytes[i] = (char)(unsigned char)(i & 0xFFu);
    }

    {
        amark_node_t *doc = NULL;

        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(dialect, all_bytes, sizeof(all_bytes), NULL, &doc));
        NAOS_CHECK_TRUE(test_tree_is_valid_utf8(doc));
        NAOS_CHECK_NOT_NULL(amark_node_get_first_child(doc));
        amark_node_destroy(doc);
    }

    /* 擬似乱数のバイト列（線形合同法で決定的に作る） */
    for (round = 0; round < 32u; round++)
    {
        amark_node_t *doc = NULL;

        for (i = 0; i < sizeof(noise); i++)
        {
            seed = (seed * 1103515245u + 12345u) & 0x7FFFFFFFu;
            noise[i] = (char)(unsigned char)((seed >> 16) & 0xFFu);
        }

        NAOS_NOTE("round %u", (unsigned)round);
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(dialect, noise, sizeof(noise), NULL, &doc));
        NAOS_NOTE("round %u", (unsigned)round);
        NAOS_CHECK_TRUE(test_tree_is_valid_utf8(doc));
        amark_node_destroy(doc);
    }

    amark_dialect_destroy(dialect);
}

/* ---- 失敗注入（不正なバイトの置換を含む入力） ---- */

NAOS_TEST(parse_failure_injection)
{
    static const char input[] = "a\0b\xC0\x80\r\n\xEF\xBB\xBF\xE3\x81\n\nz\xF4\x90\x80\x80";
    size_t successes;
    size_t failures = 0;

    for (successes = 0;; successes++)
    {
        amark_dialect_t *dialect = NULL;
        amark_node_t *doc = NULL;
        amark_error_t err;

        test_allocator_install();
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));

        test_allocator_fail_after(successes);
        err = amark_parser_parse(dialect, input, sizeof(input) - 1, NULL, &doc);
        test_allocator_never_fail();

        NAOS_NOTE("successes %u", (unsigned)successes);
        if (err == AMARK_OK)
        {
            char *dump = test_tree_dump_create(doc);

            NAOS_REQUIRE_NOT_NULL(dump);
            NAOS_CHECK_STR_EQ("(document (paragraph (text \"a" R "b" R R "\\n\xEF\xBB\xBF" R "\")) "
                              "(paragraph (text \"z" R R R R "\")))",
                              dump);
            test_tree_dump_free(dump);
            amark_node_destroy(doc);
            amark_dialect_destroy(dialect);
            NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
            break;
        }

        failures++;
        NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, err);
        NAOS_CHECK_NULL(doc);
        amark_dialect_destroy(dialect);
        NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
        if (failures > 1000u)
        {
            NAOS_FAIL("失敗注入が終わらない");
            break;
        }
    }

    NAOS_CHECK_UINT_GT(failures, 0u);
}

/* clang-format off */
NAOS_SUITE(parser_input,
    NAOS_SET_SETUP(install_allocator),
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(line_endings),
    NAOS_ADD_TEST(final_line_without_line_ending),
    NAOS_ADD_TEST(nul_is_replaced),
    NAOS_ADD_TEST(invalid_utf8_is_replaced_per_maximal_subpart),
    NAOS_ADD_TEST(leading_bom_only_is_removed),
    NAOS_ADD_TEST(all_output_strings_are_valid_utf8),
    NAOS_ADD_TEST(parse_failure_injection)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(parser_input)
)
/* clang-format on */
