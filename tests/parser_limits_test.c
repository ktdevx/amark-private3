/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 上限と計算量のテスト。ブロックの深さの上限（既定値と小さい値）で深い入れ子が止まり行の残りが段落の
 * テキストになること、ブラケットの深さの上限で開きが積まれずテキストとして残ること、上限を 10 万にした
 * 10 万段の入れ子のブロックと強調相当が呼び出しスタックをあふれさせずに解析・ダンプ・破棄できること、
 * 病的な入力で、入力サイズ n と 2n のコールバックの呼び出し回数（テスト用の構文の側で数える）と確保バイト数が
 * 2.5 倍以下に収まることを、時間を測らずに決定的に確かめる（15.1〜15.5）。
 */
#include <amark/block_syntax.h>
#include <amark/buffer.h>
#include <amark/dialect.h>
#include <amark/error.h>
#include <amark/memory.h>
#include <amark/node.h>
#include <amark/parser.h>
#include <amark/slice.h>

#include <naos/naos.h>

#include "support/test_allocator.h"
#include "support/test_syntax.h"
#include "support/test_tree_dump.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

/* 10 万段の入れ子 */
#define TEST_DEEP 100000u

/* 線形性を確かめる入力の単位の繰り返し数（n。2n と比べる） */
#define TEST_LINEAR_N 2000u

/* 上限に頭打ちさせずに入力の大きさに比例する深さを測るときの上限 */
#define TEST_UNLIMITED 10000000u

/* ---- 補助 ---- */

/* テスト用拡張の全構文を持つ凍結した方言 */
static amark_dialect_t *test_all_dialect(void)
{
    amark_dialect_t *dialect = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, test_syntax_add_all_extensions(dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_freeze(dialect));

    return dialect;
}

/* text を count 回繰り返して buf に追記する */
static void test_repeat(amark_buffer_t *buf, const char *text, size_t count)
{
    size_t len = strlen(text);
    size_t i;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_reserve(buf, len * count));
    for (i = 0; i < count; i++)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append(buf, text, len));
    }
}

/* dialect でオプション opts（NULL なら既定値）で buf の内容を解析した文書 */
static amark_node_t *test_parse(amark_dialect_t *dialect, const amark_parser_options_t *opts, const amark_buffer_t *buf)
{
    amark_node_t *doc = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(dialect, buf->data, buf->len, opts, &doc));
    NAOS_REQUIRE_NOT_NULL(doc);

    return doc;
}

/* node の子のうち最初の種類 type のノード（なければ NULL） */
static amark_node_t *test_child_of_type(amark_node_t *node, amark_node_type_t type)
{
    amark_node_t *child;

    for (child = amark_node_get_first_child(node); child != NULL; child = amark_node_get_next(child))
    {
        if (amark_node_get_type(child) == type)
        {
            return child;
        }
    }

    return NULL;
}

/*
 * *node から、種類 type の子をたどれる限り下る（反復）。下った段数を返し、*node を最後に下ったノードにする。
 * also が AMARK_NODE_NONE でなければ、type と also の子を交互にたどり（リストと項目）、段数は両方を数える
 */
static size_t test_descend(amark_node_t **node, amark_node_type_t type, amark_node_type_t also)
{
    size_t depth = 0;
    amark_node_type_t want = type;

    for (;;)
    {
        amark_node_t *child = test_child_of_type(*node, want);

        if (child == NULL)
        {
            return depth;
        }

        *node = child;
        depth++;
        if (also != AMARK_NODE_NONE)
        {
            want = (want == type) ? also : type;
        }
    }
}

/* node がテキスト 1 つだけを子に持つ段落で、そのテキストが expected[0, len) であることを確かめる */
static void test_expect_paragraph_text(amark_node_t *node, const char *expected, size_t len)
{
    amark_node_t *text;
    amark_slice_t literal;

    NAOS_REQUIRE_NOT_NULL(node);
    NAOS_REQUIRE_INT_EQ(AMARK_NODE_PARAGRAPH, amark_node_get_type(node));
    text = amark_node_get_first_child(node);
    NAOS_REQUIRE_NOT_NULL(text);
    NAOS_CHECK_INT_EQ(AMARK_NODE_TEXT, amark_node_get_type(text));
    NAOS_CHECK_NULL(amark_node_get_next(text));
    literal = amark_node_get_literal(text);
    NAOS_REQUIRE_UINT_EQ(len, literal.len);
    NAOS_CHECK_MEM_EQ(expected, len, literal.data, literal.len);
}

