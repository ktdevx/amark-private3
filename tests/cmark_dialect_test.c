/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * CommonMark 方言プリセットのテスト。方言の生成の空ポインタの拒否、プリセットが 17 の規則を規則の拡張名で
 * 表の順に含み凍結されていないこと、後から自作の拡張を追加できること、規則の拡張名での取り外しによる
 * 部分集合、プリセットと規則の生成関数で同じ規則を並べた方言の解析結果が同一であること、生成の途中の
 * 失敗で作りかけの方言と拡張が残らず出力先が変わらないことを確かめる。簡易パース（amark_cmark_parse）と
 * HTML への簡易変換（amark_cmark_convert_to_html）について、通常のパースとの木の同一性、方言を保持しなくても
 * 文書が使えること、出力先の既存の内容への追記、既定の安全性、空ポインタと長さの検査、失敗時に出力先が
 * 変わらないことを確かめる。
 *
 * parser-core に適用済みの契約（commonmark の設計の Cross-Spec Change Note）に依存する振る舞いの確認:
 * - C1（寿命の義務の限定）: 本ファイルの standard_kind_document_outlives_dialect_and_parser で確かめる。
 * - C2（空行は継続判定と開始判定の後の行の残りがスペースとタブだけの行）: リストの規則のテスト
 *   （タスク 4.7）の `> - a` / `>` / `> - b` が loose になることの確認で確かめる。
 * - C3（インライン対象は 1 つずつ最後まで解析され、対象ごとに get_block のノードが異なる）: インラインの
 *   テスト（タスク 5.2）の内容ごとの記憶の初期化の確認で確かめる。
 */
#include <amark/block_syntax.h>
#include <amark/buffer.h>
#include <amark/cmark.h>
#include <amark/cmark_html.h>
#include <amark/dialect.h>
#include <amark/error.h>
#include <amark/extension.h>
#include <amark/html.h>
#include <amark/memory.h>
#include <amark/node.h>
#include <amark/node_iter.h>
#include <amark/node_kind.h>
#include <amark/parser.h>
#include <amark/slice.h>
#include <amark/syntax.h>

#include <naos/naos.h>

#include "support/test_allocator.h"
#include "support/test_syntax.h"
#include "support/test_tree_dump.h"

#include <stddef.h>
#include <string.h>

/* 文字列リテラル（NUL を含んでよい）とその長さ */
#define LIT(s) (s), (sizeof(s) - 1)

/* プリセットが含む規則の拡張名（表の順） */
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
};

#define TEST_RULE_COUNT (sizeof(test_rule_names) / sizeof(test_rule_names[0]))

/* 失敗時に出力先が変わらないことを確かめるための番兵 */
static char test_sentinel;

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

NAOS_SETUP(install_allocator)
{
    test_allocator_install();
    test_syntax_log_reset();
    test_syntax_state_reset();
}

NAOS_TEARDOWN(restore_default)
{
    /* どのテストも後片付けの後に生存ブロックを残さない */
    NAOS_CHECK_UINT_EQ(test_syntax_state_created(), test_syntax_state_destroyed());
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
    test_allocator_uninstall();
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_allocator_set(NULL));
}

/* ---- 自作の拡張 user_box（どの CommonMark の規則も使わない記号 `%` の行を拡張種別 box のノードにする） ---- */

/* user_box の拡張が宣言した種別 box（user_box_add で設定する） */
static const amark_node_kind_t *user_box_kind;

/* user_box の構文が開いたノードの数 */
static size_t user_box_opened;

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

    user_box_opened++;
    *result = AMARK_BLOCK_START_CONTAINER;

    return amark_block_context_open(ctx, &user_box_syntax, node, NULL);
}

/* 拡張 user_box（種別 box と構文 user_box）を作って dialect に加え、user_box_opened を 0 にする */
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
    user_box_opened = 0;

    err = amark_dialect_add_extension(dialect, ext);
    if (err != AMARK_OK)
    {
        amark_extension_destroy(ext);
    }

    return err;
}

