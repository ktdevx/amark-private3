/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * Markdown の標準ブロック種別の出力のテスト。見出し（ATX と Setext、形式の選択）、区切り線とその文字、フェンスの
 * コードブロック（info、フェンスの文字と長さ、末尾の改行の補い、内容の空白の保持）、HTML block、ブロック引用
 * （印、継続行のプレフィックス、空行の `>`、入れ子）、リストと項目（記号と番号、継続行の字下げ、空の項目、
 * tight / loose、隣接するリストの記号の切り替え、最初の子を印と同じ行に置くこと、tight な項目の中での見出し・
 * 区切り線の選択、部分木の起点）、前の兄弟の末尾の段落と区切りの例外（閉じていない HTML block で終わるリスト）、
 * 参照されない定義の行の後に書く段落（段落を開いたまま始まる型 7 の HTML タグを含む）について、手で組んだ木の出力が
 * 期待どおりで、出力を commonmark で再パースした木の HTML が元の木の HTML と一致することを確かめる。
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
#include <stdint.h>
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

/* root を opts（NULL なら既定）で描画し、expected と一致することを確かめる */
static void test_check_render_with(const amark_node_t *root, const amark_markdown_options_t *opts, const char *expected)
{
    amark_buffer_t out;

    amark_buffer_init(&out);
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_render(root, opts, &out));
    NAOS_CHECK_MEM_EQ(expected, strlen(expected), out.data, out.len);
    amark_buffer_deinit(&out);
}

/* 出力が expected と一致し、再パースした HTML が元と一致することを確かめる */
static void test_check_with(const amark_node_t *root, const amark_markdown_options_t *opts, const char *expected)
{
    test_check_render_with(root, opts, expected);
    test_check_reparse(root, expected);
}

/*
 * 近似規則（9.6）: root を既定の設定で描画した出力が expected と一致し、出力を commonmark で再パースした木の HTML が
 * 近似規則の表の「再パースの結果」の列にあたる reparsed_html と一致することを確かめる
 */
static void test_check_approx(const amark_node_t *root, const char *expected, const char *reparsed_html)
{
    amark_node_t *doc = NULL;
    amark_buffer_t actual;

    test_check_render_with(root, NULL, expected);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_parse(expected, strlen(expected), NULL, &doc));

    amark_buffer_init(&actual);
    test_html(doc, &actual);
    NAOS_CHECK_MEM_EQ(reparsed_html, strlen(reparsed_html), actual.data, actual.len);
    amark_buffer_deinit(&actual);
    amark_node_destroy(doc);
}

/* 既定の設定で test_check_with を行う */
static void test_check(const amark_node_t *root, const char *expected)
{
    test_check_with(root, NULL, expected);
}

/* 段落 > text を作って返す */
static amark_node_t *test_paragraph(const char *text)
{
    return test_tree_add(test_tree_node(AMARK_NODE_PARAGRAPH), test_tree_literal(AMARK_NODE_TEXT, text));
}

/* レベル level の見出しを作って返す（子なし） */
static amark_node_t *test_heading(int level)
{
    amark_node_t *heading = test_tree_node(AMARK_NODE_HEADING);

    NAOS_REQUIRE_NOT_NULL(heading);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_heading_level(heading, level));

    return heading;
}

/* レベル level の見出し > text を作って返す */
static amark_node_t *test_heading_text(int level, const char *text)
{
    return test_tree_add(test_heading(level), test_tree_literal(AMARK_NODE_TEXT, text));
}

/* レベル level の見出しに text、改行の種別 brk、text を並べて返す */
static amark_node_t *test_heading_break(int level, amark_node_type_t brk)
{
    amark_node_t *heading = test_heading_text(level, "a");

    NAOS_REQUIRE_NOT_NULL(test_tree_add(heading, test_tree_node(brk)));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(heading, test_tree_literal(AMARK_NODE_TEXT, "b")));

    return heading;
}

/* literal と info を持つコードブロックを作って返す */
static amark_node_t *test_code_block(const char *literal, const char *info)
{
    amark_node_t *code = test_tree_literal(AMARK_NODE_CODE_BLOCK, literal);

    NAOS_REQUIRE_NOT_NULL(code);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_info(code, amark_slice_from_cstr(info)));

    return code;
}

/* child だけを持つ document を作って返す */
static amark_node_t *test_document(amark_node_t *child)
{
    amark_node_t *doc = test_tree_add(test_tree_node(AMARK_NODE_DOCUMENT), child);

    NAOS_REQUIRE_NOT_NULL(doc);

    return doc;
}

/* 種類 type、tight、開始番号 start のリストを作って返す（子なし） */
static amark_node_t *test_list(amark_node_list_type_t type, bool tight, uint32_t start)
{
    amark_node_t *list = test_tree_node(AMARK_NODE_LIST);

    NAOS_REQUIRE_NOT_NULL(list);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_list_type(list, type));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_list_tight(list, tight));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_list_start(list, start));

    return list;
}

/* child（NULL なら子なし）を持つ項目を作って返す */
static amark_node_t *test_item(amark_node_t *child)
{
    amark_node_t *item = test_tree_node(AMARK_NODE_ITEM);

    NAOS_REQUIRE_NOT_NULL(item);
    if (child != NULL)
    {
        NAOS_REQUIRE_NOT_NULL(test_tree_add(item, child));
    }

    return item;
}

/* list の末尾に段落 text だけを持つ項目を加えて list を返す */
static amark_node_t *test_add_item(amark_node_t *list, const char *text)
{
    NAOS_REQUIRE_NOT_NULL(test_tree_add(list, test_item(test_paragraph(text))));

    return list;
}

/* parent の末尾に child を加える */
static void test_append(amark_node_t *parent, amark_node_t *child)
{
    NAOS_REQUIRE_NOT_NULL(test_tree_add(parent, child));
}

/* text、soft break、text を持つ段落を作って返す */
static amark_node_t *test_paragraph_lines(const char *first, const char *second)
{
    amark_node_t *paragraph = test_paragraph(first);

    test_append(paragraph, test_tree_node(AMARK_NODE_SOFT_BREAK));
    test_append(paragraph, test_tree_literal(AMARK_NODE_TEXT, second));

    return paragraph;
}

/* child だけを持つ document を既定の設定で確かめて破棄する */
static void test_check_single(amark_node_t *child, const char *expected)
{
    amark_node_t *doc = test_document(child);

    test_check(doc, expected);
    amark_node_destroy(doc);
}

NAOS_TEST(atx_heading_levels)
{
    test_check_single(test_heading_text(1, "a"), "# a\n");
    test_check_single(test_heading_text(2, "a b"), "## a b\n");
    test_check_single(test_heading_text(3, "a"), "### a\n");
    test_check_single(test_heading_text(6, "a"), "###### a\n");
}

NAOS_TEST(atx_heading_content_escapes)
{
    /* ATX 見出しの中の `#` は閉じの並びにならないようエスケープし、末尾の空白は参照にする（5.5、5.3） */
    test_check_single(test_heading_text(1, "a #"), "# a \\#\n");
    test_check_single(test_heading_text(2, "#a#"), "## \\#a\\#\n");
    test_check_single(test_heading_text(1, "a "), "# a&#32;\n");
}

NAOS_TEST(empty_atx_heading_has_no_trailing_space)
{
    amark_node_t *doc = test_document(test_heading(2));

    /* 内容が空なら `#` の並びだけ（印の末尾の空白は行末で除かれる、2.4、2.15） */
    test_check(doc, "##\n");

    /* 空の見出しの後の兄弟は空行の後に書く */
    NAOS_REQUIRE_NOT_NULL(test_tree_add(doc, test_paragraph("b")));
    test_check(doc, "##\n\nb\n");
    amark_node_destroy(doc);

    /* 空の text だけを持つ見出しも空 */
    test_check_single(test_heading_text(1, ""), "#\n");
}

NAOS_TEST(setext_heading_by_option)
{
    amark_markdown_options_t opts;
    amark_node_t *doc;

    amark_markdown_options_init(&opts);
    opts.heading_style = AMARK_MARKDOWN_HEADING_SETEXT;

    /* レベル 1 は `=`、レベル 2 は `-` の下線（2.5） */
    doc = test_document(test_heading_text(1, "a"));
    test_check_with(doc, &opts, "a\n===\n");
    amark_node_destroy(doc);

    doc = test_document(test_heading_text(2, "a b"));
    test_check_with(doc, &opts, "a b\n---\n");
    amark_node_destroy(doc);

    /* 下線の行になりうる内容は行の内容の先頭でエスケープされる */
    doc = test_document(test_heading_text(1, "==="));
    test_check_with(doc, &opts, "\\===\n===\n");
    amark_node_destroy(doc);

    /* レベル 3 以上と空の内容は ATX（2.7） */
    doc = test_document(test_heading_text(3, "a"));
    test_check_with(doc, &opts, "### a\n");
    amark_node_destroy(doc);

    doc = test_document(test_heading(1));
    test_check_with(doc, &opts, "#\n");
    amark_node_destroy(doc);

    doc = test_document(test_heading_text(2, ""));
    test_check_with(doc, &opts, "##\n");
    amark_node_destroy(doc);

    /* 空の強調だけの内容も空（区切りを書かない） */
    doc = test_document(test_tree_add(test_heading(1), test_tree_node(AMARK_NODE_EMPHASIS)));
    test_check_render_with(doc, &opts, "#\n");
    amark_node_destroy(doc);

    /* 強調の中の text は内容（子孫を調べる） */
    doc = test_document(test_tree_add(
        test_heading(1), test_tree_add(test_tree_node(AMARK_NODE_EMPHASIS), test_tree_literal(AMARK_NODE_TEXT, ""))));
    test_check_render_with(doc, &opts, "#\n");
    amark_node_destroy(doc);
}

NAOS_TEST(setext_heading_follows_blocks_at_document_level)
{
    amark_markdown_options_t opts;
    amark_node_t *doc = test_document(test_paragraph("p"));

    amark_markdown_options_init(&opts);
    opts.heading_style = AMARK_MARKDOWN_HEADING_SETEXT;

    /* document 直下では段落の後も空行で区切るため Setext のまま（改行だけの区切りではない） */
    NAOS_REQUIRE_NOT_NULL(test_tree_add(doc, test_heading_text(2, "h")));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(doc, test_paragraph("q")));
    test_check_with(doc, &opts, "p\n\nh\n---\n\nq\n");
    test_check(doc, "p\n\n## h\n\nq\n");
    amark_node_destroy(doc);
}

NAOS_TEST(heading_with_soft_break_is_setext)
{
    amark_node_t *doc;

    /* 改行を含むレベル 1・2 は設定にかかわらず Setext（2.6） */
    test_check_single(test_heading_break(1, AMARK_NODE_SOFT_BREAK), "a\nb\n===\n");
    test_check_single(test_heading_break(2, AMARK_NODE_SOFT_BREAK), "a\nb\n---\n");

    /* レベル 3 以上は ATX で、soft break は参照にする（近似規則、2.7） */
    test_check_single(test_heading_break(3, AMARK_NODE_SOFT_BREAK), "### a&#10;b\n");

    /* 改行が強調の中にあっても子孫を調べて Setext を選ぶ */
    doc = test_document(test_tree_add(
        test_heading(1),
        test_tree_add(test_tree_add(test_tree_node(AMARK_NODE_EMPHASIS), test_tree_literal(AMARK_NODE_TEXT, "a")),
                      test_tree_node(AMARK_NODE_SOFT_BREAK))));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(amark_node_get_first_child(amark_node_get_first_child(doc)),
                                        test_tree_literal(AMARK_NODE_TEXT, "b")));
    test_check_render_with(doc, NULL, "*a\nb*\n===\n");
    amark_node_destroy(doc);
}

NAOS_TEST(heading_with_line_break_is_setext)
{
    amark_node_t *doc = test_document(test_heading_break(2, AMARK_NODE_LINE_BREAK));
    amark_buffer_t out;
    const char *underline = "\n---\n";

    /* line break を含むレベル 2 も Setext（2.6）。line break 自身の記法はインラインの出力で確かめる */
    amark_buffer_init(&out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_render(doc, NULL, &out));
    NAOS_REQUIRE_TRUE(out.len > strlen(underline));
    NAOS_CHECK_MEM_EQ(underline, strlen(underline), out.data + out.len - strlen(underline), strlen(underline));
    NAOS_CHECK_TRUE(out.data[0] == 'a');
    amark_buffer_deinit(&out);
    amark_node_destroy(doc);
}

