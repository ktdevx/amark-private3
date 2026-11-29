/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 遅延継続、段落の中断と引き取り、段落の内容の処理器、空行の記録のテスト。テスト用の構文
 * （support/test_syntax.h のブロック構文の拡張と段落の拡張 test_paragraph、観測用の probe）を方言に入れて
 * 解析し、木のダンプと構文・処理器が書く記録を期待値と比べる。引用の中の遅延継続行と、空行・開始のある
 * 行が遅延継続にならないこと、遅延継続のフラグの有無、中断時の行の提供と処理器の後の行、2 通りの
 * 引き取り、処理器による消費と全消費、処理器の結果のキャッシュ、定義テーブルへの登録と重複、
 * 空行の記録とその上書き、tight / loose の判定、クローズ時のインライン内容の差し替えとインライン対象の
 * 登録を確かめる。
 */
#include <amark/block_syntax.h>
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

#include <stddef.h>
#include <string.h>

/* 文字列リテラル（NUL を含んでよい）とその長さ */
#define LIT(s) (s), (sizeof(s) - 1)

/* ---- 補助 ---- */

/* ブロック構文の拡張（test_syntax、test_syntax_list）と段落の拡張（test_paragraph）を持つ方言を作る */
static amark_dialect_t *test_paragraph_dialect(void)
{
    amark_dialect_t *dialect = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, test_syntax_add_block_extensions(dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, test_syntax_add_paragraph_extension(dialect));

    return dialect;
}

/* test_paragraph_dialect に観測用の構文 probe を加えた方言を作る */
static amark_dialect_t *test_probe_dialect(void)
{
    amark_dialect_t *dialect = test_paragraph_dialect();
    const amark_block_syntax_t *probe[1];

    probe[0] = test_syntax_block(TEST_BLOCK_PROBE);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, test_syntax_add_extension(dialect, "test_probe", probe, 1));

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

/* 段落の拡張の方言で data を解析したダンプが expected と一致することを確かめる */
static void test_expect_paragraph(const char *data, size_t len, const char *expected)
{
    amark_dialect_t *dialect = test_paragraph_dialect();

    test_expect(dialect, data, len, expected);
    amark_dialect_destroy(dialect);
}

/* 記録を空にしてから dialect で data を解析し、記録が expected_log と一致することを確かめる */
static void test_expect_log(amark_dialect_t *dialect, const char *data, size_t len, const char *expected_log)
{
    amark_node_t *doc = NULL;

    test_syntax_log_reset();
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(dialect, data, len, NULL, &doc));
    NAOS_CHECK_STR_EQ(expected_log, test_syntax_log_get());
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
    /* どのテストも後片付けの後に生存ブロックを残さず、ブロックの状態を残さない */
    NAOS_CHECK_UINT_EQ(test_syntax_state_created(), test_syntax_state_destroyed());
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
    test_allocator_uninstall();
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_allocator_set(NULL));
}

/* ---- 遅延継続（7.1） ---- */

NAOS_TEST(lazy_continuation_lines)
{
    /* 引用が継続しない行が、引用の中の段落の続きになる（引用を閉じない） */
    test_expect_paragraph(LIT("> a\nb"), "(document (block_quote (paragraph (text \"a\\nb\"))))");
    test_expect_paragraph(LIT("> a\nb\n> c"), "(document (block_quote (paragraph (text \"a\\nb\\nc\"))))");
    test_expect_paragraph(LIT("> > a\nb"), "(document (block_quote (block_quote (paragraph (text \"a\\nb\")))))");
    test_expect_paragraph(LIT("> > a\n> b"), "(document (block_quote (block_quote (paragraph (text \"a\\nb\")))))");
    test_expect_paragraph(LIT("- a\nb"), "(document (list bullet tight (item (paragraph (text \"a\\nb\")))))");

    /* 遅延継続の可能性がある位置と段落を中断する位置では、字下げ 4 桁の行がコードにならない */
    test_expect_paragraph(LIT("> a\n    b"), "(document (block_quote (paragraph (text \"a\\nb\"))))");
    test_expect_paragraph(LIT("a\n    b"), "(document (paragraph (text \"a\\nb\")))");
    test_expect_paragraph(LIT("> a\n\n    b"),
                          "(document (block_quote (paragraph (text \"a\"))) (code_block \"b\\n\"))");

    /* 段落を中断しない見出し相当の下線は、遅延継続の行では段落の続きになる */
    test_expect_paragraph(LIT("> a\n="), "(document (block_quote (paragraph (text \"a\\n=\"))))");
}

