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

/*
 * 近似規則（9.6）: root を opts で描画した出力が expected と一致し、出力を commonmark で再パースした木の HTML が
 * 近似規則の表の「再パースの結果」の列にあたる reparsed_html と一致することを確かめる
 */
static void test_check_approx(const amark_node_t *root, const amark_markdown_options_t *opts, const char *expected,
                              const char *reparsed_html)
{
    amark_node_t *doc = NULL;
    amark_buffer_t actual;

    test_check_render_with(root, opts, expected);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_parse(expected, strlen(expected), NULL, &doc));

    amark_buffer_init(&actual);
    test_html(doc, &actual);
    NAOS_CHECK_MEM_EQ(reparsed_html, strlen(reparsed_html), actual.data, actual.len);
    amark_buffer_deinit(&actual);
    amark_node_destroy(doc);
}

/* 設定の組（往復テストと同じ 4 組: 既定 / 別記法 A / 別記法 B / 折り返し幅 20）を opts に書く */
static void test_option_set(size_t index, amark_markdown_options_t *opts)
{
    amark_markdown_options_init(opts);
    if (index == 1u)
    {
        opts->bullet_char = '*';
        opts->ordered_delimiter = ')';
        opts->emphasis_char = '_';
        opts->strong_char = '_';
        opts->fence_char = '~';
        opts->thematic_break_char = '*';
        opts->heading_style = AMARK_MARKDOWN_HEADING_SETEXT;
        opts->line_break = AMARK_MARKDOWN_LINE_BREAK_SPACES;
        opts->use_autolinks = false;
    }
    else if (index == 2u)
    {
        opts->bullet_char = '+';
        opts->thematic_break_char = '_';
    }
    else if (index == 3u)
    {
        opts->wrap_width = 20;
    }
}

/* root を HTML にして out に書く（space_breaks なら soft break を空白として出す） */
static void test_html_breaks(const amark_node_t *root, bool space_breaks, amark_buffer_t *out)
{
    amark_html_options_t opts;

    amark_html_options_init(&opts);
    opts.allow_raw_html = true;
    opts.allow_dangerous_urls = true;
    if (space_breaks)
    {
        opts.softbreak = AMARK_HTML_SOFTBREAK_SPACE;
    }

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_render(root, &opts, out));
}

/*
 * input を commonmark でパースし、4 組の設定のそれぞれで描画して、再パースした木の HTML が元と一致し（9.1）、
 * 再パースした木を再び描画した Markdown が 1 回目と一致する（9.3）ことを確かめる
 */
static void test_check_sets(const char *input)
{
    size_t index;

    for (index = 0; index < 4u; ++index)
    {
        amark_markdown_options_t opts;
        amark_node_t *doc = NULL;
        amark_node_t *again = NULL;
        amark_buffer_t first;
        amark_buffer_t second;
        amark_buffer_t expected;
        amark_buffer_t actual;

        test_option_set(index, &opts);
        amark_buffer_init(&first);
        amark_buffer_init(&second);
        amark_buffer_init(&expected);
        amark_buffer_init(&actual);
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_parse(input, strlen(input), NULL, &doc));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_render(doc, &opts, &first));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_parse((first.len > 0) ? first.data : "", first.len, NULL, &again));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_render(again, &opts, &second));
        test_html_breaks(doc, index == 3u, &expected);
        test_html_breaks(again, index == 3u, &actual);
        NAOS_CHECK_MEM_EQ(expected.data, expected.len, actual.data, actual.len);
        NAOS_CHECK_MEM_EQ(first.data, first.len, second.data, second.len);
        amark_buffer_deinit(&first);
        amark_buffer_deinit(&second);
        amark_buffer_deinit(&expected);
        amark_buffer_deinit(&actual);
        amark_node_destroy(again);
        amark_node_destroy(doc);
    }
}