/* dialect でオプション opts（NULL なら既定値）で data を解析した文書のダンプが expected と一致することを確かめる */
static void test_expect_dump(amark_dialect_t *dialect, const amark_parser_options_t *opts, const char *data,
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

/* ---- ブロックの深さの上限（15.2） ---- */

NAOS_TEST(default_nesting_limit_stops_deep_quotes_and_leaves_paragraph_text)
{
    amark_dialect_t *dialect = test_all_dialect();
    amark_buffer_t buf;
    amark_buffer_t rest;
    amark_node_t *doc;
    amark_node_t *node;

    /* ">" を 2000 個並べた行: 既定の上限 1000 段で止まり、残りの ">" 1000 個と "a" が最も深い引用の段落になる */
    amark_buffer_init(&buf);
    test_repeat(&buf, ">", 2000u);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&buf, "a"));
    amark_buffer_init(&rest);
    test_repeat(&rest, ">", 2000u - AMARK_PARSER_DEFAULT_MAX_NESTING_DEPTH);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&rest, "a"));

    doc = test_parse(dialect, NULL, &buf);
    node = doc;
    NAOS_CHECK_UINT_EQ((size_t)AMARK_PARSER_DEFAULT_MAX_NESTING_DEPTH,
                       test_descend(&node, AMARK_NODE_BLOCK_QUOTE, AMARK_NODE_NONE));
    NAOS_CHECK_PTR_EQ(amark_node_get_first_child(node), amark_node_get_last_child(node));
    test_expect_paragraph_text(amark_node_get_first_child(node), rest.data, rest.len);
    amark_node_destroy(doc);

    amark_buffer_deinit(&rest);
    amark_buffer_deinit(&buf);
    amark_dialect_destroy(dialect);
}

NAOS_TEST(small_nesting_limits_stop_containers_and_leave_the_rest_as_text)
{
    amark_dialect_t *dialect = test_all_dialect();
    amark_parser_options_t opts;
    amark_node_t *doc = NULL;
    amark_node_t *node;
    size_t depth;
    static const char items[] = "- - - - - - - - a";

    amark_parser_options_init(&opts);

    /* 上限 5: 5 段の引用の後の ">>> a" は開始判定が行われず段落のテキストになる */
    opts.max_nesting_depth = 5u;
    test_expect_dump(dialect, &opts, ">>>>>>>> a",
                     "(document (block_quote (block_quote (block_quote (block_quote (block_quote "
                     "(paragraph (text \">>> a\"))))))))");

    /* 続く行も同じ深さまでしか継続・開始せず、残りは同じ段落の続き（遅延継続ではなく継続した段落）になる */
    test_expect_dump(dialect, &opts, ">>>>>>>> a\n>>>>>>> b",
                     "(document (block_quote (block_quote (block_quote (block_quote (block_quote "
                     "(paragraph (text \">>> a\") (soft_break) (text \">> b\"))))))))");

    /* 上限 1 */
    opts.max_nesting_depth = 1u;
    test_expect_dump(dialect, &opts, ">> a", "(document (block_quote (paragraph (text \"> a\"))))");

    /*
     * 1 回の開始判定で 2 つ（リストと項目）開く構文: 深さの上限は試行だけを止めるので、上限の直前で始まった
     * 開始判定が AMARK_BLOCK_OPEN_MAX_PER_START - 1 段まで超えうる（設計の許容範囲）。残りは段落のテキスト
     */
    opts.max_nesting_depth = 5u;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(dialect, items, strlen(items), &opts, &doc));
    node = doc;
    depth = test_descend(&node, AMARK_NODE_LIST, AMARK_NODE_ITEM);
    NAOS_CHECK_UINT_GE(depth, opts.max_nesting_depth);
    NAOS_CHECK_UINT_LE(depth, opts.max_nesting_depth + (size_t)AMARK_BLOCK_OPEN_MAX_PER_START - 1u);
    NAOS_CHECK_INT_EQ(AMARK_NODE_ITEM, amark_node_get_type(node));
    test_expect_paragraph_text(amark_node_get_first_child(node), items + depth, strlen(items) - depth);
    amark_node_destroy(doc);

    amark_dialect_destroy(dialect);
}

