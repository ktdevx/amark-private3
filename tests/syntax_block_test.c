/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 規則の層のブロック構文の境界のテスト。規則の生成関数（amark_syntax_*_create）と amark_dialect_* で必要な
 * 規則だけの方言を組み立てて解析し、木のダンプを比べる。確かめること:
 * - 桁の共有部品（src/syntax/syntax_block_util.c）: 位置を変えない空白の桁の先読み（上限、タブの幅、
 *   部分消費中のタブの残り）、指定桁までの空白の読み飛ばし（タブの部分消費、空白でない文字の手前で止まる）、
 *   行の残りの取り出し。共有部品は非公開で export しないため、この実行ファイルへ直接コンパイルし、src/ を
 *   include パスに加えて syntax/syntax_internal.h を include する。共有部品は開始判定の文脈の中でだけ
 *   使えるため、何も開かない観測用の構文（"!" の行で呼ばれ、測った値を記録して NONE を返す）から呼ぶ
 * - ブロック引用（要件 4.1、4.7）: 字下げ 3 以下の `>` と直後の 1 桁の空白、入れ子、`>` の直後のタブの
 *   部分消費の後の段落、遅延継続行、`>` のない行で引用が閉じること、空行を記録しないこと（引用を最後の子に
 *   持つ項目のリストが loose にならない。項目とリストはテスト補助の構文を使う）
 */
#include "syntax/syntax_internal.h"

#include <amark/block_syntax.h>
#include <amark/dialect.h>
#include <amark/error.h>
#include <amark/extension.h>
#include <amark/memory.h>
#include <amark/node.h>
#include <amark/parser.h>
#include <amark/slice.h>
#include <amark/syntax.h>

#include <naos/naos.h>

#include "support/test_allocator.h"
#include "support/test_syntax.h"
#include "support/test_tree_dump.h"

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

/* 文字列リテラル（NUL を含んでよい）とその長さ */
#define LIT(s) (s), (sizeof(s) - 1)

/* ---- 補助 ---- */

typedef amark_error_t (*test_rule_create_fn_t)(amark_extension_t **ext);

/* 規則の生成関数 creates[0, count) の拡張だけを持つ方言を作る */
static amark_dialect_t *test_block_dialect(const test_rule_create_fn_t *creates, size_t count)
{
    amark_dialect_t *dialect = NULL;
    size_t i;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));

    for (i = 0; i < count; i++)
    {
        amark_extension_t *ext = NULL;

        NAOS_REQUIRE_INT_EQ(AMARK_OK, creates[i](&ext));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, ext));
    }

    return dialect;
}

/* ブロック引用の規則だけの方言 */
static amark_dialect_t *test_quote_dialect(void)
{
    static const test_rule_create_fn_t creates[] = {amark_syntax_block_quote_create};

    return test_block_dialect(creates, sizeof(creates) / sizeof(creates[0]));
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

NAOS_SETUP(install_allocator)
{
    test_allocator_install();
    test_syntax_log_reset();
    test_syntax_state_reset();
}

NAOS_TEARDOWN(restore_default)
{
    /* どのテストも後片付けの後に生存ブロックを残さない */
    NAOS_CHECK_UINT_EQ(test_syntax_state_created(), test_syntax_state_destroyed());
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
    test_allocator_uninstall();
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_allocator_set(NULL));
}

/* ---- 桁の共有部品の観測用の構文 ---- */

/* 観測用の構文が最後に測った値 */
typedef struct test_probe_record
{
    size_t calls;          /* 測った回数 */
    size_t column_before;  /* 測る前の桁 */
    size_t peek_all;       /* amark_syntax_peek_space_columns(ctx, 100) */
    size_t peek_limited;   /* amark_syntax_peek_space_columns(ctx, test_probe_limit) */
    size_t column_peeked;  /* 先読みの後の桁（変わらないこと） */
    size_t offset_peeked;  /* 先読みの後のバイト位置（変わらないこと） */
    size_t column_skipped; /* amark_syntax_skip_space_columns(ctx, test_probe_skip) の後の桁 */
    size_t offset_skipped; /* 読み飛ばしの後のバイト位置 */
    size_t indent_skipped; /* 読み飛ばしの後の字下げ */
    char rest[32];         /* 読み飛ばしの後の amark_syntax_rest_of_line（NUL 終端） */
} test_probe_record_t;

static test_probe_record_t test_probe;