/* input を commonmark でパースした木の既定の設定での描画が expected と一致し、再パースした HTML が元と一致する */
static void test_check_parsed(const char *input, const char *expected)
{
    amark_node_t *doc = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_parse(input, strlen(input), NULL, &doc));
    test_check_with(doc, NULL, expected);
    amark_node_destroy(doc);
}

/* parent の末尾に type（子を取る種別）を加えて返す */
static amark_node_t *test_add_node(amark_node_t *parent, amark_node_type_t type)
{
    amark_node_t *node = test_tree_node(type);

    NAOS_REQUIRE_NOT_NULL(test_tree_add(parent, node));
    return node;
}

/* document > レベル level の見出しを作って見出しを返す（文書は *doc） */
static amark_node_t *test_make_heading(amark_node_t **doc, int level)
{
    amark_node_t *heading = test_tree_node(AMARK_NODE_HEADING);

    *doc = test_tree_node(AMARK_NODE_DOCUMENT);
    NAOS_REQUIRE_NOT_NULL(*doc);
    NAOS_REQUIRE_NOT_NULL(test_tree_add(*doc, heading));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_heading_level(heading, level));

    return heading;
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
    test_check_with(doc, NULL, "a <span\n    class=\"x\">b\n");
    test_wrap_in_quote(doc);
    test_check_with(doc, NULL, "> a <span\n>     class=\"x\">b\n");
    amark_node_destroy(doc);
}

NAOS_TEST(approx_empty_emphasis_and_code)
{
    amark_node_t *doc = NULL;
    amark_node_t *paragraph = test_make_paragraph(&doc);

    /* 空の emphasis / strong は区切りを、空の code span は何も書かない（再パースで消える） */
    test_add_literal(paragraph, AMARK_NODE_TEXT, "a");
    (void)test_add_node(paragraph, AMARK_NODE_EMPHASIS);
    (void)test_add_node(paragraph, AMARK_NODE_STRONG);
    test_add_literal(paragraph, AMARK_NODE_CODE, "");
    test_add_literal(paragraph, AMARK_NODE_TEXT, "b");
    test_check_approx(doc, NULL, "ab\n", "<p>ab</p>\n");
    amark_node_destroy(doc);

    /* 空の code span だけを内容に持つ強調も空 */
    paragraph = test_make_paragraph(&doc);
    test_add_literal(paragraph, AMARK_NODE_TEXT, "a ");
    test_add_literal(test_add_node(paragraph, AMARK_NODE_EMPHASIS), AMARK_NODE_CODE, "");
    test_add_literal(paragraph, AMARK_NODE_TEXT, " b");
    test_check_approx(doc, NULL, "a  b\n", "<p>a  b</p>\n");
    amark_node_destroy(doc);

    /* 段落の末尾の空の code span の前の text は行末として扱う（末尾の空白を参照にする） */
    paragraph = test_make_paragraph(&doc);
    test_add_literal(paragraph, AMARK_NODE_TEXT, "a ");
    test_add_literal(paragraph, AMARK_NODE_CODE, "");
    test_check_approx(doc, NULL, "a&#32;\n", "<p>a </p>\n");
    amark_node_destroy(doc);
}

NAOS_TEST(approx_code_spans)
{
    amark_node_t *doc = NULL;
    amark_node_t *paragraph = test_make_paragraph(&doc);

    /* 改行を含む code span は改行を空白として書く（再パースで空白になる） */
    test_add_literal(paragraph, AMARK_NODE_CODE, "a\nb");
    test_check_approx(doc, NULL, "`a b`\n", "<p><code>a b</code></p>\n");
    amark_node_destroy(doc);

    /* 隣接する code span は区切りなしで続けて書く（バッククォートの並びがつながる） */
    paragraph = test_make_paragraph(&doc);
    test_add_literal(paragraph, AMARK_NODE_CODE, "a");
    test_add_literal(paragraph, AMARK_NODE_CODE, "b");
    test_check_approx(doc, NULL, "`a``b`\n", "<p><code>a``b</code></p>\n");
    amark_node_destroy(doc);
}

