/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * タスクリスト項目の規則（src/syntax/syntax_task_list_item.c）のテスト。公開 API だけを呼ぶ。確かめること:
 * - 生成関数（要件 1.1、1.2、1.3）: 拡張名、1 つのノード種別 task_list_marker（INLINE、葉）、NULL の出力先と確保の
 *   失敗で不正な引数・確保の失敗のエラーになり出力先が変わらないこと、方言に追加して種別を名前で引けること、
 *   拡張名で方言から外せること
 * - インライン構文（要件 1.4、4.1〜4.4、10.9）: タスクリスト項目だけを足した CommonMark 方言で解析した木で、GFM 仕様の
 *   task list items の 2 例、番号付きリスト、`[X]`、引用の中のリスト、`[x]: /url` の定義がある場合、マーカーの
 *   後と中の空白文字、項目の先頭のリンク参照定義の後のマーカーがタスクになり、マーカーだけの項目・空白のない
 *   `[ ]a`・段落の 2 行目のマーカー・項目の最初のブロックが段落でない場合・リスト項目の外の段落がテキストのままで
 *   あること（仕様の解釈の記録: 引用の中のリストのタスク、タスクのマーカーの後、マーカーの中の空白文字、項目の
 *   最初のブロックが段落でない、項目の先頭のリンク参照定義）。どの入力も 1 バイトずつ供給して同じ木になり、
 *   規則を外した方言（CommonMark の方言そのもの）ではマーカーを含まないこと。マーカーのチェック状態は
 *   アクセサで読んで確かめる
 * - アクセサ（要件 4.5）: マーカーの状態の読み書き、項目の状態の取得、項目の状態の設定（マーカーの作成・書き換え・
 *   除去）と、その結果が木に反映されること、引数の検査、確保の失敗で木が変わらないこと
 */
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

/* 文字列リテラルの slice */
#define SLICE(s) amark_slice_make((s), sizeof(s) - 1)

/* マーカーの状態の列の最大の長さ（テストの入力のマーカーの数より大きい） */
#define TEST_STATES_MAX 32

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

/* ---- 生成関数とノード種別 ---- */

NAOS_TEST(create_rejects_null_and_reports_no_memory)
{
    amark_extension_t *ext = (amark_extension_t *)&ext;

    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_syntax_task_list_item_create(NULL));

    test_allocator_fail_after(0);
    NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, amark_syntax_task_list_item_create(&ext));
    test_allocator_never_fail();
    NAOS_CHECK_TRUE(ext == (amark_extension_t *)&ext);
}

NAOS_TEST(create_defines_inline_leaf_kind)
{
    amark_extension_t *ext = NULL;
    const amark_node_kind_t *kind;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_task_list_item_create(&ext));
    NAOS_CHECK_TRUE(amark_slice_equal(SLICE(AMARK_SYNTAX_TASK_LIST_ITEM_NAME), amark_extension_get_name(ext)));
    NAOS_CHECK_UINT_EQ(1u, amark_extension_get_kind_count(ext));

    kind = amark_extension_find_kind(ext, SLICE(AMARK_SYNTAX_TASK_LIST_MARKER_KIND_NAME));
    NAOS_REQUIRE_NOT_NULL(kind);
    NAOS_CHECK_INT_EQ(AMARK_NODE_EXTENSION, amark_node_kind_get_type(kind));
    NAOS_CHECK_INT_EQ(AMARK_NODE_CATEGORY_INLINE, amark_node_kind_get_category(kind));
    NAOS_CHECK_INT_EQ(AMARK_NODE_CONTENT_NONE, amark_node_kind_get_content(kind));

    /* 段落に置け、子を取らない */
    NAOS_CHECK_TRUE(amark_node_kind_can_contain(amark_node_kind_get_standard(AMARK_NODE_PARAGRAPH), kind));
    NAOS_CHECK_FALSE(amark_node_kind_can_contain(amark_node_kind_get_standard(AMARK_NODE_DOCUMENT), kind));
    NAOS_CHECK_FALSE(amark_node_kind_can_contain(kind, amark_node_kind_get_standard(AMARK_NODE_TEXT)));

    amark_extension_destroy(ext);
}

