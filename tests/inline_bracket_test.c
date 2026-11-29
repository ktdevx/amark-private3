/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * ブラケットスタックのテスト。テスト用のブラケットの構文（support/test_syntax.h のリンク相当・画像相当など）を
 * 方言に入れて解析し、木のダンプと構文が書く記録を期待値と比べる。リンクと画像の閉じと中の強調、閉じの範囲の
 * デリミタだけが処理されること、リンクの後の無効化と画像では無効化しないこと、一致しない閉じ、残った開き、
 * 開きの直後の位置によるラベルの取り出しと定義テーブルからの参照の解決、深さの上限、取り消される呼び出しで
 * 積んだ開き、閉じた呼び出しを断る契約違反、引数の契約違反、確保の失敗、呼び出し回数と確保量の線形性を
 * 確かめる。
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

/* リンク相当の 3 つの構文（開き、画像の開き、閉じ） */
#define TEST_LINK_IDS TEST_INLINE_LINK_OPEN, TEST_INLINE_IMAGE_OPEN, TEST_INLINE_LINK_CLOSE

/* ---- 補助 ---- */

/*
 * インライン構文 ids[0, count) を拡張 "test_bracket" に入れた方言を作る。with_refs が真なら、参照定義相当の
 * 段落の内容の処理器を持つ拡張 "test_paragraph" も加える
 */
static amark_dialect_t *test_bracket_dialect(const test_inline_syntax_id_t *ids, size_t count, bool with_refs)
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

    NAOS_REQUIRE_INT_EQ(AMARK_OK, test_syntax_add_inline_extension(dialect, "test_bracket", syntaxes, count));
    if (with_refs)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, test_syntax_add_paragraph_extension(dialect));
    }

    return dialect;
}

/* dialect でオプション opts（NULL なら既定値）で data を解析した文書のダンプが expected と一致することを確かめる */
static void test_expect_with(amark_dialect_t *dialect, const amark_parser_options_t *opts, const char *data,
                             const char *expected)
{
    amark_node_t *doc = NULL;
    char *dump;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(dialect, data, strlen(data), opts, &doc));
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
    test_expect_with(dialect, NULL, data, expected);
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

/* ---- 閉じ（11.1、11.3） ---- */

NAOS_TEST(links_and_images_close_with_emphasis_inside)
{
    static const test_inline_syntax_id_t ids[] = {TEST_LINK_IDS, TEST_INLINE_EMPHASIS};
    amark_dialect_t *dialect = test_bracket_dialect(ids, 4, false);

    test_expect_paragraph(dialect, "[a](u)", "(link url=\"u\" (text \"a\"))");
    test_expect_paragraph(dialect, "![a](u)", "(image url=\"u\" (text \"a\"))");
    test_expect_paragraph(dialect, "[](u)", "(link url=\"u\")");

    /* 開きの後ろのテキストとノードがすべて子に移り、中の強調が処理される */
    test_expect_paragraph(dialect, "x [*a* b](u) y",
                          "(text \"x \") (link url=\"u\" (emphasis (text \"a\")) (text \" b\")) (text \" y\")");
    test_expect_paragraph(dialect, "![**a** b](u)", "(image url=\"u\" (strong (text \"a\")) (text \" b\"))");

    /* 閉じのノードは外側の強調の中に入る */
    test_expect_paragraph(dialect, "*[a](u)*", "(emphasis (link url=\"u\" (text \"a\")))");

    /* 閉じで処理するのは開きより上のデリミタだけ。開きの前の "*" と中の "*" は組にならずテキストに残る */
    test_expect_paragraph(dialect, "*[a*](u)", "(text \"*\") (link url=\"u\" (text \"a*\"))");

    /* 開きの文字は閉じるまでテキストとして木にあり、閉じでノードに置き換わる */
    test_expect_paragraph(dialect, "a ! b !c", "(text \"a ! b !c\")");

    amark_dialect_destroy(dialect);
}

/* ---- 無効化（11.4） ---- */

