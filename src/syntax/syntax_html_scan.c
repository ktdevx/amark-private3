/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 規則の層の共有部品 HtmlScan: HTML の構造の走査と HTML ブロックの開始・終了条件（CommonMark 0.31.2 の
 * 4.6 HTML blocks と 6.6 Raw HTML）。生 HTML（syntax_html_inline.c）と HTML ブロック（syntax_html_block.c）が
 * 共有する。
 * - タグ（開き・閉じ）は '<' からの局所的な走査で、読み進めた分に比例する仕事で終わる
 * - コメント・処理命令・宣言・CDATA の閉じの並びの探索は、見つからなければその開始位置を記憶に記録し、
 *   以後その位置以降から始まる同種の探索を読まずに不成立にする。記録より前から始まる探索は記録の手前で
 *   始まる閉じだけを調べ、見つからなければ記録をその開始位置に下げる。これにより 1 つの内容の閉じのない
 *   構造の連続（`<!--` × n など）の探索の合計が内容の長さの定数倍になる（要件 9.1）
 */
#include "syntax/syntax_internal.h"

#include <amark/slice.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* 種類 1 のタグ名（開始条件と終了条件の両方に使う） */
static const char *const html_kind1_names[] = {"pre", "script", "style", "textarea"};

/* 種類 6 のタグ名（0.31.2 の一覧。小文字） */
static const char *const html_kind6_names[] = {
    "address",  "article",    "aside",  "base",    "basefont", "blockquote", "body",     "caption",  "center",
    "col",      "colgroup",   "dd",     "details", "dialog",   "dir",        "div",      "dl",       "dt",
    "fieldset", "figcaption", "figure", "footer",  "form",     "frame",      "frameset", "h1",       "h2",
    "h3",       "h4",         "h5",     "h6",      "head",     "header",     "hr",       "html",     "iframe",
    "legend",   "li",         "link",   "main",    "menu",     "menuitem",   "nav",      "noframes", "ol",
    "optgroup", "option",     "p",      "param",   "search",   "section",    "summary",  "table",    "tbody",
    "td",       "tfoot",      "th",     "thead",   "title",    "tr",         "track",    "ul"};

/* ASCII の英字なら真 */
static bool html_is_alpha(char c)
{
    return ((c >= 'a') && (c <= 'z')) || ((c >= 'A') && (c <= 'Z'));
}

/* ASCII の数字なら真 */
static bool html_is_digit(char c)
{
    return (c >= '0') && (c <= '9');
}

/* ASCII の英字を小文字にする（それ以外はそのまま） */
static char html_to_lower(char c)
{
    if ((c >= 'A') && (c <= 'Z'))
    {
        return (char)(c - 'A' + 'a');
    }

    return c;
}

/* text の位置 at から len バイトが lower（小文字の ASCII）と大文字小文字を区別せずに一致すれば真 */
static bool html_equals_ignore_case(amark_slice_t text, size_t at, const char *lower, size_t len)
{
    size_t i;

    if ((at > text.len) || (len > (text.len - at)))
    {
        return false;
    }

    for (i = 0; i < len; i++)
    {
        if (html_to_lower(text.data[at + i]) != lower[i])
        {
            return false;
        }
    }

    return true;
}

/* text の位置 at から literal（NUL 終端）がそのまま続けば真 */
static bool html_starts_with(amark_slice_t text, size_t at, const char *literal)
{
    size_t len = strlen(literal);

    return (at <= text.len) && (len <= (text.len - at)) && (memcmp(text.data + at, literal, len) == 0);
}

/* text の位置 at の文字が c なら真（範囲外は偽） */
static bool html_char_is(amark_slice_t text, size_t at, char c)
{
    return (at < text.len) && (text.data[at] == c);
}

/* スペースかタブなら真 */
static bool html_is_space_or_tab(char c)
{
    return (c == ' ') || (c == '\t');
}

/* 行末（LF、CR）のバイトなら真 */
static bool html_is_line_ending(char c)
{
    return (c == '\n') || (c == '\r');
}

/* 位置 at から読めるスペースとタブを読み飛ばした位置 */
static size_t html_skip_spaces(amark_slice_t text, size_t at)
{
    while ((at < text.len) && html_is_space_or_tab(text.data[at]))
    {
        at++;
    }

    return at;
}

