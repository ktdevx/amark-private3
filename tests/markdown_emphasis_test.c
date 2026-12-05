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

    /* 外側の置換で参照にする文字の直前の単語内の `_` は、一緒に前置して区切りにしない */
    test_check_parsed("_b_a*b*_\n", NULL, "*b\\_&#97;_b_*\n");
    test_check_parsed("(_b_b*b*b_\n", NULL, "(*b\\_&#98;*b*b*\n");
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

/* root を HTML にする（space_breaks なら soft break を空白として出す） */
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

/* data に needle が含まれるか */
static bool test_contains(const amark_buffer_t *data, const char *needle)
{
    size_t len = strlen(needle);
    size_t i;

    for (i = 0; (i + len) <= data->len; ++i)
    {
        if (memcmp(data->data + i, needle, len) == 0)
        {
            return true;
        }
    }

    return false;
}

/*
 * input を commonmark でパースし、設定の組 index で描画して out に書く。再パースした木の HTML が元と一致し
 * （9.1、9.2）、再パースした木を再び描画した Markdown が 1 回目と一致する（9.3）ことを確かめる
 */
static void test_roundtrip(const char *input, size_t index, amark_buffer_t *out)
{
    amark_markdown_options_t opts;
    amark_node_t *doc = NULL;
    amark_node_t *again = NULL;
    amark_buffer_t expected;
    amark_buffer_t actual;
    amark_buffer_t second;

    test_option_set(index, &opts);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_parse(input, strlen(input), NULL, &doc));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_render(doc, &opts, out));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_parse((out->len > 0) ? out->data : "", out->len, NULL, &again));

    amark_buffer_init(&expected);
    amark_buffer_init(&actual);
    amark_buffer_init(&second);
    test_html_breaks(doc, opts.wrap_width > 0, &expected);
    test_html_breaks(again, opts.wrap_width > 0, &actual);
    NAOS_CHECK_MEM_EQ(expected.data, expected.len, actual.data, actual.len);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_render(again, &opts, &second));
    NAOS_CHECK_MEM_EQ(out->data, out->len, second.data, second.len);
    amark_buffer_deinit(&expected);
    amark_buffer_deinit(&actual);
    amark_buffer_deinit(&second);
    amark_node_destroy(again);
    amark_node_destroy(doc);
}

/* 区切りで表現できない形を含む、パーサが生成した強調の多い木（往復で崩れていた入力） */
static const char *const test_hard_inputs[] = {
    "__b_*(*_\n",
    "**a*_*_*\n",
    "**_*(*_*\n",
    "***(*_(_*\n",
    "***ab*a*_b_*\n",
    "_*.*a*b*_a__\n",
    "__a_b***a***b_\n",
    "***(bb*b*bb*\n",
    "_a*b*(*._b*_a__*_\n",
    "(_b*b_a*_b*aaaa*___\n",
    "_a*a.*_b*a*(b(___\n",
    "_**_b**_ab***a(***__\n",
    "_a**a.**__*.b*___\n",
    "_a*b.*_b*b*b__(.\n",
    "**&_])!_#*\n#*\n",
    "*a **_*(*_* b*\n",
    "[**_*(*_*](/u) _b_a*b*_\n",
    "# ***(*_(_*\n",
};

NAOS_TEST(unrepresentable_trees_roundtrip)
{
    amark_buffer_t out;
    size_t i;
    size_t set;

    /* 区切りの並びを模擬して木と一致しない強調は生 HTML で書き、4 組の設定で往復・冪等になる（6.7、9.1〜9.3） */
    for (i = 0; i < (sizeof(test_hard_inputs) / sizeof(test_hard_inputs[0])); ++i)
    {
        for (set = 0; set < 4u; ++set)
        {
            amark_buffer_init(&out);
            test_roundtrip(test_hard_inputs[i], set, &out);
            amark_buffer_deinit(&out);
        }
    }
}

/* 最初の出力が生 HTML の強調になる見出し（Setext の設定では行頭の HTML になるため ATX で書く） */
static const char *const test_heading_raw_first_inputs[] = {
    "# **b*_.(_*\n",
    "__a_*.a*b_&\n===\n",
    "## **aa*_*_(* _..\n",
    "> ## **b*_.(_*\n",
};

