/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * CommonMark 仕様の代表例との一致を確かめる適合テスト（レンダラ単体での回帰検出）。
 *
 * 出典: CommonMark Spec 0.31.2（2024-01-28）、John MacFarlane 著
 *       https://spec.commonmark.org/0.31.2/
 *       https://raw.githubusercontent.com/commonmark/commonmark-spec/0.31.2/spec.txt
 * ライセンス: 仕様は Creative Commons Attribution-ShareAlike 4.0 International（CC BY-SA 4.0、
 *             https://creativecommons.org/licenses/by-sa/4.0/）で提供される。本ファイルの期待 HTML は
 *             仕様の例から転記したもので、その部分は同ライセンスに従う。
 *
 * 各テスト example_NNN は仕様の例番号 NNN（仕様の例の出現順に 1 から数えた番号）に対応する。各例の
 * Markdown を仕様どおりに解釈した結果と同じ構造・値の木を手組みし（バックスラッシュエスケープは除去済み、
 * エンティティは復号済み、リンク先は書かれたまま）、仕様から転記した期待 HTML と正規化なしでバイト比較する。
 * 仕様の `→` はタブを表す。
 *
 * - 生 HTML と危険な URL を許可し他は既定の設定で、全例が一致すること（9.1）
 * - 生 HTML・危険な URL を含まない例は、既定の設定でも一致すること（9.2）
 * - 書式（タグの綴り、属性の順序、空要素の形、改行の位置）は期待 HTML のバイト列で固定する（9.3）
 *
 * 全仕様例による適合テストは commonmark が所有する。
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
#include <stdint.h>
#include <string.h>

/* 例が生 HTML を含むか（含む例は既定の設定での比較を行わない） */
enum
{
    TEST_SAFE = 0,
    TEST_RAW_HTML = 1
};

/* opts（NULL は既定）で root を空のバッファへ描画し、expected とバイト単位で一致することを確かめる */
static void test_check_render(const amark_node_t *root, const amark_html_options_t *opts, const char *expected)
{
    amark_buffer_t out;

    amark_buffer_init(&out);
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_render(root, opts, &out));
    NAOS_CHECK_MEM_EQ(expected, strlen(expected), out.data, out.len);
    amark_buffer_deinit(&out);
}

/*
 * doc を生 HTML と危険な URL を許可した設定で描画して expected と比べ（9.1）、raw が TEST_SAFE なら
 * 既定の設定でも比べる（9.2）。その後 doc を破棄する
 */
static void test_check_example(amark_node_t *doc, const char *expected, int raw)
{
    amark_html_options_t opts;

    amark_html_options_init(&opts);
    opts.allow_raw_html = true;
    opts.allow_dangerous_urls = true;
    test_check_render(doc, &opts, expected);

    if (raw == TEST_SAFE)
    {
        test_check_render(doc, NULL, expected);
    }

    amark_node_destroy(doc);
}

/* 空の document を作る */
static amark_node_t *test_document(void)
{
    amark_node_t *doc = test_tree_node(AMARK_NODE_DOCUMENT);

    NAOS_REQUIRE_NOT_NULL(doc);

    return doc;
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

/* text を parent の末尾に加える */
static void test_text(amark_node_t *parent, const char *text)
{
    test_literal(parent, AMARK_NODE_TEXT, text);
}

/* text を 1 つ持つ種別 type の子（paragraph、emphasis など）を parent の末尾に加えて子を返す */
static amark_node_t *test_wrap(amark_node_t *parent, amark_node_type_t type, const char *text)
{
    amark_node_t *child = test_child(parent, type);

    test_text(child, text);

    return child;
}

/* text を 1 つ持つ段落を parent の末尾に加えて段落を返す */
static amark_node_t *test_paragraph(amark_node_t *parent, const char *text)
{
    return test_wrap(parent, AMARK_NODE_PARAGRAPH, text);
}

/* レベル level の見出しを parent の末尾に加えて見出しを返す */
static amark_node_t *test_heading(amark_node_t *parent, int level)
{
    amark_node_t *heading = test_child(parent, AMARK_NODE_HEADING);

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_heading_level(heading, level));

    return heading;
}

/* 種別・開始番号・tight を設定した list を parent の末尾に加えて list を返す */
static amark_node_t *test_list(amark_node_t *parent, amark_node_list_type_t type, uint32_t start, bool tight)
{
    amark_node_t *list = test_child(parent, AMARK_NODE_LIST);

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_list_type(list, type));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_list_start(list, start));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_list_tight(list, tight));

    return list;
}

/* text を 1 つ持つ段落だけを含む item を list の末尾に加えて item を返す */
static amark_node_t *test_item(amark_node_t *list, const char *text)
{
    amark_node_t *item = test_child(list, AMARK_NODE_ITEM);

    test_paragraph(item, text);

    return item;
}

/* info と literal を設定した code block を parent の末尾に加える */
static void test_code_block(amark_node_t *parent, const char *info, const char *literal)
{
    amark_node_t *code = test_tree_literal(AMARK_NODE_CODE_BLOCK, literal);

    NAOS_REQUIRE_NOT_NULL(code);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_info(code, amark_slice_from_cstr(info)));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(parent, code));
}