/* タグの空白（スペース、タブと高々 1 つの行末 LF、CR、CR LF）を読み飛ばした位置 */
static size_t html_skip_tag_space(amark_slice_t text, size_t at)
{
    at = html_skip_spaces(text, at);
    if ((at < text.len) && html_is_line_ending(text.data[at]))
    {
        if ((text.data[at] == '\r') && html_char_is(text, at + 1u, '\n'))
        {
            at++;
        }

        at++;
        at = html_skip_spaces(text, at);
    }

    return at;
}

/* 位置 at からのタグ名（ASCII の英字 + 英数字と `-`）の直後の位置。タグ名でなければ at */
static size_t html_scan_tag_name(amark_slice_t text, size_t at)
{
    size_t i = at;

    if ((i >= text.len) || !html_is_alpha(text.data[i]))
    {
        return at;
    }

    i++;
    while ((i < text.len) && (html_is_alpha(text.data[i]) || html_is_digit(text.data[i]) || (text.data[i] == '-')))
    {
        i++;
    }

    return i;
}

/* 位置 at からの属性名（ASCII の英字、`_`、`:` + 英数字と `_.:-`）の直後の位置。属性名でなければ at */
static size_t html_scan_attribute_name(amark_slice_t text, size_t at)
{
    size_t i = at;
    char c;

    if (i >= text.len)
    {
        return at;
    }

    c = text.data[i];
    if (!html_is_alpha(c) && (c != '_') && (c != ':'))
    {
        return at;
    }

    i++;
    while (i < text.len)
    {
        c = text.data[i];
        if (!html_is_alpha(c) && !html_is_digit(c) && (c != '_') && (c != '.') && (c != ':') && (c != '-'))
        {
            break;
        }

        i++;
    }

    return i;
}

/* 位置 at からの属性の値（引用なし、'...'、"..."）の直後の位置。値でなければ at */
static size_t html_scan_attribute_value(amark_slice_t text, size_t at)
{
    size_t i = at;
    char c;

    if (i >= text.len)
    {
        return at;
    }

    c = text.data[i];
    if ((c == '\'') || (c == '"'))
    {
        const char *close = memchr(text.data + i + 1u, c, text.len - i - 1u);

        if (close == NULL)
        {
            return at;
        }

        return (size_t)(close - text.data) + 1u;
    }

    while (i < text.len)
    {
        c = text.data[i];
        if (html_is_space_or_tab(c) || html_is_line_ending(c) || (c == '"') || (c == '\'') || (c == '=') ||
            (c == '<') || (c == '>') || (c == '`'))
        {
            break;
        }

        i++;
    }

    return i;
}

/*
 * 位置 at（'<'）からの開きタグの直後の位置を返す（なければ 0）。*name_end にタグ名の直後の位置を書く
 */
static size_t html_scan_open_tag(amark_slice_t text, size_t at, size_t *name_end)
{
    size_t pos = html_scan_tag_name(text, at + 1u);

    if (pos == (at + 1u))
    {
        return 0;
    }

    *name_end = pos;

    /* 属性: 空でない空白、属性名、省略できる値の指定 */
    for (;;)
    {
        size_t space_end = html_skip_tag_space(text, pos);
        size_t attr_end;
        size_t eq;

        if (space_end == pos)
        {
            break;
        }

        attr_end = html_scan_attribute_name(text, space_end);
        if (attr_end == space_end)
        {
            break;
        }

        pos = attr_end;
        eq = html_skip_tag_space(text, attr_end);
        if (html_char_is(text, eq, '='))
        {
            size_t value = html_skip_tag_space(text, eq + 1u);
            size_t value_end = html_scan_attribute_value(text, value);

            if (value_end == value)
            {
                return 0;
            }

            pos = value_end;
        }
    }

    pos = html_skip_tag_space(text, pos);
    if (html_char_is(text, pos, '/'))
    {
        pos++;
    }

    if (!html_char_is(text, pos, '>'))
    {
        return 0;
    }

    return pos + 1u;
}

/* 位置 at（'<'、続いて '/'）からの閉じタグの直後の位置を返す（なければ 0） */
static size_t html_scan_closing_tag(amark_slice_t text, size_t at)
{
    size_t pos = html_scan_tag_name(text, at + 2u);

    if (pos == (at + 2u))
    {
        return 0;
    }

    pos = html_skip_tag_space(text, pos);
    if (!html_char_is(text, pos, '>'))
    {
        return 0;
    }

    return pos + 1u;
}

