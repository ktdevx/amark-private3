/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * Markdown の標準インライン種別（強調以外）の出力のテスト。soft break（改行と次の行のプレフィックス）、line break
 * の 2 形式、コードスパン、インラインリンクと画像（リンク先と title）、オートリンクの形（子の省略）、HTML inline
 * （内容そのまま、内容の改行の後のプレフィックス）について、手で組んだ木の出力が期待どおりで、出力を commonmark
 * で再パースした木の HTML が元の木の HTML と一致することを確かめる。
 */
#include <amark/buffer.h>
#include <amark/cmark.h>
#include <amark/error.h>
#include <amark/html.h>
#include <amark/markdown.h>
#include <amark/node.h>
#include <amark/node_kind.h>
#include <amark/slice.h>

#include <naos/naos.h>

#include "support/test_tree.h"

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

/* root を生 HTML と危険な URL を許可した設定で HTML にして out に書く */
static void test_html(const amark_node_t *root, amark_buffer_t *out)
{
    amark_html_options_t opts;

    amark_html_options_init(&opts);
    opts.allow_raw_html = true;
    opts.allow_dangerous_urls = true;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_render(root, &opts, out));
}

/* root を opts（NULL なら既定）で描画し、expected と一致することを確かめる */
static void test_check_render_with(const amark_node_t *root, const amark_markdown_options_t *opts, const char *expected)
{
    amark_buffer_t out;

    amark_buffer_init(&out);
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_render(root, opts, &out));
    NAOS_CHECK_MEM_EQ(expected, strlen(expected), out.data, out.len);
    amark_buffer_deinit(&out);
}

/* markdown を commonmark で再パースした木の HTML が root の HTML と一致することを確かめる */
static void test_check_reparse(const amark_node_t *root, const char *markdown)
{
    amark_node_t *doc = NULL;
    amark_buffer_t expected;
    amark_buffer_t actual;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_parse(markdown, strlen(markdown), NULL, &doc));

    amark_buffer_init(&expected);
    amark_buffer_init(&actual);
    test_html(root, &expected);
    test_html(doc, &actual);
    NAOS_CHECK_MEM_EQ(expected.data, expected.len, actual.data, actual.len);
    amark_buffer_deinit(&expected);
    amark_buffer_deinit(&actual);
    amark_node_destroy(doc);
}

/* 出力が expected と一致し、再パースした HTML が元と一致することを確かめる */
static void test_check_with(const amark_node_t *root, const amark_markdown_options_t *opts, const char *expected)
{
    test_check_render_with(root, opts, expected);
    test_check_reparse(root, expected);
}

/* document > paragraph を作って段落を返す（文書は *doc） */
static amark_node_t *test_make_paragraph(amark_node_t **doc)
{
    amark_node_t *paragraph = test_tree_node(AMARK_NODE_PARAGRAPH);

    *doc = test_tree_node(AMARK_NODE_DOCUMENT);
    NAOS_REQUIRE_NOT_NULL(*doc);
    NAOS_REQUIRE_NOT_NULL(test_tree_add(*doc, paragraph));

    return paragraph;
}

/* literal を持つ type のノードを parent の末尾に加える */
static void test_add_literal(amark_node_t *parent, amark_node_type_t type, const char *literal)
{
    NAOS_REQUIRE_NOT_NULL(test_tree_add(parent, test_tree_literal(type, literal)));
}

/* 段落に text "a"、type の改行、text "b" を並べた文書を作って返す */
static amark_node_t *test_break_document(amark_node_type_t type)
{
    amark_node_t *doc = NULL;
    amark_node_t *paragraph = test_make_paragraph(&doc);

    test_add_literal(paragraph, AMARK_NODE_TEXT, "a");
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_node(type)));
    test_add_literal(paragraph, AMARK_NODE_TEXT, "b");

    return doc;
}