NAOS_TEST(heading_raw_first_uses_atx)
{
    amark_buffer_t out;
    size_t i;
    size_t set;

    /*
     * 見出しの最初の出力が生 HTML の開きタグなら、Setext の設定でも HTML inline が最初の見出しと同じく ATX で書き、
     * 再パースした木（HTML inline が最初）の再描画と一致する（2.4〜2.7、9.3）
     */
    for (i = 0; i < (sizeof(test_heading_raw_first_inputs) / sizeof(test_heading_raw_first_inputs[0])); ++i)
    {
        for (set = 0; set < 4u; ++set)
        {
            amark_buffer_init(&out);
            test_roundtrip(test_heading_raw_first_inputs[i], set, &out);
            NAOS_CHECK_TRUE(test_contains(&out, "# <"));
            NAOS_CHECK_FALSE(test_contains(&out, "\n==="));
            NAOS_CHECK_FALSE(test_contains(&out, "\n---"));
            amark_buffer_deinit(&out);
        }
    }
}

/* 最初の出力が区切りで書く強調で、その中の最初の出力が生 HTML の強調になる見出し（区切りを越えて判定する） */
static const char *const test_heading_nested_raw_first_inputs[] = {
    "# __*a*_b__(_\n",
    "> # ___b_*b*_*_! \n",
    "- ## ____a *_*a*___\n",
    "- ## ****b!_*__a__****\n",
};

NAOS_TEST(heading_nested_raw_first_uses_atx)
{
    amark_buffer_t out;
    size_t i;
    size_t set;

    /*
     * 再パースした木では生 HTML の開きタグが区切りの強調の中の HTML inline になり、見出しの形式の判定は強調の区切りを
     * 数えないため ATX を選ぶ。元の木も区切りで書く強調を越えて最初の出力を調べ、Setext の設定でも ATX で書く（9.3）
     */
    for (i = 0; i < (sizeof(test_heading_nested_raw_first_inputs) / sizeof(test_heading_nested_raw_first_inputs[0]));
         ++i)
    {
        for (set = 0; set < 4u; ++set)
        {
            amark_buffer_init(&out);
            test_roundtrip(test_heading_nested_raw_first_inputs[i], set, &out);
            NAOS_CHECK_TRUE(test_contains(&out, "# "));
            NAOS_CHECK_FALSE(test_contains(&out, "==="));
            NAOS_CHECK_FALSE(test_contains(&out, "---"));
            amark_buffer_deinit(&out);
        }
    }
}

/* 生 HTML で書く強調の最初の子が line break になる木（開きタグの後の line break は HTML inline の後と同じ形式） */
static const char *const test_raw_edge_break_inputs[] = {
    "****b*_\\\n**_*\n",
    "_****\\\n_.*.*_\n",
    "  \n*<b>**\\\n*_<b>_**\n",
    "_\\\n_*\\\n\\\n<b>*__\n",
};

NAOS_TEST(raw_emphasis_first_line_break_roundtrip)
{
    amark_buffer_t out;
    size_t i;
    size_t set;

    /* 空白 2 つの形式を含む 4 組の設定で往復・冪等になる（4.3、4.4、9.1〜9.3） */
    for (i = 0; i < (sizeof(test_raw_edge_break_inputs) / sizeof(test_raw_edge_break_inputs[0])); ++i)
    {
        for (set = 0; set < 4u; ++set)
        {
            amark_buffer_init(&out);
            test_roundtrip(test_raw_edge_break_inputs[i], set, &out);
            NAOS_CHECK_TRUE(test_contains(&out, "<em>"));
            amark_buffer_deinit(&out);
        }
    }
}

NAOS_TEST(unrepresentable_trees_use_raw_html)
{
    amark_buffer_t out;

    /* どの区切り文字と置換でも木と一致しない形は生 HTML になる（6.7） */
    amark_buffer_init(&out);
    test_roundtrip("**_*(*_*\n", 0, &out);
    NAOS_CHECK_TRUE(test_contains(&out, "<em>"));
    amark_buffer_deinit(&out);

    amark_buffer_init(&out);
    test_roundtrip("***(*_(_*\n", 0, &out);
    NAOS_CHECK_TRUE(test_contains(&out, "<em>"));
    amark_buffer_deinit(&out);

    /* 生 HTML の開きタグが段落・項目・引用の行頭に来ても HTML ブロックを始めない（往復で同じ HTML） */
    amark_buffer_init(&out);
    test_roundtrip("- **_*(*_*\n\n> ***(*_(_*\n", 0, &out);
    NAOS_CHECK_TRUE(test_contains(&out, "<em>"));
    amark_buffer_deinit(&out);
}

