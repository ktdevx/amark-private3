/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * CommonMark の適合テストの実行ファイル（commonmark の設計の ConformanceTest、要件 8.2、8.3、8.5）。
 * 固定した spec.txt（既定はコンパイル定義 AMARK_CMARK_SPEC_PATH、第 1 引数で差し替えられる）から例を
 * 取り出し、例の数が 652 であることを確かめ、各例をプリセットの方言（1 回だけ作って凍結し再利用する）で
 * amark_parser_parse し、生 HTML と危険な URL を許可した設定で amark_html_render した結果を期待 HTML と
 * バイト単位で比べる。一致しない例は番号・節・入力・期待・実際を標準出力に報告し、最後に節ごとの一致数と
 * 合計を報告する。
 *
 * 現時点では CTest に登録しない（手動の報告として使う）。全例の一致を CTest の合格条件にするのは
 * タスク 6.2 である。
 *
 * 使い方: amark_cmark_spec_test [--summary] [spec.txt のパス]
 *   --summary  不一致の詳細を出さず、節ごとの一致数と合計だけを報告する
 * 終了状態: 0 = 全例が一致、1 = 不一致がある、2 = 読み込み・例の数・解析・描画の失敗
 */
#include <amark/buffer.h>
#include <amark/cmark.h>
#include <amark/dialect.h>
#include <amark/error.h>
#include <amark/html.h>
#include <amark/node.h>
#include <amark/parser.h>

#include "support/test_spec_examples.h"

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
 * 1 つの例を解析・描画して期待 HTML と比べ、*matched に一致したかを書く。解析・描画の失敗は
 * そのエラーを返す（out は呼び出し側が用意し、本関数が中身を置き換える）
 */
static amark_error_t test_run_example(amark_dialect_t *dialect, const amark_html_options_t *html_opts,
                                      const test_spec_examples_item_t *example, amark_buffer_t *out, bool *matched)
{
    amark_node_t *doc = NULL;
    amark_error_t err;

    amark_buffer_clear(out);

    err = amark_parser_parse(dialect, example->markdown, example->markdown_len, NULL, &doc);
    if (err != AMARK_OK)
    {
        return err;
    }

    err = amark_html_render(doc, html_opts, out);
    amark_node_destroy(doc);
    if (err != AMARK_OK)
    {
        return err;
    }

    *matched =
        (out->len == example->html_len) && ((out->len == 0) || (memcmp(out->data, example->html, out->len) == 0));

    return AMARK_OK;
}

int main(int argc, char **argv)
{
    const char *path = AMARK_CMARK_SPEC_PATH;
    bool summary_only = false;
    test_spec_examples_item_t *examples = NULL;
    size_t count = 0;
    test_section_tally_t *tallies = NULL;
    size_t tally_count = 0;
    amark_dialect_t *dialect = NULL;
    amark_html_options_t html_opts;
    amark_buffer_t out;
    size_t matched_total = 0;
    size_t i;
    int status = 2;
    amark_error_t err;

    for (i = 1; i < (size_t)argc; i++)
    {
        if (strcmp(argv[i], "--summary") == 0)
        {
            summary_only = true;
        }
        else
        {
            path = argv[i];
        }
    }

    amark_buffer_init(&out);

    if (test_spec_examples_load(path, &examples, &count) != 0)
    {
        fprintf(stderr, "cannot load examples from %s\n", path);
        goto cleanup;
    }

    /* 要件 8.2: 抽出した例の数が固定した版の例の数と一致する */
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

    /* プリセットの方言を 1 回だけ作って凍結し、全例で再利用する */
    err = amark_cmark_dialect_create(&dialect);
    if (err == AMARK_OK)
    {
        err = amark_dialect_freeze(dialect);
    }
    if (err != AMARK_OK)
    {
        fprintf(stderr, "cannot create the CommonMark dialect: %s\n", amark_error_string(err));
        goto cleanup;
    }

    /* 要件 8.3: 生 HTML と危険な URL を許可した設定 */
    amark_html_options_init(&html_opts);
    html_opts.allow_raw_html = true;
    html_opts.allow_dangerous_urls = true;

    for (i = 0; i < count; i++)
    {
        const test_spec_examples_item_t *example = &examples[i];
        test_section_tally_t *tally = test_find_tally(tallies, &tally_count, example->section);
        bool matched = false;

        err = test_run_example(dialect, &html_opts, example, &out, &matched);
        if (err != AMARK_OK)
        {
            fprintf(stderr, "example %d (%s): %s\n", example->number, example->section, amark_error_string(err));
            goto cleanup;
        }

        tally->total++;
        if (matched)
        {
            tally->matched++;
            matched_total++;
        }
        else if (!summary_only)
        {
            /* 要件 8.5: 不一致の番号・節・入力・期待・実際を報告する */
            printf("\n=== example %d (%s): mismatch ===\n", example->number, example->section);
            test_print_block("input", example->markdown, example->markdown_len);
            test_print_block("expected", example->html, example->html_len);
            test_print_block("actual", out.data, out.len);
        }
    }

    printf("\n=== matches per section ===\n");
    for (i = 0; i < tally_count; i++)
    {
        printf("%4lu / %4lu  %s\n", (unsigned long)tallies[i].matched, (unsigned long)tallies[i].total,
               tallies[i].name);
    }
    printf("total: %lu / %lu matched, %lu mismatched\n", (unsigned long)matched_total, (unsigned long)count,
           (unsigned long)(count - matched_total));

    status = (matched_total == count) ? 0 : 1;

cleanup:
    amark_dialect_destroy(dialect);
    amark_buffer_deinit(&out);
    free(tallies);
    test_spec_examples_free(examples, count);

    return status;
}
