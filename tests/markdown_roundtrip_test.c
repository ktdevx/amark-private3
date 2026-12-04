/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * Markdown の往復テストと冪等性テスト（markdown-renderer の設計の RoundTripTest、要件 9.1〜9.3、14.1〜14.6）。
 * 固定した spec.txt（コンパイル定義 AMARK_CMARK_SPEC_PATH）の全例について、例ごとに次を行う:
 * - 往復（9.1、9.2、14.1、14.2）: amark_cmark_parse → amark_markdown_render → amark_cmark_parse し、元の木と
 *   再パースした木を生 HTML と危険な URL を許可した設定で amark_html_render してバイト単位で比べる。折り返しの
 *   組では soft break を空白として HTML にする
 * - 冪等性（9.3、14.3）: 再パースした木を同じ設定で再び描画し、1 回目の Markdown とバイト単位で比べる
 * 設定は 4 組（既定 / 別記法 A / 別記法 B / 折り返し幅 20）で、組ごとに往復と冪等性を別々のテストにする（14.2）。
 * 失敗した例は番号・節・入力・出力した Markdown・比較した 2 つの出力を標準出力に報告し、件数が 1 以上なら失敗する
 * （14.4）。除外一覧（test_exclusions）に載った例だけを比較から外し、外した数を報告する（14.5。目標は 0 件。
 * 載せるときは設計文書の「表現できない木の近似規則」に理由を記す）。往復のためのコードはこのファイルだけに置く
 * （14.6）。各テストの後片付けで、計測アロケータの生存ブロック数が 0 であることを確かめる。
 */
#include <amark/buffer.h>
#include <amark/cmark.h>
#include <amark/error.h>
#include <amark/html.h>
#include <amark/markdown.h>
#include <amark/memory.h>
#include <amark/node.h>

#include <naos/naos.h>

#include "support/test_allocator.h"
#include "support/test_spec_examples.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

/* 固定した版（0.31.2）の spec.txt の例の数 */
#define TEST_SPEC_EXAMPLE_COUNT 652u

/* 除外一覧の項目: 往復できない例の番号と、設計文書に記した理由 */
typedef struct test_exclusion
{
    int number;
    const char *reason;
} test_exclusion_t;

/*
 * 除外一覧（14.5）。目標は 0 件。項目を加えるときは design.md の「表現できない木の近似規則」に理由を記す。
 * C99 は大きさ 0 の配列を許さないため、番号 0 の終端の項目だけを置く（例の番号は 1 から始まる）
 */
static const test_exclusion_t test_exclusions[] = {
    {0, NULL},
};

/* 比較の種類 */
typedef enum test_check
{
    TEST_CHECK_ROUNDTRIP, /* 元の木と再パースした木の HTML を比べる */
    TEST_CHECK_IDEMPOTENT, /* 1 回目の Markdown と、再パースした木を再び描画した Markdown を比べる */
} test_check_t;

/* 出力した Markdown を描画の後に書き換える関数（報告と除外の仕組みの自己検査だけで使う） */
typedef void (*test_tamper_fn_t)(int number, amark_buffer_t *markdown);

/* 1 回の一括検査の結果 */
typedef struct test_batch_result
{
    size_t checked;  /* 比べた例の数 */
    size_t failed;   /* 一致しなかった例の数 */
    size_t excluded; /* 除外一覧で外した例の数 */
} test_batch_result_t;

/* ---- 補助 ---- */

/* 報告で、ラベルに続けて data（len バイト）をそのまま出す */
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

/* a と b の中身がバイト単位で等しいか */
static bool test_buffer_equals(const amark_buffer_t *a, const amark_buffer_t *b)
{
    return (a->len == b->len) && ((a->len == 0) || (memcmp(a->data, b->data, a->len) == 0));
}

