/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 拡張のテスト。生成と種別の取得、記述子の各検証エラーと検証の順序、種別名の重複（拡張内・標準名）、
 * 開始文字とトリガー文字の境界、attachment の設定・置換・削除・取得と破棄時の後片付けの回数、
 * NULL 引数の扱い、確保の失敗注入の網羅パターンで失敗が何も残さないことを確かめる。
 * 方言に所有された拡張の破棄が何もしないことは、方言のテスト（dialect_test.c）で確かめる。
 */
#include <amark/block_syntax.h>
#include <amark/error.h>
#include <amark/extension.h>
#include <amark/inline_syntax.h>
#include <amark/memory.h>
#include <amark/node.h>
#include <amark/node_kind.h>
#include <amark/slice.h>

#include <naos/naos.h>

#include "support/test_allocator.h"

#include <stdio.h>
#include <string.h>

/* ---- 構文の関数（生成の検証だけに使い、呼ばれない） ---- */

static amark_error_t test_inline_parse(amark_inline_context_t *ctx, void *user_data, bool *handled)
{
    (void)ctx;
    (void)user_data;

    *handled = false;

    return AMARK_OK;
}

static amark_error_t test_paragraph_process(amark_block_context_t *ctx, amark_slice_t content, size_t *consumed_lines,
                                            void *user_data)
{
    (void)ctx;
    (void)content;
    (void)user_data;

    *consumed_lines = 0;

    return AMARK_OK;
}

static amark_error_t test_postprocess(amark_node_t *doc, amark_definition_table_t *definitions, void *state,
                                      void *user_data)
{
    (void)doc;
    (void)definitions;
    (void)state;
    (void)user_data;

    return AMARK_OK;
}

static amark_error_t test_state_create(void **state, void *user_data)
{
    (void)user_data;

    *state = NULL;

    return AMARK_OK;
}

static void test_state_destroy(void *state, void *user_data)
{
    (void)state;
    (void)user_data;
}

/* ---- 記述子を組み立てる ---- */

/* 構文の記述子と、それを指すポインタの配列をまとめて持つ（テストごとに書き換える） */
typedef struct test_parts
{
    amark_block_syntax_t blocks[2];
    const amark_block_syntax_t *block_ptrs[2];
    amark_inline_syntax_t inlines[2];
    const amark_inline_syntax_t *inline_ptrs[2];
    amark_paragraph_processor_t processors[2];
    const amark_paragraph_processor_t *processor_ptrs[2];
    amark_postprocessor_t postprocessors[2];
    const amark_postprocessor_t *postprocessor_ptrs[2];
    amark_node_kind_desc_t kinds[3];
    amark_extension_desc_t desc;
} test_parts_t;

static amark_node_kind_desc_t test_kind_desc(const char *name, amark_node_category_t category,
                                             amark_node_content_t content)
{
    amark_node_kind_desc_t desc;

    memset(&desc, 0, sizeof(desc));
    desc.name = amark_slice_from_cstr(name);
    desc.category = category;
    desc.content = content;
    desc.requires_explicit_parent = false;
    desc.can_contain = NULL;
    desc.destroy_data = NULL;
    desc.user_data = NULL;

    return desc;
}

/* 名前だけの拡張の記述子 */
static amark_extension_desc_t test_empty_desc(const char *name)
{
    amark_extension_desc_t desc;

    memset(&desc, 0, sizeof(desc));
    desc.name = amark_slice_from_cstr(name);

    return desc;
}

/*
 * すべての分類を 2 つずつ（ノード種別は 3 つ）宣言した正しい記述子を作る。
 * ブロック構文 blk_a / blk_b、インライン構文 inl_a / inl_b、処理器 proc_a / proc_b、
 * 後処理 post_a / post_b、種別 kind_a（ブロック）/ kind_b（インライン）/ kind_c（ブロックの葉）
 */
static void test_parts_init(test_parts_t *p)
{
    size_t i;

    memset(p, 0, sizeof(*p));

    p->blocks[0].name = amark_slice_from_cstr("blk_a");
    p->blocks[0].start_chars = ">";
    p->blocks[0].content = AMARK_BLOCK_CONTENT_BLOCKS;
    p->blocks[1].name = amark_slice_from_cstr("blk_b");
    p->blocks[1].start_chars = NULL;
    p->blocks[1].content = AMARK_BLOCK_CONTENT_RAW;

    p->inlines[0].name = amark_slice_from_cstr("inl_a");
    p->inlines[0].triggers = "*_";
    p->inlines[0].parse = test_inline_parse;
    p->inlines[1].name = amark_slice_from_cstr("inl_b");
    p->inlines[1].triggers = "\n";
    p->inlines[1].parse = test_inline_parse;

    p->processors[0].name = amark_slice_from_cstr("proc_a");
    p->processors[0].process = test_paragraph_process;
    p->processors[1].name = amark_slice_from_cstr("proc_b");
    p->processors[1].process = test_paragraph_process;

    p->postprocessors[0].name = amark_slice_from_cstr("post_a");
    p->postprocessors[0].process = test_postprocess;
    p->postprocessors[1].name = amark_slice_from_cstr("post_b");
    p->postprocessors[1].process = test_postprocess;

    for (i = 0; i < 2; i++)
    {
        p->block_ptrs[i] = &p->blocks[i];
        p->inline_ptrs[i] = &p->inlines[i];
        p->processor_ptrs[i] = &p->processors[i];
        p->postprocessor_ptrs[i] = &p->postprocessors[i];
    }

    p->kinds[0] = test_kind_desc("kind_a", AMARK_NODE_CATEGORY_BLOCK, AMARK_NODE_CONTENT_BLOCKS);
    p->kinds[1] = test_kind_desc("kind_b", AMARK_NODE_CATEGORY_INLINE, AMARK_NODE_CONTENT_INLINES);
    p->kinds[2] = test_kind_desc("kind_c", AMARK_NODE_CATEGORY_BLOCK, AMARK_NODE_CONTENT_NONE);

    p->desc.name = amark_slice_from_cstr("full");
    p->desc.node_kinds = p->kinds;
    p->desc.node_kind_count = 3;
    p->desc.block_syntaxes = p->block_ptrs;
    p->desc.block_syntax_count = 2;
    p->desc.inline_syntaxes = p->inline_ptrs;
    p->desc.inline_syntax_count = 2;
    p->desc.paragraph_processors = p->processor_ptrs;
    p->desc.paragraph_processor_count = 2;
    p->desc.postprocessors = p->postprocessor_ptrs;
    p->desc.postprocessor_count = 2;
    p->desc.state_create = test_state_create;
    p->desc.state_destroy = test_state_destroy;
    p->desc.user_data = NULL;
}

