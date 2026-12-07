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
 * 中で URL を作らないので、入れ子のリンクは生じない。
 *
 * 後処理 extended_autolink_email（優先順位 100）は、インライン段階と隣接テキストのまとめの後に文書を 1 回走査する
 * （要件 6.8〜6.10、6.12）。LINK に入ったらその子孫を飛ばす（リンクのテキストの中のアドレスをリンクにしない）。
 * それ以外の TEXT は、`@` を左から順に探して amark_syntax_scan_extended_email で走査し（lower_bound は同じテキストの
 * 直前のアドレスの終わり）、1 つ以上成立すれば、元の文字列を 1 回だけ読んで「テキスト、LINK（宛先は `mailto:` を
 * 前置したアドレス、子はアドレスの TEXT）、テキスト…」の新しいノードを元のノードの前に並べ、元のノードを破棄する。
 * 空のテキストは作らない。元のテキストの前後の兄弟は（まとめの後なので）テキストでなく、分割で作るテキストの間には
 * 必ず LINK が入るので、隣接するテキストは生じない。親が LINK を受け入れない TEXT（拡張種別の親）は対象にしない。
 * コードスパン（CODE）と生 HTML（HTML_INLINE）は TEXT でないので対象にならない。エスケープや文字参照で作った
 * `@` も、まとめた後のテキストの文字として扱う（cmark-gfm と同じ）。確保に失敗すれば、そのテキストで作ったノードを
 * 取り除いて AMARK_ERROR_NO_MEMORY を返す（解析はそのエラーで失敗する）。
 *
 * 時間: 始められない位置では定数時間。成立した走査の分は読み進めるので、成立しなかった走査の分だけが重複しうるが、
 * その上限は AutolinkScan の `_` の対策で内容の長さに比例する範囲に抑えられる（syntax_internal.h）。後処理は各ノードを
 * 定数回たどり、各 TEXT の内容を `@` の探索と走査で定数回読む（走査は左右とも隣の `@` を越えて読まない）。
 */
#include "syntax/syntax_internal.h"

#include <amark/error.h>
#include <amark/extension.h>
#include <amark/inline_syntax.h>
#include <amark/memory.h>
#include <amark/node.h>
#include <amark/node_kind.h>
#include <amark/slice.h>
#include <amark/syntax.h>

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

/* `www.` で始まる URL の宛先に前置する接頭辞 */
#define EXTENDED_AUTOLINK_WWW_PREFIX "http://"

/* メールアドレスの宛先に前置する接頭辞 */
#define EXTENDED_AUTOLINK_EMAIL_PREFIX "mailto:"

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

/* text[start, end) の TEXT を作って sibling の前に置く。失敗すれば何も残さない */
static amark_error_t extended_autolink_insert_text(amark_node_t *sibling, amark_slice_t text, size_t start, size_t end)
{
    amark_node_t *node = NULL;
    amark_error_t err;

    err = amark_node_create(AMARK_NODE_TEXT, &node);
    if (err == AMARK_OK)
    {
        err = amark_node_set_literal(node, amark_slice_make(text.data + start, end - start));
    }

    if (err == AMARK_OK)
    {
        err = amark_node_insert_before(sibling, node);
    }

    if (err != AMARK_OK)
    {
        amark_node_destroy(node);
    }

    return err;
}

/*
 * text[start, end) のメールアドレスの LINK を作って sibling の前に置く。url は `mailto:` を書いた作業領域
 * （`mailto:` とアドレスが入る大きさ）。失敗すれば何も残さない
 */
static amark_error_t extended_autolink_insert_email(amark_node_t *sibling, char *url, amark_slice_t text, size_t start,
                                                    size_t end)
{
    static const char prefix[] = EXTENDED_AUTOLINK_EMAIL_PREFIX;
    size_t prefix_len = sizeof(prefix) - 1u;
    amark_slice_t address = amark_slice_make(text.data + start, end - start);
    amark_node_t *link = NULL;
    amark_error_t err;

    memcpy(url + prefix_len, address.data, address.len);
    err = extended_autolink_create_link(amark_slice_make(url, prefix_len + address.len), address, &link);
    if (err != AMARK_OK)
    {
        return err;
    }

    err = amark_node_insert_before(sibling, link);
    if (err != AMARK_OK)
    {
        amark_node_destroy(link);
    }

    return err;
}

/*
 * TEXT の node の中のメールアドレスを LINK にする。アドレスがあれば、分割したノードを node の前に並べて node を
 * 破棄する。失敗すれば並べたノードを取り除き、node を残してエラーを返す
 */