NAOS_TEST(blank_and_start_lines_are_not_lazy)
{
    /* 空行（継続判定の後の残りが空白だけ）は遅延継続にならず、継続しなかったブロックを閉じる */
    test_expect_paragraph(LIT("> a\n\nb"),
                          "(document (block_quote (paragraph (text \"a\"))) (paragraph (text \"b\")))");
    test_expect_paragraph(LIT("> a\n  \t\nb"),
                          "(document (block_quote (paragraph (text \"a\"))) (paragraph (text \"b\")))");
    test_expect_paragraph(LIT("> a\n>\nb"),
                          "(document (block_quote (paragraph (text \"a\"))) (paragraph (text \"b\")))");

    /* 新しいブロックが始まる行は遅延継続にならない */
    test_expect_paragraph(LIT("> a\n# h"),
                          "(document (block_quote (paragraph (text \"a\"))) (heading level=1 (text \"h\")))");
    test_expect_paragraph(LIT("> a\n```\nx"),
                          "(document (block_quote (paragraph (text \"a\"))) (code_block \"x\\n\"))");
    test_expect_paragraph(
        LIT("> a\n- b"),
        "(document (block_quote (paragraph (text \"a\"))) (list bullet tight (item (paragraph (text \"b\")))))");

    /* 前の行の最も内側が段落でなければ遅延継続にならない */
    test_expect_paragraph(LIT("> ```\nb"), "(document (block_quote (code_block \"\")) (paragraph (text \"b\")))");
    test_expect_paragraph(LIT("> # h\nb"),
                          "(document (block_quote (heading level=1 (text \"h\"))) (paragraph (text \"b\")))");
}

/* ---- 遅延継続のフラグ（7.6） ---- */

NAOS_TEST(lazy_flag_of_inline_blocks)
{
    amark_dialect_t *dialect = test_paragraph_dialect();

    /* AMARK_BLOCK_FLAG_LAZY を持つ INLINE のブロックは遅延継続行を受け付ける */
    test_expect(dialect, LIT("~ a\nb"), "(document (note (text \"a\\nb\")))");
    test_expect(dialect, LIT("> ~ a\nb"), "(document (block_quote (note (text \"a\\nb\"))))");
    test_expect(dialect, LIT("~ a\n~ b"), "(document (note (text \"a\\nb\")))");
    test_expect_log(dialect, LIT("~ a\nb"), "note(a\nb) ");

    /* フラグを持たないブロックは受け付けず、次の行は段落になる */
    test_expect(dialect, LIT("^ a\nb"), "(document (note (text \"a\")) (paragraph (text \"b\")))");
    test_expect(dialect, LIT("> ^ a\nb"), "(document (block_quote (note (text \"a\"))) (paragraph (text \"b\")))");
    test_expect(dialect, LIT("^ a\n^ b"), "(document (note (text \"a\\nb\")))");
    amark_dialect_destroy(dialect);
}

/* ---- 中断の問い合わせと行の提供（7.2、7.4） ---- */