/* link または image の子を parent の末尾に加えて子を返す */
static amark_node_t *test_link(amark_node_t *parent, amark_node_type_t type, const char *url, const char *title)
{
    amark_node_t *link = test_tree_link(type, url, title);

    NAOS_REQUIRE_NOT_NULL(test_tree_add(parent, link));

    return link;
}

/* ## Backslash escapes */

/* \!\"\#\$\%\&\'\(\)\*\+\,\-\.\/\:\;\<\=\>\?\@\[\\\]\^\_\`\{\|\}\~ */
NAOS_TEST(example_012)
{
    amark_node_t *doc = test_document();

    test_paragraph(doc, "!\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~");
    test_check_example(doc, "<p>!&quot;#$%&amp;'()*+,-./:;&lt;=&gt;?@[\\]^_`{|}~</p>\n", TEST_SAFE);
}

/* [foo](/bar\* "ti\*tle") */
NAOS_TEST(example_022)
{
    amark_node_t *doc = test_document();
    amark_node_t *paragraph = test_child(doc, AMARK_NODE_PARAGRAPH);

    test_text(test_link(paragraph, AMARK_NODE_LINK, "/bar*", "ti*tle"), "foo");
    test_check_example(doc, "<p><a href=\"/bar*\" title=\"ti*tle\">foo</a></p>\n", TEST_SAFE);
}

/* ``` foo\+bar / foo / ``` */
NAOS_TEST(example_024)
{
    amark_node_t *doc = test_document();

    test_code_block(doc, "foo+bar", "foo\n");
    test_check_example(doc, "<pre><code class=\"language-foo+bar\">foo\n</code></pre>\n", TEST_SAFE);
}

/* ## Entity and numeric character references */

/* &nbsp; &amp; &copy; &AElig; &Dcaron; / &frac34; &HilbertSpace; &DifferentialD; / &ClockwiseContourIntegral; &ngE; */
NAOS_TEST(example_025)
{
    amark_node_t *doc = test_document();
    amark_node_t *paragraph = test_child(doc, AMARK_NODE_PARAGRAPH);

    test_text(paragraph, "\xc2\xa0 & \xc2\xa9 \xc3\x86 \xc4\x8e");
    test_child(paragraph, AMARK_NODE_SOFT_BREAK);
    test_text(paragraph, "\xc2\xbe \xe2\x84\x8b \xe2\x85\x86");
    test_child(paragraph, AMARK_NODE_SOFT_BREAK);
    test_text(paragraph, "\xe2\x88\xb2 \xe2\x89\xa7\xcc\xb8");
    test_check_example(doc,
                       "<p>\xc2\xa0 &amp; \xc2\xa9 \xc3\x86 \xc4\x8e\n"
                       "\xc2\xbe \xe2\x84\x8b \xe2\x85\x86\n"
                       "\xe2\x88\xb2 \xe2\x89\xa7\xcc\xb8</p>\n",
                       TEST_SAFE);
}

/* [foo](/f&ouml;&ouml; "f&ouml;&ouml;") */
NAOS_TEST(example_032)
{
    amark_node_t *doc = test_document();
    amark_node_t *paragraph = test_child(doc, AMARK_NODE_PARAGRAPH);

    test_text(test_link(paragraph, AMARK_NODE_LINK, "/f\xc3\xb6\xc3\xb6", "f\xc3\xb6\xc3\xb6"), "foo");
    test_check_example(doc, "<p><a href=\"/f%C3%B6%C3%B6\" title=\"f\xc3\xb6\xc3\xb6\">foo</a></p>\n", TEST_SAFE);
}

/* ``` f&ouml;&ouml; / foo / ``` */
NAOS_TEST(example_034)
{
    amark_node_t *doc = test_document();

    test_code_block(doc, "f\xc3\xb6\xc3\xb6", "foo\n");
    test_check_example(doc, "<pre><code class=\"language-f\xc3\xb6\xc3\xb6\">foo\n</code></pre>\n", TEST_SAFE);
}

/* &#42;foo&#42; / *foo* */
NAOS_TEST(example_037)
{
    amark_node_t *doc = test_document();
    amark_node_t *paragraph = test_child(doc, AMARK_NODE_PARAGRAPH);

    test_text(paragraph, "*foo*");
    test_child(paragraph, AMARK_NODE_SOFT_BREAK);
    test_wrap(paragraph, AMARK_NODE_EMPHASIS, "foo");
    test_check_example(doc, "<p>*foo*\n<em>foo</em></p>\n", TEST_SAFE);
}

/* ## Thematic breaks */

/* *** / --- / ___ */
NAOS_TEST(example_043)
{
    amark_node_t *doc = test_document();

    test_child(doc, AMARK_NODE_THEMATIC_BREAK);
    test_child(doc, AMARK_NODE_THEMATIC_BREAK);
    test_child(doc, AMARK_NODE_THEMATIC_BREAK);
    test_check_example(doc, "<hr />\n<hr />\n<hr />\n", TEST_SAFE);
}

/* ## ATX headings */