/* *ext に入れておく番兵の値 */
static amark_extension_t *test_sentinel_ext(void)
{
    static int sentinel;

    return (amark_extension_t *)(void *)&sentinel;
}

/* 生成が expected で失敗し、*ext を変えず、生存ブロックを残さないことを確かめる */
static void test_check_create_fails(const amark_extension_desc_t *desc, amark_error_t expected)
{
    amark_extension_t *ext = test_sentinel_ext();
    size_t live = test_allocator_stats().live;

    NAOS_CHECK_INT_EQ((int)expected, (int)amark_extension_create(desc, &ext));
    NAOS_CHECK_PTR_EQ(test_sentinel_ext(), ext);
    NAOS_CHECK_UINT_EQ(live, test_allocator_stats().live);
}

/* 生成が成功することを確かめて破棄する */
static void test_check_create_succeeds(const amark_extension_desc_t *desc)
{
    amark_extension_t *ext = NULL;
    size_t live = test_allocator_stats().live;

    NAOS_CHECK_INT_EQ(AMARK_OK, amark_extension_create(desc, &ext));
    NAOS_CHECK_NOT_NULL(ext);
    amark_extension_destroy(ext);
    NAOS_CHECK_UINT_EQ(live, test_allocator_stats().live);
}

/* ---- attachment の後片付けの記録 ---- */

#define TEST_LOG_MAX 16

typedef struct test_destroy_log
{
    size_t count;
    void *data[TEST_LOG_MAX];
    void *user_data[TEST_LOG_MAX];
} test_destroy_log_t;

static test_destroy_log_t test_log;

static void test_log_reset(void)
{
    memset(&test_log, 0, sizeof(test_log));
}

static void test_attachment_destroy(void *data, void *user_data)
{
    if (test_log.count < TEST_LOG_MAX)
    {
        test_log.data[test_log.count] = data;
        test_log.user_data[test_log.count] = user_data;
    }

    test_log.count++;
}

/* 鍵とデータに使うアドレス */
static int test_key_a;
static int test_key_b;
static int test_key_c;
static int test_data[TEST_LOG_MAX];
static int test_user_a;
static int test_user_b;

NAOS_SETUP(reset_log)
{
    test_log_reset();
}

NAOS_TEARDOWN(restore_default)
{
    test_allocator_uninstall();
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_allocator_set(NULL));
}

/* ---- 生成と種別 ---- */

NAOS_TEST(create_minimal_extension)
{
    amark_extension_desc_t desc = test_empty_desc("minimal");
    amark_extension_t *ext = NULL;
    amark_slice_t name;

    test_allocator_install();
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_extension_create(&desc, &ext));
    NAOS_REQUIRE_NOT_NULL(ext);

    name = amark_extension_get_name(ext);
    NAOS_CHECK_MEM_EQ("minimal", 7, name.data, name.len);
    NAOS_CHECK_UINT_EQ(0u, amark_extension_get_kind_count(ext));
    NAOS_CHECK_NULL(amark_extension_get_kind_at(ext, 0));
    NAOS_CHECK_NULL(amark_extension_find_kind(ext, amark_slice_from_cstr("paragraph")));

    amark_extension_destroy(ext);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

NAOS_TEST(create_full_extension_registers_kinds_in_order)
{
    test_parts_t parts;
    amark_extension_t *ext = NULL;
    const amark_node_kind_t *kind;
    amark_slice_t name;

    test_parts_init(&parts);
    test_allocator_install();
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_extension_create(&parts.desc, &ext));
    NAOS_REQUIRE_NOT_NULL(ext);

    name = amark_extension_get_name(ext);
    NAOS_CHECK_MEM_EQ("full", 4, name.data, name.len);
    NAOS_CHECK_UINT_EQ(3u, amark_extension_get_kind_count(ext));

    kind = amark_extension_get_kind_at(ext, 0);
    NAOS_REQUIRE_NOT_NULL(kind);
    name = amark_node_kind_get_name(kind);
    NAOS_CHECK_MEM_EQ("kind_a", 6, name.data, name.len);
    NAOS_CHECK_INT_EQ(AMARK_NODE_EXTENSION, amark_node_kind_get_type(kind));
    NAOS_CHECK_INT_EQ(AMARK_NODE_CATEGORY_BLOCK, amark_node_kind_get_category(kind));
    NAOS_CHECK_INT_EQ(AMARK_NODE_CONTENT_BLOCKS, amark_node_kind_get_content(kind));
    NAOS_CHECK_PTR_EQ(kind, amark_extension_find_kind(ext, amark_slice_from_cstr("kind_a")));

    kind = amark_extension_get_kind_at(ext, 1);
    NAOS_REQUIRE_NOT_NULL(kind);
    name = amark_node_kind_get_name(kind);
    NAOS_CHECK_MEM_EQ("kind_b", 6, name.data, name.len);
    NAOS_CHECK_INT_EQ(AMARK_NODE_CATEGORY_INLINE, amark_node_kind_get_category(kind));
    NAOS_CHECK_PTR_EQ(kind, amark_extension_find_kind(ext, amark_slice_from_cstr("kind_b")));

    kind = amark_extension_get_kind_at(ext, 2);
    NAOS_REQUIRE_NOT_NULL(kind);
    name = amark_node_kind_get_name(kind);
    NAOS_CHECK_MEM_EQ("kind_c", 6, name.data, name.len);
    NAOS_CHECK_TRUE(amark_node_kind_is_leaf(kind));
    NAOS_CHECK_PTR_EQ(kind, amark_extension_find_kind(ext, amark_slice_from_cstr("kind_c")));

    /* 範囲外、標準種別、未登録の名前、部品名は返さない */
    NAOS_CHECK_NULL(amark_extension_get_kind_at(ext, 3));
    NAOS_CHECK_NULL(amark_extension_get_kind_at(ext, (size_t)-1));
    NAOS_CHECK_NULL(amark_extension_find_kind(ext, amark_slice_from_cstr("paragraph")));
    NAOS_CHECK_NULL(amark_extension_find_kind(ext, amark_slice_from_cstr("kind_d")));
    NAOS_CHECK_NULL(amark_extension_find_kind(ext, amark_slice_from_cstr("blk_a")));
    NAOS_CHECK_NULL(amark_extension_find_kind(ext, amark_slice_make(NULL, 3)));

    amark_extension_destroy(ext);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

