/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 木を S 式風の 1 つの文字列にするテスト補助。テストは解析結果の木をこの文字列にして期待文字列と比べる。
 * 公開 API（amark/node.h、amark/node_iter.h、amark/node_kind.h）だけを使い、amark_node_iter による
 * 文書順の反復で走査する（木の深さに比例するスタックを使わない）。
 *
 * 書式（例: (document (paragraph (text "a\nb") (emphasis (text "e")))) ）:
 * - ノードは "(" 種別名 [値...] [子...] ")"。種別名は amark_node_kind_get_name の名前（拡張種別も同じ）。
 *   値と子はそれぞれ空白 1 つで区切る
 * - 値は種別ごとに次の順で並べる
 *   - heading: level=<見出しレベル>
 *   - list: bullet または ordered、ordered なら start=<開始番号>、tight または loose
 *   - code_block: 情報文字列が空でなければ info="<情報文字列>"、続けて "<literal>"
 *   - html_block、text、code、html_inline: "<literal>"
 *   - link、image: url="<URL>"、タイトルが空でなければ title="<タイトル>"
 * - 文字列の値は二重引用符で囲み、\ と " を \\ と \" に、LF・CR・タブを \n・\r・\t に、その他の
 *   0x00〜0x1F と 0x7F を \xHH（16 進の大文字 2 桁）にする。それ以外のバイト（UTF-8 の多バイト文字を
 *   含む）はそのまま出す
 *
 * メモリはグローバルアロケータ（amark_malloc 系）で確保する。スレッドセーフでない木の読み取りの規則
 * （amark/node.h）に従う。
 */
#ifndef TEST_TREE_DUMP_H
#define TEST_TREE_DUMP_H

#include <amark/buffer.h>
#include <amark/error.h>
#include <amark/export.h>
#include <amark/node.h>

AMARK_BEGIN_DECLS

/*
 * root の部分木（root を含む）のダンプを buf の末尾に追記する。root が NULL なら何も追記せず AMARK_OK を
 * 返す。buf が NULL なら AMARK_ERROR_INVALID_ARGUMENT。追記の失敗（AMARK_ERROR_NO_MEMORY など）では
 * buf の内容を呼び出し前の長さへ戻してそのエラーを返す
 */
amark_error_t test_tree_dump_append(amark_buffer_t *buf, amark_node_t *root);

/*
 * root の部分木のダンプを NUL 終端の新しい文字列で返す。確保に失敗すると NULL を返す（root が NULL なら
 * 空文字列）。返した文字列は test_tree_dump_free で解放する
 */
char *test_tree_dump_create(amark_node_t *root);

/* test_tree_dump_create が返した文字列を解放する。NULL なら何もしない */
void test_tree_dump_free(char *dump);

AMARK_END_DECLS

#endif /* TEST_TREE_DUMP_H */