/* 区切りの計画だけで表現できる強調（生 HTML を使わない） */
static const char *const test_representable_inputs[] = {
    "*a*\n",
    "**a**\n",
    "***foo***\n",
    "*foo**bar**baz*\n",
    "*foo**bar***\n",
    "foo***bar***baz\n",
    "a*b*c\n",
    "*a*_b_*c*\n",
    "**a**__b__**c**\n",
    "foo-*(bar)*\n",
    "*(**foo**)*\n",
    "**foo \"*bar*\" foo**\n",
    "*foo [bar](/url)*\n",
    "_foo __bar__ baz_\n",
    "これは*強調*です\n",
    "*a\nb*\n",
    "***ab*a*_b_*\n",
    "_*.*a*b*_a__\n",
    "![*a*_b_](/u)\n",
    "_b_a*b*_\n",
    "(_b_b*b*b_\n",
};

NAOS_TEST(representable_trees_use_delimiters)
{
    amark_buffer_t out;
    size_t i;
    size_t set;

    /* 区切りで表現できる木は 4 組の設定のどれでも生 HTML を使わない（6.1〜6.4、6.7） */
    for (i = 0; i < (sizeof(test_representable_inputs) / sizeof(test_representable_inputs[0])); ++i)
    {
        for (set = 0; set < 4u; ++set)
        {
            amark_buffer_init(&out);
            test_roundtrip(test_representable_inputs[i], set, &out);
            NAOS_CHECK_FALSE(test_contains(&out, "<em>"));
            NAOS_CHECK_FALSE(test_contains(&out, "<strong>"));
            amark_buffer_deinit(&out);
        }
    }
}

NAOS_TEST(image_description_writes_content_only)
{
    amark_buffer_t out;

    /* 画像の説明の中で区切りで表現できない強調は、タグも区切りも書かず内容だけを書く（6.7） */
    amark_buffer_init(&out);
    test_roundtrip("![**_*(*_*](/u)\n", 0, &out);
    NAOS_CHECK_FALSE(test_contains(&out, "<"));
    amark_buffer_deinit(&out);

    amark_buffer_init(&out);
    test_roundtrip("![_b_a*b*_ x](/u) _b_a*b*_\n", 0, &out);
    amark_buffer_deinit(&out);
}

/* 画像の説明で区切りを書かない強調の境界をまたぐ判定（行末の空白、soft break、単語内の `_`、折り返し） */
static const char *const test_image_inputs[] = {
    "![(_b_b*b*b&#32;_\nb](/u)\n",
    "![***(*_(&#32;_*\nb](/u)\n",
    "![_a\n**(a*_a*_](/u)\n",
    "![** **_(_* _**_*](/u)\n",
};

NAOS_TEST(image_description_content_only_roundtrip)
{
    amark_buffer_t out;
    size_t i;
    size_t set;

    /*
     * 説明の中で区切りを書かない強調は、前後の判定でも区切りの境界にせず、強調のない説明と同じに書く。4 組の
     * 設定で往復・冪等になる（6.7、9.1〜9.3）
     */
    for (i = 0; i < (sizeof(test_image_inputs) / sizeof(test_image_inputs[0])); ++i)
    {
        for (set = 0; set < 4u; ++set)
        {
            amark_buffer_init(&out);
            test_roundtrip(test_image_inputs[i], set, &out);
            NAOS_CHECK_FALSE(test_contains(&out, "<"));
            amark_buffer_deinit(&out);
        }
    }
}

/*
 * 画像の説明（入れ子のリンク・画像の中を含む）で区切りを書かない強調と、そのスコープで text として書く code・
 * HTML inline（往復で崩れていた入力）
 */
static const char *const test_image_nested_inputs[] = {
    "![[\\*******_******.](u)](v)\n",
    "![b#__`c`***`c`****__\\*](u)***](u)\n",
    "![![](u)***_b_<!-- -->  \n___<!-- -->\n&&___***](u)](v)\n",
    "![![![__\\\n___<!-- -->___*__*****](u)](v)\n",
    "![![![__\\\\\n___<!-- -->___*__*****](u)](v)\n",
    "![[![\\*******_******.](u)](v)](w)\n",
    "Foo ![\\*******_<b\nc>******.](u)\n===\n",
    "![[**ba ***!*****`c`](u)](v)\n",
};

