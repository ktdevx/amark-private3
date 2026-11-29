/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * インライン段階: インライン対象の内容を解析して対象のノードの子にする。
 *
 * 現在はインライン構文を呼ぶ仕組みを持たない最小の形で、内容が空でなければその全体を 1 つの text ノードに
 * する（4.4）。インライン対象を文書順に見つけて 1 つずつここへ渡すのはパーサ（parser.c）で、隣接する
 * テキストのまとめも全対象の解析の後にパーサが行う。
 */
#include "parser/parser_internal.h"

#include <stddef.h>

amark_error_t amark_inline_engine_parse(amark_node_t *target, amark_slice_t content)
{
    amark_node_t *text = NULL;
    amark_error_t err;

    if (content.len == 0)
    {
        return AMARK_OK;
    }

    err = amark_node_create(AMARK_NODE_TEXT, &text);
    if (err != AMARK_OK)
    {
        return err;
    }

    err = amark_node_set_literal(text, content);
    if (err == AMARK_OK)
    {
        err = amark_node_append_child(target, text);
    }

    if (err != AMARK_OK)
    {
        amark_node_destroy(text);
        return err;
    }

    return AMARK_OK;
}
