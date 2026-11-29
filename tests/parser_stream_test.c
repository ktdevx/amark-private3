/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 分割供給と状態遷移のテスト。前処理とフォールバックの代表的な入力（行末の混在、CR LF の途中、多バイト
 * 文字の途中、不正なバイト、BOM、NUL、空白だけの行）とテスト用のブロック構文を通る入力を全分割点の
 * 2 分割と 1
 * バイトずつの供給で与えて、一括パースと同じダンプになること、一括パースが生成・供給・終了・破棄と同じ木を返すこと、長さ
 * 0 の 供給、参照先のない入力、終了後の拒否、リセット後の再利用、オプションの既定値と範囲外、パーサの破棄と
 * リセットが返した文書に影響しないこと、標準種別だけの文書がパーサと方言の破棄の後も走査・破棄できる
 * こと、確保の失敗注入の網羅パターン（各回で NO_MEMORY か成功、後片付けの後に生存ブロック 0）を確かめる。
 */
#include <amark/dialect.h>
#include <amark/error.h>
#include <amark/extension.h>
#include <amark/memory.h>
#include <amark/node.h>
#include <amark/node_iter.h>
#include <amark/node_kind.h>
#include <amark/parser.h>
#include <amark/slice.h>

#include <naos/naos.h>

#include "support/test_allocator.h"
#include "support/test_syntax.h"
#include "support/test_tree_dump.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* U+FFFD の UTF-8 */
#define R "\xEF\xBF\xBD"

/* 分割供給で確かめる入力 */
typedef struct test_input
{
    const char *data;
    size_t len;
} test_input_t;

#define TEST_INPUT(s)      \
    {                      \
        (s), sizeof(s) - 1 \
    }

static const test_input_t test_inputs[] = {
    /* 行末の混在と行末なしの最終行 */
    TEST_INPUT("a\n  b  \n\n \t\nc\t \r\nd\re  "),
    TEST_INPUT("a\r\n\r\nb\n\nc\r\rd\r"),
    TEST_INPUT("a\r\r\nb\n\rc\r\n"),
    /* NUL */
    TEST_INPUT("a\0b\n\0\n\n\0"),
    /* 不正な UTF-8（過長、サロゲート、範囲外、途切れ、孤立した継続バイト）と妥当な多バイト文字 */
    TEST_INPUT("\xC0\x80x\xE0\x80\x80\n\xED\xA0\x80\xF4\x90\x80\x80\n\xE3\x81\r\n\x80\xBF\xE3\x81\x82"),
    TEST_INPUT("\xE3\x81\x82\xF0\x9F\x98\x80\r\n\xC3\xA9\xF0\x9F\x98"),
    /* BOM（先頭だけ除く、揃わない BOM） */
    TEST_INPUT("\xEF\xBB\xBF"
               "a\r\n\xEF\xBB\xBF"
               "b"),
    TEST_INPUT("\xEF\xBB\xBF\xEF\xBB\xBF"),
    TEST_INPUT("\xEF\xBB"
               "x\n"),
    TEST_INPUT("\xEF"),
    /* 空白だけの行、空行だけの入力 */
    TEST_INPUT(" \t\r\n\t \r \n"),
    TEST_INPUT("\t x  \n\n \ty\t\n z \t\n"),
};

#define TEST_INPUT_COUNT (sizeof(test_inputs) / sizeof(test_inputs[0]))

/* テスト用のブロック構文（support/test_syntax.h）を通る入力（CR LF、タブの部分消費、多バイト文字、不正バイトを含む） */
static const test_input_t test_block_inputs[] = {
    TEST_INPUT("> a\r\n> > b\r\n>\tc\r\n\r\nd"),
    TEST_INPUT("- a\n- b\n\n  c\n- ```x\n  y\r  ```\n# h #\r\n+ # z\n+ \xE3\x81\x82\xC0"),
    TEST_INPUT(">\t\tfoo\n-\t\tbar\n    code\n\n\tmore\n"),
    TEST_INPUT("<div>\r\n<p>\r\n-->\r\nafter\n<!-- x -->\n%% q\n% r\n%"),
    /* 遅延継続、段落の引き取り、段落の内容の処理器、空行の記録（段落の拡張 test_paragraph） */
    TEST_INPUT("> a\r\nb\r\n\r\nc\r\n=\r\n[x]: /u\r\nfoo\r\n===\r\n\r\n[x]: /v\n\n"),
    TEST_INPUT("x\na|\xE3\x81\x82\n|-|-|\r\nc|d\n\n~ n\nlazy\n^ s\n- a\n>\n> - b\n>\n> - c\xC0"),
};

