/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * GFM の適合テスト（gfm の設計の ConformanceTest、要件 10.2〜10.8、13.5）。
 * 固定した GFM 仕様（コンパイル定義 AMARK_GFM_SPEC_PATH。cmark-gfm 0.29.0.gfm.14 の test/spec.txt）から例を
 * 取り出し、例の開始行の語（info）ごとの方言（tests/support/test_gfm.h。語なしは GFM 方言から 5 つの拡張を
 * 外したもの、種類付きはそれに該当の規則を足したもの、disabled はタスクリスト項目を足したもの）で解析する。
 * 方言とレンダラ（生 HTML と危険な URL を許可した設定に、方言の規則の HTML の出力を登録したもの）は語ごとに
 * 1 回だけ作って凍結し再利用する。CTest の合格条件（suite conformance の各テスト）:
 * - example_count: 例の数が 672、うち語のないものが 648、語ごとの数が table 8、strikethrough 2、autolink 11、
 *   tagfilter 1、disabled 2 である（10.2）
 * - all_examples_match: 全例（disabled の 2 例を含む）の HTML が期待 HTML とバイト単位で一致する（10.3〜10.5）。
 *   除外の一覧を持たない。不一致の例は番号・節・語・入力・期待・実際と節ごとの一致数を標準出力に報告する（10.6）
 * - byte_by_byte_feed_matches_whole_input: 全例を 1 バイトずつ amark_parser_feed して得た HTML が、一括の
 *   解析の HTML と同一である（10.7）
 * - tree_strings_are_valid_utf8: 全例の木の文字列（test_tree_dump の文字列。木の文字列をそのまま含む）が
 *   妥当な UTF-8 である（13.5）
 * 各テストの後片付けで、計測アロケータの生存ブロック数が 0 であることを確かめる。例の抽出・比較・報告の
 * コードはテスト側だけに置く（10.8）。
 *
 * 手動の報告（CTest に登録しない使い方）:
 *   amark_gfm_spec_test --summary [spec.txt のパス]
 *     節ごとの一致数と合計だけを報告する（不一致の詳細は出さない）。Naos を通さずに実行する。
 *     終了状態: 0 = 全例が一致、1 = 不一致がある、2 = 読み込み・例の数・方言の生成・解析・描画の失敗
 * --summary がなければ Naos のテストとして動く（--naos-* のオプションを受け付ける）。
 */
#include <amark/buffer.h>
#include <amark/dialect.h>
#include <amark/error.h>
#include <amark/html.h>
#include <amark/memory.h>
#include <amark/node.h>
#include <amark/parser.h>
#include <amark/slice.h>
#include <amark/syntax.h>
#include <amark/utf8.h>

#include <naos/naos.h>

#include "support/test_allocator.h"
#include "support/test_gfm.h"
#include "support/test_spec_examples.h"
#include "support/test_tree_dump.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* 固定した版（0.29.0.gfm.14）の spec.txt の例の数と、そのうち語のない例の数 */
#define TEST_SPEC_EXAMPLE_COUNT 672u
#define TEST_SPEC_UNTAGGED_COUNT 648u

/* 例の語の種類の上限（語なし、table、strikethrough、autolink、tagfilter、disabled の 6 種類に余裕を持たせる） */
#define TEST_VARIANT_MAX 16u

/* 語ごとの方言と、その方言の出力を登録した HTML レンダラ */
typedef struct test_variant
{
    const char *info;
    amark_dialect_t *dialect;
    amark_html_renderer_t *renderer;
    size_t examples;
} test_variant_t;

/* 語ごとの方言の集まり */
typedef struct test_variants
{
    test_variant_t items[TEST_VARIANT_MAX];
    size_t count;
} test_variants_t;

/* 節ごとの集計（節は例の出現順に並べる） */
typedef struct test_section_tally
{
    const char *name;
    size_t total;
    size_t matched;
} test_section_tally_t;

/* ---- 補助（Naos のテストと --summary の報告で共有する） ---- */

/* 語ごとの方言とレンダラをすべて破棄する（レンダラを方言より先に） */
static void test_variants_release(test_variants_t *variants)
{
    size_t i;

    for (i = 0; i < variants->count; i++)
    {
        amark_html_renderer_destroy(variants->items[i].renderer);
        amark_dialect_destroy(variants->items[i].dialect);
    }
    memset(variants, 0, sizeof(*variants));
}

