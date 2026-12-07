/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 出力の結び付け HtmlBinding: 方言に入っている GFM の規則の HTML 出力を、HTML レンダラ（amark/html.h）のフックとして
 * 登録する（amark/syntax_html.h）。
 *
 * 出力は GFM 仕様の例と同じ改行の位置で書く:
 *   table             ENTER: 改行の確保、"<table>\n"  EXIT: "</table>\n"
 *   table_row（ヘッダ行） ENTER: "<thead>\n<tr>\n"  EXIT: "</tr>\n</thead>\n"、次の兄弟があれば続けて "<tbody>\n"
 *   table_row（データ行） ENTER: "<tr>\n"            EXIT: "</tr>\n"、次の兄弟がなければ続けて "</tbody>\n"
 *   table_cell        ENTER: ヘッダ行なら "<th"、そうでなければ "<td"、揃えの属性、">"  EXIT: "</th>\n" か "</td>\n"
 *   strikethrough     ENTER: "<del>"  EXIT: "</del>"
 *   task_list_marker  ENTER（葉）: チェックボックスの <input> とスペース 1 個（GFM 仕様の例の属性の並び）
 *   strong（strong_merge）  親が strong なら何も書かない。そうでなければ既定の出力
 *   html_inline、html_block（tagfilter）  生 HTML を許可していなければ既定の出力。許可していれば、html_inline は
 *     literal の先頭だけ、html_block は literal の中のすべての '<' を照合し、照合した '<' を "&lt;" に、それ以外を
 *     そのまま書く。html_block は前後で改行を確保する（既定の出力と同じ位置）
 * データ行がなければ <tbody> は出ず、行のない表は "<table>\n</table>\n" になる。<tbody> の開閉は木の兄弟関係で
 * 決まるので、table 以外（table_row など）を根とする部分木を描画すると開閉が対にならないことがある（table を根と
 * する前提）。セルと取り消し線の子は html-renderer の組み込みの出力がそのまま書く（既定のエスケープと出力設定）。
 *
 * フックは静的な関数で user_data を使わず、描画ごとの状態を持たない。ヘッダ行かどうか、次の兄弟の有無、セルの揃え、
 * チェック状態は木から定数時間で読む。本モジュールは可変のグローバル状態を持たない。
 */
#include "syntax/syntax_internal.h"

#include <amark/dialect.h>
#include <amark/error.h>
#include <amark/html.h>
#include <amark/node.h>
#include <amark/node_iter.h>
#include <amark/node_kind.h>
#include <amark/slice.h>
#include <amark/syntax.h>
#include <amark/syntax_html.h>
#include <amark/syntax_node.h>

#include <stdbool.h>
#include <stddef.h>

/* 文字列リテラルの slice */
#define HTML_SLICE(s) amark_slice_make((s), sizeof(s) - 1)

/* 文字列リテラル s を出力する */
#define HTML_WRITE(ctx, s) amark_html_context_write((ctx), HTML_SLICE(s))

/* ---- 表 ---- */

static amark_error_t html_table(amark_html_context_t *ctx, const amark_node_t *node, amark_node_iter_event_t event,
                                void *user_data)
{
    amark_error_t err;

    (void)node;
    (void)user_data;

    if (event == AMARK_NODE_ITER_EXIT)
    {
        return HTML_WRITE(ctx, "</table>\n");
    }

    err = amark_html_context_ensure_newline(ctx);
    if (err != AMARK_OK)
    {
        return err;
    }

    return HTML_WRITE(ctx, "<table>\n");
}

