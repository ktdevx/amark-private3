/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * デリミタスタックとデリミタ処理のテスト。テスト用のデリミタの構文（support/test_syntax.h の強調相当・
 * 取り消し線相当・波線相当など）を方言に入れて解析し、木のダンプと構文が書く記録を期待値と比べる。
 * 強調相当の CommonMark の代表例の木、同じ処理器・同じ文字だけが照合されること、取り消し線相当の木、
 * 不一致の残りがテキストになること、開けも閉じもできない並びが積まれないこと、進まない呼び出しで積んだ
 * デリミタが取り消されること、照合規則の呼び出し回数が分類の下限によってデリミタ数に線形であること、
 * 契約違反と確保の失敗を確かめる。
 */
#include <amark/dialect.h>
#include <amark/error.h>
#include <amark/inline_syntax.h>
#include <amark/memory.h>
#include <amark/node.h>
#include <amark/parser.h>
#include <amark/slice.h>

#include <naos/naos.h>

#include "support/test_allocator.h"
#include "support/test_syntax.h"
#include "support/test_tree_dump.h"

#include <stddef.h>
#include <string.h>

/* 文字列リテラルとその長さ */
#define LIT(s) (s), (sizeof(s) - 1)

/* ---- 補助 ---- */

/* インライン構文 ids[0, count) を拡張 "test_delimiter"（種別 strikethrough・wave を持つ）に入れた方言を作る */
static amark_dialect_t *test_delimiter_dialect(const test_inline_syntax_id_t *ids, size_t count)
{
    const amark_inline_syntax_t *syntaxes[TEST_INLINE_SYNTAX_COUNT];
    amark_dialect_t *dialect = NULL;
    size_t i;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
    NAOS_REQUIRE_UINT_LE(count, (size_t)TEST_INLINE_SYNTAX_COUNT);
    for (i = 0; i < count; i++)
    {
        syntaxes[i] = test_syntax_inline(ids[i]);
        NAOS_REQUIRE_NOT_NULL(syntaxes[i]);
    }

    NAOS_REQUIRE_INT_EQ(AMARK_OK, test_syntax_add_delimiter_extension(dialect, "test_delimiter", syntaxes, count));

    return dialect;
}

/* dialect で data を解析した文書のダンプが expected と一致することを確かめる */
static void test_expect(amark_dialect_t *dialect, const char *data, size_t len, const char *expected)
{
    amark_node_t *doc = NULL;
    char *dump;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(dialect, data, len, NULL, &doc));
    NAOS_REQUIRE_NOT_NULL(doc);
    dump = test_tree_dump_create(doc);
    NAOS_REQUIRE_NOT_NULL(dump);
    NAOS_CHECK_STR_EQ(expected, dump);
    test_tree_dump_free(dump);
    amark_node_destroy(doc);
}

/* 1 つの段落 "(document (paragraph <inlines>))" のダンプを期待する */
static void test_expect_paragraph(amark_dialect_t *dialect, const char *data, const char *inlines)
{
    char expected[512];
    size_t prefix = strlen("(document (paragraph ");
    size_t len = strlen(inlines);

    NAOS_REQUIRE_UINT_LT(prefix + len + 3u, sizeof(expected));
    memcpy(expected, "(document (paragraph ", prefix);
    memcpy(expected + prefix, inlines, len);
    memcpy(expected + prefix + len, "))", 3);
    test_expect(dialect, data, strlen(data), expected);
}

NAOS_SETUP(install_allocator)
{
    test_allocator_install();
    test_syntax_log_reset();
    test_syntax_state_reset();
}

NAOS_TEARDOWN(restore_default)
{
    /* どのテストも後片付けの後に生存ブロックを残さない */
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
    test_allocator_uninstall();
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_allocator_set(NULL));
}

/* ---- 強調相当（10.1〜10.3） ---- */

