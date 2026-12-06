/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 構文の規則: CommonMark の各構文と GFM の各拡張を、規則ごとに独立した拡張（parser-core の
 * amark_extension_t）として生成する。規則はどの方言にも属さない。CommonMark 方言プリセット（amark/cmark.h）も、
 * GFM 方言プリセット（amark/gfm.h）も、利用者が組み立てる方言も、同じ規則を本ヘッダの生成関数で作って
 * amark_dialect_add_extension で方言に加える。本ヘッダはプリセットのヘッダとレンダラのヘッダに依存しない。
 *
 * 従う仕様: CommonMark の規則は CommonMark 0.31.2、GFM の規則は GitHub Flavored Markdown Spec 0.29-gfm
 * （cmark-gfm 0.29.0.gfm.14 の test/spec.txt）。各規則が従う節と拡張名（amark_dialect_remove_extension で
 * 方言から取り外すときの名前。方言の接頭辞を付けない）は次のとおり。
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
 *   GFM の規則（節は GFM 仕様の番号）
 *   amark_syntax_table_create                       table                       4.10 Tables (extension)
 *   amark_syntax_task_list_item_create              task_list_item              5.3 Task list items (extension)
 *   amark_syntax_strikethrough_create               strikethrough               6.5 Strikethrough (extension)
 *   amark_syntax_extended_autolink_create           extended_autolink           6.9 Autolinks (extension)
 *   amark_syntax_tagfilter_create                   tagfilter                   6.11 Disallowed Raw HTML
 *                                                                               (extension)
 *   amark_syntax_strong_merge_create                strong_merge                （仕様の節なし。入れ子の
 *                                                                               strong をまとめる HTML 出力）
 *
 * 段落（4.8）、空行（4.9）、テキスト（6.9）は parser-core が扱い、規則を持たない。CommonMark の規則は新しい
 * ノード種別を定義せず、node-tree の標準ノード種別だけで木を作る。GFM の規則のうち table、task_list_item、
 * strikethrough は拡張のノード種別（名前と値のアクセサは amark/syntax_node.h）を定義する。
 * extended_autolink は標準の link を作り、tagfilter と strong_merge は構文もノード種別も持たない出力だけの
 * 規則である（方言に入っていることで、amark/syntax_html.h の登録関数が HTML の出力を変える）。GFM の規則の
 * HTML と Markdown の出力は、amark/syntax_html.h と amark/syntax_markdown.h の登録関数でレンダラに登録する。
 *
 * 規則の間の前提:
 * - 参照リンク・参照画像（link の完全・省略・ショートカットの参照）は、link_reference_definition が定義を
 *   記録しなければ成立しない。link_reference_definition だけを含み link を含まない方言では、定義は段落から
 *   取り除かれるが参照されない
 * - 含まれない規則の記法は、その構文が存在しない場合の残りの規則で解釈する（例: html_block がなければ
 *   <div> の行は段落のテキストになる）
 * - 規則を 1 つずつ方言に加えるとき、同じ拡張名の規則を 2 度加えることはできない（方言の名前の衝突）
 * - task_list_item はリスト項目の中だけで認識するため、list を含まない方言では何も認識しない
 * - tagfilter は html_inline と html_block の出力だけを変えるため、それらを含まない方言では効果がない
 *
 * 優先順位: 各規則は CommonMark の開始判定の順を満たす既定の優先順位を記述子に持つ。方言ごとに
 * amark_dialect_set_priority（構文・段落の内容の処理器の部品名を指定する）で上書きでき、自作の拡張の
 * 構文を規則の間に挟むこともできる。
 *
 * 寿命: CommonMark の規則（と extended_autolink、tagfilter、strong_merge）だけからなる方言で作った文書は
 * 標準種別のノードだけからなるため、方言の破棄の後も有効である（parser-core の規約）。table、task_list_item、
 * strikethrough を含む方言で作った文書は拡張のノード種別を含みうるため、方言より先に破棄すること。
 * amark/syntax_html.h、amark/syntax_markdown.h の登録関数でフックを登録したレンダラも、方言より先に破棄する。
 *
 * エラー: 各生成関数は ext が NULL なら AMARK_ERROR_INVALID_ARGUMENT、確保に失敗すれば
 * AMARK_ERROR_NO_MEMORY を返し、*ext を変更しない。成功すれば、方言に追加されていない拡張を *ext に書く
 * （所有は呼び出し側。amark_dialect_add_extension に成功すれば所有は方言に移る）。
 *
 * 並行利用: 規則の記述子は静的な定数であり、生成関数は可変のグローバル状態を持たない。複数のスレッドから
 * 同時に呼んでよい。
 *
 * GFM の規則も、CommonMark の規則と同じ命名（amark_syntax_<rule>_create、AMARK_SYNTAX_<RULE>_NAME）で
 * 本ヘッダに置く。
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

/* GFM の規則の拡張名 */
#define AMARK_SYNTAX_TABLE_NAME "table"
#define AMARK_SYNTAX_TASK_LIST_ITEM_NAME "task_list_item"
#define AMARK_SYNTAX_STRIKETHROUGH_NAME "strikethrough"
#define AMARK_SYNTAX_EXTENDED_AUTOLINK_NAME "extended_autolink"
#define AMARK_SYNTAX_TAGFILTER_NAME "tagfilter"
#define AMARK_SYNTAX_STRONG_MERGE_NAME "strong_merge"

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

/* GFM の規則 */

/*
 * テーブル（GFM 4.10）。ブロック構文 table（優先順位 90、開始文字 "|-:"）と、ノード種別 table、table_row、
 * table_cell を持つ
 */
AMARK_API amark_error_t amark_syntax_table_create(amark_extension_t **ext);

/*
 * タスクリスト項目（GFM 5.3）。インライン構文 task_list_item（優先順位 5、トリガー "["。同じトリガーの link
 * より先に呼ばれる）と、ノード種別 task_list_marker を持つ
 */
AMARK_API amark_error_t amark_syntax_task_list_item_create(amark_extension_t **ext);

/*
 * 取り消し線（GFM 6.5）。インライン構文 strikethrough（優先順位 10、トリガー "~"）と、ノード種別
 * strikethrough を持つ
 */
AMARK_API amark_error_t amark_syntax_strikethrough_create(amark_extension_t **ext);

/*
 * 拡張オートリンク（GFM 6.9）。インライン構文 extended_autolink（優先順位 10、トリガー "whHfF"）と、
 * メールアドレスの後処理 extended_autolink_email（優先順位 100）を持ち、標準の link を作る
 */
AMARK_API amark_error_t amark_syntax_extended_autolink_create(amark_extension_t **ext);

/* tagfilter（GFM 6.11）。拡張名だけを持つ出力だけの規則 */
AMARK_API amark_error_t amark_syntax_tagfilter_create(amark_extension_t **ext);

/* 入れ子の strong をまとめる HTML 出力。拡張名だけを持つ出力だけの規則 */
AMARK_API amark_error_t amark_syntax_strong_merge_create(amark_extension_t **ext);

AMARK_END_DECLS

#endif /* AMARK_SYNTAX_H */
