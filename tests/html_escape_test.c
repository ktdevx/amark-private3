/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * HTML エスケープ・URL 符号化・危険な URL 判定のテスト。各置換と素通し、NUL を含む値を長さどおりに
 * 処理すること、既存内容の後ろへの追記、引数エラーで出力先が変わらないこと、確保失敗の注入で出力先が
 * 呼び出し前の内容に戻ることを確かめる。
 */
#include <amark/buffer.h>
#include <amark/error.h>
#include <amark/html.h>
#include <amark/memory.h>
#include <amark/slice.h>

#include <naos/naos.h>

#include "support/test_allocator.h"

#include <stddef.h>
#include <string.h>

typedef amark_error_t (*test_encode_fn_t)(amark_buffer_t *out, amark_slice_t text);

NAOS_TEARDOWN(restore_default)
{
    test_allocator_uninstall();
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_allocator_set(NULL));
}

/* 空のバッファへ input（len バイト）を encode で書き、結果が expected（expected_len バイト）と一致することを確かめる */
static void test_check_encode(test_encode_fn_t encode, const char *input, size_t len, const char *expected,
                              size_t expected_len)
{
    amark_buffer_t out;

    amark_buffer_init(&out);
    NAOS_CHECK_INT_EQ(AMARK_OK, encode(&out, amark_slice_make(input, len)));
    NAOS_CHECK_MEM_EQ(expected, expected_len, out.data, out.len);
    amark_buffer_deinit(&out);
}

static void test_check_escape(const char *input, const char *expected)
{
    test_check_encode(amark_html_escape, input, strlen(input), expected, strlen(expected));
}

static void test_check_url(const char *input, const char *expected)
{
    test_check_encode(amark_html_escape_url, input, strlen(input), expected, strlen(expected));
}

static bool test_is_dangerous(const char *url)
{
    return amark_html_url_is_dangerous(amark_slice_from_cstr(url));
}

/* 4 文字の置換（6.1） */
NAOS_TEST(escape_replaces_four_bytes)
{
    test_check_escape("&", "&amp;");
    test_check_escape("<", "&lt;");
    test_check_escape(">", "&gt;");
    test_check_escape("\"", "&quot;");
    test_check_escape("a<b>&\"c\"", "a&lt;b&gt;&amp;&quot;c&quot;");
    test_check_escape("&&", "&amp;&amp;");
}

/* 4 文字以外はそのまま（'、/、非 ASCII、NUL を含む）（6.1、6.5） */
NAOS_TEST(escape_passes_other_bytes)
{
    static const char with_nul[] = {'a', '\0', '<', '\0', 'b'};
    static const char with_nul_expected[] = {'a', '\0', '&', 'l', 't', ';', '\0', 'b'};

    test_check_escape("plain text", "plain text");
    test_check_escape("it's a/b", "it's a/b");
    test_check_escape("\xC3\xA4\xE3\x81\x82\xFF", "\xC3\xA4\xE3\x81\x82\xFF");
    test_check_escape("\t\r\n%#'`", "\t\r\n%#'`");
    test_check_encode(amark_html_escape, with_nul, sizeof(with_nul), with_nul_expected, sizeof(with_nul_expected));
}

/* URL の安全文字はそのまま、既存の % は再符号化しない（6.2、6.3） */
NAOS_TEST(url_passes_safe_bytes)
{
    test_check_url("ABCXYZabcxyz0123456789", "ABCXYZabcxyz0123456789");
    test_check_url("-_.!~*()#$%+,/:;=?@", "-_.!~*()#$%+,/:;=?@");
    test_check_url("https://example.com/a%20b?q=1#x", "https://example.com/a%20b?q=1#x");
    test_check_url("%", "%");
    test_check_url("%%41", "%%41");
}

/* & と ' は実体参照（6.2） */
NAOS_TEST(url_replaces_ampersand_and_quote)
{
    test_check_url("&", "&amp;");
    test_check_url("'", "&#x27;");
    test_check_url("a?b=1&c='d'", "a?b=1&amp;c=&#x27;d&#x27;");
}

