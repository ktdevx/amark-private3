/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * CommonMark の病的入力のテスト（commonmark の設計の PathologicalTest、要件 9.1〜9.4、9.6）。
 * cmark の pathological_tests.py の類型を、その入力と規模で移植する。各類型の入力をテストの中で生成し、
 * 簡易変換（amark_cmark_convert_to_html、生 HTML と危険な URL を許可した設定）で HTML にして、規定の HTML
 * と比べる（完全一致、または接頭辞・接尾辞・タグの個数）。ブロックの入れ子の上限に関わる類型は、既定の
 * 設定（上限 1000）と上限を 100000 以上に上げた設定の両方で確かめる（9.3）。設計の※1 に従い、上限を上げた
 * 「empty lines in deeply nested lists」（blockquote 内も）は出力だけを確かめて時間の上限をかけず、
 * 「emph in deep blockquote」は既定の設定だけを確かめる。
 *
 * 各変換について次の上限を確かめる:
 * - CPU 時間: clock() で測った方言の生成・解析・描画の合計が 5 秒以内（9.2。※1 の変種を除く）。実行ファイル全体の上限は
 *   CTest の TIMEOUT（tests/CMakeLists.txt）で設ける。
 * - メモリ: 計測アロケータの bytes_peak が「空の入力の変換の bytes_peak（方言とパーサと出力先の固定の
 *   確保）+ 入力長によらない許容量 + 定数 × 入力長」以下（9.6）。定数は設計の分類どおり既定 64 倍、密な
 *   類型 256 倍、深い入れ子と 1 行の多数のリストの記号の類型 512 倍（TEST_BYTES_PER_INPUT_BYTE_* の説明）。
 *   固定分を差し引くのは、数バイトの入力（U+0000、強調とリンクの難しい例）でも方言の生成の確保が入力長に
 *   よらず必要なため。
 * - 後片付けの後に計測アロケータの生存ブロック数が 0。
 *
 * 入力と期待の HTML はテスト側の作業領域なので C 標準ライブラリの malloc で確保し、計測に含めない。
 */
#include <amark/buffer.h>
#include <amark/cmark.h>
#include <amark/cmark_html.h>
#include <amark/error.h>
#include <amark/html.h>
#include <amark/memory.h>
#include <amark/parser.h>

#include <naos/naos.h>

#include "support/test_allocator.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* 1 回の変換の CPU 時間の上限（ミリ秒、9.2） */
#define TEST_MAX_MILLISECONDS 5000u

/*
 * bytes_peak の入力長あたりの上限（固定分を除く、9.6）。設計の PathologicalTest のメモリの定数の分類どおり:
 * - 既定: 64 倍
 * - DENSE: 入力の数バイトごとにデリミタ・ブラケット・ノードを作る密な類型（入れ子の強調、開き・閉じだけの
 *   並び、リンクの開き・閉じなど。実測 87〜164 倍）: 256 倍
 * - DEEP: 上限を上げた深い入れ子の類型と、1 行に多数のリストの記号を並べる類型（実測 101〜363 倍）: 512 倍
 * 定数は上流の 1 要素あたりの大きさ（ノード 80 バイト、デリミタの要素 88 バイト、倍々に伸ばす配列）に基づく
 */
#define TEST_BYTES_PER_INPUT_BYTE 64u
#define TEST_BYTES_PER_INPUT_BYTE_DENSE 256u
#define TEST_BYTES_PER_INPUT_BYTE_DEEP 512u

/*
 * bytes_peak の入力長によらない許容量。空の入力の変換に含まれない、インライン段階で初めて確保する状態や
 * スタックの最初の容量（数バイトの入力でも必要になる）の分
 */
#define TEST_FIXED_ALLOWANCE_BYTES 16384u

/* ブロックの入れ子の上限を上げた設定の値 */
#define TEST_RAISED_NESTING_DEPTH 100000u

/* 不一致の報告に出す前後のバイト数 */
#define TEST_CONTEXT_BYTES 40u

/* テスト側の可変長の文字列（C 標準ライブラリで確保し、計測に含めない） */
typedef struct test_text
{
    char *data;
    size_t len;
    size_t cap;
} test_text_t;

/* 入力、期待の HTML、変換の結果（後片付けで解放する） */
static test_text_t test_input;
static test_text_t test_expected;
static amark_buffer_t test_out;

/* 空の入力の変換の bytes_peak（最初の計測で求める。0 は未計測） */
static size_t test_base_peak;

/* ---- テスト側の文字列 ---- */

