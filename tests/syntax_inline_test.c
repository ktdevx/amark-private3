/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 規則の層のインライン構文の境界のテスト。規則の層の共有部品（src/syntax/syntax_entity_decode.c、
 * src/syntax/syntax_link_scan.c と、その依存の src/syntax/syntax_chars.c、src/base/unicode_class.c、生成物の表）
 * をこの実行ファイルへ直接コンパイルし、src/ を include パスに加えて非公開ヘッダを include する（これらの
 * ソースは公開 API だけを呼ぶ）。確かめること:
 * - 名前付き文字参照の照合（`amp`、2 コードポイントの `ngE`、最長の名前）と、`;` なし・未知の名前・大文字小文字の
 *   違いの不成立（要件 6.2、6.3）
 * - 数値参照の範囲: `&#0;`、`&#xD800;`、`&#x110000;` は U+FFFD、10 進 7 桁は成立して 8 桁は不成立、16 進 6 桁は
 *   成立して 7 桁は不成立（要件 6.2、6.3）
 * - 不成立なら consumed が 0 で出力を変えない（要件 6.3）
 * - エスケープと文字参照の解決（宛先・title・info 文字列に使う）
 * - 出力がすべて妥当な UTF-8（要件 11.4）
 * - 追記の確保に失敗したときにエラーを返し、確保した領域が残らない
 * - リンクの走査（src/syntax/syntax_link_scan.c）: 999 / 1000 文字のラベル（文字で数える）、エスケープされた
 *   括弧とされない括弧、空白だけのラベル、正規化（空白の畳み込みと大文字小文字の畳み込み、`ẞ` と `SS` の一致、
 *   失敗時に出力を戻す）、宛先の 2 つの形と括弧 32 / 33 段、title の 3 種類の引用と行末・空行（要件 5.8、7.7、9.5）
 * - HTML の走査（src/syntax/syntax_html_scan.c）: 開き・閉じタグ（属性の各形、引用符付きの値、高々 1 つの行末を
 *   含む空白）、コメント（`<!-->`、`<!--->`）、処理命令、宣言、CDATA の成立と不成立の境界、閉じの並びの記憶
 *   （記録の位置、記憶による即時の不成立、閉じのない構造を 30 万個並べた内容で記録が最初の探索の位置から
 *   変わらず時間内に終わる）、HTML ブロックの種類 1〜7 の開始条件と種類 1〜5 の終了条件（要件 5.6、6.7、9.1）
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
#include <stdint.h>
#include <string.h>
#include <time.h>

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

/* ---- リンクの走査（LinkScan） ---- */

/* 内容が unit（NUL 終端）を count 回並べたものになるラベル（open と close で囲む）を out に作る */
static void test_build_repeat(amark_buffer_t *out, const char *open, const char *unit, size_t count, const char *close)
{
    size_t i;

    amark_buffer_init(out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(out, open));
    for (i = 0; i < count; i++)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(out, unit));
    }

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(out, close));
}

/* input の先頭からラベルを走査した結果が expected になることを確かめる */
static void test_check_label(const char *input, size_t expected)
{
    NAOS_CHECK_UINT_EQ(expected, amark_syntax_scan_link_label(amark_slice_make(input, strlen(input)), 0));
}

/* input（NUL 終端）がラベルとして妥当かが expected であることを確かめる */
static void test_check_valid_label(const char *input, bool expected)
{
    NAOS_CHECK_TRUE(amark_syntax_is_valid_label(amark_slice_make(input, strlen(input))) == expected);
}

/* input を正規化して expected（NUL 終端）になることを確かめる */
static void test_check_normalize(const char *input, const char *expected)
{
    amark_buffer_t out;
    amark_slice_t out_slice;

    amark_buffer_init(&out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_normalize_label(amark_slice_make(input, strlen(input)), &out));
    out_slice = amark_buffer_as_slice(&out);
    NAOS_CHECK_MEM_EQ(expected, strlen(expected), out_slice.data, out_slice.len);
    NAOS_CHECK_TRUE(test_valid_utf8(&out));
    amark_buffer_deinit(&out);
}

/*
 * input の先頭から宛先を走査し、expected_raw が NULL なら不成立（出力引数が変わらない）を、そうでなければ
 * 成立と終わりの位置 expected_end、生の範囲 expected_raw、山括弧の形か expected_bracketed を確かめる
 */
static void test_check_destination(const char *input, size_t expected_end, const char *expected_raw,
                                   bool expected_bracketed)
{
    amark_slice_t text = amark_slice_make(input, strlen(input));
    size_t end = 777u;
    amark_slice_t raw = amark_slice_make("?", 1u);
    bool bracketed = !expected_bracketed;
    bool ok = amark_syntax_scan_link_destination(text, 0, &end, &raw, &bracketed);

    if (expected_raw == NULL)
    {
        NAOS_CHECK_FALSE(ok);
        NAOS_CHECK_UINT_EQ(777u, end);
        NAOS_CHECK_MEM_EQ("?", 1u, raw.data, raw.len);
    }
    else
    {
        NAOS_REQUIRE_TRUE(ok);
        NAOS_CHECK_UINT_EQ(expected_end, end);
        NAOS_CHECK_MEM_EQ(expected_raw, strlen(expected_raw), raw.data, raw.len);
        NAOS_CHECK_TRUE(bracketed == expected_bracketed);
    }
}

/* title について test_check_destination と同じことを確かめる */
static void test_check_title(const char *input, size_t expected_end, const char *expected_raw)
{
    amark_slice_t text = amark_slice_make(input, strlen(input));
    size_t end = 777u;
    amark_slice_t raw = amark_slice_make("?", 1u);
    bool ok = amark_syntax_scan_link_title(text, 0, &end, &raw);

    if (expected_raw == NULL)
    {
        NAOS_CHECK_FALSE(ok);
        NAOS_CHECK_UINT_EQ(777u, end);
        NAOS_CHECK_MEM_EQ("?", 1u, raw.data, raw.len);
    }
    else
    {
        NAOS_REQUIRE_TRUE(ok);
        NAOS_CHECK_UINT_EQ(expected_end, end);
        NAOS_CHECK_MEM_EQ(expected_raw, strlen(expected_raw), raw.data, raw.len);
    }
}