NAOS_TEST(links_deactivate_earlier_link_openers_but_images_do_not)
{
    static const test_inline_syntax_id_t ids[] = {TEST_LINK_IDS};
    amark_dialect_t *dialect = test_bracket_dialect(ids, 3, false);

    /* リンクの後、それより前のリンクの開きは無効になり、"]" で取り除かれてテキストになる */
    test_expect_paragraph(dialect, "[a [b](u) c](v)", "(text \"[a \") (link url=\"u\" (text \"b\")) (text \" c](v)\")");

    /* 画像の開きはリンクの後も有効 */
    test_expect_paragraph(dialect, "![a [b](u) c](v)",
                          "(image url=\"v\" (text \"a \") (link url=\"u\" (text \"b\")) (text \" c\"))");

    /* 画像の後はリンクの開きを無効にしない */
    test_expect_paragraph(dialect, "[a ![b](u) c](v)",
                          "(link url=\"v\" (text \"a \") (image url=\"u\" (text \"b\")) (text \" c\"))");

    /* 無効化は積んだ後の開きに及ばない */
    test_expect_paragraph(dialect, "[a](u) [b](v)",
                          "(link url=\"u\" (text \"a\")) (text \" \") (link url=\"v\" (text \"b\"))");

    /*
     * 無効にした開きを取り除いた後に同じ深さへ積んだ開きは有効（水位線はスタックの高さまで下がる）。
     * "[c](u)" の後で "[a" と "[b" が無効になり、"]" で "[b" が除かれた後の "[d" は有効なまま閉じられる
     */
    test_expect_paragraph(
        dialect, "[a [b [c](u)] [d](v)",
        "(text \"[a [b \") (link url=\"u\" (text \"c\")) (text \"] \") (link url=\"v\" (text \"d\"))");

    amark_dialect_destroy(dialect);
}

/* ---- 一致しない閉じと残った開き（11.5、11.6） ---- */

NAOS_TEST(unmatched_closers_and_remaining_openers_stay_as_text)
{
    static const test_inline_syntax_id_t ids[] = {TEST_LINK_IDS, TEST_INLINE_EMPHASIS};
    amark_dialect_t *dialect = test_bracket_dialect(ids, 4, false);

    /* 開きのない閉じはテキスト */
    test_expect_paragraph(dialect, "a]b", "(text \"a]b\")");

    /* 内容の終わりに残った開きはテキスト */
    test_expect_paragraph(dialect, "[a [b", "(text \"[a [b\")");
    test_expect_paragraph(dialect, "![a", "(text \"![a\")");

    /*
     * 一致しない閉じで取り除いた開きはテキストに残る。構文は取り除いてから処理しなかったと答えるが、
     * 取り除きは取り消されないので、次の "]" は開きを持たずテキストになる
     */
    test_syntax_log_reset();
    test_expect_paragraph(dialect, "[a] b](u)", "(text \"[a] b](u)\")");
    NAOS_CHECK_STR_EQ("lb(a) ", test_syntax_log_get());

    /* 取り除くのは指定した開きとそれより上だけで、下の開きは閉じられる */
    test_expect_paragraph(dialect, "[a [b] c](u)", "(link url=\"u\" (text \"a [b] c\"))");

    /* 残った開きのテキストは、内容の終わりのデリミタの処理で強調の子になる */
    test_expect_paragraph(dialect, "*[a*", "(emphasis (text \"[a\"))");

    amark_dialect_destroy(dialect);
}

/* ---- 開きの直後の位置によるラベルと参照の解決（11.2、8.1、8.2） ---- */