NAOS_TEST(approx_trailing_line_break)
{
    amark_markdown_options_t opts;
    amark_node_t *doc = NULL;
    amark_node_t *paragraph = test_make_paragraph(&doc);
    amark_node_t *heading;

    amark_markdown_options_init(&opts);
    opts.line_break = AMARK_MARKDOWN_LINE_BREAK_SPACES;

    /* 段落の末尾の line break は書かない（再パースで消える）。続く line break・空の text も末尾 */
    test_add_literal(paragraph, AMARK_NODE_TEXT, "a");
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_node(AMARK_NODE_LINE_BREAK)));
    test_check_approx(doc, NULL, "a\n", "<p>a</p>\n");
    test_check_approx(doc, &opts, "a\n", "<p>a</p>\n");
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_node(AMARK_NODE_LINE_BREAK)));
    test_add_literal(paragraph, AMARK_NODE_TEXT, "");
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_node(AMARK_NODE_LINE_BREAK)));
    test_check_approx(doc, NULL, "a\n", "<p>a</p>\n");
    amark_node_destroy(doc);

    /* 見出し（Setext・ATX）の末尾の line break も書かない */
    heading = test_make_heading(&doc, 1);
    test_add_literal(heading, AMARK_NODE_TEXT, "a");
    NAOS_REQUIRE_NOT_NULL(test_tree_add(heading, test_tree_node(AMARK_NODE_LINE_BREAK)));
    test_check_approx(doc, NULL, "a\n===\n", "<h1>a</h1>\n");
    amark_node_destroy(doc);

    heading = test_make_heading(&doc, 3);
    test_add_literal(heading, AMARK_NODE_TEXT, "a");
    NAOS_REQUIRE_NOT_NULL(test_tree_add(heading, test_tree_node(AMARK_NODE_LINE_BREAK)));
    test_check_approx(doc, NULL, "### a\n", "<h3>a</h3>\n");
    amark_node_destroy(doc);

    /* line break だけの見出しは空の ATX 見出し（Setext では下線が段落・区切り線になる） */
    heading = test_make_heading(&doc, 2);
    NAOS_REQUIRE_NOT_NULL(test_tree_add(heading, test_tree_node(AMARK_NODE_LINE_BREAK)));
    test_check_approx(doc, NULL, "##\n", "<h2></h2>\n");
    amark_node_destroy(doc);
}

