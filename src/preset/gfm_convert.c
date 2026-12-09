/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * GFM から HTML への簡易変換。全規則の GFM 方言（amark/gfm.h）で解析し、GFM の規則の HTML 出力
 * （amark/syntax_html.h）を登録した HTML レンダラ（amark/html.h）で描画する。利用者が同じ手順を書いた場合と同じ
 * 公開 API だけを使う。可変のグローバル状態を持たない。
 */
#include <amark/buffer.h>
#include <amark/dialect.h>
#include <amark/error.h>
#include <amark/gfm.h>
#include <amark/gfm_html.h>
#include <amark/html.h>
#include <amark/node.h>
#include <amark/parser.h>
#include <amark/syntax_html.h>

#include <stddef.h>

amark_error_t amark_gfm_convert_to_html(const char *data, size_t len, const amark_parser_options_t *parse_opts,
                                        const amark_html_options_t *html_opts, amark_buffer_t *out)
{
    amark_dialect_t *dialect = NULL;
    amark_node_t *doc = NULL;
    amark_html_renderer_t *renderer = NULL;
    amark_error_t err;

    if ((out == NULL) || ((len > 0) && (data == NULL)))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    err = amark_gfm_dialect_create(&dialect);
    if (err != AMARK_OK)
    {
        return err;
    }

    /* 解析の失敗では出力先に何も書かない */
    err = amark_parser_parse(dialect, data, len, parse_opts, &doc);
    if (err == AMARK_OK)
    {
        /* html_opts の検証は html-renderer に委ねる */
        err = amark_html_renderer_create(html_opts, &renderer);
    }

    if (err == AMARK_OK)
    {
        err = amark_syntax_html_register(renderer, dialect);
    }

    if (err == AMARK_OK)
    {
        /* 描画の失敗では html-renderer が out を呼び出し前の内容に戻す */
        err = amark_html_renderer_render(renderer, doc, out);
    }

    /* 破棄はレンダラ、文書、方言の順（文書とレンダラを方言より先に破棄する） */
    amark_html_renderer_destroy(renderer);
    amark_node_destroy(doc);
    amark_dialect_destroy(dialect);

    return err;
}
