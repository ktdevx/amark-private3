/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 構文の規則: CommonMark の各構文を、規則ごとに独立した拡張（parser-core の amark_extension_t）として
 * 生成する。規則はどの方言にも属さない。CommonMark 方言プリセット（amark/cmark.h）も、将来の GFM などの
 * プリセットも、利用者が組み立てる方言も、同じ規則を本ヘッダの生成関数で作って
 * amark_dialect_add_extension で方言に加える。本ヘッダはプリセットのヘッダとレンダラのヘッダに依存しない。
 *
 * 従う仕様: CommonMark 0.31.2。各規則が従う節と拡張名（amark_dialect_remove_extension で方言から取り外す
 * ときの名前。方言の接頭辞を付けない）は次のとおり。
 *
 *   生成関数                                        拡張名                      仕様の節
 *   amark_syntax_thematic_break_create              thematic_break              4.1 Thematic breaks
 *   amark_syntax_atx_heading_create                 atx_heading                 4.2 ATX headings
 *   amark_syntax_setext_heading_create              setext_heading              4.3 Setext headings
 *   amark_syntax_indented_code_create               indented_code               4.4 Indented code blocks
 *   amark_syntax_fenced_code_create                 fenced_code                 4.5 Fenced code blocks
 *   amark_syntax_html_block_create                  html_block                  4.6 HTML blocks
 *   amark_syntax_link_reference_definition_create   link_reference_definition   4.7 Link reference definitions
 *   amark_syntax_block_quote_create                 block_quote                 5.1 Block quotes
 *   amark_syntax_list_create                        list                        5.2 List items、5.3 Lists
 *   amark_syntax_backslash_escape_create            backslash_escape            2.4 Backslash escapes
 *   amark_syntax_entity_create                      entity                      2.5 Entity and numeric character
 *                                                                               references
 *   amark_syntax_code_span_create                   code_span                   6.1 Code spans
 *   amark_syntax_emphasis_create                    emphasis                    6.2 Emphasis and strong emphasis
 *   amark_syntax_link_create                        link                        6.3 Links、6.4 Images
 *   amark_syntax_autolink_create                    autolink                    6.5 Autolinks
 *   amark_syntax_html_inline_create                 html_inline                 6.6 Raw HTML
 *   amark_syntax_line_break_create                  line_break                  6.7 Hard line breaks、
 *                                                                               6.8 Soft line breaks
 *
 * 段落（4.8）、空行（4.9）、テキスト（6.9）は parser-core が扱い、規則を持たない。どの規則も新しいノード
 * 種別を定義せず、node-tree の標準ノード種別だけで木を作る。
 *
 * 規則の間の前提:
 * - 参照リンク・参照画像（link の完全・省略・ショートカットの参照）は、link_reference_definition が定義を
 *   記録しなければ成立しない。link_reference_definition だけを含み link を含まない方言では、定義は段落から
 *   取り除かれるが参照されない
 * - 含まれない規則の記法は、その構文が存在しない場合の残りの規則で解釈する（例: html_block がなければ
 *   <div> の行は段落のテキストになる）
 * - 規則を 1 つずつ方言に加えるとき、同じ拡張名の規則を 2 度加えることはできない（方言の名前の衝突）
 *
 * 優先順位: 各規則は CommonMark の開始判定の順を満たす既定の優先順位を記述子に持つ。方言ごとに
 * amark_dialect_set_priority（構文・段落の内容の処理器の部品名を指定する）で上書きでき、自作の拡張の
 * 構文を規則の間に挟むこともできる。
 *
 * 寿命: 本ヘッダの規則だけからなる方言で作った文書は標準種別のノードだけからなるため、方言の破棄の後も
 * 有効である（parser-core の規約）。
 *
 * エラー: 各生成関数は ext が NULL なら AMARK_ERROR_INVALID_ARGUMENT、確保に失敗すれば
 * AMARK_ERROR_NO_MEMORY を返し、*ext を変更しない。成功すれば、方言に追加されていない拡張を *ext に書く
 * （所有は呼び出し側。amark_dialect_add_extension に成功すれば所有は方言に移る）。
 *
 * 並行利用: 規則の記述子は静的な定数であり、生成関数は可変のグローバル状態を持たない。複数のスレッドから
 * 同時に呼んでよい。
 *
 * 将来の GFM の規則も、同じ命名（amark_syntax_<rule>_create、AMARK_SYNTAX_<RULE>_NAME）で本ヘッダに
 * 追記する。
 */
