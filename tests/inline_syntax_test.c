/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * インライン構文の呼び出しと文脈のテスト。テスト用のインライン構文（support/test_syntax.h のコードスパン
 * 相当、改行相当、同じトリガーを持つ 2 つの構文、進まない構文、観測用の probe など）を方言に入れて解析し、
 * 木のダンプと構文が書く記録を期待値と比べる。インライン対象の文書順の処理（セルを含む）、対象ごとの
 * 逐次の完了と解析中のブロックの問い合わせ、同じトリガーの優先順位、未処理とトリガーでない文字の
 * テキスト化、進まない処理の取り消し、文脈の値と末尾のスペースの除去、保留テキストの確定の時点、
 * 隣接テキストのまとめ、インライン構文なしでテキスト 1 つになること、定義テーブルの共有を確かめる。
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

/* 文字列リテラル（NUL を含んでよい）とその長さ */
#define LIT(s) (s), (sizeof(s) - 1)

/* ---- 補助 ---- */

/* インライン構文 ids[0, count) を 1 つの拡張 "test_inline" に入れた方言を作る */
static amark_dialect_t *test_inline_dialect(const test_inline_syntax_id_t *ids, size_t count)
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

    NAOS_REQUIRE_INT_EQ(AMARK_OK, test_syntax_add_inline_extension(dialect, "test_inline", syntaxes, count));

    return dialect;
}