NAOS_TEST(kinds_are_usable_for_nodes)
{
    amark_node_kind_desc_t kinds[1];
    amark_extension_desc_t desc = test_empty_desc("nodes");
    amark_extension_t *ext = NULL;
    amark_node_t *node = NULL;

    kinds[0] = test_kind_desc("box", AMARK_NODE_CATEGORY_BLOCK, AMARK_NODE_CONTENT_BLOCKS);
    desc.node_kinds = kinds;
    desc.node_kind_count = 1;

    test_allocator_install();
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_extension_create(&desc, &ext));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create_with_kind(amark_extension_get_kind_at(ext, 0), &node));
    NAOS_CHECK_PTR_EQ(amark_extension_get_kind_at(ext, 0), amark_node_get_kind(node));

    /* 種別のノードを含む文書を先に破棄する（寿命の義務） */
    amark_node_destroy(node);
    amark_extension_destroy(ext);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

NAOS_TEST(names_are_copied_at_creation)
{
    char ext_name[] = "copied";
    char kind_name[] = "copied_kind";
    amark_node_kind_desc_t kinds[1];
    amark_extension_desc_t desc;
    amark_extension_t *ext = NULL;
    amark_slice_t name;

    kinds[0] = test_kind_desc(kind_name, AMARK_NODE_CATEGORY_INLINE, AMARK_NODE_CONTENT_NONE);
    desc = test_empty_desc(ext_name);
    desc.node_kinds = kinds;
    desc.node_kind_count = 1;

    test_allocator_install();
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_extension_create(&desc, &ext));
    memset(ext_name, 'x', sizeof(ext_name) - 1);
    memset(kind_name, 'x', sizeof(kind_name) - 1);
    memset(kinds, 0, sizeof(kinds));

    name = amark_extension_get_name(ext);
    NAOS_CHECK_TRUE(name.data != ext_name);
    NAOS_CHECK_MEM_EQ("copied", 6, name.data, name.len);
    NAOS_CHECK_INT_EQ('\0', name.data[name.len]);
    NAOS_CHECK_NOT_NULL(amark_extension_find_kind(ext, amark_slice_from_cstr("copied_kind")));
    NAOS_CHECK_NULL(amark_extension_find_kind(ext, amark_slice_from_cstr(kind_name)));

    amark_extension_destroy(ext);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

NAOS_TEST(extensions_are_independent)
{
    amark_node_kind_desc_t kinds[1];
    amark_extension_desc_t desc = test_empty_desc("same");
    amark_extension_t *ext1 = NULL;
    amark_extension_t *ext2 = NULL;

    kinds[0] = test_kind_desc("shared_kind", AMARK_NODE_CATEGORY_BLOCK, AMARK_NODE_CONTENT_NONE);
    desc.node_kinds = kinds;
    desc.node_kind_count = 1;

    /* 同じ記述子から 2 つの拡張を作れる（重複の検査は方言で行う）。種別は拡張ごとに別のハンドル */
    test_allocator_install();
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_extension_create(&desc, &ext1));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_extension_create(&desc, &ext2));
    NAOS_CHECK_TRUE(ext1 != ext2);
    NAOS_CHECK_TRUE(amark_extension_get_kind_at(ext1, 0) != amark_extension_get_kind_at(ext2, 0));

    amark_extension_destroy(ext1);
    NAOS_CHECK_NOT_NULL(amark_extension_find_kind(ext2, amark_slice_from_cstr("shared_kind")));
    amark_extension_destroy(ext2);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

NAOS_TEST(null_arguments_to_getters)
{
    amark_slice_t name = amark_extension_get_name(NULL);

    NAOS_CHECK_NULL(name.data);
    NAOS_CHECK_UINT_EQ(0u, name.len);
    NAOS_CHECK_UINT_EQ(0u, amark_extension_get_kind_count(NULL));
    NAOS_CHECK_NULL(amark_extension_get_kind_at(NULL, 0));
    NAOS_CHECK_NULL(amark_extension_find_kind(NULL, amark_slice_from_cstr("x")));
    NAOS_CHECK_NULL(amark_extension_get_attachment(NULL, &test_key_a));
    amark_extension_destroy(NULL);
}

/* ---- 記述子の検証 ---- */

NAOS_TEST(create_rejects_null_arguments)
{
    test_parts_t parts;
    amark_extension_t *ext = NULL;

    test_parts_init(&parts);
    test_allocator_install();

    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_extension_create(NULL, &ext));
    NAOS_CHECK_NULL(ext);
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_extension_create(&parts.desc, NULL));
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().allocations);
}

