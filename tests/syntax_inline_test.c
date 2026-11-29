/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 規則の層のインライン構文の境界のテスト。規則の層の共有部品（src/syntax/syntax_entity_decode.c と、その依存の
 * src/syntax/syntax_chars.c、src/base/unicode_class.c、生成物の表）をこの実行ファイルへ直接コンパイルし、
 * src/ を include パスに加えて非公開ヘッダを include する（これらのソースは公開 API だけを呼ぶ）。確かめること:
 * - 名前付き文字参照の照合（`amp`、2 コードポイントの `ngE`、最長の名前）と、`;` なし・未知の名前・大文字小文字の
 *   違いの不成立（要件 6.2、6.3）
 * - 数値参照の範囲: `&#0;`、`&#xD800;`、`&#x110000;` は U+FFFD、10 進 7 桁は成立して 8 桁は不成立、16 進 6 桁は
 *   成立して 7 桁は不成立（要件 6.2、6.3）
 * - 不成立なら consumed が 0 で出力を変えない（要件 6.3）
 * - エスケープと文字参照の解決（宛先・title・info 文字列に使う）
 * - 出力がすべて妥当な UTF-8（要件 11.4）
 * - 追記の確保に失敗したときにエラーを返し、確保した領域が残らない
 */
#include "syntax/syntax_internal.h"

#include <amark/buffer.h>
#include <amark/error.h>
#include <amark/slice.h>
#include <amark/utf8.h>

#include "support/test_allocator.h"

#include <naos/naos.h>

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

/* 文字列リテラル（NUL を含んでよい）の slice */
#define SLICE(s) amark_slice_make((s), sizeof(s) - 1)

/* U+FFFD の UTF-8 */
#define TEST_REPLACEMENT "\xEF\xBF\xBD"

/* out が妥当な UTF-8 なら真 */
static bool test_valid_utf8(const amark_buffer_t *out)
{
    return amark_utf8_validate(amark_buffer_as_slice(out), NULL) == AMARK_OK;
}

/*
 * input の先頭（'&'）から文字参照を復号し、成立すれば expected（NUL 終端の UTF-8）と消費したバイト数
 * expected_consumed を確かめる。expected が NULL なら不成立（consumed が 0 で出力を変えない）を確かめる。
 * 出力の前に既存の内容 "x" を置き、追記であることも確かめる
 */
static void test_check_decode(const char *input, const char *expected, size_t expected_consumed)
{
    amark_buffer_t out;
    size_t consumed = 12345u;
    amark_slice_t out_slice;

    amark_buffer_init(&out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_char(&out, 'x'));
    NAOS_REQUIRE_INT_EQ(AMARK_OK,
                        amark_syntax_decode_entity(amark_slice_make(input, strlen(input)), 0, &out, &consumed));
    out_slice = amark_buffer_as_slice(&out);

    if (expected == NULL)
    {
        NAOS_CHECK_UINT_EQ(0u, consumed);
        NAOS_CHECK_MEM_EQ("x", 1u, out_slice.data, out_slice.len);
    }
    else
    {
        NAOS_CHECK_UINT_EQ(expected_consumed, consumed);
        NAOS_REQUIRE_UINT_EQ(1u + strlen(expected), out_slice.len);
        NAOS_CHECK_TRUE(out_slice.data[0] == 'x');
        NAOS_CHECK_MEM_EQ(expected, strlen(expected), out_slice.data + 1, out_slice.len - 1u);
    }

    NAOS_CHECK_TRUE(test_valid_utf8(&out));
    amark_buffer_deinit(&out);
}

/* input を解決して expected（NUL 終端の UTF-8）になることを確かめる */
static void test_check_unescape(const char *input, const char *expected)
{
    amark_buffer_t out;
    amark_slice_t out_slice;

    amark_buffer_init(&out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_unescape(amark_slice_make(input, strlen(input)), &out));
    out_slice = amark_buffer_as_slice(&out);
    NAOS_CHECK_MEM_EQ(expected, strlen(expected), out_slice.data, out_slice.len);
    NAOS_CHECK_TRUE(test_valid_utf8(&out));
    amark_buffer_deinit(&out);
}

