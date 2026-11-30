/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * CommonMark の適合テスト（commonmark の設計の ConformanceTest、要件 8.2〜8.6、11.4）。
 * 固定した spec.txt（コンパイル定義 AMARK_CMARK_SPEC_PATH）から例を取り出し、プリセットの方言（1 回だけ
 * 作って凍結し再利用する）で解析する。HTML は生 HTML と危険な URL を許可した設定で amark_html_render する。
 * CTest の合格条件（suite conformance の各テスト）:
 * - example_count: 例の数が固定した版（0.31.2）の 652 である（8.2）
 * - all_examples_match: 全例の amark_parser_parse の結果の HTML が期待 HTML とバイト単位で一致する
 *   （8.3、8.4）。不一致の例は番号・節・入力・期待・実際と節ごとの一致数を標準出力に報告する（8.5）
 * - byte_by_byte_feed_matches_whole_input: 全例を 1 バイトずつ amark_parser_feed して得た HTML が、一括の
 *   解析の HTML と同一である（8.6）
 * - tree_strings_are_valid_utf8: 全例の木の文字列（test_tree_dump の文字列。木の文字列をそのまま含む）が
 *   妥当な UTF-8 である（11.4）
 * 各テストの後片付けで、計測アロケータの生存ブロック数が 0 であることを確かめる。
 *
 * 手動の報告（CTest に登録しない使い方）:
 *   amark_cmark_spec_test --summary [spec.txt のパス]
 *     節ごとの一致数と合計だけを報告する（不一致の詳細は出さない）。Naos を通さずに実行する。
 *     終了状態: 0 = 全例が一致、1 = 不一致がある、2 = 読み込み・例の数・解析・描画の失敗
 * --summary がなければ Naos のテストとして動く（--naos-* のオプションを受け付ける）。
 */
#include <amark/buffer.h>
#include <amark/cmark.h>
#include <amark/dialect.h>
#include <amark/error.h>
#include <amark/html.h>
#include <amark/memory.h>
#include <amark/node.h>
#include <amark/parser.h>
#include <amark/slice.h>
#include <amark/utf8.h>

#include <naos/naos.h>

#include "support/test_allocator.h"
#include "support/test_spec_examples.h"
#include "support/test_tree_dump.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* 固定した版（0.31.2）の spec.txt の例の数 */
#define TEST_SPEC_EXAMPLE_COUNT 652u

/* 節ごとの集計（節は例の出現順に並べる） */
typedef struct test_section_tally
{
    const char *name;
    size_t total;
    size_t matched;
} test_section_tally_t;

/* ---- 補助（Naos のテストと --summary の報告で共有する） ---- */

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

/* 例の不一致の詳細（番号・節・入力・期待・実際）を報告する（8.5） */
static void test_print_mismatch(const char *what, const test_spec_examples_item_t *example, const char *expected_label,
                                const char *expected, size_t expected_len, const amark_buffer_t *actual)
{
    printf("\n=== example %d (%s): %s ===\n", example->number, example->section, what);
    test_print_block("input", example->markdown, example->markdown_len);
    test_print_block(expected_label, expected, expected_len);
    test_print_block("actual", actual->data, actual->len);
}

/* out の内容が data（len バイト）とバイト単位で等しいか */
static bool test_buffer_equals(const amark_buffer_t *out, const char *data, size_t len)
{
    return (out->len == len) && ((len == 0) || (memcmp(out->data, data, len) == 0));
}

/* 生 HTML と危険な URL を許可した HTML の出力設定（8.3） */
static void test_html_options(amark_html_options_t *html_opts)
{
    amark_html_options_init(html_opts);
    html_opts->allow_raw_html = true;
    html_opts->allow_dangerous_urls = true;
}

/* プリセットの方言を作って凍結し、*dialect に書く */
static amark_error_t test_dialect_create(amark_dialect_t **dialect)
{
    amark_dialect_t *created = NULL;
    amark_error_t err;

    err = amark_cmark_dialect_create(&created);
    if (err == AMARK_OK)
    {
        err = amark_dialect_freeze(created);
    }
    if (err != AMARK_OK)
    {
        amark_dialect_destroy(created);
        return err;
    }

    *dialect = created;

    return AMARK_OK;
}

