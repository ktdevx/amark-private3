/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 規則の層の共有部品 AutolinkScan（src/syntax/syntax_extended_autolink_scan.c）の単体テスト。共有部品は非公開で
 * export しないため、この実行ファイルへ直接コンパイルし、src/ を include パスに加えて syntax/syntax_internal.h を
 * include する。確かめること（要件 6.3〜6.7、6.9、6.10、12.1、12.2）:
 * - 始められる位置（amark_syntax_autolink_can_start）: 内容の先頭、空白（スペース、タブ、LF、VT、FF、CR）の後、
 *   `*`、`_`、`~`、`(` の後だけが真であること
 * - URL の走査（amark_syntax_scan_extended_url）: GFM 仕様の autolink の例のうち URL の 8 例に現れる各入力の範囲、
 *   ドメインの `_` の位置（最後の 2 区間だけが不可）、`www.a`、大文字のスキームと `WWW.`、許すスキーム、末尾の
 *   規則の組み合わせ（`.)`、`))`、`&hl;` など）と末尾の除去がドメインに及ばないこと
 * - メールアドレスの走査（amark_syntax_scan_extended_email）: GFM 仕様の例のうちメールアドレスの 3 例に現れる各入力、
 *   末尾の `.`・`-`・`_`、`+` の位置、連続する `@`、lower_bound
 * - URL のドメインの ASCII でない文字（Unicode の空白でも句読点でもない文字は区間の文字）、メールアドレスは ASCII
 *   だけであること、`.` が 10 個より多いドメインでは最後の 2 区間の `_` を許し、末尾の `_` を除くこと
 * - 全開始位置で始められる位置の判定と URL の走査を試す呼び出し（インライン構文と同じ）が `www._` の繰り返しなどで
 *   入力長に比例する時間で終わること
 * - 走査が確保しないことと、長い入力（多数の `)`、多数の `(`、長いドメイン、多数の `@` など）を内容の長さに比例する
 *   時間で処理できること
 *
 * 2 つ目のスイート syntax_extended_autolink_rule は、拡張オートリンクの規則（src/syntax/syntax_extended_autolink.c）
 * を公開 API だけで確かめる（要件 1.1〜1.4、6.1、6.2、6.11、6.13、10.9、12.1）:
 * - 生成関数: 拡張名、ノード種別を持たないこと、NULL の出力先と確保の失敗で不正な引数・確保の失敗のエラーになり
 *   出力先が変わらないこと、方言に追加・取り外しできること
 * - URL のインライン構文: 拡張オートリンクだけを足した CommonMark 方言で解析した木で、GFM 仕様の autolink の例の
 *   うち URL の 8 例、直前の文字の条件（内容の先頭、空白、`*`、`_`、`~`、`(` の後だけ）、`www\.a.b` と
 *   `&#119;ww.a.b` がテキストのままであること、強調の中の URL（`_www.a.b_` は仕様の解釈の記録のとおり強調だけ）、
 *   コードスパン・`<` `>` のオートリンク・生 HTML の中と、開いたブラケットがある間（閉じられずに残ったものを含む）に
 *   作らないこと。どの入力も 1 バイトずつ供給して同じ木になり、
 *   規則を足さない CommonMark 方言では拡張オートリンクを作らないこと
 * - 開始位置ごとに URL を試す入力（`www._` の繰り返しなど）を、実際の解析で入力長に比例する時間で処理できること
 * - メールアドレスの後処理（要件 6.8〜6.10、6.12、10.9）: GFM 仕様の autolink の例のうちメールアドレスの 3 例、
 *   リンクのテキストの中（`[www.a.b x](c)`、`[a@b.c](d)`）・コードスパン・生 HTML・`<` `>` のオートリンクの中の
 *   アドレスがそのままであること（画像の説明は対象）、連続する `@`（`a@b.c@d.e`）、1 つの段落の複数のアドレス、
 *   エスケープと文字参照の後のアドレス。木に空のテキストと隣接するテキストが残らないこと。1 つのテキストの多数の
 *   アドレスと多数の `@` を入力長に比例する時間で処理できること。確保の失敗で漏れず、解析は失敗するか完全な木になること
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
#include <time.h>

/* 走査の結果の表現の大きさ */
#define TEST_DUMP_SIZE 256u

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

/* text の offset が始められる位置かどうか */
static bool test_can_start(const char *text, size_t offset)
{
    return amark_syntax_autolink_can_start(amark_slice_make(text, strlen(text)), offset);
}

/*
 * text の offset から URL を走査し、expected が NULL なら不成立（0 を返し is_www が偽）、そうでなければ範囲が
 * offset から始まる expected で、is_www が expected_www であることを確かめる。走査が確保しないことも確かめる
 */
static void test_expect_url(const char *text, size_t offset, const char *expected, bool expected_www)
{
    amark_slice_t slice = amark_slice_make(text, strlen(text));
    size_t allocations = test_allocator_stats().allocations;
    bool is_www = !expected_www;
    size_t end;

    end = amark_syntax_scan_extended_url(slice, offset, &is_www);
    NAOS_CHECK_UINT_EQ(allocations, test_allocator_stats().allocations);
    NAOS_CHECK_UINT_EQ(end, amark_syntax_scan_extended_url(slice, offset, NULL));

    if (expected == NULL)
    {
        NAOS_CHECK_UINT_EQ(0u, end);
        NAOS_CHECK_FALSE(is_www);
        return;
    }

    NAOS_REQUIRE_UINT_GT(end, offset);
    NAOS_REQUIRE_UINT_LE(end, slice.len);
    NAOS_CHECK_MEM_EQ(expected, strlen(expected), text + offset, end - offset);
    NAOS_CHECK_INT_EQ(expected_www ? 1 : 0, is_www ? 1 : 0);
}

/* 内容の先頭から始まる URL の範囲を確かめる */
static void test_expect_www(const char *text, const char *expected)
{
    test_expect_url(text, 0, expected, true);
}

/*
 * 後処理と同じく、text の `@` を左から順に走査し（lower_bound は直前に成立したアドレスの終わり）、成立した各アドレスを
 * `[` と `]` で囲んで並べた文字列を dump に書く。走査が確保しないことも確かめる
 */
static void test_dump_emails(const char *text, char dump[TEST_DUMP_SIZE])
{
    amark_slice_t slice = amark_slice_make(text, strlen(text));
    size_t allocations = test_allocator_stats().allocations;
    size_t lower_bound = 0;
    size_t pos = 0;
    size_t at;

    for (at = 0; at < slice.len; at++)
    {
        size_t start = 0;
        size_t end = 0;
        size_t len;

        if ((text[at] != '@') || (at < lower_bound) ||
            !amark_syntax_scan_extended_email(slice, at, lower_bound, &start, &end))
        {
            continue;
        }

        NAOS_REQUIRE_UINT_LE(lower_bound, start);
        NAOS_REQUIRE_UINT_LT(start, at);
        NAOS_REQUIRE_UINT_LT(at, end);
        NAOS_REQUIRE_UINT_LE(end, slice.len);
        len = end - start;
        NAOS_REQUIRE_UINT_LT(pos + len + 2u, (size_t)TEST_DUMP_SIZE);
        dump[pos++] = '[';
        memcpy(dump + pos, text + start, len);
        pos += len;
        dump[pos++] = ']';
        lower_bound = end;
    }

    dump[pos] = '\0';
    NAOS_CHECK_UINT_EQ(allocations, test_allocator_stats().allocations);
}

/* text のメールアドレスの走査の結果が expected（test_dump_emails の表現）と一致することを確かめる */
static void test_expect_emails(const char *text, const char *expected)
{
    char dump[TEST_DUMP_SIZE];

    test_dump_emails(text, dump);
    NAOS_CHECK_STR_EQ(expected, dump);
}

/* ---- 始められる位置 ---- */

NAOS_TEST(can_start_at_content_start_whitespace_and_delimiters)
{
    NAOS_CHECK_TRUE(test_can_start("www.a.b", 0));
    NAOS_CHECK_TRUE(test_can_start("", 0));
    NAOS_CHECK_TRUE(test_can_start(" www", 1));
    NAOS_CHECK_TRUE(test_can_start("\twww", 1));
    NAOS_CHECK_TRUE(test_can_start("\nwww", 1));
    NAOS_CHECK_TRUE(test_can_start("\vwww", 1));
    NAOS_CHECK_TRUE(test_can_start("\fwww", 1));
    NAOS_CHECK_TRUE(test_can_start("\rwww", 1));
    NAOS_CHECK_TRUE(test_can_start("*www", 1));
    NAOS_CHECK_TRUE(test_can_start("_www", 1));
    NAOS_CHECK_TRUE(test_can_start("~www", 1));
    NAOS_CHECK_TRUE(test_can_start("(www", 1));
    NAOS_CHECK_TRUE(test_can_start("x (", 3));
}