/* # foo / ## foo / ... / ###### foo */
NAOS_TEST(example_062)
{
    amark_node_t *doc = test_document();
    int level = 0;

    for (level = 1; level <= 6; ++level)
    {
        test_text(test_heading(doc, level), "foo");
    }

    test_check_example(doc, "<h1>foo</h1>\n<h2>foo</h2>\n<h3>foo</h3>\n<h4>foo</h4>\n<h5>foo</h5>\n<h6>foo</h6>\n",
                       TEST_SAFE);
}

/* ## Setext headings */

/* Foo *bar* / ========= / (空行) / Foo *bar* / --------- */
NAOS_TEST(example_080)
{
    amark_node_t *doc = test_document();
    amark_node_t *heading = test_heading(doc, 1);

    test_text(heading, "Foo ");
    test_wrap(heading, AMARK_NODE_EMPHASIS, "bar");
    heading = test_heading(doc, 2);
    test_text(heading, "Foo ");
    test_wrap(heading, AMARK_NODE_EMPHASIS, "bar");
    test_check_example(doc, "<h1>Foo <em>bar</em></h1>\n<h2>Foo <em>bar</em></h2>\n", TEST_SAFE);
}

/* ## Indented code blocks */

/* "    a simple" / "      indented code block" */
NAOS_TEST(example_107)
{
    amark_node_t *doc = test_document();

    test_code_block(doc, "", "a simple\n  indented code block\n");
    test_check_example(doc, "<pre><code>a simple\n  indented code block\n</code></pre>\n", TEST_SAFE);
}

/* ## Fenced code blocks */

/* ``` / < / " >" / ``` */
NAOS_TEST(example_119)
{
    amark_node_t *doc = test_document();

    test_code_block(doc, "", "<\n >\n");
    test_check_example(doc, "<pre><code>&lt;\n &gt;\n</code></pre>\n", TEST_SAFE);
}

/* ```ruby / def foo(x) / "  return 3" / end / ``` */
NAOS_TEST(example_142)
{
    amark_node_t *doc = test_document();

    test_code_block(doc, "ruby", "def foo(x)\n  return 3\nend\n");
    test_check_example(doc, "<pre><code class=\"language-ruby\">def foo(x)\n  return 3\nend\n</code></pre>\n",
                       TEST_SAFE);
}

/* ~~~~    ruby startline=3 $%@#$ / def foo(x) / "  return 3" / end / ~~~~~~~ */
NAOS_TEST(example_143)
{
    amark_node_t *doc = test_document();

    test_code_block(doc, "ruby startline=3 $%@#$", "def foo(x)\n  return 3\nend\n");
    test_check_example(doc, "<pre><code class=\"language-ruby\">def foo(x)\n  return 3\nend\n</code></pre>\n",
                       TEST_SAFE);
}

/* ````; / ```` */
NAOS_TEST(example_144)
{
    amark_node_t *doc = test_document();

    test_code_block(doc, ";", "");
    test_check_example(doc, "<pre><code class=\"language-;\"></code></pre>\n", TEST_SAFE);
}

/* ## HTML blocks */

/* <table><tr><td> / <pre> / **Hello**, / (空行) / _world_. / </pre> / </td></tr></table> */
NAOS_TEST(example_148)
{
    amark_node_t *doc = test_document();
    amark_node_t *paragraph = NULL;

    test_literal(doc, AMARK_NODE_HTML_BLOCK, "<table><tr><td>\n<pre>\n**Hello**,\n");
    paragraph = test_child(doc, AMARK_NODE_PARAGRAPH);
    test_wrap(paragraph, AMARK_NODE_EMPHASIS, "world");
    test_text(paragraph, ".");
    test_child(paragraph, AMARK_NODE_SOFT_BREAK);
    test_literal(paragraph, AMARK_NODE_HTML_INLINE, "</pre>");
    test_literal(doc, AMARK_NODE_HTML_BLOCK, "</td></tr></table>\n");
    test_check_example(doc, "<table><tr><td>\n<pre>\n**Hello**,\n<p><em>world</em>.\n</pre></p>\n</td></tr></table>\n",
                       TEST_RAW_HTML);
}

/* <table> / "  <tr>" / "    <td>" / "           hi" / "    </td>" / "  </tr>" / </table> / (空行) / okay. */
NAOS_TEST(example_149)
{
    amark_node_t *doc = test_document();

    test_literal(doc, AMARK_NODE_HTML_BLOCK,
                 "<table>\n  <tr>\n    <td>\n           hi\n    </td>\n  </tr>\n</table>\n");
    test_paragraph(doc, "okay.");
    test_check_example(doc, "<table>\n  <tr>\n    <td>\n           hi\n    </td>\n  </tr>\n</table>\n<p>okay.</p>\n",
                       TEST_RAW_HTML);
}

/* <DIV CLASS="foo"> / (空行) / *Markdown* / (空行) / </DIV> */
NAOS_TEST(example_152)
{
    amark_node_t *doc = test_document();
    amark_node_t *paragraph = NULL;

    test_literal(doc, AMARK_NODE_HTML_BLOCK, "<DIV CLASS=\"foo\">\n");
    paragraph = test_child(doc, AMARK_NODE_PARAGRAPH);
    test_wrap(paragraph, AMARK_NODE_EMPHASIS, "Markdown");
    test_literal(doc, AMARK_NODE_HTML_BLOCK, "</DIV>\n");
    test_check_example(doc, "<DIV CLASS=\"foo\">\n<p><em>Markdown</em></p>\n</DIV>\n", TEST_RAW_HTML);
}

