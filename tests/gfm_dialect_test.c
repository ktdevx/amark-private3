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
 * - 失敗注入と資源（要件 2.8、13.1〜13.3。スイート gfm_resources）: GFM の全規則の経路（表、タスクリスト項目、
 *   取り消し線、www.・URL・メールアドレスの拡張オートリンク、tagfilter、入れ子の strong）を通る文書について、GFM の
 *   6 規則の生成、一括と断片の供給の解析、HTML と Markdown のレンダラの生成・登録・描画、簡易変換の確保の n 回目の
 *   失敗を n = 0 から成功するまで順に注入する。各回で確保失敗のエラーだけが返り、出力先が呼び出し前の内容に保たれ、
 *   確保したものが残らないか、成功して注入しない場合と同じ結果になること
 * - 並行利用（要件 14.2、14.3。スイート gfm_concurrency）: 凍結した GFM 方言を共有する複数のパーサと登録の終わった
 *   レンダラ、簡易変換を複数のスレッドから同時に使い、各スレッドの結果が単一スレッドの結果と一致すること。POSIX
 *   スレッドが使える構成（ビルド定義 AMARK_TEST_HAVE_PTHREAD）でだけスレッドを作り、それ以外では同じ仕事を順に
 *   実行する。可変のグローバル状態を持たないこと（要件 14.1）は、記述子とフックが静的な定数であることのレビューで
 *   確かめる（既存のモジュールと同じ方針）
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
#include <amark/markdown.h>
#include <amark/memory.h>
#include <amark/node.h>
#include <amark/node_iter.h>
#include <amark/node_kind.h>
#include <amark/parser.h>
#include <amark/slice.h>
#include <amark/syntax.h>
#include <amark/syntax_html.h>
#include <amark/syntax_markdown.h>
#include <amark/syntax_node.h>

#include <naos/naos.h>

#include "support/test_allocator.h"
#include "support/test_tree_dump.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#if defined(AMARK_TEST_HAVE_PTHREAD)
#  include <pthread.h>
#endif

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

NAOS_TEST(spec_versions_match_header)
{
    const char *spec = amark_gfm_spec_version();
    const char *reference = amark_gfm_reference_version();

    NAOS_REQUIRE_NOT_NULL(spec);
    NAOS_REQUIRE_NOT_NULL(reference);
    NAOS_CHECK_STR_EQ(AMARK_GFM_SPEC_VERSION, spec);
    NAOS_CHECK_STR_EQ(AMARK_GFM_REFERENCE_VERSION, reference);
    NAOS_CHECK_STR_EQ("0.29-gfm", spec);
    NAOS_CHECK_STR_EQ("0.29.0.gfm.14", reference);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().allocations);
}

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

/*
 * 規則の生成関数を呼ぶだけのファイル内の関数。動的構成の MSVC では dllimport の関数のアドレスが定数でないため
 * （C4232）、静的な表には公開関数ではなくこれらのアドレスを置く
 */
static amark_error_t test_rule_table_create(amark_extension_t **ext)
{
    return amark_syntax_table_create(ext);
}

static amark_error_t test_rule_task_list_item_create(amark_extension_t **ext)
{
    return amark_syntax_task_list_item_create(ext);
}

static amark_error_t test_rule_strikethrough_create(amark_extension_t **ext)
{
    return amark_syntax_strikethrough_create(ext);
}

static amark_error_t test_rule_extended_autolink_create(amark_extension_t **ext)
{
    return amark_syntax_extended_autolink_create(ext);
}

static amark_error_t test_rule_tagfilter_create(amark_extension_t **ext)
{
    return amark_syntax_tagfilter_create(ext);
}

static amark_error_t test_rule_strong_merge_create(amark_extension_t **ext)
{
    return amark_syntax_strong_merge_create(ext);
}

/* ---- CommonMark 方言に一部だけ足した方言（1.5） ---- */