/* info の方言。なければ NULL */
static test_variant_t *test_variants_find(test_variants_t *variants, const char *info)
{
    size_t i;

    for (i = 0; i < variants->count; i++)
    {
        if (strcmp(variants->items[i].info, info) == 0)
        {
            return &variants->items[i];
        }
    }

    return NULL;
}

/*
 * 全例の語について方言とレンダラを作り、語ごとの例の数を数える。未知の語、種類の数の超過、生成の失敗は
 * 報告して -1 を返す（作ったものは test_variants_release で破棄する）
 */
static int test_variants_build(test_variants_t *variants, const test_spec_examples_item_t *examples, size_t count)
{
    size_t i;

    for (i = 0; i < count; i++)
    {
        test_variant_t *variant = test_variants_find(variants, examples[i].info);

        if (variant == NULL)
        {
            if (variants->count == TEST_VARIANT_MAX)
            {
                printf("example %d: too many kinds of examples\n", examples[i].number);
                return -1;
            }
            variant = &variants->items[variants->count];
            variant->info = examples[i].info;
            if (test_gfm_dialect_for_info(variant->info, &variant->dialect) != 0)
            {
                printf("example %d: cannot create the dialect for \"%s\"\n", examples[i].number, variant->info);
                return -1;
            }
            variants->count++;
            if (test_gfm_html_renderer_create(variant->dialect, &variant->renderer) != 0)
            {
                printf("example %d: cannot create the renderer for \"%s\"\n", examples[i].number, variant->info);
                return -1;
            }
        }
        variant->examples++;
    }

    return 0;
}

/* 不一致の報告で、ラベルに続けて data（len バイト）をそのまま出す */
static void test_print_block(const char *label, const char *data, size_t len)
{
    printf("--- %s (%lu bytes) ---\n", label, (unsigned long)len);
    if (len > 0)
    {
        fwrite(data, 1, len, stdout);
        if (data[len - 1] != '\n')
        {
            printf("\n[no final newline]\n");
        }
    }
}

/* 例の不一致の詳細（番号・節・語・入力・期待・実際）を報告する（10.6） */
static void test_print_mismatch(const char *what, const test_spec_examples_item_t *example, const char *expected_label,
                                const char *expected, size_t expected_len, const amark_buffer_t *actual)
{
    printf("\n=== example %d (%s) [%s]: %s ===\n", example->number, example->section,
           (example->info[0] != '\0') ? example->info : "no tag", what);
    test_print_block("input", example->markdown, example->markdown_len);
    test_print_block(expected_label, expected, expected_len);
    test_print_block("actual", actual->data, actual->len);
}

/* out の内容が data（len バイト）とバイト単位で等しいか */
static bool test_buffer_equals(const amark_buffer_t *out, const char *data, size_t len)
{
    return (out->len == len) && ((len == 0) || (memcmp(out->data, data, len) == 0));
}

/* 文書 doc を描画した HTML で out の中身を置き換え、doc を破棄する */
static amark_error_t test_render_and_destroy(const test_variant_t *variant, amark_node_t *doc, amark_buffer_t *out)
{
    amark_error_t err;

    amark_buffer_clear(out);
    err = amark_html_renderer_render(variant->renderer, doc, out);
    amark_node_destroy(doc);

    return err;
}

/* 例を一括で解析・描画し、HTML で out の中身を置き換える */
static amark_error_t test_convert_whole(const test_variant_t *variant, const test_spec_examples_item_t *example,
                                        amark_buffer_t *out)
{
    amark_node_t *doc = NULL;
    amark_error_t err;

    err = amark_parser_parse(variant->dialect, example->markdown, example->markdown_len, NULL, &doc);
    if (err != AMARK_OK)
    {
        return err;
    }

    return test_render_and_destroy(variant, doc, out);
}