/* その他のバイトは大文字 16 進の %XX（6.2、6.5） */
NAOS_TEST(url_percent_encodes_unsafe_bytes)
{
    static const char with_nul[] = {'a', '\0', 'b'};
    static const char control[] = {'\x01', '\x1F', '\x7F'};

    test_check_url(" ", "%20");
    test_check_url("\"<>[\\]^`{|}", "%22%3C%3E%5B%5C%5D%5E%60%7B%7C%7D");
    test_check_url("\t\n\r", "%09%0A%0D");
    test_check_encode(amark_html_escape_url, control, sizeof(control), "%01%1F%7F", 9);
    test_check_encode(amark_html_escape_url, with_nul, sizeof(with_nul), "a%00b", 5);
    test_check_url("\xC3\xA4", "%C3%A4");
    test_check_url("\x80\xFF", "%80%FF");
    test_check_url("/a b/\xC3\xA4?x=\"y\"", "/a%20b/%C3%A4?x=%22y%22");
}

/* 全 256 バイトを 1 バイトずつ符号化し、要件の規則から求めた期待値と一致する（6.1、6.2） */
NAOS_TEST(every_byte_follows_rules)
{
    static const char hex[] = "0123456789ABCDEF";
    static const char url_safe[] = "-_.!~*()#$%+,/:;=?@";
    unsigned int value;

    for (value = 0; value < 256u; value++)
    {
        char byte = (char)value;
        char pct[3];
        const char *html_expected = NULL;
        const char *url_expected = NULL;
        int alnum = (((value >= '0') && (value <= '9')) || ((value >= 'A') && (value <= 'Z')) ||
                     ((value >= 'a') && (value <= 'z')));

        switch (value)
        {
        case '&':
            html_expected = "&amp;";
            break;
        case '<':
            html_expected = "&lt;";
            break;
        case '>':
            html_expected = "&gt;";
            break;
        case '"':
            html_expected = "&quot;";
            break;
        default:
            break;
        }
        if (html_expected == NULL)
        {
            test_check_encode(amark_html_escape, &byte, 1, &byte, 1);
        }
        else
        {
            test_check_encode(amark_html_escape, &byte, 1, html_expected, strlen(html_expected));
        }

        if (value == '&')
        {
            url_expected = "&amp;";
        }
        else if (value == '\'')
        {
            url_expected = "&#x27;";
        }

        if (url_expected != NULL)
        {
            test_check_encode(amark_html_escape_url, &byte, 1, url_expected, strlen(url_expected));
        }
        else if (alnum || ((value != 0) && (strchr(url_safe, (int)value) != NULL)))
        {
            test_check_encode(amark_html_escape_url, &byte, 1, &byte, 1);
        }
        else
        {
            pct[0] = '%';
            pct[1] = hex[value >> 4];
            pct[2] = hex[value & 0x0Fu];
            test_check_encode(amark_html_escape_url, &byte, 1, pct, sizeof(pct));
        }
    }
}

/* 空入力は何もせず成功し、既存の内容の後ろへ追記する */
NAOS_TEST(appends_after_existing_content)
{
    amark_buffer_t out;

    amark_buffer_init(&out);
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_escape(&out, amark_slice_make(NULL, 0)));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_escape_url(&out, amark_slice_make(NULL, 0)));
    NAOS_CHECK_UINT_EQ(0u, out.len);

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&out, "pre:"));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_escape(&out, amark_slice_from_cstr("<a>")));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_escape_url(&out, amark_slice_from_cstr(" &")));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_escape(&out, amark_slice_from_cstr("")));
    NAOS_CHECK_STR_EQ("pre:&lt;a&gt;%20&amp;", out.data);
    amark_buffer_deinit(&out);
}

/* 引数エラー: 出力先が NULL、または len > 0 で data が NULL なら INVALID_ARGUMENT で何も変えない */
NAOS_TEST(invalid_arguments)
{
    amark_buffer_t out;
    amark_slice_t broken;

    broken.data = NULL;
    broken.len = 3;

    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_html_escape(NULL, amark_slice_from_cstr("a")));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_html_escape_url(NULL, amark_slice_from_cstr("a")));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_html_escape(NULL, amark_slice_make(NULL, 0)));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_html_escape_url(NULL, amark_slice_make(NULL, 0)));

    amark_buffer_init(&out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&out, "keep"));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_html_escape(&out, broken));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_html_escape_url(&out, broken));
    NAOS_CHECK_UINT_EQ(4u, out.len);
    NAOS_CHECK_STR_EQ("keep", out.data);
    amark_buffer_deinit(&out);
}