static void test_text_reserve(test_text_t *text, size_t additional)
{
    size_t cap;
    char *data;

    if ((text->cap - text->len) > additional)
    {
        return;
    }

    cap = (text->cap == 0) ? 64u : text->cap;
    while ((cap - text->len) <= additional)
    {
        cap *= 2;
    }
    data = (char *)realloc(text->data, cap);
    if (data == NULL)
    {
        fprintf(stderr, "cmark_pathological_test: out of memory\n");
        abort();
    }
    text->data = data;
    text->cap = cap;
}

static void test_text_append(test_text_t *text, const char *data, size_t len)
{
    test_text_reserve(text, len);
    if (len > 0)
    {
        memcpy(text->data + text->len, data, len);
    }
    text->len += len;
    text->data[text->len] = '\0';
}

static void test_text_append_cstr(test_text_t *text, const char *cstr)
{
    test_text_append(text, cstr, strlen(cstr));
}

/* cstr を count 回続けて追記する */
static void test_text_repeat(test_text_t *text, const char *cstr, size_t count)
{
    size_t len = strlen(cstr);
    size_t i;

    test_text_reserve(text, len * count);
    for (i = 0; i < count; i++)
    {
        test_text_append(text, cstr, len);
    }
}

static void test_text_free(test_text_t *text)
{
    free(text->data);
    text->data = NULL;
    text->len = 0;
    text->cap = 0;
}

/* ---- 変換と上限の検査 ---- */

/* data（len バイト）の中の needle の重ならない出現の数 */
static size_t test_count(const char *data, size_t len, const char *needle)
{
    size_t needle_len = strlen(needle);
    size_t count = 0;
    size_t i = 0;

    while ((needle_len > 0) && ((i + needle_len) <= len))
    {
        if (memcmp(data + i, needle, needle_len) == 0)
        {
            count++;
            i += needle_len;
        }
        else
        {
            i++;
        }
    }

    return count;
}

/* 出力の needle の出現の数 */
static size_t test_out_count(const char *needle)
{
    return test_count(test_out.data, test_out.len, needle);
}

/*
 * data（len バイト）を max_depth のブロックの入れ子の上限と max_brackets のブラケットスタックの深さの上限
 * （いずれも 0 なら既定値）で変換し、test_out の内容を結果で
 * 置き換える。計測アロケータの統計を初期化してから変換し、CPU 時間と bytes_peak を *milliseconds と *peak に
 * 書く
 */
static void test_convert_measured(const char *data, size_t len, size_t max_depth, size_t max_brackets,
                                  size_t *milliseconds, size_t *peak)
{
    amark_parser_options_t parse_opts;
    amark_html_options_t html_opts;
    amark_error_t err;
    clock_t start;
    clock_t end;

    amark_buffer_deinit(&test_out);
    amark_buffer_init(&test_out);

    amark_parser_options_init(&parse_opts);
    if (max_depth > 0)
    {
        parse_opts.max_nesting_depth = max_depth;
    }
    if (max_brackets > 0)
    {
        parse_opts.max_bracket_depth = max_brackets;
    }
    amark_html_options_init(&html_opts);
    html_opts.allow_raw_html = true;
    html_opts.allow_dangerous_urls = true;

    /* 生存ブロックがない状態で統計を初期化する（入力と期待はテスト側の malloc なので含まれない） */
    NAOS_REQUIRE_UINT_EQ(0u, test_allocator_stats().live);
    test_allocator_install();

    start = clock();
    err = amark_cmark_convert_to_html(data, len, &parse_opts, &html_opts, &test_out);
    end = clock();

    NAOS_REQUIRE_INT_EQ(AMARK_OK, err);
    NAOS_REQUIRE_TRUE((len == 0) || (test_out.data != NULL));

    *milliseconds = (size_t)(((double)(end - start) * 1000.0) / (double)CLOCKS_PER_SEC);
    *peak = test_allocator_stats().bytes_peak;
}

/*
 * test_input を max_depth と max_brackets（test_convert_measured と同じ）で変換し、check_time なら CPU 時間（9.2）
 * の上限を、常に bytes_peak（9.6。空の入力の変換の bytes_peak + 許容量 + bytes_per_byte × 入力長）の上限を
 * 確かめる。name は失敗の報告と時間の記録に使う
 */