NAOS_TEST(kind_is_found_through_dialect)
{
    amark_extension_t *ext = NULL;
    amark_dialect_t *dialect = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_task_list_item_create(&ext));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_dialect_create(&dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, ext));

    NAOS_CHECK_TRUE(amark_dialect_find_kind(dialect, SLICE(AMARK_SYNTAX_TASK_LIST_MARKER_KIND_NAME)) ==
                    amark_extension_find_kind(ext, SLICE(AMARK_SYNTAX_TASK_LIST_MARKER_KIND_NAME)));

    /* 拡張名で方言から外せる */
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_dialect_remove_extension(dialect, SLICE(AMARK_SYNTAX_TASK_LIST_ITEM_NAME)));
    NAOS_CHECK_NULL(amark_dialect_find_kind(dialect, SLICE(AMARK_SYNTAX_TASK_LIST_MARKER_KIND_NAME)));

    amark_dialect_destroy(dialect);
}

/* ---- インライン構文 ---- */

/* CommonMark 方言を作り、with_rule ならタスクリスト項目の規則を足す */
static amark_dialect_t *test_dialect(bool with_rule)
{
    amark_dialect_t *dialect = NULL;
    amark_extension_t *ext = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_dialect_create(&dialect));
    if (with_rule)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_task_list_item_create(&ext));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, ext));
    }

    return dialect;
}

/* dialect で input を解析した文書。bytewise なら 1 バイトずつ供給する。amark_node_destroy で破棄する */
static amark_node_t *test_parse(amark_dialect_t *dialect, const char *input, bool bytewise)
{
    amark_parser_t *parser = NULL;
    amark_node_t *doc = NULL;
    size_t len = strlen(input);
    size_t i;

    if (!bytewise)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(dialect, input, len, NULL, &doc));
    }
    else
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_create(dialect, NULL, &parser));
        for (i = 0; i < len; i++)
        {
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, input + i, 1));
        }
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_finish(parser, &doc));
        amark_parser_destroy(parser);
    }

    return doc;
}

/* node が種別 task_list_marker か */
static bool test_is_marker(const amark_node_t *node)
{
    return amark_slice_equal(SLICE(AMARK_SYNTAX_TASK_LIST_MARKER_KIND_NAME),
                             amark_node_kind_get_name(amark_node_get_kind(node)));
}

/*
 * doc の中のマーカーのチェック状態（チェック済みは 'x'、未チェックは ' '）と、ITEM の状態（NONE は '-'、
 * 未チェックは 'o'、チェック済みは 'x'）を文書順に states へ書く。マーカーは "[x]" / "[ ]"、項目は 1 文字
 */
static void test_states(amark_node_t *doc, char states[TEST_STATES_MAX])
{
    amark_node_iter_t iter;
    amark_node_iter_event_t event;
    size_t len = 0;

    amark_node_iter_init(&iter, doc);
    while ((event = amark_node_iter_next(&iter)) != AMARK_NODE_ITER_DONE)
    {
        amark_node_t *node = amark_node_iter_get_node(&iter);

        if (event != AMARK_NODE_ITER_ENTER)
        {
            continue;
        }
        NAOS_REQUIRE_TRUE((len + 4) < TEST_STATES_MAX);
        if (test_is_marker(node))
        {
            states[len++] = '[';
            states[len++] = amark_syntax_task_list_marker_is_checked(node) ? 'x' : ' ';
            states[len++] = ']';
        }
        else if (amark_node_get_type(node) == AMARK_NODE_ITEM)
        {
            switch (amark_syntax_task_list_item_get_state(node))
            {
            case AMARK_SYNTAX_TASK_UNCHECKED:
                states[len++] = 'o';
                break;
            case AMARK_SYNTAX_TASK_CHECKED:
                states[len++] = 'x';
                break;
            default:
                states[len++] = '-';
                break;
            }
        }
    }
    states[len] = '\0';
}

/* dialect で input を解析し、ダンプが expected、状態の列が states と一致する */
static void test_expect_parse(amark_dialect_t *dialect, const char *input, bool bytewise, const char *expected,
                              const char *states)
{
    amark_node_t *doc = test_parse(dialect, input, bytewise);
    char actual_states[TEST_STATES_MAX];
    char *dump = test_tree_dump_create(doc);

    NAOS_REQUIRE_NOT_NULL(dump);
    NAOS_CHECK_STR_EQ(expected, dump);
    test_tree_dump_free(dump);

    test_states(doc, actual_states);
    NAOS_CHECK_STR_EQ(states, actual_states);

    amark_node_destroy(doc);
}