#define TEST_BLOCK_INPUT_COUNT (sizeof(test_block_inputs) / sizeof(test_block_inputs[0]))

/* 代表の入力とその一括パースのダンプ */
static const char test_basic_input[] = "a\n  b  \n\n \t\nc\t \r\nd\re  ";
static const char test_basic_dump[] = "(document (paragraph (text \"a\\nb\")) (paragraph (text \"c\\t \\nd\\ne\")))";

#define TEST_BASIC_LEN (sizeof(test_basic_input) - 1)

/* ---- 補助 ---- */

/* doc のダンプが expected と一致することを確かめる */
static void test_check_dump(const char *expected, amark_node_t *doc)
{
    char *dump;

    NAOS_REQUIRE_NOT_NULL(doc);
    dump = test_tree_dump_create(doc);
    NAOS_REQUIRE_NOT_NULL(dump);
    NAOS_CHECK_STR_EQ(expected, dump);
    test_tree_dump_free(dump);
}

/* dialect で data を一括パースしたダンプを返す（test_tree_dump_free で解放する） */
static char *test_parse_dump(amark_dialect_t *dialect, const char *data, size_t len)
{
    amark_node_t *doc = NULL;
    char *dump;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(dialect, data, len, NULL, &doc));
    NAOS_REQUIRE_NOT_NULL(doc);
    dump = test_tree_dump_create(doc);
    NAOS_REQUIRE_NOT_NULL(dump);
    amark_node_destroy(doc);

    return dump;
}

/* Ready のパーサ parser を終了させ、文書のダンプが expected と一致することを確かめる。文書は破棄する */
static void test_finish_and_check(amark_parser_t *parser, const char *expected)
{
    amark_node_t *doc = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_finish(parser, &doc));
    test_check_dump(expected, doc);
    amark_node_destroy(doc);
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

/* ---- 分割供給（2.1、2.2、2.3、2.4） ---- */

/* inputs[0, count) を dialect で全分割点の 2 分割で供給し、一括パースと同じダンプになることを確かめる */
static void test_check_two_way_splits(amark_dialect_t *dialect, const test_input_t *inputs, size_t count)
{
    amark_parser_t *parser = NULL;
    size_t k;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_create(dialect, NULL, &parser));

    for (k = 0; k < count; k++)
    {
        const test_input_t *in = &inputs[k];
        char *expected = test_parse_dump(dialect, in->data, in->len);
        size_t cut;

        for (cut = 0; cut <= in->len; cut++)
        {
            NAOS_TRACE_PUSH("input %u, split at %u", (unsigned)k, (unsigned)cut);
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, in->data, cut));
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, in->data + cut, in->len - cut));
            test_finish_and_check(parser, expected);
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_reset(parser));
            NAOS_TRACE_POP();
        }

        test_tree_dump_free(expected);
    }

    amark_parser_destroy(parser);
}

/* inputs[0, count) を dialect で 1 バイトずつ供給し、一括パースと同じダンプになることを確かめる */
static void test_check_byte_feeds(amark_dialect_t *dialect, const test_input_t *inputs, size_t count)
{
    amark_parser_t *parser = NULL;
    size_t k;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_create(dialect, NULL, &parser));

    for (k = 0; k < count; k++)
    {
        const test_input_t *in = &inputs[k];
        char *expected = test_parse_dump(dialect, in->data, in->len);
        size_t i;

        NAOS_TRACE_PUSH("input %u", (unsigned)k);
        for (i = 0; i < in->len; i++)
        {
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, in->data + i, 1));
        }
        test_finish_and_check(parser, expected);
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_reset(parser));
        NAOS_TRACE_POP();

        test_tree_dump_free(expected);
    }

    amark_parser_destroy(parser);
}

NAOS_TEST(every_two_way_split_matches_one_shot)
{
    amark_dialect_t *dialect = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
    test_check_two_way_splits(dialect, test_inputs, TEST_INPUT_COUNT);
    amark_dialect_destroy(dialect);
}

