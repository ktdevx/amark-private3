/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * GFM の病的入力のテスト（gfm の設計の PathologicalTest、要件 12.1〜12.5）。
 * 設計の類型（取り消し線、表、拡張オートリンク、タスクリスト項目、tagfilter）の入力をテストの中で生成し、
 * 簡易変換（amark_gfm_convert_to_html、生 HTML と危険な URL を許可した設定）で HTML にして、規定の HTML と
 * 比べる（完全一致に加え、リンクやタグの個数）。CommonMark の病的入力の類型のうち代表（入れ子の強調、開きだけの
 * ブラケット、深い引用、閉じのない HTML コメント）も GFM 方言で実行する（12.5）。
 *
 * 上限は cmark_pathological_test.c と同じ（設計の PathologicalTest）。各変換について次を確かめる:
 * - CPU 時間: clock() で測った方言の生成・解析・描画の合計が 5 秒以内（12.2）。実行ファイル全体の上限は
 *   CTest の TIMEOUT（tests/CMakeLists.txt）で設ける。
 * - メモリ: 計測アロケータの bytes_peak が「空の入力の変換の bytes_peak（方言とパーサと出力先の固定の
 *   確保）+ 入力長によらない許容量 + 定数 × 入力長」以下（12.4）。定数は CommonMark の病的入力テストと同じ
 *   分類で、既定 64 倍、密な類型 256 倍、深い入れ子の類型 512 倍（TEST_BYTES_PER_INPUT_BYTE_* の説明）。
 * - 後片付けの後に計測アロケータの生存ブロック数が 0。
 *
 * 拡張オートリンクの期待は本仕様の解釈（gfm の設計の「仕様の解釈の記録」）に従う。cmark-gfm と違う点のうち
 * ここに現れるのは、`.` のない `www.` と `http://`（リンクにならない）、メールアドレスのドメインの空の区間
 * （リンクにならない）、表の補完の予算の境界（行数）、タスクのマーカーの属性の順（GFM 仕様の例の形）。
 *
 * 入力と期待の HTML はテスト側の作業領域なので C 標準ライブラリの malloc で確保し、計測に含めない。
 */
#include <amark/buffer.h>
#include <amark/error.h>
#include <amark/gfm_html.h>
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

/* 1 回の変換の CPU 時間の上限（ミリ秒、12.2。CommonMark の病的入力テストと同じ） */
#define TEST_MAX_MILLISECONDS 5000u

/*
 * bytes_peak の入力長あたりの上限（固定分を除く、12.4）。CommonMark の病的入力テストと同じ分類:
 * - 既定: 64 倍
 * - DENSE: 入力の数バイトごとにデリミタ・ブラケット・ノードを作る密な類型（入れ子の強調と取り消し線、開きだけ・
 *   閉じだけの `~~`、開きだけのブラケット、数バイトごとにセルを作る表、補完の予算の範囲で 1 バイトあたり 1 個まで
 *   空セルを補う短い行）: 256 倍
 * - DEEP: 上限を上げた深い入れ子の類型: 512 倍
 */
#define TEST_BYTES_PER_INPUT_BYTE 64u
#define TEST_BYTES_PER_INPUT_BYTE_DENSE 256u
#define TEST_BYTES_PER_INPUT_BYTE_DEEP 512u

/*
 * bytes_peak の入力長によらない許容量。空の入力の変換に含まれない、インライン段階で初めて確保する状態や
 * スタックの最初の容量の分（CommonMark の病的入力テストと同じ）
 */
#define TEST_FIXED_ALLOWANCE_BYTES 16384u

/* ブロックの入れ子の上限を上げた設定の値 */
#define TEST_RAISED_NESTING_DEPTH 100000u

/* 不一致の報告に出す前後のバイト数 */
#define TEST_CONTEXT_BYTES 40u

/* 表の補完の予算の最小値（src/syntax/syntax_table.c の TABLE_MIN_AUTOFILL、設計の AMARK_SYNTAX_TABLE_MIN_AUTOFILL） */
#define TEST_TABLE_MIN_AUTOFILL 65536u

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
        fprintf(stderr, "gfm_pathological_test: out of memory\n");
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
 * data（len バイト）を max_depth のブロックの入れ子の上限（0 なら既定値）で GFM 方言の簡易変換にかけ、test_out の
 * 内容を結果で置き換える。計測アロケータの統計を初期化してから変換し、CPU 時間と bytes_peak を *milliseconds と
 * *peak に書く
 */
