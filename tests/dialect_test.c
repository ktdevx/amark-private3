/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 方言のテスト。拡張の追加と所有の移転、二重所有の拒否、各種の名前の衝突（拡張名・部品名・ノード種別名）で
 * 方言が変わらず拡張が呼び出し側に残ること、拡張名と部品名の同名を許すこと、取り外し、検索と列挙、
 * 優先順位の上書き、凍結と凍結後の変更の拒否、方言に所有された拡張の破棄が何もしないこと、方言の破棄で
 * 拡張と attachment が解放されること、確保の失敗注入の網羅パターンを確かめる。
 * 試行順（凍結時の呼び出し表の並び）の観測は主にブロック構文とインライン構文のテストで行い、ここでは
 * 1 つの分類に多数の部品がある場合の並び（14.4）と、パーサの生成・一括パースの後の変更の拒否（14.7）を
 * 確かめる。
 */
#include <amark/block_syntax.h>
#include <amark/dialect.h>
#include <amark/error.h>
#include <amark/extension.h>
#include <amark/inline_syntax.h>
#include <amark/memory.h>
#include <amark/node.h>
#include <amark/node_kind.h>
#include <amark/parser.h>
#include <amark/slice.h>

#include <naos/naos.h>

#include "support/test_allocator.h"

#include <stddef.h>
#include <string.h>

/* ---- 構文の関数（方言の組み立てだけに使い、呼ばれない） ---- */

static amark_error_t test_block_start(amark_block_context_t *ctx, void *user_data, amark_block_start_result_t *result)
{
    (void)ctx;
    (void)user_data;

    *result = AMARK_BLOCK_START_NONE;

    return AMARK_OK;
}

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

/* ---- 記述子を組み立てる ---- */

/*
 * 各分類の部品を高々 1 つずつ持つ拡張の記述子。部品名・種別名に NULL を渡した分類は宣言しない。
 * 記述子は拡張より長く生きる必要があるため、テストの関数のローカル変数として方言の破棄まで保つ
 */
typedef struct test_desc
{
    amark_block_syntax_t block;
    const amark_block_syntax_t *block_ptr;
    amark_inline_syntax_t inline_syntax;
    const amark_inline_syntax_t *inline_ptr;
    amark_paragraph_processor_t processor;
    const amark_paragraph_processor_t *processor_ptr;
    amark_postprocessor_t postprocessor;
    const amark_postprocessor_t *postprocessor_ptr;
    amark_node_kind_desc_t kind;
    amark_extension_desc_t desc;
} test_desc_t;

static void test_desc_init(test_desc_t *d, const char *ext_name, const char *block, const char *inl, const char *proc,
                           const char *post, const char *kind)
{
    memset(d, 0, sizeof(*d));
    d->desc.name = amark_slice_from_cstr(ext_name);

    if (block != NULL)
    {
        d->block.name = amark_slice_from_cstr(block);
        d->block.start_chars = ">";
        d->block.content = AMARK_BLOCK_CONTENT_BLOCKS;
        d->block.start = test_block_start;
        d->block_ptr = &d->block;
        d->desc.block_syntaxes = &d->block_ptr;
        d->desc.block_syntax_count = 1;
    }

    if (inl != NULL)
    {
        d->inline_syntax.name = amark_slice_from_cstr(inl);
        d->inline_syntax.triggers = "*_*";
        d->inline_syntax.parse = test_inline_parse;
        d->inline_ptr = &d->inline_syntax;
        d->desc.inline_syntaxes = &d->inline_ptr;
        d->desc.inline_syntax_count = 1;
    }

    if (proc != NULL)
    {
        d->processor.name = amark_slice_from_cstr(proc);
        d->processor.process = test_paragraph_process;
        d->processor_ptr = &d->processor;
        d->desc.paragraph_processors = &d->processor_ptr;
        d->desc.paragraph_processor_count = 1;
    }

    if (post != NULL)
    {
        d->postprocessor.name = amark_slice_from_cstr(post);
        d->postprocessor.process = test_postprocess;
        d->postprocessor_ptr = &d->postprocessor;
        d->desc.postprocessors = &d->postprocessor_ptr;
        d->desc.postprocessor_count = 1;
    }

    if (kind != NULL)
    {
        d->kind.name = amark_slice_from_cstr(kind);
        d->kind.category = AMARK_NODE_CATEGORY_BLOCK;
        d->kind.content = AMARK_NODE_CONTENT_BLOCKS;
        d->desc.node_kinds = &d->kind;
        d->desc.node_kind_count = 1;
    }
}

/* 拡張の記述子 desc から拡張を作る（失敗したらテストを止める） */
static amark_extension_t *test_ext_create_from(const amark_extension_desc_t *desc)
{
    amark_extension_t *ext = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_extension_create(desc, &ext));
    NAOS_REQUIRE_NOT_NULL(ext);

    return ext;
}

/* 記述子から拡張を作る（失敗したらテストを止める） */
static amark_extension_t *test_ext_create(const test_desc_t *d)
{
    return test_ext_create_from(&d->desc);
}

/* ---- attachment の後片付けの記録 ---- */

static size_t test_destroy_count;

static void test_attachment_destroy(void *data, void *user_data)
{
    (void)data;
    (void)user_data;

    test_destroy_count++;
}

static int test_key_a;
static int test_key_b;
static int test_data_a;
static int test_data_b;

NAOS_SETUP(reset_log)
{
    test_destroy_count = 0;
}

NAOS_TEARDOWN(restore_default)
{
    test_allocator_uninstall();
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_allocator_set(NULL));
}

/*
 * 方言 dialect への ext の追加が expected で失敗し、方言の拡張の数が変わらず、ext の所有が呼び出し側に
 * 残る（amark_extension_destroy で実際に解放される）ことを確かめる。ext は破棄する
 */