NAOS_TEST(create_rejects_null_arrays_and_elements)
{
    test_parts_t parts;

    test_allocator_install();

    /* 配列が NULL なのに個数が 1 以上 */
    test_parts_init(&parts);
    parts.desc.node_kinds = NULL;
    test_check_create_fails(&parts.desc, AMARK_ERROR_INVALID_ARGUMENT);

    test_parts_init(&parts);
    parts.desc.block_syntaxes = NULL;
    test_check_create_fails(&parts.desc, AMARK_ERROR_INVALID_ARGUMENT);

    test_parts_init(&parts);
    parts.desc.inline_syntaxes = NULL;
    test_check_create_fails(&parts.desc, AMARK_ERROR_INVALID_ARGUMENT);

    test_parts_init(&parts);
    parts.desc.paragraph_processors = NULL;
    test_check_create_fails(&parts.desc, AMARK_ERROR_INVALID_ARGUMENT);

    test_parts_init(&parts);
    parts.desc.postprocessors = NULL;
    test_check_create_fails(&parts.desc, AMARK_ERROR_INVALID_ARGUMENT);

    /* 配列の要素が NULL */
    test_parts_init(&parts);
    parts.block_ptrs[1] = NULL;
    test_check_create_fails(&parts.desc, AMARK_ERROR_INVALID_ARGUMENT);

    test_parts_init(&parts);
    parts.inline_ptrs[1] = NULL;
    test_check_create_fails(&parts.desc, AMARK_ERROR_INVALID_ARGUMENT);

    test_parts_init(&parts);
    parts.processor_ptrs[0] = NULL;
    test_check_create_fails(&parts.desc, AMARK_ERROR_INVALID_ARGUMENT);

    test_parts_init(&parts);
    parts.postprocessor_ptrs[0] = NULL;
    test_check_create_fails(&parts.desc, AMARK_ERROR_INVALID_ARGUMENT);

    /* 個数が 0 なら配列は NULL でも、NULL でない値でもよい（読まない） */
    test_parts_init(&parts);
    parts.desc.node_kinds = NULL;
    parts.desc.node_kind_count = 0;
    parts.desc.block_syntaxes = NULL;
    parts.desc.block_syntax_count = 0;
    parts.desc.inline_syntax_count = 0;
    parts.block_ptrs[0] = NULL;
    test_check_create_succeeds(&parts.desc);

    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

NAOS_TEST(extension_name_format)
{
    char name64[65];
    char name65[66];
    amark_extension_desc_t desc;

    memset(name64, 'a', 64);
    name64[64] = '\0';
    memset(name65, 'a', 65);
    name65[65] = '\0';

    test_allocator_install();

    desc = test_empty_desc("a");
    test_check_create_succeeds(&desc);
    desc = test_empty_desc("a0_z9");
    test_check_create_succeeds(&desc);
    desc = test_empty_desc(name64);
    test_check_create_succeeds(&desc);

    desc = test_empty_desc("");
    test_check_create_fails(&desc, AMARK_ERROR_INVALID_ARGUMENT);
    desc = test_empty_desc(name65);
    test_check_create_fails(&desc, AMARK_ERROR_INVALID_ARGUMENT);
    desc = test_empty_desc("0abc");
    test_check_create_fails(&desc, AMARK_ERROR_INVALID_ARGUMENT);
    desc = test_empty_desc("_abc");
    test_check_create_fails(&desc, AMARK_ERROR_INVALID_ARGUMENT);
    desc = test_empty_desc("Abc");
    test_check_create_fails(&desc, AMARK_ERROR_INVALID_ARGUMENT);
    desc = test_empty_desc("ab-c");
    test_check_create_fails(&desc, AMARK_ERROR_INVALID_ARGUMENT);
    desc = test_empty_desc("ab c");
    test_check_create_fails(&desc, AMARK_ERROR_INVALID_ARGUMENT);
    desc.name = amark_slice_make("ab\0c", 4);
    test_check_create_fails(&desc, AMARK_ERROR_INVALID_ARGUMENT);
    desc.name = amark_slice_make(NULL, 3);
    test_check_create_fails(&desc, AMARK_ERROR_INVALID_ARGUMENT);

    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

NAOS_TEST(part_name_format)
{
    test_parts_t parts;

    test_allocator_install();

    test_parts_init(&parts);
    parts.blocks[1].name = amark_slice_from_cstr("Bad");
    test_check_create_fails(&parts.desc, AMARK_ERROR_INVALID_ARGUMENT);

    test_parts_init(&parts);
    parts.blocks[0].name = amark_slice_from_cstr("");
    test_check_create_fails(&parts.desc, AMARK_ERROR_INVALID_ARGUMENT);

    test_parts_init(&parts);
    parts.inlines[0].name = amark_slice_from_cstr("1x");
    test_check_create_fails(&parts.desc, AMARK_ERROR_INVALID_ARGUMENT);

    test_parts_init(&parts);
    parts.processors[1].name = amark_slice_from_cstr("pro-c");
    test_check_create_fails(&parts.desc, AMARK_ERROR_INVALID_ARGUMENT);

    test_parts_init(&parts);
    parts.postprocessors[1].name =
        amark_slice_from_cstr("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
    test_check_create_fails(&parts.desc, AMARK_ERROR_INVALID_ARGUMENT);

    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

NAOS_TEST(part_names_are_unique_across_categories)
{
    test_parts_t parts;

    test_allocator_install();

    /* 同じ分類の中の重複 */
    test_parts_init(&parts);
    parts.blocks[1].name = amark_slice_from_cstr("blk_a");
    test_check_create_fails(&parts.desc, AMARK_ERROR_INVALID_ARGUMENT);

    test_parts_init(&parts);
    parts.inlines[1].name = amark_slice_from_cstr("inl_a");
    test_check_create_fails(&parts.desc, AMARK_ERROR_INVALID_ARGUMENT);

    test_parts_init(&parts);
    parts.processors[1].name = amark_slice_from_cstr("proc_a");
    test_check_create_fails(&parts.desc, AMARK_ERROR_INVALID_ARGUMENT);

    test_parts_init(&parts);
    parts.postprocessors[1].name = amark_slice_from_cstr("post_a");
    test_check_create_fails(&parts.desc, AMARK_ERROR_INVALID_ARGUMENT);

    /* 分類をまたぐ重複 */
    test_parts_init(&parts);
    parts.postprocessors[0].name = amark_slice_from_cstr("blk_b");
    test_check_create_fails(&parts.desc, AMARK_ERROR_INVALID_ARGUMENT);

    test_parts_init(&parts);
    parts.processors[1].name = amark_slice_from_cstr("inl_a");
    test_check_create_fails(&parts.desc, AMARK_ERROR_INVALID_ARGUMENT);

    test_parts_init(&parts);
    parts.inlines[0].name = amark_slice_from_cstr("blk_a");
    test_check_create_fails(&parts.desc, AMARK_ERROR_INVALID_ARGUMENT);

    test_parts_init(&parts);
    parts.postprocessors[1].name = amark_slice_from_cstr("proc_b");
    test_check_create_fails(&parts.desc, AMARK_ERROR_INVALID_ARGUMENT);

    /* 部品名と拡張名・種別名は別の名前空間 */
    test_parts_init(&parts);
    parts.desc.name = amark_slice_from_cstr("blk_a");
    parts.postprocessors[0].name = amark_slice_from_cstr("kind_a");
    test_check_create_succeeds(&parts.desc);

    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

NAOS_TEST(required_functions)
{
    test_parts_t parts;

    test_allocator_install();

    test_parts_init(&parts);
    parts.inlines[1].parse = NULL;
    test_check_create_fails(&parts.desc, AMARK_ERROR_INVALID_ARGUMENT);

    test_parts_init(&parts);
    parts.processors[0].process = NULL;
    test_check_create_fails(&parts.desc, AMARK_ERROR_INVALID_ARGUMENT);

    test_parts_init(&parts);
    parts.postprocessors[1].process = NULL;
    test_check_create_fails(&parts.desc, AMARK_ERROR_INVALID_ARGUMENT);

    /* ブロック構文に必須の関数はない（test_parts_init のブロック構文は関数をすべて NULL にしている） */
    test_parts_init(&parts);
    test_check_create_succeeds(&parts.desc);

    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

NAOS_TEST(state_functions_are_paired)
{
    test_parts_t parts;

    test_allocator_install();

    test_parts_init(&parts);
    parts.desc.state_destroy = NULL;
    test_check_create_fails(&parts.desc, AMARK_ERROR_INVALID_ARGUMENT);

    test_parts_init(&parts);
    parts.desc.state_create = NULL;
    test_check_create_fails(&parts.desc, AMARK_ERROR_INVALID_ARGUMENT);

    test_parts_init(&parts);
    parts.desc.state_create = NULL;
    parts.desc.state_destroy = NULL;
    test_check_create_succeeds(&parts.desc);

    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

NAOS_TEST(block_content_must_be_defined)
{
    test_parts_t parts;

    test_allocator_install();

    test_parts_init(&parts);
    parts.blocks[0].content = (amark_block_content_t)((int)AMARK_BLOCK_CONTENT_INLINE + 1);
    test_check_create_fails(&parts.desc, AMARK_ERROR_INVALID_ARGUMENT);

    test_parts_init(&parts);
    parts.blocks[1].content = (amark_block_content_t)-1;
    test_check_create_fails(&parts.desc, AMARK_ERROR_INVALID_ARGUMENT);

    test_parts_init(&parts);
    parts.blocks[0].content = AMARK_BLOCK_CONTENT_NONE;
    parts.blocks[1].content = AMARK_BLOCK_CONTENT_INLINE;
    test_check_create_succeeds(&parts.desc);

    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

/* ブロック構文 blk_b の start_chars を chars にした生成の結果を確かめる */
static void test_check_start_chars(const char *chars, amark_error_t expected)
{
    test_parts_t parts;

    test_parts_init(&parts);
    parts.blocks[1].start_chars = chars;
    NAOS_NOTE("start_chars \"%s\"", chars);
    if (expected == AMARK_OK)
    {
        test_check_create_succeeds(&parts.desc);
    }
    else
    {
        test_check_create_fails(&parts.desc, expected);
    }
}

NAOS_TEST(start_chars_boundaries)
{
    test_allocator_install();

    test_check_start_chars("\x21", AMARK_OK);
    test_check_start_chars("\x7e", AMARK_OK);
    test_check_start_chars("#>-+*`~=|<0123456789", AMARK_OK);
    test_check_start_chars("", AMARK_OK);

    test_check_start_chars(" ", AMARK_ERROR_INVALID_ARGUMENT);
    test_check_start_chars("\t", AMARK_ERROR_INVALID_ARGUMENT);
    test_check_start_chars("\n", AMARK_ERROR_INVALID_ARGUMENT);
    test_check_start_chars("\x1f", AMARK_ERROR_INVALID_ARGUMENT);
    test_check_start_chars("\x7f", AMARK_ERROR_INVALID_ARGUMENT);
    test_check_start_chars("\x80", AMARK_ERROR_INVALID_ARGUMENT);
    test_check_start_chars("#\xff", AMARK_ERROR_INVALID_ARGUMENT);

    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

/* インライン構文 inl_b の triggers を chars にした生成の結果を確かめる */
static void test_check_triggers(const char *chars, amark_error_t expected)
{
    test_parts_t parts;

    test_parts_init(&parts);
    parts.inlines[1].triggers = chars;
    NAOS_NOTE("triggers \"%s\"", (chars != NULL) ? chars : "(null)");
    if (expected == AMARK_OK)
    {
        test_check_create_succeeds(&parts.desc);
    }
    else
    {
        test_check_create_fails(&parts.desc, expected);
    }
}

NAOS_TEST(trigger_boundaries)
{
    test_allocator_install();

    test_check_triggers("\x20", AMARK_OK);
    test_check_triggers("\x7e", AMARK_OK);
    test_check_triggers("\n", AMARK_OK);
    test_check_triggers("!\"#$%&'()*+,-./[\\]^_`{|}~<>\n ", AMARK_OK);

    test_check_triggers("\x1f", AMARK_ERROR_INVALID_ARGUMENT);
    test_check_triggers("\x7f", AMARK_ERROR_INVALID_ARGUMENT);
    test_check_triggers("\x80", AMARK_ERROR_INVALID_ARGUMENT);
    test_check_triggers("\t", AMARK_ERROR_INVALID_ARGUMENT);
    test_check_triggers("\r", AMARK_ERROR_INVALID_ARGUMENT);
    test_check_triggers("*\xff", AMARK_ERROR_INVALID_ARGUMENT);
    test_check_triggers("", AMARK_ERROR_INVALID_ARGUMENT);
    test_check_triggers(NULL, AMARK_ERROR_INVALID_ARGUMENT);

    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

NAOS_TEST(kind_names_must_not_collide)
{
    test_parts_t parts;

    test_allocator_install();

    /* 拡張内の重複 */
    test_parts_init(&parts);
    parts.kinds[2].name = amark_slice_from_cstr("kind_a");
    test_check_create_fails(&parts.desc, AMARK_ERROR_ALREADY_EXISTS);

    /* 標準種別の名前との重複 */
    test_parts_init(&parts);
    parts.kinds[1].name = amark_slice_from_cstr("paragraph");
    test_check_create_fails(&parts.desc, AMARK_ERROR_ALREADY_EXISTS);

    test_parts_init(&parts);
    parts.kinds[0].name = amark_slice_from_cstr("document");
    test_check_create_fails(&parts.desc, AMARK_ERROR_ALREADY_EXISTS);

    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

NAOS_TEST(kind_descriptor_errors)
{
    test_parts_t parts;

    test_allocator_install();

    /* 種別名の形式違反 */
    test_parts_init(&parts);
    parts.kinds[2].name = amark_slice_from_cstr("Kind");
    test_check_create_fails(&parts.desc, AMARK_ERROR_INVALID_ARGUMENT);

    /* 記述子の矛盾（インラインなのにブロックを子に取る、CUSTOM なのに判定関数がない） */
    test_parts_init(&parts);
    parts.kinds[1].content = AMARK_NODE_CONTENT_BLOCKS;
    test_check_create_fails(&parts.desc, AMARK_ERROR_INVALID_ARGUMENT);

    test_parts_init(&parts);
    parts.kinds[2].content = AMARK_NODE_CONTENT_CUSTOM;
    test_check_create_fails(&parts.desc, AMARK_ERROR_INVALID_ARGUMENT);

    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

NAOS_TEST(validation_order)
{
    test_parts_t parts;

    test_allocator_install();

    /* NULL の要素は、名前の形式違反より先に報告される（どちらも INVALID_ARGUMENT で、要素を読まない） */
    test_parts_init(&parts);
    parts.desc.name = amark_slice_from_cstr("Bad");
    parts.inline_ptrs[0] = NULL;
    test_check_create_fails(&parts.desc, AMARK_ERROR_INVALID_ARGUMENT);

    /* 記述子の検証は種別の登録より先: 種別名の重複があっても INVALID_ARGUMENT */
    test_parts_init(&parts);
    parts.kinds[2].name = amark_slice_from_cstr("kind_a");
    parts.blocks[0].name = amark_slice_from_cstr("Bad");
    test_check_create_fails(&parts.desc, AMARK_ERROR_INVALID_ARGUMENT);

    test_parts_init(&parts);
    parts.kinds[1].name = amark_slice_from_cstr("paragraph");
    parts.inlines[0].triggers = "\t";
    test_check_create_fails(&parts.desc, AMARK_ERROR_INVALID_ARGUMENT);

    test_parts_init(&parts);
    parts.kinds[1].name = amark_slice_from_cstr("paragraph");
    parts.desc.state_create = NULL;
    test_check_create_fails(&parts.desc, AMARK_ERROR_INVALID_ARGUMENT);

    /* 検証で失敗した生成は確保をしない */
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().allocations);
}

/* ---- attachment ---- */

NAOS_TEST(attachment_set_and_get)
{
    amark_extension_desc_t desc = test_empty_desc("attach");
    amark_extension_t *ext = NULL;
    int same_content_key = test_key_a;

    test_allocator_install();
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_extension_create(&desc, &ext));
    NAOS_CHECK_NULL(amark_extension_get_attachment(ext, &test_key_a));

    NAOS_CHECK_INT_EQ(AMARK_OK, amark_extension_set_attachment(ext, &test_key_a, &test_data[0], test_attachment_destroy,
                                                               &test_user_a));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_extension_set_attachment(ext, &test_key_b, &test_data[1], test_attachment_destroy,
                                                               &test_user_b));

    NAOS_CHECK_PTR_EQ(&test_data[0], amark_extension_get_attachment(ext, &test_key_a));
    NAOS_CHECK_PTR_EQ(&test_data[1], amark_extension_get_attachment(ext, &test_key_b));
    NAOS_CHECK_NULL(amark_extension_get_attachment(ext, &test_key_c));
    NAOS_CHECK_NULL(amark_extension_get_attachment(ext, NULL));
    /* 鍵はアドレスの同一性で比べる */
    NAOS_CHECK_NULL(amark_extension_get_attachment(ext, &same_content_key));
    NAOS_CHECK_UINT_EQ(0u, test_log.count);

    amark_extension_destroy(ext);
    NAOS_CHECK_UINT_EQ(2u, test_log.count);
    NAOS_CHECK_PTR_EQ(&test_data[0], test_log.data[0]);
    NAOS_CHECK_PTR_EQ(&test_user_a, test_log.user_data[0]);
    NAOS_CHECK_PTR_EQ(&test_data[1], test_log.data[1]);
    NAOS_CHECK_PTR_EQ(&test_user_b, test_log.user_data[1]);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

NAOS_TEST(attachment_rejects_null_arguments)
{
    amark_extension_desc_t desc = test_empty_desc("attach");
    amark_extension_t *ext = NULL;
    size_t live;

    test_allocator_install();
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_extension_create(&desc, &ext));
    live = test_allocator_stats().live;

    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_extension_set_attachment(NULL, &test_key_a, &test_data[0], test_attachment_destroy, NULL));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_extension_set_attachment(ext, NULL, &test_data[0], test_attachment_destroy, NULL));
    NAOS_CHECK_UINT_EQ(live, test_allocator_stats().live);
    NAOS_CHECK_UINT_EQ(0u, test_log.count);

    amark_extension_destroy(ext);
    NAOS_CHECK_UINT_EQ(0u, test_log.count);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

NAOS_TEST(attachment_replace_calls_old_destroy_once)
{
    amark_extension_desc_t desc = test_empty_desc("attach");
    amark_extension_t *ext = NULL;

    test_allocator_install();
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_extension_create(&desc, &ext));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_extension_set_attachment(ext, &test_key_a, &test_data[0],
                                                                 test_attachment_destroy, &test_user_a));

    /* 別のデータへの置換: 旧データの後片付けを旧 user_data で 1 回呼ぶ */
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_extension_set_attachment(ext, &test_key_a, &test_data[1], test_attachment_destroy,
                                                               &test_user_b));
    NAOS_CHECK_UINT_EQ(1u, test_log.count);
    NAOS_CHECK_PTR_EQ(&test_data[0], test_log.data[0]);
    NAOS_CHECK_PTR_EQ(&test_user_a, test_log.user_data[0]);
    NAOS_CHECK_PTR_EQ(&test_data[1], amark_extension_get_attachment(ext, &test_key_a));

    /* 同じデータの再設定は何もしない */
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_extension_set_attachment(ext, &test_key_a, &test_data[1], test_attachment_destroy,
                                                               &test_user_b));
    NAOS_CHECK_UINT_EQ(1u, test_log.count);
    NAOS_CHECK_PTR_EQ(&test_data[1], amark_extension_get_attachment(ext, &test_key_a));

    /* 後片付け関数なしへの置換: 旧データの後片付けは呼ばれ、新データは破棄時に呼ばれない */
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_extension_set_attachment(ext, &test_key_a, &test_data[2], NULL, NULL));
    NAOS_CHECK_UINT_EQ(2u, test_log.count);
    NAOS_CHECK_PTR_EQ(&test_data[1], test_log.data[1]);
    NAOS_CHECK_PTR_EQ(&test_user_b, test_log.user_data[1]);
    NAOS_CHECK_PTR_EQ(&test_data[2], amark_extension_get_attachment(ext, &test_key_a));

    /* 置換は確保をしない（失敗しない） */
    test_allocator_fail_after(0);
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_extension_set_attachment(ext, &test_key_a, &test_data[3], test_attachment_destroy,
                                                               &test_user_a));
    test_allocator_never_fail();
    NAOS_CHECK_UINT_EQ(2u, test_log.count);

    amark_extension_destroy(ext);
    NAOS_CHECK_UINT_EQ(3u, test_log.count);
    NAOS_CHECK_PTR_EQ(&test_data[3], test_log.data[2]);
    NAOS_CHECK_PTR_EQ(&test_user_a, test_log.user_data[2]);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

NAOS_TEST(attachment_remove)
{
    amark_extension_desc_t desc = test_empty_desc("attach");
    amark_extension_t *ext = NULL;

    test_allocator_install();
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_extension_create(&desc, &ext));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_extension_set_attachment(ext, &test_key_a, &test_data[0],
                                                                 test_attachment_destroy, &test_user_a));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_extension_set_attachment(ext, &test_key_b, &test_data[1],
                                                                 test_attachment_destroy, &test_user_b));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_extension_set_attachment(ext, &test_key_c, &test_data[2],
                                                                 test_attachment_destroy, &test_user_a));

    /* data == NULL は削除: 旧データの後片付けを 1 回呼ぶ */
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_extension_set_attachment(ext, &test_key_b, NULL, NULL, NULL));
    NAOS_CHECK_UINT_EQ(1u, test_log.count);
    NAOS_CHECK_PTR_EQ(&test_data[1], test_log.data[0]);
    NAOS_CHECK_PTR_EQ(&test_user_b, test_log.user_data[0]);
    NAOS_CHECK_NULL(amark_extension_get_attachment(ext, &test_key_b));
    NAOS_CHECK_PTR_EQ(&test_data[0], amark_extension_get_attachment(ext, &test_key_a));
    NAOS_CHECK_PTR_EQ(&test_data[2], amark_extension_get_attachment(ext, &test_key_c));

    /* 無い鍵の削除と、削除済みの鍵の再削除は何もしない */
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_extension_set_attachment(ext, &test_key_b, NULL, test_attachment_destroy, NULL));
    NAOS_CHECK_UINT_EQ(1u, test_log.count);

    /* 削除した鍵に再び設定できる */
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_extension_set_attachment(ext, &test_key_b, &test_data[3], test_attachment_destroy,
                                                               &test_user_b));
    NAOS_CHECK_PTR_EQ(&test_data[3], amark_extension_get_attachment(ext, &test_key_b));

    /* 破棄で残りを設定順（a、c、b）に 1 回ずつ後片付けする */
    amark_extension_destroy(ext);
    NAOS_CHECK_UINT_EQ(4u, test_log.count);
    NAOS_CHECK_PTR_EQ(&test_data[0], test_log.data[1]);
    NAOS_CHECK_PTR_EQ(&test_data[2], test_log.data[2]);
    NAOS_CHECK_PTR_EQ(&test_data[3], test_log.data[3]);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

