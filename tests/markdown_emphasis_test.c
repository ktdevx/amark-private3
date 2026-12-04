/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * Markdown の強調の区切り文字の計画のテスト。単語内、日本語の文（置換なし）、非 ASCII の句読点の隣（置換あり）、
 * `***a***`、隣接する兄弟の強調、`*foo**bar***`、`foo***bar***baz`、`foo-*(bar)*`、同じ記号・同じ長さの祖先が
 * ある両用の開き、内容の先頭・末尾の空白、リンクの中の強調、優先記号 `_` の設定、既に書いた区切りを変えない外側の
 * 置換、参照の直後の単語内の `_`、区切りの直内側の soft break について、出力が期待どおりで、
 * 出力を commonmark で再パースした木の HTML が元の木の HTML と一致することを確かめる。
 */
#include <amark/buffer.h>
#include <amark/cmark.h>
#include <amark/error.h>
#include <amark/html.h>
#include <amark/markdown.h>
#include <amark/node.h>
#include <amark/node_kind.h>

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

/* input を commonmark でパースした木を opts で描画して expected と比べ、再パースした HTML が元と一致するか確かめる */
static void test_check_parsed(const char *input, const amark_markdown_options_t *opts, const char *expected)
{
    amark_node_t *doc = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_parse(input, strlen(input), NULL, &doc));
    test_check_with(doc, opts, expected);
    amark_node_destroy(doc);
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

/* parent の末尾に text を加える */
static void test_add_text(amark_node_t *parent, const char *literal)
{
    NAOS_REQUIRE_NOT_NULL(test_tree_add(parent, test_tree_literal(AMARK_NODE_TEXT, literal)));
}

/* parent の末尾に type（emphasis / strong）を加えて返す */
static amark_node_t *test_add_node(amark_node_t *parent, amark_node_type_t type)
{
    amark_node_t *node = test_tree_node(type);

    NAOS_REQUIRE_NOT_NULL(test_tree_add(parent, node));
    return node;
}

NAOS_TEST(simple_and_intraword)
{
    /* 優先記号 `*` で置換なし（6.1）。単語内でも `*` は開き・閉じになる（6.3） */
    test_check_parsed("*a*\n", NULL, "*a*\n");
    test_check_parsed("**a**\n", NULL, "**a**\n");
    test_check_parsed("a*b*c\n", NULL, "a*b*c\n");
    test_check_parsed("a**b**c\n", NULL, "a**b**c\n");
}

NAOS_TEST(japanese_without_replacement)
{
    /* 非 ASCII の文字（その他の分類）に挟まれた `*` は両用で、同記号の祖先がないため置換しない（6.5） */
    test_check_parsed("これは*強調*です\n", NULL, "これは*強調*です\n");
    test_check_parsed("これは**強調**です\n", NULL, "これは**強調**です\n");
}

NAOS_TEST(non_ascii_punctuation_with_replacement)
{
    amark_node_t *doc = NULL;
    amark_node_t *paragraph = test_make_paragraph(&doc);
    amark_node_t *emphasis;

    /* 内容の最初の文字が句読点「で直前がその他: どちらの記号でも開きにならないため直前の文字を参照にする（6.4） */
    test_add_text(paragraph, "本");
    emphasis = test_add_node(paragraph, AMARK_NODE_EMPHASIS);
    test_add_text(emphasis, "「強調」");
    test_check_with(doc, NULL, "&#26412;*「強調」*\n");

    /* 閉じの後がその他の文字なら、閉じの外側の直後の文字を参照にする */
    test_add_text(paragraph, "です");
    test_check_with(doc, NULL, "&#26412;*「強調」*&#12391;す\n");
    amark_node_destroy(doc);
}

NAOS_TEST(nested_adjacent_delimiters)
{
    /* 隣接する区切りは異なる記号にして並びをつなげない（6.2） */
    test_check_parsed("***a***\n", NULL, "*__a__*\n");
    test_check_parsed("*foo**bar***\n", NULL, "*fo&#111;__bar__*\n");
    test_check_parsed("foo***bar***baz\n", NULL, "fo&#111;*__bar__*&#98;az\n");
}