NAOS_TEST(interruption_queries_and_paragraph_lines)
{
    amark_dialect_t *dialect = test_probe_dialect();

    /*
     * 2 行目は段落が継続した位置（段落を中断する）。行の提供の前に処理器を適用し、同じ行数の間は
     * 再適用しない（probe は 2 回問い合わせる）。閉じるときは行が加わったので再適用する
     */
    test_expect_log(dialect, LIT("a\nb"), "probe(i0l0n0) ref(1) skip(1) probe(i1l0n1:a) ref(2) skip(2) ");
    test_expect_log(dialect, LIT("a\nb\nc"),
                    "probe(i0l0n0) ref(1) skip(1) probe(i1l0n1:a) ref(2) skip(2) probe(i1l0n2:a|b) ref(3) skip(3) ");

    /* 引用が継続しない行は遅延継続の可能性がある位置（段落は中断しない） */
    test_expect_log(dialect, LIT("> a\nb"), "probe(i0l0n0) probe(i0l0n0) probe(i0l1n0) ref(2) skip(2) ");
    test_expect_log(dialect, LIT("> a\n> b"),
                    "probe(i0l0n0) probe(i0l0n0) ref(1) skip(1) probe(i1l0n1:a) ref(2) skip(2) ");

    /* 空行で段落が継続しない行も遅延継続の可能性がある位置（空行なので遅延継続にはならない） */
    test_expect_log(dialect, LIT("a\n\nb"), "probe(i0l0n0) probe(i0l1n0) ref(1) skip(1) probe(i0l0n0) ref(1) skip(1) ");

    /* 遅延継続を受け付ける INLINE のブロックも中断される段落になる（処理器はフォールバック段落にだけ適用する） */
    test_expect_log(dialect, LIT("~ a\n~ b"), "probe(i0l0n0) probe(i1l0n1:a) note(a\nb) ");
    test_expect_log(dialect, LIT("~ a\nb"), "probe(i0l0n0) probe(i0l1n0) note(a\nb) ");
    test_expect_log(dialect, LIT("^ a\nb"), "probe(i0l0n0) probe(i0l0n0) note(a) ref(1) skip(1) ");

    /*
     * 処理器の後の行: 定義の行を除いた行を提供する。全部消費されると 0 行で、以降は中断しない。
     * その後に加わった行には処理器を再適用する
     */
    test_expect_log(dialect, LIT("[x]: /u\nfoo\nbar"),
                    "probe(i0l0n0) ref(1) def(x) probe(i1l0n0 gone) ref(1) skip(1) probe(i1l0n1:foo) ref(2) skip(2) ");
    test_expect(dialect, LIT("[x]: /u\nfoo\nbar"), "(document (paragraph (text \"foo\\nbar\")))");
    amark_dialect_destroy(dialect);
}

/* ---- 2 通りの引き取り（7.3） ---- */