/*
 * input をタスクリスト項目を足した CommonMark 方言で解析したダンプと状態の列が、一括でも 1 バイトずつの供給でも
 * expected と states に一致する。規則を外した方言（CommonMark 方言）のダンプはマーカーを含まず、without が NULL で
 * なければ without と一致する（NULL なら expected と一致する）
 */
static void test_expect(const char *input, const char *expected, const char *states, const char *without)
{
    amark_dialect_t *with_rule = test_dialect(true);
    amark_dialect_t *without_rule = test_dialect(false);
    amark_node_t *doc;
    char *dump;

    test_expect_parse(with_rule, input, false, expected, states);
    test_expect_parse(with_rule, input, true, expected, states);

    doc = test_parse(without_rule, input, false);
    dump = test_tree_dump_create(doc);
    NAOS_REQUIRE_NOT_NULL(dump);
    NAOS_CHECK_NULL(strstr(dump, "(task_list_marker"));
    NAOS_CHECK_STR_EQ((without != NULL) ? without : expected, dump);
    test_tree_dump_free(dump);
    amark_node_destroy(doc);

    amark_dialect_destroy(without_rule);
    amark_dialect_destroy(with_rule);
}

/* GFM 仕様の task list items の 2 例（spec-0.29.0.gfm.14.txt の Task list items (extension)） */
NAOS_TEST(spec_examples)
{
    test_expect("- [ ] foo\n- [x] bar\n",
                "(document (list bullet tight (item (paragraph (task_list_marker) (text \"foo\"))) "
                "(item (paragraph (task_list_marker) (text \"bar\")))))",
                "o[ ]x[x]",
                "(document (list bullet tight (item (paragraph (text \"[ ] foo\"))) "
                "(item (paragraph (text \"[x] bar\")))))");

    test_expect("- [x] foo\n  - [ ] bar\n  - [x] baz\n- [ ] bim\n",
                "(document (list bullet tight (item (paragraph (task_list_marker) (text \"foo\")) "
                "(list bullet tight (item (paragraph (task_list_marker) (text \"bar\"))) "
                "(item (paragraph (task_list_marker) (text \"baz\"))))) "
                "(item (paragraph (task_list_marker) (text \"bim\")))))",
                "x[x]o[ ]x[x]o[ ]",
                "(document (list bullet tight (item (paragraph (text \"[x] foo\")) "
                "(list bullet tight (item (paragraph (text \"[ ] bar\"))) "
                "(item (paragraph (text \"[x] baz\"))))) (item (paragraph (text \"[ ] bim\")))))");
}

/* 番号付きリスト、`[X]`、深い入れ子、引用の中のリスト（要件 4.2、4.4。仕様の解釈の記録: 引用の中のリストのタスク） */
NAOS_TEST(list_kinds_nesting_and_block_quotes)
{
    test_expect("1. [X] a\n2. [ ] b\n",
                "(document (list ordered start=1 tight "
                "(item (paragraph (task_list_marker) (text \"a\"))) "
                "(item (paragraph (task_list_marker) (text \"b\")))))",
                "x[x]o[ ]",
                "(document (list ordered start=1 tight (item (paragraph (text \"[X] a\"))) "
                "(item (paragraph (text \"[ ] b\")))))");

    test_expect("- a\n  1) b\n     * [x] c\n",
                "(document (list bullet tight (item (paragraph (text \"a\")) "
                "(list ordered start=1 tight (item (paragraph (text \"b\")) "
                "(list bullet tight (item (paragraph (task_list_marker) (text \"c\")))))))))",
                "--x[x]",
                "(document (list bullet tight (item (paragraph (text \"a\")) "
                "(list ordered start=1 tight (item (paragraph (text \"b\")) "
                "(list bullet tight (item (paragraph (text \"[x] c\")))))))))");

    test_expect("> - [x] a\n> - b\n",
                "(document (block_quote (list bullet tight "
                "(item (paragraph (task_list_marker) (text \"a\"))) (item (paragraph (text \"b\"))))))",
                "x[x]-",
                "(document (block_quote (list bullet tight (item (paragraph (text \"[x] a\"))) "
                "(item (paragraph (text \"b\"))))))");

    /* loose なリストでも最初の段落の先頭だけがマーカーになる */
    test_expect("- [ ] a\n\n  [x] b\n",
                "(document (list bullet loose (item (paragraph (task_list_marker) (text \"a\")) "
                "(paragraph (text \"[x] b\")))))",
                "o[ ]",
                "(document (list bullet loose (item (paragraph (text \"[ ] a\")) "
                "(paragraph (text \"[x] b\")))))");
}

