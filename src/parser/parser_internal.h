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

#endif /* AMARK_PARSER_PARSER_INTERNAL_H */