/* node をブロック引用で包んだ文書にする（doc の最初の子を引用へ移す） */
static void test_wrap_in_quote(amark_node_t *doc)
{
    amark_node_t *quote = test_tree_node(AMARK_NODE_BLOCK_QUOTE);
    amark_node_t *child = amark_node_get_first_child(doc);

    NAOS_REQUIRE_NOT_NULL(quote);
    amark_node_unlink(child);
    NAOS_REQUIRE_NOT_NULL(test_tree_add(quote, child));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(doc, quote));
}

NAOS_TEST(soft_break)
{
    amark_node_t *doc = test_break_document(AMARK_NODE_SOFT_BREAK);

    /* 改行と次の行の行頭プレフィックス（4.2） */
    test_check_with(doc, NULL, "a\nb\n");
    test_wrap_in_quote(doc);
    test_check_with(doc, NULL, "> a\n> b\n");
    amark_node_destroy(doc);
}

NAOS_TEST(line_break_forms)
{
    amark_markdown_options_t opts;
    amark_node_t *doc = test_break_document(AMARK_NODE_LINE_BREAK);

    amark_markdown_options_init(&opts);

    /* 既定はバックスラッシュと改行（4.3）、空白 2 つの形式は空白 2 つと改行（4.4） */
    test_check_with(doc, NULL, "a\\\nb\n");
    opts.line_break = AMARK_MARKDOWN_LINE_BREAK_SPACES;
    test_check_with(doc, &opts, "a  \nb\n");

    /* 次の行にはプレフィックスが付く */
    test_wrap_in_quote(doc);
    test_check_with(doc, NULL, "> a\\\n> b\n");
    test_check_with(doc, &opts, "> a  \n> b\n");
    amark_node_destroy(doc);
}

NAOS_TEST(line_break_after_backslash_text)
{
    amark_node_t *doc = NULL;
    amark_node_t *paragraph = test_make_paragraph(&doc);

    /* text の末尾の `\` はエスケープされ、line break の `\` とつながらない */
    test_add_literal(paragraph, AMARK_NODE_TEXT, "a\\");
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_node(AMARK_NODE_LINE_BREAK)));
    test_add_literal(paragraph, AMARK_NODE_TEXT, "b");
    test_check_with(doc, NULL, "a\\\\\\\nb\n");
    amark_node_destroy(doc);
}

NAOS_TEST(code_span)
{
    amark_node_t *doc = NULL;
    amark_node_t *paragraph = test_make_paragraph(&doc);

    /* バッククォートで囲み、内容はエスケープしない（4.5、5.11）。前後の text と並ぶ */
    test_add_literal(paragraph, AMARK_NODE_TEXT, "x ");
    test_add_literal(paragraph, AMARK_NODE_CODE, "*a* `b`");
    test_add_literal(paragraph, AMARK_NODE_TEXT, " y");
    test_check_with(doc, NULL, "x `` *a* `b` `` y\n");
    amark_node_destroy(doc);

    /* 行の先頭のコードスパン */
    paragraph = test_make_paragraph(&doc);
    test_add_literal(paragraph, AMARK_NODE_CODE, "# a");
    test_check_with(doc, NULL, "`# a`\n");
    amark_node_destroy(doc);

    /* 内容の改行は空白として書く */
    paragraph = test_make_paragraph(&doc);
    test_add_literal(paragraph, AMARK_NODE_CODE, "a\nb\nc");
    test_check_render_with(doc, NULL, "`a b c`\n");
    amark_node_destroy(doc);
}

/* url と title の type（link / image）に text を子として持たせて段落に加える */
static amark_node_t *test_add_link(amark_node_t *paragraph, amark_node_type_t type, const char *url, const char *title,
                                   const char *text)
{
    amark_node_t *link = test_tree_link(type, url, title);

    NAOS_REQUIRE_NOT_NULL(link);
    if (text != NULL)
    {
        test_add_literal(link, AMARK_NODE_TEXT, text);
    }

    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, link));

    return link;
}