/* ---- 方言の生成（2.1） ---- */

NAOS_TEST(spec_version_matches_header)
{
    const char *version = amark_cmark_spec_version();

    NAOS_REQUIRE_NOT_NULL(version);
    NAOS_CHECK_STR_EQ(AMARK_CMARK_SPEC_VERSION, version);
    NAOS_CHECK_STR_EQ("0.31.2", version);
    NAOS_CHECK_TRUE(amark_cmark_spec_version() == version);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().allocations);
}

NAOS_TEST(dialect_create_rejects_null)
{
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_cmark_dialect_create(NULL));
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().allocations);
}

NAOS_TEST(preset_has_all_rules_unfrozen)
{
    amark_dialect_t *dialect = NULL;
    size_t i;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_dialect_create(&dialect));
    NAOS_REQUIRE_NOT_NULL(dialect);
    NAOS_CHECK_UINT_EQ(17u, amark_dialect_get_extension_count(dialect));
    NAOS_CHECK_UINT_EQ(TEST_RULE_COUNT, amark_dialect_get_extension_count(dialect));
    NAOS_CHECK_FALSE(amark_dialect_is_frozen(dialect));

    /* 各拡張の名前が規則の拡張名そのもので、表の順に並ぶ */
    for (i = 0; i < TEST_RULE_COUNT; i++)
    {
        amark_extension_t *ext = amark_dialect_get_extension_at(dialect, i);

        NAOS_REQUIRE_NOT_NULL(ext);
        NAOS_CHECK_TRUE(test_slice_eq(amark_extension_get_name(ext), test_rule_names[i]));
        NAOS_CHECK_PTR_EQ(ext, amark_dialect_find_extension(dialect, amark_slice_from_cstr(test_rule_names[i])));
        NAOS_CHECK_UINT_EQ(0u, amark_extension_get_kind_count(ext));
    }

    amark_dialect_destroy(dialect);
}

NAOS_TEST(preset_documents_use_implemented_rules)
{
    amark_dialect_t *dialect = NULL;

    /*
     * プリセットの規則（ブロック引用、区切り線、ATX 見出し、Setext 見出し、インデントコード、フェンスコード、
     * HTML ブロック、強調など）がそれぞれの構造を作る。HTML ブロックの中の `*h*` は強調にならない
     */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_dialect_create(&dialect));
    test_expect(dialect, LIT("# a\n\n*b*\n\n> c\n\n***"),
                "(document (heading level=1 (text \"a\")) (paragraph (emphasis (text \"b\"))) "
                "(block_quote (paragraph (text \"c\"))) (thematic_break))");
    test_expect(dialect, LIT("d\n===\n\n    e\n\n```f\ng\n```\n\n<div>\n*h*\n\ni"),
                "(document (heading level=1 (text \"d\")) (code_block \"e\\n\") (code_block info=\"f\" \"g\\n\") "
                "(html_block \"<div>\\n*h*\\n\") (paragraph (text \"i\")))");
    amark_dialect_destroy(dialect);
}

/* ---- 後からの追加（2.3） ---- */

NAOS_TEST(user_extension_can_be_added_to_preset)
{
    amark_dialect_t *dialect = NULL;

    /*
     * 後から自作の拡張 user_box を加える。どの CommonMark の規則も使わない記号 `%` の行は、自作の構文だけが
     * 拡張種別 box のノードとして開く（規則の結果と区別できる）
     */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_dialect_create(&dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, user_box_add(dialect));
    NAOS_CHECK_UINT_EQ(TEST_RULE_COUNT + 1, amark_dialect_get_extension_count(dialect));
    NAOS_CHECK_NOT_NULL(amark_dialect_find_extension(dialect, amark_slice_from_cstr("user_box")));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_dialect_set_priority(dialect, user_box_syntax.name, 15));
    test_expect(dialect, LIT("% a\n> b"),
                "(document (box (paragraph (text \"a\"))) (block_quote (paragraph (text \"b\"))))");
    NAOS_CHECK_UINT_EQ(1u, user_box_opened);
    amark_dialect_destroy(dialect);
}

