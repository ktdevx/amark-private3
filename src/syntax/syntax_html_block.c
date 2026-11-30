/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 規則: HTML ブロック（CommonMark 0.31.2 の 4.6 HTML blocks）。拡張名は AMARK_SYNTAX_HTML_BLOCK_NAME。
 * 記述子は本ソースの静的な定数であり、新しいノード種別を宣言せず、user_data を使わない。
 *
 * 開始（要件 5.6）: 字下げ 3 以下で、行の最初の空白でない位置からの残りが HTML ブロックの開始条件
 * （amark_syntax_html_block_start、種類 1〜7）を満たせば、種類をブロックの状態に持って HTML_BLOCK を開く。
 * 種類 7 は段落を中断しない（amark_block_context_interrupts_paragraph か、遅延継続の可能性を示す
 * amark_block_context_maybe_lazy が真なら種類 7 を調べない。遅延継続の位置の種類 7 の行は段落の続きになる）。
 * 位置を進めずに LEAF を返すため、字下げの空白を含む行全体が内容になる。種類 1〜5 で同じ行が終了条件の並びを
 * 含めば、この行で閉じる（close_after_line）。
 * 継続: 種類 6・7 は空行で継続しない（空行は内容に含まれない）。それ以外の行は位置を進めずに継続し、行の残りが
 * そのまま内容になる。種類 1〜5 は空行でも継続し、行の残りが終了条件の並びを含めばその行を加えて閉じる。
 * 遅延継続を受け付けない（外側のコンテナが継続しない行でエンジンが閉じる）。
 * クローズ（finalize）: 蓄えた行（各行の末尾に '\n'）をそのまま literal とする。
 */
#include "syntax/syntax_internal.h"

#include <amark/block_syntax.h>
#include <amark/error.h>
#include <amark/extension.h>
#include <amark/memory.h>
#include <amark/node.h>
#include <amark/node_kind.h>
#include <amark/slice.h>
#include <amark/syntax.h>

#include <stdbool.h>
#include <stddef.h>

/* HTML ブロックの字下げの上限（これを超えると HTML ブロックでない） */
#define AMARK_SYNTAX_HTML_BLOCK_MAX_INDENT 3u

/* 終了条件の並びで終わる種類の最大（6・7 は空行で終わる） */
#define AMARK_SYNTAX_HTML_BLOCK_LAST_SEQUENCE_KIND 5

/* 開いている HTML ブロックの状態 */
typedef struct html_block_state
{
    int kind; /* 開始条件の種類（1〜7） */
} html_block_state_t;

static amark_error_t html_block_start(amark_block_context_t *ctx, void *user_data, amark_block_start_result_t *result);
static amark_error_t html_block_continue(amark_block_context_t *ctx, amark_node_t *node, void *state, void *user_data,
                                         amark_block_continue_result_t *result);
static amark_error_t html_block_finalize(amark_block_context_t *ctx, amark_node_t *node, void *state,
                                         amark_slice_t content, void *user_data);
static void html_block_destroy_state(void *state, void *user_data);

static const amark_block_syntax_t html_block_syntax = {
    {"html_block", sizeof("html_block") - 1}, /* name */
    40,                                       /* priority */
    "<",                                      /* start_chars */
    AMARK_BLOCK_CONTENT_RAW,                  /* content */
    0u,                                       /* flags */
    html_block_start,                         /* start */
    html_block_continue,                      /* continue_line */
    html_block_finalize,                      /* finalize */
    NULL,                                     /* can_contain */
    NULL,                                     /* record_blank */
    html_block_destroy_state,                 /* destroy_state */
    NULL                                      /* user_data */
};

/* 種類 kind のブロックが text（1 行）で終わるなら真（種類 1〜5 の終了条件の並び） */
static bool html_block_ends_here(int kind, amark_slice_t text)
{
    return ((kind <= AMARK_SYNTAX_HTML_BLOCK_LAST_SEQUENCE_KIND) && amark_syntax_html_block_ends(kind, text));
}

