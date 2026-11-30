/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 規則: フェンスコードブロック（CommonMark 0.31.2 の 4.5 Fenced code blocks）。拡張名は AMARK_SYNTAX_FENCED_CODE_NAME。
 * 記述子は本ソースの静的な定数であり、新しいノード種別を宣言せず、user_data を使わない。
 *
 * 開始（要件 5.5）: 字下げ 3 以下の 3 個以上の `` ` `` または `~` の並び（開きのフェンス）で始まる行なら、並びの
 * 後の行の残りの前後のスペース・タブを除いたものを info とする。`` ` `` のフェンスで info が `` ` `` を含めば
 * フェンスでない。info のバックスラッシュエスケープと文字参照を amark_syntax_unescape で一時バッファに解決して
 * （失敗すればバッファを捨てて解析の失敗として返す）CODE_BLOCK の info に設定し、フェンスの文字・長さ・開きの
 * 字下げをブロックの状態に持って開き、行全体を処理済みとする（LINE_DONE）。段落を中断できる。
 * 継続: 字下げ 3 以下で、開きと同じ文字の開き以上の長さの並びの後がスペース・タブだけの行（閉じのフェンス）なら
 * 行を消費して閉じる（CLOSE）。それ以外の行は開きの字下げの桁数までの空白を読み飛ばして（タブは部分的に
 * 消費される）継続し、行の残りが内容になる。閉じのフェンスがなければ、外側のコンテナが継続しない行か文書の
 * 終わりでエンジンが閉じる（遅延継続を受け付けない）。
 * クローズ（finalize）: 蓄えた行（各行の末尾に '\n'）をそのまま literal とする。空行を「最後の行が空行」として
 * 記録しない（record_blank は偽）。
 */
#include "syntax/syntax_internal.h"

#include <amark/block_syntax.h>
#include <amark/buffer.h>
#include <amark/error.h>
#include <amark/extension.h>
#include <amark/memory.h>
#include <amark/node.h>
#include <amark/node_kind.h>
#include <amark/slice.h>
#include <amark/syntax.h>

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

/* フェンスの記号の最小の個数 */
#define AMARK_SYNTAX_FENCE_MIN_LENGTH 3u

/* フェンスの字下げの上限（これを超えるとフェンスでない） */
#define AMARK_SYNTAX_FENCE_MAX_INDENT 3u

/* 開いているフェンスコードの状態 */
typedef struct fenced_code_state
{
    char fence_char;     /* '`' か '~' */
    size_t fence_length; /* 開きのフェンスの記号の個数 */
    size_t fence_indent; /* 開きのフェンスの字下げの桁数（内容の行から除く上限） */
} fenced_code_state_t;

static amark_error_t fenced_code_start(amark_block_context_t *ctx, void *user_data, amark_block_start_result_t *result);
static amark_error_t fenced_code_continue(amark_block_context_t *ctx, amark_node_t *node, void *state, void *user_data,
                                          amark_block_continue_result_t *result);
static amark_error_t fenced_code_finalize(amark_block_context_t *ctx, amark_node_t *node, void *state,
                                          amark_slice_t content, void *user_data);
static bool fenced_code_record_blank(const amark_node_t *node, void *state, void *user_data);
static void fenced_code_destroy_state(void *state, void *user_data);

static const amark_block_syntax_t fenced_code_syntax = {
    {"fenced_code", sizeof("fenced_code") - 1}, /* name */
    30,                                         /* priority */
    "`~",                                       /* start_chars */
    AMARK_BLOCK_CONTENT_RAW,                    /* content */
    0u,                                         /* flags */
    fenced_code_start,                          /* start */
    fenced_code_continue,                       /* continue_line */
    fenced_code_finalize,                       /* finalize */
    NULL,                                       /* can_contain */
    fenced_code_record_blank,                   /* record_blank */
    fenced_code_destroy_state,                  /* destroy_state */
    NULL                                        /* user_data */
};

static bool fenced_code_is_space(char c)
{
    return ((c == ' ') || (c == '\t'));
}

/* text の前後のスペース・タブを除く */
static amark_slice_t fenced_code_trim(amark_slice_t text)
{
    size_t first = 0;
    size_t last = text.len;

    while ((first < last) && fenced_code_is_space(text.data[first]))
    {
        first++;
    }

    while ((last > first) && fenced_code_is_space(text.data[last - 1]))
    {
        last--;
    }

    if (first == last)
    {
        return amark_slice_make(NULL, 0);
    }

    return amark_slice_make(text.data + first, last - first);
}

/* text の先頭から続く c の個数 */
static size_t fenced_code_count_run(amark_slice_t text, char c)
{
    size_t count = 0;

    while ((count < text.len) && (text.data[count] == c))
    {
        count++;
    }

    return count;
}

/*
 * info（前後の空白を除いた生の文字列）のエスケープと文字参照を一時バッファに解決して node の info に設定する。
 * 解決に失敗すれば途中までの内容を捨ててそのエラーを返す
 */
static amark_error_t fenced_code_set_info(amark_node_t *node, amark_slice_t raw)
{
    amark_buffer_t info;
    amark_error_t err;

    if (raw.len == 0)
    {
        return AMARK_OK;
    }

    amark_buffer_init(&info);

    err = amark_syntax_unescape(raw, &info);
    if ((err == AMARK_OK) && (info.len > 0))
    {
        err = amark_node_set_info(node, amark_buffer_as_slice(&info));
    }

    amark_buffer_deinit(&info);

    return err;
}