NAOS_TEST(approx_blank_line_soft_breaks)
{
    amark_markdown_options_t opts;
    amark_markdown_options_t wrap;
    amark_node_t *doc = NULL;
    amark_node_t *paragraph = test_make_paragraph(&doc);
    amark_node_t *heading;
    amark_node_t *emphasis;

    amark_markdown_options_init(&opts);
    opts.line_break = AMARK_MARKDOWN_LINE_BREAK_SPACES;
    amark_markdown_options_init(&wrap);
    wrap.wrap_width = 20;
    wrap.line_break = AMARK_MARKDOWN_LINE_BREAK_SPACES;

    /* 連続する soft break は `&#10;`（再パースで内容が `\n` の text。HTML は同一） */
    test_add_literal(paragraph, AMARK_NODE_TEXT, "a");
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_node(AMARK_NODE_SOFT_BREAK)));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_node(AMARK_NODE_SOFT_BREAK)));
    test_add_literal(paragraph, AMARK_NODE_TEXT, "b");
    test_check_approx(doc, NULL, "a&#10;&#10;b\n", "<p>a\n\nb</p>\n");
    test_check_reparse(doc, "a&#10;&#10;b\n");
    amark_node_destroy(doc);

    /* 段落の先頭と末尾の soft break */
    paragraph = test_make_paragraph(&doc);
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_node(AMARK_NODE_SOFT_BREAK)));
    test_add_literal(paragraph, AMARK_NODE_TEXT, "a ");
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_node(AMARK_NODE_SOFT_BREAK)));
    test_check_approx(doc, NULL, "&#10;a &#10;\n", "<p>\na \n</p>\n");
    test_check_reparse(doc, "&#10;a &#10;\n");
    amark_node_destroy(doc);

    /* line break の直後・直前の soft break（line break の後の改行が空行を生む） */
    paragraph = test_make_paragraph(&doc);
    test_add_literal(paragraph, AMARK_NODE_TEXT, "a");
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_node(AMARK_NODE_LINE_BREAK)));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_node(AMARK_NODE_SOFT_BREAK)));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_node(AMARK_NODE_LINE_BREAK)));
    test_add_literal(paragraph, AMARK_NODE_TEXT, "b");
    test_check_approx(doc, NULL, "a\\\n&#10;\\\nb\n", "<p>a<br />\n\n<br />\nb</p>\n");
    /* soft break の直後の line break は空白 2 つの設定でもバックスラッシュの形式（改行で書く soft break と同じ規則） */
    test_check_approx(doc, &opts, "a  \n&#10;\\\nb\n", "<p>a<br />\n\n<br />\nb</p>\n");
    test_check_reparse(doc, "a\\\n&#10;\\\nb\n");
    amark_node_destroy(doc);

    /*
     * 行に書く line break の直前の soft break は改行のまま書き、line break は次の行の `\` だけにする（パーサが
     * 生成する形。再パースで同じ soft break と line break に戻る。折り返しでも同じ。8.3、9.1〜9.3）
     */
    paragraph = test_make_paragraph(&doc);
    test_add_literal(paragraph, AMARK_NODE_TEXT, "a&");
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_node(AMARK_NODE_SOFT_BREAK)));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_node(AMARK_NODE_LINE_BREAK)));
    test_add_literal(paragraph, AMARK_NODE_TEXT, "b");
    test_check_with(doc, NULL, "a&\n\\\nb\n");
    test_check_with(doc, &opts, "a&\n\\\nb\n");
    test_check_with(doc, &wrap, "a&\n\\\nb\n");
    amark_node_destroy(doc);

    /* line break を `&#10;` で書く強調の最後の子や、書かない末尾の line break の前の soft break は `&#10;` のまま */
    paragraph = test_make_paragraph(&doc);
    test_add_literal(paragraph, AMARK_NODE_TEXT, "a");
    emphasis = test_add_node(paragraph, AMARK_NODE_EMPHASIS);
    test_add_literal(emphasis, AMARK_NODE_TEXT, "b");
    NAOS_REQUIRE_NOT_NULL(test_tree_add(emphasis, test_tree_node(AMARK_NODE_SOFT_BREAK)));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(emphasis, test_tree_node(AMARK_NODE_LINE_BREAK)));
    test_check_render_with(doc, &wrap, "a*b&#10;&#10;*\n");
    amark_node_destroy(doc);

    paragraph = test_make_paragraph(&doc);
    test_add_literal(paragraph, AMARK_NODE_TEXT, "a");
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_node(AMARK_NODE_SOFT_BREAK)));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_node(AMARK_NODE_LINE_BREAK)));
    test_check_render_with(doc, &wrap, "a&#10;\n");
    amark_node_destroy(doc);

    /* 見出しの先頭・末尾の soft break と、soft break だけの見出し */
    heading = test_make_heading(&doc, 1);
    NAOS_REQUIRE_NOT_NULL(test_tree_add(heading, test_tree_node(AMARK_NODE_SOFT_BREAK)));
    test_add_literal(heading, AMARK_NODE_TEXT, "a");
    NAOS_REQUIRE_NOT_NULL(test_tree_add(heading, test_tree_node(AMARK_NODE_SOFT_BREAK)));
    test_check_approx(doc, NULL, "&#10;a&#10;\n===\n", "<h1>\na\n</h1>\n");
    amark_node_destroy(doc);

    heading = test_make_heading(&doc, 2);
    NAOS_REQUIRE_NOT_NULL(test_tree_add(heading, test_tree_node(AMARK_NODE_SOFT_BREAK)));
    test_check_approx(doc, NULL, "## &#10;\n", "<h2>\n</h2>\n");
    test_check_reparse(doc, "## &#10;\n");
    amark_node_destroy(doc);

    /* ATX 見出しの中の soft break */
    heading = test_make_heading(&doc, 4);
    test_add_literal(heading, AMARK_NODE_TEXT, "a");
    NAOS_REQUIRE_NOT_NULL(test_tree_add(heading, test_tree_node(AMARK_NODE_SOFT_BREAK)));
    test_add_literal(heading, AMARK_NODE_TEXT, "b");
    test_check_approx(doc, NULL, "#### a&#10;b\n", "<h4>a\nb</h4>\n");
    amark_node_destroy(doc);
}