NAOS_TEST(cmark_with_table_only_interprets_tables)
{
    static amark_error_t (*const creates[])(amark_extension_t **ext) = {test_rule_table_create};
    amark_dialect_t *dialect = test_cmark_with(creates, 1);

    NAOS_CHECK_NULL(amark_dialect_find_kind(dialect, amark_slice_from_cstr(AMARK_SYNTAX_STRIKETHROUGH_KIND_NAME)));
    NAOS_CHECK_NULL(amark_dialect_find_kind(dialect, amark_slice_from_cstr(AMARK_SYNTAX_TASK_LIST_MARKER_KIND_NAME)));
    test_expect(dialect, LIT(test_extension_input),
                "(document " TEST_TABLE_DUMP " (paragraph (text \"~~s~~ www.a.b x@y.z\")) " TEST_TASK_TEXT_DUMP ")");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(cmark_with_some_inline_rules_interprets_only_them)
{
    static amark_error_t (*const creates[])(amark_extension_t **ext) = {test_rule_strikethrough_create,
                                                                        test_rule_extended_autolink_create};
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
    static amark_error_t (*const creates[])(amark_extension_t **ext) = {test_rule_task_list_item_create};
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

/* ---- 失敗注入と資源（2.8、13.1〜13.3） ---- */

/* 規則の生成関数とその拡張名 */
typedef struct test_gfm_rule
{
    amark_error_t (*create)(amark_extension_t **ext);
    const char *name;
} test_gfm_rule_t;

/* GFM の 6 規則（設計の順） */
static const test_gfm_rule_t test_gfm_rules[] = {
    {test_rule_table_create, AMARK_SYNTAX_TABLE_NAME},
    {test_rule_task_list_item_create, AMARK_SYNTAX_TASK_LIST_ITEM_NAME},
    {test_rule_strikethrough_create, AMARK_SYNTAX_STRIKETHROUGH_NAME},
    {test_rule_extended_autolink_create, AMARK_SYNTAX_EXTENDED_AUTOLINK_NAME},
    {test_rule_tagfilter_create, AMARK_SYNTAX_TAGFILTER_NAME},
    {test_rule_strong_merge_create, AMARK_SYNTAX_STRONG_MERGE_NAME},
};

#define TEST_GFM_RULE_COUNT (sizeof(test_gfm_rules) / sizeof(test_gfm_rules[0]))

/* 注入の回数の上限（終わらない注入を検出する） */
#define TEST_ROUND_LIMIT 200000u

/* 断片の供給での 1 断片のバイト数（行の途中で区切られる） */
#define TEST_FEED_PIECE 7u

/*
 * GFM の全規則が確保を伴う経路を通る文書:
 * - 表（揃え、`\|` とコードスパンの中の `\|`、足りないセルの補完と多いセルの切り捨て、取り消し線を含むセル、
 *   引用の中の表）
 * - タスクリスト項目（`[x]`、`[ ]`、`[X]`、入れ子の番号付きリスト）
 * - 取り消し線（強調との入れ子、`~` 1 個）
 * - 拡張オートリンク（`www.`、スキーム付きの URL の末尾の規則、メールアドレス、リンクの中では作らないこと）
 * - tagfilter の対象のタグ（HTML_BLOCK と HTML_INLINE）と、入れ子の strong（ともに描画で働く）
 * - CommonMark の構文（見出し、引用、リンク参照定義、強調、コードブロック）との混在
 */
static const char test_gfm_document[] = "# Title ~~old~~\n"
                                        "\n"
                                        "| a | b \\| c | `d\\|e` |\n"
                                        "| :- | :-: | -: |\n"
                                        "| ~~f~~ | **g** |\n"
                                        "| h | i | j | k |\n"
                                        "\n"
                                        "- [x] done ~~strike *em*~~\n"
                                        "- [ ] todo www.example.com/path?q=1.\n"
                                        "  1. [X] nested https://example.org/a_(b)&hl; ftp://x.y/z,\n"
                                        "\n"
                                        "Mail foo.bar+baz@example.co.uk. and a@b.c_ x@y.z ~one~ [www.in.link](/u) [r]\n"
                                        "\n"
                                        "x <title>t</title> <xmp> ****strong**** __**both**__ <b>ok</b>\n"
                                        "\n"
                                        "<style>\n"
                                        "p {}\n"
                                        "</style>\n"
                                        "\n"
                                        "> | q |\n"
                                        "> | - |\n"
                                        "> | ~~r~~ www.s.t |\n"
                                        "\n"
                                        "[r]: /ref \"title\"\n"
                                        "\n"
                                        "```\n"
                                        "| not | table |\n"
                                        "```\n";

#define TEST_GFM_DOCUMENT_LEN (sizeof(test_gfm_document) - 1)

/* 凍結済みの GFM 方言を *dialect に作る（解析での凍結の確保を注入の対象から外す） */
static void test_frozen_gfm_dialect(amark_dialect_t **dialect)
{
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_gfm_dialect_create(dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_freeze(*dialect));
}

/* 失敗を注入せずに dialect で test_gfm_document を解析した文書を返す */
static amark_node_t *test_gfm_document_parse(amark_dialect_t *dialect)
{
    amark_node_t *doc = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(dialect, LIT(test_gfm_document), NULL, &doc));
    NAOS_REQUIRE_NOT_NULL(doc);

    return doc;
}

/* doc のダンプが expected と一致することを確かめて doc を解放する */
static void test_check_doc_and_destroy(amark_node_t *doc, const char *expected)
{
    char *dump;

    test_allocator_never_fail();
    dump = test_tree_dump_create(doc);
    NAOS_REQUIRE_NOT_NULL(dump);
    NAOS_CHECK_STR_EQ(expected, dump);
    test_tree_dump_free(dump);
    amark_node_destroy(doc);
}

/*
 * parser に test_gfm_document を TEST_FEED_PIECE バイトずつ供給して終了する。最初のエラーを返す。成功時だけ *doc に
 * 文書を書く
 */
static amark_error_t test_gfm_feed_finish(amark_parser_t *parser, amark_node_t **doc)
{
    size_t start;
    amark_error_t err;

    for (start = 0; start < TEST_GFM_DOCUMENT_LEN; start += TEST_FEED_PIECE)
    {
        size_t len = TEST_GFM_DOCUMENT_LEN - start;

        if (len > TEST_FEED_PIECE)
        {
            len = TEST_FEED_PIECE;
        }

        err = amark_parser_feed(parser, test_gfm_document + start, len);
        if (err != AMARK_OK)
        {
            return err;
        }
    }

    return amark_parser_finish(parser, doc);
}

/* 生 HTML を許可した HTML のレンダラに dialect の GFM の出力を登録して作る */
static amark_html_renderer_t *test_gfm_html_renderer(const amark_dialect_t *dialect)
{
    amark_html_options_t opts;
    amark_html_renderer_t *renderer = NULL;

    test_unsafe_html_options(&opts);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_create(&opts, &renderer));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_html_register(renderer, dialect));

    return renderer;
}

