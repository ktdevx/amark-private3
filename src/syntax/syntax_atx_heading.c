/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 規則: ATX 見出し（CommonMark 0.31.2 の 4.2 ATX headings）。拡張名は AMARK_SYNTAX_ATX_HEADING_NAME。
 * 記述子は本ソースの静的な定数であり、新しいノード種別を宣言せず、user_data を使わない。
 *
 * 開始（要件 5.2）: 字下げ 3 以下の 1〜6 個の `#` の後がスペース・タブ・行末なら、`#` の個数をレベルとする
 * HEADING を開く。内容は `#` の後の残りから、前後のスペース・タブと閉じの並び（スペースかタブに続く、または
 * 内容全体である `#` の並びと、その後のスペース・タブ）を除いたもので、add_content で 1 行として加えて
 * 行全体を処理済みとする（LINE_DONE）。空白に続かない `#` の並び（`foo#`）は閉じでなく内容に残る。
 * 次の行では継続せず（continue_line は NULL）、空行を「最後の行が空行」として記録しない（record_blank は偽）。
 */
#include "syntax/syntax_internal.h"

#include <amark/block_syntax.h>
#include <amark/error.h>
#include <amark/extension.h>
#include <amark/node.h>
#include <amark/node_kind.h>
#include <amark/slice.h>
#include <amark/syntax.h>

#include <stdbool.h>
#include <stddef.h>

/* 見出しの `#` の最大の個数（レベル 6） */
#define AMARK_SYNTAX_ATX_HEADING_MAX_LEVEL 6u

static amark_error_t atx_heading_start(amark_block_context_t *ctx, void *user_data, amark_block_start_result_t *result);
static bool atx_heading_record_blank(const amark_node_t *node, void *state, void *user_data);

static const amark_block_syntax_t atx_heading_syntax = {
    {"atx_heading", sizeof("atx_heading") - 1}, /* name */
    20,                                         /* priority */
    "#",                                        /* start_chars */
    AMARK_BLOCK_CONTENT_INLINE,                 /* content */
    0u,                                         /* flags */
    atx_heading_start,                          /* start */
    NULL,                                       /* continue_line */
    NULL,                                       /* finalize */
    NULL,                                       /* can_contain */
    atx_heading_record_blank,                   /* record_blank */
    NULL,                                       /* destroy_state */
    NULL                                        /* user_data */
};

static bool atx_heading_is_space(char c)
{
    return ((c == ' ') || (c == '\t'));
}

/* text の前後のスペース・タブを除く */
static amark_slice_t atx_heading_trim(amark_slice_t text)
{
    size_t first = 0;
    size_t last = text.len;

    while ((first < last) && atx_heading_is_space(text.data[first]))
    {
        first++;
    }

    while ((last > first) && atx_heading_is_space(text.data[last - 1]))
    {
        last--;
    }

    if (first == last)
    {
        return amark_slice_make(NULL, 0);
    }

    return amark_slice_make(text.data + first, last - first);
}

/*
 * 前後の空白を除いた内容 text から閉じの並びを除く。末尾の `#` の並びが内容全体であるか、スペースかタブに
 * 続くときだけ閉じとし、その前の空白も除く
 */
static amark_slice_t atx_heading_strip_closing(amark_slice_t text)
{
    size_t start = text.len;

    while ((start > 0) && (text.data[start - 1] == '#'))
    {
        start--;
    }

    if (start == text.len)
    {
        return text;
    }

    if (start == 0)
    {
        return amark_slice_make(NULL, 0);
    }

    if (!atx_heading_is_space(text.data[start - 1]))
    {
        return text;
    }

    return atx_heading_trim(amark_slice_make(text.data, start));
}

/* 開始の判定。見出しの記号を読めたら HEADING を開き、内容を加えて LINE_DONE を返す */
static amark_error_t atx_heading_start(amark_block_context_t *ctx, void *user_data, amark_block_start_result_t *result)
{
    amark_node_t *node = NULL;
    amark_slice_t rest;
    amark_slice_t content;
    size_t level = 0;
    amark_error_t err;

    (void)user_data;

    *result = AMARK_BLOCK_START_NONE;

    if (amark_block_context_get_indent(ctx) >= 4)
    {
        return AMARK_OK;
    }

    amark_block_context_skip_to_nonspace(ctx);
    rest = amark_syntax_rest_of_line(ctx);

    while ((level < rest.len) && (rest.data[level] == '#'))
    {
        level++;
    }

    if ((level == 0) || (level > AMARK_SYNTAX_ATX_HEADING_MAX_LEVEL))
    {
        return AMARK_OK;
    }

    if ((level < rest.len) && !atx_heading_is_space(rest.data[level]))
    {
        return AMARK_OK;
    }

    content = atx_heading_strip_closing(atx_heading_trim(amark_slice_make(rest.data + level, rest.len - level)));

    err = amark_node_create(AMARK_NODE_HEADING, &node);
    if (err != AMARK_OK)
    {
        return err;
    }

    err = amark_node_set_heading_level(node, (int)level);
    if (err != AMARK_OK)
    {
        amark_node_destroy(node);
        return err;
    }

    *result = AMARK_BLOCK_START_LINE_DONE;

    err = amark_block_context_open(ctx, &atx_heading_syntax, node, NULL);
    if (err != AMARK_OK)
    {
        return err;
    }

    return amark_block_context_add_content(ctx, content);
}

/* 空行を「最後の行が空行」として記録しない */
static bool atx_heading_record_blank(const amark_node_t *node, void *state, void *user_data)
{
    (void)node;
    (void)state;
    (void)user_data;

    return false;
}

static const amark_block_syntax_t *const atx_heading_block_syntaxes[] = {&atx_heading_syntax};

static const amark_extension_desc_t atx_heading_desc = {
    {AMARK_SYNTAX_ATX_HEADING_NAME, sizeof(AMARK_SYNTAX_ATX_HEADING_NAME) - 1}, /* name */
    NULL,                                                                       /* node_kinds */
    0,                                                                          /* node_kind_count */
    atx_heading_block_syntaxes,                                                 /* block_syntaxes */
    sizeof(atx_heading_block_syntaxes) / sizeof(atx_heading_block_syntaxes[0]), /* block_syntax_count */
    NULL,                                                                       /* inline_syntaxes */
    0,                                                                          /* inline_syntax_count */
    NULL,                                                                       /* paragraph_processors */
    0,                                                                          /* paragraph_processor_count */
    NULL,                                                                       /* postprocessors */
    0,                                                                          /* postprocessor_count */
    NULL,                                                                       /* state_create */
    NULL,                                                                       /* state_destroy */
    NULL                                                                        /* user_data */
};

amark_error_t amark_syntax_atx_heading_create(amark_extension_t **ext)
{
    if (ext == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    return amark_extension_create(&atx_heading_desc, ext);
}