static amark_error_t html_table_row(amark_html_context_t *ctx, const amark_node_t *node, amark_node_iter_event_t event,
                                    void *user_data)
{
    bool header = amark_syntax_table_row_is_header(node);
    bool has_next = (amark_node_get_next(node) != NULL);
    amark_error_t err;

    (void)user_data;

    if (event == AMARK_NODE_ITER_ENTER)
    {
        return header ? HTML_WRITE(ctx, "<thead>\n<tr>\n") : HTML_WRITE(ctx, "<tr>\n");
    }

    if (header)
    {
        err = HTML_WRITE(ctx, "</tr>\n</thead>\n");
        if ((err == AMARK_OK) && has_next)
        {
            err = HTML_WRITE(ctx, "<tbody>\n");
        }
        return err;
    }

    err = HTML_WRITE(ctx, "</tr>\n");
    if ((err == AMARK_OK) && !has_next)
    {
        err = HTML_WRITE(ctx, "</tbody>\n");
    }
    return err;
}

/* 揃えの属性（先頭の空白を含む）。揃えがなければ空 */
static amark_slice_t html_alignment_attribute(amark_syntax_table_alignment_t alignment)
{
    switch (alignment)
    {
    case AMARK_SYNTAX_TABLE_ALIGN_LEFT:
        return HTML_SLICE(" align=\"left\"");
    case AMARK_SYNTAX_TABLE_ALIGN_RIGHT:
        return HTML_SLICE(" align=\"right\"");
    case AMARK_SYNTAX_TABLE_ALIGN_CENTER:
        return HTML_SLICE(" align=\"center\"");
    case AMARK_SYNTAX_TABLE_ALIGN_NONE:
    default:
        return amark_slice_make(NULL, 0);
    }
}

static amark_error_t html_table_cell(amark_html_context_t *ctx, const amark_node_t *node, amark_node_iter_event_t event,
                                     void *user_data)
{
    bool header = amark_syntax_table_row_is_header(amark_node_get_parent(node));
    amark_error_t err;

    (void)user_data;

    if (event == AMARK_NODE_ITER_EXIT)
    {
        return header ? HTML_WRITE(ctx, "</th>\n") : HTML_WRITE(ctx, "</td>\n");
    }

    err = header ? HTML_WRITE(ctx, "<th") : HTML_WRITE(ctx, "<td");
    if (err == AMARK_OK)
    {
        err = amark_html_context_write(ctx, html_alignment_attribute(amark_syntax_table_cell_get_alignment(node)));
    }
    if (err == AMARK_OK)
    {
        err = HTML_WRITE(ctx, ">");
    }
    return err;
}

/* ---- 取り消し線 ---- */

static amark_error_t html_strikethrough(amark_html_context_t *ctx, const amark_node_t *node,
                                        amark_node_iter_event_t event, void *user_data)
{
    (void)node;
    (void)user_data;

    return (event == AMARK_NODE_ITER_ENTER) ? HTML_WRITE(ctx, "<del>") : HTML_WRITE(ctx, "</del>");
}

/* ---- タスクのマーカー ---- */

/* 葉の種別なので ENTER でだけ呼ばれる（仕様の解釈の記録: チェックボックスの HTML は GFM 仕様の例に合わせる） */
static amark_error_t html_task_list_marker(amark_html_context_t *ctx, const amark_node_t *node,
                                           amark_node_iter_event_t event, void *user_data)
{
    (void)user_data;

    if (event != AMARK_NODE_ITER_ENTER)
    {
        return AMARK_OK;
    }

    return amark_syntax_task_list_marker_is_checked(node)
               ? HTML_WRITE(ctx, "<input checked=\"\" disabled=\"\" type=\"checkbox\"> ")
               : HTML_WRITE(ctx, "<input disabled=\"\" type=\"checkbox\"> ");
}

/* ---- 入れ子の strong ---- */

/* 親が strong である strong のタグを出さない（仕様の解釈の記録: 入れ子の strong）。子は通常どおり出力される */
static amark_error_t html_strong_merge(amark_html_context_t *ctx, const amark_node_t *node,
                                       amark_node_iter_event_t event, void *user_data)
{
    const amark_node_t *parent = amark_node_get_parent(node);

    (void)event;
    (void)user_data;

    if ((parent != NULL) && (amark_node_get_type(parent) == AMARK_NODE_STRONG))
    {
        return AMARK_OK;
    }

    return amark_html_context_render_default(ctx);
}

