/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 規則: 強調と強い強調（CommonMark 0.31.2 の 6.2 Emphasis and strong emphasis）。拡張名は AMARK_SYNTAX_EMPHASIS_NAME。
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
static amark_error_t emphasis_parse(amark_inline_context_t *ctx, void *user_data, bool *handled)
{
    (void)ctx;
    (void)user_data;

    *handled = false;

    return AMARK_OK;
}

static const amark_inline_syntax_t emphasis_syntax = {
    {"emphasis", sizeof("emphasis") - 1}, /* name */
    10,                                   /* priority */
    "*_",                                 /* triggers */
    emphasis_parse,                       /* parse */
    NULL                                  /* user_data */
};

static const amark_inline_syntax_t *const emphasis_inline_syntaxes[] = {&emphasis_syntax};

static const amark_extension_desc_t emphasis_desc = {
    {AMARK_SYNTAX_EMPHASIS_NAME, sizeof(AMARK_SYNTAX_EMPHASIS_NAME) - 1},   /* name */
    NULL,                                                                   /* node_kinds */
    0,                                                                      /* node_kind_count */
    NULL,                                                                   /* block_syntaxes */
    0,                                                                      /* block_syntax_count */
    emphasis_inline_syntaxes,                                               /* inline_syntaxes */
    sizeof(emphasis_inline_syntaxes) / sizeof(emphasis_inline_syntaxes[0]), /* inline_syntax_count */
    NULL,                                                                   /* paragraph_processors */
    0,                                                                      /* paragraph_processor_count */
    NULL,                                                                   /* postprocessors */
    0,                                                                      /* postprocessor_count */
    NULL,                                                                   /* state_create */
    NULL,                                                                   /* state_destroy */
    NULL                                                                    /* user_data */
};

amark_error_t amark_syntax_emphasis_create(amark_extension_t **ext)
{
    if (ext == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    return amark_extension_create(&emphasis_desc, ext);
}
