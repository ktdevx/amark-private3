/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 標準ブロック種別の組み込み出力のテスト。block quote、箇条書きと番号付きの list（開始番号 0・1・2・
 * 999999999）、item、見出し 1〜6、thematic break、code block（info の空・1 語・複数語・タブ区切り・
 * `language-` 始まり・特殊文字）、HTML block（生 HTML の抑止と許可、前後の改行規則）、paragraph、
 * 空のコンテナ、行頭保証の位置、tight / loose の入れ子、部分木を起点にした tight 段落を確かめる。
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

/* out の内容が expected と一致することを確かめる */
static void test_check_out(const amark_buffer_t *out, const char *expected)
{
    NAOS_CHECK_MEM_EQ(expected, strlen(expected), out->data, out->len);
}

/* opts（NULL は既定）で root を空のバッファへ描画し、expected と一致することを確かめる */
static void test_check_render_opts(const amark_node_t *root, const amark_html_options_t *opts, const char *expected)
{
    amark_buffer_t out;

    amark_buffer_init(&out);
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_render(root, opts, &out));
    test_check_out(&out, expected);
    amark_buffer_deinit(&out);
}

/* 既定の設定で root を描画し、expected と一致することを確かめる */
static void test_check_render(const amark_node_t *root, const char *expected)
{
    test_check_render_opts(root, NULL, expected);
}

/* 種別 type の子を parent の末尾に加えて子を返す */
static amark_node_t *test_child(amark_node_t *parent, amark_node_type_t type)
{
    amark_node_t *child = test_tree_node(type);

    NAOS_REQUIRE_NOT_NULL(test_tree_add(parent, child));

    return child;
}

/* text を parent の末尾に加える */
static void test_text(amark_node_t *parent, const char *text)
{
    NAOS_REQUIRE_NOT_NULL(test_tree_add(parent, test_tree_literal(AMARK_NODE_TEXT, text)));
}

/* text を 1 つ持つ段落を parent の末尾に加えて段落を返す */
static amark_node_t *test_paragraph(amark_node_t *parent, const char *text)
{
    amark_node_t *paragraph = test_child(parent, AMARK_NODE_PARAGRAPH);

    test_text(paragraph, text);

    return paragraph;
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

/* info と literal を設定した code block を parent の末尾に加えて code block を返す */
static amark_node_t *test_code_block(amark_node_t *parent, const char *info, const char *literal)
{
    amark_node_t *code = test_tree_literal(AMARK_NODE_CODE_BLOCK, literal);

    NAOS_REQUIRE_NOT_NULL(code);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_info(code, amark_slice_from_cstr(info)));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(parent, code));

    return code;
}

/* 空の document を作る */
static amark_node_t *test_document(void)
{
    amark_node_t *doc = test_tree_node(AMARK_NODE_DOCUMENT);

    NAOS_REQUIRE_NOT_NULL(doc);

    return doc;
}

/* block quote は子を <blockquote>\n と </blockquote>\n で囲む。空でも開始と終了を出す（2.2、2.12） */
NAOS_TEST(block_quote_wraps_children)
{
    amark_node_t *doc = test_document();
    amark_node_t *quote = test_child(doc, AMARK_NODE_BLOCK_QUOTE);
    amark_node_t *inner = NULL;

    test_paragraph(quote, "a");
    inner = test_child(quote, AMARK_NODE_BLOCK_QUOTE);
    test_paragraph(inner, "b");
    test_child(doc, AMARK_NODE_BLOCK_QUOTE);

    test_check_render(doc, "<blockquote>\n<p>a</p>\n<blockquote>\n<p>b</p>\n</blockquote>\n</blockquote>\n"
                           "<blockquote>\n</blockquote>\n");

    amark_node_destroy(doc);
}

