/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * テスト補助 test_spec_examples（spec.txt の例の抽出器）のテスト。手書きの 2 例の文字列から、例の番号・
 * 節名・入力・期待 HTML が取り出され、→ がタブに戻ること、例の中の # の行で節名が変わらないこと、
 * 書式の誤りと空ポインタで -1 を返し出力先を変えないこと、例のない入力、存在しないファイルの扱いを
 * 確かめる。固定した spec.txt（コンパイル定義 AMARK_CMARK_SPEC_PATH）から 652 例が取り出され、最初と
 * 最後の例の節名と内容が上流と一致することも確かめる（commonmark の要件 8.1、8.2）。
 * 例の開始行に続く語（種類）を info に保持し、語のない開始行では空文字列にすることと、固定した GFM 仕様
 * （コンパイル定義 AMARK_GFM_SPEC_PATH）の SHA-256 と、そこから 672 例が語ごとの数のとおりに取り出される
 * ことも確かめる（gfm の要件 10.1、10.2）。
 */
/* MSVC の C4996（fopen は安全でない）を /W4 /WX のもとで警告にしない。標準の fopen で十分な用途のため */
#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#  define _CRT_SECURE_NO_WARNINGS
#endif

#include <naos/naos.h>

#include "support/test_spec_examples.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* 文字列リテラル（NUL を含んでよい）とその長さ */
#define LIT(s) (s), (sizeof(s) - 1)

/* 32 個の ` */
#define TEST_FENCE "````````````````````````````````"

/* 失敗時に出力先が変わらないことを確かめるための番兵 */
static test_spec_examples_item_t test_sentinel_item;

/* 手書きの 2 例。2 つ目の例の中に # の行があり、→ は入力と期待 HTML の両方にある */
static const char test_two_examples[] = "---\n"
                                        "title: test\n"
                                        "...\n"
                                        "\n"
                                        "# Intro\n"
                                        "\n"
                                        "## Tabs\n"
                                        "\n" TEST_FENCE " example\n"
                                        "\xE2\x86\x92"
                                        "foo\n"
                                        ".\n"
                                        "<pre><code>foo\xE2\x86\x92"
                                        "bar\n"
                                        "</code></pre>\n" TEST_FENCE "\n"
                                        "\n"
                                        "Some prose. `#not a heading`\n"
                                        "#hashtag is not a heading\n"
                                        "\n"
                                        "##  ATX headings  \n"
                                        "\n" TEST_FENCE " example\n"
                                        "# foo\n"
                                        "a\xE2\x86\x92\xE2\x86\x92"
                                        "b\n"
                                        ".\n"
                                        "<h1>foo</h1>\n" TEST_FENCE "\n";

/* 例の各項目が期待どおりであることを確かめる */
static void test_check_item(const test_spec_examples_item_t *item, int number, const char *section,
                            const char *markdown, size_t markdown_len, const char *html, size_t html_len)
{
    NAOS_CHECK_INT_EQ(number, item->number);
    NAOS_CHECK_STR_EQ(section, item->section);
    NAOS_CHECK_MEM_EQ(markdown, markdown_len, item->markdown, item->markdown_len);
    NAOS_CHECK_MEM_EQ(html, html_len, item->html, item->html_len);

    /* 長さのある文字列も NUL 終端である */
    NAOS_CHECK_INT_EQ('\0', item->markdown[item->markdown_len]);
    NAOS_CHECK_INT_EQ('\0', item->html[item->html_len]);
}

/* data の解析が失敗し、出力先が変わらないことを確かめる */
static void test_check_parse_fails(const char *data, size_t len)
{
    test_spec_examples_item_t *examples = &test_sentinel_item;
    size_t count = 12345u;

    NAOS_CHECK_INT_EQ(-1, test_spec_examples_parse(data, len, &examples, &count));
    NAOS_CHECK_PTR_EQ(&test_sentinel_item, examples);
    NAOS_CHECK_UINT_EQ(12345u, count);
}