/* test_inline_dialect に、ブロック構文の拡張と段落の拡張（テーブル相当、参照定義相当の処理器）を加える */
static amark_dialect_t *test_block_inline_dialect(const test_inline_syntax_id_t *ids, size_t count)
{
    amark_dialect_t *dialect = test_inline_dialect(ids, count);

    NAOS_REQUIRE_INT_EQ(AMARK_OK, test_syntax_add_block_extensions(dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, test_syntax_add_paragraph_extension(dialect));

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

/*
 * 記録を空にしてから dialect で data を解析し、ダンプが expected と、インライン段階の記録（ブロック段階の
 * 記録の後、marker が最初に現れる位置から。marker が NULL なら全体）が expected_log と一致することを確かめる
 */
static void test_expect_log(amark_dialect_t *dialect, const char *data, size_t len, const char *expected,
                            const char *marker, const char *expected_log)
{
    const char *log;

    test_syntax_log_reset();
    test_expect(dialect, data, len, expected);

    log = test_syntax_log_get();
    if (marker != NULL)
    {
        log = strstr(log, marker);
        NAOS_REQUIRE_NOT_NULL(log);
    }

    NAOS_CHECK_STR_EQ(expected_log, log);
}

NAOS_SETUP(install_allocator)
{
    test_allocator_install();
    test_syntax_log_reset();
    test_syntax_state_reset();
}

NAOS_TEARDOWN(restore_default)
{
    /* どのテストも後片付けの後に生存ブロックを残さず、ブロックの状態を残さない */
    NAOS_CHECK_UINT_EQ(test_syntax_state_created(), test_syntax_state_destroyed());
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
    test_allocator_uninstall();
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_allocator_set(NULL));
}

/* ---- インライン対象の処理順（9.1） ---- */

NAOS_TEST(targets_are_parsed_in_document_order_including_cells)
{
    static const test_inline_syntax_id_t ids[] = {TEST_INLINE_PROBE};
    amark_dialect_t *dialect = test_block_inline_dialect(ids, 1);

    /*
     * 段落、テーブルのセル（クローズ時に add_inline_target で登録された子孫）、見出し、段落の順に解析され、
     * セルの内容もインライン構文で解析される。各対象の最初の呼び出しの時点で、文書の text ノードの数は
     * それより前の対象の数と等しい（前の対象は内容の終わりの確定まで完了している）
     */
    test_expect_log(dialect, LIT("x?\na?|b?\n|-|-|\nc?|d?\n\n# h?\n\ne?"),
                    "(document (paragraph (text \"x?\")) (table (cell (text \"a?\")) (cell (text \"b?\")) "
                    "(cell (text \"c?\")) (cell (text \"d?\"))) (heading level=1 (text \"h?\")) "
                    "(paragraph (text \"e?\")))",
                    "?1:",
                    "?1:paragraph@1/x? t0 ?2:cell@1/a? t1 ?3:cell@1/b? t2 ?4:cell@1/c? t3 ?5:cell@1/d? t4 "
                    "?6:heading@1/h? t5 ?7:paragraph@1/e? t6 ");

    /* 入れ子のコンテナの中の対象も文書順 */
    test_expect_log(dialect, LIT("> a?\n> - b?\n\nc?"),
                    "(document (block_quote (paragraph (text \"a?\")) (list bullet tight (item (paragraph "
                    "(text \"b?\"))))) (paragraph (text \"c?\")))",
                    "?1:", "?1:paragraph@1/a? t0 ?2:paragraph@1/b? t1 ?3:paragraph@1/c? t2 ");

    amark_dialect_destroy(dialect);
}

NAOS_TEST(each_target_completes_before_the_next_and_block_is_constant)
{
    static const test_inline_syntax_id_t ids[] = {TEST_INLINE_PROBE, TEST_INLINE_CODE};
    amark_dialect_t *dialect = test_inline_dialect(ids, 2);

    /* 1 つの対象の間は同じブロック（番号 1）、次の対象は別のブロック（番号 2） */
    test_expect_log(dialect, LIT("a?b?\n\nc?"), "(document (paragraph (text \"a?b?\")) (paragraph (text \"c?\")))",
                    NULL, "?1:paragraph@1/a?b? t0 ?1:paragraph@3/a?b? t0 ?2:paragraph@1/c? t1 ");

    /*
     * 保留テキストはノードの追加の直前と内容の終わりにだけ確定する: code の追加で "a?" が確定し（t1）、
     * その後の "?b?" は内容の終わりまで確定しない。次の対象の時点では前の対象の末尾も確定している（t2）
     */
    test_expect_log(dialect, LIT("a?`c`?b?\n\nd?"),
                    "(document (paragraph (text \"a?\") (code \"c\") (text \"?b?\")) (paragraph (text \"d?\")))", NULL,
                    "?1:paragraph@1/a?`c`?b? t0 ?1:paragraph@5/a?`c`?b? t1 ?1:paragraph@7/a?`c`?b? t1 "
                    "?2:paragraph@1/d? t2 ");

    amark_dialect_destroy(dialect);
}

/* ---- 同じトリガーの優先順位（9.2、14.3、14.4） ---- */

NAOS_TEST(same_trigger_syntaxes_are_tried_in_priority_order)
{
    static const test_inline_syntax_id_t ids[] = {TEST_INLINE_DOLLAR_B, TEST_INLINE_DOLLAR_A};
    amark_dialect_t *dialect = test_inline_dialect(ids, 2);

    /*
     * 配列の順は b, a だが優先順位（a が 0、b が 1）の順に試す。最初に処理した構文を採用し、それより後の
     * 構文は呼ばない。どちらも処理しなければ次の構文へ進み、最後は "$" がテキストになる
     */
    test_expect_log(dialect, LIT("$a$b$"), "(document (paragraph (text \"AB$\")))", NULL, "da@0 da@2 db@2 da@4 db@4 ");
    amark_dialect_destroy(dialect);

    /* 優先順位を変えると b が先に呼ばれ、"$a" も b が処理する */
    dialect = test_inline_dialect(ids, 2);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_set_priority(dialect, amark_slice_from_cstr("dollar_b"), -1));
    test_expect_log(dialect, LIT("$a$"), "(document (paragraph (text \"B$\")))", NULL, "db@0 db@2 da@2 ");
    amark_dialect_destroy(dialect);
}

/* ---- 未処理とトリガーでない文字（9.3） ---- */

