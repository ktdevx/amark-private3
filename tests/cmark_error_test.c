/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * CommonMark の失敗注入のテスト。17 の規則の生成関数、方言プリセットの生成、全構文を含む代表的な文書の解析
 * （一括と断片の供給）、HTML への簡易変換について、確保の n 回目の失敗を n = 0 から成功するまで順に注入する。
 * 各回で、確保失敗のエラー（AMARK_ERROR_NO_MEMORY）を返して出力先が呼び出し前のまま変わらず、確保したものを
 * 残さないか、成功して失敗を注入しない場合と同じ結果になることと、後片付けの後に生存ブロックが残らないことを
 * 確かめる（11.1〜11.3）。
 */
#include <amark/buffer.h>
#include <amark/cmark.h>
#include <amark/cmark_html.h>
#include <amark/dialect.h>
#include <amark/error.h>
#include <amark/extension.h>
#include <amark/html.h>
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
#include <stdio.h>
#include <string.h>

/*
 * 規則の生成関数を呼ぶだけのファイル内の関数。動的構成の MSVC では dllimport の関数のアドレスが定数でないため
 * （C4232）、静的な表には公開関数ではなくこれらのアドレスを置く
 */
static amark_error_t test_rule_atx_heading_create(amark_extension_t **ext)
{
    return amark_syntax_atx_heading_create(ext);
}

static amark_error_t test_rule_autolink_create(amark_extension_t **ext)
{
    return amark_syntax_autolink_create(ext);
}

static amark_error_t test_rule_backslash_escape_create(amark_extension_t **ext)
{
    return amark_syntax_backslash_escape_create(ext);
}

static amark_error_t test_rule_block_quote_create(amark_extension_t **ext)
{
    return amark_syntax_block_quote_create(ext);
}

static amark_error_t test_rule_code_span_create(amark_extension_t **ext)
{
    return amark_syntax_code_span_create(ext);
}

static amark_error_t test_rule_emphasis_create(amark_extension_t **ext)
{
    return amark_syntax_emphasis_create(ext);
}

static amark_error_t test_rule_entity_create(amark_extension_t **ext)
{
    return amark_syntax_entity_create(ext);
}

static amark_error_t test_rule_fenced_code_create(amark_extension_t **ext)
{
    return amark_syntax_fenced_code_create(ext);
}

static amark_error_t test_rule_html_block_create(amark_extension_t **ext)
{
    return amark_syntax_html_block_create(ext);
}

static amark_error_t test_rule_html_inline_create(amark_extension_t **ext)
{
    return amark_syntax_html_inline_create(ext);
}

static amark_error_t test_rule_indented_code_create(amark_extension_t **ext)
{
    return amark_syntax_indented_code_create(ext);
}

static amark_error_t test_rule_line_break_create(amark_extension_t **ext)
{
    return amark_syntax_line_break_create(ext);
}

static amark_error_t test_rule_link_create(amark_extension_t **ext)
{
    return amark_syntax_link_create(ext);
}

static amark_error_t test_rule_link_reference_definition_create(amark_extension_t **ext)
{
    return amark_syntax_link_reference_definition_create(ext);
}

static amark_error_t test_rule_list_create(amark_extension_t **ext)
{
    return amark_syntax_list_create(ext);
}

static amark_error_t test_rule_setext_heading_create(amark_extension_t **ext)
{
    return amark_syntax_setext_heading_create(ext);
}

static amark_error_t test_rule_thematic_break_create(amark_extension_t **ext)
{
    return amark_syntax_thematic_break_create(ext);
}

/* 文字列リテラル（NUL を含んでよい）とその長さ */
#define LIT(s) (s), (sizeof(s) - 1)

/* 注入の回数の上限（終わらない注入を検出する） */
#define TEST_ROUND_LIMIT 200000u

/* 断片の供給での 1 断片のバイト数（行の途中で区切られる） */
#define TEST_FEED_PIECE 7u

/* 規則の生成関数 */
typedef amark_error_t (*test_rule_create_fn_t)(amark_extension_t **ext);

typedef struct test_rule
{
    test_rule_create_fn_t create;
    const char *name;
} test_rule_t;

