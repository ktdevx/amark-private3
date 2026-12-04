/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * Markdown の文脈依存のエスケープのテスト。text のエスケープ表の各行（常にエスケープする記号、単語内と単語の
 * 端の `_`、`![` と link の前の `!`、`&amp` `&#` と `& `、行の内容の先頭の `# > - + = ~` と数字の並びの後の
 * `.` `)`、行頭と行末の空白・タブの参照、改行と制御文字の参照）について、手で組んだ木の出力が期待どおりで、
 * 出力を commonmark で再パースした段落の text（分割された text をつなげたもの）が元の text と同じになることを
 * 確かめる。リンク先（山括弧の形と囲まない形）・title・info・コードスパン（囲みの長さと空白の補い）・フェンスの
 * 長さ・オートリンクの形になる条件とならない条件は、出力が期待どおりで、再パースした木の HTML が元と一致することを
 * 確かめる。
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

/* root を既定の設定で描画し、expected と一致することを確かめる */
static void test_check_render(const amark_node_t *root, const char *expected)
{
    amark_buffer_t out;

    amark_buffer_init(&out);
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_render(root, NULL, &out));
    NAOS_CHECK_MEM_EQ(expected, strlen(expected), out.data, out.len);
    amark_buffer_deinit(&out);
}

/* root を既定の設定で描画し、出力が prefix で始まることを確かめる */
static void test_check_render_prefix(const amark_node_t *root, const char *prefix)
{
    amark_buffer_t out;

    amark_buffer_init(&out);
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_render(root, NULL, &out));
    NAOS_REQUIRE_TRUE(out.len >= strlen(prefix));
    NAOS_CHECK_MEM_EQ(prefix, strlen(prefix), out.data, strlen(prefix));
    amark_buffer_deinit(&out);
}

/*
 * markdown を commonmark で再パースし、文書の子がちょうど 1 つの段落で、その子がすべて text であり、text を
 * つなげた内容が text と同じことを確かめる
 */
static void test_check_reparse(const char *markdown, const char *text)
{
    amark_node_t *doc = NULL;
    amark_node_t *paragraph;
    amark_node_t *child;
    amark_buffer_t joined;
    amark_slice_t literal;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_parse(markdown, strlen(markdown), NULL, &doc));
    paragraph = amark_node_get_first_child(doc);
    NAOS_REQUIRE_NOT_NULL(paragraph);
    NAOS_CHECK_INT_EQ(AMARK_NODE_PARAGRAPH, amark_node_get_type(paragraph));
    NAOS_CHECK_NULL(amark_node_get_next(paragraph));

    amark_buffer_init(&joined);
    for (child = amark_node_get_first_child(paragraph); child != NULL; child = amark_node_get_next(child))
    {
        NAOS_CHECK_INT_EQ(AMARK_NODE_TEXT, amark_node_get_type(child));
        literal = amark_node_get_literal(child);
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append(&joined, literal.data, literal.len));
    }

    NAOS_CHECK_MEM_EQ(text, strlen(text), joined.data, joined.len);
    amark_buffer_deinit(&joined);
    amark_node_destroy(doc);
}

/*
 * document > paragraph > text の木を描画して expected（末尾の改行を含む）と一致し、再パースした段落の text が
 * 元の text と同じになることを確かめる
 */
static void test_check_text(const char *text, const char *expected)
{
    amark_node_t *doc = test_tree_node(AMARK_NODE_DOCUMENT);
    amark_node_t *paragraph = test_tree_node(AMARK_NODE_PARAGRAPH);

    NAOS_REQUIRE_NOT_NULL(doc);
    NAOS_REQUIRE_NOT_NULL(test_tree_add(doc, paragraph));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_literal(AMARK_NODE_TEXT, text)));

    test_check_render(doc, expected);
    test_check_reparse(expected, text);

    amark_node_destroy(doc);
}