/* 既定の設定の Markdown のレンダラに dialect の GFM の出力を登録して作る */
static amark_markdown_renderer_t *test_gfm_markdown_renderer(const amark_dialect_t *dialect)
{
    amark_markdown_renderer_t *renderer = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_create(NULL, &renderer));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_markdown_register(renderer, dialect));

    return renderer;
}

/* 文字列 s が buf の内容（NUL 終端）に含まれるか */
static bool test_buffer_contains(const amark_buffer_t *buf, const char *s)
{
    return (buf->data != NULL) && (strstr(buf->data, s) != NULL);
}

/* 出力先の失敗の検査: 呼び出し前の内容（prefix）に戻り、出力先の領域のほかに生存ブロックを増やさない */
static void test_check_restored(amark_buffer_t *out, const char *prefix, size_t live_before)
{
    size_t prefix_len = strlen(prefix);

    NAOS_CHECK_UINT_EQ(prefix_len, out->len);

    if (out->data != NULL)
    {
        NAOS_CHECK_INT_EQ(0, memcmp(out->data, prefix, prefix_len + 1));
    }
    else
    {
        NAOS_CHECK_UINT_EQ(0u, prefix_len);
    }

    /* 容量の増加は残ってよい（html.h、markdown.h の契約）ため、空の出力先には領域が 1 つ残りうる */
    NAOS_CHECK_UINT_EQ(live_before + (((prefix_len == 0) && (out->data != NULL)) ? 1u : 0u),
                       test_allocator_stats().live);
}

/* 代表的な文書が GFM の全規則の経路を通ること（以降の失敗注入の前提） */
NAOS_TEST(gfm_document_exercises_all_rules)
{
    /* 解析で各規則が作るノード */
    static const char *const tree_fragments[] = {
        "(heading level=1 (text \"Title \") (strikethrough (text \"old\")))",
        "(table (table_row (table_cell (text \"a\")) (table_cell (text \"b | c\")) (table_cell (code \"d|e\"))) "
        "(table_row (table_cell (strikethrough (text \"f\"))) (table_cell (strong (text \"g\"))) (table_cell)) "
        "(table_row (table_cell (text \"h\")) (table_cell (text \"i\")) (table_cell (text \"j\"))))",
        "(item (paragraph (task_list_marker) (text \"done \") (strikethrough (text \"strike \") "
        "(emphasis (text \"em\")))))",
        "(task_list_marker) (text \"todo \") (link url=\"http://www.example.com/path?q=1\" "
        "(text \"www.example.com/path?q=1\")) (text \".\")",
        "(task_list_marker) (text \"nested \") (link url=\"https://example.org/a_(b)\" "
        "(text \"https://example.org/a_(b)\")) (text \"&hl; \") (link url=\"ftp://x.y/z\" (text \"ftp://x.y/z\")) "
        "(text \",\")",
        "(link url=\"mailto:foo.bar+baz@example.co.uk\" (text \"foo.bar+baz@example.co.uk\")) (text \". and a@b.c_ \") "
        "(link url=\"mailto:x@y.z\" (text \"x@y.z\")) (text \" ~one~ \")",
        "(link url=\"/u\" (text \"www.in.link\"))",
        "(link url=\"/ref\" title=\"title\" (text \"r\"))",
        "(html_inline \"<title>\")",
        "(html_inline \"<xmp>\")",
        "(strong (strong (text \"strong\")))",
        "(strong (strong (text \"both\")))",
        "(html_block \"<style>\\np {}\\n</style>\\n\")",
        "(block_quote (table (table_row (table_cell (text \"q\"))) (table_row (table_cell (strikethrough (text \"r\")) "
        "(text \" \") (link url=\"http://www.s.t\" (text \"www.s.t\"))))))",
        "(code_block \"| not | table |\\n\")",
    };
    /* 描画で各規則の出力（tagfilter と入れ子の strong を含む）が働くこと */
    static const char *const html_fragments[] = {
        "<th align=\"center\">b | c</th>",
        "<td align=\"right\"></td>",
        "<td align=\"left\">h</td>\n<td align=\"center\">i</td>\n<td align=\"right\">j</td>\n</tr>",
        "<li><input checked=\"\" disabled=\"\" type=\"checkbox\"> done <del>strike <em>em</em></del></li>",
        "x &lt;title>t&lt;/title> &lt;xmp> <strong>strong</strong> <strong>both</strong> <b>ok</b>",
        "&lt;style>\np {}\n&lt;/style>\n",
        "<a href=\"mailto:x@y.z\">x@y.z</a> ~one~",
    };
    static const char *const md_fragments[] = {
        "| a | b \\| c | `d\\|e` |\n| :-- | :-: | --: |",
        "- [x] done ~~strike *em*~~",
        "| ~~f~~ | **g** |  |",
    };
    amark_dialect_t *dialect = NULL;
    amark_node_t *doc;
    amark_html_renderer_t *html;
    amark_markdown_renderer_t *md;
    amark_buffer_t html_out;
    amark_buffer_t md_out;
    char *dump;
    size_t i;

    test_frozen_gfm_dialect(&dialect);
    doc = test_gfm_document_parse(dialect);
    dump = test_tree_dump_create(doc);
    NAOS_REQUIRE_NOT_NULL(dump);

    for (i = 0; i < (sizeof(tree_fragments) / sizeof(tree_fragments[0])); i++)
    {
        if (strstr(dump, tree_fragments[i]) == NULL)
        {
            fprintf(stderr, "missing tree fragment: %s\nin: %s\n", tree_fragments[i], dump);
        }

        NAOS_CHECK_NOT_NULL(strstr(dump, tree_fragments[i]));
    }

    html = test_gfm_html_renderer(dialect);
    md = test_gfm_markdown_renderer(dialect);
    amark_buffer_init(&html_out);
    amark_buffer_init(&md_out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_render(html, doc, &html_out));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_render(md, doc, &md_out));

    for (i = 0; i < (sizeof(html_fragments) / sizeof(html_fragments[0])); i++)
    {
        if (!test_buffer_contains(&html_out, html_fragments[i]))
        {
            fprintf(stderr, "missing HTML fragment: %s\nin: %s\n", html_fragments[i], html_out.data);
        }

        NAOS_CHECK_TRUE(test_buffer_contains(&html_out, html_fragments[i]));
    }

    for (i = 0; i < (sizeof(md_fragments) / sizeof(md_fragments[0])); i++)
    {
        if (!test_buffer_contains(&md_out, md_fragments[i]))
        {
            fprintf(stderr, "missing Markdown fragment: %s\nin: %s\n", md_fragments[i], md_out.data);
        }

        NAOS_CHECK_TRUE(test_buffer_contains(&md_out, md_fragments[i]));
    }

    amark_buffer_deinit(&md_out);
    amark_buffer_deinit(&html_out);
    amark_markdown_renderer_destroy(md);
    amark_html_renderer_destroy(html);
    test_tree_dump_free(dump);
    amark_node_destroy(doc);
    amark_dialect_destroy(dialect);
}

