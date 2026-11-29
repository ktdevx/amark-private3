/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 描画の設定のテスト。既定値、生 HTML の抑止と許可（HTML block と HTML inline、block の前後の改行）、
 * 危険な URL の抑止と許可（link と image）、2 つの許可を独立に切り替えた 4 通り、soft break の 3 方式と
 * 未定義の値の拒否、生 HTML を許可しても内容を変形しないことを確かめる。各組み合わせは単発の描画
 * （amark_html_render）とレンダラ（amark_html_renderer_create と amark_html_renderer_render）の両方の
 * 入口で確かめる。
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

/* 生 HTML の block の内容（属性・スクリプト・特殊文字を含み、改行で終わる） */
#define TEST_RAW_BLOCK "<div onclick=\"x()\">\n<script>alert('a & b')</script>\n</div>\n"

/* 生 HTML の inline の内容 */
#define TEST_RAW_INLINE "<b class=\"&x\">"

/* 生 HTML を抑止したときの置き換え */
#define TEST_OMITTED "<!-- raw HTML omitted -->"

/* opts（NULL は既定）を設定に使い、両方の入口で root を描画して expected と一致することを確かめる */
static void test_check_both(const amark_node_t *root, const amark_html_options_t *opts, const char *expected)
{
    amark_html_renderer_t *renderer = NULL;
    amark_buffer_t out;

    amark_buffer_init(&out);
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_render(root, opts, &out));
    NAOS_CHECK_MEM_EQ(expected, strlen(expected), out.data, out.len);
    amark_buffer_deinit(&out);

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_create(opts, &renderer));
    NAOS_REQUIRE_NOT_NULL(renderer);
    amark_buffer_init(&out);
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_renderer_render(renderer, root, &out));
    NAOS_CHECK_MEM_EQ(expected, strlen(expected), out.data, out.len);
    amark_buffer_deinit(&out);
    amark_html_renderer_destroy(renderer);
}

/* 2 つの許可を指定した設定（soft break は既定）を作る */
static amark_html_options_t test_options(bool allow_raw_html, bool allow_dangerous_urls)
{
    amark_html_options_t opts;

    amark_html_options_init(&opts);
    opts.allow_raw_html = allow_raw_html;
    opts.allow_dangerous_urls = allow_dangerous_urls;

    return opts;
}

/* 空の文書を作る */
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

/* link または image の子を parent の末尾に加えて子を返す */
static amark_node_t *test_link(amark_node_t *parent, amark_node_type_t type, const char *url, const char *title)
{
    amark_node_t *link = test_tree_link(type, url, title);

    NAOS_REQUIRE_NOT_NULL(test_tree_add(parent, link));

    return link;
}

/* text を 1 つ持つ段落を parent の末尾に加える */
static void test_paragraph(amark_node_t *parent, const char *text)
{
    amark_node_t *paragraph = test_child(parent, AMARK_NODE_PARAGRAPH);

    test_literal(paragraph, AMARK_NODE_TEXT, text);
}

/*
 * 両方の設定の影響を受ける文書を作る: 生 HTML の block、段落（text、生 HTML の inline、危険な URL の
 * link、危険な URL の image、安全な URL の link）
 */
static amark_node_t *test_make_mixed(void)
{
    amark_node_t *doc = test_document();
    amark_node_t *paragraph = NULL;
    amark_node_t *link = NULL;

    test_literal(doc, AMARK_NODE_HTML_BLOCK, TEST_RAW_BLOCK);
    paragraph = test_child(doc, AMARK_NODE_PARAGRAPH);
    test_literal(paragraph, AMARK_NODE_TEXT, "x");
    test_literal(paragraph, AMARK_NODE_HTML_INLINE, TEST_RAW_INLINE);
    link = test_link(paragraph, AMARK_NODE_LINK, "javascript:alert(1)", "");
    test_literal(link, AMARK_NODE_TEXT, "l");
    link = test_link(paragraph, AMARK_NODE_IMAGE, "data:text/html,<p>", "");
    test_literal(link, AMARK_NODE_TEXT, "i");
    link = test_link(paragraph, AMARK_NODE_LINK, "https://e.x/?a=1&b", "");
    test_literal(link, AMARK_NODE_TEXT, "s");

    return doc;
}