NAOS_TEST(byte_at_a_time_matches_one_shot)
{
    amark_dialect_t *dialect = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
    test_check_byte_feeds(dialect, test_inputs, TEST_INPUT_COUNT);
    amark_dialect_destroy(dialect);
}

NAOS_TEST(block_syntax_inputs_split_match_one_shot)
{
    amark_dialect_t *dialect = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, test_syntax_add_block_extensions(dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, test_syntax_add_paragraph_extension(dialect));
    test_check_two_way_splits(dialect, test_block_inputs, TEST_BLOCK_INPUT_COUNT);
    test_check_byte_feeds(dialect, test_block_inputs, TEST_BLOCK_INPUT_COUNT);
    amark_dialect_destroy(dialect);
}

NAOS_TEST(one_shot_parse_matches_create_feed_finish)
{
    amark_dialect_t *dialect = NULL;
    size_t k;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));

    for (k = 0; k < TEST_INPUT_COUNT; k++)
    {
        const test_input_t *in = &test_inputs[k];
        char *expected = test_parse_dump(dialect, in->data, in->len);
        amark_parser_t *parser = NULL;

        NAOS_TRACE_PUSH("input %u", (unsigned)k);
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_create(dialect, NULL, &parser));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, in->data, in->len));
        test_finish_and_check(parser, expected);
        amark_parser_destroy(parser);
        NAOS_TRACE_POP();

        test_tree_dump_free(expected);
    }

    /* 代表の入力の一括パースの結果そのもの */
    {
        char *dump = test_parse_dump(dialect, test_basic_input, TEST_BASIC_LEN);

        NAOS_CHECK_STR_EQ(test_basic_dump, dump);
        test_tree_dump_free(dump);
    }

    amark_dialect_destroy(dialect);
}

/* ---- 長さ 0 と参照先のない入力（2.5、2.6） ---- */

NAOS_TEST(zero_length_feed_does_nothing)
{
    amark_dialect_t *dialect = NULL;
    amark_parser_t *parser = NULL;
    size_t i;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_create(dialect, NULL, &parser));

    /* 各バイトの間に長さ 0 の断片（参照先なしとありの両方）を挟んでも結果は変わらない */
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_parser_feed(parser, NULL, 0));
    for (i = 0; i < TEST_BASIC_LEN; i++)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, test_basic_input + i, 1));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, NULL, 0));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, "zz", 0));
    }
    test_finish_and_check(parser, test_basic_dump);

    /* 長さ 0 だけの供給は空の文書 */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_reset(parser));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_parser_feed(parser, NULL, 0));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_parser_feed(parser, "x", 0));
    test_finish_and_check(parser, "(document)");

    /* 供給なしの終了も空の文書（2.8） */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_reset(parser));
    test_finish_and_check(parser, "(document)");

    amark_parser_destroy(parser);
    amark_dialect_destroy(dialect);
}

NAOS_TEST(null_data_is_rejected_without_state_change)
{
    amark_dialect_t *dialect = NULL;
    amark_parser_t *parser = NULL;
    amark_node_t *doc = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_create(dialect, NULL, &parser));

    /* 未完成の行と CR の途中で拒否しても、続きの供給は拒否がなかった場合と同じ */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, "ab\r", 3));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_parser_feed(parser, NULL, 1));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_parser_feed(parser, NULL, SIZE_MAX));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, "\ncd\xE3\x81", 5));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_parser_feed(parser, NULL, 2));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, "\x82", 1));
    test_finish_and_check(parser, "(document (paragraph (text \"ab\\ncd\xE3\x81\x82\")))");

    /* NULL のパーサと NULL の出力先 */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_reset(parser));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_parser_feed(NULL, "x", 1));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_parser_feed(NULL, NULL, 0));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_parser_finish(NULL, &doc));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_parser_finish(parser, NULL));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_parser_reset(NULL));
    NAOS_CHECK_NULL(doc);

    /* 拒否の後もパーサは Ready のまま */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, "q", 1));
    test_finish_and_check(parser, "(document (paragraph (text \"q\")))");

    /* 一括パースの引数の検査。*doc は変わらない */
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_parser_parse(NULL, "x", 1, NULL, &doc));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_parser_parse(dialect, NULL, 1, NULL, &doc));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_parser_parse(dialect, "x", 1, NULL, NULL));
    NAOS_CHECK_NULL(doc);

    amark_parser_destroy(parser);
    amark_dialect_destroy(dialect);
}

