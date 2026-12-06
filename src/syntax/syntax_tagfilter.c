/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 規則: tagfilter（GFM 0.29-gfm の 6.11 Disallowed Raw HTML (extension)）。拡張名は AMARK_SYNTAX_TAGFILTER_NAME。
 * 記述子は本ソースの静的な定数で、拡張名だけを持ち、構文・ノード種別・後処理・状態を持たない出力だけの規則である。
 * したがって方言に足しても解析結果と Markdown 出力は変わらない（要件 7.5）。方言に入っていることで、
 * amark/syntax_html.h の登録関数が生 HTML と HTML ブロックの出力を変える（要件 7.1）。
 *
 * タグの照合 amark_syntax_tagfilter_matches（syntax_internal.h）も本ソースに置く。照合の規則（仕様の解釈の記録:
 * tagfilter のタグ）:
 * - `<`、省略可能な `/`、9 つの名前のいずれか（ASCII の範囲で大文字小文字を区別しない。要件 7.2）
 * - 名前の直後が空白文字、`>`、`/>` のいずれかのときだけ照合する。閉じタグ（`</script>`）と自己終了
 *   （`<title/>`）も対象で、`<titlex>` は対象外（要件 7.3）
 * - 空白文字は GFM 仕様の whitespace character（スペース、タブ、LF、VT、FF、CR）とする（仕様の文章に従う。
 *   cmark-gfm は VT と FF を空白として扱わない）
 * - 名前（または名前の後の `/`）で内容が終わる場合は照合しない（タグとして閉じていない。cmark-gfm と同じ）
 */
#include "syntax/syntax_internal.h"

#include <amark/error.h>
#include <amark/extension.h>
#include <amark/slice.h>
#include <amark/syntax.h>

#include <stdbool.h>
#include <stddef.h>

/* tagfilter の対象のタグの名前（小文字） */
typedef struct tagfilter_name
{
    const char *name;
    size_t len;
} tagfilter_name_t;

#define TAGFILTER_NAME(s)  \
    {                      \
        (s), sizeof(s) - 1 \
    }

static const tagfilter_name_t tagfilter_names[] = {
    TAGFILTER_NAME("title"),    TAGFILTER_NAME("textarea"), TAGFILTER_NAME("style"),
    TAGFILTER_NAME("xmp"),      TAGFILTER_NAME("iframe"),   TAGFILTER_NAME("noembed"),
    TAGFILTER_NAME("noframes"), TAGFILTER_NAME("script"),   TAGFILTER_NAME("plaintext"),
};

#define TAGFILTER_NAME_COUNT (sizeof(tagfilter_names) / sizeof(tagfilter_names[0]))

/* ASCII の英大文字を小文字にする。それ以外はそのまま */
static unsigned char tagfilter_to_lower(unsigned char c)
{
    return (c >= 'A' && c <= 'Z') ? (unsigned char)(c - 'A' + 'a') : c;
}

/* GFM 仕様の whitespace character（スペース、タブ、LF、VT、FF、CR）なら真 */
static bool tagfilter_is_whitespace(unsigned char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\v' || c == '\f' || c == '\r';
}

/* html の pos から name（小文字）が大文字小文字を区別せずに続けば真 */
static bool tagfilter_name_at(amark_slice_t html, size_t pos, const tagfilter_name_t *name)
{
    size_t i;

    if (html.len - pos < name->len)
    {
        return false;
    }
    for (i = 0; i < name->len; i++)
    {
        if (tagfilter_to_lower((unsigned char)html.data[pos + i]) != (unsigned char)name->name[i])
        {
            return false;
        }
    }

    return true;
}

bool amark_syntax_tagfilter_matches(amark_slice_t html, size_t offset)
{
    size_t pos;
    size_t i;

    if (html.data == NULL || offset >= html.len || html.data[offset] != '<')
    {
        return false;
    }

    pos = offset + 1;
    if (pos < html.len && html.data[pos] == '/')
    {
        pos++;
    }

    for (i = 0; i < TAGFILTER_NAME_COUNT; i++)
    {
        size_t end;
        unsigned char next;

        if (!tagfilter_name_at(html, pos, &tagfilter_names[i]))
        {
            continue;
        }

        /* 名前は互いに他の接頭辞でないので、一致した名前は 1 つだけ */
        end = pos + tagfilter_names[i].len;
        if (end >= html.len)
        {
            return false;
        }
        next = (unsigned char)html.data[end];
        if (tagfilter_is_whitespace(next) || next == '>')
        {
            return true;
        }

        return next == '/' && end + 1 < html.len && html.data[end + 1] == '>';
    }

    return false;
}

static const amark_extension_desc_t tagfilter_desc = {
    {AMARK_SYNTAX_TAGFILTER_NAME, sizeof(AMARK_SYNTAX_TAGFILTER_NAME) - 1}, /* name */
    NULL,                                                                   /* node_kinds */
    0,                                                                      /* node_kind_count */
    NULL,                                                                   /* block_syntaxes */
    0,                                                                      /* block_syntax_count */
    NULL,                                                                   /* inline_syntaxes */
    0,                                                                      /* inline_syntax_count */
    NULL,                                                                   /* paragraph_processors */
    0,                                                                      /* paragraph_processor_count */
    NULL,                                                                   /* postprocessors */
    0,                                                                      /* postprocessor_count */
    NULL,                                                                   /* state_create */
    NULL,                                                                   /* state_destroy */
    NULL                                                                    /* user_data */
};

amark_error_t amark_syntax_tagfilter_create(amark_extension_t **ext)
{
    if (ext == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    return amark_extension_create(&tagfilter_desc, ext);
}