NAOS_TEST(can_start_rejects_other_preceding_characters)
{
    NAOS_CHECK_FALSE(test_can_start("xwww", 1));
    NAOS_CHECK_FALSE(test_can_start("1www", 1));
    NAOS_CHECK_FALSE(test_can_start("[www", 1));
    NAOS_CHECK_FALSE(test_can_start("\"www", 1));
    NAOS_CHECK_FALSE(test_can_start("&www", 1));
    NAOS_CHECK_FALSE(test_can_start(")www", 1));
    NAOS_CHECK_FALSE(test_can_start(".www", 1));
    /* ASCII でない空白（U+3000）と ASCII でない文字の後は始められない */
    NAOS_CHECK_FALSE(test_can_start("\xE3\x80\x80www", 3));
    NAOS_CHECK_FALSE(test_can_start("\xC3\xA9www", 2));
    /* 範囲外 */
    NAOS_CHECK_FALSE(test_can_start("ab", 3));
}

/* ---- URL: GFM 仕様の例 ---- */

NAOS_TEST(url_spec_examples)
{
    test_expect_www("www.commonmark.org", "www.commonmark.org");
    test_expect_url("Visit www.commonmark.org/help for more information.", 6, "www.commonmark.org/help", true);
    test_expect_url("Visit www.commonmark.org.", 6, "www.commonmark.org", true);
    test_expect_url("Visit www.commonmark.org/a.b.", 6, "www.commonmark.org/a.b", true);
    test_expect_www("www.google.com/search?q=Markup+(business)", "www.google.com/search?q=Markup+(business)");
    test_expect_www("www.google.com/search?q=Markup+(business)))", "www.google.com/search?q=Markup+(business)");
    test_expect_url("(www.google.com/search?q=Markup+(business))", 1, "www.google.com/search?q=Markup+(business)",
                    true);
    test_expect_url("(www.google.com/search?q=Markup+(business)", 1, "www.google.com/search?q=Markup+(business)", true);
    test_expect_www("www.google.com/search?q=(business))+ok", "www.google.com/search?q=(business))+ok");
    test_expect_www("www.google.com/search?q=commonmark&hl=en", "www.google.com/search?q=commonmark&hl=en");
    test_expect_www("www.google.com/search?q=commonmark&hl;", "www.google.com/search?q=commonmark");
    test_expect_www("www.commonmark.org/he<lp", "www.commonmark.org/he");
    test_expect_url("http://commonmark.org", 0, "http://commonmark.org", false);
    test_expect_url("(Visit https://encrypted.google.com/search?q=Markup+(business))", 7,
                    "https://encrypted.google.com/search?q=Markup+(business)", false);
    test_expect_url("Anonymous FTP is available at ftp://foo.bar.baz.", 30, "ftp://foo.bar.baz", false);
}

/* ---- URL: ドメイン ---- */

NAOS_TEST(url_domain_underscore_only_outside_last_two_segments)
{
    test_expect_www("www.a_b.c", NULL);
    test_expect_www("www.a.b_c", NULL);
    test_expect_www("www.a.b.c_", NULL);
    test_expect_www("www.x_y.b.c", "www.x_y.b.c");
    test_expect_www("www._x.b.c", "www._x.b.c");
    test_expect_url("http://a_b.c", 0, NULL, false);
    test_expect_url("http://a.b_c/x", 0, NULL, false);
    test_expect_url("http://a_b.c.d", 0, "http://a_b.c.d", false);
    /* パスの中の `_` は対象外 */
    test_expect_www("www.a.b/x_y", "www.a.b/x_y");
    test_expect_www("www.a.b/_x_.c_", "www.a.b/_x_.c");
}

NAOS_TEST(url_domain_needs_a_period)
{
    /* `www.` の `.` を数える */
    test_expect_www("www.a", "www.a");
    test_expect_www("www.a-", "www.a-");
    test_expect_www("www.", NULL);
    test_expect_www("www. x", NULL);
    test_expect_www("www./x", NULL);
    test_expect_www("www..a", NULL);
    test_expect_url("http://a", 0, NULL, false);
    test_expect_url("http://a.", 0, NULL, false);
    test_expect_url("http://.a", 0, NULL, false);
    test_expect_url("http://", 0, NULL, false);
    test_expect_url("http:// a.b", 0, NULL, false);
    test_expect_url("http://a.b", 0, "http://a.b", false);
    /* `.` は直後が区間の文字のときだけドメインに入り、残りはパスとして読む */
    test_expect_www("www.a..b", "www.a..b");
    test_expect_url("http://a.b..c", 0, "http://a.b..c", false);
    test_expect_url("http://a.b-1.c9", 0, "http://a.b-1.c9", false);
}

NAOS_TEST(url_domain_non_ascii_characters)
{
    /* Unicode の空白でも句読点でもない ASCII でない文字は区間の文字 */
    test_expect_www("www.\xC3\xA9.com", "www.\xC3\xA9.com");
    test_expect_url("https://b\xC3\xBC"
                    "cher.de",
                    0,
                    "https://b\xC3\xBC"
                    "cher.de",
                    false);
    test_expect_url("http://\xE4\xBE\x8B.jp", 0, "http://\xE4\xBE\x8B.jp", false);
    test_expect_www("www.\xE4\xBE\x8B\xE3\x81\x88.jp/x", "www.\xE4\xBE\x8B\xE3\x81\x88.jp/x");
    /* U+3000（空白）と U+3001（句読点）は区間を終える。残りはパスとして読む */
    test_expect_www("www.\xE3\x80\x80"
                    "a.b",
                    NULL);
    test_expect_www("www.\xE3\x80\x81"
                    "a.b",
                    NULL);
    test_expect_url("http://a\xE3\x80\x80.b", 0, NULL, false);
    test_expect_url("http://a\xE3\x80\x81.b", 0, NULL, false);
    test_expect_www("www.a.b\xE3\x80\x81x", "www.a.b\xE3\x80\x81x");
    /* 文字単位で読むので、ASCII でない文字の後の `_` も最後の区間に入りドメインを無効にする（仕様の解釈の記録） */
    test_expect_www("www.a.\xC3\xA9_x", NULL);
    test_expect_url("http://a.\xC3\xA9_x", 0, NULL, false);
    /* 不正な UTF-8 の並びは区間の文字ではない */
    test_expect_www("www.\xC3.com", NULL);
    test_expect_www("www.\xFF.com", NULL);
    test_expect_url("http://a\x80.b", 0, NULL, false);
    test_expect_url("http://a\xE4\xBE", 0, NULL, false);
}

NAOS_TEST(url_domain_underscore_allowed_with_many_periods)
{
    /* `.`（`www.` の `.` を含む）が 10 個なら最後の 2 区間の `_` は不可、11 個なら可 */
    test_expect_www("www.a.a.a.a.a.a.a.a.b_.c", NULL);
    test_expect_www("www.a.a.a.a.a.a.a.a.a.b_.c", "www.a.a.a.a.a.a.a.a.a.b_.c");
    test_expect_www("www.a.a.a.a.a.a.a.a.b.c_d", NULL);
    test_expect_www("www.a.a.a.a.a.a.a.a.a.b.c_d", "www.a.a.a.a.a.a.a.a.a.b.c_d");
    test_expect_url("http://a.a.a.a.a.a.a.a.a.b_.c", 0, NULL, false);
    test_expect_url("http://a.a.a.a.a.a.a.a.a.a.b_.c", 0, "http://a.a.a.a.a.a.a.a.a.a.b_.c", false);
    /* `_` で終わるドメインの末尾の `_` は除く */
    test_expect_www("www.a.a.a.a.a.a.a.a.a.a.b_", "www.a.a.a.a.a.a.a.a.a.a.b");
    test_expect_www("www.a.a.a.a.a.a.a.a.a.a.b__._ x", "www.a.a.a.a.a.a.a.a.a.a.b");
    test_expect_www("www.a.a.a.a.a.a.a.a.a.a.b_)", "www.a.a.a.a.a.a.a.a.a.a.b");
    /* 除去は接頭辞の後の最初の文字の直後までに留まる */
    test_expect_url("http://_._._._._._._._._._._._", 0, "http://_", false);
    test_expect_www("www._._._._._._._._._._._", "www._");
}

NAOS_TEST(url_prefix_case_and_schemes)
{
    test_expect_url("HTTP://a.b", 0, "HTTP://a.b", false);
    test_expect_url("Ftp://a.b", 0, "Ftp://a.b", false);
    test_expect_url("hTtPs://a.b", 0, "hTtPs://a.b", false);
    test_expect_url("https://a.b", 0, "https://a.b", false);
    test_expect_url("ftp://a.b", 0, "ftp://a.b", false);
    /* スキームの直後のドメインの最初の文字は区間の文字なら `_` や `-` でもよい（仕様の解釈の記録） */
    test_expect_url("http://_x.a.b", 0, "http://_x.a.b", false);
    test_expect_url("https://-x.a.b", 0, "https://-x.a.b", false);
    test_expect_www("WWW.a.b", NULL);
    test_expect_www("Www.a.b", NULL);
    test_expect_www("wWw.a.b", NULL);
    test_expect_url("mailto:a@b.c", 0, NULL, false);
    test_expect_url("xmpp:a@b.c", 0, NULL, false);
    test_expect_url("file://a.b", 0, NULL, false);
    test_expect_url("http:/a.b", 0, NULL, false);
    test_expect_url("http:a.b", 0, NULL, false);
    test_expect_url("httpx://a.b", 0, NULL, false);
    test_expect_url("ww.a.b", 0, NULL, false);
    test_expect_url("w", 0, NULL, false);
    test_expect_url("", 0, NULL, false);
    /* offset の位置から読む。範囲外は不成立 */
    test_expect_url("x http://a.b", 2, "http://a.b", false);
    test_expect_url("www.a.b", 7, NULL, false);
    test_expect_url("www.a.b", 8, NULL, false);
}

