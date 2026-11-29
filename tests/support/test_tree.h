/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * テストで手組みの木を簡潔に作る補助（ライブラリ本体には含めない）。node-tree の公開 API
 * （amark/node.h）だけを使う。失敗時の後片付けは補助の側で行い、テストは結果の NULL を検査する。
 *
 * 約束:
 * - 生成した、または test_tree_add が返したノードは呼び出し側が所有し、根を amark_node_destroy で破棄する
 * - 文字列の引数は NUL 終端文字列で、NULL は空文字列として扱う
 * - 失敗した補助は、その補助の中で生成したノードを破棄して NULL を返す
 * - test_tree_add は入れ子に呼べる。例えば test_tree_add(doc, test_tree_literal(AMARK_NODE_TEXT, "a")) や
 *   test_tree_add(test_tree_add(doc, paragraph), text) は、どこで失敗しても doc と既存のノード以外を残さない
 * - C の引数の評価順は未規定なので、parent と child の両方を同じ呼び出しの引数の中で生成しない
 *   （例: test_tree_add(test_tree_node(...), test_tree_literal(...))）。parent の生成が先に成功し child が
 *   失敗すると parent が残る。parent は先に生成して変数に持ち、失敗時は根から破棄する
 *
 * メモリはグローバルアロケータ（amark_malloc 系）で確保する。スレッドセーフでない。
 */
#ifndef TEST_TREE_H
#define TEST_TREE_H

#include <amark/export.h>
#include <amark/node.h>
#include <amark/node_kind.h>

AMARK_BEGIN_DECLS

/* 標準種別 type の新しいノードを生成して返す。type が標準種別でない、または確保の失敗では NULL */
amark_node_t *test_tree_node(amark_node_type_t type);

/*
 * literal を持つ標準種別 type（text、code、html_inline、html_block、code_block）のノードを生成し、
 * literal を設定して返す。code_block の literal はコードの本体で、info は必要ならテストが
 * amark_node_set_info で設定する。type が literal を持たない、不正な UTF-8、確保の失敗では
 * 生成したノードを破棄して NULL
 */
amark_node_t *test_tree_literal(amark_node_type_t type, const char *literal);

/*
 * child を parent の末尾の子にして parent を返す。child は親を持たないノードでなければならない。
 * - parent が NULL、または parent が child を受け入れない（amark_node_append_child の失敗）なら child を
 *   破棄して NULL を返す。parent は変更しない
 * - child が NULL（内側の補助の失敗）なら parent を変更せずに NULL を返す
 */
amark_node_t *test_tree_add(amark_node_t *parent, amark_node_t *child);

/*
 * link または image のノードを生成し、url と title を設定して返す。type が url / title を持たない、
 * 不正な UTF-8、確保の失敗では生成したノードを破棄して NULL
 */
amark_node_t *test_tree_link(amark_node_type_t type, const char *url, const char *title);

AMARK_END_DECLS

#endif /* TEST_TREE_H */
