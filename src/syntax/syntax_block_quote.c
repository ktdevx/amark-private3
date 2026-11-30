/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 規則: ブロック引用（CommonMark 0.31.2 の 5.1 Block quotes）。拡張名は AMARK_SYNTAX_BLOCK_QUOTE_NAME。
 * 記述子は本ソースの静的な定数であり、新しいノード種別を宣言せず、user_data を使わない。
 *
 * 開始（要件 4.1）: 字下げ 3 以下の `>` を読み、直後がスペースかタブなら 1 桁だけ読み進めて（タブは部分的に
 * 消費され、残りの桁は内容の先頭の空白になる）BLOCK_QUOTE を開き、同じ行で開始判定を続ける（CONTAINER）。
 * 継続（要件 4.7）: 開始と同じ判定で継続し、`>` のない行では継続しない（段落の遅延継続はエンジンが扱う）。
 * 空行を「最後の行が空行」として記録しない（record_blank は偽）。
 */
#include <amark/block_syntax.h>
#include <amark/error.h>
#include <amark/extension.h>
#include <amark/node.h>
#include <amark/node_kind.h>
#include <amark/slice.h>
#include <amark/syntax.h>

#include <stdbool.h>
#include <stddef.h>

static amark_error_t block_quote_start(amark_block_context_t *ctx, void *user_data, amark_block_start_result_t *result);
static amark_error_t block_quote_continue(amark_block_context_t *ctx, amark_node_t *node, void *state, void *user_data,
                                          amark_block_continue_result_t *result);
static bool block_quote_record_blank(const amark_node_t *node, void *state, void *user_data);

static const amark_block_syntax_t block_quote_syntax = {
    {"block_quote", sizeof("block_quote") - 1}, /* name */
    10,                                         /* priority */
    ">",                                        /* start_chars */
    AMARK_BLOCK_CONTENT_BLOCKS,                 /* content */
    0u,                                         /* flags */
    block_quote_start,                          /* start */
    block_quote_continue,                       /* continue_line */
    NULL,                                       /* finalize */
    NULL,                                       /* can_contain */
    block_quote_record_blank,                   /* record_blank */
    NULL,                                       /* destroy_state */
    NULL                                        /* user_data */
};

/*
 * 引用の記号を読む。字下げ 3 以下の `>` なら、字下げと `>` を読み進め、直後がスペースかタブなら 1 桁だけ
 * 読み進めて（タブは部分的に消費される）真を返す。そうでなければ偽（位置はエンジンが戻す）
 */
static bool block_quote_marker(amark_block_context_t *ctx)
{
    int next;

    if (amark_block_context_get_indent(ctx) >= 4)
    {
        return false;
    }

    amark_block_context_skip_to_nonspace(ctx);
    if (amark_block_context_peek(ctx) != '>')
    {
        return false;
    }

    amark_block_context_advance(ctx, 1);

    next = amark_block_context_peek(ctx);
    if ((next == ' ') || (next == '\t'))
    {
        amark_block_context_advance_columns(ctx, 1);
    }

    return true;
}

/* 開始の判定。記号を読めたら BLOCK_QUOTE を開いて CONTAINER を返す */
static amark_error_t block_quote_start(amark_block_context_t *ctx, void *user_data, amark_block_start_result_t *result)
{
    amark_node_t *node = NULL;
    amark_error_t err;

    (void)user_data;

    if (!block_quote_marker(ctx))
    {
        *result = AMARK_BLOCK_START_NONE;
        return AMARK_OK;
    }

    err = amark_node_create(AMARK_NODE_BLOCK_QUOTE, &node);
    if (err != AMARK_OK)
    {
        *result = AMARK_BLOCK_START_NONE;
        return err;
    }

    *result = AMARK_BLOCK_START_CONTAINER;

    return amark_block_context_open(ctx, &block_quote_syntax, node, NULL);
}

/* 継続の判定。開始と同じく字下げ 3 以下の `>`（と直後の 1 桁の空白）を読めた行で継続する（要件 4.7） */
static amark_error_t block_quote_continue(amark_block_context_t *ctx, amark_node_t *node, void *state, void *user_data,
                                          amark_block_continue_result_t *result)
{
    (void)node;
    (void)state;
    (void)user_data;

    *result = block_quote_marker(ctx) ? AMARK_BLOCK_CONTINUE_YES : AMARK_BLOCK_CONTINUE_NO;

    return AMARK_OK;
}

/* 空行を「最後の行が空行」として記録しない（リストの tight の判定で引用を空行で終わるとみなさない） */
static bool block_quote_record_blank(const amark_node_t *node, void *state, void *user_data)
{
    (void)node;
    (void)state;
    (void)user_data;

    return false;
}

static const amark_block_syntax_t *const block_quote_block_syntaxes[] = {&block_quote_syntax};

static const amark_extension_desc_t block_quote_desc = {
    {AMARK_SYNTAX_BLOCK_QUOTE_NAME, sizeof(AMARK_SYNTAX_BLOCK_QUOTE_NAME) - 1}, /* name */
    NULL,                                                                       /* node_kinds */
    0,                                                                          /* node_kind_count */
    block_quote_block_syntaxes,                                                 /* block_syntaxes */
    sizeof(block_quote_block_syntaxes) / sizeof(block_quote_block_syntaxes[0]), /* block_syntax_count */
    NULL,                                                                       /* inline_syntaxes */
    0,                                                                          /* inline_syntax_count */
    NULL,                                                                       /* paragraph_processors */
    0,                                                                          /* paragraph_processor_count */
    NULL,                                                                       /* postprocessors */
    0,                                                                          /* postprocessor_count */
    NULL,                                                                       /* state_create */
    NULL,                                                                       /* state_destroy */
    NULL                                                                        /* user_data */
};

amark_error_t amark_syntax_block_quote_create(amark_extension_t **ext)
{
    if (ext == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    return amark_extension_create(&block_quote_desc, ext);
}