/* ---- テスト ---- */

NAOS_TEST(parse_extracts_two_examples)
{
    test_spec_examples_item_t *examples = NULL;
    size_t count = 0;

    NAOS_REQUIRE_INT_EQ(0, test_spec_examples_parse(LIT(test_two_examples), &examples, &count));
    NAOS_REQUIRE_UINT_EQ(2u, count);
    NAOS_REQUIRE_NOT_NULL(examples);

    test_check_item(&examples[0], 1, "Tabs", LIT("\tfoo\n"), LIT("<pre><code>foo\tbar\n</code></pre>\n"));

    /* 節名は # と空白を除いて前後の空白を取り除く。例の中の "# foo" で節名は変わらない */
    test_check_item(&examples[1], 2, "ATX headings", LIT("# foo\na\t\tb\n"), LIT("<h1>foo</h1>\n"));

    /* 語のない開始行の info は空文字列 */
    NAOS_CHECK_STR_EQ("", examples[0].info);
    NAOS_CHECK_STR_EQ("", examples[1].info);

    test_spec_examples_free(examples, count);
}

NAOS_TEST(parse_reads_info_words)
{
    /* 開始行の " example" に続く空白と語を info に保持する（前後の空白は除く）。" example" の直後が空白でない
       行は開始行ではない */
    static const char data[] = TEST_FENCE " example table\n"
                                          "| a |\n"
                                          ".\n"
                                          "<p>| a |</p>\n" TEST_FENCE "\n"
                                          "\n" TEST_FENCE " example\n"
                                          "b\n"
                                          ".\n"
                                          "<p>b</p>\n" TEST_FENCE "\n"
                                          "\n" TEST_FENCE " example  autolink strikethrough  \n"
                                          "c\n"
                                          ".\n"
                                          "<p>c</p>\n" TEST_FENCE "\n"
                                          "\n" TEST_FENCE " examples\n"
                                          "\n" TEST_FENCE " example disabled\n"
                                          "d\n"
                                          ".\n"
                                          "<p>d</p>\n" TEST_FENCE "\n";
    test_spec_examples_item_t *examples = NULL;
    size_t count = 0;

    NAOS_REQUIRE_INT_EQ(0, test_spec_examples_parse(LIT(data), &examples, &count));
    NAOS_REQUIRE_UINT_EQ(4u, count);

    test_check_item(&examples[0], 1, "", LIT("| a |\n"), LIT("<p>| a |</p>\n"));
    NAOS_CHECK_STR_EQ("table", examples[0].info);
    test_check_item(&examples[1], 2, "", LIT("b\n"), LIT("<p>b</p>\n"));
    NAOS_CHECK_STR_EQ("", examples[1].info);
    test_check_item(&examples[2], 3, "", LIT("c\n"), LIT("<p>c</p>\n"));
    NAOS_CHECK_STR_EQ("autolink strikethrough", examples[2].info);
    test_check_item(&examples[3], 4, "", LIT("d\n"), LIT("<p>d</p>\n"));
    NAOS_CHECK_STR_EQ("disabled", examples[3].info);

    test_spec_examples_free(examples, count);
}

NAOS_TEST(parse_keeps_section_across_examples)
{
    /* 2 つ目の例の前に見出しがなければ、同じ節名を引き継ぐ。見出しの前の例の節名は空文字列 */
    static const char data[] = TEST_FENCE " example\n"
                                          "a\n"
                                          ".\n"
                                          "<p>a</p>\n" TEST_FENCE "\n"
                                          "# Head\n" TEST_FENCE " example\n"
                                          ".\n" TEST_FENCE "\n" TEST_FENCE " example\n"
                                          "b\n"
                                          ".\n"
                                          "<p>b</p>\n" TEST_FENCE "\n";
    test_spec_examples_item_t *examples = NULL;
    size_t count = 0;

    NAOS_REQUIRE_INT_EQ(0, test_spec_examples_parse(LIT(data), &examples, &count));
    NAOS_REQUIRE_UINT_EQ(3u, count);

    test_check_item(&examples[0], 1, "", LIT("a\n"), LIT("<p>a</p>\n"));
    test_check_item(&examples[1], 2, "Head", LIT(""), LIT(""));
    test_check_item(&examples[2], 3, "Head", LIT("b\n"), LIT("<p>b</p>\n"));

    test_spec_examples_free(examples, count);
}

