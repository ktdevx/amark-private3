/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * gfm の HTML 出力に関わるテスト。
 *
 * スイート syntax_tagfilter_match は、tagfilter のタグの照合（src/syntax/syntax_tagfilter.c の
 * amark_syntax_tagfilter_matches）の単体テスト。照合は非公開で export しないため、この実行ファイルへ
 * syntax_tagfilter.c を直接コンパイルし、src/ を include パスに加えて syntax/syntax_internal.h を include する。
 * 確かめること（要件 7.1〜7.3）:
 * - 9 つの名前（title、textarea、style、xmp、iframe、noembed、noframes、script、plaintext）の開きタグ、閉じタグ、
 *   自己終了（`<title/>`）、属性付き、大文字と大文字小文字の混在が照合すること
 * - 名前の直後が GFM 仕様の whitespace character（スペース、タブ、LF、VT、FF、CR）・`>`・`/>` のときだけ照合し、
 *   `<titlex>`、`<titl>`、`<title-x>`、`</ script>`、`< title>`、`<title/x` などは照合しないこと
 * - 名前（または `/`）の後で内容が終わる場合は照合しないこと（`<title`、`<title/`。タグとして閉じていないため）
 * - offset が '<' でない、内容の末尾以降、内容の途中の位置からの照合、照合が確保しないこと
 *
 * スイート syntax_output_rule は、出力だけの規則 tagfilter と strong_merge（src/syntax/syntax_tagfilter.c、
 * src/syntax/syntax_strong_merge.c）を公開 API で確かめる（要件 1.1〜1.3、7.5）:
 * - 生成関数: 拡張名、ノード種別を持たないこと、NULL の出力先と確保の失敗で不正な引数・確保の失敗のエラーになり
 *   出力先が変わらないこと、方言に追加・取り外しできること
 * - どちらか（または両方）を足した CommonMark 方言の解析結果が、生 HTML・HTML ブロック・入れ子の strong を含む
 *   さまざまな入力で CommonMark 方言と同じ木であること（一括と 1 バイトずつの供給）
 *
 * スイート syntax_gfm_html は、HTML の登録関数 amark_syntax_html_register（src/syntax/syntax_html.c）と、表・
 * 取り消し線・タスクのマーカー・tagfilter・入れ子の strong のフックを公開 API で確かめる（要件 1.6、7.1、7.3、7.4、
 * 8.1〜8.10）:
 * - 手組みの木から: 揃えのある表、データ行のない表（<tbody> なし）、行のない表（<table>\n</table>\n）、セルのない行、
 *   リスト項目と引用の中の表の前後の改行、取り消し線、tight と loose のリストのチェックボックス（仕様の解釈の記録:
 *   チェックボックスの HTML、loose なリストのチェックボックス）
 * - セルと取り消し線の中は html-renderer の既定のエスケープと出力（危険な URL の扱いを含む）
 * - 登録の後に利用者が同じ種別のフックを上書き・解除でき、登録し直すと規則の出力に戻ること
 * - 方言に入っていない規則のフックは登録しないこと、NULL の引数、確保の失敗（失敗の位置を 1 つずつずらし、漏れが
 *   なく、同じレンダラに登録し直せること）、同じレンダラで描画を繰り返しても出力が変わらないこと
 * - GFM 仕様（AMARK_GFM_SPEC_PATH）の table の 8 例、strikethrough の 2 例、task list items の 2 例、tagfilter の 1 例
 *   を、CommonMark 方言にその規則を足した方言で解析し、生 HTML と危険な URL を許可した設定で描画した結果が期待 HTML と
 *   一致すること
 * - tagfilter（要件 7.1、7.3、7.4）: GFM 仕様の tagfilter の例、閉じタグ・自己終了・大文字、インラインの生 HTML は
 *   先頭だけ・HTML ブロックは中のすべての '<' を照合すること、入力の最後の末尾の改行のない `<iframe`、対象外のタグと
 *   生 HTML でない内容が変わらないこと、HTML ブロックの前後の改行、生 HTML を許可しない設定では既定の出力と一致すること
 * - strong_merge（要件 8.7、8.8）: `****foo****` と `**a **b** c**` が strong 1 つになり、間に em やリンクがあれば
 *   タグを出すこと、手組みの木と部分木の根の strong、GFM 仕様の拡張でない例のうち strong_merge で出力が変わる 9 例が
 *   期待 HTML と一致すること
 * - どちらの規則も含まない方言では既定の出力と一致すること、登録の後に利用者が標準種別のフックを上書き・解除できること
 */
#include "syntax/syntax_internal.h"

#include <amark/cmark.h>
#include <amark/dialect.h>
#include <amark/error.h>
#include <amark/buffer.h>
#include <amark/extension.h>
#include <amark/html.h>
#include <amark/memory.h>
#include <amark/node.h>
#include <amark/node_iter.h>
#include <amark/node_kind.h>
#include <amark/parser.h>
#include <amark/slice.h>
#include <amark/syntax.h>
#include <amark/syntax_html.h>
#include <amark/syntax_node.h>

#include <naos/naos.h>

#include "support/test_allocator.h"
#include "support/test_spec_examples.h"
#include "support/test_tree_dump.h"

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

/* 文字列リテラルの slice */
#define SLICE(s) amark_slice_make((s), sizeof(s) - 1)

NAOS_SETUP(install_allocator)
{
    test_allocator_install();
}

NAOS_TEARDOWN(restore_default)
{
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
    test_allocator_uninstall();
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_allocator_set(NULL));
}

/* ---- タグの照合（syntax_tagfilter.c） ---- */

/* tagfilter の対象の 9 つの名前（GFM 仕様の 6.11 Disallowed Raw HTML (extension)） */
static const char *const test_tag_names[] = {"title",   "textarea", "style",  "xmp",      "iframe",
                                             "noembed", "noframes", "script", "plaintext"};

#define TEST_TAG_NAME_COUNT (sizeof(test_tag_names) / sizeof(test_tag_names[0]))

/* 組み立てる入力の大きさ */
#define TEST_TAG_BUFFER_SIZE 64u

/* text（長さ len）の offset から照合した結果。照合が確保しないことも確かめる */
static bool test_matches_len(const char *text, size_t len, size_t offset)
{
    size_t allocations = test_allocator_stats().allocations;
    bool matched = amark_syntax_tagfilter_matches(amark_slice_make(text, len), offset);

    NAOS_CHECK_UINT_EQ(allocations, test_allocator_stats().allocations);

    return matched;
}

/* NUL 終端の text の先頭から照合した結果 */
static bool test_matches(const char *text)
{
    return test_matches_len(text, strlen(text), 0);
}

/* prefix + name + suffix を buffer に組み立てて NUL 終端する */
static void test_build(char *buffer, const char *prefix, const char *name, const char *suffix)
{
    size_t prefix_len = strlen(prefix);
    size_t name_len = strlen(name);
    size_t suffix_len = strlen(suffix);

    NAOS_REQUIRE_TRUE(prefix_len + name_len + suffix_len < TEST_TAG_BUFFER_SIZE);
    memcpy(buffer, prefix, prefix_len);
    memcpy(buffer + prefix_len, name, name_len);
    memcpy(buffer + prefix_len + name_len, suffix, suffix_len);
    buffer[prefix_len + name_len + suffix_len] = '\0';
}

/* name を大文字にした文字列を buffer に書く */
static void test_upper(char *buffer, const char *name)
{
    size_t i;

    for (i = 0; name[i] != '\0'; i++)
    {
        buffer[i] = (char)(name[i] - 'a' + 'A');
    }
    buffer[i] = '\0';
}

/* 9 つの名前の開きタグ、閉じタグ、自己終了、属性付き、名前の直後の空白 */
NAOS_TEST(match_all_names_open_close_and_self_closing)
{
    static const char *const suffixes[] = {">", "/>", " >", "\t>", "\n", " id=\"a\">", " /", "\r\n"};
    char buffer[TEST_TAG_BUFFER_SIZE];
    size_t i;
    size_t j;

    for (i = 0; i < TEST_TAG_NAME_COUNT; i++)
    {
        for (j = 0; j < sizeof(suffixes) / sizeof(suffixes[0]); j++)
        {
            test_build(buffer, "<", test_tag_names[i], suffixes[j]);
            NAOS_CHECK_TRUE(test_matches(buffer));
            test_build(buffer, "</", test_tag_names[i], suffixes[j]);
            NAOS_CHECK_TRUE(test_matches(buffer));
        }
    }
}

