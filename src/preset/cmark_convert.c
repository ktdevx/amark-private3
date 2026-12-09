/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * CommonMark から HTML への簡易変換。全構文の CommonMark 方言（amark/cmark.h）で解析し、HTML レンダラ
 * （amark/html.h）で描画する。本体のソースで HTML のヘッダを include するのはこのファイルだけである。
 * 可変のグローバル状態を持たない。
 */
#include <amark/buffer.h>
#include <amark/cmark.h>
#include <amark/cmark_html.h>
#include <amark/dialect.h>
#include <amark/error.h>
#include <amark/html.h>
#include <amark/node.h>
#include <amark/parser.h>

#include <stddef.h>

amark_error_t amark_cmark_convert_to_html(const char *data, size_t len, const amark_parser_options_t *parse_opts,
                                          const amark_html_options_t *html_opts, amark_buffer_t *out)
{
    amark_dialect_t *dialect = NULL;
    amark_node_t *doc = NULL;
    amark_error_t err;

    if ((out == NULL) || ((len > 0) && (data == NULL)))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    err = amark_cmark_dialect_create(&dialect);
    if (err != AMARK_OK)
    {
        return err;
    }

    /* 解析の失敗では出力先に何も書かない */
    err = amark_parser_parse(dialect, data, len, parse_opts, &doc);
    if (err != AMARK_OK)
    {
        amark_dialect_destroy(dialect);
        return err;
    }

    /* html_opts の検証は html-renderer に委ねる。描画の失敗では html-renderer が out を呼び出し前の内容に戻す */
    err = amark_html_render(doc, html_opts, out);

    amark_node_destroy(doc);
    amark_dialect_destroy(dialect);

    return err;
}