static void test_run_checked(const char *name, size_t max_depth, size_t max_brackets, size_t bytes_per_byte,
                             bool check_time)
{
    size_t milliseconds;
    size_t peak;
    size_t limit;

    if (test_base_peak == 0)
    {
        test_convert_measured("", 0, 0, 0, &milliseconds, &test_base_peak);
        NAOS_REQUIRE_UINT_GT(test_base_peak, 0u);
    }

    test_convert_measured(test_input.data, test_input.len, max_depth, max_brackets, &milliseconds, &peak);
    limit = test_base_peak + TEST_FIXED_ALLOWANCE_BYTES + (bytes_per_byte * test_input.len);

    printf("%-48s depth %-6lu brackets %-6lu input %8lu B  output %9lu B  cpu %5lu ms  peak %10lu B (%.1f x input)\n",
           name, (unsigned long)((max_depth > 0) ? max_depth : AMARK_PARSER_DEFAULT_MAX_NESTING_DEPTH),
           (unsigned long)((max_brackets > 0) ? max_brackets : AMARK_PARSER_DEFAULT_MAX_BRACKET_DEPTH),
           (unsigned long)test_input.len, (unsigned long)test_out.len, (unsigned long)milliseconds, (unsigned long)peak,
           (test_input.len > 0) ? ((double)(peak - test_base_peak) / (double)test_input.len) : 0.0);

    NAOS_NOTE("%s (max_nesting_depth %lu, max_bracket_depth %lu)", name, (unsigned long)max_depth,
              (unsigned long)max_brackets);
    if (check_time)
    {
        NAOS_CHECK_UINT_LE(milliseconds, TEST_MAX_MILLISECONDS);
    }
    NAOS_CHECK_UINT_LE(peak, limit);
}

/* test_run_checked と同じで、CPU 時間の上限も確かめる */
static void test_run_with_limits(const char *name, size_t max_depth, size_t max_brackets, size_t bytes_per_byte)
{
    test_run_checked(name, max_depth, max_brackets, bytes_per_byte, true);
}

/*
 * test_input をブロックの入れ子の上限 max_depth（0 なら既定値）とブラケットの既定の上限で変換し、設計の
 * bytes_peak の上限（64 倍）を確かめる
 */
static void test_run(const char *name, size_t max_depth)
{
    test_run_with_limits(name, max_depth, 0, TEST_BYTES_PER_INPUT_BYTE);
}

/* test_run と同じだが、bytes_peak の上限に bytes_per_byte 倍を使う */
static void test_run_bytes(const char *name, size_t max_depth, size_t bytes_per_byte)
{
    test_run_with_limits(name, max_depth, 0, bytes_per_byte);
}

/* 出力が test_expected と完全に一致することを確かめる。不一致なら最初の差の前後を報告する */
static void test_check_expected(void)
{
    size_t common = (test_out.len < test_expected.len) ? test_out.len : test_expected.len;
    size_t diff = 0;
    size_t from;

    while ((diff < common) && (test_out.data[diff] == test_expected.data[diff]))
    {
        diff++;
    }

    if ((diff == common) && (test_out.len == test_expected.len))
    {
        NAOS_PASS();
        return;
    }

    from = (diff > TEST_CONTEXT_BYTES) ? (diff - TEST_CONTEXT_BYTES) : 0;
    NAOS_NOTE(
        "first difference at %lu: expected \"%.*s\" actual \"%.*s\"", (unsigned long)diff,
        (int)(((test_expected.len - from) < (2 * TEST_CONTEXT_BYTES)) ? (test_expected.len - from)
                                                                      : (2 * TEST_CONTEXT_BYTES)),
        test_expected.data + from,
        (int)(((test_out.len - from) < (2 * TEST_CONTEXT_BYTES)) ? (test_out.len - from) : (2 * TEST_CONTEXT_BYTES)),
        test_out.data + from);
    NAOS_CHECK_UINT_EQ(test_expected.len, test_out.len);
    NAOS_CHECK_UINT_EQ(common, diff);
}

/* 出力が prefix で始まり suffix で終わることを確かめる */
static void test_check_ends(const char *prefix, const char *suffix)
{
    size_t prefix_len = strlen(prefix);
    size_t suffix_len = strlen(suffix);

    NAOS_REQUIRE_UINT_GE(test_out.len, prefix_len + suffix_len);
    NAOS_CHECK_MEM_EQ(prefix, prefix_len, test_out.data, prefix_len);
    NAOS_CHECK_MEM_EQ(suffix, suffix_len, test_out.data + (test_out.len - suffix_len), suffix_len);
}

/* 入力の cstr を count 回並べる */
static void test_input_repeat(const char *cstr, size_t count)
{
    test_text_repeat(&test_input, cstr, count);
}

/* 期待の後ろに、入力をそのまま内容とする段落 "<p>" + 入力 + "</p>\n" を足す */
static void test_expect_paragraph_of_input(void)
{
    test_text_append_cstr(&test_expected, "<p>");
    test_text_append(&test_expected, test_input.data, test_input.len);
    test_text_append_cstr(&test_expected, "</p>\n");
}

NAOS_SETUP(install_allocator)
{
    test_allocator_install();
    amark_buffer_init(&test_out);
}

