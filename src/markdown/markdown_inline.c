/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 標準インライン種別の組み込み出力（MarkdownInline）。出力は行の書き出し部（Writer）を通してだけ行う。
 */
#include "markdown/markdown_internal.h"

#include <amark/error.h>
#include <amark/node.h>
#include <amark/slice.h>

amark_error_t amark_md_inline_render(amark_markdown_context_t *ctx)
{
    const amark_node_t *node = ctx->walk->node;
    amark_slice_t literal;

    switch (amark_node_get_type(node))
    {
    case AMARK_NODE_TEXT:
        /* 組み込みの text として書く（文脈依存のエスケープは符号化の規則で加える） */
        literal = amark_node_get_literal(node);
        return amark_md_writer_text(&ctx->writer, literal.data, literal.len);

    default:
        /* 他の標準インライン種別の記法は後続の規則で加える */
        return AMARK_OK;
    }
}
