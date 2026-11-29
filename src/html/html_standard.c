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

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* 固定の文字列を追記する */
#define HTML_WRITE_LITERAL(ctx, s) amark_buffer_append((ctx)->out, (s), sizeof(s) - 1)

/* code block の info の接頭辞 */
#define HTML_LANGUAGE_PREFIX "language-"

/* uint32_t の 10 進表記の最大桁数 */
#define HTML_UINT32_DIGITS_MAX 10

amark_error_t amark_html_standard_newline(amark_html_context_t *ctx)
{
    const amark_buffer_t *out = ctx->out;

    if ((out->len > ctx->start) && (out->data[out->len - 1] != '\n'))
    {
        return amark_buffer_append_char(ctx->out, '\n');
    }

    return AMARK_OK;
}

/* 行頭保証の後に固定の文字列を追記する */
static amark_error_t html_standard_cr_write(amark_html_context_t *ctx, const char *data, size_t len)
{
    amark_error_t error = amark_html_standard_newline(ctx);

    if (error != AMARK_OK)
    {
        return error;
    }

    return amark_buffer_append(ctx->out, data, len);
}

/* 行頭保証の後に固定の文字列を追記する（文字列リテラル用） */
#define HTML_CR_WRITE_LITERAL(ctx, s) html_standard_cr_write((ctx), (s), sizeof(s) - 1)

/* value を 10 進で追記する（ロケールに依存せず確保もしない） */
static amark_error_t html_standard_write_decimal(amark_html_context_t *ctx, uint32_t value)
{
    char digits[HTML_UINT32_DIGITS_MAX];
    size_t pos = sizeof(digits);

    do
    {
        pos--;
        digits[pos] = (char)('0' + (value % 10u));
        value /= 10u;
    } while (value != 0u);

    return amark_buffer_append(ctx->out, digits + pos, sizeof(digits) - pos);
}

/* c が code block の info の語を区切る空白文字（0x20、\t、\n、\v、\f、\r）なら真 */
static bool html_standard_is_space(char c)
{
    return (c == ' ') || (c == '\t') || (c == '\n') || (c == '\v') || (c == '\f') || (c == '\r');
}

/* block quote: ENTER で cr と <blockquote>\n、EXIT で cr と </blockquote>\n */
static amark_error_t html_standard_block_quote(amark_html_context_t *ctx, amark_node_iter_event_t event)
{
    if (event == AMARK_NODE_ITER_EXIT)
    {
        return HTML_CR_WRITE_LITERAL(ctx, "</blockquote>\n");
    }

    return HTML_CR_WRITE_LITERAL(ctx, "<blockquote>\n");
}

/* list: ENTER で cr と <ul>\n / <ol>\n / <ol start="N">\n、EXIT で </ul>\n / </ol>\n */
static amark_error_t html_standard_list(amark_html_context_t *ctx, const amark_node_t *node,
                                        amark_node_iter_event_t event)
{
    bool ordered = (amark_node_get_list_type(node) == AMARK_NODE_LIST_ORDERED);
    uint32_t start = amark_node_get_list_start(node);
    amark_error_t error;

    if (event == AMARK_NODE_ITER_EXIT)
    {
        return ordered ? HTML_WRITE_LITERAL(ctx, "</ol>\n") : HTML_WRITE_LITERAL(ctx, "</ul>\n");
    }

    if (!ordered)
    {
        return HTML_CR_WRITE_LITERAL(ctx, "<ul>\n");
    }

    if (start == 1u)
    {
        return HTML_CR_WRITE_LITERAL(ctx, "<ol>\n");
    }

    error = HTML_CR_WRITE_LITERAL(ctx, "<ol start=\"");
    if (error != AMARK_OK)
    {
        return error;
    }

    error = html_standard_write_decimal(ctx, start);
    if (error != AMARK_OK)
    {
        return error;
    }

    return HTML_WRITE_LITERAL(ctx, "\">\n");
}

/* item: ENTER で cr と <li>、EXIT で </li>\n */
static amark_error_t html_standard_item(amark_html_context_t *ctx, amark_node_iter_event_t event)
{
    if (event == AMARK_NODE_ITER_EXIT)
    {
        return HTML_WRITE_LITERAL(ctx, "</li>\n");
    }

    return HTML_CR_WRITE_LITERAL(ctx, "<li>");
}