NAOS_TEST(attachment_many_keys_and_destroy_order)
{
    amark_extension_desc_t desc = test_empty_desc("attach");
    amark_extension_t *ext = NULL;
    int keys[TEST_LOG_MAX];
    size_t i;

    test_allocator_install();
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_extension_create(&desc, &ext));
    for (i = 0; i < TEST_LOG_MAX; i++)
    {
        NAOS_REQUIRE_INT_EQ(
            AMARK_OK, amark_extension_set_attachment(ext, &keys[i], &test_data[i], test_attachment_destroy, &keys[i]));
    }

    for (i = 0; i < TEST_LOG_MAX; i++)
    {
        NAOS_CHECK_PTR_EQ(&test_data[i], amark_extension_get_attachment(ext, &keys[i]));
    }

    NAOS_CHECK_UINT_EQ(0u, test_log.count);

    amark_extension_destroy(ext);
    NAOS_CHECK_UINT_EQ((size_t)TEST_LOG_MAX, test_log.count);
    for (i = 0; i < TEST_LOG_MAX; i++)
    {
        NAOS_CHECK_PTR_EQ(&test_data[i], test_log.data[i]);
        NAOS_CHECK_PTR_EQ(&keys[i], test_log.user_data[i]);
    }

    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

/* ---- 確保の失敗注入 ---- */