NAOS_TEST(frozen_preset_rejects_additions)
{
    amark_dialect_t *dialect = NULL;
    amark_extension_t *ext = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_dialect_create(&dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_freeze(dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_emphasis_create(&ext));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_STATE, amark_dialect_add_extension(dialect, ext));
    amark_extension_destroy(ext);
    amark_dialect_destroy(dialect);
}

/* ---- 部分集合（2.2） ---- */

NAOS_TEST(rules_can_be_removed_by_name)
{
    amark_dialect_t *dialect = NULL;
    size_t i;

    /* 外さないプリセットでは <div> の行は HTML ブロックになる（解析で方言が凍結されるため別の方言で確かめる） */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_dialect_create(&dialect));
    test_expect(dialect, LIT("<div>"), "(document (html_block \"<div>\\n\"))");
    amark_dialect_destroy(dialect);

    dialect = NULL;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_dialect_create(&dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK,
                        amark_dialect_remove_extension(dialect, amark_slice_from_cstr(AMARK_SYNTAX_HTML_BLOCK_NAME)));
    NAOS_CHECK_UINT_EQ(TEST_RULE_COUNT - 1, amark_dialect_get_extension_count(dialect));
    NAOS_CHECK_NULL(amark_dialect_find_extension(dialect, amark_slice_from_cstr(AMARK_SYNTAX_HTML_BLOCK_NAME)));

    /* 残りの規則はそのまま残る */
    for (i = 0; i < TEST_RULE_COUNT; i++)
    {
        if (strcmp(test_rule_names[i], AMARK_SYNTAX_HTML_BLOCK_NAME) != 0)
        {
            NAOS_CHECK_NOT_NULL(amark_dialect_find_extension(dialect, amark_slice_from_cstr(test_rule_names[i])));
        }
    }

    /*
     * html_block を外した方言では <div> の行は段落になり、残りの規則（生 HTML）がタグをインラインの生 HTML に
     * する（要件 1.3: 外した構文の記法を残りの構文の規則で解釈する。HTML ブロックのノードはできない）
     */
    test_expect(dialect, LIT("<div>"), "(document (paragraph (html_inline \"<div>\")))");
    amark_dialect_destroy(dialect);

    /* html_inline も外した方言ではタグもテキストになる */
    dialect = NULL;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_dialect_create(&dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK,
                        amark_dialect_remove_extension(dialect, amark_slice_from_cstr(AMARK_SYNTAX_HTML_BLOCK_NAME)));
    NAOS_REQUIRE_INT_EQ(AMARK_OK,
                        amark_dialect_remove_extension(dialect, amark_slice_from_cstr(AMARK_SYNTAX_HTML_INLINE_NAME)));
    test_expect(dialect, LIT("<div>"), "(document (paragraph (text \"<div>\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(all_rules_can_be_removed)
{
    amark_dialect_t *dialect = NULL;
    size_t i;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_dialect_create(&dialect));

    for (i = 0; i < TEST_RULE_COUNT; i++)
    {
        NAOS_CHECK_INT_EQ(AMARK_OK, amark_dialect_remove_extension(dialect, amark_slice_from_cstr(test_rule_names[i])));
    }

    NAOS_CHECK_UINT_EQ(0u, amark_dialect_get_extension_count(dialect));

    /* 取り外した規則は同じ名前の規則を作り直して加え直せる */
    {
        amark_extension_t *ext = NULL;

        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_link_create(&ext));
        NAOS_CHECK_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, ext));
        NAOS_CHECK_UINT_EQ(1u, amark_dialect_get_extension_count(dialect));
    }

    amark_dialect_destroy(dialect);
}

