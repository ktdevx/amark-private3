/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * ブロック構文の開始・継続・クローズ・子の受け入れのテスト。テスト用の構文（support/test_syntax.h）を
 * 方言に入れて解析し、木のダンプと構文が書く記録（呼び出しの順と回数、文脈の値）を期待値と比べる。
 * 開始判定の優先順位と追加順・優先順位の変更、コンテナの後の続行、葉と行全体の処理、位置の復元、
 * 受け入れない追加先の自動クローズ、受け入れ判定の上書き、他の拡張の構文での open、継続の順序と
 * クローズの時期、閉じフェンス、RAW の中で開始しないこと、タブの部分消費の残り、クローズ時処理の内容、
 * 文書の終わりのクローズ、ブロックの状態の後片付けの回数、契約違反での失敗、深さの上限を確かめる。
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

/* テスト用のブロック構文の拡張（test_syntax と test_syntax_list）を持つ方言を作る */
static amark_dialect_t *test_block_dialect(void)
{
    amark_dialect_t *dialect = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, test_syntax_add_block_extensions(dialect));

    return dialect;
}

/* 名前 name で構文 syntax を 1 つだけ持つ拡張を dialect に追加する */
static void test_add_one(amark_dialect_t *dialect, const char *name, const amark_block_syntax_t *syntax)
{
    const amark_block_syntax_t *syntaxes[1];

    syntaxes[0] = syntax;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, test_syntax_add_extension(dialect, name, syntaxes, 1));
}

/* dialect で data を解析した文書のダンプが expected と一致することを確かめる（opts は NULL 可） */
static void test_expect_with(amark_dialect_t *dialect, const amark_parser_options_t *opts, const char *data, size_t len,
                             const char *expected)
{
    amark_node_t *doc = NULL;
    char *dump;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(dialect, data, len, opts, &doc));
    NAOS_REQUIRE_NOT_NULL(doc);
    dump = test_tree_dump_create(doc);
    NAOS_REQUIRE_NOT_NULL(dump);
    NAOS_CHECK_STR_EQ(expected, dump);
    test_tree_dump_free(dump);
    amark_node_destroy(doc);
}

static void test_expect(amark_dialect_t *dialect, const char *data, size_t len, const char *expected)
{
    test_expect_with(dialect, NULL, data, len, expected);
}

/* テスト用のブロック構文の方言で data を解析したダンプが expected と一致することを確かめる */
static void test_expect_blocks(const char *data, size_t len, const char *expected)
{
    amark_dialect_t *dialect = test_block_dialect();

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

/* ブロックの状態がすべて 1 回ずつ後片付けされたことを確かめる */
static void test_check_states_balanced(void)
{
    NAOS_CHECK_UINT_GT(test_syntax_state_created(), 0u);
    NAOS_CHECK_UINT_EQ(test_syntax_state_created(), test_syntax_state_destroyed());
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

/* ---- 開始判定の順序（5.1、14.3、14.4） ---- */

/* 拡張 rec_one（rec_a: 0、rec_b: -1）と rec_two（rec_c: 0、rec_d: -1）をこの順に持つ方言 */
static amark_dialect_t *test_record_dialect(void)
{
    amark_dialect_t *dialect = NULL;
    const amark_block_syntax_t *one[2];
    const amark_block_syntax_t *two[2];

    one[0] = test_syntax_block(TEST_BLOCK_RECORD_A);
    one[1] = test_syntax_block(TEST_BLOCK_RECORD_B);
    two[0] = test_syntax_block(TEST_BLOCK_RECORD_C);
    two[1] = test_syntax_block(TEST_BLOCK_RECORD_D);

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, test_syntax_add_extension(dialect, "rec_one", one, 2));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, test_syntax_add_extension(dialect, "rec_two", two, 2));

    return dialect;
}

