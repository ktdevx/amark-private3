/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 規則: 名前付き・数値文字参照（CommonMark 0.31.2 の 2.5 Entity and numeric character references）。拡張名は
 * AMARK_SYNTAX_ENTITY_NAME。 記述子は本ソースの静的な定数であり、新しいノード種別を宣言せず、user_data を使わない。
 *
 * `&` から成立する文字参照（amark_syntax_decode_entity）を復号した文字のテキストにして、参照のバイト数だけ
 * 進める（要件 6.2）。復号した文字は保留テキストになるため、強調などの記号として解釈されず、行末の文字参照も
 * 改行のノードにならない。成立しなければ処理せず、`&` はテキストになる（要件 6.3）
 */
#include "syntax/syntax_internal.h"

#include <amark/buffer.h>
#include <amark/inline_syntax.h>
#include <amark/error.h>
#include <amark/extension.h>
#include <amark/slice.h>
#include <amark/syntax.h>

#include <stdbool.h>
#include <stddef.h>

/* インラインの解析。現在の位置は `&` */
static amark_error_t entity_parse(amark_inline_context_t *ctx, void *user_data, bool *handled)
{
    amark_buffer_t decoded;
    size_t consumed = 0;
    amark_error_t err;

    (void)user_data;

    *handled = false;

    /* 復号した文字（高々 2 コードポイント）を一時バッファに受ける。不成立なら確保しない */
    amark_buffer_init(&decoded);
    err = amark_syntax_decode_entity(amark_inline_context_get_content(ctx), amark_inline_context_get_offset(ctx),
                                     &decoded, &consumed);

    if ((err == AMARK_OK) && (consumed > 0))
    {
        err = amark_inline_context_append_text(ctx, amark_buffer_as_slice(&decoded));
    }

    amark_buffer_deinit(&decoded);

    if ((err != AMARK_OK) || (consumed == 0))
    {
        return err;
    }

    amark_inline_context_advance(ctx, consumed);
    *handled = true;

    return AMARK_OK;
}

static const amark_inline_syntax_t entity_syntax = {
    {"entity", sizeof("entity") - 1}, /* name */
    10,                               /* priority */
    "&",                              /* triggers */
    entity_parse,                     /* parse */
    NULL                              /* user_data */
};

static const amark_inline_syntax_t *const entity_inline_syntaxes[] = {&entity_syntax};

static const amark_extension_desc_t entity_desc = {
    {AMARK_SYNTAX_ENTITY_NAME, sizeof(AMARK_SYNTAX_ENTITY_NAME) - 1},   /* name */
    NULL,                                                               /* node_kinds */
    0,                                                                  /* node_kind_count */
    NULL,                                                               /* block_syntaxes */
    0,                                                                  /* block_syntax_count */
    entity_inline_syntaxes,                                             /* inline_syntaxes */
    sizeof(entity_inline_syntaxes) / sizeof(entity_inline_syntaxes[0]), /* inline_syntax_count */
    NULL,                                                               /* paragraph_processors */
    0,                                                                  /* paragraph_processor_count */
    NULL,                                                               /* postprocessors */
    0,                                                                  /* postprocessor_count */
    NULL,                                                               /* state_create */
    NULL,                                                               /* state_destroy */
    NULL                                                                /* user_data */
};

amark_error_t amark_syntax_entity_create(amark_extension_t **ext)
{
    if (ext == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    return amark_extension_create(&entity_desc, ext);
}