/* 箇条書きの list は <ul>\n と </ul>\n、item は <li> と </li>\n で囲む（2.3、2.5、2.12） */
NAOS_TEST(bullet_list_and_items)
{
    amark_node_t *doc = test_document();
    amark_node_t *list = test_list(doc, AMARK_NODE_LIST_BULLET, 1, false);
    amark_node_t *item = test_child(list, AMARK_NODE_ITEM);

    test_paragraph(item, "a");
    test_child(list, AMARK_NODE_ITEM);
    test_list(doc, AMARK_NODE_LIST_BULLET, 1, true);

    test_check_render(doc, "<ul>\n<li>\n<p>a</p>\n</li>\n<li></li>\n</ul>\n<ul>\n</ul>\n");

    amark_node_destroy(doc);
}

/* 番号付きの list は開始番号 1 なら <ol>、それ以外は <ol start="N">（2.4） */
NAOS_TEST(ordered_list_start_numbers)
{
    static const struct
    {
        uint32_t start;
        const char *expected;
    } cases[] = {
        {0, "<ol start=\"0\">\n<li>a</li>\n</ol>\n"},
        {1, "<ol>\n<li>a</li>\n</ol>\n"},
        {2, "<ol start=\"2\">\n<li>a</li>\n</ol>\n"},
        {10, "<ol start=\"10\">\n<li>a</li>\n</ol>\n"},
        {999999999u, "<ol start=\"999999999\">\n<li>a</li>\n</ol>\n"},
    };
    size_t i;

    for (i = 0; i < (sizeof(cases) / sizeof(cases[0])); i++)
    {
        amark_node_t *doc = test_document();
        amark_node_t *list = test_list(doc, AMARK_NODE_LIST_ORDERED, cases[i].start, true);

        test_paragraph(test_child(list, AMARK_NODE_ITEM), "a");
        test_check_render(doc, cases[i].expected);
        amark_node_destroy(doc);
    }
}

/* 見出しはレベル N で <hN> と </hN>\n で囲む。空の見出しも開始と終了を出す（2.6、2.12） */
NAOS_TEST(heading_levels_one_to_six)
{
    static const char *const expected[] = {
        "<h1>t</h1>\n", "<h2>t</h2>\n", "<h3>t</h3>\n", "<h4>t</h4>\n", "<h5>t</h5>\n", "<h6>t</h6>\n",
    };
    amark_node_t *doc = NULL;
    amark_node_t *heading = NULL;
    int level;

    for (level = AMARK_NODE_HEADING_LEVEL_MIN; level <= AMARK_NODE_HEADING_LEVEL_MAX; level++)
    {
        doc = test_document();
        heading = test_child(doc, AMARK_NODE_HEADING);
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_heading_level(heading, level));
        test_text(heading, "t");
        test_check_render(doc, expected[level - 1]);
        amark_node_destroy(doc);
    }

    doc = test_document();
    heading = test_child(doc, AMARK_NODE_HEADING);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_heading_level(heading, 3));
    test_paragraph(doc, "a");
    test_check_render(doc, "<h3></h3>\n<p>a</p>\n");
    amark_node_destroy(doc);
}

/* thematic break は <hr />\n を出す（2.7） */
NAOS_TEST(thematic_break)
{
    amark_node_t *doc = test_document();

    test_child(doc, AMARK_NODE_THEMATIC_BREAK);
    test_paragraph(doc, "a");
    test_child(doc, AMARK_NODE_THEMATIC_BREAK);
    test_child(doc, AMARK_NODE_THEMATIC_BREAK);

    test_check_render(doc, "<hr />\n<p>a</p>\n<hr />\n<hr />\n");

    amark_node_destroy(doc);
}

