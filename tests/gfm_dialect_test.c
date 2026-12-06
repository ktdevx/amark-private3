/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * GFM 方言プリセット（amark_gfm_dialect_create）のテスト。公開 API だけを使う。
 * - 生成（要件 2.1）: 空ポインタの拒否、CommonMark の 17 規則の後に GFM の 6 規則を設計の順に並べた 23 個の拡張を
 *   規則の拡張名で含み、凍結されていないこと。拡張のノード種別を方言から引けること
 * - 取り外し（要件 2.2、1.4）: 規則の拡張名で取り外した方言では、その記法だけが拡張として解釈されなくなり、
 *   残りの規則で解釈されること（tagfilter と strong_merge は HTML の出力で確かめる）
 * - 追加（要件 2.3）: 凍結前に自作の拡張を追加でき、凍結後は追加できないこと
 * - 通常のパース（要件 2.4）: 方言を保持した amark_parser_parse と、amark_parser_create / feed / finish で、
 *   拡張のノードを含む文書が得られること（文書は方言より先に破棄する）
 * - 一部だけ足した方言（要件 1.5）: CommonMark 方言に GFM の規則の一部だけを足すと、その記法だけが拡張として
 *   解釈されること
 * - CommonMark との両立（要件 11.3、11.4）: 拡張の記法を含まない入力が CommonMark 方言と同じ木と HTML になること、
 *   規則の生成関数で同じ順に並べた方言と同じ木になること
 * - 途中の失敗（要件 2.8 の方言の生成の部分）: 確保の失敗を 1 回ずつずらして注入し、作りかけの方言と拡張が残らず
 *   出力先が変わらないこと
 * - HTML への簡易変換（amark_gfm_convert_to_html。要件 2.5〜2.9、11.4）: 拡張の記法・tagfilter・入れ子の strong を
 *   含む入力の期待の HTML、出力先の既存の内容の後ろへの追記、利用者が同じ手順を書いた場合との一致、既定の設定で
 *   生 HTML と危険な URL を出さないこと、引数の誤りで出力先が変わらないこと、拡張の記法と入れ子の strong を
 *   含まない入力で CommonMark の簡易変換と同じ HTML になること、確保の失敗を 1 回ずつずらして注入し、出力先が
 *   呼び出し前の内容に戻り確保したものが残らないこと
 */
#include <amark/block_syntax.h>
#include <amark/buffer.h>
#include <amark/cmark.h>
#include <amark/cmark_html.h>
#include <amark/dialect.h>
#include <amark/error.h>
#include <amark/extension.h>
#include <amark/gfm.h>
#include <amark/gfm_html.h>
#include <amark/html.h>
#include <amark/memory.h>
#include <amark/node.h>
#include <amark/node_iter.h>
#include <amark/node_kind.h>
#include <amark/parser.h>
#include <amark/slice.h>
#include <amark/syntax.h>
#include <amark/syntax_html.h>
#include <amark/syntax_node.h>

#include <naos/naos.h>

#include "support/test_allocator.h"
#include "support/test_tree_dump.h"

#include <stddef.h>
#include <string.h>

/* 文字列リテラル（NUL を含んでよい）とその長さ */
#define LIT(s) (s), (sizeof(s) - 1)

/* プリセットが含む規則の拡張名（設計の順） */
static const char *const test_rule_names[] = {
    AMARK_SYNTAX_THEMATIC_BREAK_NAME,
    AMARK_SYNTAX_ATX_HEADING_NAME,
    AMARK_SYNTAX_SETEXT_HEADING_NAME,
    AMARK_SYNTAX_INDENTED_CODE_NAME,
    AMARK_SYNTAX_FENCED_CODE_NAME,
    AMARK_SYNTAX_HTML_BLOCK_NAME,
    AMARK_SYNTAX_LINK_REFERENCE_DEFINITION_NAME,
    AMARK_SYNTAX_BLOCK_QUOTE_NAME,
    AMARK_SYNTAX_LIST_NAME,
    AMARK_SYNTAX_BACKSLASH_ESCAPE_NAME,
    AMARK_SYNTAX_ENTITY_NAME,
    AMARK_SYNTAX_CODE_SPAN_NAME,
    AMARK_SYNTAX_EMPHASIS_NAME,
    AMARK_SYNTAX_LINK_NAME,
    AMARK_SYNTAX_AUTOLINK_NAME,
    AMARK_SYNTAX_HTML_INLINE_NAME,
    AMARK_SYNTAX_LINE_BREAK_NAME,
    AMARK_SYNTAX_TABLE_NAME,
    AMARK_SYNTAX_TASK_LIST_ITEM_NAME,
    AMARK_SYNTAX_STRIKETHROUGH_NAME,
    AMARK_SYNTAX_EXTENDED_AUTOLINK_NAME,
    AMARK_SYNTAX_TAGFILTER_NAME,
    AMARK_SYNTAX_STRONG_MERGE_NAME,
};

#define TEST_RULE_COUNT (sizeof(test_rule_names) / sizeof(test_rule_names[0]))

/* 拡張のノード種別の名前（GFM の規則が定義する 5 つ） */
static const char *const test_kind_names[] = {
    AMARK_SYNTAX_TABLE_KIND_NAME,         AMARK_SYNTAX_TABLE_ROW_KIND_NAME,        AMARK_SYNTAX_TABLE_CELL_KIND_NAME,
    AMARK_SYNTAX_STRIKETHROUGH_KIND_NAME, AMARK_SYNTAX_TASK_LIST_MARKER_KIND_NAME,
};

#define TEST_KIND_COUNT (sizeof(test_kind_names) / sizeof(test_kind_names[0]))

/* 失敗時に出力先が変わらないことを確かめるための番兵 */
static char test_sentinel;

/* GFM の 5 つの構文の規則の記法をすべて含む入力 */
static const char test_extension_input[] = "a|b\n-|-\nc|d\n\n~~s~~ www.a.b x@y.z\n\n- [x] t\n";

/* test_extension_input を全規則の GFM 方言で解析した木 */
#define TEST_TABLE_DUMP                                                       \
    "(table (table_row (table_cell (text \"a\")) (table_cell (text \"b\"))) " \
    "(table_row (table_cell (text \"c\")) (table_cell (text \"d\"))))"
#define TEST_TABLE_TEXT_DUMP "(paragraph (text \"a|b\") (soft_break) (text \"-|-\") (soft_break) (text \"c|d\"))"
#define TEST_TASK_DUMP "(list bullet tight (item (paragraph (task_list_marker) (text \"t\"))))"
#define TEST_TASK_TEXT_DUMP "(list bullet tight (item (paragraph (text \"[x] t\"))))"

/* ---- 補助 ---- */