NAOS_TEST(paragraph_is_taken_whole)
{
    amark_dialect_t *dialect = test_paragraph_dialect();

    /* 段落を全部引き取る: 段落は木に残らず、行が見出しの内容になる */
    test_expect(dialect, LIT("a\nb\n="), "(document (heading level=1 (text \"a\\nb\")))");
    test_expect_log(dialect, LIT("a\nb\n==="), "ref(2) skip(2) heading(a\nb) ");
    test_expect(dialect, LIT("> a\n> ==\nc"),
                "(document (block_quote (heading level=1 (text \"a\"))) (paragraph (text \"c\")))");

    /* 処理器が消費した行は引き取られず、閉じるときに処理器を再適用しない */
    test_expect(dialect, LIT("[x]: /u\na\n==="), "(document (heading level=1 (text \"a\")))");
    test_expect_log(dialect, LIT("[x]: /u\na\n==="), "ref(2) def(x) ref(1) skip(1) heading(a) ");

    /* 処理器が全部消費した段落は中断されず、下線は段落の行になる */
    test_expect(dialect, LIT("[x]: /u\n==="), "(document (paragraph (text \"===\")))");
    test_expect_log(dialect, LIT("[x]: /u\n==="), "ref(1) def(x) ref(1) skip(1) ");

    /* 段落がなければ下線は段落になる */
    test_expect(dialect, LIT("==="), "(document (paragraph (text \"===\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(paragraph_last_line_is_taken)
{
    amark_dialect_t *dialect = test_paragraph_dialect();

    /* 末尾 1 行を引き取る: 先頭側の行だけで段落を閉じ、閉じるときに処理器を再適用しない */
    test_expect(dialect, LIT("x\ny\na|b\n|-|-|\nc|d\n\ne"),
                "(document (paragraph (text \"x\\ny\")) (table (cell (text \"a\")) (cell (text \"b\")) "
                "(cell (text \"c\")) (cell (text \"d\"))) (paragraph (text \"e\")))");
    test_expect_log(dialect, LIT("x\na|b\n|-|-|\nc|d"), "ref(2) skip(2) table(2) ");

    /* 先頭側に行が残らなければ段落を木に残さない */
    test_expect(dialect, LIT("| a | b |\n| --- | :-: |"), "(document (table (cell (text \"a\")) (cell (text \"b\"))))");
    test_expect(dialect, LIT("[x]: /u\na|b\n|-|"), "(document (table (cell (text \"a\")) (cell (text \"b\"))))");
    test_expect_log(dialect, LIT("[x]: /u\na|b\n|-|"), "ref(2) def(x) ref(1) skip(1) table(1) ");

    /* 空のセルはインライン内容を持たない */
    test_expect(dialect, LIT("a||b\n|-|"), "(document (table (cell (text \"a\")) (cell) (cell (text \"b\"))))");

    /* 引用の中 */
    test_expect(dialect, LIT("> x\n> a|b\n> |-|\n> c|d\ne"),
                "(document (block_quote (paragraph (text \"x\")) (table (cell (text \"a\")) (cell (text \"b\")) "
                "(cell (text \"c\")) (cell (text \"d\")))) (paragraph (text \"e\")))");

    /* 最後の行が条件に合わなければ引き取らない */
    test_expect(dialect, LIT("a\n|-|"), "(document (paragraph (text \"a\\n|-|\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(taking_contract_violations_fail_the_parse)
{
    amark_dialect_t *dialect = test_paragraph_dialect();
    amark_node_t *doc = NULL;

    /* get_paragraph の前、行数以上の first_line、内容を持たない構文での引き取りは契約違反 */
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_parser_parse(dialect, LIT("a\n@q"), NULL, &doc));
    NAOS_CHECK_NULL(doc);
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_parser_parse(dialect, LIT("a\n@r"), NULL, &doc));
    NAOS_CHECK_NULL(doc);
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_parser_parse(dialect, LIT("a\n@b"), NULL, &doc));
    NAOS_CHECK_NULL(doc);

    /* 段落を中断しない位置では構文が呼び出しを控えるので成功する */
    test_expect(dialect, LIT("@q"), "(document (paragraph (text \"@q\")))");
    amark_dialect_destroy(dialect);
}

/* ---- 段落の内容の処理器（7.4、7.5、14.4） ---- */

NAOS_TEST(processors_consume_leading_lines)
{
    amark_dialect_t *dialect = test_paragraph_dialect();

    /* 優先順位の順に呼び、消費があれば最初の処理器から繰り返す */
    test_expect_log(dialect, LIT("[a]: /x\n::\n[b]: /y\nfoo"),
                    "ref(4) def(a) ref(3) skip(3) ref(2) def(b) ref(1) skip(1) ");
    test_expect(dialect, LIT("[a]: /x\n::\n[b]: /y\nfoo"), "(document (paragraph (text \"foo\")))");

    /* 先頭でない行は消費しない */
    test_expect(dialect, LIT("foo\n[a]: /x"), "(document (paragraph (text \"foo\\n[a]: /x\")))");

    /* 全部消費された段落は木に残らない */
    test_expect_log(dialect, LIT("[a]: /x\n[b]: /y"), "ref(2) def(a) ref(1) def(b) ");
    test_expect(dialect, LIT("[a]: /x\n[b]: /y"), "(document)");
    test_expect(dialect, LIT("> [a]: /x\n\nb"), "(document (block_quote) (paragraph (text \"b\")))");
    test_expect(dialect, LIT("- ::\n- b"), "(document (list bullet tight (item) (item (paragraph (text \"b\")))))");

    amark_dialect_destroy(dialect);

    /* 優先順位を変えると順序が変わる（凍結前の方言で変える） */
    dialect = test_paragraph_dialect();
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_set_priority(dialect, amark_slice_from_cstr("skip"), -1));
    test_expect_log(dialect, LIT("::\n[a]: /x\nfoo"), "skip(3) skip(2) ref(2) def(a) skip(1) ref(1) ");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(processors_run_once_per_paragraph_line_count)
{
    amark_dialect_t *dialect = test_paragraph_dialect();
    char input[400];
    size_t i;

    /* 段落に行が加わるだけなら処理器は呼ばれず、閉じるときに 1 回だけ全体に適用される（15.1） */
    for (i = 0; i < 200; i++)
    {
        input[i * 2] = 'a';
        input[(i * 2) + 1] = '\n';
    }

    test_expect_log(dialect, input, sizeof(input), "ref(200) skip(200) ");
    amark_dialect_destroy(dialect);
}

/* ---- 定義テーブル（8.1、8.2） ---- */

NAOS_TEST(definitions_are_registered_once)
{
    amark_dialect_t *dialect = test_paragraph_dialect();
    amark_parser_t *parser = NULL;
    amark_node_t *doc = NULL;

    /* 同じ鍵の 2 回目は既存の値を保ち、既に存在することが返る（処理器は消費して続ける） */
    test_syntax_state_reset();
    test_expect_log(dialect, LIT("[a]: /first\n\n[a]: /second\n\n[b]: /x\nc"),
                    "ref(1) def(a) ref(1) dup(a=/first) ref(2) def(b) ref(1) skip(1) ");
    NAOS_CHECK_UINT_EQ(2u, test_syntax_definitions_destroyed());

    /* 同じ段落の中の重複も同じ */
    test_syntax_state_reset();
    test_expect_log(dialect, LIT("[k]: /1\n[k]: /2"), "ref(2) def(k) ref(1) dup(k=/1) ");
    NAOS_CHECK_UINT_EQ(1u, test_syntax_definitions_destroyed());

    /* 完了しないまま破棄・リセットしても値を 1 回ずつ後片付けする */
    test_syntax_state_reset();
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_create(dialect, NULL, &parser));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, LIT("[a]: /x\n\n")));
    NAOS_CHECK_UINT_EQ(0u, test_syntax_definitions_destroyed());
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_reset(parser));
    NAOS_CHECK_UINT_EQ(1u, test_syntax_definitions_destroyed());
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, LIT("[a]: /y\n\n")));
    amark_parser_destroy(parser);
    NAOS_CHECK_UINT_EQ(2u, test_syntax_definitions_destroyed());

    /* 新しい解析では前の解析の定義は残らない */
    test_syntax_log_reset();
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(dialect, LIT("[a]: /z"), NULL, &doc));
    NAOS_CHECK_STR_EQ("ref(1) def(a) ", test_syntax_log_get());
    amark_node_destroy(doc);
    amark_dialect_destroy(dialect);
}