NAOS_TEARDOWN(restore_default)
{
    amark_buffer_deinit(&test_out);
    test_text_free(&test_input);
    test_text_free(&test_expected);

    /* どの類型も後片付けの後に生存ブロックを残さない */
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
    test_allocator_uninstall();
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_allocator_set(NULL));
}

/* ---- 強調とリンクのデリミタ ---- */

NAOS_TEST(nested_strong_emph)
{
    test_input_repeat("*a **a ", 32500);
    test_text_append_cstr(&test_input, "b");
    test_input_repeat(" a** a*", 32500);
    test_run_bytes("nested strong emph", 0, TEST_BYTES_PER_INPUT_BYTE_DENSE);

    test_text_append_cstr(&test_expected, "<p>");
    test_text_repeat(&test_expected, "<em>a <strong>a ", 32500);
    test_text_append_cstr(&test_expected, "b");
    test_text_repeat(&test_expected, " a</strong> a</em>", 32500);
    test_text_append_cstr(&test_expected, "</p>\n");
    test_check_expected();
}

NAOS_TEST(many_emph_closers_with_no_openers)
{
    test_input_repeat("a_ ", 32500);
    test_run_bytes("many emph closers with no openers", 0, TEST_BYTES_PER_INPUT_BYTE_DENSE);

    /* 段落の末尾のスペースは除かれる */
    test_text_append_cstr(&test_expected, "<p>");
    test_text_append(&test_expected, test_input.data, test_input.len - 1);
    test_text_append_cstr(&test_expected, "</p>\n");
    test_check_expected();
    NAOS_CHECK_UINT_EQ(0u, test_out_count("<em>"));
}

NAOS_TEST(many_emph_openers_with_no_closers)
{
    test_input_repeat("_a ", 32500);
    test_run_bytes("many emph openers with no closers", 0, TEST_BYTES_PER_INPUT_BYTE_DENSE);

    test_text_append_cstr(&test_expected, "<p>");
    test_text_append(&test_expected, test_input.data, test_input.len - 1);
    test_text_append_cstr(&test_expected, "</p>\n");
    test_check_expected();
    NAOS_CHECK_UINT_EQ(0u, test_out_count("<em>"));
}

NAOS_TEST(many_link_closers_with_no_openers)
{
    test_input_repeat("a]", 32500);
    test_run("many link closers with no openers", 0);

    test_expect_paragraph_of_input();
    test_check_expected();
}

NAOS_TEST(many_link_openers_with_no_closers)
{
    test_input_repeat("[a", 32500);
    test_run_bytes("many link openers with no closers", 0, TEST_BYTES_PER_INPUT_BYTE_DENSE);

    test_expect_paragraph_of_input();
    test_check_expected();
}

NAOS_TEST(mismatched_openers_and_closers)
{
    test_input_repeat("*a_ ", 25000);
    test_run_bytes("mismatched openers and closers", 0, TEST_BYTES_PER_INPUT_BYTE_DENSE);

    test_text_append_cstr(&test_expected, "<p>");
    test_text_append(&test_expected, test_input.data, test_input.len - 1);
    test_text_append_cstr(&test_expected, "</p>\n");
    test_check_expected();
}

NAOS_TEST(issue_389)
{
    test_input_repeat("*a ", 20000);
    test_input_repeat("_a*_ ", 20000);
    test_run_bytes("issue 389", 0, TEST_BYTES_PER_INPUT_BYTE_DENSE);

    /* 各 `*` の閉じが直前の `*` の開きと対になり（間の `_` の開きは除かれる）、入れ子の強調になる */
    test_text_append_cstr(&test_expected, "<p>");
    test_text_repeat(&test_expected, "<em>a ", 20000);
    test_text_repeat(&test_expected, "_a</em>_ ", 19999);
    test_text_append_cstr(&test_expected, "_a</em>_</p>\n");
    test_check_expected();
    NAOS_CHECK_UINT_EQ(20000u, test_out_count("<em>a "));
}

NAOS_TEST(openers_and_closers_multiple_of_3)
{
    test_text_append_cstr(&test_input, "a**b");
    test_input_repeat("c* ", 25000);
    test_run_bytes("openers and closers multiple of 3", 0, TEST_BYTES_PER_INPUT_BYTE_DENSE);

    test_text_append_cstr(&test_expected, "<p>");
    test_text_append(&test_expected, test_input.data, test_input.len - 1);
    test_text_append_cstr(&test_expected, "</p>\n");
    test_check_expected();
}