/* 規則の生成（13.3） */
NAOS_TEST(rule_create_failure_releases_everything)
{
    size_t i;

    for (i = 0; i < TEST_GFM_RULE_COUNT; i++)
    {
        size_t successes;
        size_t failed = 0;

        /* 確保の n 回目の失敗を順に注入し、成功するまで続ける */
        for (successes = 0; successes < TEST_ROUND_LIMIT; successes++)
        {
            amark_extension_t *ext = (amark_extension_t *)(void *)&test_sentinel;
            amark_extension_t *const sentinel = ext;
            amark_error_t err;

            test_allocator_fail_after(successes);
            err = test_gfm_rules[i].create(&ext);
            test_allocator_never_fail();

            if (err == AMARK_OK)
            {
                NAOS_REQUIRE_NOT_NULL(ext);
                NAOS_REQUIRE_TRUE(ext != sentinel);
                NAOS_CHECK_TRUE(test_slice_eq(amark_extension_get_name(ext), test_gfm_rules[i].name));
                amark_extension_destroy(ext);
                break;
            }

            /* 共通のエラーコードの確保失敗だけを返し（13.1）、出力先は変わらず、何も残さない */
            NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, err);
            NAOS_CHECK_PTR_EQ(sentinel, ext);
            NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
            failed++;
        }

        /* どの規則の生成にも確保がある（規則の確保は foundation のアロケータを通る、13.2） */
        NAOS_CHECK_UINT_LT(successes, TEST_ROUND_LIMIT);
        NAOS_CHECK_UINT_GT(failed, 0u);
        NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
    }
}

/* 一括の解析（13.3）。各回で確保失敗かつ *doc が変わらず方言の分のほかに何も残さないか、参照と同じ木になる */
NAOS_TEST(parse_failure_releases_everything)
{
    amark_dialect_t *dialect = NULL;
    size_t live_before;
    size_t successes;
    size_t failed = 0;
    char *expected;

    test_frozen_gfm_dialect(&dialect);
    expected = test_dump(dialect, LIT(test_gfm_document));
    live_before = test_allocator_stats().live;

    for (successes = 0; successes < TEST_ROUND_LIMIT; successes++)
    {
        amark_node_t *doc = (amark_node_t *)(void *)&test_sentinel;
        amark_node_t *const sentinel = doc;
        amark_error_t err;

        test_allocator_fail_after(successes);
        err = amark_parser_parse(dialect, LIT(test_gfm_document), NULL, &doc);
        test_allocator_never_fail();

        if (err == AMARK_OK)
        {
            NAOS_REQUIRE_NOT_NULL(doc);
            NAOS_REQUIRE_TRUE(doc != sentinel);
            test_check_doc_and_destroy(doc, expected);
            break;
        }

        NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, err);
        NAOS_CHECK_PTR_EQ(sentinel, doc);
        NAOS_CHECK_UINT_EQ(live_before, test_allocator_stats().live);
        failed++;
    }

    /* 文書の解析は規則の確保（解析状態・ブロックの状態・ノード・デリミタ・後処理）を多数含む */
    NAOS_CHECK_UINT_LT(successes, TEST_ROUND_LIMIT);
    NAOS_CHECK_UINT_GT(failed, 100u);
    NAOS_CHECK_UINT_EQ(live_before, test_allocator_stats().live);

    test_tree_dump_free(expected);
    amark_dialect_destroy(dialect);
}

