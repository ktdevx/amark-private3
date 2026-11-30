/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 規則: オートリンク（CommonMark 0.31.2 の 6.5 Autolinks）。拡張名は AMARK_SYNTAX_AUTOLINK_NAME。
 * 記述子は本ソースの静的な定数であり、新しいノード種別を宣言せず、user_data を使わない。
 *
 * 現在の位置の `<` から、URI（スキーム + `:` + ASCII の制御文字・スペース・`<`・`>` を含まない並び）または
 * メールアドレス（0.31.2 の文法）が続いて `>` で閉じれば、LINK（URI はそのまま、メールは `mailto:` を前置した
 * url、title は空）に、`<` と `>` の間の元の文字列の TEXT を子として置く（要件 6.8）。エスケープと文字参照は
 * 解決しない。リンクの開き括弧を無効化しない。成立しなければ処理せず、同じトリガーの生 HTML（優先順位 20）が
 * 試される。走査は `>` か不成立の文字までの前方の 1 回で、内容の長さに対する記憶を必要としない
 * （URI の並びは `<` で必ず止まり、メールは最初の `@` の後の不成立の文字で止まる）。
 */
#include <amark/inline_syntax.h>
#include <amark/error.h>
#include <amark/extension.h>
#include <amark/memory.h>
#include <amark/node.h>
#include <amark/node_kind.h>
#include <amark/slice.h>
#include <amark/syntax.h>

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

/* スキームの最短・最長の文字数 */
#define AUTOLINK_SCHEME_MIN 2u
#define AUTOLINK_SCHEME_MAX 32u

/* メールアドレスのドメインのラベルの最大文字数 */
#define AUTOLINK_LABEL_MAX 63u

static bool autolink_is_alpha(unsigned char c)
{
    return ((c >= 'a') && (c <= 'z')) || ((c >= 'A') && (c <= 'Z'));
}

static bool autolink_is_alnum(unsigned char c)
{
    return autolink_is_alpha(c) || ((c >= '0') && (c <= '9'));
}

/* メールアドレスの `@` の前に使える文字（英数字と .!#$%&'*+/=?^_`{|}~-） */
static bool autolink_is_email_local(unsigned char c)
{
    return autolink_is_alnum(c) || ((c != '\0') && (strchr(".!#$%&'*+/=?^_`{|}~-", (int)c) != NULL));
}

/*
 * content の start（`<` の直後）から URI の並びを走査し、成立すれば閉じの `>` の位置を *close に書いて真を返す
 */
static bool autolink_scan_uri(amark_slice_t content, size_t start, size_t *close)
{
    size_t pos = start;

    if ((pos >= content.len) || !autolink_is_alpha((unsigned char)content.data[pos]))
    {
        return false;
    }

    pos++;
    while ((pos < content.len) && ((pos - start) <= AUTOLINK_SCHEME_MAX))
    {
        unsigned char c = (unsigned char)content.data[pos];

        if (!autolink_is_alnum(c) && (c != '+') && (c != '.') && (c != '-'))
        {
            break;
        }

        pos++;
    }

    if (((pos - start) < AUTOLINK_SCHEME_MIN) || ((pos - start) > AUTOLINK_SCHEME_MAX) || (pos >= content.len) ||
        (content.data[pos] != ':'))
    {
        return false;
    }

    for (pos++; pos < content.len; pos++)
    {
        unsigned char c = (unsigned char)content.data[pos];

        if (c == '>')
        {
            *close = pos;

            return true;
        }

        if ((c <= 0x20u) || (c == 0x7Fu) || (c == '<'))
        {
            return false;
        }
    }

    return false;
}

/*
 * content の start（`<` の直後）からメールアドレスを走査し、成立すれば閉じの `>` の位置を *close に書いて
 * 真を返す。ドメインは 1 個以上のラベルを `.` で区切ったもので、ラベルは英数字で始まり英数字で終わる
 * 63 文字以下の英数字と `-` の並び
 */
static bool autolink_scan_email(amark_slice_t content, size_t start, size_t *close)
{
    size_t pos = start;

    while ((pos < content.len) && autolink_is_email_local((unsigned char)content.data[pos]))
    {
        pos++;
    }

    if ((pos == start) || (pos >= content.len) || (content.data[pos] != '@'))
    {
        return false;
    }

    pos++;
    for (;;)
    {
        size_t label = pos;

        while ((pos < content.len) &&
               (autolink_is_alnum((unsigned char)content.data[pos]) || (content.data[pos] == '-')))
        {
            pos++;
        }

        if ((pos == label) || ((pos - label) > AUTOLINK_LABEL_MAX) || (content.data[label] == '-') ||
            (content.data[pos - 1u] == '-') || (pos >= content.len))
        {
            return false;
        }

        if (content.data[pos] == '>')
        {
            *close = pos;

            return true;
        }

        if (content.data[pos] != '.')
        {
            return false;
        }

        pos++;
    }
}

