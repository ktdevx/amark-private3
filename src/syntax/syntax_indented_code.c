/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 規則: インデントコードブロック（CommonMark 0.31.2 の 4.4 Indented code blocks）。拡張名は
 * AMARK_SYNTAX_INDENTED_CODE_NAME。記述子は本ソースの静的な定数であり、新しいノード種別を宣言せず、user_data
 * を使わない。
 *
 * 開始（要件 5.4）: 字下げ 4 以上の空行でない行で、段落を中断する位置（interrupts_paragraph）でも遅延継続の
 * 可能性がある位置（maybe_lazy）でもなければ、4 桁の空白を読み飛ばして（タブは部分的に消費され、残りの桁は
 * エンジンが内容の先頭にスペースとして補う）CODE_BLOCK を開き、行の残りを内容とする（LEAF）。
 * 継続: 字下げ 4 以上の行は 4 桁を読み飛ばして継続する（空白だけの行でも 4 桁を超える空白は内容に残る）。
 * 字下げ 3 以下の空行は空白を読み飛ばして継続し（空の行になる）、それ以外の行では継続しない。
 * クローズ（finalize）: 蓄えた行（各行の末尾に '\n'）から末尾の空行（スペースとタブだけの行）を除いて literal
 * とする。空行は既定どおり「最後の行が空行」として記録する（record_blank は NULL）。
 */
#include "syntax/syntax_internal.h"

#include <amark/block_syntax.h>
#include <amark/error.h>
#include <amark/extension.h>
#include <amark/node.h>
#include <amark/node_kind.h>
#include <amark/slice.h>
#include <amark/syntax.h>

#include <stdbool.h>
#include <stddef.h>

/* インデントコードの字下げの桁数 */
#define AMARK_SYNTAX_CODE_INDENT 4u

static amark_error_t indented_code_start(amark_block_context_t *ctx, void *user_data,
                                         amark_block_start_result_t *result);
static amark_error_t indented_code_continue(amark_block_context_t *ctx, amark_node_t *node, void *state,
                                            void *user_data, amark_block_continue_result_t *result);
static amark_error_t indented_code_finalize(amark_block_context_t *ctx, amark_node_t *node, void *state,
                                            amark_slice_t content, void *user_data);

static const amark_block_syntax_t indented_code_syntax = {
    {"indented_code", sizeof("indented_code") - 1}, /* name */
    80,                                             /* priority */
    NULL,                                           /* start_chars */
    AMARK_BLOCK_CONTENT_RAW,                        /* content */
    0u,                                             /* flags */
    indented_code_start,                            /* start */
    indented_code_continue,                         /* continue_line */
    indented_code_finalize,                         /* finalize */
    NULL,                                           /* can_contain */
    NULL,                                           /* record_blank */
    NULL,                                           /* destroy_state */
    NULL                                            /* user_data */
};

/* 開始の判定。字下げ 4 以上の空行でない行で、段落の続きにならない位置なら CODE_BLOCK を開いて LEAF を返す */
static amark_error_t indented_code_start(amark_block_context_t *ctx, void *user_data,
                                         amark_block_start_result_t *result)
{
    amark_node_t *node = NULL;
    amark_error_t err;

    (void)user_data;

    *result = AMARK_BLOCK_START_NONE;

    if ((amark_block_context_get_indent(ctx) < AMARK_SYNTAX_CODE_INDENT) || amark_block_context_is_blank(ctx))
    {
        return AMARK_OK;
    }

    /* 段落を中断する位置と遅延継続の可能性がある位置では、字下げ行は段落の続きになる */
    if (amark_block_context_interrupts_paragraph(ctx) || amark_block_context_maybe_lazy(ctx))
    {
        return AMARK_OK;
    }

    err = amark_node_create(AMARK_NODE_CODE_BLOCK, &node);
    if (err != AMARK_OK)
    {
        return err;
    }

    amark_syntax_skip_space_columns(ctx, AMARK_SYNTAX_CODE_INDENT);

    *result = AMARK_BLOCK_START_LEAF;

    return amark_block_context_open(ctx, &indented_code_syntax, node, NULL);
}

/* 継続の判定。字下げ 4 以上の行と空行で継続する */
static amark_error_t indented_code_continue(amark_block_context_t *ctx, amark_node_t *node, void *state,
                                            void *user_data, amark_block_continue_result_t *result)
{
    (void)node;
    (void)state;
    (void)user_data;

    if (amark_block_context_get_indent(ctx) >= AMARK_SYNTAX_CODE_INDENT)
    {
        amark_syntax_skip_space_columns(ctx, AMARK_SYNTAX_CODE_INDENT);
        *result = AMARK_BLOCK_CONTINUE_YES;
    }
    else if (amark_block_context_is_blank(ctx))
    {
        amark_block_context_skip_to_nonspace(ctx);
        *result = AMARK_BLOCK_CONTINUE_YES;
    }
    else
    {
        *result = AMARK_BLOCK_CONTINUE_NO;
    }

    return AMARK_OK;
}

/* クローズ時の処理。末尾の空行（スペースとタブだけの行）を除いて literal とする */
static amark_error_t indented_code_finalize(amark_block_context_t *ctx, amark_node_t *node, void *state,
                                            amark_slice_t content, void *user_data)
{
    size_t len = content.len;

    (void)ctx;
    (void)state;
    (void)user_data;

    /* 最後のスペース・タブ・改行でない文字を探し、その行の改行の直後までを残す */
    while ((len > 0) &&
           ((content.data[len - 1] == ' ') || (content.data[len - 1] == '\t') || (content.data[len - 1] == '\n')))
    {
        len--;
    }

    if (len == 0)
    {
        return AMARK_OK;
    }

    while ((len < content.len) && (content.data[len] != '\n'))
    {
        len++;
    }

    if (len < content.len)
    {
        len++;
    }

    return amark_node_set_literal(node, amark_slice_make(content.data, len));
}

static const amark_block_syntax_t *const indented_code_block_syntaxes[] = {&indented_code_syntax};

static const amark_extension_desc_t indented_code_desc = {
    {AMARK_SYNTAX_INDENTED_CODE_NAME, sizeof(AMARK_SYNTAX_INDENTED_CODE_NAME) - 1}, /* name */
    NULL,                                                                           /* node_kinds */
    0,                                                                              /* node_kind_count */
    indented_code_block_syntaxes,                                                   /* block_syntaxes */
    sizeof(indented_code_block_syntaxes) / sizeof(indented_code_block_syntaxes[0]), /* block_syntax_count */
    NULL,                                                                           /* inline_syntaxes */
    0,                                                                              /* inline_syntax_count */
    NULL,                                                                           /* paragraph_processors */
    0,                                                                              /* paragraph_processor_count */
    NULL,                                                                           /* postprocessors */
    0,                                                                              /* postprocessor_count */
    NULL,                                                                           /* state_create */
    NULL,                                                                           /* state_destroy */
    NULL                                                                            /* user_data */
};

amark_error_t amark_syntax_indented_code_create(amark_extension_t **ext)
{
    if (ext == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    return amark_extension_create(&indented_code_desc, ext);
}