/* ---- 規則の公開 API だけで組み立てた方言との同一性（1.7） ---- */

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
    };
    static const char input[] = "# h\n\n- a\n- b\n\n> q *e* `c` [l](u) <a> &amp; \\* x  \ny\n";
    amark_dialect_t *preset = NULL;
    amark_dialect_t *manual = NULL;
    char *preset_dump;
    char *manual_dump;
    size_t i;

    NAOS_REQUIRE_UINT_EQ(TEST_RULE_COUNT, sizeof(creates) / sizeof(creates[0]));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_dialect_create(&preset));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&manual));

    for (i = 0; i < TEST_RULE_COUNT; i++)
    {
        amark_extension_t *ext = NULL;

        NAOS_REQUIRE_INT_EQ(AMARK_OK, creates[i](&ext));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(manual, ext));
    }

    preset_dump = test_dump(preset, LIT(input));
    manual_dump = test_dump(manual, LIT(input));
    NAOS_CHECK_STR_EQ(manual_dump, preset_dump);
    test_tree_dump_free(preset_dump);
    test_tree_dump_free(manual_dump);
    amark_dialect_destroy(preset);
    amark_dialect_destroy(manual);
}

/* ---- 文書の寿命（parser-core の C1） ---- */

NAOS_TEST(standard_kind_document_outlives_dialect_and_parser)
{
    static const char input[] = "# h\n\n- a\n- b\n\n> q *e* `c` [l](u) <a> &amp; \\* x  \ny\n";
    amark_dialect_t *dialect = NULL;
    amark_parser_t *parser = NULL;
    amark_node_t *doc = NULL;
    amark_node_iter_t iter;
    amark_node_iter_event_t event;
    char *before;
    char *after;
    size_t enters = 0;

    /* プリセットの方言で文書を作り、破棄前のダンプを取る */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_dialect_create(&dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_create(dialect, NULL, &parser));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, LIT(input)));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_finish(parser, &doc));
    NAOS_REQUIRE_NOT_NULL(doc);
    before = test_tree_dump_create(doc);
    NAOS_REQUIRE_NOT_NULL(before);

    /* パーサと方言（とその規則の拡張）を先に破棄する */
    amark_parser_destroy(parser);
    amark_dialect_destroy(dialect);

    /* 文書は標準種別のノードだけからなり、破棄の後も走査できて内容が変わらない */
    amark_node_iter_init(&iter, doc);

    while ((event = amark_node_iter_next(&iter)) != AMARK_NODE_ITER_DONE)
    {
        if (event == AMARK_NODE_ITER_ENTER)
        {
            amark_node_type_t type = amark_node_get_type(amark_node_iter_get_node(&iter));

            NAOS_CHECK_TRUE((type != AMARK_NODE_NONE) && (type != AMARK_NODE_EXTENSION));
            enters++;
        }
    }

    NAOS_CHECK_UINT_GT(enters, 1u);
    after = test_tree_dump_create(doc);
    NAOS_REQUIRE_NOT_NULL(after);
    NAOS_CHECK_STR_EQ(before, after);
    test_tree_dump_free(before);
    test_tree_dump_free(after);

    /* 文書だけを解放すれば生存ブロックは残らない */
    amark_node_destroy(doc);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

/* ---- 途中の失敗（2.4） ---- */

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
        err = amark_cmark_dialect_create(&dialect);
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

    /* 方言の生成と 17 の規則の生成・追加のそれぞれに確保がある */
    NAOS_CHECK_UINT_GT(failed, TEST_RULE_COUNT);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

/* ---- 簡易パース（3.1、3.3〜3.6） ---- */

/* 簡易パースと通常のパースで比べる、全構文を含む入力 */
static const char test_all_syntax_input[] = "# h\n\nd\n===\n\n---\n\n    code\n\n```f\ng\n```\n\n<div>\n*x*\n</div>\n\n"
                                            "[r]: /url \"t\"\n\n- a\n- b\n\n1. c\n\n> q *e* **s** `c` [l](u) [r] "
                                            "![i](/p) <a> <http://x.y> &amp; &#35; \\* x  \ny\n";