/* slice が NUL 終端の文字列 s と等しいか */
static bool test_slice_eq(amark_slice_t slice, const char *s)
{
    size_t len = strlen(s);

    return (slice.len == len) && ((len == 0) || (memcmp(slice.data, s, len) == 0));
}

/* dialect で data を解析した文書のダンプを返す（呼び出し側が test_tree_dump_free で解放する） */
static char *test_dump(amark_dialect_t *dialect, const char *data, size_t len)
{
    amark_node_t *doc = NULL;
    char *dump;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(dialect, data, len, NULL, &doc));
    NAOS_REQUIRE_NOT_NULL(doc);
    dump = test_tree_dump_create(doc);
    NAOS_REQUIRE_NOT_NULL(dump);
    amark_node_destroy(doc);

    return dump;
}

/* dialect で data を解析した文書のダンプが expected と一致することを確かめる */
static void test_expect(amark_dialect_t *dialect, const char *data, size_t len, const char *expected)
{
    char *dump = test_dump(dialect, data, len);

    NAOS_CHECK_STR_EQ(expected, dump);
    test_tree_dump_free(dump);
}

/* GFM 方言から name の規則を取り外した方言を作る */
static amark_dialect_t *test_gfm_without(const char *name)
{
    amark_dialect_t *dialect = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_gfm_dialect_create(&dialect));
    NAOS_REQUIRE_NOT_NULL(dialect);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_remove_extension(dialect, amark_slice_from_cstr(name)));
    NAOS_CHECK_UINT_EQ(TEST_RULE_COUNT - 1, amark_dialect_get_extension_count(dialect));
    NAOS_CHECK_NULL(amark_dialect_find_extension(dialect, amark_slice_from_cstr(name)));

    return dialect;
}

/* CommonMark 方言に creates の規則を足した方言を作る */
static amark_dialect_t *test_cmark_with(amark_error_t (*const *creates)(amark_extension_t **ext), size_t count)
{
    amark_dialect_t *dialect = NULL;
    size_t i;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_dialect_create(&dialect));
    NAOS_REQUIRE_NOT_NULL(dialect);

    for (i = 0; i < count; i++)
    {
        amark_extension_t *ext = NULL;

        NAOS_REQUIRE_INT_EQ(AMARK_OK, creates[i](&ext));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, ext));
    }

    return dialect;
}

/*
 * dialect の規則の HTML 出力を登録したレンダラ（生 HTML を許可）で data を描画した結果が expected と一致することを
 * 確かめる。dialect は解析で凍結される
 */
static void test_expect_html(amark_dialect_t *dialect, const char *data, size_t len, const char *expected)
{
    amark_html_options_t opts;
    amark_html_renderer_t *renderer = NULL;
    amark_node_t *doc = NULL;
    amark_buffer_t out;

    amark_html_options_init(&opts);
    opts.allow_raw_html = true;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(dialect, data, len, NULL, &doc));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_create(&opts, &renderer));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_html_register(renderer, dialect));
    amark_buffer_init(&out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_render(renderer, doc, &out));
    NAOS_REQUIRE_NOT_NULL(out.data);
    NAOS_CHECK_STR_EQ(expected, out.data);
    amark_buffer_deinit(&out);
    amark_html_renderer_destroy(renderer);
    amark_node_destroy(doc);
}

NAOS_SETUP(install_allocator)
{
    test_allocator_install();
}

NAOS_TEARDOWN(restore_default)
{
    /* どのテストも後片付けの後に生存ブロックを残さない */
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
    test_allocator_uninstall();
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_allocator_set(NULL));
}

/* ---- 自作の拡張 user_box（どの規則も使わない記号 `%` の行を拡張種別 box のノードにする） ---- */

/* user_box の拡張が宣言した種別 box（user_box_add で設定する） */
static const amark_node_kind_t *user_box_kind;

static amark_error_t user_box_start(amark_block_context_t *ctx, void *user_data, amark_block_start_result_t *result);

static const amark_block_syntax_t user_box_syntax = {
    {"user_box", sizeof("user_box") - 1}, /* name */
    0,                                    /* priority */
    "%",                                  /* start_chars */
    AMARK_BLOCK_CONTENT_BLOCKS,           /* content */
    0u,                                   /* flags */
    user_box_start,                       /* start */
    NULL,                                 /* continue_line（次の行で継続しない） */
    NULL,                                 /* finalize */
    NULL,                                 /* can_contain */
    NULL,                                 /* record_blank */
    NULL,                                 /* destroy_state */
    NULL                                  /* user_data */
};

/* 字下げ 3 以下の `%` を読んで box を開く */
static amark_error_t user_box_start(amark_block_context_t *ctx, void *user_data, amark_block_start_result_t *result)
{
    amark_node_t *node = NULL;
    amark_error_t err;

    (void)user_data;
    *result = AMARK_BLOCK_START_NONE;

    if (amark_block_context_get_indent(ctx) >= 4)
    {
        return AMARK_OK;
    }

    amark_block_context_skip_to_nonspace(ctx);
    if (amark_block_context_peek(ctx) != '%')
    {
        return AMARK_OK;
    }

    amark_block_context_advance(ctx, 1);

    err = amark_node_create_with_kind(user_box_kind, &node);
    if (err != AMARK_OK)
    {
        return err;
    }

    *result = AMARK_BLOCK_START_CONTAINER;

    return amark_block_context_open(ctx, &user_box_syntax, node, NULL);
}

/* 拡張 user_box（種別 box と構文 user_box）を作って dialect に加える */
static amark_error_t user_box_add(amark_dialect_t *dialect)
{
    static const amark_block_syntax_t *const syntaxes[] = {&user_box_syntax};
    amark_node_kind_desc_t kind;
    amark_extension_desc_t desc;
    amark_extension_t *ext = NULL;
    amark_error_t err;

    memset(&kind, 0, sizeof(kind));
    kind.name = amark_slice_from_cstr("box");
    kind.category = AMARK_NODE_CATEGORY_BLOCK;
    kind.content = AMARK_NODE_CONTENT_BLOCKS;

    memset(&desc, 0, sizeof(desc));
    desc.name = amark_slice_from_cstr("user_box");
    desc.node_kinds = &kind;
    desc.node_kind_count = 1;
    desc.block_syntaxes = syntaxes;
    desc.block_syntax_count = 1;

    err = amark_extension_create(&desc, &ext);
    if (err != AMARK_OK)
    {
        return err;
    }

    user_box_kind = amark_extension_find_kind(ext, amark_slice_from_cstr("box"));

    err = amark_dialect_add_extension(dialect, ext);
    if (err != AMARK_OK)
    {
        amark_extension_destroy(ext);
    }

    return err;
}

/* ---- 方言の生成（2.1） ---- */

