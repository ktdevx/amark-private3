/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * CommonMark から HTML への簡易変換: 全構文の CommonMark 方言（amark/cmark.h）で解析し、HTML レンダラ
 * （amark/html.h）で HTML にした結果を出力先の末尾に追記する。
 *
 * 安全性の既定値: HTML の出力設定を省略する（html_opts が NULL）と HTML レンダラの既定値を使い、生 HTML
 * （HTML block / inline）を出力せず（"<!-- raw HTML omitted -->" に置き換える）、危険な URL の href / src を
 * 空にする。生 HTML や危険な URL を出力するには、amark_html_options_init で初期化した設定の
 * allow_raw_html / allow_dangerous_urls を明示的に真にして渡す。
 *
 * 繰り返し変換: 簡易変換は呼び出しごとに方言を生成して破棄する。繰り返し変換する場合は、
 * amark_cmark_dialect_create で作った方言を保持して amark_parser_parse で解析し、amark_html_render
 * （またはフックを使う amark_html_renderer_render）で描画すること。
 *
 * エラー: 失敗は foundation の共通エラーコード（amark/error.h）で返す。
 */
#ifndef AMARK_CMARK_HTML_H
#define AMARK_CMARK_HTML_H

#include <amark/buffer.h>
#include <amark/cmark.h>
#include <amark/error.h>
#include <amark/export.h>
#include <amark/html.h>
#include <amark/parser.h>

#include <stddef.h>

AMARK_BEGIN_DECLS

/*
 * 入力 data（len バイト）を全構文の CommonMark 方言で解析し、html_opts の設定で HTML に変換した結果を out の
 * 既存の内容の後ろに追記する。parse_opts が NULL なら解析オプションの既定値、html_opts が NULL なら HTML の
 * 既定値（生 HTML と危険な URL を出力しない）を使う。out が NULL、len > 0 で data が NULL、または html_opts の
 * 値が不正なら AMARK_ERROR_INVALID_ARGUMENT を返し何も変更しない。途中で失敗すれば確保したものをすべて
 * 解放し、out を呼び出し前の内容（len と data[0..len]）に戻してそのエラーを返す（容量の増加は残ってよい）
 */
AMARK_API amark_error_t amark_cmark_convert_to_html(const char *data, size_t len,
                                                    const amark_parser_options_t *parse_opts,
                                                    const amark_html_options_t *html_opts, amark_buffer_t *out);

AMARK_END_DECLS

#endif /* AMARK_CMARK_HTML_H */