/* code block は info の最初の空白の前を言語名とし、内容をエスケープする（2.8、2.9） */
NAOS_TEST(code_block_info_forms)
{
    static const struct
    {
        const char *info;
        const char *literal;
        const char *expected;
    } cases[] = {
        {"", "a<b&c\n", "<pre><code>a&lt;b&amp;c\n</code></pre>\n"},
        {"", "", "<pre><code></code></pre>\n"},
        {"c", "x\n", "<pre><code class=\"language-c\">x\n</code></pre>\n"},
        {"ruby startline=3 $%@#$", "x\n", "<pre><code class=\"language-ruby\">x\n</code></pre>\n"},
        {"py\tother", "x\n", "<pre><code class=\"language-py\">x\n</code></pre>\n"},
        {"js\nmore", "x\n", "<pre><code class=\"language-js\">x\n</code></pre>\n"},
        {"sh\r\v\fz", "x\n", "<pre><code class=\"language-sh\">x\n</code></pre>\n"},
        {"language-rust extra", "x\n", "<pre><code class=\"language-rust\">x\n</code></pre>\n"},
        {"language-", "x\n", "<pre><code class=\"language-\">x\n</code></pre>\n"},
        {"Language-go", "x\n", "<pre><code class=\"language-Language-go\">x\n</code></pre>\n"},
        {"a\"<&>' b", "x\n", "<pre><code class=\"language-a&quot;&lt;&amp;&gt;'\">x\n</code></pre>\n"},
        {"\xC3\xA4", "x\n", "<pre><code class=\"language-\xC3\xA4\">x\n</code></pre>\n"},
        {" lead", "x\n", "<pre><code class=\"language-\">x\n</code></pre>\n"},
    };
    size_t i;

    for (i = 0; i < (sizeof(cases) / sizeof(cases[0])); i++)
    {
        amark_node_t *doc = test_document();

        test_code_block(doc, cases[i].info, cases[i].literal);
        test_check_render(doc, cases[i].expected);
        amark_node_destroy(doc);
    }
}

/* HTML block は既定で省略の注記、許可で内容そのまま。前後に行頭保証を行う（7.1、7.2） */
NAOS_TEST(html_block_raw_and_omitted)
{
    amark_html_options_t opts;
    amark_node_t *doc = test_document();
    amark_node_t *html = NULL;

    test_paragraph(doc, "a");
    NAOS_REQUIRE_NOT_NULL(test_tree_add(doc, test_tree_literal(AMARK_NODE_HTML_BLOCK, "<div>\n<b>x</b>\n</div>\n")));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(doc, test_tree_literal(AMARK_NODE_HTML_BLOCK, "<hr>")));
    test_paragraph(doc, "b");

    test_check_render(doc, "<p>a</p>\n<!-- raw HTML omitted -->\n<!-- raw HTML omitted -->\n<p>b</p>\n");

    amark_html_options_init(&opts);
    opts.allow_raw_html = true;
    test_check_render_opts(doc, &opts, "<p>a</p>\n<div>\n<b>x</b>\n</div>\n<hr>\n<p>b</p>\n");

    /* 空の HTML block は許可時に何も出さない（行頭保証は内容がなければ改行を足さない） */
    amark_node_destroy(doc);
    doc = test_document();
    html = test_tree_literal(AMARK_NODE_HTML_BLOCK, "");
    NAOS_REQUIRE_NOT_NULL(test_tree_add(doc, html));
    test_check_render_opts(doc, &opts, "");
    test_check_render(doc, "<!-- raw HTML omitted -->\n");

    amark_node_destroy(doc);
}

/* 段落は <p> と </p>\n で囲む。空の段落も開始と終了を出す（2.10、2.12） */
NAOS_TEST(paragraph_and_empty_paragraph)
{
    amark_node_t *doc = test_document();
    amark_node_t *paragraph = NULL;

    test_child(doc, AMARK_NODE_PARAGRAPH);
    paragraph = test_paragraph(doc, "a");
    test_text(paragraph, "b");

    test_check_render(doc, "<p></p>\n<p>ab</p>\n");

    amark_node_destroy(doc);
}

/*
 * 行頭保証: ブロックの開始タグの前で、この描画の出力が空でなく改行で終わらなければ改行を足す。
 * 描画前からあった内容は見ない（2.11）
 */