NAOS_TEST(label_length_limit)
{
    amark_buffer_t label;
    amark_slice_t content;

    /* 999 文字は成立し、1000 文字は打ち切る（要件 5.8） */
    test_build_repeat(&label, "[", "a", 999u, "]");
    NAOS_CHECK_UINT_EQ(1001u, amark_syntax_scan_link_label(amark_buffer_as_slice(&label), 0));
    content = amark_slice_make(label.data + 1, label.len - 2u);
    NAOS_CHECK_TRUE(amark_syntax_is_valid_label(content));
    amark_buffer_deinit(&label);

    test_build_repeat(&label, "[", "a", 1000u, "]");
    NAOS_CHECK_UINT_EQ(0u, amark_syntax_scan_link_label(amark_buffer_as_slice(&label), 0));
    content = amark_slice_make(label.data + 1, label.len - 2u);
    NAOS_CHECK_FALSE(amark_syntax_is_valid_label(content));
    amark_buffer_deinit(&label);

    /* 数えるのはバイトではなく文字（3 バイトの文字の 999 個は成立、1000 個は不成立） */
    test_build_repeat(&label, "[", "\xE3\x81\x82", 999u, "]");
    NAOS_CHECK_UINT_EQ(2u + (3u * 999u), amark_syntax_scan_link_label(amark_buffer_as_slice(&label), 0));
    content = amark_slice_make(label.data + 1, label.len - 2u);
    NAOS_CHECK_TRUE(amark_syntax_is_valid_label(content));
    amark_buffer_deinit(&label);

    test_build_repeat(&label, "[", "\xE3\x81\x82", 1000u, "]");
    NAOS_CHECK_UINT_EQ(0u, amark_syntax_scan_link_label(amark_buffer_as_slice(&label), 0));
    content = amark_slice_make(label.data + 1, label.len - 2u);
    NAOS_CHECK_FALSE(amark_syntax_is_valid_label(content));
    amark_buffer_deinit(&label);

    /* エスケープは 2 文字として数える（`\]` 499 個と `a` で 999 文字） */
    test_build_repeat(&label, "[a", "\\]", 499u, "]");
    NAOS_CHECK_UINT_EQ(1001u, amark_syntax_scan_link_label(amark_buffer_as_slice(&label), 0));
    amark_buffer_deinit(&label);

    test_build_repeat(&label, "[aa", "\\]", 499u, "]");
    NAOS_CHECK_UINT_EQ(0u, amark_syntax_scan_link_label(amark_buffer_as_slice(&label), 0));
    amark_buffer_deinit(&label);

    /* 閉じのない 1000 文字を超える内容も打ち切る */
    test_build_repeat(&label, "[", "a", 5000u, "");
    NAOS_CHECK_UINT_EQ(0u, amark_syntax_scan_link_label(amark_buffer_as_slice(&label), 0));
    amark_buffer_deinit(&label);
}

NAOS_TEST(label_brackets)
{
    test_check_label("[foo]", 5u);
    test_check_label("[foo] bar", 5u);
    test_check_label("[]", 2u);
    test_check_label("[a]b]", 3u);

    /* エスケープされた括弧は内容に含められる */
    test_check_label("[a\\]b]", 6u);
    test_check_label("[a\\[b]", 6u);

    /* `\\` はバックスラッシュのエスケープで、続く `]` が閉じになる */
    test_check_label("[a\\\\]b]", 5u);

    /* エスケープされない `[` は不成立 */
    test_check_label("[a[b]", 0u);
    test_check_label("[a\\\\[b]", 0u);

    /* 行末を含んでよい */
    test_check_label("[a\nb]", 5u);
    test_check_label("[a\r\nb]", 6u);

    /* 閉じがない、'[' で始まらない */
    test_check_label("[abc", 0u);
    test_check_label("[abc\\]", 0u);
    test_check_label("abc]", 0u);
    test_check_label("", 0u);

    /* 途中の位置から */
    NAOS_CHECK_UINT_EQ(3u, amark_syntax_scan_link_label(SLICE("x[a]"), 1));
    NAOS_CHECK_UINT_EQ(0u, amark_syntax_scan_link_label(SLICE("x[a]"), 4));
    NAOS_CHECK_UINT_EQ(0u, amark_syntax_scan_link_label(SLICE("x[a]"), 100));
}

NAOS_TEST(label_validity)
{
    test_check_valid_label("foo", true);
    test_check_valid_label(" foo ", true);
    test_check_valid_label("a\\]b", true);
    test_check_valid_label("a\\[b", true);
    test_check_valid_label("\\\\", true);

    /* 空、空白だけ（スペース、タブ、行末）は不成立 */
    test_check_valid_label("", false);
    test_check_valid_label(" ", false);
    test_check_valid_label(" \t\n\r\n  ", false);

    /* エスケープされない括弧は不成立 */
    test_check_valid_label("a]b", false);
    test_check_valid_label("a[b", false);
    test_check_valid_label("a\\\\]b", false);
    test_check_valid_label("[a]", false);
}

NAOS_TEST(label_normalize)
{
    amark_buffer_t left;
    amark_buffer_t right;
    amark_slice_t left_slice;
    amark_slice_t right_slice;

    test_check_normalize("Foo", "foo");
    test_check_normalize("  Foo \t\n  BAR\r\nbaz  ", "foo bar baz");
    test_check_normalize(" \t\n ", "");
    test_check_normalize("", "");

    /* エスケープは解決しない */
    test_check_normalize("Foo\\!", "foo\\!");

    /* 畳み込み: ギリシャ文字、1 文字から複数文字への畳み込み */
    test_check_normalize("\xCE\x91\xCE\x93\xCE\xA9", "\xCE\xB1\xCE\xB3\xCF\x89");
    test_check_normalize("\xE1\xBA\x9E", "ss");

    /* `ẞ` と `SS` の正規化の結果が一致する（要件 7.7） */
    amark_buffer_init(&left);
    amark_buffer_init(&right);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_normalize_label(SLICE("\xE1\xBA\x9E"), &left));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_normalize_label(SLICE("SS"), &right));
    left_slice = amark_buffer_as_slice(&left);
    right_slice = amark_buffer_as_slice(&right);
    NAOS_CHECK_MEM_EQ(left_slice.data, left_slice.len, right_slice.data, right_slice.len);
    amark_buffer_deinit(&left);
    amark_buffer_deinit(&right);

    /* 追記である */
    amark_buffer_init(&left);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_char(&left, 'x'));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_normalize_label(SLICE(" A  B "), &left));
    left_slice = amark_buffer_as_slice(&left);
    NAOS_CHECK_MEM_EQ("xa b", 4u, left_slice.data, left_slice.len);
    amark_buffer_deinit(&left);

    /* 不正な引数 */
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_syntax_normalize_label(SLICE("a"), NULL));
}

