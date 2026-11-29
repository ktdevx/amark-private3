/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * HTML レンダラの入口: 設定の初期化と検証、レンダラの生成と破棄、描画と巻き戻し、訪問関数。描画は
 * コンテキストをスタック上に用意し（確保なし）、node-tree の振り分け走査（NodeWalk）を回す。訪問関数は
 * 走査が表から引いたフックがあればフックを、なければ組み込みの出力を呼ぶ。描画が失敗したら出力先を
 * 開始時の長さへ戻す。木は const で受け取り変更しない。可変のグローバル状態を持たない。
 */
#include "html/html_internal.h"

#include <amark/buffer.h>
#include <amark/error.h>
#include <amark/html.h>
#include <amark/memory.h>
#include <amark/node.h>

#include <stdbool.h>
#include <stddef.h>

void amark_html_options_init(amark_html_options_t *opts)
{
    if (opts == NULL)
    {
        return;
    }

    opts->allow_raw_html = false;
    opts->allow_dangerous_urls = false;
    opts->softbreak = AMARK_HTML_SOFTBREAK_NEWLINE;
}

bool amark_html_options_valid(const amark_html_options_t *opts)
{
    switch (opts->softbreak)
    {
    case AMARK_HTML_SOFTBREAK_NEWLINE:
    case AMARK_HTML_SOFTBREAK_SPACE:
    case AMARK_HTML_SOFTBREAK_HARDBREAK:
        return true;
    default:
        return false;
    }
}

amark_error_t amark_html_renderer_create(const amark_html_options_t *opts, amark_html_renderer_t **renderer)
{
    amark_html_renderer_t *created;

    if (renderer == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    if ((opts != NULL) && !amark_html_options_valid(opts))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    created = (amark_html_renderer_t *)amark_malloc(sizeof(*created));
    if (created == NULL)
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    if (opts != NULL)
    {
        created->opts = *opts;
    }
    else
    {
        amark_html_options_init(&created->opts);
    }

    amark_node_walk_table_init(&created->hooks);
    *renderer = created;

    return AMARK_OK;
}

void amark_html_renderer_destroy(amark_html_renderer_t *renderer)
{
    if (renderer == NULL)
    {
        return;
    }

    amark_node_walk_table_deinit(&renderer->hooks);
    amark_free(renderer);
}

/* 訪問関数: フックがあればフックを（元の型へ戻して）、なければ組み込みの出力を呼ぶ */
static amark_error_t html_renderer_visit(void *ctx, amark_node_walk_t *walk, const amark_node_walk_hook_t *hook)
{
    amark_html_context_t *context = (amark_html_context_t *)ctx;

    if (hook != NULL)
    {
        return ((amark_html_render_fn_t)hook->fn)(context, walk->node, walk->event, hook->user_data);
    }

    return amark_html_standard_render(context);
}

/* 検証済みの設定とフック表で root を out に描画する。失敗したら out を開始時の長さへ戻す */
static amark_error_t html_renderer_run(const amark_html_options_t *opts, const amark_node_walk_table_t *hooks,
                                       const amark_node_t *root, amark_buffer_t *out)
{
    amark_node_walk_t walk;
    amark_html_context_t context;
    amark_error_t error;

    context.opts = opts;
    context.out = out;
    context.start = out->len;
    context.walk = &walk;

    error = amark_node_walk_run(&walk, root, hooks, html_renderer_visit, &context);
    if (error != AMARK_OK)
    {
        (void)amark_buffer_truncate(out, context.start);
    }

    return error;
}

amark_error_t amark_html_renderer_render(const amark_html_renderer_t *renderer, const amark_node_t *root,
                                         amark_buffer_t *out)
{
    if ((renderer == NULL) || (root == NULL) || (out == NULL))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    return html_renderer_run(&renderer->opts, &renderer->hooks, root, out);
}

amark_error_t amark_html_render(const amark_node_t *root, const amark_html_options_t *opts, amark_buffer_t *out)
{
    amark_html_options_t defaults;
    amark_node_walk_table_t hooks;

    if ((root == NULL) || (out == NULL))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    if (opts == NULL)
    {
        amark_html_options_init(&defaults);
        opts = &defaults;
    }
    else if (!amark_html_options_valid(opts))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    /* 空のフック表は確保しない */
    amark_node_walk_table_init(&hooks);

    return html_renderer_run(opts, &hooks, root, out);
}