NAOS_TEST(link_openers_and_emph_closers)
{
    test_input_repeat("[ a_", 25000);
    test_run_bytes("link openers and emph closers", 0, TEST_BYTES_PER_INPUT_BYTE_DENSE);

    test_expect_paragraph_of_input();
    test_check_expected();
}

NAOS_TEST(pattern_bracket_paren_repeated)
{
    test_input_repeat("[ (](", 40000);
    test_run("pattern [ (]( repeated", 0);

    test_expect_paragraph_of_input();
    test_check_expected();
    NAOS_CHECK_UINT_EQ(0u, test_out_count("<a"));
}

NAOS_TEST(pattern_image_empty_link_repeated_default_limit)
{
    test_input_repeat("![[]()", 160000);
    test_run("pattern ![[]() repeated", 0);

    /*
     * 閉じない `![` が積み重なり、ブラケットスタックの深さの既定の上限 1000 に達すると後の `[` を積まずテキストに
     * する。以降の各 `![[]()` は `]` が直前の `![` を閉じ、代替テキストが `[` の画像になる
     */
    test_text_append_cstr(&test_expected, "<p>");
    test_text_repeat(&test_expected, "![<a href=\"\"></a>", 999);
    test_text_repeat(&test_expected, "<img src=\"\" alt=\"[\" />", 160000 - 999);
    test_text_append_cstr(&test_expected, "</p>\n");
    test_check_expected();
}

NAOS_TEST(pattern_image_empty_link_repeated_raised_limit)
{
    test_input_repeat("![[]()", 160000);
    test_run_with_limits("pattern ![[]() repeated", 0, 2 * 160000, TEST_BYTES_PER_INPUT_BYTE);

    test_text_append_cstr(&test_expected, "<p>");
    test_text_repeat(&test_expected, "![<a href=\"\"></a>", 160000);
    test_text_append_cstr(&test_expected, "</p>\n");
    test_check_expected();
}

NAOS_TEST(hard_link_emph_case)
{
    test_text_append_cstr(&test_input, "**x [a*b**c*](d)");
    test_run("hard link/emph case", 0);

    test_text_append_cstr(&test_expected, "<p>**x <a href=\"d\">a<em>b**c</em></a></p>\n");
    test_check_expected();
}

NAOS_TEST(nested_brackets)
{
    test_input_repeat("[", 25000);
    test_text_append_cstr(&test_input, "a");
    test_input_repeat("]", 25000);
    test_run("nested brackets", 0);

    test_expect_paragraph_of_input();
    test_check_expected();
}

/* ---- ブロックの入れ子 ---- */

NAOS_TEST(nested_block_quotes_default_limit)
{
    test_input_repeat("> ", 25000);
    test_text_append_cstr(&test_input, "a");
    test_run("nested block quotes", 0);

    /* 上限 1000 でそれより深いブロック引用を開かず、残りは段落のテキストになる（9.3） */
    test_text_repeat(&test_expected, "<blockquote>\n", 1000);
    test_text_append_cstr(&test_expected, "<p>");
    test_text_repeat(&test_expected, "&gt; ", 24000);
    test_text_append_cstr(&test_expected, "a</p>\n");
    test_text_repeat(&test_expected, "</blockquote>\n", 1000);
    test_check_expected();
}

NAOS_TEST(nested_block_quotes_raised_limit)
{
    test_input_repeat("> ", 25000);
    test_text_append_cstr(&test_input, "a");
    test_run_bytes("nested block quotes", TEST_RAISED_NESTING_DEPTH, TEST_BYTES_PER_INPUT_BYTE_DEEP);

    test_text_repeat(&test_expected, "<blockquote>\n", 25000);
    test_text_append_cstr(&test_expected, "<p>a</p>\n");
    test_text_repeat(&test_expected, "</blockquote>\n", 25000);
    test_check_expected();
}

NAOS_TEST(deeply_nested_lists)
{
    size_t depth;

    for (depth = 0; depth < 500; depth++)
    {
        test_input_repeat("  ", depth);
        test_text_append_cstr(&test_input, "* a\n");
    }
    test_run("deeply nested lists", 0);

    /* リストと項目の 500 段は既定の上限 1000 の内側に収まる */
    test_text_repeat(&test_expected, "<ul>\n<li>a\n", 499);
    test_text_append_cstr(&test_expected, "<ul>\n<li>a</li>\n</ul>\n");
    test_text_repeat(&test_expected, "</li>\n</ul>\n", 499);
    test_check_expected();
    NAOS_CHECK_UINT_EQ(500u, test_out_count("<ul>"));
    NAOS_CHECK_UINT_EQ(500u, test_out_count("<li>"));
}

/* ---- 文字とコードスパン ---- */

