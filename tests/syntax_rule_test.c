/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 規則のテスト。17 規則それぞれの生成関数について、生成と拡張名（AMARK_SYNTAX_<RULE>_NAME と一致し、
 * 方言の接頭辞を含まない）、出力先の空ポインタの拒否、ノード種別を宣言しないことを確かめる。
 * さらに、規則の生成関数だけで組み立てた方言に自作の拡張を混在させ、amark_dialect_set_priority で
 * 規則と自作の拡張の部品の優先順位を変更できること、その方言で解析した文書が標準種別のノードだけから
 * なることを確かめる。
 */
#include <amark/block_syntax.h>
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

#include <naos/naos.h>

#include "support/test_allocator.h"
#include "support/test_syntax.h"
#include "support/test_tree_dump.h"

#include <stddef.h>
#include <string.h>

/*
 * 規則の生成関数を呼ぶだけのファイル内の関数。動的構成の MSVC では dllimport の関数のアドレスが定数でないため
 * （C4232）、静的な表には公開関数ではなくこれらのアドレスを置く
 */
static amark_error_t test_rule_atx_heading_create(amark_extension_t **ext)
{
    return amark_syntax_atx_heading_create(ext);
}

static amark_error_t test_rule_autolink_create(amark_extension_t **ext)
{
    return amark_syntax_autolink_create(ext);
}

static amark_error_t test_rule_backslash_escape_create(amark_extension_t **ext)
{
    return amark_syntax_backslash_escape_create(ext);
}

static amark_error_t test_rule_block_quote_create(amark_extension_t **ext)
{
    return amark_syntax_block_quote_create(ext);
}

static amark_error_t test_rule_code_span_create(amark_extension_t **ext)
{
    return amark_syntax_code_span_create(ext);
}

static amark_error_t test_rule_emphasis_create(amark_extension_t **ext)
{
    return amark_syntax_emphasis_create(ext);
}

static amark_error_t test_rule_entity_create(amark_extension_t **ext)
{
    return amark_syntax_entity_create(ext);
}

static amark_error_t test_rule_fenced_code_create(amark_extension_t **ext)
{
    return amark_syntax_fenced_code_create(ext);
}

static amark_error_t test_rule_html_block_create(amark_extension_t **ext)
{
    return amark_syntax_html_block_create(ext);
}

static amark_error_t test_rule_html_inline_create(amark_extension_t **ext)
{
    return amark_syntax_html_inline_create(ext);
}

static amark_error_t test_rule_indented_code_create(amark_extension_t **ext)
{
    return amark_syntax_indented_code_create(ext);
}

static amark_error_t test_rule_line_break_create(amark_extension_t **ext)
{
    return amark_syntax_line_break_create(ext);
}

static amark_error_t test_rule_link_create(amark_extension_t **ext)
{
    return amark_syntax_link_create(ext);
}

static amark_error_t test_rule_link_reference_definition_create(amark_extension_t **ext)
{
    return amark_syntax_link_reference_definition_create(ext);
}

static amark_error_t test_rule_list_create(amark_extension_t **ext)
{
    return amark_syntax_list_create(ext);
}

static amark_error_t test_rule_setext_heading_create(amark_extension_t **ext)
{
    return amark_syntax_setext_heading_create(ext);
}

static amark_error_t test_rule_thematic_break_create(amark_extension_t **ext)
{
    return amark_syntax_thematic_break_create(ext);
}

/* 文字列リテラル（NUL を含んでよい）とその長さ */
#define LIT(s) (s), (sizeof(s) - 1)

/* ---- 規則の一覧 ---- */

typedef amark_error_t (*test_rule_create_fn_t)(amark_extension_t **ext);

typedef struct test_rule
{
    test_rule_create_fn_t create;
    const char *name;      /* 拡張名の定数 */
    const char *part_name; /* 優先順位の変更に使う部品名（構文・処理器の名前） */
} test_rule_t;

