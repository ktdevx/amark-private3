/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 規則: バックスラッシュエスケープ（CommonMark 0.31.2 の 2.4 Backslash escapes）。拡張名は
 * AMARK_SYNTAX_BACKSLASH_ESCAPE_NAME。 記述子は本ソースの静的な定数であり、新しいノード種別を宣言せず、user_data
 * を使わない。
 *
 * `\` の次のバイトが ASCII 句読点なら、その文字をテキストにして 2 バイト進める（要件 6.1）。それ以外は
 * 処理しない: `\` と行末は優先順位の先の改行の規則（syntax_line_break.c）が処理し、残りの `\` はテキストになる
 */
#include "syntax/syntax_internal.h"

#include <amark/inline_syntax.h>
#include <amark/error.h>
#include <amark/extension.h>
#include <amark/slice.h>
#include <amark/syntax.h>

#include <stdbool.h>
#include <stddef.h>

/* インラインの解析。現在の位置は `\` */
static amark_error_t backslash_escape_parse(amark_inline_context_t *ctx, void *user_data, bool *handled)
{
    amark_slice_t content = amark_inline_context_get_content(ctx);
    size_t offset = amark_inline_context_get_offset(ctx);
    amark_error_t err;

    (void)user_data;

    *handled = false;

    /* 次のバイトが ASCII 句読点でなければ処理しない（内容の終わりの `\` を含む） */
    if (((offset + 1) >= content.len) || !amark_syntax_is_ascii_punctuation((unsigned char)content.data[offset + 1]))
    {
        return AMARK_OK;
    }

    /* 句読点の 1 バイトだけをテキストにする（他の構文の記号として解釈されない） */
    err = amark_inline_context_append_text(ctx, amark_slice_make(content.data + offset + 1, 1));
    if (err != AMARK_OK)
    {
        return err;
    }

    amark_inline_context_advance(ctx, 2);
    *handled = true;

    return AMARK_OK;
}

static const amark_inline_syntax_t backslash_escape_syntax = {
    {"backslash_escape", sizeof("backslash_escape") - 1}, /* name */
    20,                                                   /* priority */
    "\\",                                                 /* triggers */
    backslash_escape_parse,                               /* parse */
    NULL                                                  /* user_data */
};

static const amark_inline_syntax_t *const backslash_escape_inline_syntaxes[] = {&backslash_escape_syntax};

static const amark_extension_desc_t backslash_escape_desc = {
    {AMARK_SYNTAX_BACKSLASH_ESCAPE_NAME, sizeof(AMARK_SYNTAX_BACKSLASH_ESCAPE_NAME) - 1},   /* name */
    NULL,                                                                                   /* node_kinds */
    0,                                                                                      /* node_kind_count */
    NULL,                                                                                   /* block_syntaxes */
    0,                                                                                      /* block_syntax_count */
    backslash_escape_inline_syntaxes,                                                       /* inline_syntaxes */
    sizeof(backslash_escape_inline_syntaxes) / sizeof(backslash_escape_inline_syntaxes[0]), /* inline_syntax_count */
    NULL,                                                                                   /* paragraph_processors */
    0,    /* paragraph_processor_count */
    NULL, /* postprocessors */
    0,    /* postprocessor_count */
    NULL, /* state_create */
    NULL, /* state_destroy */
    NULL  /* user_data */
};

amark_error_t amark_syntax_backslash_escape_create(amark_extension_t **ext)
{
    if (ext == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    return amark_extension_create(&backslash_escape_desc, ext);
}
