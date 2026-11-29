/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * フックに渡すコンテキストの操作（出力・制御・参照）。出力は描画中の出力先へ直接追記し、失敗は戻り値で
 * 返す（巻き戻しは描画の入口が行う）。URL 出力・行頭保証・組み込みへの委譲は組み込みの出力（html_standard.c）
 * と同じ処理を呼ぶ。子の省略は振り分け走査に要求する。コンテキストはフックの呼び出し中だけ有効。
 */
#include "html/html_internal.h"

#include <amark/buffer.h>
#include <amark/error.h>
#include <amark/html.h>
#include <amark/slice.h>

#include <stdbool.h>
#include <stddef.h>

/* スライスの不変条件（len > 0 なら data は NULL でない）を満たせば真 */
static bool html_context_slice_valid(amark_slice_t slice)
{
    return (slice.len == 0) || (slice.data != NULL);
}

amark_error_t amark_html_context_write(amark_html_context_t *ctx, amark_slice_t raw)
{
    if ((ctx == NULL) || !html_context_slice_valid(raw))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    return amark_buffer_append(ctx->out, raw.data, raw.len);
}

amark_error_t amark_html_context_write_escaped(amark_html_context_t *ctx, amark_slice_t text)
{
    if ((ctx == NULL) || !html_context_slice_valid(text))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    return amark_html_escape(ctx->out, text);
}

amark_error_t amark_html_context_write_url(amark_html_context_t *ctx, amark_slice_t url)
{
    if ((ctx == NULL) || !html_context_slice_valid(url))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    return amark_html_standard_write_url(ctx, url);
}

amark_error_t amark_html_context_ensure_newline(amark_html_context_t *ctx)
{
    if (ctx == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    return amark_html_standard_newline(ctx);
}

void amark_html_context_skip_children(amark_html_context_t *ctx)
{
    if (ctx == NULL)
    {
        return;
    }

    /* ENTER 以外のイベントと葉での要求は振り分け走査が無視する */
    amark_node_walk_skip_children(ctx->walk);
}

amark_error_t amark_html_context_render_default(amark_html_context_t *ctx)
{
    if (ctx == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    return amark_html_standard_render(ctx);
}

const amark_html_options_t *amark_html_context_get_options(const amark_html_context_t *ctx)
{
    if (ctx == NULL)
    {
        return NULL;
    }

    return ctx->opts;
}
