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
 * - 区切り線（要件 5.1）: 字下げ 3 以下の同じ文字（`*` `-` `_`）3 個以上と空白だけの行、文字の混在・他の文字・
 *   字下げ 4 の不成立、段落の中断、ブロック引用の中
 * - ATX 見出し（要件 5.2）: `#` 1〜6 個とその後の空白か行末、7 個の `#` と空白のない `#` の不成立、前後の空白と
 *   閉じの `#` の並びの除去（空白に続く並びだけが閉じであり、`#` で終わる語は内容に残る）、空の見出し、
 *   字下げ 4 の不成立、段落の中断、次の行に続かないこと
 * - Setext 見出し（要件 5.1、5.3）: `=` の下線はレベル 1、`-` はレベル 2、段落の行全体（複数行）を引き取る
 *   こと、内容の末尾の空白の除去、下線の後ろの空白と字下げ 3 以下、下線の中の空白・字下げ 4 の不成立、
 *   区切り線より優先されること、段落がない `===` が段落のテキストになること、遅延継続の位置（引用の中の
 *   段落の後の `>` のない行）の `---` が区切り線になること、段落の内容の処理器が段落を消費し尽くしたときは
 *   見出しにならず、一部を消費したときは残りの行が見出しになること（処理器はテストの "~" の行を消費する）
 * - インデントコード（要件 5.4）: 4 桁の除去（タブを含む字下げ、タブの部分消費、`>` の直後のタブの部分消費が
 *   内容の先頭の空白として現れること）、段落の直後と遅延継続の位置の字下げ行が段落の続きになること、
 *   内部の空行（4 桁を超える空白を残す）と末尾の空行の除去、字下げ 3 以下の行で終わること
 * - フェンスコード（要件 5.5）: `` ` `` と `~`、2 個以下の不成立、閉じフェンスの長さ・文字・字下げ・後ろの
 *   空白と文字の規則、開きの字下げ分の除去、info の前後の空白の除去・エスケープと文字参照の解決、
 *   `` ` `` のフェンスの info の `` ` `` の禁止（`~` のフェンスでは許す）、段落の中断、空行を記録しないこと、
 *   閉じのないフェンスが文書やブロック引用の終わりまで続くこと
 * - HTML ブロック（要件 1.3、5.6）: 種類 1〜7 ごとの開始と終了（種類 1〜5 は終了条件の並びを含む行まで、空行を
 *   含んでよい。種類 6・7 は空行で終わる）、同じ行で終わるコメントなど、位置を進めずに行全体（先頭の空白を含む）が
 *   内容になること、字下げ 4 の不成立、種類 6 が段落を中断し種類 7 は中断しない（段落の後と遅延継続の位置の種類 7 の
 *   行は段落の続き）こと、ブロック引用の中と遅延継続を受け付けないこと、HTML ブロックを外した方言で `<div>`
 * の行が段落の テキストになること
 * - リンク参照定義（要件 1.3、5.7、5.8）: 登録した値を観測用の後処理（定義テーブルの名前空間
 *   AMARK_SYNTAX_LINK_SPACE を正規化ラベルで引いて記録する）で確かめる。宛先と title のエスケープと文字参照の
 *   解決、正規化ラベルの鍵、山括弧の宛先と行末をまたぐ空白、複数行の title、空行を含む title の不成立、
 *   title が不成立でも宛先が行末で終われば成立すること（同じ行の不成立の title では成立しない）、宛先と title の
 *   間の空白の必要、不成立の形（宛先なし、空・空白だけ・括弧を含むラベル、999 文字を超えるラベル、段落の途中）、
 *   同じラベルの重複で最初が優先されること、定義だけの段落が残らないこと、定義の後の `===` が段落・`---` が
 *   区切り線になること、確保の失敗、リンク参照定義を外した方言で定義の行が段落になること
 * - リストとリスト項目（要件 4.2〜4.7）: 箇条書きと番号付きの記号と開始番号、記号の後の空白の必要と字下げの
 *   上限、箇条書きの文字・区切り文字・種別の変化によるリストの分割、9 桁と 10 桁の番号、段落を中断する空の
 *   項目と番号 2 の不成立（項目の中の段落でも同じ）、内容の桁（1〜4 桁の空白、5 桁以上の空白とタブ）、空行で
 *   始まる項目（高々 1 つの空行、空の項目が空行を記録しないこと）、遅延継続と項目の終わり、項目の間・子の間の
 *   空行による loose と末尾の空行、`> - a` / `>` / `> - b` の loose（parser-core の契約 C2 の確認）、入れ子の
 *   リストの tight、確保の失敗、リストを外した方言で項目の行が段落になること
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

/* 区切り線と ATX 見出しの規則だけの方言 */
static amark_dialect_t *test_leaf_dialect(void)
{
    static const test_rule_create_fn_t creates[] = {amark_syntax_thematic_break_create,
                                                    amark_syntax_atx_heading_create};

    return test_block_dialect(creates, sizeof(creates) / sizeof(creates[0]));
}

/* Setext 見出しと区切り線の規則だけの方言 */
static amark_dialect_t *test_setext_dialect(void)
{
    static const test_rule_create_fn_t creates[] = {amark_syntax_setext_heading_create,
                                                    amark_syntax_thematic_break_create};

    return test_block_dialect(creates, sizeof(creates) / sizeof(creates[0]));
}

/* ブロック引用、インデントコード、フェンスコードの規則だけの方言 */
static amark_dialect_t *test_code_dialect(void)
{
    static const test_rule_create_fn_t creates[] = {amark_syntax_block_quote_create, amark_syntax_indented_code_create,
                                                    amark_syntax_fenced_code_create};

    return test_block_dialect(creates, sizeof(creates) / sizeof(creates[0]));
}

/* ブロック引用と HTML ブロックの規則だけの方言 */
static amark_dialect_t *test_html_dialect(void)
{
    static const test_rule_create_fn_t creates[] = {amark_syntax_block_quote_create, amark_syntax_html_block_create};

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

/* ---- 区切り線（5.1） ---- */

NAOS_TEST(thematic_break_accepts_three_or_more_same_chars)
{
    amark_dialect_t *dialect = test_leaf_dialect();

    test_expect(dialect, LIT("***"), "(document (thematic_break))");
    test_expect(dialect, LIT("---"), "(document (thematic_break))");
    test_expect(dialect, LIT("___"), "(document (thematic_break))");
    test_expect(dialect, LIT("* * *"), "(document (thematic_break))");
    test_expect(dialect, LIT("- - -"), "(document (thematic_break))");
    test_expect(dialect, LIT(" **  * ** * ** * **"), "(document (thematic_break))");
    test_expect(dialect, LIT("-\t-\t-\t"), "(document (thematic_break))");
    test_expect(dialect, LIT("   _____   "), "(document (thematic_break))");
    test_expect(dialect, LIT("***\n---"), "(document (thematic_break) (thematic_break))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(thematic_break_rejects_other_lines)
{
    amark_dialect_t *dialect = test_leaf_dialect();

    /* 2 個では足りない */
    test_expect(dialect, LIT("**"), "(document (paragraph (text \"**\")))");
    test_expect(dialect, LIT("- -"), "(document (paragraph (text \"- -\")))");

    /* 文字の混在と他の文字 */
    test_expect(dialect, LIT("*-*"), "(document (paragraph (text \"*-*\")))");
    test_expect(dialect, LIT("--- a"), "(document (paragraph (text \"--- a\")))");
    test_expect(dialect, LIT("_ _ _ _ a"), "(document (paragraph (text \"_ _ _ _ a\")))");
    test_expect(dialect, LIT("+++"), "(document (paragraph (text \"+++\")))");

    /* 字下げ 4 では成立しない（インデントコードの規則がない方言では段落）。タブの字下げも 4 桁 */
    test_expect(dialect, LIT("    ***"), "(document (paragraph (text \"***\")))");
    test_expect(dialect, LIT("\t- - -"), "(document (paragraph (text \"- - -\")))");

    /* 字下げ 4 の行は段落の遅延継続行になる */
    test_expect(dialect, LIT("Foo\n    ***"), "(document (paragraph (text \"Foo\\n***\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(thematic_break_interrupts_paragraph)
{
    amark_dialect_t *dialect = test_leaf_dialect();

    test_expect(dialect, LIT("Foo\n***\nbar"),
                "(document (paragraph (text \"Foo\")) (thematic_break) (paragraph (text \"bar\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(thematic_break_inside_block_quote)
{
    static const test_rule_create_fn_t creates[] = {amark_syntax_block_quote_create,
                                                    amark_syntax_thematic_break_create};
    amark_dialect_t *dialect = test_block_dialect(creates, sizeof(creates) / sizeof(creates[0]));

    test_expect(dialect, LIT("> a\n> ***\n> b"),
                "(document (block_quote (paragraph (text \"a\")) (thematic_break) (paragraph (text \"b\"))))");
    amark_dialect_destroy(dialect);
}

/*
 * 不成立の位置の記憶（commonmark の tasks.md の Implementation Notes 4.7、要件 9.1）: 記憶は、後の開始の位置の文字が
 * 記憶した走査の文字で、記憶した止まった位置の文字が同じときだけ使う。前の行の記憶や、同じ行で文字が変わる
 * 位置での開始は区切り線を見落とさない
 */
static amark_dialect_t *test_list_dialect(void);

NAOS_TEST(thematic_break_memo_does_not_hide_breaks)
{
    amark_dialect_t *dialect = test_list_dialect();

    /* `-` の走査は `*` で止まるが、`*` から始まる項目の内容は区切り線 */
    test_expect(dialect, LIT("- * * *"), "(document (list bullet tight (item (thematic_break))))");

    /* 同じ長さの前の行の不成立は次の行の区切り線を隠さない */
    test_expect(dialect, LIT("- - x\n- - -"),
                "(document (list bullet tight (item (list bullet tight (item (paragraph (text \"x\")))))) "
                "(thematic_break))");
    test_expect(dialect, LIT("* - x\n* * *"),
                "(document (list bullet tight (item (list bullet tight (item (paragraph (text \"x\")))))) "
                "(thematic_break))");

    /* 同じ行の入れ子の段ごとに不成立が続き、最も内側の内容は段落になる */
    test_expect(dialect, LIT("- - - - a"),
                "(document (list bullet tight (item (list bullet tight (item (list bullet tight (item "
                "(list bullet tight (item (paragraph (text \"a\")))))))))))");
    test_expect(dialect, LIT("-\t-\t-\ta"),
                "(document (list bullet tight (item (list bullet tight (item (list bullet tight (item "
                "(paragraph (text \"a\")))))))))");
    amark_dialect_destroy(dialect);
}

/* ---- ATX 見出し（5.2） ---- */

NAOS_TEST(atx_heading_levels_one_to_six)
{
    amark_dialect_t *dialect = test_leaf_dialect();

    test_expect(dialect, LIT("# foo"), "(document (heading level=1 (text \"foo\")))");
    test_expect(dialect, LIT("## foo"), "(document (heading level=2 (text \"foo\")))");
    test_expect(dialect, LIT("### foo"), "(document (heading level=3 (text \"foo\")))");
    test_expect(dialect, LIT("###### foo"), "(document (heading level=6 (text \"foo\")))");

    /* 7 個の `#` は見出しでない */
    test_expect(dialect, LIT("####### foo"), "(document (paragraph (text \"####### foo\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(atx_heading_requires_space_after_marker)
{
    amark_dialect_t *dialect = test_leaf_dialect();

    test_expect(dialect, LIT("#5 bolt"), "(document (paragraph (text \"#5 bolt\")))");
    test_expect(dialect, LIT("#hashtag"), "(document (paragraph (text \"#hashtag\")))");
    test_expect(dialect, LIT("#\tfoo"), "(document (heading level=1 (text \"foo\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(atx_heading_strips_surrounding_whitespace)
{
    amark_dialect_t *dialect = test_leaf_dialect();

    test_expect(dialect, LIT("#                  foo                     "),
                "(document (heading level=1 (text \"foo\")))");
    test_expect(dialect, LIT("#\t foo \t"), "(document (heading level=1 (text \"foo\")))");
    test_expect(dialect, LIT(" ### foo"), "(document (heading level=3 (text \"foo\")))");
    test_expect(dialect, LIT("   # foo"), "(document (heading level=1 (text \"foo\")))");
    test_expect(dialect, LIT("# foo  bar"), "(document (heading level=1 (text \"foo  bar\")))");

    /* 字下げ 4 では成立しない */
    test_expect(dialect, LIT("    # foo"), "(document (paragraph (text \"# foo\")))");
    test_expect(dialect, LIT("foo\n    # bar"), "(document (paragraph (text \"foo\\n# bar\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(atx_heading_removes_closing_sequence)
{
    amark_dialect_t *dialect = test_leaf_dialect();

    test_expect(dialect, LIT("## foo ##"), "(document (heading level=2 (text \"foo\")))");
    test_expect(dialect, LIT("  ###   bar    ###"), "(document (heading level=3 (text \"bar\")))");
    test_expect(dialect, LIT("# foo ##################################"),
                "(document (heading level=1 (text \"foo\")))");
    test_expect(dialect, LIT("##### foo ##"), "(document (heading level=5 (text \"foo\")))");
    test_expect(dialect, LIT("### foo ###     "), "(document (heading level=3 (text \"foo\")))");
    test_expect(dialect, LIT("# foo\t#\t"), "(document (heading level=1 (text \"foo\")))");

    /* 閉じの並びの後に空白以外があれば閉じでない */
    test_expect(dialect, LIT("### foo ### b"), "(document (heading level=3 (text \"foo ### b\")))");

    /* 空白の前置きがない `#` は閉じでなく、`#` で終わる語として内容に残る */
    test_expect(dialect, LIT("# foo#"), "(document (heading level=1 (text \"foo#\")))");
    test_expect(dialect, LIT("## a ##b##"), "(document (heading level=2 (text \"a ##b##\")))");
    test_expect(dialect, LIT("## a ##b ##"), "(document (heading level=2 (text \"a ##b\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(atx_heading_may_be_empty)
{
    amark_dialect_t *dialect = test_leaf_dialect();

    test_expect(dialect, LIT("#"), "(document (heading level=1))");
    test_expect(dialect, LIT("## "), "(document (heading level=2))");
    test_expect(dialect, LIT("### ###"), "(document (heading level=3))");
    test_expect(dialect, LIT("# \t#####\t "), "(document (heading level=1))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(atx_heading_interrupts_paragraph_and_ends_at_line)
{
    amark_dialect_t *dialect = test_leaf_dialect();

    test_expect(dialect, LIT("Foo bar\n# baz\nBar foo"),
                "(document (paragraph (text \"Foo bar\")) (heading level=1 (text \"baz\")) "
                "(paragraph (text \"Bar foo\")))");

    /* 見出しは次の行に続かない（遅延継続もしない） */
    test_expect(dialect, LIT("# a\nb"), "(document (heading level=1 (text \"a\")) (paragraph (text \"b\")))");
    test_expect(dialect, LIT("## foo\n****\n# bar"),
                "(document (heading level=2 (text \"foo\")) (thematic_break) (heading level=1 (text \"bar\")))");
    amark_dialect_destroy(dialect);
}

/* ---- Setext 見出し（5.1、5.3） ---- */

/* 段落の先頭から、最初の文字が '~' の行を消費する段落の内容の処理器（リンク参照定義の代わり） */
static amark_error_t test_tilde_process(amark_block_context_t *ctx, amark_slice_t content, size_t *consumed_lines,
                                        void *user_data)
{
    size_t pos = 0;
    size_t lines = 0;

    (void)ctx;
    (void)user_data;

    while ((pos < content.len) && (content.data[pos] == '~'))
    {
        while ((pos < content.len) && (content.data[pos] != '\n'))
        {
            pos++;
        }

        lines++;

        if (pos < content.len)
        {
            pos++;
        }
    }

    *consumed_lines = lines;

    return AMARK_OK;
}

static const amark_paragraph_processor_t test_tilde_processor = {
    {"test_tilde", sizeof("test_tilde") - 1}, /* name */
    100,                                      /* priority */
    test_tilde_process,                       /* process */
    NULL                                      /* user_data */
};

static const amark_paragraph_processor_t *const test_tilde_processors[] = {&test_tilde_processor};

static const amark_extension_desc_t test_tilde_desc = {
    {"test_tilde", sizeof("test_tilde") - 1}, /* name */
    NULL,                                     /* node_kinds */
    0,                                        /* node_kind_count */
    NULL,                                     /* block_syntaxes */
    0,                                        /* block_syntax_count */
    NULL,                                     /* inline_syntaxes */
    0,                                        /* inline_syntax_count */
    test_tilde_processors,                    /* paragraph_processors */
    1,                                        /* paragraph_processor_count */
    NULL,                                     /* postprocessors */
    0,                                        /* postprocessor_count */
    NULL,                                     /* state_create */
    NULL,                                     /* state_destroy */
    NULL                                      /* user_data */
};

NAOS_TEST(setext_heading_levels_by_underline_char)
{
    amark_dialect_t *dialect = test_setext_dialect();

    test_expect(dialect, LIT("Foo *bar*\n========="), "(document (heading level=1 (text \"Foo *bar*\")))");
    test_expect(dialect, LIT("Foo *bar*\n---------"), "(document (heading level=2 (text \"Foo *bar*\")))");

    /* 下線の長さは任意（1 文字でもよい） */
    test_expect(dialect, LIT("Foo\n="), "(document (heading level=1 (text \"Foo\")))");
    test_expect(dialect, LIT("Foo\n-"), "(document (heading level=2 (text \"Foo\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(setext_heading_takes_all_paragraph_lines)
{
    amark_dialect_t *dialect = test_setext_dialect();

    test_expect(dialect, LIT("Foo\nbar\n==="), "(document (heading level=1 (text \"Foo\\nbar\")))");
    test_expect(dialect, LIT("  Foo\n bar\n  baz\n---"), "(document (heading level=2 (text \"Foo\\nbar\\nbaz\")))");

    /* 見出しの後の行は新しい段落になり、段落は空行で区切られる */
    test_expect(dialect, LIT("Foo\nBar\n---\nBaz"),
                "(document (heading level=2 (text \"Foo\\nBar\")) (paragraph (text \"Baz\")))");
    test_expect(dialect, LIT("Foo\n\nbar\n==="),
                "(document (paragraph (text \"Foo\")) (heading level=1 (text \"bar\")))");
    test_expect(dialect, LIT("Foo\n\n==="), "(document (paragraph (text \"Foo\")) (paragraph (text \"===\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(setext_heading_strips_trailing_whitespace)
{
    amark_dialect_t *dialect = test_setext_dialect();

    test_expect(dialect, LIT("  Foo *bar\nbaz*\t\n===="), "(document (heading level=1 (text \"Foo *bar\\nbaz*\")))");
    test_expect(dialect, LIT("Foo  \n-----"), "(document (heading level=2 (text \"Foo\")))");
    test_expect(dialect, LIT("Foo \t \n==="), "(document (heading level=1 (text \"Foo\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(setext_heading_underline_indent_and_trailing_space)
{
    amark_dialect_t *dialect = test_setext_dialect();

    test_expect(dialect, LIT("Foo\n   ----      "), "(document (heading level=2 (text \"Foo\")))");
    test_expect(dialect, LIT("Foo\n= \t"), "(document (heading level=1 (text \"Foo\")))");

    /* 字下げ 4 の下線は段落の遅延継続行になる */
    test_expect(dialect, LIT("Foo\n    ---"), "(document (paragraph (text \"Foo\\n---\")))");

    /* 下線の中に空白や他の文字があれば下線でない */
    test_expect(dialect, LIT("Foo\n= ="), "(document (paragraph (text \"Foo\\n= =\")))");
    test_expect(dialect, LIT("Foo\n==a"), "(document (paragraph (text \"Foo\\n==a\")))");
    test_expect(dialect, LIT("Foo\n=-"), "(document (paragraph (text \"Foo\\n=-\")))");
    test_expect(dialect, LIT("Foo\n--- -"), "(document (paragraph (text \"Foo\")) (thematic_break))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(setext_heading_takes_precedence_over_thematic_break)
{
    amark_dialect_t *dialect = test_setext_dialect();

    test_expect(dialect, LIT("Foo\n---"), "(document (heading level=2 (text \"Foo\")))");
    test_expect(dialect, LIT("---\nFoo\n---\nBar\n---\nBaz"),
                "(document (thematic_break) (heading level=2 (text \"Foo\")) (heading level=2 (text \"Bar\")) "
                "(paragraph (text \"Baz\")))");

    /* 段落がなければ `---` は区切り線 */
    test_expect(dialect, LIT("---"), "(document (thematic_break))");
    test_expect(dialect, LIT("Foo\n\n---"), "(document (paragraph (text \"Foo\")) (thematic_break))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(setext_heading_without_paragraph_is_text)
{
    static const test_rule_create_fn_t creates[] = {amark_syntax_setext_heading_create};
    amark_dialect_t *dialect = test_block_dialect(creates, sizeof(creates) / sizeof(creates[0]));

    test_expect(dialect, LIT("==="), "(document (paragraph (text \"===\")))");
    test_expect(dialect, LIT("  =="), "(document (paragraph (text \"==\")))");

    /* 区切り線の規則がない方言では、段落がない `---` も段落のテキスト */
    test_expect(dialect, LIT("---"), "(document (paragraph (text \"---\")))");

    /* 段落のテキストになった `===` の次の下線は、その段落を見出しにする */
    test_expect(dialect, LIT("===\n==="), "(document (heading level=1 (text \"===\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(setext_heading_underline_at_lazy_position_is_thematic_break)
{
    static const test_rule_create_fn_t creates[] = {amark_syntax_block_quote_create, amark_syntax_setext_heading_create,
                                                    amark_syntax_thematic_break_create};
    amark_dialect_t *dialect = test_block_dialect(creates, sizeof(creates) / sizeof(creates[0]));

    test_expect(dialect, LIT("> Foo\n---"), "(document (block_quote (paragraph (text \"Foo\"))) (thematic_break))");

    /* `===` は区切り線にならず、遅延継続行として引用の中の段落に加わる */
    test_expect(dialect, LIT("> foo\nbar\n==="), "(document (block_quote (paragraph (text \"foo\\nbar\\n===\"))))");

    /* 引用の中の段落の後の `>` の付いた下線は見出しになる */
    test_expect(dialect, LIT("> Foo\n> ---"), "(document (block_quote (heading level=2 (text \"Foo\"))))");
    test_expect(dialect, LIT("> Foo\n> bar\n> ==="), "(document (block_quote (heading level=1 (text \"Foo\\nbar\"))))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(setext_heading_takes_lines_left_by_paragraph_processor)
{
    static const test_rule_create_fn_t creates[] = {amark_syntax_setext_heading_create,
                                                    amark_syntax_thematic_break_create};
    amark_dialect_t *dialect = test_block_dialect(creates, sizeof(creates) / sizeof(creates[0]));
    amark_extension_t *ext = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_extension_create(&test_tilde_desc, &ext));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, ext));

    /* 処理器が段落を消費し尽くせば見出しにならず、`===` は段落のテキスト、`---` は区切り線になる */
    test_expect(dialect, LIT("~a\n==="), "(document (paragraph (text \"===\")))");
    test_expect(dialect, LIT("~a\n~b\n---"), "(document (thematic_break))");

    /* 処理器が消費しなかった残りの行だけが見出しになる */
    test_expect(dialect, LIT("~a\nFoo\nbar\n==="), "(document (heading level=1 (text \"Foo\\nbar\")))");
    amark_dialect_destroy(dialect);
}

/* ---- インデントコード（5.4） ---- */

NAOS_TEST(indented_code_strips_four_columns)
{
    amark_dialect_t *dialect = test_code_dialect();

    test_expect(dialect, LIT("    a\n      b\n     c"), "(document (code_block \"a\\n  b\\n c\\n\"))");

    /* 内容の中の記法は解釈しない */
    test_expect(dialect, LIT("    > a\n    ```"), "(document (code_block \"> a\\n```\\n\"))");

    /* 字下げ 3 以下の行で終わる */
    test_expect(dialect, LIT("    foo\nbar"), "(document (code_block \"foo\\n\") (paragraph (text \"bar\")))");

    /* 空白だけの行では始まらない */
    test_expect(dialect, LIT("      \n    foo"), "(document (code_block \"foo\\n\"))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(indented_code_indent_with_tabs)
{
    amark_dialect_t *dialect = test_code_dialect();

    /* タブ 1 個は 4 桁。内容のタブはそのまま残る */
    test_expect(dialect, LIT("\tfoo\tbaz\t\tbim"), "(document (code_block \"foo\\tbaz\\t\\tbim\\n\"))");

    /* 2 個のスペースとタブで 4 桁 */
    test_expect(dialect, LIT("  \tfoo\tbaz\t\tbim"), "(document (code_block \"foo\\tbaz\\t\\tbim\\n\"))");

    /* 2 個目のタブは内容に残る */
    test_expect(dialect, LIT("\t\tfoo"), "(document (code_block \"\\tfoo\\n\"))");

    /* スペース 1 個とタブ（桁 0〜4）の後のスペースは内容に残り、3 個のスペースとタブでは部分消費が残らない */
    test_expect(dialect, LIT(" \t  a"), "(document (code_block \"  a\\n\"))");
    test_expect(dialect, LIT("   \ta"), "(document (code_block \"a\\n\"))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(indented_code_partial_tab_after_block_quote_marker)
{
    amark_dialect_t *dialect = test_code_dialect();

    /*
     * 仕様の例 6: `>` の後のタブは 1 桁だけ引用の記号として消費され、残りの 2 桁と 2 個目のタブ（4 桁）の
     * 計 6 桁のうち 4 桁が字下げとして除かれ、残りの 2 桁がコードの内容の先頭のスペースになる
     */
    test_expect(dialect, LIT(">\t\tfoo"), "(document (block_quote (code_block \"  foo\\n\")))");

    /* 引用の中で続く行も同じ */
    test_expect(dialect, LIT(">\t\tfoo\n>\t\tbar"), "(document (block_quote (code_block \"  foo\\n  bar\\n\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(indented_code_does_not_interrupt_paragraph)
{
    amark_dialect_t *dialect = test_code_dialect();

    /* 段落の直後の字下げ行は段落の続き */
    test_expect(dialect, LIT("Foo\n    bar"), "(document (paragraph (text \"Foo\\nbar\")))");

    /* 遅延継続の位置（`>` のない行）の字下げ行も段落の続き */
    test_expect(dialect, LIT("> foo\n    bar"), "(document (block_quote (paragraph (text \"foo\\nbar\"))))");

    /* 空行の後なら始まる */
    test_expect(dialect, LIT("Foo\n\n    bar"), "(document (paragraph (text \"Foo\")) (code_block \"bar\\n\"))");

    /* 引用が閉じた後（遅延継続の候補でない位置）なら始まる */
    test_expect(dialect, LIT(">     a\n    b"), "(document (block_quote (code_block \"a\\n\")) (code_block \"b\\n\"))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(indented_code_keeps_inner_blank_lines)
{
    amark_dialect_t *dialect = test_code_dialect();

    /* 仕様の例 111: 字下げ 3 以下の空行は空の行になる */
    test_expect(dialect, LIT("    chunk1\n\n    chunk2\n  \n \n \n    chunk3"),
                "(document (code_block \"chunk1\\n\\nchunk2\\n\\n\\n\\nchunk3\\n\"))");

    /* 仕様の例 112: 4 桁を超える空白は空行でも内容に残る */
    test_expect(dialect, LIT("    chunk1\n      \n      chunk2"),
                "(document (code_block \"chunk1\\n  \\n  chunk2\\n\"))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(indented_code_strips_trailing_blank_lines)
{
    amark_dialect_t *dialect = test_code_dialect();

    /* 4 桁を超える空白だけの行を含めて、末尾の空行は除く */
    test_expect(dialect, LIT("    foo\n    \n      \n\n"), "(document (code_block \"foo\\n\"))");
    test_expect(dialect, LIT("    foo\n\n\nbar"), "(document (code_block \"foo\\n\") (paragraph (text \"bar\")))");

    /* 内容の行の末尾の空白は残る */
    test_expect(dialect, LIT("    foo  \n\t\n"), "(document (code_block \"foo  \\n\"))");
    amark_dialect_destroy(dialect);
}

/* ---- フェンスコード（5.5） ---- */

NAOS_TEST(fenced_code_backtick_and_tilde)
{
    amark_dialect_t *dialect = test_code_dialect();

    test_expect(dialect, LIT("```\n<\n >\n```"), "(document (code_block \"<\\n >\\n\"))");
    test_expect(dialect, LIT("~~~\n<\n >\n~~~"), "(document (code_block \"<\\n >\\n\"))");

    /* 空のフェンスコード */
    test_expect(dialect, LIT("```\n```"), "(document (code_block \"\"))");

    /* 2 個以下はフェンスでない */
    test_expect(dialect, LIT("``\nfoo\n``"), "(document (paragraph (text \"``\\nfoo\\n``\")))");

    /* 字下げ 4 はフェンスでない（インデントコードになる） */
    test_expect(dialect, LIT("    ```\n    aaa\n    ```"), "(document (code_block \"```\\naaa\\n```\\n\"))");

    /* 閉じの後の行は次のブロック */
    test_expect(dialect, LIT("~~~\na\n~~~\nb"), "(document (code_block \"a\\n\") (paragraph (text \"b\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(fenced_code_closing_fence_rules)
{
    amark_dialect_t *dialect = test_code_dialect();

    /* 開きより短い閉じは内容、長い閉じは閉じ */
    test_expect(dialect, LIT("````\naaa\n```\n``````"), "(document (code_block \"aaa\\n```\\n\"))");
    test_expect(dialect, LIT("~~~~\naaa\n~~~\n~~~~~~~\nb"),
                "(document (code_block \"aaa\\n~~~\\n\") (paragraph (text \"b\")))");

    /* 文字の異なるフェンスは閉じない */
    test_expect(dialect, LIT("```\naaa\n~~~\n```"), "(document (code_block \"aaa\\n~~~\\n\"))");
    test_expect(dialect, LIT("~~~\naaa\n```\n~~~"), "(document (code_block \"aaa\\n```\\n\"))");

    /* 閉じの後ろはスペースとタブだけ。他の文字が続けば内容 */
    test_expect(dialect, LIT("```\naaa\n```  \t\nb"), "(document (code_block \"aaa\\n\") (paragraph (text \"b\")))");
    test_expect(dialect, LIT("```\naaa\n``` aaa\n```"), "(document (code_block \"aaa\\n``` aaa\\n\"))");

    /* 閉じの字下げは 3 以下（開きの字下げに関係しない）。4 なら内容 */
    test_expect(dialect, LIT("```\naaa\n   ```\nb"), "(document (code_block \"aaa\\n\") (paragraph (text \"b\")))");
    test_expect(dialect, LIT("   ```\naaa\n  ```"), "(document (code_block \"aaa\\n\"))");
    test_expect(dialect, LIT("```\naaa\n    ```"), "(document (code_block \"aaa\\n    ```\\n\"))");

    /* 閉じの並びの中の空白は閉じにならない */
    test_expect(dialect, LIT("```\naaa\n``` ``"), "(document (code_block \"aaa\\n``` ``\\n\"))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(fenced_code_strips_opening_indent)
{
    amark_dialect_t *dialect = test_code_dialect();

    /* 開きの字下げの分だけ（多くても）除き、少ない行は持つ空白だけを除く */
    test_expect(dialect, LIT(" ```\n aaa\naaa\n```"), "(document (code_block \"aaa\\naaa\\n\"))");
    test_expect(dialect, LIT("  ```\naaa\n  aaa\naaa\n  ```"), "(document (code_block \"aaa\\naaa\\naaa\\n\"))");
    test_expect(dialect, LIT("   ```\n   aaa\n    aaa\n  aaa\n   ```"),
                "(document (code_block \"aaa\\n aaa\\naaa\\n\"))");

    /* 字下げのタブは桁で数えて部分的に消費される */
    test_expect(dialect, LIT("  ```\n\taaa\n```"), "(document (code_block \"  aaa\\n\"))");

    /* 開きの字下げがなければ内容のタブは残る */
    test_expect(dialect, LIT("```\n\tfoo\n```"), "(document (code_block \"\\tfoo\\n\"))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(fenced_code_info_string)
{
    amark_dialect_t *dialect = test_code_dialect();

    /* 前後の空白を除く */
    test_expect(dialect, LIT("```ruby\ndef\n```"), "(document (code_block info=\"ruby\" \"def\\n\"))");
    test_expect(dialect, LIT("~~~~    ruby startline=3 $%@#$  \t\ndef\n~~~~"),
                "(document (code_block info=\"ruby startline=3 $%@#$\" \"def\\n\"))");

    /* エスケープと文字参照を解決する */
    test_expect(dialect, LIT("``` f&ouml;&ouml; \\*\\a &#65; &amp;\nx\n```"),
                "(document (code_block info=\"f\xC3\xB6\xC3\xB6 *\\\\a A &\" \"x\\n\"))");
    test_expect(dialect, LIT("~~~ \\`a\\` &bogus;\n~~~"), "(document (code_block info=\"`a` &bogus;\" \"\"))");

    /* `` ` `` のフェンスの info は `` ` `` を含まない（フェンスにならない）。`~` のフェンスでは含めてよい */
    test_expect(dialect, LIT("``` aa ```\nfoo"), "(document (paragraph (text \"``` aa ```\\nfoo\")))");
    test_expect(dialect, LIT("```a`b\nfoo"), "(document (paragraph (text \"```a`b\\nfoo\")))");
    test_expect(dialect, LIT("~~~ aa ``` ~~~\nfoo\n~~~"), "(document (code_block info=\"aa ``` ~~~\" \"foo\\n\"))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(fenced_code_interrupts_paragraph)
{
    amark_dialect_t *dialect = test_code_dialect();

    test_expect(dialect, LIT("foo\n```\nbar\n```\nbaz"),
                "(document (paragraph (text \"foo\")) (code_block \"bar\\n\") (paragraph (text \"baz\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(fenced_code_keeps_blank_lines_and_runs_to_end_without_closing)
{
    amark_dialect_t *dialect = test_code_dialect();

    /* 内容の空行（空白を含む）はそのまま。閉じがなければ文書の終わりまで */
    test_expect(dialect, LIT("```\n\n  \naaa"), "(document (code_block \"\\n  \\naaa\\n\"))");
    test_expect(dialect, LIT("```"), "(document (code_block \"\"))");
    test_expect(dialect, LIT("`````\n\n```\naaa"), "(document (code_block \"\\n```\\naaa\\n\"))");

    /* 末尾の空行も除かない */
    test_expect(dialect, LIT("```\naaa\n\n\n```"), "(document (code_block \"aaa\\n\\n\\n\"))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(fenced_code_unclosed_in_block_quote)
{
    amark_dialect_t *dialect = test_code_dialect();

    /* 閉じのないフェンスは引用の終わり（`>` のない行）で閉じる。フェンスは遅延継続を受け付けない */
    test_expect(dialect, LIT("> ```\n> aaa\n\nbbb"),
                "(document (block_quote (code_block \"aaa\\n\")) (paragraph (text \"bbb\")))");
    test_expect(dialect, LIT("> ```\naaa"), "(document (block_quote (code_block \"\")) (paragraph (text \"aaa\")))");
    test_expect(dialect, LIT("> ```\n>  a\n> ```\n```"),
                "(document (block_quote (code_block \" a\\n\")) (code_block \"\"))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(fenced_code_does_not_record_blank_lines)
{
    amark_dialect_t *dialect = test_code_dialect();
    const amark_block_syntax_t *list[2];

    list[0] = test_syntax_block(TEST_BLOCK_ITEM);
    list[1] = test_syntax_block(TEST_BLOCK_LIST);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, test_syntax_add_extension(dialect, "user_list", list, 2));

    /* 項目の最後の子のフェンスが空行で終わっても（閉じのないまま項目が閉じても）、空行を記録しないため tight */
    test_expect(dialect, LIT("- ```\n  a\n\n- b"),
                "(document (list bullet tight (item (code_block \"a\\n\\n\")) (item (paragraph (text \"b\")))))");
    amark_dialect_destroy(dialect);
}

/* ---- HTML ブロック（5.6） ---- */

NAOS_TEST(html_block_kind1_ends_at_any_raw_end_tag)
{
    amark_dialect_t *dialect = test_html_dialect();

    /* 終了条件の行まで（空行を含んでよい）。終了の行の後は次のブロック */
    test_expect(dialect, LIT("<pre language=\"haskell\">\n\nimport\n</pre> after\nokay"),
                "(document (html_block \"<pre language=\\\"haskell\\\">\\n\\nimport\\n</pre> after\\n\") "
                "(paragraph (text \"okay\")))");

    /* 開きと異なる種類 1 の閉じタグでも終わり、タグ名は大文字小文字を区別しない */
    test_expect(dialect, LIT("<STYLE\ntype=\"text/css\">\nh1 {}\n</TEXTAREA>\nb"),
                "(document (html_block \"<STYLE\\ntype=\\\"text/css\\\">\\nh1 {}\\n</TEXTAREA>\\n\") "
                "(paragraph (text \"b\")))");

    /* 同じ行で終わる */
    test_expect(dialect, LIT("<script>x</script>\nb"),
                "(document (html_block \"<script>x</script>\\n\") (paragraph (text \"b\")))");

    /* 閉じがなければ文書の終わりまで */
    test_expect(dialect, LIT("<textarea>\n\n*a*"), "(document (html_block \"<textarea>\\n\\n*a*\\n\"))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(html_block_comment_ends_on_same_or_later_line)
{
    amark_dialect_t *dialect = test_html_dialect();

    /* 同じ行で終わるコメント */
    test_expect(dialect, LIT("<!-- a -->\nb"), "(document (html_block \"<!-- a -->\\n\") (paragraph (text \"b\")))");
    test_expect(dialect, LIT("<!-->\nb"), "(document (html_block \"<!-->\\n\") (paragraph (text \"b\")))");

    /* 空行を含み、`-->` を含む行で終わる（後ろの文字も内容） */
    test_expect(dialect, LIT("<!-- a\n\nb -->c\nd"),
                "(document (html_block \"<!-- a\\n\\nb -->c\\n\") (paragraph (text \"d\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(html_block_kinds3_to_5)
{
    amark_dialect_t *dialect = test_html_dialect();

    /* 種類 3: 処理命令は `?>` まで */
    test_expect(dialect, LIT("<?php\n\n  echo '>';\n\n?>\nb"),
                "(document (html_block \"<?php\\n\\n  echo '>';\\n\\n?>\\n\") (paragraph (text \"b\")))");

    /* 種類 4: 宣言は `>` まで */
    test_expect(dialect, LIT("<!DOCTYPE html>\nb"),
                "(document (html_block \"<!DOCTYPE html>\\n\") (paragraph (text \"b\")))");
    test_expect(dialect, LIT("<!X\n\ny>\nb"), "(document (html_block \"<!X\\n\\ny>\\n\") (paragraph (text \"b\")))");

    /* 種類 5: CDATA は `]]>` まで */
    test_expect(dialect, LIT("<![CDATA[\n>\n\n]]>\nb"),
                "(document (html_block \"<![CDATA[\\n>\\n\\n]]>\\n\") (paragraph (text \"b\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(html_block_kind6_ends_at_blank_line)
{
    amark_dialect_t *dialect = test_html_dialect();

    /* 空行で終わり、内容の記法は解釈しない */
    test_expect(dialect, LIT("<div>\n*a*\n\n*b*"),
                "(document (html_block \"<div>\\n*a*\\n\") (paragraph (text \"*b*\")))");

    /* 閉じタグ、`>` のない開き、`/>` でも始まる。終わりのタグがあっても空行まで続く */
    test_expect(dialect, LIT("</div>\n*foo*"), "(document (html_block \"</div>\\n*foo*\\n\"))");
    test_expect(dialect, LIT("<div id=\"foo\"\n  class=\"bar\">\n</div>"),
                "(document (html_block \"<div id=\\\"foo\\\"\\n  class=\\\"bar\\\">\\n</div>\\n\"))");
    test_expect(dialect, LIT("<table><tr><td>\n</td></tr></table>\n\nb"),
                "(document (html_block \"<table><tr><td>\\n</td></tr></table>\\n\") (paragraph (text \"b\")))");

    /* 段落を中断する */
    test_expect(dialect, LIT("Foo\n<div>\nbar"),
                "(document (paragraph (text \"Foo\")) (html_block \"<div>\\nbar\\n\"))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(html_block_kind7_does_not_interrupt_paragraph)
{
    amark_dialect_t *dialect = test_html_dialect();

    /* 行全体が 1 つの完全なタグで、空行で終わる */
    test_expect(dialect, LIT("<a href=\"foo\">\n*bar*\n</a>\n\nb"),
                "(document (html_block \"<a href=\\\"foo\\\">\\n*bar*\\n</a>\\n\") (paragraph (text \"b\")))");
    test_expect(dialect, LIT("</ins>\n*bar*"), "(document (html_block \"</ins>\\n*bar*\\n\"))");

    /* タグの後に他の文字が続けば種類 7 でない */
    test_expect(dialect, LIT("<a href=\"foo\"> x"), "(document (paragraph (text \"<a href=\\\"foo\\\"> x\")))");

    /* 段落の後の種類 7 の行は段落の続き。空行の後なら始まる */
    test_expect(dialect, LIT("Foo\n<a href=\"bar\">\nbaz"),
                "(document (paragraph (text \"Foo\\n<a href=\\\"bar\\\">\\nbaz\")))");
    test_expect(dialect, LIT("Foo\n\n<a href=\"bar\">\nbaz"),
                "(document (paragraph (text \"Foo\")) (html_block \"<a href=\\\"bar\\\">\\nbaz\\n\"))");

    /* 遅延継続の位置（`>` のない行）の種類 7 の行も段落の続き。種類 6 は遅延継続の段落も中断する */
    test_expect(dialect, LIT("> a\n<span>"), "(document (block_quote (paragraph (text \"a\\n<span>\"))))");
    test_expect(dialect, LIT("> a\n<div>"),
                "(document (block_quote (paragraph (text \"a\"))) (html_block \"<div>\\n\"))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(html_block_keeps_whole_line_as_content)
{
    amark_dialect_t *dialect = test_html_dialect();

    /* 位置を進めないため、先頭の空白も内容に残る */
    test_expect(dialect, LIT("  <!-- foo -->\n\n   <div>\n  x"),
                "(document (html_block \"  <!-- foo -->\\n\") (html_block \"   <div>\\n  x\\n\"))");

    /* 字下げ 4 では始まらない */
    test_expect(dialect, LIT("    <div>"), "(document (paragraph (text \"<div>\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(html_block_in_block_quote)
{
    amark_dialect_t *dialect = test_html_dialect();

    /* 引用の記号の後から内容になる。遅延継続を受け付けない */
    test_expect(dialect, LIT("> <div>\n> a\nb"),
                "(document (block_quote (html_block \"<div>\\na\\n\")) (paragraph (text \"b\")))");

    /* 引用の中の空行で種類 6 が終わる */
    test_expect(dialect, LIT("> <div>\n>\n> a"),
                "(document (block_quote (html_block \"<div>\\n\") (paragraph (text \"a\"))))");

    /* 種類 1〜5 も引用が閉じれば閉じる */
    test_expect(dialect, LIT("> <!--\n> a\nb -->"),
                "(document (block_quote (html_block \"<!--\\na\\n\")) (paragraph (text \"b -->\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(html_block_removed_dialect_makes_div_paragraph_text)
{
    amark_dialect_t *dialect = test_quote_dialect();

    /* HTML ブロックの規則がない方言では、`<div>` の行は段落のテキスト */
    test_expect(dialect, LIT("<div>\n*a*\n\nb"),
                "(document (paragraph (text \"<div>\\n*a*\")) (paragraph (text \"b\")))");
    amark_dialect_destroy(dialect);
}

/* ---- リンク参照定義（1.3、5.7、5.8） ---- */

/* 後処理が定義テーブルから引く正規化ラベル（NULL で終わる） */
static const char *const *test_definition_keys;

/* 後処理が引いた結果（"鍵=url|title;" または "鍵=none;" の連結。NUL 終端） */
static char test_definition_record[512];

/* test_definition_record に s を追記する（入りきらない分は捨てる） */
static void test_definition_append(const char *s, size_t len)
{
    size_t used = strlen(test_definition_record);
    size_t room = sizeof(test_definition_record) - 1u - used;

    if (len > room)
    {
        len = room;
    }

    memcpy(test_definition_record + used, s, len);
    test_definition_record[used + len] = '\0';
}

/* 定義テーブルの名前空間 AMARK_SYNTAX_LINK_SPACE から test_definition_keys の各鍵を引いて記録する後処理 */
static amark_error_t test_definition_postprocess(amark_node_t *doc, amark_definition_table_t *definitions, void *state,
                                                 void *user_data)
{
    static const amark_slice_t space = {AMARK_SYNTAX_LINK_SPACE, sizeof(AMARK_SYNTAX_LINK_SPACE) - 1};
    size_t i;

    (void)doc;
    (void)state;
    (void)user_data;

    for (i = 0; (test_definition_keys != NULL) && (test_definition_keys[i] != NULL); i++)
    {
        const char *key = test_definition_keys[i];
        const amark_syntax_link_definition_t *def = (const amark_syntax_link_definition_t *)amark_definition_table_find(
            definitions, space, amark_slice_make(key, strlen(key)));

        test_definition_append(key, strlen(key));
        test_definition_append(LIT("="));
        if (def == NULL)
        {
            test_definition_append(LIT("none;"));
            continue;
        }

        /* 文字列は NUL 終端で、長さと一致する */
        NAOS_CHECK_UINT_EQ(def->url_len, strlen(def->url));
        NAOS_CHECK_UINT_EQ(def->title_len, strlen(def->title));
        test_definition_append(def->url, def->url_len);
        test_definition_append(LIT("|"));
        test_definition_append(def->title, def->title_len);
        test_definition_append(LIT(";"));
    }

    return AMARK_OK;
}

static const amark_postprocessor_t test_definition_postprocessor = {
    {"test_definitions", sizeof("test_definitions") - 1}, /* name */
    100,                                                  /* priority */
    test_definition_postprocess,                          /* process */
    NULL                                                  /* user_data */
};

static const amark_postprocessor_t *const test_definition_postprocessors[] = {&test_definition_postprocessor};

static const amark_extension_desc_t test_definition_desc = {
    {"test_definitions", sizeof("test_definitions") - 1}, /* name */
    NULL,                                                 /* node_kinds */
    0,                                                    /* node_kind_count */
    NULL,                                                 /* block_syntaxes */
    0,                                                    /* block_syntax_count */
    NULL,                                                 /* inline_syntaxes */
    0,                                                    /* inline_syntax_count */
    NULL,                                                 /* paragraph_processors */
    0,                                                    /* paragraph_processor_count */
    test_definition_postprocessors,                       /* postprocessors */
    1,                                                    /* postprocessor_count */
    NULL,                                                 /* state_create */
    NULL,                                                 /* state_destroy */
    NULL                                                  /* user_data */
};

/* 規則の生成関数 creates[0, count) の拡張と、定義テーブルを引く後処理の拡張を持つ方言を作る */
static amark_dialect_t *test_definition_dialect(const test_rule_create_fn_t *creates, size_t count)
{
    amark_dialect_t *dialect = test_block_dialect(creates, count);
    amark_extension_t *ext = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_extension_create(&test_definition_desc, &ext));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, ext));

    return dialect;
}

/* リンク参照定義、ブロック引用、Setext 見出し、区切り線の規則と後処理の方言 */
static amark_dialect_t *test_reference_dialect(void)
{
    static const test_rule_create_fn_t creates[] = {amark_syntax_link_reference_definition_create,
                                                    amark_syntax_block_quote_create, amark_syntax_setext_heading_create,
                                                    amark_syntax_thematic_break_create};

    return test_definition_dialect(creates, sizeof(creates) / sizeof(creates[0]));
}

/* test_expect に加え、鍵 keys を後処理で引いた記録が record と一致することを確かめる */
static void test_expect_definitions(amark_dialect_t *dialect, const char *data, size_t len, const char *expected,
                                    const char *const *keys, const char *record)
{
    test_definition_keys = keys;
    test_definition_record[0] = '\0';
    test_expect(dialect, data, len, expected);
    NAOS_CHECK_STR_EQ(record, test_definition_record);
    test_definition_keys = NULL;
}

NAOS_TEST(link_reference_definition_registers_resolved_destination_and_title)
{
    static const char *const keys[] = {"foo bar", "a", NULL};
    amark_dialect_t *dialect = test_reference_dialect();

    /* 鍵は正規化したラベル、宛先と title はエスケープと文字参照を解決したもの */
    test_expect_definitions(dialect, LIT("[Foo   BAR]: /u\\*rl&amp;x \"t\\\"i&amp;tle\""), "(document)", keys,
                            "foo bar=/u*rl&x|t\"i&tle;a=none;");

    /* 山括弧の宛先（スペースを含めてよい）、行末をまたぐラベルの後の空白、title の 3 つの形 */
    test_expect_definitions(dialect, LIT("[foo\nbar]:\n<my url>\n(the title)"), "(document)", keys,
                            "foo bar=my url|the title;a=none;");
    test_expect_definitions(dialect, LIT("[a]: <>"), "(document)", keys, "foo bar=none;a=|;");
    test_expect_definitions(dialect, LIT("[a]: /x 't'  \t"), "(document)", keys, "foo bar=none;a=/x|t;");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(link_reference_definition_multi_line_title)
{
    static const char *const keys[] = {"foo", NULL};
    amark_dialect_t *dialect = test_reference_dialect();

    /* title は行末を含んでよく、消費した行数だけ段落の行が除かれる */
    test_expect_definitions(dialect, LIT("[foo]: /url '\ntitle\nline1\nline2\n'\nbar"),
                            "(document (paragraph (text \"bar\")))", keys, "foo=/url|\ntitle\nline1\nline2\n;");

    /* 空行を含む title は成立せず、title の行が段落に残る（宛先は行末で終わるため定義は成立する） */
    test_expect_definitions(dialect, LIT("[foo]: /url\n'title\n\nwith blank line'"),
                            "(document (paragraph (text \"'title\")) (paragraph (text \"with blank line'\")))", keys,
                            "foo=/url|;");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(link_reference_definition_title_failure_keeps_definition)
{
    static const char *const keys[] = {"foo", NULL};
    amark_dialect_t *dialect = test_reference_dialect();

    /* 次の行の title の後に文字が続けば title は不成立だが、宛先が行末で終わるので title なしで成立する */
    test_expect_definitions(dialect, LIT("[foo]: /url\n\"title\" ok"),
                            "(document (paragraph (text \"\\\"title\\\" ok\")))", keys, "foo=/url|;");

    /* 閉じのない title も同じ */
    test_expect_definitions(dialect, LIT("[foo]: /url\n(title"), "(document (paragraph (text \"(title\")))", keys,
                            "foo=/url|;");

    /* 宛先と同じ行の title が不成立なら、宛先が行末で終わらないので定義は成立しない */
    test_expect_definitions(dialect, LIT("[foo]: /url \"title\" ok"),
                            "(document (paragraph (text \"[foo]: /url \\\"title\\\" ok\")))", keys, "foo=none;");

    /* title は宛先と空白で隔てられていなければならない */
    test_expect_definitions(dialect, LIT("[foo]: <bar>(baz)"), "(document (paragraph (text \"[foo]: <bar>(baz)\")))",
                            keys, "foo=none;");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(link_reference_definition_rejects_invalid_forms)
{
    static const char *const keys[] = {"foo", NULL};
    amark_dialect_t *dialect = test_reference_dialect();

    /* 宛先がない、空のラベル、空白だけのラベル、`:` がない、ラベルの中の括弧 */
    test_expect_definitions(dialect, LIT("[foo]:\n\n[foo]"),
                            "(document (paragraph (text \"[foo]:\")) (paragraph (text \"[foo]\")))", keys, "foo=none;");
    test_expect_definitions(dialect, LIT("[]: /u"), "(document (paragraph (text \"[]: /u\")))", keys, "foo=none;");
    test_expect_definitions(dialect, LIT("[ \t]: /u"), "(document (paragraph (text \"[ \\t]: /u\")))", keys,
                            "foo=none;");
    test_expect_definitions(dialect, LIT("[foo] /u"), "(document (paragraph (text \"[foo] /u\")))", keys, "foo=none;");
    test_expect_definitions(dialect, LIT("[f[o]o]: /u"), "(document (paragraph (text \"[f[o]o]: /u\")))", keys,
                            "foo=none;");

    /* 段落の途中の定義は成立しない */
    test_expect_definitions(dialect, LIT("bar\n[foo]: /u"), "(document (paragraph (text \"bar\\n[foo]: /u\")))", keys,
                            "foo=none;");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(link_reference_definition_label_length_limit)
{
    amark_dialect_t *dialect = test_reference_dialect();
    char input[1100];
    size_t i;

    /* 内容が 999 文字のラベルは成立する */
    input[0] = '[';
    for (i = 1; i <= 999; i++)
    {
        input[i] = 'x';
    }

    memcpy(input + 1000, "]: /u", 5);
    test_expect(dialect, input, 1005, "(document)");

    /* 1000 文字は成立しない（要件 5.8） */
    input[0] = '[';
    for (i = 1; i <= 1000; i++)
    {
        input[i] = 'x';
    }

    memcpy(input + 1001, "]: /u", 5);
    {
        static const char prefix[] = "(document (paragraph (text \"[xxx";
        amark_node_t *doc = NULL;
        char *dump;

        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(dialect, input, 1006, NULL, &doc));
        dump = test_tree_dump_create(doc);
        NAOS_REQUIRE_NOT_NULL(dump);
        NAOS_CHECK_INT_EQ(0, strncmp(prefix, dump, sizeof(prefix) - 1));
        test_tree_dump_free(dump);
        amark_node_destroy(doc);
    }

    amark_dialect_destroy(dialect);
}

NAOS_TEST(link_reference_definition_duplicate_keeps_first)
{
    static const char *const keys[] = {"foo", NULL};
    amark_dialect_t *dialect = test_reference_dialect();

    /* 同じ正規化ラベルの定義は最初が優先され、後の定義の行も段落に残らない */
    test_expect_definitions(dialect, LIT("[foo]: /first \"one\"\n[FOO]: /second \"two\"\n\n> [Foo]: /third"),
                            "(document (block_quote))", keys, "foo=/first|one;");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(link_reference_definition_only_paragraph_leaves_nothing)
{
    static const char *const keys[] = {"a", "b", "c", NULL};
    amark_dialect_t *dialect = test_reference_dialect();

    /* 連続する定義はすべて消費され、定義だけの段落は残らない */
    test_expect_definitions(dialect, LIT("[a]: /x\n[b]: /y 'y'\n[c]:\n/z\n\nd"), "(document (paragraph (text \"d\")))",
                            keys, "a=/x|;b=/y|y;c=/z|;");

    /* 定義の後の行は段落として残る */
    test_expect_definitions(dialect, LIT("[a]: /x\nfoo\nbar"), "(document (paragraph (text \"foo\\nbar\")))", keys,
                            "a=/x|;b=none;c=none;");

    /* ブロック引用の中の定義は、空の引用を残す */
    test_expect_definitions(dialect, LIT("> [a]: /x\n\nb"), "(document (block_quote) (paragraph (text \"b\")))", keys,
                            "a=/x|;b=none;c=none;");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(link_reference_definition_then_setext_underline)
{
    static const char *const keys[] = {"foo", NULL};
    amark_dialect_t *dialect = test_reference_dialect();

    /* 定義だけの段落の後の `===` は段落、`---` は区切り線になる（見出しにならない） */
    test_expect_definitions(dialect, LIT("[foo]: /url\n==="), "(document (paragraph (text \"===\")))", keys,
                            "foo=/url|;");
    test_expect_definitions(dialect, LIT("[foo]: /url\n---"), "(document (thematic_break))", keys, "foo=/url|;");

    /* 定義の後に残った行は見出しになる */
    test_expect_definitions(dialect, LIT("[foo]: /url\nbar\n==="), "(document (heading level=1 (text \"bar\")))", keys,
                            "foo=/url|;");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(link_reference_definition_allocation_failure)
{
    static const char input[] = "[Foo]: /u\\*rl 't&amp;itle'\n[bar]:\n<x y>\n[foo]: /dup\n\nz";
    amark_dialect_t *dialect = test_reference_dialect();
    size_t successes;
    bool succeeded = false;

    /* 確保の失敗は解析の失敗になり、定義の値と一時バッファを残さない（後片付けで生存ブロックがないこと） */
    for (successes = 0; (successes < 4096u) && !succeeded; successes++)
    {
        amark_node_t *doc = NULL;
        amark_error_t error;

        test_allocator_fail_after(successes);
        error = amark_parser_parse(dialect, input, sizeof(input) - 1, NULL, &doc);
        test_allocator_never_fail();
        if (error == AMARK_OK)
        {
            succeeded = true;
            amark_node_destroy(doc);
        }
        else
        {
            NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, error);
            NAOS_CHECK_NULL(doc);
        }
    }

    NAOS_CHECK_TRUE(succeeded);
    amark_dialect_destroy(dialect);
}

NAOS_TEST(link_reference_definition_removed_dialect_makes_paragraph)
{
    static const char *const keys[] = {"foo", NULL};
    static const test_rule_create_fn_t creates[] = {amark_syntax_block_quote_create};
    amark_dialect_t *dialect = test_definition_dialect(creates, sizeof(creates) / sizeof(creates[0]));

    /* リンク参照定義の規則がない方言では、定義の行は段落のテキストで、定義テーブルに何も登録されない */
    test_expect_definitions(dialect, LIT("[foo]: /url \"title\""),
                            "(document (paragraph (text \"[foo]: /url \\\"title\\\"\")))", keys, "foo=none;");
    amark_dialect_destroy(dialect);
}

/* ---- リストとリスト項目（4.2〜4.7） ---- */

/* リスト、ブロック引用、区切り線、インデントコードの規則だけの方言 */
static amark_dialect_t *test_list_dialect(void)
{
    static const test_rule_create_fn_t creates[] = {amark_syntax_block_quote_create, amark_syntax_thematic_break_create,
                                                    amark_syntax_indented_code_create, amark_syntax_list_create};

    return test_block_dialect(creates, sizeof(creates) / sizeof(creates[0]));
}

NAOS_TEST(list_bullet_and_ordered_items)
{
    amark_dialect_t *dialect = test_list_dialect();

    test_expect(dialect, LIT("- a\n- b"),
                "(document (list bullet tight (item (paragraph (text \"a\"))) (item (paragraph (text \"b\")))))");
    test_expect(dialect, LIT("1. a\n2. b"),
                "(document (list ordered start=1 tight (item (paragraph (text \"a\"))) "
                "(item (paragraph (text \"b\")))))");

    /* 開始番号は最初の項目の番号（`)` の区切り文字、先頭の 0） */
    test_expect(dialect, LIT("3) a\n1) b"),
                "(document (list ordered start=3 tight (item (paragraph (text \"a\"))) "
                "(item (paragraph (text \"b\")))))");
    test_expect(dialect, LIT("007. a"), "(document (list ordered start=7 tight (item (paragraph (text \"a\")))))");

    /* 字下げ 3 までの記号、記号の後に空白のない行と字下げ 4 は項目でない */
    test_expect(dialect, LIT("   - a"), "(document (list bullet tight (item (paragraph (text \"a\")))))");
    test_expect(dialect, LIT("-a\n1.b"), "(document (paragraph (text \"-a\\n1.b\")))");
    test_expect(dialect, LIT("    - a"), "(document (code_block \"- a\\n\"))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(list_splits_on_marker_or_delimiter_change)
{
    amark_dialect_t *dialect = test_list_dialect();

    /* 箇条書きの文字の変化（要件 4.3） */
    test_expect(dialect, LIT("- a\n+ b\n* c"),
                "(document (list bullet tight (item (paragraph (text \"a\")))) "
                "(list bullet tight (item (paragraph (text \"b\")))) "
                "(list bullet tight (item (paragraph (text \"c\")))))");

    /* 番号付きの区切り文字の変化 */
    test_expect(dialect, LIT("1. a\n2) b"),
                "(document (list ordered start=1 tight (item (paragraph (text \"a\")))) "
                "(list ordered start=2 tight (item (paragraph (text \"b\")))))");

    /* 箇条書きと番号付きの間 */
    test_expect(dialect, LIT("- a\n1. b"),
                "(document (list bullet tight (item (paragraph (text \"a\")))) "
                "(list ordered start=1 tight (item (paragraph (text \"b\")))))");

    /* 入れ子の項目の中で記号が変われば、内側のリストだけが分かれる */
    test_expect(dialect, LIT("- a\n  - b\n  + c"),
                "(document (list bullet tight (item (paragraph (text \"a\")) "
                "(list bullet tight (item (paragraph (text \"b\")))) "
                "(list bullet tight (item (paragraph (text \"c\")))))))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(list_ordered_number_has_at_most_nine_digits)
{
    amark_dialect_t *dialect = test_list_dialect();

    test_expect(dialect, LIT("123456789. a"),
                "(document (list ordered start=123456789 tight (item (paragraph (text \"a\")))))");
    test_expect(dialect, LIT("1234567890. a"), "(document (paragraph (text \"1234567890. a\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(list_item_interrupting_paragraph)
{
    amark_dialect_t *dialect = test_list_dialect();

    /* 内容のある項目と番号 1 の項目は段落を中断する */
    test_expect(dialect, LIT("a\n- b"),
                "(document (paragraph (text \"a\")) (list bullet tight (item (paragraph (text \"b\")))))");
    test_expect(dialect, LIT("a\n1. b"),
                "(document (paragraph (text \"a\")) (list ordered start=1 tight (item (paragraph (text \"b\")))))");

    /* 空の項目と番号 2 の項目は段落を中断しない（要件 4.4） */
    test_expect(dialect, LIT("a\n-"), "(document (paragraph (text \"a\\n-\")))");
    test_expect(dialect, LIT("a\n-   \nb"), "(document (paragraph (text \"a\\n-   \\nb\")))");
    test_expect(dialect, LIT("a\n2. b"), "(document (paragraph (text \"a\\n2. b\")))");

    /* 段落を中断しない位置の空の項目と番号 2 の項目は開始する */
    test_expect(dialect, LIT("-\n2. b"),
                "(document (list bullet tight (item)) (list ordered start=2 tight (item (paragraph (text \"b\")))))");

    /* 項目の中の段落でも同じ（番号 2 は段落の続き） */
    test_expect(dialect, LIT("- a\n  2. b"), "(document (list bullet tight (item (paragraph (text \"a\\n2. b\")))))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(list_item_content_column)
{
    amark_dialect_t *dialect = test_list_dialect();

    /* 記号の後の空白が 1〜4 桁なら内容の桁は記号の幅 + 空白の桁 */
    test_expect(dialect, LIT("-    a\n     b"), "(document (list bullet tight (item (paragraph (text \"a\\nb\")))))");
    test_expect(dialect, LIT("10.  a\n\n     b"),
                "(document (list ordered start=10 loose (item (paragraph (text \"a\")) (paragraph (text \"b\")))))");

    /* 内容の桁に満たない行は項目に続かない */
    test_expect(dialect, LIT("-    a\n\n    b"),
                "(document (list bullet tight (item (paragraph (text \"a\")))) (code_block \"b\\n\"))");

    /* 5 桁以上の空白なら内容の桁は記号の幅 + 1 で、残りの 4 桁はインデントコード（要件 4.2） */
    test_expect(dialect, LIT("-     a\n\n  b"),
                "(document (list bullet loose (item (code_block \"a\\n\") (paragraph (text \"b\")))))");
    test_expect(dialect, LIT("1.      a"), "(document (list ordered start=1 tight (item (code_block \" a\\n\"))))");

    /* タブの後の内容（記号の後の 1 桁をタブから読み、残りは内容の空白） */
    test_expect(dialect, LIT("-\ta"), "(document (list bullet tight (item (paragraph (text \"a\")))))");
    test_expect(dialect, LIT("-\t\ta"), "(document (list bullet tight (item (code_block \"  a\\n\"))))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(list_item_starting_with_blank_line)
{
    amark_dialect_t *dialect = test_list_dialect();

    /* 空行で始まる項目は、次の行が内容の桁（記号の幅 + 1）以上の字下げなら続く */
    test_expect(dialect, LIT("-\n  a\n-   \n  b"),
                "(document (list bullet tight (item (paragraph (text \"a\"))) (item (paragraph (text \"b\")))))");

    /* 項目は高々 1 つの空行で始まれる: 子のない項目は空行で終わる */
    test_expect(dialect, LIT("-\n\n  a"), "(document (list bullet tight (item)) (paragraph (text \"a\")))");

    /* 子がなくこの行で開いた項目は空行を記録しないため、空の項目を含むリストは tight */
    test_expect(dialect, LIT("- a\n-\n- b"),
                "(document (list bullet tight (item (paragraph (text \"a\"))) (item) "
                "(item (paragraph (text \"b\")))))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(list_continuation_and_lazy_lines)
{
    amark_dialect_t *dialect = test_list_dialect();

    /* 内容の桁に満たない行は遅延継続行として段落に続く（要件 4.7） */
    test_expect(dialect, LIT("- a\nb"), "(document (list bullet tight (item (paragraph (text \"a\\nb\")))))");

    /* 段落でない行は項目を閉じ、リストも閉じる */
    test_expect(dialect, LIT("- a\n***"),
                "(document (list bullet tight (item (paragraph (text \"a\")))) (thematic_break))");

    /* 空行の後の字下げのない行はリストの外 */
    test_expect(dialect, LIT("- a\n\nb"),
                "(document (list bullet tight (item (paragraph (text \"a\")))) "
                "(paragraph (text \"b\")))");

    /* 区切り線は項目より優先される */
    test_expect(dialect, LIT("* * *"), "(document (thematic_break))");

    /* ブロック引用の中のリスト */
    test_expect(dialect, LIT("> 1. a\n>    b\n> 2. c"),
                "(document (block_quote (list ordered start=1 tight (item (paragraph (text \"a\\nb\"))) "
                "(item (paragraph (text \"c\"))))))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(list_loose_by_blank_lines)
{
    amark_dialect_t *dialect = test_list_dialect();

    /* 項目の間の空行（要件 4.5） */
    test_expect(dialect, LIT("- a\n\n- b"),
                "(document (list bullet loose (item (paragraph (text \"a\"))) (item (paragraph (text \"b\")))))");

    /* 項目の直接の子の間の空行 */
    test_expect(dialect, LIT("- a\n\n  b"),
                "(document (list bullet loose (item (paragraph (text \"a\")) (paragraph (text \"b\")))))");

    /* 末尾の空行は loose にしない */
    test_expect(dialect, LIT("- a\n- b\n\n"),
                "(document (list bullet tight (item (paragraph (text \"a\"))) (item (paragraph (text \"b\")))))");

    /* 入れ子のリストの末尾の空行は、外側の次の項目との間の空行として数える */
    test_expect(dialect, LIT("- a\n  - b\n\n- c"),
                "(document (list bullet loose (item (paragraph (text \"a\")) "
                "(list bullet tight (item (paragraph (text \"b\"))))) (item (paragraph (text \"c\")))))");

    /*
     * C2（parser-core の契約: 継続判定と開始判定の後の行の残りがスペースとタブだけの行は空行。Implementation
     * Note 1.3、設計の Cross-Spec Change Note）の確認: `>` の後が空白だけの行は空行として項目に記録され、
     * 引用の中のリストは loose になる
     */
    test_expect(dialect, LIT("> - a\n>\n> - b"),
                "(document (block_quote (list bullet loose (item (paragraph (text \"a\"))) "
                "(item (paragraph (text \"b\"))))))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(list_nested_tight)
{
    amark_dialect_t *dialect = test_list_dialect();

    test_expect(dialect, LIT("- a\n  - b\n    - c\n- d"),
                "(document (list bullet tight (item (paragraph (text \"a\")) "
                "(list bullet tight (item (paragraph (text \"b\")) "
                "(list bullet tight (item (paragraph (text \"c\"))))))) (item (paragraph (text \"d\")))))");

    /* 内側のリストの子の間の空行は内側だけを loose にする */
    test_expect(dialect, LIT("- a\n  - b\n\n    c\n- d"),
                "(document (list bullet tight (item (paragraph (text \"a\")) "
                "(list bullet loose (item (paragraph (text \"b\")) (paragraph (text \"c\"))))) "
                "(item (paragraph (text \"d\")))))");

    /* 番号付きの項目の中の箇条書き */
    test_expect(dialect, LIT("1. a\n   - b\n2. c"),
                "(document (list ordered start=1 tight (item (paragraph (text \"a\")) "
                "(list bullet tight (item (paragraph (text \"b\"))))) (item (paragraph (text \"c\")))))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(list_allocation_failure)
{
    static const char input[] = "- a\n  1. b\n\n  2) c\n+ d\n> - e\n>\n> - f";
    amark_dialect_t *dialect = test_list_dialect();
    size_t successes;
    bool succeeded = false;

    /* 確保の失敗は解析の失敗になり、項目の状態とリストの記録を残さない（後片付けで生存ブロックがないこと） */
    for (successes = 0; (successes < 4096u) && !succeeded; successes++)
    {
        amark_node_t *doc = NULL;
        amark_error_t error;

        test_allocator_fail_after(successes);
        error = amark_parser_parse(dialect, input, sizeof(input) - 1, NULL, &doc);
        test_allocator_never_fail();
        if (error == AMARK_OK)
        {
            succeeded = true;
            amark_node_destroy(doc);
        }
        else
        {
            NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, error);
            NAOS_CHECK_NULL(doc);
        }
    }

    NAOS_CHECK_TRUE(succeeded);
    amark_dialect_destroy(dialect);
}

NAOS_TEST(list_removed_dialect_makes_paragraph)
{
    static const test_rule_create_fn_t creates[] = {amark_syntax_block_quote_create};
    amark_dialect_t *dialect = test_block_dialect(creates, sizeof(creates) / sizeof(creates[0]));

    /* リストの規則がない方言では、項目の行は段落のテキスト */
    test_expect(dialect, LIT("- a\n1. b"), "(document (paragraph (text \"- a\\n1. b\")))");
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
    NAOS_ADD_TEST(block_quote_does_not_record_blank_lines),
    NAOS_ADD_TEST(thematic_break_accepts_three_or_more_same_chars),
    NAOS_ADD_TEST(thematic_break_rejects_other_lines),
    NAOS_ADD_TEST(thematic_break_interrupts_paragraph),
    NAOS_ADD_TEST(thematic_break_inside_block_quote),
    NAOS_ADD_TEST(thematic_break_memo_does_not_hide_breaks),
    NAOS_ADD_TEST(atx_heading_levels_one_to_six),
    NAOS_ADD_TEST(atx_heading_requires_space_after_marker),
    NAOS_ADD_TEST(atx_heading_strips_surrounding_whitespace),
    NAOS_ADD_TEST(atx_heading_removes_closing_sequence),
    NAOS_ADD_TEST(atx_heading_may_be_empty),
    NAOS_ADD_TEST(atx_heading_interrupts_paragraph_and_ends_at_line),
    NAOS_ADD_TEST(setext_heading_levels_by_underline_char),
    NAOS_ADD_TEST(setext_heading_takes_all_paragraph_lines),
    NAOS_ADD_TEST(setext_heading_strips_trailing_whitespace),
    NAOS_ADD_TEST(setext_heading_underline_indent_and_trailing_space),
    NAOS_ADD_TEST(setext_heading_takes_precedence_over_thematic_break),
    NAOS_ADD_TEST(setext_heading_without_paragraph_is_text),
    NAOS_ADD_TEST(setext_heading_underline_at_lazy_position_is_thematic_break),
    NAOS_ADD_TEST(setext_heading_takes_lines_left_by_paragraph_processor),
    NAOS_ADD_TEST(indented_code_strips_four_columns),
    NAOS_ADD_TEST(indented_code_indent_with_tabs),
    NAOS_ADD_TEST(indented_code_partial_tab_after_block_quote_marker),
    NAOS_ADD_TEST(indented_code_does_not_interrupt_paragraph),
    NAOS_ADD_TEST(indented_code_keeps_inner_blank_lines),
    NAOS_ADD_TEST(indented_code_strips_trailing_blank_lines),
    NAOS_ADD_TEST(fenced_code_backtick_and_tilde),
    NAOS_ADD_TEST(fenced_code_closing_fence_rules),
    NAOS_ADD_TEST(fenced_code_strips_opening_indent),
    NAOS_ADD_TEST(fenced_code_info_string),
    NAOS_ADD_TEST(fenced_code_interrupts_paragraph),
    NAOS_ADD_TEST(fenced_code_keeps_blank_lines_and_runs_to_end_without_closing),
    NAOS_ADD_TEST(fenced_code_unclosed_in_block_quote),
    NAOS_ADD_TEST(fenced_code_does_not_record_blank_lines),
    NAOS_ADD_TEST(html_block_kind1_ends_at_any_raw_end_tag),
    NAOS_ADD_TEST(html_block_comment_ends_on_same_or_later_line),
    NAOS_ADD_TEST(html_block_kinds3_to_5),
    NAOS_ADD_TEST(html_block_kind6_ends_at_blank_line),
    NAOS_ADD_TEST(html_block_kind7_does_not_interrupt_paragraph),
    NAOS_ADD_TEST(html_block_keeps_whole_line_as_content),
    NAOS_ADD_TEST(html_block_in_block_quote),
    NAOS_ADD_TEST(html_block_removed_dialect_makes_div_paragraph_text),
    NAOS_ADD_TEST(link_reference_definition_registers_resolved_destination_and_title),
    NAOS_ADD_TEST(link_reference_definition_multi_line_title),
    NAOS_ADD_TEST(link_reference_definition_title_failure_keeps_definition),
    NAOS_ADD_TEST(link_reference_definition_rejects_invalid_forms),
    NAOS_ADD_TEST(link_reference_definition_label_length_limit),
    NAOS_ADD_TEST(link_reference_definition_duplicate_keeps_first),
    NAOS_ADD_TEST(link_reference_definition_only_paragraph_leaves_nothing),
    NAOS_ADD_TEST(link_reference_definition_then_setext_underline),
    NAOS_ADD_TEST(link_reference_definition_allocation_failure),
    NAOS_ADD_TEST(link_reference_definition_removed_dialect_makes_paragraph),
    NAOS_ADD_TEST(list_bullet_and_ordered_items),
    NAOS_ADD_TEST(list_splits_on_marker_or_delimiter_change),
    NAOS_ADD_TEST(list_ordered_number_has_at_most_nine_digits),
    NAOS_ADD_TEST(list_item_interrupting_paragraph),
    NAOS_ADD_TEST(list_item_content_column),
    NAOS_ADD_TEST(list_item_starting_with_blank_line),
    NAOS_ADD_TEST(list_continuation_and_lazy_lines),
    NAOS_ADD_TEST(list_loose_by_blank_lines),
    NAOS_ADD_TEST(list_nested_tight),
    NAOS_ADD_TEST(list_allocation_failure),
    NAOS_ADD_TEST(list_removed_dialect_makes_paragraph)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(block)
)
/* clang-format on */
