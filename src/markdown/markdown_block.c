/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 標準ブロック種別の組み込み出力（MarkdownBlock）とブロックの区切り。出力は行の書き出し部（Writer）を通して
 * だけ行う。区切りは兄弟のブロックの間に保留し、次の内容を書くときにまとめて書き出す（末尾に空行を残さない）。
 */
#include "markdown/markdown_internal.h"

#include <amark/error.h>
#include <amark/node.h>
#include <amark/node_iter.h>

#include <stdbool.h>
#include <stddef.h>

/* node が list で tight なら真 */
static bool is_tight_list(const amark_node_t *node)
{
    return (amark_node_get_type(node) == AMARK_NODE_LIST) && amark_node_get_list_tight(node);
}

/* tight な文脈: ノードが item で親の list が tight、またはノードの親が item でその親の list が tight */
static bool in_tight_context(const amark_node_t *node)
{
    const amark_node_t *parent = amark_node_get_parent(node);

    if (parent == NULL)
    {
        return false;
    }

    if (amark_node_get_type(node) == AMARK_NODE_ITEM)
    {
        return is_tight_list(parent);
    }

    if (amark_node_get_type(parent) == AMARK_NODE_ITEM)
    {
        return is_tight_list(amark_node_get_parent(parent));
    }

    return false;
}

void amark_md_block_separate(amark_markdown_context_t *ctx)
{
    const amark_node_t *node = ctx->walk->node;

    /* 起点より前の兄弟との区切りは出さない。前の兄弟がなければ親の印の直後か出力の先頭 */
    if ((node == ctx->root) || (amark_node_get_previous(node) == NULL))
    {
        return;
    }

    amark_md_writer_separate(&ctx->writer, in_tight_context(node) ? 1 : 2);
}

amark_error_t amark_md_block_render(amark_markdown_context_t *ctx)
{
    const amark_node_t *node = ctx->walk->node;
    bool enter = ctx->walk->event == AMARK_NODE_ITER_ENTER;

    switch (amark_node_get_type(node))
    {
    case AMARK_NODE_DOCUMENT:
        return AMARK_OK;

    case AMARK_NODE_PARAGRAPH:
        if (enter)
        {
            amark_md_block_separate(ctx);
            ctx->wrap_enabled = ctx->renderer->opts.wrap_width > 0;
        }
        else
        {
            ctx->wrap_enabled = false;
        }

        return AMARK_OK;

    default:
        /* 他の標準ブロック種別の記法は後続の規則で加える。区切りだけを行う */
        if (enter)
        {
            amark_md_block_separate(ctx);
        }

        return AMARK_OK;
    }
}