NAOS_TEST(label_normalize_allocation_failure)
{
    size_t successes;

    test_allocator_install();

    for (successes = 0; successes < 16u; successes++)
    {
        amark_buffer_t out;
        amark_error_t error;

        amark_buffer_init(&out);
        test_allocator_never_fail();
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_char(&out, 'x'));
        test_allocator_fail_after(successes);
        error = amark_syntax_normalize_label(
            SLICE("  Some \xE1\xBA\x9E Long  Label That Grows The Buffer Several Times Over And Over  "), &out);
        test_allocator_never_fail();
        if (error == AMARK_OK)
        {
            NAOS_CHECK_UINT_EQ(1u + strlen("some ss long label that grows the buffer several times over and over"),
                               amark_buffer_as_slice(&out).len);
        }
        else
        {
            /* 失敗したら呼び出し前の長さに戻る */
            NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, error);
            NAOS_CHECK_MEM_EQ("x", 1u, amark_buffer_as_slice(&out).data, amark_buffer_as_slice(&out).len);
        }

        amark_buffer_deinit(&out);
        NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
    }

    test_allocator_uninstall();
}

NAOS_TEST(destination_bracketed)
{
    test_check_destination("<a b>", 5u, "a b", true);
    test_check_destination("<a b> \"t\"", 5u, "a b", true);
    test_check_destination("<>", 2u, "", true);
    test_check_destination("<a\\>b>", 6u, "a\\>b", true);
    test_check_destination("<a\\<b>", 6u, "a\\<b", true);
    test_check_destination("<a(b>", 5u, "a(b", true);

    /* 行末とエスケープされない `<` を含まない。閉じがなければ不成立（括弧の釣り合う形に戻らない） */
    test_check_destination("<a\nb>", 0u, NULL, false);
    test_check_destination("<a\rb>", 0u, NULL, false);
    test_check_destination("<a<b>", 0u, NULL, false);
    test_check_destination("<abc", 0u, NULL, false);
    test_check_destination("<abc\\>", 0u, NULL, false);
}

NAOS_TEST(destination_plain)
{
    test_check_destination("/url", 4u, "/url", false);
    test_check_destination("/url \"title\"", 4u, "/url", false);
    test_check_destination("a\tb", 1u, "a", false);
    test_check_destination("a\nb", 1u, "a", false);
    test_check_destination("ab\x01"
                           "c",
                           2u, "ab", false);
    test_check_destination("ab\x7F"
                           "c",
                           2u, "ab", false);
    test_check_destination("foo(bar)baz rest", 11u, "foo(bar)baz", false);
    test_check_destination("a)b", 1u, "a", false);
    test_check_destination("a\\(b", 4u, "a\\(b", false);
    test_check_destination("a\\)b)", 4u, "a\\)b", false);
    test_check_destination("a>b", 3u, "a>b", false);
    test_check_destination("\xC2\xA0x", 3u, "\xC2\xA0x", false);

    /* 釣り合わない `(`、空、スペースで始まる、`)` で始まるものは不成立 */
    test_check_destination("(a", 0u, NULL, false);
    test_check_destination("a(b(c)", 0u, NULL, false);
    test_check_destination("", 0u, NULL, false);
    test_check_destination(" a", 0u, NULL, false);
    test_check_destination(")a", 0u, NULL, false);

    /* 途中の位置から、範囲外 */
    {
        size_t end = 0;
        amark_slice_t raw = amark_slice_make(NULL, 0);
        bool bracketed = true;

        NAOS_REQUIRE_TRUE(amark_syntax_scan_link_destination(SLICE("](/u) x"), 2, &end, &raw, &bracketed));
        NAOS_CHECK_UINT_EQ(4u, end);
        NAOS_CHECK_MEM_EQ("/u", 2u, raw.data, raw.len);
        NAOS_CHECK_FALSE(bracketed);
        NAOS_CHECK_FALSE(amark_syntax_scan_link_destination(SLICE("ab"), 2, &end, &raw, &bracketed));
        NAOS_CHECK_FALSE(amark_syntax_scan_link_destination(SLICE("ab"), 9, &end, &raw, &bracketed));
    }
}

NAOS_TEST(destination_paren_depth)
{
    amark_buffer_t open;
    amark_buffer_t dest;
    size_t i;
    size_t end;
    amark_slice_t raw;
    bool bracketed;

    /* 32 段は成立、33 段は不成立（要件 9.5） */
    test_build_repeat(&open, "", "(", 32u, "a");
    test_build_repeat(&dest, open.data, ")", 32u, " x");
    NAOS_REQUIRE_TRUE(amark_syntax_scan_link_destination(amark_buffer_as_slice(&dest), 0, &end, &raw, &bracketed));
    NAOS_CHECK_UINT_EQ(65u, end);
    NAOS_CHECK_UINT_EQ(65u, raw.len);
    NAOS_CHECK_FALSE(bracketed);
    amark_buffer_deinit(&open);
    amark_buffer_deinit(&dest);

    test_build_repeat(&open, "", "(", 33u, "a");
    test_build_repeat(&dest, open.data, ")", 33u, " x");
    NAOS_CHECK_FALSE(amark_syntax_scan_link_destination(amark_buffer_as_slice(&dest), 0, &end, &raw, &bracketed));
    amark_buffer_deinit(&open);
    amark_buffer_deinit(&dest);

    /* 入れ子でなく並んだ括弧は段を増やさない */
    amark_buffer_init(&dest);
    for (i = 0; i < 100u; i++)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&dest, "(a)"));
    }

    NAOS_REQUIRE_TRUE(amark_syntax_scan_link_destination(amark_buffer_as_slice(&dest), 0, &end, &raw, &bracketed));
    NAOS_CHECK_UINT_EQ(300u, end);
    amark_buffer_deinit(&dest);

    /* エスケープされた括弧は段に数えない */
    test_build_repeat(&dest, "", "\\(", 40u, "a");
    NAOS_REQUIRE_TRUE(amark_syntax_scan_link_destination(amark_buffer_as_slice(&dest), 0, &end, &raw, &bracketed));
    NAOS_CHECK_UINT_EQ(81u, end);
    amark_buffer_deinit(&dest);
}