NAOS_TEST(starts_are_tried_in_priority_then_addition_order)
{
    amark_dialect_t *dialect = test_record_dialect();

    /* 優先順位の昇順、同順位は追加順（拡張の順、拡張内は配列の順） */
    test_expect_log(dialect, LIT("x"), "rec_b@0,0,0 rec_d@0,0,0 rec_a@0,0,0 rec_c@0,0,0 ");

    /* 行ごとに試し、どの構文も開かなければ段落になる（4.6） */
    test_expect_log(dialect, LIT("x\ny"),
                    "rec_b@0,0,0 rec_d@0,0,0 rec_a@0,0,0 rec_c@0,0,0 "
                    "rec_b@0,0,0 rec_d@0,0,0 rec_a@0,0,0 rec_c@0,0,0 ");
    test_expect(dialect, LIT("x\ny"), "(document (paragraph (text \"x\\ny\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(priority_change_is_reflected)
{
    amark_dialect_t *dialect = test_record_dialect();

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_set_priority(dialect, amark_slice_from_cstr("rec_c"), -5));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_set_priority(dialect, amark_slice_from_cstr("rec_d"), 3));
    test_expect_log(dialect, LIT("x"), "rec_c@0,0,0 rec_b@0,0,0 rec_a@0,0,0 rec_d@0,0,0 ");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(first_opening_syntax_is_adopted)
{
    amark_dialect_t *dialect = NULL;

    /* rec_b（-1）→ 拡張 test_syntax（0）→ rec_c（0、後に追加）の順に試す */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
    test_add_one(dialect, "rec_one", test_syntax_block(TEST_BLOCK_RECORD_B));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, test_syntax_add_block_extensions(dialect));
    test_add_one(dialect, "rec_two", test_syntax_block(TEST_BLOCK_RECORD_C));

    /*
     * 位置 0 では引用が開いて rec_c は呼ばれない。コンテナの後は新しい位置で最初の構文から試し直す（5.2）。
     * start_chars を持つ構文は最初の空白でない文字が候補のときだけ呼ばれる
     */
    test_expect_log(dialect, LIT("> a"), "rec_b@0,0,0 rec_b@2,2,0 rec_c@2,2,0 ");
    test_expect(dialect, LIT("> a"), "(document (block_quote (paragraph (text \"a\"))))");
    amark_dialect_destroy(dialect);

    /* 引用の優先順位を下げると、位置 0 で rec_c が先に呼ばれる */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
    test_add_one(dialect, "rec_one", test_syntax_block(TEST_BLOCK_RECORD_B));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, test_syntax_add_block_extensions(dialect));
    test_add_one(dialect, "rec_two", test_syntax_block(TEST_BLOCK_RECORD_C));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_set_priority(dialect, amark_slice_from_cstr("quote"), 10));
    test_expect_log(dialect, LIT("> a"), "rec_b@0,0,0 rec_c@0,0,0 rec_b@2,2,0 rec_c@2,2,0 ");
    amark_dialect_destroy(dialect);
}

/* ---- コンテナの後の続行（5.2） ---- */

NAOS_TEST(container_start_continues_on_the_same_line)
{
    test_expect_blocks(LIT("> > a"), "(document (block_quote (block_quote (paragraph (text \"a\")))))");
    test_expect_blocks(LIT(">>a"), "(document (block_quote (block_quote (paragraph (text \"a\")))))");
    test_expect_blocks(LIT("> - a"), "(document (block_quote (list bullet tight (item (paragraph (text \"a\"))))))");
    test_expect_blocks(LIT("- > # h"),
                       "(document (list bullet tight (item (block_quote (heading level=1 (text \"h\"))))))");
}

/* ---- 葉と行全体の処理（5.3、6.3） ---- */

NAOS_TEST(leaf_stops_starts_and_receives_the_rest)
{
    /* LEAF: 以降の開始判定をせず、行の残りを内容の扱い（RAW）に従って渡す */
    test_expect_blocks(LIT("    > a"), "(document (code_block \"> a\\n\"))");
    test_expect_blocks(LIT("<div> > a"), "(document (html_block \"<div> > a\\n\"))");

    /* LINE_DONE: 行の残りを渡さない（見出しの内容は add_content の 1 行だけ） */
    test_expect_blocks(LIT("# > a"), "(document (heading level=1 (text \"> a\")))");
    test_expect_blocks(LIT("## a\nb"), "(document (heading level=2 (text \"a\")) (paragraph (text \"b\")))");
    test_expect_blocks(LIT("```info\na"), "(document (code_block info=\"info\" \"a\\n\"))");
}