NAOS_TEST(emphasis_representative_examples)
{
    static const test_inline_syntax_id_t ids[] = {TEST_INLINE_EMPHASIS};
    amark_dialect_t *dialect = test_delimiter_dialect(ids, 1);

    test_expect_paragraph(dialect, "*foo*", "(emphasis (text \"foo\"))");
    test_expect_paragraph(dialect, "**foo**", "(strong (text \"foo\"))");
    test_expect_paragraph(dialect, "***foo***", "(emphasis (strong (text \"foo\")))");
    test_expect_paragraph(dialect, "*foo**bar**baz*",
                          "(emphasis (text \"foo\") (strong (text \"bar\")) (text \"baz\"))");
    test_expect_paragraph(dialect, "*foo**bar*", "(emphasis (text \"foo**bar\"))");
    test_expect_paragraph(dialect, "**foo*", "(text \"*\") (emphasis (text \"foo\"))");
    test_expect_paragraph(dialect, "*foo**", "(emphasis (text \"foo\")) (text \"*\")");
    test_expect_paragraph(dialect, "*****a*****", "(emphasis (strong (strong (text \"a\"))))");
    test_expect_paragraph(dialect, "x *a* y **b** z",
                          "(text \"x \") (emphasis (text \"a\")) (text \" y \") "
                          "(strong (text \"b\")) (text \" z\")");
    test_expect_paragraph(dialect, "_foo_ *bar*", "(emphasis (text \"foo\")) (text \" \") (emphasis (text \"bar\"))");

    /* 囲む範囲には、間のテキストとノードがすべて子として移る */
    test_expect_paragraph(dialect, "*a _b_ c*", "(emphasis (text \"a \") (emphasis (text \"b\")) (text \" c\"))");

    amark_dialect_destroy(dialect);
}

NAOS_TEST(only_same_character_and_same_handler_match)
{
    static const test_inline_syntax_id_t ids[] = {TEST_INLINE_EMPHASIS, TEST_INLINE_STRIKE, TEST_INLINE_WAVE};
    amark_dialect_t *dialect = test_delimiter_dialect(ids, 3);

    /* 同じ処理器でも文字が違えば一致しない */
    test_expect_paragraph(dialect, "*foo_", "(text \"*foo_\")");
    test_expect_paragraph(dialect, "_foo*", "(text \"_foo*\")");
    test_expect_paragraph(dialect, "*a _b* c_", "(emphasis (text \"a _b\")) (text \" c_\")");

    /* 同じ文字 "~" でも処理器（取り消し線相当と波線相当）が違えば一致しない */
    test_syntax_log_reset();
    test_expect_paragraph(dialect, "~~~a~~~", "(wave (text \"a\"))");
    NAOS_CHECK_STR_EQ("wv(paragraph,3) ", test_syntax_log_get());
    test_expect_paragraph(dialect, "~~a~~~", "(text \"~~a~~~\")");
    test_expect_paragraph(dialect, "~~~a~~", "(text \"~~~a~~\")");

    amark_dialect_destroy(dialect);
}

/* ---- 取り消し線相当（10.2） ---- */

NAOS_TEST(strikethrough_like_trees)
{
    static const test_inline_syntax_id_t ids[] = {TEST_INLINE_STRIKE, TEST_INLINE_EMPHASIS};
    amark_dialect_t *dialect = test_delimiter_dialect(ids, 2);

    test_expect_paragraph(dialect, "~~a~~", "(strikethrough (text \"a\"))");
    test_expect_paragraph(dialect, "~a~", "(strikethrough (text \"a\"))");
    test_expect_paragraph(dialect, "x ~~a *b* c~~ y",
                          "(text \"x \") (strikethrough (text \"a \") (emphasis (text \"b\")) (text \" c\")) "
                          "(text \" y\")");

    /* 長さが違えば一致しない。3 個以上の並びはテキスト */
    test_expect_paragraph(dialect, "~~a~", "(text \"~~a~\")");
    test_expect_paragraph(dialect, "~a~~ ~b~", "(text \"~a~~ \") (strikethrough (text \"b\"))");
    test_expect_paragraph(dialect, "~~~a~~~", "(text \"~~~a~~~\")");

    /*
     * 分類は長さごと: 長さ 2 の両用の閉じ側 "~~" が長さ 1 の "~" と一致しなくても、長さ 1 の閉じ側は
     * その下の "~" を探せる（分類が 1 つなら下限に阻まれてテキストになる）
     */
    test_expect_paragraph(dialect, "~a~~b~", "(strikethrough (text \"a~~b\"))");
    test_expect_paragraph(dialect, "~~a~b~~", "(strikethrough (text \"a~b\"))");

    amark_dialect_destroy(dialect);
}