/* 2 つの text を持つ段落で、出力と再パースした text（2 つをつなげたもの）を確かめる */
static void test_check_texts(const char *first, const char *second, const char *expected)
{
    amark_node_t *doc = test_tree_node(AMARK_NODE_DOCUMENT);
    amark_node_t *paragraph = test_tree_node(AMARK_NODE_PARAGRAPH);
    char joined[64];

    NAOS_REQUIRE_TRUE((strlen(first) + strlen(second)) < sizeof(joined));
    memcpy(joined, first, strlen(first));
    memcpy(joined + strlen(first), second, strlen(second) + 1);

    NAOS_REQUIRE_NOT_NULL(doc);
    NAOS_REQUIRE_NOT_NULL(test_tree_add(doc, paragraph));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_literal(AMARK_NODE_TEXT, first)));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_literal(AMARK_NODE_TEXT, second)));

    test_check_render(doc, expected);
    test_check_reparse(expected, joined);

    amark_node_destroy(doc);
}

NAOS_TEST(always_escaped_characters)
{
    test_check_text("\\", "\\\\\n");
    test_check_text("`", "\\`\n");
    test_check_text("*", "\\*\n");
    test_check_text("[", "\\[\n");
    test_check_text("]", "\\]\n");
    test_check_text("<", "\\<\n");
    test_check_text("a*b[c]d<e`f\\g", "a\\*b\\[c\\]d\\<e\\`f\\\\g\n");
    test_check_text("<div>", "\\<div>\n");
    test_check_text("**x**", "\\*\\*x\\*\\*\n");
}

NAOS_TEST(underscore_inside_and_at_word_edges)
{
    test_check_text("snake_case_name", "snake_case_name\n");
    test_check_text("a_1", "a_1\n");
    test_check_text("_a", "\\_a\n");
    test_check_text("a_", "a\\_\n");
    test_check_text("a _ b", "a \\_ b\n");
    test_check_text("a__b", "a\\_\\_b\n");
    test_check_text("_a_", "\\_a\\_\n");
    test_check_text("\xC3\xA9_a", "\xC3\xA9\\_a\n");
}

NAOS_TEST(exclamation_before_bracket_and_link)
{
    amark_node_t *doc = test_tree_node(AMARK_NODE_DOCUMENT);
    amark_node_t *paragraph = test_tree_node(AMARK_NODE_PARAGRAPH);
    amark_node_t *link = test_tree_link(AMARK_NODE_LINK, "u", "");

    test_check_text("![a]", "\\!\\[a\\]\n");
    test_check_text("a!", "a!\n");
    test_check_text("!a", "!a\n");
    test_check_text("a!b", "a!b\n");

    /* text の末尾の `!` の後に link が続くなら、画像として解釈されないようにエスケープする（5.6） */
    NAOS_REQUIRE_NOT_NULL(doc);
    NAOS_REQUIRE_NOT_NULL(test_tree_add(doc, paragraph));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_literal(AMARK_NODE_TEXT, "a!")));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_add(link, test_tree_literal(AMARK_NODE_TEXT, "b"))));
    test_check_render_prefix(doc, "a\\!");
    amark_node_destroy(doc);

    /* link 以外が続く末尾の `!` はそのまま */
    test_check_texts("a!", "b", "a!b\n");
}

NAOS_TEST(ampersand_that_may_start_a_reference)
{
    test_check_text("&amp", "\\&amp\n");
    test_check_text("&amp;", "\\&amp;\n");
    test_check_text("&#35;", "\\&#35;\n");
    test_check_text("AT&T", "AT\\&T\n");
    test_check_text("& b", "& b\n");
    test_check_text("a&", "a&\n");
    test_check_text("a&;", "a&;\n");

    /*
     * text の末尾の `&` は、後に続く出力が英数字か `#` で始まりうるときだけ前置する（参照を作りうる）。空白など
     * 参照を作れない文字で始まる text の前と段落の末尾ではそのまま（text が 1 つにつながっても同じ判定。9.3）
     */
    test_check_texts("a&", "amp;", "a\\&amp;\n");
    test_check_texts("a&", "#35;", "a\\&#35;\n");
    test_check_texts("a&", " b", "a& b\n");
    test_check_texts("a&", ";", "a&;\n");
    test_check_texts("a&", "", "a&\n");
}