NAOS_TEST(dialect_create_rejects_null)
{
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_gfm_dialect_create(NULL));
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().allocations);
}

NAOS_TEST(preset_has_all_rules_unfrozen)
{
    amark_dialect_t *dialect = NULL;
    size_t i;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_gfm_dialect_create(&dialect));
    NAOS_REQUIRE_NOT_NULL(dialect);
    NAOS_CHECK_UINT_EQ(23u, TEST_RULE_COUNT);
    NAOS_CHECK_UINT_EQ(TEST_RULE_COUNT, amark_dialect_get_extension_count(dialect));
    NAOS_CHECK_FALSE(amark_dialect_is_frozen(dialect));

    /* 各拡張の名前が規則の拡張名そのもので、設計の順に並ぶ */
    for (i = 0; i < TEST_RULE_COUNT; i++)
    {
        amark_extension_t *ext = amark_dialect_get_extension_at(dialect, i);

        NAOS_REQUIRE_NOT_NULL(ext);
        NAOS_CHECK_TRUE(test_slice_eq(amark_extension_get_name(ext), test_rule_names[i]));
        NAOS_CHECK_PTR_EQ(ext, amark_dialect_find_extension(dialect, amark_slice_from_cstr(test_rule_names[i])));
    }

    /* ノード種別を持つのはテーブル（3 つ）、タスクリスト項目（1 つ）、取り消し線（1 つ）だけ */
    for (i = 0; i < TEST_RULE_COUNT; i++)
    {
        amark_extension_t *ext = amark_dialect_get_extension_at(dialect, i);
        size_t expected = 0;

        if (strcmp(test_rule_names[i], AMARK_SYNTAX_TABLE_NAME) == 0)
        {
            expected = 3;
        }
        else if ((strcmp(test_rule_names[i], AMARK_SYNTAX_TASK_LIST_ITEM_NAME) == 0) ||
                 (strcmp(test_rule_names[i], AMARK_SYNTAX_STRIKETHROUGH_NAME) == 0))
        {
            expected = 1;
        }

        NAOS_CHECK_UINT_EQ(expected, amark_extension_get_kind_count(ext));
    }

    /* 拡張のノード種別を方言から名前で引ける */
    for (i = 0; i < TEST_KIND_COUNT; i++)
    {
        NAOS_CHECK_NOT_NULL(amark_dialect_find_kind(dialect, amark_slice_from_cstr(test_kind_names[i])));
    }

    amark_dialect_destroy(dialect);
}

/* ---- 方言を保持した通常のパース（2.4） ---- */

NAOS_TEST(normal_parse_yields_extension_nodes)
{
    amark_dialect_t *dialect = NULL;
    amark_parser_t *parser = NULL;
    amark_node_t *doc = NULL;
    amark_node_iter_t iter;
    amark_node_iter_event_t event;
    size_t extension_nodes = 0;
    char *dump;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_gfm_dialect_create(&dialect));
    test_expect(dialect, LIT(test_extension_input),
                "(document " TEST_TABLE_DUMP " (paragraph (strikethrough (text \"s\")) (text \" \") "
                "(link url=\"http://www.a.b\" (text \"www.a.b\")) (text \" \") "
                "(link url=\"mailto:x@y.z\" (text \"x@y.z\"))) " TEST_TASK_DUMP ")");

    /* 同じ方言（凍結済み）でパーサを作って供給しても同じ文書になる。拡張のノードの種別は方言の種別である */
    NAOS_CHECK_TRUE(amark_dialect_is_frozen(dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_create(dialect, NULL, &parser));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, LIT(test_extension_input)));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_finish(parser, &doc));
    NAOS_REQUIRE_NOT_NULL(doc);
    amark_parser_destroy(parser);

    amark_node_iter_init(&iter, doc);

    while ((event = amark_node_iter_next(&iter)) != AMARK_NODE_ITER_DONE)
    {
        amark_node_t *node = amark_node_iter_get_node(&iter);
        const amark_node_kind_t *kind = amark_node_get_kind(node);
        size_t i;

        if ((event != AMARK_NODE_ITER_ENTER) || (amark_node_get_type(node) != AMARK_NODE_EXTENSION))
        {
            continue;
        }

        extension_nodes++;

        for (i = 0; i < TEST_KIND_COUNT; i++)
        {
            if (kind == amark_dialect_find_kind(dialect, amark_slice_from_cstr(test_kind_names[i])))
            {
                break;
            }
        }

        NAOS_CHECK_UINT_LT(i, TEST_KIND_COUNT);
    }

    /* 表 1、行 2、セル 4、取り消し線 1、マーカー 1 */
    NAOS_CHECK_UINT_EQ(9u, extension_nodes);

    /* マーカーはチェック済みで、項目の状態として読める */
    {
        amark_node_t *list = amark_node_get_last_child(doc);
        amark_node_t *item = amark_node_get_first_child(list);

        NAOS_CHECK_INT_EQ(AMARK_SYNTAX_TASK_CHECKED, amark_syntax_task_list_item_get_state(item));
    }

    dump = test_tree_dump_create(doc);
    NAOS_REQUIRE_NOT_NULL(dump);
    NAOS_CHECK_NOT_NULL(strstr(dump, "(task_list_marker)"));
    test_tree_dump_free(dump);

    /* 文書を方言より先に破棄する（利用者の義務） */
    amark_node_destroy(doc);
    amark_dialect_destroy(dialect);
}

/* ---- 後からの追加（2.3） ---- */

NAOS_TEST(user_extension_can_be_added_to_preset)
{
    amark_dialect_t *dialect = NULL;

    /*
     * 後から自作の拡張 user_box を加える。どの規則も使わない記号 `%` の行は自作の構文だけが拡張種別 box の
     * ノードとして開き、GFM の規則も同じ方言で働く
     */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_gfm_dialect_create(&dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, user_box_add(dialect));
    NAOS_CHECK_UINT_EQ(TEST_RULE_COUNT + 1, amark_dialect_get_extension_count(dialect));
    NAOS_CHECK_NOT_NULL(amark_dialect_find_extension(dialect, amark_slice_from_cstr("user_box")));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_dialect_set_priority(dialect, user_box_syntax.name, 15));
    test_expect(dialect, LIT("% ~~a~~\n\n- [ ] b"),
                "(document (box (paragraph (strikethrough (text \"a\")))) "
                "(list bullet tight (item (paragraph (task_list_marker) (text \"b\")))))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(frozen_preset_rejects_additions)
{
    amark_dialect_t *dialect = NULL;
    amark_extension_t *ext = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_gfm_dialect_create(&dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_freeze(dialect));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_STATE, user_box_add(dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_emphasis_create(&ext));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_STATE, amark_dialect_add_extension(dialect, ext));
    amark_extension_destroy(ext);
    NAOS_CHECK_UINT_EQ(TEST_RULE_COUNT, amark_dialect_get_extension_count(dialect));
    amark_dialect_destroy(dialect);
}