/* ---- URL: 候補の終わりと末尾の規則 ---- */

NAOS_TEST(url_ends_at_whitespace_and_less_than)
{
    test_expect_www("www.a.b/x y", "www.a.b/x");
    test_expect_www("www.a.b/x\ty", "www.a.b/x");
    test_expect_www("www.a.b/x\ny", "www.a.b/x");
    test_expect_www("www.a.b/x\ry", "www.a.b/x");
    test_expect_www("www.a.b/x\vy", "www.a.b/x");
    test_expect_www("www.a.b/x\fy", "www.a.b/x");
    test_expect_www("www.a.b<x", "www.a.b");
    test_expect_www("www.a.b/\"'>[]{}", "www.a.b/\"'>[]{}");
    test_expect_www("www.a.b/\xC3\xA9\xE3\x80\x80x", "www.a.b/\xC3\xA9\xE3\x80\x80x");
}

NAOS_TEST(url_trailing_punctuation)
{
    test_expect_www("www.a.b?", "www.a.b");
    test_expect_www("www.a.b!", "www.a.b");
    test_expect_www("www.a.b.", "www.a.b");
    test_expect_www("www.a.b,", "www.a.b");
    test_expect_www("www.a.b:", "www.a.b");
    test_expect_www("www.a.b*", "www.a.b");
    /* ドメインの直後の `_` はドメインの最後の区間に入るので、除く前にドメインが無効になる */
    test_expect_www("www.a.b_", NULL);
    test_expect_www("www.a.b_ x", NULL);
    test_expect_www("www.a.b/_", "www.a.b/");
    test_expect_www("www.a.b~", "www.a.b");
    test_expect_www("www.a.b/?!.,:*_~", "www.a.b/");
    test_expect_www("www.a.b/x?y!z", "www.a.b/x?y!z");
    /* 仕様の一覧にない文字は除かない */
    test_expect_www("www.a.b/'", "www.a.b/'");
    test_expect_www("www.a.b/\"", "www.a.b/\"");
    test_expect_www("www.a.b/;", "www.a.b/;");
    test_expect_www("www.a.b/x;", "www.a.b/x;");
    test_expect_www("www.a.b-", "www.a.b-");
}

NAOS_TEST(url_trailing_parentheses)
{
    test_expect_www("www.a.b)", "www.a.b");
    test_expect_www("www.a.b))", "www.a.b");
    test_expect_www("www.a.b/(x)", "www.a.b/(x)");
    test_expect_www("www.a.b/(x))", "www.a.b/(x)");
    test_expect_www("www.a.b/((x))", "www.a.b/((x))");
    test_expect_www("www.a.b/((x)", "www.a.b/((x)");
    test_expect_www("www.a.b/(x)y)", "www.a.b/(x)y");
    /* 末尾の `)` を除くとき、候補全体の `(` と `)` を数える（途中の `)` も数える） */
    test_expect_www("www.a.b/x)(y)", "www.a.b/x)(y");
    test_expect_www("www.a.b/(x)(", "www.a.b/(x)(");
}

NAOS_TEST(url_trailing_rule_combinations)
{
    test_expect_www("www.a.b.)", "www.a.b");
    test_expect_www("www.a.b).", "www.a.b");
    test_expect_www("www.a.b/(x).)", "www.a.b/(x)");
    test_expect_www("www.a.b/(x)).", "www.a.b/(x)");
    test_expect_www("www.a.b/x.).?)", "www.a.b/x");
    test_expect_www("www.a.b/&hl;", "www.a.b/");
    test_expect_www("www.a.b/x&hl;", "www.a.b/x");
    test_expect_www("www.a.b/x&hl;.", "www.a.b/x");
    test_expect_www("www.a.b/x&hl;)", "www.a.b/x");
    test_expect_www("www.a.b/x)&hl;", "www.a.b/x");
    test_expect_www("www.a.b/x&a;&b;", "www.a.b/x");
    test_expect_www("www.a.b/(x&hl;)", "www.a.b/(x&hl;)");
    /* `&` の後の並びは英数字（数字を含む）で 1 個以上 */
    test_expect_www("www.a.b/x&a1;", "www.a.b/x");
    test_expect_www("www.a.b/x&1;", "www.a.b/x");
    test_expect_www("www.a.b/x&;", "www.a.b/x&;");
    test_expect_www("www.a.b/x&a-b;", "www.a.b/x&a-b;");
    test_expect_www("www.a.b/x&hl=en", "www.a.b/x&hl=en");
    test_expect_www("www.a.b/x&hl=en;", "www.a.b/x&hl=en;");
    test_expect_www("www.a.b/x&hl;y", "www.a.b/x&hl;y");
    /* 末尾の除去はドメインに及ばない */
    test_expect_www("www.a.b_.", NULL);
    test_expect_url("http://a.b.:", 0, "http://a.b", false);
    test_expect_url("http://a.b&c;", 0, "http://a.b", false);
}

/* ---- メールアドレス ---- */

NAOS_TEST(email_spec_examples)
{
    test_expect_emails("foo@bar.baz", "[foo@bar.baz]");
    test_expect_emails("hello@mail+xyz.example isn't valid, but hello+xyz@mail.example is.",
                       "[hello+xyz@mail.example]");
    test_expect_emails("a.b-c_d@a.b", "[a.b-c_d@a.b]");
    test_expect_emails("a.b-c_d@a.b.", "[a.b-c_d@a.b]");
    test_expect_emails("a.b-c_d@a.b-", "");
    test_expect_emails("a.b-c_d@a.b_", "");
}

NAOS_TEST(email_trailing_characters)
{
    test_expect_emails("a@b.c.", "[a@b.c]");
    test_expect_emails("a@b.c..", "[a@b.c]");
    test_expect_emails("a@b.c-", "");
    test_expect_emails("a@b.c_", "");
    test_expect_emails("a@b.c-.", "");
    test_expect_emails("a@b-c.d", "[a@b-c.d]");
    test_expect_emails("a@b_c.d", "[a@b_c.d]");
    test_expect_emails("a@b.c-d", "[a@b.c-d]");
    test_expect_emails("a@b.c1", "[a@b.c1]");
    test_expect_emails("a@b.c, x", "[a@b.c]");
    test_expect_emails("a@b.c/x", "[a@b.c]");
}

NAOS_TEST(email_plus_position)
{
    test_expect_emails("a+b@c.d", "[a+b@c.d]");
    test_expect_emails("+@c.d", "[+@c.d]");
    test_expect_emails("a@b+c.d", "");
    test_expect_emails("a@b.c+d", "[a@b.c]");
    test_expect_emails(".-_+@c.d", "[.-_+@c.d]");
}

NAOS_TEST(email_needs_both_sides)
{
    test_expect_emails("@a.b", "");
    test_expect_emails(" @a.b", "");
    test_expect_emails("a@b", "");
    test_expect_emails("a@", "");
    test_expect_emails("a@.b.c", "");
    test_expect_emails("a@b..c", "");
    test_expect_emails("a@-.b", "[a@-.b]");
    /* 左はアドレスの文字の並びの切れ目まで */
    test_expect_emails("x/a@b.c", "[a@b.c]");
    test_expect_emails("x a@b.c", "[a@b.c]");
    test_expect_emails("\xC3\xA9"
                       "a@b.c",
                       "[a@b.c]");
    /* メールアドレスの区間の文字は ASCII だけ */
    test_expect_emails("\xC3\xA9@a.b", "");
    test_expect_emails("a@b.\xC3\xA9", "");
    test_expect_emails("a@\xC3\xA9.b", "");
    test_expect_emails("a@b.c d@e.f", "[a@b.c][d@e.f]");
}

NAOS_TEST(email_consecutive_at_signs)
{
    test_expect_emails("a@b.c@d.e", "[b.c@d.e]");
    test_expect_emails("a@b@c.d", "[b@c.d]");
    test_expect_emails("a@@b.c", "");
    test_expect_emails("a@b.c@", "");
    test_expect_emails("a@b.c@d", "");
    test_expect_emails("a@b.c@d.e@f.g", "[d.e@f.g]");
}

