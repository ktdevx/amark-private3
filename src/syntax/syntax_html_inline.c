/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 規則: 生 HTML（CommonMark 0.31.2 の 6.6 Raw HTML）。拡張名は AMARK_SYNTAX_HTML_INLINE_NAME。
 * 記述子は本ソースの静的な定数であり、新しいノード種別を宣言せず、user_data を使わない。
 *
 * 現在の位置の `<` から HtmlScan（amark_syntax_scan_html_inline）で開きタグ、閉じタグ、コメント、処理命令、
 * 宣言、CDATA のいずれかが成立すれば、その範囲をそのまま literal とする HTML_INLINE を置く（要件 6.7）。
 * 成立しなければ処理せず、`<` はテキストになる。同じトリガーのオートリンク（優先順位 10）が先に試される。
 *
 * 内容ごとの記憶（要件 9.1）: 拡張の解析状態に HtmlScan の閉じの並びの記憶（amark_syntax_html_memo_t）を
 * 持ち、amark_inline_context_get_block が最後に見たインライン対象と異なれば amark_syntax_html_memo_init で
 * やり直す（parser-core の契約: 対象は 1 つずつ最後まで解析され、対象ごとにノードが異なる。Cross-Spec
 * Change Note C3）。閉じのない `<!--` などの連続でも、同じ内容の閉じの探索を繰り返さない。
 */
#include <amark/inline_syntax.h>
#include <amark/error.h>
#include <amark/extension.h>
#include <amark/memory.h>
#include <amark/node.h>
#include <amark/node_kind.h>
#include <amark/slice.h>
#include <amark/syntax.h>
#include "syntax/syntax_internal.h"

#include <stdbool.h>
#include <stddef.h>

/* 解析ごとの状態 */
typedef struct html_inline_state
{
    const amark_node_t *block;     /* 最後に見たインライン対象（NULL なら未設定） */
    amark_syntax_html_memo_t memo; /* block の内容に対する閉じの並びの記憶 */
} html_inline_state_t;

/* インラインの解析。現在の位置は `<` */
static amark_error_t html_inline_parse(amark_inline_context_t *ctx, void *user_data, bool *handled)
{
    html_inline_state_t *state = (html_inline_state_t *)amark_inline_context_get_state(ctx);
    amark_slice_t content = amark_inline_context_get_content(ctx);
    size_t offset = amark_inline_context_get_offset(ctx);
    const amark_node_t *block = amark_inline_context_get_block(ctx);
    amark_node_t *node = NULL;
    size_t len;
    amark_error_t err;

    (void)user_data;

    *handled = false;

    if (state->block != block)
    {
        amark_syntax_html_memo_init(&state->memo);
        state->block = block;
    }

    len = amark_syntax_scan_html_inline(content, offset, &state->memo);
    if (len == 0u)
    {
        return AMARK_OK;
    }

    err = amark_node_create(AMARK_NODE_HTML_INLINE, &node);
    if (err != AMARK_OK)
    {
        return err;
    }

    err = amark_node_set_literal(node, amark_slice_make(content.data + offset, len));
    if (err != AMARK_OK)
    {
        amark_node_destroy(node);

        return err;
    }

    err = amark_inline_context_append_node(ctx, node);
    if (err != AMARK_OK)
    {
        return err;
    }

    amark_inline_context_advance(ctx, len);
    *handled = true;

    return AMARK_OK;
}

/* 解析ごとの状態の生成 */
static amark_error_t html_inline_state_create(void **state, void *user_data)
{
    html_inline_state_t *html;

    (void)user_data;

    html = (html_inline_state_t *)amark_malloc(sizeof(*html));
    if (html == NULL)
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    html->block = NULL;
    amark_syntax_html_memo_init(&html->memo);
    *state = html;

    return AMARK_OK;
}

/* 解析ごとの状態の後片付け */
static void html_inline_state_destroy(void *state, void *user_data)
{
    (void)user_data;

    amark_free(state);
}

static const amark_inline_syntax_t html_inline_syntax = {
    {"html_inline", sizeof("html_inline") - 1}, /* name */
    20,                                         /* priority */
    "<",                                        /* triggers */
    html_inline_parse,                          /* parse */
    NULL                                        /* user_data */
};

static const amark_inline_syntax_t *const html_inline_inline_syntaxes[] = {&html_inline_syntax};

static const amark_extension_desc_t html_inline_desc = {
    {AMARK_SYNTAX_HTML_INLINE_NAME, sizeof(AMARK_SYNTAX_HTML_INLINE_NAME) - 1},   /* name */
    NULL,                                                                         /* node_kinds */
    0,                                                                            /* node_kind_count */
    NULL,                                                                         /* block_syntaxes */
    0,                                                                            /* block_syntax_count */
    html_inline_inline_syntaxes,                                                  /* inline_syntaxes */
    sizeof(html_inline_inline_syntaxes) / sizeof(html_inline_inline_syntaxes[0]), /* inline_syntax_count */
    NULL,                                                                         /* paragraph_processors */
    0,                                                                            /* paragraph_processor_count */
    NULL,                                                                         /* postprocessors */
    0,                                                                            /* postprocessor_count */
    html_inline_state_create,                                                     /* state_create */
    html_inline_state_destroy,                                                    /* state_destroy */
    NULL                                                                          /* user_data */
};

amark_error_t amark_syntax_html_inline_create(amark_extension_t **ext)
{
    if (ext == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    return amark_extension_create(&html_inline_desc, ext);
}