/*
 * 生成の失敗注入の網羅パターン。成功させる確保の回数 0, 1, 2, ... で失敗させ、成功するまで続ける。
 * 各失敗で NO_MEMORY、*ext を変えず、生存ブロック数が 0 であることを確かめ、注入した失敗の回数を返す
 */
static size_t test_exhaust_create_failures(const amark_extension_desc_t *desc)
{
    size_t successes;
    size_t failures = 0;

    for (successes = 0;; successes++)
    {
        amark_extension_t *ext = test_sentinel_ext();
        amark_error_t err;

        test_allocator_install();
        test_allocator_fail_after(successes);
        err = amark_extension_create(desc, &ext);
        test_allocator_never_fail();

        NAOS_NOTE("successes %u", (unsigned)successes);
        if (err == AMARK_OK)
        {
            NAOS_CHECK_TRUE(ext != test_sentinel_ext());
            NAOS_CHECK_UINT_EQ(desc->node_kind_count, amark_extension_get_kind_count(ext));
            amark_extension_destroy(ext);
            NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
            break;
        }

        failures++;
        NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, err);
        NAOS_CHECK_PTR_EQ(test_sentinel_ext(), ext);
        NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
        if (failures > 1000u)
        {
            NAOS_FAIL("失敗注入が終わらない");
            break;
        }
    }

    return failures;
}