/* ---- ブラケットの深さの上限（15.3） ---- */

NAOS_TEST(bracket_limit_leaves_openers_as_text)
{
    amark_dialect_t *dialect = test_all_dialect();
    amark_parser_options_t opts;
    amark_buffer_t buf;
    amark_buffer_t expected;
    amark_node_t *doc;
    amark_node_t *para;
    amark_node_t *text;
    amark_node_t *link;

    /*
     * 上限 3: 4 つ目以降の "[" は積まれずテキストになるので、閉じは積まれた最も上の開き（3 つ目）と組になる。
     * 積まれなかった開きは閉じの対象にならず、リンクの中のテキストに残る
     */
    amark_parser_options_init(&opts);
    opts.max_bracket_depth = 3u;
    test_expect_dump(dialect, &opts, "[[[[[a](/u)",
                     "(document (paragraph (text \"[[\") (link url=\"/u\" (text \"[[a\"))))");
    test_expect_dump(dialect, &opts, "[[[[[[a",
                     "(document (paragraph (text \"[[[[[[a\")))"); /* 閉じのない開きはすべてテキスト */

    /* 既定の上限 1000 で "[" を 2000 個: 閉じは 1000 個目の開きと組になり、残りはテキスト */
    amark_buffer_init(&buf);
    test_repeat(&buf, "[", 2000u);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&buf, "a](/u)"));
    doc = test_parse(dialect, NULL, &buf);
    para = amark_node_get_first_child(doc);
    NAOS_REQUIRE_NOT_NULL(para);
    text = amark_node_get_first_child(para);
    NAOS_REQUIRE_NOT_NULL(text);
    NAOS_CHECK_INT_EQ(AMARK_NODE_TEXT, amark_node_get_type(text));
    NAOS_CHECK_UINT_EQ((size_t)AMARK_PARSER_DEFAULT_MAX_BRACKET_DEPTH - 1u, amark_node_get_literal(text).len);
    link = amark_node_get_next(text);
    NAOS_REQUIRE_NOT_NULL(link);
    NAOS_CHECK_INT_EQ(AMARK_NODE_LINK, amark_node_get_type(link));
    NAOS_CHECK_NULL(amark_node_get_next(link));
    amark_buffer_init(&expected);
    test_repeat(&expected, "[", 2000u - AMARK_PARSER_DEFAULT_MAX_BRACKET_DEPTH);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&expected, "a"));
    text = amark_node_get_first_child(link);
    NAOS_REQUIRE_NOT_NULL(text);
    NAOS_CHECK_NULL(amark_node_get_next(text));
    NAOS_REQUIRE_UINT_EQ(expected.len, amark_node_get_literal(text).len);
    NAOS_CHECK_MEM_EQ(expected.data, expected.len, amark_node_get_literal(text).data, amark_node_get_literal(text).len);
    amark_node_destroy(doc);

    amark_buffer_deinit(&expected);
    amark_buffer_deinit(&buf);
    amark_dialect_destroy(dialect);
}

/* ---- 10 万段（15.4） ---- */

/* 文書のダンプを作って破棄できることを確かめる（ダンプも反復で作られる） */
static void test_expect_dumpable(amark_node_t *doc, size_t min_len)
{
    char *dump = test_tree_dump_create(doc);

    NAOS_REQUIRE_NOT_NULL(dump);
    NAOS_CHECK_UINT_GE(strlen(dump), min_len);
    test_tree_dump_free(dump);
}