/* heading: ENTER で cr と <hN>、EXIT で </hN>\n（N は 1〜6 の 1 桁） */
static amark_error_t html_standard_heading(amark_html_context_t *ctx, const amark_node_t *node,
                                           amark_node_iter_event_t event)
{
    char open_tag[] = "<h0>";
    char close_tag[] = "</h0>\n";
    char digit = (char)('0' + amark_node_get_heading_level(node));

    open_tag[2] = digit;
    close_tag[3] = digit;

    if (event == AMARK_NODE_ITER_EXIT)
    {
        return HTML_WRITE_LITERAL(ctx, close_tag);
    }

    return HTML_CR_WRITE_LITERAL(ctx, open_tag);
}

/*
 * code block: cr、info が空なら <pre><code>、空でなければ <pre><code class="（info が language- で
 * 始まらなければ language-）esc(語)">。続けて esc(literal) と </code></pre>\n。語は info の先頭から
 * 最初の空白文字の直前まで
 */
static amark_error_t html_standard_code_block(amark_html_context_t *ctx, const amark_node_t *node)
{
    amark_slice_t info = amark_node_get_info(node);
    size_t prefix_len = sizeof(HTML_LANGUAGE_PREFIX) - 1;
    size_t word_len = 0;
    amark_error_t error;

    if (info.len == 0)
    {
        error = HTML_CR_WRITE_LITERAL(ctx, "<pre><code>");
    }
    else
    {
        while ((word_len < info.len) && !html_standard_is_space(info.data[word_len]))
        {
            word_len++;
        }

        error = HTML_CR_WRITE_LITERAL(ctx, "<pre><code class=\"");
        if ((error == AMARK_OK) &&
            ((info.len < prefix_len) || (memcmp(info.data, HTML_LANGUAGE_PREFIX, prefix_len) != 0)))
        {
            error = HTML_WRITE_LITERAL(ctx, HTML_LANGUAGE_PREFIX);
        }

        if (error == AMARK_OK)
        {
            error = amark_html_escape(ctx->out, amark_slice_make(info.data, word_len));
        }

        if (error == AMARK_OK)
        {
            error = HTML_WRITE_LITERAL(ctx, "\">");
        }
    }

    if (error != AMARK_OK)
    {
        return error;
    }

    error = amark_html_escape(ctx->out, amark_node_get_literal(node));
    if (error != AMARK_OK)
    {
        return error;
    }

    return HTML_WRITE_LITERAL(ctx, "</code></pre>\n");
}

/* html block: cr、生 HTML の許可で literal そのまま、そうでなければ省略の注記、cr */
static amark_error_t html_standard_html_block(amark_html_context_t *ctx, const amark_node_t *node)
{
    amark_error_t error = amark_html_standard_newline(ctx);

    if (error != AMARK_OK)
    {
        return error;
    }

    if (ctx->opts->allow_raw_html)
    {
        error = amark_buffer_append_slice(ctx->out, amark_node_get_literal(node));
    }
    else
    {
        error = HTML_WRITE_LITERAL(ctx, "<!-- raw HTML omitted -->");
    }

    if (error != AMARK_OK)
    {
        return error;
    }

    return amark_html_standard_newline(ctx);
}

/* 段落の親が item で、その親が tight な list なら真（親リンクで判定するため部分木の起点でも同じ） */
static bool html_standard_paragraph_is_tight(const amark_node_t *paragraph)
{
    const amark_node_t *item = amark_node_get_parent(paragraph);
    const amark_node_t *list = NULL;

    if (amark_node_get_type(item) != AMARK_NODE_ITEM)
    {
        return false;
    }

    list = amark_node_get_parent(item);

    return (amark_node_get_type(list) == AMARK_NODE_LIST) && amark_node_get_list_tight(list);
}

/* paragraph: tight でなければ ENTER で cr と <p>、EXIT で </p>\n。tight なら何も出さない */
static amark_error_t html_standard_paragraph(amark_html_context_t *ctx, const amark_node_t *node,
                                             amark_node_iter_event_t event)
{
    if (html_standard_paragraph_is_tight(node))
    {
        return AMARK_OK;
    }

    if (event == AMARK_NODE_ITER_EXIT)
    {
        return HTML_WRITE_LITERAL(ctx, "</p>\n");
    }

    return HTML_CR_WRITE_LITERAL(ctx, "<p>");
}