/* 先読みの上限と読み飛ばす桁数（各テストで設定する） */
static size_t test_probe_limit;
static size_t test_probe_skip;

/* 最初の空白でない文字が '!' の行で、現在位置から共有部品の値を測って記録し、何も開かない */
static amark_error_t test_probe_start(amark_block_context_t *ctx, void *user_data, amark_block_start_result_t *result)
{
    amark_slice_t line = amark_block_context_get_line(ctx);
    size_t first = amark_block_context_get_first_nonspace(ctx);
    amark_slice_t rest;

    (void)user_data;
    *result = AMARK_BLOCK_START_NONE;

    if ((first >= line.len) || (line.data[first] != '!'))
    {
        return AMARK_OK;
    }

    test_probe.calls++;
    test_probe.column_before = amark_block_context_get_column(ctx);
    test_probe.peek_all = amark_syntax_peek_space_columns(ctx, 100);
    test_probe.peek_limited = amark_syntax_peek_space_columns(ctx, test_probe_limit);
    test_probe.column_peeked = amark_block_context_get_column(ctx);
    test_probe.offset_peeked = amark_block_context_get_offset(ctx);

    amark_syntax_skip_space_columns(ctx, test_probe_skip);
    test_probe.column_skipped = amark_block_context_get_column(ctx);
    test_probe.offset_skipped = amark_block_context_get_offset(ctx);
    test_probe.indent_skipped = amark_block_context_get_indent(ctx);

    rest = amark_syntax_rest_of_line(ctx);
    NAOS_CHECK_TRUE(rest.len < sizeof(test_probe.rest));
    if (rest.len >= sizeof(test_probe.rest))
    {
        rest.len = sizeof(test_probe.rest) - 1;
    }

    if (rest.len > 0)
    {
        memcpy(test_probe.rest, rest.data, rest.len);
    }
    test_probe.rest[rest.len] = '\0';

    return AMARK_OK;
}

static const amark_block_syntax_t test_probe_syntax = {
    {"test_probe", sizeof("test_probe") - 1}, /* name */
    5,                                        /* priority（ブロック引用より先） */
    NULL,                                     /* start_chars（毎回呼ぶ） */
    AMARK_BLOCK_CONTENT_NONE,                 /* content */
    0u,                                       /* flags */
    test_probe_start,                         /* start */
    NULL,                                     /* continue_line */
    NULL,                                     /* finalize */
    NULL,                                     /* can_contain */
    NULL,                                     /* record_blank */
    NULL,                                     /* destroy_state */
    NULL                                      /* user_data */
};

static const amark_block_syntax_t *const test_probe_syntaxes[] = {&test_probe_syntax};

static const amark_extension_desc_t test_probe_desc = {
    {"test_probe", sizeof("test_probe") - 1}, /* name */
    NULL,                                     /* node_kinds */
    0,                                        /* node_kind_count */
    test_probe_syntaxes,                      /* block_syntaxes */
    1,                                        /* block_syntax_count */
    NULL,                                     /* inline_syntaxes */
    0,                                        /* inline_syntax_count */
    NULL,                                     /* paragraph_processors */
    0,                                        /* paragraph_processor_count */
    NULL,                                     /* postprocessors */
    0,                                        /* postprocessor_count */
    NULL,                                     /* state_create */
    NULL,                                     /* state_destroy */
    NULL                                      /* user_data */
};

/* ブロック引用の規則と観測用の構文の方言で data を解析し、観測用の構文が 1 回測ったことを確かめる */
static void test_probe_parse(const char *data, size_t len, size_t limit, size_t skip)
{
    amark_dialect_t *dialect = test_quote_dialect();
    amark_extension_t *ext = NULL;
    amark_node_t *doc = NULL;

    memset(&test_probe, 0, sizeof(test_probe));
    test_probe_limit = limit;
    test_probe_skip = skip;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_extension_create(&test_probe_desc, &ext));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, ext));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(dialect, data, len, NULL, &doc));
    NAOS_CHECK_UINT_EQ(1u, test_probe.calls);
    amark_node_destroy(doc);
    amark_dialect_destroy(dialect);
}

/* ---- 桁の共有部品（BlockUtil） ---- */