/* number が除外一覧 exclusions（番号 0 の項目で終わる）に載っているか */
static bool test_is_excluded(const test_exclusion_t *exclusions, int number)
{
    size_t i;

    for (i = 0; exclusions[i].number != 0; i++)
    {
        if (exclusions[i].number == number)
        {
            return true;
        }
    }

    return false;
}

/* 生 HTML と危険な URL を許可した設定で root を HTML にし、out の中身を置き換える */
static amark_error_t test_html(const amark_node_t *root, bool space_breaks, amark_buffer_t *out)
{
    amark_html_options_t opts;

    amark_html_options_init(&opts);
    opts.allow_raw_html = true;
    opts.allow_dangerous_urls = true;
    if (space_breaks)
    {
        /* 要件 9.2: 折り返しの組では soft break を空白として比べる */
        opts.softbreak = AMARK_HTML_SOFTBREAK_SPACE;
    }

    amark_buffer_clear(out);

    return amark_html_render(root, &opts, out);
}

/* root を opts で描画した Markdown で out の中身を置き換える */
static amark_error_t test_markdown(const amark_node_t *root, const amark_markdown_options_t *opts, amark_buffer_t *out)
{
    amark_buffer_clear(out);

    return amark_markdown_render(root, opts, out);
}

/* 例の失敗の詳細（番号・節・入力・出力した Markdown・比較した 2 つの出力）を報告する（14.4） */
static void test_print_failure(const char *set_name, const char *what, const test_spec_examples_item_t *example,
                               const amark_buffer_t *markdown, const char *first_label, const amark_buffer_t *first,
                               const char *second_label, const amark_buffer_t *second)
{
    printf("\n=== [%s] example %d (%s): %s ===\n", set_name, example->number, example->section, what);
    test_print_block("input", example->markdown, example->markdown_len);
    test_print_block("rendered markdown", markdown->data, markdown->len);
    test_print_block(first_label, first->data, first->len);
    test_print_block(second_label, second->data, second->len);
}

/* 作業用のバッファ */
typedef struct test_buffers
{
    amark_buffer_t markdown; /* 1 回目の Markdown */
    amark_buffer_t again;    /* 再パースした木を再び描画した Markdown */
    amark_buffer_t original; /* 元の木の HTML */
    amark_buffer_t reparsed; /* 再パースした木の HTML */
} test_buffers_t;

/*
 * 1 つの例を往復させ、check の比較が一致したかを *matched に書く。一致しなければ詳細を報告する。解析・描画の
 * 失敗はエラーを返す
 */
static amark_error_t test_run_example(const char *set_name, const amark_markdown_options_t *opts, test_check_t check,
                                      test_tamper_fn_t tamper, const test_spec_examples_item_t *example,
                                      test_buffers_t *bufs, bool *matched)
{
    amark_node_t *doc = NULL;
    amark_node_t *reparsed = NULL;
    bool space_breaks = opts->wrap_width > 0;
    amark_error_t err;

    err = amark_cmark_parse(example->markdown, example->markdown_len, NULL, &doc);
    if (err == AMARK_OK)
    {
        err = test_markdown(doc, opts, &bufs->markdown);
    }
    if ((err == AMARK_OK) && (tamper != NULL))
    {
        tamper(example->number, &bufs->markdown);
    }
    if (err == AMARK_OK)
    {
        /* 空の出力では data が NULL のことがあるため、空の文字列を渡す */
        err =
            amark_cmark_parse((bufs->markdown.len > 0) ? bufs->markdown.data : "", bufs->markdown.len, NULL, &reparsed);
    }

    if ((err == AMARK_OK) && (check == TEST_CHECK_ROUNDTRIP))
    {
        err = test_html(doc, space_breaks, &bufs->original);
        if (err == AMARK_OK)
        {
            err = test_html(reparsed, space_breaks, &bufs->reparsed);
        }
        if (err == AMARK_OK)
        {
            *matched = test_buffer_equals(&bufs->original, &bufs->reparsed);
            if (!*matched)
            {
                test_print_failure(set_name, "round trip changed the HTML", example, &bufs->markdown,
                                   "HTML of the original tree", &bufs->original, "HTML of the reparsed tree",
                                   &bufs->reparsed);
            }
        }
    }
    else if (err == AMARK_OK)
    {
        err = test_markdown(reparsed, opts, &bufs->again);
        if (err == AMARK_OK)
        {
            *matched = test_buffer_equals(&bufs->markdown, &bufs->again);
            if (!*matched)
            {
                test_print_failure(set_name, "rendering the reparsed tree is not idempotent", example, &bufs->markdown,
                                   "first rendering", &bufs->markdown, "second rendering", &bufs->again);
            }
        }
    }

    amark_node_destroy(doc);
    amark_node_destroy(reparsed);

    if (err != AMARK_OK)
    {
        printf("[%s] example %d (%s): %s\n", set_name, example->number, example->section, amark_error_string(err));
    }

    return err;
}