amark_error_t amark_html_standard_write_url(amark_html_context_t *ctx, amark_slice_t url)
{
    if (!ctx->opts->allow_dangerous_urls && amark_html_url_is_dangerous(url))
    {
        return AMARK_OK;
    }

    return amark_html_escape_url(ctx->out, url);
}

/* soft break: NEWLINE で \n、SPACE で空白、HARDBREAK で <br />\n */
static amark_error_t html_standard_soft_break(amark_html_context_t *ctx)
{
    switch (ctx->opts->softbreak)
    {
    case AMARK_HTML_SOFTBREAK_SPACE:
        return amark_buffer_append_char(ctx->out, ' ');

    case AMARK_HTML_SOFTBREAK_HARDBREAK:
        return HTML_WRITE_LITERAL(ctx, "<br />\n");

    case AMARK_HTML_SOFTBREAK_NEWLINE:
    default:
        return amark_buffer_append_char(ctx->out, '\n');
    }
}

/* code span: <code>、esc(literal)、</code> */
static amark_error_t html_standard_code(amark_html_context_t *ctx, const amark_node_t *node)
{
    amark_error_t error = HTML_WRITE_LITERAL(ctx, "<code>");

    if (error != AMARK_OK)
    {
        return error;
    }

    error = amark_html_escape(ctx->out, amark_node_get_literal(node));
    if (error != AMARK_OK)
    {
        return error;
    }

    return HTML_WRITE_LITERAL(ctx, "</code>");
}

/* html inline: 生 HTML の許可で literal そのまま、そうでなければ省略の注記 */
static amark_error_t html_standard_html_inline(amark_html_context_t *ctx, const amark_node_t *node)
{
    if (ctx->opts->allow_raw_html)
    {
        return amark_buffer_append_slice(ctx->out, amark_node_get_literal(node));
    }

    return HTML_WRITE_LITERAL(ctx, "<!-- raw HTML omitted -->");
}

/* タイトルが空でなければ ` title="`、esc(title)、`"` を出す */
static amark_error_t html_standard_title(amark_html_context_t *ctx, const amark_node_t *node)
{
    amark_slice_t title = amark_node_get_title(node);
    amark_error_t error;

    if (title.len == 0)
    {
        return AMARK_OK;
    }

    error = HTML_WRITE_LITERAL(ctx, " title=\"");
    if (error != AMARK_OK)
    {
        return error;
    }

    error = amark_html_escape(ctx->out, title);
    if (error != AMARK_OK)
    {
        return error;
    }

    return amark_buffer_append_char(ctx->out, '"');
}

/* link: ENTER で <a href="url(url)"（タイトルがあれば title 属性）>、EXIT で </a> */
static amark_error_t html_standard_link(amark_html_context_t *ctx, const amark_node_t *node,
                                        amark_node_iter_event_t event)
{
    amark_error_t error;

    if (event == AMARK_NODE_ITER_EXIT)
    {
        return HTML_WRITE_LITERAL(ctx, "</a>");
    }

    error = HTML_WRITE_LITERAL(ctx, "<a href=\"");
    if (error != AMARK_OK)
    {
        return error;
    }

    error = amark_html_standard_write_url(ctx, amark_node_get_url(node));
    if (error != AMARK_OK)
    {
        return error;
    }

    error = amark_buffer_append_char(ctx->out, '"');
    if (error != AMARK_OK)
    {
        return error;
    }

    error = html_standard_title(ctx, node);
    if (error != AMARK_OK)
    {
        return error;
    }

    return amark_buffer_append_char(ctx->out, '>');
}

/*
 * alt 平坦化: image を起点にした内側のイテレータで子孫の各 ENTER を見て、text・code・html_inline の
 * literal をエスケープし、soft break・line break を空白にする。他の種別（強調、リンク、入れ子の画像、
 * 拡張種別）は何も出さない。フック表は引かない。イテレータは確保せず、木を変更しない（node_iter の
 * 引数の型に合わせて const を外すのは反復のためだけ）
 */