/* 文書 doc を描画した HTML で out の中身を置き換え、doc を破棄する */
static amark_error_t test_render_and_destroy(amark_node_t *doc, const amark_html_options_t *html_opts,
                                             amark_buffer_t *out)
{
    amark_error_t err;

    amark_buffer_clear(out);
    err = amark_html_render(doc, html_opts, out);
    amark_node_destroy(doc);

    return err;
}

/* 例を一括で解析・描画し、HTML で out の中身を置き換える */
static amark_error_t test_convert_whole(amark_dialect_t *dialect, const amark_html_options_t *html_opts,
                                        const test_spec_examples_item_t *example, amark_buffer_t *out)
{
    amark_node_t *doc = NULL;
    amark_error_t err;

    err = amark_parser_parse(dialect, example->markdown, example->markdown_len, NULL, &doc);
    if (err != AMARK_OK)
    {
        return err;
    }

    return test_render_and_destroy(doc, html_opts, out);
}

/* 例を 1 バイトずつ供給して解析・描画し、HTML で out の中身を置き換える（8.6） */
static amark_error_t test_convert_byte_by_byte(amark_dialect_t *dialect, const amark_html_options_t *html_opts,
                                               const test_spec_examples_item_t *example, amark_buffer_t *out)
{
    amark_parser_t *parser = NULL;
    amark_node_t *doc = NULL;
    size_t i;
    amark_error_t err;

    err = amark_parser_create(dialect, NULL, &parser);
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

    return test_render_and_destroy(doc, html_opts, out);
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
 * 全例を一括で解析・描画して期待 HTML と比べ、一致した例の数を *matched_total に書く。print_details なら
 * 不一致の詳細を報告し、print_tally なら節ごとの一致数と合計を報告する。解析・描画の失敗はその例を報告して
 * エラーを返す。tallies は count 個以上の領域とする
 */
static amark_error_t test_compare_all(amark_dialect_t *dialect, const test_spec_examples_item_t *examples, size_t count,
                                      test_section_tally_t *tallies, bool print_details, bool print_tally,
                                      size_t *matched_total)
{
    amark_html_options_t html_opts;
    amark_buffer_t out;
    size_t tally_count = 0;
    size_t matched = 0;
    size_t i;
    amark_error_t err = AMARK_OK;

    test_html_options(&html_opts);
    amark_buffer_init(&out);

    for (i = 0; i < count; i++)
    {
        const test_spec_examples_item_t *example = &examples[i];
        test_section_tally_t *tally = test_find_tally(tallies, &tally_count, example->section);

        err = test_convert_whole(dialect, &html_opts, example, &out);
        if (err != AMARK_OK)
        {
            printf("example %d (%s): %s\n", example->number, example->section, amark_error_string(err));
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
            /* 要件 8.5: 不一致の番号・節・入力・期待・実際を報告する */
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
    amark_dialect_t *dialect;
} test_fixture;

NAOS_SETUP(load_examples)
{
    memset(&test_fixture, 0, sizeof(test_fixture));
    test_allocator_install();

    /* 抽出器と集計は C の標準ライブラリで確保するため、計測アロケータの数に混ざらない */
    NAOS_NOTE("spec: %s", AMARK_CMARK_SPEC_PATH);
    NAOS_REQUIRE_INT_EQ(0, test_spec_examples_load(AMARK_CMARK_SPEC_PATH, &test_fixture.examples, &test_fixture.count));
    test_fixture.tallies =
        (test_section_tally_t *)calloc((test_fixture.count > 0) ? test_fixture.count : 1, sizeof(test_section_tally_t));
    NAOS_REQUIRE_NOT_NULL(test_fixture.tallies);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, test_dialect_create(&test_fixture.dialect));
}

NAOS_TEARDOWN(release_examples)
{
    amark_dialect_destroy(test_fixture.dialect);
    test_fixture.dialect = NULL;

    /* 全例の処理と方言の破棄の後に生存ブロックを残さない */
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
    test_allocator_uninstall();
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_allocator_set(NULL));

    free(test_fixture.tallies);
    test_spec_examples_free(test_fixture.examples, test_fixture.count);
    memset(&test_fixture, 0, sizeof(test_fixture));
}

/* 要件 8.2: 抽出した例の数が固定した版の例の数と一致する */
NAOS_TEST(example_count)
{
    NAOS_CHECK_UINT_EQ(TEST_SPEC_EXAMPLE_COUNT, test_fixture.count);
}

/* 要件 8.3〜8.5: 全例の HTML が期待 HTML とバイト単位で一致し、不一致は詳細を報告する */
NAOS_TEST(all_examples_match)
{
    size_t matched = 0;
    amark_error_t err;

    err = test_compare_all(test_fixture.dialect, test_fixture.examples, test_fixture.count, test_fixture.tallies, true,
                           false, &matched);
    NAOS_CHECK_INT_EQ(AMARK_OK, err);
    if (matched != test_fixture.count)
    {
        /* 不一致があるときだけ節ごとの一致数も報告する */
        (void)test_compare_all(test_fixture.dialect, test_fixture.examples, test_fixture.count, test_fixture.tallies,
                               false, true, &matched);
    }
    NAOS_NOTE("mismatched examples are reported above");
    NAOS_CHECK_UINT_EQ(test_fixture.count, matched);
    NAOS_CHECK_UINT_EQ(TEST_SPEC_EXAMPLE_COUNT, matched);
}

/* 要件 8.6: 全例で、1 バイトずつ供給して得た HTML が一括の解析の HTML と同一である */
NAOS_TEST(byte_by_byte_feed_matches_whole_input)
{
    amark_html_options_t html_opts;
    amark_buffer_t whole;
    amark_buffer_t split;
    size_t differed = 0;
    size_t i;
    amark_error_t err = AMARK_OK;

    test_html_options(&html_opts);
    amark_buffer_init(&whole);
    amark_buffer_init(&split);

    for (i = 0; (err == AMARK_OK) && (i < test_fixture.count); i++)
    {
        const test_spec_examples_item_t *example = &test_fixture.examples[i];

        err = test_convert_whole(test_fixture.dialect, &html_opts, example, &whole);
        if (err == AMARK_OK)
        {
            err = test_convert_byte_by_byte(test_fixture.dialect, &html_opts, example, &split);
        }
        if (err != AMARK_OK)
        {
            NAOS_NOTE("example %d (%s): %s", example->number, example->section, amark_error_string(err));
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

/* 要件 11.4: 全例で、木の文字列（ダンプに含まれる木の文字列）が妥当な UTF-8 である */
NAOS_TEST(tree_strings_are_valid_utf8)
{
    size_t invalid = 0;
    size_t i;
    amark_error_t err = AMARK_OK;

    for (i = 0; i < test_fixture.count; i++)
    {
        const test_spec_examples_item_t *example = &test_fixture.examples[i];
        amark_node_t *doc = NULL;
        char *dump;
        size_t offset = 0;

        err = amark_parser_parse(test_fixture.dialect, example->markdown, example->markdown_len, NULL, &doc);
        if (err != AMARK_OK)
        {
            NAOS_NOTE("example %d (%s): %s", example->number, example->section, amark_error_string(err));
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
            printf("\n=== example %d (%s): invalid UTF-8 at byte %lu of the tree ===\n%s\n", example->number,
                   example->section, (unsigned long)offset, dump);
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

/* ---- --summary の報告 ---- */

/* 節ごとの一致数と合計を報告し、終了状態（0 = 全一致、1 = 不一致あり、2 = 失敗）を返す */
static int test_summary_main(const char *path)
{
    test_spec_examples_item_t *examples = NULL;
    size_t count = 0;
    test_section_tally_t *tallies = NULL;
    amark_dialect_t *dialect = NULL;
    size_t matched = 0;
    int status = 2;
    amark_error_t err;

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

    err = test_dialect_create(&dialect);
    if (err != AMARK_OK)
    {
        fprintf(stderr, "cannot create the CommonMark dialect: %s\n", amark_error_string(err));
        goto cleanup;
    }

    err = test_compare_all(dialect, examples, count, tallies, false, true, &matched);
    if (err == AMARK_OK)
    {
        status = (matched == count) ? 0 : 1;
    }

cleanup:
    amark_dialect_destroy(dialect);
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
            const char *path = AMARK_CMARK_SPEC_PATH;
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

    return naos_run();
}