NAOS_TEST(four_content_modes)
{
    amark_dialect_t *dialect = test_block_dialect();

    /* BLOCKS は子のブロック、RAW は行、INLINE はインライン内容 */
    test_expect(
        dialect, LIT("> a\n> ```\n> x\n> ```\n> # h"),
        "(document (block_quote (paragraph (text \"a\")) (code_block \"x\\n\") (heading level=1 (text \"h\"))))");
    amark_dialect_destroy(dialect);

    /* NONE: 内容を持たない。LEAF の後の空行でない残りは、受け入れる祖先の下の段落になる */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
    test_add_one(dialect, "rule_ext", test_syntax_block(TEST_BLOCK_RULE));
    test_expect(dialect, LIT("***\n*** x\n***  "),
                "(document (thematic_break) (thematic_break) (paragraph (text \"x\")) (thematic_break))");
    amark_dialect_destroy(dialect);
}

/* ---- 文脈の値と位置の復元（5.4、5.5、3.6） ---- */

NAOS_TEST(start_receives_line_position_column_indent_and_blank)
{
    amark_dialect_t *dialect = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, test_syntax_add_block_extensions(dialect));
    test_add_one(dialect, "rec_two", test_syntax_block(TEST_BLOCK_RECORD_C));

    /* 字下げ（タブは 4 桁ごと）と空行 */
    test_expect_log(dialect, LIT("  x"), "rec_c@0,0,2 ");
    test_expect_log(dialect, LIT(" \t"), "rec_c@0,0,4,blank ");
    test_expect_log(dialect, LIT(" \t\tx"), ""); /* 字下げ 8 桁: 字下げコードが先に開く */
    test_expect_log(dialect, LIT("  "), "rec_c@0,0,2,blank ");

    /* 引用の後: タブの部分消費（桁 1 のタブの 1 桁を消費し、残り 2 桁が字下げに数えられる） */
    test_expect_log(dialect, LIT(">\tx"), "rec_c@1,2,2 ");
    test_expect_log(dialect, LIT("> x"), "rec_c@2,2,0 ");
    test_expect_log(dialect, LIT(">"), "rec_c@1,1,0,blank ");
    test_expect_log(dialect, LIT("> > \xE3\x81\x82"), "rec_c@4,4,0 ");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(position_is_restored_when_start_does_not_open)
{
    amark_dialect_t *dialect = test_record_dialect();

    /* rec_a は記録の後で 2 桁読み進めて NONE を返す。次の rec_c は元の位置を見る */
    test_expect_log(dialect, LIT("abc"), "rec_b@0,0,0 rec_d@0,0,0 rec_a@0,0,0 rec_c@0,0,0 ");

    /* タブの部分消費も戻る */
    test_expect_log(dialect, LIT("\tx"), "rec_b@0,0,4 rec_d@0,0,4 rec_a@0,0,4 rec_c@0,0,4 ");
    test_expect(dialect, LIT("abc"), "(document (paragraph (text \"abc\")))");
    amark_dialect_destroy(dialect);

    /* 記号を読み進めてから NONE を返した項目の開始判定の位置も戻る */
    test_expect_blocks(LIT("-x\n#x\n``x"), "(document (paragraph (text \"-x\\n#x\\n``x\")))");
}

/* ---- 子の受け入れ（5.6、5.7） ---- */

NAOS_TEST(unaccepting_containers_are_closed_before_adding)
{
    /* リストは見出しを受け入れない（項目は継続せず、リストを閉じて文書に加える） */
    test_expect_blocks(LIT("- a\n# h"),
                       "(document (list bullet tight (item (paragraph (text \"a\")))) (heading level=1 (text \"h\")))");

    /* 段落は見出しを受け入れない（中断） */
    test_expect_blocks(LIT("a\n# h"), "(document (paragraph (text \"a\")) (heading level=1 (text \"h\")))");

    /* 項目が継続すれば項目の中に加える */
    test_expect_blocks(LIT("- a\n  # h"),
                       "(document (list bullet tight (item (paragraph (text \"a\")) (heading level=1 (text \"h\")))))");

    /* 項目が継続しなくてもリストが継続すれば、項目だけを閉じてリストに次の項目を加える */
    test_expect_blocks(
        LIT("- a\n- b"),
        "(document (list bullet tight (item (paragraph (text \"a\"))) (item (paragraph (text \"b\")))))");
}

