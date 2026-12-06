/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * GFM の往復テスト（gfm の設計の RoundtripTest、要件 9.9）。
 * 固定した GFM 仕様（コンパイル定義 AMARK_GFM_SPEC_PATH）の全 672 例について、例の開始行の語（info）ごとの方言
 * （tests/support/test_gfm.h。適合テストと同じ）で次を行う:
 * - 往復: 解析 → Markdown（方言の規則の Markdown の出力を登録したレンダラ）→ 同じ方言で解析し、元の木と解析し直した
 *   木を、方言の規則の HTML の出力を登録し生 HTML と危険な URL を許可した設定で HTML にしてバイト単位で比べる。
 *   折り返しの組では soft break を空白として HTML にする
 * - 冪等性: 解析し直した木を同じ設定で再び Markdown にし、1 回目の Markdown とバイト単位で比べる
 * 設定は markdown-renderer の往復テスト（markdown_roundtrip_test.c）と同じ 4 組（既定 / 別記法 A / 別記法 B /
 * 折り返し幅 20）で、組ごとに往復と冪等性を別々のテストにする。除外の一覧を持たない。
 * 加えて、全規則の GFM 方言（amark_gfm_dialect_create）で、拡張の記法（表、`~~`、タスクのマーカー、URL）を
 * 強調・リンク・コード・ブロック構文と混ぜた乱択入力（固定の種と線形合同法、件数は固定）を同じ 4 組の設定で往復と
 * 冪等性にかける。メールアドレス風のテキストを生む入力は作らない（字句に `@` と文字参照の `&` を含めない。
 * 要件 9.7 の対象外）。乱択入力とその近傍で見つかった形は、固定の回帰入力として同じ 4 組の設定で確かめる。
 * 失敗した例・入力は、設定の名前・番号・節（乱択では字句の集合と種）・語・入力・出力した Markdown・比較した 2 つの
 * 出力を標準出力に報告し、件数が 1 以上なら失敗する。各テストの後片付けで、計測アロケータの生存ブロック数が 0 で
 * あることを確かめる。
 */
#include <amark/buffer.h>
#include <amark/dialect.h>
#include <amark/error.h>
#include <amark/gfm.h>
#include <amark/html.h>
#include <amark/markdown.h>
#include <amark/memory.h>
#include <amark/node.h>
#include <amark/parser.h>
#include <amark/syntax_html.h>

#include <naos/naos.h>

#include "support/test_allocator.h"
#include "support/test_gfm.h"
#include "support/test_spec_examples.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* 固定した版（0.29.0.gfm.14）の spec.txt の例の数 */
#define TEST_SPEC_EXAMPLE_COUNT 672u

/* 例の語の種類の上限（語なし、table、strikethrough、autolink、tagfilter、disabled の 6 種類に余裕を持たせる） */
#define TEST_VARIANT_MAX 16u

/* 配列 a の要素数 */
#define TEST_COUNT_OF(a) (sizeof(a) / sizeof((a)[0]))

/* 比較の種類 */
typedef enum test_check
{
    TEST_CHECK_ROUNDTRIP, /* 元の木と解析し直した木の HTML を比べる */
    TEST_CHECK_IDEMPOTENT, /* 1 回目の Markdown と、解析し直した木を再び描画した Markdown を比べる */
} test_check_t;

/* 出力した Markdown を描画の後に書き換える関数（報告の仕組みの自己検査だけで使う） */
typedef void (*test_tamper_fn_t)(int number, amark_buffer_t *markdown);

/* 1 回の一括検査の結果 */
typedef struct test_batch_result
{
    size_t checked; /* 比べた例の数 */
    size_t failed;  /* 一致しなかった例の数 */
} test_batch_result_t;

/* 1 つの方言と、その方言の規則の出力を登録した 2 つのレンダラ（1 つの設定の組の分） */
typedef struct test_variant
{
    const char *info;                    /* 例の語の並び（乱択では報告に出す名前） */
    amark_dialect_t *dialect;            /* 凍結した方言 */
    amark_html_renderer_t *html;         /* 生 HTML と危険な URL を許可した HTML レンダラ */
    amark_markdown_renderer_t *markdown; /* 設定の組の Markdown レンダラ */
} test_variant_t;

/* 語ごとの方言とレンダラの集まり */
typedef struct test_variants
{
    test_variant_t items[TEST_VARIANT_MAX];
    size_t count;
} test_variants_t;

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

/*
 * dialect の規則の HTML の出力を登録し、生 HTML と危険な URL を許可した HTML レンダラを作る。space_breaks なら
 * soft break を空白として出す（折り返しの組の比較）
 */