/* ## Paragraphs */

/* aaa / (空行) / bbb */
NAOS_TEST(example_219)
{
    amark_node_t *doc = test_document();

    test_paragraph(doc, "aaa");
    test_paragraph(doc, "bbb");
    test_check_example(doc, "<p>aaa</p>\n<p>bbb</p>\n", TEST_SAFE);
}

/* ## Block quotes */

/* > # Foo / > bar / > baz */
NAOS_TEST(example_228)
{
    amark_node_t *doc = test_document();
    amark_node_t *quote = test_child(doc, AMARK_NODE_BLOCK_QUOTE);
    amark_node_t *paragraph = NULL;

    test_text(test_heading(quote, 1), "Foo");
    paragraph = test_paragraph(quote, "bar");
    test_child(paragraph, AMARK_NODE_SOFT_BREAK);
    test_text(paragraph, "baz");
    test_check_example(doc, "<blockquote>\n<h1>Foo</h1>\n<p>bar\nbaz</p>\n</blockquote>\n", TEST_SAFE);
}

/* ## List items */

/* 1.  A paragraph / "    with two lines." / (空行) / "        indented code" / (空行) / "    > A block quote." */
NAOS_TEST(example_254)
{
    amark_node_t *doc = test_document();
    amark_node_t *list = test_list(doc, AMARK_NODE_LIST_ORDERED, 1, false);
    amark_node_t *item = test_child(list, AMARK_NODE_ITEM);
    amark_node_t *paragraph = test_paragraph(item, "A paragraph");

    test_child(paragraph, AMARK_NODE_SOFT_BREAK);
    test_text(paragraph, "with two lines.");
    test_code_block(item, "", "indented code\n");
    test_paragraph(test_child(item, AMARK_NODE_BLOCK_QUOTE), "A block quote.");
    test_check_example(doc,
                       "<ol>\n<li>\n<p>A paragraph\nwith two lines.</p>\n<pre><code>indented code\n</code></pre>\n"
                       "<blockquote>\n<p>A block quote.</p>\n</blockquote>\n</li>\n</ol>\n",
                       TEST_SAFE);
}

/* 123456789. ok */
NAOS_TEST(example_265)
{
    amark_node_t *doc = test_document();

    test_item(test_list(doc, AMARK_NODE_LIST_ORDERED, 123456789u, true), "ok");
    test_check_example(doc, "<ol start=\"123456789\">\n<li>ok</li>\n</ol>\n", TEST_SAFE);
}

/* 0. ok */
NAOS_TEST(example_267)
{
    amark_node_t *doc = test_document();

    test_item(test_list(doc, AMARK_NODE_LIST_ORDERED, 0, true), "ok");
    test_check_example(doc, "<ol start=\"0\">\n<li>ok</li>\n</ol>\n", TEST_SAFE);
}

/* - / "  foo" / - / "  ```" / "  bar" / "  ```" / - / "      baz" */
NAOS_TEST(example_278)
{
    amark_node_t *doc = test_document();
    amark_node_t *list = test_list(doc, AMARK_NODE_LIST_BULLET, 1, true);

    test_item(list, "foo");
    test_code_block(test_child(list, AMARK_NODE_ITEM), "", "bar\n");
    test_code_block(test_child(list, AMARK_NODE_ITEM), "", "baz\n");
    test_check_example(doc,
                       "<ul>\n<li>foo</li>\n<li>\n<pre><code>bar\n</code></pre>\n</li>\n<li>\n<pre><code>baz\n"
                       "</code></pre>\n</li>\n</ul>\n",
                       TEST_SAFE);
}

/* - / (空行) / "  foo" */
NAOS_TEST(example_280)
{
    amark_node_t *doc = test_document();

    test_child(test_list(doc, AMARK_NODE_LIST_BULLET, 1, true), AMARK_NODE_ITEM);
    test_paragraph(doc, "foo");
    test_check_example(doc, "<ul>\n<li></li>\n</ul>\n<p>foo</p>\n", TEST_SAFE);
}

/* - foo / "  - bar" / "    - baz" / "      - boo" */
NAOS_TEST(example_294)
{
    amark_node_t *doc = test_document();
    amark_node_t *item = test_item(test_list(doc, AMARK_NODE_LIST_BULLET, 1, true), "foo");

    item = test_item(test_list(item, AMARK_NODE_LIST_BULLET, 1, true), "bar");
    item = test_item(test_list(item, AMARK_NODE_LIST_BULLET, 1, true), "baz");
    test_item(test_list(item, AMARK_NODE_LIST_BULLET, 1, true), "boo");
    test_check_example(doc,
                       "<ul>\n<li>foo\n<ul>\n<li>bar\n<ul>\n<li>baz\n<ul>\n<li>boo</li>\n</ul>\n</li>\n</ul>\n</li>\n"
                       "</ul>\n</li>\n</ul>\n",
                       TEST_SAFE);
}

/* ## Lists */