static const test_rule_t test_rules[] = {
    {test_rule_thematic_break_create, AMARK_SYNTAX_THEMATIC_BREAK_NAME, "thematic_break"},
    {test_rule_atx_heading_create, AMARK_SYNTAX_ATX_HEADING_NAME, "atx_heading"},
    {test_rule_setext_heading_create, AMARK_SYNTAX_SETEXT_HEADING_NAME, "setext_heading"},
    {test_rule_indented_code_create, AMARK_SYNTAX_INDENTED_CODE_NAME, "indented_code"},
    {test_rule_fenced_code_create, AMARK_SYNTAX_FENCED_CODE_NAME, "fenced_code"},
    {test_rule_html_block_create, AMARK_SYNTAX_HTML_BLOCK_NAME, "html_block"},
    {test_rule_link_reference_definition_create, AMARK_SYNTAX_LINK_REFERENCE_DEFINITION_NAME,
     "link_reference_definition"},
    {test_rule_block_quote_create, AMARK_SYNTAX_BLOCK_QUOTE_NAME, "block_quote"},
    {test_rule_list_create, AMARK_SYNTAX_LIST_NAME, "list_item"},
    {test_rule_backslash_escape_create, AMARK_SYNTAX_BACKSLASH_ESCAPE_NAME, "backslash_escape"},
    {test_rule_entity_create, AMARK_SYNTAX_ENTITY_NAME, "entity"},
    {test_rule_code_span_create, AMARK_SYNTAX_CODE_SPAN_NAME, "code_span"},
    {test_rule_emphasis_create, AMARK_SYNTAX_EMPHASIS_NAME, "emphasis"},
    {test_rule_link_create, AMARK_SYNTAX_LINK_NAME, "link"},
    {test_rule_autolink_create, AMARK_SYNTAX_AUTOLINK_NAME, "autolink"},
    {test_rule_html_inline_create, AMARK_SYNTAX_HTML_INLINE_NAME, "html_inline"},
    {test_rule_line_break_create, AMARK_SYNTAX_LINE_BREAK_NAME, "line_break"},
};

#define TEST_RULE_COUNT (sizeof(test_rules) / sizeof(test_rules[0]))

/* ---- 補助 ---- */

/* slice が NUL 終端の文字列 s と等しいか */
static bool test_slice_eq(amark_slice_t slice, const char *s)
{
    size_t len = strlen(s);

    return (slice.len == len) && ((len == 0) || (memcmp(slice.data, s, len) == 0));
}

/* 規則の生成関数だけで 17 規則をすべて含む方言を作る */
static amark_dialect_t *test_rule_dialect(void)
{
    amark_dialect_t *dialect = NULL;
    size_t i;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));

    for (i = 0; i < TEST_RULE_COUNT; i++)
    {
        amark_extension_t *ext = NULL;

        NAOS_REQUIRE_INT_EQ(AMARK_OK, test_rules[i].create(&ext));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, ext));
    }

    return dialect;
}

/* 文書の全ノードが標準種別であることを確かめる */
static void test_expect_standard_kinds(amark_node_t *doc)
{
    amark_node_iter_t iter;
    amark_node_iter_event_t event;
    size_t visited = 0;

    amark_node_iter_init(&iter, doc);

    while ((event = amark_node_iter_next(&iter)) != AMARK_NODE_ITER_DONE)
    {
        if (event == AMARK_NODE_ITER_ENTER)
        {
            amark_node_type_t type = amark_node_kind_get_type(amark_node_get_kind(amark_node_iter_get_node(&iter)));

            NAOS_CHECK_INT_NE(AMARK_NODE_EXTENSION, type);
            NAOS_CHECK_INT_NE(AMARK_NODE_NONE, type);
            visited++;
        }
    }

    NAOS_CHECK_UINT_NE(0u, visited);
}

/*
 * dialect で data を解析した文書のダンプが expected と一致することを確かめる。standard_only が真なら全ノードが
 * 標準種別であることも確かめる
 */
static void test_expect_dump(amark_dialect_t *dialect, const char *data, size_t len, const char *expected,
                             bool standard_only)
{
    amark_node_t *doc = NULL;
    char *dump;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(dialect, data, len, NULL, &doc));
    NAOS_REQUIRE_NOT_NULL(doc);
    dump = test_tree_dump_create(doc);
    NAOS_REQUIRE_NOT_NULL(dump);
    NAOS_CHECK_STR_EQ(expected, dump);
    test_tree_dump_free(dump);
    if (standard_only)
    {
        test_expect_standard_kinds(doc);
    }
    amark_node_destroy(doc);
}