NAOS_TEST(email_lower_bound_and_invalid_arguments)
{
    const char *text = "x.y@a.b";
    amark_slice_t slice = amark_slice_make(text, strlen(text));
    size_t start = 99;
    size_t end = 99;

    NAOS_CHECK_TRUE(amark_syntax_scan_extended_email(slice, 3, 0, &start, &end));
    NAOS_CHECK_UINT_EQ(0u, start);
    NAOS_CHECK_UINT_EQ(7u, end);
    NAOS_CHECK_TRUE(amark_syntax_scan_extended_email(slice, 3, 2, &start, &end));
    NAOS_CHECK_UINT_EQ(2u, start);
    NAOS_CHECK_UINT_EQ(7u, end);
    NAOS_CHECK_TRUE(amark_syntax_scan_extended_email(slice, 3, 2, NULL, NULL));

    /* 不成立なら出力先を変えない */
    start = 99;
    end = 99;
    NAOS_CHECK_FALSE(amark_syntax_scan_extended_email(slice, 3, 3, &start, &end));
    NAOS_CHECK_FALSE(amark_syntax_scan_extended_email(slice, 3, 4, &start, &end));
    NAOS_CHECK_FALSE(amark_syntax_scan_extended_email(slice, 2, 0, &start, &end));
    NAOS_CHECK_FALSE(amark_syntax_scan_extended_email(slice, 7, 0, &start, &end));
    NAOS_CHECK_FALSE(amark_syntax_scan_extended_email(slice, 100, 0, &start, &end));
    NAOS_CHECK_UINT_EQ(99u, start);
    NAOS_CHECK_UINT_EQ(99u, end);
}

/* ---- 長い入力 ---- */

/* 長い入力の繰り返しの数と作業領域 */
#define TEST_LONG_COUNT 200000u
static char test_long_text[TEST_LONG_COUNT * 16u + 64u];

/* test_long_text の pos に s を書き、書いた後の位置を返す */
static size_t test_put(size_t pos, const char *s)
{
    size_t len = strlen(s);

    memcpy(test_long_text + pos, s, len);
    return pos + len;
}

/* test_long_text の pos に c を count 個書き、書いた後の位置を返す */
static size_t test_put_repeat(size_t pos, char c, size_t count)
{
    memset(test_long_text + pos, c, count);
    return pos + count;
}

/* test_long_text の先頭 len バイトを内容の先頭から URL として走査した終わり。確保しないことも確かめる */
static size_t test_long_url_end(size_t len)
{
    size_t allocations = test_allocator_stats().allocations;
    bool is_www = false;
    size_t end = amark_syntax_scan_extended_url(amark_slice_make(test_long_text, len), 0, &is_www);

    NAOS_CHECK_UINT_EQ(allocations, test_allocator_stats().allocations);
    return end;
}

NAOS_TEST(long_url_parentheses_scan_once)
{
    const size_t n = TEST_LONG_COUNT;
    size_t len;

    /* 多数の `)`: すべて除く */
    len = test_put_repeat(test_put(0, "www.a.b/"), ')', n);
    NAOS_CHECK_UINT_EQ(8u, test_long_url_end(len));

    /* 多数の `(` と末尾の `)`: `)` が多くないので除かない */
    len = test_put(test_put_repeat(test_put(0, "www.a.b/"), '(', n), ")");
    NAOS_CHECK_UINT_EQ(len, test_long_url_end(len));

    /* `(` が n 個、`)` が 2n 個: 対応のない n 個を 1 個ずつ除く */
    len = test_put_repeat(test_put_repeat(test_put(0, "www.a.b/"), '(', n), ')', n * 2u);
    NAOS_CHECK_UINT_EQ(8u + n * 2u, test_long_url_end(len));

    /* `.)` の繰り返し: 句読点と `)` を交互に除く */
    len = test_put(0, "www.a.b/x");
    for (size_t i = 0; i < n; i++)
    {
        len = test_put(len, ".)");
    }
    NAOS_CHECK_UINT_EQ(9u, test_long_url_end(len));
}

NAOS_TEST(long_url_entities_and_domains)
{
    const size_t n = TEST_LONG_COUNT;
    size_t len;
    size_t i;

    /* `&a;` の繰り返し: すべて除く */
    len = test_put(0, "www.a.b/x");
    for (i = 0; i < n; i++)
    {
        len = test_put(len, "&a;");
    }
    NAOS_CHECK_UINT_EQ(9u, test_long_url_end(len));

    /* 長い英数字の後の `;`（`&` がない）: 除かない */
    len = test_put(test_put_repeat(test_put(0, "www.a.b/"), 'a', n), ";");
    NAOS_CHECK_UINT_EQ(len, test_long_url_end(len));

    /* `&` と長い英数字と `;`: まとめて除く */
    len = test_put(test_put_repeat(test_put(0, "www.a.b/x&"), 'a', n), ";");
    NAOS_CHECK_UINT_EQ(9u, test_long_url_end(len));

    /* 区間の多い長いドメイン */
    len = test_put(0, "www.");
    for (i = 0; i < n; i++)
    {
        len = test_put(len, "a_.");
    }
    len = test_put(len, "b.c");
    NAOS_CHECK_UINT_EQ(len, test_long_url_end(len));

    /* 区間の多いドメインでは最後の 2 区間の `_` を許す */
    len = test_put(len - 3u, "b_.c");
    NAOS_CHECK_UINT_EQ(len, test_long_url_end(len));

    /* ASCII でない文字の長い区間 */
    len = test_put(0, "http://");
    for (i = 0; i < n; i++)
    {
        len = test_put(len, "\xE4\xBE\x8B");
    }
    len = test_put(len, ".jp");
    NAOS_CHECK_UINT_EQ(len, test_long_url_end(len));

    /* 非常に長い区間 1 個（`.` がない） */
    len = test_put_repeat(test_put(0, "http://"), 'a', n);
    NAOS_CHECK_UINT_EQ(0u, test_long_url_end(len));
}

/*
 * インライン構文と同じ呼び方で、test_long_text の先頭 len バイトの全位置を試す: トリガーの文字（`w`、`h`、`H`、`f`、
 * `F`）が始められる位置にあれば URL を走査し、成立すればその終わりへ、しなければ次の位置へ進む。成立した数を
 * 返し、最初に成立した終わりを first_end に書く。確保しないことも確かめる
 */
static size_t test_scan_all_starts(size_t len, size_t *first_end)
{
    amark_slice_t slice = amark_slice_make(test_long_text, len);
    size_t allocations = test_allocator_stats().allocations;
    size_t links = 0;
    size_t pos = 0;

    *first_end = 0;
    while (pos < len)
    {
        char c = test_long_text[pos];
        size_t end = 0;

        if (((c == 'w') || (c == 'h') || (c == 'H') || (c == 'f') || (c == 'F')) &&
            amark_syntax_autolink_can_start(slice, pos))
        {
            end = amark_syntax_scan_extended_url(slice, pos, NULL);
        }

        if (end == 0)
        {
            pos++;
            continue;
        }

        if (links == 0)
        {
            *first_end = end;
        }

        links++;
        pos = end;
    }

    NAOS_CHECK_UINT_EQ(allocations, test_allocator_stats().allocations);
    return links;
}

NAOS_TEST(long_url_all_start_positions)
{
    const size_t n = TEST_LONG_COUNT;
    size_t first_end = 0;
    size_t len;
    size_t i;

    /* `www._` の繰り返し: どの `_` の後も始められるが、最初の走査が全体を読んでリンクになる（末尾の `._` は除く） */
    len = 0;
    for (i = 0; i < n; i++)
    {
        len = test_put(len, "www._");
    }
    NAOS_CHECK_UINT_EQ(1u, test_scan_all_starts(len, &first_end));
    NAOS_CHECK_UINT_EQ(len - 2u, first_end);

    /* `www.a_` の繰り返し（末尾の `_` は除く） */
    len = 0;
    for (i = 0; i < n; i++)
    {
        len = test_put(len, "www.a_");
    }
    NAOS_CHECK_UINT_EQ(1u, test_scan_all_starts(len, &first_end));
    NAOS_CHECK_UINT_EQ(len - 1u, first_end);

    /* 先頭が始められない位置で、2 番目の開始位置から全体がリンクになる */
    len = test_put(0, "x");
    for (i = 0; i < n; i++)
    {
        len = test_put(len, "www._");
    }
    NAOS_CHECK_UINT_EQ(1u, test_scan_all_starts(len, &first_end));
    NAOS_CHECK_UINT_EQ(len - 2u, first_end);

    /* リンクにならない開始位置の並び（`www.` の後に区間がない、`.` のないスキーム） */
    len = 0;
    for (i = 0; i < n; i++)
    {
        len = test_put(len, " www. http://a");
    }
    NAOS_CHECK_UINT_EQ(0u, test_scan_all_starts(len, &first_end));
}