NAOS_TEST(title_forms)
{
    test_check_title("\"title\"", 7u, "title");
    test_check_title("'title' x", 7u, "title");
    test_check_title("(title)", 7u, "title");
    test_check_title("\"\"", 2u, "");
    test_check_title("()", 2u, "");

    /* 閉じと同じ文字はエスケープされたものだけ。ほかの引用は含めてよい */
    test_check_title("\"a\\\"b\"", 6u, "a\\\"b");
    test_check_title("\"a'b\"", 5u, "a'b");
    test_check_title("'a\"b'", 5u, "a\"b");
    test_check_title("'a\\'b'", 6u, "a\\'b");
    test_check_title("(a\\(b\\)c)", 9u, "a\\(b\\)c");
    test_check_title("\"a\\\\\"b", 5u, "a\\\\");
    test_check_title("\"a\"b\"", 3u, "a");

    /* `(...)` ではエスケープされない `(` を含まない */
    test_check_title("(a(b)", 0u, NULL);

    /* 閉じがない、引用で始まらない */
    test_check_title("\"abc", 0u, NULL);
    test_check_title("\"abc\\\"", 0u, NULL);
    test_check_title("(abc", 0u, NULL);
    test_check_title("abc", 0u, NULL);
    test_check_title("", 0u, NULL);
}

NAOS_TEST(title_line_endings)
{
    size_t end = 0;
    amark_slice_t raw = amark_slice_make(NULL, 0);

    /* 行末を含んでよい */
    test_check_title("\"a\nb\"", 5u, "a\nb");
    test_check_title("'a\r\nb'", 6u, "a\r\nb");
    test_check_title("(a\rb)", 5u, "a\rb");
    test_check_title("\"\nb\"", 4u, "\nb");
    test_check_title("\"a\n  b\nc\"", 9u, "a\n  b\nc");

    /* 空行（スペースとタブだけの行を含む）を含まない */
    test_check_title("\"a\n\nb\"", 0u, NULL);
    test_check_title("\"a\n \t \nb\"", 0u, NULL);
    test_check_title("'a\r\n\r\nb'", 0u, NULL);
    test_check_title("(a\r\rb)", 0u, NULL);
    test_check_title("\"\n\n\"", 0u, NULL);
    test_check_title("\"a\n  \n\"", 0u, NULL);

    /* 途中の位置から、範囲外 */
    NAOS_REQUIRE_TRUE(amark_syntax_scan_link_title(SLICE("x 'ab' y"), 2, &end, &raw));
    NAOS_CHECK_UINT_EQ(6u, end);
    NAOS_CHECK_MEM_EQ("ab", 2u, raw.data, raw.len);
    NAOS_CHECK_FALSE(amark_syntax_scan_link_title(SLICE("'a'"), 3, &end, &raw));
    NAOS_CHECK_FALSE(amark_syntax_scan_link_title(SLICE("'a'"), 30, &end, &raw));
}

/* ---- HTML の走査（HtmlScan） ---- */

/* input（NUL 終端）の先頭から記憶なしで生 HTML を走査した結果が expected になることを確かめる */
static void test_check_html(const char *input, size_t expected)
{
    amark_slice_t text = amark_slice_make(input, strlen(input));
    amark_syntax_html_memo_t memo;

    NAOS_CHECK_UINT_EQ(expected, amark_syntax_scan_html_inline(text, 0, NULL));

    /* 新しい記憶を使っても同じ */
    amark_syntax_html_memo_init(&memo);
    NAOS_CHECK_UINT_EQ(expected, amark_syntax_scan_html_inline(text, 0, &memo));
}

/* input（NUL 終端）の HTML ブロックの開始条件の判定が expected になることを確かめる */
static void test_check_block_start(const char *input, bool can_be_kind7, int expected)
{
    NAOS_CHECK_INT_EQ(expected, amark_syntax_html_block_start(amark_slice_make(input, strlen(input)), can_be_kind7));
}

/* input（NUL 終端）が種類 kind の終了条件を含むかが expected であることを確かめる */
static void test_check_block_ends(int kind, const char *input, bool expected)
{
    NAOS_CHECK_TRUE(amark_syntax_html_block_ends(kind, amark_slice_make(input, strlen(input))) == expected);
}