NAOS_TEST(newline_before_block_start)
{
    amark_node_t *doc = test_document();
    amark_node_t *list = test_list(doc, AMARK_NODE_LIST_BULLET, 1, true);
    amark_node_t *item = test_child(list, AMARK_NODE_ITEM);
    amark_node_t *heading = NULL;
    amark_buffer_t out;

    /* tight な段落の内容の後ろに続くブロックの前に改行を足す */
    test_paragraph(item, "a");
    test_code_block(item, "", "x\n");
    test_paragraph(item, "b");
    heading = test_child(item, AMARK_NODE_HEADING);
    test_text(heading, "h");
    test_paragraph(item, "c");
    test_child(item, AMARK_NODE_THEMATIC_BREAK);
    test_paragraph(item, "d");
    test_child(item, AMARK_NODE_BLOCK_QUOTE);
    test_paragraph(item, "e");
    test_list(item, AMARK_NODE_LIST_ORDERED, 3, true);
    test_paragraph(item, "f");
    NAOS_REQUIRE_NOT_NULL(test_tree_add(item, test_tree_literal(AMARK_NODE_HTML_BLOCK, "<i>")));
    test_paragraph(item, "g");

    test_check_render(doc, "<ul>\n<li>a\n<pre><code>x\n</code></pre>\nb\n<h1>h</h1>\nc\n<hr />\nd\n"
                           "<blockquote>\n</blockquote>\ne\n<ol start=\"3\">\n</ol>\nf\n"
                           "<!-- raw HTML omitted -->\ng</li>\n</ul>\n");

    /* 描画前の内容が改行で終わらなくても先頭に改行を足さない */
    amark_buffer_init(&out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&out, "x"));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_render(heading, NULL, &out));
    test_check_out(&out, "x<h1>h</h1>\n");
    amark_buffer_clear(&out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&out, "x"));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_render(list, NULL, &out));
    NAOS_REQUIRE_TRUE(out.len >= 12);
    NAOS_CHECK_MEM_EQ("x<ul>\n<li>a\n", 12, out.data, 12);
    amark_buffer_deinit(&out);

    amark_node_destroy(doc);
}

/* tight な list の item の段落はタグを出さず、空の item は <li></li>\n（3.1、2.12） */
NAOS_TEST(tight_list_omits_paragraph_tags)
{
    amark_node_t *doc = test_document();
    amark_node_t *list = test_list(doc, AMARK_NODE_LIST_BULLET, 1, true);
    amark_node_t *item = test_child(list, AMARK_NODE_ITEM);

    test_paragraph(item, "a");
    test_paragraph(item, "b");
    item = test_child(list, AMARK_NODE_ITEM);
    test_child(item, AMARK_NODE_PARAGRAPH);
    test_child(list, AMARK_NODE_ITEM);

    test_check_render(doc, "<ul>\n<li>ab</li>\n<li></li>\n<li></li>\n</ul>\n");

    amark_node_destroy(doc);
}

/* loose な list の item の段落は <p> で囲む（3.2） */
NAOS_TEST(loose_list_wraps_paragraphs)
{
    amark_node_t *doc = test_document();
    amark_node_t *list = test_list(doc, AMARK_NODE_LIST_ORDERED, 1, false);
    amark_node_t *item = test_child(list, AMARK_NODE_ITEM);

    test_paragraph(item, "a");
    test_paragraph(item, "b");
    item = test_child(list, AMARK_NODE_ITEM);
    test_child(item, AMARK_NODE_PARAGRAPH);

    test_check_render(doc, "<ol>\n<li>\n<p>a</p>\n<p>b</p>\n</li>\n<li>\n<p></p>\n</li>\n</ol>\n");

    amark_node_destroy(doc);
}

/*
 * tight の判定は段落の親と祖父母だけで行い、段落以外の子（コードブロック、入れ子のリスト、block quote）
 * の出力を変えない（3.3）
 */