/* 17 の規則（規則の表の順） */
static const test_rule_t test_rules[] = {
    {test_rule_thematic_break_create, AMARK_SYNTAX_THEMATIC_BREAK_NAME},
    {test_rule_atx_heading_create, AMARK_SYNTAX_ATX_HEADING_NAME},
    {test_rule_setext_heading_create, AMARK_SYNTAX_SETEXT_HEADING_NAME},
    {test_rule_indented_code_create, AMARK_SYNTAX_INDENTED_CODE_NAME},
    {test_rule_fenced_code_create, AMARK_SYNTAX_FENCED_CODE_NAME},
    {test_rule_html_block_create, AMARK_SYNTAX_HTML_BLOCK_NAME},
    {test_rule_link_reference_definition_create, AMARK_SYNTAX_LINK_REFERENCE_DEFINITION_NAME},
    {test_rule_block_quote_create, AMARK_SYNTAX_BLOCK_QUOTE_NAME},
    {test_rule_list_create, AMARK_SYNTAX_LIST_NAME},
    {test_rule_backslash_escape_create, AMARK_SYNTAX_BACKSLASH_ESCAPE_NAME},
    {test_rule_entity_create, AMARK_SYNTAX_ENTITY_NAME},
    {test_rule_code_span_create, AMARK_SYNTAX_CODE_SPAN_NAME},
    {test_rule_emphasis_create, AMARK_SYNTAX_EMPHASIS_NAME},
    {test_rule_link_create, AMARK_SYNTAX_LINK_NAME},
    {test_rule_autolink_create, AMARK_SYNTAX_AUTOLINK_NAME},
    {test_rule_html_inline_create, AMARK_SYNTAX_HTML_INLINE_NAME},
    {test_rule_line_break_create, AMARK_SYNTAX_LINE_BREAK_NAME},
};

#define TEST_RULE_COUNT (sizeof(test_rules) / sizeof(test_rules[0]))

/*
 * 全構文を含む代表的な文書。17 の規則のそれぞれについて、確保を伴う経路（ブロックの状態、解析ごとの状態、
 * 定義テーブル、ラベルの正規化、宛先と title の解決、info の解決、文字参照の復号、コードスパンの長さごとの
 * 記憶、HTML の記憶、デリミタとブラケット、ノードの生成）を通る:
 * - 区切り線（`***`、`- - -`、不成立の `--x`）、ATX 見出し（閉じの並びと空の見出し）、setext 見出し（`=` と `-`）
 * - インデントコード（タブと内部の空行）、フェンスコード（エスケープと文字参照を含む info、`~~~`、閉じのない
 *   ブロックの中のフェンス）
 * - HTML ブロックの種類 1〜7
 * - リンク参照定義（3 種類の引用の title、山括弧の宛先、複数行、重複、ブロック引用の中、不成立の title で
 *   宛先までが定義になるもの、定義の後の setext の下線）
 * - ブロック引用（入れ子と遅延継続）、リスト（記号・開始番号・loose・入れ子・空の項目・記号の変化）
 * - バックスラッシュエスケープ（行末のハード改行を含む）、文字参照（名前・10 進・16 進・不正な値・不成立）
 * - コードスパン（長さの違う並び、閉じのない並び、前後のスペース）、強調（rule of 3、`_` の単語内、入れ子）
 * - リンクと画像（インライン・完全・省略・ショートカットの参照、括弧を含む宛先、リンクの中のリンクの無効化、
 *   未定義の参照）、オートリンク（URI とメールアドレス）、生 HTML（開き・閉じタグ、コメント、処理命令、
 *   宣言、CDATA）、改行（2 個のスペース、ソフト改行）
 */