/* ---- 空行の記録と tight / loose（8.4、8.5） ---- */

NAOS_TEST(quote_marker_only_line_is_blank)
{
    /* 引用の継続の後の残りが空の行は空行であり、項目に記録されてリストが loose になる */
    test_expect_paragraph(LIT("> - a\n>\n> - b"), "(document (block_quote (list bullet loose (item (paragraph "
                                                  "(text \"a\"))) (item (paragraph (text \"b\"))))))");
    test_expect_paragraph(LIT("> - a\n> - b"), "(document (block_quote (list bullet tight (item (paragraph "
                                               "(text \"a\"))) (item (paragraph (text \"b\"))))))");
}

NAOS_TEST(tight_and_loose_lists)
{
    test_expect_paragraph(LIT("- a\n- b"),
                          "(document (list bullet tight (item (paragraph (text \"a\"))) (item (paragraph (text "
                          "\"b\")))))");
    test_expect_paragraph(LIT("- a\n\n- b"),
                          "(document (list bullet loose (item (paragraph (text \"a\"))) (item (paragraph (text "
                          "\"b\")))))");

    /* 最後の項目の後の空行は loose にしない */
    test_expect_paragraph(LIT("- a\n- b\n\n"),
                          "(document (list bullet tight (item (paragraph (text \"a\"))) (item (paragraph (text "
                          "\"b\")))))");
    test_expect_paragraph(LIT("- a\n- b\n\nc"),
                          "(document (list bullet tight (item (paragraph (text \"a\"))) (item (paragraph (text "
                          "\"b\")))) (paragraph (text \"c\")))");

    /*
     * 空行の行の最も内側のブロックの最後の子（閉じた段落）にも空行が記録される: 同じ項目の子の間の空行と、
     * 最後でない項目の最後の子の後の空行で loose になる（cmark の container->last_child の記録）
     */
    test_expect_paragraph(LIT("- a\n\n  b"),
                          "(document (list bullet loose (item (paragraph (text \"a\")) (paragraph (text \"b\")))))");
    test_expect_paragraph(LIT("- a\n- b\n\n- c"),
                          "(document (list bullet loose (item (paragraph (text \"a\"))) (item (paragraph (text "
                          "\"b\"))) (item (paragraph (text \"c\")))))");

    /* 空行のない対照: 項目の中の続きの行と、項目の中の 2 つ目の子 */
    test_expect_paragraph(LIT("- a\n  b\n- c"),
                          "(document (list bullet tight (item (paragraph (text \"a\\nb\"))) (item (paragraph (text "
                          "\"c\")))))");
    test_expect_paragraph(LIT("- a\n  # h\n- c"),
                          "(document (list bullet tight (item (paragraph (text \"a\")) (heading level=1 (text "
                          "\"h\"))) (item (paragraph (text \"c\")))))");

    /* 入れ子: 内側の項目の空行は外側のリストを loose にし、内側のリストは tight のまま */
    test_expect_paragraph(LIT("- a\n  - b\n\n- c"),
                          "(document (list bullet loose (item (paragraph (text \"a\")) (list bullet tight (item "
                          "(paragraph (text \"b\"))))) (item (paragraph (text \"c\")))))");
}