/* ---- 名前付き文字参照 ---- */

NAOS_TEST(named_entity_matches)
{
    test_check_decode("&amp;", "&", 5u);
    test_check_decode("&amp;rest", "&", 5u);
    test_check_decode("&copy;", "\xC2\xA9", 6u);
    test_check_decode("&nbsp;", "\xC2\xA0", 6u);
    test_check_decode("&AElig;", "\xC3\x86", 7u);
    test_check_decode("&Dcaron;", "\xC4\x8E", 8u);
    test_check_decode("&frac34;", "\xC2\xBE", 8u);
    test_check_decode("&HilbertSpace;", "\xE2\x84\x8B", 14u);
    test_check_decode("&DifferentialD;", "\xE2\x85\x86", 15u);
    test_check_decode("&ClockwiseContourIntegral;", "\xE2\x88\xB2", 26u);

    /* 2 コードポイントの名前: ≧ + 結合用の斜線 */
    test_check_decode("&ngE;", "\xE2\x89\xA7\xCC\xB8", 5u);

    /* 最長の名前（31 文字） */
    test_check_decode("&CounterClockwiseContourIntegral;", "\xE2\x88\xB3", 33u);

    /* 表の先頭と末尾 */
    test_check_decode("&AMP;", "&", 5u);
    test_check_decode("&zwnj;", "\xE2\x80\x8C", 6u);
}

NAOS_TEST(named_entity_rejects)
{
    /* `;` なしの名前（HTML では旧来の名前として認められるが CommonMark では文字参照でない） */
    test_check_decode("&amp", NULL, 0);
    test_check_decode("&amp ", NULL, 0);
    test_check_decode("&copy", NULL, 0);
    test_check_decode("&nbsp &x;", NULL, 0);

    /* 未知の名前、大文字小文字の違い */
    test_check_decode("&x;", NULL, 0);
    test_check_decode("&hi?;", NULL, 0);
    test_check_decode("&MadeUpEntity;", NULL, 0);
    test_check_decode("&Amp;", NULL, 0);
    test_check_decode("&ngee;", NULL, 0);

    /* 名前の形にならない */
    test_check_decode("&", NULL, 0);
    test_check_decode("&;", NULL, 0);
    test_check_decode("& amp;", NULL, 0);
    test_check_decode("&1amp;", NULL, 0);
    test_check_decode("&am-p;", NULL, 0);
    test_check_decode("&amp\xC3\xA9;", NULL, 0);

    /* 名前が 32 文字を超える（最長の名前に 2 文字足した 33 文字） */
    test_check_decode("&CounterClockwiseContourIntegralXY;", NULL, 0);
    test_check_decode("&abcdefghijklmnopqrstuvwxyzABCDEFG;", NULL, 0);
}