static amark_error_t extended_autolink_split_text(amark_node_t *node)
{
    static const char prefix[] = EXTENDED_AUTOLINK_EMAIL_PREFIX;
    size_t prefix_len = sizeof(prefix) - 1u;
    amark_slice_t text = amark_node_get_literal(node);
    amark_node_t *first = NULL;
    char *url = NULL;
    size_t done = 0;
    size_t at = 0;
    amark_error_t err = AMARK_OK;

    while (at < text.len)
    {
        const char *found = (const char *)memchr(text.data + at, '@', text.len - at);
        size_t start;
        size_t end;

        if (found == NULL)
        {
            break;
        }

        at = (size_t)(found - text.data);
        if (!amark_syntax_scan_extended_email(text, at, done, &start, &end))
        {
            at++;
            continue;
        }

        if (url == NULL)
        {
            /* アドレスは text より長くならない */
            url = (char *)amark_malloc(prefix_len + text.len);
            if (url == NULL)
            {
                err = AMARK_ERROR_NO_MEMORY;
                break;
            }

            memcpy(url, prefix, prefix_len);
        }

        if (start > done)
        {
            err = extended_autolink_insert_text(node, text, done, start);
            if (err != AMARK_OK)
            {
                break;
            }

            if (first == NULL)
            {
                first = amark_node_get_previous(node);
            }
        }

        err = extended_autolink_insert_email(node, url, text, start, end);
        if (err != AMARK_OK)
        {
            break;
        }

        if (first == NULL)
        {
            first = amark_node_get_previous(node);
        }

        done = end;
        at = end;
    }

    if ((err == AMARK_OK) && (first != NULL) && (done < text.len))
    {
        err = extended_autolink_insert_text(node, text, done, text.len);
    }

    amark_free(url);

    if (err != AMARK_OK)
    {
        /* 並べたノードを取り除き、元のノードだけを残す */
        while (first != NULL)
        {
            amark_node_t *next = amark_node_get_next(first);

            if (first == node)
            {
                break;
            }

            amark_node_destroy(first);
            first = next;
        }

        return err;
    }

    if (first != NULL)
    {
        amark_node_destroy(node);
    }

    return AMARK_OK;
}

/* 前順で node の次に訪れるノード（node の子孫を飛ばす）。root の外へは出ない */
static amark_node_t *extended_autolink_skip(amark_node_t *root, amark_node_t *node)
{
    while ((node != NULL) && (node != root))
    {
        amark_node_t *next = amark_node_get_next(node);

        if (next != NULL)
        {
            return next;
        }

        node = amark_node_get_parent(node);
    }

    return NULL;
}

/* 後処理: LINK の外の TEXT のメールアドレスを LINK にする */
static amark_error_t extended_autolink_email_process(amark_node_t *doc, amark_definition_table_t *definitions,
                                                     void *state, void *user_data)
{
    const amark_node_kind_t *link_kind = amark_node_kind_get_standard(AMARK_NODE_LINK);
    amark_node_t *node = amark_node_get_first_child(doc);

    (void)definitions;
    (void)state;
    (void)user_data;

    while (node != NULL)
    {
        amark_node_type_t type = amark_node_get_type(node);
        amark_node_t *first_child = amark_node_get_first_child(node);

        if (type == AMARK_NODE_TEXT)
        {
            amark_node_t *next = extended_autolink_skip(doc, node);

            if (amark_node_kind_can_contain(amark_node_get_kind(amark_node_get_parent(node)), link_kind))
            {
                amark_error_t err = extended_autolink_split_text(node);

                if (err != AMARK_OK)
                {
                    return err;
                }
            }

            node = next;
        }
        else if ((type != AMARK_NODE_LINK) && (first_child != NULL))
        {
            node = first_child;
        }
        else
        {
            node = extended_autolink_skip(doc, node);
        }
    }

    return AMARK_OK;
}

static const amark_postprocessor_t extended_autolink_email_postprocessor = {
    {"extended_autolink_email", sizeof("extended_autolink_email") - 1}, /* name */
    100,                                                                /* priority */
    extended_autolink_email_process,                                    /* process */
    NULL                                                                /* user_data */
};

static const amark_postprocessor_t *const extended_autolink_postprocessors[] = {&extended_autolink_email_postprocessor};

static const amark_extension_desc_t extended_autolink_desc = {
    {AMARK_SYNTAX_EXTENDED_AUTOLINK_NAME, sizeof(AMARK_SYNTAX_EXTENDED_AUTOLINK_NAME) - 1},   /* name */
    NULL,                                                                                     /* node_kinds */
    0,                                                                                        /* node_kind_count */
    NULL,                                                                                     /* block_syntaxes */
    0,                                                                                        /* block_syntax_count */
    extended_autolink_inline_syntaxes,                                                        /* inline_syntaxes */
    sizeof(extended_autolink_inline_syntaxes) / sizeof(extended_autolink_inline_syntaxes[0]), /* inline_syntax_count */
    NULL,                                                                                     /* paragraph_processors */
    0,                                /* paragraph_processor_count */
    extended_autolink_postprocessors, /* postprocessors */
    sizeof(extended_autolink_postprocessors) / sizeof(extended_autolink_postprocessors[0]), /* postprocessor_count */
    NULL,                                                                                   /* state_create */
    NULL,                                                                                   /* state_destroy */
    NULL                                                                                    /* user_data */
};

amark_error_t amark_syntax_extended_autolink_create(amark_extension_t **ext)
{
    if (ext == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    return amark_extension_create(&extended_autolink_desc, ext);
}
