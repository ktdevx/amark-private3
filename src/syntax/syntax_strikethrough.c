/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 規則: 取り消し線（GFM 0.29-gfm の 6.5 Strikethrough (extension)）。拡張名は AMARK_SYNTAX_STRIKETHROUGH_NAME。
 * 記述子は本ソースの静的な定数であり、user_data と解析状態を持たない。
 *
 * ノード種別 strikethrough（INLINE、INLINES。名前は AMARK_SYNTAX_STRIKETHROUGH_KIND_NAME）を定義する（要件 5.7）。
 * インライン構文（トリガー `~`、優先順位 10）は現在の位置からの `~` の並びの長さ n を数え、n がちょうど 2 の
 * ときだけ、共有部品 amark_syntax_flanking（syntax_chars.c）で求めた left-flanking を開けるか、right-flanking を
 * 閉じられるかとして parser-core のデリミタスタックに積む（仕様の解釈の記録: 取り消し線の開閉）。n が 2 で
 * なければ並び全体をテキストとして読み進める（要件 5.3。仕様の解釈の記録: 取り消し線の `~` の数は 2 個だけ）。
 * 照合のスタックの走査とブロックをまたがないこと、強調との入れ子、コードスパンなどの優先は parser-core の
 * デリミタ処理と既存の規則の優先に従う（要件 5.2、5.4、5.5）。行頭の 3 個以上の `~` はブロックの段階で
 * フェンスになる（要件 5.6）。
 */
#include "syntax/syntax_internal.h"

#include <amark/error.h>
#include <amark/extension.h>
#include <amark/inline_syntax.h>
#include <amark/node.h>
#include <amark/node_kind.h>
#include <amark/slice.h>
#include <amark/syntax.h>
#include <amark/syntax_node.h>

#include <stdbool.h>
#include <stddef.h>

/* 取り消し線のデリミタの並びの長さ（ちょうど 2 個だけを積む） */
#define STRIKETHROUGH_RUN_LEN 2u

static const amark_slice_t strikethrough_kind_name = {AMARK_SYNTAX_STRIKETHROUGH_KIND_NAME,
                                                      sizeof(AMARK_SYNTAX_STRIKETHROUGH_KIND_NAME) - 1};

static const amark_node_kind_desc_t strikethrough_node_kinds[] = {{
    {AMARK_SYNTAX_STRIKETHROUGH_KIND_NAME, sizeof(AMARK_SYNTAX_STRIKETHROUGH_KIND_NAME) - 1}, /* name */
    AMARK_NODE_CATEGORY_INLINE,                                                               /* category */
    AMARK_NODE_CONTENT_INLINES,                                                               /* content */
    false, /* requires_explicit_parent */
    NULL,  /* can_contain */
    NULL,  /* destroy_data */
    NULL   /* user_data */
}};

/* ---- デリミタの処理器 ---- */

/*
 * 照合: 積むのは長さ 2 の並びだけなので、開きと閉じは常に 2 個ずつ一致する。不一致がないため、分類を 1 つに
 * しても線形性の契約（分類内で単調）を満たす
 */
static size_t strikethrough_match(const amark_delimiter_info_t *opener, const amark_delimiter_info_t *closer,
                                  void *user_data)
{
    (void)opener;
    (void)closer;
    (void)user_data;

    return STRIKETHROUGH_RUN_LEN;
}

/* 閉じ側の分類: 常に 0 */
static unsigned strikethrough_closer_class(const amark_delimiter_info_t *closer, void *user_data)
{
    (void)closer;
    (void)user_data;

    return 0;
}

/* 呼び出された構文を含む拡張の strikethrough 種別の空のノードを作る */
static amark_error_t strikethrough_create_node(amark_inline_context_t *ctx, size_t used, void *user_data,
                                               amark_node_t **node)
{
    (void)used;
    (void)user_data;

    return amark_node_create_with_kind(
        amark_extension_find_kind(amark_inline_context_get_extension(ctx), strikethrough_kind_name), node);
}

static const amark_delimiter_handler_t strikethrough_handler = {
    strikethrough_match,        /* match */
    strikethrough_closer_class, /* closer_class */
    strikethrough_create_node,  /* create */
    NULL                        /* user_data */
};

/* ---- インライン構文 ---- */

/*
 * 現在の位置からの `~` の並びの長さ n を数える。n が 2 なら、内容の端を行末とみなした flanking で
 * can_open = left、can_close = right として積む。n が 2 でなければ並び全体をテキストとして追記して読み進める
 */
static amark_error_t strikethrough_parse(amark_inline_context_t *ctx, void *user_data, bool *handled)
{
    amark_slice_t content = amark_inline_context_get_content(ctx);
    size_t offset = amark_inline_context_get_offset(ctx);
    size_t n = 0;
    bool left;
    bool right;
    amark_error_t err;

    (void)user_data;

    *handled = false;

    while (((offset + n) < content.len) && (content.data[offset + n] == '~'))
    {
        n++;
    }

    if (n != STRIKETHROUGH_RUN_LEN)
    {
        err = amark_inline_context_append_text(ctx, amark_slice_make(content.data + offset, n));
        if (err != AMARK_OK)
        {
            return err;
        }
        amark_inline_context_advance(ctx, n);
        *handled = true;

        return AMARK_OK;
    }

    amark_syntax_flanking(content, offset, n, &left, &right, NULL, NULL);

    err = amark_inline_context_push_delimiter(ctx, &strikethrough_handler, n, left, right);
    if (err != AMARK_OK)
    {
        return err;
    }

    *handled = true;

    return AMARK_OK;
}

static const amark_inline_syntax_t strikethrough_syntax = {
    {"strikethrough", sizeof("strikethrough") - 1}, /* name */
    10,                                             /* priority */
    "~",                                            /* triggers */
    strikethrough_parse,                            /* parse */
    NULL                                            /* user_data */
};

static const amark_inline_syntax_t *const strikethrough_inline_syntaxes[] = {&strikethrough_syntax};

/* ---- 拡張 ---- */

static const amark_extension_desc_t strikethrough_desc = {
    {AMARK_SYNTAX_STRIKETHROUGH_NAME, sizeof(AMARK_SYNTAX_STRIKETHROUGH_NAME) - 1},   /* name */
    strikethrough_node_kinds,                                                         /* node_kinds */
    sizeof(strikethrough_node_kinds) / sizeof(strikethrough_node_kinds[0]),           /* node_kind_count */
    NULL,                                                                             /* block_syntaxes */
    0,                                                                                /* block_syntax_count */
    strikethrough_inline_syntaxes,                                                    /* inline_syntaxes */
    sizeof(strikethrough_inline_syntaxes) / sizeof(strikethrough_inline_syntaxes[0]), /* inline_syntax_count */
    NULL,                                                                             /* paragraph_processors */
    0,                                                                                /* paragraph_processor_count */
    NULL,                                                                             /* postprocessors */
    0,                                                                                /* postprocessor_count */
    NULL,                                                                             /* state_create */
    NULL,                                                                             /* state_destroy */
    NULL                                                                              /* user_data */
};

amark_error_t amark_syntax_strikethrough_create(amark_extension_t **ext)
{
    if (ext == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    return amark_extension_create(&strikethrough_desc, ext);
}