static void test_convert_measured(const char *data, size_t len, size_t max_depth, size_t *milliseconds, size_t *peak)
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
    amark_html_options_init(&html_opts);
    html_opts.allow_raw_html = true;
    html_opts.allow_dangerous_urls = true;

    /* 生存ブロックがない状態で統計を初期化する（入力と期待はテスト側の malloc なので含まれない） */
    NAOS_REQUIRE_UINT_EQ(0u, test_allocator_stats().live);
    test_allocator_install();

    start = clock();
    err = amark_gfm_convert_to_html(data, len, &parse_opts, &html_opts, &test_out);
    end = clock();

    NAOS_REQUIRE_INT_EQ(AMARK_OK, err);
    NAOS_REQUIRE_TRUE((len == 0) || (test_out.data != NULL));

    *milliseconds = (size_t)(((double)(end - start) * 1000.0) / (double)CLOCKS_PER_SEC);
    *peak = test_allocator_stats().bytes_peak;
}

/*
 * test_input を max_depth（test_convert_measured と同じ）で変換し、CPU 時間（12.2）の上限と、bytes_peak（12.4。
 * 空の入力の変換の bytes_peak + 許容量 + bytes_per_byte × 入力長）の上限を確かめる。name は失敗の報告と時間の
 * 記録に使う
 */
static void test_run_with_limits(const char *name, size_t max_depth, size_t bytes_per_byte)
{
    size_t milliseconds;
    size_t peak;
    size_t limit;

    if (test_base_peak == 0)
    {
        test_convert_measured("", 0, 0, &milliseconds, &test_base_peak);
        NAOS_REQUIRE_UINT_GT(test_base_peak, 0u);
    }

    test_convert_measured(test_input.data, test_input.len, max_depth, &milliseconds, &peak);
    limit = test_base_peak + TEST_FIXED_ALLOWANCE_BYTES + (bytes_per_byte * test_input.len);

    printf("%-48s depth %-6lu input %8lu B  output %9lu B  cpu %5lu ms  peak %10lu B (%.1f x input)\n", name,
           (unsigned long)((max_depth > 0) ? max_depth : AMARK_PARSER_DEFAULT_MAX_NESTING_DEPTH),
           (unsigned long)test_input.len, (unsigned long)test_out.len, (unsigned long)milliseconds, (unsigned long)peak,
           (test_input.len > 0) ? ((double)(peak - test_base_peak) / (double)test_input.len) : 0.0);

    NAOS_NOTE("%s (max_nesting_depth %lu)", name, (unsigned long)max_depth);
    NAOS_CHECK_UINT_LE(milliseconds, TEST_MAX_MILLISECONDS);
    NAOS_CHECK_UINT_LE(peak, limit);
}

/* test_input をブロックの入れ子の既定の上限で変換し、設計の bytes_peak の上限（64 倍）を確かめる */
static void test_run(const char *name)
{
    test_run_with_limits(name, 0, TEST_BYTES_PER_INPUT_BYTE);
}