/* 危険な URL を抑止したときの段落の後半（link と image の値が空、安全な URL はそのまま符号化） */
#define TEST_URLS_OMITTED "<a href=\"\">l</a><img src=\"\" alt=\"i\" /><a href=\"https://e.x/?a=1&amp;b\">s</a></p>\n"

/* 危険な URL を許可したときの段落の後半（危険な URL も同じ規則で符号化） */
#define TEST_URLS_ALLOWED                                                                   \
    "<a href=\"javascript:alert(1)\">l</a><img src=\"data:text/html,%3Cp%3E\" alt=\"i\" />" \
    "<a href=\"https://e.x/?a=1&amp;b\">s</a></p>\n"

/* 設定の初期化は 2 つの許可を偽、soft break を改行にする（7.1、7.3、8.1）。NULL は何もしない */
NAOS_TEST(options_init_sets_safe_defaults)
{
    amark_html_options_t opts;

    memset(&opts, 0xff, sizeof(opts));
    amark_html_options_init(&opts);
    NAOS_CHECK_FALSE(opts.allow_raw_html);
    NAOS_CHECK_FALSE(opts.allow_dangerous_urls);
    NAOS_CHECK_INT_EQ(AMARK_HTML_SOFTBREAK_NEWLINE, opts.softbreak);

    amark_html_options_init(NULL);
}

/* opts が NULL のときと既定値の設定のときは同じ安全な出力になる（7.1、7.3） */
NAOS_TEST(null_options_equal_defaults)
{
    amark_node_t *doc = test_make_mixed();
    amark_html_options_t opts;

    amark_html_options_init(&opts);
    test_check_both(doc, NULL, TEST_OMITTED "\n<p>x" TEST_OMITTED TEST_URLS_OMITTED);
    test_check_both(doc, &opts, TEST_OMITTED "\n<p>x" TEST_OMITTED TEST_URLS_OMITTED);

    amark_node_destroy(doc);
}

/* 2 つの許可を独立に切り替えた 4 通りで、それぞれの許可が対応する出力だけを変える（7.1〜7.4、7.6） */
NAOS_TEST(raw_html_and_dangerous_urls_are_independent)
{
    amark_node_t *doc = test_make_mixed();
    amark_html_options_t opts;

    opts = test_options(false, false);
    test_check_both(doc, &opts, TEST_OMITTED "\n<p>x" TEST_OMITTED TEST_URLS_OMITTED);

    opts = test_options(true, false);
    test_check_both(doc, &opts, TEST_RAW_BLOCK "<p>x" TEST_RAW_INLINE TEST_URLS_OMITTED);

    opts = test_options(false, true);
    test_check_both(doc, &opts, TEST_OMITTED "\n<p>x" TEST_OMITTED TEST_URLS_ALLOWED);

    opts = test_options(true, true);
    test_check_both(doc, &opts, TEST_RAW_BLOCK "<p>x" TEST_RAW_INLINE TEST_URLS_ALLOWED);

    amark_node_destroy(doc);
}

/*
 * HTML block は抑止しても許可してもブロックとして前後に改行を補う。内容が改行で終わればその後に改行を
 * 足さず、描画の先頭では前に改行を足さない（7.1、7.2）
 */
NAOS_TEST(html_block_keeps_block_newlines)
{
    amark_node_t *doc = test_document();
    amark_html_options_t raw = test_options(true, false);

    test_paragraph(doc, "a");
    test_literal(doc, AMARK_NODE_HTML_BLOCK, "<hr>");
    test_literal(doc, AMARK_NODE_HTML_BLOCK, "<div>\n");
    test_paragraph(doc, "b");
    test_check_both(doc, NULL, "<p>a</p>\n" TEST_OMITTED "\n" TEST_OMITTED "\n<p>b</p>\n");
    test_check_both(doc, &raw, "<p>a</p>\n<hr>\n<div>\n<p>b</p>\n");

    amark_node_destroy(doc);
}