/* dialect で data を解析した文書のダンプが expected と一致し、全ノードが標準種別であることを確かめる */
static void test_expect(amark_dialect_t *dialect, const char *data, size_t len, const char *expected)
{
    test_expect_dump(dialect, data, len, expected, true);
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

/* ---- 生成と名前（1.1、1.5） ---- */

NAOS_TEST(each_rule_creates_an_extension_with_its_name)
{
    size_t i;

    for (i = 0; i < TEST_RULE_COUNT; i++)
    {
        amark_extension_t *ext = NULL;
        amark_slice_t name;

        NAOS_REQUIRE_INT_EQ(AMARK_OK, test_rules[i].create(&ext));
        NAOS_REQUIRE_NOT_NULL(ext);
        name = amark_extension_get_name(ext);
        NAOS_CHECK_TRUE(test_slice_eq(name, test_rules[i].name));
        amark_extension_destroy(ext);
    }
}

NAOS_TEST(rule_names_have_no_dialect_prefix)
{
    size_t i;

    for (i = 0; i < TEST_RULE_COUNT; i++)
    {
        const char *name = test_rules[i].name;

        NAOS_CHECK_INT_NE(0, strncmp(name, "cmark", 5));
        NAOS_CHECK_INT_NE(0, strncmp(name, "commonmark", 10));
        NAOS_CHECK_INT_NE(0, strncmp(name, "gfm", 3));
        NAOS_CHECK_NULL(strchr(name, '.'));
        NAOS_CHECK_NULL(strchr(name, ':'));
    }

    NAOS_CHECK_STR_EQ("emphasis", AMARK_SYNTAX_EMPHASIS_NAME);
    NAOS_CHECK_STR_EQ("html_block", AMARK_SYNTAX_HTML_BLOCK_NAME);
}

NAOS_TEST(rule_names_are_distinct)
{
    size_t i;
    size_t j;

    for (i = 0; i < TEST_RULE_COUNT; i++)
    {
        for (j = i + 1; j < TEST_RULE_COUNT; j++)
        {
            NAOS_CHECK_INT_NE(0, strcmp(test_rules[i].name, test_rules[j].name));
        }
    }
}

/* ---- 空ポインタの拒否（1.2） ---- */

NAOS_TEST(each_rule_rejects_null_output)
{
    size_t i;

    for (i = 0; i < TEST_RULE_COUNT; i++)
    {
        NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, test_rules[i].create(NULL));
    }

    /* 何も確保していない */
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().allocations);
}

/* ---- ノード種別（1.4） ---- */

NAOS_TEST(rules_declare_no_node_kinds)
{
    size_t i;

    for (i = 0; i < TEST_RULE_COUNT; i++)
    {
        amark_extension_t *ext = NULL;

        NAOS_REQUIRE_INT_EQ(AMARK_OK, test_rules[i].create(&ext));
        NAOS_CHECK_UINT_EQ(0u, amark_extension_get_kind_count(ext));
        NAOS_CHECK_NULL(amark_extension_get_kind_at(ext, 0));
        amark_extension_destroy(ext);
    }
}

NAOS_TEST(rule_dialect_documents_have_only_standard_kinds)
{
    amark_dialect_t *dialect = test_rule_dialect();

    NAOS_CHECK_UINT_EQ(TEST_RULE_COUNT, amark_dialect_get_extension_count(dialect));
    test_expect(dialect, LIT("a\n\nb"), "(document (paragraph (text \"a\")) (paragraph (text \"b\")))");
    amark_dialect_destroy(dialect);
}

/* ---- 自作の拡張との混在と優先順位の変更（1.6） ---- */

NAOS_TEST(rules_mix_with_user_extension)
{
    amark_dialect_t *dialect = test_rule_dialect();

    /*
     * 自作の拡張 user_box を規則と同じ方言に加える。どの規則も使わない記号 `%` の行は自作の構文だけが拡張種別
     * box のノードとして開き、続く `>` の行は規則のブロック引用が開く
     */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, user_box_add(dialect));
    NAOS_CHECK_UINT_EQ(TEST_RULE_COUNT + 1, amark_dialect_get_extension_count(dialect));
    NAOS_CHECK_NOT_NULL(amark_dialect_find_extension(dialect, amark_slice_from_cstr("user_box")));

    test_expect_dump(dialect, LIT("% a\n> b"),
                     "(document (box (paragraph (text \"a\"))) (block_quote (paragraph (text \"b\"))))", false);
    NAOS_CHECK_UINT_EQ(1u, user_box_opened);
    amark_dialect_destroy(dialect);
}