static const char test_document[] =
    "***\n"
    "- - -\n"
    "--x\n"
    "\n"
    "## Heading *one* ##\n"
    "#\n"
    "Setext *two*\n"
    "===\n"
    "Setext three\n"
    "---\n"
    "\n"
    "    code\tline\n"
    "\n"
    "    more code\n"
    "\n"
    "```py\\{ &amp; x\n"
    "fenced &amp;\n"
    "```\n"
    "~~~~\n"
    "```\n"
    "~~~~\n"
    "\n"
    "<script type=\"t\">\n"
    "x < y\n"
    "</script>\n"
    "<!-- comment\n"
    "end -->\n"
    "<?php echo 1; ?>\n"
    "<!DOCTYPE html>\n"
    "<![CDATA[\n"
    "data\n"
    "]]>\n"
    "<div class=\"a\">\n"
    "*not emph*\n"
    "</div>\n"
    "\n"
    "<my-tag data-x='1'>\n"
    "\n"
    "[Foo Bar]: /url \"title\"\n"
    "[baz]: <dest with space> 'single'\n"
    "[qux]:\n"
    "  /multi\n"
    "  (paren title)\n"
    "[FOO bar]: /duplicate\n"
    "[esc]: /a\\*b&amp;c \"t&quot;\\\"\"\n"
    "[bad]: /only-dest\n"
    "\"unterminated title\n"
    "\n"
    "[set]: /set\n"
    "===\n"
    "\n"
    "> quote *a*\n"
    "lazy continuation\n"
    "> > nested `code`\n"
    ">\n"
    "> [inner]: /inner\n"
    ">\n"
    "> - in list\n"
    "\n"
    "- item one\n"
    "- item two\n"
    "\n"
    "  second paragraph\n"
    "  - nested\n"
    "    1) deep\n"
    "-\n"
    "+ changed marker\n"
    "\n"
    "7. seven\n"
    "8. eight\n"
    "\n"
    "1.\ttab item\n"
    "\n"
    "Escapes \\* \\[ \\\\ \\a and hard\\\n"
    "break, spaces  \n"
    "break, soft\n"
    "line.\n"
    "\n"
    "Entities &amp; &copy; &ngE; &#35; &#x1F600; &#0; &#xD800; &bogus; &#; &\n"
    "\n"
    "Code `a` `` b`c `` ` `` ` ```unclosed `` x ``` y ``\n"
    "\n"
    "*a* **b** ***c*** _d_ __e__ foo_bar_ *foo**bar**baz* *(**x**)* **a*b***c* _x*y_z*\n"
    "\n"
    "[inline](/u \"t\") [angle](</a b>) [paren](/p(q)r) [Foo Bar] [baz][] [link][qux] [esc]\n"
    "![img](/i.png 'alt') ![ref img][foo bar] [outer [inner](/i)](/o) [undefined] [a](<b)c\n"
    "[set] [inner] [bad] [nested [brackets] here] [x]: not a def\n"
    "\n"
    "<http://example.com/a?b> <mailto:a@b.c> <user@example.com> <not autolink>\n"
    "\n"
    "Raw <span class=\"x\" id='y' disabled>t</span> <!-- c --> <?pi x?> <!DECL x> <![CDATA[ c ]]> <a\n"
    "href=\"x\">\n"
    "\n"
    "Last line\n";

#define TEST_DOCUMENT_LEN (sizeof(test_document) - 1)

/* 失敗時に出力先が変わらないことを確かめるための番兵 */
static char test_sentinel;

NAOS_SETUP(install_allocator)
{
    test_allocator_install();
}

NAOS_TEARDOWN(restore_default)
{
    /* どのテストも後片付けの後に生存ブロックを残さない */
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
    test_allocator_uninstall();
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_allocator_set(NULL));
}

/* ---- 補助 ---- */

/* 凍結済みのプリセットの方言を *dialect に作る（解析での凍結の確保を注入の対象から外す） */
static void test_frozen_dialect(amark_dialect_t **dialect)
{
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_dialect_create(dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_freeze(*dialect));
}

/* 失敗を注入せずに dialect で代表的な文書を解析したダンプを返す（呼び出し側が test_tree_dump_free で解放する） */
static char *test_reference_dump(amark_dialect_t *dialect)
{
    amark_node_t *doc = NULL;
    char *dump;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(dialect, LIT(test_document), NULL, &doc));
    NAOS_REQUIRE_NOT_NULL(doc);
    dump = test_tree_dump_create(doc);
    NAOS_REQUIRE_NOT_NULL(dump);
    amark_node_destroy(doc);

    return dump;
}

/* doc のダンプが expected と一致することを確かめて doc を解放する */
static void test_check_doc_and_destroy(amark_node_t *doc, const char *expected)
{
    char *dump;

    test_allocator_never_fail();
    dump = test_tree_dump_create(doc);
    NAOS_REQUIRE_NOT_NULL(dump);
    NAOS_CHECK_STR_EQ(expected, dump);
    test_tree_dump_free(dump);
    amark_node_destroy(doc);
}

/*
 * parser に代表的な文書を TEST_FEED_PIECE バイトずつ供給して終了する。最初のエラーを返す。成功時だけ *doc に
 * 文書を書く
 */