/* 開始の判定。開きのフェンスなら CODE_BLOCK を開き、info を設定して LINE_DONE を返す */
static amark_error_t fenced_code_start(amark_block_context_t *ctx, void *user_data, amark_block_start_result_t *result)
{
    fenced_code_state_t *state;
    amark_node_t *node = NULL;
    amark_slice_t rest;
    amark_slice_t info;
    size_t indent;
    size_t length;
    char fence_char;
    amark_error_t err;

    (void)user_data;

    *result = AMARK_BLOCK_START_NONE;

    indent = amark_block_context_get_indent(ctx);
    if (indent > AMARK_SYNTAX_FENCE_MAX_INDENT)
    {
        return AMARK_OK;
    }

    amark_block_context_skip_to_nonspace(ctx);
    rest = amark_syntax_rest_of_line(ctx);
    if ((rest.len == 0) || ((rest.data[0] != '`') && (rest.data[0] != '~')))
    {
        return AMARK_OK;
    }

    fence_char = rest.data[0];
    length = fenced_code_count_run(rest, fence_char);
    if (length < AMARK_SYNTAX_FENCE_MIN_LENGTH)
    {
        return AMARK_OK;
    }

    info = fenced_code_trim(amark_slice_make(rest.data + length, rest.len - length));
    if ((fence_char == '`') && (info.len > 0) && (memchr(info.data, '`', info.len) != NULL))
    {
        return AMARK_OK;
    }

    err = amark_node_create(AMARK_NODE_CODE_BLOCK, &node);
    if (err != AMARK_OK)
    {
        return err;
    }

    err = fenced_code_set_info(node, info);
    if (err != AMARK_OK)
    {
        amark_node_destroy(node);
        return err;
    }

    state = (fenced_code_state_t *)amark_malloc(sizeof(*state));
    if (state == NULL)
    {
        amark_node_destroy(node);
        return AMARK_ERROR_NO_MEMORY;
    }

    state->fence_char = fence_char;
    state->fence_length = length;
    state->fence_indent = indent;

    *result = AMARK_BLOCK_START_LINE_DONE;

    return amark_block_context_open(ctx, &fenced_code_syntax, node, state);
}

/* 現在位置からの行が state のフェンスを閉じるフェンスなら真。位置は変えない */
static bool fenced_code_is_closing(const amark_block_context_t *ctx, const fenced_code_state_t *state)
{
    amark_slice_t line = amark_block_context_get_line(ctx);
    size_t first = amark_block_context_get_first_nonspace(ctx);
    amark_slice_t rest;
    size_t length;

    if (amark_block_context_get_indent(ctx) > AMARK_SYNTAX_FENCE_MAX_INDENT)
    {
        return false;
    }

    rest = amark_slice_make(line.data + first, line.len - first);
    length = fenced_code_count_run(rest, state->fence_char);
    if (length < state->fence_length)
    {
        return false;
    }

    return (fenced_code_trim(amark_slice_make(rest.data + length, rest.len - length)).len == 0);
}

/* 継続の判定。閉じのフェンスなら CLOSE、それ以外は開きの字下げまでの空白を読み飛ばして継続する */
static amark_error_t fenced_code_continue(amark_block_context_t *ctx, amark_node_t *node, void *state, void *user_data,
                                          amark_block_continue_result_t *result)
{
    const fenced_code_state_t *fence = (const fenced_code_state_t *)state;

    (void)node;
    (void)user_data;

    if (fenced_code_is_closing(ctx, fence))
    {
        *result = AMARK_BLOCK_CONTINUE_CLOSE;
        return AMARK_OK;
    }

    amark_syntax_skip_space_columns(ctx, fence->fence_indent);
    *result = AMARK_BLOCK_CONTINUE_YES;

    return AMARK_OK;
}

/* クローズ時の処理。蓄えた行をそのまま literal とする */
static amark_error_t fenced_code_finalize(amark_block_context_t *ctx, amark_node_t *node, void *state,
                                          amark_slice_t content, void *user_data)
{
    (void)ctx;
    (void)state;
    (void)user_data;

    if (content.len == 0)
    {
        return AMARK_OK;
    }

    return amark_node_set_literal(node, content);
}

/* 空行を「最後の行が空行」として記録しない（リストの tight の判定でコードの中の空行を数えない） */
static bool fenced_code_record_blank(const amark_node_t *node, void *state, void *user_data)
{
    (void)node;
    (void)state;
    (void)user_data;

    return false;
}

/* ブロックの状態を解放する */
static void fenced_code_destroy_state(void *state, void *user_data)
{
    (void)user_data;

    amark_free(state);
}

static const amark_block_syntax_t *const fenced_code_block_syntaxes[] = {&fenced_code_syntax};

static const amark_extension_desc_t fenced_code_desc = {
    {AMARK_SYNTAX_FENCED_CODE_NAME, sizeof(AMARK_SYNTAX_FENCED_CODE_NAME) - 1}, /* name */
    NULL,                                                                       /* node_kinds */
    0,                                                                          /* node_kind_count */
    fenced_code_block_syntaxes,                                                 /* block_syntaxes */
    sizeof(fenced_code_block_syntaxes) / sizeof(fenced_code_block_syntaxes[0]), /* block_syntax_count */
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

amark_error_t amark_syntax_fenced_code_create(amark_extension_t **ext)
{
    if (ext == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    return amark_extension_create(&fenced_code_desc, ext);
}