/* ---- tagfilter ---- */

/*
 * literal を書く。照合する位置（all_positions が偽なら先頭だけ、真ならすべての '<'）で tagfilter の対象のタグが
 * 始まれば、その '<' を "&lt;" に置き換える
 */
static amark_error_t html_write_filtered(amark_html_context_t *ctx, amark_slice_t literal, bool all_positions)
{
    size_t start = 0;
    size_t i;
    amark_error_t err;

    for (i = 0; i < literal.len; i++)
    {
        if ((i > 0) && !all_positions)
        {
            break;
        }
        if (!amark_syntax_tagfilter_matches(literal, i))
        {
            continue;
        }

        err = amark_html_context_write(ctx, amark_slice_make(literal.data + start, i - start));
        if (err == AMARK_OK)
        {
            err = HTML_WRITE(ctx, "&lt;");
        }
        if (err != AMARK_OK)
        {
            return err;
        }
        start = i + 1;
    }

    if (start == literal.len)
    {
        return AMARK_OK;
    }
    return amark_html_context_write(ctx, amark_slice_make(literal.data + start, literal.len - start));
}

/* 生 HTML を許可した設定か */
static bool html_raw_allowed(const amark_html_context_t *ctx)
{
    const amark_html_options_t *opts = amark_html_context_get_options(ctx);

    return (opts != NULL) && opts->allow_raw_html;
}

/* 葉の種別なので ENTER でだけ呼ばれる。インラインの生 HTML は 1 つのタグなので先頭だけを照合する */
static amark_error_t html_tagfilter_inline(amark_html_context_t *ctx, const amark_node_t *node,
                                           amark_node_iter_event_t event, void *user_data)
{
    (void)event;
    (void)user_data;

    if (!html_raw_allowed(ctx))
    {
        return amark_html_context_render_default(ctx);
    }

    return html_write_filtered(ctx, amark_node_get_literal(node), false);
}

/* 葉の種別なので ENTER でだけ呼ばれる。HTML ブロックは中のすべての '<' を照合する（cmark-gfm と同じ） */
static amark_error_t html_tagfilter_block(amark_html_context_t *ctx, const amark_node_t *node,
                                          amark_node_iter_event_t event, void *user_data)
{
    amark_error_t err;

    (void)event;
    (void)user_data;

    if (!html_raw_allowed(ctx))
    {
        return amark_html_context_render_default(ctx);
    }

    err = amark_html_context_ensure_newline(ctx);
    if (err == AMARK_OK)
    {
        err = html_write_filtered(ctx, amark_node_get_literal(node), true);
    }
    if (err == AMARK_OK)
    {
        err = amark_html_context_ensure_newline(ctx);
    }
    return err;
}

/* ---- 登録 ---- */

/* 種別とフックの組。type が AMARK_NODE_EXTENSION なら方言の種別名 kind_name の種別、そうでなければ標準種別 */
typedef struct html_kind_hook
{
    amark_node_type_t type;
    const char *kind_name;
    size_t kind_name_len;
    amark_html_render_fn_t render;
} html_kind_hook_t;

/* 拡張名と、その拡張が方言に入っているときに登録する種別のフックの並び */
typedef struct html_rule_hooks
{
    const char *extension_name;
    size_t extension_name_len;
    const html_kind_hook_t *hooks;
    size_t hook_count;
} html_rule_hooks_t;

#define HTML_NAME(s) (s), (sizeof(s) - 1)

/* 拡張の種別名 s の種別 */
#define HTML_EXTENSION_KIND(s) AMARK_NODE_EXTENSION, HTML_NAME(s)

