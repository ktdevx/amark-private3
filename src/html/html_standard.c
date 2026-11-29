/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 標準種別の組み込みの HTML 出力（設計の「組み込み出力の表」）。現在の (ノード, イベント) について
 * 出力先へ直接追記し、失敗は戻り値で返す（巻き戻しは描画の入口が行う）。行頭保証（cr）はこの描画で
 * 出力した内容だけを見る。拡張種別は自身のマークアップを出さない（子は走査が通常どおり訪問する）。
 * 表に出力の定義がない種別は何も出さない。
 */
#include "html/html_internal.h"

#include <amark/buffer.h>
#include <amark/error.h>
#include <amark/html.h>
#include <amark/node.h>
#include <amark/node_iter.h>
#include <amark/node_kind.h>
#include <amark/slice.h>

#include <stddef.h>

/* 固定の文字列を追記する */
#define HTML_WRITE_LITERAL(ctx, s) amark_buffer_append((ctx)->out, (s), sizeof(s) - 1)

amark_error_t amark_html_standard_newline(amark_html_context_t *ctx)
{
    const amark_buffer_t *out = ctx->out;

    if ((out->len > ctx->start) && (out->data[out->len - 1] != '\n'))
    {
        return amark_buffer_append_char(ctx->out, '\n');
    }

    return AMARK_OK;
}

/* paragraph: ENTER で cr と <p>、EXIT で </p> と改行 */
static amark_error_t html_standard_paragraph(amark_html_context_t *ctx, amark_node_iter_event_t event)
{
    amark_error_t error;

    if (event == AMARK_NODE_ITER_EXIT)
    {
        return HTML_WRITE_LITERAL(ctx, "</p>\n");
    }

    error = amark_html_standard_newline(ctx);
    if (error != AMARK_OK)
    {
        return error;
    }

    return HTML_WRITE_LITERAL(ctx, "<p>");
}

amark_error_t amark_html_standard_render(amark_html_context_t *ctx)
{
    const amark_node_t *node = ctx->walk->node;
    amark_node_iter_event_t event = ctx->walk->event;

    switch (amark_node_get_type(node))
    {
    case AMARK_NODE_PARAGRAPH:
        return html_standard_paragraph(ctx, event);

    case AMARK_NODE_TEXT:
        return amark_html_escape(ctx->out, amark_node_get_literal(node));

    case AMARK_NODE_DOCUMENT:
    case AMARK_NODE_EXTENSION:
    default:
        /* document と拡張種別は自身のマークアップを出さない */
        return AMARK_OK;
    }
}