NAOS_TEST(can_contain_override_is_used)
{
    /* aside は見出しを受け入れない（node-tree の規則では受け入れる） */
    test_expect_blocks(LIT("+ a\n+ # h\n+ b"),
                       "(document (aside (paragraph (text \"a\"))) (heading level=1 (text \"h\")) "
                       "(aside (paragraph (text \"b\"))))");
    test_expect_blocks(LIT("+ # h"), "(document (aside) (heading level=1 (text \"h\")))");

    /* 上書きの規則が受け入れるものは子にする */
    test_expect_blocks(LIT("+ > b\n+ ```\n+ c"),
                       "(document (aside (block_quote (paragraph (text \"b\"))) (code_block \"c\\n\")))");

    /* 上書きのない引用は見出しを受け入れる */
    test_expect_blocks(LIT("> a\n> # h"),
                       "(document (block_quote (paragraph (text \"a\")) (heading level=1 (text \"h\"))))");
}

/* ---- 他の拡張の構文での open（5.8） ---- */

NAOS_TEST(start_opens_a_syntax_of_another_extension)
{
    amark_dialect_t *dialect = NULL;
    amark_node_t *doc = NULL;

    /* 項目（拡張 test_syntax）の開始判定がリスト（拡張 test_syntax_list）と項目を開く */
    test_expect_blocks(LIT("- a\n- b\n\nc"), "(document (list bullet tight (item (paragraph (text \"a\"))) "
                                             "(item (paragraph (text \"b\")))) (paragraph (text \"c\")))");

    /* リストの構文が方言にないと、その open は契約違反で解析が失敗する */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
    test_add_one(dialect, "only_item", test_syntax_block(TEST_BLOCK_ITEM));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_parser_parse(dialect, LIT("- a"), NULL, &doc));
    NAOS_CHECK_NULL(doc);
    amark_dialect_destroy(dialect);
}

/* ---- 継続の順序とクローズの時期（6.1、6.7） ---- */

NAOS_TEST(continuation_order_and_close_timing)
{
    amark_dialect_t *dialect = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, test_syntax_add_block_extensions(dialect));
    test_add_one(dialect, "rec_two", test_syntax_block(TEST_BLOCK_RECORD_C));

    /*
     * 2 行目: 外側から継続判定し、継続しなかった内側（2）は、開始判定の後で閉じる（行の残りが空行なので
     * 遅延継続にならない）。文書の終わりでは内側から閉じる。クローズ時処理の後に状態の後片付けを 1 回呼ぶ
     */
    test_syntax_state_reset();
    test_expect_log(
        dialect, LIT("%%a\n%\n%b"),
        "open1 open2 rec_c@2,2,0 cont1 cont2 rec_c@1,1,0,blank fin2() drop2 cont1 rec_c@1,1,0 fin1() drop1 ");
    test_expect(dialect, LIT("%%a\n%\n%b"), "(document (box (box (paragraph (text \"a\"))) (paragraph (text \"b\"))))");

    /* すべて継続した行は閉じない */
    test_syntax_state_reset();
    test_expect_log(dialect, LIT("%%a\n%%b"),
                    "open1 open2 rec_c@2,2,0 cont1 cont2 rec_c@2,2,0 fin2() drop2 fin1() drop1 ");

    /*
     * ブロックが開く行では、最初の open の直前に未一致のブロックを閉じる（見出しが開いたので rec_c は
     * 呼ばれない）。3 行目では trace 1 が継続せず、内側の見出しとともに開始判定の後で閉じる
     */
    test_syntax_state_reset();
    test_expect_log(dialect, LIT("%%a\n%# h\nc"),
                    "open1 open2 rec_c@2,2,0 cont1 cont2 fin2() drop2 cont1 rec_c@0,0,0 heading(h) fin1() drop1 ");
    test_syntax_state_reset();
    test_expect_log(dialect, LIT("%%a\n%%%b"),
                    "open1 open2 rec_c@2,2,0 cont1 cont2 open3 rec_c@3,3,0 fin3() drop3 fin2() drop2 fin1() drop1 ");

    /* 文書の終わり: 開いているすべてのブロックを内側から閉じる */
    test_syntax_state_reset();
    test_expect_log(dialect, LIT("%%%"), "open1 open2 open3 rec_c@3,3,0,blank fin3() drop3 fin2() drop2 fin1() drop1 ");
    test_expect_blocks(LIT("> ```\n> x"), "(document (block_quote (code_block \"x\\n\")))");
    amark_dialect_destroy(dialect);
}

