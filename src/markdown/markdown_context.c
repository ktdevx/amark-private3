/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * フックに渡すコンテキストの操作（MarkdownContext: 出力・制御・参照）。出力は Writer を通して描画中の出力先へ
 * 追記し、失敗は戻り値で返す（巻き戻しは描画の入口が行う）。エスケープ・リンク先・title の書式、行頭保証・空行
 * 保証、プレフィックスは組み込みの出力と同じ処理を呼ぶ。子の省略は振り分け走査に要求する。コンテキストは
 * フックの呼び出し中だけ有効。
 *
 * フックの書き込みは組み込みの text ではないため、書いた後に last_text_char を SIZE_MAX にし（強調の計画が
 * フックの出力の文字を置き換えない）、entity_next_text_char を偽に戻す（強調の開きの直後の参照の予約を
 * フックの出力に使わない）。フックの出力に隣接する強調の区切りは再パースの保証の対象外である。
 *
 * バイトのエスケープと 1 行に収める範囲（11.11、11.12）は Writer の状態（escape_bytes、single_line）を変えるだけで
 * 確保しない。範囲の終わり（ENTER 前の状態への復帰）は訪問関数が行う（子を取りうるノードはフレームを降ろすとき、
 * 葉はフックの呼び出しの後）。
 */
#include "markdown/markdown_internal.h"

#include <amark/error.h>
#include <amark/markdown.h>
#include <amark/slice.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* スライスの不変条件（len > 0 なら data は NULL でない）を満たせば真 */
static bool context_slice_valid(amark_slice_t slice)
{
    return (slice.len == 0) || (slice.data != NULL);
}

/* フックの書き込みの前処理: 強調の開きの直後の参照の予約を取り消す */
static void hook_write_begin(amark_markdown_context_t *ctx)
{
    ctx->writer.entity_next_text_char = false;
}

/* フックの書き込みの後処理: 書いた内容を組み込みの text の文字として扱わない。err をそのまま返す */
static amark_error_t hook_write_end(amark_markdown_context_t *ctx, amark_error_t err)
{
    ctx->writer.last_text_char = SIZE_MAX;
    ctx->writer.entity_next_text_char = false;
    return err;
}

amark_error_t amark_markdown_context_write(amark_markdown_context_t *ctx, amark_slice_t raw)
{
    if ((ctx == NULL) || !context_slice_valid(raw))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    hook_write_begin(ctx);
    return hook_write_end(ctx, amark_md_writer_raw(&ctx->writer, raw.data, raw.len));
}

amark_error_t amark_markdown_context_write_escaped(amark_markdown_context_t *ctx, amark_slice_t text)
{
    if ((ctx == NULL) || !context_slice_valid(text))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    /* 後が行末か・後に link が続くかの先読みはしない（flags 0） */
    hook_write_begin(ctx);
    return hook_write_end(ctx, amark_md_escape_text(ctx, text, 0u));
}

amark_error_t amark_markdown_context_write_url(amark_markdown_context_t *ctx, amark_slice_t url)
{
    if ((ctx == NULL) || !context_slice_valid(url))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    hook_write_begin(ctx);
    return hook_write_end(ctx, amark_md_escape_url(&ctx->writer, url));
}

amark_error_t amark_markdown_context_write_title(amark_markdown_context_t *ctx, amark_slice_t title)
{
    if ((ctx == NULL) || !context_slice_valid(title))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    hook_write_begin(ctx);
    return hook_write_end(ctx, amark_md_escape_title(&ctx->writer, title));
}

amark_error_t amark_markdown_context_ensure_newline(amark_markdown_context_t *ctx)
{
    if (ctx == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    amark_md_writer_ensure(&ctx->writer, 1);
    return AMARK_OK;
}

amark_error_t amark_markdown_context_ensure_blank_line(amark_markdown_context_t *ctx)
{
    if (ctx == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    amark_md_writer_ensure(&ctx->writer, 2);
    return AMARK_OK;
}

amark_error_t amark_markdown_context_push_prefix(amark_markdown_context_t *ctx, amark_slice_t prefix)
{
    if ((ctx == NULL) || !context_slice_valid(prefix))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    /* 改行を含むプレフィックスは Writer が AMARK_ERROR_INVALID_ARGUMENT で拒否する */
    return amark_md_writer_push_prefix(&ctx->writer, prefix);
}

amark_error_t amark_markdown_context_pop_prefix(amark_markdown_context_t *ctx)
{
    if (ctx == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    /* 下限は現在のノードの ENTER 時の段数（そのノードで積んだ段だけを降ろせる） */
    return amark_md_writer_pop_prefix(&ctx->writer, ctx->node_prefix_depth);
}

void amark_markdown_context_skip_children(amark_markdown_context_t *ctx)
{
    if (ctx == NULL)
    {
        return;
    }

    /* ENTER 以外のイベントと葉での要求は振り分け走査が無視する */
    amark_node_walk_skip_children(ctx->walk);
}

amark_error_t amark_markdown_context_render_default(amark_markdown_context_t *ctx)
{
    if (ctx == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    return amark_md_standard_render(ctx);
}

const amark_markdown_options_t *amark_markdown_context_get_options(const amark_markdown_context_t *ctx)
{
    if (ctx == NULL)
    {
        return NULL;
    }

    return &ctx->renderer->opts;
}

amark_error_t amark_markdown_context_push_byte_escape(amark_markdown_context_t *ctx, char c)
{
    unsigned char b = (unsigned char)c;

    if ((ctx == NULL) || !amark_md_ascii_punctuation(b))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    /* 集合に加えるだけで確保しない。ノードの処理の後に訪問関数が ENTER 前の集合へ戻す */
    ctx->writer.escape_bytes[b >> 6] |= ((uint64_t)1u) << (b & 63u);
    return AMARK_OK;
}

amark_error_t amark_markdown_context_push_single_line(amark_markdown_context_t *ctx)
{
    if (ctx == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    /* 折り返し候補を作らず（wrap_enabled）、既にある候補でも折り返さない（Writer の single_line） */
    ctx->writer.single_line = true;
    ctx->wrap_enabled = false;
    return AMARK_OK;
}