NAOS_TEST(u0000_in_input)
{
    test_text_append(&test_input, "abc\0de\0", 7);
    test_run("U+0000 in input", 0);

    test_text_append_cstr(&test_expected, "<p>abc\xEF\xBF\xBD"
                                          "de\xEF\xBF\xBD</p>\n");
    test_check_expected();
}

NAOS_TEST(backticks)
{
    size_t i;

    for (i = 1; i < 2500; i++)
    {
        test_text_append_cstr(&test_input, "e");
        test_input_repeat("`", i);
    }
    test_run("backticks", 0);

    /* 長さの違う並びは対にならず、全体が 1 つの段落のテキストになる */
    test_expect_paragraph_of_input();
    test_check_expected();
    NAOS_CHECK_UINT_EQ(0u, test_out_count("<code>"));
}

/* ---- 閉じのないリンクと生 HTML ---- */

NAOS_TEST(unclosed_links_a)
{
    test_input_repeat("[a](<b", 30000);
    test_run("unclosed links A", 0);

    test_text_append_cstr(&test_expected, "<p>");
    test_text_repeat(&test_expected, "[a](&lt;b", 30000);
    test_text_append_cstr(&test_expected, "</p>\n");
    test_check_expected();
}

NAOS_TEST(unclosed_links_b)
{
    test_input_repeat("[a](b", 30000);
    test_run("unclosed links B", 0);

    test_expect_paragraph_of_input();
    test_check_expected();
}

/* "</" の後に open を count 回並べた入力が、生 HTML を含まない元のテキストの段落になることを確かめる */
static void test_unclosed_html(const char *name, const char *open, const char *escaped, size_t count)
{
    size_t escaped_len = strlen(escaped);

    test_text_append_cstr(&test_input, "</");
    test_input_repeat(open, count);
    test_run(name, 0);

    /* 段落の末尾のスペースは除かれる */
    test_text_append_cstr(&test_expected, "<p>&lt;/");
    test_text_repeat(&test_expected, escaped, count);
    if (escaped[escaped_len - 1] == ' ')
    {
        test_expected.len--;
        test_expected.data[test_expected.len] = '\0';
    }
    test_text_append_cstr(&test_expected, "</p>\n");
    test_check_expected();
}

NAOS_TEST(unclosed_html_comments)
{
    test_unclosed_html("unclosed <!--", "<!--", "&lt;!--", 300000);
}

NAOS_TEST(unclosed_processing_instructions)
{
    test_unclosed_html("unclosed <?", "<?", "&lt;?", 300000);
}

NAOS_TEST(unclosed_cdata)
{
    test_unclosed_html("unclosed <![CDATA[", "<![CDATA[", "&lt;![CDATA[", 300000);
}

NAOS_TEST(unclosed_declarations)
{
    test_unclosed_html("unclosed <!A", "<!A ", "&lt;!A ", 300000);
}

/* ---- 空行の多い深いリストと深いブロック引用の中の強調 ---- */

NAOS_TEST(empty_lines_in_deeply_nested_lists_default_limit)
{
    test_input_repeat("- ", 30000);
    test_text_append_cstr(&test_input, "x");
    test_input_repeat("\n", 30000);
    test_run("empty lines in deeply nested lists", 0);

    /* リストと項目の 500 段で上限 1000 に達し、残りの `- … x` は最も深い項目の段落のテキストになる（9.3） */
    test_text_repeat(&test_expected, "<ul>\n<li>\n", 499);
    test_text_append_cstr(&test_expected, "<ul>\n<li>");
    test_text_repeat(&test_expected, "- ", 29500);
    test_text_append_cstr(&test_expected, "x</li>\n</ul>\n");
    test_text_repeat(&test_expected, "</li>\n</ul>\n", 499);
    test_check_expected();
}

NAOS_TEST(empty_lines_in_deeply_nested_lists_raised_limit)
{
    test_input_repeat("- ", 30000);
    test_text_append_cstr(&test_input, "x");
    test_input_repeat("\n", 30000);
    /*
     * 設計の※1: 上限を上げた変種は出力の正しさだけを確かめ、時間の上限をかけない（parser-core の空行ごとの継続
     * 判定は開いているブロックの深さに比例し、ここでは入力長の二乗に近い時間になる）
     */
    test_run_checked("empty lines in deeply nested lists", TEST_RAISED_NESTING_DEPTH, 0, TEST_BYTES_PER_INPUT_BYTE_DEEP,
                     false);

    test_text_repeat(&test_expected, "<ul>\n<li>\n", 29999);
    test_text_append_cstr(&test_expected, "<ul>\n<li>x</li>\n</ul>\n");
    test_text_repeat(&test_expected, "</li>\n</ul>\n", 29999);
    test_check_expected();
}