NAOS_TEST(labels_from_content_offset_resolve_references)
{
    static const test_inline_syntax_id_t ids[] = {TEST_LINK_IDS, TEST_INLINE_EMPHASIS};
    amark_dialect_t *dialect = test_bracket_dialect(ids, 4, true);
    const char *log;

    /*
     * ラベルは開きの直後から "]" までの内容（強調の記号を含む生の文字列）で、ブロック段階が定義テーブルに
     * 登録した値を URL にする。定義は使う位置より後ろにあってもよい（インライン段階はブロック段階の後）
     */
    test_syntax_log_reset();
    test_expect_with(dialect, NULL, "[foo]: /url\n[*b*]: /e\n\n[foo] [*b*] ![foo] [bar]\n\n[late]\n\n[late]: /z",
                     "(document (paragraph (link url=\"/url\" (text \"foo\")) (text \" \") "
                     "(link url=\"/e\" (emphasis (text \"b\"))) (text \" \") (image url=\"/url\" (text \"foo\")) "
                     "(text \" [bar]\")) (paragraph (link url=\"/z\" (text \"late\"))))");
    log = test_syntax_log_get();
    NAOS_CHECK_NOT_NULL(strstr(log, "lb(foo) lb(*b*) lb(foo) lb(bar) lb(late) "));

    /* 同じ鍵の 2 つ目の定義は既存の値を保つ */
    test_syntax_log_reset();
    test_expect_with(dialect, NULL, "[k]: /first\n[k]: /second\n\n[k]",
                     "(document (paragraph (link url=\"/first\" (text \"k\"))))");
    NAOS_CHECK_NOT_NULL(strstr(test_syntax_log_get(), "dup(k=/first) "));

    amark_dialect_destroy(dialect);
}

/* ---- 深さの上限（15.3） ---- */

NAOS_TEST(bracket_depth_limit_leaves_text_only)
{
    static const test_inline_syntax_id_t ids[] = {TEST_LINK_IDS, TEST_INLINE_PUSH_DECLINE};
    amark_dialect_t *dialect = test_bracket_dialect(ids, 4, false);
    amark_parser_options_t opts;

    amark_parser_options_init(&opts);
    test_expect_with(dialect, &opts, "[[a](u)", "(document (paragraph (text \"[\") (link url=\"u\" (text \"a\"))))");

    /* 上限 1 では 2 つ目の "[" は積まれずにテキストだけが残り、閉じは 1 つ目の開きと組になる */
    opts.max_bracket_depth = 1;
    test_expect_with(dialect, &opts, "[[a](u)", "(document (paragraph (link url=\"u\" (text \"[a\"))))");

    /* pushed は上限未満なら真、上限なら偽 */
    test_syntax_log_reset();
    test_expect_with(dialect, &opts, "{ [{", "(document (paragraph (text \"{ [{\")))");
    NAOS_CHECK_STR_EQ("pd(o,1) pd(o,0) ", test_syntax_log_get());

    amark_dialect_destroy(dialect);
}

/* ---- 取り消しとの関係（9.4） ---- */

NAOS_TEST(brackets_pushed_by_undone_calls_are_removed)
{
    static const test_inline_syntax_id_t ids[] = {TEST_LINK_IDS, TEST_INLINE_PUSH_DECLINE};
    amark_dialect_t *dialect = test_bracket_dialect(ids, 4, false);

    /*
     * "{" は積んでから処理しなかったと答えるので、積んだ開きもその text ノードも取り消され、"]" は "[" を
     * 閉じる。"{" はテキストになる
     */
    test_syntax_log_reset();
    test_expect_paragraph(dialect, "[a{b](u)", "(link url=\"u\" (text \"a{b\"))");
    NAOS_CHECK_STR_EQ("pd(o,1) ", test_syntax_log_get());

    test_expect_paragraph(dialect, "{a](u)", "(text \"{a](u)\")");

    amark_dialect_destroy(dialect);
}

NAOS_TEST(closing_in_a_declined_call_is_a_contract_violation)
{
    static const test_inline_syntax_id_t ids[] = {TEST_INLINE_LINK_OPEN, TEST_INLINE_CLOSE_DECLINE};
    amark_dialect_t *dialect = test_bracket_dialect(ids, 2, false);
    amark_node_t *doc = NULL;

    /* 閉じは木を組み替えて取り消せないので、閉じた呼び出しが採用されなければ解析は失敗する */
    test_syntax_log_reset();
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_parser_parse(dialect, LIT("x [a} y"), NULL, &doc));
    NAOS_CHECK_NULL(doc);
    NAOS_CHECK_STR_EQ("cd(o) ", test_syntax_log_get());

    /* 開きがなければ閉じずに処理しない（失敗しない） */
    test_expect_paragraph(dialect, "a}b", "(text \"a}b\")");

    amark_dialect_destroy(dialect);
}