/*
 * 規則の方言に自作の引用（TEST_BLOCK_QUOTE、部品名 "quote"）を加え、規則の部品をすべて優先順位 5（list は 75）に、
 * 自作の引用を user_priority に、規則の block_quote を quote_priority にして "> a\n\nb" を解析する。テスト補助の
 * 構文のコールバックの呼び出し回数を返す（自作の引用が行を扱えば開始と継続の 2、規則が先に扱えば 0）
 */
static size_t test_quote_priority_callbacks(int user_priority, int quote_priority)
{
    amark_dialect_t *dialect = test_rule_dialect();
    const amark_block_syntax_t *quote[1];
    size_t i;

    quote[0] = test_syntax_block(TEST_BLOCK_QUOTE);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, test_syntax_add_extension(dialect, "user_quote", quote, 1));
    NAOS_CHECK_UINT_EQ(TEST_RULE_COUNT + 1, amark_dialect_get_extension_count(dialect));
    NAOS_CHECK_NOT_NULL(amark_dialect_find_extension(dialect, amark_slice_from_cstr("user_quote")));

    /* 規則の部品は部品名で指定でき、自作の構文を規則の間に挟める */
    for (i = 0; i < TEST_RULE_COUNT; i++)
    {
        NAOS_CHECK_INT_EQ(AMARK_OK,
                          amark_dialect_set_priority(dialect, amark_slice_from_cstr(test_rules[i].part_name), 5));
    }

    NAOS_CHECK_INT_EQ(AMARK_OK, amark_dialect_set_priority(dialect, amark_slice_from_cstr("list"), 75));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_dialect_set_priority(dialect, quote[0]->name, user_priority));
    NAOS_CHECK_INT_EQ(AMARK_OK,
                      amark_dialect_set_priority(dialect, amark_slice_from_cstr("block_quote"), quote_priority));

    /* 部品名ではない名前は拒否される */
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_dialect_set_priority(dialect, amark_slice_from_cstr("no_such_part"), 1));

    test_syntax_log_reset();
    test_expect(dialect, LIT("> a\n\nb"), "(document (block_quote (paragraph (text \"a\"))) (paragraph (text \"b\")))");
    amark_dialect_destroy(dialect);

    return test_syntax_callback_count();
}

NAOS_TEST(rule_and_user_priorities_can_be_changed)
{
    /*
     * 自作の引用を規則の block_quote より先にすると、自作の引用が `>` の行で引用を開き、空行でその継続判定が
     * 呼ばれる（開始と継続の 2 回。自作の引用が開かなければ開始の 1 回だけになる）
     */
    NAOS_CHECK_UINT_EQ(2u, test_quote_priority_callbacks(1, 15));

    /* 優先順位を逆にすると規則が先に扱い、自作の引用は呼ばれない */
    NAOS_CHECK_UINT_EQ(0u, test_quote_priority_callbacks(15, 1));
}

NAOS_TEST(rule_extensions_cannot_be_added_twice)
{
    amark_dialect_t *dialect = test_rule_dialect();
    amark_extension_t *ext = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_emphasis_create(&ext));
    NAOS_CHECK_INT_NE(AMARK_OK, amark_dialect_add_extension(dialect, ext));
    NAOS_CHECK_UINT_EQ(TEST_RULE_COUNT, amark_dialect_get_extension_count(dialect));
    amark_extension_destroy(ext);
    amark_dialect_destroy(dialect);
}

/* clang-format off */
NAOS_SUITE(rule,
    NAOS_SET_SETUP(install_allocator),
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(each_rule_creates_an_extension_with_its_name),
    NAOS_ADD_TEST(rule_names_have_no_dialect_prefix),
    NAOS_ADD_TEST(rule_names_are_distinct),
    NAOS_ADD_TEST(each_rule_rejects_null_output),
    NAOS_ADD_TEST(rules_declare_no_node_kinds),
    NAOS_ADD_TEST(rule_dialect_documents_have_only_standard_kinds),
    NAOS_ADD_TEST(rules_mix_with_user_extension),
    NAOS_ADD_TEST(rule_and_user_priorities_can_be_changed),
    NAOS_ADD_TEST(rule_extensions_cannot_be_added_twice)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(rule)
)
/* clang-format on */
