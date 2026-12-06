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
 * HTML のフック（表、取り消し線、マーカー、tagfilter、strong_merge）のテストは出力の結び付けのタスクが追記する。
 */
#include "syntax/syntax_internal.h"

#include <amark/cmark.h>
#include <amark/dialect.h>
#include <amark/error.h>
#include <amark/extension.h>
#include <amark/memory.h>
#include <amark/node.h>
#include <amark/parser.h>
#include <amark/slice.h>
#include <amark/syntax.h>

#include <naos/naos.h>

#include "support/test_allocator.h"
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
    size_t total = strlen(prefix) + strlen(name) + strlen(suffix);

    NAOS_REQUIRE_TRUE(total < TEST_TAG_BUFFER_SIZE);
    strcpy(buffer, prefix);
    strcat(buffer, name);
    strcat(buffer, suffix);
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

NAOS_MAIN(
    NAOS_ADD_SUITE(syntax_tagfilter_match),
    NAOS_ADD_SUITE(syntax_output_rule)
)
/* clang-format on */