/* 名前は大文字小文字を区別しない */
NAOS_TEST(match_is_case_insensitive)
{
    char upper[TEST_TAG_BUFFER_SIZE];
    char buffer[TEST_TAG_BUFFER_SIZE];
    size_t i;

    for (i = 0; i < TEST_TAG_NAME_COUNT; i++)
    {
        test_upper(upper, test_tag_names[i]);
        test_build(buffer, "<", upper, ">");
        NAOS_CHECK_TRUE(test_matches(buffer));
        test_build(buffer, "</", upper, ">");
        NAOS_CHECK_TRUE(test_matches(buffer));
        test_build(buffer, "<", upper, "/>");
        NAOS_CHECK_TRUE(test_matches(buffer));
    }

    NAOS_CHECK_TRUE(test_matches("<ScRiPt>"));
    NAOS_CHECK_TRUE(test_matches("</TeXtArEa >"));
    NAOS_CHECK_TRUE(test_matches("<PlainText/>"));
}

/* 名前の直後の空白は GFM 仕様の whitespace character（スペース、タブ、LF、VT、FF、CR） */
NAOS_TEST(match_whitespace_after_name)
{
    NAOS_CHECK_TRUE(test_matches("<xmp >"));
    NAOS_CHECK_TRUE(test_matches("<xmp\t>"));
    NAOS_CHECK_TRUE(test_matches("<xmp\n>"));
    NAOS_CHECK_TRUE(test_matches("<xmp\v>"));
    NAOS_CHECK_TRUE(test_matches("<xmp\f>"));
    NAOS_CHECK_TRUE(test_matches("<xmp\r>"));
    /* 空白の後は見ない */
    NAOS_CHECK_TRUE(test_matches("<xmp x"));
    NAOS_CHECK_TRUE(test_matches("<xmp "));

    /* 空白ではない文字 */
    NAOS_CHECK_FALSE(test_matches("<xmp\x01>"));
    NAOS_CHECK_FALSE(test_matches("<xmp\xc2\xa0>"));
}

/* 名前が長い・短い・続きがあるものは照合しない */
NAOS_TEST(no_match_other_names)
{
    char buffer[TEST_TAG_BUFFER_SIZE];
    size_t i;

    for (i = 0; i < TEST_TAG_NAME_COUNT; i++)
    {
        test_build(buffer, "<", test_tag_names[i], "x>");
        NAOS_CHECK_FALSE(test_matches(buffer));
        test_build(buffer, "</", test_tag_names[i], "1>");
        NAOS_CHECK_FALSE(test_matches(buffer));
        test_build(buffer, "<", test_tag_names[i], "-a>");
        NAOS_CHECK_FALSE(test_matches(buffer));
    }

    NAOS_CHECK_FALSE(test_matches("<titlex>"));
    NAOS_CHECK_FALSE(test_matches("<titl>"));
    NAOS_CHECK_FALSE(test_matches("<t>"));
    NAOS_CHECK_FALSE(test_matches("<xm>"));
    NAOS_CHECK_FALSE(test_matches("<scripts>"));
    NAOS_CHECK_FALSE(test_matches("<style:x>"));
    NAOS_CHECK_FALSE(test_matches("<div>"));
    NAOS_CHECK_FALSE(test_matches("<strong>"));
    NAOS_CHECK_FALSE(test_matches("<noscript>"));
    NAOS_CHECK_FALSE(test_matches("<a href=\"<script>\">"));
}

/* `<` と `/` と名前の並びの崩れたもの */
NAOS_TEST(no_match_malformed_tags)
{
    NAOS_CHECK_FALSE(test_matches("< title>"));
    NAOS_CHECK_FALSE(test_matches("</ script>"));
    NAOS_CHECK_FALSE(test_matches("<//script>"));
    NAOS_CHECK_FALSE(test_matches("<!script>"));
    NAOS_CHECK_FALSE(test_matches("<?xmp>"));
    NAOS_CHECK_FALSE(test_matches("<!-- <title> -->"));
    /* `/` の直後が `>` でない */
    NAOS_CHECK_FALSE(test_matches("<title/x>"));
    NAOS_CHECK_FALSE(test_matches("<title//>"));
    NAOS_CHECK_FALSE(test_matches("</title/ >"));
    /* '<' で始まらない */
    NAOS_CHECK_FALSE(test_matches("title>"));
    NAOS_CHECK_FALSE(test_matches(" <title>"));
    NAOS_CHECK_FALSE(test_matches("&lt;title>"));
}

/* 名前（または名前の後の `/`）で内容が終わる場合は、タグとして閉じていないので照合しない */
NAOS_TEST(no_match_when_content_ends_after_name)
{
    char buffer[TEST_TAG_BUFFER_SIZE];
    size_t i;

    for (i = 0; i < TEST_TAG_NAME_COUNT; i++)
    {
        test_build(buffer, "<", test_tag_names[i], "");
        NAOS_CHECK_FALSE(test_matches(buffer));
        test_build(buffer, "</", test_tag_names[i], "");
        NAOS_CHECK_FALSE(test_matches(buffer));
        test_build(buffer, "<", test_tag_names[i], "/");
        NAOS_CHECK_FALSE(test_matches(buffer));
    }

    NAOS_CHECK_FALSE(test_matches("<"));
    NAOS_CHECK_FALSE(test_matches("</"));
    NAOS_CHECK_FALSE(test_matches("<scr"));
    NAOS_CHECK_FALSE(test_matches(""));
    /* 長さで切った内容: 末尾の後のバイトを読まない */
    NAOS_CHECK_FALSE(test_matches_len("<style>", 6, 0));
    NAOS_CHECK_FALSE(test_matches_len("<style/>", 7, 0));
    NAOS_CHECK_TRUE(test_matches_len("<style/>", 8, 0));
}

/* 内容の途中の位置からの照合と、範囲外の位置 */
NAOS_TEST(match_at_offsets)
{
    static const char text[] = "<p>a <iframe src=x></IFRAME> <b></b>\n<plaintext>";
    size_t len = sizeof(text) - 1;
    size_t i;
    size_t count = 0;

    for (i = 0; i < len; i++)
    {
        if (test_matches_len(text, len, i))
        {
            NAOS_CHECK_INT_EQ('<', text[i]);
            count++;
        }
    }
    NAOS_CHECK_UINT_EQ(3u, count);
    NAOS_CHECK_TRUE(test_matches_len(text, len, 5));
    NAOS_CHECK_TRUE(test_matches_len(text, len, 19));
    NAOS_CHECK_TRUE(test_matches_len(text, len, 37));

    /* '<' でない位置、内容の末尾以降 */
    NAOS_CHECK_FALSE(test_matches_len(text, len, 6));
    NAOS_CHECK_FALSE(test_matches_len(text, len, len));
    NAOS_CHECK_FALSE(test_matches_len(text, len, len + 1));
    NAOS_CHECK_FALSE(amark_syntax_tagfilter_matches(amark_slice_make(NULL, 0), 0));
}

/* ---- 出力だけの規則（syntax_tagfilter.c、syntax_strong_merge.c） ---- */

/* 規則の生成関数 */
typedef amark_error_t (*test_create_fn)(amark_extension_t **ext);

