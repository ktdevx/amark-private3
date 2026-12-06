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
 *
 * あわせて、テーブルの規則の公開 API（amark_syntax_table_create と amark/syntax_node.h のアクセサ）を確かめる
 * （要件 1.1、1.2、1.3、3.6、3.11、13.4）:
 * - 生成関数: 拡張名と 3 つの種別（分類、子の取り方、明示の親）、NULL の出力先と確保の失敗で不正な引数・
 *   確保の失敗のエラーになり出力先が変わらないこと、方言に追加して種別を名前で引けること
 * - 木の組み立て: 表・行・セル・インラインを API で組み立てられ、行でない子を表に、セルでない子を行に、
 *   ブロックの子をセルに挿入すると不正な子のエラーになり、行とセルは明示の親でない親に置けないこと
 * - アクセサ: セルの揃えの読み書き（確保しない）、ヘッダ行の判定、列数、列の揃えの読み書きが設計どおりの値を
 *   返し、種別の合わないノード・NULL・範囲外の値で不正な引数のエラーになって何も変わらないこと
 *
 * テーブルのブロック構文は、テーブルだけを足した CommonMark 方言で解析した木で確かめる（要件 1.4、1.7、3.1、3.2、
 * 3.5、3.7〜3.10、10.9、12.3、12.4）:
 * - GFM 仕様の table の 8 例と、設計の「仕様の解釈の記録」のテーブルの各項目（段落の直後の表、Setext 見出しと
 *   リストの優先、字下げ 4 以上、遅延継続の位置、`\\|`、`|` のない 1 列の表、表の後の字下げコード、段落の先頭の
 *   リンク参照定義、段落の中の表の再判定）と、`|` だけの行がデータ行になること。どの入力も 1 バイトずつ供給して
 *   同じ木になり、テーブルを外した方言では段落になること
 * - 空セルの補完の予算（解析ごとに max(65536, 表の行として読んだバイト数)）を超える行から表が終わり、残りが
 *   通常のブロックになること。列数に上限がないこと（65536 列の表）
 *
 * 静的リンクでは、この実行ファイルが直接コンパイルした TableScan の定義でライブラリの syntax_table.c の参照が
 * 解決されるため、アーカイブの syntax_table_scan.c のオブジェクトは取り込まれず二重定義にならない。動的リンクでは
 * 非公開の関数は export されないため、ライブラリは自身の定義を使う
 */
#include "syntax/syntax_internal.h"

#include <amark/buffer.h>
#include <amark/cmark.h>
#include <amark/dialect.h>
#include <amark/error.h>
#include <amark/extension.h>
#include <amark/memory.h>
#include <amark/node.h>
#include <amark/node_iter.h>
#include <amark/node_kind.h>
#include <amark/parser.h>
#include <amark/slice.h>
#include <amark/syntax.h>
#include <amark/syntax_node.h>

#include <naos/naos.h>

#include "support/test_allocator.h"
#include "support/test_tree_dump.h"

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
    /* セルの前後の VT と FF も空白として除く（仕様の解釈の記録: 区切り行のセルの空白） */
    test_expect_delimiter("|:-:\v|\f-:\f|", "CR");
    test_expect_delimiter("|\v:-:|:-:\f|", "CC");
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

/* ---- テーブルの規則の公開 API ---- */

/* テーブルの規則の拡張と、その 3 つの種別 */
typedef struct test_table_kinds
{
    amark_extension_t *ext;
    const amark_node_kind_t *table;
    const amark_node_kind_t *row;
    const amark_node_kind_t *cell;
} test_table_kinds_t;

/* テーブルの規則の拡張を作り、種別を名前で引く */
static void test_table_kinds_init(test_table_kinds_t *kinds)
{
    kinds->ext = NULL;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_table_create(&kinds->ext));
    kinds->table = amark_extension_find_kind(kinds->ext, SLICE(AMARK_SYNTAX_TABLE_KIND_NAME));
    kinds->row = amark_extension_find_kind(kinds->ext, SLICE(AMARK_SYNTAX_TABLE_ROW_KIND_NAME));
    kinds->cell = amark_extension_find_kind(kinds->ext, SLICE(AMARK_SYNTAX_TABLE_CELL_KIND_NAME));
    NAOS_REQUIRE_TRUE(kinds->table != NULL);
    NAOS_REQUIRE_TRUE(kinds->row != NULL);
    NAOS_REQUIRE_TRUE(kinds->cell != NULL);
}

/* kind のノードを作る */
static amark_node_t *test_new_node(const amark_node_kind_t *kind)
{
    amark_node_t *node = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create_with_kind(kind, &node));
    return node;
}

/* 表に cells 個のセルを持つ行を末尾に足し、その行を返す */
static amark_node_t *test_append_row(const test_table_kinds_t *kinds, amark_node_t *table, size_t cells)
{
    amark_node_t *row = test_new_node(kinds->row);
    size_t i;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_append_child(table, row));
    for (i = 0; i < cells; i++)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_append_child(row, test_new_node(kinds->cell)));
    }

    return row;
}

/* 行の column 番目（0 始まり）のセル */
static amark_node_t *test_cell_at(const amark_node_t *row, size_t column)
{
    amark_node_t *cell = amark_node_get_first_child(row);

    while ((cell != NULL) && (column > 0))
    {
        cell = amark_node_get_next(cell);
        column--;
    }

    return cell;
}

NAOS_TEST(table_create_rejects_null_and_reports_no_memory)
{
    amark_extension_t *ext = (amark_extension_t *)&ext;

    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_syntax_table_create(NULL));

    test_allocator_fail_after(0);
    NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, amark_syntax_table_create(&ext));
    test_allocator_never_fail();
    NAOS_CHECK_TRUE(ext == (amark_extension_t *)&ext);
}