NAOS_TEST(thematic_break_characters)
{
    amark_markdown_options_t opts;
    amark_node_t *doc = test_document(test_tree_node(AMARK_NODE_THEMATIC_BREAK));

    amark_markdown_options_init(&opts);

    /* 設定の文字を 3 つ（2.8）。同じ行にリスト記号がなければ設定の文字のまま */
    test_check(doc, "---\n");
    opts.thematic_break_char = '*';
    test_check_with(doc, &opts, "***\n");
    opts.thematic_break_char = '_';
    test_check_with(doc, &opts, "___\n");

    /* document 直下では段落の後も空行で区切るため `-` のまま（Setext の下線にならない） */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_prepend_child(doc, test_paragraph("a")));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(doc, test_paragraph("b")));
    test_check(doc, "a\n\n---\n\nb\n");
    opts.thematic_break_char = '*';
    test_check_with(doc, &opts, "a\n\n***\n\nb\n");
    amark_node_destroy(doc);
}

NAOS_TEST(code_block_fence_and_info)
{
    amark_markdown_options_t opts;
    amark_node_t *doc;

    amark_markdown_options_init(&opts);

    /* 開きのフェンスと info、内容の各行、閉じのフェンス（2.10） */
    test_check_single(test_code_block("a\nb\n", ""), "```\na\nb\n```\n");
    test_check_single(test_code_block("a\n", "c++"), "```c++\na\n```\n");
    test_check_single(test_code_block("", ""), "```\n```\n");
    test_check_single(test_code_block("\n", ""), "```\n\n```\n");

    /* info はエスケープする（5.10） */
    test_check_single(test_code_block("a\n", "a\\b &ouml;"), "```a\\\\b \\&ouml;\na\n```\n");

    /* 内容中のフェンス文字の最長の連続より長いフェンス（2.11） */
    test_check_single(test_code_block("````\n", ""), "`````\n````\n`````\n");
    test_check_single(test_code_block("a ``` b ```` c\n", ""), "`````\na ``` b ```` c\n`````\n");

    /* info がバッククォートを含めばチルダのフェンス（2.12） */
    test_check_single(test_code_block("a\n", "a`b"), "~~~a`b\na\n~~~\n");
    test_check_single(test_code_block("~~~~\n", "`"), "~~~~~`\n~~~~\n~~~~~\n");

    /* 設定のフェンス文字 */
    opts.fence_char = '~';
    doc = test_document(test_code_block("a\n~~~\n", "x"));
    test_check_with(doc, &opts, "~~~~x\na\n~~~\n~~~~\n");
    amark_node_destroy(doc);

    /* フェンスの文字で始まる info は最初の文字を前置してフェンスの並びにつなげない（9.1） */
    doc = test_document(test_code_block("a\n", "~"));
    test_check_with(doc, &opts, "~~~\\~\na\n~~~\n");
    amark_node_destroy(doc);
    test_check_single(test_code_block("a\n", "~`"), "~~~\\~`\na\n~~~\n");
}

NAOS_TEST(code_block_without_trailing_newline)
{
    amark_node_t *doc = test_document(test_code_block("a\nb", ""));

    /* 末尾が改行でない内容は改行を補って閉じる（近似規則。再パースで末尾に改行が付く） */
    test_check_render_with(doc, NULL, "```\na\nb\n```\n");
    amark_node_destroy(doc);
}

NAOS_TEST(code_block_keeps_content_whitespace)
{
    amark_node_t *doc = test_document(test_code_block("  a  \n\n \t\nb\t\n", ""));

    /* 内容の空白は行末でも保つ（2.15） */
    test_check(doc, "```\n  a  \n\n \t\nb\t\n```\n");
    amark_node_destroy(doc);
}

NAOS_TEST(html_block_is_written_verbatim)
{
    amark_node_t *doc = test_document(test_tree_literal(AMARK_NODE_HTML_BLOCK, "<div>\n  *a*  \n</div>\n"));

    /* 内容を変換せずに書く（2.13）。内容の空白も保つ */
    test_check(doc, "<div>\n  *a*  \n</div>\n");

    /* 後の兄弟は空行の後 */
    NAOS_REQUIRE_NOT_NULL(test_tree_add(doc, test_paragraph("b")));
    test_check(doc, "<div>\n  *a*  \n</div>\n\nb\n");
    amark_node_destroy(doc);

    /* 末尾の改行がない内容 */
    test_check_single(test_tree_literal(AMARK_NODE_HTML_BLOCK, "<!-- a -->"), "<!-- a -->\n");
}

NAOS_TEST(blocks_are_separated_by_blank_lines)
{
    amark_node_t *doc = test_document(test_heading_text(1, "h"));

    /* document 直下の兄弟の間は空行 1 つ（2.2） */
    NAOS_REQUIRE_NOT_NULL(test_tree_add(doc, test_paragraph("p")));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(doc, test_code_block("c\n", "")));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(doc, test_tree_node(AMARK_NODE_THEMATIC_BREAK)));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(doc, test_tree_literal(AMARK_NODE_HTML_BLOCK, "<hr>\n")));
    NAOS_REQUIRE_NOT_NULL(
        test_tree_add(doc, test_tree_add(test_tree_node(AMARK_NODE_BLOCK_QUOTE), test_paragraph("q"))));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(doc, test_heading_text(2, "i")));
    test_check(doc, "# h\n\np\n\n```\nc\n```\n\n---\n\n<hr>\n\n> q\n\n## i\n");
    amark_node_destroy(doc);
}

NAOS_TEST(block_quote_prefixes)
{
    amark_node_t *doc;
    amark_node_t *quote = test_tree_node(AMARK_NODE_BLOCK_QUOTE);

    /* 最初の行の印と継続行のプレフィックス、段落の間の空行は `>` だけ（2.14、2.15） */
    NAOS_REQUIRE_NOT_NULL(test_tree_add(quote, test_paragraph("a")));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(quote, test_paragraph("b")));
    doc = test_document(quote);
    test_check(doc, "> a\n>\n> b\n");
    amark_node_destroy(doc);

    /* 子のないブロック引用は `>` だけ */
    test_check_single(test_tree_node(AMARK_NODE_BLOCK_QUOTE), ">\n");

    /* 最初の子が見出し・区切り線・コード・HTML でも印の直後に置く */
    test_check_single(test_tree_add(test_tree_node(AMARK_NODE_BLOCK_QUOTE), test_heading_text(2, "h")), "> ## h\n");
    test_check_single(test_tree_add(test_tree_node(AMARK_NODE_BLOCK_QUOTE), test_tree_node(AMARK_NODE_THEMATIC_BREAK)),
                      "> ---\n");
    test_check_single(test_tree_add(test_tree_node(AMARK_NODE_BLOCK_QUOTE), test_code_block("a\n\n  b  \n", "x")),
                      "> ```x\n> a\n>\n>   b  \n> ```\n");
    test_check_single(test_tree_add(test_tree_node(AMARK_NODE_BLOCK_QUOTE),
                                    test_tree_literal(AMARK_NODE_HTML_BLOCK, "<div>\nx\n</div>\n")),
                      "> <div>\n> x\n> </div>\n");

    /* Setext の見出しの各行と下線にもプレフィックスが付く */
    test_check_single(
        test_tree_add(test_tree_node(AMARK_NODE_BLOCK_QUOTE), test_heading_break(1, AMARK_NODE_SOFT_BREAK)),
        "> a\n> b\n> ===\n");
}

NAOS_TEST(nested_block_quotes)
{
    amark_node_t *outer = test_tree_node(AMARK_NODE_BLOCK_QUOTE);
    amark_node_t *inner = test_tree_node(AMARK_NODE_BLOCK_QUOTE);
    amark_node_t *doc;

    /* 入れ子の引用の各行のプレフィックスと空行の `>`（2.14、2.15） */
    NAOS_REQUIRE_NOT_NULL(test_tree_add(inner, test_paragraph("b")));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(inner, test_paragraph("c")));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(outer, test_paragraph("a")));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(outer, inner));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(outer, test_paragraph("d")));
    doc = test_document(outer);
    test_check(doc, "> a\n>\n> > b\n> >\n> > c\n>\n> d\n");
    amark_node_destroy(doc);

    /* 最初の子が引用なら印を同じ行に重ねる */
    test_check_single(
        test_tree_add(test_tree_node(AMARK_NODE_BLOCK_QUOTE),
                      test_tree_add(test_tree_node(AMARK_NODE_BLOCK_QUOTE),
                                    test_tree_add(test_tree_node(AMARK_NODE_BLOCK_QUOTE), test_paragraph("a")))),
        "> > > a\n");

    /* 引用の後の兄弟の段落はプレフィックスなし */
    doc = test_document(test_tree_add(test_tree_node(AMARK_NODE_BLOCK_QUOTE), test_paragraph("a")));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(doc, test_paragraph("b")));
    test_check(doc, "> a\n\nb\n");
    amark_node_destroy(doc);
}

NAOS_TEST(subtree_roots)
{
    amark_node_t *doc = test_document(test_paragraph("p"));
    amark_node_t *heading = test_heading_text(1, "h");
    amark_node_t *quote = test_tree_add(test_tree_node(AMARK_NODE_BLOCK_QUOTE), test_paragraph("a"));

    /* 起点のブロックは前の兄弟との区切りを出さず、改行 1 つで終える（1.2） */
    NAOS_REQUIRE_NOT_NULL(test_tree_add(doc, heading));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(doc, quote));
    test_check_render_with(heading, NULL, "# h\n");
    test_check_render_with(quote, NULL, "> a\n");
    amark_node_destroy(doc);
}

NAOS_TEST(bullet_list_items)
{
    amark_node_t *list = test_add_item(test_add_item(test_list(AMARK_NODE_LIST_BULLET, true, 1), "a"), "b");
    amark_node_t *doc = test_document(list);
    amark_markdown_options_t opts;

    /* 記号と空白 1 つ、tight なら項目の間に空行を出さない（3.1、3.4） */
    test_check(doc, "- a\n- b\n");

    /* 設定の記号 */
    amark_markdown_options_init(&opts);
    opts.bullet_char = '*';
    test_check_with(doc, &opts, "* a\n* b\n");
    opts.bullet_char = '+';
    test_check_with(doc, &opts, "+ a\n+ b\n");

    /* loose なら項目の間に空行 1 つ（3.5） */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_list_tight(list, false));
    test_check(doc, "- a\n\n- b\n");
    amark_node_destroy(doc);

    /* 継続行は記号と空白の幅だけ字下げする（3.1） */
    test_check_single(
        test_tree_add(test_list(AMARK_NODE_LIST_BULLET, true, 1), test_item(test_paragraph_lines("a", "b"))),
        "- a\n  b\n");
}

NAOS_TEST(ordered_list_numbers)
{
    amark_node_t *doc;
    amark_markdown_options_t opts;

    /* 開始番号から 1 ずつ増やす。開始番号 0 も有効（3.2） */
    doc = test_document(test_add_item(test_add_item(test_list(AMARK_NODE_LIST_ORDERED, true, 0), "a"), "b"));
    test_check(doc, "0. a\n1. b\n");
    amark_markdown_options_init(&opts);
    opts.ordered_delimiter = ')';
    test_check_with(doc, &opts, "0) a\n1) b\n");
    amark_node_destroy(doc);

    /* 9 桁を超えるなら開始番号（3.2） */
    test_check_single(test_add_item(test_add_item(test_list(AMARK_NODE_LIST_ORDERED, true, 999999999u), "a"), "b"),
                      "999999999. a\n999999999. b\n");
    test_check_single(
        test_add_item(test_add_item(test_add_item(test_list(AMARK_NODE_LIST_ORDERED, false, 999999998u), "a"), "b"),
                      "c"),
        "999999998. a\n\n999999999. b\n\n999999998. c\n");

    /* 継続行は番号・区切り文字・空白の幅だけ字下げする */
    test_check_single(
        test_tree_add(test_list(AMARK_NODE_LIST_ORDERED, true, 999999999u), test_item(test_paragraph_lines("a", "b"))),
        "999999999. a\n           b\n");
}

