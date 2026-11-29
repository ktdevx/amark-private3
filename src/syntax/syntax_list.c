/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 規則: リストとリスト項目（CommonMark 0.31.2 の 5.2 List items、5.3 Lists）。拡張名は AMARK_SYNTAX_LIST_NAME。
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
static amark_error_t list_start(amark_block_context_t *ctx, void *user_data, amark_block_start_result_t *result)
{
    (void)ctx;
    (void)user_data;

    *result = AMARK_BLOCK_START_NONE;

    return AMARK_OK;
}

static const amark_block_syntax_t list_item_syntax = {
    {"list_item", sizeof("list_item") - 1}, /* name */
    70,                                     /* priority */
    "*+-0123456789",                        /* start_chars */
    AMARK_BLOCK_CONTENT_BLOCKS,             /* content */
    0u,                                     /* flags */
    list_start,                             /* start */
    NULL,                                   /* continue_line */
    NULL,                                   /* finalize */
    NULL,                                   /* can_contain */
    NULL,                                   /* record_blank */
    NULL,                                   /* destroy_state */
    NULL                                    /* user_data */
};

/* 開始の判定を持たない（項目の開始からだけ開かれる）。優先順位は使われない */
static const amark_block_syntax_t list_syntax = {
    {"list", sizeof("list") - 1}, /* name */
    70,                           /* priority */
    NULL,                         /* start_chars */
    AMARK_BLOCK_CONTENT_BLOCKS,   /* content */
    0u,                           /* flags */
    NULL,                         /* start */
    NULL,                         /* continue_line */
    NULL,                         /* finalize */
    NULL,                         /* can_contain */
    NULL,                         /* record_blank */
    NULL,                         /* destroy_state */
    NULL                          /* user_data */
};

static const amark_block_syntax_t *const list_block_syntaxes[] = {&list_item_syntax, &list_syntax};

static const amark_extension_desc_t list_desc = {
    {AMARK_SYNTAX_LIST_NAME, sizeof(AMARK_SYNTAX_LIST_NAME) - 1}, /* name */
    NULL,                                                         /* node_kinds */
    0,                                                            /* node_kind_count */
    list_block_syntaxes,                                          /* block_syntaxes */
    sizeof(list_block_syntaxes) / sizeof(list_block_syntaxes[0]), /* block_syntax_count */
    NULL,                                                         /* inline_syntaxes */
    0,                                                            /* inline_syntax_count */
    NULL,                                                         /* paragraph_processors */
    0,                                                            /* paragraph_processor_count */
    NULL,                                                         /* postprocessors */
    0,                                                            /* postprocessor_count */
    NULL,                                                         /* state_create */
    NULL,                                                         /* state_destroy */
    NULL                                                          /* user_data */
};

amark_error_t amark_syntax_list_create(amark_extension_t **ext)
{
    if (ext == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    return amark_extension_create(&list_desc, ext);
}