/* ---- 取り外し（2.2、1.4） ---- */

NAOS_TEST(table_can_be_removed_by_name)
{
    amark_dialect_t *dialect = test_gfm_without(AMARK_SYNTAX_TABLE_NAME);

    /* 表の種別も方言から消え、`|` を含む行は段落のテキストになる。他の規則はそのまま働く */
    NAOS_CHECK_NULL(amark_dialect_find_kind(dialect, amark_slice_from_cstr(AMARK_SYNTAX_TABLE_KIND_NAME)));
    NAOS_CHECK_NULL(amark_dialect_find_kind(dialect, amark_slice_from_cstr(AMARK_SYNTAX_TABLE_ROW_KIND_NAME)));
    NAOS_CHECK_NULL(amark_dialect_find_kind(dialect, amark_slice_from_cstr(AMARK_SYNTAX_TABLE_CELL_KIND_NAME)));
    test_expect(dialect, LIT(test_extension_input),
                "(document " TEST_TABLE_TEXT_DUMP " (paragraph (strikethrough (text \"s\")) (text \" \") "
                "(link url=\"http://www.a.b\" (text \"www.a.b\")) (text \" \") "
                "(link url=\"mailto:x@y.z\" (text \"x@y.z\"))) " TEST_TASK_DUMP ")");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(strikethrough_can_be_removed_by_name)
{
    amark_dialect_t *dialect = test_gfm_without(AMARK_SYNTAX_STRIKETHROUGH_NAME);

    NAOS_CHECK_NULL(amark_dialect_find_kind(dialect, amark_slice_from_cstr(AMARK_SYNTAX_STRIKETHROUGH_KIND_NAME)));
    test_expect(dialect, LIT(test_extension_input),
                "(document " TEST_TABLE_DUMP " (paragraph (text \"~~s~~ \") "
                "(link url=\"http://www.a.b\" (text \"www.a.b\")) (text \" \") "
                "(link url=\"mailto:x@y.z\" (text \"x@y.z\"))) " TEST_TASK_DUMP ")");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(extended_autolink_can_be_removed_by_name)
{
    amark_dialect_t *dialect = test_gfm_without(AMARK_SYNTAX_EXTENDED_AUTOLINK_NAME);

    /* URL もメールアドレスもテキストのまま（`<` `>` のオートリンクは CommonMark の規則で残る） */
    test_expect(dialect, LIT(test_extension_input),
                "(document " TEST_TABLE_DUMP " (paragraph (strikethrough (text \"s\")) "
                "(text \" www.a.b x@y.z\")) " TEST_TASK_DUMP ")");
    test_expect(dialect, LIT("<http://a.b>"), "(document (paragraph (link url=\"http://a.b\" (text \"http://a.b\"))))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(task_list_item_can_be_removed_by_name)
{
    amark_dialect_t *dialect = test_gfm_without(AMARK_SYNTAX_TASK_LIST_ITEM_NAME);

    NAOS_CHECK_NULL(amark_dialect_find_kind(dialect, amark_slice_from_cstr(AMARK_SYNTAX_TASK_LIST_MARKER_KIND_NAME)));
    test_expect(dialect, LIT(test_extension_input),
                "(document " TEST_TABLE_DUMP " (paragraph (strikethrough (text \"s\")) (text \" \") "
                "(link url=\"http://www.a.b\" (text \"www.a.b\")) (text \" \") "
                "(link url=\"mailto:x@y.z\" (text \"x@y.z\"))) " TEST_TASK_TEXT_DUMP ")");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(output_rules_can_be_removed_by_name)
{
    static const char input[] = "<title>\n\n****foo****\n";
    amark_dialect_t *dialect = NULL;

    /* 全規則の方言では tagfilter がタグの `<` を置き換え、入れ子の strong のタグを 1 組にする */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_gfm_dialect_create(&dialect));
    test_expect_html(dialect, LIT(input), "&lt;title>\n<p><strong>foo</strong></p>\n");
    amark_dialect_destroy(dialect);

    /* tagfilter を外すと生 HTML はそのまま出る */
    dialect = test_gfm_without(AMARK_SYNTAX_TAGFILTER_NAME);
    test_expect_html(dialect, LIT(input), "<title>\n<p><strong>foo</strong></p>\n");
    amark_dialect_destroy(dialect);

    /* strong_merge を外すと入れ子の strong のタグがそれぞれ出る */
    dialect = test_gfm_without(AMARK_SYNTAX_STRONG_MERGE_NAME);
    test_expect_html(dialect, LIT(input), "&lt;title>\n<p><strong><strong>foo</strong></strong></p>\n");
    amark_dialect_destroy(dialect);

    /* どちらの規則も木を変えない */
    dialect = test_gfm_without(AMARK_SYNTAX_TAGFILTER_NAME);
    NAOS_REQUIRE_INT_EQ(AMARK_OK,
                        amark_dialect_remove_extension(dialect, amark_slice_from_cstr(AMARK_SYNTAX_STRONG_MERGE_NAME)));
    test_expect(dialect, LIT(input),
                "(document (html_block \"<title>\\n\") (paragraph (strong (strong (text \"foo\")))))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(all_gfm_rules_can_be_removed)
{
    amark_dialect_t *dialect = NULL;
    amark_dialect_t *cmark = NULL;
    char *gfm_dump;
    char *cmark_dump;
    size_t i;

    /* GFM の 6 規則をすべて外した方言は、拡張の記法を含む入力でも CommonMark 方言と同じ木になる */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_gfm_dialect_create(&dialect));

    for (i = 17; i < TEST_RULE_COUNT; i++)
    {
        NAOS_CHECK_INT_EQ(AMARK_OK, amark_dialect_remove_extension(dialect, amark_slice_from_cstr(test_rule_names[i])));
    }

    NAOS_CHECK_UINT_EQ(17u, amark_dialect_get_extension_count(dialect));

    for (i = 0; i < TEST_KIND_COUNT; i++)
    {
        NAOS_CHECK_NULL(amark_dialect_find_kind(dialect, amark_slice_from_cstr(test_kind_names[i])));
    }

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_dialect_create(&cmark));
    gfm_dump = test_dump(dialect, LIT(test_extension_input));
    cmark_dump = test_dump(cmark, LIT(test_extension_input));
    NAOS_CHECK_STR_EQ(cmark_dump, gfm_dump);
    NAOS_CHECK_STR_EQ("(document " TEST_TABLE_TEXT_DUMP
                      " (paragraph (text \"~~s~~ www.a.b x@y.z\")) " TEST_TASK_TEXT_DUMP ")",
                      gfm_dump);
    test_tree_dump_free(gfm_dump);
    test_tree_dump_free(cmark_dump);
    amark_dialect_destroy(cmark);
    amark_dialect_destroy(dialect);
}

/* ---- CommonMark 方言に一部だけ足した方言（1.5） ---- */

NAOS_TEST(cmark_with_table_only_interprets_tables)
{
    static amark_error_t (*const creates[])(amark_extension_t **ext) = {amark_syntax_table_create};
    amark_dialect_t *dialect = test_cmark_with(creates, 1);

    NAOS_CHECK_NULL(amark_dialect_find_kind(dialect, amark_slice_from_cstr(AMARK_SYNTAX_STRIKETHROUGH_KIND_NAME)));
    NAOS_CHECK_NULL(amark_dialect_find_kind(dialect, amark_slice_from_cstr(AMARK_SYNTAX_TASK_LIST_MARKER_KIND_NAME)));
    test_expect(dialect, LIT(test_extension_input),
                "(document " TEST_TABLE_DUMP " (paragraph (text \"~~s~~ www.a.b x@y.z\")) " TEST_TASK_TEXT_DUMP ")");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(cmark_with_some_inline_rules_interprets_only_them)
{
    static amark_error_t (*const creates[])(amark_extension_t **ext) = {amark_syntax_strikethrough_create,
                                                                        amark_syntax_extended_autolink_create};
    amark_dialect_t *dialect = test_cmark_with(creates, 2);

    /* 取り消し線と拡張オートリンクだけが拡張として解釈され、表とタスクはテキストのまま */
    NAOS_CHECK_NULL(amark_dialect_find_kind(dialect, amark_slice_from_cstr(AMARK_SYNTAX_TABLE_KIND_NAME)));
    test_expect(dialect, LIT(test_extension_input),
                "(document " TEST_TABLE_TEXT_DUMP " (paragraph (strikethrough (text \"s\")) (text \" \") "
                "(link url=\"http://www.a.b\" (text \"www.a.b\")) (text \" \") "
                "(link url=\"mailto:x@y.z\" (text \"x@y.z\"))) " TEST_TASK_TEXT_DUMP ")");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(cmark_with_task_list_item_only_interprets_tasks)
{
    static amark_error_t (*const creates[])(amark_extension_t **ext) = {amark_syntax_task_list_item_create};
    amark_dialect_t *dialect = test_cmark_with(creates, 1);

    test_expect(dialect, LIT(test_extension_input),
                "(document " TEST_TABLE_TEXT_DUMP " (paragraph (text \"~~s~~ www.a.b x@y.z\")) " TEST_TASK_DUMP ")");
    amark_dialect_destroy(dialect);
}

/* ---- CommonMark との両立（11.3、11.4） ---- */

/* 拡張の記法（`|` の表、`~~`、タスクのマーカー、`www.` とスキーム付きの URL、メールアドレス）を含まない入力 */
static const char *const test_plain_inputs[] = {
    "# h\n\nd\n===\n\n---\n\n    code\n\n```f\ng\n```\n\n<div>\n*x*\n</div>\n\n"
    "[r]: /url \"t\"\n\n- a\n- b\n\n1. c\n\n> q *e* **s** `c` [l](u) [r] "
    "![i](/p) <a> <http://x.y> &amp; &#35; \\* x  \ny\n",
    "- [ab] c\n- [] d\n\n~ e ~\n\nf ~g~ h\n",
    "a | b\n\nc\n- d\n\n* * *\n",
    "<b>i</b> <span title=\"x\">y</span>\n\n<pre>\nz\n</pre>\n",
    "[link *em* `code`](/u 'tt') ![img](/i)\n\n***strong em*** __u__ _v_\n",
    "",
};

#define TEST_PLAIN_INPUT_COUNT (sizeof(test_plain_inputs) / sizeof(test_plain_inputs[0]))

NAOS_TEST(input_without_extension_syntax_equals_cmark)
{
    amark_html_options_t opts;
    size_t i;

    amark_html_options_init(&opts);
    opts.allow_raw_html = true;

    for (i = 0; i < TEST_PLAIN_INPUT_COUNT; i++)
    {
        const char *input = test_plain_inputs[i];
        size_t len = strlen(input);
        amark_dialect_t *gfm = NULL;
        amark_dialect_t *cmark = NULL;
        amark_node_t *gfm_doc = NULL;
        amark_node_t *cmark_doc = NULL;
        amark_html_renderer_t *renderer = NULL;
        amark_buffer_t gfm_html;
        amark_buffer_t cmark_html;
        char *gfm_dump;
        char *cmark_dump;

        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_gfm_dialect_create(&gfm));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_dialect_create(&cmark));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(gfm, input, len, NULL, &gfm_doc));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(cmark, input, len, NULL, &cmark_doc));

        /* 同じ木 */
        gfm_dump = test_tree_dump_create(gfm_doc);
        cmark_dump = test_tree_dump_create(cmark_doc);
        NAOS_REQUIRE_NOT_NULL(gfm_dump);
        NAOS_REQUIRE_NOT_NULL(cmark_dump);
        NAOS_CHECK_STR_EQ(cmark_dump, gfm_dump);
        test_tree_dump_free(gfm_dump);
        test_tree_dump_free(cmark_dump);

        /* 入れ子の strong を含まないので、GFM の出力を登録したレンダラでも同じ HTML */
        amark_buffer_init(&gfm_html);
        amark_buffer_init(&cmark_html);
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_create(&opts, &renderer));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_html_register(renderer, gfm));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_render(renderer, gfm_doc, &gfm_html));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_render(cmark_doc, &opts, &cmark_html));
        NAOS_CHECK_UINT_EQ(cmark_html.len, gfm_html.len);
        NAOS_CHECK_TRUE((cmark_html.len == 0) || (memcmp(cmark_html.data, gfm_html.data, cmark_html.len) == 0));
        amark_buffer_deinit(&gfm_html);
        amark_buffer_deinit(&cmark_html);
        amark_html_renderer_destroy(renderer);

        amark_node_destroy(gfm_doc);
        amark_node_destroy(cmark_doc);
        amark_dialect_destroy(gfm);
        amark_dialect_destroy(cmark);
    }
}

