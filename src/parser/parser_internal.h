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
#include <amark/buffer.h>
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

/*
 * 入力の読み取り（input_reader.c）。分割して供給された入力を未処理バッファ pending に連結し、完成した
 * 行を 1 つずつ正規化して line に書き出す。正規化: 行末（LF、CR LF、単独の CR）を除く、NUL と不正な
 * UTF-8 の最大部分列を U+FFFD 1 つに置き換える、入力全体の先頭の BOM だけを除く。断片の末尾の CR、
 * 途切れた多バイト文字、先頭 3 バイトが揃わない BOM の判定は、次の断片か終了まで保留する。
 * pending は確定した行の分を前詰めし、未完成の 1 行だけを残す
 */
typedef struct amark_input_reader
{
    amark_buffer_t pending; /* 未処理の生の入力。[pos, pending.len) が未消費 */
    size_t pos;             /* 次の行の先頭（pending 内の位置） */
    size_t scanned;         /* [pos, scanned) は行末（LF、CR）がないと確認済み */
    bool bom_checked;       /* 先頭の BOM の判定を終えたら true */
    amark_buffer_t line;    /* 直前に返した正規化済みの行（行末を含まない） */
} amark_input_reader_t;

/* reader を確保なしに空の状態にする。失敗しない */
void amark_input_reader_init(amark_input_reader_t *reader);

/* reader が保持する領域をすべて解放し、空の状態に戻す（再利用してよい） */
void amark_input_reader_deinit(amark_input_reader_t *reader);

/* reader を新しい入力の前の状態に戻す（保持する領域を解放する） */
void amark_input_reader_reset(amark_input_reader_t *reader);

/*
 * 断片 data[0, len) を未処理バッファへ追記する。len が 0 なら何もしない（data は NULL でよい）。
 * 追記の前に消費済みの行の分を前詰めする。確保に失敗すれば AMARK_ERROR_NO_MEMORY、len > 0 で data が
 * NULL なら AMARK_ERROR_INVALID_ARGUMENT を返し、未消費の入力を変えない
 */
amark_error_t amark_input_reader_push(amark_input_reader_t *reader, const char *data, size_t len);

/*
 * 完成した行を 1 つ正規化して取り出す。行があれば *line に行末を除いた行（data は NULL でなく
 * NUL 終端、妥当な UTF-8。次の呼び出し・push・reset・deinit まで有効）を書き、*has_line を true に
 * する。完成した行がなければ *has_line を false にし、消費済みの分を前詰めする。at_end が真なら
 * 入力の終わりとして、保留中の CR と BOM の判定を確定し、行末のない最後の行も返す。
 * 確保に失敗すれば AMARK_ERROR_NO_MEMORY を返す（パーサは失敗状態にしてリセットまで使わない）
 */
amark_error_t amark_input_reader_next_line(amark_input_reader_t *reader, bool at_end, amark_slice_t *line,
                                           bool *has_line);

#endif /* AMARK_PARSER_PARSER_INTERNAL_H */