NAOS_TEST(long_email_inputs)
{
    const size_t n = TEST_LONG_COUNT;
    amark_slice_t slice;
    size_t allocations;
    size_t start = 0;
    size_t end = 0;
    size_t len;
    size_t count;
    size_t i;

    /* 長い左と長い右 */
    len = test_put_repeat(0, 'a', n);
    len = test_put(len, "@");
    for (i = 0; i < n; i++)
    {
        len = test_put(len, "b.");
    }
    len = test_put(len, "c");
    slice = amark_slice_make(test_long_text, len);
    allocations = test_allocator_stats().allocations;
    NAOS_CHECK_TRUE(amark_syntax_scan_extended_email(slice, n, 0, &start, &end));
    NAOS_CHECK_UINT_EQ(0u, start);
    NAOS_CHECK_UINT_EQ(len, end);
    NAOS_CHECK_UINT_EQ(allocations, test_allocator_stats().allocations);

    /* `a@b.` の繰り返し（どれも次の `@` に譲り、最後だけ成立）と `@` の並び: 後処理と同じ順に全部の `@` を走査する */
    len = 0;
    for (i = 0; i < n; i++)
    {
        len = test_put(len, "a@b.");
    }
    len = test_put(len, "c");
    len = test_put_repeat(len, '@', n);
    slice = amark_slice_make(test_long_text, len);
    count = 0;
    for (i = 0; i < len; i++)
    {
        if ((test_long_text[i] == '@') && amark_syntax_scan_extended_email(slice, i, 0, &start, &end))
        {
            count++;
        }
    }
    NAOS_CHECK_UINT_EQ(0u, count);
    NAOS_CHECK_UINT_EQ(allocations, test_allocator_stats().allocations);
}

/* ---- 規則（syntax_extended_autolink.c）: 生成関数 ---- */

/* 文字列リテラルの slice */
#define SLICE(s) amark_slice_make((s), sizeof(s) - 1)

NAOS_TEST(create_rejects_null_and_reports_no_memory)
{
    amark_extension_t *ext = (amark_extension_t *)&ext;

    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_syntax_extended_autolink_create(NULL));

    test_allocator_fail_after(0);
    NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, amark_syntax_extended_autolink_create(&ext));
    test_allocator_never_fail();
    NAOS_CHECK_TRUE(ext == (amark_extension_t *)&ext);
}

/* 拡張名を持ち、新しいノード種別を登録しない。方言に追加して拡張名で外せる */
NAOS_TEST(create_defines_no_node_kind)
{
    amark_extension_t *ext = NULL;
    amark_dialect_t *dialect = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_extended_autolink_create(&ext));
    NAOS_CHECK_TRUE(amark_slice_equal(SLICE(AMARK_SYNTAX_EXTENDED_AUTOLINK_NAME), amark_extension_get_name(ext)));
    NAOS_CHECK_UINT_EQ(0u, amark_extension_get_kind_count(ext));

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_dialect_create(&dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, ext));
    NAOS_CHECK_TRUE(amark_dialect_find_extension(dialect, SLICE(AMARK_SYNTAX_EXTENDED_AUTOLINK_NAME)) == ext);
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_dialect_remove_extension(dialect, SLICE(AMARK_SYNTAX_EXTENDED_AUTOLINK_NAME)));
    NAOS_CHECK_NULL(amark_dialect_find_extension(dialect, SLICE(AMARK_SYNTAX_EXTENDED_AUTOLINK_NAME)));

    amark_dialect_destroy(dialect);
}

/* ---- 規則: URL のインライン構文 ---- */

/* CommonMark 方言を作り、with_rule なら拡張オートリンクの規則を足す */
static amark_dialect_t *test_dialect(bool with_rule)
{
    amark_dialect_t *dialect = NULL;
    amark_extension_t *ext = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_dialect_create(&dialect));
    if (with_rule)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_extended_autolink_create(&ext));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, ext));
    }

    return dialect;
}

/* dialect で input の先頭 len バイトを解析した文書。bytewise なら 1 バイトずつ供給する */
static amark_node_t *test_parse(amark_dialect_t *dialect, const char *input, size_t len, bool bytewise)
{
    amark_parser_t *parser = NULL;
    amark_node_t *doc = NULL;
    size_t i;

    if (!bytewise)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(dialect, input, len, NULL, &doc));
        return doc;
    }

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_create(dialect, NULL, &parser));
    for (i = 0; i < len; i++)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, input + i, 1));
    }
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_finish(parser, &doc));
    amark_parser_destroy(parser);

    return doc;
}

/* dialect で input を解析したダンプ。test_tree_dump_free で解放する */
static char *test_dump(amark_dialect_t *dialect, const char *input, bool bytewise)
{
    amark_node_t *doc = test_parse(dialect, input, strlen(input), bytewise);
    char *dump = test_tree_dump_create(doc);

    NAOS_REQUIRE_NOT_NULL(dump);
    amark_node_destroy(doc);

    return dump;
}

/*
 * input を拡張オートリンクを足した CommonMark 方言で解析したダンプが、一括でも 1 バイトずつの供給でも expected と
 * 一致する。規則を足さない方言（CommonMark 方言）のダンプは without（NULL なら expected）と一致する
 */
static void test_expect(const char *input, const char *expected, const char *without)
{
    amark_dialect_t *with_rule = test_dialect(true);
    amark_dialect_t *without_rule = test_dialect(false);
    char *dump;

    dump = test_dump(with_rule, input, false);
    NAOS_CHECK_STR_EQ(expected, dump);
    test_tree_dump_free(dump);

    dump = test_dump(with_rule, input, true);
    NAOS_CHECK_STR_EQ(expected, dump);
    test_tree_dump_free(dump);

    dump = test_dump(without_rule, input, false);
    NAOS_CHECK_STR_EQ((without != NULL) ? without : expected, dump);
    test_tree_dump_free(dump);

    amark_dialect_destroy(without_rule);
    amark_dialect_destroy(with_rule);
}

/* GFM 仕様の autolink の例のうち URL の 8 例（spec-0.29.0.gfm.14.txt の 6.9 Autolinks (extension)） */
NAOS_TEST(rule_spec_url_examples)
{
    test_expect("www.commonmark.org\n",
                "(document (paragraph (link url=\"http://www.commonmark.org\" (text \"www.commonmark.org\"))))",
                "(document (paragraph (text \"www.commonmark.org\")))");

    test_expect("Visit www.commonmark.org/help for more information.\n",
                "(document (paragraph (text \"Visit \") (link url=\"http://www.commonmark.org/help\" "
                "(text \"www.commonmark.org/help\")) (text \" for more information.\")))",
                "(document (paragraph (text \"Visit www.commonmark.org/help for more information.\")))");

    test_expect("Visit www.commonmark.org.\n\nVisit www.commonmark.org/a.b.\n",
                "(document (paragraph (text \"Visit \") (link url=\"http://www.commonmark.org\" "
                "(text \"www.commonmark.org\")) (text \".\")) (paragraph (text \"Visit \") "
                "(link url=\"http://www.commonmark.org/a.b\" (text \"www.commonmark.org/a.b\")) (text \".\")))",
                "(document (paragraph (text \"Visit www.commonmark.org.\")) "
                "(paragraph (text \"Visit www.commonmark.org/a.b.\")))");

    test_expect("www.google.com/search?q=Markup+(business)\n\n"
                "www.google.com/search?q=Markup+(business)))\n\n"
                "(www.google.com/search?q=Markup+(business))\n\n"
                "(www.google.com/search?q=Markup+(business)\n",
                "(document "
                "(paragraph (link url=\"http://www.google.com/search?q=Markup+(business)\" "
                "(text \"www.google.com/search?q=Markup+(business)\"))) "
                "(paragraph (link url=\"http://www.google.com/search?q=Markup+(business)\" "
                "(text \"www.google.com/search?q=Markup+(business)\")) (text \"))\")) "
                "(paragraph (text \"(\") (link url=\"http://www.google.com/search?q=Markup+(business)\" "
                "(text \"www.google.com/search?q=Markup+(business)\")) (text \")\")) "
                "(paragraph (text \"(\") (link url=\"http://www.google.com/search?q=Markup+(business)\" "
                "(text \"www.google.com/search?q=Markup+(business)\"))))",
                "(document (paragraph (text \"www.google.com/search?q=Markup+(business)\")) "
                "(paragraph (text \"www.google.com/search?q=Markup+(business)))\")) "
                "(paragraph (text \"(www.google.com/search?q=Markup+(business))\")) "
                "(paragraph (text \"(www.google.com/search?q=Markup+(business)\")))");

    test_expect("www.google.com/search?q=(business))+ok\n",
                "(document (paragraph (link url=\"http://www.google.com/search?q=(business))+ok\" "
                "(text \"www.google.com/search?q=(business))+ok\"))))",
                "(document (paragraph (text \"www.google.com/search?q=(business))+ok\")))");

    test_expect("www.google.com/search?q=commonmark&hl=en\n\nwww.google.com/search?q=commonmark&hl;\n",
                "(document (paragraph (link url=\"http://www.google.com/search?q=commonmark&hl=en\" "
                "(text \"www.google.com/search?q=commonmark&hl=en\"))) "
                "(paragraph (link url=\"http://www.google.com/search?q=commonmark\" "
                "(text \"www.google.com/search?q=commonmark\")) (text \"&hl;\")))",
                "(document (paragraph (text \"www.google.com/search?q=commonmark&hl=en\")) "
                "(paragraph (text \"www.google.com/search?q=commonmark&hl;\")))");

    test_expect("www.commonmark.org/he<lp\n",
                "(document (paragraph (link url=\"http://www.commonmark.org/he\" (text \"www.commonmark.org/he\")) "
                "(text \"<lp\")))",
                "(document (paragraph (text \"www.commonmark.org/he<lp\")))");

    test_expect("http://commonmark.org\n\n(Visit https://encrypted.google.com/search?q=Markup+(business))\n\n"
                "Anonymous FTP is available at ftp://foo.bar.baz.\n",
                "(document (paragraph (link url=\"http://commonmark.org\" (text \"http://commonmark.org\"))) "
                "(paragraph (text \"(Visit \") (link url=\"https://encrypted.google.com/search?q=Markup+(business)\" "
                "(text \"https://encrypted.google.com/search?q=Markup+(business)\")) (text \")\")) "
                "(paragraph (text \"Anonymous FTP is available at \") (link url=\"ftp://foo.bar.baz\" "
                "(text \"ftp://foo.bar.baz\")) (text \".\")))",
                "(document (paragraph (text \"http://commonmark.org\")) "
                "(paragraph (text \"(Visit https://encrypted.google.com/search?q=Markup+(business))\")) "
                "(paragraph (text \"Anonymous FTP is available at ftp://foo.bar.baz.\")))");
}