static void test_check_add_fails_and_destroy(amark_dialect_t *dialect, amark_extension_t *ext, amark_error_t expected)
{
    size_t count = amark_dialect_get_extension_count(dialect);
    size_t live;

    NAOS_CHECK_INT_EQ((int)expected, (int)amark_dialect_add_extension(dialect, ext));
    NAOS_CHECK_UINT_EQ(count, amark_dialect_get_extension_count(dialect));
    NAOS_CHECK_TRUE(amark_dialect_find_extension(dialect, amark_extension_get_name(ext)) != ext);

    live = test_allocator_stats().live;
    amark_extension_destroy(ext);
    NAOS_CHECK_TRUE(test_allocator_stats().live < live);
}

/* ---- 生成と空の方言 ---- */

NAOS_TEST(create_empty_dialect)
{
    amark_dialect_t *dialect = NULL;

    test_allocator_install();
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
    NAOS_REQUIRE_NOT_NULL(dialect);
    NAOS_CHECK_UINT_EQ(0u, amark_dialect_get_extension_count(dialect));
    NAOS_CHECK_NULL(amark_dialect_get_extension_at(dialect, 0));
    NAOS_CHECK_NULL(amark_dialect_find_extension(dialect, amark_slice_from_cstr("none")));
    NAOS_CHECK_FALSE(amark_dialect_is_frozen(dialect));

    amark_dialect_destroy(dialect);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

NAOS_TEST(null_arguments)
{
    amark_dialect_t *dialect = NULL;
    test_desc_t d;
    amark_extension_t *ext;

    test_allocator_install();
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_dialect_create(NULL));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));

    test_desc_init(&d, "ext", "blk", NULL, NULL, NULL, NULL);
    ext = test_ext_create(&d);

    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_dialect_add_extension(NULL, ext));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_dialect_add_extension(dialect, NULL));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_dialect_remove_extension(NULL, amark_slice_from_cstr("ext")));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_dialect_set_priority(NULL, amark_slice_from_cstr("blk"), 1));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_dialect_freeze(NULL));

    NAOS_CHECK_NULL(amark_dialect_find_extension(NULL, amark_slice_from_cstr("ext")));
    NAOS_CHECK_UINT_EQ(0u, amark_dialect_get_extension_count(NULL));
    NAOS_CHECK_NULL(amark_dialect_get_extension_at(NULL, 0));
    NAOS_CHECK_NULL(amark_dialect_find_kind(NULL, amark_slice_from_cstr("paragraph")));
    NAOS_CHECK_FALSE(amark_dialect_is_frozen(NULL));

    /* data のない空でないスライスはどの名前とも一致しない */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, ext));
    NAOS_CHECK_NULL(amark_dialect_find_extension(dialect, amark_slice_make(NULL, 3)));
    NAOS_CHECK_NULL(amark_dialect_find_kind(dialect, amark_slice_make(NULL, 3)));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_dialect_remove_extension(dialect, amark_slice_make(NULL, 3)));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_dialect_set_priority(dialect, amark_slice_make(NULL, 3), 1));
    NAOS_CHECK_UINT_EQ(1u, amark_dialect_get_extension_count(dialect));

    amark_dialect_destroy(NULL);
    amark_dialect_destroy(dialect);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

/* ---- 追加と所有 ---- */

NAOS_TEST(add_transfers_ownership_and_keeps_order)
{
    amark_dialect_t *dialect = NULL;
    test_desc_t d[5];
    amark_extension_t *ext[5];
    size_t i;
    static const char *const names[5] = {"one", "two", "three", "four", "five"};
    static const char *const blocks[5] = {"blk1", "blk2", "blk3", "blk4", "blk5"};

    test_allocator_install();
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));

    /* 初期容量を超える数を追加して伸長を通す */
    for (i = 0; i < 5; i++)
    {
        test_desc_init(&d[i], names[i], blocks[i], NULL, NULL, NULL, NULL);
        ext[i] = test_ext_create(&d[i]);
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, ext[i]));
    }

    NAOS_CHECK_UINT_EQ(5u, amark_dialect_get_extension_count(dialect));
    for (i = 0; i < 5; i++)
    {
        NAOS_CHECK_PTR_EQ(ext[i], amark_dialect_get_extension_at(dialect, i));
        NAOS_CHECK_PTR_EQ(ext[i], amark_dialect_find_extension(dialect, amark_slice_from_cstr(names[i])));
    }

    NAOS_CHECK_NULL(amark_dialect_get_extension_at(dialect, 5));
    NAOS_CHECK_NULL(amark_dialect_find_extension(dialect, amark_slice_from_cstr("six")));
    NAOS_CHECK_NULL(amark_dialect_find_extension(dialect, amark_slice_from_cstr("on")));
    NAOS_CHECK_NULL(amark_dialect_find_extension(dialect, amark_slice_from_cstr("blk1")));

    amark_dialect_destroy(dialect);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

NAOS_TEST(destroy_of_owned_extension_does_nothing)
{
    amark_dialect_t *dialect = NULL;
    test_desc_t d;
    amark_extension_t *ext;
    size_t live;

    test_allocator_install();
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
    test_desc_init(&d, "owned", "blk", "inl", "proc", "post", "kind_owned");
    ext = test_ext_create(&d);
    NAOS_REQUIRE_INT_EQ(AMARK_OK,
                        amark_extension_set_attachment(ext, &test_key_a, &test_data_a, test_attachment_destroy, NULL));
    NAOS_REQUIRE_INT_EQ(AMARK_OK,
                        amark_extension_set_attachment(ext, &test_key_b, &test_data_b, test_attachment_destroy, NULL));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, ext));

    /* 方言に所有された拡張の破棄は何もしない */
    live = test_allocator_stats().live;
    amark_extension_destroy(ext);
    NAOS_CHECK_UINT_EQ(live, test_allocator_stats().live);
    NAOS_CHECK_UINT_EQ(0u, test_destroy_count);
    NAOS_CHECK_PTR_EQ(ext, amark_dialect_get_extension_at(dialect, 0));
    NAOS_CHECK_PTR_EQ(&test_data_a, amark_extension_get_attachment(ext, &test_key_a));

    /* 凍結後も同じ */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_freeze(dialect));
    live = test_allocator_stats().live;
    amark_extension_destroy(ext);
    NAOS_CHECK_UINT_EQ(live, test_allocator_stats().live);
    NAOS_CHECK_UINT_EQ(0u, test_destroy_count);

    /* 方言の破棄で拡張と attachment が解放される */
    amark_dialect_destroy(dialect);
    NAOS_CHECK_UINT_EQ(2u, test_destroy_count);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

