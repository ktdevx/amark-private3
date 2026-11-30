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
 * - インラインの規則（公開 API の amark_syntax_*_create と amark_dialect_* で組み立てた方言の解析の木）:
 *   - バックスラッシュエスケープ: ASCII 句読点の全 32 文字、エスケープされた `*` と `[` が `\` を除いたテキストに
 *     なり強調やリンクにならないこと、句読点でない文字の前の `\` がテキストのまま残ること（要件 6.1）
 *   - 文字参照: 名前付き・10 進・16 進の参照がテキストになり、`&#42;` が強調の記号にならないこと、不成立の並びが
 *     元のままのテキストになること（要件 6.2、6.3）
 *   - 改行: `\` と行末、2 個以上と 1 個のスペースの行末、行末の直前のスペースがテキストから除かれること、
 *     `&#32;&#32;` の直後の行末がソフト改行で文字参照のスペースが残ること、段落と見出しの最後の `\` が
 *     テキストになること（要件 6.6）
 *   - 規則を外した方言では元の文字のままテキストになること、確保の失敗が解析の失敗になり領域を残さないこと
 *   - 強調と強い強調: flanking（Unicode の空白と句読点、内容の端を行末とみなす）、`_` の単語内の制限、入れ子、
 *     rule of 3、強調を外した方言でのテキスト、cmark の病的入力の類型が時間内に規定の個数のノードになること、
 *     確保の失敗（要件 1.3、7.1、7.2）
 *   - オートリンクと生 HTML: スキーム 2 / 32 / 33 文字と英字で始まる条件、スペース・`<`・行末・制御文字での不成立、
 *     メールの `mailto:` の前置と元の文字列の子、ドメインのラベル 63 / 64 文字と `-` の位置、生 HTML の各構造と
 *     不成立の境界、リンクの括弧・強調・コードスパンとの優先（仕様の例 524、526、536、538、344〜347）、
 *     生 HTML（とオートリンク）を外した方言でタグがテキストになること、記憶のインライン対象ごとの初期化、
 *     閉じのない構造の連続が時間内にテキストになること、確保の失敗（要件 1.3、6.7、6.8、7.8、9.1）
 */
#include "syntax/syntax_internal.h"

#include <amark/buffer.h>
#include <amark/dialect.h>
#include <amark/error.h>
#include <amark/extension.h>
#include <amark/memory.h>
#include <amark/node.h>
#include <amark/node_kind.h>
#include <amark/parser.h>
#include <amark/slice.h>
#include <amark/syntax.h>
#include <amark/utf8.h>

#include "support/test_allocator.h"
#include "support/test_tree_dump.h"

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

/* ---- インラインの規則（バックスラッシュエスケープ、文字参照、改行） ---- */

/* 文字列リテラル（NUL を含んでよい）とその長さ */
#define LIT(s) (s), (sizeof(s) - 1)

typedef amark_error_t (*test_rule_create_fn_t)(amark_extension_t **ext);

/* 規則の生成関数 creates[0, count) の拡張だけを持つ方言を作る */
static amark_dialect_t *test_rule_dialect(const test_rule_create_fn_t *creates, size_t count)
{
    amark_dialect_t *dialect = NULL;
    size_t i;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));

    for (i = 0; i < count; i++)
    {
        amark_extension_t *ext = NULL;

        NAOS_REQUIRE_INT_EQ(AMARK_OK, creates[i](&ext));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, ext));
    }

    return dialect;
}

/*
 * エスケープ・文字参照・改行の規則に、記号を解釈する強調とリンクの規則と、段落の最後の `\` を見出しでも
 * 確かめるための ATX 見出しの規則を加えた方言
 */
static amark_dialect_t *test_text_dialect(void)
{
    static const test_rule_create_fn_t creates[] = {
        amark_syntax_atx_heading_create, amark_syntax_backslash_escape_create,
        amark_syntax_entity_create,      amark_syntax_emphasis_create,
        amark_syntax_link_create,        amark_syntax_line_break_create};

    return test_rule_dialect(creates, sizeof(creates) / sizeof(creates[0]));
}

/* dialect で data を解析した文書のダンプが expected と一致することを確かめる */
static void test_expect(amark_dialect_t *dialect, const char *data, size_t len, const char *expected)
{
    amark_node_t *doc = NULL;
    char *dump;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(dialect, data, len, NULL, &doc));
    NAOS_REQUIRE_NOT_NULL(doc);
    dump = test_tree_dump_create(doc);
    NAOS_REQUIRE_NOT_NULL(dump);
    NAOS_CHECK_STR_EQ(expected, dump);
    test_tree_dump_free(dump);
    amark_node_destroy(doc);
}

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