NAOS_TEST(adjacent_siblings)
{
    /* 隣接する兄弟の強調は直前の閉じと異なる記号で開く（6.2） */
    test_check_parsed("*a*_b_*c*\n", NULL, "*a*_b_*c*\n");
    test_check_parsed("**a**__b__**c**\n", NULL, "**a**__b__**c**\n");
}

NAOS_TEST(punctuation_both_flanking)
{
    /* 句読点に挟まれた両用の開きは、同記号・同長の祖先がなければそのまま使う（6.3） */
    test_check_parsed("foo-*(bar)*\n", NULL, "foo-*(bar)*\n");

    /* 同記号・同長の開いている祖先があると、両用の開きは他方の記号にする（6.3） */
    test_check_parsed("*a-_(b)_&#99;*\n", NULL, "*a-_(b)_&#99;*\n");
}

NAOS_TEST(content_edge_spaces)
{
    /* 内容の先頭・末尾の空白は開きの内側・閉じの内側の文字を参照にして区切りを有効にする（6.4） */
    test_check_parsed("*&#32;a&#32;*\n", NULL, "*&#32;a&#32;*\n");
    test_check_parsed("**&#32;a&#32;**\n", NULL, "**&#32;a&#32;**\n");
}

NAOS_TEST(emphasis_in_link)
{
    /* リンクの中は強調のスコープ: 外側の同記号の開きを数えず、両用の `*` をそのまま使う */
    test_check_parsed("[*a*](/u)\n", NULL, "[*a*](/u)\n");
    test_check_parsed("*a-[*(b)*](/u)*\n", NULL, "*a-[*(b)*](/u)*\n");
}

NAOS_TEST(preferred_underscore)
{
    amark_markdown_options_t opts;

    amark_markdown_options_init(&opts);
    opts.emphasis_char = '_';
    opts.strong_char = '_';

    /* 設定の優先記号を使い（6.1）、単語内では開きにならない `_` から `*` に切り替える（6.3） */
    test_check_parsed("*a* **b**\n", &opts, "_a_ __b__\n");
    test_check_parsed("a*b*c\n", &opts, "a*b*c\n");
    test_check_parsed("***a***\n", &opts, "_**a**_\n");
}

NAOS_TEST(outer_replacement_keeps_written_delimiter)
{
    amark_markdown_options_t opts;

    amark_markdown_options_init(&opts);
    opts.emphasis_char = '_';
    opts.strong_char = '_';

    /*
     * 外側の置換は既に書いた区切りの直後の文字を書き換える: その区切りの条件が置換後も成り立つ場合だけ使い、
     * 内容の最初の 1 文字の後に強調が続く開きは、その文字が書き換えられても成り立つ組を選ぶ（6.3、6.4）
     */
    test_check_parsed("_a*a**ba***\n", NULL, "\\_&#97;*&#97;__ba__*\n");

    /* 参照にした文字の直後の単語内の `_` は前置して区切りにしない */
    test_check_parsed("(*--**(b**b_b*\n", &opts, "(_--__(b__&#98;\\_b_\n");
    test_check_parsed("*a*b_c_d\n", &opts, "_a_&#98;\\_c_d\n");
}

/* 段落に text "x" と emphasis[text "a", type[text "b"], (last があれば text last)] を並べた文書を作る */
static amark_node_t *test_nested_document(amark_node_type_t type, const char *last)
{
    amark_node_t *doc = NULL;
    amark_node_t *paragraph = test_make_paragraph(&doc);
    amark_node_t *outer;

    test_add_text(paragraph, "x");
    outer = test_add_node(paragraph, type);
    test_add_text(outer, "a");
    test_add_text(test_add_node(outer, type), "b");
    if (last != NULL)
    {
        test_add_text(outer, last);
    }

    return doc;
}