NAOS_TEST(approx_line_breaks)
{
    amark_markdown_options_t opts;
    amark_node_t *doc = NULL;
    amark_node_t *paragraph;
    amark_node_t *heading = test_make_heading(&doc, 3);
    amark_node_t *emphasis;

    amark_markdown_options_init(&opts);
    opts.line_break = AMARK_MARKDOWN_LINE_BREAK_SPACES;

    /* レベル 3 以上の見出しの line break は `&#10;`（`<br />` が失われる） */
    test_add_literal(heading, AMARK_NODE_TEXT, "a");
    NAOS_REQUIRE_NOT_NULL(test_tree_add(heading, test_tree_node(AMARK_NODE_LINE_BREAK)));
    test_add_literal(heading, AMARK_NODE_TEXT, "b");
    test_check_approx(doc, NULL, "### a&#10;b\n", "<h3>a\nb</h3>\n");
    test_check_approx(doc, &opts, "### a&#10;b\n", "<h3>a\nb</h3>\n");
    amark_node_destroy(doc);

    /* 強調の最後の子の line break は `&#10;`（閉じが行頭に来て閉じられないため。`<br />` が失われる） */
    paragraph = test_make_paragraph(&doc);
    test_add_literal(paragraph, AMARK_NODE_TEXT, "x ");
    emphasis = test_add_node(paragraph, AMARK_NODE_EMPHASIS);
    test_add_literal(emphasis, AMARK_NODE_TEXT, "a");
    NAOS_REQUIRE_NOT_NULL(test_tree_add(emphasis, test_tree_node(AMARK_NODE_LINE_BREAK)));
    test_add_literal(paragraph, AMARK_NODE_TEXT, " y");
    test_check_approx(doc, NULL, "x *a&#10;* y\n", "<p>x <em>a\n</em> y</p>\n");
    test_check_approx(doc, &opts, "x *a&#10;* y\n", "<p>x <em>a\n</em> y</p>\n");
    amark_node_destroy(doc);

    /*
     * 行の内容がない位置（段落の先頭、line break の直後）と強調の最初の子の空白 2 つの形式は空行・開けない区切りに
     * なるため、バックスラッシュの形式で書く（再パースは元と同じ）
     */
    paragraph = test_make_paragraph(&doc);
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_node(AMARK_NODE_LINE_BREAK)));
    test_add_literal(paragraph, AMARK_NODE_TEXT, "a");
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_node(AMARK_NODE_LINE_BREAK)));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_node(AMARK_NODE_LINE_BREAK)));
    test_add_literal(paragraph, AMARK_NODE_TEXT, "b");
    test_check_with(doc, NULL, "\\\na\\\n\\\nb\n");
    test_check_with(doc, &opts, "\\\na  \n\\\nb\n");
    amark_node_destroy(doc);

    paragraph = test_make_paragraph(&doc);
    test_add_literal(paragraph, AMARK_NODE_TEXT, "x ");
    emphasis = test_add_node(paragraph, AMARK_NODE_EMPHASIS);
    NAOS_REQUIRE_NOT_NULL(test_tree_add(emphasis, test_tree_node(AMARK_NODE_LINE_BREAK)));
    test_add_literal(emphasis, AMARK_NODE_TEXT, "a");
    test_add_literal(paragraph, AMARK_NODE_TEXT, " y");
    test_check_with(doc, NULL, "x *\\\na* y\n");
    test_check_with(doc, &opts, "x *\\\na* y\n");
    amark_node_destroy(doc);
}

