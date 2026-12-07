/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 取り消し線の規則（src/syntax/syntax_strikethrough.c）のテスト。公開 API だけを呼ぶ。確かめること:
 * - 生成関数（要件 1.1、1.2、1.3、5.7）: 拡張名、1 つのノード種別 strikethrough（INLINE、INLINES）、NULL の出力先と
 *   確保の失敗で不正な引数・確保の失敗のエラーになり出力先が変わらないこと、方言に追加して種別を名前で引けること、
 *   API で取り消し線のノードを作って段落に挿入できること
 * - インライン構文（要件 1.4、5.1〜5.6、10.9）: 取り消し線だけを足した CommonMark 方言で解析した木で、GFM 仕様の
 *   strikethrough の 2 例、長さが 2 でない並び（`~a~`、`~~~a~~~` など）がテキストのままであること、flanking による
 *   開閉（`~~ a ~~`、単語の中）、強調・リンクとの入れ子、コードスパン・オートリンク・生 HTML の中の `~~`、段落を
 *   またぐ `~~`、行頭の `~~~` のフェンス。どの入力も 1 バイトずつ供給して同じ木になり、取り消し線を外した方言
 *   （CommonMark 方言そのもの）では取り消し線を含まないこと
 */
#include <amark/buffer.h>
#include <amark/cmark.h>
#include <amark/dialect.h>
#include <amark/error.h>
#include <amark/extension.h>
#include <amark/memory.h>
#include <amark/node.h>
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

    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_syntax_strikethrough_create(NULL));

    test_allocator_fail_after(0);
    NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, amark_syntax_strikethrough_create(&ext));
    test_allocator_never_fail();
    NAOS_CHECK_TRUE(ext == (amark_extension_t *)&ext);
}

NAOS_TEST(create_defines_inline_kind)
{
    amark_extension_t *ext = NULL;
    const amark_node_kind_t *kind;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_strikethrough_create(&ext));
    NAOS_CHECK_TRUE(amark_slice_equal(SLICE(AMARK_SYNTAX_STRIKETHROUGH_NAME), amark_extension_get_name(ext)));
    NAOS_CHECK_UINT_EQ(1u, amark_extension_get_kind_count(ext));

    kind = amark_extension_find_kind(ext, SLICE(AMARK_SYNTAX_STRIKETHROUGH_KIND_NAME));
    NAOS_REQUIRE_NOT_NULL(kind);
    NAOS_CHECK_INT_EQ(AMARK_NODE_EXTENSION, amark_node_kind_get_type(kind));
    NAOS_CHECK_INT_EQ(AMARK_NODE_CATEGORY_INLINE, amark_node_kind_get_category(kind));
    NAOS_CHECK_INT_EQ(AMARK_NODE_CONTENT_INLINES, amark_node_kind_get_content(kind));

    /* 段落とインラインの入れ物に置け、インラインを子に取り、ブロックは子に取らない */
    NAOS_CHECK_TRUE(amark_node_kind_can_contain(amark_node_kind_get_standard(AMARK_NODE_PARAGRAPH), kind));
    NAOS_CHECK_TRUE(amark_node_kind_can_contain(amark_node_kind_get_standard(AMARK_NODE_EMPHASIS), kind));
    NAOS_CHECK_FALSE(amark_node_kind_can_contain(amark_node_kind_get_standard(AMARK_NODE_DOCUMENT), kind));
    NAOS_CHECK_TRUE(amark_node_kind_can_contain(kind, amark_node_kind_get_standard(AMARK_NODE_TEXT)));
    NAOS_CHECK_TRUE(amark_node_kind_can_contain(kind, kind));
    NAOS_CHECK_FALSE(amark_node_kind_can_contain(kind, amark_node_kind_get_standard(AMARK_NODE_PARAGRAPH)));

    amark_extension_destroy(ext);
}

NAOS_TEST(kind_is_found_through_dialect)
{
    amark_extension_t *ext = NULL;
    amark_dialect_t *dialect = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_strikethrough_create(&ext));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_dialect_create(&dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, ext));

    NAOS_CHECK_TRUE(amark_dialect_find_kind(dialect, SLICE(AMARK_SYNTAX_STRIKETHROUGH_KIND_NAME)) ==
                    amark_extension_find_kind(ext, SLICE(AMARK_SYNTAX_STRIKETHROUGH_KIND_NAME)));

    /* 拡張名で方言から外せる */
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_dialect_remove_extension(dialect, SLICE(AMARK_SYNTAX_STRIKETHROUGH_NAME)));
    NAOS_CHECK_NULL(amark_dialect_find_kind(dialect, SLICE(AMARK_SYNTAX_STRIKETHROUGH_KIND_NAME)));

    amark_dialect_destroy(dialect);
}