/* ---- 不一致の残り（10.3、10.5） ---- */

NAOS_TEST(unmatched_delimiters_remain_as_text)
{
    static const test_inline_syntax_id_t ids[] = {TEST_INLINE_EMPHASIS};
    amark_dialect_t *dialect = test_delimiter_dialect(ids, 1);

    test_syntax_log_reset();
    test_expect_paragraph(dialect, "**a", "(text \"**a\")");
    test_expect_paragraph(dialect, "a**", "(text \"a**\")");
    test_expect_paragraph(dialect, "*a **b", "(text \"*a **b\")");

    /* 開けも閉じもできない並びは積まれず、照合されない */
    test_syntax_log_reset();
    test_expect_paragraph(dialect, "a * b ** c", "(text \"a * b ** c\")");
    NAOS_CHECK_UINT_EQ(0u, test_syntax_delimiter_match_count());

    /* 使い切らなかった側の残りの個数だけがテキストになる */
    test_expect_paragraph(dialect, "***a*", "(text \"**\") (emphasis (text \"a\"))");
    test_expect_paragraph(dialect, "*a***", "(emphasis (text \"a\")) (text \"**\")");
    test_expect_paragraph(dialect, "****a**", "(text \"**\") (strong (text \"a\"))");

    /* デリミタは対象をまたがない（段落ごとに処理される） */
    test_expect(dialect, LIT("*a\n\nb*"), "(document (paragraph (text \"*a\")) (paragraph (text \"b*\")))");

    amark_dialect_destroy(dialect);
}

/* ---- 取り消された呼び出しで積んだデリミタ（9.4） ---- */

NAOS_TEST(delimiters_pushed_by_undone_calls_are_removed)
{
    static const test_inline_syntax_id_t ids[] = {TEST_INLINE_DELIM_DECLINE, TEST_INLINE_EMPHASIS};
    amark_dialect_t *dialect = test_delimiter_dialect(ids, 2);

    /*
     * "=" は積んでから処理しなかったと答えるので、積んだデリミタも取り消され、"=" の 2 つは照合されずに
     * テキストになる（取り消しの前後の強調は処理される）
     */
    test_syntax_log_reset();
    test_expect_paragraph(dialect, "*x* =a= *y*", "(emphasis (text \"x\")) (text \" =a= \") (emphasis (text \"y\"))");
    NAOS_CHECK_STR_EQ("dd(o) dd(o) ", test_syntax_log_get());

    amark_dialect_destroy(dialect);
}

/* ---- 照合規則の呼び出し回数の線形性（10.4、15.1） ---- */

/*
 * "*a " を n 回と "a**a " を n 回並べた入力を解析し、match の呼び出し回数を返す。"*a" は開くだけの長さ 1、
 * "a**a" は両用の長さ 2 で、両用の閉じ側は rule of 3 で "*a" と一致しない。分類の下限がなければ、一致しない
 * 閉じ側のたびにすべての "*a" を探し直して二乗になる
 */
static size_t test_count_matches(size_t n)
{
    static const test_inline_syntax_id_t ids[] = {TEST_INLINE_EMPHASIS};
    amark_dialect_t *dialect = test_delimiter_dialect(ids, 1);
    amark_node_t *doc = NULL;
    size_t len = n * 3u + n * 5u;
    char *input = (char *)amark_malloc(len);
    size_t i;
    size_t matches;

    NAOS_REQUIRE_NOT_NULL(input);
    for (i = 0; i < n; i++)
    {
        memcpy(input + i * 3u, "*a ", 3);
        memcpy(input + n * 3u + i * 5u, "a**a ", 5);
    }

    test_syntax_log_reset();
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(dialect, input, len, NULL, &doc));
    matches = test_syntax_delimiter_match_count();

    amark_node_destroy(doc);
    amark_free(input);
    amark_dialect_destroy(dialect);

    return matches;
}