/*
 * text の位置 from 以降で needle（len バイト）が始まる最初の位置を返す（なければ SIZE_MAX）。memo_from が
 * NULL でなければ記憶を使う: *memo_from 以降には始まらないことが分かっているため、from がそれ以降なら読まずに
 * SIZE_MAX を返し、そうでなければ *memo_from の手前で始まる位置だけを調べる。見つからなければ *memo_from を
 * from にする
 */
static size_t html_find(amark_slice_t text, size_t from, const char *needle, size_t len, size_t *memo_from)
{
    size_t limit = text.len;
    size_t i;

    if (memo_from != NULL)
    {
        if (from >= *memo_from)
        {
            return SIZE_MAX;
        }

        if (*memo_from < limit)
        {
            limit = *memo_from;
        }
    }

    for (i = from; i < limit; i++)
    {
        const char *found = memchr(text.data + i, needle[0], limit - i);

        if (found == NULL)
        {
            break;
        }

        i = (size_t)(found - text.data);
        if ((len <= (text.len - i)) && (memcmp(text.data + i, needle, len) == 0))
        {
            return i;
        }
    }

    if (memo_from != NULL)
    {
        *memo_from = from;
    }

    return SIZE_MAX;
}

/* from から needle を探し、見つかれば開始位置 at から閉じの直後までのバイト数を返す（なければ 0） */
static size_t html_scan_until(amark_slice_t text, size_t at, size_t from, const char *needle, size_t *memo_from)
{
    size_t len = strlen(needle);
    size_t found = html_find(text, from, needle, len, memo_from);

    if (found == SIZE_MAX)
    {
        return 0;
    }

    return found + len - at;
}

void amark_syntax_html_memo_init(amark_syntax_html_memo_t *memo)
{
    if (memo == NULL)
    {
        return;
    }

    memo->no_comment_end_from = SIZE_MAX;
    memo->no_pi_end_from = SIZE_MAX;
    memo->no_cdata_end_from = SIZE_MAX;
    memo->no_declaration_end_from = SIZE_MAX;
}

size_t amark_syntax_scan_html_inline(amark_slice_t text, size_t offset, amark_syntax_html_memo_t *memo)
{
    size_t name_end = 0;
    size_t end;

    if ((offset >= text.len) || (text.data[offset] != '<'))
    {
        return 0;
    }

    if (html_starts_with(text, offset, "<!--"))
    {
        /* `<!-->` と `<!--->` は探索なしで成立する */
        if (html_char_is(text, offset + 4u, '>'))
        {
            return 5u;
        }

        if (html_starts_with(text, offset + 4u, "->"))
        {
            return 6u;
        }

        return html_scan_until(text, offset, offset + 4u, "-->", (memo != NULL) ? &memo->no_comment_end_from : NULL);
    }

    if (html_starts_with(text, offset, "<![CDATA["))
    {
        return html_scan_until(text, offset, offset + 9u, "]]>", (memo != NULL) ? &memo->no_cdata_end_from : NULL);
    }

    if (html_char_is(text, offset + 1u, '!'))
    {
        if (((offset + 2u) < text.len) && html_is_alpha(text.data[offset + 2u]))
        {
            return html_scan_until(text, offset, offset + 3u, ">",
                                   (memo != NULL) ? &memo->no_declaration_end_from : NULL);
        }

        return 0;
    }

    if (html_char_is(text, offset + 1u, '?'))
    {
        return html_scan_until(text, offset, offset + 2u, "?>", (memo != NULL) ? &memo->no_pi_end_from : NULL);
    }

    if (html_char_is(text, offset + 1u, '/'))
    {
        end = html_scan_closing_tag(text, offset);
    }
    else
    {
        end = html_scan_open_tag(text, offset, &name_end);
    }

    return (end == 0) ? 0 : (end - offset);
}

/* 名前の表 names（count 個）に、text の [at, end) と大文字小文字を区別せずに一致するものがあれば真 */
static bool html_name_in(amark_slice_t text, size_t at, size_t end, const char *const *names, size_t count)
{
    size_t i;

    for (i = 0; i < count; i++)
    {
        size_t len = strlen(names[i]);

        if ((len == (end - at)) && html_equals_ignore_case(text, at, names[i], len))
        {
            return true;
        }
    }

    return false;
}

/* 位置 at から英数字が続く範囲の直後の位置 */
static size_t html_scan_alnum(amark_slice_t text, size_t at)
{
    while ((at < text.len) && (html_is_alpha(text.data[at]) || html_is_digit(text.data[at])))
    {
        at++;
    }

    return at;
}