/* ---- 契約違反 ---- */

NAOS_TEST(bracket_contract_violations)
{
    static const test_inline_syntax_id_t ids[] = {TEST_INLINE_LINK_OPEN, TEST_INLINE_BAD_BRACKET};
    amark_dialect_t *dialect = test_bracket_dialect(ids, 2, false);
    amark_node_t *doc = NULL;
    amark_node_t *node = NULL;

    /*
     * 長さ 0、残りを超える長さ、範囲外のフラグ、スタックにない開き、親を持つノード、多バイト文字を分ける
     * 長さはすべて拒否され、解析が失敗する（NULL の開きに渡したノードはエンジンが破棄し、親を持つノードは
     * 破棄しない。後片付けで生存ブロックが 0 になることを teardown で確かめる）
     */
    test_syntax_log_reset();
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_parser_parse(dialect, LIT("[x|\xC3\xA9"), NULL, &doc));
    NAOS_CHECK_NULL(doc);
    NAOS_CHECK_STR_EQ("bb(xxxxxx) ", test_syntax_log_get());

    /* スタックにない開きの取り除きと範囲外のフラグの無効化も解析を失敗させる */
    test_syntax_log_reset();
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_parser_parse(dialect, LIT("[a|r"), NULL, &doc));
    NAOS_CHECK_NULL(doc);
    NAOS_CHECK_STR_EQ("br ", test_syntax_log_get());

    test_syntax_log_reset();
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_parser_parse(dialect, LIT("[a|d"), NULL, &doc));
    NAOS_CHECK_NULL(doc);
    NAOS_CHECK_STR_EQ("bz ", test_syntax_log_get());

    amark_dialect_destroy(dialect);

    /* コールバックの外と NULL の引数: 問い合わせは無い値、操作は何もしないか AMARK_ERROR_INVALID_ARGUMENT */
    NAOS_CHECK_NULL(amark_inline_context_get_top_bracket(NULL));
    NAOS_CHECK_UINT_EQ(0u, amark_inline_bracket_get_flags(NULL));
    NAOS_CHECK_FALSE(amark_inline_bracket_is_active(NULL));
    NAOS_CHECK_UINT_EQ(0u, amark_inline_bracket_get_content_offset(NULL));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_inline_context_push_bracket(NULL, 1, 0, NULL));
    amark_inline_context_remove_bracket(NULL, NULL);
    amark_inline_context_deactivate_brackets(NULL, 1u);

    /* 所有は移るので、拒否された木の外のノードはエンジンが破棄する */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create(AMARK_NODE_LINK, &node));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_inline_context_close_bracket(NULL, NULL, node));
}

/* ---- 確保の失敗 ---- */

NAOS_TEST(allocation_failures_during_bracket_processing)
{
    static const test_inline_syntax_id_t ids[] = {TEST_LINK_IDS, TEST_INLINE_EMPHASIS};
    static const char input[] = "[r]: /ref\n\n*a [b *c*](u) d* ![e [f](g)](h) [r] [x [y [z\n\n[a](b)";
    amark_dialect_t *dialect = test_bracket_dialect(ids, 4, true);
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
    test_expect_with(
        dialect, NULL, input,
        "(document (paragraph (emphasis (text \"a \") (link url=\"u\" (text \"b \") (emphasis (text \"c\"))) "
        "(text \" d\")) (text \" \") (image url=\"h\" (text \"e \") (link url=\"g\" (text \"f\"))) "
        "(text \" \") (link url=\"/ref\" (text \"r\")) (text \" [x [y [z\")) "
        "(paragraph (link url=\"b\" (text \"a\"))))");
    amark_dialect_destroy(dialect);
}

/* ---- 呼び出し回数と確保量の線形性（11.4、15.1、15.3） ---- */

typedef struct test_cost
{
    size_t calls; /* インライン構文の parse とデリミタの match の呼び出し回数 */
    size_t bytes; /* 解析で確保したバイト数 */
} test_cost_t;

