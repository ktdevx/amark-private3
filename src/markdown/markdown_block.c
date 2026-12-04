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
#include <amark/node_kind.h>
#include <amark/slice.h>

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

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

/* 「改行だけの区切り」で前の兄弟が paragraph か（Setext の下線・区切り線が段落と結合する位置） */
static bool follows_paragraph_tightly(const amark_node_t *node)
{
    const amark_node_t *previous = amark_node_get_previous(node);

    return (previous != NULL) && (amark_node_get_type(previous) == AMARK_NODE_PARAGRAPH) && in_tight_context(node);
}

/* node の種別に登録されたフックがあるか */
static bool has_hook(const amark_markdown_context_t *ctx, const amark_node_t *node)
{
    return amark_node_walk_table_find(&ctx->renderer->hooks, amark_node_get_kind(node)) != NULL;
}

/*
 * インラインの子孫 node が自身の出力を持つか: 空の text・code・HTML inline、emphasis / strong（区切りは
 * 内容があるときだけ書く）、フックのない拡張インラインは自身では何も書かない。それ以外は書く
 */
static bool inline_writes_itself(const amark_markdown_context_t *ctx, const amark_node_t *node)
{
    const amark_node_kind_t *kind = amark_node_get_kind(node);

    if (has_hook(ctx, node))
    {
        return true;
    }

    switch (amark_node_kind_get_type(kind))
    {
    case AMARK_NODE_TEXT:
    case AMARK_NODE_CODE:
    case AMARK_NODE_HTML_INLINE:
        return amark_node_get_literal(node).len > 0;

    case AMARK_NODE_EMPHASIS:
    case AMARK_NODE_STRONG:
    case AMARK_NODE_EXTENSION:
        return false;

    default:
        return true;
    }
}

/*
 * 見出しの子孫の inline を文書順に反復で調べ（再帰しない。子孫の数に比例）、soft break / line break を含むかを
 * *has_break に、出力のある内容を含むかを *has_content に書く
 */
static void scan_heading(const amark_markdown_context_t *ctx, const amark_node_t *heading, bool *has_break,
                         bool *has_content)
{
    const amark_node_t *node = amark_node_get_first_child(heading);
    amark_node_type_t type;

    *has_break = false;
    *has_content = false;

    while (node != NULL)
    {
        type = amark_node_get_type(node);
        if ((type == AMARK_NODE_SOFT_BREAK) || (type == AMARK_NODE_LINE_BREAK))
        {
            *has_break = true;
        }

        if (inline_writes_itself(ctx, node))
        {
            *has_content = true;
        }

        if (*has_break && *has_content)
        {
            return;
        }

        if (amark_node_get_first_child(node) != NULL)
        {
            node = amark_node_get_first_child(node);
            continue;
        }

        while ((node != heading) && (amark_node_get_next(node) == NULL))
        {
            node = amark_node_get_parent(node);
        }

        node = (node == heading) ? NULL : amark_node_get_next(node);
    }
}

/*
 * 見出しの形式の選択（2.4〜2.7）。Setext なら下線の文字（`=` / `-`）を、ATX なら 0 を返す。「改行だけの区切り」
 * で前の兄弟が paragraph なら常に ATX。そうでなく内容が改行を含みレベルが 1・2 なら Setext。そうでなく設定が
 * Setext で、レベルが 1・2、内容が空でなければ Setext。それ以外は ATX
 */