/*
 * パーサの生成と断片の供給と終了（13.3）。どこで失敗してもパーサの破棄の後に方言の分のほかに何も残さず、
 * 生成の失敗では *parser、終了の失敗では *doc が変わらない
 */
NAOS_TEST(streaming_parse_failure_releases_everything)
{
    amark_dialect_t *dialect = NULL;
    size_t live_before;
    size_t successes;
    size_t failed = 0;
    char *expected;

    test_frozen_gfm_dialect(&dialect);
    expected = test_dump(dialect, LIT(test_gfm_document));
    live_before = test_allocator_stats().live;

    for (successes = 0; successes < TEST_ROUND_LIMIT; successes++)
    {
        amark_parser_t *parser = (amark_parser_t *)(void *)&test_sentinel;
        amark_parser_t *const parser_sentinel = parser;
        amark_node_t *doc = (amark_node_t *)(void *)&test_sentinel;
        amark_node_t *const doc_sentinel = doc;
        amark_error_t err;

        test_allocator_fail_after(successes);
        err = amark_parser_create(dialect, NULL, &parser);

        if (err != AMARK_OK)
        {
            test_allocator_never_fail();
            NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, err);
            NAOS_CHECK_PTR_EQ(parser_sentinel, parser);
            NAOS_CHECK_UINT_EQ(live_before, test_allocator_stats().live);
            failed++;
            continue;
        }

        err = test_gfm_feed_finish(parser, &doc);
        test_allocator_never_fail();
        amark_parser_destroy(parser);

        if (err == AMARK_OK)
        {
            NAOS_REQUIRE_TRUE(doc != doc_sentinel);
            NAOS_REQUIRE_NOT_NULL(doc);
            test_check_doc_and_destroy(doc, expected);
            break;
        }

        NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, err);
        NAOS_CHECK_PTR_EQ(doc_sentinel, doc);
        NAOS_CHECK_UINT_EQ(live_before, test_allocator_stats().live);
        failed++;
    }

    NAOS_CHECK_UINT_LT(successes, TEST_ROUND_LIMIT);
    NAOS_CHECK_UINT_GT(failed, 100u);
    NAOS_CHECK_UINT_EQ(live_before, test_allocator_stats().live);

    test_tree_dump_free(expected);
    amark_dialect_destroy(dialect);
}

/* 出力の形式（HTML と Markdown） */
typedef enum test_output_format
{
    TEST_OUTPUT_HTML,
    TEST_OUTPUT_MARKDOWN
} test_output_format_t;

/* format のレンダラを作り（*renderer）、dialect の GFM の出力を登録する。最初のエラーを返す */
static amark_error_t test_output_create_and_register(test_output_format_t format, const amark_dialect_t *dialect,
                                                     void **renderer)
{
    amark_error_t err;

    if (format == TEST_OUTPUT_HTML)
    {
        amark_html_options_t opts;
        amark_html_renderer_t *html = NULL;

        test_unsafe_html_options(&opts);
        err = amark_html_renderer_create(&opts, &html);
        *renderer = html;

        return (err == AMARK_OK) ? amark_syntax_html_register(html, dialect) : err;
    }
    else
    {
        amark_markdown_renderer_t *md = NULL;

        err = amark_markdown_renderer_create(NULL, &md);
        *renderer = md;

        return (err == AMARK_OK) ? amark_syntax_markdown_register(md, dialect) : err;
    }
}

/* format のレンダラで doc を out に描画する */
static amark_error_t test_output_render(test_output_format_t format, const void *renderer, const amark_node_t *doc,
                                        amark_buffer_t *out)
{
    if (format == TEST_OUTPUT_HTML)
    {
        return amark_html_renderer_render((const amark_html_renderer_t *)renderer, doc, out);
    }

    return amark_markdown_renderer_render((const amark_markdown_renderer_t *)renderer, doc, out);
}

/* format のレンダラを破棄する（NULL は何もしない） */
static void test_output_destroy(test_output_format_t format, void *renderer)
{
    if (format == TEST_OUTPUT_HTML)
    {
        amark_html_renderer_destroy((amark_html_renderer_t *)renderer);
    }
    else
    {
        amark_markdown_renderer_destroy((amark_markdown_renderer_t *)renderer);
    }
}

/*
 * format の出力の登録と描画（13.3）。レンダラの生成・GFM の出力の登録・描画の確保の n 回目の失敗を、空の出力先と
 * 既存の内容がある出力先の両方で順に注入する。各回で確保失敗のエラーを返し、出力先は呼び出し前の内容に戻り、
 * レンダラの破棄の後に出力先の領域のほかに何も残さないか、成功して参照と同じ出力になる
 */
