/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 規則: リンク参照定義（CommonMark 0.31.2 の 4.7 Link reference definitions）。拡張名は
 * AMARK_SYNTAX_LINK_REFERENCE_DEFINITION_NAME。
 * 記述子は本ソースの静的な定数であり、新しいノード種別を宣言せず、user_data を使わない。
 *
 * 段落の内容の処理器として、内容の先頭から 1 つの定義（`[label]:`、空白（行末 1 つ可）、宛先、空白、省略可の
 * title、行末までのスペースとタブ）を走査する。title が不成立でも宛先の直後が行末なら title なしで成立する。
 * 成立したら宛先と title のエスケープと文字参照を一時バッファへ解決し、定義テーブルの名前空間
 * AMARK_SYNTAX_LINK_SPACE に正規化したラベルを鍵として登録する（同じ鍵が既にあれば最初の定義を保つ）。
 * 消費した行数（定義の範囲の '\n' の数 + 1）を返す。続く定義はエンジンが残りの行に処理器を再び適用して
 * 処理する（amark/block_syntax.h の段落の内容の処理器の規則）。
 * 段落の内容は各行の先頭の空白を除いて '\n' で連結したものなので、字下げ（3 以下）は既に除かれている。
 */
#include "syntax/syntax_internal.h"

#include <amark/block_syntax.h>
#include <amark/buffer.h>
#include <amark/error.h>
#include <amark/extension.h>
#include <amark/memory.h>
#include <amark/parse_shared.h>
#include <amark/slice.h>
#include <amark/syntax.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* 走査した 1 つの定義 */
typedef struct link_definition_scan
{
    amark_slice_t label; /* 括弧を除くラベルの内容 */
    amark_slice_t url;   /* 宛先の生の範囲（エスケープは未解決） */
    amark_slice_t title; /* title の生の内容（なければ空） */
    size_t end;          /* 定義の直後の位置（行末の '\n' の位置か内容の末尾） */
} link_definition_scan_t;

/* text の位置 pos からスペースとタブを読み飛ばした位置 */
static size_t link_definition_skip_spaces(amark_slice_t text, size_t pos)
{
    while ((pos < text.len) && ((text.data[pos] == ' ') || (text.data[pos] == '\t')))
    {
        pos++;
    }

    return pos;
}

/* text の位置 pos が行末（'\n' か内容の末尾）なら真 */
static bool link_definition_at_line_end(amark_slice_t text, size_t pos)
{
    return (pos >= text.len) || (text.data[pos] == '\n');
}

/* text の位置 pos からスペースとタブと高々 1 つの行末を読み飛ばした位置 */
static size_t link_definition_skip_whitespace(amark_slice_t text, size_t pos)
{
    pos = link_definition_skip_spaces(text, pos);

    if ((pos < text.len) && (text.data[pos] == '\n'))
    {
        pos = link_definition_skip_spaces(text, pos + 1u);
    }

    return pos;
}

/* content の先頭から 1 つの定義を走査する。成立すれば真を返し *scan に書く */
static bool link_definition_scan(amark_slice_t content, link_definition_scan_t *scan)
{
    size_t label_len;
    size_t pos;
    size_t dest_end;
    size_t title_end;
    size_t after_title;
    bool bracketed;
    bool dest_at_line_end;
    amark_slice_t url;
    amark_slice_t title;

    /* `[label]:` */
    label_len = amark_syntax_scan_link_label(content, 0);
    if ((label_len == 0) || (label_len >= content.len) || (content.data[label_len] != ':'))
    {
        return false;
    }

    scan->label = amark_slice_make(content.data + 1, label_len - 2u);
    if (!amark_syntax_is_valid_label(scan->label))
    {
        return false;
    }

    /* 空白（行末 1 つ可）と宛先 */
    pos = link_definition_skip_whitespace(content, label_len + 1u);
    if (!amark_syntax_scan_link_destination(content, pos, &dest_end, &url, &bracketed))
    {
        return false;
    }

    (void)bracketed;

    pos = link_definition_skip_spaces(content, dest_end);
    dest_at_line_end = link_definition_at_line_end(content, pos);

    /* title は宛先と空白で隔てられていなければならない */
    if (dest_end < content.len)
    {
        char c = content.data[dest_end];

        if ((c == ' ') || (c == '\t') || (c == '\n'))
        {
            size_t title_start = link_definition_skip_whitespace(content, dest_end);

            if (amark_syntax_scan_link_title(content, title_start, &title_end, &title))
            {
                after_title = link_definition_skip_spaces(content, title_end);
                if (link_definition_at_line_end(content, after_title))
                {
                    scan->url = url;
                    scan->title = title;
                    scan->end = after_title;
                    return true;
                }
            }
        }
    }

    /* title が不成立でも、宛先の直後が行末なら title なしで成立する */
    if (!dest_at_line_end)
    {
        return false;
    }

    scan->url = url;
    scan->title = amark_slice_make(NULL, 0);
    scan->end = pos;

    return true;
}