static amark_error_t test_html_renderer_create(const amark_dialect_t *dialect, bool space_breaks,
                                               amark_html_renderer_t **renderer)
{
    amark_html_options_t opts;
    amark_html_renderer_t *created = NULL;
    amark_error_t err;

    amark_html_options_init(&opts);
    opts.allow_raw_html = true;
    opts.allow_dangerous_urls = true;
    if (space_breaks)
    {
        opts.softbreak = AMARK_HTML_SOFTBREAK_SPACE;
    }

    err = amark_html_renderer_create(&opts, &created);
    if (err == AMARK_OK)
    {
        err = amark_syntax_html_register(created, dialect);
    }
    if (err != AMARK_OK)
    {
        amark_html_renderer_destroy(created);
        return err;
    }

    *renderer = created;

    return AMARK_OK;
}

/* variant のレンダラと方言を破棄する（レンダラを方言より先に） */
static void test_variant_release(test_variant_t *variant)
{
    amark_markdown_renderer_destroy(variant->markdown);
    amark_html_renderer_destroy(variant->html);
    amark_dialect_destroy(variant->dialect);
    memset(variant, 0, sizeof(*variant));
}

/* variant の方言（作成済み）に、opts の設定のレンダラを作る。失敗は報告して偽を返す */
static bool test_variant_attach_renderers(test_variant_t *variant, const amark_markdown_options_t *opts)
{
    if (test_html_renderer_create(variant->dialect, opts->wrap_width > 0, &variant->html) != AMARK_OK)
    {
        printf("cannot create the HTML renderer for \"%s\"\n", variant->info);
        return false;
    }
    if (test_gfm_markdown_renderer_create(variant->dialect, opts, &variant->markdown) != 0)
    {
        printf("cannot create the Markdown renderer for \"%s\"\n", variant->info);
        return false;
    }

    return true;
}

/* 語ごとの方言とレンダラをすべて破棄する */
static void test_variants_release(test_variants_t *variants)
{
    size_t i;

    for (i = 0; i < variants->count; i++)
    {
        test_variant_release(&variants->items[i]);
    }
    variants->count = 0;
}

/* info の方言。なければ NULL */
static const test_variant_t *test_variants_find(const test_variants_t *variants, const char *info)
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
 * 全例の語について、方言（適合テストと同じ例ごとの方言）と opts の設定のレンダラを作る。未知の語、種類の数の超過、
 * 生成の失敗は報告して偽を返す（作ったものは test_variants_release で破棄する）
 */
static bool test_variants_build(test_variants_t *variants, const test_spec_examples_item_t *examples, size_t count,
                                const amark_markdown_options_t *opts)
{
    size_t i;

    for (i = 0; i < count; i++)
    {
        test_variant_t *variant;

        if (test_variants_find(variants, examples[i].info) != NULL)
        {
            continue;
        }
        if (variants->count == TEST_VARIANT_MAX)
        {
            printf("example %d: too many kinds of examples\n", examples[i].number);
            return false;
        }

        variant = &variants->items[variants->count];
        variant->info = examples[i].info;
        if (test_gfm_dialect_for_info(variant->info, &variant->dialect) != 0)
        {
            printf("example %d: cannot create the dialect for \"%s\"\n", examples[i].number, variant->info);
            return false;
        }
        variants->count++;
        if (!test_variant_attach_renderers(variant, opts))
        {
            return false;
        }
    }

    return true;
}

/* 全規則の GFM 方言（凍結）と opts の設定のレンダラを作る。失敗は報告して偽を返す（test_variant_release で破棄） */
static bool test_variant_full_gfm(test_variant_t *variant, const amark_markdown_options_t *opts)
{
    memset(variant, 0, sizeof(*variant));
    variant->info = "all GFM rules";
    if ((amark_gfm_dialect_create(&variant->dialect) != AMARK_OK) ||
        (amark_dialect_freeze(variant->dialect) != AMARK_OK))
    {
        printf("cannot create the GFM dialect\n");
        return false;
    }

    return test_variant_attach_renderers(variant, opts);
}

/* root を variant の HTML レンダラで HTML にし、out の中身を置き換える */
static amark_error_t test_html(const test_variant_t *variant, const amark_node_t *root, amark_buffer_t *out)
{
    amark_buffer_clear(out);

    return amark_html_renderer_render(variant->html, root, out);
}

/* root を variant の Markdown レンダラで Markdown にし、out の中身を置き換える */
static amark_error_t test_markdown(const test_variant_t *variant, const amark_node_t *root, amark_buffer_t *out)
{
    amark_buffer_clear(out);

    return amark_markdown_renderer_render(variant->markdown, root, out);
}

/* 例の失敗の詳細（設定・番号・節・語・入力・出力した Markdown・比較した 2 つの出力）を報告する */
static void test_print_failure(const char *set_name, const char *what, const test_spec_examples_item_t *example,
                               const char *info, const amark_buffer_t *markdown, const char *first_label,
                               const amark_buffer_t *first, const char *second_label, const amark_buffer_t *second)
{
    printf("\n=== [%s] example %d (%s) [%s]: %s ===\n", set_name, example->number, example->section,
           (info[0] != '\0') ? info : "no tag", what);
    test_print_block("input", example->markdown, example->markdown_len);
    test_print_block("rendered markdown", markdown->data, markdown->len);
    test_print_block(first_label, first->data, first->len);
    test_print_block(second_label, second->data, second->len);
}