/* - foo / - bar / + baz */
NAOS_TEST(example_301)
{
    amark_node_t *doc = test_document();
    amark_node_t *list = test_list(doc, AMARK_NODE_LIST_BULLET, 1, true);

    test_item(list, "foo");
    test_item(list, "bar");
    test_item(test_list(doc, AMARK_NODE_LIST_BULLET, 1, true), "baz");
    test_check_example(doc, "<ul>\n<li>foo</li>\n<li>bar</li>\n</ul>\n<ul>\n<li>baz</li>\n</ul>\n", TEST_SAFE);
}

/* - foo / (空行) / - bar / (空行) / (空行) / - baz */
NAOS_TEST(example_306)
{
    amark_node_t *doc = test_document();
    amark_node_t *list = test_list(doc, AMARK_NODE_LIST_BULLET, 1, false);

    test_item(list, "foo");
    test_item(list, "bar");
    test_item(list, "baz");
    test_check_example(doc, "<ul>\n<li>\n<p>foo</p>\n</li>\n<li>\n<p>bar</p>\n</li>\n<li>\n<p>baz</p>\n</li>\n</ul>\n",
                       TEST_SAFE);
}

/* - foo / - bar / (空行) / <!-- --> / (空行) / - baz / - bim */
NAOS_TEST(example_308)
{
    amark_node_t *doc = test_document();
    amark_node_t *list = test_list(doc, AMARK_NODE_LIST_BULLET, 1, true);

    test_item(list, "foo");
    test_item(list, "bar");
    test_literal(doc, AMARK_NODE_HTML_BLOCK, "<!-- -->\n");
    list = test_list(doc, AMARK_NODE_LIST_BULLET, 1, true);
    test_item(list, "baz");
    test_item(list, "bim");
    test_check_example(doc,
                       "<ul>\n<li>foo</li>\n<li>bar</li>\n</ul>\n<!-- -->\n<ul>\n<li>baz</li>\n<li>bim</li>\n</ul>\n",
                       TEST_RAW_HTML);
}

/* - a / "  - b" / "  - c" / (空行) / - d / "  - e" / "  - f" */
NAOS_TEST(example_326)
{
    amark_node_t *doc = test_document();
    amark_node_t *outer = test_list(doc, AMARK_NODE_LIST_BULLET, 1, false);
    amark_node_t *inner = test_list(test_item(outer, "a"), AMARK_NODE_LIST_BULLET, 1, true);

    test_item(inner, "b");
    test_item(inner, "c");
    inner = test_list(test_item(outer, "d"), AMARK_NODE_LIST_BULLET, 1, true);
    test_item(inner, "e");
    test_item(inner, "f");
    test_check_example(doc,
                       "<ul>\n<li>\n<p>a</p>\n<ul>\n<li>b</li>\n<li>c</li>\n</ul>\n</li>\n<li>\n<p>d</p>\n<ul>\n"
                       "<li>e</li>\n<li>f</li>\n</ul>\n</li>\n</ul>\n",
                       TEST_SAFE);
}

/* ## Code spans */

/* `foo` */
NAOS_TEST(example_328)
{
    amark_node_t *doc = test_document();

    test_literal(test_child(doc, AMARK_NODE_PARAGRAPH), AMARK_NODE_CODE, "foo");
    test_check_example(doc, "<p><code>foo</code></p>\n", TEST_SAFE);
}

/* `` foo ` bar `` */
NAOS_TEST(example_329)
{
    amark_node_t *doc = test_document();

    test_literal(test_child(doc, AMARK_NODE_PARAGRAPH), AMARK_NODE_CODE, "foo ` bar");
    test_check_example(doc, "<p><code>foo ` bar</code></p>\n", TEST_SAFE);
}

/* `foo\`bar` */
NAOS_TEST(example_338)
{
    amark_node_t *doc = test_document();
    amark_node_t *paragraph = test_child(doc, AMARK_NODE_PARAGRAPH);

    test_literal(paragraph, AMARK_NODE_CODE, "foo\\");
    test_text(paragraph, "bar`");
    test_check_example(doc, "<p><code>foo\\</code>bar`</p>\n", TEST_SAFE);
}

/* ## Emphasis and strong emphasis */

/* *foo bar* */
NAOS_TEST(example_350)
{
    amark_node_t *doc = test_document();

    test_wrap(test_child(doc, AMARK_NODE_PARAGRAPH), AMARK_NODE_EMPHASIS, "foo bar");
    test_check_example(doc, "<p><em>foo bar</em></p>\n", TEST_SAFE);
}

/* *foo **bar** baz* */
NAOS_TEST(example_410)
{
    amark_node_t *doc = test_document();
    amark_node_t *emphasis = test_child(test_child(doc, AMARK_NODE_PARAGRAPH), AMARK_NODE_EMPHASIS);

    test_text(emphasis, "foo ");
    test_wrap(emphasis, AMARK_NODE_STRONG, "bar");
    test_text(emphasis, " baz");
    test_check_example(doc, "<p><em>foo <strong>bar</strong> baz</em></p>\n", TEST_SAFE);
}

/* ***foo** bar* */
NAOS_TEST(example_413)
{
    amark_node_t *doc = test_document();
    amark_node_t *emphasis = test_child(test_child(doc, AMARK_NODE_PARAGRAPH), AMARK_NODE_EMPHASIS);

    test_wrap(emphasis, AMARK_NODE_STRONG, "foo");
    test_text(emphasis, " bar");
    test_check_example(doc, "<p><em><strong>foo</strong> bar</em></p>\n", TEST_SAFE);
}