NAOS_TEST(hundred_thousand_nested_blocks_complete_without_stack_overflow)
{
    amark_dialect_t *dialect = test_all_dialect();
    amark_parser_options_t opts;
    amark_buffer_t buf;
    amark_node_t *doc;
    amark_node_t *node;

    amark_parser_options_init(&opts);
    opts.max_nesting_depth = TEST_DEEP;

    /* ">" を 10 万個並べた行と、その下で継続する行 */
    amark_buffer_init(&buf);
    test_repeat(&buf, ">", TEST_DEEP);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&buf, " a\n"));
    test_repeat(&buf, ">", TEST_DEEP);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&buf, " b"));
    doc = test_parse(dialect, &opts, &buf);
    node = doc;
    NAOS_CHECK_UINT_EQ((size_t)TEST_DEEP, test_descend(&node, AMARK_NODE_BLOCK_QUOTE, AMARK_NODE_NONE));
    node = amark_node_get_first_child(node);
    NAOS_REQUIRE_NOT_NULL(node);
    NAOS_CHECK_INT_EQ(AMARK_NODE_PARAGRAPH, amark_node_get_type(node));
    test_expect_dumpable(doc, (size_t)TEST_DEEP * strlen("(block_quote )"));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_node_normalize(doc));
    amark_node_destroy(doc);

    /* 項目の入れ子 5 万段（リストと項目で 10 万段） */
    amark_buffer_clear(&buf);
    test_repeat(&buf, "- ", TEST_DEEP / 2u);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&buf, "a"));
    doc = test_parse(dialect, &opts, &buf);
    node = doc;
    NAOS_CHECK_UINT_EQ((size_t)TEST_DEEP, test_descend(&node, AMARK_NODE_LIST, AMARK_NODE_ITEM));
    test_expect_paragraph_text(amark_node_get_first_child(node), "a", 1);
    test_expect_dumpable(doc, (size_t)TEST_DEEP * strlen("(item )"));
    amark_node_destroy(doc);

    amark_buffer_deinit(&buf);
    amark_dialect_destroy(dialect);
}

NAOS_TEST(hundred_thousand_nested_emphasis_completes_without_stack_overflow)
{
    amark_dialect_t *dialect = test_all_dialect();
    amark_parser_options_t opts;
    amark_buffer_t buf;
    amark_node_t *doc;
    amark_node_t *node;

    amark_parser_options_init(&opts);
    opts.max_nesting_depth = TEST_DEEP;

    /*
     * 開くだけの "*a " を 10 万個と閉じるだけの "a* " を 10 万個: 閉じ側はそれぞれ最も近い開き側と組になり、
     * 10 万段の入れ子の強調になる
     */
    amark_buffer_init(&buf);
    test_repeat(&buf, "*a ", TEST_DEEP);
    test_repeat(&buf, "a* ", TEST_DEEP);
    doc = test_parse(dialect, &opts, &buf);
    node = amark_node_get_first_child(doc);
    NAOS_REQUIRE_NOT_NULL(node);
    NAOS_CHECK_UINT_EQ((size_t)TEST_DEEP, test_descend(&node, AMARK_NODE_EMPHASIS, AMARK_NODE_NONE));
    test_expect_dumpable(doc, (size_t)TEST_DEEP * strlen("(emphasis )"));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_node_normalize(doc));
    amark_node_destroy(doc);

    /* 10 万個の "*" の並びの間の "a": 2 個ずつ組になり 5 万段の strong になる */
    amark_buffer_clear(&buf);
    test_repeat(&buf, "*", TEST_DEEP);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&buf, "a"));
    test_repeat(&buf, "*", TEST_DEEP);
    doc = test_parse(dialect, &opts, &buf);
    node = amark_node_get_first_child(doc);
    NAOS_REQUIRE_NOT_NULL(node);
    NAOS_CHECK_UINT_EQ((size_t)TEST_DEEP / 2u, test_descend(&node, AMARK_NODE_STRONG, AMARK_NODE_NONE));
    test_expect_dumpable(doc, (size_t)TEST_DEEP / 2u * strlen("(strong )"));
    amark_node_destroy(doc);

    amark_buffer_deinit(&buf);
    amark_dialect_destroy(dialect);
}

/* ---- 病的な入力の線形性（15.1、15.5） ---- */