/* 作業用のバッファ */
typedef struct test_buffers
{
    amark_buffer_t markdown; /* 1 回目の Markdown */
    amark_buffer_t again;    /* 解析し直した木を再び描画した Markdown */
    amark_buffer_t original; /* 元の木の HTML */
    amark_buffer_t reparsed; /* 解析し直した木の HTML */
} test_buffers_t;

/* 作業用のバッファを初期化する */
static void test_buffers_init(test_buffers_t *bufs)
{
    amark_buffer_init(&bufs->markdown);
    amark_buffer_init(&bufs->again);
    amark_buffer_init(&bufs->original);
    amark_buffer_init(&bufs->reparsed);
}

/* 作業用のバッファを解放する */
static void test_buffers_deinit(test_buffers_t *bufs)
{
    amark_buffer_deinit(&bufs->markdown);
    amark_buffer_deinit(&bufs->again);
    amark_buffer_deinit(&bufs->original);
    amark_buffer_deinit(&bufs->reparsed);
}

/*
 * 1 つの例を variant の方言とレンダラで往復させ、check の比較が一致したかを *matched に書く。一致しなければ詳細を
 * 報告する。解析・描画の失敗はその例を報告してエラーを返す
 */
static amark_error_t test_run_example(const char *set_name, const test_variant_t *variant, test_check_t check,
                                      test_tamper_fn_t tamper, const test_spec_examples_item_t *example,
                                      test_buffers_t *bufs, bool *matched)
{
    amark_node_t *doc = NULL;
    amark_node_t *reparsed = NULL;
    amark_error_t err;

    err = amark_parser_parse(variant->dialect, example->markdown, example->markdown_len, NULL, &doc);
    if (err == AMARK_OK)
    {
        err = test_markdown(variant, doc, &bufs->markdown);
    }
    if ((err == AMARK_OK) && (tamper != NULL))
    {
        tamper(example->number, &bufs->markdown);
    }
    if (err == AMARK_OK)
    {
        /* 空の出力では data が NULL のことがあるため、空の文字列を渡す */
        err = amark_parser_parse(variant->dialect, (bufs->markdown.len > 0) ? bufs->markdown.data : "",
                                 bufs->markdown.len, NULL, &reparsed);
    }

    if ((err == AMARK_OK) && (check == TEST_CHECK_ROUNDTRIP))
    {
        err = test_html(variant, doc, &bufs->original);
        if (err == AMARK_OK)
        {
            err = test_html(variant, reparsed, &bufs->reparsed);
        }
        if (err == AMARK_OK)
        {
            *matched = test_buffer_equals(&bufs->original, &bufs->reparsed);
            if (!*matched)
            {
                test_print_failure(set_name, "round trip changed the HTML", example, variant->info, &bufs->markdown,
                                   "HTML of the original tree", &bufs->original, "HTML of the reparsed tree",
                                   &bufs->reparsed);
            }
        }
    }
    else if (err == AMARK_OK)
    {
        err = test_markdown(variant, reparsed, &bufs->again);
        if (err == AMARK_OK)
        {
            *matched = test_buffer_equals(&bufs->markdown, &bufs->again);
            if (!*matched)
            {
                test_print_failure(set_name, "rendering the reparsed tree is not idempotent", example, variant->info,
                                   &bufs->markdown, "first rendering", &bufs->markdown, "second rendering",
                                   &bufs->again);
            }
        }
    }

    amark_node_destroy(doc);
    amark_node_destroy(reparsed);

    if (err != AMARK_OK)
    {
        printf("[%s] example %d (%s) [%s]: %s\n", set_name, example->number, example->section, variant->info,
               amark_error_string(err));
        test_print_block("input", example->markdown, example->markdown_len);
    }

    return err;
}

/*
 * examples（count 個）を、例ごとの方言と opts の設定のレンダラで check の比較にかけ、結果を *result に書く。
 * 方言の生成、解析・描画の失敗は報告してエラーを返す
 */