NAOS_TEST(inline_link)
{
    amark_node_t *doc = NULL;
    amark_node_t *paragraph = test_make_paragraph(&doc);
    amark_node_t *link;

    /* `[` 子 `](` リンク先 `)`、title があれば空白と title（4.8） */
    (void)test_add_link(paragraph, AMARK_NODE_LINK, "/u", "", "a");
    test_check_with(doc, NULL, "[a](/u)\n");
    amark_node_destroy(doc);

    paragraph = test_make_paragraph(&doc);
    test_add_literal(paragraph, AMARK_NODE_TEXT, "x ");
    (void)test_add_link(paragraph, AMARK_NODE_LINK, "/u", "t", "a b");
    test_add_literal(paragraph, AMARK_NODE_TEXT, " y");
    test_check_with(doc, NULL, "x [a b](/u \"t\") y\n");
    amark_node_destroy(doc);

    /* 子のない link、子にコードスパンと soft break を持つ link */
    paragraph = test_make_paragraph(&doc);
    (void)test_add_link(paragraph, AMARK_NODE_LINK, "/u", "", NULL);
    test_check_with(doc, NULL, "[](/u)\n");
    amark_node_destroy(doc);

    paragraph = test_make_paragraph(&doc);
    link = test_add_link(paragraph, AMARK_NODE_LINK, "/u", "", "a");
    NAOS_REQUIRE_NOT_NULL(test_tree_add(link, test_tree_node(AMARK_NODE_SOFT_BREAK)));
    test_add_literal(link, AMARK_NODE_CODE, "b]");
    test_check_with(doc, NULL, "[a\n`b]`](/u)\n");
    amark_node_destroy(doc);

    /* text の末尾の `!` の後の link */
    paragraph = test_make_paragraph(&doc);
    test_add_literal(paragraph, AMARK_NODE_TEXT, "x!");
    (void)test_add_link(paragraph, AMARK_NODE_LINK, "/u", "", "a");
    test_check_with(doc, NULL, "x\\![a](/u)\n");
    amark_node_destroy(doc);
}

NAOS_TEST(image)
{
    amark_node_t *doc = NULL;
    amark_node_t *paragraph = test_make_paragraph(&doc);
    amark_node_t *image;
    amark_node_t *link;

    /* link と同じ形の先頭に `!`、子は通常のインライン（4.9） */
    (void)test_add_link(paragraph, AMARK_NODE_IMAGE, "/i.png", "", "alt");
    test_check_with(doc, NULL, "![alt](/i.png)\n");
    amark_node_destroy(doc);

    paragraph = test_make_paragraph(&doc);
    (void)test_add_link(paragraph, AMARK_NODE_IMAGE, "a b", "t \"q\"", "alt");
    test_check_with(doc, NULL, "![alt](<a b> \"t \\\"q\\\"\")\n");
    amark_node_destroy(doc);

    /* URL と同じ text 1 つを持つ image はオートリンクの形にしない */
    paragraph = test_make_paragraph(&doc);
    (void)test_add_link(paragraph, AMARK_NODE_IMAGE, "http://a.b", "", "http://a.b");
    test_check_with(doc, NULL, "![http://a.b](http://a.b)\n");
    amark_node_destroy(doc);

    /* link の中の image（バッジの形） */
    paragraph = test_make_paragraph(&doc);
    link = test_add_link(paragraph, AMARK_NODE_LINK, "/u", "", NULL);
    image = test_tree_link(AMARK_NODE_IMAGE, "/i", "");
    NAOS_REQUIRE_NOT_NULL(test_tree_add(link, test_tree_add(image, test_tree_literal(AMARK_NODE_TEXT, "b"))));
    test_check_with(doc, NULL, "[![b](/i)](/u)\n");
    amark_node_destroy(doc);
}