NAOS_TEST(unhandled_triggers_and_other_bytes_become_text)
{
    static const test_inline_syntax_id_t ids[] = {TEST_INLINE_DOLLAR_A, TEST_INLINE_CODE};
    amark_dialect_t *dialect = test_inline_dialect(ids, 2);

    /* どの構文も処理しないトリガー文字は前後のテキストと 1 つのテキストになる */
    test_expect_log(dialect, LIT("x$y$"), "(document (paragraph (text \"x$y$\")))", NULL, "da@1 da@3 ");

    /* どの構文のトリガー文字でもない記号と多バイト文字はテキスト */
    test_expect(dialect, LIT("*_[!]<\xC3\xA9>&\\"), "(document (paragraph (text \"*_[!]<\xC3\xA9>&\\\\\")))");

    /* 処理した構文が読み飛ばした範囲は再び走査しない（閉じのない "``" は 1 回でテキスト） */
    test_expect(dialect, LIT("a``b`c`$a"), "(document (paragraph (text \"a``b\") (code \"c\") (text \"A\")))");

    amark_dialect_destroy(dialect);
}

/* ---- 進まない処理の取り消し（9.4） ---- */

NAOS_TEST(handled_without_advance_is_undone)
{
    static const test_inline_syntax_id_t ids[] = {TEST_INLINE_STALL, TEST_INLINE_CODE};
    amark_dialect_t *dialect = test_inline_dialect(ids, 2);

    /*
     * 進まずに処理したと答えた呼び出しの追加（テキスト "X"、"Z" と code "Y"、その途中の保留テキストの確定）を
     * 取り消し、取り除いたスペースも戻す。"%" はテキストになる
     */
    test_expect_log(dialect, LIT("a  %b"), "(document (paragraph (text \"a  %b\")))", NULL, "st(2) ");
    test_expect_log(dialect, LIT("%x"), "(document (paragraph (text \"%x\")))", NULL, "st(0) ");
    test_expect_log(dialect, LIT("ab%"), "(document (paragraph (text \"ab%\")))", NULL, "st(0) ");

    /* 呼び出しの前に追加されたノードとテキストは残る */
    test_expect_log(dialect, LIT("`c`  %d%"), "(document (paragraph (code \"c\") (text \"  %d%\")))", NULL,
                    "st(2) st(0) ");

    amark_dialect_destroy(dialect);
}

NAOS_TEST(declined_calls_are_undone)
{
    static const test_inline_syntax_id_t ids[] = {TEST_INLINE_DECLINE, TEST_INLINE_BREAK, TEST_INLINE_CODE};
    amark_dialect_t *dialect = test_inline_dialect(ids, 3);

    /* handled を偽のまま返した呼び出しが追加したテキストとノード、取り除いたスペースも取り消される */
    test_expect_log(dialect, LIT("a  +b"), "(document (paragraph (text \"a  +b\")))", NULL, "dc(2) ");
    test_expect_log(dialect, LIT("`c`+"), "(document (paragraph (code \"c\") (text \"+\")))", NULL, "dc(0) ");

    /* 取り消しの後の保留テキストの末尾のスペースは、後の構文の除去に元どおり見える */
    test_expect_log(dialect, LIT("a  ++  \nb"), "(document (paragraph (text \"a  ++\") (line_break) (text \"b\")))",
                    NULL, "dc(2) dc(0) br(2) ");
    amark_dialect_destroy(dialect);

    {
        static const test_inline_syntax_id_t trim_ids[] = {TEST_INLINE_SPACE_TRIM, TEST_INLINE_BREAK};

        dialect = test_inline_dialect(trim_ids, 2);
        test_expect_log(dialect, LIT("a   \nb  c"), "(document (paragraph (text \"a\") (line_break) (text \"b  c\")))",
                        NULL, "br(3) ");
        amark_dialect_destroy(dialect);
    }
}