static amark_error_t test_run_batch(const char *set_name, const amark_markdown_options_t *opts, test_check_t check,
                                    test_tamper_fn_t tamper, const test_spec_examples_item_t *examples, size_t count,
                                    test_batch_result_t *result)
{
    test_variants_t variants;
    test_buffers_t bufs;
    size_t i;
    amark_error_t err = AMARK_OK;

    memset(result, 0, sizeof(*result));
    memset(&variants, 0, sizeof(variants));
    if (!test_variants_build(&variants, examples, count, opts))
    {
        test_variants_release(&variants);
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    test_buffers_init(&bufs);

    for (i = 0; (err == AMARK_OK) && (i < count); i++)
    {
        const test_variant_t *variant = test_variants_find(&variants, examples[i].info);
        bool matched = false;

        err = test_run_example(set_name, variant, check, tamper, &examples[i], &bufs, &matched);
        if (err == AMARK_OK)
        {
            result->checked++;
            if (!matched)
            {
                result->failed++;
            }
        }
    }

    test_buffers_deinit(&bufs);
    test_variants_release(&variants);

    printf("[%s] %s: %lu checked, %lu failed\n", set_name,
           (check == TEST_CHECK_ROUNDTRIP) ? "round trip" : "idempotency", (unsigned long)result->checked,
           (unsigned long)result->failed);

    return err;
}

/* ---- 設定の 4 組（markdown_roundtrip_test.c と同じ） ---- */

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

/* ---- 乱択入力 ---- */

/* 乱択入力の 1 つの入力に並べる字句の最大数 */
#define TEST_RANDOM_MAX_TOKENS 24u

/* 乱択入力の字句の最大バイト数 */
#define TEST_RANDOM_MAX_TOKEN_LEN 16u

/* 乱択入力の 1 つの入力のバイト数（字句の最大バイト数 × 最大数 + 終端） */
#define TEST_RANDOM_INPUT_SIZE ((TEST_RANDOM_MAX_TOKEN_LEN * TEST_RANDOM_MAX_TOKENS) + 1u)

/* 乱択入力の字句の集合と生成の条件 */
typedef struct test_random_alphabet
{
    const char *name; /* 報告に出す名前 */
    const char *const *tokens; /* 字句（それぞれ 1〜TEST_RANDOM_MAX_TOKEN_LEN バイト。`@` と `&` を含まない） */
    size_t token_count; /* tokens の数 */
    size_t max_tokens;  /* 1 つの入力に並べる字句の最大数（1〜TEST_RANDOM_MAX_TOKENS） */
    size_t count;       /* 生成する入力の数 */
    uint32_t seed;      /* 線形合同法の種 */
} test_random_alphabet_t;

/*
 * 表の行・区切り行の断片（`|`、`-`、`:`、`\|`、行頭の `|`）と、セルの中のインラインの記法（`~~`、強調、コード、
 * リンク、URL）、ブロックの開始（リスト、引用）を混ぜた入力。区切り行に見える段落の行、`\|` を含むセル、セルの数の
 * 合わない行、表の後に続く段落・リストを作る
 */
static const char *const test_random_table_tokens[] = {
    "|",   "|",   "| a ", "| b ",    "\n",  "\n",   "\n|", "\n| - |", "-",     "--",    ":",  ":-",
    "-:",  "|-|", "\\|",  "\\",      " ",   "a",    "b",   "~~",      "~",     "*",     "_",  "`",
    "`|`", "[",   "](u)", "www.a.b", ":-:", "\n\n", "- ",  "> ",      "http:", "//a.b", "\t", "|\n|:-|-:|",
};

/*
 * 取り消し線（`~~` の開閉と長さの違う `~` の並び）を強調・リンク・コード・生 HTML の `<del>` と混ぜた入力。区切りの
 * 隣り合わせ、取り消し線の入れ子、左右の判定を変える句読点・空白・改行、`<del>` で書かれる形（空白で始まる内容など）
 * を作る（区切り文字は重複させて多めに選ぶ）
 */
static const char *const test_random_strikethrough_tokens[] = {
    "~~", "~~", "~~", "~", "~~~", "*",    "*", "_",   "**", "__",  "a",    "b",     " ",      "\n",      ".",
    "(",  ")",  "!",  "[", "]",   "](u)", "`", "`c`", "\\", "\\~", "  \n", "<del>", "</del>", "www.a.b", "x",
};

/*
 * タスクのマーカー（`[ ]`、`[x]`、`[X]`、タブとの組み合わせ）を、リスト項目・引用・入れ子のリストの開始と、マーカーに
 * 似たリンクのテキスト・参照と混ぜた入力。マーカーの後の空白のない項目、空の項目、段落の先頭のマーカー風の
 * テキスト、loose なリストを作る
 */
static const char *const test_random_task_tokens[] = {
    "- ",   "- ",   "* ", "1. ", "2) ",     "  - ", "> ",  "[ ]",   "[x]",  "[X]", "[ ] ",
    "[x] ", "[\t]", " ",  "a",   "b",       "\n",   "\n",  "\n\n",  "  ",   "[",   "]",
    "](u)", "~~",   "*",  "|",   "www.a.b", "`",    "\\[", "[ ]:u", "    ",
};

/*
 * URL（`www.`、`http://`、`https://`、`ftp://`、大文字のスキーム）の断片を、ドメインの区切り・パス・括弧・末尾の
 * 句読点・`_`・`<`、強調・リンク・コード・表の `|`・`~~` と混ぜた入力。URL 風のテキストの境界（`www`、`http:` の
 * 途切れ、`xwww.`）、リンクのテキストの中の URL、折り返しで行頭に来る URL を作る（`@` は含めない）
 */
static const char *const test_random_url_tokens[] = {
    "www.", "www.", "http://", "https://", "ftp://", "HTTP://", "w", "ww", "http", "http:", ":",  "/",
    "//",   ".",    "a",       "b.c",      "x",      "_",       "-", "(",  ")",    "?",     "!",  ",",
    "*",    "~~",   "[",       "](u)",     "<",      ">",       "`", "|",  " ",    "\n",    "\\", "a.b/c",
};

/* 表・取り消し線・タスクのマーカー・URL のすべてを、ブロック構文と混ぜた入力 */
static const char *const test_random_mixed_tokens[] = {
    "| a |",  "\n| - |", "|",  "\\|",  ":-", "\n", "\n",    "\n\n",   "- [ ] ", "- [x] ", "[ ]",     "- ",
    "> ",     "# ",      "~~", "~",    "*",  "_",  "**",    "a",      "b",      " ",      "www.a.b", "http://a.b",
    "https:", "//",      "[",  "](u)", "`",  "\\", "<del>", "</del>", "    ",   "\n---",  "\n===",   "```",
};

/* 乱択入力の字句の集合（種は固定で、実行ごとに同じ入力を作る） */
static const test_random_alphabet_t test_random_alphabets[] = {
    {"table", test_random_table_tokens, TEST_COUNT_OF(test_random_table_tokens), 20u, 10000u, 20261211u},
    {"strikethrough", test_random_strikethrough_tokens, TEST_COUNT_OF(test_random_strikethrough_tokens), 14u, 10000u,
     20261212u},
    {"task list", test_random_task_tokens, TEST_COUNT_OF(test_random_task_tokens), 16u, 10000u, 20261213u},
    {"url", test_random_url_tokens, TEST_COUNT_OF(test_random_url_tokens), 20u, 10000u, 20261214u},
    {"mixed", test_random_mixed_tokens, TEST_COUNT_OF(test_random_mixed_tokens), 24u, 10000u, 20261215u},
};

/* 線形合同法（係数は Numerical Recipes のもの）で次の値を作り、周期の短い下位ビットを捨てて返す */
static uint32_t test_random_next(uint32_t *state)
{
    *state = (*state * 1664525u) + 1013904223u;

    return *state >> 8;
}

/* alphabet の字句を 1〜max_tokens 個並べた入力を out（TEST_RANDOM_INPUT_SIZE バイト）に作り、長さを返す */
static size_t test_random_input(const test_random_alphabet_t *alphabet, uint32_t *state, char *out)
{
    size_t tokens = 1u + (size_t)(test_random_next(state) % alphabet->max_tokens);
    size_t len = 0;
    size_t i;

    for (i = 0; i < tokens; i++)
    {
        const char *token = alphabet->tokens[test_random_next(state) % alphabet->token_count];
        size_t token_len = strlen(token);

        memcpy(out + len, token, token_len);
        len += token_len;
    }
    out[len] = '\0';

    return len;
}

/*
 * alphabet の字句の数・長さと最大数が入力の大きさ（TEST_RANDOM_INPUT_SIZE）に収まり、字句にメールアドレス風の
 * テキストを生む文字（`@` と、文字参照で `@` を書ける `&`）がないか
 */
static bool test_random_alphabet_valid(const test_random_alphabet_t *alphabet)
{
    size_t i;

    if ((alphabet->token_count == 0) || (alphabet->max_tokens == 0) || (alphabet->max_tokens > TEST_RANDOM_MAX_TOKENS))
    {
        return false;
    }

    for (i = 0; i < alphabet->token_count; i++)
    {
        size_t len = strlen(alphabet->tokens[i]);

        if ((len == 0) || (len > TEST_RANDOM_MAX_TOKEN_LEN) || (strchr(alphabet->tokens[i], '@') != NULL) ||
            (strchr(alphabet->tokens[i], '&') != NULL))
        {
            return false;
        }
    }

    return true;
}

/*
 * alphabet から作った入力を、全規則の GFM 方言と opts の設定のレンダラで check の比較にかけ、結果を *result に
 * 書く。失敗した入力は番号（何番目の入力か）・字句の集合の名前と種・入力・出力した Markdown・比較した 2 つの出力を
 * 報告する。生成・解析・描画の失敗はエラーを返す
 */
static amark_error_t test_run_random(const char *set_name, const amark_markdown_options_t *opts, test_check_t check,
                                     const test_random_alphabet_t *alphabet, test_batch_result_t *result)
{
    char input[TEST_RANDOM_INPUT_SIZE];
    char section[64];
    char no_info[] = "";
    test_spec_examples_item_t item;
    test_variant_t variant;
    test_buffers_t bufs;
    uint32_t state = alphabet->seed;
    size_t i;
    amark_error_t err = AMARK_OK;

    memset(result, 0, sizeof(*result));
    if (!test_random_alphabet_valid(alphabet))
    {
        printf("[%s] random %s: invalid alphabet\n", set_name, alphabet->name);
        return AMARK_ERROR_INVALID_ARGUMENT;
    }
    if (!test_variant_full_gfm(&variant, opts))
    {
        test_variant_release(&variant);
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    memset(&item, 0, sizeof(item));
    (void)snprintf(section, sizeof(section), "random %s, seed %lu", alphabet->name, (unsigned long)alphabet->seed);
    item.section = section;
    item.info = no_info;
    item.markdown = input;
    test_buffers_init(&bufs);

    for (i = 0; (err == AMARK_OK) && (i < alphabet->count); i++)
    {
        bool matched = false;

        item.number = (int)(i + 1u);
        item.markdown_len = test_random_input(alphabet, &state, input);
        err = test_run_example(set_name, &variant, check, NULL, &item, &bufs, &matched);
        if (err == AMARK_OK)
        {
            result->checked++;
            if (!matched)
            {
                result->failed++;
            }
        }
    }

    test_buffers_deinit(&bufs);
    test_variant_release(&variant);

    printf("[%s] random %s %s: %lu checked, %lu failed\n", set_name, alphabet->name,
           (check == TEST_CHECK_ROUNDTRIP) ? "round trip" : "idempotency", (unsigned long)result->checked,
           (unsigned long)result->failed);

    return err;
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
    NAOS_NOTE("spec: %s", AMARK_GFM_SPEC_PATH);
    NAOS_REQUIRE_INT_EQ(0, test_spec_examples_load(AMARK_GFM_SPEC_PATH, &test_fixture.examples, &test_fixture.count));
}

NAOS_TEARDOWN(release_examples)
{
    /* 全例の処理と方言・レンダラの破棄の後に生存ブロックを残さない */
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
    test_allocator_uninstall();
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_allocator_set(NULL));

    test_spec_examples_free(test_fixture.examples, test_fixture.count);
    memset(&test_fixture, 0, sizeof(test_fixture));
}

/* 全例を opts で check の比較にかけ、失敗が 0 件で全例が比べられたことを確かめる */
static void test_check_all(const char *set_name, const amark_markdown_options_t *opts, test_check_t check)
{
    test_batch_result_t result;
    amark_error_t err;

    err = test_run_batch(set_name, opts, check, NULL, test_fixture.examples, test_fixture.count, &result);
    NAOS_NOTE("failed examples are reported above");
    NAOS_CHECK_INT_EQ(AMARK_OK, err);
    NAOS_CHECK_UINT_EQ(TEST_SPEC_EXAMPLE_COUNT, test_fixture.count);
    NAOS_CHECK_UINT_EQ(test_fixture.count, result.checked);
    NAOS_CHECK_UINT_EQ(0u, result.failed);
}

/* 抽出した例の数が固定した版の例の数と一致する */
NAOS_TEST(example_count)
{
    NAOS_CHECK_UINT_EQ(TEST_SPEC_EXAMPLE_COUNT, test_fixture.count);
}

/* 要件 9.9: 既定の設定での往復 */
NAOS_TEST(roundtrip_default)
{
    amark_markdown_options_t opts;

    test_options_default(&opts);
    test_check_all("default", &opts, TEST_CHECK_ROUNDTRIP);
}

/* 要件 9.9: 既定の設定での冪等性 */
NAOS_TEST(idempotent_default)
{
    amark_markdown_options_t opts;

    test_options_default(&opts);
    test_check_all("default", &opts, TEST_CHECK_IDEMPOTENT);
}

/* 要件 9.9: 別記法 A での往復 */
NAOS_TEST(roundtrip_notation_a)
{
    amark_markdown_options_t opts;

    test_options_notation_a(&opts);
    test_check_all("notation_a", &opts, TEST_CHECK_ROUNDTRIP);
}

/* 要件 9.9: 別記法 A での冪等性 */
NAOS_TEST(idempotent_notation_a)
{
    amark_markdown_options_t opts;

    test_options_notation_a(&opts);
    test_check_all("notation_a", &opts, TEST_CHECK_IDEMPOTENT);
}

/* 要件 9.9: 別記法 B での往復 */
NAOS_TEST(roundtrip_notation_b)
{
    amark_markdown_options_t opts;

    test_options_notation_b(&opts);
    test_check_all("notation_b", &opts, TEST_CHECK_ROUNDTRIP);
}

/* 要件 9.9: 別記法 B での冪等性 */
NAOS_TEST(idempotent_notation_b)
{
    amark_markdown_options_t opts;

    test_options_notation_b(&opts);
    test_check_all("notation_b", &opts, TEST_CHECK_IDEMPOTENT);
}

/* 要件 9.9: 折り返し幅 20 での往復（soft break を空白として HTML を比べる） */
NAOS_TEST(roundtrip_wrap_20)
{
    amark_markdown_options_t opts;

    test_options_wrap(&opts);
    test_check_all("wrap_20", &opts, TEST_CHECK_ROUNDTRIP);
}

/* 要件 9.9: 折り返し幅 20 での冪等性 */
NAOS_TEST(idempotent_wrap_20)
{
    amark_markdown_options_t opts;

    test_options_wrap(&opts);
    test_check_all("wrap_20", &opts, TEST_CHECK_IDEMPOTENT);
}

/* 全ての字句の集合の乱択入力を opts で check の比較にかけ、失敗が 0 件で全入力が比べられたことを確かめる */
static void test_check_random(const char *set_name, const amark_markdown_options_t *opts, test_check_t check)
{
    size_t i;

    for (i = 0; i < TEST_COUNT_OF(test_random_alphabets); i++)
    {
        const test_random_alphabet_t *alphabet = &test_random_alphabets[i];
        test_batch_result_t result;

        NAOS_CHECK_INT_EQ(AMARK_OK, test_run_random(set_name, opts, check, alphabet, &result));
        NAOS_CHECK_UINT_EQ(alphabet->count, result.checked);
        NAOS_CHECK_UINT_EQ(0u, result.failed);
    }
    NAOS_NOTE("failed inputs are reported above");
}

/* 要件 9.9: 既定の設定での乱択入力の往復 */
NAOS_TEST(random_roundtrip_default)
{
    amark_markdown_options_t opts;

    test_options_default(&opts);
    test_check_random("default", &opts, TEST_CHECK_ROUNDTRIP);
}

/* 要件 9.9: 既定の設定での乱択入力の冪等性 */
NAOS_TEST(random_idempotent_default)
{
    amark_markdown_options_t opts;

    test_options_default(&opts);
    test_check_random("default", &opts, TEST_CHECK_IDEMPOTENT);
}

/* 要件 9.9: 別記法 A での乱択入力の往復 */
NAOS_TEST(random_roundtrip_notation_a)
{
    amark_markdown_options_t opts;

    test_options_notation_a(&opts);
    test_check_random("notation_a", &opts, TEST_CHECK_ROUNDTRIP);
}

/* 要件 9.9: 別記法 A での乱択入力の冪等性 */
NAOS_TEST(random_idempotent_notation_a)
{
    amark_markdown_options_t opts;

    test_options_notation_a(&opts);
    test_check_random("notation_a", &opts, TEST_CHECK_IDEMPOTENT);
}

/* 要件 9.9: 別記法 B での乱択入力の往復 */
NAOS_TEST(random_roundtrip_notation_b)
{
    amark_markdown_options_t opts;

    test_options_notation_b(&opts);
    test_check_random("notation_b", &opts, TEST_CHECK_ROUNDTRIP);
}

/* 要件 9.9: 別記法 B での乱択入力の冪等性 */
NAOS_TEST(random_idempotent_notation_b)
{
    amark_markdown_options_t opts;

    test_options_notation_b(&opts);
    test_check_random("notation_b", &opts, TEST_CHECK_IDEMPOTENT);
}

/* 要件 9.9: 折り返し幅 20 での乱択入力の往復（soft break を空白として HTML を比べる） */
NAOS_TEST(random_roundtrip_wrap_20)
{
    amark_markdown_options_t opts;

    test_options_wrap(&opts);
    test_check_random("wrap_20", &opts, TEST_CHECK_ROUNDTRIP);
}

/* 要件 9.9: 折り返し幅 20 での乱択入力の冪等性 */
NAOS_TEST(random_idempotent_wrap_20)
{
    amark_markdown_options_t opts;

    test_options_wrap(&opts);
    test_check_random("wrap_20", &opts, TEST_CHECK_IDEMPOTENT);
}

/* ---- 固定の回帰入力 ---- */

/*
 * 乱択入力とその近傍で見つかった、往復か冪等性が崩れた形（全規則の GFM 方言で 4 組の設定にかける）:
 * - タスクのマーカーの直後の line break（空白 2 つの形式の `[ ]   ` と改行がマーカーに読み進められた）
 * - 内容の最初が line break の取り消し線（`<del>` の行がタグだけになり、空白 2 つの形式で HTML block になった）
 * - `<del>` の後の line break（再パースで HTML inline の後になり、1 回目と 2 回目で形式が変わりうる）
 * - code・link の開きの後の soft break に続く `:`・`|`（折り返し候補にすると 2 回目でエスケープが変わった）
 */
static const char *const test_regression_inputs[] = {
    "- [ ] \\\n| - |",
    "- [x] \\\nb\n- [ ] \\\n\\\nc",
    "~~\\\nb~~",
    "a~~\\\nb~~",
    "|-|//a.b-~_:~~\\\n| - |`|`~~\n| - |:-[",
    "bwww.a.b~~www.a.b*\\~\\~~  \n~](u))_</del>",
    "`|`\n:",
    "`|`\n|-|",
    "[\n| - |](u)",
    "*a*\n:-",
};

/* 全ての回帰入力を 4 組の設定で check の比較にかけ、失敗が 0 件であることを確かめる */
static void test_check_regressions(test_check_t check)
{
    static void (*const setters[])(amark_markdown_options_t *) = {test_options_default, test_options_notation_a,
                                                                  test_options_notation_b, test_options_wrap};
    static const char *const names[] = {"default", "notation_a", "notation_b", "wrap_20"};
    char section[] = "regression";
    char no_info[] = "";
    char input[TEST_RANDOM_INPUT_SIZE];
    size_t failed = 0;
    size_t s;
    size_t i;

    for (s = 0; s < TEST_COUNT_OF(setters); s++)
    {
        amark_markdown_options_t opts;
        test_variant_t variant;
        test_buffers_t bufs;

        setters[s](&opts);
        if (!test_variant_full_gfm(&variant, &opts))
        {
            test_variant_release(&variant);
            NAOS_CHECK_TRUE(false);
            return;
        }
        test_buffers_init(&bufs);

        for (i = 0; i < TEST_COUNT_OF(test_regression_inputs); i++)
        {
            test_spec_examples_item_t item;
            bool matched = false;

            memset(&item, 0, sizeof(item));
            item.number = (int)(i + 1u);
            item.section = section;
            item.info = no_info;
            item.markdown_len = strlen(test_regression_inputs[i]);
            NAOS_REQUIRE_TRUE(item.markdown_len < sizeof(input));
            memcpy(input, test_regression_inputs[i], item.markdown_len + 1u);
            item.markdown = input;
            NAOS_CHECK_INT_EQ(AMARK_OK, test_run_example(names[s], &variant, check, NULL, &item, &bufs, &matched));
            if (!matched)
            {
                failed++;
            }
        }

        test_buffers_deinit(&bufs);
        test_variant_release(&variant);
    }

    NAOS_NOTE("failed inputs are reported above");
    NAOS_CHECK_UINT_EQ(0u, failed);
}

/* 要件 9.9: 回帰入力の往復（4 組の設定） */
NAOS_TEST(regression_roundtrip)
{
    test_check_regressions(TEST_CHECK_ROUNDTRIP);
}

/* 要件 9.9: 回帰入力の冪等性（4 組の設定） */
NAOS_TEST(regression_idempotent)
{
    test_check_regressions(TEST_CHECK_IDEMPOTENT);
}

/* ---- 報告の仕組みの自己検査 ---- */

/* 自己検査で壊す例の番号（例 1 は字下げのコードブロックで、空の Markdown から解析し直すと HTML が変わる） */
#define TEST_TAMPERED_EXAMPLE 1

/* TEST_TAMPERED_EXAMPLE の Markdown だけを空にする */
static void test_tamper_empty(int number, amark_buffer_t *markdown)
{
    if (number == TEST_TAMPERED_EXAMPLE)
    {
        amark_buffer_clear(markdown);
    }
}

/* 往復で HTML が変わる例があれば、その件数を数えて報告する（下の報告は意図した失敗） */
NAOS_TEST(self_check_reports_failures)
{
    amark_markdown_options_t opts;
    test_batch_result_t result;

    test_options_default(&opts);
    printf("\n[self check] the following failure is intentional\n");
    NAOS_CHECK_INT_EQ(AMARK_OK, test_run_batch("self_check", &opts, TEST_CHECK_ROUNDTRIP, test_tamper_empty,
                                               test_fixture.examples, test_fixture.count, &result));
    NAOS_CHECK_UINT_EQ(1u, result.failed);
    NAOS_CHECK_UINT_EQ(test_fixture.count, result.checked);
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
    NAOS_ADD_TEST(random_roundtrip_default),
    NAOS_ADD_TEST(random_idempotent_default),
    NAOS_ADD_TEST(random_roundtrip_notation_a),
    NAOS_ADD_TEST(random_idempotent_notation_a),
    NAOS_ADD_TEST(random_roundtrip_notation_b),
    NAOS_ADD_TEST(random_idempotent_notation_b),
    NAOS_ADD_TEST(random_roundtrip_wrap_20),
    NAOS_ADD_TEST(random_idempotent_wrap_20),
    NAOS_ADD_TEST(regression_roundtrip),
    NAOS_ADD_TEST(regression_idempotent),
    NAOS_ADD_TEST(self_check_reports_failures)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(roundtrip)
)
/* clang-format on */