NAOS_TEST(double_ownership_is_rejected)
{
    amark_dialect_t *dialect = NULL;
    amark_dialect_t *other = NULL;
    test_desc_t d;
    amark_extension_t *ext;

    test_allocator_install();
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&other));
    test_desc_init(&d, "ext", "blk", NULL, NULL, NULL, NULL);
    ext = test_ext_create(&d);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, ext));

    /* 同じ方言への再追加（名前の衝突より状態の検査が先） */
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_STATE, amark_dialect_add_extension(dialect, ext));
    NAOS_CHECK_UINT_EQ(1u, amark_dialect_get_extension_count(dialect));

    /* 他の方言への追加 */
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_STATE, amark_dialect_add_extension(other, ext));
    NAOS_CHECK_UINT_EQ(0u, amark_dialect_get_extension_count(other));
    NAOS_CHECK_PTR_EQ(ext, amark_dialect_get_extension_at(dialect, 0));

    amark_dialect_destroy(other);
    amark_dialect_destroy(dialect);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

/* ---- 名前の衝突 ---- */

NAOS_TEST(name_collisions_leave_dialect_unchanged)
{
    amark_dialect_t *dialect = NULL;
    test_desc_t base;
    test_desc_t d;

    test_allocator_install();
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
    test_desc_init(&base, "base", "blk", "inl", "proc", "post", "kind_base");
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, test_ext_create(&base)));

    /* 拡張名 */
    test_desc_init(&d, "base", "blk_x", NULL, NULL, NULL, NULL);
    test_check_add_fails_and_destroy(dialect, test_ext_create(&d), AMARK_ERROR_ALREADY_EXISTS);

    /* 同じ分類の部品名 */
    test_desc_init(&d, "other", "blk", NULL, NULL, NULL, NULL);
    test_check_add_fails_and_destroy(dialect, test_ext_create(&d), AMARK_ERROR_ALREADY_EXISTS);
    test_desc_init(&d, "other", NULL, "inl", NULL, NULL, NULL);
    test_check_add_fails_and_destroy(dialect, test_ext_create(&d), AMARK_ERROR_ALREADY_EXISTS);
    test_desc_init(&d, "other", NULL, NULL, "proc", NULL, NULL);
    test_check_add_fails_and_destroy(dialect, test_ext_create(&d), AMARK_ERROR_ALREADY_EXISTS);
    test_desc_init(&d, "other", NULL, NULL, NULL, "post", NULL);
    test_check_add_fails_and_destroy(dialect, test_ext_create(&d), AMARK_ERROR_ALREADY_EXISTS);

    /* 分類をまたぐ部品名（ブロック構文と後処理、インライン構文と処理器、など） */
    test_desc_init(&d, "other", NULL, NULL, NULL, "blk", NULL);
    test_check_add_fails_and_destroy(dialect, test_ext_create(&d), AMARK_ERROR_ALREADY_EXISTS);
    test_desc_init(&d, "other", "post", NULL, NULL, NULL, NULL);
    test_check_add_fails_and_destroy(dialect, test_ext_create(&d), AMARK_ERROR_ALREADY_EXISTS);
    test_desc_init(&d, "other", NULL, NULL, "inl", NULL, NULL);
    test_check_add_fails_and_destroy(dialect, test_ext_create(&d), AMARK_ERROR_ALREADY_EXISTS);
    test_desc_init(&d, "other", NULL, "proc", NULL, NULL, NULL);
    test_check_add_fails_and_destroy(dialect, test_ext_create(&d), AMARK_ERROR_ALREADY_EXISTS);

    /* 2 つ目以降の部品だけが衝突する場合 */
    test_desc_init(&d, "other", "blk_y", "inl_y", "proc_y", "post", NULL);
    test_check_add_fails_and_destroy(dialect, test_ext_create(&d), AMARK_ERROR_ALREADY_EXISTS);

    /* ノード種別名 */
    test_desc_init(&d, "other", "blk_z", NULL, NULL, NULL, "kind_base");
    test_check_add_fails_and_destroy(dialect, test_ext_create(&d), AMARK_ERROR_ALREADY_EXISTS);

    /* 方言は変わっていない */
    NAOS_CHECK_UINT_EQ(1u, amark_dialect_get_extension_count(dialect));
    NAOS_CHECK_NULL(amark_dialect_find_extension(dialect, amark_slice_from_cstr("other")));
    NAOS_CHECK_NULL(amark_dialect_find_kind(dialect, amark_slice_from_cstr("kind_z")));

    /* 衝突のない拡張は追加できる */
    test_desc_init(&d, "other", "blk_z", "inl_z", "proc_z", "post_z", "kind_z");
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, test_ext_create(&d)));
    NAOS_CHECK_UINT_EQ(2u, amark_dialect_get_extension_count(dialect));

    amark_dialect_destroy(dialect);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

NAOS_TEST(extension_name_and_part_name_may_coincide)
{
    amark_dialect_t *dialect = NULL;
    test_desc_t a;
    test_desc_t b;
    test_desc_t c;
    test_desc_t k;

    test_allocator_install();
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));

    /* 拡張 emphasis が構文 emphasis を持つ */
    test_desc_init(&a, "emphasis", NULL, "emphasis", NULL, NULL, NULL);
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, test_ext_create(&a)));

    /* 部品名が既存の拡張名と同じ */
    test_desc_init(&b, "table", "strike", NULL, NULL, NULL, NULL);
    test_desc_init(&c, "strike", NULL, NULL, "table", NULL, NULL);
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, test_ext_create(&b)));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, test_ext_create(&c)));
    NAOS_CHECK_UINT_EQ(3u, amark_dialect_get_extension_count(dialect));

    /* 種別名も拡張名・部品名とは別の名前空間 */
    test_desc_init(&k, "kinds", NULL, NULL, NULL, NULL, "table");
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, test_ext_create(&k)));
    NAOS_CHECK_UINT_EQ(4u, amark_dialect_get_extension_count(dialect));

    amark_dialect_destroy(dialect);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