/* 例を 1 バイトずつ供給して解析・描画し、HTML で out の中身を置き換える（10.7） */
static amark_error_t test_convert_byte_by_byte(const test_variant_t *variant, const test_spec_examples_item_t *example,
                                               amark_buffer_t *out)
{
    amark_parser_t *parser = NULL;
    amark_node_t *doc = NULL;
    size_t i;
    amark_error_t err;

    err = amark_parser_create(variant->dialect, NULL, &parser);
    if (err != AMARK_OK)
    {
        return err;
    }

    for (i = 0; (err == AMARK_OK) && (i < example->markdown_len); i++)
    {
        err = amark_parser_feed(parser, example->markdown + i, 1);
    }
    if (err == AMARK_OK)
    {
        err = amark_parser_finish(parser, &doc);
    }
    amark_parser_destroy(parser);
    if (err != AMARK_OK)
    {
        return err;
    }

    return test_render_and_destroy(variant, doc, out);
}

/* name の集計を tallies から探し、なければ末尾に加える */
static test_section_tally_t *test_find_tally(test_section_tally_t *tallies, size_t *count, const char *name)
{
    size_t i;

    for (i = 0; i < *count; i++)
    {
        if (strcmp(tallies[i].name, name) == 0)
        {
            return &tallies[i];
        }
    }

    tallies[*count].name = name;
    tallies[*count].total = 0;
    tallies[*count].matched = 0;
    (*count)++;

    return &tallies[*count - 1];
}

/*
 * 全例を例ごとの方言で一括で解析・描画して期待 HTML と比べ、一致した例の数を *matched_total に書く。
 * print_details なら不一致の詳細を報告し、print_tally なら節ごとの一致数と合計を報告する。解析・描画の失敗は
 * その例を報告してエラーを返す。tallies は count 個以上の領域とする
 */
static amark_error_t test_compare_all(test_variants_t *variants, const test_spec_examples_item_t *examples,
                                      size_t count, test_section_tally_t *tallies, bool print_details, bool print_tally,
                                      size_t *matched_total)
{
    amark_buffer_t out;
    size_t tally_count = 0;
    size_t matched = 0;
    size_t i;
    amark_error_t err = AMARK_OK;

    amark_buffer_init(&out);

    for (i = 0; i < count; i++)
    {
        const test_spec_examples_item_t *example = &examples[i];
        const test_variant_t *variant = test_variants_find(variants, example->info);
        test_section_tally_t *tally = test_find_tally(tallies, &tally_count, example->section);

        err = (variant != NULL) ? test_convert_whole(variant, example, &out) : AMARK_ERROR_INVALID_ARGUMENT;
        if (err != AMARK_OK)
        {
            printf("example %d (%s) [%s]: %s\n", example->number, example->section, example->info,
                   amark_error_string(err));
            break;
        }

        tally->total++;
        if (test_buffer_equals(&out, example->html, example->html_len))
        {
            tally->matched++;
            matched++;
        }
        else if (print_details)
        {
            /* 要件 10.6: 不一致の番号・節・語・入力・期待・実際を報告する */
            test_print_mismatch("mismatch", example, "expected", example->html, example->html_len, &out);
        }
    }

    amark_buffer_deinit(&out);

    if ((err == AMARK_OK) && print_tally)
    {
        printf("\n=== matches per section ===\n");
        for (i = 0; i < tally_count; i++)
        {
            printf("%4lu / %4lu  %s\n", (unsigned long)tallies[i].matched, (unsigned long)tallies[i].total,
                   tallies[i].name);
        }
        printf("total: %lu / %lu matched, %lu mismatched\n", (unsigned long)matched, (unsigned long)count,
               (unsigned long)(count - matched));
    }

    *matched_total = matched;

    return err;
}

/* ---- Naos のテスト（CTest の合格条件） ---- */

/* テストの状態。後片付け（teardown）で解放する */
static struct
{
    test_spec_examples_item_t *examples;
    size_t count;
    test_section_tally_t *tallies;
    test_variants_t variants;
} test_fixture;