/* マーカーはリンクの規則より先に解釈され、同じラベルの定義があってもタスクになる */
NAOS_TEST(marker_precedes_links)
{
    test_expect("[x]: /url\n\n- [x] foo\n",
                "(document (list bullet tight (item (paragraph (task_list_marker) (text \"foo\")))))", "x[x]",
                "(document (list bullet tight (item (paragraph "
                "(link url=\"/url\" (text \"x\")) (text \" foo\")))))");

    /* マーカーの後が空白でなければリンクの規則が処理する */
    test_expect("- [x](/u) a\n",
                "(document (list bullet tight (item (paragraph (link url=\"/u\" (text \"x\")) "
                "(text \" a\")))))",
                "-", NULL);

    /* 2 つ目のマーカーの形はマーカーにならず、定義があればリンクになる */
    test_expect("[x]: /url\n\n- [ ] [x] a\n",
                "(document (list bullet tight (item (paragraph (task_list_marker) "
                "(link url=\"/url\" (text \"x\")) (text \" a\")))))",
                "o[ ]",
                "(document (list bullet tight (item (paragraph (text \"[ ] \") "
                "(link url=\"/url\" (text \"x\")) (text \" a\")))))");

    /* 内容はマーカーの後もインラインとして解釈される */
    test_expect("- [ ] *a*\n",
                "(document (list bullet tight (item (paragraph (task_list_marker) (emphasis (text \"a\"))))))", "o[ ]",
                "(document (list bullet tight (item (paragraph (text \"[ ] \") (emphasis (text \"a\"))))))");
}

/* マーカーの後の空白（仕様の解釈の記録: タスクのマーカーの後）。続く空白文字はすべて読み進める */
NAOS_TEST(whitespace_after_marker)
{
    test_expect("-  [x]   a\n", "(document (list bullet tight (item (paragraph (task_list_marker) (text \"a\")))))",
                "x[x]", "(document (list bullet tight (item (paragraph (text \"[x]   a\")))))");

    test_expect("- [ ]\tb\n", "(document (list bullet tight (item (paragraph (task_list_marker) (text \"b\")))))",
                "o[ ]", "(document (list bullet tight (item (paragraph (text \"[ ]\\tb\")))))");

    /* 括弧の中のタブは空白文字なので未チェック（仕様の解釈の記録: マーカーの中の空白文字） */
    test_expect("- [\t] b\n", "(document (list bullet tight (item (paragraph (task_list_marker) (text \"b\")))))",
                "o[ ]", "(document (list bullet tight (item (paragraph (text \"[\\t] b\")))))");

    /* 括弧の中の改行も空白文字なので未チェック（仕様の解釈の記録: マーカーの中の空白文字） */
    test_expect("- [\n  ] b\n", "(document (list bullet tight (item (paragraph (task_list_marker) (text \"b\")))))",
                "o[ ]", "(document (list bullet tight (item (paragraph (text \"[\") (soft_break) (text \"] b\")))))");

    /* 改行も空白文字であり、マーカーの後の改行は読み進める（仕様の解釈の記録: タスクのマーカーの後） */
    test_expect("- [x]\n  b\n", "(document (list bullet tight (item (paragraph (task_list_marker) (text \"b\")))))",
                "x[x]",
                "(document (list bullet tight (item (paragraph (text \"[x]\") (soft_break) "
                "(text \"b\")))))");
}