/* 定義の値の後片付け（構造体と 2 つの文字列は 1 回の確保） */
static void link_definition_destroy(void *value, void *user_data)
{
    (void)user_data;

    amark_free(value);
}

/* 解決した宛先 url と title から定義の値を作る（1 回の確保）。失敗すれば NULL */
static amark_syntax_link_definition_t *link_definition_value_create(amark_slice_t url, amark_slice_t title)
{
    amark_syntax_link_definition_t *def;
    size_t size = sizeof(*def);
    char *p;

    if ((url.len > (SIZE_MAX - size - 2u)) || (title.len > (SIZE_MAX - size - 2u - url.len)))
    {
        return NULL;
    }

    size += url.len + title.len + 2u;
    def = (amark_syntax_link_definition_t *)amark_malloc(size);
    if (def == NULL)
    {
        return NULL;
    }

    p = (char *)(def + 1);
    def->url = p;
    def->url_len = url.len;
    if (url.len > 0)
    {
        memcpy(p, url.data, url.len);
    }

    p[url.len] = '\0';

    p += url.len + 1u;
    def->title = p;
    def->title_len = title.len;
    if (title.len > 0)
    {
        memcpy(p, title.data, title.len);
    }

    p[title.len] = '\0';

    return def;
}

/* 走査した定義 scan を解決して定義テーブルに登録する。同じ鍵が既にあれば何もしない */
static amark_error_t link_definition_register(amark_block_context_t *ctx, const link_definition_scan_t *scan)
{
    static const amark_slice_t space = {AMARK_SYNTAX_LINK_SPACE, sizeof(AMARK_SYNTAX_LINK_SPACE) - 1};
    amark_definition_table_t *table = amark_block_context_get_definitions(ctx);
    amark_syntax_link_definition_t *def = NULL;
    amark_buffer_t key;
    amark_buffer_t url;
    amark_buffer_t title;
    amark_error_t err;

    amark_buffer_init(&key);
    amark_buffer_init(&url);
    amark_buffer_init(&title);

    err = amark_syntax_normalize_label(scan->label, &key);
    if ((err == AMARK_OK) && (amark_definition_table_find(table, space, amark_buffer_as_slice(&key)) == NULL))
    {
        err = amark_syntax_unescape(scan->url, &url);
        if (err == AMARK_OK)
        {
            err = amark_syntax_unescape(scan->title, &title);
        }

        if (err == AMARK_OK)
        {
            def = link_definition_value_create(amark_buffer_as_slice(&url), amark_buffer_as_slice(&title));
            if (def == NULL)
            {
                err = AMARK_ERROR_NO_MEMORY;
            }
        }

        if (err == AMARK_OK)
        {
            err = amark_definition_table_add(table, space, amark_buffer_as_slice(&key), def, link_definition_destroy,
                                             NULL);
            if (err != AMARK_OK)
            {
                amark_free(def);
            }

            if (err == AMARK_ERROR_ALREADY_EXISTS)
            {
                err = AMARK_OK;
            }
        }
    }

    amark_buffer_deinit(&title);
    amark_buffer_deinit(&url);
    amark_buffer_deinit(&key);

    return err;
}

/* 段落の内容の処理器。先頭の 1 つの定義を登録し、その行数を消費する */
static amark_error_t link_reference_definition_process(amark_block_context_t *ctx, amark_slice_t content,
                                                       size_t *consumed_lines, void *user_data)
{
    link_definition_scan_t scan;
    size_t lines = 1;
    size_t i;
    amark_error_t err;

    (void)user_data;

    *consumed_lines = 0;

    if ((content.data == NULL) || !link_definition_scan(content, &scan))
    {
        return AMARK_OK;
    }

    err = link_definition_register(ctx, &scan);
    if (err != AMARK_OK)
    {
        return err;
    }

    for (i = 0; i < scan.end; i++)
    {
        if (content.data[i] == '\n')
        {
            lines++;
        }
    }

    *consumed_lines = lines;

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