/* HTML block を起点にした描画は、出力先の既存の内容が改行で終わらなくても先頭に改行を足さない（7.1、7.2） */
NAOS_TEST(html_block_at_render_start)
{
    amark_node_t *block = test_tree_literal(AMARK_NODE_HTML_BLOCK, "<p>");
    amark_html_options_t raw = test_options(true, false);
    amark_buffer_t out;

    NAOS_REQUIRE_NOT_NULL(block);
    amark_buffer_init(&out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&out, "pre"));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_render(block, NULL, &out));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_render(block, &raw, &out));
    NAOS_CHECK_MEM_EQ("pre" TEST_OMITTED "\n<p>\n", strlen("pre" TEST_OMITTED "\n<p>\n"), out.data, out.len);
    amark_buffer_deinit(&out);

    test_check_both(block, NULL, TEST_OMITTED "\n");
    test_check_both(block, &raw, "<p>\n");

    amark_node_destroy(block);
}

/* 空の HTML block と HTML inline は、許可すれば何も出さず（block は改行だけ）、抑止すれば置き換える（7.1、7.2） */
NAOS_TEST(empty_raw_html)
{
    amark_node_t *doc = test_document();
    amark_node_t *paragraph = NULL;
    amark_html_options_t raw = test_options(true, false);

    test_literal(doc, AMARK_NODE_HTML_BLOCK, "");
    paragraph = test_child(doc, AMARK_NODE_PARAGRAPH);
    test_literal(paragraph, AMARK_NODE_TEXT, "a");
    test_literal(paragraph, AMARK_NODE_HTML_INLINE, "");
    test_literal(paragraph, AMARK_NODE_TEXT, "b");
    test_check_both(doc, NULL, TEST_OMITTED "\n<p>a" TEST_OMITTED "b</p>\n");
    test_check_both(doc, &raw, "<p>ab</p>\n");

    amark_node_destroy(doc);
}

/*
 * 生 HTML を許可すると内容を検査も変形もせずバイトどおりに出す。不完全なタグ、イベント属性、スクリプト、
 * エスケープ済みの実体参照、CR、0x80 以上のバイトもそのまま（7.2、7.7）
 */
NAOS_TEST(raw_html_is_not_sanitized)
{
    static const char block_text[] = "<<a href=javascript:x onerror=y>&amp;&lt;\r\n<script>\xE3\x81\x82</scr";
    static const char inline_text[] = "</p><iframe src='file:x'>\"&";
    amark_node_t *doc = test_document();
    amark_node_t *paragraph = NULL;
    amark_html_options_t raw = test_options(true, false);
    amark_buffer_t expected;

    test_literal(doc, AMARK_NODE_HTML_BLOCK, block_text);
    paragraph = test_child(doc, AMARK_NODE_PARAGRAPH);
    test_literal(paragraph, AMARK_NODE_HTML_INLINE, inline_text);

    amark_buffer_init(&expected);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&expected, block_text));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&expected, "\n<p>"));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&expected, inline_text));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&expected, "</p>\n"));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_char(&expected, '\0'));
    test_check_both(doc, &raw, expected.data);

    /* 危険な URL の許可は生 HTML の内容に影響しない */
    raw.allow_dangerous_urls = true;
    test_check_both(doc, &raw, expected.data);
    amark_buffer_deinit(&expected);

    amark_node_destroy(doc);
}

/*
 * 危険な URL の判定は大文字小文字を区別せず、許可されていなければ link の href と image の src を空にする。
 * data:image/ の 4 種は危険としない。タイトルと子は設定に関係なく出す（7.3、7.4）
 */