/* タスクにならない入力はテキストのまま（要件 4.3。仕様の解釈の記録: タスクのマーカーの後） */
NAOS_TEST(non_tasks_remain_text)
{
    /* マーカーだけの項目（行末の空白は段落の内容から除かれる。仕様の解釈の記録: タスクのマーカーの後） */
    test_expect("- [ ]\n", "(document (list bullet tight (item (paragraph (text \"[ ]\")))))", "-", NULL);
    test_expect("- [x]   \n", "(document (list bullet tight (item (paragraph (text \"[x]\")))))", "-", NULL);

    /* マーカーの後に空白がない */
    test_expect("- [ ]a\n", "(document (list bullet tight (item (paragraph (text \"[ ]a\")))))", "-", NULL);

    /* 括弧の中が空白でも x でもない、または長さが違う */
    test_expect("- [y] a\n", "(document (list bullet tight (item (paragraph (text \"[y] a\")))))", "-", NULL);
    test_expect("- [] a\n", "(document (list bullet tight (item (paragraph (text \"[] a\")))))", "-", NULL);
    test_expect("- [  ] a\n", "(document (list bullet tight (item (paragraph (text \"[  ] a\")))))", "-", NULL);
    test_expect("- [x\n", "(document (list bullet tight (item (paragraph (text \"[x\")))))", "-", NULL);

    /* 段落の 2 行目のマーカー */
    test_expect("- a\n  [ ] b\n",
                "(document (list bullet tight (item (paragraph (text \"a\") (soft_break) "
                "(text \"[ ] b\")))))",
                "-", NULL);

    /* 段落の途中のマーカー */
    test_expect("- a [x] b\n", "(document (list bullet tight (item (paragraph (text \"a [x] b\")))))", "-", NULL);

    /* 項目の最初のブロックが段落でない（仕様の解釈の記録: 項目の最初のブロックが段落でない） */
    test_expect("- [x] a\n  ---\n", "(document (list bullet tight (item (heading level=2 (text \"[x] a\")))))", "-",
                NULL);
    test_expect("- # [ ] a\n", "(document (list bullet tight (item (heading level=1 (text \"[ ] a\")))))", "-", NULL);
    test_expect("- > [x] a\n", "(document (list bullet tight (item (block_quote (paragraph (text \"[x] a\"))))))", "-",
                NULL);
    test_expect("- ```\n  x\n  ```\n  [x] a\n",
                "(document (list bullet tight (item (code_block \"x\\n\") (paragraph (text \"[x] a\")))))", "-", NULL);

    /* リスト項目の外の段落 */
    test_expect("[x] a\n", "(document (paragraph (text \"[x] a\")))", "", NULL);
    test_expect("> [ ] a\n", "(document (block_quote (paragraph (text \"[ ] a\"))))", "", NULL);

    /* エスケープした括弧 */
    test_expect("- \\[x] a\n", "(document (list bullet tight (item (paragraph (text \"[x] a\")))))", "-", NULL);
}

/* 項目の先頭のリンク参照定義は木のブロックにならず、残りの段落の先頭のマーカーでタスクになる（仕様の解釈の記録:
 * 項目の先頭のリンク参照定義） */
NAOS_TEST(definition_at_item_start)
{
    test_expect("- [x]: /u\n  [ ] a\n",
                "(document (list bullet tight (item (paragraph (task_list_marker) (text \"a\")))))", "o[ ]",
                "(document (list bullet tight (item (paragraph (text \"[ ] a\")))))");
}

/* 確保の失敗は AMARK_ERROR_NO_MEMORY になり、漏れない */
NAOS_TEST(allocation_failure)
{
    static const char input[] = "- [x] a *b*\n- [ ] c\n  - [X] d\n";
    amark_dialect_t *dialect = test_dialect(true);
    amark_node_t *doc = NULL;
    size_t fail_at;
    bool succeeded = false;

    for (fail_at = 0; !succeeded; fail_at++)
    {
        amark_error_t err;

        doc = NULL;
        test_allocator_fail_after(fail_at);
        err = amark_parser_parse(dialect, input, sizeof(input) - 1, NULL, &doc);
        test_allocator_never_fail();
        if (err == AMARK_OK)
        {
            succeeded = true;
            amark_node_destroy(doc);
        }
        else
        {
            NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, err);
            NAOS_CHECK_NULL(doc);
        }
    }

    amark_dialect_destroy(dialect);
}

/* ---- アクセサ ---- */

/* doc のダンプが expected と一致する */
static void test_check_dump(amark_node_t *doc, const char *expected)
{
    char *dump = test_tree_dump_create(doc);

    NAOS_REQUIRE_NOT_NULL(dump);
    NAOS_CHECK_STR_EQ(expected, dump);
    test_tree_dump_free(dump);
}

/* 最初の子をたどった depth 段目のノード */
static amark_node_t *test_first_descendant(amark_node_t *node, size_t depth)
{
    while (depth > 0)
    {
        node = amark_node_get_first_child(node);
        NAOS_REQUIRE_NOT_NULL(node);
        depth--;
    }

    return node;
}