NAOS_TEST(ampersand_before_break_reference)
{
    amark_node_t *doc = test_tree_node(AMARK_NODE_DOCUMENT);
    amark_node_t *paragraph = test_tree_node(AMARK_NODE_PARAGRAPH);
    amark_node_t *emphasis = test_tree_node(AMARK_NODE_EMPHASIS);

    /*
     * `&#10;` で書く soft break / line break の前の `&` は参照を作れないためそのまま書く。再パースでは `&` と改行が
     * 1 つの text になり、その中の `&` もそのまま書かれるため、再描画が同じになる（9.3）
     */
    NAOS_REQUIRE_NOT_NULL(doc);
    NAOS_REQUIRE_NOT_NULL(test_tree_add(doc, paragraph));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_literal(AMARK_NODE_TEXT, "a&")));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_node(AMARK_NODE_SOFT_BREAK)));
    test_check_render(doc, "a&&#10;\n");
    test_check_reparse("a&&#10;\n", "a&\n");
    test_check_text("a&\n", "a&&#10;\n");

    amark_node_destroy(doc);

    /* 強調の最後の子の line break（`&#10;`）の前も同じ */
    doc = test_tree_node(AMARK_NODE_DOCUMENT);
    paragraph = test_tree_node(AMARK_NODE_PARAGRAPH);
    NAOS_REQUIRE_NOT_NULL(doc);
    NAOS_REQUIRE_NOT_NULL(test_tree_add(doc, paragraph));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, emphasis));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(emphasis, test_tree_literal(AMARK_NODE_TEXT, "b&")));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(emphasis, test_tree_node(AMARK_NODE_LINE_BREAK)));
    test_check_render(doc, "*b&&#10;*\n");
    amark_node_destroy(doc);
}

/* markdown を commonmark でパースして opts で描画し、出力が expected で、その再パースの描画も同じことを確かめる */
static void test_check_idempotent(const char *markdown, const amark_markdown_options_t *opts, const char *expected)
{
    amark_node_t *doc = NULL;
    amark_buffer_t first;
    amark_buffer_t second;

    amark_buffer_init(&first);
    amark_buffer_init(&second);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_parse(markdown, strlen(markdown), NULL, &doc));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_render(doc, opts, &first));
    NAOS_CHECK_MEM_EQ(expected, strlen(expected), first.data, first.len);
    amark_node_destroy(doc);

    doc = NULL;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_parse(first.data, first.len, NULL, &doc));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_render(doc, opts, &second));
    NAOS_CHECK_MEM_EQ(first.data, first.len, second.data, second.len);
    amark_node_destroy(doc);
    amark_buffer_deinit(&first);
    amark_buffer_deinit(&second);
}

NAOS_TEST(ampersand_split_and_joined_texts_are_idempotent)
{
    amark_markdown_options_t opts;

    /*
     * パーサは `&` と soft break の後の行を別の text にし、line break の前の soft break を残す。末尾の `&` の判定は
     * 後に実際に書く文字（改行、`\` の行）で決まるため、text が 1 つにつながる 2 回目の描画でも変わらない（9.3）
     */
    test_check_idempotent("\n-&\n\\\n_<#", NULL, "\\-&\n\\\n\\_\\<#\n");

    amark_markdown_options_init(&opts);
    opts.wrap_width = 20;
    test_check_idempotent("\n-&\n\\\n_<#", &opts, "\\-&\n\\\n\\_\\<#\n");
}

NAOS_TEST(line_start_block_characters)
{
    test_check_text("# a", "\\# a\n");
    test_check_text("#", "\\#\n");
    test_check_text("> a", "\\> a\n");
    test_check_text("- a", "\\- a\n");
    test_check_text("+ a", "\\+ a\n");
    test_check_text("---", "\\---\n");
    test_check_text("=", "\\=\n");
    test_check_text("~~~", "\\~~~\n");

    /* 行の内容の先頭でなければそのまま */
    test_check_text("a # > - + = ~", "a # > - + = ~\n");
    test_check_text("a#", "a#\n");
}