NAOS_TEST(dangerous_url_variants_for_link_and_image)
{
    static const char *const dangerous[] = {"JavaScript:x", "VBSCRIPT:x", "File:///etc/passwd", "DaTa:,x"};
    amark_html_options_t allowed = test_options(false, true);
    size_t i;

    for (i = 0; i < (sizeof(dangerous) / sizeof(dangerous[0])); ++i)
    {
        amark_node_t *paragraph = test_tree_node(AMARK_NODE_PARAGRAPH);
        amark_node_t *link = NULL;
        amark_buffer_t expected;

        NAOS_REQUIRE_NOT_NULL(paragraph);
        link = test_link(paragraph, AMARK_NODE_LINK, dangerous[i], "t");
        test_literal(link, AMARK_NODE_TEXT, "a");
        link = test_link(paragraph, AMARK_NODE_IMAGE, dangerous[i], "t");
        test_literal(link, AMARK_NODE_TEXT, "b");
        test_check_both(paragraph, NULL,
                        "<p><a href=\"\" title=\"t\">a</a><img src=\"\" alt=\"b\" title=\"t\" /></p>\n");

        amark_buffer_init(&expected);
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&expected, "<p><a href=\""));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_escape_url(&expected, amark_slice_from_cstr(dangerous[i])));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&expected, "\" title=\"t\">a</a><img src=\""));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_escape_url(&expected, amark_slice_from_cstr(dangerous[i])));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&expected, "\" alt=\"b\" title=\"t\" /></p>\n"));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_char(&expected, '\0'));
        test_check_both(paragraph, &allowed, expected.data);
        amark_buffer_deinit(&expected);

        amark_node_destroy(paragraph);
    }
}

/* data:image/ の 4 種と通常の URL は、危険な URL を許可していなくてもそのまま符号化して出す（7.3） */
NAOS_TEST(safe_urls_are_kept_by_default)
{
    amark_node_t *paragraph = test_tree_node(AMARK_NODE_PARAGRAPH);

    NAOS_REQUIRE_NOT_NULL(paragraph);
    test_link(paragraph, AMARK_NODE_IMAGE, "data:image/png;base64,AA==", "");
    test_link(paragraph, AMARK_NODE_IMAGE, "DATA:IMAGE/GIF;x", "");
    test_link(paragraph, AMARK_NODE_IMAGE, "data:image/jpeg,x", "");
    test_link(paragraph, AMARK_NODE_LINK, "data:image/webp,x", "");
    test_link(paragraph, AMARK_NODE_LINK, " javascript:x", "");
    test_check_both(paragraph, NULL,
                    "<p><img src=\"data:image/png;base64,AA==\" alt=\"\" /><img src=\"DATA:IMAGE/GIF;x\" alt=\"\" />"
                    "<img src=\"data:image/jpeg,x\" alt=\"\" /><a href=\"data:image/webp,x\"></a>"
                    "<a href=\"%20javascript:x\"></a></p>\n");

    amark_node_destroy(paragraph);
}

/* soft break は既定で改行、SPACE で空白、HARDBREAK で <br /> と改行を出す。許可の設定に影響されない（8.1〜8.3） */
NAOS_TEST(soft_break_modes)
{
    amark_node_t *paragraph = test_tree_node(AMARK_NODE_PARAGRAPH);
    amark_html_options_t opts;

    NAOS_REQUIRE_NOT_NULL(paragraph);
    test_literal(paragraph, AMARK_NODE_TEXT, "a");
    test_child(paragraph, AMARK_NODE_SOFT_BREAK);
    test_literal(paragraph, AMARK_NODE_TEXT, "b");
    test_child(paragraph, AMARK_NODE_LINE_BREAK);
    test_literal(paragraph, AMARK_NODE_TEXT, "c");

    test_check_both(paragraph, NULL, "<p>a\nb<br />\nc</p>\n");

    opts = test_options(true, true);
    opts.softbreak = AMARK_HTML_SOFTBREAK_NEWLINE;
    test_check_both(paragraph, &opts, "<p>a\nb<br />\nc</p>\n");

    opts.softbreak = AMARK_HTML_SOFTBREAK_SPACE;
    test_check_both(paragraph, &opts, "<p>a b<br />\nc</p>\n");

    opts.softbreak = AMARK_HTML_SOFTBREAK_HARDBREAK;
    test_check_both(paragraph, &opts, "<p>a<br />\nb<br />\nc</p>\n");

    opts = test_options(false, false);
    opts.softbreak = AMARK_HTML_SOFTBREAK_SPACE;
    test_check_both(paragraph, &opts, "<p>a b<br />\nc</p>\n");

    amark_node_destroy(paragraph);
}

