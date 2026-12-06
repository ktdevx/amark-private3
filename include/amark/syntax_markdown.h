/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * GFM の規則の Markdown 出力の登録: 方言に入っている GFM の規則（amark/syntax.h）の Markdown 出力と、出力を
 * 解析し直したときに記法として読まれないようにするテキストのエスケープを、Markdown レンダラ
 * （amark/markdown.h）に登録する。規則を方言に加え、レンダラごとに本ヘッダの登録関数を 1 回呼ぶと、方言に
 * 入っている規則の分の出力が揃う。
 *
 * 登録するもの（方言に入っていない拡張の行は登録しない）:
 *   拡張名              登録するもの
 *   table               table、table_row、table_cell のフック、区切り行に見える行のエスケープ
 *   strikethrough       strikethrough のフック、"~" のエスケープ
 *   task_list_item      task_list_marker のフック
 *   extended_autolink   URL の接頭辞（"www." の "."、"http://" などの ":"）のエスケープ
 *   tagfilter           なし
 *   strong_merge        なし
 *
 * 種別名の一意性の前提: 拡張の種別は、方言の中の種別名（amark/syntax_node.h の AMARK_SYNTAX_*_KIND_NAME）で
 * 探す。同じ名前の種別を別の拡張が定義した方言は、GFM の規則と同時には作れない。
 *
 * 寿命: 登録したフックは方言の拡張の種別ハンドルを参照するため、レンダラは方言より先に破棄すること。方言で
 * 解析した文書も方言より先に破棄する（parser-core の規約）。
 *
 * エラー: 失敗は foundation の共通エラーコード（amark/error.h）で返す。
 *
 * 並行利用: 登録は描画中でないレンダラに対して行う。登録が終わったレンダラは、markdown-renderer の規約どおり
 * 複数のスレッドから同時に描画に使える。フックとエスケープの判定は描画ごとの状態と user_data を持たず、木と
 * 文脈だけから出力を決める。
 */
#ifndef AMARK_SYNTAX_MARKDOWN_H
#define AMARK_SYNTAX_MARKDOWN_H

#include <amark/dialect.h>
#include <amark/error.h>
#include <amark/export.h>
#include <amark/markdown.h>

AMARK_BEGIN_DECLS

/*
 * dialect に入っている GFM の規則の Markdown 出力のフックとテキストのエスケープを renderer に登録する。
 * dialect の内容はこの後変わらないこと（凍結済みが望ましい）。既に同じ種別にフックがあれば置き換える。利用者は
 * 登録の後に amark_markdown_renderer_set_hook で個別に上書きできる。renderer または dialect が NULL なら
 * AMARK_ERROR_INVALID_ARGUMENT を返し何も変更しない。確保に失敗すれば AMARK_ERROR_NO_MEMORY を返し、それまでに
 * 登録したものは残る（レンダラは破棄するか、登録し直す）
 */
AMARK_API amark_error_t amark_syntax_markdown_register(amark_markdown_renderer_t *renderer,
                                                       const amark_dialect_t *dialect);

AMARK_END_DECLS

#endif /* AMARK_SYNTAX_MARKDOWN_H */