NAOS_TEST(number_followed_by_list_delimiter)
{
    test_check_text("1.", "1\\.\n");
    test_check_text("1. a", "1\\. a\n");
    test_check_text("10)", "10\\)\n");
    test_check_text("1234567890.", "1234567890\\.\n");
    test_check_text("-1.", "\\-1.\n");
    test_check_text("a1.", "a1.\n");
    test_check_text("1a.", "1a.\n");
    test_check_text("1)2.", "1\\)2.\n");

    /* 数字の並びが前の text から続く場合も、行の内容の先頭からの数字の直後としてエスケープする */
    test_check_texts("12", ". a", "12\\. a\n");
    test_check_texts("12", "a.", "12a.\n");
}

NAOS_TEST(leading_and_trailing_blanks_become_references)
{
    test_check_text(" a", "&#32;a\n");
    test_check_text("a ", "a&#32;\n");
    test_check_text("\ta\t", "&#9;a&#9;\n");
    test_check_text("  a  ", "&#32; a &#32;\n");
    test_check_text(" ", "&#32;\n");
    test_check_text("    code", "&#32;   code\n");
    test_check_text("a  b", "a  b\n");
    test_check_text("a\tb", "a\tb\n");

    /* 後に text が続くなら行末ではない。前に text があれば行の内容の先頭ではない */
    test_check_texts("a ", "b", "a b\n");
    test_check_texts("a", " b", "a b\n");
    test_check_texts("a", " ", "a&#32;\n");

    /* 空の text は何も出力しないため、その前の text の末尾は行末のまま */
    test_check_texts("a ", "", "a&#32;\n");
    test_check_texts("", " a", "&#32;a\n");
}

NAOS_TEST(newline_and_control_characters_become_references)
{
    test_check_text("a\nb", "a&#10;b\n");
    test_check_text("a\rb", "a&#13;b\n");
    test_check_text("a\r\nb", "a&#13;&#10;b\n");
    test_check_text("\x01", "&#1;\n");
    test_check_text("a\x1F", "a&#31;\n");
    test_check_text("a\x7F", "a&#127;\n");
    test_check_text("\n", "&#10;\n");
}

NAOS_TEST(plain_text_is_unchanged)
{
    test_check_text("hello, world.", "hello, world.\n");
    test_check_text("a(b){c}|d'e\"f?g:h;i%j$k^l", "a(b){c}|d'e\"f?g:h;i%j$k^l\n");
    test_check_text("\xE3\x81\x82\xE3\x81\x84", "\xE3\x81\x82\xE3\x81\x84\n");
}

/* レジストリに拡張インライン種別を追加してハンドルを返す */
static const amark_node_kind_t *test_add_span_kind(amark_node_registry_t *registry)
{
    amark_node_kind_desc_t desc;
    const amark_node_kind_t *kind = NULL;

    memset(&desc, 0, sizeof(desc));
    desc.name = amark_slice_from_cstr("span");
    desc.category = AMARK_NODE_CATEGORY_INLINE;
    desc.content = AMARK_NODE_CONTENT_INLINES;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_add(registry, &desc, &kind));
    NAOS_REQUIRE_NOT_NULL(kind);

    return kind;
}

NAOS_TEST(line_end_through_transparent_extension_inline)
{
    amark_node_registry_t *registry = NULL;
    const amark_node_kind_t *span;
    amark_node_t *doc = test_tree_node(AMARK_NODE_DOCUMENT);
    amark_node_t *paragraph = test_tree_node(AMARK_NODE_PARAGRAPH);
    amark_node_t *wrapper = NULL;
    amark_node_t *text;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_create(&registry));
    span = test_add_span_kind(registry);

    /* フックのない拡張インラインの最後の子の text は、その親が段落の最後なら行末 */
    NAOS_REQUIRE_NOT_NULL(doc);
    NAOS_REQUIRE_NOT_NULL(test_tree_add(doc, paragraph));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create_with_kind(span, &wrapper));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, wrapper));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(wrapper, test_tree_literal(AMARK_NODE_TEXT, "a ")));
    test_check_render(doc, "a&#32;\n");

    /* 拡張インラインの後に text が続けば行末ではない */
    text = test_tree_literal(AMARK_NODE_TEXT, "b");
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, text));
    test_check_render(doc, "a b\n");

    /* インラインの起点の text は行末で、行の内容の先頭（末尾の改行は付かない） */
    test_check_render(amark_node_get_first_child(wrapper), "a&#32;");
    test_check_render(text, "b");

    amark_node_destroy(doc);
    amark_node_registry_destroy(registry);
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

