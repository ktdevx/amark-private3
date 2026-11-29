/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 規則: リンク参照定義（CommonMark 0.31.2 の 4.7 Link reference definitions）。拡張名は
 * AMARK_SYNTAX_LINK_REFERENCE_DEFINITION_NAME。
 * 記述子は本ソースの静的な定数であり、新しいノード種別を宣言せず、user_data を使わない。
 * 骨組みの段階: 段落の内容の処理器は何も消費しない。
 */
#include <amark/block_syntax.h>
#include <amark/error.h>
#include <amark/extension.h>
#include <amark/slice.h>
#include <amark/syntax.h>

#include <stddef.h>

/* 段落の内容の処理器。骨組みの段階では何も消費しない */
static amark_error_t link_reference_definition_process(amark_block_context_t *ctx, amark_slice_t content,
                                                       size_t *consumed_lines, void *user_data)
{
    (void)ctx;
    (void)content;
    (void)user_data;

    *consumed_lines = 0;

    return AMARK_OK;
}

static const amark_paragraph_processor_t link_reference_definition_processor = {
    {"link_reference_definition", sizeof("link_reference_definition") - 1}, /* name */
    100,                                                                    /* priority */
    link_reference_definition_process,                                      /* process */
    NULL                                                                    /* user_data */
};

static const amark_paragraph_processor_t *const link_reference_definition_processors[] = {
    &link_reference_definition_processor};

static const amark_extension_desc_t link_reference_definition_desc = {
    {AMARK_SYNTAX_LINK_REFERENCE_DEFINITION_NAME, sizeof(AMARK_SYNTAX_LINK_REFERENCE_DEFINITION_NAME) - 1}, /* name */
    NULL,                                 /* node_kinds */
    0,                                    /* node_kind_count */
    NULL,                                 /* block_syntaxes */
    0,                                    /* block_syntax_count */
    NULL,                                 /* inline_syntaxes */
    0,                                    /* inline_syntax_count */
    link_reference_definition_processors, /* paragraph_processors */
    sizeof(link_reference_definition_processors) /
        sizeof(link_reference_definition_processors[0]), /* paragraph_processor_count */
    NULL,                                                /* postprocessors */
    0,                                                   /* postprocessor_count */
    NULL,                                                /* state_create */
    NULL,                                                /* state_destroy */
    NULL                                                 /* user_data */
};

amark_error_t amark_syntax_link_reference_definition_create(amark_extension_t **ext)
{
    if (ext == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    return amark_extension_create(&link_reference_definition_desc, ext);
}