/* ---- 取り外し ---- */

NAOS_TEST(remove_extension)
{
    amark_dialect_t *dialect = NULL;
    test_desc_t a;
    test_desc_t b;
    test_desc_t c;
    test_desc_t again;
    amark_extension_t *ext_a;
    amark_extension_t *ext_b;
    amark_extension_t *ext_c;
    size_t live;

    test_allocator_install();
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
    test_desc_init(&a, "alpha", "blk_a", NULL, NULL, NULL, "kind_a");
    test_desc_init(&b, "beta", "blk_b", "inl_b", NULL, NULL, "kind_b");
    test_desc_init(&c, "gamma", "blk_c", NULL, NULL, NULL, NULL);
    ext_a = test_ext_create(&a);
    ext_b = test_ext_create(&b);
    ext_c = test_ext_create(&c);
    NAOS_REQUIRE_INT_EQ(
        AMARK_OK, amark_extension_set_attachment(ext_b, &test_key_a, &test_data_a, test_attachment_destroy, NULL));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, ext_a));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, ext_b));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, ext_c));

    /* 見つからない名前 */
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_dialect_remove_extension(dialect, amark_slice_from_cstr("delta")));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_dialect_remove_extension(dialect, amark_slice_from_cstr("blk_b")));
    NAOS_CHECK_UINT_EQ(3u, amark_dialect_get_extension_count(dialect));

    /* 真ん中を取り外すと破棄され（attachment の後片付けも呼ばれ）、残りの順序が保たれる */
    live = test_allocator_stats().live;
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_dialect_remove_extension(dialect, amark_slice_from_cstr("beta")));
    NAOS_CHECK_TRUE(test_allocator_stats().live < live);
    NAOS_CHECK_UINT_EQ(1u, test_destroy_count);
    NAOS_CHECK_UINT_EQ(2u, amark_dialect_get_extension_count(dialect));
    NAOS_CHECK_PTR_EQ(ext_a, amark_dialect_get_extension_at(dialect, 0));
    NAOS_CHECK_PTR_EQ(ext_c, amark_dialect_get_extension_at(dialect, 1));
    NAOS_CHECK_NULL(amark_dialect_find_extension(dialect, amark_slice_from_cstr("beta")));
    NAOS_CHECK_NULL(amark_dialect_find_kind(dialect, amark_slice_from_cstr("kind_b")));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_dialect_remove_extension(dialect, amark_slice_from_cstr("beta")));

    /* 取り外した拡張の名前・部品名・種別名は再び使える */
    test_desc_init(&again, "beta", "blk_b", "inl_b", NULL, NULL, "kind_b");
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, test_ext_create(&again)));
    NAOS_CHECK_UINT_EQ(3u, amark_dialect_get_extension_count(dialect));
    NAOS_CHECK_NOT_NULL(amark_dialect_find_kind(dialect, amark_slice_from_cstr("kind_b")));

    /* 先頭と末尾 */
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_dialect_remove_extension(dialect, amark_slice_from_cstr("alpha")));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_dialect_remove_extension(dialect, amark_slice_from_cstr("beta")));
    NAOS_CHECK_UINT_EQ(1u, amark_dialect_get_extension_count(dialect));
    NAOS_CHECK_PTR_EQ(ext_c, amark_dialect_get_extension_at(dialect, 0));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_dialect_remove_extension(dialect, amark_slice_from_cstr("gamma")));
    NAOS_CHECK_UINT_EQ(0u, amark_dialect_get_extension_count(dialect));

    amark_dialect_destroy(dialect);
    NAOS_CHECK_UINT_EQ(1u, test_destroy_count);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

/* ---- 種別の検索 ---- */

NAOS_TEST(find_kind_searches_standard_then_extensions)
{
    amark_dialect_t *dialect = NULL;
    test_desc_t a;
    test_desc_t b;
    amark_extension_t *ext_a;
    amark_extension_t *ext_b;
    amark_node_type_t type;

    test_allocator_install();
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));

    /* 拡張がなくても標準種別は見つかる */
    for (type = AMARK_NODE_DOCUMENT; type <= AMARK_NODE_IMAGE; type = (amark_node_type_t)(type + 1))
    {
        const amark_node_kind_t *standard = amark_node_kind_get_standard(type);

        NAOS_CHECK_PTR_EQ(standard, amark_dialect_find_kind(dialect, amark_node_kind_get_name(standard)));
    }

    test_desc_init(&a, "alpha", NULL, NULL, NULL, NULL, "table");
    test_desc_init(&b, "beta", NULL, NULL, NULL, NULL, "strike");
    ext_a = test_ext_create(&a);
    ext_b = test_ext_create(&b);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, ext_a));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, ext_b));

    NAOS_CHECK_PTR_EQ(amark_extension_get_kind_at(ext_a, 0),
                      amark_dialect_find_kind(dialect, amark_slice_from_cstr("table")));
    NAOS_CHECK_PTR_EQ(amark_extension_get_kind_at(ext_b, 0),
                      amark_dialect_find_kind(dialect, amark_slice_from_cstr("strike")));
    NAOS_CHECK_PTR_EQ(amark_node_kind_get_standard(AMARK_NODE_PARAGRAPH),
                      amark_dialect_find_kind(dialect, amark_slice_from_cstr("paragraph")));
    NAOS_CHECK_NULL(amark_dialect_find_kind(dialect, amark_slice_from_cstr("missing")));
    NAOS_CHECK_NULL(amark_dialect_find_kind(dialect, amark_slice_from_cstr("alpha")));
    NAOS_CHECK_NULL(amark_dialect_find_kind(dialect, amark_slice_from_cstr("")));

    amark_dialect_destroy(dialect);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