NAOS_TEST(parse_without_examples_returns_empty)
{
    test_spec_examples_item_t *examples = &test_sentinel_item;
    size_t count = 12345u;

    NAOS_CHECK_INT_EQ(0, test_spec_examples_parse(LIT("# Only prose\n\ntext\n"), &examples, &count));
    NAOS_CHECK_NULL(examples);
    NAOS_CHECK_UINT_EQ(0u, count);

    examples = &test_sentinel_item;
    count = 12345u;
    NAOS_CHECK_INT_EQ(0, test_spec_examples_parse(NULL, 0, &examples, &count));
    NAOS_CHECK_NULL(examples);
    NAOS_CHECK_UINT_EQ(0u, count);

    /* NULL の解放は何もしない */
    test_spec_examples_free(NULL, 0);
}

NAOS_TEST(parse_rejects_malformed_input)
{
    /* 区切りの "." がないまま終了行が来る */
    test_check_parse_fails(LIT(TEST_FENCE " example\na\n" TEST_FENCE "\n"));

    /* 終了行のない例（区切りの前と後） */
    test_check_parse_fails(LIT(TEST_FENCE " example\na\n"));
    test_check_parse_fails(LIT(TEST_FENCE " example\na\n.\n<p>a</p>\n"));

    /* 区切りの後の 2 つ目の "." */
    test_check_parse_fails(LIT(TEST_FENCE " example\na\n.\n.\n" TEST_FENCE "\n"));

    /* 例の中で次の例が始まる（語の付いた開始行も同じ） */
    test_check_parse_fails(LIT(TEST_FENCE " example\na\n" TEST_FENCE " example\n.\n" TEST_FENCE "\n"));
    test_check_parse_fails(LIT(TEST_FENCE " example\na\n" TEST_FENCE " example table\n.\n" TEST_FENCE "\n"));
    test_check_parse_fails(LIT(TEST_FENCE " example\na\n.\n" TEST_FENCE " example table\n" TEST_FENCE "\n"));
}

NAOS_TEST(parse_rejects_null_arguments)
{
    test_spec_examples_item_t *examples = &test_sentinel_item;
    size_t count = 12345u;

    NAOS_CHECK_INT_EQ(-1, test_spec_examples_parse(NULL, 1, &examples, &count));
    NAOS_CHECK_PTR_EQ(&test_sentinel_item, examples);
    NAOS_CHECK_UINT_EQ(12345u, count);

    NAOS_CHECK_INT_EQ(-1, test_spec_examples_parse(LIT(test_two_examples), NULL, &count));
    NAOS_CHECK_INT_EQ(-1, test_spec_examples_parse(LIT(test_two_examples), &examples, NULL));
    NAOS_CHECK_PTR_EQ(&test_sentinel_item, examples);
    NAOS_CHECK_UINT_EQ(12345u, count);

    NAOS_CHECK_INT_EQ(-1, test_spec_examples_load(NULL, &examples, &count));
    NAOS_CHECK_PTR_EQ(&test_sentinel_item, examples);
}

NAOS_TEST(load_missing_file_fails)
{
    test_spec_examples_item_t *examples = &test_sentinel_item;
    size_t count = 12345u;

    NAOS_CHECK_INT_EQ(-1, test_spec_examples_load(AMARK_CMARK_SPEC_PATH ".missing", &examples, &count));
    NAOS_CHECK_PTR_EQ(&test_sentinel_item, examples);
    NAOS_CHECK_UINT_EQ(12345u, count);
}