NAOS_TEST(preset_equals_dialect_built_from_rules)
{
    amark_error_t (*const creates[])(amark_extension_t **ext) = {
        amark_syntax_thematic_break_create,
        amark_syntax_atx_heading_create,
        amark_syntax_setext_heading_create,
        amark_syntax_indented_code_create,
        amark_syntax_fenced_code_create,
        amark_syntax_html_block_create,
        amark_syntax_link_reference_definition_create,
        amark_syntax_block_quote_create,
        amark_syntax_list_create,
        amark_syntax_backslash_escape_create,
        amark_syntax_entity_create,
        amark_syntax_code_span_create,
        amark_syntax_emphasis_create,
        amark_syntax_link_create,
        amark_syntax_autolink_create,
        amark_syntax_html_inline_create,
        amark_syntax_line_break_create,
        amark_syntax_table_create,
        amark_syntax_task_list_item_create,
        amark_syntax_strikethrough_create,
        amark_syntax_extended_autolink_create,
        amark_syntax_tagfilter_create,
        amark_syntax_strong_merge_create,
    };
    amark_dialect_t *preset = NULL;
    amark_dialect_t *manual = NULL;
    char *preset_dump;
    char *manual_dump;
    size_t i;

    NAOS_REQUIRE_UINT_EQ(TEST_RULE_COUNT, sizeof(creates) / sizeof(creates[0]));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_gfm_dialect_create(&preset));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&manual));

    for (i = 0; i < TEST_RULE_COUNT; i++)
    {
        amark_extension_t *ext = NULL;

        NAOS_REQUIRE_INT_EQ(AMARK_OK, creates[i](&ext));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(manual, ext));
    }

    preset_dump = test_dump(preset, LIT(test_extension_input));
    manual_dump = test_dump(manual, LIT(test_extension_input));
    NAOS_CHECK_STR_EQ(manual_dump, preset_dump);
    test_tree_dump_free(preset_dump);
    test_tree_dump_free(manual_dump);

    preset_dump = test_dump(preset, test_plain_inputs[0], strlen(test_plain_inputs[0]));
    manual_dump = test_dump(manual, test_plain_inputs[0], strlen(test_plain_inputs[0]));
    NAOS_CHECK_STR_EQ(manual_dump, preset_dump);
    test_tree_dump_free(preset_dump);
    test_tree_dump_free(manual_dump);

    amark_dialect_destroy(preset);
    amark_dialect_destroy(manual);
}

