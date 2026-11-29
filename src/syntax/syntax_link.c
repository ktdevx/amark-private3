/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 規則: リンクと画像（CommonMark 0.31.2 の 6.3 Links、6.4 Images）。拡張名は AMARK_SYNTAX_LINK_NAME。
 * 記述子は本ソースの静的な定数であり、新しいノード種別を宣言せず、user_data を使わない。
 * 骨組みの段階: インラインの解析は常に未処理（handled = false）を返す。
 */
#include <amark/inline_syntax.h>
#include <amark/error.h>
#include <amark/extension.h>
#include <amark/slice.h>
#include <amark/syntax.h>

#include <stdbool.h>
#include <stddef.h>

/* インラインの解析。骨組みの段階では何も処理しない */
static amark_error_t link_parse(amark_inline_context_t *ctx, void *user_data, bool *handled)
{
    (void)ctx;
    (void)user_data;

    *handled = false;

    return AMARK_OK;
}

static const amark_inline_syntax_t link_syntax = {
    {"link", sizeof("link") - 1}, /* name */
    10,                           /* priority */
    "[]!",                        /* triggers */
    link_parse,                   /* parse */
    NULL                          /* user_data */
};

static const amark_inline_syntax_t *const link_inline_syntaxes[] = {&link_syntax};

static const amark_extension_desc_t link_desc = {
    {AMARK_SYNTAX_LINK_NAME, sizeof(AMARK_SYNTAX_LINK_NAME) - 1},   /* name */
    NULL,                                                           /* node_kinds */
    0,                                                              /* node_kind_count */
    NULL,                                                           /* block_syntaxes */
    0,                                                              /* block_syntax_count */
    link_inline_syntaxes,                                           /* inline_syntaxes */
    sizeof(link_inline_syntaxes) / sizeof(link_inline_syntaxes[0]), /* inline_syntax_count */
    NULL,                                                           /* paragraph_processors */
    0,                                                              /* paragraph_processor_count */
    NULL,                                                           /* postprocessors */
    0,                                                              /* postprocessor_count */
    NULL,                                                           /* state_create */
    NULL,                                                           /* state_destroy */
    NULL                                                            /* user_data */
};

amark_error_t amark_syntax_link_create(amark_extension_t **ext)
{
    if (ext == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    return amark_extension_create(&link_desc, ext);
}
