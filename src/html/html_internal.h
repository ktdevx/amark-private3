/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * HTML レンダラの非公開の共有定義。レンダラとコンテキストの構造体と、html の .c が互いに呼ぶ内部関数を
 * 宣言する。宣言に AMARK_API を付けず、動的ライブラリから export しない。公開ヘッダから include しない。
 *
 * 依存の向き: html_standard.c は html_context.c に依存しない。html_renderer.c と html_context.c は
 * html_standard.c を呼ぶ。
 */
#ifndef AMARK_HTML_HTML_INTERNAL_H
#define AMARK_HTML_HTML_INTERNAL_H

#include <amark/buffer.h>
#include <amark/error.h>
#include <amark/html.h>
#include <amark/slice.h>

#include "tree/node_walk.h"

#include <stdbool.h>
#include <stddef.h>

/* レンダラ: 設定の複製とフック表 */
struct amark_html_renderer
{
    amark_html_options_t opts;
    amark_node_walk_table_t hooks;
};

/* 1 回の描画のコンテキスト（スタック上に置き、描画の間だけ有効） */
struct amark_html_context
{
    const amark_html_options_t *opts;
    amark_buffer_t *out;
    size_t start;            /* 描画開始時の out->len（行頭保証と巻き戻しの基準） */
    amark_node_walk_t *walk; /* 現在のノード・イベント・子の省略 */
};

/* 設定の softbreak が定義済みの 3 値のいずれかなら真（html_renderer.c） */
bool amark_html_options_valid(const amark_html_options_t *opts);

/*
 * ctx->walk の現在の (ノード, イベント) について組み込みの出力を行う（html_standard.c）。拡張種別には
 * 何も出さず AMARK_OK を返す。失敗は戻り値で返し、出力の巻き戻しは呼び出し側が行う
 */
amark_error_t amark_html_standard_render(amark_html_context_t *ctx);

/*
 * 行頭保証（cr）: この描画で出力した内容（out の start 以降）が空でなく改行で終わっていなければ改行を
 * 1 つ出力する。描画前からあった内容は見ない（html_standard.c）
 */
amark_error_t amark_html_standard_newline(amark_html_context_t *ctx);

/*
 * 安全性の設定を適用した URL 出力（url(x)）: 危険な URL の出力が許可されておらず url が危険なら何も
 * 出さない（属性値は空）。それ以外は URL として符号化して出力する（html_standard.c）
 */
amark_error_t amark_html_standard_write_url(amark_html_context_t *ctx, amark_slice_t url);

#endif /* AMARK_HTML_HTML_INTERNAL_H */
