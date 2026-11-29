/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 標準インライン種別の組み込み出力のテスト。text、code span、emphasis、strong、line break、soft break
 * （3 方式）、HTML inline（生 HTML の抑止と許可）、link（タイトルあり・なし・特殊文字）、image の属性順、
 * alt の平坦化（強調・リンク・入れ子の画像・code・HTML inline・改行を含む）、危険な URL の link と
 * image を確かめる。
 */
#include <amark/buffer.h>
#include <amark/error.h>
#include <amark/html.h>
#include <amark/node.h>
#include <amark/node_kind.h>
#include <amark/slice.h>

#include <naos/naos.h>

#include "support/test_tree.h"

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

/* opts（NULL は既定）で root を空のバッファへ描画し、expected と一致することを確かめる */
static void test_check_render_opts(const amark_node_t *root, const amark_html_options_t *opts, const char *expected)
{
    amark_buffer_t out;

    amark_buffer_init(&out);
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_render(root, opts, &out));
    NAOS_CHECK_MEM_EQ(expected, strlen(expected), out.data, out.len);
    amark_buffer_deinit(&out);
}

/* 既定の設定で root を描画し、expected と一致することを確かめる */
static void test_check_render(const amark_node_t *root, const char *expected)
{
    test_check_render_opts(root, NULL, expected);
}

/* 空の段落を作る（インラインの親） */
static amark_node_t *test_paragraph(void)
{
    amark_node_t *paragraph = test_tree_node(AMARK_NODE_PARAGRAPH);

    NAOS_REQUIRE_NOT_NULL(paragraph);

    return paragraph;
}

/* 種別 type の子を parent の末尾に加えて子を返す */
static amark_node_t *test_child(amark_node_t *parent, amark_node_type_t type)
{
    amark_node_t *child = test_tree_node(type);

    NAOS_REQUIRE_NOT_NULL(test_tree_add(parent, child));

    return child;
}

/* literal を持つ種別 type の子を parent の末尾に加える */
static void test_literal(amark_node_t *parent, amark_node_type_t type, const char *literal)
{
    NAOS_REQUIRE_NOT_NULL(test_tree_add(parent, test_tree_literal(type, literal)));
}

/* link または image の子を parent の末尾に加えて子を返す */
static amark_node_t *test_link(amark_node_t *parent, amark_node_type_t type, const char *url, const char *title)
{
    amark_node_t *link = test_tree_link(type, url, title);

    NAOS_REQUIRE_NOT_NULL(test_tree_add(parent, link));

    return link;
}

/* text は内容をエスケープして出す（4.1） */
NAOS_TEST(text_is_escaped)
{
    amark_node_t *paragraph = test_paragraph();

    test_literal(paragraph, AMARK_NODE_TEXT, "a<b>&\"c\"");
    test_check_render(paragraph, "<p>a&lt;b&gt;&amp;&quot;c&quot;</p>\n");

    amark_node_destroy(paragraph);
}

/* code span はエスケープした内容を <code> と </code> で囲む（4.2） */
NAOS_TEST(code_span_wraps_escaped_literal)
{
    amark_node_t *paragraph = test_paragraph();

    test_literal(paragraph, AMARK_NODE_TEXT, "x ");
    test_literal(paragraph, AMARK_NODE_CODE, "a < b & c");
    test_literal(paragraph, AMARK_NODE_CODE, "");
    test_check_render(paragraph, "<p>x <code>a &lt; b &amp; c</code><code></code></p>\n");

    amark_node_destroy(paragraph);
}

/* emphasis と strong は子を <em> / <strong> で囲む。入れ子と空も開始と終了を出す（4.3、4.4） */
NAOS_TEST(emphasis_and_strong_wrap_children)
{
    amark_node_t *paragraph = test_paragraph();
    amark_node_t *emphasis = test_child(paragraph, AMARK_NODE_EMPHASIS);
    amark_node_t *strong = NULL;

    test_literal(emphasis, AMARK_NODE_TEXT, "a");
    strong = test_child(emphasis, AMARK_NODE_STRONG);
    test_literal(strong, AMARK_NODE_TEXT, "b");
    test_child(paragraph, AMARK_NODE_STRONG);
    test_check_render(paragraph, "<p><em>a<strong>b</strong></em><strong></strong></p>\n");

    amark_node_destroy(paragraph);
}

/* line break は <br /> と改行を出す（4.5） */
NAOS_TEST(line_break_outputs_br)
{
    amark_node_t *paragraph = test_paragraph();

    test_literal(paragraph, AMARK_NODE_TEXT, "a");
    test_child(paragraph, AMARK_NODE_LINE_BREAK);
    test_literal(paragraph, AMARK_NODE_TEXT, "b");
    test_check_render(paragraph, "<p>a<br />\nb</p>\n");

    amark_node_destroy(paragraph);
}

