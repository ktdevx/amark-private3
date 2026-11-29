/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 非公開: parser-core の .c が共有する構造体定義と内部関数。parser-core の .c だけが include し、
 * 公開ヘッダからは include しない。内部関数には AMARK_API を付けず、動的ライブラリから公開しない
 * （ライブラリは既定で非公開の可視性でビルドする）。
 */
#ifndef AMARK_PARSER_PARSER_INTERNAL_H
#define AMARK_PARSER_PARSER_INTERNAL_H

#include <amark/block_syntax.h>
#include <amark/dialect.h>
#include <amark/error.h>
#include <amark/extension.h>
#include <amark/inline_syntax.h>
#include <amark/node_kind.h>
#include <amark/slice.h>

#include <stdbool.h>
#include <stddef.h>

/* 拡張に結び付けた 1 つの attachment */
typedef struct amark_extension_attachment
{
    const void *key; /* アドレスの同一性で比べる */
    void *data;      /* NULL でない（NULL の設定は削除） */
    amark_extension_attachment_destroy_fn_t destroy;
    void *user_data;
} amark_extension_attachment_t;

/*
 * 拡張。記述子の配列は複製し（要素の構文・処理器・後処理の記述子は const ポインタのまま保持する）、
 * 拡張名は複製し、ノード種別は拡張ごとのレジストリに宣言順に登録する。個数が 0 の配列は NULL と個数 0
 */
struct amark_extension
{
    char *name; /* 所有（NUL 終端） */
    size_t name_len;

    amark_node_registry_t *registry; /* 種別を 1 つ以上宣言したときだけ生成、なければ NULL */
    const amark_node_kind_t **kinds; /* 宣言順の種別のハンドル（レジストリが所有） */
    size_t kind_count;

    const amark_block_syntax_t **block_syntaxes;
    size_t block_syntax_count;
    const amark_inline_syntax_t **inline_syntaxes;
    size_t inline_syntax_count;
    const amark_paragraph_processor_t **paragraph_processors;
    size_t paragraph_processor_count;
    const amark_postprocessor_t **postprocessors;
    size_t postprocessor_count;

    amark_extension_state_create_fn_t state_create; /* NULL なら state_destroy も NULL */
    amark_extension_state_destroy_fn_t state_destroy;
    void *user_data;

    amark_extension_attachment_t *attachments; /* 設定順。0 件の間は容量も 0 なら NULL */
    size_t attachment_count;
    size_t attachment_cap;

    amark_dialect_t *owner; /* 所有する方言。なければ NULL（呼び出し側が所有する） */
};

/* 部品名に対する優先順位の上書き。名前は複製して持ち、拡張の取り外し後も残る */
typedef struct amark_dialect_priority
{
    char *name; /* 所有（NUL 終端） */
    size_t name_len;
    int priority;
} amark_dialect_priority_t;

/*
 * 凍結時の呼び出し表の 1 要素。part は分類に応じた 1 つのメンバだけが有効。extension_index は部品を
 * 含む拡張の方言内の添字（追加順。凍結後は変わらない）で、パーサが拡張ごとの解析状態を引くのに使う
 */
typedef struct amark_dialect_entry
{
    union
    {
        const amark_block_syntax_t *block;
        const amark_inline_syntax_t *inline_syntax;
        const amark_paragraph_processor_t *processor;
        const amark_postprocessor_t *postprocessor;
    } part;
    size_t extension_index;
    int priority; /* 実効優先順位（上書きがあればその値、なければ記述子の priority） */
    size_t order; /* 分類内の通し番号（方言への追加順、同じ拡張内は配列の順）。同順位の並びを決める */
} amark_dialect_entry_t;

/* トリガー文字の表の大きさ（バイト値ごと） */
#define AMARK_DIALECT_TRIGGER_COUNT 256

/*
 * 方言。拡張を追加順に所有し、凍結時に各分類の呼び出し表を「実効優先順位の昇順、同順位は追加順、
 * 拡張内は配列の順」に並べて作る。凍結前の呼び出し表は空（NULL と個数 0）。個数 0 の配列は NULL
 */
struct amark_dialect
{
    amark_extension_t **extensions; /* 追加順。各要素の owner はこの方言 */
    size_t extension_count;
    size_t extension_cap;

    amark_dialect_priority_t *priorities; /* 上書きの表（設定順） */
    size_t priority_count;
    size_t priority_cap;

    bool frozen;

    /* 開始判定の順序付き配列（start を持つブロック構文だけ。part.block） */
    amark_dialect_entry_t *block_starts;
    size_t block_start_count;

    /*
     * トリガー文字ごとのインライン構文の一覧（part.inline_syntax）。バイト値 c の一覧は
     * inline_entries[inline_offsets[c]] から inline_offsets[c + 1] の手前までで、試行順に並ぶ。
     * 1 つの構文が複数のトリガー文字を持てば、その文字ごとに 1 要素ずつ現れる
     */
    amark_dialect_entry_t *inline_entries;
    size_t inline_entry_count;
    size_t inline_offsets[AMARK_DIALECT_TRIGGER_COUNT + 1];

    /* 段落の内容の処理器（part.processor）と後処理（part.postprocessor）の順序付き配列 */
    amark_dialect_entry_t *paragraph_processors;
    size_t paragraph_processor_count;
    amark_dialect_entry_t *postprocessors;
    size_t postprocessor_count;
};

#endif /* AMARK_PARSER_PARSER_INTERNAL_H */
