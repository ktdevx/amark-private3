/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 規則: 区切り線（CommonMark 0.31.2 の 4.1 Thematic breaks）。拡張名は AMARK_SYNTAX_THEMATIC_BREAK_NAME。
 * 記述子は本ソースの静的な定数であり、新しいノード種別を宣言せず、user_data を使わない。
 * 骨組みの段階: 開始の判定は常に不成立（AMARK_BLOCK_START_NONE）を返す。
 */
#include <amark/block_syntax.h>
#include <amark/error.h>
#include <amark/extension.h>
#include <amark/slice.h>
#include <amark/syntax.h>

#include <stddef.h>

/* 開始の判定。骨組みの段階では何も開かない */
static amark_error_t thematic_break_start(amark_block_context_t *ctx, void *user_data,
                                          amark_block_start_result_t *result)
{
    (void)ctx;
    (void)user_data;

    *result = AMARK_BLOCK_START_NONE;

    return AMARK_OK;
}

static const amark_block_syntax_t thematic_break_syntax = {
    {"thematic_break", sizeof("thematic_break") - 1}, /* name */
    60,                                               /* priority */
    "*-_",                                            /* start_chars */
    AMARK_BLOCK_CONTENT_NONE,                         /* content */
    0u,                                               /* flags */
    thematic_break_start,                             /* start */
    NULL,                                             /* continue_line */
    NULL,                                             /* finalize */
    NULL,                                             /* can_contain */
    NULL,                                             /* record_blank */
    NULL,                                             /* destroy_state */
    NULL                                              /* user_data */
};

static const amark_block_syntax_t *const thematic_break_block_syntaxes[] = {&thematic_break_syntax};

static const amark_extension_desc_t thematic_break_desc = {
    {AMARK_SYNTAX_THEMATIC_BREAK_NAME, sizeof(AMARK_SYNTAX_THEMATIC_BREAK_NAME) - 1}, /* name */
    NULL,                                                                             /* node_kinds */
    0,                                                                                /* node_kind_count */
    thematic_break_block_syntaxes,                                                    /* block_syntaxes */
    sizeof(thematic_break_block_syntaxes) / sizeof(thematic_break_block_syntaxes[0]), /* block_syntax_count */
    NULL,                                                                             /* inline_syntaxes */
    0,                                                                                /* inline_syntax_count */
    NULL,                                                                             /* paragraph_processors */
    0,                                                                                /* paragraph_processor_count */
    NULL,                                                                             /* postprocessors */
    0,                                                                                /* postprocessor_count */
    NULL,                                                                             /* state_create */
    NULL,                                                                             /* state_destroy */
    NULL                                                                              /* user_data */
};

amark_error_t amark_syntax_thematic_break_create(amark_extension_t **ext)
{
    if (ext == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    return amark_extension_create(&thematic_break_desc, ext);
}
