/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * パーサエンジンの共有状態: 1 回の解析の間ブロック段階・インライン段階・後処理で共有する定義テーブルと、
 * 拡張の前方宣言。
 *
 * パーサエンジン（amark/block_syntax.h、amark/inline_syntax.h、amark/extension.h、amark/dialect.h、
 * amark/parser.h）の公開 API に共通の規約:
 * - amark_error_t を返す関数は、必須のポインタ引数が NULL なら AMARK_ERROR_INVALID_ARGUMENT を返し、
 *   何も変更しない。失敗したときは呼び出し前の状態を保つ。ただし解析中（供給・終了）の失敗はパーサを
 *   失敗した状態にする（amark/parser.h）
 * - 名前（拡張名、構文名、段落の内容の処理器名、後処理名）はノード種別名と同じ規則に従う:
 *   1〜64 バイト、[a-z][a-z0-9_]*
 * - メモリはグローバルアロケータ（amark_malloc 系）だけで確保・解放する
 * - ライブラリに同梱する構文の拡張と外部の拡張は区別されず、同じ公開 API だけで作られ、同じに扱われる
 *
 * 構文の作者の義務（構文のコールバックすべてに適用。ライブラリは検出しない）:
 * - 文脈（amark_block_context_t、amark_inline_context_t）は、それを渡されたコールバックの実行中だけ
 *   有効である。保存してコールバックの外で使ってはならない
 * - コールバックは、渡されたノード・文脈の操作関数・自分の状態以外を通じて、解析中の文書を変更しては
 *   ならない（後処理を除く）
 * - コールバックは自分が処理した入力の長さに比例する時間で動くこと。この限りでエンジンは解析全体を
 *   入力の長さに対して線形に近い時間で終える（段落の内容の処理器とデリミタの照合の追加の契約は
 *   amark/block_syntax.h と amark/inline_syntax.h を参照）
 *
 * 所有権の移転の規則:
 * - 解析中に構文が渡すもの（amark_block_context_open / amark_block_context_open_from_paragraph の
 *   ノードと状態、amark_inline_context_append_node と amark_inline_context_close_bracket のノード）は、
 *   成功・失敗にかかわらずエンジンが引き取る（失敗時はエンジンが破棄する）
 * - デリミタ処理器の create が *node に書いたノードは、エンジンが引き取る。create が AMARK_OK 以外を
 *   返した場合と create の中で契約違反が記録された場合も、親を持たないノードはエンジンが破棄する（create が
 *   自分で破棄したノードを *node に残してはならない）。親を持つノードと解析中の文書は引き取らず（破棄せず）、
 *   AMARK_ERROR_INVALID_ARGUMENT で解析を失敗させる
 * - 利用者が渡すもの（amark_dialect_add_extension の拡張、amark_definition_table_add の値、
 *   amark_extension_set_attachment のデータ）は成功時だけ引き取り、失敗時は呼び出し側に残る
 */
#ifndef AMARK_PARSE_SHARED_H
#define AMARK_PARSE_SHARED_H

#include <amark/error.h>
#include <amark/export.h>
#include <amark/node.h>
#include <amark/slice.h>

/* 拡張（opaque）。生成・破棄・種別・attachment は amark/extension.h */
typedef struct amark_extension amark_extension_t;

/*
 * 名前空間付きの定義テーブル（opaque）。パーサが 1 回の解析ごとに所有し、文脈
 * （amark_block_context_get_definitions、amark_inline_context_get_definitions）と後処理の引数から
 * 得る。解析の完了・失敗・リセット・パーサの破棄で空になる。得たポインタは、それを渡された
 * コールバックの実行中だけ使うこと
 */
typedef struct amark_definition_table amark_definition_table_t;

AMARK_BEGIN_DECLS

/*
 * 定義の値の後片付け関数。テーブルが空になるとき（解析の完了・失敗・リセット・パーサの破棄）に、
 * 登録順に各値について 1 回呼ばれる。user_data は登録時の user_data
 */
typedef void (*amark_definition_destroy_fn_t)(void *value, void *user_data);

/*
 * 名前空間 space の鍵 key に値 value を登録する。鍵はバイト単位で比べる（大文字小文字の畳み込みや
 * 空白の圧縮などの正規化は構文の責任）。
 * table が NULL、space または key がスライスの不変条件に反する、space が空なら
 * AMARK_ERROR_INVALID_ARGUMENT。同じ (space, key) が既にあれば既存の値を保ち
 * AMARK_ERROR_ALREADY_EXISTS（最初の定義が優先）。確保に失敗したら AMARK_ERROR_NO_MEMORY。
 * 成功時だけ value の所有を引き取り、テーブルが空になるときに destroy(value, user_data)
 * （destroy が NULL なら呼ばない）を 1 回呼ぶ。失敗時は所有が呼び出し側に残り、destroy を呼ばない
 */
AMARK_API amark_error_t amark_definition_table_add(amark_definition_table_t *table, amark_slice_t space,
                                                   amark_slice_t key, void *value,
                                                   amark_definition_destroy_fn_t destroy, void *user_data);

/*
 * 名前空間 space の鍵 key にバイト単位で一致する値を返す。なければ、または table が NULL・引数が
 * スライスの不変条件に反するなら NULL を返す
 */
AMARK_API void *amark_definition_table_find(const amark_definition_table_t *table, amark_slice_t space,
                                            amark_slice_t key);

AMARK_END_DECLS

#endif /* AMARK_PARSE_SHARED_H */