NAOS_TEST(ten_items_indent)
{
    amark_node_t *list = test_list(AMARK_NODE_LIST_ORDERED, true, 1);
    int i;

    /* 番号の桁数が変わると継続行の字下げの幅も変わる（3.2） */
    for (i = 0; i < 10; ++i)
    {
        test_append(list, test_item(test_paragraph_lines("a", "b")));
    }

    test_check_single(list, "1. a\n   b\n2. a\n   b\n3. a\n   b\n4. a\n   b\n5. a\n   b\n6. a\n   b\n7. a\n   b\n"
                            "8. a\n   b\n9. a\n   b\n10. a\n    b\n");
}

NAOS_TEST(adjacent_lists_alternate_marks)
{
    amark_node_t *doc = test_document(test_add_item(test_list(AMARK_NODE_LIST_BULLET, true, 1), "a"));
    amark_node_t *item;
    amark_markdown_options_t opts;

    /* 隣接する箇条書きのリストは直前と異なる記号（3.6） */
    test_append(doc, test_add_item(test_list(AMARK_NODE_LIST_BULLET, true, 1), "b"));
    test_append(doc, test_add_item(test_list(AMARK_NODE_LIST_BULLET, true, 1), "c"));
    test_check(doc, "- a\n\n* b\n\n- c\n");
    amark_markdown_options_init(&opts);
    opts.bullet_char = '*';
    test_check_with(doc, &opts, "* a\n\n- b\n\n* c\n");
    opts.bullet_char = '+';
    test_check_with(doc, &opts, "+ a\n\n- b\n\n+ c\n");

    /* 間に別種のリストがあれば隣接ではない */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_list_type(amark_node_get_first_child(doc), AMARK_NODE_LIST_ORDERED));
    test_check(doc, "1. a\n\n- b\n\n* c\n");
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_list_type(amark_node_get_next(amark_node_get_first_child(doc)),
                                                           AMARK_NODE_LIST_ORDERED));
    test_check(doc, "1. a\n\n1) b\n\n- c\n");
    amark_node_destroy(doc);

    /* 隣接する番号付きのリストは直前と異なる区切り文字（3.7） */
    doc = test_document(test_add_item(test_list(AMARK_NODE_LIST_ORDERED, true, 1), "a"));
    test_append(doc, test_add_item(test_list(AMARK_NODE_LIST_ORDERED, true, 3), "b"));
    test_check(doc, "1. a\n\n3) b\n");
    opts.ordered_delimiter = ')';
    test_check_with(doc, &opts, "1) a\n\n3. b\n");
    amark_node_destroy(doc);

    /* 項目の中で隣接するリスト（tight なら改行だけの区切り） */
    item = test_item(test_add_item(test_list(AMARK_NODE_LIST_BULLET, true, 1), "a"));
    test_append(item, test_add_item(test_list(AMARK_NODE_LIST_BULLET, true, 1), "b"));
    test_check_single(test_tree_add(test_list(AMARK_NODE_LIST_BULLET, true, 1), item), "- - a\n  * b\n");
}

NAOS_TEST(item_first_child_on_marker_line)
{
    amark_markdown_options_t opts;
    amark_node_t *doc;
    amark_node_t *quote;

    amark_markdown_options_init(&opts);

    /* 最初の子がリスト・ブロック引用・見出し・コード・HTML・区切り線なら印と同じ行から書く（3.8） */
    test_check_single(test_tree_add(test_list(AMARK_NODE_LIST_BULLET, true, 1),
                                    test_item(test_add_item(test_list(AMARK_NODE_LIST_BULLET, true, 1), "a"))),
                      "- - a\n");
    test_check_single(test_tree_add(test_list(AMARK_NODE_LIST_ORDERED, true, 1),
                                    test_item(test_add_item(test_list(AMARK_NODE_LIST_ORDERED, true, 2), "a"))),
                      "1. 2. a\n");

    quote = test_tree_add(test_tree_node(AMARK_NODE_BLOCK_QUOTE), test_paragraph("a"));
    test_append(quote, test_paragraph("b"));
    test_check_single(test_tree_add(test_list(AMARK_NODE_LIST_BULLET, true, 1), test_item(quote)),
                      "- > a\n  >\n  > b\n");
    test_check_single(test_tree_add(test_list(AMARK_NODE_LIST_BULLET, true, 1), test_item(test_heading_text(2, "h"))),
                      "- ## h\n");
    test_check_single(
        test_tree_add(test_list(AMARK_NODE_LIST_ORDERED, true, 1), test_item(test_code_block("a\n\nb\n", "x"))),
        "1. ```x\n   a\n\n   b\n   ```\n");
    test_check_single(test_tree_add(test_list(AMARK_NODE_LIST_BULLET, true, 1),
                                    test_item(test_tree_literal(AMARK_NODE_HTML_BLOCK, "<div>\nx\n</div>\n"))),
                      "- <div>\n  x\n  </div>\n");

    /* 区切り線は同じ行のリスト記号と同じ文字なら `_`（2.9） */
    doc = test_document(test_tree_add(test_list(AMARK_NODE_LIST_BULLET, true, 1),
                                      test_item(test_tree_node(AMARK_NODE_THEMATIC_BREAK))));
    test_check(doc, "- ___\n");
    opts.bullet_char = '*';
    opts.thematic_break_char = '*';
    test_check_with(doc, &opts, "* ___\n");
    opts.thematic_break_char = '-';
    test_check_with(doc, &opts, "* ---\n");
    opts.bullet_char = '+';
    opts.thematic_break_char = '*';
    test_check_with(doc, &opts, "+ ***\n");
    amark_node_destroy(doc);

    /* 入れ子の項目の行の記号も同じ行の記号として扱う */
    test_check_single(test_tree_add(test_list(AMARK_NODE_LIST_ORDERED, true, 1),
                                    test_item(test_tree_add(test_list(AMARK_NODE_LIST_BULLET, true, 1),
                                                            test_item(test_tree_node(AMARK_NODE_THEMATIC_BREAK))))),
                      "1. - ___\n");
}

NAOS_TEST(tight_item_selects_forms_after_paragraph)
{
    amark_markdown_options_t opts;
    amark_node_t *item = test_item(test_paragraph("a"));
    amark_node_t *doc;

    amark_markdown_options_init(&opts);
    opts.heading_style = AMARK_MARKDOWN_HEADING_SETEXT;

    /* tight な項目の中の子の間は改行だけ（3.4）。段落の直後の見出しは ATX（2.7） */
    test_append(item, test_heading_text(2, "h"));
    doc = test_document(test_tree_add(test_list(AMARK_NODE_LIST_BULLET, true, 1), item));
    test_check_with(doc, &opts, "- a\n  ## h\n");
    amark_node_destroy(doc);

    /* 段落の直後の区切り線の `-` は `_`（2.9）。`*` はそのまま */
    item = test_item(test_paragraph("a"));
    test_append(item, test_tree_node(AMARK_NODE_THEMATIC_BREAK));
    doc = test_document(test_tree_add(test_list(AMARK_NODE_LIST_BULLET, true, 1), item));
    test_check(doc, "- a\n  ___\n");
    opts.thematic_break_char = '*';
    test_check_with(doc, &opts, "- a\n  ***\n");
    amark_node_destroy(doc);

    /* 段落の後のコードとリストも改行だけで区切る */
    item = test_item(test_paragraph("a"));
    test_append(item, test_code_block("c\n", ""));
    test_append(item, test_add_item(test_list(AMARK_NODE_LIST_BULLET, true, 1), "b"));
    doc = test_document(test_tree_add(test_list(AMARK_NODE_LIST_BULLET, true, 1), item));
    test_check(doc, "- a\n  ```\n  c\n  ```\n  - b\n");
    amark_node_destroy(doc);

    /* loose な項目の中では空行で区切るため Setext・`-` のまま */
    item = test_item(test_paragraph("a"));
    test_append(item, test_heading_text(2, "h"));
    test_append(item, test_tree_node(AMARK_NODE_THEMATIC_BREAK));
    doc = test_document(test_tree_add(test_list(AMARK_NODE_LIST_BULLET, false, 1), item));
    opts.thematic_break_char = '-';
    test_check_with(doc, &opts, "- a\n\n  h\n  ---\n\n  ---\n");
    amark_node_destroy(doc);
}

NAOS_TEST(empty_items)
{
    amark_node_t *list = test_list(AMARK_NODE_LIST_BULLET, true, 1);
    amark_node_t *doc;

    /* 子のない項目は記号だけの行（3.3）。後の兄弟は次の行から */
    test_append(list, test_item(NULL));
    test_append(list, test_item(test_paragraph("b")));
    test_append(list, test_item(NULL));
    doc = test_document(list);
    test_check(doc, "-\n- b\n-\n");
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_list_tight(list, false));
    test_check(doc, "-\n\n- b\n\n-\n");
    amark_node_destroy(doc);

    test_check_single(test_tree_add(test_list(AMARK_NODE_LIST_ORDERED, true, 7), test_item(NULL)), "7.\n");

    /* 空の項目の後のブロックは空行の後 */
    doc = test_document(test_tree_add(test_list(AMARK_NODE_LIST_BULLET, true, 1), test_item(NULL)));
    test_append(doc, test_paragraph("p"));
    test_check(doc, "-\n\np\n");
    amark_node_destroy(doc);
}

NAOS_TEST(nested_quotes_and_lists)
{
    amark_node_t *inner_item = test_item(test_paragraph_lines("a", "b"));
    amark_node_t *inner_quote;
    amark_node_t *outer_quote;
    amark_node_t *node;
    int i;

    /* 引用と項目の入れ子では各行に外側から順にすべてのプレフィックスを付ける（3.9） */
    test_append(inner_item, test_paragraph("c"));
    inner_quote = test_tree_add(test_tree_node(AMARK_NODE_BLOCK_QUOTE),
                                test_tree_add(test_list(AMARK_NODE_LIST_BULLET, false, 1), inner_item));
    outer_quote = test_tree_add(test_tree_node(AMARK_NODE_BLOCK_QUOTE),
                                test_tree_add(test_list(AMARK_NODE_LIST_ORDERED, true, 1), test_item(inner_quote)));
    test_check_single(outer_quote, "> 1. > - a\n>    >   b\n>    >\n>    >   c\n");

    /* 深い入れ子（引用 > リスト > 項目 を 6 段） */
    node = test_paragraph_lines("x", "y");
    for (i = 0; i < 6; ++i)
    {
        node = test_tree_add(test_tree_node(AMARK_NODE_BLOCK_QUOTE),
                             test_tree_add(test_list(AMARK_NODE_LIST_BULLET, true, 1), test_item(node)));
    }

    test_check_single(node, "> - > - > - > - > - > - x\n>   >   >   >   >   >   y\n");

    /* 項目 > リスト > 項目 の入れ子の継続行 */
    node = test_paragraph_lines("x", "y");
    for (i = 0; i < 3; ++i)
    {
        node = test_tree_add(test_list(AMARK_NODE_LIST_ORDERED, true, 10), test_item(node));
    }

    test_check_single(node, "10. 10. 10. x\n            y\n");
}

NAOS_TEST(tight_and_loose_lists)
{
    amark_node_t *item = test_item(test_paragraph("a"));
    amark_node_t *list;
    amark_node_t *doc;

    /* tight: 項目の間と項目の子の間に空行を出さない（3.4） */
    test_append(item, test_add_item(test_list(AMARK_NODE_LIST_BULLET, true, 1), "b"));
    list = test_add_item(test_tree_add(test_list(AMARK_NODE_LIST_BULLET, true, 1), item), "c");
    doc = test_document(list);
    test_check(doc, "- a\n  - b\n- c\n");

    /* loose: 項目の間と項目の子の間に空行 1 つ（3.5）。入れ子の tight なリストはそのまま */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_list_tight(list, false));
    test_check(doc, "- a\n\n  - b\n\n- c\n");

    /* loose な項目の中の段落の間も空行 */
    test_append(item, test_paragraph("d"));
    test_check(doc, "- a\n\n  - b\n\n  d\n\n- c\n");
    amark_node_destroy(doc);

    /* リストの後の段落は空行の後 */
    doc = test_document(test_paragraph("p"));
    test_append(doc, test_add_item(test_add_item(test_list(AMARK_NODE_LIST_ORDERED, true, 1), "a"), "b"));
    test_append(doc, test_paragraph("q"));
    test_check(doc, "p\n\n1. a\n2. b\n\nq\n");
    amark_node_destroy(doc);
}