NAOS_TEST(peek_counts_spaces_and_tabs_without_moving)
{
    /* 2 個のスペースとタブ（桁 2 から次の 4 の倍数まで 2 桁）で 4 桁、上限 3 で 3 */
    test_probe_parse(LIT("  \t!"), 3, 0);
    NAOS_CHECK_UINT_EQ(0u, test_probe.column_before);
    NAOS_CHECK_UINT_EQ(4u, test_probe.peek_all);
    NAOS_CHECK_UINT_EQ(3u, test_probe.peek_limited);
    NAOS_CHECK_UINT_EQ(0u, test_probe.column_peeked);
    NAOS_CHECK_UINT_EQ(0u, test_probe.offset_peeked);

    /* 空白がなければ 0、上限 0 でも 0 */
    test_probe_parse(LIT("!a"), 0, 0);
    NAOS_CHECK_UINT_EQ(0u, test_probe.peek_all);
    NAOS_CHECK_UINT_EQ(0u, test_probe.peek_limited);
    NAOS_CHECK_STR_EQ("!a", test_probe.rest);
}

NAOS_TEST(skip_consumes_tabs_partially)
{
    /* 3 桁読み飛ばすと、桁 2 から始まるタブの 1 桁だけを消費し、タブの残りの 1 桁が字下げに残る */
    test_probe_parse(LIT("  \t!"), 3, 3);
    NAOS_CHECK_UINT_EQ(3u, test_probe.column_skipped);
    NAOS_CHECK_UINT_EQ(2u, test_probe.offset_skipped);
    NAOS_CHECK_UINT_EQ(1u, test_probe.indent_skipped);

    /* 行の残りは部分消費中のタブを含む（補いはしない） */
    NAOS_CHECK_STR_EQ("\t!", test_probe.rest);
}

NAOS_TEST(skip_stops_before_non_space)
{
    /* 空白より多くの桁を指定しても、空白でない文字の手前で止まる */
    test_probe_parse(LIT("  !b"), 5, 5);
    NAOS_CHECK_UINT_EQ(2u, test_probe.peek_limited);
    NAOS_CHECK_UINT_EQ(2u, test_probe.column_skipped);
    NAOS_CHECK_UINT_EQ(2u, test_probe.offset_skipped);
    NAOS_CHECK_UINT_EQ(0u, test_probe.indent_skipped);
    NAOS_CHECK_STR_EQ("!b", test_probe.rest);
}

NAOS_TEST(peek_and_skip_continue_a_partially_consumed_tab)
{
    /*
     * 引用の `>`（桁 0）の後のタブ（桁 1〜3）は 1 桁だけ消費され、観測用の構文は桁 2 から呼ばれる。
     * 部分消費中のタブの残り 2 桁と次のタブの 4 桁で 6 桁。3 桁読み飛ばすと 2 つ目のタブも 1 桁だけ消費する
     */
    test_probe_parse(LIT(">\t\t!"), 100, 3);
    NAOS_CHECK_UINT_EQ(2u, test_probe.column_before);
    NAOS_CHECK_UINT_EQ(6u, test_probe.peek_all);
    NAOS_CHECK_UINT_EQ(6u, test_probe.peek_limited);
    NAOS_CHECK_UINT_EQ(2u, test_probe.column_peeked);
    NAOS_CHECK_UINT_EQ(1u, test_probe.offset_peeked);
    NAOS_CHECK_UINT_EQ(5u, test_probe.column_skipped);
    NAOS_CHECK_UINT_EQ(2u, test_probe.offset_skipped);
    NAOS_CHECK_UINT_EQ(3u, test_probe.indent_skipped);
    NAOS_CHECK_STR_EQ("\t!", test_probe.rest);
}

/* ---- ブロック引用（4.1、4.7） ---- */