NAOS_TEST(node_is_inserted_into_paragraph_through_api)
{
    amark_extension_t *ext = NULL;
    amark_node_t *doc = NULL;
    amark_node_t *paragraph = NULL;
    amark_node_t *strike = NULL;
    amark_node_t *text = NULL;
    amark_node_t *block = NULL;
    char *dump;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_strikethrough_create(&ext));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create(AMARK_NODE_DOCUMENT, &doc));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create(AMARK_NODE_PARAGRAPH, &paragraph));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_append_child(doc, paragraph));
    NAOS_REQUIRE_INT_EQ(AMARK_OK,
                        amark_node_create_with_kind(
                            amark_extension_find_kind(ext, SLICE(AMARK_SYNTAX_STRIKETHROUGH_KIND_NAME)), &strike));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_append_child(paragraph, strike));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create(AMARK_NODE_TEXT, &text));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_literal(text, SLICE("gone")));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_append_child(strike, text));

    /* ブロックは子にできず、取り消し線は文書の直下に置けない */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create(AMARK_NODE_PARAGRAPH, &block));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_CHILD, amark_node_append_child(strike, block));
    amark_node_destroy(block);

    dump = test_tree_dump_create(doc);
    NAOS_REQUIRE_NOT_NULL(dump);
    NAOS_CHECK_STR_EQ("(document (paragraph (strikethrough (text \"gone\"))))", dump);
    test_tree_dump_free(dump);

    amark_node_unlink(strike);
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_CHILD, amark_node_append_child(doc, strike));

    amark_node_destroy(strike);
    amark_node_destroy(doc);
    amark_extension_destroy(ext);
}

/* ---- インライン構文 ---- */

/* CommonMark 方言を作り、with_strikethrough なら取り消し線の規則を足す */
static amark_dialect_t *test_dialect(bool with_strikethrough)
{
    amark_dialect_t *dialect = NULL;
    amark_extension_t *ext = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_dialect_create(&dialect));
    if (with_strikethrough)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_strikethrough_create(&ext));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, ext));
    }

    return dialect;
}

/* dialect で input を解析したダンプ。bytewise なら 1 バイトずつ供給する。test_tree_dump_free で解放する */
static char *test_dump(amark_dialect_t *dialect, const char *input, bool bytewise)
{
    amark_parser_t *parser = NULL;
    amark_node_t *doc = NULL;
    size_t len = strlen(input);
    size_t i;
    char *dump;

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

    dump = test_tree_dump_create(doc);
    NAOS_REQUIRE_NOT_NULL(dump);
    amark_node_destroy(doc);

    return dump;
}

/*
 * input を取り消し線を足した CommonMark 方言で解析したダンプが、一括でも 1 バイトずつの供給でも expected と
 * 一致する。取り消し線を外した方言（CommonMark 方言）のダンプは取り消し線を含まず、without が NULL でなければ
 * without と一致する（NULL なら expected と一致する）
 */
static void test_expect(const char *input, const char *expected, const char *without)
{
    amark_dialect_t *with_rule = test_dialect(true);
    amark_dialect_t *without_rule = test_dialect(false);
    char *dump;

    dump = test_dump(with_rule, input, false);
    NAOS_CHECK_STR_EQ(expected, dump);
    test_tree_dump_free(dump);

    dump = test_dump(with_rule, input, true);
    NAOS_CHECK_STR_EQ(expected, dump);
    test_tree_dump_free(dump);

    dump = test_dump(without_rule, input, false);
    NAOS_CHECK_NULL(strstr(dump, "(strikethrough"));
    NAOS_CHECK_STR_EQ((without != NULL) ? without : expected, dump);
    test_tree_dump_free(dump);

    amark_dialect_destroy(without_rule);
    amark_dialect_destroy(with_rule);
}