NAOS_TEST(list_subtree_roots)
{
    amark_node_t *doc = test_document(test_add_item(test_list(AMARK_NODE_LIST_BULLET, true, 1), "a"));
    amark_node_t *list;
    amark_node_t *item = test_item(test_paragraph("x"));
    amark_node_t *ordered;

    /* 起点の項目・リストは木の中と同じ規則で出力する（1.2）。tight は親のリストから決める */
    test_append(item, test_add_item(test_list(AMARK_NODE_LIST_BULLET, true, 1), "y"));
    list = test_tree_add(test_list(AMARK_NODE_LIST_BULLET, true, 1), item);
    test_append(doc, list);
    test_check_render_with(item, NULL, "* x\n  - y\n");
    test_check_render_with(list, NULL, "* x\n  - y\n");
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_list_tight(list, false));
    test_check_render_with(item, NULL, "* x\n\n  - y\n");

    /* 番号付きの 3 番目の項目と、隣接する番号付きのリストの起点 */
    ordered = test_add_item(test_add_item(test_add_item(test_list(AMARK_NODE_LIST_ORDERED, true, 8), "a"), "b"), "c");
    test_append(doc, test_add_item(test_list(AMARK_NODE_LIST_ORDERED, true, 1), "p"));
    test_append(doc, ordered);
    test_check_render_with(amark_node_get_last_child(ordered), NULL, "10) c\n");
    test_check_render_with(ordered, NULL, "8) a\n9) b\n10) c\n");

    amark_node_destroy(doc);

    /* 9 桁を超える位置の起点の項目は開始番号 */
    ordered = test_add_item(
        test_add_item(test_add_item(test_list(AMARK_NODE_LIST_ORDERED, true, 999999999u), "a"), "b"), "c");
    test_check_render_with(amark_node_get_last_child(ordered), NULL, "999999999. c\n");
    amark_node_destroy(ordered);
}

/*
 * input を commonmark でパースした木を opts で描画して expected と一致し、再パースした HTML が元と一致し、
 * 再パースした木の描画も expected と同じ（冪等）ことを確かめる
 */
static void test_check_parsed(const char *input, const amark_markdown_options_t *opts, const char *expected)
{
    amark_node_t *doc = NULL;
    amark_node_t *again = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_parse(input, strlen(input), NULL, &doc));
    test_check_with(doc, opts, expected);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_parse(expected, strlen(expected), NULL, &again));
    test_check_render_with(again, opts, expected);
    amark_node_destroy(again);
    amark_node_destroy(doc);
}

NAOS_TEST(marker_only_line_is_not_thematic_break)
{
    amark_markdown_options_t opts;

    /*
     * 最初の項目が空の箇条書きのリストが印だけの行で同じ行の記号と同じ記号を使うと、行全体が区切り線になる
     * （`- - -`）。行にない記号に替える
     */
    test_check_parsed("* - -\n", NULL, "- - *\n");
    test_check_parsed("- * -\n", NULL, "- - *\n");
    test_check_parsed("1. * - -\n", NULL, "1. - - *\n");
    test_check_parsed("> * - -\n", NULL, "> - - *\n");
    test_check_parsed("- a\n  * - -\n", NULL, "- a\n  - - *\n");

    amark_markdown_options_init(&opts);
    opts.bullet_char = '*';
    test_check_parsed("* - -\n", &opts, "* * -\n");
    test_check_parsed("- * -\n", &opts, "* * -\n");
    test_check_parsed("1. * - -\n", &opts, "1. * * -\n");
    test_check_parsed("> * - -\n", &opts, "> * * -\n");
    test_check_parsed("- a\n  * - -\n", &opts, "* a\n  * * -\n");

    /* 項目に内容があれば区切り線にならないため替えない */
    test_check_parsed("- - - a\n", NULL, "- - - a\n");

    /* 替えた記号はフレームに記録し、後の兄弟のリストはそれと異なる記号を使う（木からの `*` では 1 つにつながる） */
    test_check_parsed("- *\n  - b\n", NULL, "- *\n  - b\n");
}

/* リストの前後を空行で区切り、リストの前に HTML のコメントを書くフック（項目は組み込みが出力する） */
static amark_error_t test_comment_hook(amark_markdown_context_t *ctx, const amark_node_t *node,
                                       amark_node_iter_event_t event, void *user_data)
{
    amark_error_t err;

    (void)node;
    (void)user_data;

    err = amark_markdown_context_ensure_blank_line(ctx);
    if ((err != AMARK_OK) || (event != AMARK_NODE_ITER_ENTER))
    {
        return err;
    }

    err = amark_markdown_context_write(ctx, amark_slice_from_cstr("<!-- list -->"));
    if (err != AMARK_OK)
    {
        return err;
    }

    return amark_markdown_context_ensure_blank_line(ctx);
}

NAOS_TEST(items_of_hooked_lists)
{
    amark_markdown_renderer_t *renderer = NULL;
    amark_node_t *doc = test_document(test_add_item(test_list(AMARK_NODE_LIST_ORDERED, true, 1), "a"));
    amark_buffer_t out;
    const char *expected = "<!-- list -->\n\n1. a\n\n<!-- list -->\n\n1) b\n2) c\n";

    /*
     * リストをフックが出力したとき、項目の記号と番号は木から求める（隣接するリストの区切り文字を含む）。
     * リストの前の区切りはフックが担う
     */
    test_append(doc, test_add_item(test_add_item(test_list(AMARK_NODE_LIST_ORDERED, true, 1), "b"), "c"));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_create(NULL, &renderer));
    NAOS_REQUIRE_INT_EQ(AMARK_OK,
                        amark_markdown_renderer_set_hook(renderer, amark_node_kind_get_standard(AMARK_NODE_LIST),
                                                         test_comment_hook, NULL));
    amark_buffer_init(&out);
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_renderer_render(renderer, doc, &out));
    NAOS_CHECK_MEM_EQ(expected, strlen(expected), out.data, out.len);
    amark_buffer_deinit(&out);
    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
}

NAOS_TEST(approx_code_block_without_trailing_newline)
{
    amark_node_t *doc = test_document(test_code_block("a", ""));

    /* 末尾が改行でない内容は改行を補って閉じる（再パースで内容の末尾に改行が付く） */
    test_check_approx(doc, "```\na\n```\n", "<pre><code>a\n</code></pre>\n");
    amark_node_destroy(doc);
}

NAOS_TEST(approx_adjacent_paragraphs_in_tight_item)
{
    amark_node_t *item = test_item(test_paragraph("a"));
    amark_node_t *doc;

    /* tight なリストの項目の中で隣接する段落は空行で区切る（再パースで loose なリストになる） */
    test_append(item, test_paragraph("b"));
    doc = test_document(test_add_item(test_tree_add(test_list(AMARK_NODE_LIST_BULLET, true, 1), item), "c"));
    test_check_approx(doc, "- a\n\n  b\n- c\n",
                      "<ul>\n<li>\n<p>a</p>\n<p>b</p>\n</li>\n<li>\n<p>c</p>\n</li>\n</ul>\n");
    amark_node_destroy(doc);

    /* 段落の間に別のブロックがあれば改行だけ */
    item = test_item(test_paragraph("a"));
    test_append(item, test_tree_node(AMARK_NODE_THEMATIC_BREAK));
    test_append(item, test_paragraph("b"));
    doc = test_document(test_tree_add(test_list(AMARK_NODE_LIST_BULLET, true, 1), item));
    test_check(doc, "- a\n  ___\n  b\n");
    amark_node_destroy(doc);
}

NAOS_TEST(approx_tight_context_after_paragraph)
{
    amark_node_t *item = test_item(test_paragraph("a"));
    amark_node_t *doc;

    /* tight な文脈で段落の直後の開始番号 1 以外の番号付きリストは改行だけで区切る（遅延継続になる） */
    test_append(item, test_add_item(test_list(AMARK_NODE_LIST_ORDERED, true, 2), "b"));
    doc = test_document(test_tree_add(test_list(AMARK_NODE_LIST_BULLET, true, 1), item));
    test_check_approx(doc, "- a\n  2. b\n", "<ul>\n<li>a\n2. b</li>\n</ul>\n");
    amark_node_destroy(doc);
}

NAOS_TEST(approx_empty_paragraph_and_list)
{
    amark_node_t *doc = test_document(test_paragraph("a"));

    /* 空の paragraph と項目のない list は区切りだけ（再パースで消える） */
    test_append(doc, test_tree_node(AMARK_NODE_PARAGRAPH));
    test_append(doc, test_list(AMARK_NODE_LIST_BULLET, true, 1));
    test_append(doc, test_paragraph("b"));
    test_check_approx(doc, "a\n\nb\n", "<p>a</p>\n<p>b</p>\n");
    amark_node_destroy(doc);

    doc = test_document(test_tree_node(AMARK_NODE_PARAGRAPH));
    test_check_approx(doc, "", "");
    amark_node_destroy(doc);
}

NAOS_TEST(approx_unterminated_html_block)
{
    amark_node_t *doc = test_document(test_tree_literal(AMARK_NODE_HTML_BLOCK, "<pre>\nx\n"));

    /* 終了条件のない HTML block の内容はそのまま書く（再パースで後続のブロックを取り込む） */
    test_append(doc, test_paragraph("b"));
    test_check_approx(doc, "<pre>\nx\n\nb\n", "<pre>\nx\n\nb\n");
    amark_node_destroy(doc);
}

NAOS_TEST(approx_blank_code_line_in_item)
{
    amark_node_t *doc = test_document(
        test_tree_add(test_list(AMARK_NODE_LIST_BULLET, true, 1), test_item(test_code_block("a\n  \nb\n", ""))));

    /* 項目の中のコードブロックの空白だけの行はそのまま書く（再パースで空行になる） */
    test_check_approx(doc, "- ```\n  a\n    \n  b\n  ```\n",
                      "<ul>\n<li>\n<pre><code>a\n\nb\n</code></pre>\n</li>\n</ul>\n");
    amark_node_destroy(doc);
}

NAOS_TEST(heading_with_multiline_html_is_setext)
{
    amark_node_t *heading = test_heading_text(1, "a ");

    /*
     * 内容に改行を含む HTML inline は soft break と同じく Setext を選ぶ（ATX では行が分かれる）。内容の改行の後の
     * 行は空白 4 つで字下げする（MarkdownInline の「改行を含む HTML inline」）
     */
    test_append(heading, test_tree_literal(AMARK_NODE_HTML_INLINE, "<span\nx>"));
    test_check_single(heading, "a <span\n    x>\n===\n");

    /* soft break・line break だけの内容は Setext にしない（近似規則。インラインのテストで確かめる） */
    test_check_single(test_tree_add(test_heading(1), test_tree_node(AMARK_NODE_SOFT_BREAK)), "# &#10;\n");
}

NAOS_TEST(setext_option_heading_starting_with_html)
{
    amark_markdown_options_t opts;
    amark_node_t *doc;
    amark_node_t *heading;

    amark_markdown_options_init(&opts);
    opts.heading_style = AMARK_MARKDOWN_HEADING_SETEXT;

    /* 最初の出力が HTML inline の見出しは Setext では HTML block になるため ATX */
    doc = test_document(test_tree_add(test_heading(1), test_tree_literal(AMARK_NODE_HTML_INLINE, "<div>")));
    test_check_with(doc, &opts, "# <div>\n");
    amark_node_destroy(doc);

    heading = test_tree_add(test_heading(2), test_tree_literal(AMARK_NODE_HTML_INLINE, "<span>"));
    test_append(heading, test_tree_literal(AMARK_NODE_TEXT, "a"));
    doc = test_document(heading);
    test_check_with(doc, &opts, "## <span>a\n");
    amark_node_destroy(doc);

    /* HTML inline が最初の出力でなければ設定どおり Setext */
    heading = test_heading_text(1, "a ");
    test_append(heading, test_tree_literal(AMARK_NODE_HTML_INLINE, "<div>"));
    doc = test_document(heading);
    test_check_with(doc, &opts, "a <div>\n===\n");
    amark_node_destroy(doc);
}