/* head を head_count 回、続けて unit を repeat 回並べた入力を解析し、呼び出し回数と確保量を返す */
static test_cost_t test_measure(const char *head, size_t head_count, const char *unit, size_t repeat)
{
    static const test_inline_syntax_id_t ids[] = {TEST_LINK_IDS, TEST_INLINE_EMPHASIS};
    amark_dialect_t *dialect = test_bracket_dialect(ids, 4, false);
    amark_parser_options_t opts;
    amark_node_t *doc = NULL;
    size_t head_len = strlen(head);
    size_t unit_len = strlen(unit);
    size_t len = head_len * head_count + unit_len * repeat;
    char *input = (char *)amark_malloc(len);
    test_cost_t cost;
    size_t before;
    size_t i;

    NAOS_REQUIRE_NOT_NULL(input);
    for (i = 0; i < head_count; i++)
    {
        memcpy(input + i * head_len, head, head_len);
    }

    for (i = 0; i < repeat; i++)
    {
        memcpy(input + head_len * head_count + i * unit_len, unit, unit_len);
    }

    /* 深さの上限に頭打ちさせず、スタックの深さが入力に比例する場合を測る */
    amark_parser_options_init(&opts);
    opts.max_bracket_depth = 1000000u;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_freeze(dialect));
    test_syntax_log_reset();
    before = test_allocator_stats().bytes_total;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(dialect, input, len, &opts, &doc));
    cost.bytes = test_allocator_stats().bytes_total - before;
    cost.calls = test_syntax_inline_call_count() + test_syntax_delimiter_match_count();

    amark_node_destroy(doc);
    amark_free(input);
    amark_dialect_destroy(dialect);

    return cost;
}

/* 入力の大きさ n と 2n で、呼び出し回数と確保量が 2.5 倍以下に収まることを確かめる */
static void test_expect_linear(const char *head, const char *unit, size_t n)
{
    test_cost_t cost1 = test_measure(head, (head[0] != '\0') ? n : 0, unit, n);
    test_cost_t cost2 = test_measure(head, (head[0] != '\0') ? (2u * n) : 0, unit, 2u * n);

    NAOS_CHECK_UINT_GT(cost1.calls, 0u);
    NAOS_CHECK_UINT_GT(cost1.bytes, 0u);
    NAOS_CHECK_UINT_LE(cost2.calls * 2u, cost1.calls * 5u);
    NAOS_CHECK_UINT_LE(cost2.bytes * 2u, cost1.bytes * 5u);
}

NAOS_TEST(costs_are_linear_for_many_brackets)
{
    size_t n = 2000u;

    /* 大量のリンク */
    test_expect_linear("", "[a](u) ", n);

    /* 大量の一致しない閉じ（取り除き） */
    test_expect_linear("", "[a] ", n);

    /* 大量の残る開き */
    test_expect_linear("", "[", n);

    /*
     * 入れ子のリンクの無効化の病的入力: n 個の開きの上で n 個のリンクを閉じる（閉じのたびにすべての
     * 開きを無効にする）。その後の n 個の "]" は無効な開きを 1 つずつ取り除く
     */
    test_expect_linear("[", "[a](u)]", n);

    /* 開きより下の大量のデリミタ: 閉じのたびのデリミタの処理は開きより上だけを見る */
    test_expect_linear("*a ", "[b*](u) ", n);
}

/* clang-format off */
NAOS_SUITE(inline_bracket,
    NAOS_SET_SETUP(install_allocator),
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(links_and_images_close_with_emphasis_inside),
    NAOS_ADD_TEST(links_deactivate_earlier_link_openers_but_images_do_not),
    NAOS_ADD_TEST(unmatched_closers_and_remaining_openers_stay_as_text),
    NAOS_ADD_TEST(labels_from_content_offset_resolve_references),
    NAOS_ADD_TEST(bracket_depth_limit_leaves_text_only),
    NAOS_ADD_TEST(brackets_pushed_by_undone_calls_are_removed),
    NAOS_ADD_TEST(closing_in_a_declined_call_is_a_contract_violation),
    NAOS_ADD_TEST(bracket_contract_violations),
    NAOS_ADD_TEST(allocation_failures_during_bracket_processing),
    NAOS_ADD_TEST(costs_are_linear_for_many_brackets)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(inline_bracket)
)
/* clang-format on */