NAOS_SETUP(load_examples)
{
    memset(&test_fixture, 0, sizeof(test_fixture));
    test_allocator_install();

    /* 抽出器と集計は C の標準ライブラリで確保するため、計測アロケータの数に混ざらない */
    NAOS_NOTE("spec: %s", AMARK_GFM_SPEC_PATH);
    NAOS_REQUIRE_INT_EQ(0, test_spec_examples_load(AMARK_GFM_SPEC_PATH, &test_fixture.examples, &test_fixture.count));
    test_fixture.tallies =
        (test_section_tally_t *)calloc((test_fixture.count > 0) ? test_fixture.count : 1, sizeof(test_section_tally_t));
    NAOS_REQUIRE_NOT_NULL(test_fixture.tallies);
    NAOS_REQUIRE_INT_EQ(0, test_variants_build(&test_fixture.variants, test_fixture.examples, test_fixture.count));
}

NAOS_TEARDOWN(release_examples)
{
    test_variants_release(&test_fixture.variants);

    /* 全例の処理と方言・レンダラの破棄の後に生存ブロックを残さない */
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
    test_allocator_uninstall();
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_allocator_set(NULL));

    free(test_fixture.tallies);
    test_spec_examples_free(test_fixture.examples, test_fixture.count);
    memset(&test_fixture, 0, sizeof(test_fixture));
}

/* info の語の例の数（その語の例がなければ 0） */
static size_t test_examples_with_info(const char *info)
{
    const test_variant_t *variant = test_variants_find(&test_fixture.variants, info);

    return (variant != NULL) ? variant->examples : 0;
}

/* 要件 10.2: 抽出した例の数が 672、語のない例が 648 で、語ごとの例の数が固定した版と一致する */
NAOS_TEST(example_count)
{
    NAOS_CHECK_UINT_EQ(TEST_SPEC_EXAMPLE_COUNT, test_fixture.count);
    NAOS_CHECK_UINT_EQ(TEST_SPEC_UNTAGGED_COUNT, test_examples_with_info(""));
    NAOS_CHECK_UINT_EQ(8u, test_examples_with_info("table"));
    NAOS_CHECK_UINT_EQ(2u, test_examples_with_info("strikethrough"));
    NAOS_CHECK_UINT_EQ(11u, test_examples_with_info("autolink"));
    NAOS_CHECK_UINT_EQ(1u, test_examples_with_info("tagfilter"));
    NAOS_CHECK_UINT_EQ(2u, test_examples_with_info("disabled"));
    /* 上の 6 種類のほかに語の種類がない */
    NAOS_CHECK_UINT_EQ(6u, test_fixture.variants.count);
}

/* 要件 10.3〜10.6: 全例の HTML が例ごとの方言で期待 HTML とバイト単位で一致し、不一致は詳細を報告する */
NAOS_TEST(all_examples_match)
{
    size_t matched = 0;
    amark_error_t err;

    err = test_compare_all(&test_fixture.variants, test_fixture.examples, test_fixture.count, test_fixture.tallies,
                           true, false, &matched);
    NAOS_CHECK_INT_EQ(AMARK_OK, err);
    if (matched != test_fixture.count)
    {
        /* 不一致があるときだけ節ごとの一致数も報告する */
        (void)test_compare_all(&test_fixture.variants, test_fixture.examples, test_fixture.count, test_fixture.tallies,
                               false, true, &matched);
    }
    NAOS_NOTE("mismatched examples are reported above");
    NAOS_CHECK_UINT_EQ(test_fixture.count, matched);
    NAOS_CHECK_UINT_EQ(TEST_SPEC_EXAMPLE_COUNT, matched);
}

/* 要件 10.7: 全例で、1 バイトずつ供給して得た HTML が一括の解析の HTML と同一である */
NAOS_TEST(byte_by_byte_feed_matches_whole_input)
{
    amark_buffer_t whole;
    amark_buffer_t split;
    size_t differed = 0;
    size_t i;
    amark_error_t err = AMARK_OK;

    amark_buffer_init(&whole);
    amark_buffer_init(&split);

    for (i = 0; (err == AMARK_OK) && (i < test_fixture.count); i++)
    {
        const test_spec_examples_item_t *example = &test_fixture.examples[i];
        const test_variant_t *variant = test_variants_find(&test_fixture.variants, example->info);

        err = (variant != NULL) ? test_convert_whole(variant, example, &whole) : AMARK_ERROR_INVALID_ARGUMENT;
        if (err == AMARK_OK)
        {
            err = test_convert_byte_by_byte(variant, example, &split);
        }
        if (err != AMARK_OK)
        {
            NAOS_NOTE("example %d (%s) [%s]: %s", example->number, example->section, example->info,
                      amark_error_string(err));
            break;
        }

        if (!test_buffer_equals(&split, whole.data, whole.len))
        {
            test_print_mismatch("byte-by-byte feed differs from the whole input", example, "whole input", whole.data,
                                whole.len, &split);
            differed++;
        }
    }

    amark_buffer_deinit(&whole);
    amark_buffer_deinit(&split);

    NAOS_CHECK_INT_EQ(AMARK_OK, err);
    NAOS_CHECK_UINT_EQ(test_fixture.count, i);
    NAOS_NOTE("differing examples are reported above");
    NAOS_CHECK_UINT_EQ(0u, differed);
}