NAOS_TEST(heading_with_break_starting_with_html_is_setext)
{
    amark_markdown_options_t opts;

    amark_markdown_options_init(&opts);

    /*
     * 改行を含むレベル 1・2 の見出しは最初の出力が HTML inline でも Setext（ATX では line break の `<br />` が
     * 失われ、改行を含む HTML inline で行が分かれる）。パーサが生成した木で確かめる
     */
    test_check_parsed("<span> a\\\nb\n===\n", &opts, "<span> a\\\nb\n===\n");
    test_check_parsed("<span> b<a\nb='c'>x\n===\n", &opts, "<span> b<a\n    b='c'>x\n===\n");

    opts.line_break = AMARK_MARKDOWN_LINE_BREAK_SPACES;
    test_check_parsed("<span>a  \nb\n---\n", &opts, "<span>a  \nb\n---\n");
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

NAOS_TEST(heading_after_trailing_paragraph)
{
    amark_markdown_options_t opts;

    /*
     * 前の兄弟の末尾（list・item・block quote の最後の子を下った先）が段落なら、改行だけで続けた見出しは Setext に
     * しない（下線の前の行が遅延継続行として段落に取り込まれる。9.1）
     */
    test_option_set(1u, &opts);
    test_check_parsed("- 2) a\n    # b\n", &opts, "* 2) a\n  # b\n");
    test_check_parsed("- > a\n  # b\n", &opts, "* > a\n  # b\n");
    test_check_sets("- 2) a\n    # b\n");
    test_check_sets("- > a\n  # b\n");

    /* 区切り線の文字は前の兄弟自身だけを見る（遅延継続行は Setext の下線にならない） */
    test_check_parsed("- - a\n  ---\n", NULL, "- - a\n  ---\n");
    test_check_sets("- - a\n  ---\n");
}

NAOS_TEST(list_ending_in_unclosed_html_block)
{
    /*
     * list・item の最後の子を下った先が閉じていない型 1〜5 の HTML block なら、リストの後は改行だけで区切る
     * （空行は項目の継続として HTML block の内容に取り込まれる。9.1）
     */
    test_check_parsed("- <!--\n>\n", NULL, "- <!--\n>\n");
    test_check_parsed("1. <!--\n[\n", NULL, "1. <!--\n\\[\n");
    test_check_parsed("- - <!--\n[\n", NULL, "- - <!--\n\\[\n");
    test_check_parsed("- <script>\n[\n", NULL, "- <script>\n\\[\n");
    test_check_parsed("- <?x\n[\n", NULL, "- <?x\n\\[\n");
    test_check_parsed("- <!X\n[\n", NULL, "- <!X\n\\[\n");
    test_check_parsed("- <![CDATA[\n[\n", NULL, "- <![CDATA[\n\\[\n");
    test_check_sets("- <!--\n>\n");
    test_check_sets("1. <!--\n[\n");
    test_check_sets("- - <!--\n[\n");

    /* 閉じた HTML block、型 6・7、block quote の中の HTML block の後は空行で区切る */
    test_check_parsed("- <!-- -->\n[\n", NULL, "- <!-- -->\n\n\\[\n");
    test_check_parsed("- <script></SCRIPT>\n[\n", NULL, "- <script></SCRIPT>\n\n\\[\n");
    test_check_parsed("- <div>\n[\n", NULL, "- <div>\n\n\\[\n");
    test_check_parsed("- > <!--\n[\n", NULL, "- > <!--\n\n\\[\n");
    test_check_sets("- <!-- -->\n[\n");
    test_check_sets("- > <!--\n[\n");
}

NAOS_TEST(type7_tag_after_open_paragraph)
{
    amark_node_t *doc;
    amark_node_t *quote;
    amark_node_t *paragraph;

    /*
     * 前の兄弟の末尾が段落で、list / block quote の最初の段落の最初の行が型 7 の HTML タグだけでも、区切りは通常の
     * まま（空行）にし、その段落は参照されない定義の行の後に書く（前の段落を開いたまま書く規則は廃止した。入れ子の
     * 引用などで参照実装の判定が再現されない形があるため。9.1）
     */
    test_check_parsed("1. b\n* <b>\n", NULL, "1. b\n\n- [x]: #\n  <b>\n");
    test_check_parsed("> x\n- <b>\n", NULL, "> x\n\n- [x]: #\n  <b>\n");
    test_check_parsed("- x\n> <b>\n", NULL, "- x\n\n> [x]: #\n> <b>\n");
    test_check_parsed("> x\n- - <b>\n", NULL, "> x\n\n- - [x]: #\n    <b>\n");
    test_check_parsed("> x\n- <b>\n  c\n", NULL, "> x\n\n- [x]: #\n  <b>\n  c\n");
    test_check_parsed("1. b\n* </b >\n", NULL, "1. b\n\n- [x]: #\n  </b >\n");
    test_check_parsed("1. b\n* <b>\n\n  c\n", NULL, "1. b\n\n- [x]: #\n  <b>\n\n  c\n");
    test_check_parsed("a\n> > [r]: u\n<b>\n", NULL, "a\n\n> > [x]: #\n> > <b>\n");
    test_check_parsed("- a\n- <b>\n", NULL, "- a\n- [x]: #\n  <b>\n");
    test_check_sets("a\n> > [r]: u\n<b>");
    test_check_sets("- a\n- <b>");
    test_check_sets("1. b\n* <b>\n");
    test_check_sets("> x\n- <b>\n");
    test_check_sets("- x\n> <b>\n");
    test_check_sets("> x\n- - <b>\n");
    test_check_sets("> x\n- <b>\n  c\n");
    test_check_sets("1. b\n* <b>\n\n  c\n");

    /* 最初の行がタグだけでなければ空行で区切る */
    test_check_parsed("> x\n- <b> y\n", NULL, "> x\n\n- <b> y\n");

    /*
     * 最初の行が line break で終わるなら空行で区切る（HTML inline だけの行の後の line break はバックスラッシュ形式で
     * 書かれ、その行はタグだけにならない。改行だけで区切ると loose なリストが tight として再パースされる）
     */
    test_check_parsed("- a\n\n- <b>\\\nb\n", NULL, "- a\n\n- <b>\\\n  b\n");
    test_check_parsed("- a\n\n- </b>\\\nb\n", NULL, "- a\n\n- </b>\\\n  b\n");
    test_check_sets("- a\n\n- <b>\\\nb");
    test_check_sets("- a\n\n- </b>\\\nb");
    test_check_sets("2)  ]]>*\n\n2) </b>   \\\n<b\n>    ]]>");

    /* タグの後の空白だけの text は行末で `&#32;` に書かれ、行がタグだけにならないため空行で区切る */
    test_check_parsed("1. &<b>\n\n1. <b>&#32;\n\n", NULL, "1. \\&<b>\n\n2. <b>&#32;\n");
    test_check_sets("1. &<b>\n\n1. <b>&#32;\n\n");

    /* 下った先が Setext で書く見出しでも段落と同じく、参照されない定義の行の後に書く */
    test_check_parsed("- a\n> <b>\n> c\n> ---\n", NULL, "- a\n\n> [x]: #\n> <b>\n> c\n> ---\n");
    test_check_parsed("- a\n>     <div>\n> c\n> ---\n", NULL, "- a\n\n> [x]: #\n>     <div>\n> c\n> ---\n");
    test_check_sets("- a\n> <b>\n> c\n> ---");
    test_check_sets("- a\n>     <div>\n> c\n> ---");
    test_check_sets("1. <b\n>     <!-->\n===\n<b\n>- \n&[");

    /*
     * 前の兄弟とノードがどちらも block quote なら空行で区切り（改行だけでは 1 つの引用につながる）、参照されない
     * 定義の行の後にタグを書く
     */
    paragraph = test_tree_add(test_tree_node(AMARK_NODE_PARAGRAPH), test_tree_literal(AMARK_NODE_HTML_INLINE, "<b>"));
    quote = test_tree_add(test_tree_node(AMARK_NODE_BLOCK_QUOTE), paragraph);
    doc = test_document(test_tree_add(test_tree_node(AMARK_NODE_BLOCK_QUOTE), test_paragraph("x")));
    test_append(doc, quote);
    test_check_with(doc, NULL, "> x\n\n> [x]: #\n> <b>\n");
    amark_node_destroy(doc);
}

NAOS_TEST(unclosed_html_block_trailing_blank_lines)
{
    /*
     * 閉じていない HTML block の内容の末尾の空行はプレフィックスだけの行として書き、文書の末尾でも除かない
     * （除くと再パースで内容の空行が失われる。2.13、9.1）
     */
    test_check_parsed("<!--\n\n", NULL, "<!--\n\n");
    test_check_parsed("<!a\n\n", NULL, "<!a\n\n");
    test_check_parsed("<!--\n\n\n", NULL, "<!--\n\n\n");
    test_check_parsed("> <!--\n>\n", NULL, "> <!--\n>\n");
    test_check_parsed("1. <!--\n   \n", NULL, "1. <!--\n\n");
    test_check_parsed("- <!--\n  \n]\n", NULL, "- <!--\n\n\\]\n");
    test_check_sets("<!--\n\n");
    test_check_sets("<!a\n\n");
    test_check_sets("<!--\n\n\n");
    test_check_sets("> <!--\n>");
    test_check_sets("1. <!--\n   ");
    test_check_sets("- <!--\n  \n]");
    test_check_sets("> - <!--\n>\n>\n");

    /* 閉じた HTML block と末尾の空行のない内容はそのまま（末尾の改行 1 つは書かない） */
    test_check_parsed("<!-- -->\n\na\n", NULL, "<!-- -->\n\na\n");
    test_check_parsed("<!--\n", NULL, "<!--\n");
}

NAOS_TEST(html_block_with_leading_space_after_marker)
{
    amark_markdown_options_t opts;

    /*
     * 内容の最初の行が空白で始まる HTML block を項目の印の直後に書く場合は、印の後で改行して継続行に書く（印の直後の
     * 空白は印の幅に数えられ、内容の先頭の空白が失われる。2.13、3.8、9.1）
     */
    test_check_parsed("*\n   <!--\n", NULL, "-\n   <!--\n");
    test_check_parsed("1.\n    <b>\n", NULL, "1.\n    <b>\n");
    test_check_parsed("-\n   <v>\n", NULL, "-\n   <v>\n");
    test_check_parsed("2)\n    <!--\n", NULL, "2.\n    <!--\n");
    test_check_parsed("- -\n     <!--\n", NULL, "- *\n     <!--\n");
    test_check_sets("*\n   <!--");
    test_check_sets("1.\n    <b>");
    test_check_sets("-\n   <v>");
    test_check_sets("2)\n    <!--");
    test_check_sets("- -\n     <!--");
    test_check_sets("- 1.\n       <div>\n");

    /* 印だけになる行が区切り線にならないよう、同じ行にある記号を避ける（3.1） */
    test_check_parsed("* - -\n       <!--\n", NULL, "- - *\n       <!--\n");
    test_check_sets("* - -\n       <!--\n");
    test_option_set(1u, &opts);
    test_check_parsed("- * *\n       <!--\n", &opts, "* * -\n       <!--\n");

    /* 空白で始まらない内容とブロック引用の中は印と同じ行に書く */
    test_check_parsed("- <b>\n", NULL, "- <b>\n");
    test_check_parsed("- >  <b>\n", NULL, "- >  <b>\n");
    test_check_sets("- >  <b>\n");
}

NAOS_TEST(html_block_with_leading_space_after_list)
{
    amark_markdown_options_t opts;

    /*
     * 前の兄弟が list で、内容の先頭の空白の数が最後の項目の印の幅以上なら、最後の項目の印の後の空白を増やして
     * 幅を広げる（空行の後で印の幅以上字下げした行は項目の継続になる。3.1、9.1）
     */
    test_check_parsed("*  >\n  <b>\n", NULL, "-  >\n\n  <b>\n");
    test_check_parsed("-   a\n\n  <div>\n", NULL, "-  a\n\n  <div>\n");
    test_check_parsed("-    a\n-    b\n\n   <!--\n", NULL, "- a\n-   b\n\n   <!--\n");
    test_check_parsed("2.  [\n\n   <div>\n", NULL, "2.  \\[\n\n   <div>\n");
    test_check_sets("*  >\n  <b>");
    test_check_sets("-   a\n\n  <div>\n");
    test_check_sets("-    a\n-    b\n\n   <!--\n");
    test_check_sets("2.  [\n\n   <div>\n");
    test_check_sets("- - a\n\n   <div>\n");
    test_option_set(1u, &opts);
    test_check_parsed("1.  a\n\n   <div>\n", &opts, "1)  a\n\n   <div>\n");

    /* 幅が 4 以上の印は広げない */
    test_check_parsed("10.  a\n\n   <div>\n", NULL, "10. a\n\n   <div>\n");

    /* 空白の数が印の幅より小さければ広げない */
    test_check_parsed("- a\n\n <b>\n", NULL, "- a\n\n <b>\n");
}

NAOS_TEST(html_block_with_leading_space_after_list_with_empty_last_item)
{
    amark_markdown_options_t opts;

    /*
     * 前の兄弟が list で、内容の先頭の空白の数 k が最後の項目の印の幅 W 以上で、最後の項目の最初の行が空（子がない、
     * または印の後で改行する）なら、リストのすべての項目の印の前に空白 k + 1 − W 個を書き、継続行のプレフィックスも
     * 同じだけ広げる（空の最初の行の後で W 以上字下げした行は項目の継続になる。2.13、3.1、9.1）
     */
    test_check_parsed("- # x\n   -\n    <a>\n", NULL, "- # x\n   -\n    <a>\n");
    test_check_parsed("- # x\n   - y\n   -\n    <a>\n", NULL, "- # x\n   - y\n   -\n    <a>\n");
    test_check_sets("- # x\n   -\n    <a>");
    test_check_sets("- # x\n   - y\n   -\n    <a>");

    /*
     * 最後の項目に子がなく、HTML block との間を空行で区切るなら字下げしない（空の項目は空行で閉じる。字下げすると
     * 前の兄弟のリストの項目の継続になりうる）
     */
    test_check_parsed("-\n\n  <b>\n", NULL, "-\n\n  <b>\n");
    test_check_parsed("- a\n-\n\n   <b>\n", NULL, "- a\n-\n\n   <b>\n");
    test_check_parsed("> -\n>\n>   <b>\n", NULL, "> -\n>\n>   <b>\n");
    test_check_sets("-\n\n  <b>\n");
    test_check_sets("- a\n-\n\n   <b>\n");
    test_check_sets("1.\n\n   <b>\n");
    test_check_sets("> -\n>\n>   <b>\n");
    test_check_sets("  * <div>\n   -\n   <!-- c -->\n");

    /*
     * 項目の最初の子のリストは、印の後で改行してから字下げした印を書く（印と同じ行の空白は外側の項目の印の幅に
     * 数えられる）。外側の項目の最初の行は空になる
     */
    test_check_parsed("-\n    -\n    <a>\n", NULL, "-\n   -\n    <a>\n");
    test_check_parsed("1.\n    1.\n      <a>\n", NULL, "1.\n    1.\n      <a>\n");
    test_check_parsed("1. - a<b>\n    - \n     </a>\n", NULL, "1.\n    - a<b>\n    -\n     </a>\n");
    test_check_sets("-\n    -\n    <a>");
    test_check_sets("1.\n    1.\n     <a>");
    test_check_sets("1.\n    1.\n      <a>");
    test_check_sets("- -\n    -\n    <a>");
    test_check_sets("1. - a<b>\n    - \n     </a>");
    test_check_sets("- -\n     -\n      <a>\n\n  <b>");

    /*
     * 印の前に空白を書くリストの前の兄弟のリストは、その空白を先頭の空白として同じ規則で字下げする（字下げした印の行が
     * 前のリストの最後の項目の継続にならないように）。項目の最初の子のリストも、最後の項目の最初の行が空でなければ
     * 字下げせず、印の幅を広げる
     */
    test_check_parsed("* *  c\n    -\n     <!--\n", NULL, "- -  c\n    *\n     <!--\n");
    test_check_parsed("- # x\n  -  y\n    *\n     <!--\n", NULL, "- # x\n  -  y\n    *\n     <!--\n");
    test_check_sets("- # x\n  -  y\n    *\n     <!--");
    test_check_sets("* *  c\n    -\n     <!--");
    test_check_sets("* *   b c\n    -\n     <!-- c -->\n   --\n");

    /* 印だけになる行は区切り線にしない */
    test_check_parsed("- - +\n       -\n        <a>\n", NULL, "- - *\n       -\n        <a>\n");
    test_check_sets("- - +\n       -\n        <a>");
    test_option_set(1u, &opts);
    test_check_parsed("-\n    -\n    <a>\n", &opts, "*\n   *\n    <a>\n");
}

NAOS_TEST(separator_exceptions_after_items)
{
    amark_node_t *doc;
    amark_node_t *list;
    amark_node_t *paragraph;

    /* 閉じていない HTML block で終わる項目の後の項目は、loose なリストでも改行だけで区切る（9.1） */
    test_check_parsed("- a\n\n  b\n- <!--\n- c\n", NULL, "- a\n\n  b\n\n- <!--\n- c\n");
    test_check_sets("- a\n\n  b\n- <!--\n- c");

    /*
     * 前の兄弟自身が段落で、ノードが開始番号 1 でない番号付きリストなら、型 7 のタグだけの最初の行でも空行で区切る
     * （改行だけでは段落の遅延継続になる。パーサの生成した木には現れない）。最初の行は参照されない定義の行の後に書く
     */
    paragraph = test_tree_add(test_tree_node(AMARK_NODE_PARAGRAPH), test_tree_literal(AMARK_NODE_HTML_INLINE, "<b>"));
    list = test_list(AMARK_NODE_LIST_ORDERED, true, 3);
    test_append(list, test_item(paragraph));
    doc = test_document(test_paragraph("a"));
    test_append(doc, list);
    test_check_with(doc, NULL, "a\n\n3. [x]: #\n   <b>\n");
    amark_node_destroy(doc);
}

NAOS_TEST(block_html_inline_after_paragraph_uses_definition)
{
    amark_node_t *doc;
    amark_node_t *list;
    amark_node_t *paragraph;

    /*
     * 前の兄弟の末尾が段落で、list / block quote の最初の段落が開始条件 1〜6 を満たしうる HTML inline で始まる
     * 場合も、区切りは通常のままにし、参照されない定義の行の後に空白 4 つで字下げして書く（段落を開いたまま
     * 書く規則は廃止した。9.1）
     */
    test_check_parsed("- a\n-     <div>\n", NULL, "- a\n- [x]: #\n      <div>\n");
    test_check_parsed("> a\n-     <div>\n", NULL, "> a\n\n- [x]: #\n      <div>\n");
    test_check_parsed("- - a\n  -     <div>\n", NULL, "- - a\n  - [x]: #\n        <div>\n");
    test_check_parsed("- a\n>     <!-->\n", NULL, "- a\n\n> [x]: #\n>     <!-->\n");
    test_check_parsed("> a\n- >     <pre> x\n", NULL, "> a\n\n- > [x]: #\n  >     <pre> x\n");
    test_check_sets("- a\n-     <div>");
    test_check_sets("> a\n-     <div>");
    test_check_sets("- - a\n  -     <div>");
    test_check_sets("- a\n>     <!-->");
    test_check_sets("> a\n- >     <pre> x\n");
    test_check_sets("1. a\n2.     <div>\n   b\n");

    /*
     * loose なリストの項目は区切りの例外の対象でない（改行だけで区切ると再パースで tight なリストになりうる）。前の
     * 項目の末尾が段落でも空行で区切り、最初の段落は参照されない定義の行の後に書く（開始条件 1〜6 なら字下げする。9.1）
     */
    test_check_parsed("- a\n\n  b\n-      <!-->\n", NULL, "- a\n\n  b\n\n- [x]: #\n      <!-->\n");
    test_check_parsed("- a\n-     <div>\n\n- c\n", NULL, "- a\n\n- [x]: #\n      <div>\n\n- c\n");
    test_check_parsed("- a\n\n  b\n- <b>\n", NULL, "- a\n\n  b\n\n- [x]: #\n  <b>\n");
    test_check_parsed("- a\n- <b>\n\n- c\n", NULL, "- a\n\n- [x]: #\n  <b>\n\n- c\n");
    test_check_parsed("- a\n\n  b\n- > <b>\n", NULL, "- a\n\n  b\n\n- > [x]: #\n  > <b>\n");
    test_check_parsed("- a\n\n- [r]: u\n  <a>\n", NULL, "- a\n\n- [x]: #\n  <a>\n");
    test_check_parsed("- a\n\n- [r]: u\n      <div>\n", NULL, "- a\n\n- [x]: #\n      <div>\n");
    test_check_sets("- a\n\n  b\n-      <!-->");
    test_check_sets("- a\n-     <div>\n\n- c");
    test_check_sets("- a\n\n  b\n- <b>");
    test_check_sets("- a\n- <b>\n\n- c");
    test_check_sets("- a\n\n  b\n- > <b>");
    test_check_sets("- a\n\n- [r]: u\n  <a>");
    test_check_sets("- a\n\n- [r]: u\n      <div>");
    test_check_sets("1. a\n\n2. [r]: u\n   <a>\n   b\n   ===");

    /*
     * 前の兄弟の末尾が段落でなければ段落を開いたまま書く規則は当てはまらず（項目の印の直後の字下げはコードブロックに
     * なる。パーサの生成した木には現れない）、参照されない定義の行の後に字下げして書く
     */
    paragraph = test_tree_add(test_tree_node(AMARK_NODE_PARAGRAPH), test_tree_literal(AMARK_NODE_HTML_INLINE, "<div>"));
    list = test_list(AMARK_NODE_LIST_BULLET, true, 1);
    test_append(list, test_item(test_heading_text(1, "h")));
    test_append(list, test_item(paragraph));
    doc = test_document(list);
    test_check_with(doc, NULL, "- # h\n- [x]: #\n      <div>\n");
    amark_node_destroy(doc);
}

NAOS_TEST(paragraph_after_unreferenced_definition)
{
    amark_markdown_options_t opts;
    amark_node_t *doc = NULL;

    /*
     * 最初の行が行頭で HTML block を始める形の段落・Setext で書く見出しで、前の段落を開いたまま書く規則が当てはまら
     * ないものは、最初の行の前に参照されない定義 `[x]: #` の行を書き、開始条件 1〜6 なら最初の行を空白 4 つで字下げ
     * する（定義は段落の行として読まれてから除かれるため、最初の行は段落の継続になる。9.1）
     */
    test_check_parsed("[r]: u\n<a>\n", NULL, "[x]: #\n<a>\n");
    test_check_parsed("[r]: /u\n    <div>x\n", NULL, "[x]: #\n    <div>x\n");
    test_check_parsed("- [r]: /u\n      <div>\n", NULL, "- [x]: #\n      <div>\n");
    test_check_parsed("> [r]: /u\n>     <pre>\n", NULL, "> [x]: #\n>     <pre>\n");
    test_check_parsed("[r]: u\n<a>\nb\n", NULL, "[x]: #\n<a>\nb\n");
    test_check_parsed("[r]: u\n<a>\nb\n===\n", NULL, "[x]: #\n<a>\nb\n===\n");
    test_check_parsed("[r]: u\n    <div>\nb\n---\n", NULL, "[x]: #\n    <div>\nb\n---\n");
    test_check_parsed("- # h\n  [r]: u\n  <a>\n", NULL, "- # h\n  [x]: #\n  <a>\n");
    test_check_parsed("> a\n\n> [r]: u\n> <a>\n", NULL, "> a\n\n> [x]: #\n> <a>\n");
    test_check_sets("[r]: u\n<a>");
    test_check_sets("[r]: /u\n    <div>x");
    test_check_sets("- [r]: /u\n      <div>");
    test_check_sets("> [r]: /u\n>     <pre>");
    test_check_sets("[r]: u\n<a>\nb\n===");
    test_check_sets("[r]: u\n<a>\nb");
    test_check_sets("[r]: u\n    <div>\nb\n---");
    test_check_sets("- # h\n  [r]: u\n  <a>");
    test_check_sets("1. a\n\n   [r]: u\n   <a>\n   b c d e f g h i j k l m n o p q r s t\n");

    /* 折り返しでも定義の行は次の行と結合せず、型 7 のタグだけの最初の行の終わりは改行のまま */
    amark_markdown_options_init(&opts);
    opts.wrap_width = 20;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_parse("[r]: u\n<a>\nbbbb cccc dddd eeee ffff\n", 36, NULL, &doc));
    test_check_render_with(doc, &opts, "[x]: #\n<a>\nbbbb cccc dddd eeee\nffff\n");
    amark_node_destroy(doc);

    /* 前の兄弟の末尾が段落で改行だけで区切る場合も定義を書く（前の段落が開いているかどうかに依存しない） */
    test_check_parsed("- a\n- <b>\n", NULL, "- a\n- [x]: #\n  <b>\n");
    test_check_parsed("- a\n-     <div>\n", NULL, "- a\n- [x]: #\n      <div>\n");
    test_check_parsed("> a\n- >     <pre> x\n", NULL, "> a\n\n- > [x]: #\n  >     <pre> x\n");
}