/* GFM 仕様の strikethrough の 2 例（spec-0.29.0.gfm.14.txt の 6.5 Strikethrough (extension)） */
NAOS_TEST(spec_examples)
{
    test_expect("~~Hi~~ Hello, world!\n",
                "(document (paragraph (strikethrough (text \"Hi\")) (text \" Hello, world!\")))",
                "(document (paragraph (text \"~~Hi~~ Hello, world!\")))");

    test_expect("This ~~has a\n\nnew paragraph~~.\n",
                "(document (paragraph (text \"This ~~has a\")) (paragraph (text \"new paragraph~~.\")))", NULL);
}

/* 長さが 2 でない並びは開きにも閉じにもならず、全体がテキストになる（仕様の解釈の記録: 2 個だけ） */
NAOS_TEST(runs_other_than_two_are_text)
{
    test_expect("~a~\n", "(document (paragraph (text \"~a~\")))", NULL);
    test_expect("x ~~~a~~~ y\n", "(document (paragraph (text \"x ~~~a~~~ y\")))", NULL);
    test_expect("~~a~~~\n", "(document (paragraph (text \"~~a~~~\")))", NULL);
    test_expect("~~~a~~\n", "(document (code_block info=\"a~~\" \"\"))", NULL);
    test_expect("x ~~~~a~~~~\n", "(document (paragraph (text \"x ~~~~a~~~~\")))", NULL);
    test_expect("~a~~b~\n", "(document (paragraph (text \"~a~~b~\")))", NULL);

    /* 長さ 4 の並びは途中にあってもテキストで、外側の対は取り消し線になる */
    test_expect("~~a~~~~b~~\n", "(document (paragraph (strikethrough (text \"a~~~~b\"))))",
                "(document (paragraph (text \"~~a~~~~b~~\")))");

    /* エスケープした `~` は並びに数えない */
    test_expect("\\~~a~~\n", "(document (paragraph (text \"~~a~~\")))", NULL);
}

/* 開閉は flanking で決まる（仕様の解釈の記録: 取り消し線の開閉） */
NAOS_TEST(flanking_decides_open_and_close)
{
    test_expect("~~ a ~~\n", "(document (paragraph (text \"~~ a ~~\")))", NULL);
    test_expect("~~a ~~\n", "(document (paragraph (text \"~~a ~~\")))", NULL);
    test_expect("~~ a~~\n", "(document (paragraph (text \"~~ a~~\")))", NULL);
    test_expect("a~~b~~c\n", "(document (paragraph (text \"a\") (strikethrough (text \"b\")) (text \"c\")))",
                "(document (paragraph (text \"a~~b~~c\")))");
    test_expect("~~a~~ ~~b~~\n",
                "(document (paragraph (strikethrough (text \"a\")) (text \" \") (strikethrough (text \"b\"))))",
                "(document (paragraph (text \"~~a~~ ~~b~~\")))");
    test_expect("~~a\nb~~\n", "(document (paragraph (strikethrough (text \"a\") (soft_break) (text \"b\"))))",
                "(document (paragraph (text \"~~a\") (soft_break) (text \"b~~\")))");
}

/* 強調・リンクと互いに入れ子にでき、交差する場合は先に閉じた方が勝つ（要件 5.4） */
NAOS_TEST(nests_with_emphasis_and_links)
{
    test_expect("*~~a~~*\n", "(document (paragraph (emphasis (strikethrough (text \"a\")))))",
                "(document (paragraph (emphasis (text \"~~a~~\"))))");
    test_expect("~~**a**~~\n", "(document (paragraph (strikethrough (strong (text \"a\")))))",
                "(document (paragraph (text \"~~\") (strong (text \"a\")) (text \"~~\")))");
    test_expect("~~a *b~~ c*\n", "(document (paragraph (strikethrough (text \"a *b\")) (text \" c*\")))",
                "(document (paragraph (text \"~~a \") (emphasis (text \"b~~ c\"))))");
    test_expect("**~~a**~~\n", "(document (paragraph (strong (text \"~~a\")) (text \"~~\")))", NULL);
    test_expect("~~[a](b)~~\n", "(document (paragraph (strikethrough (link url=\"b\" (text \"a\")))))",
                "(document (paragraph (text \"~~\") (link url=\"b\" (text \"a\")) (text \"~~\")))");
    test_expect("[~~a~~](b)\n", "(document (paragraph (link url=\"b\" (strikethrough (text \"a\")))))",
                "(document (paragraph (link url=\"b\" (text \"~~a~~\"))))");
    test_expect("~~[a~~](b)\n", "(document (paragraph (text \"~~\") (link url=\"b\" (text \"a~~\"))))", NULL);
    test_expect("~~a ~~b~~ c~~\n",
                "(document (paragraph (strikethrough (text \"a \") (strikethrough (text \"b\")) (text \" c\"))))",
                "(document (paragraph (text \"~~a ~~b~~ c~~\")))");
}

