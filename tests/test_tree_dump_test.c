/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * テスト補助 test_tree_dump のテスト。API で手組みした木（段落・強調・リンク・リスト・見出し・コード
 * ブロックなど）のダンプが期待文字列と一致すること、文字列の値のエスケープ、部分木と葉と NULL の起点、
 * 拡張種別の名前、既存の内容を持つバッファへの追記、深い木を再帰せずにダンプできること、確保失敗の
 * 注入で NULL を返し何も残さないことを確かめる。
 */
#include <amark/buffer.h>
#include <amark/error.h>
#include <amark/memory.h>
#include <amark/node.h>
#include <amark/node_kind.h>
#include <amark/slice.h>

#include <naos/naos.h>

#include "support/test_allocator.h"
#include "support/test_tree_dump.h"

#include <stddef.h>
#include <string.h>

/* type の種別のノードを生成し、parent が NULL でなければその末尾の子にする */
static amark_node_t *test_add(amark_node_t *parent, amark_node_type_t type)
{
    amark_node_t *node = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create(type, &node));
    NAOS_REQUIRE_NOT_NULL(node);
    if (parent != NULL)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_append_child(parent, node));
    }

    return node;
}

/* literal を持つ type の種別のノードを parent の末尾の子にする */
static amark_node_t *test_add_literal(amark_node_t *parent, amark_node_type_t type, const char *literal)
{
    amark_node_t *node = test_add(parent, type);

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_literal(node, amark_slice_from_cstr(literal)));

    return node;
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
 * 代表的な文書の木を組む:
 *   document
 *     heading(2) text "Title"
 *     paragraph text "a" emphasis(text "e") strong(text "s") soft_break link(url, title, text "l")
 *               image(url, title 空, text "alt") code "c" line_break html_inline "<b>"
 *     list(bullet, tight) item paragraph text "one" / item paragraph text "two"
 *     list(ordered, start 3, loose) item paragraph text "three"
 *     block_quote paragraph text "q"
 *     code_block(info "c", literal "x\n") / code_block(info 空, literal "y")
 *     html_block "<div>" / thematic_break
 */
static amark_node_t *test_build_document(void)
{
    amark_node_t *doc = test_add(NULL, AMARK_NODE_DOCUMENT);
    amark_node_t *heading = test_add(doc, AMARK_NODE_HEADING);
    amark_node_t *paragraph;
    amark_node_t *inline_node;
    amark_node_t *list;
    amark_node_t *item;
    amark_node_t *block;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_heading_level(heading, 2));
    test_add_literal(heading, AMARK_NODE_TEXT, "Title");

    paragraph = test_add(doc, AMARK_NODE_PARAGRAPH);
    test_add_literal(paragraph, AMARK_NODE_TEXT, "a");
    inline_node = test_add(paragraph, AMARK_NODE_EMPHASIS);
    test_add_literal(inline_node, AMARK_NODE_TEXT, "e");
    inline_node = test_add(paragraph, AMARK_NODE_STRONG);
    test_add_literal(inline_node, AMARK_NODE_TEXT, "s");
    test_add(paragraph, AMARK_NODE_SOFT_BREAK);
    inline_node = test_add(paragraph, AMARK_NODE_LINK);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_url(inline_node, amark_slice_from_cstr("http://x/")));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_title(inline_node, amark_slice_from_cstr("T")));
    test_add_literal(inline_node, AMARK_NODE_TEXT, "l");
    inline_node = test_add(paragraph, AMARK_NODE_IMAGE);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_url(inline_node, amark_slice_from_cstr("i.png")));
    test_add_literal(inline_node, AMARK_NODE_TEXT, "alt");
    test_add_literal(paragraph, AMARK_NODE_CODE, "c");
    test_add(paragraph, AMARK_NODE_LINE_BREAK);
    test_add_literal(paragraph, AMARK_NODE_HTML_INLINE, "<b>");

    list = test_add(doc, AMARK_NODE_LIST);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_list_tight(list, true));
    item = test_add(list, AMARK_NODE_ITEM);
    test_add_literal(test_add(item, AMARK_NODE_PARAGRAPH), AMARK_NODE_TEXT, "one");
    item = test_add(list, AMARK_NODE_ITEM);
    test_add_literal(test_add(item, AMARK_NODE_PARAGRAPH), AMARK_NODE_TEXT, "two");

    list = test_add(doc, AMARK_NODE_LIST);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_list_type(list, AMARK_NODE_LIST_ORDERED));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_list_start(list, 3u));
    item = test_add(list, AMARK_NODE_ITEM);
    test_add_literal(test_add(item, AMARK_NODE_PARAGRAPH), AMARK_NODE_TEXT, "three");

    block = test_add(doc, AMARK_NODE_BLOCK_QUOTE);
    test_add_literal(test_add(block, AMARK_NODE_PARAGRAPH), AMARK_NODE_TEXT, "q");

    block = test_add_literal(doc, AMARK_NODE_CODE_BLOCK, "x\n");
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_info(block, amark_slice_from_cstr("c")));
    test_add_literal(doc, AMARK_NODE_CODE_BLOCK, "y");
    test_add_literal(doc, AMARK_NODE_HTML_BLOCK, "<div>");
    test_add(doc, AMARK_NODE_THEMATIC_BREAK);

    return doc;
}

