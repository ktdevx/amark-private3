/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * CommonMark の spec.txt から例を取り出すテスト補助（commonmark の設計の SpecExamples）。
 *
 * 書式（行は LF で区切る。行の比較は行の内容全体の一致で行う）:
 * - 32 個の ` に " example" が続き、その後に空白と語が 0 個以上続く行で例を始める（" example" の直後が
 *   空白でも行末でもない行は開始行ではない）。" example" より後ろの前後の空白を除いた残り（語の並び）を
 *   例の種類 info とする（GFM の仕様の "example table" など。語がなければ空文字列）
 * - 例の中の "." だけの行で、それより前を入力（Markdown）、後ろを期待 HTML に分ける
 * - 32 個の ` だけの行で例を終える
 * - 例の外の、1 個以上の # に空白が続く行で節名を更新する（節名は # と空白を除き、前後の空白を
 *   取り除いた残り）。例の中の # の行は節名にしない
 * - 入力と期待 HTML の中の → （U+2192、UTF-8 で E2 86 92）をタブ（0x09）に戻す
 * 例の番号は出現順に 1 から振る。
 *
 * ライブラリのアロケータの計測に混ざらないよう、メモリは C の標準ライブラリの malloc 系で確保する。
 * 返した例の配列は test_spec_examples_free で解放する。
 */
#ifndef TEST_SPEC_EXAMPLES_H
#define TEST_SPEC_EXAMPLES_H

#include <amark/export.h>

#include <stddef.h>

AMARK_BEGIN_DECLS

/* 1 つの例。文字列はすべて NUL 終端（長さのある 2 つは NUL を含んでもよいので長さも持つ） */
typedef struct test_spec_example
{
    int number;     /* 1 から */
    char *section;  /* 直前の見出し（見出しがなければ空文字列） */
    char *markdown; /* '→' をタブへ戻したもの */
    size_t markdown_len;
    char *html; /* '→' をタブへ戻したもの */
    size_t html_len;
    char *info; /* 開始行の " example" に続く語の並び（前後の空白を除く。語がなければ空文字列） */
} test_spec_examples_item_t;

/*
 * spec.txt の内容 data（len バイト）から例を取り出し、例の配列を *examples に、件数を *count に書く。
 * 成功で 0 を返す。引数が NULL（len > 0 で data が NULL を含む）、書式の誤り（例の中で区切りの "."
 * がないまま終了行が来る、終了行のない例、区切りの後の 2 つ目の "."、例の中の開始行）、確保の失敗では -1 を返し、
 * *examples と *count を変更しない。例が 1 つもなければ *examples を NULL、*count を 0 にして 0 を返す
 */
int test_spec_examples_parse(const char *data, size_t len, test_spec_examples_item_t **examples, size_t *count);

/*
 * path のファイルを読み、test_spec_examples_parse と同じく例を取り出す。読み込みの失敗も -1 を返し、
 * 出力先を変更しない。ファイルはバイナリとして読む（改行を変換しない）
 */
int test_spec_examples_load(const char *path, test_spec_examples_item_t **examples, size_t *count);

/* test_spec_examples_parse / test_spec_examples_load が返した配列を解放する。NULL なら何もしない */
void test_spec_examples_free(test_spec_examples_item_t *examples, size_t count);

AMARK_END_DECLS

#endif /* TEST_SPEC_EXAMPLES_H */