NAOS_TEST(table_create_defines_three_kinds)
{
    test_table_kinds_t kinds;

    test_table_kinds_init(&kinds);
    NAOS_CHECK_TRUE(amark_slice_equal(SLICE(AMARK_SYNTAX_TABLE_NAME), amark_extension_get_name(kinds.ext)));
    NAOS_CHECK_UINT_EQ(3u, amark_extension_get_kind_count(kinds.ext));

    NAOS_CHECK_INT_EQ(AMARK_NODE_EXTENSION, amark_node_kind_get_type(kinds.table));
    NAOS_CHECK_INT_EQ(AMARK_NODE_CATEGORY_BLOCK, amark_node_kind_get_category(kinds.table));
    NAOS_CHECK_INT_EQ(AMARK_NODE_CONTENT_CUSTOM, amark_node_kind_get_content(kinds.table));
    NAOS_CHECK_INT_EQ(AMARK_NODE_CATEGORY_BLOCK, amark_node_kind_get_category(kinds.row));
    NAOS_CHECK_INT_EQ(AMARK_NODE_CONTENT_CUSTOM, amark_node_kind_get_content(kinds.row));
    NAOS_CHECK_INT_EQ(AMARK_NODE_CATEGORY_BLOCK, amark_node_kind_get_category(kinds.cell));
    NAOS_CHECK_INT_EQ(AMARK_NODE_CONTENT_INLINES, amark_node_kind_get_content(kinds.cell));

    /* 表は文書と引用に置けるが、行とセルは明示の親（表、行）にしか置けない */
    NAOS_CHECK_TRUE(amark_node_kind_can_contain(amark_node_kind_get_standard(AMARK_NODE_DOCUMENT), kinds.table));
    NAOS_CHECK_TRUE(amark_node_kind_can_contain(amark_node_kind_get_standard(AMARK_NODE_BLOCK_QUOTE), kinds.table));
    NAOS_CHECK_FALSE(amark_node_kind_can_contain(amark_node_kind_get_standard(AMARK_NODE_DOCUMENT), kinds.row));
    NAOS_CHECK_FALSE(amark_node_kind_can_contain(amark_node_kind_get_standard(AMARK_NODE_DOCUMENT), kinds.cell));
    NAOS_CHECK_TRUE(amark_node_kind_can_contain(kinds.table, kinds.row));
    NAOS_CHECK_FALSE(amark_node_kind_can_contain(kinds.table, kinds.cell));
    NAOS_CHECK_FALSE(amark_node_kind_can_contain(kinds.table, kinds.table));
    NAOS_CHECK_TRUE(amark_node_kind_can_contain(kinds.row, kinds.cell));
    NAOS_CHECK_FALSE(amark_node_kind_can_contain(kinds.row, kinds.row));
    NAOS_CHECK_TRUE(amark_node_kind_can_contain(kinds.cell, amark_node_kind_get_standard(AMARK_NODE_TEXT)));
    NAOS_CHECK_FALSE(amark_node_kind_can_contain(kinds.cell, amark_node_kind_get_standard(AMARK_NODE_PARAGRAPH)));

    amark_extension_destroy(kinds.ext);
}

NAOS_TEST(table_kinds_are_found_through_dialect)
{
    test_table_kinds_t kinds;
    amark_dialect_t *dialect = NULL;

    test_table_kinds_init(&kinds);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, kinds.ext));

    NAOS_CHECK_TRUE(amark_dialect_find_kind(dialect, SLICE(AMARK_SYNTAX_TABLE_KIND_NAME)) == kinds.table);
    NAOS_CHECK_TRUE(amark_dialect_find_kind(dialect, SLICE(AMARK_SYNTAX_TABLE_ROW_KIND_NAME)) == kinds.row);
    NAOS_CHECK_TRUE(amark_dialect_find_kind(dialect, SLICE(AMARK_SYNTAX_TABLE_CELL_KIND_NAME)) == kinds.cell);

    amark_dialect_destroy(dialect);
}

NAOS_TEST(table_tree_is_built_through_api)
{
    test_table_kinds_t kinds;
    amark_node_t *doc = NULL;
    amark_node_t *table;
    amark_node_t *row;
    amark_node_t *cell;
    amark_node_t *text = NULL;
    amark_node_t *emphasis = NULL;

    test_table_kinds_init(&kinds);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create(AMARK_NODE_DOCUMENT, &doc));
    table = test_new_node(kinds.table);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_append_child(doc, table));
    row = test_append_row(&kinds, table, 2u);
    cell = amark_node_get_first_child(row);

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create(AMARK_NODE_TEXT, &text));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_literal(text, SLICE("a")));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_node_append_child(cell, text));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create(AMARK_NODE_EMPHASIS, &emphasis));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_node_append_child(amark_node_get_next(cell), emphasis));

    /* 先頭へ挿入した行と、行の間へ挿入したセル */
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_node_prepend_child(table, test_new_node(kinds.row)));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_node_insert_after(cell, test_new_node(kinds.cell)));

    NAOS_CHECK_TRUE(amark_node_get_parent(table) == doc);
    NAOS_CHECK_TRUE(amark_node_get_last_child(table) == row);
    NAOS_CHECK_TRUE(amark_node_get_parent(cell) == row);
    NAOS_CHECK_TRUE(amark_node_get_first_child(cell) == text);
    /* 先頭に挿入したセルのない行がヘッダ行なので列数は 0 */
    NAOS_CHECK_UINT_EQ(0u, amark_syntax_table_get_column_count(table));

    amark_node_destroy(doc);
    amark_extension_destroy(kinds.ext);
}

NAOS_TEST(table_rejects_invalid_children)
{
    test_table_kinds_t kinds;
    amark_node_t *doc = NULL;
    amark_node_t *quote = NULL;
    amark_node_t *paragraph = NULL;
    amark_node_t *text = NULL;
    amark_node_t *table;
    amark_node_t *row;
    amark_node_t *cell;
    amark_node_t *stray_row;
    amark_node_t *stray_cell;
    amark_node_t *stray_table;

    test_table_kinds_init(&kinds);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create(AMARK_NODE_DOCUMENT, &doc));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create(AMARK_NODE_BLOCK_QUOTE, &quote));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create(AMARK_NODE_PARAGRAPH, &paragraph));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create(AMARK_NODE_TEXT, &text));
    table = test_new_node(kinds.table);
    row = test_append_row(&kinds, table, 1u);
    cell = amark_node_get_first_child(row);
    stray_row = test_new_node(kinds.row);
    stray_cell = test_new_node(kinds.cell);
    stray_table = test_new_node(kinds.table);

    /* 表には行だけ */
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_CHILD, amark_node_append_child(table, stray_cell));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_CHILD, amark_node_append_child(table, paragraph));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_CHILD, amark_node_append_child(table, text));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_CHILD, amark_node_append_child(table, stray_table));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_CHILD, amark_node_insert_before(row, stray_cell));

    /* 行にはセルだけ */
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_CHILD, amark_node_append_child(row, stray_row));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_CHILD, amark_node_append_child(row, text));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_CHILD, amark_node_append_child(row, paragraph));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_CHILD, amark_node_insert_after(cell, stray_row));

    /* セルにはインラインだけ */
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_CHILD, amark_node_append_child(cell, paragraph));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_CHILD, amark_node_append_child(cell, stray_table));

    /* 行とセルは明示の親を要する */
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_CHILD, amark_node_append_child(doc, stray_row));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_CHILD, amark_node_append_child(doc, stray_cell));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_CHILD, amark_node_append_child(quote, stray_row));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_CHILD, amark_node_append_child(paragraph, stray_cell));

    /* 失敗した挿入は木を変えない */
    NAOS_CHECK_TRUE(amark_node_get_first_child(table) == row);
    NAOS_CHECK_TRUE(amark_node_get_last_child(table) == row);
    NAOS_CHECK_TRUE(amark_node_get_first_child(row) == cell);
    NAOS_CHECK_TRUE(amark_node_get_last_child(row) == cell);
    NAOS_CHECK_TRUE(amark_node_get_first_child(cell) == NULL);
    NAOS_CHECK_TRUE(amark_node_get_parent(stray_row) == NULL);
    NAOS_CHECK_TRUE(amark_node_get_parent(stray_cell) == NULL);

    /* 表は文書と引用に置ける */
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_node_append_child(quote, stray_table));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_node_append_child(doc, table));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_node_append_child(doc, quote));

    amark_node_destroy(stray_row);
    amark_node_destroy(stray_cell);
    amark_node_destroy(paragraph);
    amark_node_destroy(text);
    amark_node_destroy(doc);
    amark_extension_destroy(kinds.ext);
}