/* 生成関数 create が拡張名 name の、ノード種別を持たない拡張を作り、方言に追加・取り外しできる */
static void test_expect_rule(test_create_fn create, amark_slice_t name)
{
    amark_extension_t *ext = (amark_extension_t *)&ext;
    amark_dialect_t *dialect = NULL;

    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, create(NULL));

    test_allocator_fail_after(0);
    NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, create(&ext));
    test_allocator_never_fail();
    NAOS_CHECK_TRUE(ext == (amark_extension_t *)&ext);

    ext = NULL;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, create(&ext));
    NAOS_CHECK_TRUE(amark_slice_equal(name, amark_extension_get_name(ext)));
    NAOS_CHECK_UINT_EQ(0u, amark_extension_get_kind_count(ext));

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_dialect_create(&dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, ext));
    NAOS_CHECK_TRUE(amark_dialect_find_extension(dialect, name) == ext);
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_dialect_remove_extension(dialect, name));
    NAOS_CHECK_NULL(amark_dialect_find_extension(dialect, name));

    /* 外した後にもう一度作って追加でき、方言の破棄で解放される */
    ext = NULL;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, create(&ext));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, ext));
    NAOS_CHECK_TRUE(amark_dialect_find_extension(dialect, name) == ext);

    amark_dialect_destroy(dialect);
}

NAOS_TEST(tagfilter_create)
{
    test_expect_rule(amark_syntax_tagfilter_create, SLICE(AMARK_SYNTAX_TAGFILTER_NAME));
}

NAOS_TEST(strong_merge_create)
{
    test_expect_rule(amark_syntax_strong_merge_create, SLICE(AMARK_SYNTAX_STRONG_MERGE_NAME));
}

/* CommonMark 方言を作り、tagfilter・strong_merge を指定に応じて足す */
static amark_dialect_t *test_dialect(bool tagfilter, bool strong_merge)
{
    amark_dialect_t *dialect = NULL;
    amark_extension_t *ext = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_dialect_create(&dialect));
    if (tagfilter)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_tagfilter_create(&ext));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, ext));
    }
    if (strong_merge)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_strong_merge_create(&ext));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, ext));
    }

    return dialect;
}

/* dialect で input を解析したダンプ。bytewise なら 1 バイトずつ供給する。test_tree_dump_free で解放する */
static char *test_dump(amark_dialect_t *dialect, const char *input, bool bytewise)
{
    amark_parser_t *parser = NULL;
    amark_node_t *doc = NULL;
    size_t len = strlen(input);
    char *dump;
    size_t i;

    if (!bytewise)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(dialect, input, len, NULL, &doc));
    }
    else
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_create(dialect, NULL, &parser));
        for (i = 0; i < len; i++)
        {
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, input + i, 1));
        }
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_finish(parser, &doc));
        amark_parser_destroy(parser);
    }

    dump = test_tree_dump_create(doc);
    NAOS_REQUIRE_NOT_NULL(dump);
    amark_node_destroy(doc);

    return dump;
}

/* 出力だけの規則を足しても木が変わらないことを確かめる入力 */
static const char *const test_tree_inputs[] = {
    "",
    "plain text\n",
    "<strong> <title> <style> <em>\n",
    "<blockquote>\n  <xmp> is disallowed.  <XMP> is also disallowed.\n</blockquote>\n",
    "<script>\nalert(1)\n</script>\nafter\n",
    "<textarea>\n\n*a*\n</textarea>\n",
    "a <iframe src=\"x\"/> b </noembed> c <noframes >\n",
    "<div>\n<plaintext>\n</div>\n",
    "<!-- <title> -->\n\n<?php <style> ?>\n",
    "`<title>` and <http://a.b/<title>>\n",
    "****foo****\n",
    "**a **b** c**\n",
    "__foo__bar__baz__\n",
    "***a*** **_b_** *__c__*\n",
    "**a *b **c** d* e**\n",
    "> **x**\n> - **y** <title>\n",
    "# **h** <style>\n\n    <script> code\n",
    "[**a**](</title>) ![<b>](x)\n",
};

/* tagfilter、strong_merge、両方を足した方言が CommonMark 方言と同じ木を作る（要件 7.5） */
NAOS_TEST(rules_do_not_change_tree)
{
    amark_dialect_t *plain = test_dialect(false, false);
    amark_dialect_t *dialects[3];
    size_t i;
    size_t d;

    dialects[0] = test_dialect(true, false);
    dialects[1] = test_dialect(false, true);
    dialects[2] = test_dialect(true, true);

    for (i = 0; i < sizeof(test_tree_inputs) / sizeof(test_tree_inputs[0]); i++)
    {
        char *expected = test_dump(plain, test_tree_inputs[i], false);

        for (d = 0; d < sizeof(dialects) / sizeof(dialects[0]); d++)
        {
            char *dump = test_dump(dialects[d], test_tree_inputs[i], false);

            NAOS_CHECK_STR_EQ(expected, dump);
            test_tree_dump_free(dump);

            dump = test_dump(dialects[d], test_tree_inputs[i], true);
            NAOS_CHECK_STR_EQ(expected, dump);
            test_tree_dump_free(dump);
        }

        test_tree_dump_free(expected);
    }

    for (d = 0; d < sizeof(dialects) / sizeof(dialects[0]); d++)
    {
        amark_dialect_destroy(dialects[d]);
    }
    amark_dialect_destroy(plain);
}

/* ---- HTML のフック（syntax_html.c の amark_syntax_html_register） ---- */

/* 方言に足す GFM の規則 */
#define TEST_RULE_TABLE 0x1u
#define TEST_RULE_STRIKETHROUGH 0x2u
#define TEST_RULE_TASK_LIST_ITEM 0x4u
#define TEST_RULE_TAGFILTER 0x8u
#define TEST_RULE_STRONG_MERGE 0x10u
#define TEST_RULE_ALL                                                                             \
    (TEST_RULE_TABLE | TEST_RULE_STRIKETHROUGH | TEST_RULE_TASK_LIST_ITEM | TEST_RULE_TAGFILTER | \
     TEST_RULE_STRONG_MERGE)

/* CommonMark 方言に、rules で指定した GFM の規則を足す */
static amark_dialect_t *test_rule_dialect(unsigned int rules)
{
    amark_dialect_t *dialect = NULL;
    amark_extension_t *ext = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_dialect_create(&dialect));
    if ((rules & TEST_RULE_TABLE) != 0)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_table_create(&ext));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, ext));
    }
    if ((rules & TEST_RULE_STRIKETHROUGH) != 0)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_strikethrough_create(&ext));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, ext));
    }
    if ((rules & TEST_RULE_TASK_LIST_ITEM) != 0)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_task_list_item_create(&ext));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, ext));
    }
    if ((rules & TEST_RULE_TAGFILTER) != 0)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_tagfilter_create(&ext));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, ext));
    }
    if ((rules & TEST_RULE_STRONG_MERGE) != 0)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_strong_merge_create(&ext));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, ext));
    }

    return dialect;
}

/* 既定の設定のレンダラを作り、dialect の規則の HTML のフックを登録する */
static amark_html_renderer_t *test_renderer(const amark_dialect_t *dialect)
{
    amark_html_renderer_t *renderer = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_create(NULL, &renderer));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_html_register(renderer, dialect));

    return renderer;
}

/* renderer で root を描画した結果が expected と等しい */
static void test_expect_html(const amark_html_renderer_t *renderer, const amark_node_t *root, const char *expected)
{
    amark_buffer_t out;

    amark_buffer_init(&out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_render(renderer, root, &out));
    NAOS_REQUIRE_NOT_NULL(out.data);
    NAOS_CHECK_STR_EQ(expected, out.data);
    amark_buffer_deinit(&out);
}

/* dialect の種別名 name の種別のノード */
static amark_node_t *test_kind_node(const amark_dialect_t *dialect, const char *name)
{
    const amark_node_kind_t *kind = amark_dialect_find_kind(dialect, amark_slice_from_cstr(name));
    amark_node_t *node = NULL;

    NAOS_REQUIRE_NOT_NULL(kind);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create_with_kind(kind, &node));

    return node;
}

/* 標準種別 type のノード */
static amark_node_t *test_node(amark_node_type_t type)
{
    amark_node_t *node = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create(type, &node));

    return node;
}

/* 内容 text の TEXT を parent の末尾に追加する */
static void test_append_text(amark_node_t *parent, const char *text)
{
    amark_node_t *node = test_node(AMARK_NODE_TEXT);

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_literal(node, amark_slice_from_cstr(text)));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_append_child(parent, node));
}

