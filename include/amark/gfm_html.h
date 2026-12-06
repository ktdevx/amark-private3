/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * GFM から HTML への簡易変換: 全規則の GFM 方言（amark/gfm.h）で解析し、GFM の規則の HTML 出力
 * （amark/syntax_html.h）を登録した HTML レンダラ（amark/html.h）で HTML にした結果を出力先の末尾に追記する。
 * 結果は、利用者が同じ手順（amark_gfm_dialect_create、amark_parser_parse、amark_html_renderer_create、
 * amark_syntax_html_register、amark_html_renderer_render）を書いた場合と同一である。
 *
 * 安全性の既定値: HTML の出力設定を省略する（html_opts が NULL）と HTML レンダラの既定値を使い、生 HTML
 * （HTML block / inline）を出力せず（"<!-- raw HTML omitted -->" に置き換える）、危険な URL の href / src を
 * 空にする。生 HTML を許可した場合も、tagfilter の対象のタグの "<" は "&lt;" にする。
 *
 * 繰り返し変換: 簡易変換は呼び出しごとに方言とレンダラを生成して破棄する。繰り返し変換する場合は、
 * amark_gfm_dialect_create で作った方言と amark_syntax_html_register で登録したレンダラを保持して再利用する
 * こと。
 *
 * 寿命: 簡易変換は内部で作った文書・レンダラ・方言をすべて呼び出しの中で破棄する（文書とレンダラを方言より
 * 先に破棄する）。利用者が方言を保持する場合は、amark/gfm.h の寿命の義務に従う。
 *
 * 種別名の一意性の前提: 内部の方言は GFM の規則だけから作るため、種別名は衝突しない。
 *
 * エラー: 失敗は foundation の共通エラーコード（amark/error.h）で返す。
 *
 * 並行利用: 本モジュールは可変のグローバル状態を持たない。異なる出力先に対してであれば、複数のスレッドから
 * 同時に呼んでよい。
 */
#ifndef AMARK_GFM_HTML_H
#define AMARK_GFM_HTML_H

#include <amark/buffer.h>
#include <amark/error.h>
#include <amark/export.h>
#include <amark/gfm.h>
#include <amark/html.h>
#include <amark/parser.h>
#include <amark/syntax_html.h>

#include <stddef.h>

AMARK_BEGIN_DECLS

/*
 * 入力 data（len バイト）を全規則の GFM 方言で解析し、html_opts の設定と GFM の HTML 出力で変換した結果を out の
 * 既存の内容の後ろに追記する。parse_opts が NULL なら解析オプションの既定値、html_opts が NULL なら HTML の
 * 既定値（生 HTML と危険な URL を出力しない）を使う。out が NULL、len > 0 で data が NULL、または html_opts の
 * 値が不正なら AMARK_ERROR_INVALID_ARGUMENT を返し何も変更しない。途中で失敗すれば確保したものをすべて
 * 解放し、out を呼び出し前の内容（len と data[0..len]）に戻してそのエラーを返す（容量の増加は残ってよい）
 */
AMARK_API amark_error_t amark_gfm_convert_to_html(const char *data, size_t len,
                                                  const amark_parser_options_t *parse_opts,
                                                  const amark_html_options_t *html_opts, amark_buffer_t *out);

AMARK_END_DECLS

#endif /* AMARK_GFM_HTML_H */