static void test_output_failure_restores_output(test_output_format_t format)
{
    amark_dialect_t *dialect = NULL;
    amark_node_t *doc;
    amark_buffer_t expected;
    void *renderer = NULL;
    size_t pass;

    test_frozen_gfm_dialect(&dialect);
    doc = test_gfm_document_parse(dialect);

    amark_buffer_init(&expected);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, test_output_create_and_register(format, dialect, &renderer));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, test_output_render(format, renderer, doc, &expected));
    NAOS_REQUIRE_NOT_NULL(expected.data);
    test_output_destroy(format, renderer);

    for (pass = 0; pass < 2; pass++)
    {
        const char *prefix = (pass == 0) ? "" : "pre:";
        size_t prefix_len = strlen(prefix);
        size_t live_base = test_allocator_stats().live;
        size_t successes;
        size_t failed = 0;

        for (successes = 0; successes < TEST_ROUND_LIMIT; successes++)
        {
            amark_buffer_t out;
            size_t live_before;
            amark_error_t err;

            renderer = NULL;
            amark_buffer_init(&out);
            if (prefix_len > 0)
            {
                NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&out, prefix));
            }

            live_before = test_allocator_stats().live;

            test_allocator_fail_after(successes);
            err = test_output_create_and_register(format, dialect, &renderer);
            if (err == AMARK_OK)
            {
                err = test_output_render(format, renderer, doc, &out);
            }
            test_allocator_never_fail();
            test_output_destroy(format, renderer);

            if (err == AMARK_OK)
            {
                NAOS_REQUIRE_NOT_NULL(out.data);
                NAOS_REQUIRE_UINT_EQ(prefix_len + expected.len, out.len);
                NAOS_CHECK_INT_EQ(0, memcmp(out.data, prefix, prefix_len));
                NAOS_CHECK_INT_EQ(0, memcmp(out.data + prefix_len, expected.data, expected.len));
                amark_buffer_deinit(&out);
                break;
            }

            NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, err);
            test_check_restored(&out, prefix, live_before);
            amark_buffer_deinit(&out);
            NAOS_CHECK_UINT_EQ(live_base, test_allocator_stats().live);
            failed++;
        }

        /* レンダラの生成、登録、描画のそれぞれに確保がある */
        NAOS_CHECK_UINT_LT(successes, TEST_ROUND_LIMIT);
        NAOS_CHECK_UINT_GT(failed, 2u);
        NAOS_CHECK_UINT_EQ(live_base, test_allocator_stats().live);
    }

    amark_buffer_deinit(&expected);
    amark_node_destroy(doc);
    amark_dialect_destroy(dialect);
}

NAOS_TEST(html_output_failure_restores_output)
{
    test_output_failure_restores_output(TEST_OUTPUT_HTML);
}

NAOS_TEST(markdown_output_failure_restores_output)
{
    test_output_failure_restores_output(TEST_OUTPUT_MARKDOWN);
}

/* 簡易変換（2.8、13.3）。GFM の全規則の経路を通る文書でも、出力先が呼び出し前の内容に戻り何も残さない */
NAOS_TEST(convert_document_failure_restores_output)
{
    amark_html_options_t html_opts;
    amark_buffer_t expected;
    size_t pass;

    test_unsafe_html_options(&html_opts);
    amark_buffer_init(&expected);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_gfm_convert_to_html(LIT(test_gfm_document), NULL, &html_opts, &expected));
    NAOS_REQUIRE_NOT_NULL(expected.data);

    for (pass = 0; pass < 2; pass++)
    {
        const char *prefix = (pass == 0) ? "" : "pre:";
        size_t prefix_len = strlen(prefix);
        size_t live_base = test_allocator_stats().live;
        size_t successes;
        size_t failed = 0;

        for (successes = 0; successes < TEST_ROUND_LIMIT; successes++)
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
            err = amark_gfm_convert_to_html(LIT(test_gfm_document), NULL, &html_opts, &out);
            test_allocator_never_fail();

            if (err == AMARK_OK)
            {
                NAOS_REQUIRE_NOT_NULL(out.data);
                NAOS_REQUIRE_UINT_EQ(prefix_len + expected.len, out.len);
                NAOS_CHECK_INT_EQ(0, memcmp(out.data, prefix, prefix_len));
                NAOS_CHECK_INT_EQ(0, memcmp(out.data + prefix_len, expected.data, expected.len));
                amark_buffer_deinit(&out);
                break;
            }

            NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, err);
            test_check_restored(&out, prefix, live_before);
            amark_buffer_deinit(&out);
            NAOS_CHECK_UINT_EQ(live_base, test_allocator_stats().live);
            failed++;
        }

        /* 方言の生成、解析、レンダラの生成、HTML の登録、描画のそれぞれに確保がある */
        NAOS_CHECK_UINT_LT(successes, TEST_ROUND_LIMIT);
        NAOS_CHECK_UINT_GT(failed, 100u);
    }

    amark_buffer_deinit(&expected);
}

/* ---- 並行利用（14.1〜14.3） ---- */

/* 同時に動かすスレッドの数と、各スレッドの繰り返しの回数 */
#define TEST_THREAD_COUNT 8u
#define TEST_THREAD_ROUNDS 12u