NAOS_TEST(blank_recording_override)
{
    /* フェンスは空行を記録しない（中の空行でリストは loose にならない） */
    test_expect_paragraph(LIT("- ```\n  x\n\n  ```\n- b"),
                          "(document (list bullet tight (item (code_block \"x\\n\\n\")) (item (paragraph (text "
                          "\"b\")))))");

    /* 引用は空行を記録しない。上書きのない aside は記録する */
    test_expect_paragraph(LIT("- > a\n  >\n- b"),
                          "(document (list bullet tight (item (block_quote (paragraph (text \"a\")))) (item "
                          "(paragraph (text \"b\")))))");
    test_expect_paragraph(LIT("- + a\n  +\n- b"),
                          "(document (list bullet loose (item (aside (paragraph (text \"a\")))) (item (paragraph "
                          "(text \"b\")))))");

    /* 字下げコードの空行は記録される */
    test_expect_paragraph(LIT("-     x\n\n- b"),
                          "(document (list bullet loose (item (code_block \"x\\n\")) (item (paragraph (text "
                          "\"b\")))))");
}

/* ---- クローズ時のインライン内容（6.6、9.1 の対象の登録） ---- */

NAOS_TEST(finalize_replaces_inline_content_and_registers_targets)
{
    amark_dialect_t *dialect = test_paragraph_dialect();
    amark_node_t *doc = NULL;

    /* set_inline_content で INLINE のブロックの内容を差し替える */
    test_expect(dialect, LIT("~ !set"), "(document (note (text \"replaced\")))");

    /* 子孫でないノード（自分自身）を対象に加えようとすると、構文が失敗を無視しても解析が失敗する */
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_parser_parse(dialect, LIT("~ !self"), NULL, &doc));
    NAOS_CHECK_NULL(doc);
    amark_dialect_destroy(dialect);
}

NAOS_TEST(context_functions_outside_their_callbacks)
{
    amark_node_t *node = NULL;
    size_t count = 99;

    NAOS_CHECK_FALSE(amark_block_context_interrupts_paragraph(NULL));
    NAOS_CHECK_FALSE(amark_block_context_maybe_lazy(NULL));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_block_context_get_paragraph(NULL, &count));
    NAOS_CHECK_UINT_EQ(0u, count);
    NAOS_CHECK_NULL(amark_block_context_get_paragraph_line(NULL, 0).data);
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_block_context_set_inline_content(NULL, amark_slice_from_cstr("x")));
    NAOS_CHECK_FALSE(amark_block_context_ends_with_blank(NULL, NULL));

    /* 文脈なしのインライン対象の登録はノードを引き取らず、文脈なしの引き取りはノードを引き取って破棄する */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create(AMARK_NODE_PARAGRAPH, &node));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_block_context_add_inline_target(NULL, node, amark_slice_from_cstr("x")));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_block_context_open_from_paragraph(
                                                        NULL, test_syntax_block(TEST_BLOCK_HEADING), node, NULL, 0));
}

/* clang-format off */
NAOS_SUITE(paragraph,
    NAOS_SET_SETUP(install_allocator),
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(lazy_continuation_lines),
    NAOS_ADD_TEST(blank_and_start_lines_are_not_lazy),
    NAOS_ADD_TEST(lazy_flag_of_inline_blocks),
    NAOS_ADD_TEST(interruption_queries_and_paragraph_lines),
    NAOS_ADD_TEST(paragraph_is_taken_whole),
    NAOS_ADD_TEST(paragraph_last_line_is_taken),
    NAOS_ADD_TEST(taking_contract_violations_fail_the_parse),
    NAOS_ADD_TEST(processors_consume_leading_lines),
    NAOS_ADD_TEST(processors_run_once_per_paragraph_line_count),
    NAOS_ADD_TEST(definitions_are_registered_once),
    NAOS_ADD_TEST(quote_marker_only_line_is_blank),
    NAOS_ADD_TEST(tight_and_loose_lists),
    NAOS_ADD_TEST(blank_recording_override),
    NAOS_ADD_TEST(finalize_replaces_inline_content_and_registers_targets),
    NAOS_ADD_TEST(context_functions_outside_their_callbacks)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(paragraph)
)
/* clang-format on */