/* ---- 終了後の拒否とリセット（2.7、1.7） ---- */

NAOS_TEST(feed_and_finish_after_finish_are_rejected)
{
    amark_dialect_t *dialect = NULL;
    amark_parser_t *parser = NULL;
    amark_node_t *sentinel = (amark_node_t *)&dialect;
    amark_node_t *doc = sentinel;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_create(dialect, NULL, &parser));

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, "a", 1));
    test_finish_and_check(parser, "(document (paragraph (text \"a\")))");

    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_STATE, amark_parser_feed(parser, "b", 1));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_STATE, amark_parser_feed(parser, NULL, 0));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_STATE, amark_parser_finish(parser, &doc));
    NAOS_CHECK_PTR_EQ(sentinel, doc);
    /* 拒否を繰り返しても状態は変わらない */
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_STATE, amark_parser_finish(parser, &doc));
    NAOS_CHECK_PTR_EQ(sentinel, doc);

    /* リセットで Ready に戻り、拒否された入力は残っていない */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_reset(parser));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, "c", 1));
    test_finish_and_check(parser, "(document (paragraph (text \"c\")))");

    amark_parser_destroy(parser);
    amark_dialect_destroy(dialect);
}

NAOS_TEST(reset_allows_reuse)
{
    amark_dialect_t *dialect = NULL;
    amark_parser_t *parser = NULL;
    size_t round;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_create(dialect, NULL, &parser));

    /* Ready のままのリセット */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_reset(parser));

    /* 解析の途中のリセットは未完成の文書と保留中の入力（未完成の行、CR、途切れた多バイト文字）を捨てる */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, "zzz\nyy\r", 7));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_reset(parser));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, "\nq", 2));
    test_finish_and_check(parser, "(document (paragraph (text \"q\")))");

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_reset(parser));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, "w\xE3\x81", 3));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_reset(parser));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, "\x82", 1));
    test_finish_and_check(parser, "(document (paragraph (text \"" R "\")))");

    /* リセットで BOM の判定が入力の先頭に戻る */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_reset(parser));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, "\xEF\xBB", 2));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_reset(parser));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser,
                                                    "\xEF\xBB\xBF"
                                                    "b",
                                                    4));
    test_finish_and_check(parser, "(document (paragraph (text \"b\")))");

    /* 終了とリセットの繰り返し */
    for (round = 0; round < 8u; round++)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_reset(parser));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, test_basic_input, TEST_BASIC_LEN));
        test_finish_and_check(parser, test_basic_dump);
    }

    amark_parser_destroy(parser);
    amark_dialect_destroy(dialect);
}

/* ---- 生成・オプション・破棄（1.1〜1.6） ---- */

NAOS_TEST(options_defaults_and_range)
{
    amark_dialect_t *dialect = NULL;
    amark_parser_t *sentinel = (amark_parser_t *)&dialect;
    amark_parser_t *parser = sentinel;
    amark_parser_options_t opts;
    size_t live;

    /* 初期化は全項目を既定値にする */
    memset(&opts, 0xA5, sizeof(opts));
    amark_parser_options_init(&opts);
    NAOS_CHECK_UINT_EQ(AMARK_PARSER_DEFAULT_MAX_NESTING_DEPTH, opts.max_nesting_depth);
    NAOS_CHECK_UINT_EQ(AMARK_PARSER_DEFAULT_MAX_BRACKET_DEPTH, opts.max_bracket_depth);
    NAOS_CHECK_UINT_EQ(1000u, opts.max_nesting_depth);
    NAOS_CHECK_UINT_EQ(1000u, opts.max_bracket_depth);
    amark_parser_options_init(NULL);

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
    live = test_allocator_stats().live;

    /* 範囲外のオプションと NULL 引数: 生成せず、方言を凍結せず、*parser を変えない */
    opts.max_nesting_depth = 0;
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_parser_create(dialect, &opts, &parser));
    amark_parser_options_init(&opts);
    opts.max_bracket_depth = 0;
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_parser_create(dialect, &opts, &parser));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_parser_create(NULL, NULL, &parser));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_parser_create(dialect, NULL, NULL));
    NAOS_CHECK_PTR_EQ(sentinel, parser);
    NAOS_CHECK_FALSE(amark_dialect_is_frozen(dialect));
    NAOS_CHECK_UINT_EQ(live, test_allocator_stats().live);

    /* 一括パースも範囲外のオプションを拒否する */
    {
        amark_node_t *doc = NULL;

        NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_parser_parse(dialect, "x", 1, &opts, &doc));
        NAOS_CHECK_NULL(doc);
    }

    /* オプションなしは既定値で生成し、方言を凍結する */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_create(dialect, NULL, &parser));
    NAOS_CHECK_TRUE(parser != sentinel);
    NAOS_CHECK_TRUE(amark_dialect_is_frozen(dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, "a", 1));
    test_finish_and_check(parser, "(document (paragraph (text \"a\")))");
    amark_parser_destroy(parser);

    /* 範囲の端（1 と SIZE_MAX）は受け入れる。オプションは複製され、生成の後の変更は影響しない */
    opts.max_nesting_depth = 1;
    opts.max_bracket_depth = SIZE_MAX;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_create(dialect, &opts, &parser));
    opts.max_nesting_depth = 0;
    opts.max_bracket_depth = 0;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, "a\n\nb", 4));
    test_finish_and_check(parser, "(document (paragraph (text \"a\")) (paragraph (text \"b\")))");
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_reset(parser));
    amark_parser_destroy(parser);

    /* 凍結済みの方言からも生成できる。NULL の破棄は何もしない */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_create(dialect, NULL, &parser));
    amark_parser_destroy(parser);
    amark_parser_destroy(NULL);

    amark_dialect_destroy(dialect);
}