/* child を parent の末尾に追加して child を返す */
static amark_node_t *test_append(amark_node_t *parent, amark_node_t *child)
{
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_append_child(parent, child));

    return child;
}

/* table の末尾に行を追加し、texts の各テキストを内容とするセルを揃え alignments で足す */
static amark_node_t *test_append_row(const amark_dialect_t *dialect, amark_node_t *table, const char *const *texts,
                                     const amark_syntax_table_alignment_t *alignments, size_t count)
{
    amark_node_t *row = test_append(table, test_kind_node(dialect, AMARK_SYNTAX_TABLE_ROW_KIND_NAME));
    size_t i;

    for (i = 0; i < count; i++)
    {
        amark_node_t *cell = test_append(row, test_kind_node(dialect, AMARK_SYNTAX_TABLE_CELL_KIND_NAME));

        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_table_cell_set_alignment(cell, alignments[i]));
        if (texts[i][0] != '\0')
        {
            test_append_text(cell, texts[i]);
        }
    }

    return row;
}

/* 文書の下に表を作り、ヘッダ行と data_rows 個のデータ行を足す（4 列、揃えは無し・左・右・中央） */
static amark_node_t *test_build_table(const amark_dialect_t *dialect, size_t data_rows)
{
    static const char *const header[] = {"a", "b", "c", "d"};
    static const char *const data[] = {"1", "", "3", "4"};
    static const amark_syntax_table_alignment_t alignments[] = {
        AMARK_SYNTAX_TABLE_ALIGN_NONE, AMARK_SYNTAX_TABLE_ALIGN_LEFT, AMARK_SYNTAX_TABLE_ALIGN_RIGHT,
        AMARK_SYNTAX_TABLE_ALIGN_CENTER};
    amark_node_t *doc = test_node(AMARK_NODE_DOCUMENT);
    amark_node_t *table = test_append(doc, test_kind_node(dialect, AMARK_SYNTAX_TABLE_KIND_NAME));
    size_t i;

    test_append_row(dialect, table, header, alignments, 4);
    for (i = 0; i < data_rows; i++)
    {
        test_append_row(dialect, table, data, alignments, 4);
    }

    return doc;
}

/* 揃えの 4 種類のヘッダ行とデータ行の表の期待（データ行の 2 列目は空のセル） */
#define TEST_TABLE_HEAD                                                                           \
    "<table>\n<thead>\n<tr>\n<th>a</th>\n<th align=\"left\">b</th>\n<th align=\"right\">c</th>\n" \
    "<th align=\"center\">d</th>\n</tr>\n</thead>\n"
#define TEST_TABLE_ROW \
    "<tr>\n<td>1</td>\n<td align=\"left\"></td>\n<td align=\"right\">3</td>\n<td align=\"center\">4</td>\n</tr>\n"

/* NULL の引数は不正な引数のエラーで、レンダラを変えない */
NAOS_TEST(register_rejects_null)
{
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_ALL);
    amark_html_renderer_t *renderer = NULL;
    amark_node_t *doc = test_build_table(dialect, 1);

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_create(NULL, &renderer));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_syntax_html_register(NULL, dialect));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_syntax_html_register(renderer, NULL));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_syntax_html_register(NULL, NULL));

    /* フックのない拡張種別は自身を出さず子を出す */
    test_expect_html(renderer, doc, "abcd134");

    amark_node_destroy(doc);
    amark_html_renderer_destroy(renderer);
    amark_dialect_destroy(dialect);
}

/* 揃えのある表、データ行が複数の表（要件 8.1、8.3） */
NAOS_TEST(table_with_alignments)
{
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_TABLE);
    amark_html_renderer_t *renderer = test_renderer(dialect);
    amark_node_t *doc = test_build_table(dialect, 1);

    test_expect_html(renderer, doc, TEST_TABLE_HEAD "<tbody>\n" TEST_TABLE_ROW "</tbody>\n</table>\n");
    amark_node_destroy(doc);

    doc = test_build_table(dialect, 2);
    test_expect_html(renderer, doc, TEST_TABLE_HEAD "<tbody>\n" TEST_TABLE_ROW TEST_TABLE_ROW "</tbody>\n</table>\n");

    /* 部分木の描画: 表を起点にしても同じ */
    test_expect_html(renderer, amark_node_get_first_child(doc),
                     TEST_TABLE_HEAD "<tbody>\n" TEST_TABLE_ROW TEST_TABLE_ROW "</tbody>\n</table>\n");
    amark_node_destroy(doc);

    amark_html_renderer_destroy(renderer);
    amark_dialect_destroy(dialect);
}

/* データ行のない表は <tbody> を出さない。行のない表は <table> と </table> だけ（要件 8.2） */
NAOS_TEST(table_without_data_rows_or_rows)
{
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_TABLE);
    amark_html_renderer_t *renderer = test_renderer(dialect);
    amark_node_t *doc = test_build_table(dialect, 0);
    amark_node_t *table;

    test_expect_html(renderer, doc, TEST_TABLE_HEAD "</table>\n");
    amark_node_destroy(doc);

    doc = test_node(AMARK_NODE_DOCUMENT);
    table = test_append(doc, test_kind_node(dialect, AMARK_SYNTAX_TABLE_KIND_NAME));
    test_expect_html(renderer, doc, "<table>\n</table>\n");

    /* セルのない行 */
    test_append(table, test_kind_node(dialect, AMARK_SYNTAX_TABLE_ROW_KIND_NAME));
    test_expect_html(renderer, doc, "<table>\n<thead>\n<tr>\n</tr>\n</thead>\n</table>\n");
    test_append(table, test_kind_node(dialect, AMARK_SYNTAX_TABLE_ROW_KIND_NAME));
    test_expect_html(renderer, doc,
                     "<table>\n<thead>\n<tr>\n</tr>\n</thead>\n<tbody>\n<tr>\n</tr>\n</tbody>\n</table>\n");
    amark_node_destroy(doc);

    amark_html_renderer_destroy(renderer);
    amark_dialect_destroy(dialect);
}

/* 表の前後のブロックとの改行、リスト項目と引用の中の表 */
NAOS_TEST(table_newlines_around_blocks)
{
    static const char *const one[] = {"x"};
    static const amark_syntax_table_alignment_t none[] = {AMARK_SYNTAX_TABLE_ALIGN_NONE};
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_TABLE);
    amark_html_renderer_t *renderer = test_renderer(dialect);
    amark_node_t *doc = test_node(AMARK_NODE_DOCUMENT);
    amark_node_t *list = test_append(doc, test_node(AMARK_NODE_LIST));
    amark_node_t *item = test_append(list, test_node(AMARK_NODE_ITEM));
    amark_node_t *quote = test_append(doc, test_node(AMARK_NODE_BLOCK_QUOTE));
    amark_node_t *table;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_list_tight(list, true));
    table = test_append(item, test_kind_node(dialect, AMARK_SYNTAX_TABLE_KIND_NAME));
    test_append_row(dialect, table, one, none, 1);
    table = test_append(quote, test_kind_node(dialect, AMARK_SYNTAX_TABLE_KIND_NAME));
    test_append_row(dialect, table, one, none, 1);
    test_append_text(test_append(doc, test_node(AMARK_NODE_PARAGRAPH)), "p");

    test_expect_html(renderer, doc,
                     "<ul>\n<li>\n<table>\n<thead>\n<tr>\n<th>x</th>\n</tr>\n</thead>\n</table>\n</li>\n</ul>\n"
                     "<blockquote>\n<table>\n<thead>\n<tr>\n<th>x</th>\n</tr>\n</thead>\n</table>\n</blockquote>\n"
                     "<p>p</p>\n");

    amark_node_destroy(doc);
    amark_html_renderer_destroy(renderer);
    amark_dialect_destroy(dialect);
}