/* 危険な URL の 4 スキームと大文字混在（7.5） */
NAOS_TEST(dangerous_schemes)
{
    NAOS_CHECK_TRUE(test_is_dangerous("javascript:alert(1)"));
    NAOS_CHECK_TRUE(test_is_dangerous("vbscript:msgbox"));
    NAOS_CHECK_TRUE(test_is_dangerous("file:///etc/passwd"));
    NAOS_CHECK_TRUE(test_is_dangerous("data:text/html,<b>"));
    NAOS_CHECK_TRUE(test_is_dangerous("javascript:"));
    NAOS_CHECK_TRUE(test_is_dangerous("data:"));
    NAOS_CHECK_TRUE(test_is_dangerous("JavaScript:alert(1)"));
    NAOS_CHECK_TRUE(test_is_dangerous("JAVASCRIPT:x"));
    NAOS_CHECK_TRUE(test_is_dangerous("VbScRiPt:x"));
    NAOS_CHECK_TRUE(test_is_dangerous("FILE:x"));
    NAOS_CHECK_TRUE(test_is_dangerous("DaTa:x"));
}

/* 画像の data URL 4 種は許可し、その他の data URL は拒否する（7.5） */
NAOS_TEST(image_data_urls)
{
    NAOS_CHECK_FALSE(test_is_dangerous("data:image/png;base64,AAAA"));
    NAOS_CHECK_FALSE(test_is_dangerous("data:image/gif;base64,AAAA"));
    NAOS_CHECK_FALSE(test_is_dangerous("data:image/jpeg;base64,AAAA"));
    NAOS_CHECK_FALSE(test_is_dangerous("data:image/webp;base64,AAAA"));
    NAOS_CHECK_FALSE(test_is_dangerous("DATA:IMAGE/PNG;base64,AAAA"));
    NAOS_CHECK_FALSE(test_is_dangerous("data:image/png"));

    NAOS_CHECK_TRUE(test_is_dangerous("data:image/svg+xml;base64,AAAA"));
    NAOS_CHECK_TRUE(test_is_dangerous("data:image/"));
    NAOS_CHECK_TRUE(test_is_dangerous("data:image/pn"));
    NAOS_CHECK_TRUE(test_is_dangerous("data:text/plain,x"));
}

/* 危険でない URL: 他のスキーム、接頭辞の途中、先頭の空白、空、不正なスライス（7.5） */
NAOS_TEST(safe_urls)
{
    static const char nul_inside[] = {'j', 'a', 'v', 'a', '\0', 's', 'c', 'r', 'i', 'p', 't', ':'};
    amark_slice_t broken;

    broken.data = NULL;
    broken.len = 11;

    NAOS_CHECK_FALSE(test_is_dangerous("https://example.com/"));
    NAOS_CHECK_FALSE(test_is_dangerous("mailto:a@example.com"));
    NAOS_CHECK_FALSE(test_is_dangerous("/javascript:x"));
    NAOS_CHECK_FALSE(test_is_dangerous("javascript"));
    NAOS_CHECK_FALSE(test_is_dangerous("java"));
    NAOS_CHECK_FALSE(test_is_dangerous("data"));
    NAOS_CHECK_FALSE(test_is_dangerous(" javascript:alert(1)"));
    NAOS_CHECK_FALSE(test_is_dangerous("\tdata:text/html,x"));
    NAOS_CHECK_FALSE(test_is_dangerous(""));
    NAOS_CHECK_FALSE(amark_html_url_is_dangerous(amark_slice_make(NULL, 0)));
    NAOS_CHECK_FALSE(amark_html_url_is_dangerous(broken));
    NAOS_CHECK_FALSE(amark_html_url_is_dangerous(amark_slice_make(nul_inside, sizeof(nul_inside))));

    /* 長さどおりに見る: 接頭辞より短いスライスは危険としない */
    NAOS_CHECK_FALSE(amark_html_url_is_dangerous(amark_slice_make("javascript:x", 10)));
    NAOS_CHECK_TRUE(amark_html_url_is_dangerous(amark_slice_make("javascript:x", 11)));
    NAOS_CHECK_TRUE(amark_html_url_is_dangerous(amark_slice_make("data:image/png", 13)));
}