NAOS_TEST(create_failure_injection_minimal)
{
    amark_extension_desc_t desc = test_empty_desc("minimal");

    /* 拡張と名前の複製 */
    NAOS_CHECK_UINT_EQ(2u, test_exhaust_create_failures(&desc));
}

NAOS_TEST(create_failure_injection_full)
{
    test_parts_t parts;

    test_parts_init(&parts);
    /* 拡張、名前、4 つの配列の複製、種別の配列、レジストリ、種別 3 つ（各 2 回）、レジストリの配列 */
    NAOS_CHECK_UINT_EQ(15u, test_exhaust_create_failures(&parts.desc));
}

NAOS_TEST(create_failure_injection_many_kinds)
{
    amark_node_kind_desc_t kinds[9];
    char names[9][8];
    amark_extension_desc_t desc = test_empty_desc("many");
    size_t i;

    for (i = 0; i < 9; i++)
    {
        (void)snprintf(names[i], sizeof(names[i]), "k_%u", (unsigned)i);
        kinds[i] = test_kind_desc(names[i], AMARK_NODE_CATEGORY_INLINE, AMARK_NODE_CONTENT_NONE);
    }

    desc.node_kinds = kinds;
    desc.node_kind_count = 9;
    /* 拡張、名前、種別の配列、レジストリ、種別 9 つ（各 2 回）、レジストリの配列の確保と伸長 2 回（4 から 8、8 から
     * 16） */
    NAOS_CHECK_UINT_EQ(25u, test_exhaust_create_failures(&desc));
}