NAOS_TEST(quick_parse_rejects_invalid_arguments)
{
    amark_node_t *doc = (amark_node_t *)(void *)&test_sentinel;
    amark_node_t *const sentinel = doc;
    amark_parser_options_t opts;

    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_cmark_parse(LIT("a"), NULL, NULL));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_cmark_parse(NULL, 1, NULL, &doc));
    NAOS_CHECK_PTR_EQ(sentinel, doc);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().allocations);

    /* 不正な解析オプション（深さの上限 0）は parser-core が拒否し、*doc は変わらない */
    amark_parser_options_init(&opts);
    opts.max_nesting_depth = 0;
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_cmark_parse(LIT("a"), &opts, &doc));
    NAOS_CHECK_PTR_EQ(sentinel, doc);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

NAOS_TEST(quick_parse_accepts_empty_input)
{
    amark_node_t *doc = NULL;
    char *dump;

    /* len == 0 なら data は NULL でよく、空の文書になる */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_parse(NULL, 0, NULL, &doc));
    NAOS_REQUIRE_NOT_NULL(doc);
    dump = test_tree_dump_create(doc);
    NAOS_REQUIRE_NOT_NULL(dump);
    NAOS_CHECK_STR_EQ("(document)", dump);
    test_tree_dump_free(dump);
    amark_node_destroy(doc);
}

NAOS_TEST(quick_parse_equals_normal_parse)
{
    amark_parser_options_t opts;
    amark_dialect_t *dialect = NULL;
    amark_node_t *doc = NULL;
    char *quick_dump;
    char *normal_dump;

    /* 簡易パース（既定の解析オプション）と、プリセットの方言での amark_parser_parse の木が同じ（3.6） */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_parse(LIT(test_all_syntax_input), NULL, &doc));
    NAOS_REQUIRE_NOT_NULL(doc);
    quick_dump = test_tree_dump_create(doc);
    NAOS_REQUIRE_NOT_NULL(quick_dump);
    amark_node_destroy(doc);

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_dialect_create(&dialect));
    normal_dump = test_dump(dialect, LIT(test_all_syntax_input));
    amark_dialect_destroy(dialect);

    NAOS_CHECK_STR_EQ(normal_dump, quick_dump);
    test_tree_dump_free(quick_dump);

    /* 解析オプションを渡すと parser-core にそのまま渡る（ブロックの深さの上限 1 で入れ子が平らになる） */
    amark_parser_options_init(&opts);
    opts.max_nesting_depth = 1;
    doc = NULL;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_parse(LIT("> > a"), &opts, &doc));
    NAOS_REQUIRE_NOT_NULL(doc);
    quick_dump = test_tree_dump_create(doc);
    NAOS_REQUIRE_NOT_NULL(quick_dump);
    amark_node_destroy(doc);

    test_tree_dump_free(normal_dump);
    dialect = NULL;
    doc = NULL;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_dialect_create(&dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(dialect, LIT("> > a"), &opts, &doc));
    normal_dump = test_tree_dump_create(doc);
    NAOS_REQUIRE_NOT_NULL(normal_dump);
    amark_node_destroy(doc);
    amark_dialect_destroy(dialect);

    NAOS_CHECK_STR_EQ(normal_dump, quick_dump);
    NAOS_CHECK_STR_NE("(document (block_quote (block_quote (paragraph (text \"a\")))))", quick_dump);
    test_tree_dump_free(quick_dump);
    test_tree_dump_free(normal_dump);
}

