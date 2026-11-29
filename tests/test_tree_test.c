/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * テスト補助 test_tree のテスト。補助で組んだ木が期待どおりの種別・値・子の並びを持つこと、
 * 破棄した後に計測アロケータの生存ブロックが残らないこと、不正な入力と確保失敗の注入で補助が
 * 生成途中のノードを破棄して NULL を返すことを確かめる。
 */
#include <amark/error.h>
#include <amark/memory.h>
#include <amark/node.h>
#include <amark/node_kind.h>

#include <naos/naos.h>

#include "support/test_allocator.h"
#include "support/test_tree.h"
#include "support/test_tree_dump.h"

#include <stddef.h>

NAOS_TEARDOWN(restore_default)
{
    test_allocator_uninstall();
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_allocator_set(NULL));
}

/* root のダンプが expected と一致することを確かめる */
static void test_check_dump(amark_node_t *root, const char *expected)
{
    char *dump = test_tree_dump_create(root);

    NAOS_REQUIRE_NOT_NULL(dump);
    NAOS_CHECK_STR_EQ(expected, dump);
    test_tree_dump_free(dump);
}

/*
 * 補助だけで木を組む。途中の補助が失敗したら組みかけの根を破棄して NULL を返す:
 *   document
 *     paragraph text "a" code "c" html_inline "<b>" link(url "u", title "t", text "l") image(url "i.png")
 *     code_block "x\n" / html_block "<div>"
 */
static amark_node_t *test_build_document(void)
{
    amark_node_t *doc = test_tree_node(AMARK_NODE_DOCUMENT);
    amark_node_t *paragraph = test_tree_node(AMARK_NODE_PARAGRAPH);
    amark_node_t *link;
    amark_node_t *ok;

    if (doc == NULL)
    {
        amark_node_destroy(paragraph);
        return NULL;
    }

    ok = test_tree_add(doc, paragraph);
    ok = (ok == NULL) ? NULL : test_tree_add(paragraph, test_tree_literal(AMARK_NODE_TEXT, "a"));
    ok = (ok == NULL) ? NULL : test_tree_add(paragraph, test_tree_literal(AMARK_NODE_CODE, "c"));
    ok = (ok == NULL) ? NULL : test_tree_add(paragraph, test_tree_literal(AMARK_NODE_HTML_INLINE, "<b>"));
    link = (ok == NULL) ? NULL : test_tree_link(AMARK_NODE_LINK, "u", "t");
    ok = test_tree_add(paragraph, link); /* link が NULL なら NULL。先に親へ付けるので失敗しても残らない */
    ok = (ok == NULL) ? NULL : test_tree_add(link, test_tree_literal(AMARK_NODE_TEXT, "l"));
    ok = (ok == NULL) ? NULL : test_tree_add(paragraph, test_tree_link(AMARK_NODE_IMAGE, "i.png", NULL));
    ok = (ok == NULL) ? NULL : test_tree_add(doc, test_tree_literal(AMARK_NODE_CODE_BLOCK, "x\n"));
    ok = (ok == NULL) ? NULL : test_tree_add(doc, test_tree_literal(AMARK_NODE_HTML_BLOCK, "<div>"));
    if (ok == NULL)
    {
        amark_node_destroy(doc);
        return NULL;
    }

    return doc;
}

static const char test_document_dump[] =
    "(document"
    " (paragraph (text \"a\") (code \"c\") (html_inline \"<b>\") (link url=\"u\" title=\"t\" (text \"l\"))"
    " (image url=\"i.png\"))"
    " (code_block \"x\\n\") (html_block \"<div>\"))";