/* セルと取り消し線の中は html-renderer の既定のエスケープと出力（要件 8.4、8.9） */
NAOS_TEST(cell_and_strikethrough_contents_use_default_output)
{
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_TABLE | TEST_RULE_STRIKETHROUGH);
    amark_html_renderer_t *renderer = test_renderer(dialect);
    amark_node_t *doc = test_node(AMARK_NODE_DOCUMENT);
    amark_node_t *table = test_append(doc, test_kind_node(dialect, AMARK_SYNTAX_TABLE_KIND_NAME));
    amark_node_t *row = test_append(table, test_kind_node(dialect, AMARK_SYNTAX_TABLE_ROW_KIND_NAME));
    amark_node_t *cell = test_append(row, test_kind_node(dialect, AMARK_SYNTAX_TABLE_CELL_KIND_NAME));
    amark_node_t *code = test_node(AMARK_NODE_CODE);
    amark_node_t *strike;
    amark_node_t *link;

    test_append_text(cell, "a<b & \"c\" ");
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_literal(code, SLICE("x|<y>")));
    test_append(cell, code);
    strike = test_append(cell, test_kind_node(dialect, AMARK_SYNTAX_STRIKETHROUGH_KIND_NAME));
    test_append_text(test_append(strike, test_node(AMARK_NODE_EMPHASIS)), "e&");
    link = test_append(strike, test_node(AMARK_NODE_LINK));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_url(link, SLICE("javascript:x")));
    test_append_text(link, "l");

    test_expect_html(renderer, doc,
                     "<table>\n<thead>\n<tr>\n<th>a&lt;b &amp; &quot;c&quot; <code>x|&lt;y&gt;</code>"
                     "<del><em>e&amp;</em><a href=\"\">l</a></del></th>\n</tr>\n</thead>\n</table>\n");

    amark_node_destroy(doc);
    amark_html_renderer_destroy(renderer);
    amark_dialect_destroy(dialect);
}

/* 取り消し線は <del> と </del> で囲む（要件 8.4） */
NAOS_TEST(strikethrough_html)
{
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_STRIKETHROUGH);
    amark_html_renderer_t *renderer = test_renderer(dialect);
    amark_node_t *doc = test_node(AMARK_NODE_DOCUMENT);
    amark_node_t *paragraph = test_append(doc, test_node(AMARK_NODE_PARAGRAPH));
    amark_node_t *strike;

    test_append_text(paragraph, "a ");
    strike = test_append(paragraph, test_kind_node(dialect, AMARK_SYNTAX_STRIKETHROUGH_KIND_NAME));
    test_append_text(strike, "b");
    test_append(paragraph, test_kind_node(dialect, AMARK_SYNTAX_STRIKETHROUGH_KIND_NAME));
    strike = test_append(strike, test_kind_node(dialect, AMARK_SYNTAX_STRIKETHROUGH_KIND_NAME));
    test_append_text(strike, "c");

    test_expect_html(renderer, doc, "<p>a <del>b<del>c</del></del><del></del></p>\n");

    amark_node_destroy(doc);
    amark_html_renderer_destroy(renderer);
    amark_dialect_destroy(dialect);
}

/* 文書の下にリストを作り、states の各状態（'o' 未チェック、'x' チェック済み、'-' タスクでない）の項目を足す */
static amark_node_t *test_build_task_list(const amark_dialect_t *dialect, const char *states, bool tight)
{
    const amark_node_kind_t *marker_kind =
        amark_dialect_find_kind(dialect, SLICE(AMARK_SYNTAX_TASK_LIST_MARKER_KIND_NAME));
    amark_node_t *doc = test_node(AMARK_NODE_DOCUMENT);
    amark_node_t *list = test_append(doc, test_node(AMARK_NODE_LIST));
    size_t i;

    NAOS_REQUIRE_NOT_NULL(marker_kind);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_list_tight(list, tight));
    for (i = 0; states[i] != '\0'; i++)
    {
        amark_node_t *item = test_append(list, test_node(AMARK_NODE_ITEM));
        amark_node_t *paragraph = test_append(item, test_node(AMARK_NODE_PARAGRAPH));

        test_append_text(paragraph, "t");
        if (states[i] != '-')
        {
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_task_list_item_set_state(item, marker_kind,
                                                                                (states[i] == 'x')
                                                                                    ? AMARK_SYNTAX_TASK_CHECKED
                                                                                    : AMARK_SYNTAX_TASK_UNCHECKED));
        }
    }

    return doc;
}

/* tight と loose のリストのチェックボックス（要件 8.5、8.6。仕様の解釈の記録: チェックボックスの HTML、loose なリスト）
 */
NAOS_TEST(task_list_marker_html)
{
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_TASK_LIST_ITEM);
    amark_html_renderer_t *renderer = test_renderer(dialect);
    amark_node_t *doc = test_build_task_list(dialect, "ox-", true);

    test_expect_html(renderer, doc,
                     "<ul>\n<li><input disabled=\"\" type=\"checkbox\"> t</li>\n"
                     "<li><input checked=\"\" disabled=\"\" type=\"checkbox\"> t</li>\n<li>t</li>\n</ul>\n");
    amark_node_destroy(doc);

    doc = test_build_task_list(dialect, "ox-", false);
    test_expect_html(renderer, doc,
                     "<ul>\n<li>\n<p><input disabled=\"\" type=\"checkbox\"> t</p>\n</li>\n"
                     "<li>\n<p><input checked=\"\" disabled=\"\" type=\"checkbox\"> t</p>\n</li>\n"
                     "<li>\n<p>t</p>\n</li>\n</ul>\n");
    amark_node_destroy(doc);

    amark_html_renderer_destroy(renderer);
    amark_dialect_destroy(dialect);
}

/* 利用者のフック: 種別ごとに固定の文字列を書く */
static amark_error_t test_user_hook(amark_html_context_t *ctx, const amark_node_t *node, amark_node_iter_event_t event,
                                    void *user_data)
{
    (void)node;

    return amark_html_context_write(
        ctx, amark_slice_from_cstr((event == AMARK_NODE_ITER_ENTER) ? (const char *)user_data : "]"));
}

/* 登録の後に利用者が同じ種別のフックを上書き・解除できる（要件 8.10） */
NAOS_TEST(user_can_override_hooks)
{
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_ALL);
    amark_html_renderer_t *renderer = test_renderer(dialect);
    amark_node_t *doc = test_node(AMARK_NODE_DOCUMENT);
    amark_node_t *paragraph = test_append(doc, test_node(AMARK_NODE_PARAGRAPH));
    amark_node_t *strike = test_append(paragraph, test_kind_node(dialect, AMARK_SYNTAX_STRIKETHROUGH_KIND_NAME));
    const amark_node_kind_t *strike_kind =
        amark_dialect_find_kind(dialect, SLICE(AMARK_SYNTAX_STRIKETHROUGH_KIND_NAME));
    const amark_node_kind_t *cell_kind = amark_dialect_find_kind(dialect, SLICE(AMARK_SYNTAX_TABLE_CELL_KIND_NAME));
    amark_node_t *table_doc = test_build_table(dialect, 0);
    static char strike_text[] = "[s:";
    static char cell_text[] = "[c:";

    test_append_text(strike, "x");
    test_expect_html(renderer, doc, "<p><del>x</del></p>\n");

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_set_hook(renderer, strike_kind, test_user_hook, strike_text));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_set_hook(renderer, cell_kind, test_user_hook, cell_text));
    test_expect_html(renderer, doc, "<p>[s:x]</p>\n");
    test_expect_html(renderer, table_doc, "<table>\n<thead>\n<tr>\n[c:a][c:b][c:c][c:d]</tr>\n</thead>\n</table>\n");

    /* 解除すると、フックのない拡張種別として子だけを出す */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_set_hook(renderer, strike_kind, NULL, NULL));
    test_expect_html(renderer, doc, "<p>x</p>\n");

    /* 登録し直すと規則の出力に戻る */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_html_register(renderer, dialect));
    test_expect_html(renderer, doc, "<p><del>x</del></p>\n");
    test_expect_html(renderer, table_doc, TEST_TABLE_HEAD "</table>\n");

    amark_node_destroy(table_doc);
    amark_node_destroy(doc);
    amark_html_renderer_destroy(renderer);
    amark_dialect_destroy(dialect);
}