/* soft break は既定で改行、SPACE で空白、HARDBREAK で <br /> と改行を出す（8.1〜8.3） */
NAOS_TEST(soft_break_modes)
{
    amark_node_t *paragraph = test_paragraph();
    amark_html_options_t opts;

    test_literal(paragraph, AMARK_NODE_TEXT, "a");
    test_child(paragraph, AMARK_NODE_SOFT_BREAK);
    test_literal(paragraph, AMARK_NODE_TEXT, "b");

    test_check_render(paragraph, "<p>a\nb</p>\n");

    amark_html_options_init(&opts);
    opts.softbreak = AMARK_HTML_SOFTBREAK_SPACE;
    test_check_render_opts(paragraph, &opts, "<p>a b</p>\n");

    opts.softbreak = AMARK_HTML_SOFTBREAK_HARDBREAK;
    test_check_render_opts(paragraph, &opts, "<p>a<br />\nb</p>\n");

    amark_node_destroy(paragraph);
}

/* HTML inline は既定で省略の注記、生 HTML の許可で内容そのままを出す（7.1、7.2） */
NAOS_TEST(html_inline_raw_and_omitted)
{
    amark_node_t *paragraph = test_paragraph();
    amark_html_options_t opts;

    test_literal(paragraph, AMARK_NODE_TEXT, "a");
    test_literal(paragraph, AMARK_NODE_HTML_INLINE, "<b class=\"x\">");
    test_literal(paragraph, AMARK_NODE_TEXT, "c");

    test_check_render(paragraph, "<p>a<!-- raw HTML omitted -->c</p>\n");

    amark_html_options_init(&opts);
    opts.allow_raw_html = true;
    test_check_render_opts(paragraph, &opts, "<p>a<b class=\"x\">c</p>\n");

    amark_node_destroy(paragraph);
}

/* link は子を <a href="url"> と </a> で囲み、空でないタイトルだけ href の後に出す（4.6〜4.8） */
NAOS_TEST(link_with_and_without_title)
{
    amark_node_t *paragraph = test_paragraph();
    amark_node_t *titled = NULL;
    amark_node_t *untitled = NULL;

    titled = test_link(paragraph, AMARK_NODE_LINK, "/url", "the title");
    test_literal(titled, AMARK_NODE_TEXT, "a");
    untitled = test_link(paragraph, AMARK_NODE_LINK, "/u", "");
    test_literal(untitled, AMARK_NODE_TEXT, "b");
    test_link(paragraph, AMARK_NODE_LINK, "", "");

    test_check_render(paragraph,
                      "<p><a href=\"/url\" title=\"the title\">a</a><a href=\"/u\">b</a><a href=\"\"></a></p>\n");

    amark_node_destroy(paragraph);
}

/* link の URL は符号化し、タイトルと子の text はエスケープする（4.6、4.7） */
NAOS_TEST(link_special_characters)
{
    amark_node_t *paragraph = test_paragraph();
    amark_node_t *link = test_link(paragraph, AMARK_NODE_LINK, "/a b?x=1&y=\xC3\xA4\"", "a \"b\" <c> & 'd'");
    amark_node_t *emphasis = NULL;

    test_literal(link, AMARK_NODE_TEXT, "<t>");
    emphasis = test_child(link, AMARK_NODE_EMPHASIS);
    test_literal(emphasis, AMARK_NODE_TEXT, "e");

    test_check_render(paragraph,
                      "<p><a href=\"/a%20b?x=1&amp;y=%C3%A4%22\" title=\"a &quot;b&quot; &lt;c&gt; &amp; 'd'\">"
                      "&lt;t&gt;<em>e</em></a></p>\n");

    amark_node_destroy(paragraph);
}

/* image は src・alt・title の順に属性を持つ <img ... /> を出し、空のタイトルは出さない（5.1） */
NAOS_TEST(image_attribute_order)
{
    amark_node_t *paragraph = test_paragraph();
    amark_node_t *titled = test_link(paragraph, AMARK_NODE_IMAGE, "/p q.png", "t \"x\"");
    amark_node_t *untitled = NULL;

    test_literal(titled, AMARK_NODE_TEXT, "a<b");
    untitled = test_link(paragraph, AMARK_NODE_IMAGE, "/r.png", "");
    test_literal(untitled, AMARK_NODE_TEXT, "c");
    test_link(paragraph, AMARK_NODE_IMAGE, "", "");
    test_literal(paragraph, AMARK_NODE_TEXT, "z");

    test_check_render(paragraph, "<p><img src=\"/p%20q.png\" alt=\"a&lt;b\" title=\"t &quot;x&quot;\" />"
                                 "<img src=\"/r.png\" alt=\"c\" /><img src=\"\" alt=\"\" />z</p>\n");

    amark_node_destroy(paragraph);
}

/*
 * alt は子孫の text・code・HTML inline の内容をエスケープして文書順に連結し、soft / line break を空白に
 * する。強調・リンク・入れ子の画像のタグは出さない。HTML inline は生 HTML の許可でもエスケープする
 * （5.2〜5.4）
 */
