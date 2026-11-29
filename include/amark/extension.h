/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 拡張: 構文・ノード種別・段落の内容の処理器・後処理・解析ごとの状態を 1 つにまとめる単位。
 * 記述子 amark_extension_desc_t、後処理 amark_postprocessor_t、拡張の生成・破棄・種別の取得、
 * 鍵付きの付随データ（attachment）。
 *
 * ライブラリに同梱する構文の拡張（commonmark）と外部の拡張は区別されず、どちらもこの公開 API だけで
 * 作られ、同じに扱われる。
 *
 * 所有と保持:
 * - 拡張は宣言したノード種別を自分のレジストリに登録して所有する。種別のハンドルは生成の直後から
 *   拡張の破棄まで不変である
 * - 構文・段落の内容の処理器・後処理の記述子は複製せず const ポインタとして保持する。記述子と、その
 *   name・start_chars・triggers・user_data の参照先は拡張より長く生きること（静的データを想定）。
 *   ノード種別の記述子と拡張名は複製する
 * - 方言に追加した拡張は方言が所有し、方言の破棄（または方言からの取り外し）で破棄される
 *
 * 寿命の義務（利用者）:
 * - 拡張の種別のノードを含む文書は、拡張の破棄（方言に追加済みなら方言の破棄）より先に破棄すること。
 *   その種別のフックを保持するレンダラも同様である
 * - 標準種別のノードだけからなる文書は、ノードが node-tree の定数の種別だけを参照するため、拡張の破棄の
 *   後も有効である
 * - 種別のハンドルと attachment は拡張の破棄まで有効である
 *
 * 並行利用: 拡張の変更（attachment の設定）は、その拡張を使う解析と同時に行ってはならない。
 */
#ifndef AMARK_EXTENSION_H
#define AMARK_EXTENSION_H

#include <amark/block_syntax.h>
#include <amark/error.h>
#include <amark/export.h>
#include <amark/inline_syntax.h>
#include <amark/node.h>
#include <amark/node_kind.h>
#include <amark/parse_shared.h>
#include <amark/slice.h>

#include <stddef.h>

AMARK_BEGIN_DECLS

/*
 * 解析ごとの状態の生成。パーサが解析を始めるたびに（生成・リセット）方言の拡張の追加順に呼ばれ、
 * *state に状態を書く。AMARK_OK 以外を返すと解析の開始が失敗する
 */
typedef amark_error_t (*amark_extension_state_create_fn_t)(void **state, void *user_data);

/* 解析ごとの状態の後片付け。解析の完了・失敗・リセット・パーサの破棄で、追加順の逆に 1 回ずつ呼ばれる */
typedef void (*amark_extension_state_destroy_fn_t)(void *state, void *user_data);

/* attachment の後片付け。データの置換・削除と拡張の破棄の時に 1 回呼ばれる */
typedef void (*amark_extension_attachment_destroy_fn_t)(void *data, void *user_data);

/*
 * 後処理。インライン段階と隣接テキストのまとめの後に、文書 doc 全体に対して呼ばれる。definitions は
 * この解析の定義テーブル、state はこの後処理を含む拡張の解析ごとの状態。doc を自由に編集してよい。
 * AMARK_OK 以外を返すと以降の後処理を呼ばず、解析はそのエラーで失敗する
 */
typedef amark_error_t (*amark_postprocess_fn_t)(amark_node_t *doc, amark_definition_table_t *definitions, void *state,
                                                void *user_data);

/* 後処理の記述子 */
typedef struct amark_postprocessor
{
    amark_slice_t name;             /* 部品名。方言内で構文・処理器・後処理をまたいで一意 */
    int priority;                   /* 小さいほど先 */
    amark_postprocess_fn_t process; /* 必須 */
    void *user_data;
} amark_postprocessor_t;

/*
 * 拡張の記述子。amark_extension_create に渡す。配列は個数が 0 なら NULL でよい。
 * 部品名（構文名・処理器名・後処理名）は拡張内で分類をまたいで一意であること
 */