static amark_error_t test_feed_finish(amark_parser_t *parser, amark_node_t **doc)
{
    size_t start;
    amark_error_t err;

    for (start = 0; start < TEST_DOCUMENT_LEN; start += TEST_FEED_PIECE)
    {
        size_t len = TEST_DOCUMENT_LEN - start;

        if (len > TEST_FEED_PIECE)
        {
            len = TEST_FEED_PIECE;
        }

        err = amark_parser_feed(parser, test_document + start, len);
        if (err != AMARK_OK)
        {
            return err;
        }
    }

    return amark_parser_finish(parser, doc);
}

/* ---- 代表的な文書が全構文を通ること ---- */

NAOS_TEST(document_exercises_all_rules)
{
    amark_dialect_t *dialect = NULL;
    char *dump;
    size_t i;

    /* 各規則が作るノード（または規則が外れたときとの違い）が代表的な文書の木に現れる */
    static const char *const fragments[] = {
        "(thematic_break)",
        "(heading level=2 (text \"Heading \") (emphasis (text \"one\")))",
        "(heading level=1)",
        "(heading level=1 (text \"Setext \") (emphasis (text \"two\")))",
        "(heading level=2 (text \"Setext three\"))",
        "(code_block \"code\\tline\\n\\nmore code\\n\")",
        "(code_block info=\"py{ & x\" \"fenced &amp;\\n\")",
        "(code_block \"```\\n\")",
        "(html_block \"<script type=\\\"t\\\">\\nx < y\\n</script>\\n\")",
        "(html_block \"<!-- comment\\nend -->\\n\")",
        "(html_block \"<?php echo 1; ?>\\n\")",
        "(html_block \"<!DOCTYPE html>\\n\")",
        "(html_block \"<![CDATA[\\ndata\\n]]>\\n\")",
        "(html_block \"<my-tag data-x='1'>\\n\")",
        "(link url=\"/url\" title=\"title\" (text \"Foo Bar\"))",
        "(link url=\"dest with space\" title=\"single\" (text \"baz\"))",
        "(link url=\"/multi\" title=\"paren title\" (text \"link\"))",
        "(link url=\"/a*b&c\" title=\"t\\\"\\\"\" (text \"esc\"))",
        "(link url=\"/only-dest\" (text \"bad\"))",
        "(link url=\"/set\" (text \"set\"))",
        "(link url=\"/inner\" (text \"inner\"))",
        "(block_quote (paragraph (text \"quote \") (emphasis (text \"a\")) (soft_break) (text \"lazy continuation\")) "
        "(block_quote (paragraph (text \"nested \") (code \"code\")))",
        "(list bullet loose",
        "(list ordered start=1 tight (item (paragraph (text \"deep\"))))",
        "(list ordered start=7 loose",
        "(text \"Escapes * [ \\\\ \\\\a and hard\") (line_break) (text \"break, spaces\") (line_break) "
        "(text \"break, soft\") (soft_break) (text \"line.\")",
        "(text \"Entities & \xc2\xa9 \xe2\x89\xa7\xcc\xb8 # \xf0\x9f\x98\x80 \xef\xbf\xbd \xef\xbf\xbd &bogus; &#; "
        "&\")",
        "(code \"a\") (text \" \") (code \"b`c\")",
        "(strong (text \"b\"))",
        "(emphasis (strong (text \"c\")))",
        "(text \" foo_bar_ \")",
        "(link url=\"/u\" title=\"t\" (text \"inline\"))",
        "(link url=\"/a b\" (text \"angle\"))",
        "(link url=\"/p(q)r\" (text \"paren\"))",
        "(image url=\"/i.png\" title=\"alt\" (text \"img\"))",
        "(image url=\"/url\" title=\"title\" (text \"ref img\"))",
        "[outer \") (link url=\"/i\" (text \"inner\")) (text \"](/o) [undefined] [a](<b)c\")",
        "(link url=\"http://example.com/a?b\" (text \"http://example.com/a?b\"))",
        "(link url=\"mailto:user@example.com\" (text \"user@example.com\"))",
        "(html_inline \"<span class=\\\"x\\\" id='y' disabled>\")",
        "(html_inline \"</span>\")",
        "(html_inline \"<!-- c -->\")",
        "(html_inline \"<?pi x?>\")",
        "(html_inline \"<!DECL x>\")",
        "(html_inline \"<![CDATA[ c ]]>\")",
        "(html_inline \"<a\\nhref=\\\"x\\\">\")",
    };

    test_frozen_dialect(&dialect);
    dump = test_reference_dump(dialect);

    for (i = 0; i < (sizeof(fragments) / sizeof(fragments[0])); i++)
    {
        if (strstr(dump, fragments[i]) == NULL)
        {
            fprintf(stderr, "missing fragment: %s\n", fragments[i]);
        }

        NAOS_CHECK_NOT_NULL(strstr(dump, fragments[i]));
    }

    test_tree_dump_free(dump);
    amark_dialect_destroy(dialect);
}