NAOS_TEST(html_open_tags)
{
    /* 仕様の例の形 */
    test_check_html("<a><bab>", 3u);
    test_check_html("<bab>", 5u);
    test_check_html("<c2c>", 5u);
    test_check_html("<a/>", 4u);
    test_check_html("<b2/>", 5u);
    test_check_html("<a  />", 6u);
    test_check_html("<b2\ndata=\"foo\" >", 16u);
    test_check_html("<a foo=\"bar\" bam = 'baz <em>\"</em>'\n_boolean zoop:33=zoop:33 />", 63u);
    test_check_html("<Foo>", 5u);
    test_check_html("<responsive-image src=\"foo.jpg\" />", 34u);
    test_check_html("<a-1->", 6u);

    /* 属性の値の 3 つの形と、`=` の前後の空白（行末を 1 つまで） */
    test_check_html("<a b=c>", 7u);
    test_check_html("<a b='c'>", 9u);
    test_check_html("<a b=\"c\">", 9u);
    test_check_html("<a b=''>", 8u);
    test_check_html("<a b=\"\">", 8u);
    test_check_html("<a b =\tc>", 9u);
    test_check_html("<a b\n=\nc>", 9u);
    test_check_html("<a b\r\n= c>", 10u);
    test_check_html("<a b=\"x\ny\">", 11u);
    test_check_html("<a _b :c d.e-f:1>", 17u);
    test_check_html("<a b c=d e>", 11u);
    test_check_html("<a\tb>", 5u);
    test_check_html("<a\r\nb>", 6u);
    test_check_html("<a \n b>", 7u);
    test_check_html("<a\n/>", 5u);
    test_check_html("<a b='\"'>", 9u);

    /* タグ名の誤り */
    test_check_html("<33>", 0u);
    test_check_html("<__>", 0u);
    test_check_html("< a>", 0u);
    test_check_html("<>", 0u);
    test_check_html("<", 0u);
    test_check_html("<a", 0u);
    test_check_html("<a_b>", 0u);

    /* 属性名の誤り、属性の前の空白がない */
    test_check_html("<a h*#ref=\"hi\">", 0u);
    test_check_html("<a 1b>", 0u);
    test_check_html("<a -b>", 0u);
    test_check_html("<a href='bar'title=title>", 0u);
    test_check_html("<a b=\"c\"d>", 0u);

    /* 値の誤り */
    test_check_html("<a href=\"hi'>", 0u);
    test_check_html("<a href=hi'>", 0u);
    test_check_html("<a b=>", 0u);
    test_check_html("<a b= >", 0u);
    test_check_html("<a b=c`d>", 0u);
    test_check_html("<a b=c=d>", 0u);
    test_check_html("<a b=c<d>", 0u);
    test_check_html("<a b='c>", 0u);
    test_check_html("<a b=\"c", 0u);
    test_check_html("<foo bar=baz\nbim!bop />", 0u);

    /* `/` の後の空白、`/` の重複 */
    test_check_html("<bar/ >", 0u);
    test_check_html("<a//>", 0u);

    /* 空白の中の行末は 1 つまで */
    test_check_html("<a\n\n>", 0u);
    test_check_html("<a\n \nb>", 0u);
    test_check_html("<a\r\r>", 0u);
    test_check_html("<a\n\r>", 0u);
    test_check_html("<a b\n\n=c>", 0u);
    test_check_html("<a b=\n\nc>", 0u);
}

NAOS_TEST(html_closing_tags)
{
    test_check_html("</a>", 4u);
    test_check_html("</foo >", 7u);
    test_check_html("</A-1\t>", 7u);
    test_check_html("</a\n>", 5u);
    test_check_html("</a\r\n >", 7u);

    test_check_html("</a href=\"foo\">", 0u);
    test_check_html("</a/>", 0u);
    test_check_html("</>", 0u);
    test_check_html("</ a>", 0u);
    test_check_html("</1>", 0u);
    test_check_html("</a", 0u);
    test_check_html("</", 0u);
    test_check_html("</a\n\n>", 0u);
}

NAOS_TEST(html_comments)
{
    /* 0.31.2 の短い形 */
    test_check_html("<!-->", 5u);
    test_check_html("<!--->", 6u);
    test_check_html("<!-->-->", 5u);
    test_check_html("<!--->-->", 6u);

    test_check_html("<!---->", 7u);
    test_check_html("<!-- foo -->", 12u);
    test_check_html("<!-- a -- b -->", 15u);
    test_check_html("<!-- a\n\nb -->", 13u);
    test_check_html("<!-- a --->", 11u);
    test_check_html("<!-- a --> -->", 10u);
    test_check_html("<!--a-->", 8u);

    test_check_html("<!--", 0u);
    test_check_html("<!-- a", 0u);
    test_check_html("<!-- a ->", 0u);
    test_check_html("<!-- a -- >", 0u);
    test_check_html("<!-", 0u);
    test_check_html("<!->", 0u);
    test_check_html("<!-a-->", 0u);
}

NAOS_TEST(html_processing_instructions)
{
    test_check_html("<?php echo $a; ?>", 17u);
    test_check_html("<?\?>", 4u);
    test_check_html("<?a?>", 5u);
    test_check_html("<?\n?>", 5u);
    test_check_html("<?>?>", 5u);
    test_check_html("<?a?>?>", 5u);

    test_check_html("<?>", 0u);
    test_check_html("<?", 0u);
    test_check_html("<?a ? >", 0u);
    test_check_html("<?a?", 0u);
}

NAOS_TEST(html_declarations)
{
    test_check_html("<!ELEMENT br EMPTY>", 19u);
    test_check_html("<!a>", 4u);
    test_check_html("<!DOCTYPE html>", 15u);
    test_check_html("<!a\nb>", 6u);
    test_check_html("<!a>>", 4u);

    test_check_html("<!>", 0u);
    test_check_html("<!1>", 0u);
    test_check_html("<! a>", 0u);
    test_check_html("<!A", 0u);
    test_check_html("<!A b", 0u);
}

NAOS_TEST(html_cdata)
{
    test_check_html("<![CDATA[>&<]]>", 15u);
    test_check_html("<![CDATA[]]>", 12u);
    test_check_html("<![CDATA[a]]b]]>", 16u);
    test_check_html("<![CDATA[\n]]>", 13u);
    test_check_html("<![CDATA[]]>]]>", 12u);

    test_check_html("<![CDATA[", 0u);
    test_check_html("<![CDATA[ ]]", 0u);
    test_check_html("<![CDATA[ ]>", 0u);
    test_check_html("<![cdata[a]]>", 0u);
    test_check_html("<![CDATA", 0u);
    test_check_html("<![", 0u);
}