NAOS_TEST(quick_parse_document_needs_no_dialect)
{
    amark_node_t *doc = NULL;
    amark_node_iter_t iter;
    amark_node_iter_event_t event;
    size_t enters = 0;
    char *dump;

    /*
     * 簡易パースは方言を破棄してから文書だけを返す（parser-core の C1）。返った文書は標準種別のノードだけで
     * 走査でき、文書だけを解放すれば生存ブロックは残らない（方言と規則の拡張は残っていない）
     */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_parse(LIT(test_all_syntax_input), NULL, &doc));
    NAOS_REQUIRE_NOT_NULL(doc);
    amark_node_iter_init(&iter, doc);

    while ((event = amark_node_iter_next(&iter)) != AMARK_NODE_ITER_DONE)
    {
        if (event == AMARK_NODE_ITER_ENTER)
        {
            amark_node_type_t type = amark_node_get_type(amark_node_iter_get_node(&iter));

            NAOS_CHECK_TRUE((type != AMARK_NODE_NONE) && (type != AMARK_NODE_EXTENSION));
            enters++;
        }
    }

    NAOS_CHECK_UINT_GT(enters, 20u);
    dump = test_tree_dump_create(doc);
    NAOS_REQUIRE_NOT_NULL(dump);
    NAOS_CHECK_STR_EQ(
        "(document (heading level=1 (text \"h\")) (heading level=1 (text \"d\")) (thematic_break) "
        "(code_block \"code\\n\") (code_block info=\"f\" \"g\\n\") (html_block \"<div>\\n*x*\\n</div>\\n\") "
        "(list bullet tight (item (paragraph (text \"a\"))) (item (paragraph (text \"b\")))) "
        "(list ordered start=1 tight (item (paragraph (text \"c\")))) "
        "(block_quote (paragraph (text \"q \") (emphasis (text \"e\")) (text \" \") (strong (text \"s\")) "
        "(text \" \") (code \"c\") (text \" \") (link url=\"u\" (text \"l\")) (text \" \") "
        "(link url=\"/url\" title=\"t\" (text \"r\")) (text \" \") (image url=\"/p\" (text \"i\")) (text \" \") "
        "(html_inline \"<a>\") (text \" \") (link url=\"http://x.y\" (text \"http://x.y\")) "
        "(text \" & # * x\") (line_break) (text \"y\"))))",
        dump);
    test_tree_dump_free(dump);
    amark_node_destroy(doc);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

NAOS_TEST(quick_parse_failure_leaves_output_unchanged)
{
    size_t successes;
    size_t failed = 0;

    /* 確保の n 回目の失敗を順に注入し、成功するまで続ける */
    for (successes = 0;; successes++)
    {
        amark_node_t *doc = (amark_node_t *)(void *)&test_sentinel;
        amark_node_t *const sentinel = doc;
        amark_error_t err;

        test_allocator_fail_after(successes);
        err = amark_cmark_parse(LIT(test_all_syntax_input), NULL, &doc);
        test_allocator_never_fail();

        if (err == AMARK_OK)
        {
            NAOS_REQUIRE_NOT_NULL(doc);
            NAOS_CHECK_TRUE(doc != sentinel);
            amark_node_destroy(doc);
            break;
        }

        NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, err);
        NAOS_CHECK_PTR_EQ(sentinel, doc);
        NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
        failed++;
    }

    /* 方言の生成と解析のそれぞれに確保がある */
    NAOS_CHECK_UINT_GT(failed, TEST_RULE_COUNT);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

/* ---- HTML への簡易変換（3.2〜3.5） ---- */

/* 簡易変換で data を変換した結果を、既存の内容 prefix の後ろに追記した out の内容と比べる */
static void test_expect_html(const char *data, size_t len, const amark_html_options_t *html_opts, const char *prefix,
                             const char *expected)
{
    amark_buffer_t out;

    amark_buffer_init(&out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&out, prefix));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_convert_to_html(data, len, NULL, html_opts, &out));
    NAOS_REQUIRE_NOT_NULL(out.data);
    NAOS_CHECK_UINT_EQ(strlen(expected), out.len);
    NAOS_CHECK_STR_EQ(expected, out.data);
    amark_buffer_deinit(&out);
}