/* 位置 at が行の終わり（内容の末尾、LF、CR）なら真 */
static bool html_at_line_end(amark_slice_t text, size_t at)
{
    return (at >= text.len) || html_is_line_ending(text.data[at]);
}

/* 種類 1 の開始条件（`<` + 種類 1 の名前 + スペース、タブ、`>`、行末） */
static bool html_block_starts_kind1(amark_slice_t rest)
{
    size_t end = html_scan_alnum(rest, 1u);

    if (!html_name_in(rest, 1u, end, html_kind1_names, sizeof(html_kind1_names) / sizeof(html_kind1_names[0])))
    {
        return false;
    }

    return html_at_line_end(rest, end) || html_is_space_or_tab(rest.data[end]) || (rest.data[end] == '>');
}

/* 種類 6 の開始条件（`<` か `</` + 種類 6 の名前 + スペース、タブ、行末、`>`、`/>`） */
static bool html_block_starts_kind6(amark_slice_t rest)
{
    size_t at = html_char_is(rest, 1u, '/') ? 2u : 1u;
    size_t end = html_scan_alnum(rest, at);

    if (!html_name_in(rest, at, end, html_kind6_names, sizeof(html_kind6_names) / sizeof(html_kind6_names[0])))
    {
        return false;
    }

    return html_at_line_end(rest, end) || html_is_space_or_tab(rest.data[end]) || (rest.data[end] == '>') ||
           html_starts_with(rest, end, "/>");
}

/* 種類 7 の開始条件（完全な開きタグ（種類 1 の名前を除く）か閉じタグ + スペースとタブ + 行末） */
static bool html_block_starts_kind7(amark_slice_t rest)
{
    size_t end;

    if (html_char_is(rest, 1u, '/'))
    {
        end = html_scan_closing_tag(rest, 0);
    }
    else
    {
        size_t name_end = 0;

        end = html_scan_open_tag(rest, 0, &name_end);
        if ((end != 0) &&
            html_name_in(rest, 1u, name_end, html_kind1_names, sizeof(html_kind1_names) / sizeof(html_kind1_names[0])))
        {
            return false;
        }
    }

    if (end == 0)
    {
        return false;
    }

    return html_at_line_end(rest, html_skip_spaces(rest, end));
}

int amark_syntax_html_block_start(amark_slice_t rest, bool can_be_kind7)
{
    if ((rest.len < 2u) || (rest.data[0] != '<'))
    {
        return 0;
    }

    if (html_block_starts_kind1(rest))
    {
        return 1;
    }

    if (html_starts_with(rest, 0, "<!--"))
    {
        return 2;
    }

    if (rest.data[1] == '?')
    {
        return 3;
    }

    if ((rest.data[1] == '!') && (rest.len > 2u) && html_is_alpha(rest.data[2]))
    {
        return 4;
    }

    if (html_starts_with(rest, 0, "<![CDATA["))
    {
        return 5;
    }

    if (html_block_starts_kind6(rest))
    {
        return 6;
    }

    if (can_be_kind7 && html_block_starts_kind7(rest))
    {
        return 7;
    }

    return 0;
}

/* rest が種類 1 の終わりのタグ（`</` + 種類 1 の名前 + `>`、大文字小文字を区別しない）を含めば真 */
static bool html_block_ends_kind1(amark_slice_t rest)
{
    size_t i;

    for (i = 0; i < rest.len; i++)
    {
        const char *found = memchr(rest.data + i, '<', rest.len - i);
        size_t end;

        if (found == NULL)
        {
            return false;
        }

        i = (size_t)(found - rest.data);
        if (!html_char_is(rest, i + 1u, '/'))
        {
            continue;
        }

        end = html_scan_alnum(rest, i + 2u);
        if (html_char_is(rest, end, '>') &&
            html_name_in(rest, i + 2u, end, html_kind1_names, sizeof(html_kind1_names) / sizeof(html_kind1_names[0])))
        {
            return true;
        }
    }

    return false;
}

bool amark_syntax_html_block_ends(int kind, amark_slice_t rest)
{
    switch (kind)
    {
    case 1:
        return html_block_ends_kind1(rest);
    case 2:
        return html_find(rest, 0, "-->", 3u, NULL) != SIZE_MAX;
    case 3:
        return html_find(rest, 0, "?>", 2u, NULL) != SIZE_MAX;
    case 4:
        return html_find(rest, 0, ">", 1u, NULL) != SIZE_MAX;
    case 5:
        return html_find(rest, 0, "]]>", 3u, NULL) != SIZE_MAX;
    default:
        return false;
    }
}