NAOS_TEST(empty_lines_in_deeply_nested_lists_in_blockquote_default_limit)
{
    test_text_append_cstr(&test_input, "> ");
    test_input_repeat("- ", 30000);
    test_text_append_cstr(&test_input, "x\n");
    test_input_repeat(">\n", 30000);
    test_run("empty lines in deeply nested lists in blockquote", 0);

    /* ブロック引用の 1 段とリストと項目の 499 段とリストの 1 段で上限 1000 に達する（9.3） */
    test_text_append_cstr(&test_expected, "<blockquote>\n");
    test_text_repeat(&test_expected, "<ul>\n<li>\n", 499);
    test_text_append_cstr(&test_expected, "<ul>\n<li>");
    test_text_repeat(&test_expected, "- ", 29500);
    test_text_append_cstr(&test_expected, "x</li>\n</ul>\n");
    test_text_repeat(&test_expected, "</li>\n</ul>\n", 499);
    test_text_append_cstr(&test_expected, "</blockquote>\n");
    test_check_expected();
}

NAOS_TEST(empty_lines_in_deeply_nested_lists_in_blockquote_raised_limit)
{
    test_text_append_cstr(&test_input, "> ");
    test_input_repeat("- ", 30000);
    test_text_append_cstr(&test_input, "x\n");
    test_input_repeat(">\n", 30000);
    /* 設計の※1: 出力の正しさだけを確かめ、時間の上限をかけない */
    test_run_checked("empty lines in deeply nested lists in blockquote", TEST_RAISED_NESTING_DEPTH, 0,
                     TEST_BYTES_PER_INPUT_BYTE_DEEP, false);

    test_text_append_cstr(&test_expected, "<blockquote>\n");
    test_text_repeat(&test_expected, "<ul>\n<li>\n", 29999);
    test_text_append_cstr(&test_expected, "<ul>\n<li>x</li>\n</ul>\n");
    test_text_repeat(&test_expected, "</li>\n</ul>\n", 29999);
    test_text_append_cstr(&test_expected, "</blockquote>\n");
    test_check_expected();
}

NAOS_TEST(emph_in_deep_blockquote_default_limit)
{
    test_input_repeat(">", 100000);
    test_input_repeat("a*", 100000);
    /* 設計の※1: 既定の設定だけを確かめる。単語の中の `*` が 2 バイトごとにデリミタになる密な類型 */
    test_run_bytes("emph in deep blockquote", 0, TEST_BYTES_PER_INPUT_BYTE_DENSE);

    /* 単語の中の `*` は開きにも閉じにもなり、隣り合う 2 個ずつが強調になる */
    test_text_repeat(&test_expected, "<blockquote>\n", 1000);
    test_text_append_cstr(&test_expected, "<p>");
    test_text_repeat(&test_expected, "&gt;", 99000);
    test_text_repeat(&test_expected, "a<em>a</em>", 50000);
    test_text_append_cstr(&test_expected, "</p>\n");
    test_text_repeat(&test_expected, "</blockquote>\n", 1000);
    test_check_expected();
}

/*
 * 1 行に並べたリストの記号（unit を count 回）の後に x を置いた入力が、上限 max_depth で count 段のリストと
 * 項目の入れ子になることを確かめる。区切り線の規則は入れ子の段ごとに行の残りを調べるが、不成立の位置の記憶で
 * 二乗にならない（commonmark の tasks.md の Implementation Notes 4.7）
 */
static void test_list_markers_on_one_line(const char *name, const char *unit, size_t count, size_t max_depth)
{
    test_input_repeat(unit, count);
    test_text_append_cstr(&test_input, "x");
    test_run_bytes(name, max_depth, TEST_BYTES_PER_INPUT_BYTE_DEEP);

    test_text_repeat(&test_expected, "<ul>\n<li>\n", count - 1);
    test_text_append_cstr(&test_expected, "<ul>\n<li>x</li>\n</ul>\n");
    test_text_repeat(&test_expected, "</li>\n</ul>\n", count - 1);
    test_check_expected();
}

NAOS_TEST(list_markers_with_spaces_on_one_line)
{
    test_list_markers_on_one_line("list markers with spaces on one line", "- ", 100000, 2 * TEST_RAISED_NESTING_DEPTH);
}

NAOS_TEST(list_markers_with_tabs_on_one_line)
{
    test_list_markers_on_one_line("list markers with tabs on one line", "-\t", 100000, 2 * TEST_RAISED_NESTING_DEPTH);
}

/* ---- 参照 ---- */