/* 凍結した GFM 方言を共有するパーサの仕事（14.2）。結果はスレッドの中で比べ、不一致の数だけを返す */
typedef struct test_parse_job
{
    amark_dialect_t *dialect;
    const amark_html_renderer_t *html;
    const amark_markdown_renderer_t *md;
    const char *expected_dump;
    const amark_buffer_t *expected_html;
    const amark_buffer_t *expected_md;
    size_t index;
    size_t mismatches;
} test_parse_job_t;

/* 簡易変換の仕事（14.3）。スレッドごとに異なる入力と出力先を使う */
typedef struct test_convert_job
{
    const char *input;
    const amark_html_options_t *html_opts;
    const amark_buffer_t *expected;
    size_t mismatches;
} test_convert_job_t;

/* buf の内容が expected と一致するか */
static bool test_buffer_equal(const amark_buffer_t *buf, const amark_buffer_t *expected)
{
    return (buf->len == expected->len) && ((buf->len == 0) || (memcmp(buf->data, expected->data, buf->len) == 0));
}

/* 1 回の解析（一括と断片の供給を交互に）と 2 つの描画の結果を、単一スレッドの結果と比べる */
static void test_parse_job_round(test_parse_job_t *job, size_t round)
{
    amark_node_t *doc = NULL;
    amark_buffer_t out;
    char *dump;
    amark_error_t err;

    if (((round + job->index) % 2u) == 0)
    {
        err = amark_parser_parse(job->dialect, LIT(test_gfm_document), NULL, &doc);
    }
    else
    {
        amark_parser_t *parser = NULL;

        err = amark_parser_create(job->dialect, NULL, &parser);
        if (err == AMARK_OK)
        {
            err = test_gfm_feed_finish(parser, &doc);
            amark_parser_destroy(parser);
        }
    }

    if (err != AMARK_OK)
    {
        job->mismatches++;
        return;
    }

    dump = test_tree_dump_create(doc);
    if ((dump == NULL) || (strcmp(dump, job->expected_dump) != 0))
    {
        job->mismatches++;
    }
    test_tree_dump_free(dump);

    /* 登録の終わったレンダラは複数のスレッドから同時に描画に使える */
    amark_buffer_init(&out);
    if ((amark_html_renderer_render(job->html, doc, &out) != AMARK_OK) || !test_buffer_equal(&out, job->expected_html))
    {
        job->mismatches++;
    }
    amark_buffer_deinit(&out);

    amark_buffer_init(&out);
    if ((amark_markdown_renderer_render(job->md, doc, &out) != AMARK_OK) || !test_buffer_equal(&out, job->expected_md))
    {
        job->mismatches++;
    }
    amark_buffer_deinit(&out);

    amark_node_destroy(doc);
}

static void *test_parse_worker(void *arg)
{
    test_parse_job_t *job = (test_parse_job_t *)arg;
    size_t round;

    for (round = 0; round < TEST_THREAD_ROUNDS; round++)
    {
        test_parse_job_round(job, round);
    }

    return NULL;
}

static void *test_convert_worker(void *arg)
{
    test_convert_job_t *job = (test_convert_job_t *)arg;
    size_t round;

    for (round = 0; round < TEST_THREAD_ROUNDS; round++)
    {
        amark_buffer_t out;

        amark_buffer_init(&out);
        if ((amark_gfm_convert_to_html(job->input, strlen(job->input), NULL, job->html_opts, &out) != AMARK_OK) ||
            !test_buffer_equal(&out, job->expected))
        {
            job->mismatches++;
        }
        amark_buffer_deinit(&out);
    }

    return NULL;
}

/*
 * worker を jobs の各要素（大きさ size、count 個）について同時に動かし、すべての終了を待つ。スレッドを作れたかを
 * 返す。C99 には標準のスレッドの API がないため、スレッドは POSIX スレッドが使える構成（ビルド定義
 * AMARK_TEST_HAVE_PTHREAD）でだけ作り、それ以外の構成では同じ仕事を 1 つずつ順に実行する（既存の spec の方針:
 * スレッドの API が使える環境だけの任意の確認。スレッドの規則そのものはヘッダの文書で約束する）
 */
static bool test_run_concurrently(void *(*worker)(void *arg), void *jobs, size_t size, size_t count)
{
    unsigned char *base = (unsigned char *)jobs;
    size_t i;
#if defined(AMARK_TEST_HAVE_PTHREAD)
    pthread_t threads[TEST_THREAD_COUNT];
    size_t started = 0;

    for (i = 0; (i < count) && (i < TEST_THREAD_COUNT); i++)
    {
        if (pthread_create(&threads[i], NULL, worker, base + (i * size)) != 0)
        {
            break;
        }

        started++;
    }

    for (i = 0; i < started; i++)
    {
        (void)pthread_join(threads[i], NULL);
    }

    /* 作れなかった分は順に実行して、結果の比較を欠かさない */
    for (i = started; i < count; i++)
    {
        (void)worker(base + (i * size));
    }

    return started == count;
#else
    for (i = 0; i < count; i++)
    {
        (void)worker(base + (i * size));
    }

    return false;
#endif
}

/*
 * 凍結した GFM 方言を共有する複数のパーサ（14.2）と、登録の終わったレンダラの描画を、複数のスレッドから同時に
 * 使う。各スレッドの木・HTML・Markdown が単一スレッドの結果と一致する。並行の確認ではスレッド安全でない計測
 * アロケータを使わない（スイートの setup をしない）
 */
