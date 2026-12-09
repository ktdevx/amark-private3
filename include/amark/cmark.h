/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * CommonMark 方言プリセット: CommonMark 0.31.2（AMARK_CMARK_SPEC_VERSION）の全構文の規則
 * （amark/syntax.h）を含む方言の生成と、簡易パースを提供する。プリセットは構文のロジックを持たず、
 * 規則の公開の生成関数だけで方言を組み立てる。本ヘッダはレンダラのヘッダ（amark/html.h）に依存しない。
 *
 * プリセットが含む規則（拡張名。amark/syntax.h の AMARK_SYNTAX_<RULE>_NAME）:
 *   ブロック: thematic_break、atx_heading、setext_heading、indented_code、fenced_code、html_block、
 *             link_reference_definition、block_quote、list
 *   インライン: backslash_escape、entity、code_span、emphasis、link、autolink、html_inline、line_break
 *
 * 方言の生成: amark_cmark_dialect_create が返す方言は凍結されていない。最初の amark_parser_create
 * （または amark_dialect_freeze）までは、利用者が自作の拡張を追加し、amark_dialect_set_priority で
 * 優先順位を上書きできる。
 *
 * 部分集合: 規則を選ぶ API（ビットフラグなど）は持たない。部分集合は、生成した方言から規則の拡張名で
 * 取り外して作る（例: amark_dialect_remove_extension(d, amark_slice_from_cstr(AMARK_SYNTAX_HTML_BLOCK_NAME))
 * で生 HTML のブロックを持たない方言）。少数の規則だけの方言は、amark_dialect_create と規則の生成関数で
 * 組み立てる。本ヘッダは拡張名の定数を得られるように amark/syntax.h を include する。
 *
 * 繰り返し解析: 簡易パース（amark_cmark_parse）は呼び出しごとに方言を生成して破棄する。同じ方言で
 * 繰り返し解析する場合は、amark_cmark_dialect_create で作った方言を保持し、amark_parser_parse（または
 * amark_parser_create と amark_parser_feed）で再利用すること。
 *
 * 寿命: CommonMark の規則だけからなる方言で作った文書は標準種別のノードだけからなるため、方言の破棄の後も
 * 有効である（parser-core の規約）。簡易パースが返す文書は呼び出し側の所有であり、方言を保持しなくても
 * 有効である。
 *
 * HTML への簡易変換（amark_cmark_convert_to_html）は amark/cmark_html.h にある。
 *
 * 仕様の版: AMARK_CMARK_SPEC_VERSION はコンパイル時に見たヘッダの版、amark_cmark_spec_version はリンクした
 * ライブラリの版である。動的ライブラリを差し替えると両者が食い違いうるため、実行時に確かめるときは関数を使う。
 * 対象の仕様の版を上げることは解析結果と出力の非互換な変更として扱い、ライブラリのバージョンで知らせる
 * （steering の tech.md「互換性の方針」）。
 *
 * エラー: 失敗は foundation の共通エラーコード（amark/error.h）で返す。必須のポインタ引数が NULL、または
 * len > 0 で data が NULL なら AMARK_ERROR_INVALID_ARGUMENT を返し何も変更しない。途中で失敗したときは
 * 確保したものをすべて解放し、出力先（*dialect、*doc）を変更しない。
 *
 * 並行利用: 本モジュールは可変のグローバル状態を持たない。異なる方言・出力先に対してであれば、複数の
 * スレッドから同時に呼んでよい。
 */
#ifndef AMARK_CMARK_H
#define AMARK_CMARK_H

#include <amark/dialect.h>
#include <amark/error.h>
#include <amark/export.h>
#include <amark/node.h>
#include <amark/parser.h>
#include <amark/syntax.h>

#include <stddef.h>

/* 対象とする CommonMark 仕様の版 */
#define AMARK_CMARK_SPEC_VERSION "0.31.2"

AMARK_BEGIN_DECLS

/* ライブラリをビルドしたときの AMARK_CMARK_SPEC_VERSION を返す。文字列は静的領域にあり、解放不要 */
AMARK_API const char *amark_cmark_spec_version(void);

/*
 * 17 の規則をすべて含む、凍結されていない CommonMark 方言を生成して *dialect に書く。dialect が NULL なら
 * AMARK_ERROR_INVALID_ARGUMENT。途中で失敗すれば作りかけの方言と拡張をすべて解放し、*dialect を変更せず
 * そのエラーを返す
 */
AMARK_API amark_error_t amark_cmark_dialect_create(amark_dialect_t **dialect);

/*
 * 簡易パース。全構文の CommonMark 方言で入力 data（len バイト）を解析し、文書を *doc に書く（所有は
 * 呼び出し側）。opts が NULL なら解析オプションの既定値を使う。結果は amark_cmark_dialect_create の方言で
 * amark_parser_parse を行った結果と同じ木である。doc が NULL、または len > 0 で data が NULL なら
 * AMARK_ERROR_INVALID_ARGUMENT。途中で失敗すれば確保したものをすべて解放し、*doc を変更せずそのエラーを返す
 */
AMARK_API amark_error_t amark_cmark_parse(const char *data, size_t len, const amark_parser_options_t *opts,
                                          amark_node_t **doc);

AMARK_END_DECLS

#endif /* AMARK_CMARK_H */