/* ---- 優先順位 ---- */

NAOS_TEST(set_priority)
{
    amark_dialect_t *dialect = NULL;
    test_desc_t a;
    test_desc_t again;

    test_allocator_install();
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));

    /* 部品がない方言 */
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_dialect_set_priority(dialect, amark_slice_from_cstr("blk"), 1));

    test_desc_init(&a, "alpha", "blk", "inl", "proc", "post", "kind_a");
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, test_ext_create(&a)));

    /* 各分類の部品名で上書きできる。同じ名前の再設定も成功する */
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_dialect_set_priority(dialect, amark_slice_from_cstr("blk"), -5));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_dialect_set_priority(dialect, amark_slice_from_cstr("inl"), 3));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_dialect_set_priority(dialect, amark_slice_from_cstr("proc"), 7));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_dialect_set_priority(dialect, amark_slice_from_cstr("post"), 9));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_dialect_set_priority(dialect, amark_slice_from_cstr("blk"), 2));

    /* 拡張名・種別名・未知の名前は部品名でない */
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_dialect_set_priority(dialect, amark_slice_from_cstr("alpha"), 1));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_dialect_set_priority(dialect, amark_slice_from_cstr("kind_a"), 1));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_dialect_set_priority(dialect, amark_slice_from_cstr("bl"), 1));

    /* 取り外すと名前は見つからないが、追加し直せば再び設定でき、凍結できる */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_remove_extension(dialect, amark_slice_from_cstr("alpha")));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_dialect_set_priority(dialect, amark_slice_from_cstr("blk"), 1));
    test_desc_init(&again, "alpha2", NULL, NULL, NULL, "blk", NULL);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, test_ext_create(&again)));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_dialect_set_priority(dialect, amark_slice_from_cstr("blk"), 4));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_dialect_freeze(dialect));

    amark_dialect_destroy(dialect);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

/* ---- 凍結 ---- */

NAOS_TEST(freeze_rejects_changes)
{
    amark_dialect_t *dialect = NULL;
    test_desc_t a;
    test_desc_t b;
    amark_extension_t *ext_b;

    test_allocator_install();
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
    test_desc_init(&a, "alpha", "blk", "inl", "proc", "post", "kind_a");
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, test_ext_create(&a)));

    NAOS_CHECK_FALSE(amark_dialect_is_frozen(dialect));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_dialect_freeze(dialect));
    NAOS_CHECK_TRUE(amark_dialect_is_frozen(dialect));

    /* 再度の凍結は何もしない（確保もしない） */
    {
        size_t allocations = test_allocator_stats().allocations;

        NAOS_CHECK_INT_EQ(AMARK_OK, amark_dialect_freeze(dialect));
        NAOS_CHECK_UINT_EQ(allocations, test_allocator_stats().allocations);
        NAOS_CHECK_TRUE(amark_dialect_is_frozen(dialect));
    }

    /* 追加は不正な状態で、拡張は呼び出し側に残る（衝突しない拡張でも、衝突する拡張でも状態が先） */
    test_desc_init(&b, "beta", "blk_b", NULL, NULL, NULL, NULL);
    ext_b = test_ext_create(&b);
    test_check_add_fails_and_destroy(dialect, ext_b, AMARK_ERROR_INVALID_STATE);
    test_check_add_fails_and_destroy(dialect, test_ext_create(&a), AMARK_ERROR_INVALID_STATE);

    /* 取り外し・優先順位の変更も不正な状態（見つからない名前より状態が先） */
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_STATE,
                      amark_dialect_remove_extension(dialect, amark_slice_from_cstr("alpha")));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_STATE,
                      amark_dialect_remove_extension(dialect, amark_slice_from_cstr("none")));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_STATE, amark_dialect_set_priority(dialect, amark_slice_from_cstr("blk"), 1));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_STATE, amark_dialect_set_priority(dialect, amark_slice_from_cstr("none"), 1));

    /* 構成は変わらず、検索は続けて使える */
    NAOS_CHECK_UINT_EQ(1u, amark_dialect_get_extension_count(dialect));
    NAOS_CHECK_NOT_NULL(amark_dialect_find_extension(dialect, amark_slice_from_cstr("alpha")));
    NAOS_CHECK_NOT_NULL(amark_dialect_find_kind(dialect, amark_slice_from_cstr("kind_a")));

    amark_dialect_destroy(dialect);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

NAOS_TEST(freeze_empty_dialect_allocates_nothing)
{
    amark_dialect_t *dialect = NULL;
    size_t allocations;

    test_allocator_install();
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
    allocations = test_allocator_stats().allocations;

    /* 失敗を注入しても、確保しない凍結は成功する */
    test_allocator_fail_after(0);
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_dialect_freeze(dialect));
    test_allocator_never_fail();
    NAOS_CHECK_UINT_EQ(allocations, test_allocator_stats().allocations);
    NAOS_CHECK_TRUE(amark_dialect_is_frozen(dialect));

    amark_dialect_destroy(dialect);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

NAOS_TEST(freeze_with_many_parts)
{
    amark_dialect_t *dialect = NULL;
    test_desc_t d[3];
    test_desc_t only_kind;

    test_allocator_install();
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
    test_desc_init(&d[0], "one", "blk1", "inl1", "proc1", "post1", NULL);
    test_desc_init(&d[1], "two", "blk2", "inl2", NULL, "post2", "kind_two");
    test_desc_init(&d[2], "three", "blk3", "inl3", "proc3", NULL, NULL);
    d[1].block.start = NULL;
    d[1].inline_syntax.triggers = "\n `";
    d[2].inline_syntax.triggers = "*";
    d[2].block.priority = -1;
    test_desc_init(&only_kind, "four", NULL, NULL, NULL, NULL, "kind_four");

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, test_ext_create(&d[0])));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, test_ext_create(&d[1])));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, test_ext_create(&d[2])));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, test_ext_create(&only_kind)));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_set_priority(dialect, amark_slice_from_cstr("post2"), -3));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_set_priority(dialect, amark_slice_from_cstr("inl1"), 8));

    NAOS_CHECK_INT_EQ(AMARK_OK, amark_dialect_freeze(dialect));
    NAOS_CHECK_TRUE(amark_dialect_is_frozen(dialect));
    NAOS_CHECK_UINT_EQ(4u, amark_dialect_get_extension_count(dialect));

    amark_dialect_destroy(dialect);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