NAOS_TEST(match_calls_are_linear_by_class_bottoms)
{
    size_t n = 500u;
    size_t calls1 = test_count_matches(n);
    size_t calls2 = test_count_matches(2u * n);

    NAOS_CHECK_UINT_GT(calls1, 0u);
    NAOS_CHECK_UINT_LE(calls2 * 2u, calls1 * 5u);

    /* デリミタの数（3n）の定数倍に収まる */
    NAOS_CHECK_UINT_LE(calls2, 3u * (2u * n) * 2u);
}

/* ---- 契約違反（10.1）と確保の失敗 ---- */

NAOS_TEST(push_delimiter_contract_violations)
{
    static const test_inline_syntax_id_t bad_delim[] = {TEST_INLINE_BAD_DELIM};
    static const test_inline_syntax_id_t bad_create[] = {TEST_INLINE_BAD_CREATE};
    amark_dialect_t *dialect = test_delimiter_dialect(bad_delim, 1);
    amark_node_t *doc = NULL;

    /*
     * 処理器が NULL、関数が欠けた処理器、長さ 0、残りを超える長さ、並びでない長さ、非 ASCII のバイトの並びは
     * すべて拒否され、解析が失敗する
     */
    test_syntax_log_reset();
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_parser_parse(dialect, LIT("x#\xC3\xA9"), NULL, &doc));
    NAOS_CHECK_NULL(doc);
    NAOS_CHECK_STR_EQ("bd(xxxxxx) ", test_syntax_log_get());
    amark_dialect_destroy(dialect);

    /*
     * create の中の出力の文脈関数（append_text、append_node、push_delimiter）は契約違反で拒否され、
     * 解析が失敗する。解析中のブロックの問い合わせは create の中でも有効
     */
    dialect = test_delimiter_dialect(bad_create, 1);
    test_syntax_log_reset();
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_parser_parse(dialect, LIT("'a'"), NULL, &doc));
    NAOS_CHECK_NULL(doc);
    NAOS_CHECK_STR_EQ("bc(xxxo,paragraph) ", test_syntax_log_get());
    amark_dialect_destroy(dialect);
}

NAOS_TEST(create_failures_and_invalid_nodes)
{
    static const test_inline_syntax_id_t ids[] = {TEST_INLINE_BAD_NODE_CREATE};
    amark_dialect_t *dialect = test_delimiter_dialect(ids, 1);
    amark_node_t *doc = NULL;

    /*
     * 親を持つノード（解析中のブロック）と解析中の文書は所有を引き取らず（破棄せず）に
     * AMARK_ERROR_INVALID_ARGUMENT で解析を失敗させる。木は二重に破棄されず、メモリも漏れない
     */
    test_syntax_log_reset();
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_parser_parse(dialect, LIT("\"a\""), NULL, &doc));
    NAOS_CHECK_NULL(doc);
    NAOS_CHECK_STR_EQ("bn(0) ", test_syntax_log_get());

    test_syntax_log_reset();
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_parser_parse(dialect, LIT("\"\"a\"\""), NULL, &doc));
    NAOS_CHECK_NULL(doc);
    NAOS_CHECK_STR_EQ("bn(1) ", test_syntax_log_get());

    /* create のエラーはそのまま解析の結果になり、*node に書かれた木の外のノードはエンジンが破棄する */
    test_syntax_log_reset();
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_STATE, amark_parser_parse(dialect, LIT("\"\"\"a\"\"\""), NULL, &doc));
    NAOS_CHECK_NULL(doc);
    NAOS_CHECK_STR_EQ("bn(2) ", test_syntax_log_get());

    amark_dialect_destroy(dialect);
}