/* kind の新しいノードを parent の末尾に加えて返す */
static amark_node_t *test_add_kind_node(amark_node_t *parent, const amark_node_kind_t *kind)
{
    amark_node_t *node = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create_with_kind(kind, &node));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(parent, node));

    return node;
}

NAOS_TEST(following_output_through_transparent_and_empty_nodes)
{
    amark_node_registry_t *registry = NULL;
    const amark_node_kind_t *span;
    amark_node_t *doc = NULL;
    amark_node_t *paragraph;
    amark_node_t *wrapper;
    amark_node_t *link;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_create(&registry));
    span = test_add_span_kind(registry);

    /* 末尾の `!` の後のフックのない拡張インラインの最初の子が link なら、`!` を前置する */
    paragraph = test_make_paragraph(&doc);
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_literal(AMARK_NODE_TEXT, "a!")));
    wrapper = test_add_kind_node(paragraph, span);
    link = test_tree_link(AMARK_NODE_LINK, "u", "");
    NAOS_REQUIRE_NOT_NULL(test_tree_add(wrapper, test_tree_add(link, test_tree_literal(AMARK_NODE_TEXT, "b"))));
    test_check_render_prefix(doc, "a\\!");
    amark_node_destroy(doc);

    /* 空の text と子のない拡張インラインを飛ばして link を見つける */
    paragraph = test_make_paragraph(&doc);
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_literal(AMARK_NODE_TEXT, "a!")));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_literal(AMARK_NODE_TEXT, "")));
    (void)test_add_kind_node(paragraph, span);
    link = test_tree_link(AMARK_NODE_LINK, "u", "");
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_add(link, test_tree_literal(AMARK_NODE_TEXT, "b"))));
    test_check_render_prefix(doc, "a\\!");
    amark_node_destroy(doc);

    /* 空の text だけを持つ拡張インラインを抜けて続く text が見つかれば、末尾の空白は行末ではない */
    paragraph = test_make_paragraph(&doc);
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_literal(AMARK_NODE_TEXT, "a ")));
    wrapper = test_add_kind_node(paragraph, span);
    NAOS_REQUIRE_NOT_NULL(test_tree_add(wrapper, test_tree_literal(AMARK_NODE_TEXT, "")));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_literal(AMARK_NODE_TEXT, "b")));
    test_check_render(doc, "a b\n");
    test_check_reparse("a b\n", "a b");
    amark_node_destroy(doc);

    /* 後に出力のない拡張インラインだけが続くなら行末 */
    paragraph = test_make_paragraph(&doc);
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_literal(AMARK_NODE_TEXT, "a ")));
    wrapper = test_add_kind_node(paragraph, span);
    (void)test_add_kind_node(wrapper, span);
    test_check_render(doc, "a&#32;\n");
    test_check_reparse("a&#32;\n", "a ");
    amark_node_destroy(doc);

    amark_node_registry_destroy(registry);
}

NAOS_TEST(many_empty_texts_are_skipped)
{
    amark_node_t *doc = NULL;
    amark_node_t *paragraph = test_make_paragraph(&doc);
    size_t i;

    /* 空の text の連続は何も出力せず、前後の text の判定（行の内容の先頭・行末）はそれを飛ばして行う */
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_literal(AMARK_NODE_TEXT, "a")));
    for (i = 0; i < 1000; ++i)
    {
        NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_literal(AMARK_NODE_TEXT, "")));
    }

    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_literal(AMARK_NODE_TEXT, " ")));
    test_check_render(doc, "a&#32;\n");
    test_check_reparse("a&#32;\n", "a ");

    amark_node_destroy(doc);
}