/*
 * examples（count 個）を opts で検査し、結果を *result に書く。exclusions に載った例は比べずに数える。
 * 解析・描画の失敗はその例を報告してエラーを返す
 */
static amark_error_t test_run_batch(const char *set_name, const amark_markdown_options_t *opts, test_check_t check,
                                    test_tamper_fn_t tamper, const test_exclusion_t *exclusions,
                                    const test_spec_examples_item_t *examples, size_t count,
                                    test_batch_result_t *result)
{
    test_buffers_t bufs;
    size_t i;
    amark_error_t err = AMARK_OK;

    memset(result, 0, sizeof(*result));
    amark_buffer_init(&bufs.markdown);
    amark_buffer_init(&bufs.again);
    amark_buffer_init(&bufs.original);
    amark_buffer_init(&bufs.reparsed);

    for (i = 0; (err == AMARK_OK) && (i < count); i++)
    {
        bool matched = false;

        if (test_is_excluded(exclusions, examples[i].number))
        {
            result->excluded++;
            continue;
        }

        err = test_run_example(set_name, opts, check, tamper, &examples[i], &bufs, &matched);
        if (err == AMARK_OK)
        {
            result->checked++;
            if (!matched)
            {
                result->failed++;
            }
        }
    }

    amark_buffer_deinit(&bufs.markdown);
    amark_buffer_deinit(&bufs.again);
    amark_buffer_deinit(&bufs.original);
    amark_buffer_deinit(&bufs.reparsed);

    printf("[%s] %s: %lu checked, %lu failed, %lu excluded\n", set_name,
           (check == TEST_CHECK_ROUNDTRIP) ? "round trip" : "idempotency", (unsigned long)result->checked,
           (unsigned long)result->failed, (unsigned long)result->excluded);

    return err;
}

/* ---- 設定の 4 組（14.2） ---- */

/* 既定の設定 */
static void test_options_default(amark_markdown_options_t *opts)
{
    amark_markdown_options_init(opts);
}

/* 別記法 A: 既定と異なる記法をすべての項目で選ぶ */
static void test_options_notation_a(amark_markdown_options_t *opts)
{
    amark_markdown_options_init(opts);
    opts->bullet_char = '*';
    opts->ordered_delimiter = ')';
    opts->emphasis_char = '_';
    opts->strong_char = '_';
    opts->fence_char = '~';
    opts->thematic_break_char = '*';
    opts->heading_style = AMARK_MARKDOWN_HEADING_SETEXT;
    opts->line_break = AMARK_MARKDOWN_LINE_BREAK_SPACES;
    opts->use_autolinks = false;
}

/* 別記法 B: 残りの箇条書き記号と区切り線の文字 */
static void test_options_notation_b(amark_markdown_options_t *opts)
{
    amark_markdown_options_init(opts);
    opts->bullet_char = '+';
    opts->thematic_break_char = '_';
}

/* 折り返し: 既定 + 幅 20（HTML は soft break を空白として比べる） */
static void test_options_wrap(amark_markdown_options_t *opts)
{
    amark_markdown_options_init(opts);
    opts->wrap_width = 20;
}