NAOS_TEST(table_cell_alignment_get_and_set)
{
    static const amark_syntax_table_alignment_t alignments[] = {
        AMARK_SYNTAX_TABLE_ALIGN_LEFT, AMARK_SYNTAX_TABLE_ALIGN_RIGHT, AMARK_SYNTAX_TABLE_ALIGN_CENTER,
        AMARK_SYNTAX_TABLE_ALIGN_NONE, AMARK_SYNTAX_TABLE_ALIGN_CENTER};
    test_table_kinds_t kinds;
    amark_node_t *cell;
    size_t allocations;
    size_t i;

    test_table_kinds_init(&kinds);
    cell = test_new_node(kinds.cell);

    NAOS_CHECK_INT_EQ(AMARK_SYNTAX_TABLE_ALIGN_NONE, amark_syntax_table_cell_get_alignment(cell));

    /* 揃えは確保なしでセルに持たせる */
    allocations = test_allocator_stats().allocations;
    for (i = 0; i < sizeof(alignments) / sizeof(alignments[0]); i++)
    {
        NAOS_CHECK_INT_EQ(AMARK_OK, amark_syntax_table_cell_set_alignment(cell, alignments[i]));
        NAOS_CHECK_INT_EQ(alignments[i], amark_syntax_table_cell_get_alignment(cell));
    }
    NAOS_CHECK_UINT_EQ(allocations, test_allocator_stats().allocations);

    amark_node_destroy(cell);
    amark_extension_destroy(kinds.ext);
}

NAOS_TEST(table_cell_alignment_rejects_invalid_arguments)
{
    test_table_kinds_t kinds;
    amark_node_t *table;
    amark_node_t *row;
    amark_node_t *cell;
    amark_node_t *paragraph = NULL;

    test_table_kinds_init(&kinds);
    table = test_new_node(kinds.table);
    row = test_append_row(&kinds, table, 1u);
    cell = amark_node_get_first_child(row);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create(AMARK_NODE_PARAGRAPH, &paragraph));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_table_cell_set_alignment(cell, AMARK_SYNTAX_TABLE_ALIGN_RIGHT));

    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_syntax_table_cell_set_alignment(NULL, AMARK_SYNTAX_TABLE_ALIGN_LEFT));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_syntax_table_cell_set_alignment(row, AMARK_SYNTAX_TABLE_ALIGN_LEFT));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_syntax_table_cell_set_alignment(table, AMARK_SYNTAX_TABLE_ALIGN_LEFT));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_syntax_table_cell_set_alignment(paragraph, AMARK_SYNTAX_TABLE_ALIGN_LEFT));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_syntax_table_cell_set_alignment(cell, (amark_syntax_table_alignment_t)4));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_syntax_table_cell_set_alignment(cell, (amark_syntax_table_alignment_t)-1));

    /* 失敗は何も変えない。種別の合わないノードと NULL の揃えは NONE */
    NAOS_CHECK_INT_EQ(AMARK_SYNTAX_TABLE_ALIGN_RIGHT, amark_syntax_table_cell_get_alignment(cell));
    NAOS_CHECK_TRUE(amark_node_get_data(row) == NULL);
    NAOS_CHECK_TRUE(amark_node_get_data(table) == NULL);
    NAOS_CHECK_INT_EQ(AMARK_SYNTAX_TABLE_ALIGN_NONE, amark_syntax_table_cell_get_alignment(NULL));
    NAOS_CHECK_INT_EQ(AMARK_SYNTAX_TABLE_ALIGN_NONE, amark_syntax_table_cell_get_alignment(row));
    NAOS_CHECK_INT_EQ(AMARK_SYNTAX_TABLE_ALIGN_NONE, amark_syntax_table_cell_get_alignment(paragraph));

    amark_node_destroy(paragraph);
    amark_node_destroy(table);
    amark_extension_destroy(kinds.ext);
}

NAOS_TEST(table_row_is_header_is_first_row_of_table)
{
    test_table_kinds_t kinds;
    amark_node_t *table;
    amark_node_t *header;
    amark_node_t *body;
    amark_node_t *detached;
    amark_node_t *paragraph = NULL;

    test_table_kinds_init(&kinds);
    table = test_new_node(kinds.table);
    header = test_append_row(&kinds, table, 1u);
    body = test_append_row(&kinds, table, 1u);
    detached = test_new_node(kinds.row);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create(AMARK_NODE_PARAGRAPH, &paragraph));

    NAOS_CHECK_TRUE(amark_syntax_table_row_is_header(header));
    NAOS_CHECK_FALSE(amark_syntax_table_row_is_header(body));
    NAOS_CHECK_FALSE(amark_syntax_table_row_is_header(detached));
    NAOS_CHECK_FALSE(amark_syntax_table_row_is_header(NULL));
    NAOS_CHECK_FALSE(amark_syntax_table_row_is_header(table));
    NAOS_CHECK_FALSE(amark_syntax_table_row_is_header(amark_node_get_first_child(header)));
    NAOS_CHECK_FALSE(amark_syntax_table_row_is_header(paragraph));

    /* ヘッダ行は木の形から導出する: 先頭に挿入した行がヘッダ行になる */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_prepend_child(table, detached));
    NAOS_CHECK_TRUE(amark_syntax_table_row_is_header(detached));
    NAOS_CHECK_FALSE(amark_syntax_table_row_is_header(header));

    amark_node_destroy(paragraph);
    amark_node_destroy(table);
    amark_extension_destroy(kinds.ext);
}

NAOS_TEST(table_column_count_is_header_cell_count)
{
    test_table_kinds_t kinds;
    amark_node_t *table;
    amark_node_t *paragraph = NULL;

    test_table_kinds_init(&kinds);
    table = test_new_node(kinds.table);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create(AMARK_NODE_PARAGRAPH, &paragraph));

    NAOS_CHECK_UINT_EQ(0u, amark_syntax_table_get_column_count(table));
    (void)test_append_row(&kinds, table, 3u);
    (void)test_append_row(&kinds, table, 5u);
    NAOS_CHECK_UINT_EQ(3u, amark_syntax_table_get_column_count(table));

    NAOS_CHECK_UINT_EQ(0u, amark_syntax_table_get_column_count(NULL));
    NAOS_CHECK_UINT_EQ(0u, amark_syntax_table_get_column_count(amark_node_get_first_child(table)));
    NAOS_CHECK_UINT_EQ(0u, amark_syntax_table_get_column_count(paragraph));

    amark_node_destroy(paragraph);
    amark_node_destroy(table);
    amark_extension_destroy(kinds.ext);
}