NAOS_TEST(image_alt_flattening)
{
    amark_node_t *paragraph = test_paragraph();
    amark_node_t *image = test_link(paragraph, AMARK_NODE_IMAGE, "/i.png", "");
    amark_node_t *emphasis = NULL;
    amark_node_t *strong = NULL;
    amark_node_t *link = NULL;
    amark_node_t *nested = NULL;
    amark_html_options_t opts;
    const char *expected = "<p><img src=\"/i.png\" alt=\"a b c d&lt;x&gt; e f g&amp;h i\" />!</p>\n";

    test_literal(image, AMARK_NODE_TEXT, "a");
    test_child(image, AMARK_NODE_SOFT_BREAK);
    emphasis = test_child(image, AMARK_NODE_EMPHASIS);
    test_literal(emphasis, AMARK_NODE_TEXT, "b ");
    strong = test_child(emphasis, AMARK_NODE_STRONG);
    test_literal(strong, AMARK_NODE_TEXT, "c");
    test_child(image, AMARK_NODE_LINE_BREAK);
    test_literal(image, AMARK_NODE_CODE, "d");
    test_literal(image, AMARK_NODE_HTML_INLINE, "<x>");
    test_literal(image, AMARK_NODE_TEXT, " ");
    link = test_link(image, AMARK_NODE_LINK, "/l", "lt");
    test_literal(link, AMARK_NODE_TEXT, "e");
    test_literal(image, AMARK_NODE_TEXT, " ");
    nested = test_link(image, AMARK_NODE_IMAGE, "/n.png", "nt");
    test_literal(nested, AMARK_NODE_TEXT, "f g");
    test_literal(nested, AMARK_NODE_TEXT, "&h");
    test_child(image, AMARK_NODE_SOFT_BREAK);
    test_literal(image, AMARK_NODE_TEXT, "i");
    test_literal(paragraph, AMARK_NODE_TEXT, "!");

    test_check_render(paragraph, expected);

    /* soft break の設定と生 HTML の許可は alt に影響しない */
    amark_html_options_init(&opts);
    opts.allow_raw_html = true;
    opts.softbreak = AMARK_HTML_SOFTBREAK_HARDBREAK;
    test_check_render_opts(paragraph, &opts, expected);

    /* image を起点にしても同じ */
    test_check_render(image, "<img src=\"/i.png\" alt=\"a b c d&lt;x&gt; e f g&amp;h i\" />");

    amark_node_destroy(paragraph);
}

/* 危険な URL は既定で link の href と image の src を空にし、許可すれば符号化して出す（7.3、7.4） */
NAOS_TEST(dangerous_urls_in_link_and_image)
{
    amark_node_t *paragraph = test_paragraph();
    amark_node_t *link = test_link(paragraph, AMARK_NODE_LINK, "javascript:alert(1)", "t");
    amark_node_t *image = NULL;
    amark_html_options_t opts;

    test_literal(link, AMARK_NODE_TEXT, "a");
    image = test_link(paragraph, AMARK_NODE_IMAGE, "JavaScript:x y", "u");
    test_literal(image, AMARK_NODE_TEXT, "b");
    test_link(paragraph, AMARK_NODE_IMAGE, "data:image/png;base64,AAAA", "");

    test_check_render(paragraph, "<p><a href=\"\" title=\"t\">a</a><img src=\"\" alt=\"b\" title=\"u\" />"
                                 "<img src=\"data:image/png;base64,AAAA\" alt=\"\" /></p>\n");

    amark_html_options_init(&opts);
    opts.allow_dangerous_urls = true;
    test_check_render_opts(paragraph, &opts,
                           "<p><a href=\"javascript:alert(1)\" title=\"t\">a</a>"
                           "<img src=\"JavaScript:x%20y\" alt=\"b\" title=\"u\" />"
                           "<img src=\"data:image/png;base64,AAAA\" alt=\"\" /></p>\n");

    amark_node_destroy(paragraph);
}

/* clang-format off */
NAOS_SUITE(html_inline,
    NAOS_ADD_TEST(text_is_escaped),
    NAOS_ADD_TEST(code_span_wraps_escaped_literal),
    NAOS_ADD_TEST(emphasis_and_strong_wrap_children),
    NAOS_ADD_TEST(line_break_outputs_br),
    NAOS_ADD_TEST(soft_break_modes),
    NAOS_ADD_TEST(html_inline_raw_and_omitted),
    NAOS_ADD_TEST(link_with_and_without_title),
    NAOS_ADD_TEST(link_special_characters),
    NAOS_ADD_TEST(image_attribute_order),
    NAOS_ADD_TEST(image_alt_flattening),
    NAOS_ADD_TEST(dangerous_urls_in_link_and_image)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(html_inline)
)
/* clang-format on */