static amark_error_t html_standard_alt(amark_html_context_t *ctx, const amark_node_t *image)
{
    amark_node_iter_t iter;
    amark_node_iter_event_t event;
    amark_error_t error = AMARK_OK;

    amark_node_iter_init(&iter, (amark_node_t *)image);

    while ((error == AMARK_OK) && ((event = amark_node_iter_next(&iter)) != AMARK_NODE_ITER_DONE))
    {
        const amark_node_t *node = amark_node_iter_get_node(&iter);

        if (event != AMARK_NODE_ITER_ENTER)
        {
            continue;
        }

        switch (amark_node_get_type(node))
        {
        case AMARK_NODE_TEXT:
        case AMARK_NODE_CODE:
        case AMARK_NODE_HTML_INLINE:
            error = amark_html_escape(ctx->out, amark_node_get_literal(node));
            break;

        case AMARK_NODE_SOFT_BREAK:
        case AMARK_NODE_LINE_BREAK:
            error = amark_buffer_append_char(ctx->out, ' ');
            break;

        default:
            break;
        }
    }

    return error;
}

/*
 * image: ENTER で <img src="url(url)" alt="alt 平坦化"（タイトルがあれば title 属性） />、外側の走査に
 * 子の省略を要求する。EXIT では何も出さない
 */
static amark_error_t html_standard_image(amark_html_context_t *ctx, const amark_node_t *node,
                                         amark_node_iter_event_t event)
{
    amark_error_t error;

    if (event == AMARK_NODE_ITER_EXIT)
    {
        return AMARK_OK;
    }

    amark_node_walk_skip_children(ctx->walk);

    error = HTML_WRITE_LITERAL(ctx, "<img src=\"");
    if (error != AMARK_OK)
    {
        return error;
    }

    error = amark_html_standard_write_url(ctx, amark_node_get_url(node));
    if (error != AMARK_OK)
    {
        return error;
    }

    error = HTML_WRITE_LITERAL(ctx, "\" alt=\"");
    if (error != AMARK_OK)
    {
        return error;
    }

    error = html_standard_alt(ctx, node);
    if (error != AMARK_OK)
    {
        return error;
    }

    error = amark_buffer_append_char(ctx->out, '"');
    if (error != AMARK_OK)
    {
        return error;
    }

    error = html_standard_title(ctx, node);
    if (error != AMARK_OK)
    {
        return error;
    }

    return HTML_WRITE_LITERAL(ctx, " />");
}

amark_error_t amark_html_standard_render(amark_html_context_t *ctx)
{
    const amark_node_t *node = ctx->walk->node;
    amark_node_iter_event_t event = ctx->walk->event;

    switch (amark_node_get_type(node))
    {
    case AMARK_NODE_BLOCK_QUOTE:
        return html_standard_block_quote(ctx, event);

    case AMARK_NODE_LIST:
        return html_standard_list(ctx, node, event);

    case AMARK_NODE_ITEM:
        return html_standard_item(ctx, event);

    case AMARK_NODE_HEADING:
        return html_standard_heading(ctx, node, event);

    case AMARK_NODE_THEMATIC_BREAK:
        return HTML_CR_WRITE_LITERAL(ctx, "<hr />\n");

    case AMARK_NODE_CODE_BLOCK:
        return html_standard_code_block(ctx, node);

    case AMARK_NODE_HTML_BLOCK:
        return html_standard_html_block(ctx, node);

    case AMARK_NODE_PARAGRAPH:
        return html_standard_paragraph(ctx, node, event);

    case AMARK_NODE_TEXT:
        return amark_html_escape(ctx->out, amark_node_get_literal(node));

    case AMARK_NODE_SOFT_BREAK:
        return html_standard_soft_break(ctx);

    case AMARK_NODE_LINE_BREAK:
        return HTML_WRITE_LITERAL(ctx, "<br />\n");

    case AMARK_NODE_CODE:
        return html_standard_code(ctx, node);

    case AMARK_NODE_HTML_INLINE:
        return html_standard_html_inline(ctx, node);

    case AMARK_NODE_EMPHASIS:
        return (event == AMARK_NODE_ITER_EXIT) ? HTML_WRITE_LITERAL(ctx, "</em>") : HTML_WRITE_LITERAL(ctx, "<em>");

    case AMARK_NODE_STRONG:
        return (event == AMARK_NODE_ITER_EXIT) ? HTML_WRITE_LITERAL(ctx, "</strong>")
                                               : HTML_WRITE_LITERAL(ctx, "<strong>");

    case AMARK_NODE_LINK:
        return html_standard_link(ctx, node, event);

    case AMARK_NODE_IMAGE:
        return html_standard_image(ctx, node, event);

    case AMARK_NODE_DOCUMENT:
    case AMARK_NODE_EXTENSION:
    default:
        /* document と拡張種別は自身のマークアップを出さない */
        return AMARK_OK;
    }
}