NAOS_TEST(every_table_entry_decodes)
{
    size_t i;

    for (i = 0; i < amark_syntax_entity_count; i++)
    {
        const amark_syntax_entity_t *entity = &amark_syntax_entities[i];
        char input[AMARK_SYNTAX_ENTITY_MAX_NAME + 3];
        amark_buffer_t expected;
        amark_buffer_t out;
        size_t consumed = 0;
        amark_slice_t a;
        amark_slice_t b;

        NAOS_REQUIRE_TRUE(entity->name_len <= AMARK_SYNTAX_ENTITY_MAX_NAME);
        input[0] = '&';
        memcpy(input + 1, entity->name, entity->name_len);
        input[entity->name_len + 1u] = ';';

        amark_buffer_init(&expected);
        amark_buffer_init(&out);
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_codepoint(&expected, entity->code_points[0]));
        if (entity->code_points[1] != 0)
        {
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_codepoint(&expected, entity->code_points[1]));
        }

        NAOS_REQUIRE_INT_EQ(
            AMARK_OK, amark_syntax_decode_entity(amark_slice_make(input, entity->name_len + 2u), 0, &out, &consumed));
        NAOS_CHECK_UINT_EQ(entity->name_len + 2u, consumed);
        a = amark_buffer_as_slice(&expected);
        b = amark_buffer_as_slice(&out);
        NAOS_CHECK_MEM_EQ(a.data, a.len, b.data, b.len);
        NAOS_CHECK_TRUE(test_valid_utf8(&out));

        /* `;` を除くと成立しない */
        consumed = 1;
        amark_buffer_clear(&out);
        NAOS_REQUIRE_INT_EQ(
            AMARK_OK, amark_syntax_decode_entity(amark_slice_make(input, entity->name_len + 1u), 0, &out, &consumed));
        NAOS_CHECK_UINT_EQ(0u, consumed);
        NAOS_CHECK_UINT_EQ(0u, amark_buffer_as_slice(&out).len);

        amark_buffer_deinit(&expected);
        amark_buffer_deinit(&out);
    }
}

/* ---- 数値文字参照 ---- */

NAOS_TEST(decimal_reference)
{
    test_check_decode("&#35;", "#", 5u);
    test_check_decode("&#1234;", "\xD3\x92", 7u); /* U+04D2 */
    test_check_decode("&#992;", "\xCF\xA0", 6u);
    test_check_decode("&#9;", "\t", 4u);
    test_check_decode("&#0000065;", "A", 10u); /* 7 桁（先頭の 0 を含む） */
    test_check_decode("&#1114111;", "\xF4\x8F\xBF\xBF", 10u);

    /* 0、範囲外、サロゲートは U+FFFD */
    test_check_decode("&#0;", TEST_REPLACEMENT, 4u);
    test_check_decode("&#0000000;", TEST_REPLACEMENT, 10u);
    test_check_decode("&#1114112;", TEST_REPLACEMENT, 10u);
    test_check_decode("&#9999999;", TEST_REPLACEMENT, 10u);
    test_check_decode("&#55296;", TEST_REPLACEMENT, 8u);
    test_check_decode("&#57343;", TEST_REPLACEMENT, 8u);

    /* 8 桁は成立しない */
    test_check_decode("&#87654321;", NULL, 0);
    test_check_decode("&#00000065;", NULL, 0);

    /* 桁がない、`;` がない、数字以外 */
    test_check_decode("&#;", NULL, 0);
    test_check_decode("&#", NULL, 0);
    test_check_decode("&#35", NULL, 0);
    test_check_decode("&#35a;", NULL, 0);
    test_check_decode("&# 35;", NULL, 0);
    test_check_decode("&#-1;", NULL, 0);
}

NAOS_TEST(hexadecimal_reference)
{
    test_check_decode("&#X22;", "\"", 6u);
    test_check_decode("&#XD06;", "\xE0\xB4\x86", 7u);
    test_check_decode("&#xcab;", "\xE0\xB2\xAB", 7u);
    test_check_decode("&#x10FFFF;", "\xF4\x8F\xBF\xBF", 10u);
    test_check_decode("&#x00041;", "A", 9u);
    test_check_decode("&#x000041;", "A", 10u); /* 6 桁（先頭の 0 を含む） */

    /* 0、サロゲート、範囲外は U+FFFD */
    test_check_decode("&#x0;", TEST_REPLACEMENT, 5u);
    test_check_decode("&#xD800;", TEST_REPLACEMENT, 8u);
    test_check_decode("&#xdfff;", TEST_REPLACEMENT, 8u);
    test_check_decode("&#x110000;", TEST_REPLACEMENT, 10u);
    test_check_decode("&#xFFFFFF;", TEST_REPLACEMENT, 10u);

    /* 7 桁は成立しない */
    test_check_decode("&#x0000041;", NULL, 0);
    test_check_decode("&#x1000000;", NULL, 0);

    /* 桁がない、`;` がない、16 進数以外 */
    test_check_decode("&#x;", NULL, 0);
    test_check_decode("&#X;", NULL, 0);
    test_check_decode("&#x", NULL, 0);
    test_check_decode("&#x41", NULL, 0);
    test_check_decode("&#xg;", NULL, 0);
    test_check_decode("&#x4g;", NULL, 0);
}

