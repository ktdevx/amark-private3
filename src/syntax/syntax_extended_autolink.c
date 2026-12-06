/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 規則: 拡張オートリンク（GFM 0.29-gfm の 6.9 Autolinks (extension)）。拡張名は AMARK_SYNTAX_EXTENDED_AUTOLINK_NAME。
 * 記述子は本ソースの静的な定数であり、新しいノード種別を宣言せず（標準の LINK と TEXT を作る）、user_data と解析
 * 状態を持たない。
 *
 * インライン構文 extended_autolink（トリガー `w`、`h`、`H`、`f`、`F`、優先順位 10）は、現在の位置が拡張オート
 * リンクを始められる位置（共有部品 AutolinkScan の amark_syntax_autolink_can_start。内容の先頭、空白、`*`、`_`、
 * `~`、`(` の後）でないとき、または開いたブラケット（`[` か `![`。有効・無効を問わず、閉じられずに残ったものを
 * 含む）があるとき（amark_inline_context_get_top_bracket が NULL でない）は、定数時間で処理せずに返す。URL は
 * 空白か `<` まで読むので、ブラケットの中で始めると `](宛先)` まで飲み込んで外側のリンクや画像を壊すためである
 * （cmark-gfm と同じ。要件 6.12、仕様の解釈の記録: リンクの中）。それ以外なら amark_syntax_scan_extended_url で
 * `www.` またはスキーム付きの URL を走査し、成立すれば標準の LINK（宛先は `www.` なら `http://` を前置した文字列、
 * それ以外は元の文字列。title は空）に元の文字列の TEXT を子として置き、URL の終わりまで読み進める（要件 6.1、
 * 6.2、6.11、6.13）。エスケープと文字参照は解決しない。リンクの開き括弧を無効化しない。
 *
 * コードスパン、`<` `>` のオートリンク、生 HTML は、先に別のトリガーで内容ごと読み進められるので、その中の文字で
 * この構文は呼ばれない。エスケープや文字参照の後の文字は直前の文字（`.` や `;`）の条件で始められない。ブラケットの
 * 中で URL を作らないので、入れ子のリンクは生じない。メールアドレスの後処理 extended_autolink_email（優先順位 100）
 * は LINK の子孫を対象にしない。
 *
 * 時間: 始められない位置では定数時間。成立した走査の分は読み進めるので、成立しなかった走査の分だけが重複しうるが、
 * その上限は AutolinkScan の `_` の対策で内容の長さに比例する範囲に抑えられる（syntax_internal.h）。
 */
#include "syntax/syntax_internal.h"

#include <amark/error.h>
#include <amark/extension.h>
#include <amark/inline_syntax.h>
#include <amark/memory.h>
#include <amark/node.h>
#include <amark/slice.h>
#include <amark/syntax.h>

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

/* `www.` で始まる URL の宛先に前置する接頭辞 */
#define EXTENDED_AUTOLINK_WWW_PREFIX "http://"

/* url を宛先とし、text を子のテキストとする標準の LINK を作る。失敗すれば何も残さない */
static amark_error_t extended_autolink_create_link(amark_slice_t url, amark_slice_t text, amark_node_t **link)
{
    amark_node_t *node = NULL;
    amark_node_t *child = NULL;
    amark_error_t err;

    err = amark_node_create(AMARK_NODE_LINK, &node);
    if (err != AMARK_OK)
    {
        return err;
    }

    err = amark_node_set_url(node, url);
    if (err == AMARK_OK)
    {
        err = amark_node_create(AMARK_NODE_TEXT, &child);
    }

    if (err == AMARK_OK)
    {
        err = amark_node_set_literal(child, text);
        if (err == AMARK_OK)
        {
            err = amark_node_append_child(node, child);
        }

        if (err != AMARK_OK)
        {
            amark_node_destroy(child);
        }
    }

    if (err != AMARK_OK)
    {
        amark_node_destroy(node);

        return err;
    }

    *link = node;

    return AMARK_OK;
}

/* text の URL の LINK を作る。is_www なら宛先は `http://` を前置した文字列 */
static amark_error_t extended_autolink_create_url_link(amark_slice_t text, bool is_www, amark_node_t **link)
{
    static const char prefix[] = EXTENDED_AUTOLINK_WWW_PREFIX;
    size_t prefix_len = sizeof(prefix) - 1u;
    char *url;
    amark_error_t err;

    if (!is_www)
    {
        return extended_autolink_create_link(text, text, link);
    }

    url = (char *)amark_malloc(prefix_len + text.len);
    if (url == NULL)
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    memcpy(url, prefix, prefix_len);
    memcpy(url + prefix_len, text.data, text.len);
    err = extended_autolink_create_link(amark_slice_make(url, prefix_len + text.len), text, link);
    amark_free(url);

    return err;
}

/* インラインの解析。現在の位置はトリガーの文字（`w`、`h`、`H`、`f`、`F`） */
static amark_error_t extended_autolink_parse(amark_inline_context_t *ctx, void *user_data, bool *handled)
{
    amark_slice_t content = amark_inline_context_get_content(ctx);
    size_t offset = amark_inline_context_get_offset(ctx);
    amark_node_t *link = NULL;
    bool is_www = false;
    size_t end;
    amark_error_t err;

    (void)user_data;

    *handled = false;

    if (!amark_syntax_autolink_can_start(content, offset) || (amark_inline_context_get_top_bracket(ctx) != NULL))
    {
        return AMARK_OK;
    }

    end = amark_syntax_scan_extended_url(content, offset, &is_www);
    if (end == 0)
    {
        return AMARK_OK;
    }

    err = extended_autolink_create_url_link(amark_slice_make(content.data + offset, end - offset), is_www, &link);
    if (err != AMARK_OK)
    {
        return err;
    }

    err = amark_inline_context_append_node(ctx, link);
    if (err != AMARK_OK)
    {
        return err;
    }

    amark_inline_context_advance(ctx, end - offset);
    *handled = true;

    return AMARK_OK;
}

static const amark_inline_syntax_t extended_autolink_syntax = {
    {"extended_autolink", sizeof("extended_autolink") - 1}, /* name */
    10,                                                     /* priority */
    "whHfF",                                                /* triggers */
    extended_autolink_parse,                                /* parse */
    NULL                                                    /* user_data */
};

static const amark_inline_syntax_t *const extended_autolink_inline_syntaxes[] = {&extended_autolink_syntax};

static const amark_extension_desc_t extended_autolink_desc = {
    {AMARK_SYNTAX_EXTENDED_AUTOLINK_NAME, sizeof(AMARK_SYNTAX_EXTENDED_AUTOLINK_NAME) - 1},   /* name */
    NULL,                                                                                     /* node_kinds */
    0,                                                                                        /* node_kind_count */
    NULL,                                                                                     /* block_syntaxes */
    0,                                                                                        /* block_syntax_count */
    extended_autolink_inline_syntaxes,                                                        /* inline_syntaxes */
    sizeof(extended_autolink_inline_syntaxes) / sizeof(extended_autolink_inline_syntaxes[0]), /* inline_syntax_count */
    NULL,                                                                                     /* paragraph_processors */
    0,    /* paragraph_processor_count */
    NULL, /* postprocessors */
    0,    /* postprocessor_count */
    NULL, /* state_create */
    NULL, /* state_destroy */
    NULL  /* user_data */
};

amark_error_t amark_syntax_extended_autolink_create(amark_extension_t **ext)
{
    if (ext == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    return amark_extension_create(&extended_autolink_desc, ext);
}