/* ---- 規則の生成（11.3） ---- */

NAOS_TEST(rule_create_failure_releases_everything)
{
    size_t i;

    for (i = 0; i < TEST_RULE_COUNT; i++)
    {
        size_t successes;
        size_t failed = 0;

        /* 確保の n 回目の失敗を順に注入し、成功するまで続ける */
        for (successes = 0; successes < TEST_ROUND_LIMIT; successes++)
        {
            amark_extension_t *ext = (amark_extension_t *)(void *)&test_sentinel;
            amark_extension_t *const sentinel = ext;
            amark_error_t err;

            test_allocator_fail_after(successes);
            err = test_rules[i].create(&ext);
            test_allocator_never_fail();

            if (err == AMARK_OK)
            {
                NAOS_REQUIRE_NOT_NULL(ext);
                NAOS_CHECK_TRUE(ext != sentinel);
                NAOS_CHECK_STR_EQ(test_rules[i].name, amark_extension_get_name(ext).data);
                amark_extension_destroy(ext);
                break;
            }

            /* 共通のエラーコードの確保失敗だけを返し（11.1）、出力先は変わらず、何も残さない */
            NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, err);
            NAOS_CHECK_PTR_EQ(sentinel, ext);
            NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
            failed++;
        }

        /* どの規則の生成にも確保がある（規則の確保は foundation のアロケータを通る、11.2） */
        NAOS_CHECK_UINT_LT(successes, TEST_ROUND_LIMIT);
        NAOS_CHECK_UINT_GT(failed, 0u);
        NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
    }
}

/* ---- 方言の生成（11.3） ---- */

NAOS_TEST(dialect_create_failure_releases_everything)
{
    size_t successes;
    size_t failed = 0;

    for (successes = 0; successes < TEST_ROUND_LIMIT; successes++)
    {
        amark_dialect_t *dialect = (amark_dialect_t *)(void *)&test_sentinel;
        amark_dialect_t *const sentinel = dialect;
        amark_error_t err;

        test_allocator_fail_after(successes);
        err = amark_cmark_dialect_create(&dialect);
        test_allocator_never_fail();

        if (err == AMARK_OK)
        {
            size_t i;

            NAOS_REQUIRE_NOT_NULL(dialect);
            NAOS_REQUIRE_UINT_EQ(TEST_RULE_COUNT, amark_dialect_get_extension_count(dialect));

            for (i = 0; i < TEST_RULE_COUNT; i++)
            {
                NAOS_CHECK_NOT_NULL(amark_dialect_find_extension(dialect, amark_slice_from_cstr(test_rules[i].name)));
            }

            NAOS_CHECK_FALSE(amark_dialect_is_frozen(dialect));
            amark_dialect_destroy(dialect);
            break;
        }

        NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, err);
        NAOS_CHECK_PTR_EQ(sentinel, dialect);
        NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
        failed++;
    }

    /* 方言の生成と 17 の規則の生成・追加のそれぞれに確保がある */
    NAOS_CHECK_UINT_LT(successes, TEST_ROUND_LIMIT);
    NAOS_CHECK_UINT_GT(failed, TEST_RULE_COUNT);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
}

/* ---- 解析（11.3） ---- */