NAOS_TEST(nested_after_single_character)
{
    amark_node_t *doc = test_nested_document(AMARK_NODE_EMPHASIS, NULL);

    /* 外側の開きは内容の最初の文字が参照になっても開きのままの組（外側の置換）を選ぶ */
    test_check_with(doc, NULL, "&#120;*&#97;_b_*\n");
    amark_node_destroy(doc);

    doc = test_nested_document(AMARK_NODE_EMPHASIS, "c");
    test_check_with(doc, NULL, "&#120;*&#97;*b*c*\n");
    amark_node_destroy(doc);

    doc = test_nested_document(AMARK_NODE_STRONG, "c");
    test_check_with(doc, NULL, "&#120;**&#97;**b**c**\n");
    amark_node_destroy(doc);
}

NAOS_TEST(empty_and_soft_break_edges)
{
    amark_node_t *doc = NULL;
    amark_node_t *paragraph = test_make_paragraph(&doc);
    amark_node_t *emphasis;

    /* 空の強調は区切りを書かない（近似規則） */
    test_add_text(paragraph, "a");
    (void)test_add_node(paragraph, AMARK_NODE_EMPHASIS);
    test_add_text(paragraph, "b");
    test_check_render_with(doc, NULL, "ab\n");
    amark_node_destroy(doc);

    /* 強調の区切りの直内側の soft break は `&#10;` で書く（近似規則） */
    paragraph = test_make_paragraph(&doc);
    emphasis = test_add_node(paragraph, AMARK_NODE_EMPHASIS);
    test_add_text(emphasis, "a");
    NAOS_REQUIRE_NOT_NULL(test_tree_add(emphasis, test_tree_node(AMARK_NODE_SOFT_BREAK)));
    test_check_with(doc, NULL, "*a&#10;*\n");
    amark_node_destroy(doc);

    /* 何も出力しない兄弟（空の text）を挟んでも区切りの直内側として扱う */
    paragraph = test_make_paragraph(&doc);
    emphasis = test_add_node(paragraph, AMARK_NODE_EMPHASIS);
    test_add_text(emphasis, "");
    NAOS_REQUIRE_NOT_NULL(test_tree_add(emphasis, test_tree_node(AMARK_NODE_SOFT_BREAK)));
    test_add_text(emphasis, "a");
    test_check_with(doc, NULL, "*&#10;a*\n");
    amark_node_destroy(doc);
}

NAOS_TEST(determinism)
{
    amark_node_t *doc = NULL;
    amark_buffer_t first;
    amark_buffer_t second;
    const char *input = "foo***bar***baz *a*_b_*c*\n";

    /* 同じ木と設定から常に同じ出力になる（6.6） */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_parse(input, strlen(input), NULL, &doc));
    amark_buffer_init(&first);
    amark_buffer_init(&second);
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_render(doc, NULL, &first));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_render(doc, NULL, &second));
    NAOS_CHECK_MEM_EQ(first.data, first.len, second.data, second.len);
    test_check_reparse(doc, first.data);
    amark_buffer_deinit(&first);
    amark_buffer_deinit(&second);
    amark_node_destroy(doc);
}

/* clang-format off */
NAOS_SUITE(markdown_emphasis,
    NAOS_ADD_TEST(simple_and_intraword),
    NAOS_ADD_TEST(japanese_without_replacement),
    NAOS_ADD_TEST(non_ascii_punctuation_with_replacement),
    NAOS_ADD_TEST(nested_adjacent_delimiters),
    NAOS_ADD_TEST(adjacent_siblings),
    NAOS_ADD_TEST(punctuation_both_flanking),
    NAOS_ADD_TEST(content_edge_spaces),
    NAOS_ADD_TEST(emphasis_in_link),
    NAOS_ADD_TEST(preferred_underscore),
    NAOS_ADD_TEST(outer_replacement_keeps_written_delimiter),
    NAOS_ADD_TEST(nested_after_single_character),
    NAOS_ADD_TEST(empty_and_soft_break_edges),
    NAOS_ADD_TEST(determinism)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(markdown_emphasis)
)
/* clang-format on */
