/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * パーサ: 方言を指定して生成し、入力を分割供給（amark_parser_feed）して終了（amark_parser_finish）するか、
 * 一括パース（amark_parser_parse）で node-tree の文書を得る。分割の位置によらず、同じ入力からは同じ木が
 * 得られる。
 *
 * 入力の前処理: 行末（LF、CR LF、単独の CR）を区切りとし、NUL と不正な UTF-8 を U+FFFD に置換し、
 * 入力全体の先頭の BOM を除く。構文と木に渡るバイト列はすべて妥当な UTF-8 である。
 *
 * 状態: Ready（生成・リセットの後）、Finished（終了に成功）、Failed（供給・終了の途中で失敗）。
 * Finished と Failed のパーサへの供給と終了は AMARK_ERROR_INVALID_STATE で拒否され、amark_parser_reset で
 * Ready に戻る。解析中の失敗（確保の失敗、コールバックが返したエラー、構文の契約違反）では未完成の
 * 文書と解析の状態を解放し、部分的な文書を返さない。
 *
 * 引数の並び: 入力を受け取る関数は対象のオブジェクトの直後に data, len の順で受け取る
 * （amark_parser_feed(parser, data, len)、amark_parser_parse(dialect, data, len, opts, doc)）。
 *
 * 寿命の義務（利用者）:
 * - パーサは、それが使う方言より先に破棄すること
 * - 返した文書は呼び出し側が所有し、パーサと方言を参照しない。方言の拡張の種別のノードを含む文書は
 *   方言（または拡張）の破棄より先に破棄すること。標準種別のノードだけからなる文書は、パーサと方言の
 *   破棄の後も有効である
 *
 * 並行利用:
 * - 1 つのパーサを複数のスレッドから同時に使ってはならない
 * - 凍結済みの同じ方言を使う異なるパーサは、別々のスレッドから同時に使ってよい（構文のコールバックが
 *   スレッド安全である限り）。方言の凍結（最初の amark_parser_create）は他のスレッドと同時に行わないこと
 *   （amark/dialect.h）
 */
#ifndef AMARK_PARSER_H
#define AMARK_PARSER_H

#include <amark/dialect.h>
#include <amark/error.h>
#include <amark/export.h>
#include <amark/node.h>

#include <stddef.h>

/* パーサ（opaque） */
typedef struct amark_parser amark_parser_t;

/* 解析オプションの既定値 */
#define AMARK_PARSER_DEFAULT_MAX_NESTING_DEPTH 1000u
#define AMARK_PARSER_DEFAULT_MAX_BRACKET_DEPTH 1000u

/* 解析オプション。amark_parser_options_init で既定値に初期化してから必要な項目を変える */
typedef struct amark_parser_options
{
    size_t max_nesting_depth; /* 開いているブロックの深さ（文書を除く）の上限。1 以上 */
    size_t max_bracket_depth; /* ブラケットスタックの深さの上限。1 以上 */
} amark_parser_options_t;

AMARK_BEGIN_DECLS

/* オプションの全項目を既定値にする。opts が NULL なら何もしない */
AMARK_API void amark_parser_options_init(amark_parser_options_t *opts);

/*
 * 方言 dialect を使うパーサを Ready の状態で生成して *parser に書く。opts が NULL なら既定値を使う
 * （オプションは複製される）。dialect・parser が NULL、opts のいずれかの項目が 0 なら
 * AMARK_ERROR_INVALID_ARGUMENT。方言を凍結し（amark_dialect_freeze のエラーはそのまま返す）、
 * 解析を始める（拡張の state_create のエラーはそのまま返す）。確保の失敗は AMARK_ERROR_NO_MEMORY。
 * 失敗時は何も残さず *parser を変更しない
 */
AMARK_API amark_error_t amark_parser_create(amark_dialect_t *dialect, const amark_parser_options_t *opts,
                                            amark_parser_t **parser);

/* 解析の状態を後片付けしてパーサを解放する。既に返した文書には触れない。NULL なら何もしない */
AMARK_API void amark_parser_destroy(amark_parser_t *parser);

/*
 * どの状態からでも解析の状態を後片付けし、新しい解析を始めて Ready にする。解析の開始に失敗したら
 * Failed のままそのエラーを返す
 */
AMARK_API amark_error_t amark_parser_reset(amark_parser_t *parser);

/*
 * 入力の断片 data（len バイト）を供給し、完成した行をブロック段階で処理する。parser が NULL、
 * len > 0 なのに data が NULL なら AMARK_ERROR_INVALID_ARGUMENT。Ready でなければ
 * AMARK_ERROR_INVALID_STATE。len == 0 は何もせず AMARK_OK。処理中に失敗したらパーサを Failed にして
 * そのエラーを返す
 */
AMARK_API amark_error_t amark_parser_feed(amark_parser_t *parser, const char *data, size_t len);

/*
 * 入力の終わりを伝え、残りの行・インライン段階・隣接テキストのまとめ・後処理を行って、完成した文書を
 * *doc に書き Finished にする。文書の所有は呼び出し側に移る。parser・doc が NULL なら
 * AMARK_ERROR_INVALID_ARGUMENT、Ready でなければ AMARK_ERROR_INVALID_STATE。失敗したらパーサを Failed に
 * してそのエラーを返し、*doc を変更しない
 */
AMARK_API amark_error_t amark_parser_finish(amark_parser_t *parser, amark_node_t **doc);

/*
 * 一括パース。方言 dialect で入力 data（len バイト）を解析し、文書を *doc に書く。amark_parser_create、
 * amark_parser_feed、amark_parser_finish、amark_parser_destroy を順に行うのと同じで、途中で失敗したら
 * 生成したものをすべて解放してそのエラーを返し、*doc を変更しない。標準種別のノードだけからなる文書は
 * 方言の破棄の後も有効である
 */
AMARK_API amark_error_t amark_parser_parse(amark_dialect_t *dialect, const char *data, size_t len,
                                           const amark_parser_options_t *opts, amark_node_t **doc);

AMARK_END_DECLS

#endif /* AMARK_PARSER_H */