/* *foo **bar *baz* bim** bop* */
NAOS_TEST(example_418)
{
    amark_node_t *doc = test_document();
    amark_node_t *emphasis = test_child(test_child(doc, AMARK_NODE_PARAGRAPH), AMARK_NODE_EMPHASIS);
    amark_node_t *strong = NULL;

    test_text(emphasis, "foo ");
    strong = test_wrap(emphasis, AMARK_NODE_STRONG, "bar ");
    test_wrap(strong, AMARK_NODE_EMPHASIS, "baz");
    test_text(strong, " bim");
    test_text(emphasis, " bop");
    test_check_example(doc, "<p><em>foo <strong>bar <em>baz</em> bim</strong> bop</em></p>\n", TEST_SAFE);
}

/* ## Links */

/* [link](/uri "title") */
NAOS_TEST(example_482)
{
    amark_node_t *doc = test_document();

    test_text(test_link(test_child(doc, AMARK_NODE_PARAGRAPH), AMARK_NODE_LINK, "/uri", "title"), "link");
    test_check_example(doc, "<p><a href=\"/uri\" title=\"title\">link</a></p>\n", TEST_SAFE);
}

/* [link]() */
NAOS_TEST(example_485)
{
    amark_node_t *doc = test_document();

    test_text(test_link(test_child(doc, AMARK_NODE_PARAGRAPH), AMARK_NODE_LINK, "", ""), "link");
    test_check_example(doc, "<p><a href=\"\">link</a></p>\n", TEST_SAFE);
}

/* [link](#fragment) / (空行) / [link](https://example.com#fragment) / (空行) / [link](https://example.com?foo=3#frag)
 */
NAOS_TEST(example_501)
{
    amark_node_t *doc = test_document();

    test_text(test_link(test_child(doc, AMARK_NODE_PARAGRAPH), AMARK_NODE_LINK, "#fragment", ""), "link");
    test_text(test_link(test_child(doc, AMARK_NODE_PARAGRAPH), AMARK_NODE_LINK, "https://example.com#fragment", ""),
              "link");
    test_text(test_link(test_child(doc, AMARK_NODE_PARAGRAPH), AMARK_NODE_LINK, "https://example.com?foo=3#frag", ""),
              "link");
    test_check_example(
        doc,
        "<p><a href=\"#fragment\">link</a></p>\n<p><a href=\"https://example.com#fragment\">link</a></p>\n"
        "<p><a href=\"https://example.com?foo=3#frag\">link</a></p>\n",
        TEST_SAFE);
}

/* [link](foo\bar) */
NAOS_TEST(example_502)
{
    amark_node_t *doc = test_document();

    test_text(test_link(test_child(doc, AMARK_NODE_PARAGRAPH), AMARK_NODE_LINK, "foo\\bar", ""), "link");
    test_check_example(doc, "<p><a href=\"foo%5Cbar\">link</a></p>\n", TEST_SAFE);
}

/* [link](foo%20b&auml;) */
NAOS_TEST(example_503)
{
    amark_node_t *doc = test_document();

    test_text(test_link(test_child(doc, AMARK_NODE_PARAGRAPH), AMARK_NODE_LINK, "foo%20b\xc3\xa4", ""), "link");
    test_check_example(doc, "<p><a href=\"foo%20b%C3%A4\">link</a></p>\n", TEST_SAFE);
}

/* [link]("title") */
NAOS_TEST(example_504)
{
    amark_node_t *doc = test_document();

    test_text(test_link(test_child(doc, AMARK_NODE_PARAGRAPH), AMARK_NODE_LINK, "\"title\"", ""), "link");
    test_check_example(doc, "<p><a href=\"%22title%22\">link</a></p>\n", TEST_SAFE);
}

/* [link](/url "title \"&quot;") */
NAOS_TEST(example_506)
{
    amark_node_t *doc = test_document();

    test_text(test_link(test_child(doc, AMARK_NODE_PARAGRAPH), AMARK_NODE_LINK, "/url", "title \"\""), "link");
    test_check_example(doc, "<p><a href=\"/url\" title=\"title &quot;&quot;\">link</a></p>\n", TEST_SAFE);
}

/* [link](/url "title")（/url の直後は U+00A0） */
NAOS_TEST(example_507)
{
    amark_node_t *doc = test_document();

    test_text(test_link(test_child(doc, AMARK_NODE_PARAGRAPH), AMARK_NODE_LINK, "/url\xc2\xa0\"title\"", ""), "link");
    test_check_example(doc, "<p><a href=\"/url%C2%A0%22title%22\">link</a></p>\n", TEST_SAFE);
}

/* [link](/url 'title "and" title') */
NAOS_TEST(example_509)
{
    amark_node_t *doc = test_document();

    test_text(test_link(test_child(doc, AMARK_NODE_PARAGRAPH), AMARK_NODE_LINK, "/url", "title \"and\" title"), "link");
    test_check_example(doc, "<p><a href=\"/url\" title=\"title &quot;and&quot; title\">link</a></p>\n", TEST_SAFE);
}

/* ## Images */