/* 要件 13.5: 全例で、例ごとの方言の木の文字列（ダンプに含まれる木の文字列）が妥当な UTF-8 である */
NAOS_TEST(tree_strings_are_valid_utf8)
{
    size_t invalid = 0;
    size_t i;
    amark_error_t err = AMARK_OK;

    for (i = 0; i < test_fixture.count; i++)
    {
        const test_spec_examples_item_t *example = &test_fixture.examples[i];
        const test_variant_t *variant = test_variants_find(&test_fixture.variants, example->info);
        amark_node_t *doc = NULL;
        char *dump;
        size_t offset = 0;

        err = (variant != NULL)
                  ? amark_parser_parse(variant->dialect, example->markdown, example->markdown_len, NULL, &doc)
                  : AMARK_ERROR_INVALID_ARGUMENT;
        if (err != AMARK_OK)
        {
            NAOS_NOTE("example %d (%s) [%s]: %s", example->number, example->section, example->info,
                      amark_error_string(err));
            break;
        }

        dump = test_tree_dump_create(doc);
        amark_node_destroy(doc);
        if (dump == NULL)
        {
            err = AMARK_ERROR_NO_MEMORY;
            NAOS_NOTE("example %d (%s): cannot dump the tree", example->number, example->section);
            break;
        }

        if (amark_utf8_validate(amark_slice_from_cstr(dump), &offset) != AMARK_OK)
        {
            printf("\n=== example %d (%s) [%s]: invalid UTF-8 at byte %lu of the tree ===\n%s\n", example->number,
                   example->section, example->info, (unsigned long)offset, dump);
            invalid++;
        }
        test_tree_dump_free(dump);
    }

    NAOS_CHECK_INT_EQ(AMARK_OK, err);
    NAOS_CHECK_UINT_EQ(test_fixture.count, i);
    NAOS_NOTE("examples with invalid UTF-8 are reported above");
    NAOS_CHECK_UINT_EQ(0u, invalid);
}

NAOS_SUITE(conformance, NAOS_SET_SETUP(load_examples), NAOS_SET_TEARDOWN(release_examples),
           NAOS_ADD_TEST(example_count), NAOS_ADD_TEST(all_examples_match),
           NAOS_ADD_TEST(byte_by_byte_feed_matches_whole_input), NAOS_ADD_TEST(tree_strings_are_valid_utf8))

/* ---- テスト補助（test_gfm_dialect_for_info）の方言の構成 ---- */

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

/* 例ごとに足し引きする 5 つの規則の拡張名 */
static const char *const test_tagged_rule_names[] = {
    AMARK_SYNTAX_TABLE_NAME,         AMARK_SYNTAX_TASK_LIST_ITEM_NAME,
    AMARK_SYNTAX_STRIKETHROUGH_NAME, AMARK_SYNTAX_EXTENDED_AUTOLINK_NAME,
    AMARK_SYNTAX_TAGFILTER_NAME,
};