NAOS_TEST(marker_state_is_read_and_written)
{
    amark_dialect_t *dialect = test_dialect(true);
    amark_node_t *doc = test_parse(dialect, "- [ ] a\n- [x] b\n", false);
    amark_node_t *item = test_first_descendant(doc, 2);
    amark_node_t *marker = test_first_descendant(item, 2);
    amark_node_t *text = amark_node_get_next(marker);
    char states[TEST_STATES_MAX];

    NAOS_REQUIRE_TRUE(test_is_marker(marker));
    NAOS_CHECK_FALSE(amark_syntax_task_list_marker_is_checked(marker));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_syntax_task_list_marker_set_checked(marker, true));
    NAOS_CHECK_TRUE(amark_syntax_task_list_marker_is_checked(marker));
    NAOS_CHECK_INT_EQ(AMARK_SYNTAX_TASK_CHECKED, amark_syntax_task_list_item_get_state(item));
    test_states(doc, states);
    NAOS_CHECK_STR_EQ("x[x]x[x]", states);

    NAOS_CHECK_INT_EQ(AMARK_OK, amark_syntax_task_list_marker_set_checked(marker, false));
    NAOS_CHECK_FALSE(amark_syntax_task_list_marker_is_checked(marker));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_syntax_task_list_marker_set_checked(marker, false));
    NAOS_CHECK_INT_EQ(AMARK_SYNTAX_TASK_UNCHECKED, amark_syntax_task_list_item_get_state(item));

    /* 種別の合わないノードと NULL */
    NAOS_CHECK_FALSE(amark_syntax_task_list_marker_is_checked(NULL));
    NAOS_CHECK_FALSE(amark_syntax_task_list_marker_is_checked(text));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_syntax_task_list_marker_set_checked(NULL, true));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_syntax_task_list_marker_set_checked(text, true));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_syntax_task_list_marker_set_checked(item, true));

    amark_node_destroy(doc);
    amark_dialect_destroy(dialect);
}

NAOS_TEST(item_state_query_rejects_other_shapes)
{
    amark_dialect_t *dialect = test_dialect(true);
    amark_node_t *doc = test_parse(dialect, "- # a\n- b\n-\n", false);
    amark_node_t *list = amark_node_get_first_child(doc);
    amark_node_t *heading_item = amark_node_get_first_child(list);
    amark_node_t *text_item = amark_node_get_next(heading_item);
    amark_node_t *empty_item = amark_node_get_next(text_item);

    NAOS_CHECK_INT_EQ(AMARK_SYNTAX_TASK_NONE, amark_syntax_task_list_item_get_state(NULL));
    NAOS_CHECK_INT_EQ(AMARK_SYNTAX_TASK_NONE, amark_syntax_task_list_item_get_state(doc));
    NAOS_CHECK_INT_EQ(AMARK_SYNTAX_TASK_NONE, amark_syntax_task_list_item_get_state(list));
    NAOS_CHECK_INT_EQ(AMARK_SYNTAX_TASK_NONE, amark_syntax_task_list_item_get_state(heading_item));
    NAOS_CHECK_INT_EQ(AMARK_SYNTAX_TASK_NONE, amark_syntax_task_list_item_get_state(text_item));
    NAOS_CHECK_INT_EQ(AMARK_SYNTAX_TASK_NONE, amark_syntax_task_list_item_get_state(empty_item));

    amark_node_destroy(doc);
    amark_dialect_destroy(dialect);
}