static const char test_document_dump[] =
    "(document"
    " (heading level=2 (text \"Title\"))"
    " (paragraph (text \"a\") (emphasis (text \"e\")) (strong (text \"s\")) (soft_break)"
    " (link url=\"http://x/\" title=\"T\" (text \"l\")) (image url=\"i.png\" (text \"alt\"))"
    " (code \"c\") (line_break) (html_inline \"<b>\"))"
    " (list bullet tight (item (paragraph (text \"one\"))) (item (paragraph (text \"two\"))))"
    " (list ordered start=3 loose (item (paragraph (text \"three\"))))"
    " (block_quote (paragraph (text \"q\")))"
    " (code_block info=\"c\" \"x\\n\") (code_block \"y\") (html_block \"<div>\") (thematic_break))";

NAOS_TEARDOWN(restore_default)
{
    test_allocator_uninstall();
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_allocator_set(NULL));
}

NAOS_TEST(document_tree)
{
    amark_node_t *doc;

    test_allocator_install();
    doc = test_build_document();
    test_check_dump(doc, test_document_dump);
    amark_node_destroy(doc);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

NAOS_TEST(subtree_leaf_and_null_root)
{
    amark_node_t *doc = test_build_document();
    amark_node_t *paragraph = amark_node_get_next(amark_node_get_first_child(doc));
    amark_node_t *empty = test_add(NULL, AMARK_NODE_PARAGRAPH);

    /* 部分木の起点はその部分木だけを、葉の起点は葉だけを、子のない入れ物は "(種別名)" を出す */
    test_check_dump(amark_node_get_first_child(paragraph), "(text \"a\")");
    test_check_dump(amark_node_get_next(amark_node_get_first_child(paragraph)), "(emphasis (text \"e\"))");
    test_check_dump(empty, "(paragraph)");
    test_check_dump(NULL, "");

    amark_node_destroy(empty);
    amark_node_destroy(doc);
}

NAOS_TEST(string_escaping)
{
    static const char value[] = "q\"b\\n\nr\rt\tz\x01\x1f\x7f\xe3\x81\x82!";
    amark_node_t *text = test_add(NULL, AMARK_NODE_TEXT);
    char with_nul[3] = {'a', '\0', 'b'};

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_literal(text, amark_slice_make(value, sizeof(value) - 1u)));
    test_check_dump(text, "(text \"q\\\"b\\\\n\\nr\\rt\\tz\\x01\\x1F\\x7F\xe3\x81\x82!\")");

    /* NUL を含む値は長さどおりに出す */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_literal(text, amark_slice_make(with_nul, sizeof(with_nul))));
    test_check_dump(text, "(text \"a\\x00b\")");

    /* 空の値も引用符で出す */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_literal(text, amark_slice_make(NULL, 0u)));
    test_check_dump(text, "(text \"\")");

    amark_node_destroy(text);
}

NAOS_TEST(extension_kind_name)
{
    amark_node_registry_t *registry = NULL;
    amark_node_kind_desc_t desc;
    const amark_node_kind_t *kind = NULL;
    amark_node_t *doc = test_add(NULL, AMARK_NODE_DOCUMENT);
    amark_node_t *node = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_create(&registry));
    memset(&desc, 0, sizeof(desc));
    desc.name = amark_slice_from_cstr("x_box");
    desc.category = AMARK_NODE_CATEGORY_BLOCK;
    desc.content = AMARK_NODE_CONTENT_BLOCKS;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_add(registry, &desc, &kind));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create_with_kind(kind, &node));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_append_child(doc, node));
    test_add_literal(test_add(node, AMARK_NODE_PARAGRAPH), AMARK_NODE_TEXT, "in");

    test_check_dump(doc, "(document (x_box (paragraph (text \"in\"))))");

    amark_node_destroy(doc);
    amark_node_registry_destroy(registry);
}