/* ---- 閉じフェンスと RAW（6.2、6.4） ---- */

NAOS_TEST(close_result_consumes_the_line)
{
    test_expect_blocks(LIT("```\ncode\n```\nafter"),
                       "(document (code_block \"code\\n\") (paragraph (text \"after\")))");
    test_expect_blocks(LIT("````\n```\n````  \n"), "(document (code_block \"```\\n\"))");
    test_expect_blocks(LIT("> ```\n> x\n> ```\n> y"),
                       "(document (block_quote (code_block \"x\\n\") (paragraph (text \"y\"))))");

    /* 閉じの行は内側のブロックを閉じるだけで、外側は開いたまま */
    test_expect_blocks(LIT("- ```\n  x\n  ```\n  y"),
                       "(document (list bullet tight (item (code_block \"x\\n\") (paragraph (text \"y\")))))");
}

NAOS_TEST(no_start_inside_raw_block)
{
    amark_dialect_t *dialect = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, test_syntax_add_block_extensions(dialect));
    test_add_one(dialect, "rec_two", test_syntax_block(TEST_BLOCK_RECORD_C));

    /* フェンスの中の行では開始判定を呼ばない（rec_c は最後の行だけ） */
    test_expect_log(dialect, LIT("```\n# x\n> y\n- z\n```\nw"), "rec_c@0,0,0 ");
    test_expect(dialect, LIT("```\n# x\n> y\n- z\n```\nw"),
                "(document (code_block \"# x\\n> y\\n- z\\n\") (paragraph (text \"w\")))");

    /* 字下げコードと HTML ブロックの中も同じ */
    test_expect_log(dialect, LIT("    a\n    # b"), "");
    test_expect(dialect, LIT("    a\n    # b\n\n      c\n"), "(document (code_block \"a\\n# b\\n\\n  c\\n\"))");
    test_expect(dialect, LIT("<div>\n# x\n> y"), "(document (html_block \"<div>\\n# x\\n> y\\n\"))");
    amark_dialect_destroy(dialect);
}

/* ---- タブの部分消費の残り（3.6、6.5） ---- */

NAOS_TEST(tab_remainder_appears_as_spaces_in_raw_content)
{
    /* 引用の後のタブの残り 2 桁と次のタブの残り 2 桁が字下げコードの内容に空白として現れる */
    test_expect_blocks(LIT(">\t\tfoo"), "(document (block_quote (code_block \"  foo\\n\")))");
    test_expect_blocks(LIT("-\t\tfoo"), "(document (list bullet tight (item (code_block \"  foo\\n\"))))");

    /* フェンスの中の行: 引用の後の部分消費の残り */
    test_expect_blocks(LIT("> ```\n>\tx\n> ```"), "(document (block_quote (code_block \"  x\\n\")))");

    /* 字下げコードの中のタブはそのまま */
    test_expect_blocks(LIT("\tx\ty"), "(document (code_block \"x\\ty\\n\"))");
}

/* ---- クローズ時処理の内容（6.6） ---- */

NAOS_TEST(finalize_receives_content)
{
    amark_dialect_t *dialect = test_block_dialect();

    /* RAW: 各行の末尾に \n */
    test_expect(dialect, LIT("```\na\n\n b\n```"), "(document (code_block \"a\\n\\n b\\n\"))");

    /* INLINE: 行を \n で連結（末尾の改行なし） */
    test_expect_log(dialect, LIT("#  t  \n#\n> # u"), "heading(t) heading() heading(u) ");

    /* BLOCKS: 空 */
    test_syntax_state_reset();
    test_expect_log(dialect, LIT("% a\n%\n% b"), "open1 cont1 cont1 fin1() drop1 ");

    /* 行の後のクローズ: 開始の行と継続の行で終了条件があれば、その行を加えてから閉じる */
    test_expect(dialect, LIT("<!-- x -->\nnext"),
                "(document (html_block \"<!-- x -->\\n\") (paragraph (text \"next\")))");
    test_expect(dialect, LIT("<div>\n<p>\n-->\nafter"),
                "(document (html_block \"<div>\\n<p>\\n-->\\n\") (paragraph (text \"after\")))");
    test_expect(dialect, LIT("> <a -->\n> b"),
                "(document (block_quote (html_block \"<a -->\\n\") (paragraph (text \"b\"))))");
    amark_dialect_destroy(dialect);
}

