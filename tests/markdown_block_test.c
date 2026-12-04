/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * Markdown の標準ブロック種別（リスト以外）の出力のテスト。見出し（ATX と Setext、形式の選択）、区切り線と
 * その文字、フェンスのコードブロック（info、フェンスの文字と長さ、末尾の改行の補い、内容の空白の保持）、
 * HTML block、ブロック引用（印、継続行のプレフィックス、空行の `>`、入れ子）について、手で組んだ木の出力が
 * 期待どおりで、出力を commonmark で再パースした木の HTML が元の木の HTML と一致することを確かめる。
 * tight なリストの中での選択（改行だけの区切りで段落の直後の見出し・区切り線）はリストの出力と合わせて確かめる。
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
    test_check_render_with(doc, NULL, "a\nb\n===\n");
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
    NAOS_ADD_TEST(subtree_roots)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(markdown_block)
)
/* clang-format on */