NAOS_TEST(table_column_alignment_get_and_set)
{
    test_table_kinds_t kinds;
    amark_node_t *table;
    amark_node_t *header;
    amark_node_t *longer;
    amark_node_t *shorter;
    size_t allocations;

    test_table_kinds_init(&kinds);
    table = test_new_node(kinds.table);
    header = test_append_row(&kinds, table, 3u);
    longer = test_append_row(&kinds, table, 4u);
    shorter = test_append_row(&kinds, table, 1u);

    NAOS_CHECK_INT_EQ(AMARK_SYNTAX_TABLE_ALIGN_NONE, amark_syntax_table_get_column_alignment(table, 0));

    allocations = test_allocator_stats().allocations;
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_syntax_table_set_column_alignment(table, 0, AMARK_SYNTAX_TABLE_ALIGN_LEFT));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_syntax_table_set_column_alignment(table, 2, AMARK_SYNTAX_TABLE_ALIGN_CENTER));
    NAOS_CHECK_UINT_EQ(allocations, test_allocator_stats().allocations);

    /* 全行の該当する列のセルに設定する（セルのない行は飛ばす） */
    NAOS_CHECK_INT_EQ(AMARK_SYNTAX_TABLE_ALIGN_LEFT, amark_syntax_table_get_column_alignment(table, 0));
    NAOS_CHECK_INT_EQ(AMARK_SYNTAX_TABLE_ALIGN_NONE, amark_syntax_table_get_column_alignment(table, 1));
    NAOS_CHECK_INT_EQ(AMARK_SYNTAX_TABLE_ALIGN_CENTER, amark_syntax_table_get_column_alignment(table, 2));
    NAOS_CHECK_INT_EQ(AMARK_SYNTAX_TABLE_ALIGN_LEFT, amark_syntax_table_cell_get_alignment(test_cell_at(header, 0)));
    NAOS_CHECK_INT_EQ(AMARK_SYNTAX_TABLE_ALIGN_LEFT, amark_syntax_table_cell_get_alignment(test_cell_at(longer, 0)));
    NAOS_CHECK_INT_EQ(AMARK_SYNTAX_TABLE_ALIGN_CENTER, amark_syntax_table_cell_get_alignment(test_cell_at(longer, 2)));
    NAOS_CHECK_INT_EQ(AMARK_SYNTAX_TABLE_ALIGN_NONE, amark_syntax_table_cell_get_alignment(test_cell_at(longer, 3)));
    NAOS_CHECK_INT_EQ(AMARK_SYNTAX_TABLE_ALIGN_LEFT, amark_syntax_table_cell_get_alignment(test_cell_at(shorter, 0)));

    /* 列の揃えはヘッダ行のセルから読む */
    NAOS_REQUIRE_INT_EQ(AMARK_OK,
                        amark_syntax_table_cell_set_alignment(test_cell_at(header, 1), AMARK_SYNTAX_TABLE_ALIGN_RIGHT));
    NAOS_CHECK_INT_EQ(AMARK_SYNTAX_TABLE_ALIGN_RIGHT, amark_syntax_table_get_column_alignment(table, 1));

    /* 揃えを NONE に戻せる */
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_syntax_table_set_column_alignment(table, 0, AMARK_SYNTAX_TABLE_ALIGN_NONE));
    NAOS_CHECK_INT_EQ(AMARK_SYNTAX_TABLE_ALIGN_NONE, amark_syntax_table_get_column_alignment(table, 0));
    NAOS_CHECK_INT_EQ(AMARK_SYNTAX_TABLE_ALIGN_NONE, amark_syntax_table_cell_get_alignment(test_cell_at(shorter, 0)));

    /* 範囲外の列、NULL、種別の合わないノードは NONE */
    NAOS_CHECK_INT_EQ(AMARK_SYNTAX_TABLE_ALIGN_NONE, amark_syntax_table_get_column_alignment(table, 3));
    NAOS_CHECK_INT_EQ(AMARK_SYNTAX_TABLE_ALIGN_NONE, amark_syntax_table_get_column_alignment(NULL, 0));
    NAOS_CHECK_INT_EQ(AMARK_SYNTAX_TABLE_ALIGN_NONE, amark_syntax_table_get_column_alignment(header, 2));

    amark_node_destroy(table);
    amark_extension_destroy(kinds.ext);
}

NAOS_TEST(table_column_alignment_rejects_invalid_arguments)
{
    test_table_kinds_t kinds;
    amark_node_t *table;
    amark_node_t *empty;
    amark_node_t *header;
    amark_node_t *body;
    amark_node_t *paragraph = NULL;

    test_table_kinds_init(&kinds);
    table = test_new_node(kinds.table);
    empty = test_new_node(kinds.table);
    header = test_append_row(&kinds, table, 2u);
    body = test_append_row(&kinds, table, 3u);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create(AMARK_NODE_PARAGRAPH, &paragraph));

    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_syntax_table_set_column_alignment(NULL, 0, AMARK_SYNTAX_TABLE_ALIGN_LEFT));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_syntax_table_set_column_alignment(header, 0, AMARK_SYNTAX_TABLE_ALIGN_LEFT));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_syntax_table_set_column_alignment(paragraph, 0, AMARK_SYNTAX_TABLE_ALIGN_LEFT));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_syntax_table_set_column_alignment(empty, 0, AMARK_SYNTAX_TABLE_ALIGN_LEFT));
    /* 列はヘッダ行のセルの数未満（データ行が長くても同じ） */
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_syntax_table_set_column_alignment(table, 2, AMARK_SYNTAX_TABLE_ALIGN_LEFT));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_syntax_table_set_column_alignment(table, (size_t)-1, AMARK_SYNTAX_TABLE_ALIGN_LEFT));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_syntax_table_set_column_alignment(table, 0, (amark_syntax_table_alignment_t)4));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_syntax_table_set_column_alignment(table, 0, (amark_syntax_table_alignment_t)-1));

    /* 失敗は何も変えない */
    NAOS_CHECK_INT_EQ(AMARK_SYNTAX_TABLE_ALIGN_NONE, amark_syntax_table_cell_get_alignment(test_cell_at(header, 0)));
    NAOS_CHECK_INT_EQ(AMARK_SYNTAX_TABLE_ALIGN_NONE, amark_syntax_table_cell_get_alignment(test_cell_at(body, 0)));
    NAOS_CHECK_INT_EQ(AMARK_SYNTAX_TABLE_ALIGN_NONE, amark_syntax_table_cell_get_alignment(test_cell_at(body, 2)));

    amark_node_destroy(paragraph);
    amark_node_destroy(empty);
    amark_node_destroy(table);
    amark_extension_destroy(kinds.ext);
}