/* test_run と同じだが、bytes_peak の上限に bytes_per_byte 倍を使う */
static void test_run_bytes(const char *name, size_t bytes_per_byte)
{
    test_run_with_limits(name, 0, bytes_per_byte);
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

/* 入力の cstr を count 回並べる */
static void test_input_repeat(const char *cstr, size_t count)
{
    test_text_repeat(&test_input, cstr, count);
}

/* 期待の後ろに、入力の先頭 len バイトをそのまま内容とする段落 "<p>" + 入力 + "</p>\n" を足す */
static void test_expect_paragraph_of_input_prefix(size_t len)
{
    test_text_append_cstr(&test_expected, "<p>");
    test_text_append(&test_expected, test_input.data, len);
    test_text_append_cstr(&test_expected, "</p>\n");
}

/* 期待の後ろに、入力をそのまま内容とする段落を足す */
static void test_expect_paragraph_of_input(void)
{
    test_expect_paragraph_of_input_prefix(test_input.len);
}

/* 期待の後ろに、入力の最後の 1 バイト（段落の末尾で除かれるスペースや改行）を除いた段落を足す */
static void test_expect_paragraph_of_trimmed_input(void)
{
    test_expect_paragraph_of_input_prefix(test_input.len - 1);
}

/* 期待の後ろに、`www.` で始まる text を内容とし、`http://` を前置した宛先の拡張オートリンクを足す */
static void test_expect_www_link(const char *text, size_t len)
{
    test_text_append_cstr(&test_expected, "<a href=\"http://");
    test_text_append(&test_expected, text, len);
    test_text_append_cstr(&test_expected, "\">");
    test_text_append(&test_expected, text, len);
    test_text_append_cstr(&test_expected, "</a>");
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

/* ---- 取り消し線 ---- */

NAOS_TEST(many_strikethrough_openers_with_no_closers)
{
    test_input_repeat("~~a ", 50000);
    test_run_bytes("many ~~ openers with no closers", TEST_BYTES_PER_INPUT_BYTE_DENSE);

    /* 段落の末尾のスペースは除かれる */
    test_expect_paragraph_of_trimmed_input();
    test_check_expected();
    NAOS_CHECK_UINT_EQ(0u, test_out_count("<del>"));
}

NAOS_TEST(many_strikethrough_closers_with_no_openers)
{
    test_input_repeat("a~~ ", 50000);
    test_run_bytes("many ~~ closers with no openers", TEST_BYTES_PER_INPUT_BYTE_DENSE);

    test_expect_paragraph_of_trimmed_input();
    test_check_expected();
    NAOS_CHECK_UINT_EQ(0u, test_out_count("<del>"));
}

NAOS_TEST(nested_strikethrough)
{
    test_input_repeat("~~a ", 25000);
    test_text_append_cstr(&test_input, "b");
    test_input_repeat(" a~~", 25000);
    test_run_bytes("nested strikethrough", TEST_BYTES_PER_INPUT_BYTE_DENSE);

    test_text_append_cstr(&test_expected, "<p>");
    test_text_repeat(&test_expected, "<del>a ", 25000);
    test_text_append_cstr(&test_expected, "b");
    test_text_repeat(&test_expected, " a</del>", 25000);
    test_text_append_cstr(&test_expected, "</p>\n");
    test_check_expected();
}

NAOS_TEST(tilde_runs_of_different_lengths)
{
    size_t i;

    for (i = 1; i < 2500; i++)
    {
        test_text_append_cstr(&test_input, "e");
        test_input_repeat("~", i);
    }
    test_run("~ runs of different lengths");

    /* 長さ 2 の並びは 1 つだけで対にならず、他の長さは取り消し線にならない。全体が 1 つの段落のテキストになる */
    test_expect_paragraph_of_input();
    test_check_expected();
    NAOS_CHECK_UINT_EQ(0u, test_out_count("<del>"));
}

/* ---- 表 ---- */

NAOS_TEST(table_with_many_columns)
{
    test_input_repeat("|a", 5000);
    test_text_append_cstr(&test_input, "|\n");
    test_input_repeat("|-", 5000);
    test_text_append_cstr(&test_input, "|\n");
    /* 2 バイトごとにセルとテキストのノードを作る密な類型 */
    test_run_bytes("table with many columns", TEST_BYTES_PER_INPUT_BYTE_DENSE);

    /* データ行がないので <tbody> はない */
    test_text_append_cstr(&test_expected, "<table>\n<thead>\n<tr>\n");
    test_text_repeat(&test_expected, "<th>a</th>\n", 5000);
    test_text_append_cstr(&test_expected, "</tr>\n</thead>\n</table>\n");
    test_check_expected();
}

NAOS_TEST(table_with_many_rows)
{
    test_text_append_cstr(&test_input, "|a|b|\n|-|-|\n");
    test_input_repeat("|c|d|\n", 50000);
    test_run_bytes("table with many rows", TEST_BYTES_PER_INPUT_BYTE_DENSE);

    test_text_append_cstr(&test_expected, "<table>\n<thead>\n<tr>\n<th>a</th>\n<th>b</th>\n</tr>\n</thead>\n<tbody>\n");
    test_text_repeat(&test_expected, "<tr>\n<td>c</td>\n<td>d</td>\n</tr>\n", 50000);
    test_text_append_cstr(&test_expected, "</tbody>\n</table>\n");
    test_check_expected();
}

NAOS_TEST(header_and_delimiter_candidates_without_table)
{
    /* 区切り行の候補の直前の行のセルの数（2）が区切り行（1）と合わず、表を始めない。全体が 1 つの段落になる */
    test_input_repeat("|a|b|\n|-|\n", 25000);
    test_run("header and delimiter candidates without table");

    test_expect_paragraph_of_trimmed_input();
    test_check_expected();
    NAOS_CHECK_UINT_EQ(0u, test_out_count("<table>"));
}

NAOS_TEST(many_column_header_with_short_rows)
{
    const size_t columns = 5000;
    const size_t rows = 50000;
    /* ヘッダ行と区切り行の長さ（行末を除く）。表の行として読んだバイト数の初期値になる */
    const size_t header_bytes = 2 * ((2 * columns) + 1);
    size_t data_rows = 0;
    size_t i;

    test_input_repeat("|a", columns);
    test_text_append_cstr(&test_input, "|\n");
    test_input_repeat("|-", columns);
    test_text_append_cstr(&test_input, "|\n");
    test_input_repeat("a\n", rows);
    /*
     * 補完の予算は空セルの数を max(65536, 読んだバイト数) に抑えるので、短い行が入力の 1 バイトあたり最大 1 個の
     * セルのノードを作る密な類型になる（表の列の多いヘッダと同じ分類）
     */
    test_run_bytes("many-column header with short rows", TEST_BYTES_PER_INPUT_BYTE_DENSE);

    /*
     * 補完の予算（12.3）: 行 `a` ごとに 4999 個の空セルを補い、補った数が max(65536, 読んだバイト数) を超える行から
     * 表を終える。読んだバイト数は 2 × 10001 + 行数なので上限は 65536 のままで、13 行で尽きる
     */
    while (((data_rows + 1) * (columns - 1)) <= TEST_TABLE_MIN_AUTOFILL)
    {
        data_rows++;
    }
    NAOS_REQUIRE_UINT_EQ(13u, data_rows);
    NAOS_REQUIRE_UINT_LT(header_bytes + data_rows, TEST_TABLE_MIN_AUTOFILL);

    test_text_append_cstr(&test_expected, "<table>\n<thead>\n<tr>\n");
    test_text_repeat(&test_expected, "<th>a</th>\n", columns);
    test_text_append_cstr(&test_expected, "</tr>\n</thead>\n<tbody>\n");
    for (i = 0; i < data_rows; i++)
    {
        test_text_append_cstr(&test_expected, "<tr>\n<td>a</td>\n");
        test_text_repeat(&test_expected, "<td></td>\n", columns - 1);
        test_text_append_cstr(&test_expected, "</tr>\n");
    }
    test_text_append_cstr(&test_expected, "</tbody>\n</table>\n<p>");
    /* 残りの行は 1 つの段落になる（ソフト改行は改行で出力される） */
    test_text_repeat(&test_expected, "a\n", rows - data_rows - 1);
    test_text_append_cstr(&test_expected, "a</p>\n");
    test_check_expected();

    /* 予算がなければ出力は 50000 × 5000 個のセルになる。予算で入力の長さの定数倍に収まる */
    NAOS_CHECK_UINT_EQ(1u + data_rows, test_out_count("<tr>"));
    NAOS_CHECK_UINT_LE(test_out.len, 8u * test_input.len);
}

NAOS_TEST(cell_with_many_escaped_pipes)
{
    test_text_append_cstr(&test_input, "|a|\n|-|\n");
    test_input_repeat("\\|", 50000);
    test_text_append_cstr(&test_input, "\n");
    test_run("cell with many \\|");

    /* `\|` は `|` に戻されてセルの内容になる */
    test_text_append_cstr(&test_expected, "<table>\n<thead>\n<tr>\n<th>a</th>\n</tr>\n</thead>\n<tbody>\n<tr>\n<td>");
    test_text_repeat(&test_expected, "|", 50000);
    test_text_append_cstr(&test_expected, "</td>\n</tr>\n</tbody>\n</table>\n");
    test_check_expected();
}

/* ---- 拡張オートリンク ---- */

NAOS_TEST(many_www_prefixes)
{
    test_input_repeat("www.", 50000);
    test_run("many www.");

    /* 全体が 1 つのドメインになり、末尾の `.` を除いた 1 つのリンクになる */
    test_text_append_cstr(&test_expected, "<p>");
    test_expect_www_link(test_input.data, test_input.len - 1);
    test_text_append_cstr(&test_expected, ".</p>\n");
    test_check_expected();
    NAOS_CHECK_UINT_EQ(1u, test_out_count("<a "));
}

NAOS_TEST(many_www_prefixes_without_domain)
{
    test_input_repeat("www. ", 50000);
    test_run("many www. without domain");

    /* `www.` の後に区間がなく、どれもリンクにならない */
    test_expect_paragraph_of_trimmed_input();
    test_check_expected();
    NAOS_CHECK_UINT_EQ(0u, test_out_count("<a "));
}

NAOS_TEST(many_www_prefixes_with_underscores)
{
    test_input_repeat("www._", 50000);
    test_run("many www._");

    /*
     * `_` は始められる位置を作る文字でもある。`.` が 11 個以上のドメインは最後の 2 区間の `_` を許す対策
     * （設計の「仕様と実装が食い違い、実装に合わせた箇所」）で、全体が 1 つのドメインとして 1 回だけ読まれ、
     * 末尾の `._` を除いた 1 つのリンクになる
     */
    test_text_append_cstr(&test_expected, "<p>");
    test_expect_www_link(test_input.data, test_input.len - 2);
    test_text_append_cstr(&test_expected, "._</p>\n");
    test_check_expected();
    NAOS_CHECK_UINT_EQ(1u, test_out_count("<a "));
}

NAOS_TEST(many_http_schemes)
{
    test_input_repeat("http://", 50000);
    test_run("many http://");

    /* スキームの後のドメインに `.` がなく、どれもリンクにならない */
    test_expect_paragraph_of_input();
    test_check_expected();
    NAOS_CHECK_UINT_EQ(0u, test_out_count("<a "));
}

NAOS_TEST(many_at_signs)
{
    test_input_repeat("@", 50000);
    test_run("many @");

    test_expect_paragraph_of_input();
    test_check_expected();
    NAOS_CHECK_UINT_EQ(0u, test_out_count("<a "));
}

NAOS_TEST(many_local_parts_and_at_signs)
{
    test_input_repeat("a@", 50000);
    test_run("many a@");

    /* どの `@` の右にも `.` がなく、メールアドレスにならない */
    test_expect_paragraph_of_input();
    test_check_expected();
    NAOS_CHECK_UINT_EQ(0u, test_out_count("<a "));
}

NAOS_TEST(many_local_parts_followed_by_domain_dots)
{
    test_input_repeat("a@", 25000);
    test_input_repeat(".b", 25000);
    test_run("a@ repeated then .b repeated");

    /* 最後の `@` の右は空の区間で始まり（仕様の解釈の記録）、メールアドレスにならない */
    test_expect_paragraph_of_input();
    test_check_expected();
    NAOS_CHECK_UINT_EQ(0u, test_out_count("<a "));
}

NAOS_TEST(url_with_long_domain)
{
    test_text_append_cstr(&test_input, "http://");
    test_input_repeat("a", 100000);
    test_text_append_cstr(&test_input, ".com");
    test_run("URL with long domain");

    test_text_append_cstr(&test_expected, "<p><a href=\"");
    test_text_append(&test_expected, test_input.data, test_input.len);
    test_text_append_cstr(&test_expected, "\">");
    test_text_append(&test_expected, test_input.data, test_input.len);
    test_text_append_cstr(&test_expected, "</a></p>\n");
    test_check_expected();
}

NAOS_TEST(url_with_long_domain_of_many_underscore_segments)
{
    test_text_append_cstr(&test_input, "www.");
    test_input_repeat("a_.", 50000);
    test_text_append_cstr(&test_input, "b");
    test_run("URL with many a_. segments");

    /* `.` が 11 個以上なので最後の 2 区間の `_` が許され、全体が 1 つのリンクになる */
    test_text_append_cstr(&test_expected, "<p>");
    test_expect_www_link(test_input.data, test_input.len);
    test_text_append_cstr(&test_expected, "</p>\n");
    test_check_expected();
}

NAOS_TEST(url_with_many_parentheses)
{
    test_text_append_cstr(&test_input, "www.a.b/");
    test_input_repeat("(", 50000);
    test_input_repeat(")", 50000);
    test_run("URL with many parentheses");

    /* `(` と `)` の数が等しく、末尾の `)` を除かない */
    test_text_append_cstr(&test_expected, "<p>");
    test_expect_www_link(test_input.data, test_input.len);
    test_text_append_cstr(&test_expected, "</p>\n");
    test_check_expected();
}

NAOS_TEST(url_with_many_unbalanced_closing_parentheses)
{
    test_text_append_cstr(&test_input, "www.a.b/");
    test_input_repeat("(", 25000);
    test_input_repeat(")", 50000);
    test_run("URL with many unbalanced )");

    /* 対応のない末尾の `)` を 1 個ずつ 25000 回除く（括弧は数え直さない） */
    test_text_append_cstr(&test_expected, "<p>");
    test_expect_www_link(test_input.data, test_input.len - 25000);
    test_text_repeat(&test_expected, ")", 25000);
    test_text_append_cstr(&test_expected, "</p>\n");
    test_check_expected();
}

NAOS_TEST(url_with_many_trailing_punctuation)
{
    test_text_append_cstr(&test_input, "www.a.b/c");
    test_input_repeat("?!.,:", 10000);
    test_run("URL with many trailing punctuation");

    test_text_append_cstr(&test_expected, "<p>");
    test_expect_www_link("www.a.b/c", 9);
    test_text_append(&test_expected, test_input.data + 9, test_input.len - 9);
    test_text_append_cstr(&test_expected, "</p>\n");
    test_check_expected();
}

NAOS_TEST(many_urls_in_link_text)
{
    test_text_append_cstr(&test_input, "[");
    test_input_repeat("www.a.b ", 25000);
    test_text_append_cstr(&test_input, "](c)");
    test_run("many URLs in link text");

    /* 開いたブラケットがある間は URL を作らない。リンクのテキストのまま */
    test_text_append_cstr(&test_expected, "<p><a href=\"c\">");
    test_text_append(&test_expected, test_input.data + 1, test_input.len - 5);
    test_text_append_cstr(&test_expected, "</a></p>\n");
    test_check_expected();
    NAOS_CHECK_UINT_EQ(1u, test_out_count("<a "));
}

/* ---- タスクリスト項目 ---- */

NAOS_TEST(deeply_nested_task_list)
{
    size_t depth;

    for (depth = 0; depth < 1000; depth++)
    {
        test_input_repeat("  ", depth);
        test_text_append_cstr(&test_input, "- [ ] a\n");
    }
    /* リストと項目の 1000 段は 2000 の深さになるので、上限を上げて確かめる */
    test_run_with_limits("deeply nested task list", TEST_RAISED_NESTING_DEPTH, TEST_BYTES_PER_INPUT_BYTE);

    test_text_repeat(&test_expected, "<ul>\n<li><input disabled=\"\" type=\"checkbox\"> a\n", 999);
    test_text_append_cstr(&test_expected, "<ul>\n<li><input disabled=\"\" type=\"checkbox\"> a</li>\n</ul>\n");
    test_text_repeat(&test_expected, "</li>\n</ul>\n", 999);
    test_check_expected();
    NAOS_CHECK_UINT_EQ(1000u, test_out_count("<input "));
}

/* ---- tagfilter ---- */

NAOS_TEST(many_tag_like_less_than_signs)
{
    test_input_repeat("<t", 50000);
    test_run("many <t");

    /* どれもタグではなく、テキストとしてエスケープされる */
    test_text_append_cstr(&test_expected, "<p>");
    test_text_repeat(&test_expected, "&lt;t", 50000);
    test_text_append_cstr(&test_expected, "</p>\n");
    test_check_expected();
}

NAOS_TEST(many_filtered_inline_tags)
{
    test_text_append_cstr(&test_input, "x");
    test_input_repeat("<title>", 50000);
    test_run("many filtered inline <title>");

    /* インラインの生 HTML ごとに先頭の `<` を照合する */
    test_text_append_cstr(&test_expected, "<p>x");
    test_text_repeat(&test_expected, "&lt;title>", 50000);
    test_text_append_cstr(&test_expected, "</p>\n");
    test_check_expected();
}

NAOS_TEST(many_tag_like_less_than_signs_in_html_block)
{
    test_text_append_cstr(&test_input, "<div>\n");
    test_input_repeat("<title><t", 25000);
    test_text_append_cstr(&test_input, "\n");
    test_run("many <title><t in HTML block");

    /* HTML ブロックは literal の中のすべての `<` を照合し、対象のタグだけを置き換える */
    test_text_append_cstr(&test_expected, "<div>\n");
    test_text_repeat(&test_expected, "&lt;title><t", 25000);
    test_text_append_cstr(&test_expected, "\n");
    test_check_expected();
}

/* ---- CommonMark の病的入力の代表（12.5） ---- */

NAOS_TEST(cmark_nested_strong_emph)
{
    test_input_repeat("*a **a ", 32500);
    test_text_append_cstr(&test_input, "b");
    test_input_repeat(" a** a*", 32500);
    test_run_bytes("CommonMark: nested strong emph", TEST_BYTES_PER_INPUT_BYTE_DENSE);

    test_text_append_cstr(&test_expected, "<p>");
    test_text_repeat(&test_expected, "<em>a <strong>a ", 32500);
    test_text_append_cstr(&test_expected, "b");
    test_text_repeat(&test_expected, " a</strong> a</em>", 32500);
    test_text_append_cstr(&test_expected, "</p>\n");
    test_check_expected();
}

NAOS_TEST(cmark_many_link_openers_with_no_closers)
{
    test_input_repeat("[a", 32500);
    test_run_bytes("CommonMark: many link openers with no closers", TEST_BYTES_PER_INPUT_BYTE_DENSE);

    test_expect_paragraph_of_input();
    test_check_expected();
}

NAOS_TEST(cmark_nested_block_quotes)
{
    test_input_repeat("> ", 25000);
    test_text_append_cstr(&test_input, "a");
    test_run("CommonMark: nested block quotes");

    /* 上限 1000 でそれより深いブロック引用を開かず、残りは段落のテキストになる */
    test_text_repeat(&test_expected, "<blockquote>\n", 1000);
    test_text_append_cstr(&test_expected, "<p>");
    test_text_repeat(&test_expected, "&gt; ", 24000);
    test_text_append_cstr(&test_expected, "a</p>\n");
    test_text_repeat(&test_expected, "</blockquote>\n", 1000);
    test_check_expected();
}

NAOS_TEST(cmark_unclosed_html_comments)
{
    test_text_append_cstr(&test_input, "</");
    test_input_repeat("<!--", 300000);
    test_run("CommonMark: unclosed <!--");

    test_text_append_cstr(&test_expected, "<p>&lt;/");
    test_text_repeat(&test_expected, "&lt;!--", 300000);
    test_text_append_cstr(&test_expected, "</p>\n");
    test_check_expected();
}

/* clang-format off */
NAOS_SUITE(pathological,
    NAOS_SET_SETUP(install_allocator),
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(many_strikethrough_openers_with_no_closers),
    NAOS_ADD_TEST(many_strikethrough_closers_with_no_openers),
    NAOS_ADD_TEST(nested_strikethrough),
    NAOS_ADD_TEST(tilde_runs_of_different_lengths),
    NAOS_ADD_TEST(table_with_many_columns),
    NAOS_ADD_TEST(table_with_many_rows),
    NAOS_ADD_TEST(header_and_delimiter_candidates_without_table),
    NAOS_ADD_TEST(many_column_header_with_short_rows),
    NAOS_ADD_TEST(cell_with_many_escaped_pipes),
    NAOS_ADD_TEST(many_www_prefixes),
    NAOS_ADD_TEST(many_www_prefixes_without_domain),
    NAOS_ADD_TEST(many_www_prefixes_with_underscores),
    NAOS_ADD_TEST(many_http_schemes),
    NAOS_ADD_TEST(many_at_signs),
    NAOS_ADD_TEST(many_local_parts_and_at_signs),
    NAOS_ADD_TEST(many_local_parts_followed_by_domain_dots),
    NAOS_ADD_TEST(url_with_long_domain),
    NAOS_ADD_TEST(url_with_long_domain_of_many_underscore_segments),
    NAOS_ADD_TEST(url_with_many_parentheses),
    NAOS_ADD_TEST(url_with_many_unbalanced_closing_parentheses),
    NAOS_ADD_TEST(url_with_many_trailing_punctuation),
    NAOS_ADD_TEST(many_urls_in_link_text),
    NAOS_ADD_TEST(deeply_nested_task_list),
    NAOS_ADD_TEST(many_tag_like_less_than_signs),
    NAOS_ADD_TEST(many_filtered_inline_tags),
    NAOS_ADD_TEST(many_tag_like_less_than_signs_in_html_block),
    NAOS_ADD_TEST(cmark_nested_strong_emph),
    NAOS_ADD_TEST(cmark_many_link_openers_with_no_closers),
    NAOS_ADD_TEST(cmark_nested_block_quotes),
    NAOS_ADD_TEST(cmark_unclosed_html_comments)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(pathological)
)
/* clang-format on */