/* ---- 試行順の記録 ---- */

/* 記録する開始判定の最大数 */
#define TEST_TRIAL_MAX 64

static size_t test_trial_log[TEST_TRIAL_MAX];
static size_t test_trial_count;

/* user_data の指す番号を記録して開かない開始判定 */
static amark_error_t test_trial_start(amark_block_context_t *ctx, void *user_data, amark_block_start_result_t *result)
{
    (void)ctx;

    if (test_trial_count < TEST_TRIAL_MAX)
    {
        test_trial_log[test_trial_count] = *(const size_t *)user_data;
    }

    test_trial_count++;
    *result = AMARK_BLOCK_START_NONE;

    return AMARK_OK;
}

/* 記録を空にしてから dialect で 1 行を一括パースし、開始判定が呼ばれた回数を返す */
static size_t test_trial_parse(amark_dialect_t *dialect)
{
    amark_node_t *doc = NULL;

    test_trial_count = 0;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(dialect, "x", 1, NULL, &doc));
    NAOS_REQUIRE_NOT_NULL(doc);
    amark_node_destroy(doc);

    return test_trial_count;
}

/* 番号 index・名前 name・優先順位 priority の記録用のブロック構文を syntax に作る */
static void test_trial_syntax_init(amark_block_syntax_t *syntax, const char *name, int priority, const size_t *index)
{
    memset(syntax, 0, sizeof(*syntax));
    syntax->name = amark_slice_from_cstr(name);
    syntax->priority = priority;
    syntax->content = AMARK_BLOCK_CONTENT_NONE;
    syntax->start = test_trial_start;
    syntax->user_data = (void *)index;
}

/* 記録用のブロック構文の配列 syntaxes（count 個）を持つ拡張 name を dialect に追加する */
static void test_trial_add(amark_dialect_t *dialect, const char *name, const amark_block_syntax_t *const *syntaxes,
                           size_t count)
{
    amark_extension_desc_t desc;

    memset(&desc, 0, sizeof(desc));
    desc.name = amark_slice_from_cstr(name);
    desc.block_syntaxes = syntaxes;
    desc.block_syntax_count = count;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, test_ext_create_from(&desc)));
}

/* 1 つの分類の部品の数（標準ライブラリの並べ替えが内部で確保をし始める数を超える） */
#define TEST_MANY_PARTS 40

NAOS_TEST(many_parts_in_one_category_are_ordered)
{
    amark_dialect_t *dialect = NULL;
    amark_block_syntax_t syntax[TEST_MANY_PARTS + 3];
    const amark_block_syntax_t *first[TEST_MANY_PARTS];
    const amark_block_syntax_t *second[3];
    char names[TEST_MANY_PARTS + 3][8];
    size_t index[TEST_MANY_PARTS + 3];
    int priority[TEST_MANY_PARTS + 3];
    size_t expected[TEST_MANY_PARTS + 3];
    size_t expected_count = 0;
    size_t total = TEST_MANY_PARTS + 3;
    size_t i;
    int p;

    test_allocator_install();
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));

    /*
     * 1 つ目の拡張に 40 個、2 つ目に 3 個。優先順位は -3〜3 をばらばらに割り当て、同順位を多数作る。
     * 2 つ目の拡張の 1 個は上書きで最優先にする
     */
    for (i = 0; i < total; i++)
    {
        names[i][0] = 'b';
        names[i][1] = (char)('0' + (char)(i / 10));
        names[i][2] = (char)('0' + (char)(i % 10));
        names[i][3] = '\0';
        index[i] = i;
        priority[i] = (int)((i * 17) % 7) - 3;
        test_trial_syntax_init(&syntax[i], names[i], priority[i], &index[i]);
    }

    for (i = 0; i < TEST_MANY_PARTS; i++)
    {
        first[i] = &syntax[i];
    }

    for (i = 0; i < 3; i++)
    {
        second[i] = &syntax[TEST_MANY_PARTS + i];
    }

    test_trial_add(dialect, "first", first, TEST_MANY_PARTS);
    test_trial_add(dialect, "second", second, 3);
    NAOS_REQUIRE_INT_EQ(AMARK_OK,
                        amark_dialect_set_priority(dialect, amark_slice_from_cstr(names[TEST_MANY_PARTS + 1]), -10));
    priority[TEST_MANY_PARTS + 1] = -10;

    /* 期待する試行順: 実効優先順位の昇順、同順位は追加順 */
    for (p = -10; p <= 3; p++)
    {
        for (i = 0; i < total; i++)
        {
            if (priority[i] == p)
            {
                expected[expected_count] = i;
                expected_count++;
            }
        }
    }

    NAOS_REQUIRE_UINT_EQ(total, expected_count);
    NAOS_REQUIRE_UINT_EQ(total, test_trial_parse(dialect));
    for (i = 0; i < total; i++)
    {
        NAOS_CHECK_UINT_EQ(expected[i], test_trial_log[i]);
    }

    amark_dialect_destroy(dialect);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

/* ---- パーサの生成・一括パースの後の変更の拒否（14.7） ---- */

/*
 * 凍結された dialect（記録用の構文 r0: 0、r1: 1 を持つ拡張 "rec" を含む）への追加・取り外し・優先順位の
 * 変更が AMARK_ERROR_INVALID_STATE で拒否され、方言が変わらない（拡張の数・検索・試行順）ことを確かめる。
 * 拒否された拡張は呼び出し側に残り、破棄で解放される
 */