NAOS_TEST(close_trailing_paragraph_in_block_quote)
{
    amark_markdown_options_t opts;

    /*
     * 改行だけの区切りで、前の兄弟の末尾の段落が block quote の中にあり、次のブロックが段落を中断できない
     * （paragraph、型 7 の HTML block、最初の項目の最初の行が空で定義を書けないリスト）なら、最も内側の
     * block quote の最後に空の引用行を書いて段落を閉じる（書かないと遅延継続行として引用の中の段落に取り込まれる。
     * 9.1）。空の引用行はリストを loose にしない
     */
    test_check_parsed("- > a\n  >\n  b\n", NULL, "- > a\n  >\n  b\n");
    test_check_parsed("- > a\n  >\n  <b>\n", NULL, "- > a\n  >\n  <b>\n");
    test_check_parsed("- >z\n  >\n  w\n", NULL, "- > z\n  >\n  w\n");
    test_check_parsed("- - > a\n    >\n  b\n", NULL, "- - > a\n    >\n  b\n");
    test_check_parsed("- > > a\n  > >\n  b\n", NULL, "- > > a\n  > >\n  b\n");
    test_check_parsed("1. > a\n   >\n   b\n", NULL, "1. > a\n   >\n   b\n");
    test_check_parsed("- > a\n  >\n  -\n", NULL, "- > a\n  -\n");
    test_check_parsed("- > a\n  >\n  b\n- c\n", NULL, "- > a\n  >\n  b\n- c\n");

    /*
     * 段落を中断できるブロックと、開始番号が 1 でない番号付きリスト（最初の段落は参照されない定義の行の後に書く）の
     * 前では閉じない
     */
    test_check_parsed("- > a\n  - b\n", NULL, "- > a\n  - b\n");
    test_check_parsed("- > a\n  3. b\n", NULL, "- > a\n  3. b\n");
    test_check_parsed("- > a\n  3. <b>\n", NULL, "- > a\n  3. [x]: #\n     <b>\n");
    test_check_parsed("- > a\n  # b\n", NULL, "- > a\n  # b\n");

    /* 折り返しでも空の引用行は残り、次の行と結合しない */
    amark_markdown_options_init(&opts);
    opts.wrap_width = 20;
    test_check_parsed("- > a\n  >\n  b\n", &opts, "- > a\n  >\n  b\n");

    test_check_sets("- > a\n  >\n  b");
    test_check_sets("- > a\n  >\n  <b>");
    test_check_sets("- >z\n  >\n  w");
    test_check_sets("- > [l](u)\n   >\n    _d_");
    test_check_sets("- - > a\n    >\n  b");
    test_check_sets("- > > a\n  > >\n  b");
    test_check_sets("- > a\n  >\n  3. b");
    test_check_sets("- > a\n  >\n  -");
    test_check_sets("- > a\n  >\n  -\n  b");
    test_check_sets("- > a\n  >\n  b\n  ===");
    test_check_sets("- > a\n  >\n  b c d e f g h i j k l m n o p");
}