NAOS_TEST(html_scan_offset)
{
    amark_slice_t text = SLICE("ab <x> </y> <!-- c --> d");

    NAOS_CHECK_UINT_EQ(3u, amark_syntax_scan_html_inline(text, 3, NULL));
    NAOS_CHECK_UINT_EQ(4u, amark_syntax_scan_html_inline(text, 7, NULL));
    NAOS_CHECK_UINT_EQ(10u, amark_syntax_scan_html_inline(text, 12, NULL));

    /* '<' でない位置、範囲外 */
    NAOS_CHECK_UINT_EQ(0u, amark_syntax_scan_html_inline(text, 0, NULL));
    NAOS_CHECK_UINT_EQ(0u, amark_syntax_scan_html_inline(text, 4, NULL));
    NAOS_CHECK_UINT_EQ(0u, amark_syntax_scan_html_inline(text, text.len, NULL));
    NAOS_CHECK_UINT_EQ(0u, amark_syntax_scan_html_inline(text, text.len + 10u, NULL));
    NAOS_CHECK_UINT_EQ(0u, amark_syntax_scan_html_inline(amark_slice_make(NULL, 0), 0, NULL));

    /* 内容の末尾で終わるタグ */
    NAOS_CHECK_UINT_EQ(3u, amark_syntax_scan_html_inline(SLICE("a<b>"), 1, NULL));
    NAOS_CHECK_UINT_EQ(0u, amark_syntax_scan_html_inline(SLICE("a<b"), 1, NULL));
}

NAOS_TEST(html_memo_records)
{
    amark_syntax_html_memo_t memo;
    amark_slice_t text;

    /* 初期化ですべて未調査 */
    memo.no_comment_end_from = 1u;
    memo.no_pi_end_from = 2u;
    memo.no_cdata_end_from = 3u;
    memo.no_declaration_end_from = 4u;
    amark_syntax_html_memo_init(&memo);
    NAOS_CHECK_UINT_EQ(SIZE_MAX, memo.no_comment_end_from);
    NAOS_CHECK_UINT_EQ(SIZE_MAX, memo.no_pi_end_from);
    NAOS_CHECK_UINT_EQ(SIZE_MAX, memo.no_cdata_end_from);
    NAOS_CHECK_UINT_EQ(SIZE_MAX, memo.no_declaration_end_from);
    amark_syntax_html_memo_init(NULL);

    /* 見つからなかった探索は開始位置（開きの並びの直後）を記録する。種類ごとに別の項目 */
    text = SLICE("x <!-- <? <![CDATA[ <!A ");
    NAOS_CHECK_UINT_EQ(0u, amark_syntax_scan_html_inline(text, 20, &memo));
    NAOS_CHECK_UINT_EQ(23u, memo.no_declaration_end_from);
    NAOS_CHECK_UINT_EQ(0u, amark_syntax_scan_html_inline(text, 10, &memo));
    NAOS_CHECK_UINT_EQ(19u, memo.no_cdata_end_from);
    NAOS_CHECK_UINT_EQ(0u, amark_syntax_scan_html_inline(text, 7, &memo));
    NAOS_CHECK_UINT_EQ(9u, memo.no_pi_end_from);
    NAOS_CHECK_UINT_EQ(0u, amark_syntax_scan_html_inline(text, 2, &memo));
    NAOS_CHECK_UINT_EQ(6u, memo.no_comment_end_from);
    NAOS_CHECK_UINT_EQ(23u, memo.no_declaration_end_from);

    /* 後ろから前へ探すと、記録はより前の開始位置に下がる */
    amark_syntax_html_memo_init(&memo);
    text = SLICE("<!-- a <!-- b");
    NAOS_CHECK_UINT_EQ(0u, amark_syntax_scan_html_inline(text, 7, &memo));
    NAOS_CHECK_UINT_EQ(11u, memo.no_comment_end_from);
    NAOS_CHECK_UINT_EQ(0u, amark_syntax_scan_html_inline(text, 0, &memo));
    NAOS_CHECK_UINT_EQ(4u, memo.no_comment_end_from);

    /* 成立した探索と、探索の要らない短い形は記録しない */
    amark_syntax_html_memo_init(&memo);
    NAOS_CHECK_UINT_EQ(10u, amark_syntax_scan_html_inline(SLICE("<!-- a -->"), 0, &memo));
    NAOS_CHECK_UINT_EQ(5u, amark_syntax_scan_html_inline(SLICE("<!-->"), 0, &memo));
    NAOS_CHECK_UINT_EQ(6u, amark_syntax_scan_html_inline(SLICE("<!--->"), 0, &memo));
    NAOS_CHECK_UINT_EQ(SIZE_MAX, memo.no_comment_end_from);
}

NAOS_TEST(html_memo_short_circuits)
{
    amark_syntax_html_memo_t memo;
    amark_slice_t text = SLICE("<!-- a --> <? b ?> <![CDATA[ c ]]> <!D e>");

    /* 記録の位置以降から始まる同種の探索は、閉じがあっても読まずに不成立にする */
    amark_syntax_html_memo_init(&memo);
    memo.no_comment_end_from = 4u;
    memo.no_pi_end_from = 13u;
    memo.no_cdata_end_from = 28u;
    memo.no_declaration_end_from = 37u;
    NAOS_CHECK_UINT_EQ(0u, amark_syntax_scan_html_inline(text, 0, &memo));
    NAOS_CHECK_UINT_EQ(0u, amark_syntax_scan_html_inline(text, 11, &memo));
    NAOS_CHECK_UINT_EQ(0u, amark_syntax_scan_html_inline(text, 19, &memo));
    NAOS_CHECK_UINT_EQ(0u, amark_syntax_scan_html_inline(text, 35, &memo));

    /* 記録が変わらない。タグは記憶の影響を受けない */
    NAOS_CHECK_UINT_EQ(4u, memo.no_comment_end_from);
    NAOS_CHECK_UINT_EQ(13u, memo.no_pi_end_from);
    NAOS_CHECK_UINT_EQ(28u, memo.no_cdata_end_from);
    NAOS_CHECK_UINT_EQ(37u, memo.no_declaration_end_from);
    NAOS_CHECK_UINT_EQ(3u, amark_syntax_scan_html_inline(SLICE("<a>"), 0, &memo));

    /* 記録の位置より前から始まる探索は、記録の位置の手前から始まる閉じがあれば成立する */
    amark_syntax_html_memo_init(&memo);
    memo.no_comment_end_from = 8u;
    NAOS_CHECK_UINT_EQ(10u, amark_syntax_scan_html_inline(text, 0, &memo));
    memo.no_comment_end_from = 7u;
    NAOS_CHECK_UINT_EQ(0u, amark_syntax_scan_html_inline(text, 0, &memo));
    NAOS_CHECK_UINT_EQ(4u, memo.no_comment_end_from);
}