static void test_check_changes_rejected(amark_dialect_t *dialect)
{
    test_desc_t other;

    NAOS_CHECK_TRUE(amark_dialect_is_frozen(dialect));

    test_desc_init(&other, "other", "blk_other", NULL, NULL, NULL, NULL);
    test_check_add_fails_and_destroy(dialect, test_ext_create(&other), AMARK_ERROR_INVALID_STATE);
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_STATE, amark_dialect_remove_extension(dialect, amark_slice_from_cstr("rec")));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_STATE, amark_dialect_set_priority(dialect, amark_slice_from_cstr("r1"), -5));

    NAOS_CHECK_UINT_EQ(1u, amark_dialect_get_extension_count(dialect));
    NAOS_CHECK_NOT_NULL(amark_dialect_find_extension(dialect, amark_slice_from_cstr("rec")));
    NAOS_CHECK_NULL(amark_dialect_find_extension(dialect, amark_slice_from_cstr("other")));
    NAOS_REQUIRE_UINT_EQ(2u, test_trial_parse(dialect));
    NAOS_CHECK_UINT_EQ(0u, test_trial_log[0]);
    NAOS_CHECK_UINT_EQ(1u, test_trial_log[1]);
}

/* 記録用の構文 r0（優先順位 0）と r1（優先順位 1）を持つ拡張 "rec" だけの方言を作る */
static amark_dialect_t *test_rec_dialect(amark_block_syntax_t syntax[2], const size_t index[2])
{
    amark_dialect_t *dialect = NULL;
    const amark_block_syntax_t *syntaxes[2];

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
    test_trial_syntax_init(&syntax[0], "r0", 0, &index[0]);
    test_trial_syntax_init(&syntax[1], "r1", 1, &index[1]);
    syntaxes[0] = &syntax[0];
    syntaxes[1] = &syntax[1];
    test_trial_add(dialect, "rec", syntaxes, 2);

    return dialect;
}

NAOS_TEST(changes_after_parser_create_are_rejected)
{
    static const size_t index[2] = {0, 1};
    amark_block_syntax_t syntax[2];
    amark_dialect_t *dialect;
    amark_parser_t *parser = NULL;

    test_allocator_install();
    dialect = test_rec_dialect(syntax, index);

    /* パーサの生成が方言を凍結する。パーサの生存中も破棄の後も変更できない */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_create(dialect, NULL, &parser));
    test_check_changes_rejected(dialect);
    amark_parser_destroy(parser);
    test_check_changes_rejected(dialect);

    amark_dialect_destroy(dialect);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

NAOS_TEST(changes_after_parser_parse_are_rejected)
{
    static const size_t index[2] = {0, 1};
    amark_block_syntax_t syntax[2];
    amark_dialect_t *dialect;
    amark_node_t *doc = NULL;

    test_allocator_install();
    dialect = test_rec_dialect(syntax, index);

    /* 一括パースも方言を凍結する */
    NAOS_CHECK_FALSE(amark_dialect_is_frozen(dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(dialect, "x", 1, NULL, &doc));
    amark_node_destroy(doc);
    test_check_changes_rejected(dialect);

    amark_dialect_destroy(dialect);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

/* ---- 失敗注入 ---- */

NAOS_TEST(create_failure_injection)
{
    size_t successes;
    size_t failures = 0;

    for (successes = 0;; successes++)
    {
        amark_dialect_t *dialect = NULL;
        amark_error_t err;

        test_allocator_install();
        test_allocator_fail_after(successes);
        err = amark_dialect_create(&dialect);
        test_allocator_never_fail();

        if (err == AMARK_OK)
        {
            amark_dialect_destroy(dialect);
            NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
            break;
        }

        failures++;
        NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, err);
        NAOS_CHECK_NULL(dialect);
        NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
        if (failures > 100u)
        {
            NAOS_FAIL("失敗注入が終わらない");
            break;
        }
    }

    NAOS_CHECK_UINT_EQ(1u, failures);
}

/*
 * prefill 個の拡張を追加した方言に、もう 1 つの拡張を追加する確保を 0 回目から順に失敗させる。
 * 失敗のたびに方言の拡張の数が変わらず、拡張が呼び出し側に残ることを確かめる。失敗の回数を返す
 */
static size_t test_exhaust_add_failures(size_t prefill)
{
    static const char *const names[8] = {"e0", "e1", "e2", "e3", "e4", "e5", "e6", "e7"};
    static const char *const blocks[8] = {"b0", "b1", "b2", "b3", "b4", "b5", "b6", "b7"};
    test_desc_t d[8];
    test_desc_t extra;
    size_t successes;
    size_t failures = 0;

    for (successes = 0;; successes++)
    {
        amark_dialect_t *dialect = NULL;
        amark_extension_t *ext;
        amark_error_t err;
        size_t i;
        size_t live;

        test_allocator_install();
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
        for (i = 0; i < prefill; i++)
        {
            test_desc_init(&d[i], names[i], blocks[i], NULL, NULL, NULL, NULL);
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, test_ext_create(&d[i])));
        }

        test_desc_init(&extra, "extra", "blk_extra", "inl_extra", "proc_extra", "post_extra", "kind_extra");
        ext = test_ext_create(&extra);

        test_allocator_fail_after(successes);
        err = amark_dialect_add_extension(dialect, ext);
        test_allocator_never_fail();

        NAOS_NOTE("prefill %u, successes %u", (unsigned)prefill, (unsigned)successes);
        if (err == AMARK_OK)
        {
            NAOS_CHECK_UINT_EQ(prefill + 1, amark_dialect_get_extension_count(dialect));
            NAOS_CHECK_PTR_EQ(ext, amark_dialect_get_extension_at(dialect, prefill));
            amark_dialect_destroy(dialect);
            NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
            break;
        }

        failures++;
        NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, err);
        NAOS_CHECK_UINT_EQ(prefill, amark_dialect_get_extension_count(dialect));
        NAOS_CHECK_NULL(amark_dialect_find_extension(dialect, amark_slice_from_cstr("extra")));

        /* 拡張は呼び出し側に残り、破棄できる */
        live = test_allocator_stats().live;
        amark_extension_destroy(ext);
        NAOS_CHECK_TRUE(test_allocator_stats().live < live);

        amark_dialect_destroy(dialect);
        NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
        if (failures > 100u)
        {
            NAOS_FAIL("失敗注入が終わらない");
            break;
        }
    }

    return failures;
}