static char heading_underline(const amark_markdown_context_t *ctx, const amark_node_t *heading)
{
    int level = amark_node_get_heading_level(heading);
    bool has_break;
    bool has_content;

    if ((level > 2) || follows_paragraph_tightly(heading))
    {
        return 0;
    }

    scan_heading(ctx, heading, &has_break, &has_content);
    if (has_break || ((ctx->renderer->opts.heading_style == AMARK_MARKDOWN_HEADING_SETEXT) && has_content))
    {
        return (level == 1) ? '=' : '-';
    }

    return 0;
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

/* 見出し（ENTER / EXIT）。形式は ENTER で選び、見出しのフレームの mark に下線の文字（ATX は 0）を記録する */
static amark_error_t render_heading(amark_markdown_context_t *ctx, bool enter)
{
    amark_md_frame_t *frame = &ctx->frames[ctx->frame_count - 1];
    const amark_node_t *node = ctx->walk->node;
    int level;
    amark_error_t err;

    if (!enter)
    {
        if (frame->mark == 0)
        {
            ctx->in_atx_heading = false;
            return AMARK_OK;
        }

        /* Setext: 行頭保証の後に下線（2.5） */
        amark_md_writer_separate(&ctx->writer, 1);
        return write_repeated(&ctx->writer, frame->mark, 3);
    }

    amark_md_block_separate(ctx);
    frame->mark = heading_underline(ctx, node);
    if (frame->mark != 0)
    {
        return AMARK_OK;
    }

    /* ATX: `#` をレベルの数と空白 1 つ（内容が空なら行末処理で空白が除かれる、2.4） */
    level = amark_node_get_heading_level(node);
    if (level < 1)
    {
        level = 1;
    }

    err = amark_md_writer_marker(&ctx->writer, "######", (size_t)level);
    if (err != AMARK_OK)
    {
        return err;
    }

    err = amark_md_writer_marker(&ctx->writer, " ", 1);
    if (err != AMARK_OK)
    {
        return err;
    }

    ctx->in_atx_heading = true;
    return AMARK_OK;
}

/*
 * 区切り線（2.8、2.9）: 設定の文字 c を 3 つ。同じ行に c と同じリスト記号がある、または c が `-` で「改行だけの
 * 区切り」で段落の直後なら `_` に替える。保留の区切りがあれば新しい行に書くため、現在の行の記号は見ない
 */
static amark_error_t render_thematic_break(amark_markdown_context_t *ctx)
{
    const amark_md_writer_t *w = &ctx->writer;
    char c = ctx->renderer->opts.thematic_break_char;
    unsigned same_line = (w->pending == 0) ? w->line_bullets : 0u;

    if (((c == '-') && (((same_line & AMARK_MD_BULLET_DASH) != 0u) || follows_paragraph_tightly(ctx->walk->node))) ||
        ((c == '*') && ((same_line & AMARK_MD_BULLET_STAR) != 0u)))
    {
        c = '_';
    }

    return write_repeated(&ctx->writer, c, 3);
}

/*
 * コードブロック（2.10〜2.12）: 開きのフェンスと info、行頭保証、内容を生で書き（末尾が改行でなければ補う）、
 * 閉じのフェンス。内容の空行はプレフィックスだけの行になり末尾の空白が除かれ、内容の空白は保たれる（2.15）
 */
static amark_error_t render_code_block(amark_markdown_context_t *ctx)
{
    const amark_node_t *node = ctx->walk->node;
    amark_slice_t literal = amark_node_get_literal(node);
    amark_slice_t info = amark_node_get_info(node);
    char fence_char;
    size_t fence = amark_md_fence_len(literal, info, ctx->renderer->opts.fence_char, &fence_char);
    amark_error_t err;

    err = write_repeated(&ctx->writer, fence_char, fence);
    if (err == AMARK_OK)
    {
        err = amark_md_escape_info(&ctx->writer, info);
    }

    if (err != AMARK_OK)
    {
        return err;
    }

    amark_md_writer_ensure(&ctx->writer, 1);

    if (literal.len > 0)
    {
        err = amark_md_writer_raw(&ctx->writer, literal.data, literal.len);
        if ((err == AMARK_OK) && (literal.data[literal.len - 1] != '\n'))
        {
            err = amark_md_writer_newline(&ctx->writer);
        }

        if (err != AMARK_OK)
        {
            return err;
        }
    }

    return write_repeated(&ctx->writer, fence_char, fence);
}

/* HTML block（2.13）: 内容を変換せず生で書く。末尾の改行 1 つは書かない（後の区切りが行を終える） */
static amark_error_t render_html_block(amark_markdown_context_t *ctx)
{
    amark_slice_t literal = amark_node_get_literal(ctx->walk->node);

    if ((literal.len > 0) && (literal.data[literal.len - 1] == '\n'))
    {
        --literal.len;
    }

    return amark_md_writer_raw(&ctx->writer, literal.data, literal.len);
}

/* ブロック引用（2.14）: 印 `> ` を書き、継続行のプレフィックス `> ` を積む（EXIT で訪問関数が戻す） */
static amark_error_t render_block_quote(amark_markdown_context_t *ctx)
{
    amark_error_t err;

    err = amark_md_writer_marker(&ctx->writer, "> ", 2);
    if (err != AMARK_OK)
    {
        return err;
    }

    return amark_md_writer_push_prefix(&ctx->writer, amark_slice_from_cstr("> "));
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

    case AMARK_NODE_HEADING:
        return render_heading(ctx, enter);

    case AMARK_NODE_THEMATIC_BREAK:
        amark_md_block_separate(ctx);
        return render_thematic_break(ctx);

    case AMARK_NODE_CODE_BLOCK:
        amark_md_block_separate(ctx);
        return render_code_block(ctx);

    case AMARK_NODE_HTML_BLOCK:
        amark_md_block_separate(ctx);
        return render_html_block(ctx);

    case AMARK_NODE_BLOCK_QUOTE:
        if (!enter)
        {
            return AMARK_OK;
        }

        amark_md_block_separate(ctx);
        return render_block_quote(ctx);

    default:
        /* 他の標準ブロック種別（list / item）の記法は後続の規則で加える。区切りだけを行う */
        if (enter)
        {
            amark_md_block_separate(ctx);
        }

        return AMARK_OK;
    }
}