/* ---- 途中の失敗（2.8 の方言の生成の部分） ---- */

NAOS_TEST(dialect_create_failure_releases_everything)
{
    size_t successes;
    size_t failed = 0;

    /* 確保の n 回目の失敗を順に注入し、成功するまで続ける */
    for (successes = 0;; successes++)
    {
        amark_dialect_t *dialect = (amark_dialect_t *)(void *)&test_sentinel;
        amark_dialect_t *const sentinel = dialect;
        amark_error_t err;

        test_allocator_fail_after(successes);
        err = amark_gfm_dialect_create(&dialect);
        test_allocator_never_fail();

        if (err == AMARK_OK)
        {
            NAOS_REQUIRE_NOT_NULL(dialect);
            NAOS_CHECK_UINT_EQ(TEST_RULE_COUNT, amark_dialect_get_extension_count(dialect));
            amark_dialect_destroy(dialect);
            break;
        }

        NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, err);
        NAOS_CHECK_PTR_EQ(sentinel, dialect);
        NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
        failed++;
    }

    /* 方言の生成と 23 の規則の生成・追加のそれぞれに確保がある */
    NAOS_CHECK_UINT_GT(failed, TEST_RULE_COUNT);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

/* ---- HTML への簡易変換（2.5〜2.9、11.4） ---- */

/*
 * 表・取り消し線・タスクリスト・拡張オートリンク（www. とメールアドレス）・tagfilter の対象のタグ（HTML_INLINE と
 * HTML_BLOCK）・入れ子の strong・危険な URL を含む入力
 */
static const char test_convert_input[] = "| a | b |\n| :- | -: |\n| ~~c~~ | **__d__** |\n\n"
                                         "- [x] done www.example.com/x?y.\n- [ ] todo x@y.z\n\n"
                                         "x <xmp> ****s**** [l](javascript:alert(1))\n\n<iframe src=\"u\">\n";

/* test_convert_input の表とタスクリストの HTML（設定によらない） */
#define TEST_CONVERT_TABLE_AND_LIST_HTML                                                                 \
    "<table>\n<thead>\n<tr>\n<th align=\"left\">a</th>\n<th align=\"right\">b</th>\n</tr>\n</thead>\n"   \
    "<tbody>\n<tr>\n<td align=\"left\"><del>c</del></td>\n<td align=\"right\"><strong>d</strong></td>\n" \
    "</tr>\n</tbody>\n</table>\n"                                                                        \
    "<ul>\n<li><input checked=\"\" disabled=\"\" type=\"checkbox\"> done "                               \
    "<a href=\"http://www.example.com/x?y\">www.example.com/x?y</a>.</li>\n"                             \
    "<li><input disabled=\"\" type=\"checkbox\"> todo <a href=\"mailto:x@y.z\">x@y.z</a></li>\n</ul>\n"

/* 既定の設定（生 HTML と危険な URL を出力しない）での test_convert_input の HTML */
#define TEST_CONVERT_DEFAULT_HTML                                                \
    TEST_CONVERT_TABLE_AND_LIST_HTML                                             \
    "<p>x <!-- raw HTML omitted --> <strong>s</strong> <a href=\"\">l</a></p>\n" \
    "<!-- raw HTML omitted -->\n"

/* 生 HTML と危険な URL を許可した設定での test_convert_input の HTML（tagfilter の対象のタグの < は &lt; になる） */
#define TEST_CONVERT_UNSAFE_HTML                                                   \
    TEST_CONVERT_TABLE_AND_LIST_HTML                                               \
    "<p>x &lt;xmp> <strong>s</strong> <a href=\"javascript:alert(1)\">l</a></p>\n" \
    "&lt;iframe src=\"u\">\n"

/* 生 HTML と危険な URL を許可した HTML の設定を作る */
static void test_unsafe_html_options(amark_html_options_t *opts)
{
    amark_html_options_init(opts);
    opts->allow_raw_html = true;
    opts->allow_dangerous_urls = true;
}

/* 簡易変換で data を変換した結果を、既存の内容 prefix の後ろに追記した out の内容と比べる */
static void test_expect_convert(const char *data, size_t len, const amark_html_options_t *html_opts, const char *prefix,
                                const char *expected)
{
    amark_buffer_t out;

    amark_buffer_init(&out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&out, prefix));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_gfm_convert_to_html(data, len, NULL, html_opts, &out));
    NAOS_REQUIRE_NOT_NULL(out.data);
    NAOS_CHECK_UINT_EQ(strlen(expected), out.len);
    NAOS_CHECK_STR_EQ(expected, out.data);
    amark_buffer_deinit(&out);
}

/*
 * 利用者が同じ手順（方言の生成、amark_parser_parse、レンダラの生成、amark_syntax_html_register、描画）を書いて data を
 * HTML にした結果を out に書く（呼び出し側が amark_buffer_deinit で解放する）
 */