NAOS_TEST(type7_html_block_after_open_paragraph_breaks_after_marker)
{
    /*
     * 前の兄弟の末尾が段落で改行だけで区切る list・item・block quote の最初の子を下った先の型 7 の HTML block は、
     * 印の後で改行して継続行に書く（印と同じ行の型 7 のタグは前の段落を開いたまま始まるため段落になる。9.1）
     */
    test_check_parsed("- a\n-\n  <b>\n", NULL, "- a\n-\n  <b>\n");
    test_check_parsed("1. a\n2.\n   <b c=\"d\">\n", NULL, "1. a\n2.\n   <b c=\"d\">\n");
    test_check_parsed("- t\n- -\n    <b>\n", NULL, "- t\n- *\n    <b>\n");
    test_check_parsed("0) w\n10)\n    <s>\n", NULL, "0. w\n1.\n   <s>\n");
    test_check_parsed("- a\n-\n  > <b>\n", NULL, "- a\n- >\n  > <b>\n");

    test_check_parsed("- > a\n-\n  <b>\n", NULL, "- > a\n-\n  <b>\n");
    test_check_parsed("- > a\n  >\n  - <b>\n", NULL, "- > a\n  >\n  -\n    <b>\n");

    /* 印だけになる行は区切り線にしない */
    test_check_parsed("- t\n- - *\n      <b>\n", NULL, "- t\n- - *\n      <b>\n");

    /*
     * 前の兄弟の末尾が段落でなければ、また前の兄弟が段落自身なら（段落を含むコンテナがすべて継続するため型 7 のタグは
     * HTML block になり、印の後で改行すると空の項目が段落を中断できない）印と同じ行に書く
     */
    test_check_parsed("- # a\n- <b>\n", NULL, "- # a\n- <b>\n");
    test_check_parsed("- a\n  >\n  > <b>\n", NULL, "- a\n  > <b>\n");
    test_check_parsed("- a\n  - <b>\n", NULL, "- a\n  - <b>\n");
    test_check_parsed("- - w\n    - <c-d>\n", NULL, "- - w\n    - <c-d>\n");

    test_check_sets("- a\n-\n  <b>");
    test_check_sets("1. a\n2.\n   <b c=\"d\">");
    test_check_sets("- t\n- -\n    <b>");
    test_check_sets("0) w\n10)\n    <s>");
    test_check_sets("- a\n-\n  > <b>");
    test_check_sets("- a\n  >\n  > <b>");
    test_check_sets("- > a\n-\n  <b>");
    test_check_sets("- > a\n  >\n  - <b>");
    test_check_sets("- t\n- - *\n      <b>");
    test_check_sets("- a\n  - <b>");
    test_check_sets("* - w\n\t- <custom-el>");
    test_check_sets("- a\n-\n  </b>\n  c d e f g h i j k l m n o p q");
}

NAOS_TEST(list_with_empty_first_line_after_paragraph)
{
    /*
     * 定義で区切る (1)（9.1）: 前の兄弟が段落そのもので改行だけで区切るリストの最初の項目の最初の行が空になる（子が
     * ない、または印の後で改行する）なら、その印の後に `[x]: #` を書いてから改行する（最初の行が空の項目は段落を中断
     * できず、Setext の下線や遅延継続になる）。項目の内容の列は印の幅に 1 を足した位置のまま
     */
    test_check_parsed("- x\n  - -   a\n      <div>\n", NULL, "- x\n  - -  a\n      <div>\n");
    test_check_parsed("- x\n  1. -   a\n       <div>\n", NULL, "- x\n  1. -  a\n       <div>\n");
    test_check_parsed("1. x\n   - -   a\n       <div>\n", NULL, "1. x\n   - -  a\n       <div>\n");
    test_check_parsed("- b\n  - [r]:u\n", NULL, "- b\n  - [x]: #\n");
    test_check_parsed("- b\n  1. [r]: u\n", NULL, "- b\n  1. [x]: #\n");
    test_check_parsed("> b\n> - [r]: u\n", NULL, "> b\n>\n> -\n");
    test_check_sets("- x\n  - -   a\n      <div>");
    test_check_sets("- x\n  1. -   a\n       <div>");
    test_check_sets("1. x\n   - -   a\n       <div>");
    test_check_sets("- b\n  - [r]:u");
    test_check_sets("- b\n  1. [r]: u");
    test_check_sets("> b\n> - [r]: u");

    /*
     * 最初の子のリストの最初の項目の最初の行も空なら、その印の後にも定義を書く（連なり）。その後の行は定義の行の
     * 段落を含む項目に照合するため、型 7 のタグも HTML block を始める
     */
    test_check_parsed("- a\n  - - [r]: u\n     -\n      <b>\n", NULL,
                      "- a\n  - [x]: #\n     - [x]: #\n     -\n      <b>\n");
    test_check_parsed("- a\n  - 1. [r]: u\n      2.\n       <b>\n", NULL,
                      "- a\n  - [x]: #\n     1. [x]: #\n     2.\n       <b>\n");
    test_check_parsed("- a\n  - - x\n     -\n      <b>\n", NULL, "- a\n  - [x]: #\n     - x\n     -\n      <b>\n");
    test_check_sets("- a\n  - - [r]: u\n     -\n      <b>");
    test_check_sets("- a\n  - 1. [r]: u\n      2.\n       <b>");
    test_check_sets("- a\n  - - x\n     -\n      <b>");

    /*
     * 項目の最初の子のリストも、最後の項目の最初の行が空でなければ字下げしない（字下げすると親の項目の最初の行が空に
     * なり、定義を書けない場合は段落の後で Setext の下線や遅延継続になる）
     */
    test_check_sets("- a\n  - -\n       <a>\n    -    b\n      <!-- c -->");
    test_check_sets("- a\n  - 1.\n        <a>\n    2.  -\n       <v>");
    test_check_sets("* a\n  1. -\n        <a>\n     -  a\n\n       <a>");
    test_check_sets("- a\n      - -\n    - -\n       - <a>\n        <div>\n 1.\n  - <a>");

    /*
     * 開始番号が 1 でない番号付きのリストは定義の行の段落を中断できないため、その項目の最初の子なら、最後の項目の
     * 最初の行が空でない限り字下げせず（項目の最初の行を空にしない）、印の幅を広げる
     */
    test_check_parsed("- a\n  - 9.  a\n       <div>\n", NULL, "- a\n  - 9.  a\n       <div>\n");
    test_check_parsed("- a\n  - 8.  1. a\n        2. a\n             <!-- c -->\n        a\n\n       <a>\n", NULL,
                      "- a\n  - 8.  1. a\n        2. a\n             <!-- c -->\n        a\n\n       <a>\n");
    test_check_sets("- a\n  - 9.  a\n       <div>");
    test_check_sets("- a\n  - 8.  1. a\n        2. a\n             <!-- c -->\n        a\n\n       <a>");

    /*
     * 前の兄弟が list・block quote なら、その中の段落は行の照合で閉じるため定義を書かず、引用も閉じない（定義を
     * 書くと、続く段落が定義の行の遅延継続になる）。開始番号が 1 でない番号付きのリストも同じ
     */
    test_check_parsed("- - b\n  3. [r]: u\n", NULL, "- - b\n  3.\n");
    test_check_parsed("- > b\n  - [r]: u\n", NULL, "- > b\n  -\n");
    test_check_parsed("- > b\n  3. [r]: u\n", NULL, "- > b\n  3.\n");
    test_check_sets("- - b\n  3. [r]: u");
    test_check_sets("- > b\n  - [r]: u");
    test_check_sets("- > b\n  3. [r]: u");
    test_check_sets("> - > b\n>   - [r]: u\n>     c");

    /*
     * 子のない項目の定義の行の段落は、続く paragraph・Setext の heading・型 7 の HTML block を遅延継続にするため、
     * 改行だけで続くなら定義を書けない（段落を中断できないリストとして引用を閉じる）
     */
    test_check_parsed("- > a\n  >\n  -\n  b\n", NULL, "- > a\n  >\n  -\n  b\n");
    test_check_parsed("- > a\n  >\n  -\n- c\n", NULL, "- > a\n  -\n- c\n");
    test_check_sets("- > a\n  >\n  -\n  b");
    test_check_sets("- > a\n  >\n  -\n  <b>");
    test_check_sets("- > a\n  >\n  -\n- c");
}

