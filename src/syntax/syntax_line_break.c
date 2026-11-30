/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 規則: ハード改行とソフト改行（CommonMark 0.31.2 の 6.7 Hard line breaks、6.8 Soft line breaks）。拡張名は
 * AMARK_SYNTAX_LINE_BREAK_NAME。 記述子は本ソースの静的な定数であり、新しいノード種別を宣言せず、user_data を使わない。
 *
 * - `\n`: ソース中で `\n` の直前のスペースの個数 k を数え、保留テキストの末尾のスペースを除く（removed 個）。
 *   removed > k なら差の分（文字参照で得たスペース）を戻す。k ≥ 2 ならハード改行、それ以外はソフト改行の
 *   ノードを置いて 1 バイト進める（要件 6.6）。次の行の先頭の空白は段落の行の連結で除かれている
 * - `\` + `\n`: ハード改行のノードを置いて 2 バイト進める（要件 6.6）。それ以外の `\` は処理せず、優先順位の
 *   後のバックスラッシュエスケープの規則（syntax_backslash_escape.c）に任せる。内容の最後の `\` は次が
 *   行末ではないため（段落の最後の行末は内容に含まれない）、どちらの規則も処理せずテキストになる
 */
#include <amark/inline_syntax.h>
#include <amark/error.h>
#include <amark/extension.h>
#include <amark/node.h>
#include <amark/node_kind.h>
#include <amark/slice.h>
#include <amark/syntax.h>

#include <stdbool.h>
#include <stddef.h>

/* 文字参照で得たスペースを戻すときに、1 回に追記するスペースの並び */
static const char line_break_spaces[] = "                ";

/* type（AMARK_NODE_LINE_BREAK か AMARK_NODE_SOFT_BREAK）のノードを置く */
static amark_error_t line_break_append(amark_inline_context_t *ctx, amark_node_type_t type)
{
    amark_node_t *node = NULL;
    amark_error_t err = amark_node_create(type, &node);

    if (err != AMARK_OK)
    {
        return err;
    }

    return amark_inline_context_append_node(ctx, node);
}

/*
 * 行末の処理。ソースの行末の直前のスペースの個数で改行の種類を決め、保留テキストの末尾のスペースのうち
 * ソースのスペース以外（文字参照で得たもの）を戻す。スペースの数え上げは直前の行末か空白でない文字で止まる
 * ため、各スペースは高々 1 回だけ数えられる
 */
static amark_error_t line_break_newline(amark_inline_context_t *ctx, amark_slice_t content, size_t offset)
{
    size_t source_spaces = 0;
    size_t removed;
    amark_error_t err;

    while ((source_spaces < offset) && (content.data[offset - source_spaces - 1] == ' '))
    {
        source_spaces++;
    }

    removed = amark_inline_context_trim_trailing_spaces(ctx);

    while (removed > source_spaces)
    {
        size_t chunk = removed - source_spaces;

        if (chunk > (sizeof(line_break_spaces) - 1))
        {
            chunk = sizeof(line_break_spaces) - 1;
        }

        err = amark_inline_context_append_text(ctx, amark_slice_make(line_break_spaces, chunk));
        if (err != AMARK_OK)
        {
            return err;
        }

        removed -= chunk;
    }

    return line_break_append(ctx, (source_spaces >= 2) ? AMARK_NODE_LINE_BREAK : AMARK_NODE_SOFT_BREAK);
}

/* インラインの解析。現在の位置は `\n` か `\` */
static amark_error_t line_break_parse(amark_inline_context_t *ctx, void *user_data, bool *handled)
{
    amark_slice_t content = amark_inline_context_get_content(ctx);
    size_t offset = amark_inline_context_get_offset(ctx);
    amark_error_t err;

    (void)user_data;

    *handled = false;

    if (content.data[offset] == '\n')
    {
        err = line_break_newline(ctx, content, offset);
        if (err != AMARK_OK)
        {
            return err;
        }

        amark_inline_context_advance(ctx, 1);
        *handled = true;

        return AMARK_OK;
    }

    /* `\` は直後が行末のときだけハード改行。それ以外はバックスラッシュエスケープの規則かテキスト */
    if (((offset + 1) >= content.len) || (content.data[offset + 1] != '\n'))
    {
        return AMARK_OK;
    }

    err = line_break_append(ctx, AMARK_NODE_LINE_BREAK);
    if (err != AMARK_OK)
    {
        return err;
    }

    amark_inline_context_advance(ctx, 2);
    *handled = true;

    return AMARK_OK;
}

static const amark_inline_syntax_t line_break_syntax = {
    {"line_break", sizeof("line_break") - 1}, /* name */
    10,                                       /* priority */
    "\n\\",                                   /* triggers */
    line_break_parse,                         /* parse */
    NULL                                      /* user_data */
};

static const amark_inline_syntax_t *const line_break_inline_syntaxes[] = {&line_break_syntax};

static const amark_extension_desc_t line_break_desc = {
    {AMARK_SYNTAX_LINE_BREAK_NAME, sizeof(AMARK_SYNTAX_LINE_BREAK_NAME) - 1},   /* name */
    NULL,                                                                       /* node_kinds */
    0,                                                                          /* node_kind_count */
    NULL,                                                                       /* block_syntaxes */
    0,                                                                          /* block_syntax_count */
    line_break_inline_syntaxes,                                                 /* inline_syntaxes */
    sizeof(line_break_inline_syntaxes) / sizeof(line_break_inline_syntaxes[0]), /* inline_syntax_count */
    NULL,                                                                       /* paragraph_processors */
    0,                                                                          /* paragraph_processor_count */
    NULL,                                                                       /* postprocessors */
    0,                                                                          /* postprocessor_count */
    NULL,                                                                       /* state_create */
    NULL,                                                                       /* state_destroy */
    NULL                                                                        /* user_data */
};

amark_error_t amark_syntax_line_break_create(amark_extension_t **ext)
{
    if (ext == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    return amark_extension_create(&line_break_desc, ext);
}