/* ---- Naos のテスト ---- */

/* テストの状態。後片付け（teardown）で解放する */
static struct
{
    test_spec_examples_item_t *examples;
    size_t count;
} test_fixture;

NAOS_SETUP(load_examples)
{
    memset(&test_fixture, 0, sizeof(test_fixture));
    test_allocator_install();

    /* 抽出器は C の標準ライブラリで確保するため、計測アロケータの数に混ざらない */
    NAOS_NOTE("spec: %s", AMARK_CMARK_SPEC_PATH);
    NAOS_REQUIRE_INT_EQ(0, test_spec_examples_load(AMARK_CMARK_SPEC_PATH, &test_fixture.examples, &test_fixture.count));
}

NAOS_TEARDOWN(release_examples)
{
    /* 全例の処理の後に生存ブロックを残さない */
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
    test_allocator_uninstall();
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_allocator_set(NULL));

    test_spec_examples_free(test_fixture.examples, test_fixture.count);
    memset(&test_fixture, 0, sizeof(test_fixture));
}

/* 全例を opts で check の比較にかけ、失敗が 0 件で全例が比べられたか除外されたことを確かめる（14.4、14.5） */
static void test_check_all(const char *set_name, const amark_markdown_options_t *opts, test_check_t check)
{
    test_batch_result_t result;
    amark_error_t err;

    err = test_run_batch(set_name, opts, check, NULL, test_exclusions, test_fixture.examples, test_fixture.count,
                         &result);
    NAOS_NOTE("excluded examples: %lu", (unsigned long)result.excluded);
    NAOS_NOTE("failed examples are reported above");
    NAOS_CHECK_INT_EQ(AMARK_OK, err);
    NAOS_CHECK_UINT_EQ(TEST_SPEC_EXAMPLE_COUNT, test_fixture.count);
    NAOS_CHECK_UINT_EQ(test_fixture.count, result.checked + result.excluded);
    NAOS_CHECK_UINT_EQ(0u, result.failed);
}

/* 要件 14.1: 抽出した例の数が固定した版の例の数と一致する */
NAOS_TEST(example_count)
{
    NAOS_CHECK_UINT_EQ(TEST_SPEC_EXAMPLE_COUNT, test_fixture.count);
}

/* 要件 9.1、14.1、14.2: 既定の設定での往復 */
NAOS_TEST(roundtrip_default)
{
    amark_markdown_options_t opts;

    test_options_default(&opts);
    test_check_all("default", &opts, TEST_CHECK_ROUNDTRIP);
}

/* 要件 9.3、14.3: 既定の設定での冪等性 */
NAOS_TEST(idempotent_default)
{
    amark_markdown_options_t opts;

    test_options_default(&opts);
    test_check_all("default", &opts, TEST_CHECK_IDEMPOTENT);
}

/* 要件 9.1、14.2: 別記法 A での往復 */
NAOS_TEST(roundtrip_notation_a)
{
    amark_markdown_options_t opts;

    test_options_notation_a(&opts);
    test_check_all("notation_a", &opts, TEST_CHECK_ROUNDTRIP);
}

/* 要件 9.3、14.3: 別記法 A での冪等性 */
NAOS_TEST(idempotent_notation_a)
{
    amark_markdown_options_t opts;

    test_options_notation_a(&opts);
    test_check_all("notation_a", &opts, TEST_CHECK_IDEMPOTENT);
}

/* 要件 9.1、14.2: 別記法 B での往復 */
NAOS_TEST(roundtrip_notation_b)
{
    amark_markdown_options_t opts;

    test_options_notation_b(&opts);
    test_check_all("notation_b", &opts, TEST_CHECK_ROUNDTRIP);
}

/* 要件 9.3、14.3: 別記法 B での冪等性 */
NAOS_TEST(idempotent_notation_b)
{
    amark_markdown_options_t opts;

    test_options_notation_b(&opts);
    test_check_all("notation_b", &opts, TEST_CHECK_IDEMPOTENT);
}