/* コードスパン、オートリンク、生 HTML の中の `~~` は記号にならない（要件 5.5） */
NAOS_TEST(code_spans_autolinks_and_raw_html_take_precedence)
{
    test_expect("`~~a~~`\n", "(document (paragraph (code \"~~a~~\")))", NULL);
    test_expect("~~a `~~` b~~\n", "(document (paragraph (strikethrough (text \"a \") (code \"~~\") (text \" b\"))))",
                "(document (paragraph (text \"~~a \") (code \"~~\") (text \" b~~\")))");
    test_expect("~~a`~~`\n", "(document (paragraph (text \"~~a\") (code \"~~\")))", NULL);
    test_expect("<http://a/~~b>~~\n",
                "(document (paragraph (link url=\"http://a/~~b\" (text \"http://a/~~b\")) (text \"~~\")))", NULL);
    test_expect("<span title=\"~~\">~~x</span>~~\n",
                "(document (paragraph (html_inline \"<span title=\\\"~~\\\">\") (strikethrough (text \"x\") "
                "(html_inline \"</span>\"))))",
                "(document (paragraph (html_inline \"<span title=\\\"~~\\\">\") (text \"~~x\") "
                "(html_inline \"</span>\") (text \"~~\")))");
}

/* `~~` はブロックをまたがない（要件 5.2） */
NAOS_TEST(does_not_cross_blocks)
{
    test_expect("> ~~a\n\n~~b\n", "(document (block_quote (paragraph (text \"~~a\"))) (paragraph (text \"~~b\")))",
                NULL);
    test_expect("# ~~a\n~~b\n", "(document (heading level=1 (text \"~~a\")) (paragraph (text \"~~b\")))", NULL);
    test_expect("# ~~a~~\n", "(document (heading level=1 (strikethrough (text \"a\"))))",
                "(document (heading level=1 (text \"~~a~~\")))");
}

/* 行頭の 3 個以上の `~` はフェンスコードブロックのまま（要件 5.6） */
NAOS_TEST(line_start_fences_are_unchanged)
{
    test_expect("~~~\n~~a~~\n~~~\n", "(document (code_block \"~~a~~\\n\"))", NULL);
    test_expect("~~~a~~~\n", "(document (code_block info=\"a~~~\" \"\"))", NULL);
    test_expect("~~~~ x\nb\n~~~~\n", "(document (code_block info=\"x\" \"b\\n\"))", NULL);
    test_expect("~~a\n~~~\nb~~\n", "(document (paragraph (text \"~~a\")) (code_block \"b~~\\n\"))", NULL);
}

/* 確保の失敗は AMARK_ERROR_NO_MEMORY になり、漏れない */
NAOS_TEST(allocation_failure)
{
    static const char input[] = "a ~~b *c*~~ ~~~ d~~e~~\n";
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

/* clang-format off */
NAOS_SUITE(syntax_strikethrough_rule,
    NAOS_SET_SETUP(install_allocator),
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(create_rejects_null_and_reports_no_memory),
    NAOS_ADD_TEST(create_defines_inline_kind),
    NAOS_ADD_TEST(kind_is_found_through_dialect),
    NAOS_ADD_TEST(node_is_inserted_into_paragraph_through_api)
)

NAOS_SUITE(syntax_strikethrough_inline,
    NAOS_SET_SETUP(install_allocator),
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(spec_examples),
    NAOS_ADD_TEST(runs_other_than_two_are_text),
    NAOS_ADD_TEST(flanking_decides_open_and_close),
    NAOS_ADD_TEST(nests_with_emphasis_and_links),
    NAOS_ADD_TEST(code_spans_autolinks_and_raw_html_take_precedence),
    NAOS_ADD_TEST(does_not_cross_blocks),
    NAOS_ADD_TEST(line_start_fences_are_unchanged),
    NAOS_ADD_TEST(allocation_failure)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(syntax_strikethrough_rule),
    NAOS_ADD_SUITE(syntax_strikethrough_inline)
)
/* clang-format on */