NAOS_TEST(add_failure_injection)
{
    /* 最初の拡張で配列を確保する */
    NAOS_CHECK_UINT_EQ(1u, test_exhaust_add_failures(0));
    /* 空きがあれば確保しない */
    NAOS_CHECK_UINT_EQ(0u, test_exhaust_add_failures(1));
    /* 容量 4 から 8 への伸長 */
    NAOS_CHECK_UINT_EQ(1u, test_exhaust_add_failures(4));
}

NAOS_TEST(set_priority_failure_injection)
{
    size_t successes;
    size_t failures = 0;

    for (successes = 0;; successes++)
    {
        amark_dialect_t *dialect = NULL;
        test_desc_t a;
        amark_error_t err;
        size_t live;

        test_allocator_install();
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
        test_desc_init(&a, "alpha", "blk", "inl", "proc", "post", NULL);
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, test_ext_create(&a)));
        live = test_allocator_stats().live;

        test_allocator_fail_after(successes);
        err = amark_dialect_set_priority(dialect, amark_slice_from_cstr("post"), 5);
        test_allocator_never_fail();

        NAOS_NOTE("successes %u", (unsigned)successes);
        if (err == AMARK_OK)
        {
            /* 既存の名前の上書きは確保しない */
            test_allocator_fail_after(0);
            NAOS_CHECK_INT_EQ(AMARK_OK, amark_dialect_set_priority(dialect, amark_slice_from_cstr("post"), 6));
            test_allocator_never_fail();
            amark_dialect_destroy(dialect);
            NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
            break;
        }

        failures++;
        NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, err);
        NAOS_CHECK_UINT_EQ(live, test_allocator_stats().live);
        amark_dialect_destroy(dialect);
        NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
        if (failures > 100u)
        {
            NAOS_FAIL("失敗注入が終わらない");
            break;
        }
    }

    /* 名前の複製と上書きの表の確保 */
    NAOS_CHECK_UINT_EQ(2u, failures);
}

NAOS_TEST(freeze_failure_injection)
{
    size_t successes;
    size_t failures = 0;

    for (successes = 0;; successes++)
    {
        amark_dialect_t *dialect = NULL;
        test_desc_t a;
        test_desc_t b;
        test_desc_t c;
        amark_error_t err;
        size_t live;

        test_allocator_install();
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
        test_desc_init(&a, "alpha", "blk_a", "inl_a", "proc_a", "post_a", "kind_a");
        test_desc_init(&b, "beta", "blk_b", "inl_b", NULL, "post_b", NULL);
        test_desc_init(&c, "gamma", NULL, NULL, "proc_c", NULL, NULL);
        b.inline_syntax.triggers = "`\n";
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, test_ext_create(&a)));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, test_ext_create(&b)));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, test_ext_create(&c)));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_set_priority(dialect, amark_slice_from_cstr("blk_b"), -1));
        live = test_allocator_stats().live;

        test_allocator_fail_after(successes);
        err = amark_dialect_freeze(dialect);
        test_allocator_never_fail();

        NAOS_NOTE("successes %u", (unsigned)successes);
        if (err == AMARK_OK)
        {
            NAOS_CHECK_TRUE(amark_dialect_is_frozen(dialect));
            amark_dialect_destroy(dialect);
            NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
            break;
        }

        /* 凍結せず、途中の確保を残さず、続けて変更できる */
        failures++;
        NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, err);
        NAOS_CHECK_FALSE(amark_dialect_is_frozen(dialect));
        NAOS_CHECK_UINT_EQ(live, test_allocator_stats().live);
        NAOS_CHECK_INT_EQ(AMARK_OK, amark_dialect_remove_extension(dialect, amark_slice_from_cstr("gamma")));
        amark_dialect_destroy(dialect);
        NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
        if (failures > 100u)
        {
            NAOS_FAIL("失敗注入が終わらない");
            break;
        }
    }

    /* 開始判定の配列、トリガー文字ごとの一覧、処理器の配列、後処理の配列 */
    NAOS_CHECK_UINT_EQ(4u, failures);
}

/* clang-format off */
NAOS_SUITE(dialect,
    NAOS_SET_SETUP(reset_log),
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(create_empty_dialect),
    NAOS_ADD_TEST(null_arguments),
    NAOS_ADD_TEST(add_transfers_ownership_and_keeps_order),
    NAOS_ADD_TEST(destroy_of_owned_extension_does_nothing),
    NAOS_ADD_TEST(double_ownership_is_rejected),
    NAOS_ADD_TEST(name_collisions_leave_dialect_unchanged),
    NAOS_ADD_TEST(extension_name_and_part_name_may_coincide),
    NAOS_ADD_TEST(remove_extension),
    NAOS_ADD_TEST(find_kind_searches_standard_then_extensions),
    NAOS_ADD_TEST(set_priority),
    NAOS_ADD_TEST(freeze_rejects_changes),
    NAOS_ADD_TEST(freeze_empty_dialect_allocates_nothing),
    NAOS_ADD_TEST(freeze_with_many_parts),
    NAOS_ADD_TEST(many_parts_in_one_category_are_ordered),
    NAOS_ADD_TEST(changes_after_parser_create_are_rejected),
    NAOS_ADD_TEST(changes_after_parser_parse_are_rejected),
    NAOS_ADD_TEST(create_failure_injection),
    NAOS_ADD_TEST(add_failure_injection),
    NAOS_ADD_TEST(set_priority_failure_injection),
    NAOS_ADD_TEST(freeze_failure_injection)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(dialect)
)
/* clang-format on */