/* 閉じのない構造の連続の類型で確かめる記憶の項目 */
typedef enum test_html_memo_field
{
    TEST_MEMO_COMMENT,
    TEST_MEMO_PI,
    TEST_MEMO_CDATA,
    TEST_MEMO_DECLARATION
} test_html_memo_field_t;

static size_t test_memo_value(const amark_syntax_html_memo_t *memo, test_html_memo_field_t field)
{
    switch (field)
    {
    case TEST_MEMO_COMMENT:
        return memo->no_comment_end_from;
    case TEST_MEMO_PI:
        return memo->no_pi_end_from;
    case TEST_MEMO_CDATA:
        return memo->no_cdata_end_from;
    default:
        return memo->no_declaration_end_from;
    }
}

/*
 * 内容 prefix + unit × count（unit は '<' で始まる）の各 '<' から記憶を使って走査し、どれも成立しないことと、
 * field の記録が最初の探索の開始位置 expected_from に定まって最後まで変わらないこと（2 個目以降の探索は記憶で
 * 読まずに不成立になるため、閉じの並びの探索で読むバイト数は内容の長さ以下、走査全体でその定数倍）を確かめる。
 * 記憶なしでは探索ごとに内容の末尾まで読む二乗の仕事になるため、CPU 時間 5 秒以内（要件 9.2 の目安）も確かめる
 */
static void test_check_unclosed_repeat(const char *prefix, const char *unit, size_t count, test_html_memo_field_t field,
                                       size_t expected_from)
{
    amark_buffer_t content;
    amark_slice_t text;
    amark_syntax_html_memo_t memo;
    size_t matched = 0;
    size_t starts = 0;
    bool stable = true;
    size_t i;
    clock_t begin;
    double seconds;

    test_build_repeat(&content, prefix, unit, count, "");
    text = amark_buffer_as_slice(&content);
    amark_syntax_html_memo_init(&memo);

    begin = clock();
    for (i = 0; i < text.len; i++)
    {
        if (text.data[i] != '<')
        {
            continue;
        }

        starts++;
        matched += amark_syntax_scan_html_inline(text, i, &memo);
        if ((starts > 1u) && (test_memo_value(&memo, field) != expected_from))
        {
            stable = false;
        }
    }

    seconds = (double)(clock() - begin) / (double)CLOCKS_PER_SEC;
    NAOS_CHECK_UINT_EQ(0u, matched);
    NAOS_CHECK_TRUE(starts >= count);
    NAOS_CHECK_UINT_EQ(expected_from, test_memo_value(&memo, field));
    NAOS_CHECK_TRUE(stable);
    NAOS_CHECK_TRUE(seconds < 5.0);
    amark_buffer_deinit(&content);
}

NAOS_TEST(html_unclosed_repeat_is_linear)
{
    /* `"</" + "<!--"×300000`: 最初の `<!--`（位置 2）の探索が位置 6 から末尾まで読み、以後は記憶で不成立 */
    test_check_unclosed_repeat("</", "<!--", 300000u, TEST_MEMO_COMMENT, 6u);
    test_check_unclosed_repeat("", "<?", 300000u, TEST_MEMO_PI, 2u);
    test_check_unclosed_repeat("", "<![CDATA[", 300000u, TEST_MEMO_CDATA, 9u);
    test_check_unclosed_repeat("", "<!A ", 300000u, TEST_MEMO_DECLARATION, 3u);
}

NAOS_TEST(html_block_start_kinds_1_to_5)
{
    /* 種類 1: pre、script、style、textarea（大文字小文字を区別しない）の後にスペース、タブ、`>`、行末 */
    test_check_block_start("<pre>", false, 1);
    test_check_block_start("<script", false, 1);
    test_check_block_start("<STYLE type=\"x\"", false, 1);
    test_check_block_start("<textarea\t", false, 1);
    test_check_block_start("<TextArea\n", false, 1);
    test_check_block_start("<pre\r\n", false, 1);
    test_check_block_start("<pre>x</pre>", false, 1);
    test_check_block_start("<pree>", false, 0);
    test_check_block_start("<pre/>", false, 0);
    test_check_block_start("<pre/>", true, 0);
    test_check_block_start("</pre>", false, 0);
    test_check_block_start("<scripts>", true, 7);

    /* 種類 2〜5 */
    test_check_block_start("<!--", false, 2);
    test_check_block_start("<!-- a -->", false, 2);
    test_check_block_start("<!-->", false, 2);
    test_check_block_start("<!-", false, 0);
    test_check_block_start("<?", false, 3);
    test_check_block_start("<?php", false, 3);
    test_check_block_start("<!A", false, 4);
    test_check_block_start("<!doctype html>", false, 4);
    test_check_block_start("<!1", false, 0);
    test_check_block_start("<!", false, 0);
    test_check_block_start("<![CDATA[", false, 5);
    test_check_block_start("<![CDATA[x]]>", false, 5);
    test_check_block_start("<![CDATA", false, 0);
    test_check_block_start("<![cdata[", false, 0);

    /* '<' で始まらない、空 */
    test_check_block_start(" <pre>", true, 0);
    test_check_block_start("pre", true, 0);
    test_check_block_start("", true, 0);
    test_check_block_start("<", true, 0);
}