NAOS_TEST(image_description_nested_scope_roundtrip)
{
    amark_buffer_t out;
    size_t i;
    size_t set;

    /*
     * 画像の説明の中のリンクも説明の一部として強調を内容だけで書き、隣り合う code の backtick の並びや soft break
     * 直後の HTML inline が再パースで別の構造にならない。4 組の設定で往復・冪等になる（6.7、9.1、9.3）
     */
    for (i = 0; i < (sizeof(test_image_nested_inputs) / sizeof(test_image_nested_inputs[0])); ++i)
    {
        for (set = 0; set < 4u; ++set)
        {
            amark_buffer_init(&out);
            test_roundtrip(test_image_nested_inputs[i], set, &out);
            if (i == 0u)
            {
                NAOS_CHECK_FALSE(test_contains(&out, "<strong>"));
                NAOS_CHECK_FALSE(test_contains(&out, "<em>"));
            }
            else if (i == 1u)
            {
                NAOS_CHECK_FALSE(test_contains(&out, "``"));
            }

            amark_buffer_deinit(&out);
        }
    }
}

NAOS_TEST(raw_html_hand_built_tree)
{
    amark_node_t *doc = NULL;
    amark_node_t *paragraph = test_make_paragraph(&doc);
    amark_node_t *outer;
    amark_node_t *inner;

    /*
     * em[em[em["("]]] の前に "*"（パーサの `**_*(*_*` と同じ木）: 区切りでは表現できないため生 HTML で書き、
     * 再パースした HTML が元と一致する（6.7）
     */
    test_add_text(paragraph, "*");
    outer = test_add_node(paragraph, AMARK_NODE_EMPHASIS);
    inner = test_add_node(test_add_node(outer, AMARK_NODE_EMPHASIS), AMARK_NODE_EMPHASIS);
    test_add_text(inner, "(");
    test_check_with(doc, NULL, "\\*<em><em><em>(</em></em></em>\n");
    amark_node_destroy(doc);

    /*
     * 生 HTML の開きタグがブロックの行頭に来ても、内容の先頭の soft break は `&#10;` で書くため、タグだけの行
     * （HTML ブロックの開始条件 7）にならない
     */
    doc = test_tree_node(AMARK_NODE_DOCUMENT);
    NAOS_REQUIRE_NOT_NULL(doc);
    outer = test_tree_node(AMARK_NODE_BLOCK_QUOTE);
    NAOS_REQUIRE_NOT_NULL(test_tree_add(doc, outer));
    paragraph = test_tree_node(AMARK_NODE_PARAGRAPH);
    NAOS_REQUIRE_NOT_NULL(test_tree_add(outer, paragraph));
    inner = test_add_node(test_add_node(test_add_node(paragraph, AMARK_NODE_EMPHASIS), AMARK_NODE_EMPHASIS),
                          AMARK_NODE_EMPHASIS);
    NAOS_REQUIRE_NOT_NULL(test_tree_add(inner, test_tree_node(AMARK_NODE_SOFT_BREAK)));
    test_add_text(inner, "(");
    test_add_text(paragraph, "*");
    test_check_with(doc, NULL, "> <em><em><em>&#10;(</em></em></em>\\*\n");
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
    NAOS_ADD_TEST(determinism),
    NAOS_ADD_TEST(unrepresentable_trees_roundtrip),
    NAOS_ADD_TEST(heading_raw_first_uses_atx),
    NAOS_ADD_TEST(heading_nested_raw_first_uses_atx),
    NAOS_ADD_TEST(raw_emphasis_first_line_break_roundtrip),
    NAOS_ADD_TEST(unrepresentable_trees_use_raw_html),
    NAOS_ADD_TEST(representable_trees_use_delimiters),
    NAOS_ADD_TEST(image_description_writes_content_only),
    NAOS_ADD_TEST(image_description_content_only_roundtrip),
    NAOS_ADD_TEST(image_description_nested_scope_roundtrip),
    NAOS_ADD_TEST(raw_html_hand_built_tree)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(markdown_emphasis)
)
/* clang-format on */