/* 構文 id だけの方言で、prefix、文字 c の n 回の繰り返し、suffix の段落を解析した確保バイト数と呼び出し回数 */
static void test_measure(test_inline_syntax_id_t id, const char *prefix, char c, size_t n, const char *suffix,
                         size_t *bytes, size_t *calls)
{
    amark_dialect_t *dialect = test_inline_dialect(&id, 1);
    size_t prefix_len = strlen(prefix);
    size_t suffix_len = strlen(suffix);
    size_t len = prefix_len + n + suffix_len;
    char *input = (char *)amark_malloc(len);
    amark_node_t *doc = NULL;
    amark_node_t *text;
    size_t before;

    NAOS_REQUIRE_NOT_NULL(input);
    memcpy(input, prefix, prefix_len);
    memset(input + prefix_len, c, n);
    memcpy(input + prefix_len + n, suffix, suffix_len);

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_freeze(dialect));
    test_syntax_log_reset();
    before = test_allocator_stats().bytes_total;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(dialect, input, len, NULL, &doc));
    *bytes = test_allocator_stats().bytes_total - before;
    *calls = test_syntax_inline_call_count();

    /* 取り消しの後の木は内容全体の 1 つのテキスト */
    text = amark_node_get_first_child(amark_node_get_first_child(doc));
    NAOS_CHECK_INT_EQ(AMARK_NODE_TEXT, amark_node_get_type(text));
    NAOS_CHECK_NULL(amark_node_get_next(text));
    NAOS_CHECK_UINT_EQ(len, amark_node_get_literal(text).len);

    amark_node_destroy(doc);
    amark_free(input);
    amark_dialect_destroy(dialect);
}

/* n と 2n の入力で、確保バイト数と呼び出し回数が 2.5 倍以下に収まることを確かめる */
static void test_expect_linear(test_inline_syntax_id_t id, const char *prefix, char c, size_t n, const char *suffix)
{
    size_t bytes1 = 0;
    size_t bytes2 = 0;
    size_t calls1 = 0;
    size_t calls2 = 0;

    test_measure(id, prefix, c, n, suffix, &bytes1, &calls1);
    test_measure(id, prefix, c, 2 * n, suffix, &bytes2, &calls2);

    NAOS_CHECK_UINT_GT(calls1, 0u);
    NAOS_CHECK_UINT_LE(calls2 * 2u, calls1 * 5u);
    NAOS_CHECK_UINT_LE(bytes2 * 2u, bytes1 * 5u);
}

NAOS_TEST(undo_is_linear_in_the_input)
{
    /* ノードを追加して進まない呼び出しの繰り返し（呼び出し前の保留テキストを複製し直さない） */
    test_expect_linear(TEST_INLINE_STALL, "", '%', 20000u, "");
    test_expect_linear(TEST_INLINE_DECLINE, "", '+', 20000u, "");

    /* 末尾のスペースを取り除いて処理しない呼び出しの繰り返し（除去と取り消しが定数時間） */
    test_expect_linear(TEST_INLINE_SPACE_TRIM, "a", ' ', 200000u, "b");
}

/* ---- 追記するテキストの検査（3.7） ---- */

NAOS_TEST(append_text_rejects_nul_and_invalid_utf8)
{
    static const test_inline_syntax_id_t ids[] = {TEST_INLINE_BAD_TEXT};
    amark_dialect_t *dialect = test_inline_dialect(ids, 1);
    amark_node_t *doc = NULL;

    /* NUL を含むテキストと不正な UTF-8 は追記されずにエラーになり、構文が無視しても解析が失敗する */
    test_syntax_log_reset();
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_parser_parse(dialect, LIT("x<y"), NULL, &doc));
    NAOS_CHECK_NULL(doc);
    NAOS_CHECK_STR_EQ("bt(xxo) ", test_syntax_log_get());

    amark_dialect_destroy(dialect);
}

/* ---- 文脈の値と末尾のスペースの除去（9.5、8.1） ---- */