/*
 * 病的な入力の形: head を n 回、middle を 1 回、unit を n 回、tail を 1 回この順に並べる。unit の "#" は
 * 繰り返しの番号（10 進）に置き換える。limited が偽なら上限に頭打ちさせずに（深さが入力に比例する場合を）
 * 測り、真なら既定の上限で測る
 */
typedef struct test_pattern
{
    const char *name;
    const char *head;
    const char *middle;
    const char *unit;
    const char *tail;
    bool limited;
} test_pattern_t;

typedef struct test_cost
{
    size_t calls; /* テスト用の構文のコールバックの呼び出し回数 */
    size_t bytes; /* 解析中に確保したバイト数の累計 */
} test_cost_t;

/* pattern の n 回の繰り返しの入力を buf に作る */
static void test_build(amark_buffer_t *buf, const test_pattern_t *pattern, size_t n)
{
    size_t i;

    test_repeat(buf, pattern->head, n);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(buf, pattern->middle));
    for (i = 0; i < n; i++)
    {
        const char *p;

        for (p = pattern->unit; *p != '\0'; p++)
        {
            if (*p == '#')
            {
                char number[32];
                int len = snprintf(number, sizeof(number), "%lu", (unsigned long)i);

                NAOS_REQUIRE_INT_GT(len, 0);
                NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append(buf, number, (size_t)len));
            }
            else
            {
                NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_char(buf, *p));
            }
        }
    }

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(buf, pattern->tail));
}

/* 全構文の方言で pattern の n 回の繰り返しを解析したコスト */
static test_cost_t test_measure(amark_dialect_t *dialect, const test_pattern_t *pattern, size_t n)
{
    amark_parser_options_t opts;
    amark_buffer_t buf;
    amark_node_t *doc = NULL;
    test_cost_t cost;
    size_t before;

    amark_buffer_init(&buf);
    test_build(&buf, pattern, n);

    amark_parser_options_init(&opts);
    if (!pattern->limited)
    {
        opts.max_nesting_depth = TEST_UNLIMITED;
        opts.max_bracket_depth = TEST_UNLIMITED;
    }

    test_syntax_log_reset();
    before = test_allocator_stats().bytes_total;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(dialect, buf.data, buf.len, &opts, &doc));
    cost.bytes = test_allocator_stats().bytes_total - before;
    cost.calls = test_syntax_inline_call_count() + test_syntax_delimiter_match_count() + test_syntax_callback_count();

    amark_node_destroy(doc);
    amark_buffer_deinit(&buf);

    return cost;
}

/* pattern の n と 2n の繰り返しで、呼び出し回数と確保バイト数が 2.5 倍以下に収まることを確かめる */
static void test_expect_linear(amark_dialect_t *dialect, const test_pattern_t *pattern)
{
    test_cost_t cost1 = test_measure(dialect, pattern, TEST_LINEAR_N);
    test_cost_t cost2 = test_measure(dialect, pattern, 2u * TEST_LINEAR_N);
    bool linear = ((cost2.calls * 2u) <= (cost1.calls * 5u)) && ((cost2.bytes * 2u) <= (cost1.bytes * 5u));

    if (!linear)
    {
        fprintf(stderr, "not linear: %s: calls %lu -> %lu, bytes %lu -> %lu\n", pattern->name,
                (unsigned long)cost1.calls, (unsigned long)cost2.calls, (unsigned long)cost1.bytes,
                (unsigned long)cost2.bytes);
    }

    NAOS_CHECK_UINT_GT(cost1.calls, 0u);
    NAOS_CHECK_UINT_GT(cost1.bytes, 0u);
    NAOS_CHECK_TRUE(linear);
}

/* patterns[0, count) のそれぞれが線形であることを確かめる */
static void test_expect_all_linear(const test_pattern_t *patterns, size_t count)
{
    amark_dialect_t *dialect = test_all_dialect();
    size_t i;

    for (i = 0; i < count; i++)
    {
        test_expect_linear(dialect, &patterns[i]);
    }

    amark_dialect_destroy(dialect);
}