/* ---- ブロックの状態の後片付け（6.8） ---- */

/* 状態を持つブロック（trace、項目、フェンス）を開いたままにする入力 */
static const char test_open_states_input[] = "%a\n- b\n  ```\n  c";

NAOS_TEST(block_state_is_destroyed_once)
{
    amark_dialect_t *dialect = test_block_dialect();
    amark_parser_t *parser = NULL;
    amark_node_t *doc = NULL;

    /* 正常: 閉じた後に 1 回 */
    test_syntax_state_reset();
    test_expect(dialect, LIT("%a\n- b\n  ```\n  c\n  ```\n- d\n%e"),
                "(document (box (paragraph (text \"a\"))) (list bullet tight (item (paragraph (text \"b\")) "
                "(code_block \"c\\n\")) (item (paragraph (text \"d\")))) (box (paragraph (text \"e\"))))");
    NAOS_CHECK_UINT_EQ(5u, test_syntax_state_created());
    test_check_states_balanced();

    /* 文書の終わりで閉じる */
    test_syntax_state_reset();
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(dialect, LIT(test_open_states_input), NULL, &doc));
    amark_node_destroy(doc);
    NAOS_CHECK_UINT_EQ(3u, test_syntax_state_created());
    test_check_states_balanced();

    /* リセット: 閉じられずに捨てられる状態を 1 回ずつ */
    test_syntax_state_reset();
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_create(dialect, NULL, &parser));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, LIT(test_open_states_input)));
    NAOS_CHECK_UINT_EQ(3u, test_syntax_state_created());
    NAOS_CHECK_UINT_EQ(1u, test_syntax_state_destroyed()); /* 2 行目で閉じた trace だけ */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_reset(parser));
    NAOS_CHECK_UINT_EQ(3u, test_syntax_state_destroyed());
    test_syntax_log_reset();
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, LIT(test_open_states_input)));

    /* 破棄 */
    amark_parser_destroy(parser);
    test_check_states_balanced();

    amark_dialect_destroy(dialect);
}

NAOS_TEST(block_state_is_destroyed_once_on_failure)
{
    amark_dialect_t *dialect = test_block_dialect();
    amark_parser_t *parser = NULL;
    amark_node_t *doc = NULL;
    const amark_block_syntax_t *violation[2];

    violation[0] = test_syntax_violation(TEST_VIOLATION_LEAF_WITHOUT_OPEN);
    violation[1] = test_syntax_violation_leaf();
    NAOS_REQUIRE_INT_EQ(AMARK_OK, test_syntax_add_extension(dialect, "test_violation", violation, 2));

    test_syntax_state_reset();
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_create(dialect, NULL, &parser));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, LIT(test_open_states_input)));
    NAOS_CHECK_UINT_EQ(3u, test_syntax_state_created());
    NAOS_CHECK_UINT_EQ(1u, test_syntax_state_destroyed());

    /* フェンスの外へ出てから契約違反の構文が始まる行で失敗し、開いていた状態をすべて後片付けする */
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_parser_feed(parser, LIT("\n  ```\n! x\n")));
    test_check_states_balanced();
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_STATE, amark_parser_finish(parser, &doc));
    NAOS_CHECK_NULL(doc);

    /* リセット後は再び解析できる */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_reset(parser));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, LIT("- a")));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_finish(parser, &doc));
    amark_node_destroy(doc);
    amark_parser_destroy(parser);
    test_check_states_balanced();

    amark_dialect_destroy(dialect);
}

/* ---- 契約違反（5.8、15.2 の 1 回の開始で開ける数、エラー処理） ---- */