/* 方言に入っていない規則のフックは登録しない（要件 1.6） */
NAOS_TEST(register_only_rules_in_dialect)
{
    amark_dialect_t *full = test_rule_dialect(TEST_RULE_ALL);
    amark_dialect_t *without_table = test_rule_dialect(TEST_RULE_STRIKETHROUGH | TEST_RULE_TASK_LIST_ITEM);
    amark_dialect_t *plain = test_rule_dialect(0);
    amark_html_renderer_t *renderer = test_renderer(without_table);
    amark_html_renderer_t *plain_renderer = test_renderer(plain);
    /* 表のノードは表を含む方言の種別で作る（描画するレンダラには表のフックがない） */
    amark_node_t *table_doc = test_build_table(full, 1);
    amark_node_t *strike_doc = test_node(AMARK_NODE_DOCUMENT);
    amark_node_t *paragraph = test_append(strike_doc, test_node(AMARK_NODE_PARAGRAPH));
    amark_node_t *strike = test_append(paragraph, test_kind_node(without_table, AMARK_SYNTAX_STRIKETHROUGH_KIND_NAME));
    amark_node_t *task_doc = test_build_task_list(without_table, "x", true);

    test_append_text(strike, "s");
    test_expect_html(renderer, table_doc, "abcd134");
    test_expect_html(renderer, strike_doc, "<p><del>s</del></p>\n");
    test_expect_html(renderer, task_doc,
                     "<ul>\n<li><input checked=\"\" disabled=\"\" type=\"checkbox\"> t</li>\n</ul>\n");

    /* 規則のない方言の登録は成功し、何も登録しない */
    test_expect_html(plain_renderer, table_doc, "abcd134");
    test_expect_html(plain_renderer, strike_doc, "<p>s</p>\n");
    test_expect_html(plain_renderer, task_doc, "<ul>\n<li>t</li>\n</ul>\n");

    amark_node_destroy(task_doc);
    amark_node_destroy(strike_doc);
    amark_node_destroy(table_doc);
    amark_html_renderer_destroy(plain_renderer);
    amark_html_renderer_destroy(renderer);
    amark_dialect_destroy(plain);
    amark_dialect_destroy(without_table);
    amark_dialect_destroy(full);
}

/* 確保の失敗は確保の失敗のエラーで、漏れがなく、登録し直せる */
NAOS_TEST(register_reports_no_memory)
{
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_ALL);
    amark_node_t *doc = test_build_table(dialect, 1);
    size_t successes;
    amark_error_t err = AMARK_ERROR_NO_MEMORY;

    for (successes = 0; err != AMARK_OK; successes++)
    {
        amark_html_renderer_t *renderer = NULL;

        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_create(NULL, &renderer));
        test_allocator_fail_after(successes);
        err = amark_syntax_html_register(renderer, dialect);
        test_allocator_never_fail();
        NAOS_REQUIRE_TRUE((err == AMARK_OK) || (err == AMARK_ERROR_NO_MEMORY));
        if (err != AMARK_OK)
        {
            /* 同じレンダラに登録し直せる */
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_html_register(renderer, dialect));
        }
        test_expect_html(renderer, doc, TEST_TABLE_HEAD "<tbody>\n" TEST_TABLE_ROW "</tbody>\n</table>\n");
        amark_html_renderer_destroy(renderer);
        NAOS_REQUIRE_TRUE(successes < 100u);
    }
    /* 少なくとも 1 回は確保の失敗を経た */
    NAOS_CHECK_TRUE(successes > 1u);

    amark_node_destroy(doc);
    amark_dialect_destroy(dialect);
}

/* 1 つのレンダラを複数の木の描画に続けて使っても出力が同じ（フックは描画ごとの状態を持たない） */
NAOS_TEST(hooks_have_no_render_state)
{
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_ALL);
    amark_html_renderer_t *renderer = test_renderer(dialect);
    amark_node_t *with_rows = test_build_table(dialect, 2);
    amark_node_t *without_rows = test_build_table(dialect, 0);
    size_t i;

    for (i = 0; i < 3; i++)
    {
        test_expect_html(renderer, with_rows,
                         TEST_TABLE_HEAD "<tbody>\n" TEST_TABLE_ROW TEST_TABLE_ROW "</tbody>\n</table>\n");
        test_expect_html(renderer, without_rows, TEST_TABLE_HEAD "</table>\n");
    }

    amark_node_destroy(without_rows);
    amark_node_destroy(with_rows);
    amark_html_renderer_destroy(renderer);
    amark_dialect_destroy(dialect);
}

/* ---- tagfilter と strong_merge のフック ---- */

/* 入力と、規則を足した方言で解析し生 HTML を許可して描画した期待 HTML */
typedef struct test_html_case
{
    const char *markdown;
    const char *html;
} test_html_case_t;

/* dialect で markdown を解析した木。amark_node_destroy で解放する */
static amark_node_t *test_parse(amark_dialect_t *dialect, const char *markdown)
{
    amark_node_t *doc = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(dialect, markdown, strlen(markdown), NULL, &doc));

    return doc;
}

/* 生 HTML を許可するかを指定してレンダラを作り、dialect の規則の HTML のフックを登録する */
static amark_html_renderer_t *test_renderer_raw(const amark_dialect_t *dialect, bool allow_raw_html)
{
    amark_html_renderer_t *renderer = NULL;
    amark_html_options_t opts;

    amark_html_options_init(&opts);
    opts.allow_raw_html = allow_raw_html;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_create(&opts, &renderer));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_html_register(renderer, dialect));

    return renderer;
}

/* renderer で root を描画した結果が、フックを使わない同じ設定の描画（既定の出力）と等しい */
static void test_expect_default(const amark_html_renderer_t *renderer, const amark_node_t *root, bool allow_raw_html)
{
    amark_html_options_t opts;
    amark_buffer_t expected;

    amark_html_options_init(&opts);
    opts.allow_raw_html = allow_raw_html;
    amark_buffer_init(&expected);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_render(root, &opts, &expected));
    NAOS_REQUIRE_NOT_NULL(expected.data);
    test_expect_html(renderer, root, expected.data);
    amark_buffer_deinit(&expected);
}

/*
 * rules の方言で cases を解析し、生 HTML を許可して描画すると期待 HTML になる。生 HTML を許可しない設定では、
 * safe_is_default なら既定の出力と等しく、そうでなければ期待 HTML と等しい（生 HTML を含まない入力）
 */
static void test_expect_cases(unsigned int rules, const test_html_case_t *cases, size_t count, bool safe_is_default)
{
    amark_dialect_t *dialect = test_rule_dialect(rules);
    amark_html_renderer_t *raw = test_renderer_raw(dialect, true);
    amark_html_renderer_t *safe = test_renderer_raw(dialect, false);
    size_t i;

    for (i = 0; i < count; i++)
    {
        amark_node_t *doc = test_parse(dialect, cases[i].markdown);

        NAOS_TRACE_PUSH("case %u", (unsigned int)i);
        test_expect_html(raw, doc, cases[i].html);
        if (safe_is_default)
        {
            test_expect_default(safe, doc, false);
        }
        else
        {
            test_expect_html(safe, doc, cases[i].html);
        }
        NAOS_TRACE_POP();
        amark_node_destroy(doc);
    }

    amark_html_renderer_destroy(safe);
    amark_html_renderer_destroy(raw);
    amark_dialect_destroy(dialect);
}