/* 直前の文字の条件: 内容の先頭、空白、`*`、`_`、`~`、`(` の後だけで始められる（要件 6.1、6.11） */
NAOS_TEST(rule_preceding_character_condition)
{
    test_expect("a\nwww.a.b\n",
                "(document (paragraph (text \"a\") (soft_break) (link url=\"http://www.a.b\" (text \"www.a.b\"))))",
                "(document (paragraph (text \"a\") (soft_break) (text \"www.a.b\")))");
    test_expect("a www.a.b\n", "(document (paragraph (text \"a \") (link url=\"http://www.a.b\" (text \"www.a.b\"))))",
                "(document (paragraph (text \"a www.a.b\")))");
    test_expect("a\twww.a.b\n",
                "(document (paragraph (text \"a\\t\") (link url=\"http://www.a.b\" (text \"www.a.b\"))))",
                "(document (paragraph (text \"a\\twww.a.b\")))");
    test_expect("~www.a.b~\n",
                "(document (paragraph (text \"~\") (link url=\"http://www.a.b\" (text \"www.a.b\")) (text \"~\")))",
                "(document (paragraph (text \"~www.a.b~\")))");
    test_expect("(http://a.b)\n",
                "(document (paragraph (text \"(\") (link url=\"http://a.b\" (text \"http://a.b\")) (text \")\")))",
                "(document (paragraph (text \"(http://a.b)\")))");
    test_expect("a_ftp://a.b\n", "(document (paragraph (text \"a_\") (link url=\"ftp://a.b\" (text \"ftp://a.b\"))))",
                "(document (paragraph (text \"a_ftp://a.b\")))");
    test_expect("a*HTTPS://a.b\n",
                "(document (paragraph (text \"a*\") (link url=\"HTTPS://a.b\" (text \"HTTPS://a.b\"))))",
                "(document (paragraph (text \"a*HTTPS://a.b\")))");

    /* それ以外の文字の後では始めない */
    test_expect("awww.a.b\n", "(document (paragraph (text \"awww.a.b\")))", NULL);
    test_expect("xhttp://a.b\n", "(document (paragraph (text \"xhttp://a.b\")))", NULL);
    test_expect(".www.a.b \"www.a.b -www.a.b [www.a.b /http://a.b\n",
                "(document (paragraph (text \".www.a.b \\\"www.a.b -www.a.b [www.a.b /http://a.b\")))", NULL);
    test_expect("1www.a.b ,www.a.b )www.a.b\n", "(document (paragraph (text \"1www.a.b ,www.a.b )www.a.b\")))", NULL);

    /* 接頭辞の条件（`www.` は小文字だけ、ドメインに `.` が要る） */
    test_expect("WWW.a.b www.a http://a\n",
                "(document (paragraph (text \"WWW.a.b \") (link url=\"http://www.a\" (text \"www.a\")) "
                "(text \" http://a\")))",
                "(document (paragraph (text \"WWW.a.b www.a http://a\")))");
}

/* エスケープと文字参照で作った文字列は拡張オートリンクにならない */
NAOS_TEST(rule_escapes_and_entities_stay_text)
{
    test_expect("www\\.a.b\n", "(document (paragraph (text \"www.a.b\")))", NULL);
    test_expect("&#119;ww.a.b\n", "(document (paragraph (text \"www.a.b\")))", NULL);
    test_expect("\\www.a.b\n", "(document (paragraph (text \"\\\\www.a.b\")))", NULL);
}

/* 強調の中の URL。`_www.a.b_` はドメインの直後の `_` が最後の区間に入るので強調だけ（仕様の解釈の記録） */
NAOS_TEST(rule_urls_inside_emphasis)
{
    test_expect("*www.a.b*\n", "(document (paragraph (emphasis (link url=\"http://www.a.b\" (text \"www.a.b\")))))",
                "(document (paragraph (emphasis (text \"www.a.b\"))))");
    test_expect("**http://a.b/c**\n",
                "(document (paragraph (strong (link url=\"http://a.b/c\" (text \"http://a.b/c\")))))",
                "(document (paragraph (strong (text \"http://a.b/c\"))))");
    test_expect("a *b www.a.b/c* d\n",
                "(document (paragraph (text \"a \") (emphasis (text \"b \") (link url=\"http://www.a.b/c\" "
                "(text \"www.a.b/c\"))) (text \" d\")))",
                "(document (paragraph (text \"a \") (emphasis (text \"b www.a.b/c\")) (text \" d\")))");
    test_expect("_www.a.b_\n", "(document (paragraph (emphasis (text \"www.a.b\"))))", NULL);
    test_expect("_www.a.b/c_\n",
                "(document (paragraph (emphasis (link url=\"http://www.a.b/c\" (text \"www.a.b/c\")))))",
                "(document (paragraph (emphasis (text \"www.a.b/c\"))))");
}

/* コードスパン、`<` `>` のオートリンク、生 HTML の中では作らない */
NAOS_TEST(rule_not_inside_code_spans_autolinks_or_raw_html)
{
    test_expect("`www.a.b`\n", "(document (paragraph (code \"www.a.b\")))", NULL);
    test_expect("` http://a.b `\n", "(document (paragraph (code \"http://a.b\")))", NULL);
    test_expect("<http://a.b>\n", "(document (paragraph (link url=\"http://a.b\" (text \"http://a.b\"))))", NULL);
    test_expect("<www.a.b>\n", "(document (paragraph (text \"<www.a.b>\")))", NULL);
    test_expect("<a href=\"http://a.b\">x</a>\n",
                "(document (paragraph (html_inline \"<a href=\\\"http://a.b\\\">\") (text \"x\") "
                "(html_inline \"</a>\")))",
                NULL);
    test_expect("a <span title=\" www.a.b\">\n",
                "(document (paragraph (text \"a \") (html_inline \"<span title=\\\" www.a.b\\\">\")))", NULL);
}

/*
 * 開いたブラケット（`[` か `![`。有効・無効を問わず、閉じられずに残ったものを含む）がある間は URL を作らない。
 * URL が `](宛先)` を飲み込んで外側のリンクや画像を壊さないため（要件 6.12、仕様の解釈の記録: リンクの中。
 * 期待値は cmark-gfm -e autolink と同じ木）
 */
NAOS_TEST(rule_not_inside_brackets)
{
    test_expect("[x www.a.b](c)\n", "(document (paragraph (link url=\"c\" (text \"x www.a.b\"))))", NULL);
    test_expect("[x http://a.b](c)\n", "(document (paragraph (link url=\"c\" (text \"x http://a.b\"))))", NULL);
    test_expect("![x www.a.b](c)\n", "(document (paragraph (image url=\"c\" (text \"x www.a.b\"))))", NULL);
    test_expect("[x *www.a.b*](c)\n",
                "(document (paragraph (link url=\"c\" (text \"x \") (emphasis (text \"www.a.b\")))))", NULL);
    test_expect("[www.a.b x](c)\n", "(document (paragraph (link url=\"c\" (text \"www.a.b x\"))))", NULL);
    test_expect("[see https://example.com/x](https://example.com/x)\n",
                "(document (paragraph (link url=\"https://example.com/x\" (text \"see https://example.com/x\"))))",
                NULL);

    /* 閉じられずに残った外側の `[` の後も作らない */
    test_expect("[a [b www.a.b](c)\n", "(document (paragraph (text \"[a \") (link url=\"c\" (text \"b www.a.b\"))))",
                NULL);
    test_expect("[a [b](c) www.a.b\n",
                "(document (paragraph (text \"[a \") (link url=\"c\" (text \"b\")) (text \" www.a.b\")))", NULL);

    /* 一致しない `]` で除かれたブラケットの中は作らず、除かれた後なら作る */
    test_expect("[x www.a.b]\n", "(document (paragraph (text \"[x www.a.b]\")))", NULL);
    test_expect("[x www.a.b] [y](z)\n", "(document (paragraph (text \"[x www.a.b] \") (link url=\"z\" (text \"y\"))))",
                NULL);
    test_expect("[a] www.a.b\n",
                "(document (paragraph (text \"[a] \") (link url=\"http://www.a.b\" (text \"www.a.b\"))))",
                "(document (paragraph (text \"[a] www.a.b\")))");
}