NAOS_TEST(context_values)
{
    static const test_inline_syntax_id_t ids[] = {TEST_INLINE_PROBE, TEST_INLINE_REST};
    amark_dialect_t *dialect = test_inline_dialect(ids, 2);

    /* 内容全体（行の間の改行を含む）、現在の位置、内容の終わりで止まる advance */
    test_expect_log(dialect, LIT("ab?c\nd^ef"), "(document (paragraph (text \"ab?c\\nd\")))", NULL,
                    "?1:paragraph@2/ab?c\nd^ef t0 rest@6->9 ");
    test_expect_log(dialect, LIT("^"), "(document (paragraph))", NULL, "rest@0->1 ");

    amark_dialect_destroy(dialect);
}

NAOS_TEST(trim_trailing_spaces_of_pending_text)
{
    static const test_inline_syntax_id_t ids[] = {TEST_INLINE_BREAK, TEST_INLINE_CODE};
    amark_dialect_t *dialect = test_inline_dialect(ids, 2);

    /* 保留テキストの末尾のスペースを取り除いた数で改行の種類が決まる */
    test_expect_log(dialect, LIT("a  \nb"), "(document (paragraph (text \"a\") (line_break) (text \"b\")))", NULL,
                    "br(2) ");
    test_expect_log(dialect, LIT("a   \nb"), "(document (paragraph (text \"a\") (line_break) (text \"b\")))", NULL,
                    "br(3) ");
    test_expect_log(dialect, LIT("a \nb"), "(document (paragraph (text \"a\") (soft_break) (text \"b\")))", NULL,
                    "br(1) ");
    test_expect_log(dialect, LIT("a\nb"), "(document (paragraph (text \"a\") (soft_break) (text \"b\")))", NULL,
                    "br(0) ");

    /* ノードの後の保留テキストだけが対象で、確定済みのテキストのスペースは取り除かない */
    test_expect_log(dialect, LIT("`c`  \nd"), "(document (paragraph (code \"c\") (line_break) (text \"d\")))", NULL,
                    "br(2) ");
    test_expect_log(dialect, LIT("a  `c`\nd"),
                    "(document (paragraph (text \"a  \") (code \"c\") (soft_break) (text \"d\")))", NULL, "br(0) ");

    amark_dialect_destroy(dialect);
}

NAOS_TEST(definitions_are_shared_with_the_block_stage)
{
    static const test_inline_syntax_id_t ids[] = {TEST_INLINE_REF};
    amark_dialect_t *dialect = test_block_inline_dialect(ids, 1);

    /* 段落の内容の処理器がブロック段階で登録した定義を、インライン構文が同じ定義テーブルから引く */
    test_expect(dialect, LIT("[k]: val\n\nx&k;y&z;"), "(document (paragraph (text \"xvaly&z;\")))");

    amark_dialect_destroy(dialect);
}

/* ---- 隣接テキストのまとめ（9.6） ---- */

NAOS_TEST(adjacent_texts_are_merged)
{
    static const test_inline_syntax_id_t ids[] = {TEST_INLINE_DOLLAR_A, TEST_INLINE_DOLLAR_B};
    amark_dialect_t *dialect = test_inline_dialect(ids, 2);

    /* 確定した "x"、構文が追加した text ノード "B"、保留テキスト "y" と "A" が 1 つのテキストになる */
    test_expect(dialect, LIT("x$by$a"), "(document (paragraph (text \"xByA\")))");
    test_expect(dialect, LIT("$b$b"), "(document (paragraph (text \"BB\")))");

    amark_dialect_destroy(dialect);
}

/* ---- インライン構文なし（4.4） ---- */

NAOS_TEST(without_inline_syntaxes_content_is_one_text)
{
    amark_dialect_t *dialect = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, test_syntax_add_block_extensions(dialect));

    test_expect(dialect, LIT("a*b`c$\nd  \ne"), "(document (paragraph (text \"a*b`c$\\nd  \\ne\")))");

    /* 内容が空の対象は子を作らない */
    test_expect(dialect, LIT("#"), "(document (heading level=1))");

    amark_dialect_destroy(dialect);
}