NAOS_TEST(append_keeps_existing_content)
{
    amark_buffer_t buf;
    amark_node_t *paragraph = test_add(NULL, AMARK_NODE_PARAGRAPH);

    test_add_literal(paragraph, AMARK_NODE_TEXT, "a");
    amark_buffer_init(&buf);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&buf, "pre:"));
    NAOS_CHECK_INT_EQ(AMARK_OK, test_tree_dump_append(&buf, paragraph));
    NAOS_CHECK_STR_EQ("pre:(paragraph (text \"a\"))", buf.data);
    NAOS_CHECK_INT_EQ(AMARK_OK, test_tree_dump_append(&buf, NULL));
    NAOS_CHECK_UINT_EQ(strlen("pre:(paragraph (text \"a\"))"), buf.len);
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, test_tree_dump_append(NULL, paragraph));

    amark_buffer_deinit(&buf);
    amark_node_destroy(paragraph);
    test_tree_dump_free(NULL);
}

/* 10 万段の block_quote の入れ子でも呼び出しスタックをあふれさせずにダンプできる */
NAOS_TEST(deep_tree_without_recursion)
{
    enum
    {
        DEPTH = 100000
    };
    amark_node_t *doc = test_add(NULL, AMARK_NODE_DOCUMENT);
    amark_node_t *parent = doc;
    char *dump;
    size_t prefix_len = strlen("(document");
    size_t open_len = strlen(" (block_quote");
    size_t expected_len = prefix_len + (size_t)DEPTH * open_len + (size_t)DEPTH + 1u;
    size_t i;
    int ok = 1;

    for (i = 0; i < (size_t)DEPTH; i++)
    {
        parent = test_add(parent, AMARK_NODE_BLOCK_QUOTE);
    }

    dump = test_tree_dump_create(doc);
    NAOS_REQUIRE_NOT_NULL(dump);
    NAOS_REQUIRE_UINT_EQ(expected_len, strlen(dump));
    NAOS_CHECK_MEM_EQ("(document", prefix_len, dump, prefix_len);
    for (i = 0; i < (size_t)DEPTH; i++)
    {
        if (memcmp(dump + prefix_len + i * open_len, " (block_quote", open_len) != 0)
        {
            ok = 0;
            break;
        }
    }
    NAOS_CHECK_TRUE(ok);
    for (i = prefix_len + (size_t)DEPTH * open_len; i < expected_len; i++)
    {
        if (dump[i] != ')')
        {
            ok = 0;
            break;
        }
    }
    NAOS_CHECK_TRUE(ok);

    test_tree_dump_free(dump);
    amark_node_destroy(doc);
}

/* 確保失敗の注入: 各回で NULL か期待どおりの文字列を返し、解放後に生存ブロックが残らない */
NAOS_TEST(allocation_failure)
{
    amark_node_t *doc;
    size_t successes;
    test_allocator_stats_t before;
    int succeeded = 0;

    test_allocator_install();
    doc = test_build_document();
    before = test_allocator_stats();

    for (successes = 0; (successes < 64u) && (succeeded == 0); successes++)
    {
        char *dump;

        test_allocator_fail_after(successes);
        dump = test_tree_dump_create(doc);
        test_allocator_never_fail();
        if (dump != NULL)
        {
            NAOS_CHECK_STR_EQ(test_document_dump, dump);
            test_tree_dump_free(dump);
            succeeded = 1;
        }
        NAOS_CHECK_UINT_EQ(before.live, test_allocator_stats().live);
    }
    NAOS_CHECK_TRUE(succeeded);
    NAOS_CHECK_UINT_LT(1u, successes); /* 少なくとも 1 回は失敗を注入した */

    amark_node_destroy(doc);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

/* clang-format off */
NAOS_SUITE(test_tree_dump,
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(document_tree),
    NAOS_ADD_TEST(subtree_leaf_and_null_root),
    NAOS_ADD_TEST(string_escaping),
    NAOS_ADD_TEST(extension_kind_name),
    NAOS_ADD_TEST(append_keeps_existing_content),
    NAOS_ADD_TEST(deep_tree_without_recursion),
    NAOS_ADD_TEST(allocation_failure)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(test_tree_dump)
)
/* clang-format on */