/* info の方言が凍結済みで、CommonMark の 17 規則と strong_merge に加えて、5 つの規則のうち rule だけを含む */
static void test_expect_dialect(const char *info, const char *rule)
{
    amark_dialect_t *dialect = NULL;
    size_t i;

    NAOS_NOTE("info \"%s\"", info);
    NAOS_REQUIRE_INT_EQ(0, test_gfm_dialect_for_info(info, &dialect));
    NAOS_REQUIRE_NOT_NULL(dialect);
    NAOS_CHECK_TRUE(amark_dialect_is_frozen(dialect));
    NAOS_CHECK_UINT_EQ((rule != NULL) ? 19u : 18u, amark_dialect_get_extension_count(dialect));
    NAOS_CHECK_NOT_NULL(amark_dialect_find_extension(dialect, amark_slice_from_cstr(AMARK_SYNTAX_LINK_NAME)));
    NAOS_CHECK_NOT_NULL(amark_dialect_find_extension(dialect, amark_slice_from_cstr(AMARK_SYNTAX_STRONG_MERGE_NAME)));
    for (i = 0; i < sizeof(test_tagged_rule_names) / sizeof(test_tagged_rule_names[0]); i++)
    {
        bool expected = (rule != NULL) && (strcmp(rule, test_tagged_rule_names[i]) == 0);
        bool present = amark_dialect_find_extension(dialect, amark_slice_from_cstr(test_tagged_rule_names[i])) != NULL;

        NAOS_CHECK_TRUE(expected == present);
    }

    amark_dialect_destroy(dialect);
}

/* 語なしは 5 つの規則を外した方言、種類付きはその規則を足した方言、disabled はタスクリスト項目を足した方言 */
NAOS_TEST(dialect_for_each_info)
{
    test_expect_dialect("", NULL);
    test_expect_dialect("table", AMARK_SYNTAX_TABLE_NAME);
    test_expect_dialect("strikethrough", AMARK_SYNTAX_STRIKETHROUGH_NAME);
    test_expect_dialect("autolink", AMARK_SYNTAX_EXTENDED_AUTOLINK_NAME);
    test_expect_dialect("tagfilter", AMARK_SYNTAX_TAGFILTER_NAME);
    test_expect_dialect("disabled", AMARK_SYNTAX_TASK_LIST_ITEM_NAME);
    test_expect_dialect(" table\ttable ", AMARK_SYNTAX_TABLE_NAME);
}

/* 未知の語と NULL の引数は -1 を返し、出力先を変えない */
NAOS_TEST(dialect_for_unknown_info)
{
    amark_dialect_t *const sentinel = (amark_dialect_t *)&test_fixture;
    amark_dialect_t *dialect = sentinel;

    NAOS_CHECK_INT_EQ(-1, test_gfm_dialect_for_info("tasklist", &dialect));
    NAOS_CHECK_INT_EQ(-1, test_gfm_dialect_for_info("table x", &dialect));
    NAOS_CHECK_INT_EQ(-1, test_gfm_dialect_for_info("tables", &dialect));
    NAOS_CHECK_INT_EQ(-1, test_gfm_dialect_for_info(NULL, &dialect));
    NAOS_CHECK_PTR_EQ(sentinel, dialect);
    NAOS_CHECK_INT_EQ(-1, test_gfm_dialect_for_info("", NULL));
}

/* 方言の出力を登録した HTML レンダラは生 HTML と危険な URL を出し、規則のノードを HTML にする */
NAOS_TEST(html_renderer_allows_raw_html_and_renders_rules)
{
    static const char input[] = "| a |\n| - |\n| <b> [x](javascript:y) |\n";
    static const char expected[] = "<table>\n<thead>\n<tr>\n<th>a</th>\n</tr>\n</thead>\n<tbody>\n<tr>\n"
                                   "<td><b> <a href=\"javascript:y\">x</a></td>\n</tr>\n</tbody>\n</table>\n";
    amark_dialect_t *dialect = NULL;
    amark_html_renderer_t *renderer = NULL;
    amark_node_t *doc = NULL;
    amark_buffer_t out;

    NAOS_REQUIRE_INT_EQ(0, test_gfm_dialect_for_info("table", &dialect));
    NAOS_REQUIRE_INT_EQ(0, test_gfm_html_renderer_create(dialect, &renderer));
    NAOS_CHECK_INT_EQ(-1, test_gfm_html_renderer_create(NULL, &renderer));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(dialect, input, sizeof(input) - 1, NULL, &doc));
    amark_buffer_init(&out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_render(renderer, doc, &out));
    NAOS_REQUIRE_NOT_NULL(out.data);
    NAOS_CHECK_STR_EQ(expected, out.data);

    amark_buffer_deinit(&out);
    amark_node_destroy(doc);
    amark_html_renderer_destroy(renderer);
    amark_dialect_destroy(dialect);
}