/* ---- テーブルのブロック構文 ---- */

/* 補完の予算の最小値（設計の AMARK_SYNTAX_TABLE_MIN_AUTOFILL） */
#define TEST_MIN_AUTOFILL 65536u

/* 予算の入力の列数と行数 */
#define TEST_WIDE_COLUMNS 300u
#define TEST_WIDE_ROWS 300u

/* 予算の入力の長い行の内容のバイト数（不足のセルの数 299 より多い） */
#define TEST_LONG_ROW_BYTES 400u

/* 列数に上限がないことを確かめる表の列数（cmark-gfm の上限 65535 より多い） */
#define TEST_MANY_COLUMNS 65536u

/* CommonMark 方言を作り、with_table ならテーブルの規則を足す */
static amark_dialect_t *test_block_dialect(bool with_table)
{
    amark_dialect_t *dialect = NULL;
    amark_extension_t *ext = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_dialect_create(&dialect));
    if (with_table)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_table_create(&ext));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, ext));
    }

    return dialect;
}

/* node の種別の名前が name か（node が NULL なら偽） */
static bool test_node_is(const amark_node_t *node, const char *name)
{
    amark_slice_t kind;

    if (node == NULL)
    {
        return false;
    }

    kind = amark_node_kind_get_name(amark_node_get_kind(node));

    return (kind.len == strlen(name)) && (memcmp(kind.data, name, kind.len) == 0);
}

/* node の子の数 */
static size_t test_child_count(const amark_node_t *node)
{
    amark_node_t *child;
    size_t count = 0;

    for (child = amark_node_get_first_child(node); child != NULL; child = amark_node_get_next(child))
    {
        count++;
    }

    return count;
}

/*
 * doc のダンプ。表があれば、末尾に表ごとに " [" と "]" で囲んで、行ごとに（空白で区切って）各セルの揃えの文字
 * （n、l、r、c）を並べる（例: 2 列 2 行で中央と右の揃えなら " [cr cr]"）。呼び出し側が amark_free で解放する
 */
static char *test_block_dump_doc(amark_node_t *doc)
{
    static const char alignment_chars[] = "nlrc";
    amark_buffer_t buf;
    amark_node_iter_t iter;
    amark_node_iter_event_t event;
    char *data = NULL;
    size_t len = 0;

    amark_buffer_init(&buf);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, test_tree_dump_append(&buf, doc));

    amark_node_iter_init(&iter, doc);
    while ((event = amark_node_iter_next(&iter)) != AMARK_NODE_ITER_DONE)
    {
        amark_node_t *node = amark_node_iter_get_node(&iter);

        if (test_node_is(node, AMARK_SYNTAX_TABLE_KIND_NAME))
        {
            NAOS_REQUIRE_INT_EQ(AMARK_OK,
                                amark_buffer_append_cstr(&buf, (event == AMARK_NODE_ITER_ENTER) ? " [" : "]"));
        }
        else if ((event == AMARK_NODE_ITER_ENTER) && test_node_is(node, AMARK_SYNTAX_TABLE_ROW_KIND_NAME) &&
                 (amark_node_get_previous(node) != NULL))
        {
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_char(&buf, ' '));
        }
        else if ((event == AMARK_NODE_ITER_ENTER) && test_node_is(node, AMARK_SYNTAX_TABLE_CELL_KIND_NAME))
        {
            NAOS_REQUIRE_INT_EQ(AMARK_OK,
                                amark_buffer_append_char(
                                    &buf, alignment_chars[(unsigned int)amark_syntax_table_cell_get_alignment(node)]));
        }
    }

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_detach(&buf, &data, &len));

    return data;
}

/* dialect で data を解析する。bytewise なら 1 バイトずつ供給する */
static amark_node_t *test_block_parse(amark_dialect_t *dialect, const char *data, size_t len, bool bytewise)
{
    amark_parser_t *parser = NULL;
    amark_node_t *doc = NULL;
    size_t i;

    if (!bytewise)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(dialect, data, len, NULL, &doc));
        return doc;
    }

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_create(dialect, NULL, &parser));
    for (i = 0; i < len; i++)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, data + i, 1));
    }
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_finish(parser, &doc));
    amark_parser_destroy(parser);

    return doc;
}

/* dialect で data を解析したダンプ（test_block_dump_doc の書式） */
static char *test_block_dump(amark_dialect_t *dialect, const char *data, size_t len, bool bytewise)
{
    amark_node_t *doc = test_block_parse(dialect, data, len, bytewise);
    char *dump = test_block_dump_doc(doc);

    amark_node_destroy(doc);

    return dump;
}

/* input をテーブルを足した CommonMark 方言で解析したダンプが、一括でも 1 バイトずつの供給でも expected と一致する */
static void test_expect_table_tree(const char *input, const char *expected)
{
    amark_dialect_t *with_table = test_block_dialect(true);
    size_t len = strlen(input);
    char *dump;

    dump = test_block_dump(with_table, input, len, false);
    NAOS_CHECK_STR_EQ(expected, dump);
    amark_free(dump);

    dump = test_block_dump(with_table, input, len, true);
    NAOS_CHECK_STR_EQ(expected, dump);
    amark_free(dump);

    amark_dialect_destroy(with_table);
}

/* test_expect_table_tree に加えて、テーブルを外した方言では表を含まず段落を含むことを確かめる */
static void test_expect_table(const char *input, const char *expected)
{
    amark_dialect_t *without_table = test_block_dialect(false);
    char *dump;

    test_expect_table_tree(input, expected);

    dump = test_block_dump(without_table, input, strlen(input), false);
    NAOS_CHECK_NULL(strstr(dump, "(table"));
    NAOS_CHECK_TRUE(strstr(dump, "(paragraph") != NULL);
    amark_free(dump);

    amark_dialect_destroy(without_table);
}

/* input をテーブルを足した方言とテーブルを外した方言で解析したダンプが、どちらも expected と一致する */
static void test_expect_no_table(const char *input, const char *expected)
{
    amark_dialect_t *with_table = test_block_dialect(true);
    amark_dialect_t *without_table = test_block_dialect(false);
    size_t len = strlen(input);
    char *dump;

    dump = test_block_dump(with_table, input, len, false);
    NAOS_CHECK_STR_EQ(expected, dump);
    amark_free(dump);

    dump = test_block_dump(with_table, input, len, true);
    NAOS_CHECK_STR_EQ(expected, dump);
    amark_free(dump);

    dump = test_block_dump(without_table, input, len, false);
    NAOS_CHECK_STR_EQ(expected, dump);
    amark_free(dump);

    amark_dialect_destroy(without_table);
    amark_dialect_destroy(with_table);
}