/* ![foo](/url "title") */
NAOS_TEST(example_572)
{
    amark_node_t *doc = test_document();

    test_text(test_link(test_child(doc, AMARK_NODE_PARAGRAPH), AMARK_NODE_IMAGE, "/url", "title"), "foo");
    test_check_example(doc, "<p><img src=\"/url\" alt=\"foo\" title=\"title\" /></p>\n", TEST_SAFE);
}

/* ![foo *bar*] / (空行) / [foo *bar*]: train.jpg "train & tracks" */
NAOS_TEST(example_573)
{
    amark_node_t *doc = test_document();
    amark_node_t *image =
        test_link(test_child(doc, AMARK_NODE_PARAGRAPH), AMARK_NODE_IMAGE, "train.jpg", "train & tracks");

    test_text(image, "foo ");
    test_wrap(image, AMARK_NODE_EMPHASIS, "bar");
    test_check_example(doc, "<p><img src=\"train.jpg\" alt=\"foo bar\" title=\"train &amp; tracks\" /></p>\n",
                       TEST_SAFE);
}

/* ![foo ![bar](/url)](/url2) */
NAOS_TEST(example_574)
{
    amark_node_t *doc = test_document();
    amark_node_t *image = test_link(test_child(doc, AMARK_NODE_PARAGRAPH), AMARK_NODE_IMAGE, "/url2", "");

    test_text(image, "foo ");
    test_text(test_link(image, AMARK_NODE_IMAGE, "/url", ""), "bar");
    test_check_example(doc, "<p><img src=\"/url2\" alt=\"foo bar\" /></p>\n", TEST_SAFE);
}

/* ## Autolinks */

/* <http://foo.bar.baz> */
NAOS_TEST(example_594)
{
    amark_node_t *doc = test_document();

    test_text(test_link(test_child(doc, AMARK_NODE_PARAGRAPH), AMARK_NODE_LINK, "http://foo.bar.baz", ""),
              "http://foo.bar.baz");
    test_check_example(doc, "<p><a href=\"http://foo.bar.baz\">http://foo.bar.baz</a></p>\n", TEST_SAFE);
}

/* <https://foo.bar.baz/test?q=hello&id=22&boolean> */
NAOS_TEST(example_595)
{
    amark_node_t *doc = test_document();
    const char *url = "https://foo.bar.baz/test?q=hello&id=22&boolean";

    test_text(test_link(test_child(doc, AMARK_NODE_PARAGRAPH), AMARK_NODE_LINK, url, ""), url);
    test_check_example(doc,
                       "<p><a href=\"https://foo.bar.baz/test?q=hello&amp;id=22&amp;boolean\">"
                       "https://foo.bar.baz/test?q=hello&amp;id=22&amp;boolean</a></p>\n",
                       TEST_SAFE);
}

/* <https://example.com/\[\> */
NAOS_TEST(example_603)
{
    amark_node_t *doc = test_document();
    const char *url = "https://example.com/\\[\\";

    test_text(test_link(test_child(doc, AMARK_NODE_PARAGRAPH), AMARK_NODE_LINK, url, ""), url);
    test_check_example(doc, "<p><a href=\"https://example.com/%5C%5B%5C\">https://example.com/\\[\\</a></p>\n",
                       TEST_SAFE);
}

/* ## Raw HTML */

/* <a><bab><c2c> */
NAOS_TEST(example_613)
{
    amark_node_t *doc = test_document();
    amark_node_t *paragraph = test_child(doc, AMARK_NODE_PARAGRAPH);

    test_literal(paragraph, AMARK_NODE_HTML_INLINE, "<a>");
    test_literal(paragraph, AMARK_NODE_HTML_INLINE, "<bab>");
    test_literal(paragraph, AMARK_NODE_HTML_INLINE, "<c2c>");
    test_check_example(doc, "<p><a><bab><c2c></p>\n", TEST_RAW_HTML);
}

/* <a foo="bar" bam = 'baz <em>"</em>' / _boolean zoop:33=zoop:33 /> */
NAOS_TEST(example_616)
{
    amark_node_t *doc = test_document();

    test_literal(test_child(doc, AMARK_NODE_PARAGRAPH), AMARK_NODE_HTML_INLINE,
                 "<a foo=\"bar\" bam = 'baz <em>\"</em>'\n_boolean zoop:33=zoop:33 />");
    test_check_example(doc, "<p><a foo=\"bar\" bam = 'baz <em>\"</em>'\n_boolean zoop:33=zoop:33 /></p>\n",
                       TEST_RAW_HTML);
}

/* foo <!--> foo --> / (空行) / foo <!---> foo --> */
NAOS_TEST(example_626)
{
    amark_node_t *doc = test_document();
    amark_node_t *paragraph = test_paragraph(doc, "foo ");

    test_literal(paragraph, AMARK_NODE_HTML_INLINE, "<!-->");
    test_text(paragraph, " foo -->");
    paragraph = test_paragraph(doc, "foo ");
    test_literal(paragraph, AMARK_NODE_HTML_INLINE, "<!--->");
    test_text(paragraph, " foo -->");
    test_check_example(doc, "<p>foo <!--> foo --&gt;</p>\n<p>foo <!---> foo --&gt;</p>\n", TEST_RAW_HTML);
}