NAOS_TEST(inline_root_text)
{
    amark_node_t *text = test_tree_literal(AMARK_NODE_TEXT, " # a ");

    NAOS_REQUIRE_NOT_NULL(text);
    test_check_render(text, "&#32;# a&#32;");
    amark_node_destroy(text);

    text = test_tree_literal(AMARK_NODE_TEXT, "# a");
    NAOS_REQUIRE_NOT_NULL(text);
    test_check_render(text, "\\# a");
    amark_node_destroy(text);
}

/* root を生 HTML と危険な URL を許可した設定で HTML にして out に書く */
static void test_html(const amark_node_t *root, amark_buffer_t *out)
{
    amark_html_options_t opts;

    amark_html_options_init(&opts);
    opts.allow_raw_html = true;
    opts.allow_dangerous_urls = true;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_render(root, &opts, out));
}

/* root を opts（NULL なら既定）で描画して expected と一致し、再パースした木の HTML が root の HTML と一致する */
static void test_check_html_with(const amark_node_t *root, const amark_markdown_options_t *opts, const char *expected)
{
    amark_node_t *doc = NULL;
    amark_buffer_t out;
    amark_buffer_t original;
    amark_buffer_t reparsed;

    amark_buffer_init(&out);
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_render(root, opts, &out));
    NAOS_CHECK_MEM_EQ(expected, strlen(expected), out.data, out.len);
    amark_buffer_deinit(&out);

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_parse(expected, strlen(expected), NULL, &doc));
    amark_buffer_init(&original);
    amark_buffer_init(&reparsed);
    test_html(root, &original);
    test_html(doc, &reparsed);
    NAOS_CHECK_MEM_EQ(original.data, original.len, reparsed.data, reparsed.len);
    amark_buffer_deinit(&original);
    amark_buffer_deinit(&reparsed);
    amark_node_destroy(doc);
}

/* document > paragraph > inline の木で test_check_html_with を行い、木を破棄する */
static void test_check_inline_with(amark_node_t *inline_node, const amark_markdown_options_t *opts,
                                   const char *expected)
{
    amark_node_t *doc = NULL;
    amark_node_t *paragraph = test_make_paragraph(&doc);

    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, inline_node));
    test_check_html_with(doc, opts, expected);
    amark_node_destroy(doc);
}

/* url と title を持ち、子に text "a" を持つ link */
static amark_node_t *test_link_a(const char *url, const char *title)
{
    return test_tree_add(test_tree_link(AMARK_NODE_LINK, url, title), test_tree_literal(AMARK_NODE_TEXT, "a"));
}

/* 子の text が text の link（オートリンクの形の候補） */
static amark_node_t *test_link_text(const char *url, const char *title, const char *text)
{
    return test_tree_add(test_tree_link(AMARK_NODE_LINK, url, title), test_tree_literal(AMARK_NODE_TEXT, text));
}

NAOS_TEST(link_destination)
{
    /* 空、または空白・制御文字を含むリンク先は山括弧で囲み、中の `<` `>` `\` を前置する（5.7） */
    test_check_inline_with(test_link_a("", ""), NULL, "[a](<>)\n");
    test_check_inline_with(test_link_a("a b", ""), NULL, "[a](<a b>)\n");
    test_check_inline_with(test_link_a("<a b>", ""), NULL, "[a](<\\<a b\\>>)\n");
    test_check_inline_with(test_link_a("a\\ b", ""), NULL, "[a](<a\\\\ b>)\n");
    test_check_inline_with(test_link_a("a(b) c", ""), NULL, "[a](<a(b) c>)\n");
    test_check_inline_with(test_link_a("a\nb", ""), NULL, "[a](<a&#10;b>)\n");

    /* 囲まない形では括弧・`\`・山括弧と文字参照になりうる `&` を前置する（5.8） */
    test_check_inline_with(test_link_a("/u", ""), NULL, "[a](/u)\n");
    test_check_inline_with(test_link_a("a(b)", ""), NULL, "[a](a\\(b\\))\n");
    test_check_inline_with(test_link_a("a)", ""), NULL, "[a](a\\))\n");
    test_check_inline_with(test_link_a("a\\b", ""), NULL, "[a](a\\\\b)\n");
    test_check_inline_with(test_link_a("a<b>", ""), NULL, "[a](a\\<b\\>)\n");
    test_check_inline_with(test_link_a("a&amp;b", ""), NULL, "[a](a\\&amp;b)\n");
    test_check_inline_with(test_link_a("a&b", ""), NULL, "[a](a\\&b)\n");
    test_check_inline_with(test_link_a("a?x=1&y=2", ""), NULL, "[a](a?x=1\\&y=2)\n");
}