NAOS_TEST(costs_are_linear_for_lazy_lines_after_nesting)
{
    static const test_pattern_t patterns[] = {
        /* n 段の引用の後の n 行の遅延継続行 */
        {"quotes then lazy", ">", " a\n", "b\n", "", false},
        /* n 段の項目の後の n 行の遅延継続行 */
        {"items then lazy", "- ", "a\n", "b\n", "", false},
        /*
         * 引用と項目と aside の混在の入れ子の後の、強調とブラケットを含む遅延継続行。子を持つインラインの
         * ノード（強調）を段落に置くたびに、木の循環の検査が段落の祖先（開いているブロックの深さ）をたどるので、
         * 1 つのノードの手間を抑えるのは深さの上限。既定の上限で測る
         */
        {"mixed then lazy (default limit)", "> - + ", "a\n", "b *c* [d]\n", "", true},
        /* 一定の深さの入れ子で、継続する行と遅延継続行を交互に */
        {"continued and lazy", "", "> > > > a\n", "> > > > b\nc\n", "", false},
        /* 遅延継続の注記（LAZY の INLINE 葉） */
        {"lazy note", "> ", "~ a\n", "b\n", "", false},
    };

    test_expect_all_linear(patterns, sizeof(patterns) / sizeof(patterns[0]));
}

NAOS_TEST(costs_are_linear_for_many_emphasis_delimiters)
{
    static const test_pattern_t patterns[] = {
        {"*a", "", "", "*a", "", false},
        {"**_", "", "", "**_", "", false},
        {"*a_ **b__", "", "", "*a_ **b__ ", "", false},
        {"_a**", "", "", "_a**", "", false},
        /* 開くだけの並びの上で閉じる並び（入れ子） */
        {"nested", "*a ", "", "a* ", "", false},
        /*
         * 開くだけの "*" の大量の後の、rule of 3 で組にならない両用の "**"（分類の下限がなければ一致しない
         * 閉じ側のたびにすべての開き側を探し直す）
         */
        {"rule of 3 rejects", "*a ", "", "a**a ", "", false},
        /* 長さの違う取り消し線相当（同じ組の開き側と長さで一致しない閉じ側） */
        {"strike lengths", "~a ", "", "a~~ ", "", false},
        /* rule of 3 で組にならない両用の並び */
        {"rule of 3", "", "", "a**b*", "", false},
        /* 開くだけの並びの大量の後の、組にならない閉じ */
        {"openers then closers", "**a ", "", "a_ ", "", false},
        /* 取り消し線相当と波線相当の混在 */
        {"strike", "", "", "~a~~b~~~c ~~d~ ", "", false},
        {"* and ~ mixed", "", "", "*~a_~~", "", false},
    };

    test_expect_all_linear(patterns, sizeof(patterns) / sizeof(patterns[0]));
}

NAOS_TEST(costs_are_linear_for_many_brackets)
{
    static const test_pattern_t patterns[] = {
        {"[", "", "", "[", "", false},
        {"](", "", "", "](", "", false},
        {"[a](", "", "", "[a](", "", false},
        {"![", "", "", "![", "", false},
        {"links", "", "", "[a](/u) ", "", false},
        /* 一致しない閉じ（定義を探して取り除く） */
        {"unresolved", "", "", "[a] ", "", false},
        /* n 個の開きの上で n 個のリンクを閉じる（閉じのたびにリンクの開きを無効にする） */
        {"nested links", "[", "", "[a](/u)]", "", false},
        /* 開きの下の大量のデリミタ */
        {"delimiters below", "*a ", "", "[b*](/u) ", "", false},
        /* 閉じのない "(" の開き（拡張 state_b のブラケット） */
        {"( and [", "(", "", "[a]", "", false},
    };

    test_expect_all_linear(patterns, sizeof(patterns) / sizeof(patterns[0]));
}

