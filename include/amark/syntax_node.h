/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * GFM の規則の拡張のノード種別: 規則（amark/syntax.h）が定義するノード種別の名前の定数と、ノードの値の
 * アクセサを提供する。本ヘッダはノードの生成関数を持たない。種別のハンドルは
 * amark_dialect_find_kind(dialect, 名前) または amark_extension_find_kind で得て、
 * amark_node_create_with_kind でノードを作る。本ヘッダはプリセットのヘッダとレンダラのヘッダに依存しない。
 *
 *   種別の名前        定義する規則      子                                     値
 *   table             table             table_row だけ                         なし（列の揃えは木から導出する）
 *   table_row         table             table_cell だけ（親は table を要する）   なし（ヘッダ行は表の最初の行）
 *   table_cell        table             インライン（親は table_row を要する）    揃え
 *   strikethrough     strikethrough     インライン                             なし
 *   task_list_marker  task_list_item    なし（項目の最初の段落の先頭に置く）    チェック状態
 *
 * 種別名の一意性の前提: アクセサはノードの種別を名前で照合する。方言の中で種別名は一意なので、同じ名前の
 * 種別を別の拡張が定義した方言は、本仕様の規則と同時には作れない。そうした方言のノードに本ヘッダの
 * アクセサを使ってはならない。
 *
 * 寿命: 拡張の種別のノードは、その種別を定義した拡張を含む方言が所有する種別を参照する。これらのノードを
 * 含む文書は方言より先に破棄すること（parser-core の規約）。
 *
 * エラー: 失敗は foundation の共通エラーコード（amark/error.h）で返す。amark_error_t を返す関数は、必須の
 * ポインタが NULL、ノードの種別が合わない、列挙の値が範囲外のときに AMARK_ERROR_INVALID_ARGUMENT を返し、
 * 何も変更しない。値を返す問い合わせ関数は失敗せず、対象外のノード（NULL を含む）には「ない」を表す値
 * （AMARK_SYNTAX_TABLE_ALIGN_NONE、false、0、AMARK_SYNTAX_TASK_NONE）を返す。
 *
 * 並行利用: 本ヘッダの関数は可変のグローバル状態を持たない。問い合わせ関数は、同じ木を変更するスレッドが
 * なければ複数のスレッドから同時に呼んでよい。設定する関数は、同じ木に対して同時に呼んではならない
 * （node-tree の規約）。
 */
#ifndef AMARK_SYNTAX_NODE_H
#define AMARK_SYNTAX_NODE_H

#include <amark/error.h>
#include <amark/export.h>
#include <amark/node.h>
#include <amark/node_kind.h>

#include <stdbool.h>
#include <stddef.h>

/* 拡張のノード種別の名前 */
#define AMARK_SYNTAX_TABLE_KIND_NAME "table"
#define AMARK_SYNTAX_TABLE_ROW_KIND_NAME "table_row"
#define AMARK_SYNTAX_TABLE_CELL_KIND_NAME "table_cell"
#define AMARK_SYNTAX_STRIKETHROUGH_KIND_NAME "strikethrough"
#define AMARK_SYNTAX_TASK_LIST_MARKER_KIND_NAME "task_list_marker"

/* テーブルのセルと列の揃え（区切り行の "-"、":-"、"-:"、":-:"） */
typedef enum amark_syntax_table_alignment
{
    AMARK_SYNTAX_TABLE_ALIGN_NONE,
    AMARK_SYNTAX_TABLE_ALIGN_LEFT,
    AMARK_SYNTAX_TABLE_ALIGN_RIGHT,
    AMARK_SYNTAX_TABLE_ALIGN_CENTER
} amark_syntax_table_alignment_t;

/* リスト項目のタスクの状態 */
typedef enum amark_syntax_task_state
{
    AMARK_SYNTAX_TASK_NONE, /* タスクリスト項目ではない */
    AMARK_SYNTAX_TASK_UNCHECKED,
    AMARK_SYNTAX_TASK_CHECKED
} amark_syntax_task_state_t;

AMARK_BEGIN_DECLS

/* セル */