NAOS_TEST(decode_at_offset)
{
    static const char input[] = "a &amp; b &#65; c &x";
    amark_slice_t text = SLICE(input);
    amark_buffer_t out;
    size_t consumed = 0;
    amark_slice_t out_slice;

    amark_buffer_init(&out);

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_decode_entity(text, 2, &out, &consumed));
    NAOS_CHECK_UINT_EQ(5u, consumed);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_decode_entity(text, 10, &out, &consumed));
    NAOS_CHECK_UINT_EQ(5u, consumed);
    out_slice = amark_buffer_as_slice(&out);
    NAOS_CHECK_MEM_EQ("&A", 2u, out_slice.data, out_slice.len);

    /* '&' でない位置、末尾で切れる参照、末尾の位置は不成立 */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_decode_entity(text, 0, &out, &consumed));
    NAOS_CHECK_UINT_EQ(0u, consumed);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_decode_entity(text, 18, &out, &consumed));
    NAOS_CHECK_UINT_EQ(0u, consumed);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_decode_entity(text, text.len, &out, &consumed));
    NAOS_CHECK_UINT_EQ(0u, consumed);

    /* 参照の途中で text が終わる（"&amp" までの slice） */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_decode_entity(amark_slice_make(input, 6), 2, &out, &consumed));
    NAOS_CHECK_UINT_EQ(0u, consumed);

    NAOS_CHECK_UINT_EQ(2u, amark_buffer_as_slice(&out).len);
    amark_buffer_deinit(&out);
}

NAOS_TEST(decode_invalid_arguments)
{
    amark_buffer_t out;
    size_t consumed = 7;
    amark_slice_t bad; /* スライスの不変条件（len > 0 なら data != NULL）に反する */

    amark_buffer_init(&out);
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_syntax_decode_entity(SLICE("&amp;"), 0, NULL, &consumed));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_syntax_decode_entity(SLICE("&amp;"), 0, &out, NULL));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_syntax_decode_entity(SLICE("&amp;"), 6, &out, &consumed));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_syntax_unescape(SLICE("a"), NULL));
    bad.data = NULL;
    bad.len = 1;
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_syntax_decode_entity(bad, 0, &out, &consumed));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_syntax_unescape(bad, &out));
    NAOS_CHECK_UINT_EQ(0u, amark_buffer_as_slice(&out).len);
    amark_buffer_deinit(&out);
}

/* ---- エスケープと文字参照の解決 ---- */