typedef struct amark_extension_desc
{
    amark_slice_t name;                       /* 1〜64 バイト、[a-z][a-z0-9_]* */
    const amark_node_kind_desc_t *node_kinds; /* 複製される */
    size_t node_kind_count;
    const amark_block_syntax_t *const *block_syntaxes; /* ポインタを保持 */
    size_t block_syntax_count;
    const amark_inline_syntax_t *const *inline_syntaxes;
    size_t inline_syntax_count;
    const amark_paragraph_processor_t *const *paragraph_processors;
    size_t paragraph_processor_count;
    const amark_postprocessor_t *const *postprocessors;
    size_t postprocessor_count;
    amark_extension_state_create_fn_t state_create; /* NULL 可。state_destroy と対 */
    amark_extension_state_destroy_fn_t state_destroy;
    void *user_data; /* 状態の関数へ渡す。所有しない */
} amark_extension_desc_t;

/*
 * 記述子 desc から拡張を生成して *ext に書く。宣言したノード種別を宣言順に登録し、生成の直後から
 * amark_extension_get_kind_at / amark_extension_find_kind で得られる。
 * desc・ext が NULL、配列が NULL なのに個数が 1 以上、配列の要素が NULL、名前の形式違反、拡張内の
 * 部品名の重複、必須の関数の欠落（インライン構文の parse、処理器と後処理の process）、state_create と
 * state_destroy の片方だけ、content が未定義値、start_chars（0x21〜0x7E）・triggers（1 文字以上で
 * 0x20〜0x7E と '\n'）に許されない文字: AMARK_ERROR_INVALID_ARGUMENT。ノード種別の記述子の矛盾は
 * AMARK_ERROR_INVALID_ARGUMENT、種別名の拡張内または標準種別との重複は AMARK_ERROR_ALREADY_EXISTS、
 * 確保の失敗は AMARK_ERROR_NO_MEMORY。失敗時は何も残さず *ext を変更しない
 */
AMARK_API amark_error_t amark_extension_create(const amark_extension_desc_t *desc, amark_extension_t **ext);

/*
 * 拡張を破棄する。attachment の destroy を設定順に 1 回ずつ呼び、ノード種別と自身を解放する。
 * NULL、または方言が所有する拡張には何もしない（所有者が破棄する）
 */
AMARK_API void amark_extension_destroy(amark_extension_t *ext);

/* 拡張名。ext が NULL なら空スライス。拡張の破棄まで有効 */
AMARK_API amark_slice_t amark_extension_get_name(const amark_extension_t *ext);

/* 宣言したノード種別の数。ext が NULL なら 0 */
AMARK_API size_t amark_extension_get_kind_count(const amark_extension_t *ext);

/* 宣言順で index 番目のノード種別のハンドル。範囲外または ext が NULL なら NULL */
AMARK_API const amark_node_kind_t *amark_extension_get_kind_at(const amark_extension_t *ext, size_t index);

/* この拡張の種別だけを名前で探す（標準種別は返さない）。なければ NULL */
AMARK_API const amark_node_kind_t *amark_extension_find_kind(const amark_extension_t *ext, amark_slice_t name);

/*
 * 鍵 key（アドレスの同一性で比べる）に型を知らないデータ data を結び付ける。パーサエンジンはデータを
 * 読まない。ext・key が NULL なら AMARK_ERROR_INVALID_ARGUMENT。同じ鍵があれば旧データの destroy を
 * 呼んで置き換える（同じ data なら何もしない）。data == NULL は鍵の削除（旧データの destroy を呼ぶ）。
 * 新しい鍵の確保に失敗したら AMARK_ERROR_NO_MEMORY で、data の所有は呼び出し側に残る。成功時は
 * data の所有を引き取り、置換・削除・拡張の破棄の時に destroy(data, user_data)（NULL なら呼ばない）を
 * 1 回呼ぶ。凍結された方言の拡張にも設定できるが、その拡張を使う解析と同時に呼んではならない
 */
AMARK_API amark_error_t amark_extension_set_attachment(amark_extension_t *ext, const void *key, void *data,
                                                       amark_extension_attachment_destroy_fn_t destroy,
                                                       void *user_data);

/* 鍵 key に結び付けたデータ。なければ、または ext・key が NULL なら NULL */
AMARK_API void *amark_extension_get_attachment(const amark_extension_t *ext, const void *key);

AMARK_END_DECLS

#endif /* AMARK_EXTENSION_H */