/* 補助で組んだ木が期待どおりで、破棄後に生存ブロックが 0 になる */
NAOS_TEST(build_and_destroy)
{
    amark_node_t *doc;

    test_allocator_install();
    doc = test_build_document();
    NAOS_REQUIRE_NOT_NULL(doc);
    test_check_dump(doc, test_document_dump);
    NAOS_CHECK_UINT_LT(0u, test_allocator_stats().live);

    amark_node_destroy(doc);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

/* test_tree_add は親を返す。入れ子の呼び出しで子を持つ子を追加できる */
NAOS_TEST(add_returns_parent)
{
    amark_node_t *doc;
    amark_node_t *paragraph = NULL;

    test_allocator_install();
    doc = test_tree_node(AMARK_NODE_DOCUMENT);
    NAOS_REQUIRE_NOT_NULL(doc);
    paragraph = test_tree_node(AMARK_NODE_PARAGRAPH);
    NAOS_REQUIRE_NOT_NULL(paragraph);

    NAOS_CHECK_PTR_EQ(paragraph, test_tree_add(paragraph, test_tree_literal(AMARK_NODE_TEXT, "a")));
    NAOS_CHECK_PTR_EQ(doc, test_tree_add(doc, paragraph));
    NAOS_CHECK_PTR_EQ(doc, amark_node_get_parent(paragraph));
    test_check_dump(doc, "(document (paragraph (text \"a\")))");

    amark_node_destroy(doc);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

/* NULL の文字列は空文字列として扱う（title を空のままにできる） */
NAOS_TEST(null_strings_are_empty)
{
    amark_node_t *node;

    test_allocator_install();
    node = test_tree_literal(AMARK_NODE_TEXT, NULL);
    NAOS_REQUIRE_NOT_NULL(node);
    test_check_dump(node, "(text \"\")");
    amark_node_destroy(node);

    node = test_tree_link(AMARK_NODE_LINK, NULL, NULL);
    NAOS_REQUIRE_NOT_NULL(node);
    test_check_dump(node, "(link url=\"\")");
    amark_node_destroy(node);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

/* 不正な入力では NULL を返し、生成途中のノードや渡された子を残さない */
NAOS_TEST(invalid_input_cleans_up)
{
    amark_node_t *parent;

    test_allocator_install();
    NAOS_CHECK_NULL(test_tree_node(AMARK_NODE_NONE));
    NAOS_CHECK_NULL(test_tree_node(AMARK_NODE_EXTENSION));
    NAOS_CHECK_NULL(test_tree_literal(AMARK_NODE_PARAGRAPH, "x")); /* literal を持たない種別 */
    NAOS_CHECK_NULL(test_tree_literal(AMARK_NODE_TEXT, "\xff"));   /* 不正な UTF-8 */
    NAOS_CHECK_NULL(test_tree_link(AMARK_NODE_TEXT, "u", NULL));   /* url を持たない種別 */
    NAOS_CHECK_NULL(test_tree_link(AMARK_NODE_LINK, "u", "\xff")); /* url の設定後に title で失敗 */
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);

    /* 親が NULL なら子を破棄する */
    NAOS_CHECK_NULL(test_tree_add(NULL, test_tree_literal(AMARK_NODE_TEXT, "a")));
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
    NAOS_CHECK_NULL(test_tree_add(NULL, NULL));

    /* 子が NULL なら親を変えずに NULL を返す。親を受け入れない子は破棄し、親は残す */
    parent = test_tree_literal(AMARK_NODE_TEXT, "p");
    NAOS_REQUIRE_NOT_NULL(parent);
    NAOS_CHECK_NULL(test_tree_add(parent, NULL));
    NAOS_CHECK_NULL(test_tree_add(parent, test_tree_node(AMARK_NODE_PARAGRAPH)));
    NAOS_CHECK_NULL(amark_node_get_first_child(parent));
    test_check_dump(parent, "(text \"p\")");

    /* 入れ子の呼び出しで内側が失敗しても外側の子を残さない */
    NAOS_CHECK_NULL(test_tree_add(test_tree_add(parent, test_tree_node(AMARK_NODE_PARAGRAPH)),
                                  test_tree_literal(AMARK_NODE_TEXT, "x")));
    NAOS_CHECK_NULL(amark_node_get_first_child(parent));

    amark_node_destroy(parent);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

/* 確保失敗の注入: 各回で NULL か期待どおりの木を返し、破棄後に生存ブロックが残らない */
NAOS_TEST(allocation_failure)
{
    size_t successes;
    int succeeded = 0;

    test_allocator_install();
    for (successes = 0; (successes < 256u) && (succeeded == 0); successes++)
    {
        amark_node_t *doc;

        test_allocator_fail_after(successes);
        doc = test_build_document();
        test_allocator_never_fail();
        if (doc != NULL)
        {
            test_check_dump(doc, test_document_dump);
            amark_node_destroy(doc);
            succeeded = 1;
        }
        NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
    }
    NAOS_CHECK_TRUE(succeeded);
    NAOS_CHECK_UINT_LT(1u, successes); /* 少なくとも 1 回は失敗を注入した */
}

/* clang-format off */
NAOS_SUITE(test_tree,
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(build_and_destroy),
    NAOS_ADD_TEST(add_returns_parent),
    NAOS_ADD_TEST(null_strings_are_empty),
    NAOS_ADD_TEST(invalid_input_cleans_up),
    NAOS_ADD_TEST(allocation_failure)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(test_tree)
)
/* clang-format on */