NAOS_TEST(adjacent_block_quotes_separated_by_definition)
{
    /*
     * 定義で区切る (2): 改行だけで区切る隣接した block quote の間に `[x]: #` の行を書く（改行だけでは 1 つの引用に
     * つながり、空行は tight な文脈を loose にする）。前の引用の末尾の段落は空の引用行で閉じる（定義の行が遅延継続
     * 行にならない）。9.1
     */
    test_check_parsed("- >\n  [r]:u\n  >\n", NULL, "- >\n  [x]: #\n  >\n");
    test_check_parsed("- > a\n  >\n  [r]: u\n  > b\n", NULL, "- > a\n  >\n  [x]: #\n  > b\n");
    test_check_parsed("- > > a\n  > >\n  [r]: u\n  > b\n", NULL, "- > > a\n  > >\n  [x]: #\n  > b\n");
    test_check_sets("- >\n  [r]:u\n  >");
    test_check_sets("* >\n  [r]:u\n  >");
    test_check_sets("- ><!--\n  [r]:u\n  >");
    test_check_sets("2) >1.\n   [r]:u\n   >");
    test_check_sets("- > 1.\n   [r]: u\n  > 2.");
    test_check_sets("1. >> # h\n    [r]: u\n      >\n  > <!-- c -->");
    test_check_sets(" 2) <!-- c -->\n- > ---\n   [r]: u\n  >===");
    test_check_sets("- >- ---\n  [r]: u\n  > - <a>b\n# h\n    </x>");
    test_check_sets("- > a\n  >\n  [r]: u\n  > b");
    test_check_sets("- > > a\n  > >\n  [r]: u\n  > b");

    /* 空行で区切る引用には書かない */
    test_check_parsed("> a\n\n> b\n", NULL, "> a\n\n> b\n");
}

NAOS_TEST(definition_and_blank_line_before_type7_html_block)
{
    /*
     * 定義で区切る (1) の連なりの最後の項目の最初の子が型 7 の HTML block なら、定義の行の後に空行を書いて段落を
     * 閉じる（定義は取り除かれ、空行は項目の直接の子の間の空行にならない）。9.1
     */
    test_check_parsed("* a\n     * [r]: u\n\n         <a>\n", NULL, "- a\n  - [x]: #\n\n      <a>\n");
    test_check_parsed("- a\n  - -\n       <a>\n     -\n      <b>\n", NULL,
                      "- a\n  - [x]: #\n     - [x]: #\n\n        <a>\n     -\n      <b>\n");
    test_check_parsed("- a\n  - 1.\n         <a>\n     2.\n       <b>\n", NULL,
                      "- a\n  - [x]: #\n     1. [x]: #\n\n          <a>\n     2.\n       <b>\n");
    test_check_sets("* a\n     * [r]: u\n\n         <a>");
    test_check_sets("- a\n  - -\n       <a>\n     -\n      <b>");
    test_check_sets("- a\n  - 1.\n         <a>\n     2.\n       <b>");
    test_check_sets("- a\n  * [r]:u\n\n     <a>");
    test_check_sets("- **\n  1. [r]:u\n\n      <a>");
    test_check_sets("- a\n  - -   x\n      -\n       <b>");
}

NAOS_TEST(trailing_item_with_definition_is_open_paragraph)
{
    amark_markdown_options_t opts;

    /*
     * 印の後に定義を書く子のない項目で終わる前の兄弟は、末尾が段落の前の兄弟として扱う: 見出しは ATX、list・item の
     * 最初の型 7 の HTML block は印の後で改行し、引用の中なら空の引用行で閉じる（定義の行の段落の遅延継続や
     * Setext の下線にしない）。9.1
     */
    test_check_parsed("* a\n    1.   [r]: u\n*\n  -   <a>\n", NULL, "- a\n  1. [x]: #\n- *\n    <a>\n");
    test_option_set(1u, &opts);
    test_check_parsed("- <a>b\n  - [r]: u\n  # h\n", &opts, "* <a>b\n  * [x]: #\n  # h\n");
    test_check_parsed("- > - a\n  >   - [r]: u\n  >\n  b\n", NULL, "- > - a\n  >   - [x]: #\n  >\n  b\n");
    test_check_sets("* a\n    1.   [r]: u\n*\n  -   <a>");
    test_check_sets("- <a>b\n  - [r]: u\n  # h");
    test_check_sets("* \\\n  + [x]:#\n  # h");
    test_check_sets("-\n  ->\n  + [x]:#\n  # h");
    test_check_sets("- > - a\n  >   - [r]: u\n  >\n  b");
}

NAOS_TEST(heading_with_break_after_quote_paragraph_is_setext)
{
    /*
     * 前の兄弟の末尾の段落が block quote の中なら、改行を含むレベル 1・2 の見出しは Setext で書き、空の引用行で
     * 段落を閉じる（ATX の `&#10;` は折り返しの設定で soft break と異なる HTML になる）。9.1
     */
    test_check_parsed("1. >b\n   >\n   =\n.\n   =\n", NULL, "1. > b\n   >\n   \\=\n   .\n   ===\n");
    test_check_sets("1. >b\n   >\n   =\n.\n   =");
    test_check_sets("- >)\n  >\n  .\n;\n  =");
    test_check_sets("2.\n   >b\n   >\n   ;\na\n   -");
    test_check_sets("*\n  >\\\n  >\n  .\n->\n  =");
}

NAOS_TEST(unclosed_html_block_in_nested_item_closed_by_definition)
{
    /*
     * 定義で閉じる: 前の兄弟の中の項目の閉じていない HTML block の後を空行で区切るなら（loose なリストの項目の間・
     * 項目の子の間）、その項目のリストの後に `[x]: #` の行を書いて HTML block を閉じる（空行が HTML block の内容に
     * 取り込まれず、loose が保たれる）。HTML block が前の兄弟自身の子なら、これまでどおり改行だけで区切る。9.1
     */
    test_check_parsed("* 0. <!--\n  [x]:#\n\n  .\n", NULL, "- 0. <!--\n  [x]: #\n\n  .\n");
    test_check_parsed("1. 0. <!--\n   [r]:u\n\n1. c\n", NULL, "1. 0. <!--\n   [x]: #\n\n2. c\n");
    test_check_parsed("- - <!--\n[\n", NULL, "- - <!--\n\\[\n");
    test_check_sets("* 0. <!--\n  [x]:#\n\n  .");
    test_check_sets("1. 0. <!--\n   [r]:u\n\n1. c");
}

NAOS_TEST(empty_last_item_of_first_child_list_widened_by_definition)
{
    /*
     * 定義で広げる: 項目の最初の子のリストの最後の項目に子がなく、次の兄弟が先頭に空白を持つ型 1〜6 の HTML block
     * なら、リストを字下げせず（親の項目の最初の行を空にしない）、最後の項目の印の後に定義を書いて印の幅を広げる。
     * 9.1
     */
    test_check_parsed("1) )\n      * 2.  [x]:#\n           <!--\n", NULL, "1. )\n   - 2.  [x]: #\n        <!--\n");
    test_check_parsed(">  1) a\n>        1) 3)  [r]:u\n>              <?\n", NULL,
                      "> 1. a\n>    1. 3.  [x]: #\n>          <?\n");
    test_check_sets("1) )\n      * 2.  [x]:#\n           <!--");
    test_check_sets(">  1) a\n>        1) 3)  [r]:u\n>              <?");
}

/* clang-format off */
NAOS_SUITE(markdown_block,
    NAOS_ADD_TEST(atx_heading_levels),
    NAOS_ADD_TEST(atx_heading_content_escapes),
    NAOS_ADD_TEST(empty_atx_heading_has_no_trailing_space),
    NAOS_ADD_TEST(setext_heading_by_option),
    NAOS_ADD_TEST(setext_heading_follows_blocks_at_document_level),
    NAOS_ADD_TEST(heading_with_soft_break_is_setext),
    NAOS_ADD_TEST(heading_with_line_break_is_setext),
    NAOS_ADD_TEST(thematic_break_characters),
    NAOS_ADD_TEST(code_block_fence_and_info),
    NAOS_ADD_TEST(code_block_without_trailing_newline),
    NAOS_ADD_TEST(code_block_keeps_content_whitespace),
    NAOS_ADD_TEST(html_block_is_written_verbatim),
    NAOS_ADD_TEST(blocks_are_separated_by_blank_lines),
    NAOS_ADD_TEST(block_quote_prefixes),
    NAOS_ADD_TEST(nested_block_quotes),
    NAOS_ADD_TEST(subtree_roots),
    NAOS_ADD_TEST(bullet_list_items),
    NAOS_ADD_TEST(ordered_list_numbers),
    NAOS_ADD_TEST(ten_items_indent),
    NAOS_ADD_TEST(adjacent_lists_alternate_marks),
    NAOS_ADD_TEST(item_first_child_on_marker_line),
    NAOS_ADD_TEST(tight_item_selects_forms_after_paragraph),
    NAOS_ADD_TEST(empty_items),
    NAOS_ADD_TEST(nested_quotes_and_lists),
    NAOS_ADD_TEST(tight_and_loose_lists),
    NAOS_ADD_TEST(list_subtree_roots),
    NAOS_ADD_TEST(marker_only_line_is_not_thematic_break),
    NAOS_ADD_TEST(items_of_hooked_lists),
    NAOS_ADD_TEST(approx_code_block_without_trailing_newline),
    NAOS_ADD_TEST(approx_adjacent_paragraphs_in_tight_item),
    NAOS_ADD_TEST(approx_tight_context_after_paragraph),
    NAOS_ADD_TEST(approx_empty_paragraph_and_list),
    NAOS_ADD_TEST(approx_unterminated_html_block),
    NAOS_ADD_TEST(approx_blank_code_line_in_item),
    NAOS_ADD_TEST(heading_with_multiline_html_is_setext),
    NAOS_ADD_TEST(setext_option_heading_starting_with_html),
    NAOS_ADD_TEST(heading_with_break_starting_with_html_is_setext),
    NAOS_ADD_TEST(heading_after_trailing_paragraph),
    NAOS_ADD_TEST(list_ending_in_unclosed_html_block),
    NAOS_ADD_TEST(type7_tag_after_open_paragraph),
    NAOS_ADD_TEST(unclosed_html_block_trailing_blank_lines),
    NAOS_ADD_TEST(html_block_with_leading_space_after_marker),
    NAOS_ADD_TEST(html_block_with_leading_space_after_list),
    NAOS_ADD_TEST(html_block_with_leading_space_after_list_with_empty_last_item),
    NAOS_ADD_TEST(separator_exceptions_after_items),
    NAOS_ADD_TEST(block_html_inline_after_paragraph_uses_definition),
    NAOS_ADD_TEST(paragraph_after_unreferenced_definition),
    NAOS_ADD_TEST(close_trailing_paragraph_in_block_quote),
    NAOS_ADD_TEST(type7_html_block_after_open_paragraph_breaks_after_marker),
    NAOS_ADD_TEST(list_with_empty_first_line_after_paragraph),
    NAOS_ADD_TEST(adjacent_block_quotes_separated_by_definition),
    NAOS_ADD_TEST(definition_and_blank_line_before_type7_html_block),
    NAOS_ADD_TEST(trailing_item_with_definition_is_open_paragraph),
    NAOS_ADD_TEST(heading_with_break_after_quote_paragraph_is_setext),
    NAOS_ADD_TEST(unclosed_html_block_in_nested_item_closed_by_definition),
    NAOS_ADD_TEST(empty_last_item_of_first_child_list_widened_by_definition)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(markdown_block)
)
/* clang-format on */