static void test_manual_steps_html(const char *data, size_t len, const amark_parser_options_t *parse_opts,
                                   const amark_html_options_t *html_opts, amark_buffer_t *out)
{
    amark_dialect_t *dialect = NULL;
    amark_node_t *doc = NULL;
    amark_html_renderer_t *renderer = NULL;

    amark_buffer_init(out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_gfm_dialect_create(&dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(dialect, data, len, parse_opts, &doc));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_create(html_opts, &renderer));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_html_register(renderer, dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_render(renderer, doc, out));
    amark_html_renderer_destroy(renderer);
    amark_node_destroy(doc);
    amark_dialect_destroy(dialect);
}

NAOS_TEST(convert_produces_gfm_html)
{
    amark_html_options_t html_opts;

    /* 既定の設定: 拡張のノード、入れ子の strong の HTML が出て、生 HTML と危険な URL は出ない（2.5、2.6） */
    test_expect_convert(LIT(test_convert_input), NULL, "", TEST_CONVERT_DEFAULT_HTML);

    /* 生 HTML を許可すると tagfilter の対象のタグの < が &lt; になる（2.5） */
    test_unsafe_html_options(&html_opts);
    test_expect_convert(LIT(test_convert_input), &html_opts, "", TEST_CONVERT_UNSAFE_HTML);
}

NAOS_TEST(convert_appends_to_existing_content)
{
    amark_html_options_t html_opts;

    /* 既存の内容の後ろに追記する（2.5） */
    test_expect_convert(LIT(test_convert_input), NULL, "pre:", "pre:" TEST_CONVERT_DEFAULT_HTML);
    test_unsafe_html_options(&html_opts);
    test_expect_convert(LIT("~~a~~\n"), &html_opts, "<hr />\n", "<hr />\n<p><del>a</del></p>\n");

    /* 空の入力は何も追記しない */
    test_expect_convert(NULL, 0, NULL, "keep", "keep");
    test_expect_convert(LIT(""), NULL, "keep", "keep");
}

NAOS_TEST(convert_equals_manual_steps)
{
    amark_parser_options_t parse_opts;
    amark_html_options_t unsafe_opts;
    amark_html_options_t hardbreak_opts;
    const amark_html_options_t *const html_opts_list[] = {NULL, &unsafe_opts, &hardbreak_opts};
    const char *const inputs[] = {
        test_convert_input, test_extension_input, test_plain_inputs[0], "a\nb ~~c\nd~~ <title>\n", "",
    };
    size_t i;
    size_t j;

    test_unsafe_html_options(&unsafe_opts);
    test_unsafe_html_options(&hardbreak_opts);
    hardbreak_opts.softbreak = AMARK_HTML_SOFTBREAK_HARDBREAK;
    amark_parser_options_init(&parse_opts);

    /* 同じ入力と設定では、利用者が手順を書いた場合と同一の HTML になる（2.9） */
    for (i = 0; i < sizeof(inputs) / sizeof(inputs[0]); i++)
    {
        size_t len = strlen(inputs[i]);

        for (j = 0; j < sizeof(html_opts_list) / sizeof(html_opts_list[0]); j++)
        {
            const amark_parser_options_t *popts = ((j % 2) == 0) ? NULL : &parse_opts;
            amark_buffer_t expected;
            amark_buffer_t out;

            test_manual_steps_html(inputs[i], len, popts, html_opts_list[j], &expected);
            amark_buffer_init(&out);
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_gfm_convert_to_html(inputs[i], len, popts, html_opts_list[j], &out));
            NAOS_CHECK_UINT_EQ(expected.len, out.len);
            NAOS_CHECK_TRUE((expected.len == 0) || (memcmp(expected.data, out.data, expected.len) == 0));
            amark_buffer_deinit(&out);
            amark_buffer_deinit(&expected);
        }
    }
}

NAOS_TEST(convert_defaults_are_safe)
{
    static const char input[] = "<div>x</div>\n\n<b>i</b> [l](javascript:alert(1)) ![m](vbscript:x) "
                                "<https://a.b> www.c.d\n";
    amark_html_options_t html_opts;

    /* 既定（html_opts が NULL）では生 HTML を出さず、危険な URL の href / src を空にする（2.6） */
    test_expect_convert(LIT(input), NULL, "",
                        "<!-- raw HTML omitted -->\n<p><!-- raw HTML omitted -->i<!-- raw HTML omitted --> "
                        "<a href=\"\">l</a> <img src=\"\" alt=\"m\" /> <a href=\"https://a.b\">https://a.b</a> "
                        "<a href=\"http://www.c.d\">www.c.d</a></p>\n");

    /* 初期化しただけの設定も既定と同じ */
    amark_html_options_init(&html_opts);
    test_expect_convert(LIT(test_convert_input), &html_opts, "", TEST_CONVERT_DEFAULT_HTML);

    /* 明示的に許可したときだけ出力する */
    test_unsafe_html_options(&html_opts);
    test_expect_convert(LIT(input), &html_opts, "",
                        "<div>x</div>\n<p><b>i</b> <a href=\"javascript:alert(1)\">l</a> "
                        "<img src=\"vbscript:x\" alt=\"m\" /> <a href=\"https://a.b\">https://a.b</a> "
                        "<a href=\"http://www.c.d\">www.c.d</a></p>\n");
}

NAOS_TEST(convert_rejects_invalid_arguments)
{
    amark_parser_options_t parse_opts;
    amark_html_options_t html_opts;
    amark_buffer_t out;
    size_t live_before;

    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_gfm_convert_to_html(LIT("a"), NULL, NULL, NULL));

    /* 空の出力先は確保されず空のまま（2.7） */
    amark_buffer_init(&out);
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_gfm_convert_to_html(NULL, 1, NULL, NULL, &out));
    NAOS_CHECK_UINT_EQ(0u, out.len);
    NAOS_CHECK_NULL(out.data);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().allocations);

    /* 既存の内容がある出力先は変わらない */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&out, "keep"));
    live_before = test_allocator_stats().live;
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_gfm_convert_to_html(NULL, 1, NULL, NULL, &out));
    NAOS_CHECK_UINT_EQ(4u, out.len);
    NAOS_CHECK_STR_EQ("keep", out.data);

    /* 不正な HTML の設定（未定義の softbreak）は html-renderer が拒否する */
    amark_html_options_init(&html_opts);
    html_opts.softbreak = (amark_html_softbreak_t)99;
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_gfm_convert_to_html(LIT(test_convert_input), NULL, &html_opts, &out));
    NAOS_CHECK_UINT_EQ(4u, out.len);
    NAOS_CHECK_STR_EQ("keep", out.data);

    /* 不正な解析オプションは parser-core が拒否する */
    amark_parser_options_init(&parse_opts);
    parse_opts.max_bracket_depth = 0;
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_gfm_convert_to_html(LIT(test_convert_input), &parse_opts, NULL, &out));
    NAOS_CHECK_UINT_EQ(4u, out.len);
    NAOS_CHECK_STR_EQ("keep", out.data);

    /* 失敗した呼び出しは確保したものを残さない */
    NAOS_CHECK_UINT_EQ(live_before, test_allocator_stats().live);
    amark_buffer_deinit(&out);
}