/* 方言の出力を登録した Markdown レンダラは規則のノードを Markdown にする */
NAOS_TEST(markdown_renderer_renders_rules)
{
    static const char input[] = "~~a~~\n";
    amark_dialect_t *dialect = NULL;
    amark_markdown_renderer_t *renderer = NULL;
    amark_node_t *doc = NULL;
    amark_buffer_t out;

    NAOS_REQUIRE_INT_EQ(0, test_gfm_dialect_for_info("strikethrough", &dialect));
    NAOS_REQUIRE_INT_EQ(0, test_gfm_markdown_renderer_create(dialect, NULL, &renderer));
    NAOS_CHECK_INT_EQ(-1, test_gfm_markdown_renderer_create(dialect, NULL, NULL));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(dialect, input, sizeof(input) - 1, NULL, &doc));
    amark_buffer_init(&out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_render(renderer, doc, &out));
    NAOS_REQUIRE_NOT_NULL(out.data);
    NAOS_CHECK_STR_EQ(input, out.data);

    amark_buffer_deinit(&out);
    amark_node_destroy(doc);
    amark_markdown_renderer_destroy(renderer);
    amark_dialect_destroy(dialect);
}

NAOS_SUITE(test_gfm_helper, NAOS_SET_SETUP(install_allocator), NAOS_SET_TEARDOWN(restore_default),
           NAOS_ADD_TEST(dialect_for_each_info), NAOS_ADD_TEST(dialect_for_unknown_info),
           NAOS_ADD_TEST(html_renderer_allows_raw_html_and_renders_rules),
           NAOS_ADD_TEST(markdown_renderer_renders_rules))

/* ---- --summary の報告 ---- */

/* 節ごとの一致数と合計を報告し、終了状態（0 = 全一致、1 = 不一致あり、2 = 失敗）を返す */
static int test_summary_main(const char *path)
{
    test_spec_examples_item_t *examples = NULL;
    size_t count = 0;
    test_section_tally_t *tallies = NULL;
    test_variants_t variants;
    size_t matched = 0;
    int status = 2;

    memset(&variants, 0, sizeof(variants));
    if (test_spec_examples_load(path, &examples, &count) != 0)
    {
        fprintf(stderr, "cannot load examples from %s\n", path);
        return 2;
    }

    printf("spec: %s\nexamples: %lu (expected %lu)\n", path, (unsigned long)count,
           (unsigned long)TEST_SPEC_EXAMPLE_COUNT);
    if (count != TEST_SPEC_EXAMPLE_COUNT)
    {
        fprintf(stderr, "unexpected number of examples: %lu\n", (unsigned long)count);
        goto cleanup;
    }

    tallies = (test_section_tally_t *)calloc(count, sizeof(test_section_tally_t));
    if (tallies == NULL)
    {
        fprintf(stderr, "out of memory\n");
        goto cleanup;
    }

    if (test_variants_build(&variants, examples, count) != 0)
    {
        fprintf(stderr, "cannot create the dialects for the examples\n");
        goto cleanup;
    }

    if (test_compare_all(&variants, examples, count, tallies, false, true, &matched) == AMARK_OK)
    {
        status = (matched == count) ? 0 : 1;
    }

cleanup:
    test_variants_release(&variants);
    free(tallies);
    test_spec_examples_free(examples, count);

    return status;
}

int main(int argc, char **argv)
{
    int i;

    /* --summary があれば Naos を通さずに報告だけを行う（それ以外の引数は spec.txt のパス） */
    for (i = 1; i < argc; i++)
    {
        if (strcmp(argv[i], "--summary") == 0)
        {
            const char *path = AMARK_GFM_SPEC_PATH;
            int j;

            for (j = 1; j < argc; j++)
            {
                if (j != i)
                {
                    path = argv[j];
                }
            }

            return test_summary_main(path);
        }
    }

    naos_init(&argc, argv);
    NAOS_ADD_SUITE(conformance);
    NAOS_ADD_SUITE(test_gfm_helper);

    return naos_run();
}