NAOS_TEST(item_state_creates_rewrites_and_removes_marker)
{
    amark_dialect_t *dialect = test_dialect(true);
    const amark_node_kind_t *marker_kind =
        amark_dialect_find_kind(dialect, SLICE(AMARK_SYNTAX_TASK_LIST_MARKER_KIND_NAME));
    amark_node_t *doc = test_parse(dialect, "- a\n- [x] b\n", false);
    amark_node_t *item = test_first_descendant(doc, 2);
    amark_node_t *second = amark_node_get_next(item);
    char states[TEST_STATES_MAX];

    NAOS_REQUIRE_NOT_NULL(marker_kind);

    /* マーカーがなく NONE なら何もしない（marker_kind は不要） */
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_syntax_task_list_item_set_state(item, NULL, AMARK_SYNTAX_TASK_NONE));
    test_states(doc, states);
    NAOS_CHECK_STR_EQ("-x[x]", states);

    /* マーカーを作って最初の段落の先頭に挿入する */
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_syntax_task_list_item_set_state(item, marker_kind, AMARK_SYNTAX_TASK_CHECKED));
    test_check_dump(doc, "(document (list bullet tight (item (paragraph (task_list_marker) (text \"a\"))) "
                         "(item (paragraph (task_list_marker) (text \"b\")))))");
    test_states(doc, states);
    NAOS_CHECK_STR_EQ("x[x]x[x]", states);

    /* マーカーがあれば状態を書き換える（marker_kind は不要） */
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_syntax_task_list_item_set_state(item, NULL, AMARK_SYNTAX_TASK_UNCHECKED));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_syntax_task_list_item_set_state(second, NULL, AMARK_SYNTAX_TASK_UNCHECKED));
    test_states(doc, states);
    NAOS_CHECK_STR_EQ("o[ ]o[ ]", states);
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_syntax_task_list_item_set_state(second, NULL, AMARK_SYNTAX_TASK_CHECKED));
    test_states(doc, states);
    NAOS_CHECK_STR_EQ("o[ ]x[x]", states);

    /* NONE ならマーカーを取り除いて破棄する */
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_syntax_task_list_item_set_state(second, NULL, AMARK_SYNTAX_TASK_NONE));
    test_check_dump(doc, "(document (list bullet tight (item (paragraph (task_list_marker) (text \"a\"))) "
                         "(item (paragraph (text \"b\")))))");
    test_states(doc, states);
    NAOS_CHECK_STR_EQ("o[ ]-", states);

    /* 未チェックのマーカーを作る */
    NAOS_CHECK_INT_EQ(AMARK_OK,
                      amark_syntax_task_list_item_set_state(second, marker_kind, AMARK_SYNTAX_TASK_UNCHECKED));
    test_states(doc, states);
    NAOS_CHECK_STR_EQ("o[ ]o[ ]", states);

    amark_node_destroy(doc);
    amark_dialect_destroy(dialect);
}

NAOS_TEST(item_state_rejects_invalid_arguments)
{
    amark_dialect_t *dialect = test_dialect(true);
    const amark_node_kind_t *marker_kind =
        amark_dialect_find_kind(dialect, SLICE(AMARK_SYNTAX_TASK_LIST_MARKER_KIND_NAME));
    amark_node_t *doc = test_parse(dialect, "- a\n- # b\n-\n- [x] c\n", false);
    amark_node_t *list = amark_node_get_first_child(doc);
    amark_node_t *item = amark_node_get_first_child(list);
    amark_node_t *heading_item = amark_node_get_next(item);
    amark_node_t *empty_item = amark_node_get_next(heading_item);
    amark_node_t *task_item = amark_node_get_next(empty_item);
    amark_extension_t *other_ext = NULL;
    const amark_node_kind_t *other_kind;
    const char *expected = "(document (list bullet tight (item (paragraph (text \"a\"))) "
                           "(item (heading level=1 (text \"b\"))) (item) "
                           "(item (paragraph (task_list_marker) (text \"c\")))))";

    NAOS_REQUIRE_NOT_NULL(marker_kind);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_strikethrough_create(&other_ext));
    other_kind = amark_extension_find_kind(other_ext, SLICE(AMARK_SYNTAX_STRIKETHROUGH_KIND_NAME));
    NAOS_REQUIRE_NOT_NULL(other_kind);

    /* item が NULL、標準の ITEM でない */
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_syntax_task_list_item_set_state(NULL, marker_kind, AMARK_SYNTAX_TASK_CHECKED));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_syntax_task_list_item_set_state(list, marker_kind, AMARK_SYNTAX_TASK_CHECKED));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_syntax_task_list_item_set_state(doc, marker_kind, AMARK_SYNTAX_TASK_NONE));

    /* 最初の子が段落でない（NONE でも同じ） */
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_syntax_task_list_item_set_state(heading_item, marker_kind, AMARK_SYNTAX_TASK_CHECKED));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_syntax_task_list_item_set_state(heading_item, NULL, AMARK_SYNTAX_TASK_NONE));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_syntax_task_list_item_set_state(empty_item, marker_kind, AMARK_SYNTAX_TASK_UNCHECKED));

    /* 列挙の範囲外 */
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_syntax_task_list_item_set_state(item, marker_kind, (amark_syntax_task_state_t)3));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_syntax_task_list_item_set_state(task_item, NULL, (amark_syntax_task_state_t)-1));

    /* マーカーを作るときの marker_kind が NULL、または名前が task_list_marker でない */
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_syntax_task_list_item_set_state(item, NULL, AMARK_SYNTAX_TASK_CHECKED));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_syntax_task_list_item_set_state(item, other_kind, AMARK_SYNTAX_TASK_UNCHECKED));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_syntax_task_list_item_set_state(item, amark_node_kind_get_standard(AMARK_NODE_TEXT),
                                                            AMARK_SYNTAX_TASK_UNCHECKED));

    /* どの失敗でも木は変わらない */
    test_check_dump(doc, expected);
    NAOS_CHECK_TRUE(amark_syntax_task_list_marker_is_checked(test_first_descendant(task_item, 2)));

    /* マーカーの確保の失敗 */
    test_allocator_fail_after(0);
    NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY,
                      amark_syntax_task_list_item_set_state(item, marker_kind, AMARK_SYNTAX_TASK_CHECKED));
    test_allocator_never_fail();
    test_check_dump(doc, expected);

    amark_extension_destroy(other_ext);
    amark_node_destroy(doc);
    amark_dialect_destroy(dialect);
}