NAOS_TEST(escape_ascii_punctuation)
{
    amark_dialect_t *dialect = test_text_dialect();

    /* ASCII 句読点の全 32 文字（仕様の例 12） */
    test_expect(
        dialect,
        LIT("\\!\\\"\\#\\$\\%\\&\\'\\(\\)\\*\\+\\,\\-\\.\\/\\:\\;\\<\\=\\>\\?\\@\\[\\\\\\]\\^\\_\\`\\{\\|\\}\\~"),
        "(document (paragraph (text \"!\\\"#$%&'()*+,-./:;<=>?@[\\\\]^_`{|}~\")))");

    /* エスケープされた `*` と `[` は `\` を除いたテキストで、強調やリンクの記号にならない */
    test_expect(dialect, LIT("\\*not emphasized*"), "(document (paragraph (text \"*not emphasized*\")))");
    test_expect(dialect, LIT("\\[not a link](/foo)"), "(document (paragraph (text \"[not a link](/foo)\")))");

    /* `\\` は `\` 1 個になり、続く文字はエスケープされない */
    test_expect(dialect, LIT("\\\\a"), "(document (paragraph (text \"\\\\a\")))");

    /* エスケープされた `&` は文字参照にならない */
    test_expect(dialect, LIT("\\&amp;"), "(document (paragraph (text \"&amp;\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(escape_other_characters_stay)
{
    amark_dialect_t *dialect = test_text_dialect();

    /* 句読点でない文字（英字、スペース、タブ、非 ASCII の句読点）の前の `\` はテキストのまま（仕様の例 13） */
    test_expect(dialect, LIT("\\\t\\A\\a\\ \\3\\\xCF\x86\\\xC2\xAB"),
                "(document (paragraph (text \"\\\\\\t\\\\A\\\\a\\\\ \\\\3\\\\\xCF\x86\\\\\xC2\xAB\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(entity_references_become_text)
{
    amark_dialect_t *dialect = test_text_dialect();

    /* 名前付き・10 進・16 進の参照は復号した文字のテキスト。2 コードポイントの名前も同じ（仕様の例 25〜27 の形） */
    test_expect(dialect, LIT("&nbsp; &amp; &copy; &ngE;"),
                "(document (paragraph (text \"\xC2\xA0 & \xC2\xA9 \xE2\x89\xA7\xCC\xB8\")))");
    test_expect(dialect, LIT("&#35; &#1234; &#0; &#X22; &#xD800;"),
                "(document (paragraph (text \"# \xD3\x92 \xEF\xBF\xBD \\\" \xEF\xBF\xBD\")))");

    /* 復号した `*` は強調の記号にならない（仕様の例 37） */
    test_expect(dialect, LIT("&#42;foo&#42;"), "(document (paragraph (text \"*foo*\")))");

    /* 復号した行末は改行のノードにならず、テキストの文字になる（仕様の例 39） */
    test_expect(dialect, LIT("foo&#10;&#10;bar"), "(document (paragraph (text \"foo\\n\\nbar\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(entity_failures_stay)
{
    amark_dialect_t *dialect = test_text_dialect();

    /* 不成立の並びは元の文字のままテキスト（仕様の例 28〜30） */
    test_expect(dialect, LIT("&nbsp &x; &#; &#x; &#87654321; &#abcdef0; &ThisIsNotDefined; &hi?;"),
                "(document (paragraph (text \"&nbsp &x; &#; &#x; &#87654321; &#abcdef0; &ThisIsNotDefined; "
                "&hi?;\")))");
    test_expect(dialect, LIT("&copy &MadeUpEntity; &"), "(document (paragraph (text \"&copy &MadeUpEntity; &\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(line_break_backslash)
{
    amark_dialect_t *dialect = test_text_dialect();

    /* `\` と行末はハード改行（仕様の例 634） */
    test_expect(dialect, LIT("foo\\\nbar"), "(document (paragraph (text \"foo\") (line_break) (text \"bar\")))");

    /* `\` の前のスペースはテキストに残る（ソースの行末の直前はスペースではなく `\`） */
    test_expect(dialect, LIT("foo \\\nbar"), "(document (paragraph (text \"foo \") (line_break) (text \"bar\")))");

    /* エスケープされた `\` の後の行末はソフト改行 */
    test_expect(dialect, LIT("foo\\\\\nbar"), "(document (paragraph (text \"foo\\\\\") (soft_break) (text \"bar\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(line_break_trailing_spaces)
{
    amark_dialect_t *dialect = test_text_dialect();

    /* 2 個以上のスペースの行末はハード改行で、スペースはテキストから除かれる（仕様の例 633、635） */
    test_expect(dialect, LIT("foo  \nbar"), "(document (paragraph (text \"foo\") (line_break) (text \"bar\")))");
    test_expect(dialect, LIT("foo       \nbar"), "(document (paragraph (text \"foo\") (line_break) (text \"bar\")))");

    /* 1 個のスペースとスペースなしの行末はソフト改行で、スペースは除かれる（仕様の例 648、649） */
    test_expect(dialect, LIT("foo \nbar"), "(document (paragraph (text \"foo\") (soft_break) (text \"bar\")))");
    test_expect(dialect, LIT("foo\nbar"), "(document (paragraph (text \"foo\") (soft_break) (text \"bar\")))");

    /* 句読点でない文字の前の `\` の後のスペースも数える */
    test_expect(dialect, LIT("a\\  \nb"), "(document (paragraph (text \"a\\\\\") (line_break) (text \"b\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(line_break_keeps_reference_spaces)
{
    amark_dialect_t *dialect = test_text_dialect();

    /* `&#32;&#32;` の直後の行末はソフト改行で、文字参照で得たスペースは残る */
    test_expect(dialect, LIT("foo&#32;&#32;\nbar"),
                "(document (paragraph (text \"foo  \") (soft_break) (text \"bar\")))");

    /* ソースのスペースだけを除く: 1 個ならソフト改行、2 個ならハード改行で、文字参照のスペースは残る */
    test_expect(dialect, LIT("foo&#32; \nbar"), "(document (paragraph (text \"foo \") (soft_break) (text \"bar\")))");
    test_expect(dialect, LIT("foo&#32;  \nbar"), "(document (paragraph (text \"foo \") (line_break) (text \"bar\")))");
    test_expect(dialect, LIT("foo &#32;\nbar"), "(document (paragraph (text \"foo  \") (soft_break) (text \"bar\")))");

    /* 文字参照のスペースが多くても戻す（静的な並びより長い場合） */
    test_expect(
        dialect,
        LIT("a&#32;&#32;&#32;&#32;&#32;&#32;&#32;&#32;&#32;&#32;&#32;&#32;&#32;&#32;&#32;&#32;&#32;&#32;&#32;&#32;"
            "&#32;&#32;&#32;&#32;&#32;&#32;&#32;&#32;&#32;&#32;&#32;&#32;&#32;&#32;&#32;&#32;&#32;&#32;&#32;&#32;"
            "  \nb"),
        "(document (paragraph (text \"a                                        \") (line_break) (text \"b\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(trailing_backslash_is_text)
{
    amark_dialect_t *dialect = test_text_dialect();

    /* 段落と見出しの最後の `\` はテキスト（仕様の例 644〜646）。段落の最後のスペースはハード改行にならない */
    test_expect(dialect, LIT("foo\\"), "(document (paragraph (text \"foo\\\\\")))");
    test_expect(dialect, LIT("foo  "), "(document (paragraph (text \"foo\")))");
    test_expect(dialect, LIT("# foo\\"), "(document (heading level=1 (text \"foo\\\\\")))");
    test_expect(dialect, LIT("foo\\\n\nbar"), "(document (paragraph (text \"foo\\\\\")) (paragraph (text \"bar\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(removed_rules_leave_text)
{
    static const test_rule_create_fn_t creates[] = {amark_syntax_emphasis_create};
    amark_dialect_t *dialect = test_rule_dialect(creates, sizeof(creates) / sizeof(creates[0]));

    /* 規則のない方言では `\`、文字参照、行末が元の文字のままテキストになる */
    test_expect(dialect, LIT("\\[a&amp;  \nb\\\nc"), "(document (paragraph (text \"\\\\[a&amp;  \\nb\\\\\\nc\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(text_rules_allocation_failure)
{
    static const char input[] = "\\*a&copy;&#32;  \nb&#32;\nc\\\nd &ngE;";
    amark_dialect_t *dialect = test_text_dialect();
    size_t successes;
    bool succeeded = false;

    /* 確保の失敗は解析の失敗になり、領域を残さない（後片付けで生存ブロックがないこと） */
    for (successes = 0; (successes < 4096u) && !succeeded; successes++)
    {
        amark_node_t *doc = NULL;
        amark_error_t error;

        test_allocator_fail_after(successes);
        error = amark_parser_parse(dialect, input, sizeof(input) - 1, NULL, &doc);
        test_allocator_never_fail();
        if (error == AMARK_OK)
        {
            succeeded = true;
            amark_node_destroy(doc);
        }
        else
        {
            NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, error);
            NAOS_CHECK_NULL(doc);
        }
    }

    NAOS_CHECK_TRUE(succeeded);
    test_expect(dialect, input, sizeof(input) - 1,
                "(document (paragraph (text \"*a\xC2\xA9 \") (line_break) (text \"b \") (soft_break) (text \"c\") "
                "(line_break) (text \"d \xE2\x89\xA7\xCC\xB8\")))");
    amark_dialect_destroy(dialect);
}

/* ---- インラインの規則（コードスパン） ---- */

/* コードスパンと、コードスパンの中でエスケープが効かないことを確かめるためのバックスラッシュエスケープの方言 */
static amark_dialect_t *test_code_span_dialect(void)
{
    static const test_rule_create_fn_t creates[] = {amark_syntax_backslash_escape_create,
                                                    amark_syntax_code_span_create};

    return test_rule_dialect(creates, sizeof(creates) / sizeof(creates[0]));
}

NAOS_TEST(code_span_run_lengths)
{
    amark_dialect_t *dialect = test_code_span_dialect();

    /* 開きと同じ長さの閉じの間がコード（仕様の例 328、329） */
    test_expect(dialect, LIT("`foo`"), "(document (paragraph (code \"foo\")))");
    test_expect(dialect, LIT("`` foo ` bar ``"), "(document (paragraph (code \"foo ` bar\")))");

    /* 長さの違う並びは閉じにならず、内容の一部になる（仕様の例 330） */
    test_expect(dialect, LIT("` `` `"), "(document (paragraph (code \"``\")))");

    /* 長さの違う閉じしかない開きはテキストで、後ろの並びは別のコードスパンになりうる（仕様の例 345、346） */
    test_expect(dialect, LIT("```foo``"), "(document (paragraph (text \"```foo``\")))");
    test_expect(dialect, LIT("`foo``bar``"), "(document (paragraph (text \"`foo\") (code \"bar\")))");

    /*
     * 記憶の利用: 最初の `` ` `` の探索が内容の終わりまで読んで長さ 2 の並びを記録した後、`` `` `` の開きは
     * 記録を使って開きの直後から探し、最初の長さ 2 の並びを閉じにする
     */
    test_expect(dialect, LIT("` `` x `` y"), "(document (paragraph (text \"` \") (code \"x\") (text \" y\")))");
    test_expect(dialect, LIT("`a ``b`` c`"), "(document (paragraph (code \"a ``b`` c\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(code_span_spaces)
{
    amark_dialect_t *dialect = test_code_span_dialect();

    /* 前後の両方がスペースなら 1 個ずつ除く（仕様の例 330〜332） */
    test_expect(dialect, LIT("`  ``  `"), "(document (paragraph (code \" `` \")))");
    test_expect(dialect, LIT("` b `"), "(document (paragraph (code \"b\")))");

    /* 片方だけのスペースは除かない（仕様の例 331） */
    test_expect(dialect, LIT("` a`"), "(document (paragraph (code \" a\")))");

    /* 除くのはスペースだけで、Unicode の空白は除かない（仕様の例 332 の形） */
    test_expect(dialect,
                LIT("`\xC2\xA0"
                    "b\xC2\xA0`"),
                "(document (paragraph (code \"\xC2\xA0"
                "b\xC2\xA0\")))");

    /* 行末はスペースに置き換え、その後で前後のスペースの規則を当てる（仕様の例 335、336） */
    test_expect(dialect, LIT("``\nfoo\nbar  \nbaz\n``"), "(document (paragraph (code \"foo bar   baz\")))");
    test_expect(dialect, LIT("``\nfoo \n``"), "(document (paragraph (code \"foo \")))");
    test_expect(dialect, LIT("`foo   bar \nbaz`"), "(document (paragraph (code \"foo   bar  baz\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(code_span_only_spaces)
{
    amark_dialect_t *dialect = test_code_span_dialect();

    /* スペースだけの内容は除かない（仕様の例 333、334 の形） */
    test_expect(dialect, LIT("` `"), "(document (paragraph (code \" \")))");
    test_expect(dialect, LIT("`  `"), "(document (paragraph (code \"  \")))");

    /* 行末から得たスペースだけの内容も除かない（継続行の先頭のスペースは段落が除く） */
    test_expect(dialect, LIT("a ` \n ` b"), "(document (paragraph (text \"a \") (code \"  \") (text \" b\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(code_span_unclosed)
{
    amark_dialect_t *dialect = test_code_span_dialect();

    /* 閉じのない並びは全体がテキスト（仕様の例 344、347 の形） */
    test_expect(dialect, LIT("`foo"), "(document (paragraph (text \"`foo\")))");
    test_expect(dialect, LIT("``foo`"), "(document (paragraph (text \"``foo`\")))");
    test_expect(dialect, LIT("a ``` b"), "(document (paragraph (text \"a ``` b\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(code_span_and_backslash)
{
    amark_dialect_t *dialect = test_code_span_dialect();

    /* コードスパンの中ではエスケープが効かず、`\` の後の `` ` `` は閉じになる（仕様の例 338） */
    test_expect(dialect, LIT("`foo\\`bar`"), "(document (paragraph (code \"foo\\\\\") (text \"bar`\")))");

    /* コードスパンの外でエスケープされた `` ` `` は開きにならず、残りの並びが開きになる */
    test_expect(dialect, LIT("\\`foo`"), "(document (paragraph (text \"`foo`\")))");
    test_expect(dialect, LIT("\\``foo`"), "(document (paragraph (text \"`\") (code \"foo\")))");
    amark_dialect_destroy(dialect);
}

/*
 * C3 の確認（commonmark の設計の Cross-Spec Change Note C3、tests/cmark_dialect_test.c の冒頭を参照）:
 * インライン対象は 1 つずつ最後まで解析され、対象ごとに amark_inline_context_get_block のノードが異なるため、
 * コードスパンの長さごとの位置の記憶は対象ごとに初期化される。最初の段落の探索は閉じがなく内容の終わりまで
 * 読む（走査済みの位置が 2 つ目の段落の内容の長さを超える）。記憶が引き継がれると、2 つ目の段落の閉じが
 * 走査済みとみなされて見つからない。対象ごとに初期化されれば 2 つ目の段落はコードになる
 */
NAOS_TEST(code_span_memo_per_content)
{
    amark_dialect_t *dialect = test_code_span_dialect();

    test_expect(dialect, LIT("`` aaaaaaaa\n\n``b``"),
                "(document (paragraph (text \"`` aaaaaaaa\")) (paragraph (code \"b\")))");

    /* 逆向き: 最初の段落で記録した長さ 2 の並びは、2 つ目の段落の閉じとして使われない */
    test_expect(dialect, LIT("` x `` yyyyyy\n\n``b"),
                "(document (paragraph (text \"` x `` yyyyyy\")) (paragraph (text \"``b\")))");
    amark_dialect_destroy(dialect);
}

/*
 * 長さ 1〜max_len の並びを "e" を挟んで連ねた内容（cmark の病的入力 backticks と同じ形）を解析し、どの開きにも
 * 同じ長さの閉じがなく内容全体が 1 つの段落の 1 つのテキストになることと、CPU 時間 5 秒以内（要件 9.2 の目安）を
 * 確かめる
 */
static void test_check_backtick_runs(amark_dialect_t *dialect, size_t max_len)
{
    amark_buffer_t input;
    amark_slice_t data;
    amark_node_t *doc = NULL;
    amark_node_t *paragraph;
    amark_node_t *text;
    size_t i;
    size_t j;
    clock_t begin;
    double seconds;

    amark_buffer_init(&input);
    for (i = 1; i <= max_len; i++)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_char(&input, 'e'));
        for (j = 0; j < i; j++)
        {
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_char(&input, '`'));
        }
    }

    data = amark_buffer_as_slice(&input);
    begin = clock();
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(dialect, data.data, data.len, NULL, &doc));
    seconds = (double)(clock() - begin) / (double)CLOCKS_PER_SEC;
    NAOS_CHECK_TRUE(seconds < 5.0);

    paragraph = amark_node_get_first_child(doc);
    NAOS_REQUIRE_NOT_NULL(paragraph);
    NAOS_CHECK_INT_EQ(AMARK_NODE_PARAGRAPH, amark_node_get_type(paragraph));
    NAOS_CHECK_NULL(amark_node_get_next(paragraph));
    text = amark_node_get_first_child(paragraph);
    NAOS_REQUIRE_NOT_NULL(text);
    NAOS_CHECK_INT_EQ(AMARK_NODE_TEXT, amark_node_get_type(text));
    NAOS_CHECK_NULL(amark_node_get_next(text));
    NAOS_CHECK_UINT_EQ(data.len, amark_node_get_literal(text).len);
    NAOS_CHECK_TRUE(memcmp(data.data, amark_node_get_literal(text).data, data.len) == 0);

    amark_node_destroy(doc);
    amark_buffer_deinit(&input);
}

/*
 * 長さ 1〜2499 の並び（約 3.1 MB）が時間内に 1 つの段落になる。記憶なしでは開きごとに内容の末尾まで読む
 * 仕事（約 2.6×10^9 バイト）になり、長さ 1〜4999（約 12.5 MB、記憶なしで約 8 倍の仕事）では 5 秒を超える
 */
NAOS_TEST(code_span_runs_are_linear)
{
    amark_dialect_t *dialect = test_code_span_dialect();

    test_check_backtick_runs(dialect, 2499u);
    test_check_backtick_runs(dialect, 4999u);
    amark_dialect_destroy(dialect);
}

NAOS_TEST(code_span_allocation_failure)
{
    static const char input[] = "`a\nb` ``` ` `` x `` `y\n\n`` z ``";
    amark_dialect_t *dialect = test_code_span_dialect();
    size_t successes;
    bool succeeded = false;

    /* 確保の失敗（記憶の配列、literal、ノード）は解析の失敗になり、領域を残さない */
    for (successes = 0; (successes < 4096u) && !succeeded; successes++)
    {
        amark_node_t *doc = NULL;
        amark_error_t error;

        test_allocator_fail_after(successes);
        error = amark_parser_parse(dialect, input, sizeof(input) - 1, NULL, &doc);
        test_allocator_never_fail();
        if (error == AMARK_OK)
        {
            succeeded = true;
            amark_node_destroy(doc);
        }
        else
        {
            NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, error);
            NAOS_CHECK_NULL(doc);
        }
    }

    NAOS_CHECK_TRUE(succeeded);
    test_expect(dialect, input, sizeof(input) - 1,
                "(document (paragraph (code \"a b\") (text \" ``` \") (code \"`` x ``\") (text \"y\")) "
                "(paragraph (code \"z\")))");
    amark_dialect_destroy(dialect);
}

/* ---- 強調と強い強調 ---- */

/* 強調の規則に、記号の扱いを確かめるバックスラッシュエスケープとコードスパンの規則を加えた方言 */
static amark_dialect_t *test_emphasis_dialect(void)
{
    static const test_rule_create_fn_t creates[] = {amark_syntax_backslash_escape_create, amark_syntax_code_span_create,
                                                    amark_syntax_emphasis_create};

    return test_rule_dialect(creates, sizeof(creates) / sizeof(creates[0]));
}

NAOS_TEST(emphasis_basic)
{
    amark_dialect_t *dialect = test_emphasis_dialect();

    /* 強調と強い強調（仕様の例 350、357、378、382） */
    test_expect(dialect, LIT("*foo bar*"), "(document (paragraph (emphasis (text \"foo bar\"))))");
    test_expect(dialect, LIT("_foo bar_"), "(document (paragraph (emphasis (text \"foo bar\"))))");
    test_expect(dialect, LIT("**foo bar**"), "(document (paragraph (strong (text \"foo bar\"))))");
    test_expect(dialect, LIT("__foo bar__"), "(document (paragraph (strong (text \"foo bar\"))))");

    /* 単語内の `*` は開閉できる（仕様の例 355） */
    test_expect(dialect, LIT("foo*bar*"), "(document (paragraph (text \"foo\") (emphasis (text \"bar\"))))");

    /* 単語内の `_` は開閉しない（仕様の例 360、374、376） */
    test_expect(dialect, LIT("foo_bar_"), "(document (paragraph (text \"foo_bar_\")))");
    test_expect(dialect, LIT("_foo_bar"), "(document (paragraph (text \"_foo_bar\")))");
    test_expect(dialect, LIT("_foo_bar_baz_"), "(document (paragraph (emphasis (text \"foo_bar_baz\"))))");

    /* 空白の前後の並びは開かない・閉じない（仕様の例 351、366） */
    test_expect(dialect, LIT("a * foo bar*"), "(document (paragraph (text \"a * foo bar*\")))");
    test_expect(dialect, LIT("*foo bar *"), "(document (paragraph (text \"*foo bar *\")))");

    /* 内容の端は行末（空白）とみなす（`*` の直前が内容の先頭、直後が内容の終わり） */
    test_expect(dialect, LIT("*"), "(document (paragraph (text \"*\")))");
    test_expect(dialect, LIT("**a"), "(document (paragraph (text \"**a\")))");
    test_expect(dialect, LIT("a**"), "(document (paragraph (text \"a**\")))");

    /* エスケープされた記号とコードスパンの中の記号は区切りにならない */
    test_expect(dialect, LIT("*a\\*"), "(document (paragraph (text \"*a*\")))");
    test_expect(dialect, LIT("*a `*`"), "(document (paragraph (text \"*a \") (code \"*\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(emphasis_unicode_flanking)
{
    amark_dialect_t *dialect = test_emphasis_dialect();

    /* Unicode の句読点（`£` は Sc）の直後の `*` は、直前が英字なら left-flanking にならない（仕様の例 354 の形） */
    test_expect(dialect, LIT("*\xC2\xA3*bar."), "(document (paragraph (text \"*\xC2\xA3*bar.\")))");
    test_expect(dialect,
                LIT("a*\xC2\xA3"
                    "b*"),
                "(document (paragraph (text \"a*\xC2\xA3"
                "b*\")))");

    /* `、`（Po）を挟む並び: 句読点の後の開きと句読点の前の閉じは成り立つ */
    test_expect(dialect, LIT("\xE3\x80\x81*a*\xE3\x80\x81"),
                "(document (paragraph (text \"\xE3\x80\x81\") (emphasis (text \"a\")) (text \"\xE3\x80\x81\")))");
    test_expect(dialect,
                LIT("a*\xE3\x80\x81"
                    "b*"),
                "(document (paragraph (text \"a*\xE3\x80\x81"
                "b*\")))");
    test_expect(dialect,
                LIT("*\xE3\x80\x81"
                    "a\xE3\x80\x81*"),
                "(document (paragraph (emphasis (text \"\xE3\x80\x81"
                "a\xE3\x80\x81\"))))");

    /* Unicode の空白（U+00A0 は Zs）の後の並びは開かない（仕様の例 353） */
    test_expect(dialect,
                LIT("*\xC2\xA0"
                    "a\xC2\xA0*"),
                "(document (paragraph (text \"*\xC2\xA0"
                "a\xC2\xA0*\")))");

    /* `_` は Unicode の英字に挟まれても単語内（仕様の例 362 の形） */
    test_expect(dialect, LIT("\xD0\xBF\xD1\x80_\xD1\x81_"),
                "(document (paragraph (text \"\xD0\xBF\xD1\x80_\xD1\x81_\")))");

    /* 句読点に挟まれた `_` は開閉できる（仕様の例 364 の形） */
    test_expect(dialect, LIT("(_foo_)"), "(document (paragraph (text \"(\") (emphasis (text \"foo\")) (text \")\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(emphasis_nesting)
{
    amark_dialect_t *dialect = test_emphasis_dialect();

    /* 強調の中の強い強調（仕様の例 411、410） */
    test_expect(dialect, LIT("*foo**bar**baz*"),
                "(document (paragraph (emphasis (text \"foo\") (strong (text \"bar\")) (text \"baz\"))))");
    test_expect(dialect, LIT("*foo **bar** baz*"),
                "(document (paragraph (emphasis (text \"foo \") (strong (text \"bar\")) (text \" baz\"))))");

    /* 3 個以上の並び（仕様の例 467、468） */
    test_expect(dialect, LIT("***foo***"), "(document (paragraph (emphasis (strong (text \"foo\")))))");
    test_expect(dialect, LIT("_____foo_____"), "(document (paragraph (emphasis (strong (strong (text \"foo\"))))))");

    /* 長さの異なる組（仕様の例 442、443、445） */
    test_expect(dialect, LIT("**foo*"), "(document (paragraph (text \"*\") (emphasis (text \"foo\"))))");
    test_expect(dialect, LIT("*foo**"), "(document (paragraph (emphasis (text \"foo\")) (text \"*\")))");
    test_expect(dialect, LIT("****foo*"), "(document (paragraph (text \"***\") (emphasis (text \"foo\"))))");

    /* 近い開きが先に使われる（仕様の例 469、472） */
    test_expect(dialect, LIT("*foo _bar* baz_"),
                "(document (paragraph (emphasis (text \"foo _bar\")) (text \" baz_\")))");
    test_expect(dialect, LIT("*foo *bar baz*"),
                "(document (paragraph (text \"*foo \") (emphasis (text \"bar baz\"))))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(emphasis_rule_of_three)
{
    amark_dialect_t *dialect = test_emphasis_dialect();

    /* 両用の並びとの和が 3 の倍数なら一致しない（仕様の例 412 と、閉じを `**` にした形） */
    test_expect(dialect, LIT("*foo**bar*"), "(document (paragraph (emphasis (text \"foo**bar\"))))");
    test_expect(dialect, LIT("*foo**bar**"), "(document (paragraph (text \"*foo\") (strong (text \"bar\"))))");

    /* 両方の長さが 3 の倍数なら一致する（仕様の例 416、417） */
    test_expect(dialect, LIT("foo***bar***baz"),
                "(document (paragraph (text \"foo\") (emphasis (strong (text \"bar\"))) (text \"baz\")))");
    test_expect(dialect, LIT("foo******bar*********baz"),
                "(document (paragraph (text \"foo\") (strong (strong (strong (text \"bar\")))) (text \"***baz\")))");

    /* 和が 3 の倍数でも、どちらも両用でなければ一致する（仕様の例 414） */
    test_expect(dialect, LIT("*foo **bar***"),
                "(document (paragraph (emphasis (text \"foo \") (strong (text \"bar\")))))");

    /* 仕様の例 418、429 */
    test_expect(dialect, LIT("*foo **bar *baz* bim** bop*"),
                "(document (paragraph (emphasis (text \"foo \") (strong (text \"bar \") (emphasis (text \"baz\")) "
                "(text \" bim\")) (text \" bop\"))))");
    test_expect(dialect, LIT("**foo*bar*baz**"),
                "(document (paragraph (strong (text \"foo\") (emphasis (text \"bar\")) (text \"baz\"))))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(emphasis_removed_is_text)
{
    static const test_rule_create_fn_t creates[] = {amark_syntax_backslash_escape_create};
    amark_dialect_t *dialect = test_rule_dialect(creates, sizeof(creates) / sizeof(creates[0]));

    /* 強調を外した方言では `*` と `_` がテキストのまま */
    test_expect(dialect, LIT("*a* __b__"), "(document (paragraph (text \"*a* __b__\")))");
    amark_dialect_destroy(dialect);
}

/* root の子孫のうち種別が type のノードの個数（再帰を使わない前順の走査） */
static size_t test_count_type(const amark_node_t *root, amark_node_type_t type)
{
    const amark_node_t *node = amark_node_get_first_child(root);
    size_t count = 0;

    while (node != NULL)
    {
        if (amark_node_get_type(node) == type)
        {
            count++;
        }

        if (amark_node_get_first_child(node) != NULL)
        {
            node = amark_node_get_first_child(node);
            continue;
        }

        while ((node != root) && (amark_node_get_next(node) == NULL))
        {
            node = amark_node_get_parent(node);
        }

        node = (node == root) ? NULL : amark_node_get_next(node);
    }

    return count;
}

/*
 * open + unit×count + middle + tail×count の内容を解析し、CPU 時間 5 秒以内（要件 9.2 の目安）と、
 * 強調・強い強調のノードの個数を確かめる
 */
static void test_check_emphasis_repeat(amark_dialect_t *dialect, const char *unit, size_t count, const char *middle,
                                       const char *tail, size_t emphasis, size_t strong)
{
    amark_buffer_t input;
    amark_slice_t data;
    amark_node_t *doc = NULL;
    size_t i;
    clock_t begin;
    double seconds;

    test_build_repeat(&input, "", unit, count, middle);
    for (i = 0; i < count; i++)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&input, tail));
    }

    data = amark_buffer_as_slice(&input);
    begin = clock();
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(dialect, data.data, data.len, NULL, &doc));
    seconds = (double)(clock() - begin) / (double)CLOCKS_PER_SEC;
    NAOS_CHECK_TRUE(seconds < 5.0);
    NAOS_CHECK_UINT_EQ(emphasis, test_count_type(doc, AMARK_NODE_EMPHASIS));
    NAOS_CHECK_UINT_EQ(strong, test_count_type(doc, AMARK_NODE_STRONG));

    amark_node_destroy(doc);
    amark_buffer_deinit(&input);
}

/* cmark の病的入力（pathological_tests.py）の強調の類型が時間内に規定の木になる */
NAOS_TEST(emphasis_pathological_is_linear)
{
    amark_dialect_t *dialect = test_emphasis_dialect();

    /* nested strong emph */
    test_check_emphasis_repeat(dialect, "*a **a ", 32500u, "b", " a** a*", 32500u, 32500u);

    /* many emph closers / openers（閉じだけ・開きだけの並び） */
    test_check_emphasis_repeat(dialect, "a_ ", 32500u, "", "", 0u, 0u);
    test_check_emphasis_repeat(dialect, "_a ", 32500u, "", "", 0u, 0u);
    test_check_emphasis_repeat(dialect, "a* ", 32500u, "", "", 0u, 0u);
    test_check_emphasis_repeat(dialect, "**a ", 32500u, "", "", 0u, 0u);

    /* 両用の並びの連続: 隣り合う 2 つずつが組になる（"*a*a" は <em>a</em>a、"a**a**" は a<strong>a</strong>） */
    test_check_emphasis_repeat(dialect, "*a", 30000u, "", "", 15000u, 0u);
    test_check_emphasis_repeat(dialect, "a**", 30000u, "", "", 0u, 15000u);

    /* mismatched openers and closers */
    test_check_emphasis_repeat(dialect, "*a_ ", 25000u, "", "", 0u, 0u);

    /* `*` と `_` が交互の両用の並び: 3 つごとに外側の 2 つが組になり間の 1 つを囲む（"*_*" で <em>_</em>） */
    test_check_emphasis_repeat(dialect, "*_", 30000u, "", "", 20000u, 0u);

    /* issue 389: 後ろの `*` の並びが前の開きと 1 つずつ一致する */
    test_check_emphasis_repeat(dialect, "*a ", 20000u, "", "_a*_ ", 20000u, 0u);

    /* openers and closers multiple of 3 */
    test_check_emphasis_repeat(dialect, "a**b", 1u, "", "c* ", 0u, 0u);
    test_check_emphasis_repeat(dialect, "c* ", 25000u, "a**b", "", 0u, 0u);
    amark_dialect_destroy(dialect);
}

NAOS_TEST(emphasis_allocation_failure)
{
    static const char input[] = "*a **b** _c_ ***d*** e*";
    amark_dialect_t *dialect = test_emphasis_dialect();
    size_t successes;
    bool succeeded = false;

    /* 確保の失敗（デリミタスタック、ノード）は解析の失敗になり、領域を残さない */
    for (successes = 0; (successes < 4096u) && !succeeded; successes++)
    {
        amark_node_t *doc = NULL;
        amark_error_t error;

        test_allocator_fail_after(successes);
        error = amark_parser_parse(dialect, input, sizeof(input) - 1, NULL, &doc);
        test_allocator_never_fail();
        if (error == AMARK_OK)
        {
            succeeded = true;
            amark_node_destroy(doc);
        }
        else
        {
            NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, error);
            NAOS_CHECK_NULL(doc);
        }
    }

    NAOS_CHECK_TRUE(succeeded);
    test_expect(dialect, input, sizeof(input) - 1,
                "(document (paragraph (emphasis (text \"a \") (strong (text \"b\")) (text \" \") "
                "(emphasis (text \"c\")) (text \" \") (emphasis (strong (text \"d\"))) (text \" e\"))))");
    amark_dialect_destroy(dialect);
}

/* ---- リンクと画像 ---- */

/*
 * リンクの規則に、定義を作るリンク参照定義の規則と、記号の扱いを確かめるバックスラッシュエスケープ・
 * 文字参照・コードスパン・強調の規則を加えた方言
 */
static amark_dialect_t *test_link_dialect(void)
{
    static const test_rule_create_fn_t creates[] = {amark_syntax_link_reference_definition_create,
                                                    amark_syntax_backslash_escape_create,
                                                    amark_syntax_entity_create,
                                                    amark_syntax_code_span_create,
                                                    amark_syntax_emphasis_create,
                                                    amark_syntax_link_create};

    return test_rule_dialect(creates, sizeof(creates) / sizeof(creates[0]));
}

NAOS_TEST(link_inline_forms)
{
    amark_dialect_t *dialect = test_link_dialect();

    /* 宛先と title（仕様の例 482、483、484） */
    test_expect(dialect, LIT("[link](/uri \"title\")"),
                "(document (paragraph (link url=\"/uri\" title=\"title\" (text \"link\"))))");
    test_expect(dialect, LIT("[link](/uri)"), "(document (paragraph (link url=\"/uri\" (text \"link\"))))");
    test_expect(dialect, LIT("[](./target.md)"), "(document (paragraph (link url=\"./target.md\")))");

    /* 宛先の省略と空の山括弧（仕様の例 485、487） */
    test_expect(dialect, LIT("[link]()"), "(document (paragraph (link url=\"\" (text \"link\"))))");
    test_expect(dialect, LIT("[link](<>)"), "(document (paragraph (link url=\"\" (text \"link\"))))");

    /* 3 種の title、空白と行末 1 つ（仕様の例 505、508） */
    test_expect(dialect, LIT("[a](/u 't') [b](/u (t)) [c](\n/u\n\"t\"\n)"),
                "(document (paragraph (link url=\"/u\" title=\"t\" (text \"a\")) (text \" \") "
                "(link url=\"/u\" title=\"t\" (text \"b\")) (text \" \") (link url=\"/u\" title=\"t\" (text \"c\"))))");

    /* title と宛先を隔てる空白がなければ宛先の一部（仕様の例 488 の類） */
    test_expect(dialect, LIT("[link](\"title\")"),
                "(document (paragraph (link url=\"\\\"title\\\"\" (text \"link\"))))");

    /* 宛先と title のエスケープと文字参照の解決（仕様の例 500、503） */
    test_expect(dialect, LIT("[link](foo\\)\\:&amp;x \"a\\\"&quot;b\")"),
                "(document (paragraph (link url=\"foo):&x\" title=\"a\\\"\\\"b\" (text \"link\"))))");

    /* 空白を含む宛先、行末を含む山括弧の宛先は不成立（仕様の例 488、490） */
    test_expect(dialect, LIT("[link](/my uri)"), "(document (paragraph (text \"[link](/my uri)\")))");
    test_expect(dialect, LIT("[link](<foo\nbar>)"), "(document (paragraph (text \"[link](<foo\\nbar>)\")))");

    /* 釣り合う括弧と山括弧の中の括弧（仕様の例 494、495） */
    test_expect(dialect, LIT("[link](foo(and(bar)))"),
                "(document (paragraph (link url=\"foo(and(bar))\" (text \"link\"))))");
    test_expect(dialect, LIT("[link](<foo(and(bar)>)"),
                "(document (paragraph (link url=\"foo(and(bar)\" (text \"link\"))))");

    /* 閉じの `)` がない */
    test_expect(dialect, LIT("[a](/u \"t\" x)"), "(document (paragraph (text \"[a](/u \\\"t\\\" x)\")))");
    test_expect(dialect, LIT("[a](/u"), "(document (paragraph (text \"[a](/u\")))");

    /* リンクテキストの中の強調とコードスパン（仕様の例 517、520） */
    test_expect(dialect, LIT("[link *foo **bar** `#`*](/uri)"),
                "(document (paragraph (link url=\"/uri\" (text \"link \") (emphasis (text \"foo \") "
                "(strong (text \"bar\")) (text \" \") (code \"#\")))))");
    test_expect(dialect, LIT("[link] bar](/uri)"), "(document (paragraph (text \"[link] bar](/uri)\")))");
    test_expect(dialect, LIT("[link [foo [bar]]](/uri)"),
                "(document (paragraph (link url=\"/uri\" (text \"link [foo [bar]]\"))))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(link_no_link_in_link)
{
    amark_dialect_t *dialect = test_link_dialect();

    /* リンクの中にリンクを作らない（仕様の例 526、527） */
    test_expect(dialect, LIT("[foo [bar](/uri)](/uri)"),
                "(document (paragraph (text \"[foo \") (link url=\"/uri\" (text \"bar\")) (text \"](/uri)\")))");
    test_expect(dialect, LIT("[foo *[bar [baz](/uri)](/uri)*](/uri)"),
                "(document (paragraph (text \"[foo \") (emphasis (text \"[bar \") (link url=\"/uri\" (text \"baz\")) "
                "(text \"](/uri)\")) (text \"](/uri)\")))");

    /* 参照のリンクでも同じ（仕様の例 541） */
    test_expect(dialect, LIT("[ref]: /r\n\n[foo [bar](/uri)][ref]"),
                "(document (paragraph (text \"[foo \") (link url=\"/uri\" (text \"bar\")) (text \"]\") "
                "(link url=\"/r\" (text \"ref\"))))");

    /* 画像の開きは無効にならず、画像の中のリンクは作る（仕様の例 528） */
    test_expect(dialect, LIT("![[[foo](uri1)](uri2)](uri3)"),
                "(document (paragraph (image url=\"uri3\" (text \"[\") (link url=\"uri1\" (text \"foo\")) "
                "(text \"](uri2)\"))))");

    /* リンクの中の画像は作る（仕様の例 525） */
    test_expect(dialect, LIT("[![moon](moon.jpg)](/uri)"),
                "(document (paragraph (link url=\"/uri\" (image url=\"moon.jpg\" (text \"moon\")))))");

    /* リンクの後に積んだ開きは有効 */
    test_expect(dialect, LIT("[a](/x) [b](/y)"),
                "(document (paragraph (link url=\"/x\" (text \"a\")) (text \" \") (link url=\"/y\" (text \"b\"))))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(link_images)
{
    amark_dialect_t *dialect = test_link_dialect();

    /* 画像の各形（仕様の例 572、573、580、583、587、590） */
    test_expect(dialect, LIT("![foo](/url \"title\")"),
                "(document (paragraph (image url=\"/url\" title=\"title\" (text \"foo\"))))");
    test_expect(dialect, LIT("![foo *bar*](train.jpg)"),
                "(document (paragraph (image url=\"train.jpg\" (text \"foo \") (emphasis (text \"bar\")))))");
    test_expect(dialect, LIT("![foo *bar*][foobar]\n\n[FOOBAR]: train.jpg \"t\""),
                "(document (paragraph (image url=\"train.jpg\" title=\"t\" (text \"foo \") "
                "(emphasis (text \"bar\")))))");
    test_expect(dialect, LIT("![foo][]\n\n[foo]: /url"), "(document (paragraph (image url=\"/url\" (text \"foo\"))))");
    test_expect(dialect, LIT("![foo]\n\n[foo]: /url"), "(document (paragraph (image url=\"/url\" (text \"foo\"))))");
    test_expect(dialect, LIT("!\\[foo]\n\n[foo]: /url"), "(document (paragraph (text \"![foo]\")))");
    test_expect(dialect, LIT("\\![foo]\n\n[foo]: /url"),
                "(document (paragraph (text \"!\") (link url=\"/url\" (text \"foo\"))))");

    /* `[` の続かない `!` と閉じのない `![` はテキスト */
    test_expect(dialect, LIT("a! ![b"), "(document (paragraph (text \"a! ![b\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(link_references)
{
    amark_dialect_t *dialect = test_link_dialect();

    /* 完全・省略・ショートカットの参照（仕様の例 526、553、562） */
    test_expect(dialect, LIT("[foo][bar]\n\n[bar]: /url \"title\""),
                "(document (paragraph (link url=\"/url\" title=\"title\" (text \"foo\"))))");
    test_expect(dialect, LIT("[foo][]\n\n[foo]: /url \"title\""),
                "(document (paragraph (link url=\"/url\" title=\"title\" (text \"foo\"))))");
    test_expect(dialect, LIT("[foo]\n\n[foo]: /url \"title\""),
                "(document (paragraph (link url=\"/url\" title=\"title\" (text \"foo\"))))");

    /* ラベルの正規化: 大文字小文字の畳み込みと空白（仕様の例 540、543） */
    test_expect(dialect, LIT("[Foo\n  bar]: /url\n\n[Baz][Foo bar]"),
                "(document (paragraph (link url=\"/url\" (text \"Baz\"))))");
    test_expect(dialect, LIT("[\xe1\xba\x9e]\n\n[SS]: /url"),
                "(document (paragraph (link url=\"/url\" (text \"\xe1\xba\x9e\"))))");

    /* 省略・ショートカットのリンクテキストの強調はラベルでは生のまま（仕様の例 554、563） */
    test_expect(dialect, LIT("[*foo* bar][]\n\n[*foo* bar]: /url"),
                "(document (paragraph (link url=\"/url\" (emphasis (text \"foo\")) (text \" bar\"))))");

    /* エスケープされない括弧を含むテキストはラベルにならない（仕様の例 545、547） */
    test_expect(dialect, LIT("[foo][ref[]\n\n[ref[]: /uri"),
                "(document (paragraph (text \"[foo][ref[]\")) (paragraph (text \"[ref[]: /uri\")))");
    test_expect(dialect, LIT("[[foo]]\n\n[[foo]]: /url"),
                "(document (paragraph (text \"[[foo]]\")) (paragraph (text \"[[foo]]: /url\")))");

    /* 空白だけのラベル（仕様の例 552） */
    test_expect(dialect, LIT("[\n ]\n\n[\n ]: /uri"),
                "(document (paragraph (text \"[\\n]\")) (paragraph (text \"[\\n]: /uri\")))");

    /* インラインの形が優先し、不成立なら参照を試す（仕様の例 568、569） */
    test_expect(dialect, LIT("[foo]()\n\n[foo]: /url1"), "(document (paragraph (link url=\"\" (text \"foo\"))))");
    test_expect(dialect, LIT("[foo](not a link)\n\n[foo]: /url1"),
                "(document (paragraph (link url=\"/url1\" (text \"foo\")) (text \"(not a link)\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(link_undefined_and_failed_references)
{
    amark_dialect_t *dialect = test_link_dialect();

    /* 未定義の参照は括弧をテキストにし、中は通常どおり解釈する（要件 7.6） */
    test_expect(dialect, LIT("[foo] [*bar*][] [baz][x]"),
                "(document (paragraph (text \"[foo] [\") (emphasis (text \"bar\")) (text \"][] [baz][x]\")))");

    /* 完全参照が不成立なら `[label]` は消費せず、後ろのラベルが別のリンクになる（仕様の例 570、571） */
    test_expect(dialect, LIT("[foo][bar][baz]\n\n[baz]: /url"),
                "(document (paragraph (text \"[foo]\") (link url=\"/url\" (text \"bar\"))))");
    test_expect(dialect, LIT("[foo][bar][baz]\n\n[baz]: /url1\n[bar]: /url2"),
                "(document (paragraph (link url=\"/url2\" (text \"foo\")) (link url=\"/url1\" (text \"baz\"))))");
    test_expect(dialect, LIT("[foo][bar][baz]\n\n[baz]: /url1\n[foo]: /url2"),
                "(document (paragraph (text \"[foo]\") (link url=\"/url1\" (text \"bar\"))))");

    /* 完全参照が不成立ならショートカットを試さない */
    test_expect(dialect, LIT("[foo][x]\n\n[foo]: /url"), "(document (paragraph (text \"[foo][x]\")))");

    /* 開きのない `]` */
    test_expect(dialect, LIT("a] b"), "(document (paragraph (text \"a] b\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(link_removed_is_text)
{
    static const test_rule_create_fn_t creates[] = {amark_syntax_link_reference_definition_create};
    amark_dialect_t *dialect = test_rule_dialect(creates, sizeof(creates) / sizeof(creates[0]));

    /* リンクの規則を外した方言では括弧がテキストのまま */
    test_expect(dialect, LIT("[a](/u) ![b](/v) [c]\n\n[c]: /w"),
                "(document (paragraph (text \"[a](/u) ![b](/v) [c]\")))");
    amark_dialect_destroy(dialect);
}

/*
 * "[a]: " + url（長さ url_len）の定義の後に、長さ prefix_len の段落と、"[a] " を count 個並べた段落を解析する
 * （"[a][a]" は 1 つの完全参照になるのでスペースで隔てる）
 */
static amark_node_t *test_parse_expansion(amark_dialect_t *dialect, size_t url_len, size_t prefix_len, size_t count)
{
    amark_buffer_t input;
    amark_slice_t data;
    amark_node_t *doc = NULL;
    size_t i;

    amark_buffer_init(&input);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&input, "[a]: /"));
    for (i = 1; i < url_len; i++)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_char(&input, 'u'));
    }

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&input, "\n\n"));
    if (prefix_len > 0u)
    {
        /* `[` を含む内容は、リンクの規則が見た内容の合計の長さに数えられる */
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_char(&input, '['));
        for (i = 1; i < prefix_len; i++)
        {
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_char(&input, 'x'));
        }

        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&input, "\n\n"));
    }

    for (i = 0; i < count; i++)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&input, "[a] "));
    }

    data = amark_buffer_as_slice(&input);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(dialect, data.data, data.len, NULL, &doc));
    amark_buffer_deinit(&input);

    return doc;
}

/* 展開量の上限の境界: 複製した url の合計が上限ちょうどまではリンク、超える参照からテキスト（要件 9.4） */
static void test_check_expansion(amark_dialect_t *dialect, size_t url_len, size_t prefix_len, size_t count,
                                 size_t links)
{
    amark_node_t *doc = test_parse_expansion(dialect, url_len, prefix_len, count);

    NAOS_CHECK_UINT_EQ(links, test_count_type(doc, AMARK_NODE_LINK));
    amark_node_destroy(doc);
}

NAOS_TEST(link_expansion_limit)
{
    amark_dialect_t *dialect = test_link_dialect();

    /* 下限 100000 バイト: 1000 バイトの url は 100 回まで複製し、101 回目からテキスト */
    test_check_expansion(dialect, 1000u, 0u, 100u, 100u);
    test_check_expansion(dialect, 1000u, 0u, 101u, 100u);
    test_check_expansion(dialect, 1000u, 0u, 150u, 100u);

    /* 1 回で上限ちょうど近くまで複製した後は、次の参照が上限を超えるので不成立 */
    test_check_expansion(dialect, 99999u, 0u, 2u, 1u);

    /* インライン解析した内容の合計が 100000 を超えれば上限はその長さになる（150000 + "[a] "×N の段落の長さ） */
    test_check_expansion(dialect, 1000u, 150000u, 150u, 150u);
    test_check_expansion(dialect, 1000u, 150000u, 160u, 150u);

    /* インラインのリンクは上限に数えない */
    test_expect(dialect, LIT("[a](/u)"), "(document (paragraph (link url=\"/u\" (text \"a\"))))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(link_allocation_failure)
{
    static const char input[] = "[r]: /r\\*&amp; \"t\"\n\n[a *b*](/u\\) \"t&quot;\") ![c][r] [r] [d][]";
    amark_dialect_t *dialect = test_link_dialect();
    size_t successes;
    bool succeeded = false;

    /* 確保の失敗（ブラケット、一時バッファ、ノード、正規化の鍵）は解析の失敗になり、領域を残さない */
    for (successes = 0; (successes < 4096u) && !succeeded; successes++)
    {
        amark_node_t *doc = NULL;
        amark_error_t error;

        test_allocator_fail_after(successes);
        error = amark_parser_parse(dialect, input, sizeof(input) - 1, NULL, &doc);
        test_allocator_never_fail();
        if (error == AMARK_OK)
        {
            succeeded = true;
            amark_node_destroy(doc);
        }
        else
        {
            NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, error);
            NAOS_CHECK_NULL(doc);
        }
    }

    NAOS_CHECK_TRUE(succeeded);
    test_expect(dialect, input, sizeof(input) - 1,
                "(document (paragraph (link url=\"/u)\" title=\"t\\\"\" (text \"a \") (emphasis (text \"b\"))) "
                "(text \" \") (image url=\"/r*&\" title=\"t\" (text \"c\")) (text \" \") "
                "(link url=\"/r*&\" title=\"t\" (text \"r\")) (text \" [d][]\")))");
    amark_dialect_destroy(dialect);
}

/* ---- インラインの規則（オートリンク、生 HTML） ---- */

/* オートリンクと生 HTML に、優先順位を確かめるためのエスケープ・コードスパン・強調・リンクの規則を加えた方言 */
static amark_dialect_t *test_angle_dialect(void)
{
    static const test_rule_create_fn_t creates[] = {amark_syntax_link_reference_definition_create,
                                                    amark_syntax_backslash_escape_create,
                                                    amark_syntax_entity_create,
                                                    amark_syntax_code_span_create,
                                                    amark_syntax_emphasis_create,
                                                    amark_syntax_link_create,
                                                    amark_syntax_autolink_create,
                                                    amark_syntax_html_inline_create};

    return test_rule_dialect(creates, sizeof(creates) / sizeof(creates[0]));
}

/* "<" + scheme（"a" と "b"×(len - 1)）+ ":x>" が成立するかを確かめる */
static void test_check_scheme_length(amark_dialect_t *dialect, size_t len, bool expected)
{
    amark_buffer_t input;
    amark_buffer_t expect;
    amark_slice_t data;
    amark_slice_t body;

    amark_buffer_init(&input);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&input, "<a"));
    test_build_repeat(&expect, "", "b", len - 1u, ":x");
    body = amark_buffer_as_slice(&expect);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append(&input, body.data, body.len));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_char(&input, '>'));
    amark_buffer_deinit(&expect);

    data = amark_buffer_as_slice(&input);
    body = amark_slice_make(data.data + 1, data.len - 2u);
    amark_buffer_init(&expect);
    if (expected)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&expect, "(document (paragraph (link url=\""));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append(&expect, body.data, body.len));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&expect, "\" (text \""));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append(&expect, body.data, body.len));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&expect, "\"))))"));
    }
    else
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&expect, "(document (paragraph (text \""));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append(&expect, data.data, data.len));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&expect, "\")))"));
    }

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_char(&expect, '\0'));
    test_expect(dialect, data.data, data.len, amark_buffer_as_slice(&expect).data);
    amark_buffer_deinit(&expect);
    amark_buffer_deinit(&input);
}