/* GFM 仕様の table の 8 例（spec-0.29.0.gfm.14.txt の 4.10 Tables (extension)） */
NAOS_TEST(block_spec_examples)
{
    test_expect_table("| foo | bar |\n| --- | --- |\n| baz | bim |\n",
                      "(document (table (table_row (table_cell (text \"foo\")) (table_cell (text \"bar\"))) "
                      "(table_row (table_cell (text \"baz\")) (table_cell (text \"bim\"))))) [nn nn]");

    test_expect_table("| abc | defghi |\n:-: | -----------:\nbar | baz\n",
                      "(document (table (table_row (table_cell (text \"abc\")) (table_cell (text \"defghi\"))) "
                      "(table_row (table_cell (text \"bar\")) (table_cell (text \"baz\"))))) [cr cr]");

    test_expect_table("| f\\|oo  |\n| ------ |\n| b `\\|` az |\n| b **\\|** im |\n",
                      "(document (table (table_row (table_cell (text \"f|oo\"))) "
                      "(table_row (table_cell (text \"b \") (code \"|\") (text \" az\"))) "
                      "(table_row (table_cell (text \"b \") (strong (text \"|\")) (text \" im\"))))) [n n n]");

    test_expect_table("| abc | def |\n| --- | --- |\n| bar | baz |\n> bar\n",
                      "(document (table (table_row (table_cell (text \"abc\")) (table_cell (text \"def\"))) "
                      "(table_row (table_cell (text \"bar\")) (table_cell (text \"baz\")))) "
                      "(block_quote (paragraph (text \"bar\")))) [nn nn]");

    test_expect_table("| abc | def |\n| --- | --- |\n| bar | baz |\nbar\n\nbar\n",
                      "(document (table (table_row (table_cell (text \"abc\")) (table_cell (text \"def\"))) "
                      "(table_row (table_cell (text \"bar\")) (table_cell (text \"baz\"))) "
                      "(table_row (table_cell (text \"bar\")) (table_cell))) "
                      "(paragraph (text \"bar\"))) [nn nn nn]");

    test_expect_no_table("| abc | def |\n| --- |\n| bar |\n",
                         "(document (paragraph (text \"| abc | def |\") (soft_break) (text \"| --- |\") "
                         "(soft_break) (text \"| bar |\")))");

    test_expect_table("| abc | def |\n| --- | --- |\n| bar |\n| bar | baz | boo |\n",
                      "(document (table (table_row (table_cell (text \"abc\")) (table_cell (text \"def\"))) "
                      "(table_row (table_cell (text \"bar\")) (table_cell)) "
                      "(table_row (table_cell (text \"bar\")) (table_cell (text \"baz\"))))) [nn nn nn]");

    test_expect_table("| abc | def |\n| --- | --- |\n",
                      "(document (table (table_row (table_cell (text \"abc\")) (table_cell (text \"def\"))))) "
                      "[nn]");
}

/* 段落の直後の表: 段落の最後の行をヘッダ行とし、前の行は段落として残る */
NAOS_TEST(block_table_takes_last_paragraph_line)
{
    test_expect_table("p\nq\na|b\n-|-\nc\n", "(document (paragraph (text \"p\") (soft_break) (text \"q\")) "
                                             "(table (table_row (table_cell (text \"a\")) (table_cell (text \"b\"))) "
                                             "(table_row (table_cell (text \"c\")) (table_cell)))) [nn nn]");

    /* リンク参照定義を除いた後の最後の行がヘッダ行になる */
    test_expect_table("[x]: /u\na|b\n-|-\n",
                      "(document (table (table_row (table_cell (text \"a\")) (table_cell (text \"b\"))))) [nn]");

    /* 定義だけの段落の直後の区切り行は表を始めず段落になる（仕様の解釈の記録: 段落の先頭のリンク参照定義） */
    test_expect_no_table("[x]: /u\n:-\n", "(document (paragraph (text \":-\")))");

    /* 区切り行は段落を中断する位置でだけ表を始める（段落がなければ段落の行） */
    test_expect_no_table("-|-\na\n", "(document (paragraph (text \"-|-\") (soft_break) (text \"a\")))");
}

/* Setext 見出し、区切り線、リスト項目の開始が区切り行より優先する */
NAOS_TEST(block_setext_heading_and_list_take_priority)
{
    test_expect_no_table("a\n-\n", "(document (heading level=2 (text \"a\")))");
    test_expect_no_table("a|b\n---\n", "(document (heading level=2 (text \"a|b\")))");
    test_expect_no_table(
        "a | b\n- | -\n",
        "(document (paragraph (text \"a | b\")) (list bullet tight (item (paragraph (text \"| -\")))))");
}

/* 字下げ 4 以上の区切り行では始まらず、表の後の字下げ 4 以上の行は表を終えて字下げコードになる */
NAOS_TEST(block_indentation)
{
    test_expect_no_table("a|b\n    -|-\n", "(document (paragraph (text \"a|b\") (soft_break) (text \"-|-\")))");

    test_expect_table("a|b\n   -|-\n",
                      "(document (table (table_row (table_cell (text \"a\")) (table_cell (text \"b\"))))) [nn]");

    test_expect_table("a|b\n-|-\n    c\n",
                      "(document (table (table_row (table_cell (text \"a\")) (table_cell (text \"b\")))) "
                      "(code_block \"c\\n\")) [nn]");
}

/* 遅延継続の位置の区切り行では表は始まらない。表は遅延継続の行を受け付けない */
NAOS_TEST(block_lazy_continuation)
{
    test_expect_no_table("> a|b\n-|-\n",
                         "(document (block_quote (paragraph (text \"a|b\") (soft_break) (text \"-|-\"))))");

    test_expect_table("> a|b\n> -|-\nc\n",
                      "(document (block_quote (table (table_row (table_cell (text \"a\")) (table_cell (text \"b\"))))) "
                      "(paragraph (text \"c\"))) [nn]");

    test_expect_table("- a|b\n  -|-\n  c\n",
                      "(document (list bullet tight (item (table (table_row (table_cell (text \"a\")) "
                      "(table_cell (text \"b\"))) (table_row (table_cell (text \"c\")) (table_cell)))))) [nn nn]");
}

/* `\` の直後の `\|` は区切りにならず、その `\` 1 個を除く（`\\` を対として扱わない） */
NAOS_TEST(block_escaped_pipes)
{
    test_expect_table("a|b\n-|-\nc\\\\|d|e\n",
                      "(document (table (table_row (table_cell (text \"a\")) (table_cell (text \"b\"))) "
                      "(table_row (table_cell (text \"c|d\")) (table_cell (text \"e\"))))) [nn nn]");

    test_expect_table("`a\\|b` | c\n--- | ---\n",
                      "(document (table (table_row (table_cell (code \"a|b\")) (table_cell (text \"c\"))))) [nn]");
}