NAOS_TEST(destroy_releases_unfinished_parse)
{
    amark_dialect_t *dialect = NULL;
    amark_parser_t *parser = NULL;
    size_t live;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_freeze(dialect));
    live = test_allocator_stats().live;

    /* 未完成の段落、保留中の行、途切れた多バイト文字を持ったまま破棄する */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_create(dialect, NULL, &parser));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, "abc\n\ndef\nghi\xE3\x81", 14));
    amark_parser_destroy(parser);
    NAOS_CHECK_UINT_EQ(live, test_allocator_stats().live);

    /* Finished のパーサの破棄 */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_create(dialect, NULL, &parser));
    test_finish_and_check(parser, "(document)");
    amark_parser_destroy(parser);
    NAOS_CHECK_UINT_EQ(live, test_allocator_stats().live);

    amark_dialect_destroy(dialect);
}

/* ---- 返した文書の寿命（1.5、13.8、14.9） ---- */

NAOS_TEST(returned_documents_are_unaffected_by_reset_and_destroy)
{
    amark_dialect_t *dialect = NULL;
    amark_parser_t *parser = NULL;
    amark_node_t *first = NULL;
    amark_node_t *second = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_create(dialect, NULL, &parser));

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, test_basic_input, TEST_BASIC_LEN));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_finish(parser, &first));

    /* リセットと次の解析は前の文書に触れない */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_reset(parser));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, "x\n\ny", 4));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_finish(parser, &second));
    NAOS_CHECK_TRUE(first != second);
    test_check_dump(test_basic_dump, first);

    /* 解析の途中で破棄しても、返した文書に触れない */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_reset(parser));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, "zzz\nw", 5));
    amark_parser_destroy(parser);
    test_check_dump(test_basic_dump, first);
    test_check_dump("(document (paragraph (text \"x\")) (paragraph (text \"y\")))", second);

    amark_node_destroy(second);
    test_check_dump(test_basic_dump, first);
    amark_node_destroy(first);
    amark_dialect_destroy(dialect);
}