/* 確保の失敗は AMARK_ERROR_NO_MEMORY になり、漏れない */
NAOS_TEST(rule_allocation_failure)
{
    static const char input[] = "a www.a.b/c *http://d.e* f\n";
    amark_dialect_t *dialect = test_dialect(true);
    amark_node_t *doc = NULL;
    size_t fail_at;
    bool succeeded = false;

    for (fail_at = 0; !succeeded; fail_at++)
    {
        amark_error_t err;

        doc = NULL;
        test_allocator_fail_after(fail_at);
        err = amark_parser_parse(dialect, input, sizeof(input) - 1, NULL, &doc);
        test_allocator_never_fail();
        if (err == AMARK_OK)
        {
            succeeded = true;
            amark_node_destroy(doc);
        }
        else
        {
            NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, err);
            NAOS_CHECK_NULL(doc);
        }
    }

    amark_dialect_destroy(dialect);
}

/* ---- 規則: メールアドレスの後処理 ---- */

/* node の部分木に、内容が空の TEXT も、兄弟として隣接する TEXT もない */
static void test_check_texts(const amark_node_t *node)
{
    const amark_node_t *child;
    bool previous_is_text = false;

    for (child = amark_node_get_first_child(node); child != NULL; child = amark_node_get_next(child))
    {
        bool is_text = (amark_node_get_type(child) == AMARK_NODE_TEXT);

        if (is_text)
        {
            NAOS_CHECK_UINT_NE(0u, amark_node_get_literal(child).len);
            NAOS_CHECK_FALSE(previous_is_text);
        }

        previous_is_text = is_text;
        test_check_texts(child);
    }
}

/* test_expect に加え、規則を足した方言の木に空のテキストと隣接するテキストがない */
static void test_expect_email(const char *input, const char *expected, const char *without)
{
    amark_dialect_t *dialect = test_dialect(true);
    amark_node_t *doc = test_parse(dialect, input, strlen(input), false);

    test_check_texts(doc);
    amark_node_destroy(doc);
    amark_dialect_destroy(dialect);

    test_expect(input, expected, without);
}

/* GFM 仕様の autolink の例のうちメールアドレスの 3 例（spec-0.29.0.gfm.14.txt の 6.9 Autolinks (extension)） */
NAOS_TEST(rule_spec_email_examples)
{
    test_expect_email("foo@bar.baz\n",
                      "(document (paragraph (link url=\"mailto:foo@bar.baz\" (text \"foo@bar.baz\"))))",
                      "(document (paragraph (text \"foo@bar.baz\")))");

    test_expect_email("hello@mail+xyz.example isn't valid, but hello+xyz@mail.example is.\n",
                      "(document (paragraph (text \"hello@mail+xyz.example isn't valid, but \") "
                      "(link url=\"mailto:hello+xyz@mail.example\" (text \"hello+xyz@mail.example\")) "
                      "(text \" is.\")))",
                      "(document (paragraph (text \"hello@mail+xyz.example isn't valid, but "
                      "hello+xyz@mail.example is.\")))");

    test_expect_email("a.b-c_d@a.b\n\na.b-c_d@a.b.\n\na.b-c_d@a.b-\n\na.b-c_d@a.b_\n",
                      "(document (paragraph (link url=\"mailto:a.b-c_d@a.b\" (text \"a.b-c_d@a.b\"))) "
                      "(paragraph (link url=\"mailto:a.b-c_d@a.b\" (text \"a.b-c_d@a.b\")) (text \".\")) "
                      "(paragraph (text \"a.b-c_d@a.b-\")) (paragraph (text \"a.b-c_d@a.b_\")))",
                      "(document (paragraph (text \"a.b-c_d@a.b\")) (paragraph (text \"a.b-c_d@a.b.\")) "
                      "(paragraph (text \"a.b-c_d@a.b-\")) (paragraph (text \"a.b-c_d@a.b_\")))");
}

/*
 * リンクのテキストの中（LINK の子孫）、コードスパン、生 HTML、`<` `>` のオートリンクの中のアドレスはそのまま
 * （要件 6.12）。画像の説明は LINK の子孫でないので対象になる（cmark-gfm -e autolink と同じ木）
 */
NAOS_TEST(rule_email_not_inside_links_code_or_raw_html)
{
    test_expect_email("[www.a.b x](c)\n", "(document (paragraph (link url=\"c\" (text \"www.a.b x\"))))", NULL);
    test_expect_email("[a@b.c](d)\n", "(document (paragraph (link url=\"d\" (text \"a@b.c\"))))", NULL);
    test_expect_email("[x *a@b.c* y](d)\n",
                      "(document (paragraph (link url=\"d\" (text \"x \") (emphasis (text \"a@b.c\")) (text \" y\"))))",
                      NULL);
    test_expect_email("www.a.b/a@b.c\n",
                      "(document (paragraph (link url=\"http://www.a.b/a@b.c\" (text \"www.a.b/a@b.c\"))))",
                      "(document (paragraph (text \"www.a.b/a@b.c\")))");
    test_expect_email("`a@b.c` <span x=\"a@b.c\">\n",
                      "(document (paragraph (code \"a@b.c\") (text \" \") (html_inline \"<span x=\\\"a@b.c\\\">\")))",
                      NULL);
    test_expect_email("<a@b.c>\n", "(document (paragraph (link url=\"mailto:a@b.c\" (text \"a@b.c\"))))", NULL);
    test_expect_email("![a@b.c](d)\n",
                      "(document (paragraph (image url=\"d\" (link url=\"mailto:a@b.c\" (text \"a@b.c\")))))",
                      "(document (paragraph (image url=\"d\" (text \"a@b.c\"))))");
}

/* 連続する `@`、1 つの段落の複数のアドレス、強調・URL との並び、エスケープと文字参照の後のアドレス */
NAOS_TEST(rule_email_consecutive_and_multiple_addresses)
{
    test_expect_email("a@b.c@d.e\n",
                      "(document (paragraph (text \"a@\") (link url=\"mailto:b.c@d.e\" (text \"b.c@d.e\"))))",
                      "(document (paragraph (text \"a@b.c@d.e\")))");
    test_expect_email("x a@b.c y d@e.f z\n",
                      "(document (paragraph (text \"x \") (link url=\"mailto:a@b.c\" (text \"a@b.c\")) (text \" y \") "
                      "(link url=\"mailto:d@e.f\" (text \"d@e.f\")) (text \" z\")))",
                      "(document (paragraph (text \"x a@b.c y d@e.f z\")))");
    test_expect_email("a@b.c+d@e.f\n",
                      "(document (paragraph (link url=\"mailto:a@b.c\" (text \"a@b.c\")) "
                      "(link url=\"mailto:+d@e.f\" (text \"+d@e.f\"))))",
                      "(document (paragraph (text \"a@b.c+d@e.f\")))");
    test_expect_email("*a@b.c*x@y.z\n",
                      "(document (paragraph (emphasis (link url=\"mailto:a@b.c\" (text \"a@b.c\"))) "
                      "(link url=\"mailto:x@y.z\" (text \"x@y.z\"))))",
                      "(document (paragraph (emphasis (text \"a@b.c\")) (text \"x@y.z\")))");
    test_expect_email("a@b.c www.x.y d@e.f\n",
                      "(document (paragraph (link url=\"mailto:a@b.c\" (text \"a@b.c\")) (text \" \") "
                      "(link url=\"http://www.x.y\" (text \"www.x.y\")) (text \" \") "
                      "(link url=\"mailto:d@e.f\" (text \"d@e.f\"))))",
                      "(document (paragraph (text \"a@b.c www.x.y d@e.f\")))");
    test_expect_email("a@b.c\nd@e.f\n",
                      "(document (paragraph (link url=\"mailto:a@b.c\" (text \"a@b.c\")) (soft_break) "
                      "(link url=\"mailto:d@e.f\" (text \"d@e.f\"))))",
                      "(document (paragraph (text \"a@b.c\") (soft_break) (text \"d@e.f\")))");
    test_expect_email("a\\@b.c x&#64;b.c\n",
                      "(document (paragraph (link url=\"mailto:a@b.c\" (text \"a@b.c\")) (text \" \") "
                      "(link url=\"mailto:x@b.c\" (text \"x@b.c\"))))",
                      "(document (paragraph (text \"a@b.c x@b.c\")))");
    test_expect_email("# a@b.c\n\n> x a@b.c\n",
                      "(document (heading level=1 (link url=\"mailto:a@b.c\" (text \"a@b.c\"))) "
                      "(block_quote (paragraph (text \"x \") (link url=\"mailto:a@b.c\" (text \"a@b.c\")))))",
                      "(document (heading level=1 (text \"a@b.c\")) (block_quote (paragraph (text \"x a@b.c\"))))");
    test_expect_email("a@b @c.d a@.b\n", "(document (paragraph (text \"a@b @c.d a@.b\")))", NULL);

    /*
     * 成立しなかった `@` の右で読んだ文字も次のアドレスのローカル部に入る（仕様の解釈の記録: 成立しなかった `@` の後の
     * メールアドレスの始まり。cmark-gfm は `.@c.d`、`..c@d.e` をリンクにする）
     */
    test_expect_email("a@b.@c.d\n",
                      "(document (paragraph (text \"a@\") (link url=\"mailto:b.@c.d\" (text \"b.@c.d\"))))",
                      "(document (paragraph (text \"a@b.@c.d\")))");
    test_expect_email("a@b..c@d.e\n",
                      "(document (paragraph (text \"a@\") (link url=\"mailto:b..c@d.e\" (text \"b..c@d.e\"))))",
                      "(document (paragraph (text \"a@b..c@d.e\")))");
}