/*
 * 確保失敗の注入: 既存内容を持つ出力先へ長い入力を書き、失敗した回は NO_MEMORY を返して長さと内容が
 * 呼び出し前に戻り、成功した回は期待どおりの内容になる（12.3）
 */
static void test_check_failure_restores(test_encode_fn_t encode, const char *input, const char *expected)
{
    size_t successes;
    int succeeded = 0;
    int failed = 0;

    test_allocator_install();
    for (successes = 0; (successes < 256u) && (succeeded == 0); successes++)
    {
        amark_buffer_t out;
        amark_error_t err;

        amark_buffer_init(&out);
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&out, "keep"));
        test_allocator_fail_after(successes);
        err = encode(&out, amark_slice_from_cstr(input));
        test_allocator_never_fail();
        if (err == AMARK_OK)
        {
            NAOS_CHECK_STR_EQ(expected, out.data);
            succeeded = 1;
        }
        else
        {
            NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, err);
            NAOS_CHECK_UINT_EQ(4u, out.len);
            NAOS_CHECK_STR_EQ("keep", out.data);
            failed = 1;
        }
        amark_buffer_deinit(&out);
        NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
    }
    test_allocator_uninstall();
    NAOS_CHECK_TRUE(succeeded);
    NAOS_CHECK_TRUE(failed);
}

/* 出力先を何度も伸長させる長さの入力（安全文字の連続と置換が交互に現れる） */
#define TEST_LONG_UNIT "0123456789abcdef<&>\"' \xC3\xA4"

NAOS_TEST(escape_failure_restores_output)
{
    test_check_failure_restores(amark_html_escape,
                                "start" TEST_LONG_UNIT TEST_LONG_UNIT TEST_LONG_UNIT TEST_LONG_UNIT TEST_LONG_UNIT,
                                "keepstart"
                                "0123456789abcdef&lt;&amp;&gt;&quot;' \xC3\xA4"
                                "0123456789abcdef&lt;&amp;&gt;&quot;' \xC3\xA4"
                                "0123456789abcdef&lt;&amp;&gt;&quot;' \xC3\xA4"
                                "0123456789abcdef&lt;&amp;&gt;&quot;' \xC3\xA4"
                                "0123456789abcdef&lt;&amp;&gt;&quot;' \xC3\xA4");
}

NAOS_TEST(url_failure_restores_output)
{
    test_check_failure_restores(amark_html_escape_url,
                                "start" TEST_LONG_UNIT TEST_LONG_UNIT TEST_LONG_UNIT TEST_LONG_UNIT TEST_LONG_UNIT,
                                "keepstart"
                                "0123456789abcdef%3C&amp;%3E%22&#x27;%20%C3%A4"
                                "0123456789abcdef%3C&amp;%3E%22&#x27;%20%C3%A4"
                                "0123456789abcdef%3C&amp;%3E%22&#x27;%20%C3%A4"
                                "0123456789abcdef%3C&amp;%3E%22&#x27;%20%C3%A4"
                                "0123456789abcdef%3C&amp;%3E%22&#x27;%20%C3%A4");
}

/* clang-format off */
NAOS_SUITE(html_escape,
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(escape_replaces_four_bytes),
    NAOS_ADD_TEST(escape_passes_other_bytes),
    NAOS_ADD_TEST(url_passes_safe_bytes),
    NAOS_ADD_TEST(url_replaces_ampersand_and_quote),
    NAOS_ADD_TEST(url_percent_encodes_unsafe_bytes),
    NAOS_ADD_TEST(every_byte_follows_rules),
    NAOS_ADD_TEST(appends_after_existing_content),
    NAOS_ADD_TEST(invalid_arguments),
    NAOS_ADD_TEST(dangerous_schemes),
    NAOS_ADD_TEST(image_data_urls),
    NAOS_ADD_TEST(safe_urls),
    NAOS_ADD_TEST(escape_failure_restores_output),
    NAOS_ADD_TEST(url_failure_restores_output)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(html_escape)
)
/* clang-format on */