NAOS_TEST(block_quote_opens_with_marker_and_one_space)
{
    amark_dialect_t *dialect = test_quote_dialect();

    test_expect(dialect, LIT("> a"), "(document (block_quote (paragraph (text \"a\"))))");
    test_expect(dialect, LIT(">a"), "(document (block_quote (paragraph (text \"a\"))))");
    test_expect(dialect, LIT("   > a"), "(document (block_quote (paragraph (text \"a\"))))");

    /* 字下げ 4 では始まらない（インデントコードの規則がない方言では段落） */
    test_expect(dialect, LIT("    > a"), "(document (paragraph (text \"> a\")))");

    /* `>` だけの行は空の引用 */
    test_expect(dialect, LIT(">"), "(document (block_quote))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(block_quotes_nest)
{
    amark_dialect_t *dialect = test_quote_dialect();

    test_expect(dialect, LIT(">> a"), "(document (block_quote (block_quote (paragraph (text \"a\")))))");
    test_expect(dialect, LIT("> > > a"),
                "(document (block_quote (block_quote (block_quote (paragraph (text \"a\"))))))");

    /* 内側の引用が外側の段落を中断する */
    test_expect(dialect, LIT("> a\n>> b"),
                "(document (block_quote (paragraph (text \"a\")) (block_quote (paragraph (text \"b\")))))");

    /* 内側の `>` のない行は内側の段落の遅延継続行 */
    test_expect(dialect, LIT("> > a\n> b"), "(document (block_quote (block_quote (paragraph (text \"a\\nb\")))))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(block_quote_tab_after_marker_is_partially_consumed)
{
    amark_dialect_t *dialect = test_quote_dialect();

    /* `>` の後のタブは 1 桁だけ消費され、残りの桁は段落の先頭の空白として除かれる */
    test_expect(dialect, LIT(">\tfoo"), "(document (block_quote (paragraph (text \"foo\"))))");
    test_expect(dialect, LIT(">\t\tfoo\n>\tbar"), "(document (block_quote (paragraph (text \"foo\\nbar\"))))");

    /* 字下げのタブ（桁 0〜3）の後の `>` は字下げ 4 で始まらない */
    test_expect(dialect, LIT("\t> a"), "(document (paragraph (text \"> a\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(block_quote_accepts_lazy_continuation)
{
    amark_dialect_t *dialect = test_quote_dialect();

    test_expect(dialect, LIT("> a\nb"), "(document (block_quote (paragraph (text \"a\\nb\"))))");
    test_expect(dialect, LIT("> a\nb\n> c"), "(document (block_quote (paragraph (text \"a\\nb\\nc\"))))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(block_quote_closes_on_line_without_marker)
{
    amark_dialect_t *dialect = test_quote_dialect();

    /* 空行は `>` を持たないので引用を閉じる */
    test_expect(dialect, LIT("> a\n\nb"), "(document (block_quote (paragraph (text \"a\"))) (paragraph (text \"b\")))");
    test_expect(dialect, LIT("> a\n\n> b"),
                "(document (block_quote (paragraph (text \"a\"))) (block_quote (paragraph (text \"b\"))))");

    /* `>` だけの行で段落が閉じた後は、`>` のない行は遅延継続でなく引用を閉じる */
    test_expect(dialect, LIT("> a\n>\nb"),
                "(document (block_quote (paragraph (text \"a\"))) (paragraph (text \"b\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(block_quote_does_not_record_blank_lines)
{
    amark_dialect_t *dialect = test_quote_dialect();
    const amark_block_syntax_t *list[2];

    /* テスト補助の項目とリスト（finalize で ends_with_blank により tight / loose を設定する） */
    list[0] = test_syntax_block(TEST_BLOCK_ITEM);
    list[1] = test_syntax_block(TEST_BLOCK_LIST);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, test_syntax_add_extension(dialect, "user_list", list, 2));

    /* 項目の最後の子の引用が `>` だけの行（空行）で終わっても、空行を記録しないため tight のまま */
    test_expect(dialect, LIT("- > a\n  >\n- b"),
                "(document (list bullet tight (item (block_quote (paragraph (text \"a\")))) "
                "(item (paragraph (text \"b\")))))");
    amark_dialect_destroy(dialect);
}

/* clang-format off */
NAOS_SUITE(block,
    NAOS_SET_SETUP(install_allocator),
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(peek_counts_spaces_and_tabs_without_moving),
    NAOS_ADD_TEST(skip_consumes_tabs_partially),
    NAOS_ADD_TEST(skip_stops_before_non_space),
    NAOS_ADD_TEST(peek_and_skip_continue_a_partially_consumed_tab),
    NAOS_ADD_TEST(block_quote_opens_with_marker_and_one_space),
    NAOS_ADD_TEST(block_quotes_nest),
    NAOS_ADD_TEST(block_quote_tab_after_marker_is_partially_consumed),
    NAOS_ADD_TEST(block_quote_accepts_lazy_continuation),
    NAOS_ADD_TEST(block_quote_closes_on_line_without_marker),
    NAOS_ADD_TEST(block_quote_does_not_record_blank_lines)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(block)
)
/* clang-format on */