NAOS_TEST(tight_applies_only_to_direct_paragraphs)
{
    amark_node_t *doc = test_document();
    amark_node_t *outer = test_list(doc, AMARK_NODE_LIST_BULLET, 1, true);
    amark_node_t *item = test_child(outer, AMARK_NODE_ITEM);
    amark_node_t *inner = NULL;
    amark_node_t *quote = NULL;

    /* tight な外側の中に loose な内側 */
    test_paragraph(item, "a");
    inner = test_list(item, AMARK_NODE_LIST_BULLET, 1, false);
    test_paragraph(test_child(inner, AMARK_NODE_ITEM), "b");

    /* tight な list の item の中のコードブロックと block quote */
    item = test_child(outer, AMARK_NODE_ITEM);
    test_code_block(item, "c", "x\n");
    quote = test_child(item, AMARK_NODE_BLOCK_QUOTE);
    test_paragraph(quote, "q");

    test_check_render(doc, "<ul>\n<li>a\n<ul>\n<li>\n<p>b</p>\n</li>\n</ul>\n</li>\n"
                           "<li>\n<pre><code class=\"language-c\">x\n</code></pre>\n"
                           "<blockquote>\n<p>q</p>\n</blockquote>\n</li>\n</ul>\n");

    amark_node_destroy(doc);

    /* loose な外側の中に tight な内側 */
    doc = test_document();
    outer = test_list(doc, AMARK_NODE_LIST_ORDERED, 2, false);
    item = test_child(outer, AMARK_NODE_ITEM);
    test_paragraph(item, "a");
    inner = test_list(item, AMARK_NODE_LIST_BULLET, 1, true);
    test_paragraph(test_child(inner, AMARK_NODE_ITEM), "b");
    test_code_block(test_child(inner, AMARK_NODE_ITEM), "", "y\n");

    test_check_render(doc, "<ol start=\"2\">\n<li>\n<p>a</p>\n<ul>\n<li>b</li>\n"
                           "<li>\n<pre><code>y\n</code></pre>\n</li>\n</ul>\n</li>\n</ol>\n");

    amark_node_destroy(doc);
}

/* 部分木を起点にしても、親リンクから tight を判定して木の中と同じに出力する（1.2、3.4） */
NAOS_TEST(subtree_tight_paragraph)
{
    amark_node_t *doc = test_document();
    amark_node_t *tight = test_list(doc, AMARK_NODE_LIST_BULLET, 1, true);
    amark_node_t *loose = test_list(doc, AMARK_NODE_LIST_BULLET, 1, false);
    amark_node_t *tight_item = test_child(tight, AMARK_NODE_ITEM);
    amark_node_t *loose_item = test_child(loose, AMARK_NODE_ITEM);
    amark_node_t *tight_paragraph = test_paragraph(tight_item, "a");
    amark_node_t *loose_paragraph = test_paragraph(loose_item, "b");
    amark_node_t *code = test_code_block(tight_item, "", "x\n");

    test_check_render(tight_paragraph, "a");
    test_check_render(tight_item, "<li>a\n<pre><code>x\n</code></pre>\n</li>\n");
    test_check_render(tight, "<ul>\n<li>a\n<pre><code>x\n</code></pre>\n</li>\n</ul>\n");
    test_check_render(code, "<pre><code>x\n</code></pre>\n");
    test_check_render(loose_paragraph, "<p>b</p>\n");
    test_check_render(loose_item, "<li>\n<p>b</p>\n</li>\n");

    amark_node_destroy(doc);
}

/* clang-format off */
NAOS_SUITE(html_block,
    NAOS_ADD_TEST(block_quote_wraps_children),
    NAOS_ADD_TEST(bullet_list_and_items),
    NAOS_ADD_TEST(ordered_list_start_numbers),
    NAOS_ADD_TEST(heading_levels_one_to_six),
    NAOS_ADD_TEST(thematic_break),
    NAOS_ADD_TEST(code_block_info_forms),
    NAOS_ADD_TEST(html_block_raw_and_omitted),
    NAOS_ADD_TEST(paragraph_and_empty_paragraph),
    NAOS_ADD_TEST(newline_before_block_start),
    NAOS_ADD_TEST(tight_list_omits_paragraph_tags),
    NAOS_ADD_TEST(loose_list_wraps_paragraphs),
    NAOS_ADD_TEST(tight_applies_only_to_direct_paragraphs),
    NAOS_ADD_TEST(subtree_tight_paragraph)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(html_block)
)
/* clang-format on */