NAOS_TEST(approx_nul_in_text)
{
    amark_node_t *doc = NULL;
    amark_node_t *paragraph = test_make_paragraph(&doc);
    amark_node_t *text = test_tree_literal(AMARK_NODE_TEXT, "");

    /* text の NUL は `&#0;`（再パースで U+FFFD） */
    NAOS_REQUIRE_NOT_NULL(text);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_literal(text, amark_slice_make("a\0b", 3)));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, text));
    test_check_approx(doc, NULL, "a&#0;b\n",
                      "<p>a\xEF\xBF\xBD"
                      "b</p>\n");
    amark_node_destroy(doc);
}

NAOS_TEST(approx_link_in_link)
{
    amark_node_t *doc = NULL;
    amark_node_t *paragraph = test_make_paragraph(&doc);
    amark_node_t *outer = test_add_link(paragraph, AMARK_NODE_LINK, "/u", "", "a ");

    /* link の中の link はそのまま書く（再パースで外側がリンクでなくなる） */
    (void)test_add_link(outer, AMARK_NODE_LINK, "/v", "", "b");
    test_check_approx(doc, NULL, "[a [b](/v)](/u)\n", "<p>[a <a href=\"/v\">b</a>](/u)</p>\n");
    amark_node_destroy(doc);
}

NAOS_TEST(approx_no_valid_emphasis_pair)
{
    amark_node_t *doc = NULL;
    const char *input = "**a*_*_*";

    /*
     * 区切りの計画が模擬で木と一致しない木（em[em[a], em[*]]: 2 つ目の内側の強調は両方の記号が除外を含む）。一致
     * しない強調を生 HTML で書き（近似規則の表、6.7）、再パースした HTML は元と同じ
     */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_parse(input, strlen(input), NULL, &doc));
    test_check_approx(doc, NULL, "<em>*a*<em>\\*</em></em>\n", "<p><em><em>a</em><em>*</em></em></p>\n");
    amark_node_destroy(doc);
}

NAOS_TEST(line_break_after_html_only_line)
{
    amark_markdown_options_t opts;
    amark_node_t *doc = NULL;
    amark_node_t *paragraph = test_make_paragraph(&doc);

    amark_markdown_options_init(&opts);
    opts.line_break = AMARK_MARKDOWN_LINE_BREAK_SPACES;

    /* タグだけの行の後の空白 2 つは HTML block の開始になるため、バックスラッシュの形式で書く */
    test_add_literal(paragraph, AMARK_NODE_HTML_INLINE, "<span>");
    test_add_literal(paragraph, AMARK_NODE_HTML_INLINE, "<b>");
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_node(AMARK_NODE_LINE_BREAK)));
    test_add_literal(paragraph, AMARK_NODE_TEXT, "b");
    test_check_with(doc, &opts, "<span><b>\\\nb\n");
    amark_node_destroy(doc);

    /* 行にタグ以外の内容があれば空白 2 つのまま */
    paragraph = test_make_paragraph(&doc);
    test_add_literal(paragraph, AMARK_NODE_TEXT, "a");
    test_add_literal(paragraph, AMARK_NODE_HTML_INLINE, "<span>");
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_node(AMARK_NODE_LINE_BREAK)));
    test_add_literal(paragraph, AMARK_NODE_TEXT, "b");
    test_check_with(doc, &opts, "a<span>  \nb\n");
    amark_node_destroy(doc);
}