/* 標準種別 t */
#define HTML_STANDARD_KIND(t) (t), NULL, 0

static const html_kind_hook_t html_table_hooks[] = {
    {HTML_EXTENSION_KIND(AMARK_SYNTAX_TABLE_KIND_NAME), html_table},
    {HTML_EXTENSION_KIND(AMARK_SYNTAX_TABLE_ROW_KIND_NAME), html_table_row},
    {HTML_EXTENSION_KIND(AMARK_SYNTAX_TABLE_CELL_KIND_NAME), html_table_cell},
};

static const html_kind_hook_t html_strikethrough_hooks[] = {
    {HTML_EXTENSION_KIND(AMARK_SYNTAX_STRIKETHROUGH_KIND_NAME), html_strikethrough},
};

static const html_kind_hook_t html_task_list_item_hooks[] = {
    {HTML_EXTENSION_KIND(AMARK_SYNTAX_TASK_LIST_MARKER_KIND_NAME), html_task_list_marker},
};

static const html_kind_hook_t html_tagfilter_hooks[] = {
    {HTML_STANDARD_KIND(AMARK_NODE_HTML_INLINE), html_tagfilter_inline},
    {HTML_STANDARD_KIND(AMARK_NODE_HTML_BLOCK), html_tagfilter_block},
};

static const html_kind_hook_t html_strong_merge_hooks[] = {
    {HTML_STANDARD_KIND(AMARK_NODE_STRONG), html_strong_merge},
};

#define HTML_COUNT(a) (sizeof(a) / sizeof((a)[0]))

static const html_rule_hooks_t html_rules[] = {
    {HTML_NAME(AMARK_SYNTAX_TABLE_NAME), html_table_hooks, HTML_COUNT(html_table_hooks)},
    {HTML_NAME(AMARK_SYNTAX_STRIKETHROUGH_NAME), html_strikethrough_hooks, HTML_COUNT(html_strikethrough_hooks)},
    {HTML_NAME(AMARK_SYNTAX_TASK_LIST_ITEM_NAME), html_task_list_item_hooks, HTML_COUNT(html_task_list_item_hooks)},
    {HTML_NAME(AMARK_SYNTAX_TAGFILTER_NAME), html_tagfilter_hooks, HTML_COUNT(html_tagfilter_hooks)},
    {HTML_NAME(AMARK_SYNTAX_STRONG_MERGE_NAME), html_strong_merge_hooks, HTML_COUNT(html_strong_merge_hooks)},
};

amark_error_t amark_syntax_html_register(amark_html_renderer_t *renderer, const amark_dialect_t *dialect)
{
    size_t r;
    size_t h;

    if ((renderer == NULL) || (dialect == NULL))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    for (r = 0; r < HTML_COUNT(html_rules); r++)
    {
        const html_rule_hooks_t *rule = &html_rules[r];

        /* 方言に入っていない規則は飛ばす */
        if (amark_dialect_find_extension(dialect, amark_slice_make(rule->extension_name, rule->extension_name_len)) ==
            NULL)
        {
            continue;
        }

        for (h = 0; h < rule->hook_count; h++)
        {
            const html_kind_hook_t *hook = &rule->hooks[h];
            const amark_node_kind_t *kind =
                (hook->type == AMARK_NODE_EXTENSION)
                    ? amark_dialect_find_kind(dialect, amark_slice_make(hook->kind_name, hook->kind_name_len))
                    : amark_node_kind_get_standard(hook->type);
            amark_error_t err;

            /* 同じ拡張名の別の拡張で種別がなければ登録しない */
            if (kind == NULL)
            {
                continue;
            }

            /* 失敗したときは、それまでに登録したフックを残して返す（amark/syntax_html.h の規約） */
            err = amark_html_renderer_set_hook(renderer, kind, hook->render, NULL);
            if (err != AMARK_OK)
            {
                return err;
            }
        }
    }

    return AMARK_OK;
}