NAOS_TEST(autolink_skips_children)
{
    amark_markdown_options_t opts;
    amark_node_t *doc = NULL;
    amark_node_t *paragraph = test_make_paragraph(&doc);

    amark_markdown_options_init(&opts);

    /* オートリンクの形では `<…>` だけを書き、子の text は出力しない（4.10） */
    test_add_literal(paragraph, AMARK_NODE_TEXT, "see ");
    (void)test_add_link(paragraph, AMARK_NODE_LINK, "https://a.b/c?d=e*f", "", "https://a.b/c?d=e*f");
    test_add_literal(paragraph, AMARK_NODE_TEXT, " and ");
    (void)test_add_link(paragraph, AMARK_NODE_LINK, "mailto:x@y.z", "", "x@y.z");
    test_check_with(doc, NULL, "see <https://a.b/c?d=e*f> and <x@y.z>\n");

    /* 設定で無効ならインラインリンク */
    opts.use_autolinks = false;
    test_check_with(doc, &opts, "see [https://a.b/c?d=e\\*f](https://a.b/c?d=e*f) and [x@y.z](mailto:x@y.z)\n");
    amark_node_destroy(doc);
}

NAOS_TEST(html_inline)
{
    amark_node_t *doc = NULL;
    amark_node_t *paragraph = test_make_paragraph(&doc);

    /* 内容を変換せずに書く（4.11、5.11） */
    test_add_literal(paragraph, AMARK_NODE_TEXT, "a ");
    test_add_literal(paragraph, AMARK_NODE_HTML_INLINE, "<b title=\"*x*\">");
    test_add_literal(paragraph, AMARK_NODE_TEXT, "c");
    test_add_literal(paragraph, AMARK_NODE_HTML_INLINE, "</b>");
    test_check_with(doc, NULL, "a <b title=\"*x*\">c</b>\n");
    amark_node_destroy(doc);

    /* 内容の改行の後には行頭プレフィックスが付く */
    paragraph = test_make_paragraph(&doc);
    test_add_literal(paragraph, AMARK_NODE_TEXT, "a ");
    test_add_literal(paragraph, AMARK_NODE_HTML_INLINE, "<span\nclass=\"x\">");
    test_add_literal(paragraph, AMARK_NODE_TEXT, "b");
    test_check_with(doc, NULL, "a <span\nclass=\"x\">b\n");
    test_wrap_in_quote(doc);
    test_check_with(doc, NULL, "> a <span\n> class=\"x\">b\n");
    amark_node_destroy(doc);
}

NAOS_TEST(inline_roots)
{
    amark_node_t *link = test_tree_link(AMARK_NODE_LINK, "/u", "t");
    amark_node_t *code = test_tree_literal(AMARK_NODE_CODE, "a");
    amark_node_t *brk = test_tree_node(AMARK_NODE_LINE_BREAK);

    /* インラインの起点は末尾の改行を付けない */
    NAOS_REQUIRE_NOT_NULL(test_tree_add(link, test_tree_literal(AMARK_NODE_TEXT, "a")));
    test_check_render_with(link, NULL, "[a](/u \"t\")");
    test_check_render_with(code, NULL, "`a`");
    NAOS_REQUIRE_NOT_NULL(brk);
    test_check_render_with(brk, NULL, "\\\n");

    amark_node_destroy(link);
    amark_node_destroy(code);
    amark_node_destroy(brk);
}

/* clang-format off */
NAOS_SUITE(markdown_inline,
    NAOS_ADD_TEST(soft_break),
    NAOS_ADD_TEST(line_break_forms),
    NAOS_ADD_TEST(line_break_after_backslash_text),
    NAOS_ADD_TEST(code_span),
    NAOS_ADD_TEST(inline_link),
    NAOS_ADD_TEST(image),
    NAOS_ADD_TEST(autolink_skips_children),
    NAOS_ADD_TEST(html_inline),
    NAOS_ADD_TEST(inline_roots)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(markdown_inline)
)
/* clang-format on */