/* "<a@" + "b"×len + ".c>" のドメインのラベルの長さ len が成立するかを確かめる */
static void test_check_email_label_length(amark_dialect_t *dialect, size_t len, bool expected)
{
    amark_buffer_t input;
    amark_buffer_t expect;
    amark_slice_t data;
    amark_slice_t body;

    test_build_repeat(&input, "<a@", "b", len, ".c>");
    data = amark_buffer_as_slice(&input);
    body = amark_slice_make(data.data + 1, data.len - 2u);
    amark_buffer_init(&expect);
    if (expected)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&expect, "(document (paragraph (link url=\"mailto:"));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append(&expect, body.data, body.len));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&expect, "\" (text \""));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append(&expect, body.data, body.len));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&expect, "\"))))"));
    }
    else
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&expect, "(document (paragraph (text \""));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append(&expect, data.data, data.len));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&expect, "\")))"));
    }

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_char(&expect, '\0'));
    test_expect(dialect, data.data, data.len, amark_buffer_as_slice(&expect).data);
    amark_buffer_deinit(&expect);
    amark_buffer_deinit(&input);
}

NAOS_TEST(autolink_uri)
{
    amark_dialect_t *dialect = test_angle_dialect();

    /* URI はそのまま宛先と子のテキストになり、`&` などは解決しない（仕様の例 594、595、598、601） */
    test_expect(dialect, LIT("<http://foo.bar.baz>"),
                "(document (paragraph (link url=\"http://foo.bar.baz\" (text \"http://foo.bar.baz\"))))");
    test_expect(dialect, LIT("<https://a/?q=1&amp;b>"),
                "(document (paragraph (link url=\"https://a/?q=1&amp;b\" (text \"https://a/?q=1&amp;b\"))))");
    test_expect(dialect, LIT("<a+b+c:d>"), "(document (paragraph (link url=\"a+b+c:d\" (text \"a+b+c:d\"))))");
    test_expect(dialect, LIT("x <localhost:5001/foo> y"),
                "(document (paragraph (text \"x \") (link url=\"localhost:5001/foo\" (text \"localhost:5001/foo\")) "
                "(text \" y\")))");

    /* `:` の後は空でもよく、`\` はエスケープにならず、ASCII 以外の文字を含んでよい（仕様の例 603） */
    test_expect(dialect, LIT("<ab:>"), "(document (paragraph (link url=\"ab:\" (text \"ab:\"))))");
    test_expect(dialect, LIT("<https://e/\\[\\>"),
                "(document (paragraph (link url=\"https://e/\\\\[\\\\\" (text \"https://e/\\\\[\\\\\"))))");
    test_expect(dialect, LIT("<xy:\xC3\xA9>"),
                "(document (paragraph (link url=\"xy:\xC3\xA9\" (text \"xy:\xC3\xA9\"))))");

    /* スキームの長さは 2〜32 文字（仕様の例 609） */
    test_expect(dialect, LIT("<m:abc>"), "(document (paragraph (text \"<m:abc>\")))");
    test_check_scheme_length(dialect, 2u, true);
    test_check_scheme_length(dialect, 32u, true);
    test_check_scheme_length(dialect, 33u, false);

    /* スキームは英字で始まり、英数字と `+ . -` だけ */
    test_expect(dialect, LIT("<1a:b>"), "(document (paragraph (text \"<1a:b>\")))");
    test_expect(dialect, LIT("<a_b:c>"), "(document (paragraph (text \"<a_b:c>\")))");

    /* スペース、`<`、行末、制御文字を含む並び、閉じのない並び、スキームのない並び（仕様の例 602、607、608、610） */
    test_expect(dialect, LIT("<https://foo.bar/baz bim>"),
                "(document (paragraph (text \"<https://foo.bar/baz bim>\")))");
    test_expect(dialect, LIT("<ab:c<d>"), "(document (paragraph (text \"<ab:c\") (html_inline \"<d>\")))");
    test_expect(dialect, LIT("<ab:c\nd>"), "(document (paragraph (text \"<ab:c\\nd>\")))");
    test_expect(dialect, LIT("<ab:c\x7F>"), "(document (paragraph (text \"<ab:c\\x7F>\")))");
    test_expect(dialect, LIT("<ab:c"), "(document (paragraph (text \"<ab:c\")))");
    test_expect(dialect, LIT("<>"), "(document (paragraph (text \"<>\")))");
    test_expect(dialect, LIT("< https://foo.bar >"), "(document (paragraph (text \"< https://foo.bar >\")))");
    test_expect(dialect, LIT("<foo.bar.baz>"), "(document (paragraph (text \"<foo.bar.baz>\")))");
    test_expect(dialect, LIT("https://example.com"), "(document (paragraph (text \"https://example.com\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(autolink_email)
{
    amark_dialect_t *dialect = test_angle_dialect();

    /* メールは `mailto:` を前置した宛先と元の文字列の子のテキスト（仕様の例 604、605） */
    test_expect(dialect, LIT("<foo@bar.example.com>"),
                "(document (paragraph (link url=\"mailto:foo@bar.example.com\" (text \"foo@bar.example.com\"))))");
    test_expect(dialect, LIT("<foo+special@Bar.baz-bar0.com>"),
                "(document (paragraph (link url=\"mailto:foo+special@Bar.baz-bar0.com\" (text "
                "\"foo+special@Bar.baz-bar0.com\"))))");
    test_expect(
        dialect, LIT("<a.!#$%&'*/=?^_`{|}~-@b>"),
        "(document (paragraph (link url=\"mailto:a.!#$%&'*/=?^_`{|}~-@b\" (text \"a.!#$%&'*/=?^_`{|}~-@b\"))))");

    /* `\` は `@` の前に使えない（仕様の例 606。エスケープが `+` をテキストにする） */
    test_expect(dialect, LIT("<foo\\+@bar.example.com>"), "(document (paragraph (text \"<foo+@bar.example.com>\")))");

    /* ドメインのラベルは英数字で始まり英数字で終わる 63 文字以下 */
    test_check_email_label_length(dialect, 63u, true);
    test_check_email_label_length(dialect, 64u, false);
    test_expect(dialect, LIT("<a@-b.c>"), "(document (paragraph (text \"<a@-b.c>\")))");
    test_expect(dialect, LIT("<a@b-.c>"), "(document (paragraph (text \"<a@b-.c>\")))");
    test_expect(dialect, LIT("<a@b.>"), "(document (paragraph (text \"<a@b.>\")))");
    test_expect(dialect, LIT("<a@b..c>"), "(document (paragraph (text \"<a@b..c>\")))");
    test_expect(dialect, LIT("<@b.c>"), "(document (paragraph (text \"<@b.c>\")))");
    test_expect(dialect, LIT("<a@b_c>"), "(document (paragraph (text \"<a@b_c>\")))");
    test_expect(dialect, LIT("<a@>"), "(document (paragraph (text \"<a@>\")))");

    /* `<` と `>` のないメールアドレスはテキスト（仕様の例 612） */
    test_expect(dialect, LIT("foo@bar.example.com"), "(document (paragraph (text \"foo@bar.example.com\")))");

    /* スキームとして読める並びは URI になる（仕様の例 597） */
    test_expect(dialect, LIT("<MAILTO:FOO@BAR.BAZ>"),
                "(document (paragraph (link url=\"MAILTO:FOO@BAR.BAZ\" (text \"MAILTO:FOO@BAR.BAZ\"))))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(html_inline_constructs)
{
    amark_dialect_t *dialect = test_angle_dialect();

    /* 開きタグ（仕様の例 613、614、615、617） */
    test_expect(dialect, LIT("<a><bab><c2c>"),
                "(document (paragraph (html_inline \"<a>\") (html_inline \"<bab>\") (html_inline \"<c2c>\")))");
    test_expect(dialect, LIT("<a/><b2/>"), "(document (paragraph (html_inline \"<a/>\") (html_inline \"<b2/>\")))");
    test_expect(dialect, LIT("<a  /><b2\ndata=\"foo\" >"),
                "(document (paragraph (html_inline \"<a  />\") (html_inline \"<b2\\ndata=\\\"foo\\\" >\")))");
    test_expect(dialect, LIT("Foo <responsive-image src=\"foo.jpg\" />"),
                "(document (paragraph (text \"Foo \") (html_inline \"<responsive-image src=\\\"foo.jpg\\\" />\")))");

    /* 属性の値の中の `*` と文字参照・エスケープは解釈しない（仕様の例 616、630、631） */
    test_expect(dialect, LIT("<a b='*c*' d=\"&ouml;\" e=\\*>"),
                "(document (paragraph (html_inline \"<a b='*c*' d=\\\"&ouml;\\\" e=\\\\*>\")))");

    /* 閉じタグ、コメント、処理命令、宣言、CDATA（仕様の例 623、625、627、628、629） */
    test_expect(dialect, LIT("</a></foo >"), "(document (paragraph (html_inline \"</a>\") (html_inline \"</foo >\")))");
    test_expect(dialect, LIT("foo <!-- a --\nb - c -->"),
                "(document (paragraph (text \"foo \") (html_inline \"<!-- a --\\nb - c -->\")))");
    test_expect(dialect, LIT("foo <?php echo $a; ?>"),
                "(document (paragraph (text \"foo \") (html_inline \"<?php echo $a; ?>\")))");
    test_expect(dialect, LIT("foo <!ELEMENT br EMPTY>"),
                "(document (paragraph (text \"foo \") (html_inline \"<!ELEMENT br EMPTY>\")))");
    test_expect(dialect, LIT("foo <![CDATA[>&<]]>"),
                "(document (paragraph (text \"foo \") (html_inline \"<![CDATA[>&<]]>\")))");

    /* `<!-->` と `<!--->` はそれだけでコメント（仕様の例 626） */
    test_expect(dialect, LIT("foo <!--> foo -->"),
                "(document (paragraph (text \"foo \") (html_inline \"<!-->\") (text \" foo -->\")))");
    test_expect(dialect, LIT("foo <!---> foo -->"),
                "(document (paragraph (text \"foo \") (html_inline \"<!--->\") (text \" foo -->\")))");

    /* 不成立の並びはテキスト（仕様の例 618、619、620、622、624、632） */
    test_expect(dialect, LIT("<33> <__>"), "(document (paragraph (text \"<33> <__>\")))");
    test_expect(dialect, LIT("<a h*#ref=\"hi\">"), "(document (paragraph (text \"<a h*#ref=\\\"hi\\\">\")))");
    test_expect(dialect, LIT("<a href=\"hi'> <a href=hi'>"),
                "(document (paragraph (text \"<a href=\\\"hi'> <a href=hi'>\")))");
    test_expect(dialect, LIT("<a href='bar'title=title>"),
                "(document (paragraph (text \"<a href='bar'title=title>\")))");
    test_expect(dialect, LIT("</a href=\"foo\">"), "(document (paragraph (text \"</a href=\\\"foo\\\">\")))");
    test_expect(dialect, LIT("<a href=\"\\\"\">"), "(document (paragraph (text \"<a href=\\\"\\\"\\\">\")))");

    /* 空白の位置と行末（仕様の例 621） */
    test_expect(dialect, LIT("< a><\nfoo><bar/ >"), "(document (paragraph (text \"< a><\\nfoo><bar/ >\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(angle_precedence)
{
    amark_dialect_t *dialect = test_angle_dialect();

    /* 属性の値の中の `](...)` と `][ref]` はリンクの閉じにならない（仕様の例 524、536） */
    test_expect(dialect, LIT("[foo <bar attr=\"](baz)\">"),
                "(document (paragraph (text \"[foo \") (html_inline \"<bar attr=\\\"](baz)\\\">\")))");
    test_expect(dialect, LIT("[foo <bar attr=\"][ref]\">\n\n[ref]: /uri"),
                "(document (paragraph (text \"[foo \") (html_inline \"<bar attr=\\\"][ref]\\\">\")))");

    /* オートリンクの中の `](uri)` と `][ref]` も閉じにならない（仕様の例 526、538） */
    test_expect(dialect, LIT("[foo<https://example.com/?search=](uri)>"),
                "(document (paragraph (text \"[foo\") (link url=\"https://example.com/?search=](uri)\" "
                "(text \"https://example.com/?search=](uri)\"))))");
    test_expect(dialect, LIT("[foo<https://example.com/?search=][ref]>\n\n[ref]: /uri"),
                "(document (paragraph (text \"[foo\") (link url=\"https://example.com/?search=][ref]\" "
                "(text \"https://example.com/?search=][ref]\"))))");

    /* 強調の記号もオートリンクと生 HTML の中では解釈しない */
    test_expect(dialect, LIT("*a <b c=\"*\"> <xy:*>"),
                "(document (paragraph (text \"*a \") (html_inline \"<b c=\\\"*\\\">\") (text \" \") "
                "(link url=\"xy:*\" (text \"xy:*\"))))");

    /* コードスパンと生 HTML・オートリンクは左から先に始まる方が勝つ（仕様の例 344、345、346、347） */
    test_expect(dialect, LIT("`<a href=\"`\">`"), "(document (paragraph (code \"<a href=\\\"\") (text \"\\\">`\")))");
    test_expect(dialect, LIT("<a href=\"`\">`"),
                "(document (paragraph (html_inline \"<a href=\\\"`\\\">\") (text \"`\")))");
    test_expect(dialect, LIT("`<https://foo.bar.`baz>`"),
                "(document (paragraph (code \"<https://foo.bar.\") (text \"baz>`\")))");
    test_expect(dialect, LIT("<https://foo.bar.`baz>`"),
                "(document (paragraph (link url=\"https://foo.bar.`baz\" (text \"https://foo.bar.`baz\")) "
                "(text \"`\")))");

    /* オートリンクはリンクの開き括弧を無効にしない（リンクのテキストの中に置かれる） */
    test_expect(dialect, LIT("[<xy:z>](/u)"),
                "(document (paragraph (link url=\"/u\" (link url=\"xy:z\" (text \"xy:z\")))))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(angle_rules_removed)
{
    static const test_rule_create_fn_t without_html[] = {amark_syntax_backslash_escape_create,
                                                         amark_syntax_emphasis_create, amark_syntax_autolink_create};
    static const test_rule_create_fn_t without_both[] = {amark_syntax_backslash_escape_create,
                                                         amark_syntax_emphasis_create};
    amark_dialect_t *dialect = test_rule_dialect(without_html, sizeof(without_html) / sizeof(without_html[0]));

    /* 生 HTML を外した方言ではタグがテキストになり、中の記号は他の規則で解釈され、オートリンクは残る */
    test_expect(dialect, LIT("<a b=\"*c*\"> <!-- x --> <xy:z>"),
                "(document (paragraph (text \"<a b=\\\"\") (emphasis (text \"c\")) (text \"\\\"> <!-- x --> \") "
                "(link url=\"xy:z\" (text \"xy:z\"))))");
    amark_dialect_destroy(dialect);

    /* オートリンクも外すと `<xy:z>` もテキスト */
    dialect = test_rule_dialect(without_both, sizeof(without_both) / sizeof(without_both[0]));
    test_expect(dialect, LIT("<a> <xy:z> <a@b.c>"), "(document (paragraph (text \"<a> <xy:z> <a@b.c>\")))");
    amark_dialect_destroy(dialect);
}

NAOS_TEST(html_inline_memo_per_content)
{
    amark_dialect_t *dialect = test_angle_dialect();

    /*
     * 最初の段落の閉じのない `<!--` は「位置 4 以降に `-->` がない」を記憶する。次の段落の `<!--` はそれより後ろの
     * 位置 9 にあるが、内容が変われば記憶をやり直すので閉じが見つかる（記憶を使い回すと不成立になる）
     */
    test_expect(dialect, LIT("<!-- a\n\nxxxxxxxx <!-- b --> <?c\n\nxxxxxxxx <?d?>"),
                "(document (paragraph (text \"<!-- a\")) (paragraph (text \"xxxxxxxx \") (html_inline \"<!-- b -->\") "
                "(text \" <?c\")) (paragraph (text \"xxxxxxxx \") (html_inline \"<?d?>\")))");
    amark_dialect_destroy(dialect);
}

/* prefix + unit×count を解析し、CPU 時間 5 秒以内（要件 9.2 の目安）で生 HTML とリンクのノードがないことを確かめる */
static void test_check_angle_repeat(amark_dialect_t *dialect, const char *prefix, const char *unit, size_t count)
{
    amark_buffer_t input;
    amark_slice_t data;
    amark_node_t *doc = NULL;
    clock_t begin;
    double seconds;

    test_build_repeat(&input, prefix, unit, count, "");
    data = amark_buffer_as_slice(&input);
    begin = clock();
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(dialect, data.data, data.len, NULL, &doc));
    seconds = (double)(clock() - begin) / (double)CLOCKS_PER_SEC;
    NAOS_CHECK_TRUE(seconds < 5.0);
    NAOS_CHECK_UINT_EQ(0u, test_count_type(doc, AMARK_NODE_HTML_INLINE));
    NAOS_CHECK_UINT_EQ(0u, test_count_type(doc, AMARK_NODE_LINK));

    amark_node_destroy(doc);
    amark_buffer_deinit(&input);
}

/* 閉じのない構造の連続（設計の病的入力の類型 unclosed `<!--` ほか）が時間内にテキストになる */
NAOS_TEST(angle_unclosed_repeat_is_linear)
{
    amark_dialect_t *dialect = test_angle_dialect();

    test_check_angle_repeat(dialect, "</", "<!--", 100000u);
    test_check_angle_repeat(dialect, "", "<?", 100000u);
    test_check_angle_repeat(dialect, "", "<![CDATA[", 100000u);
    test_check_angle_repeat(dialect, "", "<!A ", 100000u);
    test_check_angle_repeat(dialect, "", "<ab:c", 100000u);
    test_check_angle_repeat(dialect, "", "<a@b.c ", 100000u);
    amark_dialect_destroy(dialect);
}

NAOS_TEST(angle_allocation_failure)
{
    static const char input[] = "<xy:z> <a@b.c> <b c=\"d\"> <!-- e -->";
    amark_dialect_t *dialect = test_angle_dialect();
    size_t successes;
    bool succeeded = false;

    /* 確保の失敗（解析状態、宛先、ノード）は解析の失敗になり、領域を残さない */
    for (successes = 0; (successes < 4096u) && !succeeded; successes++)
    {
        amark_node_t *doc = NULL;
        amark_error_t error;

        test_allocator_fail_after(successes);
        error = amark_parser_parse(dialect, input, sizeof(input) - 1, NULL, &doc);
        test_allocator_never_fail();
        if (error == AMARK_OK)
        {
            succeeded = true;
            amark_node_destroy(doc);
        }
        else
        {
            NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, error);
            NAOS_CHECK_NULL(doc);
        }
    }

    NAOS_CHECK_TRUE(succeeded);
    test_expect(dialect, input, sizeof(input) - 1,
                "(document (paragraph (link url=\"xy:z\" (text \"xy:z\")) (text \" \") "
                "(link url=\"mailto:a@b.c\" (text \"a@b.c\")) (text \" \") (html_inline \"<b c=\\\"d\\\">\") "
                "(text \" \") (html_inline \"<!-- e -->\")))");
    amark_dialect_destroy(dialect);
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

NAOS_SUITE(text_rules,
    NAOS_SET_SETUP(install_allocator),
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(escape_ascii_punctuation),
    NAOS_ADD_TEST(escape_other_characters_stay),
    NAOS_ADD_TEST(entity_references_become_text),
    NAOS_ADD_TEST(entity_failures_stay),
    NAOS_ADD_TEST(line_break_backslash),
    NAOS_ADD_TEST(line_break_trailing_spaces),
    NAOS_ADD_TEST(line_break_keeps_reference_spaces),
    NAOS_ADD_TEST(trailing_backslash_is_text),
    NAOS_ADD_TEST(removed_rules_leave_text),
    NAOS_ADD_TEST(text_rules_allocation_failure)
)

NAOS_SUITE(code_span,
    NAOS_SET_SETUP(install_allocator),
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(code_span_run_lengths),
    NAOS_ADD_TEST(code_span_spaces),
    NAOS_ADD_TEST(code_span_only_spaces),
    NAOS_ADD_TEST(code_span_unclosed),
    NAOS_ADD_TEST(code_span_and_backslash),
    NAOS_ADD_TEST(code_span_memo_per_content),
    NAOS_ADD_TEST(code_span_runs_are_linear),
    NAOS_ADD_TEST(code_span_allocation_failure)
)

NAOS_SUITE(emphasis,
    NAOS_SET_SETUP(install_allocator),
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(emphasis_basic),
    NAOS_ADD_TEST(emphasis_unicode_flanking),
    NAOS_ADD_TEST(emphasis_nesting),
    NAOS_ADD_TEST(emphasis_rule_of_three),
    NAOS_ADD_TEST(emphasis_removed_is_text),
    NAOS_ADD_TEST(emphasis_pathological_is_linear),
    NAOS_ADD_TEST(emphasis_allocation_failure)
)

NAOS_SUITE(link,
    NAOS_SET_SETUP(install_allocator),
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(link_inline_forms),
    NAOS_ADD_TEST(link_no_link_in_link),
    NAOS_ADD_TEST(link_images),
    NAOS_ADD_TEST(link_references),
    NAOS_ADD_TEST(link_undefined_and_failed_references),
    NAOS_ADD_TEST(link_removed_is_text),
    NAOS_ADD_TEST(link_expansion_limit),
    NAOS_ADD_TEST(link_allocation_failure)
)

NAOS_SUITE(autolink_and_html_inline,
    NAOS_SET_SETUP(install_allocator),
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(autolink_uri),
    NAOS_ADD_TEST(autolink_email),
    NAOS_ADD_TEST(html_inline_constructs),
    NAOS_ADD_TEST(angle_precedence),
    NAOS_ADD_TEST(angle_rules_removed),
    NAOS_ADD_TEST(html_inline_memo_per_content),
    NAOS_ADD_TEST(angle_unclosed_repeat_is_linear),
    NAOS_ADD_TEST(angle_allocation_failure)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(entity_and_escape),
    NAOS_ADD_SUITE(link_scan),
    NAOS_ADD_SUITE(html_scan),
    NAOS_ADD_SUITE(text_rules),
    NAOS_ADD_SUITE(code_span),
    NAOS_ADD_SUITE(emphasis),
    NAOS_ADD_SUITE(link),
    NAOS_ADD_SUITE(autolink_and_html_inline)
)
/* clang-format on */