/* `|` のないヘッダ行と区切り行（1 列の表） */
NAOS_TEST(block_single_column_without_pipes)
{
    test_expect_table("a\n:-\nb\n",
                      "(document (table (table_row (table_cell (text \"a\"))) (table_row (table_cell (text \"b\"))))) "
                      "[l l]");

    test_expect_table("a\n-:\n", "(document (table (table_row (table_cell (text \"a\"))))) [r]");
}

/*
 * 表の途中の行は、空行と他のブロックの開始を除いて、`|` の有無にかかわらずデータ行になる。`|` だけの行（セル 0 個）も
 * データ行で、すべてのセルを空で補う（仕様の文章に従う）
 */
NAOS_TEST(block_rows_without_pipes)
{
    test_expect_table("a|b\n-|-\n|\nc\n",
                      "(document (table (table_row (table_cell (text \"a\")) (table_cell (text \"b\"))) "
                      "(table_row (table_cell) (table_cell)) "
                      "(table_row (table_cell (text \"c\")) (table_cell)))) [nn nn nn]");

    test_expect_table("a|b\n-|-\n# h\n",
                      "(document (table (table_row (table_cell (text \"a\")) (table_cell (text \"b\")))) "
                      "(heading level=1 (text \"h\"))) [nn]");

    /* テーブルを外すと全体が Setext 見出しになる（段落にならない） */
    test_expect_table_tree("a|b\n-|-\n---\n",
                           "(document (table (table_row (table_cell (text \"a\")) (table_cell (text \"b\")))) "
                           "(thematic_break)) [nn]");

    test_expect_table("a|b\n-|-\n2. x\n",
                      "(document (table (table_row (table_cell (text \"a\")) (table_cell (text \"b\")))) "
                      "(list ordered start=2 tight (item (paragraph (text \"x\"))))) [nn]");
}

/* ヘッダ行と区切り行のセルの数が違えば表を作らず、後の行の組で改めて判定する */
NAOS_TEST(block_cell_count_mismatch)
{
    test_expect_no_table("a|b\n-|-|-\n", "(document (paragraph (text \"a|b\") (soft_break) (text \"-|-|-\")))");

    test_expect_table("a | b\n-|-|-\nc | d\n-|-\n",
                      "(document (paragraph (text \"a | b\") (soft_break) (text \"-|-|-\")) "
                      "(table (table_row (table_cell (text \"c\")) (table_cell (text \"d\"))))) [nn]");
}

/* 表の後の空行で表が終わり、続く表は別の表になる */
NAOS_TEST(block_consecutive_tables)
{
    test_expect_table("a|b\n:-|-:\n\nc\n-\n\nd\n:-:\n",
                      "(document (table (table_row (table_cell (text \"a\")) (table_cell (text \"b\")))) "
                      "(heading level=2 (text \"c\")) "
                      "(table (table_row (table_cell (text \"d\"))))) [lr] [c]");
}

/*
 * 列 TEST_WIDE_COLUMNS のヘッダに続く TEST_WIDE_ROWS 行の入力を作る。row_bytes が 0 なら各行は "b"、そうでなければ
 * row_bytes 個の 'b'。呼び出し側が amark_free で解放する
 */
static char *test_wide_input(size_t row_bytes, size_t *len)
{
    amark_buffer_t buf;
    char *data = NULL;
    size_t i;
    size_t j;

    amark_buffer_init(&buf);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_char(&buf, '|'));
    for (i = 0; i < TEST_WIDE_COLUMNS; i++)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&buf, "a|"));
    }
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&buf, "\n|"));
    for (i = 0; i < TEST_WIDE_COLUMNS; i++)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&buf, "-|"));
    }
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_char(&buf, '\n'));
    for (i = 0; i < TEST_WIDE_ROWS; i++)
    {
        for (j = 0; j < ((row_bytes == 0) ? 1u : row_bytes); j++)
        {
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_char(&buf, 'b'));
        }
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_char(&buf, '\n'));
    }

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_detach(&buf, &data, len));

    return data;
}

/* 表の各行のセルの数が columns か */
static bool test_rows_have_cells(const amark_node_t *table, size_t columns)
{
    amark_node_t *row;

    for (row = amark_node_get_first_child(table); row != NULL; row = amark_node_get_next(row))
    {
        if (test_child_count(row) != columns)
        {
            return false;
        }
    }

    return true;
}

/*
 * 補完の予算: 300 列のヘッダに 1 セルの短い行を 300 行続けると、行ごとに 299 個の空セルを補う。読んだバイト数は
 * 65536 より小さいので予算は 65536 で、299 * 219 = 65481 は収まり 299 * 220 = 65780 は超えるため、220 行目の
 * データ行から表が終わり、残りの 81 行は段落になる
 */
NAOS_TEST(block_autofill_budget_ends_table)
{
    amark_dialect_t *dialect = test_block_dialect(true);
    size_t accepted = TEST_MIN_AUTOFILL / (TEST_WIDE_COLUMNS - 1u);
    size_t len = 0;
    char *input = test_wide_input(0, &len);
    amark_node_t *doc = test_block_parse(dialect, input, len, false);
    amark_node_t *table = amark_node_get_first_child(doc);
    amark_node_t *rest = amark_node_get_next(table);
    amark_node_t *child;
    size_t soft_breaks = 0;
    char *bulk_dump;
    char *bytewise_dump;

    NAOS_CHECK_UINT_EQ(219u, accepted);
    NAOS_REQUIRE_TRUE(test_node_is(table, AMARK_SYNTAX_TABLE_KIND_NAME));
    NAOS_CHECK_UINT_EQ(1u + accepted, test_child_count(table));
    NAOS_CHECK_TRUE(test_rows_have_cells(table, TEST_WIDE_COLUMNS));
    NAOS_REQUIRE_TRUE(test_node_is(rest, "paragraph"));
    NAOS_CHECK_NULL(amark_node_get_next(rest));
    for (child = amark_node_get_first_child(rest); child != NULL; child = amark_node_get_next(child))
    {
        soft_breaks += test_node_is(child, "soft_break") ? 1u : 0u;
    }
    NAOS_CHECK_UINT_EQ(TEST_WIDE_ROWS - accepted - 1u, soft_breaks);

    bulk_dump = test_block_dump_doc(doc);
    bytewise_dump = test_block_dump(dialect, input, len, true);
    NAOS_CHECK_STR_EQ(bulk_dump, bytewise_dump);

    amark_free(bytewise_dump);
    amark_free(bulk_dump);
    amark_node_destroy(doc);
    amark_free(input);
    amark_dialect_destroy(dialect);
}