/* 開始の判定。開始条件を満たせば位置を進めずに HTML_BLOCK を開き、LEAF を返す */
static amark_error_t html_block_start(amark_block_context_t *ctx, void *user_data, amark_block_start_result_t *result)
{
    html_block_state_t *state;
    amark_node_t *node = NULL;
    amark_slice_t line;
    amark_slice_t rest;
    size_t first;
    int kind;
    amark_error_t err;

    (void)user_data;

    *result = AMARK_BLOCK_START_NONE;

    if (amark_block_context_get_indent(ctx) > AMARK_SYNTAX_HTML_BLOCK_MAX_INDENT)
    {
        return AMARK_OK;
    }

    line = amark_block_context_get_line(ctx);
    first = amark_block_context_get_first_nonspace(ctx);
    rest = amark_slice_make(line.data + first, line.len - first);
    kind = amark_syntax_html_block_start(
        rest, !(amark_block_context_interrupts_paragraph(ctx) || amark_block_context_maybe_lazy(ctx)));
    if (kind == 0)
    {
        return AMARK_OK;
    }

    err = amark_node_create(AMARK_NODE_HTML_BLOCK, &node);
    if (err != AMARK_OK)
    {
        return err;
    }

    state = (html_block_state_t *)amark_malloc(sizeof(*state));
    if (state == NULL)
    {
        amark_node_destroy(node);
        return AMARK_ERROR_NO_MEMORY;
    }

    state->kind = kind;

    err = amark_block_context_open(ctx, &html_block_syntax, node, state);
    if (err != AMARK_OK)
    {
        return err;
    }

    if (html_block_ends_here(kind, rest))
    {
        amark_block_context_close_after_line(ctx);
    }

    *result = AMARK_BLOCK_START_LEAF;

    return AMARK_OK;
}

/* 継続の判定。種類 6・7 は空行で終わり、種類 1〜5 は終了条件の並びを含む行を加えて閉じる */
static amark_error_t html_block_continue(amark_block_context_t *ctx, amark_node_t *node, void *state, void *user_data,
                                         amark_block_continue_result_t *result)
{
    const html_block_state_t *html = (const html_block_state_t *)state;

    (void)node;
    (void)user_data;

    if (html->kind > AMARK_SYNTAX_HTML_BLOCK_LAST_SEQUENCE_KIND)
    {
        *result = amark_block_context_is_blank(ctx) ? AMARK_BLOCK_CONTINUE_NO : AMARK_BLOCK_CONTINUE_YES;
        return AMARK_OK;
    }

    if (html_block_ends_here(html->kind, amark_syntax_rest_of_line(ctx)))
    {
        amark_block_context_close_after_line(ctx);
    }

    *result = AMARK_BLOCK_CONTINUE_YES;

    return AMARK_OK;
}

/* クローズ時の処理。蓄えた行をそのまま literal とする */
static amark_error_t html_block_finalize(amark_block_context_t *ctx, amark_node_t *node, void *state,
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

/* ブロックの状態を解放する */
static void html_block_destroy_state(void *state, void *user_data)
{
    (void)user_data;

    amark_free(state);
}

static const amark_block_syntax_t *const html_block_block_syntaxes[] = {&html_block_syntax};

static const amark_extension_desc_t html_block_desc = {
    {AMARK_SYNTAX_HTML_BLOCK_NAME, sizeof(AMARK_SYNTAX_HTML_BLOCK_NAME) - 1}, /* name */
    NULL,                                                                     /* node_kinds */
    0,                                                                        /* node_kind_count */
    html_block_block_syntaxes,                                                /* block_syntaxes */
    sizeof(html_block_block_syntaxes) / sizeof(html_block_block_syntaxes[0]), /* block_syntax_count */
    NULL,                                                                     /* inline_syntaxes */
    0,                                                                        /* inline_syntax_count */
    NULL,                                                                     /* paragraph_processors */
    0,                                                                        /* paragraph_processor_count */
    NULL,                                                                     /* postprocessors */
    0,                                                                        /* postprocessor_count */
    NULL,                                                                     /* state_create */
    NULL,                                                                     /* state_destroy */
    NULL                                                                      /* user_data */
};

amark_error_t amark_syntax_html_block_create(amark_extension_t **ext)
{
    if (ext == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    return amark_extension_create(&html_block_desc, ext);
}