NAOS_TEST(convert_appends_to_existing_content)
{
    /* 既存の内容の後ろに追記する */
    test_expect_html(LIT("# a\n\n*b* `c`\n"), NULL, "pre:", "pre:<h1>a</h1>\n<p><em>b</em> <code>c</code></p>\n");

    /* 空の出力先と空の入力 */
    test_expect_html(LIT("- x\n- y\n"), NULL, "", "<ul>\n<li>x</li>\n<li>y</li>\n</ul>\n");
    test_expect_html(NULL, 0, NULL, "keep", "keep");
}

NAOS_TEST(convert_equals_parse_and_render)
{
    amark_html_options_t html_opts;
    amark_node_t *doc = NULL;
    amark_buffer_t expected;
    amark_buffer_t out;

    /* 簡易パースの文書を amark_html_render で描画した結果と同じ（設定を明示した場合も同じ設定が渡る） */
    amark_html_options_init(&html_opts);
    html_opts.allow_raw_html = true;
    html_opts.softbreak = AMARK_HTML_SOFTBREAK_HARDBREAK;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_parse(LIT(test_all_syntax_input), NULL, &doc));
    amark_buffer_init(&expected);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_render(doc, &html_opts, &expected));
    amark_node_destroy(doc);

    amark_buffer_init(&out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_convert_to_html(LIT(test_all_syntax_input), NULL, &html_opts, &out));
    NAOS_REQUIRE_NOT_NULL(out.data);
    NAOS_REQUIRE_NOT_NULL(expected.data);
    NAOS_CHECK_STR_EQ(expected.data, out.data);
    NAOS_CHECK_NOT_NULL(strstr(out.data, "<div>\n*x*\n</div>\n"));
    NAOS_CHECK_NOT_NULL(strstr(out.data, "<br />\n"));
    amark_buffer_deinit(&out);
    amark_buffer_deinit(&expected);
}

NAOS_TEST(convert_defaults_are_safe)
{
    static const char input[] = "<div>x</div>\n\n<b>i</b> [l](javascript:alert(1)) ![m](vbscript:x)\n";
    amark_html_options_t html_opts;

    /* 既定（html_opts が NULL）では生 HTML を出さず、危険な URL の href / src を空にする（3.3） */
    test_expect_html(LIT(input), NULL, "",
                     "<!-- raw HTML omitted -->\n<p><!-- raw HTML omitted -->i<!-- raw HTML omitted --> "
                     "<a href=\"\">l</a> <img src=\"\" alt=\"m\" /></p>\n");

    /* 明示的に許可したときだけ出力する */
    amark_html_options_init(&html_opts);
    html_opts.allow_raw_html = true;
    html_opts.allow_dangerous_urls = true;
    test_expect_html(LIT(input), &html_opts, "",
                     "<div>x</div>\n<p><b>i</b> <a href=\"javascript:alert(1)\">l</a> "
                     "<img src=\"vbscript:x\" alt=\"m\" /></p>\n");
}

NAOS_TEST(convert_rejects_invalid_arguments)
{
    amark_parser_options_t parse_opts;
    amark_html_options_t html_opts;
    amark_buffer_t out;
    size_t live_before;

    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_cmark_convert_to_html(LIT("a"), NULL, NULL, NULL));

    amark_buffer_init(&out);
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_cmark_convert_to_html(NULL, 1, NULL, NULL, &out));
    NAOS_CHECK_UINT_EQ(0u, out.len);
    NAOS_CHECK_NULL(out.data);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().allocations);

    /* 既存の内容がある出力先は、不正な設定でも変わらない */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&out, "keep"));
    live_before = test_allocator_stats().live;
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_cmark_convert_to_html(NULL, 1, NULL, NULL, &out));
    NAOS_CHECK_UINT_EQ(4u, out.len);
    NAOS_CHECK_STR_EQ("keep", out.data);

    /* 不正な HTML の設定（未定義の softbreak）は html-renderer が拒否する */
    amark_html_options_init(&html_opts);
    html_opts.softbreak = (amark_html_softbreak_t)99;
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_cmark_convert_to_html(LIT("a\nb"), NULL, &html_opts, &out));
    NAOS_CHECK_UINT_EQ(4u, out.len);
    NAOS_CHECK_STR_EQ("keep", out.data);

    /* 不正な解析オプションは parser-core が拒否する */
    amark_parser_options_init(&parse_opts);
    parse_opts.max_bracket_depth = 0;
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_cmark_convert_to_html(LIT("a"), &parse_opts, NULL, &out));
    NAOS_CHECK_UINT_EQ(4u, out.len);
    NAOS_CHECK_STR_EQ("keep", out.data);

    /* 失敗した呼び出しは確保したものを残さない */
    NAOS_CHECK_UINT_EQ(live_before, test_allocator_stats().live);
    amark_buffer_deinit(&out);
}