NAOS_TEST(many_references)
{
    char item[64];
    size_t i;

    for (i = 1; i <= 25000; i++)
    {
        snprintf(item, sizeof(item), "[x%lu]: /u%lu\n", (unsigned long)i, (unsigned long)i);
        test_text_append_cstr(&test_input, item);
    }
    test_text_append_cstr(&test_input, "\n");
    for (i = 1; i <= 25000; i++)
    {
        snprintf(item, sizeof(item), (i < 25000) ? "[x%lu] " : "[x%lu]", (unsigned long)i);
        test_text_append_cstr(&test_input, item);
    }
    test_run("many references", 0);

    test_text_append_cstr(&test_expected, "<p>");
    for (i = 1; i <= 25000; i++)
    {
        snprintf(item, sizeof(item), (i < 25000) ? "<a href=\"/u%lu\">x%lu</a> " : "<a href=\"/u%lu\">x%lu</a>",
                 (unsigned long)i, (unsigned long)i);
        test_text_append_cstr(&test_expected, item);
    }
    test_text_append_cstr(&test_expected, "</p>\n");
    test_check_expected();
    NAOS_CHECK_UINT_EQ(25000u, test_out_count("<a href="));
}

NAOS_TEST(reference_expansion)
{
    size_t links;

    test_text_append_cstr(&test_input, "[a]: <");
    test_input_repeat("x", 50000);
    test_text_append_cstr(&test_input, ">\n\n");
    test_input_repeat("[a]", 50000);
    test_run("reference expansion", 0);

    /* 展開量の上限で途中から参照リンクを作らず、括弧のテキストになる（9.4） */
    links = test_out_count("<a href=\"");
    NAOS_CHECK_UINT_GT(links, 0u);
    NAOS_CHECK_UINT_LT(links, 50000u);
    /* 作られたリンクは `[a][a]` の完全参照で、`[a]` を 2 個ずつ使う */
    NAOS_CHECK_UINT_EQ(50000u - (2u * links), test_out_count("[a]"));
    NAOS_CHECK_UINT_LE(test_out.len, 8u * test_input.len);
    test_check_ends("<p><a href=\"xxxx", "[a][a]</p>\n");
}

/* clang-format off */
NAOS_SUITE(pathological,
    NAOS_SET_SETUP(install_allocator),
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(nested_strong_emph),
    NAOS_ADD_TEST(many_emph_closers_with_no_openers),
    NAOS_ADD_TEST(many_emph_openers_with_no_closers),
    NAOS_ADD_TEST(many_link_closers_with_no_openers),
    NAOS_ADD_TEST(many_link_openers_with_no_closers),
    NAOS_ADD_TEST(mismatched_openers_and_closers),
    NAOS_ADD_TEST(issue_389),
    NAOS_ADD_TEST(openers_and_closers_multiple_of_3),
    NAOS_ADD_TEST(link_openers_and_emph_closers),
    NAOS_ADD_TEST(pattern_bracket_paren_repeated),
    NAOS_ADD_TEST(pattern_image_empty_link_repeated_default_limit),
    NAOS_ADD_TEST(pattern_image_empty_link_repeated_raised_limit),
    NAOS_ADD_TEST(hard_link_emph_case),
    NAOS_ADD_TEST(nested_brackets),
    NAOS_ADD_TEST(nested_block_quotes_default_limit),
    NAOS_ADD_TEST(nested_block_quotes_raised_limit),
    NAOS_ADD_TEST(deeply_nested_lists),
    NAOS_ADD_TEST(u0000_in_input),
    NAOS_ADD_TEST(backticks),
    NAOS_ADD_TEST(unclosed_links_a),
    NAOS_ADD_TEST(unclosed_links_b),
    NAOS_ADD_TEST(unclosed_html_comments),
    NAOS_ADD_TEST(unclosed_processing_instructions),
    NAOS_ADD_TEST(unclosed_cdata),
    NAOS_ADD_TEST(unclosed_declarations),
    NAOS_ADD_TEST(empty_lines_in_deeply_nested_lists_default_limit),
    NAOS_ADD_TEST(empty_lines_in_deeply_nested_lists_raised_limit),
    NAOS_ADD_TEST(empty_lines_in_deeply_nested_lists_in_blockquote_default_limit),
    NAOS_ADD_TEST(empty_lines_in_deeply_nested_lists_in_blockquote_raised_limit),
    NAOS_ADD_TEST(emph_in_deep_blockquote_default_limit),
    NAOS_ADD_TEST(list_markers_with_spaces_on_one_line),
    NAOS_ADD_TEST(list_markers_with_tabs_on_one_line),
    NAOS_ADD_TEST(many_references),
    NAOS_ADD_TEST(reference_expansion)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(pathological)
)
/* clang-format on */