NAOS_TEST(link_title)
{
    /* title は `"` で囲み、`"` `\` を前置し、改行は参照にする（5.9） */
    test_check_inline_with(test_link_a("/u", "t"), NULL, "[a](/u \"t\")\n");
    test_check_inline_with(test_link_a("/u", "a\"b"), NULL, "[a](/u \"a\\\"b\")\n");
    test_check_inline_with(test_link_a("/u", "a\\b"), NULL, "[a](/u \"a\\\\b\")\n");
    test_check_inline_with(test_link_a("/u", "a\nb"), NULL, "[a](/u \"a&#10;b\")\n");
    test_check_inline_with(test_link_a("/u", "a&amp;"), NULL, "[a](/u \"a\\&amp;\")\n");
    test_check_inline_with(test_link_a("/u", "(a) 'b'"), NULL, "[a](/u \"(a) 'b'\")\n");
    test_check_inline_with(test_link_a("", "t"), NULL, "[a](<> \"t\")\n");
}

/* literal と info を持つコードブロックだけの document で出力と再パースを確かめる */
static void test_check_code_block(const char *literal, const char *info, const char *expected)
{
    amark_node_t *doc = test_tree_node(AMARK_NODE_DOCUMENT);
    amark_node_t *code = test_tree_literal(AMARK_NODE_CODE_BLOCK, literal);

    NAOS_REQUIRE_NOT_NULL(doc);
    NAOS_REQUIRE_NOT_NULL(code);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_info(code, amark_slice_from_cstr(info)));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(doc, code));
    test_check_html_with(doc, NULL, expected);
    amark_node_destroy(doc);
}

NAOS_TEST(info_string_and_fence)
{
    /* info の `\` と文字参照になりうる `&` を前置し、先頭・末尾の空白は参照にする（5.10） */
    test_check_code_block("x\n", "a\\b", "```a\\\\b\nx\n```\n");
    test_check_code_block("x\n", "&ouml;", "```\\&ouml;\nx\n```\n");
    test_check_code_block("x\n", " a ", "```&#32;a&#32;\nx\n```\n");
    test_check_code_block("x\n", "a b", "```a b\nx\n```\n");

    /* info がバッククォートを含めばチルダのフェンス（2.12） */
    test_check_code_block("x\n", "a`b", "~~~a`b\nx\n~~~\n");

    /* 内容のフェンス文字の最長の連続 + 1、最小 3（2.11） */
    test_check_code_block("````\n", "", "`````\n````\n`````\n");
    test_check_code_block("``\n", "", "```\n``\n```\n");
}

/* 内容が literal のコードスパンの出力と再パースを確かめる */
static void test_check_code_span(const char *literal, const char *expected)
{
    test_check_inline_with(test_tree_literal(AMARK_NODE_CODE, literal), NULL, expected);
}

NAOS_TEST(code_span)
{
    amark_node_t *doc = NULL;
    amark_node_t *paragraph;

    /* 内容に現れない最短のバッククォートの並びで囲む（4.5）。内容はエスケープしない（5.11） */
    test_check_code_span("a", "`a`\n");
    test_check_code_span("a`b", "``a`b``\n");
    test_check_code_span("a``b`c", "```a``b`c```\n");
    test_check_code_span("*a* \\ <b>", "`*a* \\ <b>`\n");

    /* バッククォートで始まるか終わる、または空白で始まり空白で終わり空白だけでないなら空白を補う（4.6） */
    test_check_code_span("`a", "`` `a ``\n");
    test_check_code_span("a`", "`` a` ``\n");
    test_check_code_span(" a ", "`  a  `\n");
    test_check_code_span(" a", "` a`\n");
    test_check_code_span("  ", "`  `\n");

    /* 内容の改行は空白として書く（再パースでも空白になる） */
    paragraph = test_make_paragraph(&doc);
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_literal(AMARK_NODE_CODE, "a\nb")));
    test_check_render(doc, "`a b`\n");
    amark_node_destroy(doc);
}

