/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 規則の層の共有部品 TableScan（src/syntax/syntax_table_scan.c）の単体テスト。共有部品は非公開で export しない
 * ため、この実行ファイルへ直接コンパイルし、src/ を include パスに加えて syntax/syntax_internal.h を include
 * する。確かめること（要件 3.3、3.4、12.1）:
 * - 行のセル分割（amark_syntax_table_split_row）: 行の前後の空白の除去、先頭と末尾の `|` の有無、`\|` と `\\|`
 *   （どちらも区切りにならない）、コードスパンの中の `|`（区切りになる）、空のセル、空白だけの行と `|` だけの
 *   行（セル 0 個）、セルの内容の前後の空白（スペース、タブ、CR、LF、VT、FF）の除去、数えるだけの呼び出し
 *   （spans が NULL）と capacity を超えるセル（先頭から capacity 個だけ書き、数は全体）
 * - 区切り行の判定（amark_syntax_table_scan_delimiter_row）: `:-`・`-:`・`:-:`・`-` の揃え、前後の `|` の有無、
 *   セルの中の空白、数えるだけの呼び出しと capacity、区切り行でない行（`-` のないセル、余計な文字、空のセル、
 *   セル 0 個、`\|`）
 * - セルの内容の復元（amark_syntax_table_unescape_cell）: `\|` を `|` にし、`\\|` は `\|` になり、他の `\` は
 *   残すこと、既存の内容への追記、不正な引数、確保の失敗で out が呼び出し前の長さに戻ること
 * - 走査が確保しないことと、長い行（`\|` の多い行、列の多い行）を 1 回の走査で処理できること
 */
#include "syntax/syntax_internal.h"

#include <amark/buffer.h>
#include <amark/error.h>
#include <amark/memory.h>
#include <amark/slice.h>
#include <amark/syntax_node.h>

#include <naos/naos.h>

#include "support/test_allocator.h"

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

/* 文字列リテラル（NUL を含んでよい）の slice */
#define SLICE(s) amark_slice_make((s), sizeof(s) - 1)

/* 1 行のセルの数の上限（テストの期待値の表現に使う） */
#define TEST_MAX_CELLS 16u

/* 分割の結果の表現の大きさ */
#define TEST_DUMP_SIZE 256u

NAOS_SETUP(install_allocator)
{
    test_allocator_install();
}

NAOS_TEARDOWN(restore_default)
{
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
    test_allocator_uninstall();
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_allocator_set(NULL));
}

/*
 * line を分割した結果を、各セルの内容を `[` と `]` で囲んで並べた文字列として dump に書く（セル 0 個なら空文字列）。
 * 数えるだけの呼び出しの戻り値が分割の戻り値と等しいことと、走査が確保しないことも確かめる
 */
static void test_dump_split(const char *line, char dump[TEST_DUMP_SIZE])
{
    amark_syntax_table_cell_span_t spans[TEST_MAX_CELLS];
    amark_slice_t slice = amark_slice_make(line, strlen(line));
    size_t allocations = test_allocator_stats().allocations;
    size_t count;
    size_t counted;
    size_t pos = 0;
    size_t i;

    count = amark_syntax_table_split_row(slice, spans, TEST_MAX_CELLS);
    counted = amark_syntax_table_split_row(slice, NULL, 0);
    NAOS_CHECK_UINT_EQ(count, counted);
    NAOS_CHECK_UINT_EQ(allocations, test_allocator_stats().allocations);
    NAOS_REQUIRE_UINT_LE(count, TEST_MAX_CELLS);

    for (i = 0; i < count; i++)
    {
        size_t len;

        NAOS_REQUIRE_UINT_LE(spans[i].start, spans[i].end);
        NAOS_REQUIRE_UINT_LE(spans[i].end, slice.len);
        len = spans[i].end - spans[i].start;
        NAOS_REQUIRE_UINT_LT(pos + len + 2u, (size_t)TEST_DUMP_SIZE);
        dump[pos++] = '[';
        memcpy(dump + pos, line + spans[i].start, len);
        pos += len;
        dump[pos++] = ']';
    }

    dump[pos] = '\0';
}

/* line の分割の結果が expected（test_dump_split の表現）と一致することを確かめる */
static void test_expect_split(const char *line, const char *expected)
{
    char dump[TEST_DUMP_SIZE];

    test_dump_split(line, dump);
    NAOS_CHECK_STR_EQ(expected, dump);
}

/*
 * line の区切り行の判定の結果を確かめる。expected は各セルの揃えを 1 文字（N: なし、L: 左、R: 右、C: 中央）で
 * 並べた文字列で、空文字列なら区切り行でない（0 を返す）こと
 */
static void test_expect_delimiter(const char *line, const char *expected)
{
    unsigned char alignments[TEST_MAX_CELLS];
    amark_slice_t slice = amark_slice_make(line, strlen(line));
    size_t allocations = test_allocator_stats().allocations;
    size_t expected_count = strlen(expected);
    size_t count;
    size_t i;

    memset(alignments, 0xFF, sizeof(alignments));
    count = amark_syntax_table_scan_delimiter_row(slice, alignments, TEST_MAX_CELLS);
    NAOS_CHECK_UINT_EQ(expected_count, count);
    NAOS_CHECK_UINT_EQ(expected_count, amark_syntax_table_scan_delimiter_row(slice, NULL, 0));
    NAOS_CHECK_UINT_EQ(allocations, test_allocator_stats().allocations);

    if (count != expected_count)
    {
        return;
    }

    for (i = 0; i < count; i++)
    {
        unsigned char want = 0;

        switch (expected[i])
        {
        case 'N':
            want = (unsigned char)AMARK_SYNTAX_TABLE_ALIGN_NONE;
            break;
        case 'L':
            want = (unsigned char)AMARK_SYNTAX_TABLE_ALIGN_LEFT;
            break;
        case 'R':
            want = (unsigned char)AMARK_SYNTAX_TABLE_ALIGN_RIGHT;
            break;
        default:
            want = (unsigned char)AMARK_SYNTAX_TABLE_ALIGN_CENTER;
            break;
        }

        NAOS_CHECK_UINT_EQ(want, alignments[i]);
    }
}

/* cell の復元の結果が expected と一致することを確かめる */
static void test_expect_unescape(const char *cell, const char *expected)
{
    amark_buffer_t out;
    amark_slice_t out_slice;

    amark_buffer_init(&out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_table_unescape_cell(amark_slice_make(cell, strlen(cell)), &out));
    out_slice = amark_buffer_as_slice(&out);
    NAOS_CHECK_MEM_EQ(expected, strlen(expected), out_slice.data, out_slice.len);
    amark_buffer_deinit(&out);
}

/* ---- 行のセル分割 ---- */

NAOS_TEST(split_leading_and_trailing_pipes)
{
    test_expect_split("| a | b |", "[a][b]");
    test_expect_split("a | b", "[a][b]");
    test_expect_split("| a | b", "[a][b]");
    test_expect_split("a | b |", "[a][b]");
    test_expect_split("|a|b|", "[a][b]");
    test_expect_split("a", "[a]");
    test_expect_split("| a |", "[a]");
    test_expect_split("|a", "[a]");
    test_expect_split("a|", "[a]");
    test_expect_split("| foo | bar | baz |", "[foo][bar][baz]");
    /* 行の枠の `|` は 1 個だけ除く */
    test_expect_split("|| a ||", "[][a][]");
}

NAOS_TEST(split_trims_line_and_cell_whitespace)
{
    test_expect_split("   | a |   ", "[a]");
    test_expect_split("\t|\ta\t|\tb\t|\t", "[a][b]");
    test_expect_split("| a |\n", "[a]");
    test_expect_split("| a |\r\n", "[a]");
    test_expect_split("a \v|\f b", "[a][b]");
    test_expect_split("|  a  b  |", "[a  b]");
}

NAOS_TEST(split_empty_cells)
{
    test_expect_split("||", "[]");
    test_expect_split("| |", "[]");
    test_expect_split("|||", "[][]");
    test_expect_split("| | |", "[][]");
    test_expect_split("| a | | b |", "[a][][b]");
    test_expect_split("a||b", "[a][][b]");
    test_expect_split("a ||", "[a][]");
    test_expect_split("|| a", "[][a]");
}

NAOS_TEST(split_blank_line_and_single_pipe_have_no_cells)
{
    test_expect_split("", "");
    test_expect_split("   ", "");
    test_expect_split(" \t \r\n", "");
    test_expect_split("|", "");
    test_expect_split("  |  ", "");
}

NAOS_TEST(split_escaped_pipe)
{
    /* `\` の直後の `|` は区切りにならず、内容に残る（復元は amark_syntax_table_unescape_cell） */
    test_expect_split("| a \\| b |", "[a \\| b]");
    test_expect_split("a \\| b", "[a \\| b]");
    /* `\\|` でも区切りにならない（`\\` を対として扱わない） */
    test_expect_split("| a \\\\| b |", "[a \\\\| b]");
    /* 末尾の `\|` は行の枠ではない */
    test_expect_split("| a \\|", "[a \\|]");
    test_expect_split("a \\|", "[a \\|]");
    /* 先頭の `\|` も行の枠ではない */
    test_expect_split("\\| a |", "[\\| a]");
    test_expect_split("\\|", "[\\|]");
    /* `\` の直後でない `|` は区切り */
    test_expect_split("| a \\ | b |", "[a \\][b]");
    test_expect_split("| \\ |", "[\\]");
    test_expect_split("| `\\|` |", "[`\\|`]");
}

NAOS_TEST(split_pipe_inside_code_span_separates)
{
    /* コードスパンの中かどうかは見ない（GFM 仕様の例 200 と同じ。セルの分割はインラインの解析の前） */
    test_expect_split("| `a | b` |", "[`a][b`]");
    test_expect_split("| `\\|` | x |", "[`\\|`][x]");
    test_expect_split("| **a|b** |", "[**a][b**]");
}

NAOS_TEST(split_non_ascii_content)
{
    test_expect_split("| あ | い |", "[あ][い]");
    /* 前後の U+3000（和文の空白）は除かない（8 進のエスケープで書く） */
    test_expect_split("|\343\200\200a\343\200\200|", "[\343\200\200a\343\200\200]");
}

NAOS_TEST(split_spans_are_line_offsets)
{
    amark_syntax_table_cell_span_t spans[4];
    size_t count;

    count = amark_syntax_table_split_row(SLICE(" | ab |  c\\|d | |"), spans, 4);
    NAOS_REQUIRE_UINT_EQ(3u, count);
    NAOS_CHECK_UINT_EQ(3u, spans[0].start);
    NAOS_CHECK_UINT_EQ(5u, spans[0].end);
    NAOS_CHECK_UINT_EQ(9u, spans[1].start);
    NAOS_CHECK_UINT_EQ(13u, spans[1].end);
    /* 空のセルの範囲は空（start == end）で、行の中の位置を指す */
    NAOS_CHECK_UINT_EQ(spans[2].start, spans[2].end);
    NAOS_CHECK_UINT_GE(spans[2].start, 15u);
    NAOS_CHECK_UINT_LE(spans[2].end, 17u);
}

NAOS_TEST(split_respects_capacity)
{
    amark_syntax_table_cell_span_t spans[3];
    size_t count;

    memset(spans, 0xFF, sizeof(spans));
    count = amark_syntax_table_split_row(SLICE("| a | b | c | d |"), spans, 2);
    NAOS_CHECK_UINT_EQ(4u, count);
    NAOS_CHECK_UINT_EQ(2u, spans[0].start);
    NAOS_CHECK_UINT_EQ(3u, spans[0].end);
    NAOS_CHECK_UINT_EQ(6u, spans[1].start);
    NAOS_CHECK_UINT_EQ(7u, spans[1].end);
    /* capacity を超える位置には書かない */
    NAOS_CHECK_UINT_EQ((size_t)-1, spans[2].start);
    NAOS_CHECK_UINT_EQ((size_t)-1, spans[2].end);

    /* capacity 0 は spans が NULL でない場合も数えるだけ */
    NAOS_CHECK_UINT_EQ(4u, amark_syntax_table_split_row(SLICE("| a | b | c | d |"), spans, 0));
    NAOS_CHECK_UINT_EQ((size_t)-1, spans[2].start);
    /* 空のスライス（data が NULL） */
    NAOS_CHECK_UINT_EQ(0u, amark_syntax_table_split_row(amark_slice_make(NULL, 0), spans, 3));
}

/* ---- 区切り行 ---- */

NAOS_TEST(delimiter_alignments)
{
    test_expect_delimiter("| - | :- | -: | :-: |", "NLRC");
    test_expect_delimiter("|---|:---|---:|:---:|", "NLRC");
    test_expect_delimiter("- | :-", "NL");
    test_expect_delimiter("-", "N");
    test_expect_delimiter(":-", "L");
    test_expect_delimiter("-:", "R");
    test_expect_delimiter(":-:", "C");
    test_expect_delimiter("| --- |", "N");
    test_expect_delimiter("|-", "N");
    test_expect_delimiter("-|", "N");
    test_expect_delimiter("  |  :--  |  --:  |  \t", "LR");
    test_expect_delimiter("| - |\n", "N");
}

NAOS_TEST(delimiter_rejects_non_delimiter_rows)
{
    /* `-` のないセル */
    test_expect_delimiter("| : |", "");
    test_expect_delimiter("| :: |", "");
    test_expect_delimiter("| - | : |", "");
    test_expect_delimiter("| a | b |", "");
    /* 余計な文字 */
    test_expect_delimiter("| -a |", "");
    test_expect_delimiter("| - - |", "");
    test_expect_delimiter("| -:- |", "");
    test_expect_delimiter("| ::- |", "");
    test_expect_delimiter("| -:: |", "");
    test_expect_delimiter("| = |", "");
    test_expect_delimiter("| - | -x |", "");
    test_expect_delimiter("| \\- |", "");
    test_expect_delimiter("| - \\| - |", "");
    /* 空のセル */
    test_expect_delimiter("| - | | - |", "");
    test_expect_delimiter("||", "");
    test_expect_delimiter("| - ||", "");
    /* セル 0 個 */
    test_expect_delimiter("", "");
    test_expect_delimiter("   ", "");
    test_expect_delimiter("|", "");
}

NAOS_TEST(delimiter_respects_capacity)
{
    unsigned char alignments[3];

    memset(alignments, 0xFF, sizeof(alignments));
    NAOS_CHECK_UINT_EQ(4u, amark_syntax_table_scan_delimiter_row(SLICE("| :- | -: | :-: | - |"), alignments, 2));
    NAOS_CHECK_UINT_EQ((unsigned char)AMARK_SYNTAX_TABLE_ALIGN_LEFT, alignments[0]);
    NAOS_CHECK_UINT_EQ((unsigned char)AMARK_SYNTAX_TABLE_ALIGN_RIGHT, alignments[1]);
    NAOS_CHECK_UINT_EQ(0xFFu, alignments[2]);

    /* capacity 0 は alignments が NULL でない場合も数えるだけ */
    NAOS_CHECK_UINT_EQ(4u, amark_syntax_table_scan_delimiter_row(SLICE("| :- | -: | :-: | - |"), alignments, 0));
    NAOS_CHECK_UINT_EQ(0xFFu, alignments[2]);
    /* 空のスライス（data が NULL） */
    NAOS_CHECK_UINT_EQ(0u, amark_syntax_table_scan_delimiter_row(amark_slice_make(NULL, 0), alignments, 3));
}

/* ---- セルの内容の復元 ---- */

NAOS_TEST(unescape_cell_pipes)
{
    test_expect_unescape("", "");
    test_expect_unescape("abc", "abc");
    test_expect_unescape("a \\| b", "a | b");
    test_expect_unescape("\\|", "|");
    test_expect_unescape("\\|\\|", "||");
    /* `\` 1 個だけを除く */
    test_expect_unescape("\\\\|", "\\|");
    /* `|` の前でない `\` は残す */
    test_expect_unescape("\\a\\*\\", "\\a\\*\\");
    test_expect_unescape("`\\|`", "`|`");
    test_expect_unescape("| x", "| x");
}

NAOS_TEST(unescape_cell_appends_to_existing_content)
{
    amark_buffer_t out;
    amark_slice_t out_slice;

    amark_buffer_init(&out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&out, "x"));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_table_unescape_cell(SLICE("a\\|b"), &out));
    out_slice = amark_buffer_as_slice(&out);
    NAOS_CHECK_MEM_EQ("xa|b", 4u, out_slice.data, out_slice.len);
    amark_buffer_deinit(&out);
}

NAOS_TEST(unescape_cell_invalid_arguments)
{
    amark_buffer_t out;

    amark_buffer_init(&out);
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_syntax_table_unescape_cell(SLICE("a"), NULL));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_syntax_table_unescape_cell(amark_slice_make(NULL, 0), NULL));
    /* 空のスライス（data が NULL）は空の内容 */
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_syntax_table_unescape_cell(amark_slice_make(NULL, 0), &out));
    NAOS_CHECK_UINT_EQ(0u, amark_buffer_as_slice(&out).len);
    amark_buffer_deinit(&out);
}

NAOS_TEST(unescape_cell_allocation_failure)
{
    size_t successes;

    for (successes = 0;; successes++)
    {
        amark_buffer_t out;
        amark_error_t error;
        amark_slice_t out_slice;

        amark_buffer_init(&out);
        test_allocator_never_fail();
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&out, "keep"));
        test_allocator_fail_after(successes);
        error =
            amark_syntax_table_unescape_cell(SLICE("a long cell \\| with \\| escaped \\| pipes and more text"), &out);
        test_allocator_never_fail();
        out_slice = amark_buffer_as_slice(&out);

        if (error == AMARK_OK)
        {
            NAOS_CHECK_MEM_EQ("keepa long cell | with | escaped | pipes and more text", 54u, out_slice.data,
                              out_slice.len);
            amark_buffer_deinit(&out);
            break;
        }

        NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, error);
        NAOS_CHECK_MEM_EQ("keep", 4u, out_slice.data, out_slice.len);
        amark_buffer_deinit(&out);
        NAOS_REQUIRE_UINT_LT(successes, 100u);
    }
}

/* ---- 長い行 ---- */

/* 長い行の作業領域（`\|` 50000 個の行と 5000 列の区切り行の大きい方） */
static char test_long_line[50000u * 2u + 4u];

NAOS_TEST(long_rows_scan_once)
{
    /* `\|` が 50000 個の 1 セルと、5000 列のヘッダと区切り行 */
    const size_t escapes = 50000u;
    const size_t columns = 5000u;
    size_t len = escapes * 2u + 4u;
    char *line = test_long_line;
    amark_buffer_t out;
    size_t allocations;
    size_t i;
    size_t pos;

    line[0] = '|';
    line[1] = ' ';
    for (i = 0; i < escapes; i++)
    {
        line[2u + i * 2u] = '\\';
        line[3u + i * 2u] = '|';
    }
    line[len - 2u] = ' ';
    line[len - 1u] = '|';

    allocations = test_allocator_stats().allocations;
    NAOS_CHECK_UINT_EQ(1u, amark_syntax_table_split_row(amark_slice_make(line, len), NULL, 0));
    NAOS_CHECK_UINT_EQ(0u, amark_syntax_table_scan_delimiter_row(amark_slice_make(line, len), NULL, 0));
    NAOS_CHECK_UINT_EQ(allocations, test_allocator_stats().allocations);

    amark_buffer_init(&out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_table_unescape_cell(amark_slice_make(line + 2, escapes * 2u), &out));
    NAOS_CHECK_UINT_EQ(escapes, amark_buffer_as_slice(&out).len);
    amark_buffer_deinit(&out);

    pos = 0;
    for (i = 0; i < columns; i++)
    {
        memcpy(line + pos, "|:-:", 4u);
        pos += 4u;
    }
    line[pos++] = '|';

    allocations = test_allocator_stats().allocations;
    NAOS_CHECK_UINT_EQ(columns, amark_syntax_table_split_row(amark_slice_make(line, pos), NULL, 0));
    NAOS_CHECK_UINT_EQ(columns, amark_syntax_table_scan_delimiter_row(amark_slice_make(line, pos), NULL, 0));
    NAOS_CHECK_UINT_EQ(allocations, test_allocator_stats().allocations);
}

/* clang-format off */
NAOS_SUITE(syntax_table,
    NAOS_SET_SETUP(install_allocator),
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(split_leading_and_trailing_pipes),
    NAOS_ADD_TEST(split_trims_line_and_cell_whitespace),
    NAOS_ADD_TEST(split_empty_cells),
    NAOS_ADD_TEST(split_blank_line_and_single_pipe_have_no_cells),
    NAOS_ADD_TEST(split_escaped_pipe),
    NAOS_ADD_TEST(split_pipe_inside_code_span_separates),
    NAOS_ADD_TEST(split_non_ascii_content),
    NAOS_ADD_TEST(split_spans_are_line_offsets),
    NAOS_ADD_TEST(split_respects_capacity),
    NAOS_ADD_TEST(delimiter_alignments),
    NAOS_ADD_TEST(delimiter_rejects_non_delimiter_rows),
    NAOS_ADD_TEST(delimiter_respects_capacity),
    NAOS_ADD_TEST(unescape_cell_pipes),
    NAOS_ADD_TEST(unescape_cell_appends_to_existing_content),
    NAOS_ADD_TEST(unescape_cell_invalid_arguments),
    NAOS_ADD_TEST(unescape_cell_allocation_failure),
    NAOS_ADD_TEST(long_rows_scan_once)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(syntax_table)
)
/* clang-format on */