NAOS_TEST(load_pinned_spec_has_652_examples)
{
    test_spec_examples_item_t *examples = NULL;
    size_t count = 0;
    size_t i;

    NAOS_REQUIRE_INT_EQ(0, test_spec_examples_load(AMARK_CMARK_SPEC_PATH, &examples, &count));
    NAOS_REQUIRE_UINT_EQ(652u, count);

    test_check_item(&examples[0], 1, "Tabs", LIT("\tfoo\tbaz\t\tbim\n"),
                    LIT("<pre><code>foo\tbaz\t\tbim\n</code></pre>\n"));
    test_check_item(&examples[651], 652, "Textual content", LIT("Multiple     spaces\n"),
                    LIT("<p>Multiple     spaces</p>\n"));

    /* 番号は 1 から連続し、→ はどの例にも残らない。CommonMark の仕様の開始行には語がない */
    for (i = 0; i < count; i++)
    {
        NAOS_CHECK_INT_EQ((int)(i + 1), examples[i].number);
        NAOS_CHECK_STR_EQ("", examples[i].info);
        NAOS_CHECK_NULL(strstr(examples[i].markdown, "\xE2\x86\x92"));
        NAOS_CHECK_NULL(strstr(examples[i].html, "\xE2\x86\x92"));
    }

    test_spec_examples_free(examples, count);
}

/* ---- SHA-256（FIPS 180-4）。固定したテストデータの同一性を確かめるためだけの最小の実装 ---- */

typedef struct test_sha256
{
    uint32_t state[8];
    uint64_t total; /* 処理したバイト数 */
    unsigned char block[64];
    size_t used; /* block に溜めたバイト数 */
} test_sha256_t;

static const uint32_t test_sha256_k[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};

#define TEST_ROTR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static void test_sha256_init(test_sha256_t *ctx)
{
    static const uint32_t initial[8] = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                                        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};

    memcpy(ctx->state, initial, sizeof(initial));
    ctx->total = 0;
    ctx->used = 0;
}