NAOS_TEST(contract_violations_fail_the_parse)
{
    int kind;

    for (kind = 0; kind < (int)TEST_VIOLATION_COUNT; kind++)
    {
        amark_dialect_t *dialect = NULL;
        amark_node_t *doc = NULL;
        const amark_block_syntax_t *syntaxes[2];
        amark_error_t expected =
            (kind == (int)TEST_VIOLATION_INVALID_CHILD) ? AMARK_ERROR_INVALID_CHILD : AMARK_ERROR_INVALID_ARGUMENT;

        NAOS_TRACE_PUSH("violation %d", kind);
        syntaxes[0] = test_syntax_violation((test_violation_t)kind);
        syntaxes[1] = test_syntax_violation_leaf();
        NAOS_REQUIRE_NOT_NULL(syntaxes[0]);

        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, test_syntax_add_extension(dialect, "test_violation", syntaxes, 2));
        test_syntax_state_reset();
        NAOS_CHECK_INT_EQ(expected, amark_parser_parse(dialect, LIT("! a\n! b\n"), NULL, &doc));
        NAOS_CHECK_NULL(doc);
        NAOS_CHECK_UINT_EQ(test_syntax_state_created(), test_syntax_state_destroyed());
        amark_dialect_destroy(dialect);
        NAOS_TRACE_POP();
    }
}

NAOS_TEST(context_functions_outside_start_are_rejected)
{
    amark_node_t *node = NULL;

    /* 文脈なしの open も所有を引き取ってノードを破棄する */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create(AMARK_NODE_BLOCK_QUOTE, &node));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_block_context_open(NULL, test_syntax_block(TEST_BLOCK_QUOTE), node, NULL));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_block_context_open(NULL, NULL, NULL, NULL));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_block_context_add_content(NULL, amark_slice_from_cstr("x")));
    NAOS_CHECK_NULL(amark_block_context_get_container(NULL));
    amark_block_context_close_after_line(NULL);
}

/* ---- 深さの上限（15.2） ---- */

NAOS_TEST(nesting_depth_limit_stops_start_trials)
{
    amark_dialect_t *dialect = test_block_dialect();
    amark_parser_options_t opts;

    amark_parser_options_init(&opts);
    opts.max_nesting_depth = 2;

    /* 深さ 2 に達したら開始判定をやめ、行の残りを段落にする */
    test_expect_with(dialect, &opts, LIT("> > > # a"),
                     "(document (block_quote (block_quote (paragraph (text \"> # a\")))))");

    /* 次の行では継続したブロックの深さから数える */
    test_expect_with(dialect, &opts, LIT("> a\n>\n> > > b"),
                     "(document (block_quote (paragraph (text \"a\")) (block_quote (paragraph (text \"> b\")))))");

    /* 1 回の開始判定で 2 つ開く項目は上限を 1 つ超えうる（試行は深さが上限未満のときだけ） */
    opts.max_nesting_depth = 1;
    test_expect_with(dialect, &opts, LIT("- - a"), "(document (list bullet tight (item (paragraph (text \"- a\")))))");
    amark_dialect_destroy(dialect);
}

/* clang-format off */
NAOS_SUITE(block_syntax,
    NAOS_SET_SETUP(install_allocator),
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(starts_are_tried_in_priority_then_addition_order),
    NAOS_ADD_TEST(priority_change_is_reflected),
    NAOS_ADD_TEST(first_opening_syntax_is_adopted),
    NAOS_ADD_TEST(container_start_continues_on_the_same_line),
    NAOS_ADD_TEST(leaf_stops_starts_and_receives_the_rest),
    NAOS_ADD_TEST(four_content_modes),
    NAOS_ADD_TEST(start_receives_line_position_column_indent_and_blank),
    NAOS_ADD_TEST(position_is_restored_when_start_does_not_open),
    NAOS_ADD_TEST(unaccepting_containers_are_closed_before_adding),
    NAOS_ADD_TEST(can_contain_override_is_used),
    NAOS_ADD_TEST(start_opens_a_syntax_of_another_extension),
    NAOS_ADD_TEST(continuation_order_and_close_timing),
    NAOS_ADD_TEST(close_result_consumes_the_line),
    NAOS_ADD_TEST(no_start_inside_raw_block),
    NAOS_ADD_TEST(tab_remainder_appears_as_spaces_in_raw_content),
    NAOS_ADD_TEST(finalize_receives_content),
    NAOS_ADD_TEST(block_state_is_destroyed_once),
    NAOS_ADD_TEST(block_state_is_destroyed_once_on_failure),
    NAOS_ADD_TEST(contract_violations_fail_the_parse),
    NAOS_ADD_TEST(context_functions_outside_start_are_rejected),
    NAOS_ADD_TEST(nesting_depth_limit_stops_start_trials)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(block_syntax)
)
/* clang-format on */