NAOS_TEST(html_block_start_kind_6)
{
    static const char *const names[] = {
        "address",  "article",    "aside",  "base",    "basefont", "blockquote", "body",     "caption",  "center",
        "col",      "colgroup",   "dd",     "details", "dialog",   "dir",        "div",      "dl",       "dt",
        "fieldset", "figcaption", "figure", "footer",  "form",     "frame",      "frameset", "h1",       "h2",
        "h3",       "h4",         "h5",     "h6",      "head",     "header",     "hr",       "html",     "iframe",
        "legend",   "li",         "link",   "main",    "menu",     "menuitem",   "nav",      "noframes", "ol",
        "optgroup", "option",     "p",      "param",   "search",   "section",    "summary",  "table",    "tbody",
        "td",       "tfoot",      "th",     "thead",   "title",    "tr",         "track",    "ul"};
    char line[32];
    size_t i;

    NAOS_CHECK_UINT_EQ(62u, sizeof(names) / sizeof(names[0]));
    for (i = 0; i < (sizeof(names) / sizeof(names[0])); i++)
    {
        size_t len = strlen(names[i]);

        NAOS_REQUIRE_TRUE((len + 4u) < sizeof(line));
        line[0] = '<';
        memcpy(line + 1, names[i], len);
        line[len + 1u] = '\0';
        test_check_block_start(line, false, 6);
        line[len + 1u] = '>';
        line[len + 2u] = '\0';
        test_check_block_start(line, false, 6);
        line[0] = '<';
        line[1] = '/';
        memcpy(line + 2, names[i], len);
        line[len + 2u] = '/';
        line[len + 3u] = '>';
        line[len + 4u] = '\0';
        test_check_block_start(line, false, 6);
    }

    /* 続く文字: スペース、タブ、行末、`>`、`/>`。大文字小文字を区別しない */
    test_check_block_start("<DIV class=\"x\"", false, 6);
    test_check_block_start("<div\t", false, 6);
    test_check_block_start("<div\n", false, 6);
    test_check_block_start("<div\r\n", false, 6);
    test_check_block_start("</Table>", false, 6);
    test_check_block_start("<hr/>", false, 6);
    test_check_block_start("<div *?\?\?-&&&-<---", false, 6);

    /* 名前の一部だけの一致、その他の続く文字 */
    test_check_block_start("<divs>", false, 0);
    test_check_block_start("<divs>", true, 7);
    test_check_block_start("<div-x>", true, 7);
    test_check_block_start("<h7>", true, 7);
    test_check_block_start("<h1x", true, 0);
    test_check_block_start("<div/", false, 0);
    test_check_block_start("<div/ >", true, 0);
    test_check_block_start("</ div>", true, 0);
}

NAOS_TEST(html_block_start_kind_7)
{
    /* 完全な開きタグか閉じタグの後にスペースとタブだけ。段落を中断できるときは判定しない */
    test_check_block_start("<a href=\"foo\">", true, 7);
    test_check_block_start("<a href=\"foo\">", false, 0);
    test_check_block_start("</ins>", true, 7);
    test_check_block_start("<Warning>  \t", true, 7);
    test_check_block_start("<del>\n", true, 7);
    test_check_block_start("<del>\r\n", true, 7);
    test_check_block_start("<a/>", true, 7);
    test_check_block_start("</pre >", true, 7);
    test_check_block_start("</script>", true, 7);

    /* タグの後に別の文字、不完全なタグ、開きタグの名前が種類 1 のもの */
    test_check_block_start("<del>*foo*</del>", true, 0);
    test_check_block_start("<a> b", true, 0);
    test_check_block_start("<a href=\"foo\"", true, 0);
    test_check_block_start("<a h*ref>", true, 0);
    test_check_block_start("<script/>", true, 0);
    test_check_block_start("<style/>", true, 0);
    test_check_block_start("<textarea/>", true, 0);
    test_check_block_start("<!-- a", true, 2);
}

NAOS_TEST(html_block_ends)
{
    /* 種類 1: どの終わりのタグでもよい（大文字小文字を区別しない） */
    test_check_block_ends(1, "</pre>", true);
    test_check_block_ends(1, "a </SCRIPT> b", true);
    test_check_block_ends(1, "</style>", true);
    test_check_block_ends(1, "</TextArea>", true);
    test_check_block_ends(1, "<pre> </script>", true);
    test_check_block_ends(1, "</pre", false);
    test_check_block_ends(1, "</pre >", false);
    test_check_block_ends(1, "</div>", false);
    test_check_block_ends(1, "< /pre>", false);
    test_check_block_ends(1, "</<pre>", false);
    test_check_block_ends(1, "<</pre>", true);

    test_check_block_ends(2, "a -->", true);
    test_check_block_ends(2, "<!-->", true);
    test_check_block_ends(2, "-- >", false);
    test_check_block_ends(2, "->", false);
    test_check_block_ends(3, "a ?>", true);
    test_check_block_ends(3, "? >", false);
    test_check_block_ends(4, "a >", true);
    test_check_block_ends(4, "a", false);
    test_check_block_ends(5, "a ]]>", true);
    test_check_block_ends(5, "]] >", false);
    test_check_block_ends(5, "]>", false);

    /* 種類 6・7 とそれ以外は常に偽 */
    test_check_block_ends(6, "</div>", false);
    test_check_block_ends(7, "</a> -->", false);
    test_check_block_ends(0, "-->", false);
    test_check_block_ends(8, "-->", false);
    test_check_block_ends(2, "", false);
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

NAOS_SUITE(link_scan,
    NAOS_ADD_TEST(label_length_limit),
    NAOS_ADD_TEST(label_brackets),
    NAOS_ADD_TEST(label_validity),
    NAOS_ADD_TEST(label_normalize),
    NAOS_ADD_TEST(label_normalize_allocation_failure),
    NAOS_ADD_TEST(destination_bracketed),
    NAOS_ADD_TEST(destination_plain),
    NAOS_ADD_TEST(destination_paren_depth),
    NAOS_ADD_TEST(title_forms),
    NAOS_ADD_TEST(title_line_endings)
)

NAOS_SUITE(html_scan,
    NAOS_ADD_TEST(html_open_tags),
    NAOS_ADD_TEST(html_closing_tags),
    NAOS_ADD_TEST(html_comments),
    NAOS_ADD_TEST(html_processing_instructions),
    NAOS_ADD_TEST(html_declarations),
    NAOS_ADD_TEST(html_cdata),
    NAOS_ADD_TEST(html_scan_offset),
    NAOS_ADD_TEST(html_memo_records),
    NAOS_ADD_TEST(html_memo_short_circuits),
    NAOS_ADD_TEST(html_unclosed_repeat_is_linear),
    NAOS_ADD_TEST(html_block_start_kinds_1_to_5),
    NAOS_ADD_TEST(html_block_start_kind_6),
    NAOS_ADD_TEST(html_block_start_kind_7),
    NAOS_ADD_TEST(html_block_ends)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(entity_and_escape),
    NAOS_ADD_SUITE(link_scan),
    NAOS_ADD_SUITE(html_scan)
)
/* clang-format on */