/* cell が種別 table_cell ならその揃え。それ以外は AMARK_SYNTAX_TABLE_ALIGN_NONE */
AMARK_API amark_syntax_table_alignment_t amark_syntax_table_cell_get_alignment(const amark_node_t *cell);

/*
 * cell（種別 table_cell）の揃えを alignment にする。cell が NULL、種別が table_cell でない、または alignment が
 * 列挙の範囲外なら AMARK_ERROR_INVALID_ARGUMENT
 */
AMARK_API amark_error_t amark_syntax_table_cell_set_alignment(amark_node_t *cell,
                                                              amark_syntax_table_alignment_t alignment);

/* 行と表（木の形から導出する） */

/*
 * row が種別 table_row で、親が種別 table で、前の兄弟がなければ真（ヘッダ行は「表の最初の行」と定義する。
 * ヘッダ行にしたい行は表の最初の子として挿入する）。それ以外は偽
 */
AMARK_API bool amark_syntax_table_row_is_header(const amark_node_t *row);

/* table が種別 table なら、ヘッダ行のセルの数。行がない、または種別が table でなければ 0 */
AMARK_API size_t amark_syntax_table_get_column_count(const amark_node_t *table);

/*
 * table（種別 table）のヘッダ行の column 番目（0 始まり）のセルの揃え。そのセルがない、または種別が table で
 * なければ AMARK_SYNTAX_TABLE_ALIGN_NONE。表の大きさに比例する時間
 */
AMARK_API amark_syntax_table_alignment_t amark_syntax_table_get_column_alignment(const amark_node_t *table,
                                                                                 size_t column);

/*
 * table（種別 table）の全行の column 番目（0 始まり）のセルの揃えを alignment にする。table が NULL、種別が
 * table でない、column がヘッダ行のセルの数以上、または alignment が列挙の範囲外なら
 * AMARK_ERROR_INVALID_ARGUMENT。表の大きさに比例する時間
 */
AMARK_API amark_error_t amark_syntax_table_set_column_alignment(amark_node_t *table, size_t column,
                                                                amark_syntax_table_alignment_t alignment);

/* タスクリスト項目 */

/* marker が種別 task_list_marker でチェック済みなら真。それ以外は偽 */
AMARK_API bool amark_syntax_task_list_marker_is_checked(const amark_node_t *marker);

/*
 * marker（種別 task_list_marker）のチェック状態を checked にする。marker が NULL、または種別が
 * task_list_marker でなければ AMARK_ERROR_INVALID_ARGUMENT
 */
AMARK_API amark_error_t amark_syntax_task_list_marker_set_checked(amark_node_t *marker, bool checked);

/*
 * item が標準の ITEM で、最初の子が PARAGRAPH で、その最初の子が種別 task_list_marker なら、そのマーカーの
 * 状態（AMARK_SYNTAX_TASK_UNCHECKED または AMARK_SYNTAX_TASK_CHECKED）。それ以外は AMARK_SYNTAX_TASK_NONE
 */
AMARK_API amark_syntax_task_state_t amark_syntax_task_list_item_get_state(const amark_node_t *item);

/*
 * item（標準の ITEM）のタスクの状態を state にする。AMARK_SYNTAX_TASK_NONE ならマーカーを取り除いて破棄する
 * （マーカーがなければ何もしない）。それ以外は、マーカーがあればチェック状態を書き換え、なければ marker_kind で
 * 作って最初の段落の先頭に挿入する。marker_kind はマーカーを作るときだけ必要で、それ以外では NULL でよい。
 * item が NULL、標準の ITEM でない、最初の子が段落でない、state が列挙の範囲外、またはマーカーを作るときに
 * marker_kind が NULL か名前が task_list_marker でなければ AMARK_ERROR_INVALID_ARGUMENT。マーカーの確保に
 * 失敗すれば AMARK_ERROR_NO_MEMORY。失敗したときは木を変更しない
 */
AMARK_API amark_error_t amark_syntax_task_list_item_set_state(amark_node_t *item, const amark_node_kind_t *marker_kind,
                                                              amark_syntax_task_state_t state);

AMARK_END_DECLS

#endif /* AMARK_SYNTAX_NODE_H */
