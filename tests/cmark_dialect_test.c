/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * CommonMark 方言プリセットのテスト。方言の生成の空ポインタの拒否、プリセットが 17 の規則を規則の拡張名で
 * 表の順に含み凍結されていないこと、後から自作の拡張を追加できること、規則の拡張名での取り外しによる
 * 部分集合、プリセットと規則の生成関数で同じ規則を並べた方言の解析結果が同一であること、生成の途中の
 * 失敗で作りかけの方言と拡張が残らず出力先が変わらないことを確かめる。
 *
 * parser-core に適用済みの契約（commonmark の設計の Cross-Spec Change Note）に依存する振る舞いの確認:
 * - C1（寿命の義務の限定）: 本ファイルの standard_kind_document_outlives_dialect_and_parser で確かめる。
 * - C2（空行は継続判定と開始判定の後の行の残りがスペースとタブだけの行）: リストの規則のテスト
 *   （タスク 4.7）の `> - a` / `>` / `> - b` が loose になることの確認で確かめる。
 * - C3（インライン対象は 1 つずつ最後まで解析され、対象ごとに get_block のノードが異なる）: インラインの
 *   テスト（タスク 5.2）の内容ごとの記憶の初期化の確認で確かめる。
 */
#include <amark/cmark.h>
#include <amark/dialect.h>
#include <amark/error.h>
#include <amark/extension.h>
#include <amark/memory.h>
#include <amark/node.h>
#include <amark/node_iter.h>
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

/* ---- 方言の生成（2.1） ---- */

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

NAOS_TEST(preset_documents_are_paragraphs_and_text)
{
    amark_dialect_t *dialect = NULL;

    /* 規則の骨組みはまだ何も開かず何も処理しないため、段落とテキストだけになる */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_dialect_create(&dialect));
    test_expect(dialect, LIT("# a\n\n*b*\n\n> c"),
                "(document (paragraph (text \"# a\")) (paragraph (text \"*b*\")) (paragraph (text \"> c\")))");
    amark_dialect_destroy(dialect);
}

/* ---- 後からの追加（2.3） ---- */

NAOS_TEST(user_extension_can_be_added_to_preset)
{
    amark_dialect_t *dialect = NULL;
    const amark_block_syntax_t *quote[1];

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_dialect_create(&dialect));
    quote[0] = test_syntax_block(TEST_BLOCK_QUOTE);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, test_syntax_add_extension(dialect, "user_quote", quote, 1));
    NAOS_CHECK_UINT_EQ(TEST_RULE_COUNT + 1, amark_dialect_get_extension_count(dialect));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_dialect_set_priority(dialect, quote[0]->name, 15));
    test_expect(dialect, LIT("> a"), "(document (block_quote (paragraph (text \"a\"))))");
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

    /* html_block を外した方言では <div> の行は段落になる */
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
    static amark_error_t (*const creates[])(amark_extension_t **ext) = {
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

/* clang-format off */
NAOS_SUITE(dialect,
    NAOS_SET_SETUP(install_allocator),
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(dialect_create_rejects_null),
    NAOS_ADD_TEST(preset_has_all_rules_unfrozen),
    NAOS_ADD_TEST(preset_documents_are_paragraphs_and_text),
    NAOS_ADD_TEST(user_extension_can_be_added_to_preset),
    NAOS_ADD_TEST(frozen_preset_rejects_additions),
    NAOS_ADD_TEST(rules_can_be_removed_by_name),
    NAOS_ADD_TEST(all_rules_can_be_removed),
    NAOS_ADD_TEST(preset_equals_dialect_built_from_rules),
    NAOS_ADD_TEST(standard_kind_document_outlives_dialect_and_parser),
    NAOS_ADD_TEST(dialect_create_failure_releases_everything)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(dialect)
)
/* clang-format on */