NAOS_TEST(autolink_form)
{
    amark_markdown_options_t opts;

    amark_markdown_options_init(&opts);

    /* 子が url と同じ text 1 つで title が空なら `<` url `>`（4.10） */
    test_check_inline_with(test_link_text("http://a.b/c", "", "http://a.b/c"), NULL, "<http://a.b/c>\n");
    test_check_inline_with(test_link_text("MAILTO:a@b.c", "", "MAILTO:a@b.c"), NULL, "<MAILTO:a@b.c>\n");
    test_check_inline_with(test_link_text("a+b.c-d:x*y", "", "a+b.c-d:x*y"), NULL, "<a+b.c-d:x*y>\n");

    /* メールアドレスは url が `mailto:` + text */
    test_check_inline_with(test_link_text("mailto:a.b@c.d", "", "a.b@c.d"), NULL, "<a.b@c.d>\n");

    /* オートリンクにならない: 空白を含む URL、title あり、text と url の不一致、設定で無効 */
    test_check_inline_with(test_link_text("http://a b", "", "http://a b"), NULL, "[http://a b](<http://a b>)\n");
    test_check_inline_with(test_link_text("http://a.b", "t", "http://a.b"), NULL, "[http://a.b](http://a.b \"t\")\n");
    test_check_inline_with(test_link_text("http://a.b", "", "x"), NULL, "[x](http://a.b)\n");
    test_check_inline_with(test_link_text("mailto:a@b", "", "mailto:a@b"), NULL, "<mailto:a@b>\n");
    test_check_inline_with(test_link_text("MAILTO:a@b.c", "", "a@b.c"), NULL, "[a@b.c](MAILTO:a@b.c)\n");
    test_check_inline_with(test_link_text("a@b.c", "", "a@b.c"), NULL, "[a@b.c](a@b.c)\n");

    opts.use_autolinks = false;
    test_check_inline_with(test_link_text("http://a.b", "", "http://a.b"), &opts, "[http://a.b](http://a.b)\n");
    test_check_inline_with(test_link_text("mailto:a@b.c", "", "a@b.c"), &opts, "[a@b.c](mailto:a@b.c)\n");
}

/* clang-format off */
NAOS_SUITE(markdown_escape,
    NAOS_ADD_TEST(always_escaped_characters),
    NAOS_ADD_TEST(underscore_inside_and_at_word_edges),
    NAOS_ADD_TEST(exclamation_before_bracket_and_link),
    NAOS_ADD_TEST(ampersand_that_may_start_a_reference),
    NAOS_ADD_TEST(ampersand_before_break_reference),
    NAOS_ADD_TEST(ampersand_split_and_joined_texts_are_idempotent),
    NAOS_ADD_TEST(line_start_block_characters),
    NAOS_ADD_TEST(number_followed_by_list_delimiter),
    NAOS_ADD_TEST(leading_and_trailing_blanks_become_references),
    NAOS_ADD_TEST(newline_and_control_characters_become_references),
    NAOS_ADD_TEST(plain_text_is_unchanged),
    NAOS_ADD_TEST(line_end_through_transparent_extension_inline),
    NAOS_ADD_TEST(following_output_through_transparent_and_empty_nodes),
    NAOS_ADD_TEST(many_empty_texts_are_skipped),
    NAOS_ADD_TEST(inline_root_text),
    NAOS_ADD_TEST(link_destination),
    NAOS_ADD_TEST(link_title),
    NAOS_ADD_TEST(info_string_and_fence),
    NAOS_ADD_TEST(code_span),
    NAOS_ADD_TEST(autolink_form)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(markdown_escape)
)
/* clang-format on */