/*
 * 未定義の soft break は両方の入口で INVALID_ARGUMENT を返す。単発の描画は何も出力せず、レンダラの生成は
 * *renderer を変更しない。木に soft break が無くても拒否する（8.4）
 */
NAOS_TEST(undefined_softbreak_is_rejected)
{
    static const int undefined[] = {AMARK_HTML_SOFTBREAK_HARDBREAK + 1, 99, -1};
    amark_node_t *doc = test_document();
    amark_node_t *paragraph = test_child(doc, AMARK_NODE_PARAGRAPH);
    amark_html_renderer_t *sentinel = (amark_html_renderer_t *)&undefined;
    const amark_node_t *text = NULL;
    size_t i;

    test_literal(paragraph, AMARK_NODE_TEXT, "a");
    test_child(paragraph, AMARK_NODE_SOFT_BREAK);
    test_literal(paragraph, AMARK_NODE_TEXT, "b");
    text = amark_node_get_first_child(paragraph);
    NAOS_REQUIRE_NOT_NULL(text);

    for (i = 0; i < (sizeof(undefined) / sizeof(undefined[0])); ++i)
    {
        amark_html_options_t opts = test_options(true, true);
        amark_html_renderer_t *renderer = sentinel;
        amark_buffer_t out;

        opts.softbreak = (amark_html_softbreak_t)undefined[i];

        amark_buffer_init(&out);
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&out, "keep"));
        NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_html_render(doc, &opts, &out));
        NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_html_render(text, &opts, &out));
        NAOS_CHECK_MEM_EQ("keep", strlen("keep"), out.data, out.len);
        amark_buffer_deinit(&out);

        NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_html_renderer_create(&opts, &renderer));
        NAOS_CHECK_PTR_EQ(sentinel, renderer);
    }

    amark_node_destroy(doc);
}

/* レンダラは生成時に設定を複製し、生成後に元の設定を変えても描画は変わらない（7.6） */
NAOS_TEST(renderer_copies_options)
{
    static const char expected[] = TEST_RAW_BLOCK "<p>x" TEST_RAW_INLINE TEST_URLS_OMITTED;
    amark_node_t *doc = test_make_mixed();
    amark_html_options_t opts = test_options(true, false);
    amark_html_renderer_t *renderer = NULL;
    amark_buffer_t out;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_create(&opts, &renderer));
    NAOS_REQUIRE_NOT_NULL(renderer);
    opts.allow_raw_html = false;
    opts.allow_dangerous_urls = true;
    opts.softbreak = (amark_html_softbreak_t)99;

    amark_buffer_init(&out);
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_renderer_render(renderer, doc, &out));
    NAOS_CHECK_MEM_EQ(expected, strlen(expected), out.data, out.len);
    amark_buffer_deinit(&out);
    amark_html_renderer_destroy(renderer);

    amark_node_destroy(doc);
}

/* clang-format off */
NAOS_SUITE(html_options,
    NAOS_ADD_TEST(options_init_sets_safe_defaults),
    NAOS_ADD_TEST(null_options_equal_defaults),
    NAOS_ADD_TEST(raw_html_and_dangerous_urls_are_independent),
    NAOS_ADD_TEST(html_block_keeps_block_newlines),
    NAOS_ADD_TEST(html_block_at_render_start),
    NAOS_ADD_TEST(empty_raw_html),
    NAOS_ADD_TEST(raw_html_is_not_sanitized),
    NAOS_ADD_TEST(dangerous_url_variants_for_link_and_image),
    NAOS_ADD_TEST(safe_urls_are_kept_by_default),
    NAOS_ADD_TEST(soft_break_modes),
    NAOS_ADD_TEST(undefined_softbreak_is_rejected),
    NAOS_ADD_TEST(renderer_copies_options)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(html_options)
)
/* clang-format on */