/*
 * attachment の新しい鍵の失敗注入。prefill 個の鍵を設定済みの拡張に新しい鍵を設定する操作を、
 * 成功させる確保の回数 0, 1, ... で失敗させ、各失敗で NO_MEMORY、後片付けを呼ばない（所有は呼び出し側に
 * 残る）、既存の鍵と生存ブロック数が変わらないことを確かめ、注入した失敗の回数を返す
 */
static size_t test_exhaust_attachment_failures(size_t prefill)
{
    size_t successes;
    size_t failures = 0;

    for (successes = 0;; successes++)
    {
        amark_extension_desc_t desc = test_empty_desc("attach");
        amark_extension_t *ext = NULL;
        int keys[TEST_LOG_MAX];
        amark_error_t err;
        size_t live;
        size_t i;

        test_log_reset();
        test_allocator_install();
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_extension_create(&desc, &ext));
        for (i = 0; i < prefill; i++)
        {
            NAOS_REQUIRE_INT_EQ(
                AMARK_OK, amark_extension_set_attachment(ext, &keys[i], &test_data[i], test_attachment_destroy, NULL));
        }

        live = test_allocator_stats().live;
        test_allocator_fail_after(successes);
        err = amark_extension_set_attachment(ext, &test_key_a, &test_data[prefill], test_attachment_destroy,
                                             &test_user_a);
        test_allocator_never_fail();

        NAOS_NOTE("prefill %u, successes %u", (unsigned)prefill, (unsigned)successes);
        if (err == AMARK_OK)
        {
            NAOS_CHECK_PTR_EQ(&test_data[prefill], amark_extension_get_attachment(ext, &test_key_a));
            amark_extension_destroy(ext);
            NAOS_CHECK_UINT_EQ(prefill + 1u, test_log.count);
            NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
            break;
        }

        failures++;
        NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, err);
        NAOS_CHECK_UINT_EQ(0u, test_log.count);
        NAOS_CHECK_UINT_EQ(live, test_allocator_stats().live);
        NAOS_CHECK_NULL(amark_extension_get_attachment(ext, &test_key_a));
        for (i = 0; i < prefill; i++)
        {
            NAOS_CHECK_PTR_EQ(&test_data[i], amark_extension_get_attachment(ext, &keys[i]));
        }

        /* 失敗の後も拡張は使え、破棄で既存の鍵だけを後片付けする */
        amark_extension_destroy(ext);
        NAOS_CHECK_UINT_EQ(prefill, test_log.count);
        NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
        if (failures > 100u)
        {
            NAOS_FAIL("失敗注入が終わらない");
            break;
        }
    }

    return failures;
}

NAOS_TEST(attachment_failure_injection)
{
    /* 最初の鍵で配列を確保する */
    NAOS_CHECK_UINT_EQ(1u, test_exhaust_attachment_failures(0));
    /* 空きがあれば確保しない */
    NAOS_CHECK_UINT_EQ(0u, test_exhaust_attachment_failures(1));
    /* 容量 4 から 8 への伸長 */
    NAOS_CHECK_UINT_EQ(1u, test_exhaust_attachment_failures(4));
    /* 容量 8 から 16 への伸長 */
    NAOS_CHECK_UINT_EQ(1u, test_exhaust_attachment_failures(8));
}

/* clang-format off */
NAOS_SUITE(extension,
    NAOS_SET_SETUP(reset_log),
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(create_minimal_extension),
    NAOS_ADD_TEST(create_full_extension_registers_kinds_in_order),
    NAOS_ADD_TEST(kinds_are_usable_for_nodes),
    NAOS_ADD_TEST(names_are_copied_at_creation),
    NAOS_ADD_TEST(extensions_are_independent),
    NAOS_ADD_TEST(null_arguments_to_getters),
    NAOS_ADD_TEST(create_rejects_null_arguments),
    NAOS_ADD_TEST(create_rejects_null_arrays_and_elements),
    NAOS_ADD_TEST(extension_name_format),
    NAOS_ADD_TEST(part_name_format),
    NAOS_ADD_TEST(part_names_are_unique_across_categories),
    NAOS_ADD_TEST(required_functions),
    NAOS_ADD_TEST(state_functions_are_paired),
    NAOS_ADD_TEST(block_content_must_be_defined),
    NAOS_ADD_TEST(start_chars_boundaries),
    NAOS_ADD_TEST(trigger_boundaries),
    NAOS_ADD_TEST(kind_names_must_not_collide),
    NAOS_ADD_TEST(kind_descriptor_errors),
    NAOS_ADD_TEST(validation_order),
    NAOS_ADD_TEST(attachment_set_and_get),
    NAOS_ADD_TEST(attachment_rejects_null_arguments),
    NAOS_ADD_TEST(attachment_replace_calls_old_destroy_once),
    NAOS_ADD_TEST(attachment_remove),
    NAOS_ADD_TEST(attachment_many_keys_and_destroy_order),
    NAOS_ADD_TEST(create_failure_injection_minimal),
    NAOS_ADD_TEST(create_failure_injection_full),
    NAOS_ADD_TEST(create_failure_injection_many_kinds),
    NAOS_ADD_TEST(attachment_failure_injection)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(extension)
)
/* clang-format on */
