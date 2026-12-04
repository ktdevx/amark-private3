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
#include <string.h>

/*
 * text の後に続く出力の判定（エスケープの flags）。文書順で次に出力されうるノードを探す: 何も出力しないノード
 * （空の text・code・HTML inline、空の強調）は飛ばし、フックのない拡張インラインは自身の記法を出さないため子へ
 * 下り（子がなければ飛ばし）、兄弟が尽きたら親がフックのない拡張インラインなら 1 段上で続ける。親がブロック
 * （または起点に達した）なら行末。見つかったノードが行末処理で書く soft break / line break なら行末（`&#10;` で
 * 書くものは行末でない）、link なら link が続く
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

            if (!amark_md_transparent_inline(ctx, parent))
            {
                return 0u;
            }

            node = parent;
            continue;
        }

        /* フックのない拡張インラインは自身の記法を出さないため、最初の子の連鎖を下りる */
        while (amark_md_transparent_inline(ctx, next) && (amark_node_get_first_child(next) != NULL))
        {
            next = amark_node_get_first_child(next);
        }

        if (amark_md_transparent_inline(ctx, next) || amark_md_outputs_nothing(ctx, next))
        {
            /* 何も出力しないノード（子のない拡張インライン、空の text など）はその後ろから判定を続ける */
            node = next;
            continue;
        }

        type = amark_node_get_type(next);
        if (type == AMARK_NODE_SOFT_BREAK)
        {
            return amark_md_softbreak_entity(ctx, next) ? 0u : AMARK_MD_ESCAPE_LINE_END;
        }

        if (type == AMARK_NODE_LINE_BREAK)
        {
            /* 末尾で書かない line break の前も行末 */
            return (amark_md_line_break_form(ctx, next) == AMARK_MD_LINE_BREAK_FORM_ENTITY) ? 0u
                                                                                            : AMARK_MD_ESCAPE_LINE_END;
        }

        return (type == AMARK_NODE_LINK) ? AMARK_MD_ESCAPE_BEFORE_LINK : 0u;
    }
}

/* c を count 個、内容として書く */
static amark_error_t write_repeated(amark_md_writer_t *w, char c, size_t count)
{
    char chunk[16];
    size_t n;
    amark_error_t err;

    memset(chunk, c, sizeof(chunk));
    while (count > 0)
    {
        n = (count < sizeof(chunk)) ? count : sizeof(chunk);
        err = amark_md_writer_content(w, chunk, n);
        if (err != AMARK_OK)
        {
            return err;
        }

        count -= n;
    }

    return AMARK_OK;
}

/*
 * コードスパン（4.5、4.6）: 内容に現れない最短のバッククォートの並び、必要なら両側に空白 1 つ、内容、同じ並び。
 * 内容はエスケープせず（5.11）、改行は空白として書く（パーサの正規化と同じ）。空の内容は表現できないため何も
 * 書かない（近似規則、9.6）
 */
static amark_error_t render_code(amark_md_writer_t *w, amark_slice_t literal)
{
    bool pad = false;
    size_t ticks = amark_md_code_ticks(literal, &pad);
    size_t start = 0;
    size_t i;
    amark_error_t err;

    if (literal.len == 0)
    {
        return AMARK_OK;
    }

    err = write_repeated(w, '`', ticks);
    if ((err == AMARK_OK) && pad)
    {
        err = amark_md_writer_content(w, " ", 1);
    }

    for (i = 0; (err == AMARK_OK) && (i <= literal.len); ++i)
    {
        if ((i < literal.len) && (literal.data[i] != '\n'))
        {
            continue;
        }

        err = amark_md_writer_content(w, literal.data + start, i - start);
        if ((err == AMARK_OK) && (i < literal.len))
        {
            err = amark_md_writer_content(w, " ", 1);
        }

        start = i + 1;
    }

    if ((err == AMARK_OK) && pad)
    {
        err = amark_md_writer_content(w, " ", 1);
    }

    if (err == AMARK_OK)
    {
        err = write_repeated(w, '`', ticks);
    }

    return err;
}

/*
 * line break（4.3、4.4）: 設定の形式の記法（`\` または空白 2 つ）と行末処理。近似規則（9.6）: 段落・見出しの
 * 末尾では書かず、ATX 見出しの中と強調の最後の子では `&#10;`、空白 2 つでは空行・開けない区切りになる位置では
 * バックスラッシュの形式（amark_md_line_break_form）
 */