/* tagfilter の対象のタグの先頭の '<' だけを置き換える（要件 7.1、7.3、7.4。仕様の解釈の記録: tagfilter のタグ） */
static const test_html_case_t test_tagfilter_cases[] = {
    /* GFM 仕様の tagfilter の例 */
    {"<strong> <title> <style> <em>\n\n<blockquote>\n  <xmp> is disallowed.  <XMP> is also disallowed.\n"
     "</blockquote>\n",
     "<p><strong> &lt;title> &lt;style> <em></p>\n<blockquote>\n  &lt;xmp> is disallowed.  &lt;XMP> is also "
     "disallowed.\n</blockquote>\n"},
    /* 閉じタグ、自己終了、大文字、名前の後の空白 */
    {"x <TITLE/> y </style > z <NoScript>\n", "<p>x &lt;TITLE/> y &lt;/style > z <NoScript></p>\n"},
    /* インラインの生 HTML は先頭だけを照合する（属性値の中の '<' は変えない） */
    {"a <a title=\"<script>\"> b\n", "<p>a <a title=\"<script>\"> b</p>\n"},
    /* HTML ブロックは中のすべての '<' を照合する（コメントの中も） */
    {"<!-- <script> -->\n", "<!-- &lt;script> -->\n"},
    {"<div>\n<plaintext></div>\n", "<div>\n&lt;plaintext></div>\n"},
    /* 入力の最後の、末尾の改行のない `<iframe`（HTML ブロックの literal は改行で終わるので照合される） */
    {"<iframe", "&lt;iframe\n"},
    /* 対象外のタグと、名前が続く・途中で終わるタグは変えない */
    {"<strong> <titlex> <em> <noembe>\n", "<p><strong> <titlex> <em> <noembe></p>\n"},
    /* 生 HTML でない内容（テキスト、コードスパン、コードブロック）は既定のエスケープのまま */
    {"\\<title> `<style>`\n\n    <script>\n", "<p>&lt;title&gt; <code>&lt;style&gt;</code></p>\n"
                                              "<pre><code>&lt;script&gt;\n</code></pre>\n"},
    /* HTML ブロックの前後の改行は既定と同じ */
    {"para\n<script>\n</script>\nnext\n", "<p>para</p>\n&lt;script>\n&lt;/script>\n<p>next</p>\n"},
    {"- <script>\n  x\n\n  after\n", "<ul>\n<li>\n&lt;script>\nx\n\nafter\n</li>\n</ul>\n"},
    {"> <XMP a=\"<style>\">\npara\n", "<blockquote>\n&lt;XMP a=\"&lt;style>\">\n</blockquote>\n<p>para</p>\n"},
};

NAOS_TEST(tagfilter_html)
{
    test_expect_cases(TEST_RULE_TAGFILTER, test_tagfilter_cases,
                      sizeof(test_tagfilter_cases) / sizeof(test_tagfilter_cases[0]), true);
}

/* 親が strong である strong のタグを出さない（要件 8.7。仕様の解釈の記録: 入れ子の strong） */
static const test_html_case_t test_strong_merge_cases[] = {
    {"****foo****\n", "<p><strong>foo</strong></p>\n"},
    {"**a **b** c**\n", "<p><strong>a b c</strong></p>\n"},
    {"__foo__bar__baz__\n", "<p><strong>foo__bar__baz</strong></p>\n"},
    /* 間に em があればタグを出す */
    {"**a *b **c** d* e**\n", "<p><strong>a <em>b <strong>c</strong> d</em> e</strong></p>\n"},
    {"***a*** **_b_** *__c__*\n",
     "<p><em><strong>a</strong></em> <strong><em>b</em></strong> <em><strong>c</strong></em></p>\n"},
    {"*****a*****\n", "<p><em><strong>a</strong></em></p>\n"},
    /* strong の中のリンクの中の strong は親が strong でないのでタグを出す */
    {"**a [**b**](u) c**\n", "<p><strong>a <a href=\"u\"><strong>b</strong></a> c</strong></p>\n"},
};

NAOS_TEST(strong_merge_html)
{
    test_expect_cases(TEST_RULE_STRONG_MERGE, test_strong_merge_cases,
                      sizeof(test_strong_merge_cases) / sizeof(test_strong_merge_cases[0]), false);
}

/* 手組みの木: 親が strong の strong はタグを出さず、子は既定の出力のまま（要件 8.7） */
NAOS_TEST(strong_merge_built_tree)
{
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_STRONG_MERGE);
    amark_html_renderer_t *renderer = test_renderer(dialect);
    amark_node_t *doc = test_node(AMARK_NODE_DOCUMENT);
    amark_node_t *paragraph = test_append(doc, test_node(AMARK_NODE_PARAGRAPH));
    amark_node_t *outer = test_append(paragraph, test_node(AMARK_NODE_STRONG));
    amark_node_t *middle = test_append(outer, test_node(AMARK_NODE_STRONG));
    amark_node_t *inner = test_append(middle, test_node(AMARK_NODE_STRONG));

    test_append_text(inner, "<&>");
    test_expect_html(renderer, doc, "<p><strong>&lt;&amp;&gt;</strong></p>\n");

    /* 部分木の根の strong は親を見て決める（親が strong ならタグを出さない） */
    test_expect_html(renderer, inner, "&lt;&amp;&gt;");
    test_expect_html(renderer, outer, "<strong>&lt;&amp;&gt;</strong>");

    amark_node_destroy(doc);
    amark_html_renderer_destroy(renderer);
    amark_dialect_destroy(dialect);
}

/* どちらの規則も含まない方言では既定の出力と同じ（要件 7.4、8.8） */
NAOS_TEST(output_rules_absent_use_default)
{
    amark_dialect_t *plain = test_rule_dialect(TEST_RULE_TABLE | TEST_RULE_STRIKETHROUGH | TEST_RULE_TASK_LIST_ITEM);
    amark_dialect_t *all = test_rule_dialect(TEST_RULE_ALL);
    amark_html_renderer_t *raw = test_renderer_raw(plain, true);
    amark_html_renderer_t *safe = test_renderer_raw(plain, false);
    amark_html_renderer_t *all_safe = test_renderer_raw(all, false);
    size_t i;

    for (i = 0; i < sizeof(test_tagfilter_cases) / sizeof(test_tagfilter_cases[0]); i++)
    {
        amark_node_t *doc = test_parse(plain, test_tagfilter_cases[i].markdown);

        test_expect_default(raw, doc, true);
        test_expect_default(safe, doc, false);
        test_expect_default(all_safe, doc, false);
        amark_node_destroy(doc);
    }
    for (i = 0; i < sizeof(test_strong_merge_cases) / sizeof(test_strong_merge_cases[0]); i++)
    {
        amark_node_t *doc = test_parse(plain, test_strong_merge_cases[i].markdown);

        test_expect_default(raw, doc, true);
        test_expect_default(safe, doc, false);
        amark_node_destroy(doc);
    }

    amark_html_renderer_destroy(all_safe);
    amark_html_renderer_destroy(safe);
    amark_html_renderer_destroy(raw);
    amark_dialect_destroy(all);
    amark_dialect_destroy(plain);
}

/* 登録の後に利用者が STRONG、HTML_INLINE、HTML_BLOCK のフックを上書きでき、解除すると既定の出力に戻る（要件 8.10） */
NAOS_TEST(user_can_override_standard_hooks)
{
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_TAGFILTER | TEST_RULE_STRONG_MERGE);
    amark_html_renderer_t *renderer = test_renderer_raw(dialect, true);
    amark_node_t *doc = test_parse(dialect, "****a**** <title>\n\n<style>\n");
    static char strong_text[] = "[s:";
    static char inline_text[] = "[i:";

    test_expect_html(renderer, doc, "<p><strong>a</strong> &lt;title></p>\n&lt;style>\n");

    NAOS_REQUIRE_INT_EQ(AMARK_OK,
                        amark_html_renderer_set_hook(renderer, amark_node_kind_get_standard(AMARK_NODE_STRONG),
                                                     test_user_hook, strong_text));
    NAOS_REQUIRE_INT_EQ(AMARK_OK,
                        amark_html_renderer_set_hook(renderer, amark_node_kind_get_standard(AMARK_NODE_HTML_INLINE),
                                                     test_user_hook, inline_text));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_set_hook(
                                      renderer, amark_node_kind_get_standard(AMARK_NODE_HTML_BLOCK), NULL, NULL));
    test_expect_html(renderer, doc, "<p>[s:[s:a]] [i:</p>\n<style>\n");

    amark_node_destroy(doc);
    amark_html_renderer_destroy(renderer);
    amark_dialect_destroy(dialect);
}