/* 後処理の確保の失敗は AMARK_ERROR_NO_MEMORY になり、漏れない。成功すれば木は完全 */
NAOS_TEST(rule_email_allocation_failure)
{
    static const char input[] = "x a@b.c y *d@e.f* g@h.i\n";
    static const char expected[] =
        "(document (paragraph (text \"x \") (link url=\"mailto:a@b.c\" (text \"a@b.c\")) (text \" y \") "
        "(emphasis (link url=\"mailto:d@e.f\" (text \"d@e.f\"))) (text \" \") "
        "(link url=\"mailto:g@h.i\" (text \"g@h.i\"))))";
    amark_dialect_t *dialect = test_dialect(true);
    amark_node_t *doc = NULL;
    size_t fail_at;
    bool succeeded = false;

    for (fail_at = 0; !succeeded; fail_at++)
    {
        amark_error_t err;

        doc = NULL;
        test_allocator_fail_after(fail_at);
        err = amark_parser_parse(dialect, input, sizeof(input) - 1, NULL, &doc);
        test_allocator_never_fail();
        if (err == AMARK_OK)
        {
            char *dump = test_tree_dump_create(doc);

            succeeded = true;
            NAOS_REQUIRE_NOT_NULL(dump);
            NAOS_CHECK_STR_EQ(expected, dump);
            test_tree_dump_free(dump);
            amark_node_destroy(doc);
        }
        else
        {
            NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, err);
            NAOS_CHECK_NULL(doc);
        }
    }

    amark_dialect_destroy(dialect);
}

/* 実際の解析で長い入力を処理する時間の上限（秒）。線形なら十分に小さい */
#define TEST_RULE_SECONDS_LIMIT 5.0

/*
 * test_long_text の先頭 len バイトを拡張オートリンクを足した方言で解析し、文書の直下の段落の子の LINK の数を返す。
 * 解析の CPU 時間が上限以内であることも確かめる
 */
static size_t test_parse_long(size_t len)
{
    amark_dialect_t *dialect = test_dialect(true);
    amark_node_t *doc;
    amark_node_t *child;
    size_t links = 0;
    clock_t begin = clock();
    double seconds;

    doc = test_parse(dialect, test_long_text, len, false);
    seconds = (double)(clock() - begin) / (double)CLOCKS_PER_SEC;
    NAOS_CHECK_TRUE(seconds < TEST_RULE_SECONDS_LIMIT);

    for (child = amark_node_get_first_child(amark_node_get_first_child(doc)); child != NULL;
         child = amark_node_get_next(child))
    {
        if (amark_node_get_type(child) == AMARK_NODE_LINK)
        {
            links++;
        }
    }

    amark_node_destroy(doc);
    amark_dialect_destroy(dialect);

    return links;
}

/* 開始位置ごとに URL を試す入力を、実際の解析で入力長に比例する時間で処理する（要件 12.1） */
NAOS_TEST(rule_long_inputs_every_start_position)
{
    const size_t n = TEST_LONG_COUNT;
    size_t len;
    size_t i;

    /* `www._` の繰り返し: どの `_` の後も始められるが、最初の走査が全体をリンクにする */
    len = 0;
    for (i = 0; i < n; i++)
    {
        len = test_put(len, "www._");
    }
    NAOS_CHECK_UINT_EQ(1u, test_parse_long(len));

    /* リンクにならない開始位置の並び */
    len = 0;
    for (i = 0; i < n; i++)
    {
        len = test_put(len, " www. http://a");
    }
    NAOS_CHECK_UINT_EQ(0u, test_parse_long(len));

    /* 多数のリンク */
    len = 0;
    for (i = 0; i < n; i++)
    {
        len = test_put(len, "(www.a.b) ");
    }
    NAOS_CHECK_UINT_EQ(n, test_parse_long(len));

    /* 始められない位置の `w` の並び */
    len = test_put_repeat(0, 'w', n * 4u);
    NAOS_CHECK_UINT_EQ(0u, test_parse_long(len));
}

/* 1 つのテキストの多数のアドレスと多数の `@` を、実際の解析で入力長に比例する時間で処理する（要件 12.1） */
NAOS_TEST(rule_email_long_inputs)
{
    const size_t n = 100000u;
    size_t len;
    size_t i;

    /* 1 つのテキストの多数のアドレス */
    len = 0;
    for (i = 0; i < n; i++)
    {
        len = test_put(len, "a@b.c ");
    }
    NAOS_CHECK_UINT_EQ(n, test_parse_long(len));

    /* `@` の並び */
    len = test_put_repeat(0, '@', n / 2u);
    NAOS_CHECK_UINT_EQ(0u, test_parse_long(len));

    /* `a@` の繰り返しと `.b` の繰り返し: どの `@` も成立しない */
    len = 0;
    for (i = 0; i < n; i++)
    {
        len = test_put(len, "a@");
    }
    for (i = 0; i < n; i++)
    {
        len = test_put(len, ".b");
    }
    NAOS_CHECK_UINT_EQ(0u, test_parse_long(len));

    /* `a@b.` の繰り返し: どれも次の `@` に譲り、最後だけ成立する */
    len = 0;
    for (i = 0; i < n; i++)
    {
        len = test_put(len, "a@b.");
    }
    len = test_put(len, "c");
    NAOS_CHECK_UINT_EQ(1u, test_parse_long(len));

    /* 長い左と長い右 */
    len = test_put_repeat(0, 'a', n);
    len = test_put(len, "@");
    for (i = 0; i < n; i++)
    {
        len = test_put(len, "b.");
    }
    len = test_put(len, "c");
    NAOS_CHECK_UINT_EQ(1u, test_parse_long(len));
}

/* clang-format off */
NAOS_SUITE(syntax_extended_autolink_scan,
    NAOS_SET_SETUP(install_allocator),
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(can_start_at_content_start_whitespace_and_delimiters),
    NAOS_ADD_TEST(can_start_rejects_other_preceding_characters),
    NAOS_ADD_TEST(url_spec_examples),
    NAOS_ADD_TEST(url_domain_underscore_only_outside_last_two_segments),
    NAOS_ADD_TEST(url_domain_needs_a_period),
    NAOS_ADD_TEST(url_domain_non_ascii_characters),
    NAOS_ADD_TEST(url_domain_underscore_allowed_with_many_periods),
    NAOS_ADD_TEST(url_prefix_case_and_schemes),
    NAOS_ADD_TEST(url_ends_at_whitespace_and_less_than),
    NAOS_ADD_TEST(url_trailing_punctuation),
    NAOS_ADD_TEST(url_trailing_parentheses),
    NAOS_ADD_TEST(url_trailing_rule_combinations),
    NAOS_ADD_TEST(email_spec_examples),
    NAOS_ADD_TEST(email_trailing_characters),
    NAOS_ADD_TEST(email_plus_position),
    NAOS_ADD_TEST(email_needs_both_sides),
    NAOS_ADD_TEST(email_consecutive_at_signs),
    NAOS_ADD_TEST(email_lower_bound_and_invalid_arguments),
    NAOS_ADD_TEST(long_url_parentheses_scan_once),
    NAOS_ADD_TEST(long_url_entities_and_domains),
    NAOS_ADD_TEST(long_url_all_start_positions),
    NAOS_ADD_TEST(long_email_inputs)
)

NAOS_SUITE(syntax_extended_autolink_rule,
    NAOS_SET_SETUP(install_allocator),
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(create_rejects_null_and_reports_no_memory),
    NAOS_ADD_TEST(create_defines_no_node_kind),
    NAOS_ADD_TEST(rule_spec_url_examples),
    NAOS_ADD_TEST(rule_preceding_character_condition),
    NAOS_ADD_TEST(rule_escapes_and_entities_stay_text),
    NAOS_ADD_TEST(rule_urls_inside_emphasis),
    NAOS_ADD_TEST(rule_not_inside_code_spans_autolinks_or_raw_html),
    NAOS_ADD_TEST(rule_not_inside_brackets),
    NAOS_ADD_TEST(rule_allocation_failure),
    NAOS_ADD_TEST(rule_long_inputs_every_start_position),
    NAOS_ADD_TEST(rule_spec_email_examples),
    NAOS_ADD_TEST(rule_email_not_inside_links_code_or_raw_html),
    NAOS_ADD_TEST(rule_email_consecutive_and_multiple_addresses),
    NAOS_ADD_TEST(rule_email_allocation_failure),
    NAOS_ADD_TEST(rule_email_long_inputs)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(syntax_extended_autolink_scan),
    NAOS_ADD_SUITE(syntax_extended_autolink_rule)
)
/* clang-format on */
