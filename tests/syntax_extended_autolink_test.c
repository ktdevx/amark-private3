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
 */
#include "syntax/syntax_internal.h"

#include <amark/dialect.h>
#include <amark/error.h>
#include <amark/memory.h>
#include <amark/slice.h>

#include <naos/naos.h>

#include "support/test_allocator.h"

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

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

NAOS_MAIN(
    NAOS_ADD_SUITE(syntax_extended_autolink_scan)
)
/* clang-format on */