NAOS_TEST(convert_without_extension_syntax_equals_cmark_convert)
{
    amark_html_options_t unsafe_opts;
    size_t i;

    test_unsafe_html_options(&unsafe_opts);

    /* 拡張の記法と入れ子の strong を含まない入力は、CommonMark の簡易変換と同じ HTML になる（11.4） */
    for (i = 0; i < TEST_PLAIN_INPUT_COUNT; i++)
    {
        const char *input = test_plain_inputs[i];
        size_t len = strlen(input);
        size_t j;

        for (j = 0; j < 2; j++)
        {
            const amark_html_options_t *html_opts = (j == 0) ? NULL : &unsafe_opts;
            amark_buffer_t gfm_html;
            amark_buffer_t cmark_html;

            amark_buffer_init(&gfm_html);
            amark_buffer_init(&cmark_html);
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&gfm_html, "pre:"));
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&cmark_html, "pre:"));
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_gfm_convert_to_html(input, len, NULL, html_opts, &gfm_html));
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_convert_to_html(input, len, NULL, html_opts, &cmark_html));
            NAOS_CHECK_UINT_EQ(cmark_html.len, gfm_html.len);
            NAOS_CHECK_TRUE(memcmp(cmark_html.data, gfm_html.data, cmark_html.len) == 0);
            amark_buffer_deinit(&gfm_html);
            amark_buffer_deinit(&cmark_html);
        }
    }

    /* 入れ子の strong だけは CommonMark の簡易変換と違い、タグを 1 組にする */
    test_expect_convert(LIT("****a****\n"), NULL, "", "<p><strong>a</strong></p>\n");
}

NAOS_TEST(convert_failure_restores_output)
{
    amark_html_options_t html_opts;
    size_t pass;

    test_unsafe_html_options(&html_opts);

    /* 空の出力先（pass 0）と既存の内容がある出力先（pass 1）の両方で、確保の n 回目の失敗を順に注入する（2.8） */
    for (pass = 0; pass < 2; pass++)
    {
        const char *prefix = (pass == 0) ? "" : "pre:";
        size_t prefix_len = strlen(prefix);
        size_t successes;
        size_t failed = 0;

        for (successes = 0;; successes++)
        {
            amark_buffer_t out;
            size_t live_before;
            amark_error_t err;

            amark_buffer_init(&out);
            if (prefix_len > 0)
            {
                NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&out, prefix));
            }

            live_before = test_allocator_stats().live;

            test_allocator_fail_after(successes);
            err = amark_gfm_convert_to_html(LIT(test_convert_input), NULL, &html_opts, &out);
            test_allocator_never_fail();

            if (err == AMARK_OK)
            {
                NAOS_REQUIRE_NOT_NULL(out.data);
                NAOS_CHECK_UINT_EQ(prefix_len + strlen(TEST_CONVERT_UNSAFE_HTML), out.len);
                NAOS_CHECK_INT_EQ(0, memcmp(out.data, prefix, prefix_len));
                NAOS_CHECK_STR_EQ(TEST_CONVERT_UNSAFE_HTML, out.data + prefix_len);
                amark_buffer_deinit(&out);
                break;
            }

            /*
             * 出力先は呼び出し前の内容（len と data[0..len]）に戻る。容量の増加は残ってよい（amark/gfm_html.h の契約）
             * ため、空の出力先には領域が 1 つ残りうるが、出力先のブロックのほかに生存ブロックは残らない
             */
            NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, err);
            NAOS_CHECK_UINT_EQ(prefix_len, out.len);

            if (out.data != NULL)
            {
                NAOS_CHECK_INT_EQ(0, memcmp(out.data, prefix, prefix_len + 1));
            }
            else
            {
                NAOS_CHECK_UINT_EQ(0u, prefix_len);
            }

            NAOS_CHECK_UINT_EQ(live_before + (((prefix_len == 0) && (out.data != NULL)) ? 1u : 0u),
                               test_allocator_stats().live);
            amark_buffer_deinit(&out);
            NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
            failed++;
        }

        /* 方言の生成、解析、レンダラの生成、HTML の登録、描画のそれぞれに確保がある */
        NAOS_CHECK_UINT_GT(failed, TEST_RULE_COUNT);
    }

    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

/* clang-format off */
NAOS_SUITE(gfm_dialect,
    NAOS_SET_SETUP(install_allocator),
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(dialect_create_rejects_null),
    NAOS_ADD_TEST(preset_has_all_rules_unfrozen),
    NAOS_ADD_TEST(normal_parse_yields_extension_nodes),
    NAOS_ADD_TEST(user_extension_can_be_added_to_preset),
    NAOS_ADD_TEST(frozen_preset_rejects_additions),
    NAOS_ADD_TEST(table_can_be_removed_by_name),
    NAOS_ADD_TEST(strikethrough_can_be_removed_by_name),
    NAOS_ADD_TEST(extended_autolink_can_be_removed_by_name),
    NAOS_ADD_TEST(task_list_item_can_be_removed_by_name),
    NAOS_ADD_TEST(output_rules_can_be_removed_by_name),
    NAOS_ADD_TEST(all_gfm_rules_can_be_removed),
    NAOS_ADD_TEST(cmark_with_table_only_interprets_tables),
    NAOS_ADD_TEST(cmark_with_some_inline_rules_interprets_only_them),
    NAOS_ADD_TEST(cmark_with_task_list_item_only_interprets_tasks),
    NAOS_ADD_TEST(input_without_extension_syntax_equals_cmark),
    NAOS_ADD_TEST(preset_equals_dialect_built_from_rules),
    NAOS_ADD_TEST(dialect_create_failure_releases_everything),
    NAOS_ADD_TEST(convert_produces_gfm_html),
    NAOS_ADD_TEST(convert_appends_to_existing_content),
    NAOS_ADD_TEST(convert_equals_manual_steps),
    NAOS_ADD_TEST(convert_defaults_are_safe),
    NAOS_ADD_TEST(convert_rejects_invalid_arguments),
    NAOS_ADD_TEST(convert_without_extension_syntax_equals_cmark_convert),
    NAOS_ADD_TEST(convert_failure_restores_output)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(gfm_dialect)
)
/* clang-format on */
