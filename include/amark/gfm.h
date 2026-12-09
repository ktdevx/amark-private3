/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * GFM 方言プリセット: GitHub Flavored Markdown Spec（AMARK_GFM_SPEC_VERSION。基準は cmark-gfm
 * AMARK_GFM_REFERENCE_VERSION の test/spec.txt）の方言を生成する。プリセットは構文のロジックを持たず、
 * 規則の公開の生成関数（amark/syntax.h）だけで方言を組み立てる。本ヘッダはレンダラのヘッダに依存しない。
 *
 * 仕様の版: GFM の 6 規則は AMARK_GFM_SPEC_VERSION に従う。一方、方言の土台になる CommonMark の 17 規則は
 * CommonMark 方言プリセットと同じ AMARK_CMARK_SPEC_VERSION（amark/cmark.h、実行時は amark_cmark_spec_version）
 * に従い、GFM 仕様が土台にする CommonMark 0.29 の規則ではない。GFM 仕様の例はすべてこの組み合わせで通る。
 * マクロはコンパイル時に見たヘッダの版、amark_gfm_spec_version と amark_gfm_reference_version はリンクした
 * ライブラリの版である。対象の版を上げることは解析結果と出力の非互換な変更として扱い、ライブラリの
 * バージョンで知らせる（steering の tech.md「互換性の方針」）。
 *
 * プリセットが含む規則（拡張名。amark/syntax.h の AMARK_SYNTAX_<RULE>_NAME）: CommonMark 方言プリセット
 * （amark/cmark.h）の 17 規則を同じ順に並べ、その後に次の 6 規則をこの順で加える。
 *   table、task_list_item、strikethrough、extended_autolink、tagfilter、strong_merge
 *
 * 方言の生成: amark_gfm_dialect_create が返す方言は凍結されていない。最初の amark_parser_create
 * （または amark_dialect_freeze）までは、利用者が自作の拡張を追加し、amark_dialect_set_priority で優先順位を
 * 上書きできる。部分集合は、生成した方言から規則の拡張名で取り外して作る（例:
 * amark_dialect_remove_extension(d, amark_slice_from_cstr(AMARK_SYNTAX_EXTENDED_AUTOLINK_NAME)) で拡張
 * オートリンクのない GFM）。本ヘッダは拡張名の定数とノードのアクセサを得られるように amark/syntax.h と
 * amark/syntax_node.h を include する。
 *
 * 出力: 拡張のノード、tagfilter、入れ子の strong の出力は、amark/syntax_html.h と amark/syntax_markdown.h の
 * 登録関数でレンダラに登録する。HTML への簡易変換（amark_gfm_convert_to_html）は amark/gfm_html.h にある。
 * 方言を内部で破棄する簡易パースは提供しない（拡張のノード種別は方言が所有するため）。
 *
 * 寿命（利用者の義務）: この方言で解析した文書と、amark_syntax_*_register でフックを登録したレンダラは、
 * 方言より先に破棄すること。文書は拡張のノード種別を含むことがあり、フックは方言の拡張の種別ハンドルを
 * 参照する。
 *
 * 種別名の一意性の前提: 方言の中で種別名は一意である。GFM の規則のノード種別と同じ名前（amark/syntax_node.h
 * の AMARK_SYNTAX_*_KIND_NAME）の種別を定義する自作の拡張は、この方言に追加できない。
 *
 * エラー: 失敗は foundation の共通エラーコード（amark/error.h）で返す。dialect が NULL なら
 * AMARK_ERROR_INVALID_ARGUMENT を返し何も変更しない。途中で失敗したときは確保したものをすべて解放し、
 * *dialect を変更しない。
 *
 * 並行利用: 本モジュールは可変のグローバル状態を持たない。異なる出力先に対してであれば、複数のスレッドから
 * 同時に呼んでよい。
 */
#ifndef AMARK_GFM_H
#define AMARK_GFM_H

#include <amark/dialect.h>
#include <amark/error.h>
#include <amark/export.h>
#include <amark/syntax.h>
#include <amark/syntax_node.h>

/* 対象とする GFM 仕様の版 */
#define AMARK_GFM_SPEC_VERSION "0.29-gfm"

/* 仕様に記述がない挙動の基準にした参照実装（cmark-gfm）の版 */
#define AMARK_GFM_REFERENCE_VERSION "0.29.0.gfm.14"

AMARK_BEGIN_DECLS

/* ライブラリをビルドしたときの AMARK_GFM_SPEC_VERSION を返す。文字列は静的領域にあり、解放不要 */
AMARK_API const char *amark_gfm_spec_version(void);

/* ライブラリをビルドしたときの AMARK_GFM_REFERENCE_VERSION を返す。文字列は静的領域にあり、解放不要 */
AMARK_API const char *amark_gfm_reference_version(void);

/*
 * CommonMark の 17 規則と GFM の 6 規則をすべて含む、凍結されていない GFM 方言を生成して *dialect に書く。
 * dialect が NULL なら AMARK_ERROR_INVALID_ARGUMENT。途中で失敗すれば作りかけの方言と拡張をすべて解放し、
 * *dialect を変更せずそのエラーを返す
 */
AMARK_API amark_error_t amark_gfm_dialect_create(amark_dialect_t **dialect);

AMARK_END_DECLS

#endif /* AMARK_GFM_H */