/* url を宛先とし、text を子のテキストとする LINK を置く */
static amark_error_t autolink_append(amark_inline_context_t *ctx, amark_slice_t url, amark_slice_t text)
{
    amark_node_t *link = NULL;
    amark_node_t *child = NULL;
    amark_error_t err;

    err = amark_node_create(AMARK_NODE_LINK, &link);
    if (err != AMARK_OK)
    {
        return err;
    }

    err = amark_node_set_url(link, url);
    if (err == AMARK_OK)
    {
        err = amark_node_create(AMARK_NODE_TEXT, &child);
    }

    if (err == AMARK_OK)
    {
        err = amark_node_set_literal(child, text);
        if (err == AMARK_OK)
        {
            err = amark_node_append_child(link, child);
        }

        if (err != AMARK_OK)
        {
            amark_node_destroy(child);
        }
    }

    if (err != AMARK_OK)
    {
        amark_node_destroy(link);

        return err;
    }

    return amark_inline_context_append_node(ctx, link);
}

/* メールアドレスの宛先（`mailto:` + text）を確保して LINK を置く */
static amark_error_t autolink_append_email(amark_inline_context_t *ctx, amark_slice_t text)
{
    static const char prefix[] = "mailto:";
    size_t prefix_len = sizeof(prefix) - 1u;
    char *url;
    amark_error_t err;

    url = (char *)amark_malloc(prefix_len + text.len);
    if (url == NULL)
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    memcpy(url, prefix, prefix_len);
    memcpy(url + prefix_len, text.data, text.len);
    err = autolink_append(ctx, amark_slice_make(url, prefix_len + text.len), text);
    amark_free(url);

    return err;
}

/* インラインの解析。現在の位置は `<` */
static amark_error_t autolink_parse(amark_inline_context_t *ctx, void *user_data, bool *handled)
{
    amark_slice_t content = amark_inline_context_get_content(ctx);
    size_t offset = amark_inline_context_get_offset(ctx);
    size_t close = 0;
    amark_slice_t text;
    amark_error_t err;

    (void)user_data;

    *handled = false;

    if (autolink_scan_uri(content, offset + 1u, &close))
    {
        text = amark_slice_make(content.data + offset + 1u, close - (offset + 1u));
        err = autolink_append(ctx, text, text);
    }
    else if (autolink_scan_email(content, offset + 1u, &close))
    {
        text = amark_slice_make(content.data + offset + 1u, close - (offset + 1u));
        err = autolink_append_email(ctx, text);
    }
    else
    {
        return AMARK_OK;
    }

    if (err != AMARK_OK)
    {
        return err;
    }

    amark_inline_context_advance(ctx, (close + 1u) - offset);
    *handled = true;

    return AMARK_OK;
}

static const amark_inline_syntax_t autolink_syntax = {
    {"autolink", sizeof("autolink") - 1}, /* name */
    10,                                   /* priority */
    "<",                                  /* triggers */
    autolink_parse,                       /* parse */
    NULL                                  /* user_data */
};

static const amark_inline_syntax_t *const autolink_inline_syntaxes[] = {&autolink_syntax};

static const amark_extension_desc_t autolink_desc = {
    {AMARK_SYNTAX_AUTOLINK_NAME, sizeof(AMARK_SYNTAX_AUTOLINK_NAME) - 1},   /* name */
    NULL,                                                                   /* node_kinds */
    0,                                                                      /* node_kind_count */
    NULL,                                                                   /* block_syntaxes */
    0,                                                                      /* block_syntax_count */
    autolink_inline_syntaxes,                                               /* inline_syntaxes */
    sizeof(autolink_inline_syntaxes) / sizeof(autolink_inline_syntaxes[0]), /* inline_syntax_count */
    NULL,                                                                   /* paragraph_processors */
    0,                                                                      /* paragraph_processor_count */
    NULL,                                                                   /* postprocessors */
    0,                                                                      /* postprocessor_count */
    NULL,                                                                   /* state_create */
    NULL,                                                                   /* state_destroy */
    NULL                                                                    /* user_data */
};

amark_error_t amark_syntax_autolink_create(amark_extension_t **ext)
{
    if (ext == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    return amark_extension_create(&autolink_desc, ext);
}
