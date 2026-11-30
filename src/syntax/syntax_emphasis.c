/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 規則: 強調と強い強調（CommonMark 0.31.2 の 6.2 Emphasis and strong emphasis）。拡張名は AMARK_SYNTAX_EMPHASIS_NAME。
 * 記述子は本ソースの静的な定数であり、新しいノード種別を宣言せず、user_data を使わない。
 *
 * 現在の位置の `*` または `_` の並び（長さ n）について、直前の文字と直後の文字（内容の端は行末とみなす）から
 * left-flanking と right-flanking を決め、開けるか・閉じられるかを parser-core のデリミタスタックに登録する
 * （要件 7.1）。照合のスタックの走査（openers_bottom による線形性を含む）は parser-core が行い、本規則の
 * デリミタ処理器は照合（rule of 3）、閉じ側の分類、ノードの生成だけを受け持つ（要件 7.2）。
 * 再帰を使わず、解析状態を持たない。
 */
#include "syntax/syntax_internal.h"

#include <amark/error.h>
#include <amark/extension.h>
#include <amark/inline_syntax.h>
#include <amark/node.h>
#include <amark/node_kind.h>
#include <amark/slice.h>
#include <amark/syntax.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * 照合（rule of 3）: どちらかが両用（閉じ側が開ける、または開き側が閉じられる）で、積んだときの長さの和が
 * 3 の倍数、かつ閉じ側の長さが 3 の倍数でなければ一致しない。それ以外は両方に 2 個以上残っていれば 2
 * （強い強調）、そうでなければ 1（強調）。一致しないかどうかは、閉じ側の can_open と original_len % 3
 * （closer_class の分類）を固定すると開き側だけで決まるので、分類内で単調という線形性の契約を満たす
 */
static size_t emphasis_match(const amark_delimiter_info_t *opener, const amark_delimiter_info_t *closer,
                             void *user_data)
{
    (void)user_data;

    if ((closer->can_open || opener->can_close) && (((opener->original_len + closer->original_len) % 3u) == 0u) &&
        ((closer->original_len % 3u) != 0u))
    {
        return 0;
    }

    if ((opener->len >= 2u) && (closer->len >= 2u))
    {
        return 2;
    }

    return 1;
}

/* 閉じ側の分類: (can_open ? 3 : 0) + original_len % 3（CommonMark の openers_bottom の添字と同じ） */
static unsigned emphasis_closer_class(const amark_delimiter_info_t *closer, void *user_data)
{
    (void)user_data;

    return (closer->can_open ? 3u : 0u) + (unsigned)(closer->original_len % 3u);
}

/* used == 2 なら STRONG、それ以外（1）なら EMPHASIS の空のノードを作る */
static amark_error_t emphasis_create_node(amark_inline_context_t *ctx, size_t used, void *user_data,
                                          amark_node_t **node)
{
    (void)ctx;
    (void)user_data;

    return amark_node_create((used == 2u) ? AMARK_NODE_STRONG : AMARK_NODE_EMPHASIS, node);
}

static const amark_delimiter_handler_t emphasis_handler = {
    emphasis_match,        /* match */
    emphasis_closer_class, /* closer_class */
    emphasis_create_node,  /* create */
    NULL                   /* user_data */
};

/*
 * インラインの解析。並びの長さ n、直前の文字 before、直後の文字 after から:
 * - left-flanking: after が空白でなく、かつ（after が句読点でない、または before が空白か句読点）
 * - right-flanking: before が空白でなく、かつ（before が句読点でない、または after が空白か句読点）
 * `*` は can_open = left、can_close = right。`_` は単語内で開閉しないよう、can_open = left かつ（right でない、
 * または before が句読点）、can_close = right かつ（left でない、または after が句読点）
 */
static amark_error_t emphasis_parse(amark_inline_context_t *ctx, void *user_data, bool *handled)
{
    amark_slice_t content = amark_inline_context_get_content(ctx);
    size_t offset = amark_inline_context_get_offset(ctx);
    char delimiter;
    size_t n = 0;
    uint32_t before;
    uint32_t after;
    bool before_space;
    bool before_punct;
    bool after_space;
    bool after_punct;
    bool left;
    bool right;
    bool can_open;
    bool can_close;
    amark_error_t err;

    (void)user_data;

    *handled = false;

    delimiter = content.data[offset];
    while (((offset + n) < content.len) && (content.data[offset + n] == delimiter))
    {
        n++;
    }

    before = amark_syntax_char_before(content, offset);
    after = amark_syntax_char_at(content, offset + n);
    before_space = amark_unicode_is_whitespace(before);
    before_punct = amark_unicode_is_punctuation(before);
    after_space = amark_unicode_is_whitespace(after);
    after_punct = amark_unicode_is_punctuation(after);

    left = !after_space && (!after_punct || before_space || before_punct);
    right = !before_space && (!before_punct || after_space || after_punct);

    if (delimiter == '_')
    {
        can_open = left && (!right || before_punct);
        can_close = right && (!left || after_punct);
    }
    else
    {
        can_open = left;
        can_close = right;
    }

    err = amark_inline_context_push_delimiter(ctx, &emphasis_handler, n, can_open, can_close);
    if (err != AMARK_OK)
    {
        return err;
    }

    *handled = true;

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