/* 出力先の内容。何も書かれていなければ空文字列 */
static const char *test_buffer_text(const amark_buffer_t *buffer)
{
    return (buffer->data != NULL) ? buffer->data : "";
}

/*
 * GFM 仕様の例のうち拡張でない例で、strong_merge によって出力が変わる例は、CommonMark 方言に strong_merge を足した
 * 方言の出力が期待 HTML と一致する（要件 8.7）
 */
NAOS_TEST(strong_merge_spec_examples)
{
    test_spec_examples_item_t *examples = NULL;
    size_t count = 0;
    size_t changed = 0;
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_STRONG_MERGE);
    amark_html_renderer_t *renderer = NULL;
    amark_html_options_t opts;
    size_t i;

    NAOS_REQUIRE_INT_EQ(0, test_spec_examples_load(AMARK_GFM_SPEC_PATH, &examples, &count));
    amark_html_options_init(&opts);
    opts.allow_raw_html = true;
    opts.allow_dangerous_urls = true;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_create(&opts, &renderer));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_html_register(renderer, dialect));

    for (i = 0; i < count; i++)
    {
        amark_node_t *doc = NULL;
        amark_buffer_t merged;
        amark_buffer_t plain;

        if (examples[i].info[0] != '\0')
        {
            continue;
        }

        NAOS_REQUIRE_INT_EQ(AMARK_OK,
                            amark_parser_parse(dialect, examples[i].markdown, examples[i].markdown_len, NULL, &doc));
        amark_buffer_init(&merged);
        amark_buffer_init(&plain);
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_render(renderer, doc, &merged));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_render(doc, &opts, &plain));
        /* 空の出力では data が NULL のままでありうるので空文字列として比べる */
        if (strcmp(test_buffer_text(&merged), test_buffer_text(&plain)) != 0)
        {
            changed++;
            NAOS_NOTE("example %d", examples[i].number);
            NAOS_CHECK_STR_EQ(examples[i].html, test_buffer_text(&merged));
        }
        amark_buffer_deinit(&plain);
        amark_buffer_deinit(&merged);
        amark_node_destroy(doc);
    }

    /* strong_merge で出力が変わるのは 9 例（398、426、434、435、436、473、474、475、477） */
    NAOS_CHECK_UINT_EQ(9u, changed);

    amark_html_renderer_destroy(renderer);
    amark_dialect_destroy(dialect);
    test_spec_examples_free(examples, count);
}

/* 例が対象の拡張の例なら、その例に要る規則（TEST_RULE_*）を返す。対象外なら 0 */
static unsigned int test_example_rules(const test_spec_examples_item_t *example)
{
    if (strcmp(example->info, "table") == 0)
    {
        return TEST_RULE_TABLE;
    }
    if (strcmp(example->info, "strikethrough") == 0)
    {
        return TEST_RULE_STRIKETHROUGH;
    }
    if (strcmp(example->section, "Task list items (extension)") == 0)
    {
        return TEST_RULE_TASK_LIST_ITEM;
    }
    if (strcmp(example->info, "tagfilter") == 0)
    {
        return TEST_RULE_TAGFILTER;
    }

    return 0;
}

/* 例に要る規則の集計の位置（table、strikethrough、task list items、tagfilter の順） */
static size_t test_rule_index(unsigned int rules)
{
    switch (rules)
    {
    case TEST_RULE_TABLE:
        return 0;
    case TEST_RULE_STRIKETHROUGH:
        return 1;
    case TEST_RULE_TASK_LIST_ITEM:
        return 2;
    default:
        return 3;
    }
}

/*
 * GFM 仕様の table の 8 例、strikethrough の 2 例、task list items の 2 例、tagfilter の 1 例を、CommonMark
 * 方言にその規則を足した方言で解析し、生 HTML と危険な URL を許可した設定で描画すると期待 HTML と一致する
 */
NAOS_TEST(spec_examples_render)
{
    test_spec_examples_item_t *examples = NULL;
    size_t count = 0;
    size_t counts[4] = {0, 0, 0, 0};
    amark_html_options_t opts;
    size_t i;

    NAOS_REQUIRE_INT_EQ(0, test_spec_examples_load(AMARK_GFM_SPEC_PATH, &examples, &count));
    amark_html_options_init(&opts);
    opts.allow_raw_html = true;
    opts.allow_dangerous_urls = true;

    for (i = 0; i < count; i++)
    {
        unsigned int rules = test_example_rules(&examples[i]);
        amark_dialect_t *dialect;
        amark_html_renderer_t *renderer = NULL;
        amark_node_t *doc = NULL;
        amark_buffer_t out;

        if (rules == 0)
        {
            continue;
        }
        counts[test_rule_index(rules)]++;

        dialect = test_rule_dialect(rules);
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_create(&opts, &renderer));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_html_register(renderer, dialect));
        NAOS_REQUIRE_INT_EQ(AMARK_OK,
                            amark_parser_parse(dialect, examples[i].markdown, examples[i].markdown_len, NULL, &doc));
        amark_buffer_init(&out);
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_render(renderer, doc, &out));
        NAOS_REQUIRE_NOT_NULL(out.data);
        if (strcmp(examples[i].html, out.data) != 0)
        {
            NAOS_NOTE("example %d", examples[i].number);
        }
        NAOS_CHECK_STR_EQ(examples[i].html, out.data);
        amark_buffer_deinit(&out);
        amark_node_destroy(doc);
        amark_html_renderer_destroy(renderer);
        amark_dialect_destroy(dialect);
    }

    NAOS_CHECK_UINT_EQ(8u, counts[0]);
    NAOS_CHECK_UINT_EQ(2u, counts[1]);
    NAOS_CHECK_UINT_EQ(2u, counts[2]);
    NAOS_CHECK_UINT_EQ(1u, counts[3]);

    test_spec_examples_free(examples, count);
}

/* clang-format off */
NAOS_SUITE(syntax_tagfilter_match,
    NAOS_SET_SETUP(install_allocator),
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(match_all_names_open_close_and_self_closing),
    NAOS_ADD_TEST(match_is_case_insensitive),
    NAOS_ADD_TEST(match_whitespace_after_name),
    NAOS_ADD_TEST(no_match_other_names),
    NAOS_ADD_TEST(no_match_malformed_tags),
    NAOS_ADD_TEST(no_match_when_content_ends_after_name),
    NAOS_ADD_TEST(match_at_offsets)
)

NAOS_SUITE(syntax_output_rule,
    NAOS_SET_SETUP(install_allocator),
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(tagfilter_create),
    NAOS_ADD_TEST(strong_merge_create),
    NAOS_ADD_TEST(rules_do_not_change_tree)
)

NAOS_SUITE(syntax_gfm_html,
    NAOS_SET_SETUP(install_allocator),
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(register_rejects_null),
    NAOS_ADD_TEST(table_with_alignments),
    NAOS_ADD_TEST(table_without_data_rows_or_rows),
    NAOS_ADD_TEST(table_newlines_around_blocks),
    NAOS_ADD_TEST(cell_and_strikethrough_contents_use_default_output),
    NAOS_ADD_TEST(strikethrough_html),
    NAOS_ADD_TEST(task_list_marker_html),
    NAOS_ADD_TEST(user_can_override_hooks),
    NAOS_ADD_TEST(register_only_rules_in_dialect),
    NAOS_ADD_TEST(register_reports_no_memory),
    NAOS_ADD_TEST(hooks_have_no_render_state),
    NAOS_ADD_TEST(tagfilter_html),
    NAOS_ADD_TEST(strong_merge_html),
    NAOS_ADD_TEST(strong_merge_built_tree),
    NAOS_ADD_TEST(output_rules_absent_use_default),
    NAOS_ADD_TEST(user_can_override_standard_hooks),
    NAOS_ADD_TEST(strong_merge_spec_examples),
    NAOS_ADD_TEST(spec_examples_render)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(syntax_tagfilter_match),
    NAOS_ADD_SUITE(syntax_output_rule),
    NAOS_ADD_SUITE(syntax_gfm_html)
)
/* clang-format on */
