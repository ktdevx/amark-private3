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
#include <amark/node_kind.h>
#include <amark/slice.h>

#include <stdbool.h>
#include <stddef.h>

/* フックのない拡張インライン種別か（自身の記法を出さないため、後続の判定は 1 段上へ進める） */
static bool is_transparent_inline(const amark_markdown_context_t *ctx, const amark_node_t *node)
{
    const amark_node_kind_t *kind = amark_node_get_kind(node);

    return (amark_node_kind_get_type(kind) == AMARK_NODE_EXTENSION) &&
           (amark_node_kind_get_category(kind) != AMARK_NODE_CATEGORY_BLOCK) &&
           (amark_node_walk_table_find(&ctx->renderer->hooks, kind) == NULL);
}

/*
 * text の後に続く出力の判定（エスケープの flags）。文書順で次に出力されうるノードを探す: 空の text は飛ばし、
 * フックのない拡張インラインは自身の記法を出さないため子へ下り（子がなければ飛ばし）、兄弟が尽きたら親が
 * フックのない拡張インラインなら 1 段上で続ける。親がブロック（または起点に達した）なら行末。見つかったノードが
 * soft break / line break なら行末、link なら link が続く
 */
static unsigned text_flags(const amark_markdown_context_t *ctx, const amark_node_t *node)
{
    const amark_node_t *next;
    const amark_node_t *parent;
    amark_node_type_t type;

    for (;;)
    {
        if (node == ctx->root)
        {
            return AMARK_MD_ESCAPE_LINE_END;
        }

        next = amark_node_get_next(node);
        if (next == NULL)
        {
            parent = amark_node_get_parent(node);
            if ((parent == NULL) ||
                (amark_node_kind_get_category(amark_node_get_kind(parent)) == AMARK_NODE_CATEGORY_BLOCK))
            {
                return AMARK_MD_ESCAPE_LINE_END;
            }

            if (!is_transparent_inline(ctx, parent))
            {
                return 0u;
            }

            node = parent;
            continue;
        }

        /* フックのない拡張インラインは自身の記法を出さないため、最初の子の連鎖を下りる */
        while (is_transparent_inline(ctx, next) && (amark_node_get_first_child(next) != NULL))
        {
            next = amark_node_get_first_child(next);
        }

        if (is_transparent_inline(ctx, next) ||
            ((amark_node_get_type(next) == AMARK_NODE_TEXT) && (amark_node_get_literal(next).len == 0)))
        {
            /* 何も出力しないノード（子のない拡張インライン、空の text）はその後ろから判定を続ける */
            node = next;
            continue;
        }

        type = amark_node_get_type(next);
        if ((type == AMARK_NODE_SOFT_BREAK) || (type == AMARK_NODE_LINE_BREAK))
        {
            return AMARK_MD_ESCAPE_LINE_END;
        }

        return (type == AMARK_NODE_LINK) ? AMARK_MD_ESCAPE_BEFORE_LINK : 0u;
    }
}

amark_error_t amark_md_inline_render(amark_markdown_context_t *ctx)
{
    const amark_node_t *node = ctx->walk->node;
    amark_slice_t literal;

    switch (amark_node_get_type(node))
    {
    case AMARK_NODE_TEXT:
        /* 文脈依存のエスケープを適用して組み込みの text として書く（4.1） */
        literal = amark_node_get_literal(node);
        if (literal.len == 0)
        {
            /* 空の text は何も書かない（後続の判定の先読みもしない。連続する空の text で 2 乗にならない） */
            return AMARK_OK;
        }

        return amark_md_escape_text(ctx, literal, text_flags(ctx, node));

    case AMARK_NODE_SOFT_BREAK:
        /* ATX 見出しの中では行を分けられないため数値文字参照にする（9.6）。それ以外は行末処理（4.2） */
        if (ctx->in_atx_heading)
        {
            return amark_md_writer_entity(&ctx->writer, 0x0Au);
        }

        return amark_md_writer_newline(&ctx->writer);

    default:
        /* 他の標準インライン種別の記法は後続の規則で加える */
        return AMARK_OK;
    }
}