static amark_error_t render_line_break(amark_markdown_context_t *ctx, const amark_node_t *node)
{
    amark_md_line_break_form_t form;
    amark_error_t err;

    if (amark_md_line_break_trailing(ctx, node))
    {
        return AMARK_OK;
    }

    form = amark_md_line_break_form(ctx, node);
    if (form == AMARK_MD_LINE_BREAK_FORM_ENTITY)
    {
        return amark_md_writer_entity(&ctx->writer, 0x0Au);
    }

    if (form == AMARK_MD_LINE_BREAK_FORM_SPACES)
    {
        err = amark_md_writer_content(&ctx->writer, "  ", 2);
    }
    else
    {
        err = amark_md_writer_content(&ctx->writer, "\\", 1);
    }

    if (err != AMARK_OK)
    {
        return err;
    }

    return amark_md_writer_newline(&ctx->writer);
}

/*
 * link / image（4.8〜4.10）。ENTER: オートリンクの形の link なら `<` 内容 `>` を書いて子の省略を要求し、
 * そうでなければ `[`（image は `![`）。EXIT: オートリンクの形なら何もせず、そうでなければ `](`、リンク先、
 * title が空でなければ空白と title、`)`。強調のスコープのフレームはフレームを積むときに用意される
 */
static amark_error_t render_link(amark_markdown_context_t *ctx, const amark_node_t *node, bool image)
{
    amark_md_writer_t *w = &ctx->writer;
    amark_slice_t inner;
    amark_slice_t title;
    amark_error_t err;
    bool autolink = !image && amark_md_autolink_form(node, ctx->renderer->opts.use_autolinks, &inner);

    if (ctx->walk->event == AMARK_NODE_ITER_ENTER)
    {
        if (!autolink)
        {
            return image ? amark_md_writer_content(w, "![", 2) : amark_md_writer_content(w, "[", 1);
        }

        /* 内容は空白・山括弧・制御文字を含まないため、生のまま囲む */
        err = amark_md_writer_content(w, "<", 1);
        if (err == AMARK_OK)
        {
            err = amark_md_writer_content(w, inner.data, inner.len);
        }

        if (err == AMARK_OK)
        {
            err = amark_md_writer_content(w, ">", 1);
        }

        amark_node_walk_skip_children(ctx->walk);
        return err;
    }

    if (autolink)
    {
        return AMARK_OK;
    }

    err = amark_md_writer_content(w, "](", 2);
    if (err == AMARK_OK)
    {
        err = amark_md_escape_url(w, amark_node_get_url(node));
    }

    title = amark_node_get_title(node);
    if ((err == AMARK_OK) && (title.len > 0))
    {
        err = amark_md_writer_content(w, " ", 1);
        if (err == AMARK_OK)
        {
            err = amark_md_escape_title(w, title);
        }
    }

    if (err == AMARK_OK)
    {
        err = amark_md_writer_content(w, ")", 1);
    }

    return err;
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
        /*
         * ATX 見出しの中では行を分けられず、空行を生む位置（前後が段落・見出しの内容の端、soft break、line break）
         * では段落が分かれ、強調の区切りの直内側では区切りが行頭・行末に接して開き・閉じにならないため数値文字
         * 参照にする（9.6）。それ以外は行末処理（4.2）
         */
        if (amark_md_softbreak_entity(ctx, node))
        {
            return amark_md_writer_entity(&ctx->writer, 0x0Au);
        }

        return amark_md_writer_newline(&ctx->writer);

    case AMARK_NODE_LINE_BREAK:
        return render_line_break(ctx, node);

    case AMARK_NODE_CODE:
        return render_code(&ctx->writer, amark_node_get_literal(node));

    case AMARK_NODE_LINK:
        return render_link(ctx, node, false);

    case AMARK_NODE_IMAGE:
        return render_link(ctx, node, true);

    case AMARK_NODE_HTML_INLINE:
        /* 内容を変換せずに書く。内容の改行の後には行頭プレフィックスが付く（4.11、5.11） */
        literal = amark_node_get_literal(node);
        return amark_md_writer_raw(&ctx->writer, literal.data, literal.len);

    case AMARK_NODE_EMPHASIS:
    case AMARK_NODE_STRONG:
        /* 区切り文字の計画（4.7、6.1〜6.6） */
        if (ctx->walk->event == AMARK_NODE_ITER_ENTER)
        {
            return amark_md_plan_open(ctx);
        }

        return amark_md_plan_close(ctx);

    default:
        return AMARK_OK;
    }
}