NAOS_TEST(convert_failure_restores_output)
{
    size_t successes;
    size_t failed = 0;

    /* 確保の n 回目の失敗を順に注入し、成功するまで続ける。出力先には既存の内容がある */
    for (successes = 0;; successes++)
    {
        amark_buffer_t out;
        amark_error_t err;
        size_t live_before;

        amark_buffer_init(&out);
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&out, "pre:"));
        live_before = test_allocator_stats().live;

        test_allocator_fail_after(successes);
        err = amark_cmark_convert_to_html(LIT(test_all_syntax_input), NULL, NULL, &out);
        test_allocator_never_fail();

        if (err == AMARK_OK)
        {
            NAOS_REQUIRE_NOT_NULL(out.data);
            NAOS_CHECK_UINT_GT(out.len, 4u);
            NAOS_CHECK_INT_EQ(0, memcmp(out.data, "pre:<h1>h</h1>\n", 15));
            amark_buffer_deinit(&out);
            break;
        }

        /* 出力先は呼び出し前の内容に戻り、出力先のブロックのほかに生存ブロックは残らない */
        NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, err);
        NAOS_CHECK_UINT_EQ(4u, out.len);
        NAOS_REQUIRE_NOT_NULL(out.data);
        NAOS_CHECK_STR_EQ("pre:", out.data);
        NAOS_CHECK_UINT_EQ(live_before, test_allocator_stats().live);
        amark_buffer_deinit(&out);
        NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
        failed++;
    }

    /* 方言の生成、解析、描画のそれぞれに確保がある */
    NAOS_CHECK_UINT_GT(failed, TEST_RULE_COUNT);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

/* clang-format off */
NAOS_SUITE(dialect,
    NAOS_SET_SETUP(install_allocator),
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(spec_version_matches_header),
    NAOS_ADD_TEST(dialect_create_rejects_null),
    NAOS_ADD_TEST(preset_has_all_rules_unfrozen),
    NAOS_ADD_TEST(preset_documents_use_implemented_rules),
    NAOS_ADD_TEST(user_extension_can_be_added_to_preset),
    NAOS_ADD_TEST(frozen_preset_rejects_additions),
    NAOS_ADD_TEST(rules_can_be_removed_by_name),
    NAOS_ADD_TEST(all_rules_can_be_removed),
    NAOS_ADD_TEST(preset_equals_dialect_built_from_rules),
    NAOS_ADD_TEST(standard_kind_document_outlives_dialect_and_parser),
    NAOS_ADD_TEST(dialect_create_failure_releases_everything),
    NAOS_ADD_TEST(quick_parse_rejects_invalid_arguments),
    NAOS_ADD_TEST(quick_parse_accepts_empty_input),
    NAOS_ADD_TEST(quick_parse_equals_normal_parse),
    NAOS_ADD_TEST(quick_parse_document_needs_no_dialect),
    NAOS_ADD_TEST(quick_parse_failure_leaves_output_unchanged),
    NAOS_ADD_TEST(convert_appends_to_existing_content),
    NAOS_ADD_TEST(convert_equals_parse_and_render),
    NAOS_ADD_TEST(convert_defaults_are_safe),
    NAOS_ADD_TEST(convert_rejects_invalid_arguments),
    NAOS_ADD_TEST(convert_failure_restores_output)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(dialect)
)
/* clang-format on */