NAOS_TEST(frozen_dialect_parsers_in_threads)
{
    test_parse_job_t jobs[TEST_THREAD_COUNT];
    amark_dialect_t *dialect = NULL;
    amark_html_renderer_t *html;
    amark_markdown_renderer_t *md;
    amark_node_t *doc;
    amark_buffer_t expected_html;
    amark_buffer_t expected_md;
    char *expected_dump;
    bool threaded;
    size_t i;

    /* 単一スレッドの結果 */
    test_frozen_gfm_dialect(&dialect);
    html = test_gfm_html_renderer(dialect);
    md = test_gfm_markdown_renderer(dialect);
    doc = test_gfm_document_parse(dialect);
    expected_dump = test_tree_dump_create(doc);
    NAOS_REQUIRE_NOT_NULL(expected_dump);
    amark_buffer_init(&expected_html);
    amark_buffer_init(&expected_md);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_render(html, doc, &expected_html));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_render(md, doc, &expected_md));
    amark_node_destroy(doc);

    for (i = 0; i < TEST_THREAD_COUNT; i++)
    {
        jobs[i].dialect = dialect;
        jobs[i].html = html;
        jobs[i].md = md;
        jobs[i].expected_dump = expected_dump;
        jobs[i].expected_html = &expected_html;
        jobs[i].expected_md = &expected_md;
        jobs[i].index = i;
        jobs[i].mismatches = 0;
    }

    threaded = test_run_concurrently(test_parse_worker, jobs, sizeof(jobs[0]), TEST_THREAD_COUNT);
#if defined(AMARK_TEST_HAVE_PTHREAD)
    NAOS_CHECK_TRUE(threaded);
#else
    (void)threaded;
#endif

    for (i = 0; i < TEST_THREAD_COUNT; i++)
    {
        NAOS_CHECK_UINT_EQ(0u, jobs[i].mismatches);
    }

    amark_buffer_deinit(&expected_md);
    amark_buffer_deinit(&expected_html);
    test_tree_dump_free(expected_dump);
    amark_markdown_renderer_destroy(md);
    amark_html_renderer_destroy(html);
    amark_dialect_destroy(dialect);
}

/*
 * 簡易変換を、異なる入力と出力先に対して複数のスレッドから同時に呼ぶ（14.3）。各スレッドの HTML が単一スレッドの
 * 結果と一致する
 */
NAOS_TEST(convert_in_threads)
{
    const char *const inputs[] = {test_gfm_document, test_convert_input, test_extension_input, test_plain_inputs[0]};
    const size_t input_count = sizeof(inputs) / sizeof(inputs[0]);
    test_convert_job_t jobs[TEST_THREAD_COUNT];
    amark_buffer_t expected[TEST_THREAD_COUNT];
    amark_html_options_t unsafe_opts;
    bool threaded;
    size_t i;

    test_unsafe_html_options(&unsafe_opts);

    /* 単一スレッドの結果。スレッドごとに入力と設定（既定と生 HTML の許可）の組を変える */
    for (i = 0; i < TEST_THREAD_COUNT; i++)
    {
        jobs[i].input = inputs[i % input_count];
        jobs[i].html_opts = ((i / input_count) % 2u == 0) ? NULL : &unsafe_opts;
        jobs[i].expected = &expected[i];
        jobs[i].mismatches = 0;
        amark_buffer_init(&expected[i]);
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_gfm_convert_to_html(jobs[i].input, strlen(jobs[i].input), NULL,
                                                                jobs[i].html_opts, &expected[i]));
    }

    threaded = test_run_concurrently(test_convert_worker, jobs, sizeof(jobs[0]), TEST_THREAD_COUNT);
#if defined(AMARK_TEST_HAVE_PTHREAD)
    NAOS_CHECK_TRUE(threaded);
#else
    (void)threaded;
#endif

    for (i = 0; i < TEST_THREAD_COUNT; i++)
    {
        NAOS_CHECK_UINT_EQ(0u, jobs[i].mismatches);
        amark_buffer_deinit(&expected[i]);
    }
}

/* clang-format off */
NAOS_SUITE(gfm_dialect,
    NAOS_SET_SETUP(install_allocator),
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(spec_versions_match_header),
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

NAOS_SUITE(gfm_resources,
    NAOS_SET_SETUP(install_allocator),
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(gfm_document_exercises_all_rules),
    NAOS_ADD_TEST(rule_create_failure_releases_everything),
    NAOS_ADD_TEST(parse_failure_releases_everything),
    NAOS_ADD_TEST(streaming_parse_failure_releases_everything),
    NAOS_ADD_TEST(html_output_failure_restores_output),
    NAOS_ADD_TEST(markdown_output_failure_restores_output),
    NAOS_ADD_TEST(convert_document_failure_restores_output)
)

/* 計測アロケータはスレッド安全でないため、並行の確認は既定のアロケータで行う */
NAOS_SUITE(gfm_concurrency,
    NAOS_ADD_TEST(frozen_dialect_parsers_in_threads),
    NAOS_ADD_TEST(convert_in_threads)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(gfm_dialect),
    NAOS_ADD_SUITE(gfm_resources),
    NAOS_ADD_SUITE(gfm_concurrency)
)
/* clang-format on */