/* 予算は読んだバイト数に比例して増える: 不足のセルの数より長い行が続くなら、すべての行が表に入る */
NAOS_TEST(block_autofill_budget_grows_with_input)
{
    amark_dialect_t *dialect = test_block_dialect(true);
    size_t len = 0;
    char *input = test_wide_input(TEST_LONG_ROW_BYTES, &len);
    amark_node_t *doc = test_block_parse(dialect, input, len, false);
    amark_node_t *table = amark_node_get_first_child(doc);

    NAOS_REQUIRE_TRUE(test_node_is(table, AMARK_SYNTAX_TABLE_KIND_NAME));
    NAOS_CHECK_UINT_EQ(1u + TEST_WIDE_ROWS, test_child_count(table));
    NAOS_CHECK_TRUE(test_rows_have_cells(table, TEST_WIDE_COLUMNS));
    NAOS_CHECK_NULL(amark_node_get_next(table));

    amark_node_destroy(doc);
    amark_free(input);
    amark_dialect_destroy(dialect);
}

/*
 * 列数に上限はない（仕様の解釈の記録: 列数の上限）: TEST_MANY_COLUMNS 列（cmark-gfm の上限 65535 を超える）の
 * ヘッダ行と区切り行と、すべてのセルを持つデータ行 1 行も表になる
 */
NAOS_TEST(block_no_column_limit)
{
    amark_dialect_t *dialect = test_block_dialect(true);
    amark_buffer_t buf;
    char *input = NULL;
    size_t len = 0;
    size_t i;
    amark_node_t *doc;
    amark_node_t *table;

    amark_buffer_init(&buf);
    for (i = 0; i < TEST_MANY_COLUMNS; i++)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&buf, "|a"));
    }
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&buf, "|\n"));
    for (i = 0; i < TEST_MANY_COLUMNS; i++)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&buf, "|-"));
    }
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&buf, "|\n"));
    for (i = 0; i < TEST_MANY_COLUMNS; i++)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&buf, "|b"));
    }
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&buf, "|\n"));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_detach(&buf, &input, &len));

    doc = test_block_parse(dialect, input, len, false);
    table = amark_node_get_first_child(doc);
    NAOS_REQUIRE_TRUE(test_node_is(table, AMARK_SYNTAX_TABLE_KIND_NAME));
    NAOS_CHECK_UINT_EQ(TEST_MANY_COLUMNS, amark_syntax_table_get_column_count(table));
    NAOS_CHECK_UINT_EQ(2u, test_child_count(table));
    NAOS_CHECK_TRUE(test_rows_have_cells(table, TEST_MANY_COLUMNS));
    NAOS_CHECK_NULL(amark_node_get_next(table));

    amark_node_destroy(doc);
    amark_free(input);
    amark_dialect_destroy(dialect);
}

/* 解析ごとの状態: 予算は解析ごとに作り直され、同じ方言の次の解析に持ち越さない */
NAOS_TEST(block_autofill_budget_is_per_parse)
{
    amark_dialect_t *dialect = test_block_dialect(true);
    size_t len = 0;
    char *input = test_wide_input(0, &len);
    amark_node_t *first = test_block_parse(dialect, input, len, false);
    amark_node_t *second = test_block_parse(dialect, input, len, false);

    NAOS_CHECK_UINT_EQ(test_child_count(amark_node_get_first_child(first)),
                       test_child_count(amark_node_get_first_child(second)));

    amark_node_destroy(second);
    amark_node_destroy(first);
    amark_free(input);
    amark_dialect_destroy(dialect);
}

/*
 * 確保の失敗: 表を含む文書の解析で確保の n 回目の失敗を成功するまで順に注入し、各回で確保失敗のエラーになって
 * 文書を返さないか、成功して一括の解析と同じ木になることを確かめる（後片付けの後の生存ブロック数 0 は teardown が
 * 確かめる）
 */
NAOS_TEST(block_allocation_failure)
{
    static const char input[] = "p\n| a | b |\n|:-|-:|\n| `c\\|` | d |\n| e |\n";
    amark_dialect_t *dialect = test_block_dialect(true);
    char *expected = test_block_dump(dialect, input, sizeof(input) - 1u, false);
    size_t successes;

    NAOS_CHECK_TRUE(strstr(expected, "(code \"c|\")") != NULL);
    NAOS_CHECK_TRUE(strstr(expected, " [lr lr lr]") != NULL);

    for (successes = 0;; successes++)
    {
        amark_node_t *doc = NULL;
        amark_error_t err;

        test_allocator_fail_after(successes);
        err = amark_parser_parse(dialect, input, sizeof(input) - 1u, NULL, &doc);
        test_allocator_never_fail();

        if (err == AMARK_OK)
        {
            char *dump = test_block_dump_doc(doc);

            NAOS_CHECK_STR_EQ(expected, dump);
            amark_free(dump);
            amark_node_destroy(doc);
            break;
        }

        NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, err);
        NAOS_CHECK_NULL(doc);
    }

    amark_free(expected);
    amark_dialect_destroy(dialect);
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

NAOS_SUITE(syntax_table_rule,
    NAOS_SET_SETUP(install_allocator),
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(table_create_rejects_null_and_reports_no_memory),
    NAOS_ADD_TEST(table_create_defines_three_kinds),
    NAOS_ADD_TEST(table_kinds_are_found_through_dialect),
    NAOS_ADD_TEST(table_tree_is_built_through_api),
    NAOS_ADD_TEST(table_rejects_invalid_children),
    NAOS_ADD_TEST(table_cell_alignment_get_and_set),
    NAOS_ADD_TEST(table_cell_alignment_rejects_invalid_arguments),
    NAOS_ADD_TEST(table_row_is_header_is_first_row_of_table),
    NAOS_ADD_TEST(table_column_count_is_header_cell_count),
    NAOS_ADD_TEST(table_column_alignment_get_and_set),
    NAOS_ADD_TEST(table_column_alignment_rejects_invalid_arguments)
)

NAOS_SUITE(syntax_table_block,
    NAOS_SET_SETUP(install_allocator),
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(block_spec_examples),
    NAOS_ADD_TEST(block_table_takes_last_paragraph_line),
    NAOS_ADD_TEST(block_setext_heading_and_list_take_priority),
    NAOS_ADD_TEST(block_indentation),
    NAOS_ADD_TEST(block_lazy_continuation),
    NAOS_ADD_TEST(block_escaped_pipes),
    NAOS_ADD_TEST(block_single_column_without_pipes),
    NAOS_ADD_TEST(block_rows_without_pipes),
    NAOS_ADD_TEST(block_cell_count_mismatch),
    NAOS_ADD_TEST(block_consecutive_tables),
    NAOS_ADD_TEST(block_autofill_budget_ends_table),
    NAOS_ADD_TEST(block_autofill_budget_grows_with_input),
    NAOS_ADD_TEST(block_autofill_budget_is_per_parse),
    NAOS_ADD_TEST(block_no_column_limit),
    NAOS_ADD_TEST(block_allocation_failure)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(syntax_table),
    NAOS_ADD_SUITE(syntax_table_rule),
    NAOS_ADD_SUITE(syntax_table_block)
)
/* clang-format on */