/*
 * "*" を n 個、"a"、"*" を n 個並べた入力を解析し、確保したバイト数を返す（n / 2 段の strong と emphasis の
 * 入れ子）。デリミタの text ノードの literal を一致のたびに設定し直すと、並びの長さの二乗になる
 */
static size_t test_nested_bytes(size_t n)
{
    static const test_inline_syntax_id_t ids[] = {TEST_INLINE_EMPHASIS};
    amark_dialect_t *dialect = test_delimiter_dialect(ids, 1);
    amark_node_t *doc = NULL;
    size_t len = 2u * n + 1u;
    char *input = (char *)amark_malloc(len);
    size_t before;
    size_t bytes;

    NAOS_REQUIRE_NOT_NULL(input);
    memset(input, '*', len);
    input[n] = 'a';

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_freeze(dialect));
    before = test_allocator_stats().bytes_total;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(dialect, input, len, NULL, &doc));
    bytes = test_allocator_stats().bytes_total - before;

    amark_node_destroy(doc);
    amark_free(input);
    amark_dialect_destroy(dialect);

    return bytes;
}

NAOS_TEST(allocated_bytes_are_linear_in_run_length)
{
    size_t n = 2000u;
    size_t bytes1 = test_nested_bytes(n);
    size_t bytes2 = test_nested_bytes(2u * n);

    NAOS_CHECK_UINT_GT(bytes1, 0u);
    NAOS_CHECK_UINT_LE(bytes2 * 2u, bytes1 * 5u);
}

NAOS_TEST(allocation_failures_during_delimiter_processing)
{
    static const test_inline_syntax_id_t ids[] = {TEST_INLINE_EMPHASIS, TEST_INLINE_STRIKE};
    static const char input[] = "*a **b** c* ~~d~~ ***e* _f\n\n**g*";
    amark_dialect_t *dialect = test_delimiter_dialect(ids, 2);
    size_t successes;
    size_t failures = 0;

    /* 各回で確保失敗のエラーか成功のどちらかであり、失敗時に文書を返さず、メモリを漏らさない */
    for (successes = 0;; successes++)
    {
        amark_node_t *doc = NULL;
        amark_error_t err;

        test_allocator_fail_after(successes);
        err = amark_parser_parse(dialect, input, sizeof(input) - 1, NULL, &doc);
        test_allocator_never_fail();

        if (err == AMARK_OK)
        {
            NAOS_CHECK_NOT_NULL(doc);
            amark_node_destroy(doc);
            break;
        }

        NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, err);
        NAOS_CHECK_NULL(doc);
        failures++;
        if (failures > 10000u)
        {
            NAOS_FAIL("失敗注入が終わらない");
            break;
        }
    }

    NAOS_CHECK_UINT_GT(failures, 0u);
    test_expect(dialect, input, sizeof(input) - 1,
                "(document (paragraph (emphasis (text \"a \") (strong (text \"b\")) (text \" c\")) (text \" \") "
                "(strikethrough (text \"d\")) (text \" **\") (emphasis (text \"e\")) (text \" _f\")) "
                "(paragraph (text \"*\") (emphasis (text \"g\"))))");
    amark_dialect_destroy(dialect);
}

/* clang-format off */
NAOS_SUITE(inline_delimiter,
    NAOS_SET_SETUP(install_allocator),
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(emphasis_representative_examples),
    NAOS_ADD_TEST(only_same_character_and_same_handler_match),
    NAOS_ADD_TEST(strikethrough_like_trees),
    NAOS_ADD_TEST(unmatched_delimiters_remain_as_text),
    NAOS_ADD_TEST(delimiters_pushed_by_undone_calls_are_removed),
    NAOS_ADD_TEST(match_calls_are_linear_by_class_bottoms),
    NAOS_ADD_TEST(push_delimiter_contract_violations),
    NAOS_ADD_TEST(create_failures_and_invalid_nodes),
    NAOS_ADD_TEST(allocated_bytes_are_linear_in_run_length),
    NAOS_ADD_TEST(allocation_failures_during_delimiter_processing)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(inline_delimiter)
)
/* clang-format on */