NAOS_TEST(html_inline_at_line_start)
{
    amark_node_t *doc = NULL;
    amark_node_t *paragraph = test_make_paragraph(&doc);

    /*
     * 行末処理で書いた soft break・line break の直後の HTML inline が HTML block の開始条件 1〜6 を満たしうるなら、
     * プレフィックスの後に空白 4 つを書く（字下げしないと再パースで段落が分かれ HTML block になる。9.1）
     */
    test_add_literal(paragraph, AMARK_NODE_TEXT, "a");
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_node(AMARK_NODE_SOFT_BREAK)));
    test_add_literal(paragraph, AMARK_NODE_HTML_INLINE, "<div>");
    test_add_literal(paragraph, AMARK_NODE_TEXT, "b");
    test_check_with(doc, NULL, "a\n    <div>b\n");
    test_wrap_in_quote(doc);
    test_check_with(doc, NULL, "> a\n>     <div>b\n");
    amark_node_destroy(doc);

    paragraph = test_make_paragraph(&doc);
    test_add_literal(paragraph, AMARK_NODE_TEXT, "b");
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_node(AMARK_NODE_LINE_BREAK)));
    test_add_literal(paragraph, AMARK_NODE_HTML_INLINE, "<!b>");
    test_check_with(doc, NULL, "b\\\n    <!b>\n");
    amark_node_destroy(doc);

    /* 型 7 のタグ、行の途中の HTML inline、`&#10;` で書く soft break の後は字下げしない */
    paragraph = test_make_paragraph(&doc);
    test_add_literal(paragraph, AMARK_NODE_TEXT, "a");
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_node(AMARK_NODE_SOFT_BREAK)));
    test_add_literal(paragraph, AMARK_NODE_HTML_INLINE, "<b>");
    test_add_literal(paragraph, AMARK_NODE_TEXT, " c<div>");
    test_add_literal(paragraph, AMARK_NODE_HTML_INLINE, "<div>");
    test_check_with(doc, NULL, "a\n<b> c\\<div><div>\n");
    amark_node_destroy(doc);

    test_check_parsed("a\n    <!-->\n", "a\n    <!-->\n");
    test_check_parsed("a\n    <div>\n", "a\n    <div>\n");
    test_check_parsed("b\\\n    <!b>\n", "b\\\n    <!b>\n");
    test_check_parsed("]\n\t<pre>\n", "\\]\n    <pre>\n");
    test_check_parsed("a\n    <div>\n===\n", "a\n    <div>\n===\n");
    test_check_sets("a\n    <!-->");
    test_check_sets("a\n    <div>");
    test_check_sets("b\\\n    <!b>");
    test_check_sets("]\n\t<pre>");
    test_check_sets("=\n    <!-->");
    test_check_sets("&\n    <div>");
    test_check_sets("> a\n>     </div> x\n");
    test_check_sets("- a\n      <?x?>\n");
    test_check_sets("a\n    <div>\n===\n");

    /*
     * 前の段落を開いたまま始まるブロックの最初の段落の最初の子は、参照されない定義の行の後の最初の子として字下げする
     * （段落を開いたまま書く規則は廃止した。9.1）
     */
    test_check_parsed("- a\n-     <div>\n", "- a\n- [x]: #\n      <div>\n");
    test_check_parsed("> a\n- >     <pre> x\n", "> a\n\n- > [x]: #\n  >     <pre> x\n");
    test_check_sets("- a\n-     <div>");
    test_check_sets("> a\n- >     <pre> x");
}