#ifndef AMARK_SYNTAX_H
#define AMARK_SYNTAX_H

#include <amark/error.h>
#include <amark/export.h>
#include <amark/extension.h>

/* 拡張名（= 方言からの取り外しに使う名前。方言の接頭辞を付けない） */
#define AMARK_SYNTAX_THEMATIC_BREAK_NAME "thematic_break"
#define AMARK_SYNTAX_ATX_HEADING_NAME "atx_heading"
#define AMARK_SYNTAX_SETEXT_HEADING_NAME "setext_heading"
#define AMARK_SYNTAX_INDENTED_CODE_NAME "indented_code"
#define AMARK_SYNTAX_FENCED_CODE_NAME "fenced_code"
#define AMARK_SYNTAX_HTML_BLOCK_NAME "html_block"
#define AMARK_SYNTAX_LINK_REFERENCE_DEFINITION_NAME "link_reference_definition"
#define AMARK_SYNTAX_BLOCK_QUOTE_NAME "block_quote"
#define AMARK_SYNTAX_LIST_NAME "list"
#define AMARK_SYNTAX_BACKSLASH_ESCAPE_NAME "backslash_escape"
#define AMARK_SYNTAX_ENTITY_NAME "entity"
#define AMARK_SYNTAX_CODE_SPAN_NAME "code_span"
#define AMARK_SYNTAX_EMPHASIS_NAME "emphasis"
#define AMARK_SYNTAX_LINK_NAME "link"
#define AMARK_SYNTAX_AUTOLINK_NAME "autolink"
#define AMARK_SYNTAX_HTML_INLINE_NAME "html_inline"
#define AMARK_SYNTAX_LINE_BREAK_NAME "line_break"

AMARK_BEGIN_DECLS

/* ブロックの規則 */

/* 区切り線（4.1） */
AMARK_API amark_error_t amark_syntax_thematic_break_create(amark_extension_t **ext);

/* ATX 見出し（4.2） */
AMARK_API amark_error_t amark_syntax_atx_heading_create(amark_extension_t **ext);

/* Setext 見出し（4.3） */
AMARK_API amark_error_t amark_syntax_setext_heading_create(amark_extension_t **ext);

/* インデントコードブロック（4.4） */
AMARK_API amark_error_t amark_syntax_indented_code_create(amark_extension_t **ext);

/* フェンスコードブロック（4.5） */
AMARK_API amark_error_t amark_syntax_fenced_code_create(amark_extension_t **ext);

/* HTML ブロック（4.6） */
AMARK_API amark_error_t amark_syntax_html_block_create(amark_extension_t **ext);

/* リンク参照定義（4.7）。段落の内容の処理器として定義を記録し、段落から取り除く */
AMARK_API amark_error_t amark_syntax_link_reference_definition_create(amark_extension_t **ext);

/* ブロック引用（5.1） */
AMARK_API amark_error_t amark_syntax_block_quote_create(amark_extension_t **ext);

/* リストとリスト項目（5.2、5.3） */
AMARK_API amark_error_t amark_syntax_list_create(amark_extension_t **ext);

/* インラインの規則 */

/* バックスラッシュエスケープ（2.4） */
AMARK_API amark_error_t amark_syntax_backslash_escape_create(amark_extension_t **ext);

/* 名前付き・数値文字参照（2.5） */
AMARK_API amark_error_t amark_syntax_entity_create(amark_extension_t **ext);

/* コードスパン（6.1） */
AMARK_API amark_error_t amark_syntax_code_span_create(amark_extension_t **ext);

/* 強調と強い強調（6.2） */
AMARK_API amark_error_t amark_syntax_emphasis_create(amark_extension_t **ext);

/* リンクと画像（6.3、6.4） */
AMARK_API amark_error_t amark_syntax_link_create(amark_extension_t **ext);

/* オートリンク（6.5） */
AMARK_API amark_error_t amark_syntax_autolink_create(amark_extension_t **ext);

/* 生 HTML（6.6） */
AMARK_API amark_error_t amark_syntax_html_inline_create(amark_extension_t **ext);

/* ハード改行とソフト改行（6.7、6.8） */
AMARK_API amark_error_t amark_syntax_line_break_create(amark_extension_t **ext);

AMARK_END_DECLS

#endif /* AMARK_SYNTAX_H */
