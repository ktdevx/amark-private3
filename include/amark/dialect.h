/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 方言: 拡張の集合。拡張を所有し、名前の衝突・試行順（優先順位）・凍結を管理する。
 *
 * 名前空間: 方言内の名前は、拡張名（追加・取り外しの単位）、部品名（構文・段落の内容の処理器・後処理。
 * 分類をまたいで 1 つの名前空間）、ノード種別名の 3 つの名前空間の中でそれぞれ一意である。拡張名と
 * 部品名は別の名前空間なので、拡張 emphasis が構文 emphasis を持ってよい。
 *
 * 試行順: 各分類（ブロックの開始判定、同じトリガー文字のインライン構文、段落の内容の処理器、後処理）の
 * 要素を、実効優先順位（amark_dialect_set_priority の上書きがあればその値、なければ記述子の priority）の
 * 昇順、同じ値なら方言への追加順、同じ拡張内では配列の順に試す。
 *
 * 状態: 「組み立て中」と「凍結」の 2 状態。amark_dialect_freeze または最初の amark_parser_create で
 * 凍結され、以後は構成と順序が変わらない（変更は AMARK_ERROR_INVALID_STATE）。凍結は解除できない。
 *
 * 寿命の義務（利用者）:
 * - 方言は、それを使うすべてのパーサと、それらが返した文書のうち方言の拡張の種別のノードを含むものより
 *   後に破棄すること。拡張の種別のフックを保持するレンダラも同様である
 * - 返した文書はパーサと方言を参照しないため、標準種別のノードだけからなる文書は方言とパーサの破棄の
 *   後も有効である
 *
 * 並行利用:
 * - 凍結後の方言は読み取り専用で、それを使う異なるパーサを別々のスレッドから同時に使ってよい
 *   （構文のコールバックがスレッド安全である限り）
 * - 凍結（amark_dialect_freeze または最初の amark_parser_create）を、その方言を使う他のスレッドの処理と
 *   同時に行ってはならない
 * - 方言の拡張の attachment の変更を、その方言を使う解析と同時に行ってはならない
 * - 組み立て中の方言を複数のスレッドから同時に変更してはならない
 */
#ifndef AMARK_DIALECT_H
#define AMARK_DIALECT_H

#include <amark/error.h>
#include <amark/export.h>
#include <amark/extension.h>
#include <amark/node_kind.h>
#include <amark/parse_shared.h>
#include <amark/slice.h>

#include <stdbool.h>
#include <stddef.h>

/* 方言（opaque） */
typedef struct amark_dialect amark_dialect_t;

AMARK_BEGIN_DECLS

/* 拡張を 1 つも含まない組み立て中の方言を生成して *dialect に書く。確保の失敗は AMARK_ERROR_NO_MEMORY */
AMARK_API amark_error_t amark_dialect_create(amark_dialect_t **dialect);

/* 所有する拡張を追加順に破棄し、方言を解放する。NULL なら何もしない */
AMARK_API void amark_dialect_destroy(amark_dialect_t *dialect);

/*
 * 拡張 ext を方言の末尾に追加し、所有を方言に移す。凍結済み、または ext が既に方言に所有されていれば
 * AMARK_ERROR_INVALID_STATE。拡張名・部品名・ノード種別名のいずれかが方言内の同じ名前空間の名前と
 * 一致すれば AMARK_ERROR_ALREADY_EXISTS。確保の失敗は AMARK_ERROR_NO_MEMORY。失敗時は方言を変えず、
 * ext の所有は呼び出し側に残る
 */
AMARK_API amark_error_t amark_dialect_add_extension(amark_dialect_t *dialect, amark_extension_t *ext);

/*
 * 拡張名 name の拡張を方言から除いて破棄する。凍結済みなら AMARK_ERROR_INVALID_STATE、見つからなければ
 * AMARK_ERROR_INVALID_ARGUMENT
 */
AMARK_API amark_error_t amark_dialect_remove_extension(amark_dialect_t *dialect, amark_slice_t name);

/* 拡張名 name の拡張。なければ NULL。返した拡張は方言が所有する */
AMARK_API amark_extension_t *amark_dialect_find_extension(const amark_dialect_t *dialect, amark_slice_t name);

/* 方言内の拡張の数。dialect が NULL なら 0 */
AMARK_API size_t amark_dialect_get_extension_count(const amark_dialect_t *dialect);

/* 追加順で index 番目の拡張。範囲外または dialect が NULL なら NULL。返した拡張は方言が所有する */
AMARK_API amark_extension_t *amark_dialect_get_extension_at(const amark_dialect_t *dialect, size_t index);

/* 名前 name のノード種別。標準種別、次に追加順に各拡張の種別を探す。なければ NULL */
AMARK_API const amark_node_kind_t *amark_dialect_find_kind(const amark_dialect_t *dialect, amark_slice_t name);

/*
 * 部品名 name の構文・段落の内容の処理器・後処理の優先順位を priority で上書きする。凍結済みなら
 * AMARK_ERROR_INVALID_STATE、部品名が方言内に見つからなければ AMARK_ERROR_INVALID_ARGUMENT。上書きは
 * 拡張の取り外し後も名前に対して残り、同じ名前の部品を追加し直すと同じ順位を引き継ぐ
 */
AMARK_API amark_error_t amark_dialect_set_priority(amark_dialect_t *dialect, amark_slice_t name, int priority);

/*
 * 呼び出し表を構築して方言を凍結する。既に凍結済みなら何もせず AMARK_OK。確保の失敗は
 * AMARK_ERROR_NO_MEMORY で凍結しない。amark_parser_create は内部でこの関数を呼ぶ
 */
AMARK_API amark_error_t amark_dialect_freeze(amark_dialect_t *dialect);

/* 凍結済みなら true。dialect が NULL なら false */
AMARK_API bool amark_dialect_is_frozen(const amark_dialect_t *dialect);

AMARK_END_DECLS

#endif /* AMARK_DIALECT_H */