NAOS_TEST(html_inline_with_newline)
{
    /*
     * HTML inline の内容の改行の後の行もプレフィックスの後に空白 4 つを書く（続きの行が `>` などで始まると再パースで
     * ブロックを始めて HTML inline が壊れる。9.1）
     */
    test_check_parsed("x<!a\n     > \n", "x<!a\n    >\n");
    test_check_parsed("[a](<u\n    > x>)\n", "\\[a\\](<u\n    > x>)\n");
    test_check_sets("x<!a\n     > ");
    test_check_sets("[a](<u\n    > x>)");
    test_check_sets("> a <b\n> # c>\n");
    test_check_sets("a <span\nclass=x>\n===\n");
}

NAOS_TEST(autolink_in_link)
{
    amark_markdown_options_t opts;
    amark_node_t *doc = NULL;
    amark_node_t *paragraph;
    amark_node_t *outer;
    amark_node_t *image;
    size_t i;
    static const char *const inputs[][2] = {
        {"[<http://x.y>](b)", "[<http://x.y>](b)\n"},
        {"[a <b@c.d>](b)", "[a <b@c.d>](b)\n"},
        {"[![<http://x.y>](i)](b)", "[![<http://x.y>](i)](b)\n"},
    };

    /*
     * 祖先に link がありオートリンクの構文を満たす link は、オートリンクの使用が無効でもオートリンクの形で書く
     * （`[…](…)` で書くとリンクの中のリンクになり外側が壊れる。7.2、9.1）
     */
    amark_markdown_options_init(&opts);
    opts.use_autolinks = false;
    for (i = 0; i < (sizeof(inputs) / sizeof(inputs[0])); ++i)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_parse(inputs[i][0], strlen(inputs[i][0]), NULL, &doc));
        test_check_with(doc, &opts, inputs[i][1]);
        amark_node_destroy(doc);
        test_check_sets(inputs[i][0]);
    }

    /* 祖先に link がなければ設定どおり、title を持つ link はオートリンクの形で書けないためそのまま書く */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_parse("<http://x.y>", 12, NULL, &doc));
    test_check_with(doc, &opts, "[http://x.y](http://x.y)\n");
    amark_node_destroy(doc);

    paragraph = test_make_paragraph(&doc);
    outer = test_add_link(paragraph, AMARK_NODE_LINK, "/u", "", "a ");
    (void)test_add_link(outer, AMARK_NODE_LINK, "http://x.y", "t", "http://x.y");
    test_check_render_with(doc, &opts, "[a [http://x.y](http://x.y \"t\")](/u)\n");
    amark_node_destroy(doc);

    /* 画像の中の link も、画像の祖先に link があればオートリンクの形で書く（手組みの木） */
    paragraph = test_make_paragraph(&doc);
    outer = test_add_link(paragraph, AMARK_NODE_LINK, "/u", "", NULL);
    image = test_add_link(outer, AMARK_NODE_IMAGE, "/i", "", "a ");
    (void)test_add_link(image, AMARK_NODE_LINK, "http://x.y", "", "http://x.y");
    test_check_with(doc, &opts, "[![a <http://x.y>](/i)](/u)\n");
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
    NAOS_ADD_TEST(approx_empty_emphasis_and_code),
    NAOS_ADD_TEST(approx_code_spans),
    NAOS_ADD_TEST(approx_trailing_line_break),
    NAOS_ADD_TEST(approx_blank_line_soft_breaks),
    NAOS_ADD_TEST(approx_line_breaks),
    NAOS_ADD_TEST(approx_nul_in_text),
    NAOS_ADD_TEST(approx_link_in_link),
    NAOS_ADD_TEST(approx_no_valid_emphasis_pair),
    NAOS_ADD_TEST(line_break_after_html_only_line),
    NAOS_ADD_TEST(html_inline_at_line_start),
    NAOS_ADD_TEST(html_inline_with_newline),
    NAOS_ADD_TEST(autolink_in_link),
    NAOS_ADD_TEST(inline_roots)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(markdown_inline)
)
/* clang-format on */