/* 要件 9.2、14.2: 折り返し幅 20 での往復（soft break を空白として HTML を比べる） */
NAOS_TEST(roundtrip_wrap_20)
{
    amark_markdown_options_t opts;

    test_options_wrap(&opts);
    test_check_all("wrap_20", &opts, TEST_CHECK_ROUNDTRIP);
}

/* 要件 9.3、14.3: 折り返し幅 20 での冪等性 */
NAOS_TEST(idempotent_wrap_20)
{
    amark_markdown_options_t opts;

    test_options_wrap(&opts);
    test_check_all("wrap_20", &opts, TEST_CHECK_IDEMPOTENT);
}

/* ---- 報告と除外の仕組みの自己検査（14.4、14.5） ---- */

/* 自己検査で壊す例の番号（例 1 は字下げのコードブロックで、空の Markdown から再パースすると HTML が変わる） */
#define TEST_TAMPERED_EXAMPLE 1

/* TEST_TAMPERED_EXAMPLE の Markdown だけを空にする */
static void test_tamper_empty(int number, amark_buffer_t *markdown)
{
    if (number == TEST_TAMPERED_EXAMPLE)
    {
        amark_buffer_clear(markdown);
    }
}

/* 要件 14.4: 往復で HTML が変わる例があれば、その件数を数えて報告する（下の報告は意図した失敗） */
NAOS_TEST(self_check_reports_failures)
{
    amark_markdown_options_t opts;
    test_batch_result_t result;

    test_options_default(&opts);
    printf("\n[self check] the following failure is intentional\n");
    NAOS_CHECK_INT_EQ(AMARK_OK, test_run_batch("self_check", &opts, TEST_CHECK_ROUNDTRIP, test_tamper_empty,
                                               test_exclusions, test_fixture.examples, test_fixture.count, &result));
    NAOS_CHECK_UINT_EQ(1u, result.failed);
    NAOS_CHECK_UINT_EQ(0u, result.excluded);
    NAOS_CHECK_UINT_EQ(test_fixture.count, result.checked);
}

/* 要件 14.5: 除外一覧に載った例だけを比較から外し、外した数を数える */
NAOS_TEST(self_check_exclusions)
{
    static const test_exclusion_t exclusions[] = {
        {TEST_TAMPERED_EXAMPLE, "self check"},
        {0, NULL},
    };
    amark_markdown_options_t opts;
    test_batch_result_t result;

    test_options_default(&opts);
    NAOS_CHECK_INT_EQ(AMARK_OK, test_run_batch("self_check", &opts, TEST_CHECK_ROUNDTRIP, test_tamper_empty, exclusions,
                                               test_fixture.examples, test_fixture.count, &result));
    NAOS_CHECK_UINT_EQ(0u, result.failed);
    NAOS_CHECK_UINT_EQ(1u, result.excluded);
    NAOS_CHECK_UINT_EQ(test_fixture.count - 1u, result.checked);
}

/* clang-format off */
NAOS_SUITE(roundtrip,
    NAOS_SET_SETUP(load_examples),
    NAOS_SET_TEARDOWN(release_examples),
    NAOS_ADD_TEST(example_count),
    NAOS_ADD_TEST(roundtrip_default),
    NAOS_ADD_TEST(idempotent_default),
    NAOS_ADD_TEST(roundtrip_notation_a),
    NAOS_ADD_TEST(idempotent_notation_a),
    NAOS_ADD_TEST(roundtrip_notation_b),
    NAOS_ADD_TEST(idempotent_notation_b),
    NAOS_ADD_TEST(roundtrip_wrap_20),
    NAOS_ADD_TEST(idempotent_wrap_20),
    NAOS_ADD_TEST(self_check_reports_failures),
    NAOS_ADD_TEST(self_check_exclusions)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(roundtrip)
)
/* clang-format on */