NAOS_TEST(parse_failure_releases_everything)
{
    amark_dialect_t *dialect = NULL;
    size_t live_before;
    size_t successes;
    size_t failed = 0;
    char *expected;

    test_frozen_dialect(&dialect);
    expected = test_reference_dump(dialect);
    live_before = test_allocator_stats().live;

    /* 一括パース。各回で確保失敗かつ *doc が変わらず方言の分のほかに何も残さないか、参照と同じ木になる */
    for (successes = 0; successes < TEST_ROUND_LIMIT; successes++)
    {
        amark_node_t *doc = (amark_node_t *)(void *)&test_sentinel;
        amark_node_t *const sentinel = doc;
        amark_error_t err;

        test_allocator_fail_after(successes);
        err = amark_parser_parse(dialect, LIT(test_document), NULL, &doc);
        test_allocator_never_fail();

        if (err == AMARK_OK)
        {
            NAOS_REQUIRE_NOT_NULL(doc);
            NAOS_REQUIRE_TRUE(doc != sentinel);
            test_check_doc_and_destroy(doc, expected);
            break;
        }

        NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, err);
        NAOS_CHECK_PTR_EQ(sentinel, doc);
        NAOS_CHECK_UINT_EQ(live_before, test_allocator_stats().live);
        failed++;
    }

    /* 文書の解析は規則の確保（解析状態・ノード・定義・記憶）を多数含む */
    NAOS_CHECK_UINT_LT(successes, TEST_ROUND_LIMIT);
    NAOS_CHECK_UINT_GT(failed, 100u);
    NAOS_CHECK_UINT_EQ(live_before, test_allocator_stats().live);

    test_tree_dump_free(expected);
    amark_dialect_destroy(dialect);
}

NAOS_TEST(streaming_parse_failure_releases_everything)
{
    amark_dialect_t *dialect = NULL;
    size_t live_before;
    size_t successes;
    size_t failed = 0;
    char *expected;

    test_frozen_dialect(&dialect);
    expected = test_reference_dump(dialect);
    live_before = test_allocator_stats().live;

    /*
     * パーサの生成と断片の供給と終了。どこで失敗してもパーサの破棄の後に方言の分のほかに何も残さず、
     * 終了の失敗では *doc が変わらない
     */
    for (successes = 0; successes < TEST_ROUND_LIMIT; successes++)
    {
        amark_parser_t *parser = (amark_parser_t *)(void *)&test_sentinel;
        amark_parser_t *const parser_sentinel = parser;
        amark_node_t *doc = (amark_node_t *)(void *)&test_sentinel;
        amark_node_t *const doc_sentinel = doc;
        amark_error_t err;

        test_allocator_fail_after(successes);
        err = amark_parser_create(dialect, NULL, &parser);

        if (err != AMARK_OK)
        {
            test_allocator_never_fail();
            NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, err);
            NAOS_CHECK_PTR_EQ(parser_sentinel, parser);
            NAOS_CHECK_UINT_EQ(live_before, test_allocator_stats().live);
            failed++;
            continue;
        }

        err = test_feed_finish(parser, &doc);
        test_allocator_never_fail();
        amark_parser_destroy(parser);

        if (err == AMARK_OK)
        {
            NAOS_REQUIRE_TRUE(doc != doc_sentinel);
            NAOS_REQUIRE_NOT_NULL(doc);
            test_check_doc_and_destroy(doc, expected);
            break;
        }

        NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, err);
        NAOS_CHECK_PTR_EQ(doc_sentinel, doc);
        NAOS_CHECK_UINT_EQ(live_before, test_allocator_stats().live);
        failed++;
    }

    NAOS_CHECK_UINT_LT(successes, TEST_ROUND_LIMIT);
    NAOS_CHECK_UINT_GT(failed, 100u);
    NAOS_CHECK_UINT_EQ(live_before, test_allocator_stats().live);

    test_tree_dump_free(expected);
    amark_dialect_destroy(dialect);
}

NAOS_TEST(quick_parse_failure_releases_everything)
{
    amark_dialect_t *dialect = NULL;
    size_t live_before;
    size_t successes;
    size_t failed = 0;
    char *expected;

    test_frozen_dialect(&dialect);
    expected = test_reference_dump(dialect);
    amark_dialect_destroy(dialect);
    live_before = test_allocator_stats().live;

    /* 簡易パースは方言の生成と解析の両方の失敗を通る */
    for (successes = 0; successes < TEST_ROUND_LIMIT; successes++)
    {
        amark_node_t *doc = (amark_node_t *)(void *)&test_sentinel;
        amark_node_t *const sentinel = doc;
        amark_error_t err;

        test_allocator_fail_after(successes);
        err = amark_cmark_parse(LIT(test_document), NULL, &doc);
        test_allocator_never_fail();

        if (err == AMARK_OK)
        {
            NAOS_REQUIRE_TRUE(doc != sentinel);
            NAOS_REQUIRE_NOT_NULL(doc);
            test_check_doc_and_destroy(doc, expected);
            break;
        }

        NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, err);
        NAOS_CHECK_PTR_EQ(sentinel, doc);
        NAOS_CHECK_UINT_EQ(live_before, test_allocator_stats().live);
        failed++;
    }

    NAOS_CHECK_UINT_LT(successes, TEST_ROUND_LIMIT);
    NAOS_CHECK_UINT_GT(failed, 100u);
    test_tree_dump_free(expected);
}