NAOS_TEST(standard_kind_document_outlives_parser_and_dialect)
{
    static const amark_node_kind_desc_t kind = {
        {"stream_box", 10}, AMARK_NODE_CATEGORY_BLOCK, AMARK_NODE_CONTENT_BLOCKS, false, NULL, NULL, NULL};
    amark_extension_desc_t desc;
    amark_extension_t *ext = NULL;
    amark_dialect_t *dialect = NULL;
    amark_parser_t *parser = NULL;
    amark_node_t *doc = NULL;
    amark_node_t *one_shot = NULL;
    amark_node_iter_t iter;
    size_t enters = 0;
    size_t exits = 0;

    /* 種別を登録する拡張を含む方言（方言の破棄で拡張と種別のレジストリも解放される） */
    memset(&desc, 0, sizeof(desc));
    desc.name = amark_slice_from_cstr("stream_ext");
    desc.node_kinds = &kind;
    desc.node_kind_count = 1;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_extension_create(&desc, &ext));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, ext));

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_create(dialect, NULL, &parser));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, test_basic_input, TEST_BASIC_LEN));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_finish(parser, &doc));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(dialect, "p\xE3\x81", 3, NULL, &one_shot));

    amark_parser_destroy(parser);
    amark_dialect_destroy(dialect);

    /* パーサと方言の破棄の後も走査できる */
    amark_node_iter_init(&iter, doc);
    while (amark_node_iter_next(&iter) != AMARK_NODE_ITER_DONE)
    {
        amark_node_t *node = amark_node_iter_get_node(&iter);

        NAOS_CHECK_TRUE(amark_node_get_type(node) != AMARK_NODE_EXTENSION);
        NAOS_CHECK_PTR_EQ(amark_node_kind_get_standard(amark_node_get_type(node)), amark_node_get_kind(node));
        if (amark_node_iter_get_event(&iter) == AMARK_NODE_ITER_ENTER)
        {
            enters++;
        }
        else
        {
            exits++;
        }
    }
    /* 文書、段落 2 つ、テキスト 2 つ（テキストは葉なので EXIT を報告しない） */
    NAOS_CHECK_UINT_EQ(5u, enters);
    NAOS_CHECK_UINT_EQ(3u, exits);
    test_check_dump(test_basic_dump, doc);
    test_check_dump("(document (paragraph (text \"p" R "\")))", one_shot);

    amark_node_destroy(doc);
    amark_node_destroy(one_shot);
}

/* ---- 確保の失敗注入（16.2 の網羅パターン。各回で NO_MEMORY か成功、後片付けの後に生存ブロック 0） ---- */

NAOS_TEST(create_failure_injection)
{
    amark_parser_t *sentinel = (amark_parser_t *)&sentinel;
    size_t successes;
    size_t failures = 0;

    for (successes = 0;; successes++)
    {
        amark_dialect_t *dialect = NULL;
        amark_parser_t *parser = sentinel;
        amark_error_t err;

        test_allocator_install();
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));

        test_allocator_fail_after(successes);
        err = amark_parser_create(dialect, NULL, &parser);
        test_allocator_never_fail();

        NAOS_NOTE("successes %u", (unsigned)successes);
        if (err == AMARK_OK)
        {
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, "a", 1));
            test_finish_and_check(parser, "(document (paragraph (text \"a\")))");
            amark_parser_destroy(parser);
            amark_dialect_destroy(dialect);
            NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
            break;
        }

        failures++;
        NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, err);
        NAOS_CHECK_PTR_EQ(sentinel, parser);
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

NAOS_TEST(feed_finish_failure_injection)
{
    amark_node_t *sentinel = (amark_node_t *)&sentinel;
    size_t successes;
    size_t failures = 0;

    for (successes = 0;; successes++)
    {
        amark_dialect_t *dialect = NULL;
        amark_parser_t *parser = NULL;
        amark_node_t *doc = sentinel;
        amark_error_t err;

        test_allocator_install();
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_create(dialect, NULL, &parser));

        /* 断片の境界が行の途中にある 3 回の供給と終了 */
        test_allocator_fail_after(successes);
        err = amark_parser_feed(parser, test_basic_input, 5);
        if (err == AMARK_OK)
        {
            err = amark_parser_feed(parser, test_basic_input + 5, 9);
        }
        if (err == AMARK_OK)
        {
            err = amark_parser_feed(parser, test_basic_input + 14, TEST_BASIC_LEN - 14);
        }
        if (err == AMARK_OK)
        {
            err = amark_parser_finish(parser, &doc);
        }
        test_allocator_never_fail();

        NAOS_NOTE("successes %u", (unsigned)successes);
        if (err == AMARK_OK)
        {
            test_check_dump(test_basic_dump, doc);
            amark_node_destroy(doc);
            amark_parser_destroy(parser);
            amark_dialect_destroy(dialect);
            NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
            break;
        }

        failures++;
        NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, err);
        NAOS_CHECK_PTR_EQ(sentinel, doc);

        /* 失敗状態ではリセットまで供給と終了を拒否する */
        NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_STATE, amark_parser_feed(parser, "x", 1));
        NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_STATE, amark_parser_finish(parser, &doc));
        NAOS_CHECK_PTR_EQ(sentinel, doc);

        /* 偶数回はリセットして再利用し、奇数回は失敗状態のまま破棄する */
        if ((successes % 2u) == 0u)
        {
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_reset(parser));
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, test_basic_input, TEST_BASIC_LEN));
            test_finish_and_check(parser, test_basic_dump);
        }

        amark_parser_destroy(parser);
        amark_dialect_destroy(dialect);
        NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
        if (failures > 10000u)
        {
            NAOS_FAIL("失敗注入が終わらない");
            break;
        }
    }

    NAOS_CHECK_UINT_GT(failures, 0u);
}