static void test_sha256_compress(test_sha256_t *ctx, const unsigned char *block)
{
    uint32_t w[64];
    uint32_t v[8];
    size_t i;

    for (i = 0; i < 16; i++)
    {
        w[i] = ((uint32_t)block[i * 4] << 24) | ((uint32_t)block[(i * 4) + 1] << 16) |
               ((uint32_t)block[(i * 4) + 2] << 8) | (uint32_t)block[(i * 4) + 3];
    }
    for (i = 16; i < 64; i++)
    {
        uint32_t s0 = TEST_ROTR(w[i - 15], 7) ^ TEST_ROTR(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = TEST_ROTR(w[i - 2], 17) ^ TEST_ROTR(w[i - 2], 19) ^ (w[i - 2] >> 10);

        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    memcpy(v, ctx->state, sizeof(v));
    for (i = 0; i < 64; i++)
    {
        uint32_t s1 = TEST_ROTR(v[4], 6) ^ TEST_ROTR(v[4], 11) ^ TEST_ROTR(v[4], 25);
        uint32_t ch = (v[4] & v[5]) ^ (~v[4] & v[6]);
        uint32_t t1 = v[7] + s1 + ch + test_sha256_k[i] + w[i];
        uint32_t s0 = TEST_ROTR(v[0], 2) ^ TEST_ROTR(v[0], 13) ^ TEST_ROTR(v[0], 22);
        uint32_t maj = (v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]);
        uint32_t t2 = s0 + maj;

        v[7] = v[6];
        v[6] = v[5];
        v[5] = v[4];
        v[4] = v[3] + t1;
        v[3] = v[2];
        v[2] = v[1];
        v[1] = v[0];
        v[0] = t1 + t2;
    }

    for (i = 0; i < 8; i++)
    {
        ctx->state[i] += v[i];
    }
}

static void test_sha256_update(test_sha256_t *ctx, const unsigned char *data, size_t len)
{
    size_t i;

    for (i = 0; i < len; i++)
    {
        ctx->block[ctx->used++] = data[i];
        if (ctx->used == 64)
        {
            test_sha256_compress(ctx, ctx->block);
            ctx->used = 0;
        }
    }
    ctx->total += len;
}

/* 結果を小文字の 16 進 64 文字と NUL で hex に書く */
static void test_sha256_final_hex(test_sha256_t *ctx, char hex[65])
{
    static const unsigned char pad = 0x80u;
    static const unsigned char zero = 0;
    unsigned char length[8];
    uint64_t bits = ctx->total * 8u;
    size_t i;

    test_sha256_update(ctx, &pad, 1);
    while (ctx->used != 56)
    {
        test_sha256_update(ctx, &zero, 1);
    }
    for (i = 0; i < 8; i++)
    {
        length[i] = (unsigned char)(bits >> (56 - (i * 8)));
    }
    test_sha256_update(ctx, length, sizeof(length));

    for (i = 0; i < 8; i++)
    {
        (void)snprintf(hex + (i * 8), 9, "%08lx", (unsigned long)ctx->state[i]);
    }
}

/* path のファイルの SHA-256 を hex に書く。読めなければ false */
static bool test_sha256_file(const char *path, char hex[65])
{
    test_sha256_t ctx;
    unsigned char chunk[4096];
    size_t got;
    bool ok;
    FILE *file = fopen(path, "rb");

    if (file == NULL)
    {
        return false;
    }

    test_sha256_init(&ctx);
    while ((got = fread(chunk, 1, sizeof(chunk), file)) > 0)
    {
        test_sha256_update(&ctx, chunk, got);
    }
    ok = !ferror(file);
    fclose(file);

    if (ok)
    {
        test_sha256_final_hex(&ctx, hex);
    }

    return ok;
}

NAOS_TEST(sha256_matches_known_vectors)
{
    test_sha256_t ctx;
    char hex[65];

    /* FIPS 180-4 の例: 空文字列と "abc"、2 ブロックにまたがる 56 バイトの入力 */
    test_sha256_init(&ctx);
    test_sha256_final_hex(&ctx, hex);
    NAOS_CHECK_STR_EQ("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", hex);

    test_sha256_init(&ctx);
    test_sha256_update(&ctx, (const unsigned char *)"abc", 3);
    test_sha256_final_hex(&ctx, hex);
    NAOS_CHECK_STR_EQ("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", hex);

    test_sha256_init(&ctx);
    test_sha256_update(&ctx, (const unsigned char *)"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 56);
    test_sha256_final_hex(&ctx, hex);
    NAOS_CHECK_STR_EQ("248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1", hex);
}

/* ---- 固定した GFM 仕様 ---- */

NAOS_TEST(gfm_spec_file_is_pinned)
{
    char hex[65];

    /* cmark-gfm 0.29.0.gfm.14（コミット 7fe8904ee31fa24b772ae565c4908b1394850de6）の test/spec.txt と同一 */
    NAOS_REQUIRE_TRUE(test_sha256_file(AMARK_GFM_SPEC_PATH, hex));
    NAOS_CHECK_STR_EQ("7d8e5814befec287ac116786d81ff14e0adc9b13295b4494649e995408fd871c", hex);
}

NAOS_TEST(load_gfm_spec_has_672_examples_by_info)
{
    test_spec_examples_item_t *examples = NULL;
    size_t count = 0;
    size_t plain = 0;
    size_t table = 0;
    size_t autolink = 0;
    size_t strikethrough = 0;
    size_t tagfilter = 0;
    size_t disabled = 0;
    size_t other = 0;
    size_t i;

    NAOS_REQUIRE_INT_EQ(0, test_spec_examples_load(AMARK_GFM_SPEC_PATH, &examples, &count));
    NAOS_REQUIRE_UINT_EQ(672u, count);

    for (i = 0; i < count; i++)
    {
        const char *info = examples[i].info;

        NAOS_CHECK_INT_EQ((int)(i + 1), examples[i].number);
        NAOS_CHECK_NULL(strstr(examples[i].markdown, "\xE2\x86\x92"));
        NAOS_CHECK_NULL(strstr(examples[i].html, "\xE2\x86\x92"));

        if (strcmp(info, "") == 0)
        {
            plain++;
        }
        else if (strcmp(info, "table") == 0)
        {
            table++;
        }
        else if (strcmp(info, "autolink") == 0)
        {
            autolink++;
        }
        else if (strcmp(info, "strikethrough") == 0)
        {
            strikethrough++;
        }
        else if (strcmp(info, "tagfilter") == 0)
        {
            tagfilter++;
        }
        else if (strcmp(info, "disabled") == 0)
        {
            disabled++;
        }
        else
        {
            other++;
        }
    }

    NAOS_CHECK_UINT_EQ(648u, plain);
    NAOS_CHECK_UINT_EQ(8u, table);
    NAOS_CHECK_UINT_EQ(11u, autolink);
    NAOS_CHECK_UINT_EQ(2u, strikethrough);
    NAOS_CHECK_UINT_EQ(1u, tagfilter);
    NAOS_CHECK_UINT_EQ(2u, disabled);
    NAOS_CHECK_UINT_EQ(0u, other);

    /* 最初と最後の例、語の付いた例の代表（表の最初、タスクリスト項目の disabled、tagfilter） */
    test_check_item(&examples[0], 1, "Tabs", LIT("\tfoo\tbaz\t\tbim\n"),
                    LIT("<pre><code>foo\tbaz\t\tbim\n</code></pre>\n"));
    test_check_item(&examples[671], 672, "Textual content", LIT("Multiple     spaces\n"),
                    LIT("<p>Multiple     spaces</p>\n"));
    test_check_item(&examples[197], 198, "Tables (extension)", LIT("| foo | bar |\n| --- | --- |\n| baz | bim |\n"),
                    LIT("<table>\n<thead>\n<tr>\n<th>foo</th>\n<th>bar</th>\n</tr>\n</thead>\n<tbody>\n<tr>\n"
                        "<td>baz</td>\n<td>bim</td>\n</tr>\n</tbody>\n</table>\n"));
    NAOS_CHECK_STR_EQ("table", examples[197].info);
    test_check_item(&examples[278], 279, "Task list items (extension)", LIT("- [ ] foo\n- [x] bar\n"),
                    LIT("<ul>\n<li><input disabled=\"\" type=\"checkbox\"> foo</li>\n"
                        "<li><input checked=\"\" disabled=\"\" type=\"checkbox\"> bar</li>\n</ul>\n"));
    NAOS_CHECK_STR_EQ("disabled", examples[278].info);
    NAOS_CHECK_STR_EQ("Disallowed Raw HTML (extension)", examples[651].section);
    NAOS_CHECK_STR_EQ("tagfilter", examples[651].info);

    test_spec_examples_free(examples, count);
}

/* clang-format off */
NAOS_SUITE(spec_examples,
    NAOS_ADD_TEST(parse_extracts_two_examples),
    NAOS_ADD_TEST(parse_reads_info_words),
    NAOS_ADD_TEST(parse_keeps_section_across_examples),
    NAOS_ADD_TEST(parse_without_examples_returns_empty),
    NAOS_ADD_TEST(parse_rejects_malformed_input),
    NAOS_ADD_TEST(parse_rejects_null_arguments),
    NAOS_ADD_TEST(load_missing_file_fails),
    NAOS_ADD_TEST(load_pinned_spec_has_652_examples),
    NAOS_ADD_TEST(sha256_matches_known_vectors),
    NAOS_ADD_TEST(gfm_spec_file_is_pinned),
    NAOS_ADD_TEST(load_gfm_spec_has_672_examples_by_info)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(spec_examples)
)
/* clang-format on */