/* ---- 簡易変換（11.3） ---- */

/* 失敗を注入せずに代表的な文書を簡易変換した HTML を out に書く */
static void test_reference_html(amark_buffer_t *out)
{
    amark_buffer_init(out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_convert_to_html(LIT(test_document), NULL, NULL, out));
    NAOS_REQUIRE_NOT_NULL(out->data);
}

NAOS_TEST(convert_failure_restores_output)
{
    amark_buffer_t expected;
    size_t pass;

    test_reference_html(&expected);

    /* 空の出力先（pass 0）と既存の内容がある出力先（pass 1）の両方で注入する */
    for (pass = 0; pass < 2; pass++)
    {
        const char *prefix = (pass == 0) ? "" : "pre:";
        size_t prefix_len = strlen(prefix);
        size_t successes;
        size_t failed = 0;

        for (successes = 0; successes < TEST_ROUND_LIMIT; successes++)
        {
            amark_buffer_t out;
            size_t live_base = test_allocator_stats().live;
            size_t live_before;
            amark_error_t err;

            amark_buffer_init(&out);
            if (prefix_len > 0)
            {
                NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&out, prefix));
            }

            live_before = test_allocator_stats().live;

            test_allocator_fail_after(successes);
            err = amark_cmark_convert_to_html(LIT(test_document), NULL, NULL, &out);
            test_allocator_never_fail();

            if (err == AMARK_OK)
            {
                NAOS_REQUIRE_NOT_NULL(out.data);
                NAOS_REQUIRE_UINT_EQ(prefix_len + expected.len, out.len);
                NAOS_CHECK_INT_EQ(0, memcmp(out.data, prefix, prefix_len));
                NAOS_CHECK_INT_EQ(0, memcmp(out.data + prefix_len, expected.data, expected.len));
                amark_buffer_deinit(&out);
                break;
            }

            /*
             * 出力先は呼び出し前の内容（len と data[0..len]）に戻る。容量の増加は残ってよい（cmark_html.h の契約）
             * ため、空の出力先には領域が 1 つ残りうるが、出力先のブロックのほかに生存ブロックは残らない
             */
            NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, err);
            NAOS_CHECK_UINT_EQ(prefix_len, out.len);

            if (out.data != NULL)
            {
                NAOS_CHECK_INT_EQ(0, memcmp(out.data, prefix, prefix_len + 1));
            }
            else
            {
                NAOS_CHECK_UINT_EQ(0u, prefix_len);
            }

            NAOS_CHECK_UINT_EQ(live_before + (((prefix_len == 0) && (out.data != NULL)) ? 1u : 0u),
                               test_allocator_stats().live);
            amark_buffer_deinit(&out);
            NAOS_CHECK_UINT_EQ(live_base, test_allocator_stats().live);
            failed++;
        }

        /* 方言の生成、解析、描画のそれぞれに確保がある */
        NAOS_CHECK_UINT_LT(successes, TEST_ROUND_LIMIT);
        NAOS_CHECK_UINT_GT(failed, 100u);
    }

    amark_buffer_deinit(&expected);
}

/* clang-format off */
NAOS_SUITE(error,
    NAOS_SET_SETUP(install_allocator),
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(document_exercises_all_rules),
    NAOS_ADD_TEST(rule_create_failure_releases_everything),
    NAOS_ADD_TEST(dialect_create_failure_releases_everything),
    NAOS_ADD_TEST(parse_failure_releases_everything),
    NAOS_ADD_TEST(streaming_parse_failure_releases_everything),
    NAOS_ADD_TEST(quick_parse_failure_releases_everything),
    NAOS_ADD_TEST(convert_failure_restores_output)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(error)
)
/* clang-format on */