NAOS_TEST(unescape_resolves_escapes_and_references)
{
    test_check_unescape("", "");
    test_check_unescape("plain text", "plain text");

    /* ASCII 句読点の前の `\` を除く */
    test_check_unescape(
        "\\!\\\"\\#\\$\\%\\&\\'\\(\\)\\*\\+\\,\\-\\.\\/\\:\\;\\<\\=\\>\\?\\@\\[\\\\\\]\\^\\_\\`\\{\\|\\}\\~",
        "!\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~");
    test_check_unescape("/url\\*", "/url*");
    test_check_unescape("foo\\bar", "foo\\bar");                 /* 句読点でない文字の前の `\` は残す */
    test_check_unescape("\\a\\ \\\xC2\xA3", "\\a\\ \\\xC2\xA3"); /* 英字、空白、非 ASCII の句読点 */
    test_check_unescape("end\\", "end\\");                       /* 末尾の `\` は残す */
    test_check_unescape("\\\\*", "\\*"); /* `\\` は `\` 1 個になり、続く `*` はそのまま */

    /* 文字参照 */
    test_check_unescape("f&ouml;&ouml;", "f\xC3\xB6\xC3\xB6");
    test_check_unescape("&#35;&#x22;&amp;", "#\"&");
    test_check_unescape("&#0;&#xD800;&#x110000;", TEST_REPLACEMENT TEST_REPLACEMENT TEST_REPLACEMENT);
    test_check_unescape("&ngE;", "\xE2\x89\xA7\xCC\xB8");

    /* 不成立の参照はそのまま */
    test_check_unescape("&amp &x; &#87654321; &#x1000000; & &", "&amp &x; &#87654321; &#x1000000; & &");

    /* エスケープした `&` は参照を始めない */
    test_check_unescape("\\&amp;", "&amp;");
    test_check_unescape("&\\amp;", "&\\amp;");

    /* 参照の結果をさらにエスケープとして解決しない（`&#92;` は `\`） */
    test_check_unescape("&#92;*", "\\*");

    /* 非 ASCII の文字はそのまま */
    test_check_unescape("\xE3\x81\x82\\*\xF0\x9F\x98\x80", "\xE3\x81\x82*\xF0\x9F\x98\x80");
}

NAOS_TEST(unescape_appends)
{
    amark_buffer_t out;
    amark_slice_t out_slice;

    amark_buffer_init(&out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&out, "x"));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_unescape(SLICE("\\*&amp;"), &out));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_unescape(amark_slice_make(NULL, 0), &out));
    out_slice = amark_buffer_as_slice(&out);
    NAOS_CHECK_MEM_EQ("x*&", 3u, out_slice.data, out_slice.len);
    amark_buffer_deinit(&out);
}

/* ---- 確保の失敗 ---- */

NAOS_TEST(allocation_failure)
{
    size_t successes;

    test_allocator_install();

    for (successes = 0; successes < 64u; successes++)
    {
        amark_buffer_t out;
        size_t consumed = 9;
        amark_error_t error;

        amark_buffer_init(&out);
        test_allocator_fail_after(successes);
        error = amark_syntax_decode_entity(SLICE("&ngE;"), 0, &out, &consumed);
        if (error == AMARK_OK)
        {
            NAOS_CHECK_UINT_EQ(5u, consumed);
        }
        else
        {
            NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, error);
            NAOS_CHECK_UINT_EQ(0u, consumed);
            NAOS_CHECK_UINT_EQ(0u, amark_buffer_as_slice(&out).len);
        }

        error =
            amark_syntax_unescape(SLICE("a\\*b&amp;c&#35;d \xE3\x81\x82 long enough to grow the buffer more"), &out);
        NAOS_CHECK_TRUE((error == AMARK_OK) || (error == AMARK_ERROR_NO_MEMORY));
        test_allocator_never_fail();
        NAOS_CHECK_TRUE(test_valid_utf8(&out));
        amark_buffer_deinit(&out);
        NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
    }

    test_allocator_uninstall();
}

/* clang-format off */
NAOS_SUITE(entity_and_escape,
    NAOS_ADD_TEST(named_entity_matches),
    NAOS_ADD_TEST(named_entity_rejects),
    NAOS_ADD_TEST(every_table_entry_decodes),
    NAOS_ADD_TEST(decimal_reference),
    NAOS_ADD_TEST(hexadecimal_reference),
    NAOS_ADD_TEST(decode_at_offset),
    NAOS_ADD_TEST(decode_invalid_arguments),
    NAOS_ADD_TEST(unescape_resolves_escapes_and_references),
    NAOS_ADD_TEST(unescape_appends),
    NAOS_ADD_TEST(allocation_failure)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(entity_and_escape)
)
/* clang-format on */