/* ---- 契約違反と失敗 ---- */

NAOS_TEST(context_contract_violations)
{
    static const test_inline_syntax_id_t ids[] = {TEST_INLINE_BAD_NODE};
    amark_dialect_t *dialect = test_inline_dialect(ids, 1);
    amark_node_t *doc = NULL;
    amark_node_t *node = NULL;
    amark_slice_t content;

    /* 親を持つノードの append_node は、構文が失敗を無視しても解析を失敗させる（ノードは破棄されない） */
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_parser_parse(dialect, LIT("a@b"), NULL, &doc));
    NAOS_CHECK_NULL(doc);
    amark_dialect_destroy(dialect);

    /* NULL の文脈: 問い合わせは無い値、操作は何もしない。append_node のノードは引き取って破棄する */
    content = amark_inline_context_get_content(NULL);
    NAOS_CHECK_NULL(content.data);
    NAOS_CHECK_UINT_EQ(0u, content.len);
    NAOS_CHECK_UINT_EQ(0u, amark_inline_context_get_offset(NULL));
    amark_inline_context_advance(NULL, 1);
    NAOS_CHECK_NULL(amark_inline_context_get_block(NULL));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_inline_context_append_text(NULL, amark_slice_from_cstr("x")));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create(AMARK_NODE_TEXT, &node));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_inline_context_append_node(NULL, node));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_inline_context_append_node(NULL, NULL));
    NAOS_CHECK_UINT_EQ(0u, amark_inline_context_trim_trailing_spaces(NULL));
    NAOS_CHECK_NULL(amark_inline_context_get_definitions(NULL));
}

NAOS_TEST(allocation_failures_during_inline_parsing)
{
    static const test_inline_syntax_id_t ids[] = {TEST_INLINE_CODE, TEST_INLINE_BREAK, TEST_INLINE_STALL,
                                                  TEST_INLINE_DOLLAR_A, TEST_INLINE_DOLLAR_B};
    static const char input[] = "a  %b`c`  \nd$ae$bf``g%\n\nh `i` j";
    amark_dialect_t *dialect = test_inline_dialect(ids, 5);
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
                "(document (paragraph (text \"a  %b\") (code \"c\") (line_break) (text \"dAeBf``g%\")) "
                "(paragraph (text \"h \") (code \"i\") (text \" j\")))");
    amark_dialect_destroy(dialect);
}

/* clang-format off */
NAOS_SUITE(inline_syntax,
    NAOS_SET_SETUP(install_allocator),
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(targets_are_parsed_in_document_order_including_cells),
    NAOS_ADD_TEST(each_target_completes_before_the_next_and_block_is_constant),
    NAOS_ADD_TEST(same_trigger_syntaxes_are_tried_in_priority_order),
    NAOS_ADD_TEST(unhandled_triggers_and_other_bytes_become_text),
    NAOS_ADD_TEST(handled_without_advance_is_undone),
    NAOS_ADD_TEST(declined_calls_are_undone),
    NAOS_ADD_TEST(undo_is_linear_in_the_input),
    NAOS_ADD_TEST(append_text_rejects_nul_and_invalid_utf8),
    NAOS_ADD_TEST(context_values),
    NAOS_ADD_TEST(trim_trailing_spaces_of_pending_text),
    NAOS_ADD_TEST(definitions_are_shared_with_the_block_stage),
    NAOS_ADD_TEST(adjacent_texts_are_merged),
    NAOS_ADD_TEST(without_inline_syntaxes_content_is_one_text),
    NAOS_ADD_TEST(context_contract_violations),
    NAOS_ADD_TEST(allocation_failures_during_inline_parsing)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(inline_syntax)
)
/* clang-format on */