NAOS_TEST(reset_failure_injection)
{
    size_t successes;

    for (successes = 0;; successes++)
    {
        amark_dialect_t *dialect = NULL;
        amark_parser_t *parser = NULL;
        amark_node_t *doc = NULL;
        amark_error_t err;

        test_allocator_install();
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_create(dialect, NULL, &parser));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, "abc\nd", 5));

        test_allocator_fail_after(successes);
        err = amark_parser_reset(parser);
        test_allocator_never_fail();

        NAOS_NOTE("successes %u", (unsigned)successes);
        if (err != AMARK_OK)
        {
            /* 解析の開始に失敗したら Failed のまま。次のリセットで戻る */
            NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, err);
            NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_STATE, amark_parser_feed(parser, "x", 1));
            NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_STATE, amark_parser_finish(parser, &doc));
            NAOS_CHECK_NULL(doc);
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_reset(parser));
        }

        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, "q", 1));
        test_finish_and_check(parser, "(document (paragraph (text \"q\")))");
        amark_parser_destroy(parser);
        amark_dialect_destroy(dialect);
        NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);

        if (err == AMARK_OK)
        {
            break;
        }
        if (successes > 1000u)
        {
            NAOS_FAIL("失敗注入が終わらない");
            break;
        }
    }
}

NAOS_TEST(parse_failure_injection)
{
    amark_node_t *sentinel = (amark_node_t *)&sentinel;
    size_t successes;
    size_t failures = 0;

    for (successes = 0;; successes++)
    {
        amark_dialect_t *dialect = NULL;
        amark_node_t *doc = sentinel;
        amark_error_t err;

        test_allocator_install();
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));

        test_allocator_fail_after(successes);
        err = amark_parser_parse(dialect, test_basic_input, TEST_BASIC_LEN, NULL, &doc);
        test_allocator_never_fail();

        NAOS_NOTE("successes %u", (unsigned)successes);
        if (err == AMARK_OK)
        {
            test_check_dump(test_basic_dump, doc);
            amark_node_destroy(doc);
            amark_dialect_destroy(dialect);
            NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
            break;
        }

        failures++;
        NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, err);
        NAOS_CHECK_PTR_EQ(sentinel, doc);
        amark_dialect_destroy(dialect);
        NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
        if (failures > 10000u)
        {
            NAOS_FAIL("失敗注入が終わらない");
            break;
        }
    }

    NAOS_CHECK_UINT_GT(failures, 0u);
}

/* clang-format off */
NAOS_SUITE(parser_stream,
    NAOS_SET_SETUP(install_allocator),
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(every_two_way_split_matches_one_shot),
    NAOS_ADD_TEST(byte_at_a_time_matches_one_shot),
    NAOS_ADD_TEST(block_syntax_inputs_split_match_one_shot),
    NAOS_ADD_TEST(one_shot_parse_matches_create_feed_finish),
    NAOS_ADD_TEST(zero_length_feed_does_nothing),
    NAOS_ADD_TEST(null_data_is_rejected_without_state_change),
    NAOS_ADD_TEST(feed_and_finish_after_finish_are_rejected),
    NAOS_ADD_TEST(reset_allows_reuse),
    NAOS_ADD_TEST(options_defaults_and_range),
    NAOS_ADD_TEST(destroy_releases_unfinished_parse),
    NAOS_ADD_TEST(returned_documents_are_unaffected_by_reset_and_destroy),
    NAOS_ADD_TEST(standard_kind_document_outlives_parser_and_dialect),
    NAOS_ADD_TEST(create_failure_injection),
    NAOS_ADD_TEST(feed_finish_failure_injection),
    NAOS_ADD_TEST(reset_failure_injection),
    NAOS_ADD_TEST(parse_failure_injection)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(parser_stream)
)
/* clang-format on */