NAOS_TEST(costs_are_linear_for_many_references)
{
    static const test_pattern_t patterns[] = {
        /* 異なる鍵の n 個の定義（1 つの段落を処理器が 1 行ずつ消費する）と、その参照 */
        {"definitions", "", "", "[k#]: /u#\n", "\n[k1] [k2]", false},
        /* 同じ鍵の n 個の定義（重複） */
        {"duplicates", "", "", "[a]: /u\n", "", false},
        /* 1 つの定義の n 個の参照 */
        {"uses", "", "[a]: /u\n\n", "[a] ", "", false},
        {"entity uses", "", "[r]: x\n\n", "&r;", "", false},
        /* 異なる鍵の n 個の定義のそれぞれの参照 */
        {"each use", "", "", "[k#]: /u\n\n[k#]\n\n", "", false},
        /* 定義でない行の続く段落の中の、定義に見える行 */
        {"not definitions", "", "", "a\n[k#]: /u\n", "", false},
    };

    test_expect_all_linear(patterns, sizeof(patterns) / sizeof(patterns[0]));
}

NAOS_TEST(costs_are_linear_for_many_table_delimiter_rows)
{
    static const test_pattern_t patterns[] = {
        /* 1 つのテーブルの n 行（区切り行も "|" を含むので行になる） */
        {"rows", "", "a|b\n", "|-|\n", "", false},
        /* 引き取られない区切り行（段落の最後の行が "|" を含まない）。区切り行ごとに段落の処理器が呼ばれる */
        {"declined", "", "", "a\n|-|\n", "", false},
        /* n 個のテーブル */
        {"tables", "", "", "a|b\n|-|\nc|d\n\n", "", false},
        /* 引用の中の段落の区切り行 */
        {"quoted", "", "", "> a|b\n> |:-:|\n", "", false},
        /* 段落の中の setext 相当の行（段落を全部引き取る） */
        {"setext", "", "", "a\n=\n", "", false},
    };

    test_expect_all_linear(patterns, sizeof(patterns) / sizeof(patterns[0]));
}

NAOS_TEST(costs_are_linear_for_lists_with_many_blank_lines)
{
    static const test_pattern_t patterns[] = {
        /* 1 つの項目の中の n 行の空行と、その後の続き */
        {"blank lines in item", "", "- a\n", "\n", "  b\n", false},
        /* 空行で区切られた n 個の項目（loose） */
        {"loose items", "", "", "- a\n\n", "", false},
        /* 入れ子の項目の中の空行 */
        {"nested items", "", "- - - a\n", "\n      b\n", "", false},
        /*
         * n 段の入れ子の項目の後の n 行の空行: 項目は空行で継続するので、空行ごとの継続判定は開いている
         * 項目の数に比例する。1 行の手間を抑えるのは深さの上限なので、既定の上限で測る（n と 2n の両方が
         * 上限に達し、空行 1 行の手間が上限で抑えられて全体が線形になる）
         */
        {"deep items then blank (default limit)", "- ", "a\n", "\n", "", true},
        /* 空行を含む項目の後の、リストを閉じる行 */
        {"lists", "", "", "- a\n\n  b\n\nc\n\n", "", false},
        /* 引用の中のリストの空行 */
        {"quoted list", "", "> - a\n", ">\n", "> - b\n", false},
    };

    test_expect_all_linear(patterns, sizeof(patterns) / sizeof(patterns[0]));
}

/* clang-format off */
NAOS_SUITE(parser_limits,
    NAOS_SET_SETUP(install_allocator),
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(default_nesting_limit_stops_deep_quotes_and_leaves_paragraph_text),
    NAOS_ADD_TEST(small_nesting_limits_stop_containers_and_leave_the_rest_as_text),
    NAOS_ADD_TEST(bracket_limit_leaves_openers_as_text),
    NAOS_ADD_TEST(hundred_thousand_nested_blocks_complete_without_stack_overflow),
    NAOS_ADD_TEST(hundred_thousand_nested_emphasis_completes_without_stack_overflow),
    NAOS_ADD_TEST(costs_are_linear_for_lazy_lines_after_nesting),
    NAOS_ADD_TEST(costs_are_linear_for_many_emphasis_delimiters),
    NAOS_ADD_TEST(costs_are_linear_for_many_brackets),
    NAOS_ADD_TEST(costs_are_linear_for_many_references),
    NAOS_ADD_TEST(costs_are_linear_for_many_table_delimiter_rows),
    NAOS_ADD_TEST(costs_are_linear_for_lists_with_many_blank_lines)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(parser_limits)
)
/* clang-format on */
