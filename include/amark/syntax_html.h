/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * GFM の規則の HTML 出力の登録: 方言に入っている GFM の規則（amark/syntax.h）の HTML 出力を、HTML レンダラ
 * （amark/html.h）のフックとして登録する。規則を方言に加え、レンダラごとに本ヘッダの登録関数を 1 回呼ぶと、
 * 方言に入っている規則の分の出力が揃う。
 *
 * 登録するフック（方言に入っていない拡張の行は登録しない）:
 *   拡張名              フックを登録する種別
 *   table               table、table_row、table_cell
 *   strikethrough       strikethrough
 *   task_list_item      task_list_marker
 *   extended_autolink   なし（標準の link の既定の出力で書く）
 *   tagfilter           標準の HTML_INLINE、HTML_BLOCK
 *   strong_merge        標準の STRONG
 *
 * 種別名の一意性の前提: 拡張の種別は、方言の中の種別名（amark/syntax_node.h の AMARK_SYNTAX_*_KIND_NAME）で
 * 探す。同じ名前の種別を別の拡張が定義した方言は、GFM の規則と同時には作れない。
 *
 * 寿命: 登録したフックは方言の拡張の種別ハンドルを参照するため、レンダラは方言より先に破棄すること。方言で
 * 解析した文書も方言より先に破棄する（parser-core の規約）。
 *
 * エラー: 失敗は foundation の共通エラーコード（amark/error.h）で返す。
 *
 * 並行利用: 登録は描画中でないレンダラに対して行う。登録が終わったレンダラは、html-renderer の規約どおり
 * 複数のスレッドから同時に描画に使える。フックは描画ごとの状態と user_data を持たず、木と文脈だけから出力を
 * 決める。
 */
#ifndef AMARK_SYNTAX_HTML_H
#define AMARK_SYNTAX_HTML_H

#include <amark/dialect.h>
#include <amark/error.h>
#include <amark/export.h>
#include <amark/html.h>

AMARK_BEGIN_DECLS

/*
 * dialect に入っている GFM の規則の HTML 出力のフックを renderer に登録する。dialect の内容はこの後変わらない
 * こと（凍結済みが望ましい）。既に同じ種別にフックがあれば置き換える。利用者は登録の後に
 * amark_html_renderer_set_hook で個別に上書きできる。renderer または dialect が NULL なら
 * AMARK_ERROR_INVALID_ARGUMENT を返し何も変更しない。確保に失敗すれば AMARK_ERROR_NO_MEMORY を返し、それまでに
 * 登録したフックは残る（レンダラは破棄するか、登録し直す）
 */
AMARK_API amark_error_t amark_syntax_html_register(amark_html_renderer_t *renderer, const amark_dialect_t *dialect);

AMARK_END_DECLS

#endif /* AMARK_SYNTAX_HTML_H */