/* foo <![CDATA[>&<]]> */
NAOS_TEST(example_629)
{
    amark_node_t *doc = test_document();

    test_literal(test_paragraph(doc, "foo "), AMARK_NODE_HTML_INLINE, "<![CDATA[>&<]]>");
    test_check_example(doc, "<p>foo <![CDATA[>&<]]></p>\n", TEST_RAW_HTML);
}

/* <a href="\""> （生 HTML にならない） */
NAOS_TEST(example_632)
{
    amark_node_t *doc = test_document();

    test_paragraph(doc, "<a href=\"\"\">");
    test_check_example(doc, "<p>&lt;a href=&quot;&quot;&quot;&gt;</p>\n", TEST_SAFE);
}

/* ## Hard line breaks */

/* "foo  " / baz */
NAOS_TEST(example_633)
{
    amark_node_t *doc = test_document();
    amark_node_t *paragraph = test_paragraph(doc, "foo");

    test_child(paragraph, AMARK_NODE_LINE_BREAK);
    test_text(paragraph, "baz");
    test_check_example(doc, "<p>foo<br />\nbaz</p>\n", TEST_SAFE);
}

/* foo\ / baz */
NAOS_TEST(example_634)
{
    amark_node_t *doc = test_document();
    amark_node_t *paragraph = test_paragraph(doc, "foo");

    test_child(paragraph, AMARK_NODE_LINE_BREAK);
    test_text(paragraph, "baz");
    test_check_example(doc, "<p>foo<br />\nbaz</p>\n", TEST_SAFE);
}

/* ## Soft line breaks */

/* foo / baz */
NAOS_TEST(example_648)
{
    amark_node_t *doc = test_document();
    amark_node_t *paragraph = test_paragraph(doc, "foo");

    test_child(paragraph, AMARK_NODE_SOFT_BREAK);
    test_text(paragraph, "baz");
    test_check_example(doc, "<p>foo\nbaz</p>\n", TEST_SAFE);
}

/* ## Textual content */

/* hello $.;'there */
NAOS_TEST(example_650)
{
    amark_node_t *doc = test_document();

    test_paragraph(doc, "hello $.;'there");
    test_check_example(doc, "<p>hello $.;'there</p>\n", TEST_SAFE);
}

/* clang-format off */
NAOS_SUITE(html_commonmark,
    NAOS_ADD_TEST(example_012),
    NAOS_ADD_TEST(example_022),
    NAOS_ADD_TEST(example_024),
    NAOS_ADD_TEST(example_025),
    NAOS_ADD_TEST(example_032),
    NAOS_ADD_TEST(example_034),
    NAOS_ADD_TEST(example_037),
    NAOS_ADD_TEST(example_043),
    NAOS_ADD_TEST(example_062),
    NAOS_ADD_TEST(example_080),
    NAOS_ADD_TEST(example_107),
    NAOS_ADD_TEST(example_119),
    NAOS_ADD_TEST(example_142),
    NAOS_ADD_TEST(example_143),
    NAOS_ADD_TEST(example_144),
    NAOS_ADD_TEST(example_148),
    NAOS_ADD_TEST(example_149),
    NAOS_ADD_TEST(example_152),
    NAOS_ADD_TEST(example_219),
    NAOS_ADD_TEST(example_228),
    NAOS_ADD_TEST(example_254),
    NAOS_ADD_TEST(example_265),
    NAOS_ADD_TEST(example_267),
    NAOS_ADD_TEST(example_278),
    NAOS_ADD_TEST(example_280),
    NAOS_ADD_TEST(example_294),
    NAOS_ADD_TEST(example_301),
    NAOS_ADD_TEST(example_306),
    NAOS_ADD_TEST(example_308),
    NAOS_ADD_TEST(example_326),
    NAOS_ADD_TEST(example_328),
    NAOS_ADD_TEST(example_329),
    NAOS_ADD_TEST(example_338),
    NAOS_ADD_TEST(example_350),
    NAOS_ADD_TEST(example_410),
    NAOS_ADD_TEST(example_413),
    NAOS_ADD_TEST(example_418),
    NAOS_ADD_TEST(example_482),
    NAOS_ADD_TEST(example_485),
    NAOS_ADD_TEST(example_501),
    NAOS_ADD_TEST(example_502),
    NAOS_ADD_TEST(example_503),
    NAOS_ADD_TEST(example_504),
    NAOS_ADD_TEST(example_506),
    NAOS_ADD_TEST(example_507),
    NAOS_ADD_TEST(example_509),
    NAOS_ADD_TEST(example_572),
    NAOS_ADD_TEST(example_573),
    NAOS_ADD_TEST(example_574),
    NAOS_ADD_TEST(example_594),
    NAOS_ADD_TEST(example_595),
    NAOS_ADD_TEST(example_603),
    NAOS_ADD_TEST(example_613),
    NAOS_ADD_TEST(example_616),
    NAOS_ADD_TEST(example_626),
    NAOS_ADD_TEST(example_629),
    NAOS_ADD_TEST(example_632),
    NAOS_ADD_TEST(example_633),
    NAOS_ADD_TEST(example_634),
    NAOS_ADD_TEST(example_648),
    NAOS_ADD_TEST(example_650)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(html_commonmark)
)
/* clang-format on */