/* API で組んだ木（方言なし）でもマーカーを作って読める */
NAOS_TEST(item_state_works_on_api_built_tree)
{
    amark_extension_t *ext = NULL;
    amark_node_t *item = NULL;
    amark_node_t *paragraph = NULL;
    amark_node_t *text = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_task_list_item_create(&ext));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create(AMARK_NODE_ITEM, &item));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create(AMARK_NODE_PARAGRAPH, &paragraph));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_append_child(item, paragraph));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create(AMARK_NODE_TEXT, &text));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_literal(text, SLICE("t")));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_append_child(paragraph, text));

    NAOS_CHECK_INT_EQ(AMARK_SYNTAX_TASK_NONE, amark_syntax_task_list_item_get_state(item));
    NAOS_CHECK_INT_EQ(AMARK_OK,
                      amark_syntax_task_list_item_set_state(
                          item, amark_extension_find_kind(ext, SLICE(AMARK_SYNTAX_TASK_LIST_MARKER_KIND_NAME)),
                          AMARK_SYNTAX_TASK_CHECKED));
    NAOS_CHECK_INT_EQ(AMARK_SYNTAX_TASK_CHECKED, amark_syntax_task_list_item_get_state(item));
    test_check_dump(item, "(item (paragraph (task_list_marker) (text \"t\")))");

    NAOS_CHECK_INT_EQ(AMARK_OK, amark_syntax_task_list_item_set_state(item, NULL, AMARK_SYNTAX_TASK_NONE));
    test_check_dump(item, "(item (paragraph (text \"t\")))");

    amark_node_destroy(item);
    amark_extension_destroy(ext);
}

/* clang-format off */
NAOS_SUITE(syntax_task_list_item_rule,
    NAOS_SET_SETUP(install_allocator),
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(create_rejects_null_and_reports_no_memory),
    NAOS_ADD_TEST(create_defines_inline_leaf_kind),
    NAOS_ADD_TEST(kind_is_found_through_dialect)
)

NAOS_SUITE(syntax_task_list_item_inline,
    NAOS_SET_SETUP(install_allocator),
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(spec_examples),
    NAOS_ADD_TEST(list_kinds_nesting_and_block_quotes),
    NAOS_ADD_TEST(marker_precedes_links),
    NAOS_ADD_TEST(whitespace_after_marker),
    NAOS_ADD_TEST(non_tasks_remain_text),
    NAOS_ADD_TEST(definition_at_item_start),
    NAOS_ADD_TEST(allocation_failure)
)

NAOS_SUITE(syntax_task_list_item_accessors,
    NAOS_SET_SETUP(install_allocator),
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(marker_state_is_read_and_written),
    NAOS_ADD_TEST(item_state_query_rejects_other_shapes),
    NAOS_ADD_TEST(item_state_creates_rewrites_and_removes_marker),
    NAOS_ADD_TEST(item_state_rejects_invalid_arguments),
    NAOS_ADD_TEST(item_state_works_on_api_built_tree)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(syntax_task_list_item_rule),
    NAOS_ADD_SUITE(syntax_task_list_item_inline),
    NAOS_ADD_SUITE(syntax_task_list_item_accessors)
)
/* clang-format on */
