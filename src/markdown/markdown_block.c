/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 標準ブロック種別の組み込み出力（MarkdownBlock）とブロックの区切り。出力は行の書き出し部（Writer）を通して
 * だけ行う。区切りは兄弟のブロックの間に保留し、次の内容を書くときにまとめて書き出す（末尾に空行を残さない）。
 */
#include "markdown/markdown_internal.h"

#include <amark/error.h>
#include <amark/node.h>
#include <amark/node_iter.h>
#include <amark/node_kind.h>
#include <amark/slice.h>

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

/* node が list で tight なら真 */
static bool is_tight_list(const amark_node_t *node)
{
    return (amark_node_get_type(node) == AMARK_NODE_LIST) && amark_node_get_list_tight(node);
}

/* tight な文脈: ノードが item で親の list が tight、またはノードの親が item でその親の list が tight */
static bool in_tight_context(const amark_node_t *node)
{
    const amark_node_t *parent = amark_node_get_parent(node);

    if (parent == NULL)
    {
        return false;
    }

    if (amark_node_get_type(node) == AMARK_NODE_ITEM)
    {
        return is_tight_list(parent);
    }

    if (amark_node_get_type(parent) == AMARK_NODE_ITEM)
    {
        return is_tight_list(amark_node_get_parent(parent));
    }

    return false;
}

/* node の種別に登録されたフックがあるか */
static bool has_hook(const amark_markdown_context_t *ctx, const amark_node_t *node)
{
    return amark_node_walk_table_find(&ctx->renderer->hooks, amark_node_get_kind(node)) != NULL;
}

/*
 * ---- HTML block の型（CommonMark 0.31.2 の 4.6 の開始条件・終了条件）----
 * タグ名・属性名は ASCII だけで、大文字小文字を区別しない照合は ASCII の範囲で行う。開始条件は内容の最初の行
 * だけを見るため、タグの空白はスペースとタブだけで、行の終わり（内容の末尾を含む）を行末とみなす
 */

/* 型 1 のタグ名（開始条件と終了条件の両方に使う） */
static const char *const html_type1_names[] = {"pre", "script", "style", "textarea"};

/* 型 6 のタグ名（0.31.2 の一覧。小文字） */
static const char *const html_type6_names[] = {
    "address",  "article",    "aside",  "base",    "basefont", "blockquote", "body",     "caption",  "center",
    "col",      "colgroup",   "dd",     "details", "dialog",   "dir",        "div",      "dl",       "dt",
    "fieldset", "figcaption", "figure", "footer",  "form",     "frame",      "frameset", "h1",       "h2",
    "h3",       "h4",         "h5",     "h6",      "head",     "header",     "hr",       "html",     "iframe",
    "legend",   "li",         "link",   "main",    "menu",     "menuitem",   "nav",      "noframes", "ol",
    "optgroup", "option",     "p",      "param",   "search",   "section",    "summary",  "table",    "tbody",
    "td",       "tfoot",      "th",     "thead",   "title",    "tr",         "track",    "ul"};

/* 表 names の要素数 */
#define HTML_NAME_COUNT(names) (sizeof(names) / sizeof((names)[0]))

/* ASCII の英字なら真 */
static bool html_is_alpha(char c)
{
    return ((c >= 'a') && (c <= 'z')) || ((c >= 'A') && (c <= 'Z'));
}

/* ASCII の英数字なら真 */
static bool html_is_alnum(char c)
{
    return html_is_alpha(c) || ((c >= '0') && (c <= '9'));
}

/* スペースかタブなら真 */
static bool html_is_space_or_tab(char c)
{
    return (c == ' ') || (c == '\t');
}

/* line の位置 at が c なら真（範囲外なら偽） */
static bool html_char_is(amark_slice_t line, size_t at, char c)
{
    return (at < line.len) && (line.data[at] == c);
}

/* line の位置 at からスペースとタブを読み飛ばした位置 */
static size_t html_skip_spaces(amark_slice_t line, size_t at)
{
    while ((at < line.len) && html_is_space_or_tab(line.data[at]))
    {
        at++;
    }

    return at;
}

/* line の位置 at から英数字が続く範囲の直後の位置 */
static size_t html_scan_alnum(amark_slice_t line, size_t at)
{
    while ((at < line.len) && html_is_alnum(line.data[at]))
    {
        at++;
    }

    return at;
}

/* line の [at, end) が表 names（count 個、小文字）のどれかと大文字小文字を区別せずに一致すれば真 */
static bool html_name_in(amark_slice_t line, size_t at, size_t end, const char *const *names, size_t count)
{
    size_t i;

    for (i = 0; i < count; i++)
    {
        size_t len = strlen(names[i]);
        size_t k;

        if (len != (end - at))
        {
            continue;
        }

        for (k = 0; k < len; k++)
        {
            char c = line.data[at + k];

            if ((c >= 'A') && (c <= 'Z'))
            {
                c = (char)(c - 'A' + 'a');
            }

            if (c != names[i][k])
            {
                break;
            }
        }

        if (k == len)
        {
            return true;
        }
    }

    return false;
}

/* 位置 at からのタグ名（ASCII の英字 + 英数字と `-`）の直後の位置。タグ名でなければ at */
static size_t html_scan_tag_name(amark_slice_t line, size_t at)
{
    size_t i = at;

    if ((i >= line.len) || !html_is_alpha(line.data[i]))
    {
        return at;
    }

    i++;
    while ((i < line.len) && (html_is_alnum(line.data[i]) || (line.data[i] == '-')))
    {
        i++;
    }

    return i;
}

/* 位置 at からの属性名（ASCII の英字、`_`、`:` + 英数字と `_.:-`）の直後の位置。属性名でなければ at */
static size_t html_scan_attribute_name(amark_slice_t line, size_t at)
{
    size_t i = at;

    if ((i >= line.len) || (!html_is_alpha(line.data[i]) && (line.data[i] != '_') && (line.data[i] != ':')))
    {
        return at;
    }

    i++;
    while ((i < line.len) && (html_is_alnum(line.data[i]) || (line.data[i] == '_') || (line.data[i] == '.') ||
                              (line.data[i] == ':') || (line.data[i] == '-')))
    {
        i++;
    }

    return i;
}

/* 位置 at からの属性の値（引用なし、'...'、"..."）の直後の位置。値でなければ at */
static size_t html_scan_attribute_value(amark_slice_t line, size_t at)
{
    size_t i = at;
    char c;

    if (i >= line.len)
    {
        return at;
    }

    c = line.data[i];
    if ((c == '\'') || (c == '"'))
    {
        const char *close = memchr(line.data + i + 1u, c, line.len - i - 1u);

        return (close == NULL) ? at : ((size_t)(close - line.data) + 1u);
    }

    while (i < line.len)
    {
        c = line.data[i];
        if (html_is_space_or_tab(c) || (c == '"') || (c == '\'') || (c == '=') || (c == '<') || (c == '>') ||
            (c == '`'))
        {
            break;
        }

        i++;
    }

    return i;
}

/* line（'<' で始まる）の開きタグの直後の位置を返す（なければ 0）。*name_end にタグ名の直後の位置を書く */
static size_t html_scan_open_tag(amark_slice_t line, size_t *name_end)
{
    size_t pos = html_scan_tag_name(line, 1u);

    if (pos == 1u)
    {
        return 0;
    }

    *name_end = pos;

    /* 属性: 空でない空白、属性名、省略できる値の指定 */
    for (;;)
    {
        size_t space_end = html_skip_spaces(line, pos);
        size_t attr_end;
        size_t eq;

        if (space_end == pos)
        {
            break;
        }

        attr_end = html_scan_attribute_name(line, space_end);
        if (attr_end == space_end)
        {
            break;
        }

        pos = attr_end;
        eq = html_skip_spaces(line, attr_end);
        if (html_char_is(line, eq, '='))
        {
            size_t value = html_skip_spaces(line, eq + 1u);
            size_t value_end = html_scan_attribute_value(line, value);

            if (value_end == value)
            {
                return 0;
            }

            pos = value_end;
        }
    }

    pos = html_skip_spaces(line, pos);
    if (html_char_is(line, pos, '/'))
    {
        pos++;
    }

    return html_char_is(line, pos, '>') ? (pos + 1u) : 0;
}

/* line（`</` で始まる）の閉じタグの直後の位置を返す（なければ 0） */
static size_t html_scan_closing_tag(amark_slice_t line)
{
    size_t pos = html_scan_tag_name(line, 2u);

    if (pos == 2u)
    {
        return 0;
    }

    pos = html_skip_spaces(line, pos);
    return html_char_is(line, pos, '>') ? (pos + 1u) : 0;
}

/* 型 1 の開始条件（`<` + 型 1 の名前 + スペース、タブ、`>`、行末） */
static bool html_starts_type1(amark_slice_t line)
{
    size_t end = html_scan_alnum(line, 1u);

    return html_name_in(line, 1u, end, html_type1_names, HTML_NAME_COUNT(html_type1_names)) &&
           ((end >= line.len) || html_is_space_or_tab(line.data[end]) || (line.data[end] == '>'));
}

/* 型 6 の開始条件（`<` か `</` + 型 6 の名前 + スペース、タブ、行末、`>`、`/>`） */
static bool html_starts_type6(amark_slice_t line)
{
    size_t at = html_char_is(line, 1u, '/') ? 2u : 1u;
    size_t end = html_scan_alnum(line, at);

    return html_name_in(line, at, end, html_type6_names, HTML_NAME_COUNT(html_type6_names)) &&
           ((end >= line.len) || html_is_space_or_tab(line.data[end]) || (line.data[end] == '>') ||
            (html_char_is(line, end, '/') && html_char_is(line, end + 1u, '>')));
}

/* 型 7 の開始条件（完全な開きタグ（型 1 の名前を除く）か閉じタグ + スペースとタブだけで行末） */
static bool html_starts_type7(amark_slice_t line)
{
    size_t end;

    if (html_char_is(line, 1u, '/'))
    {
        end = html_scan_closing_tag(line);
    }
    else
    {
        size_t name_end = 0;

        end = html_scan_open_tag(line, &name_end);
        if ((end != 0) && html_name_in(line, 1u, name_end, html_type1_names, HTML_NAME_COUNT(html_type1_names)))
        {
            return false;
        }
    }

    return (end != 0) && (html_skip_spaces(line, end) >= line.len);
}

/* data が needle を含めば真 */
static bool html_contains(amark_slice_t data, const char *needle)
{
    size_t len = strlen(needle);
    size_t i;

    for (i = 0; (i + len) <= data.len; i++)
    {
        if (memcmp(data.data + i, needle, len) == 0)
        {
            return true;
        }
    }

    return false;
}

/* data が型 1 の終了条件（`</` + 型 1 の名前 + `>`、大文字小文字を区別しない）を含めば真 */
static bool html_contains_type1_end(amark_slice_t data)
{
    size_t i;

    for (i = 0; (i + 1u) < data.len; i++)
    {
        size_t end;

        if ((data.data[i] != '<') || (data.data[i + 1u] != '/'))
        {
            continue;
        }

        end = html_scan_alnum(data, i + 2u);
        if (html_char_is(data, end, '>') &&
            html_name_in(data, i + 2u, end, html_type1_names, HTML_NAME_COUNT(html_type1_names)))
        {
            return true;
        }
    }

    return false;
}

int amark_md_html_block_type(amark_slice_t content)
{
    amark_slice_t line = content;
    const char *eol;
    size_t indent = 0;

    /* 最初の行（LF・CR の手前まで）の、行頭の空白 3 つまでを除いた残り */
    while ((indent < 3u) && (indent < line.len) && (line.data[indent] == ' '))
    {
        indent++;
    }

    line.data += indent;
    line.len -= indent;
    eol = memchr(line.data, '\n', line.len);
    if (eol != NULL)
    {
        line.len = (size_t)(eol - line.data);
    }

    eol = memchr(line.data, '\r', line.len);
    if (eol != NULL)
    {
        line.len = (size_t)(eol - line.data);
    }

    if ((line.len < 2u) || (line.data[0] != '<'))
    {
        return 0;
    }

    if (html_starts_type1(line))
    {
        return 1;
    }

    if ((line.len >= 4u) && (memcmp(line.data, "<!--", 4u) == 0))
    {
        return 2;
    }

    if (line.data[1] == '?')
    {
        return 3;
    }

    if ((line.data[1] == '!') && (line.len > 2u) && html_is_alpha(line.data[2]))
    {
        return 4;
    }

    if ((line.len >= 9u) && (memcmp(line.data, "<![CDATA[", 9u) == 0))
    {
        return 5;
    }

    if (html_starts_type6(line))
    {
        return 6;
    }

    return html_starts_type7(line) ? 7 : 0;
}

/* 閉じていない HTML block: 型が 1〜5 で、内容のどの行も終了条件を含まないなら真 */
static bool html_block_unclosed(amark_slice_t content)
{
    /* 終了条件の並びは行末を含まないため、内容全体に含まれることとどれかの行に含まれることは同じ */
    switch (amark_md_html_block_type(content))
    {
    case 1:
        return !html_contains_type1_end(content);
    case 2:
        return !html_contains(content, "-->");
    case 3:
        return !html_contains(content, "?>");
    case 4:
        return !html_contains(content, ">");
    case 5:
        return !html_contains(content, "]]>");
    default:
        return false;
    }
}

/*
 * node から list・item（through_quotes なら block quote も）の最後の子を順に下った先のブロック（子がなければ
 * そのノード自身）。前の兄弟に対して使うと「前の兄弟の末尾」になる（9.1）。下る段数は木の深さまでで、1 つの
 * ノードを末尾として下るのは、そのノードを最後の子の連なりに持つ前の兄弟 1 つだけなので全体で線形
 */
static const amark_node_t *trailing_block(const amark_node_t *node, bool through_quotes)
{
    for (;;)
    {
        amark_node_type_t type = amark_node_get_type(node);
        const amark_node_t *last;

        if ((type != AMARK_NODE_LIST) && (type != AMARK_NODE_ITEM) &&
            (!through_quotes || (type != AMARK_NODE_BLOCK_QUOTE)))
        {
            return node;
        }

        last = amark_node_get_last_child(node);
        if (last == NULL)
        {
            return node;
        }

        node = last;
    }
}

/*
 * node（NULL 可）がフックのない HTML block で、内容の最初の行が空白で始まり、項目の最初の子なら真。印の直後に書くと
 * 印の直後の空白が印の幅に数えられて内容の先頭の空白が失われるため、印の後で改行して継続行に書く（2.13、3.8）。
 * 入れ子の印（項目の最初の子のリストの最初の項目）の直後も、その内側の項目の最初の子として同じく判定する
 */
static bool breaks_after_marker(const amark_markdown_context_t *ctx, const amark_node_t *node)
{
    const amark_node_t *parent;
    amark_slice_t literal;

    if ((node == NULL) || (amark_node_get_type(node) != AMARK_NODE_HTML_BLOCK) || has_hook(ctx, node))
    {
        return false;
    }

    literal = amark_node_get_literal(node);
    if ((literal.len == 0) || !html_is_space_or_tab(literal.data[0]))
    {
        return false;
    }

    parent = amark_node_get_parent(node);
    return (parent != NULL) && (amark_node_get_type(parent) == AMARK_NODE_ITEM) &&
           (amark_node_get_first_child(parent) == node);
}

static bool writes_definition_marker(const amark_markdown_context_t *ctx, const amark_node_t *list);

/*
 * 末尾のブロック block（trailing_block の結果）の最後の行が、続く行を遅延継続にしうる段落の行か（9.1）: paragraph、
 * または印の後に参照されない定義の行を書く子のない項目（定義の行は段落の行として読まれてから取り除かれる。
 * 定義で区切る (1)）。子のない項目が末尾になるのはリストの最後の項目の場合で、定義を書くのは最初の項目だけのため、
 * 項目だけのリストで writes_definition_marker が真の場合に限る（最初の子の連なりの内側の項目は、その連なりの
 * リストが親の項目のただ 1 つの子になり字下げされないため、定義を書かない）。定義の判定は子のない項目について
 * だけ行うため、判定の中で再びこの関数に入る深さは定数で抑えられる
 */
static bool ends_with_open_paragraph(const amark_markdown_context_t *ctx, const amark_node_t *block)
{
    const amark_node_t *list;

    switch (amark_node_get_type(block))
    {
    case AMARK_NODE_PARAGRAPH:
        return true;

    case AMARK_NODE_ITEM:
        list = amark_node_get_parent(block);
        return (amark_node_get_first_child(block) == NULL) && (list != NULL) &&
               (amark_node_get_type(list) == AMARK_NODE_LIST) && (amark_node_get_first_child(list) == block) &&
               writes_definition_marker(ctx, list);

    default:
        return false;
    }
}

/* node の前の兄弟の末尾が段落（ends_with_open_paragraph）か（前の兄弟がなければ偽） */
static bool previous_ends_with_paragraph(const amark_markdown_context_t *ctx, const amark_node_t *node)
{
    const amark_node_t *previous = amark_node_get_previous(node);

    return (previous != NULL) && ends_with_open_paragraph(ctx, trailing_block(previous, true));
}

/* text が空か、スペースとタブだけなら真 */
static bool is_blank_text(amark_slice_t text)
{
    size_t i;

    for (i = 0; i < text.len; i++)
    {
        if (!html_is_space_or_tab(text.data[i]))
        {
            return false;
        }
    }

    return true;
}

/*
 * 段落の最初の行の子 child の分類（type7_tag_line が使う）: 空白だけの text、HTML inline、soft break / line break、
 * それ以外（フックを持つノードを含む）
 */
typedef enum
{
    LINE_CHILD_BLANK,
    LINE_CHILD_TAG,
    LINE_CHILD_BREAK,
    LINE_CHILD_OTHER
} line_child_t;

static line_child_t classify_line_child(const amark_markdown_context_t *ctx, const amark_node_t *child)
{
    amark_node_type_t type = amark_node_get_type(child);

    if ((type == AMARK_NODE_SOFT_BREAK) || (type == AMARK_NODE_LINE_BREAK))
    {
        return LINE_CHILD_BREAK;
    }

    if (has_hook(ctx, child))
    {
        return LINE_CHILD_OTHER;
    }

    if ((type == AMARK_NODE_TEXT) && is_blank_text(amark_node_get_literal(child)))
    {
        return LINE_CHILD_BLANK;
    }

    return (type == AMARK_NODE_HTML_INLINE) ? LINE_CHILD_TAG : LINE_CHILD_OTHER;
}

/*
 * 段落の最初の行が型 7 の HTML タグだけか: child から forward なら次の兄弟へ、そうでなければ前の兄弟へ、
 * soft break / line break か端に着くまでの子が、フックのない HTML inline 1 つと空の text だけで、HTML inline の内容が
 * HTML block の開始条件 7 を満たす（1〜6 は満たさない）なら真。forward で line break に着いた（最初の行が line break
 * で終わる）場合は偽。違反を見つけた時点で止める
 */
static bool type7_tag_line(const amark_markdown_context_t *ctx, const amark_node_t *child, bool forward)
{
    const amark_node_t *tag = NULL;

    for (; child != NULL; child = forward ? amark_node_get_next(child) : amark_node_get_previous(child))
    {
        line_child_t kind = classify_line_child(ctx, child);

        if (kind == LINE_CHILD_BREAK)
        {
            /*
             * 前に改行があれば最初の行ではない。line break で終わる最初の行は含めない（HTML inline だけの行の後の
             * line break はバックスラッシュ形式で書かれ、その行はタグだけにならない）
             */
            if (!forward || (amark_node_get_type(child) == AMARK_NODE_LINE_BREAK))
            {
                return false;
            }

            break;
        }

        if (kind == LINE_CHILD_BLANK)
        {
            /* 空白だけの text は行頭・行末で文字参照（`&#32;`）に書かれ、行がタグだけでなくなる */
            if (amark_node_get_literal(child).len > 0)
            {
                return false;
            }

            continue;
        }

        if ((kind != LINE_CHILD_TAG) || (tag != NULL))
        {
            return false;
        }

        tag = child;
    }

    return (tag != NULL) && (amark_md_html_block_type(amark_node_get_literal(tag)) == 7);
}

static bool setext_heading(const amark_markdown_context_t *ctx, const amark_node_t *heading);

/*
 * node（NULL 可）がフックのない HTML inline で、内容が HTML block の開始条件 1〜6 を満たしうる（内容の末尾を行末と
 * みなす。開始条件の名前の直後で内容が終わる場合も満たす）なら真
 */
static bool block_start_html_inline(const amark_markdown_context_t *ctx, const amark_node_t *node)
{
    int type;

    if ((node == NULL) || (amark_node_get_type(node) != AMARK_NODE_HTML_INLINE) || has_hook(ctx, node))
    {
        return false;
    }

    type = amark_md_html_block_type(amark_node_get_literal(node));
    return (type >= 1) && (type <= 6);
}

bool amark_md_softbreak_ends_tag_line(const amark_markdown_context_t *ctx, const amark_node_t *node)
{
    const amark_node_t *parent = amark_node_get_parent(node);

    return (parent != NULL) && (amark_node_get_type(parent) == AMARK_NODE_PARAGRAPH) &&
           type7_tag_line(ctx, amark_node_get_previous(node), false);
}

/*
 * 改行だけで区切る tight な文脈か: tight な文脈（ただし tight な項目の中で隣接する段落は改行だけでは 1 つの段落に
 * 結合するため空行で区切る。再パースで loose なリストになる。近似規則、9.6）
 */
static bool tight_separation(const amark_node_t *node, const amark_node_t *previous)
{
    return in_tight_context(node) && !((amark_node_get_type(node) == AMARK_NODE_PARAGRAPH) &&
                                       (amark_node_get_type(previous) == AMARK_NODE_PARAGRAPH));
}

/* node が item か、親が item か（node の前の空行がリストを loose にする位置） */
static bool in_item_context(const amark_node_t *node)
{
    const amark_node_t *parent = amark_node_get_parent(node);

    return (amark_node_get_type(node) == AMARK_NODE_ITEM) ||
           ((parent != NULL) && (amark_node_get_type(parent) == AMARK_NODE_ITEM));
}

/*
 * 定義で閉じる（9.1）: 前の兄弟 previous（list または item）の最後の子を list・item だけ下った先が閉じていない HTML
 * block で、それが previous 自身の子でなく（previous の中の項目の子）、node との間を空行で区切る（tight な文脈で
 * ない）位置で、空行がリストを loose にする（in_item_context）なら真。その項目のリストの後に `[x]: #` の行を書いて
 * HTML block を閉じてから空行で区切る（closes_unclosed_html_block）。*html に HTML block を返す（なければ NULL）
 */
static bool closes_html_by_definition(const amark_node_t *node, const amark_node_t *previous, const amark_node_t **html)
{
    amark_node_type_t previous_type = amark_node_get_type(previous);
    const amark_node_t *last;

    *html = NULL;
    if ((previous_type != AMARK_NODE_LIST) && (previous_type != AMARK_NODE_ITEM))
    {
        return false;
    }

    last = trailing_block(previous, false);
    if ((amark_node_get_type(last) != AMARK_NODE_HTML_BLOCK) || !html_block_unclosed(amark_node_get_literal(last)))
    {
        return false;
    }

    *html = last;
    return (amark_node_get_parent(last) != previous) && !tight_separation(node, previous) && in_item_context(node);
}

/*
 * 前の兄弟 previous と node の間を改行だけで区切るか: tight な文脈か、区切りの例外（9.1）。区切りの例外: previous が
 * list または item で、list・item の最後の子を下った先が閉じていない HTML block なら、定義で閉じる場合を除いて
 * 改行だけで区切る（空行は項目の継続として HTML block の内容に取り込まれる）。前の段落を開いたまま始まる HTML
 * タグの例外は廃止し、その段落は参照されない定義の行の後に書く
 */
static bool separates_by_line(const amark_node_t *node, const amark_node_t *previous)
{
    const amark_node_t *html;

    if (tight_separation(node, previous))
    {
        return true;
    }

    return !closes_html_by_definition(node, previous, &html) && (html != NULL);
}

void amark_md_block_separate(amark_markdown_context_t *ctx)
{
    const amark_node_t *node = ctx->walk->node;
    const amark_node_t *previous = amark_node_get_previous(node);

    /* 起点より前の兄弟との区切りは出さない。前の兄弟がなければ親の印の直後か出力の先頭 */
    if ((node == ctx->root) || (previous == NULL))
    {
        return;
    }

    amark_md_writer_separate(&ctx->writer, separates_by_line(node, previous) ? 1 : 2);
}

/*
 * 段落を開いたまま始まるブロックの最初のブロックの前の段落（9.1）: block（HTML block）から、最初の子である間
 * list・item・block quote の親へ上り、前の兄弟を持つ最初のブロックが、末尾が paragraph の前の兄弟と改行だけで
 * 区切られる（tight な文脈、または区切りの例外）ならその前の兄弟を返す。
 * block 自身が前の兄弟を持つ場合と、起点（区切りを書かない）・それ以外の親に着いた場合は NULL。
 * 上る段数は最初の子の連なりの長さまでで、1 つのノードを上るのはそれを最初の子の連なりに持つ
 * HTML block 1 つだけなので全体で線形
 */
static const amark_node_t *open_paragraph_previous(const amark_markdown_context_t *ctx, const amark_node_t *block)
{
    const amark_node_t *start = block;

    for (;;)
    {
        const amark_node_t *previous;
        amark_node_type_t type;

        if (block == ctx->root)
        {
            return NULL;
        }

        previous = amark_node_get_previous(block);
        if (previous != NULL)
        {
            return ((block != start) && ends_with_open_paragraph(ctx, trailing_block(previous, true)) &&
                    separates_by_line(block, previous))
                       ? previous
                       : NULL;
        }

        block = amark_node_get_parent(block);
        if (block == NULL)
        {
            return NULL;
        }

        type = amark_node_get_type(block);
        if ((type != AMARK_NODE_LIST) && (type != AMARK_NODE_ITEM) && (type != AMARK_NODE_BLOCK_QUOTE))
        {
            return NULL;
        }
    }
}

/*
 * 段落を開いたまま始まるブロックの最初の型 7 の HTML block か（9.1）: node（NULL 可）がフックのない HTML block で、
 * 開始条件 7 を満たし、list・item・block quote の最初の子を下った先として、前の段落を開いたまま改行だけで続き
 * （open_paragraph_previous）、その前の兄弟が paragraph 自身でない（段落が前の兄弟の list・item・block quote の
 * 中にある）なら真。印と同じ行に書くと、型 7 のタグは前の段落を遅延継続しうる位置で始まるため段落になる。前の兄弟が
 * paragraph 自身なら、その段落を含むコンテナはすべて継続するため型 7 のタグは HTML block になり、印の後で改行すると
 * 空の項目が段落を中断できず段落の行になる
 */
static bool type7_block_after_open_paragraph(const amark_markdown_context_t *ctx, const amark_node_t *node)
{
    const amark_node_t *previous;

    if ((node == NULL) || (amark_node_get_type(node) != AMARK_NODE_HTML_BLOCK) || has_hook(ctx, node) ||
        (amark_md_html_block_type(amark_node_get_literal(node)) != 7))
    {
        return false;
    }

    previous = open_paragraph_previous(ctx, node);
    return (previous != NULL) && (amark_node_get_type(previous) != AMARK_NODE_PARAGRAPH);
}

/*
 * HTML block node（NULL 可）を印の直後に書くなら印の後で改行するか: 内容の最初の行が空白で始まる項目の最初の子
 * （breaks_after_marker）、または段落を開いたまま始まるブロックの最初の型 7 の HTML block。印の後で改行した項目の
 * 最初の行は空になる（区切り線の回避と印の幅の拡張が使う）
 */
static bool html_breaks_after_marker(const amark_markdown_context_t *ctx, const amark_node_t *node)
{
    return breaks_after_marker(ctx, node) || type7_block_after_open_paragraph(ctx, node);
}

static bool first_line_empty(const amark_markdown_context_t *ctx, const amark_node_t *item);
static bool definition_fits(const amark_markdown_context_t *ctx, const amark_node_t *item, bool blank_line);

/*
 * 定義で区切る (2)（9.1）: block quote node の前の兄弟が block quote で、改行だけで区切るなら、間に `[x]: #` の行を
 * 書く（改行だけでは 1 つの引用につながり、空行は tight な文脈を loose にするため）。node が起点・フックを持つ場合は
 * 書かない
 */
static bool separates_quotes_by_definition(const amark_markdown_context_t *ctx, const amark_node_t *node)
{
    const amark_node_t *previous = amark_node_get_previous(node);

    return (node != ctx->root) && (previous != NULL) && (amark_node_get_type(node) == AMARK_NODE_BLOCK_QUOTE) &&
           (amark_node_get_type(previous) == AMARK_NODE_BLOCK_QUOTE) && !has_hook(ctx, node) &&
           separates_by_line(node, previous);
}

/*
 * node が段落の遅延継続行になりうる（段落を中断できない）ブロックか: paragraph、型 7 の HTML block、最初の項目の
 * 最初の行が空で、その印の後に `[x]: #` を書けない（definition_fits。定義で区切る (1) と同じ条件で、型 7 の
 * HTML block の前に空行を書く形は含めない）リスト、Setext で書く heading、定義で区切る (2) の block quote（前に
 * 書く定義の行が段落の行になる）。開始番号が 1 でない番号付きリストも同じ条件で判定する（参照実装では、引用の外の
 * 行から始まるリストは引用の中の段落が開いていても始まる）
 */
static bool cannot_interrupt_paragraph(const amark_markdown_context_t *ctx, const amark_node_t *node)
{
    const amark_node_t *first;

    switch (amark_node_get_type(node))
    {
    case AMARK_NODE_PARAGRAPH:
        return true;

    case AMARK_NODE_HTML_BLOCK:
        return amark_md_html_block_type(amark_node_get_literal(node)) == 7;

    case AMARK_NODE_LIST:
        first = amark_node_get_first_child(node);
        return (first != NULL) && first_line_empty(ctx, first) && !definition_fits(ctx, first, false);

    case AMARK_NODE_HEADING:
        return setext_heading(ctx, node);

    case AMARK_NODE_BLOCK_QUOTE:
        return separates_quotes_by_definition(ctx, node);

    default:
        return false;
    }
}

/*
 * 引用の中の末尾の段落を閉じるか（9.1）: quote（block quote）の最後の子から list・item の最後の子を下った先が
 * paragraph で（quote はその段落を含む最も内側の block quote）、quote から最後の子である間 list・item・block quote の
 * 親へ上り、次の兄弟 node を持つ最初のブロック previous について、node と改行だけで区切り、node が段落を中断できない
 * なら真。起点に着いた（node は描画しない）場合と、それ以外の親に着いた場合は偽。下る段数は次の block quote か葉
 * まで、上る段数は quote を最後の子の連なりに持つノードの数までで、どちらも 1 つのノードについて最も内側の引用
 * 1 つだけが通るため全体で線形
 */
static bool closes_quote_paragraph(const amark_markdown_context_t *ctx, const amark_node_t *quote)
{
    const amark_node_t *last = amark_node_get_last_child(quote);
    const amark_node_t *previous = quote;
    const amark_node_t *node;
    amark_node_type_t type;

    if ((last == NULL) || !ends_with_open_paragraph(ctx, trailing_block(last, false)))
    {
        return false;
    }

    for (;;)
    {
        if (previous == ctx->root)
        {
            return false;
        }

        node = amark_node_get_next(previous);
        if (node != NULL)
        {
            break;
        }

        previous = amark_node_get_parent(previous);
        if (previous == NULL)
        {
            return false;
        }

        type = amark_node_get_type(previous);
        if ((type != AMARK_NODE_LIST) && (type != AMARK_NODE_ITEM) && (type != AMARK_NODE_BLOCK_QUOTE))
        {
            return false;
        }
    }

    return separates_by_line(node, previous) && cannot_interrupt_paragraph(ctx, node);
}

/*
 * 参照されない定義で始める段落（9.1）: block（paragraph または Setext で書く heading）の最初の行が、行頭に書くと
 * HTML block を始める形（型 7 のタグだけの最初の行、または開始条件 1〜6 を満たしうる最初の子の HTML inline）なら、
 * 前の兄弟や区切りにかかわらず、最初の行の前に参照されないリンク参照定義の行 `[x]: #` を書いて改行し、
 * フレームに記録する（MarkdownInline が開始条件 1〜6 の HTML inline の前に空白 4 つを書く）。
 * 定義は段落の行として読まれてから除かれるため、型 7 のタグは段落を中断できず、字下げした行も段落の継続になる
 * （前の段落が開いているかどうかに依存しない）。text の `[` は常にエスケープされ、参照形式のリンクは書かないため、
 * この定義はどこからも参照されない
 */
static amark_error_t write_definition_line(amark_markdown_context_t *ctx, const amark_node_t *block)
{
    const amark_node_t *first = amark_node_get_first_child(block);
    amark_error_t err;

    if (!type7_tag_line(ctx, first, true) && !block_start_html_inline(ctx, first))
    {
        return AMARK_OK;
    }

    err = amark_md_writer_content(&ctx->writer, "[x]: #", 6);
    if (err != AMARK_OK)
    {
        return err;
    }

    ctx->frames[ctx->frame_count - 1].after_definition = true;
    return amark_md_writer_newline(&ctx->writer);
}

/*
 * 「改行だけの区切り」で前の兄弟が paragraph か（Setext の下線が段落と結合する位置）。trailing なら前の兄弟の
 * 末尾を見る（見出しの形式の選択。遅延継続行の下線も段落と結合する）。偽なら前の兄弟自身だけを見る（区切り線の
 * 文字。遅延継続行は Setext の下線にならない）
 */
static bool follows_paragraph_tightly(const amark_markdown_context_t *ctx, const amark_node_t *node, bool trailing)
{
    const amark_node_t *previous = amark_node_get_previous(node);

    if ((previous == NULL) || !in_tight_context(node))
    {
        return false;
    }

    return trailing ? previous_ends_with_paragraph(ctx, node) : (amark_node_get_type(previous) == AMARK_NODE_PARAGRAPH);
}

/*
 * インラインの子孫 node が自身の出力を持つか: 空の text・code・HTML inline、emphasis / strong（区切りは
 * 内容があるときだけ書く）、フックのない拡張インラインは自身では何も書かない。それ以外は書く
 */
static bool inline_writes_itself(const amark_markdown_context_t *ctx, const amark_node_t *node)
{
    const amark_node_kind_t *kind = amark_node_get_kind(node);

    if (has_hook(ctx, node))
    {
        return true;
    }

    switch (amark_node_kind_get_type(kind))
    {
    case AMARK_NODE_TEXT:
    case AMARK_NODE_CODE:
    case AMARK_NODE_HTML_INLINE:
        return amark_node_get_literal(node).len > 0;

    case AMARK_NODE_EMPHASIS:
    case AMARK_NODE_STRONG:
    case AMARK_NODE_EXTENSION:
        return false;

    default:
        return true;
    }
}

/*
 * 見出しの子孫の inline を文書順に反復で調べ（再帰しない。子孫の数に比例）、soft break / line break または内容に
 * 改行を含む HTML inline（ATX では行が分かれる）を含むかを *has_break に、改行以外の出力のある内容を含むかを
 * *has_content に（改行だけの内容は Setext では下線が段落・区切り線になるため、近似規則、9.6）、最初の出力が
 * 改行を含まない HTML inline か（Setext では行頭の HTML が HTML block の開始になる）を *html_first に書く
 */
static void scan_heading(const amark_markdown_context_t *ctx, const amark_node_t *heading, bool *has_break,
                         bool *has_content, bool *html_first)
{
    const amark_node_t *node = amark_node_get_first_child(heading);
    amark_node_type_t type;
    amark_slice_t literal;
    bool first_seen = false;

    *has_break = false;
    *has_content = false;
    *html_first = false;

    while (node != NULL)
    {
        type = amark_node_get_type(node);
        if (!first_seen &&
            (((type == AMARK_NODE_SOFT_BREAK) || (type == AMARK_NODE_LINE_BREAK)) || inline_writes_itself(ctx, node)))
        {
            /* 文書順で最初に自身の出力を持つ子孫（強調の区切りは数えないため、強調の中の HTML inline も含む） */
            first_seen = true;
            if ((type == AMARK_NODE_HTML_INLINE) && !has_hook(ctx, node))
            {
                literal = amark_node_get_literal(node);
                *html_first = (literal.len > 0) && (memchr(literal.data, '\n', literal.len) == NULL);
            }
        }
        if ((type == AMARK_NODE_SOFT_BREAK) || (type == AMARK_NODE_LINE_BREAK))
        {
            *has_break = true;
        }
        else if (inline_writes_itself(ctx, node))
        {
            *has_content = true;
        }

        if (type == AMARK_NODE_HTML_INLINE)
        {
            literal = amark_node_get_literal(node);
            if ((literal.len > 0) && (memchr(literal.data, '\n', literal.len) != NULL))
            {
                *has_break = true;
            }
        }

        if (*has_break && *has_content)
        {
            return;
        }

        if (amark_node_get_first_child(node) != NULL)
        {
            node = amark_node_get_first_child(node);
            continue;
        }

        while ((node != heading) && (amark_node_get_next(node) == NULL))
        {
            node = amark_node_get_parent(node);
        }

        node = (node == heading) ? NULL : amark_node_get_next(node);
    }
}

/*
 * 見出しの形式の選択（2.4〜2.7）。Setext なら下線の文字（`=` / `-`）を、ATX なら 0 を返す。「改行だけの区切り」
 * で前の兄弟の末尾が段落なら ATX。ただしその段落が block quote の中にあり（前の兄弟から list・item の最後の子を
 * 下った先が block quote）、レベルが 1・2 で、改行以外の内容と改行を含むなら Setext（引用の中の末尾の段落を
 * 閉じる規則が空の引用行で段落を閉じるため、ATX の `&#10;` の近似を避ける）。そうでなく、レベルが 1・2 で、
 * 改行以外の内容があり、内容が改行を含むか、設定が Setext で最初の出力が改行を含まない HTML inline でない（行頭の
 * HTML が HTML block の開始になる）なら Setext。それ以外は ATX（改行だけの内容の見出しは ATX で、soft break は
 * `&#10;`、末尾の line break は書かない。近似規則、9.6）。内容が改行を含まず設定だけで Setext を選んだら
 * *by_option を真にする（強調の区切りを数えずに最初の出力が生 HTML の強調なら ATX に替える。render_heading）
 */
static char heading_underline(const amark_markdown_context_t *ctx, const amark_node_t *heading, bool *by_option)
{
    int level = amark_node_get_heading_level(heading);
    bool has_break;
    bool has_content;
    bool html_first;
    bool closed_in_quote = false;

    *by_option = false;
    if (level > 2)
    {
        return 0;
    }

    if (follows_paragraph_tightly(ctx, heading, true))
    {
        if (amark_node_get_type(trailing_block(amark_node_get_previous(heading), false)) != AMARK_NODE_BLOCK_QUOTE)
        {
            return 0;
        }

        closed_in_quote = true;
    }

    scan_heading(ctx, heading, &has_break, &has_content, &html_first);
    if (closed_in_quote)
    {
        return (has_content && has_break) ? ((level == 1) ? '=' : '-') : 0;
    }

    if (has_content &&
        (has_break || ((ctx->renderer->opts.heading_style == AMARK_MARKDOWN_HEADING_SETEXT) && !html_first)))
    {
        *by_option = !has_break;
        return (level == 1) ? '=' : '-';
    }

    return 0;
}

/*
 * heading がフックを持たず、組み込みの出力で Setext で書かれるか（区切りの例外と行頭の HTML inline の字下げが
 * 段落と同じく扱う見出し）。heading_underline が下線を返し、設定だけで選んだのでない（by_option なら
 * render_heading が最初の出力で ATX に替えうる）場合。heading_underline は区切りや字下げに依存しないため循環せず、
 * 同じ木なら 1 回目と 2 回目の描画で同じ答えになる。by_option になるのは最初の出力が HTML inline でない見出しだけで、
 * 区切りの例外と字下げの対象（最初の子が HTML inline）には現れない
 */
static bool setext_heading(const amark_markdown_context_t *ctx, const amark_node_t *heading)
{
    bool by_option;

    return !has_hook(ctx, heading) && (heading_underline(ctx, heading, &by_option) != 0) && !by_option;
}

/*
 * 見出しの最初の出力が生 HTML の強調の開きタグか。見出しのフレームに積んだ強調の計画（文書順）を引きながら、
 * 子孫を文書順に最初の出力まで反復で調べる（再帰しない）。生 HTML の計画の強調なら真、自身の出力を持つ inline・
 * soft break / line break なら偽。区切りを書く強調と空の強調（区切りは再パースした木の scan_heading でも出力として
 * 数えない）とフックのない拡張インラインは子へ下りる（フックを持つ強調は計画と同じく委譲するものとして扱う）。
 * 調べるのは最初の出力までで、計画のカーソルは戻らないため見出しの内容に比例する
 */
static bool first_output_raw(const amark_markdown_context_t *ctx, const amark_node_t *heading)
{
    const amark_md_frame_t *frame = &ctx->frames[ctx->frame_count - 1];
    const amark_node_t *node = amark_node_get_first_child(heading);
    size_t cursor = frame->plan_begin;
    size_t i;
    amark_node_type_t type;

    while (node != NULL)
    {
        type = amark_node_get_type(node);
        if ((type == AMARK_NODE_EMPHASIS) || (type == AMARK_NODE_STRONG))
        {
            /* フックを持つ強調も、計画と同じく開き・閉じを組み込みに委譲するものとして扱う */
            i = cursor;
            while ((i < ctx->emphasis_plan_count) && (ctx->emphasis_plan[i].node != node))
            {
                ++i;
            }

            if (i == ctx->emphasis_plan_count)
            {
                return false;
            }

            if (ctx->emphasis_plan[i].raw)
            {
                return true;
            }

            cursor = i + 1;
        }
        else if ((type == AMARK_NODE_SOFT_BREAK) || (type == AMARK_NODE_LINE_BREAK) || inline_writes_itself(ctx, node))
        {
            return false;
        }

        if (amark_node_get_first_child(node) != NULL)
        {
            node = amark_node_get_first_child(node);
            continue;
        }

        while ((node != heading) && (amark_node_get_next(node) == NULL))
        {
            node = amark_node_get_parent(node);
        }

        node = (node == heading) ? NULL : amark_node_get_next(node);
    }

    return false;
}

/* c を count 個、内容として書く */
static amark_error_t write_repeated(amark_md_writer_t *w, char c, size_t count)
{
    char chunk[16];
    size_t n;
    amark_error_t err;

    memset(chunk, c, sizeof(chunk));
    while (count > 0)
    {
        n = (count < sizeof(chunk)) ? count : sizeof(chunk);
        err = amark_md_writer_content(w, chunk, n);
        if (err != AMARK_OK)
        {
            return err;
        }

        count -= n;
    }

    return AMARK_OK;
}

/*
 * 見出し（ENTER / EXIT）。形式は ENTER で選び、見出しのフレームの mark に下線の文字（ATX は 0）を記録する。
 * 設定だけで Setext を選んだ見出しは、Setext の状態で強調を仮に計画し、強調の区切りを数えずに最初の出力が生 HTML
 * の強調の開きタグなら ATX に替える（再パースではそのタグが HTML inline になり、最初の出力が HTML inline の
 * 見出しとして ATX を選ぶため。9.3）。仮の計画はここで下ろし、訪問関数が選んだ形式の状態で計画し直す（見出しごとに最大
 * 2 回で線形）
 */
static amark_error_t render_heading(amark_markdown_context_t *ctx, bool enter)
{
    amark_md_frame_t *frame = &ctx->frames[ctx->frame_count - 1];
    const amark_node_t *node = ctx->walk->node;
    bool by_option;
    bool raw_first;
    int level;
    amark_error_t err;

    if (!enter)
    {
        if (frame->mark == 0)
        {
            ctx->in_atx_heading = false;
            return AMARK_OK;
        }

        /* Setext: 行頭保証の後に下線（2.5） */
        amark_md_writer_separate(&ctx->writer, 1);
        return write_repeated(&ctx->writer, frame->mark, 3);
    }

    amark_md_block_separate(ctx);
    frame->mark = heading_underline(ctx, node, &by_option);
    if ((frame->mark != 0) && by_option)
    {
        err = amark_md_emphasis_prepare(ctx);
        if (err != AMARK_OK)
        {
            return err;
        }

        raw_first = first_output_raw(ctx, node);
        ctx->emphasis_plan_count = frame->plan_begin;
        if (raw_first)
        {
            frame->mark = 0;
        }
    }

    if (frame->mark != 0)
    {
        return write_definition_line(ctx, node);
    }

    /* ATX: `#` をレベルの数と空白 1 つ（内容が空なら行末処理で空白が除かれる、2.4） */
    level = amark_node_get_heading_level(node);
    if (level < 1)
    {
        level = 1;
    }

    err = amark_md_writer_marker(&ctx->writer, "######", (size_t)level);
    if (err != AMARK_OK)
    {
        return err;
    }

    err = amark_md_writer_marker(&ctx->writer, " ", 1);
    if (err != AMARK_OK)
    {
        return err;
    }

    ctx->in_atx_heading = true;
    return AMARK_OK;
}

/*
 * 区切り線（2.8、2.9）: 設定の文字 c を 3 つ。同じ行に c と同じリスト記号がある、または c が `-` で「改行だけの
 * 区切り」で段落の直後なら `_` に替える。保留の区切りがあれば新しい行に書くため、現在の行の記号は見ない
 */
static amark_error_t render_thematic_break(amark_markdown_context_t *ctx)
{
    const amark_md_writer_t *w = &ctx->writer;
    char c = ctx->renderer->opts.thematic_break_char;
    unsigned same_line = (w->pending == 0) ? w->line_bullets : 0u;

    if (((c == '-') &&
         (((same_line & AMARK_MD_BULLET_DASH) != 0u) || follows_paragraph_tightly(ctx, ctx->walk->node, false))) ||
        ((c == '*') && ((same_line & AMARK_MD_BULLET_STAR) != 0u)))
    {
        c = '_';
    }

    return write_repeated(&ctx->writer, c, 3);
}

/*
 * コードブロック（2.10〜2.12）: 開きのフェンスと info、行頭保証、内容を生で書き（末尾が改行でなければ補う）、
 * 閉じのフェンス。内容の空行はプレフィックスだけの行になり末尾の空白が除かれ、内容の空白は保たれる（2.15）
 */
static amark_error_t render_code_block(amark_markdown_context_t *ctx)
{
    const amark_node_t *node = ctx->walk->node;
    amark_slice_t literal = amark_node_get_literal(node);
    amark_slice_t info = amark_node_get_info(node);
    char fence_char;
    size_t fence = amark_md_fence_len(literal, info, ctx->renderer->opts.fence_char, &fence_char);
    amark_error_t err;

    err = write_repeated(&ctx->writer, fence_char, fence);
    if ((err == AMARK_OK) && (info.len > 0) && (info.data[0] == fence_char))
    {
        /* フェンスの文字で始まる info はフェンスの並びにつながるため、最初の文字を前置する（9.1） */
        err = amark_md_writer_content(&ctx->writer, "\\", 1);
    }

    if (err == AMARK_OK)
    {
        err = amark_md_escape_info(&ctx->writer, info);
    }

    if (err != AMARK_OK)
    {
        return err;
    }

    amark_md_writer_ensure(&ctx->writer, 1);

    if (literal.len > 0)
    {
        err = amark_md_writer_raw(&ctx->writer, literal.data, literal.len);
        if ((err == AMARK_OK) && (literal.data[literal.len - 1] != '\n'))
        {
            err = amark_md_writer_newline(&ctx->writer);
        }

        if (err != AMARK_OK)
        {
            return err;
        }
    }

    return write_repeated(&ctx->writer, fence_char, fence);
}

/*
 * HTML block（2.13、5.11）: 内容を変換せず生で書く。末尾の改行 1 つは書かない（後の区切りが行を終える）。ただし
 * 閉じていない HTML block の内容の末尾の空行（末尾の改行の連なりのうち最後の 1 つを除いたもの）は、最後の改行まで
 * 書いてプレフィックスだけの行にする（行頭で終わるため、後の区切りや文書の末尾で除かれない。9.1）。内容が空白で
 * 始まり項目の印の直後にいるなら、印の後で改行して継続行のプレフィックスの後に書く
 */
static amark_error_t render_html_block(amark_markdown_context_t *ctx)
{
    const amark_node_t *node = ctx->walk->node;
    amark_slice_t literal = amark_node_get_literal(node);
    amark_md_writer_t *w = &ctx->writer;
    amark_error_t err;

    if ((literal.len > 0) && (literal.data[literal.len - 1] == '\n') &&
        !((literal.len >= 2u) && (literal.data[literal.len - 2u] == '\n') && html_block_unclosed(literal)))
    {
        --literal.len;
    }

    if (html_breaks_after_marker(ctx, node) && (w->pending == 0) && (w->line == AMARK_MD_LINE_MARKERS))
    {
        err = amark_md_writer_newline(w);
        if (err != AMARK_OK)
        {
            return err;
        }
    }

    return amark_md_writer_raw(w, literal.data, literal.len);
}

/*
 * ブロック引用（2.14）: 印 `> ` を書き、継続行のプレフィックス `> ` を積む（EXIT で訪問関数が戻す）。定義で区切る (2)
 * なら、印の前に `[x]: #` の行を書く（前の引用の末尾の段落は、前の引用の EXIT で空の引用行により閉じている）
 */
static amark_error_t render_block_quote(amark_markdown_context_t *ctx)
{
    amark_error_t err;

    if (separates_quotes_by_definition(ctx, ctx->walk->node))
    {
        err = amark_md_writer_content(&ctx->writer, "[x]: #", 6);
        if (err == AMARK_OK)
        {
            err = amark_md_writer_newline(&ctx->writer);
        }

        if (err != AMARK_OK)
        {
            return err;
        }
    }

    err = amark_md_writer_marker(&ctx->writer, "> ", 2);
    if (err != AMARK_OK)
    {
        return err;
    }

    return amark_md_writer_push_prefix(&ctx->writer, amark_slice_from_cstr("> "));
}

/*
 * ブロック引用（EXIT、9.1）: 引用の中の末尾の段落を閉じる場合（closes_quote_paragraph）は、プレフィックスを戻す前に
 * 行を終え、プレフィックスだけの空の引用行（行末処理で `>`）を書く。空の引用行は段落を閉じ、リストを loose にしない
 */
static amark_error_t close_quote_paragraph(amark_markdown_context_t *ctx)
{
    if (!closes_quote_paragraph(ctx, ctx->walk->node))
    {
        return AMARK_OK;
    }

    amark_md_writer_separate(&ctx->writer, 1);
    return amark_md_writer_newline(&ctx->writer);
}

/*
 * 定義で閉じる（9.1）: リスト（EXIT）list の最後の項目の最後の子が閉じていない HTML block で、list から最後の子で
 * ある間 list・item の親へ上り、次の兄弟 node を持つ最初のブロック previous について closes_html_by_definition が
 * 真なら、list の後（list の親の内容の列）に `[x]: #` の行を書く。定義の行は HTML block を含む項目に照合せず HTML
 * block を閉じ、続く空行は HTML block の内容に取り込まれずに previous と node の間を区切る。定義は取り除かれるため、
 * 空行は元の木と同じく loose な文脈を作る。起点に着いた場合と、それ以外の親に着いた場合は書かない。上る段数は
 * list を最後の子の連なりに持つノードの数まで
 */
static amark_error_t close_unclosed_html_block(amark_markdown_context_t *ctx)
{
    const amark_node_t *list = ctx->walk->node;
    const amark_node_t *item = amark_node_get_last_child(list);
    const amark_node_t *last = (item != NULL) ? amark_node_get_last_child(item) : NULL;
    const amark_node_t *previous = list;
    const amark_node_t *node;
    const amark_node_t *html;
    amark_node_type_t type;
    amark_error_t err;

    if ((last == NULL) || (amark_node_get_type(last) != AMARK_NODE_HTML_BLOCK))
    {
        return AMARK_OK;
    }

    for (;;)
    {
        if (previous == ctx->root)
        {
            return AMARK_OK;
        }

        node = amark_node_get_next(previous);
        if (node != NULL)
        {
            break;
        }

        previous = amark_node_get_parent(previous);
        if (previous == NULL)
        {
            return AMARK_OK;
        }

        type = amark_node_get_type(previous);
        if ((type != AMARK_NODE_LIST) && (type != AMARK_NODE_ITEM))
        {
            return AMARK_OK;
        }
    }

    if (!closes_html_by_definition(node, previous, &html) || (html != last))
    {
        return AMARK_OK;
    }

    amark_md_writer_separate(&ctx->writer, 1);
    err = amark_md_writer_content(&ctx->writer, "[x]: #", 6);
    if (err != AMARK_OK)
    {
        return err;
    }

    return amark_md_writer_newline(&ctx->writer);
}

/* 項目の継続行の字下げに使う空白（印の前の空白 2 つ、番号 9 桁、区切り文字、空白 1 つの幅まで） */
static const char item_indent[] = "             ";

/* node が種類 type のリストなら真（node が NULL なら偽） */
static bool is_list_of_type(const amark_node_t *node, amark_node_list_type_t type)
{
    return (node != NULL) && (amark_node_get_type(node) == AMARK_NODE_LIST) && (amark_node_get_list_type(node) == type);
}

/*
 * 直前の兄弟の同種のリストの記号が previous（なければ 0）のときのリストの記号（3.1、3.2、3.6、3.7）。箇条書きは
 * [設定の記号, '-', '*', '+'] から previous と異なる最初のもの、番号付きは previous がなければ設定の区切り文字、
 * あれば previous でない方
 */
static char next_list_mark(const amark_markdown_options_t *opts, amark_node_list_type_t type, char previous)
{
    static const char bullets[] = {'-', '*', '+'};
    size_t i;

    if (type == AMARK_NODE_LIST_ORDERED)
    {
        if (previous == 0)
        {
            return opts->ordered_delimiter;
        }

        return (previous == '.') ? ')' : '.';
    }

    if (opts->bullet_char != previous)
    {
        return opts->bullet_char;
    }

    for (i = 0; i < sizeof(bullets); ++i)
    {
        if (bullets[i] != previous)
        {
            break;
        }
    }

    return bullets[i];
}

/*
 * リストの記号を木から求める: 直前の兄弟の同種のリストの連なりの先頭までさかのぼり、先頭から同じ規則で順に
 * 決める（連なりの長さに比例。起点、フックが出力したリスト、記録のない場合に使う）
 */
static char list_mark_from_tree(const amark_markdown_context_t *ctx, const amark_node_t *list)
{
    const amark_markdown_options_t *opts = &ctx->renderer->opts;
    amark_node_list_type_t type = amark_node_get_list_type(list);
    const amark_node_t *node = list;
    size_t count = 0;
    char mark;

    while (is_list_of_type(amark_node_get_previous(node), type))
    {
        node = amark_node_get_previous(node);
        ++count;
    }

    mark = next_list_mark(opts, type, 0);
    while (count > 0)
    {
        mark = next_list_mark(opts, type, mark);
        --count;
    }

    return mark;
}

/*
 * リスト list の記号。直前の兄弟が同種のリストでなければ最初の記号。そうなら、list の親のフレーム parent
 * （なければ NULL）に直前の兄弟の記号が記録されていればそれを使い、なければ木から求める。フックが出力した
 * リストも項目が記号をフレームに記録するため、連なりの記号は記録から順に決まる（連なりの長さに比例しない）
 */
static char list_mark(const amark_markdown_context_t *ctx, const amark_md_frame_t *parent, const amark_node_t *list)
{
    amark_node_list_type_t type = amark_node_get_list_type(list);
    const amark_node_t *previous = amark_node_get_previous(list);

    if (!is_list_of_type(previous, type))
    {
        return next_list_mark(&ctx->renderer->opts, type, 0);
    }

    if ((parent != NULL) && (parent->last_child == previous) && (parent->last_child_mark != 0))
    {
        return next_list_mark(&ctx->renderer->opts, type, parent->last_child_mark);
    }

    return list_mark_from_tree(ctx, list);
}

char amark_md_list_mark(const amark_markdown_context_t *ctx, const amark_md_frame_t *parent, const amark_node_t *list)
{
    return list_mark(ctx, parent, list);
}

/* 番号 number の次の番号（9 桁の上限 AMARK_NODE_LIST_START_MAX を超えるなら開始番号 start、3.2） */
static uint32_t next_item_number(uint32_t number, uint32_t start)
{
    return (number >= AMARK_NODE_LIST_START_MAX) ? start : (number + 1);
}

/* 番号付きのリスト list の最後の項目の番号（開始番号が 10 以上なら開始番号。項目の数に比例） */
static uint32_t last_item_number(const amark_node_t *list)
{
    uint32_t start = amark_node_get_list_start(list);
    uint32_t number = start;
    const amark_node_t *item = amark_node_get_first_child(list);

    if (start > 9u)
    {
        return start;
    }

    while ((item != NULL) && (amark_node_get_next(item) != NULL))
    {
        number = next_item_number(number, start);
        item = amark_node_get_next(item);
    }

    return number;
}

/* 内容 literal の先頭のスペースの数（4 つ以上は 4） */
static size_t leading_spaces(amark_slice_t literal)
{
    size_t k = 0;

    while ((k < literal.len) && (k < 4u) && (literal.data[k] == ' '))
    {
        ++k;
    }

    return k;
}

/* list が項目の最初の子か */
static bool is_item_first_child(const amark_node_t *list)
{
    const amark_node_t *parent = amark_node_get_parent(list);

    return (parent != NULL) && (amark_node_get_type(parent) == AMARK_NODE_ITEM) &&
           (amark_node_get_first_child(parent) == list);
}

/*
 * 定義で広げる（9.1）: 項目の最初の子のリスト list の次の兄弟 next がフックのない型 1〜6 の HTML block なら真。
 * 最後の項目に子がなければ、リストを字下げせず（字下げは親の項目の最初の行を空にし、定義で区切る (1) で定義を
 * 書けないと段落の後で Setext の下線や遅延継続になる）、最後の項目の印の後に `[x]: #` を書いて印の幅を広げる
 * （widened_marker_width。定義の行で最初の行が空でなくなり、印の後の空白が印の幅に数えられる）。型 1〜6 の
 * HTML block は定義の行の段落を中断する。呼び出し側が next のフックを調べる
 */
static bool widens_with_definition(const amark_node_t *list, const amark_node_t *next)
{
    int type;

    if ((amark_node_get_type(next) != AMARK_NODE_HTML_BLOCK) || !is_item_first_child(list))
    {
        return false;
    }

    type = amark_md_html_block_type(amark_node_get_literal(next));
    return (type >= 1) && (type <= 6);
}

/*
 * リストの直後の先頭に空白を持つ内容の 1 段（2.13、3.1、9.1）: リスト list の印の前に書く空白の数の候補を、list の
 * まわりだけを見て返す（成り立たなければ 0）。次の兄弟の最初の行の先頭の空白の数 k は、フックのない HTML block
 * なら内容の先頭のスペースの数、through で次の兄弟がフックのないリストなら 2 とみなし（*hop にそのリストを返す。
 * そのリストの印の前の空白が 2 であることを要する）、それ以外は不成立。k が 1〜3 で最後の項目の印の幅 W（箇条書き
 * は 2、番号付きは番号の桁数 + 2）以上なら k + 1 − W。ただし最後の項目に子がなく、次の兄弟との間を空行で区切る
 * なら不成立（空の項目は空行で閉じる）。最後の項目の最初の行が空であることを要する（子がないか、最初の子が印の後で
 * 改行する HTML block。最初の子がリストなら *descent に返し、その印の前の空白が 1 以上であることを要する）。空で
 * なければ字下げせず、印の幅を広げる（widened_marker_width）。リスト・最後の項目・次の兄弟のいずれかの種別に
 * フックがあれば不成立（フックの出力は不透明で、子を省略しうる）
 */
static size_t indent_step(const amark_markdown_context_t *ctx, const amark_node_t *list, bool through,
                          const amark_node_t **hop, const amark_node_t **descent)
{
    const amark_node_t *last = amark_node_get_last_child(list);
    const amark_node_t *next = amark_node_get_next(list);
    const amark_node_t *next_list = NULL;
    const amark_node_t *first;
    size_t width = 2;
    size_t k;

    *hop = NULL;
    *descent = NULL;
    if ((last == NULL) || (next == NULL) || has_hook(ctx, list) || has_hook(ctx, last) || has_hook(ctx, next))
    {
        return 0;
    }

    if (amark_node_get_type(next) == AMARK_NODE_HTML_BLOCK)
    {
        k = leading_spaces(amark_node_get_literal(next));
    }
    else if (through && (amark_node_get_type(next) == AMARK_NODE_LIST))
    {
        k = 2;
        next_list = next;
    }
    else
    {
        return 0;
    }

    if ((k < width) || (k > 3u))
    {
        return 0;
    }

    /* 番号付きは W ≥ 3 のため、k = 3 で最後の番号が 1 桁の場合だけ */
    if (amark_node_get_list_type(list) == AMARK_NODE_LIST_ORDERED)
    {
        width = 3;
        if ((k < width) || (last_item_number(list) > 9u))
        {
            return 0;
        }
    }

    first = amark_node_get_first_child(last);
    if ((first == NULL) && (!separates_by_line(next, list) || widens_with_definition(list, next)))
    {
        return 0;
    }

    if (first != NULL)
    {
        if (amark_node_get_type(first) == AMARK_NODE_LIST)
        {
            *descent = first;
        }
        else if (!html_breaks_after_marker(ctx, first))
        {
            return 0;
        }
    }

    *hop = next_list;
    return k + 1u - width;
}

/*
 * indent_step がたどる先のリスト node の段がすべて成り立つか（9.1）。through が偽の段（次の兄弟としてたどったリスト）は
 * 値が 2 であることを要する。次の兄弟のリストと最後の項目の最初の子のリストの両方をたどる段では、次の兄弟だけを
 * たどる（近似。たどらない側が成り立たなくても字下げの側に倒れる。字下げは内容の列を常に k より右に移し、各リストの
 * 実際の書き方はそれぞれの list_indent が決めるため安全）。そのためたどる先は 1 段に 1 つまでで、再帰せずに順に
 * たどる。次の兄弟へは続けてたどらず（その段は through が偽）、最初の子へは 1 段ごとに項目の入れ子が 1 段深くなる。
 * たどる段はそれぞれ直後に先頭に空白を持つ内容を持つため、たどる長さはその内容の行のプレフィックスの長さを超えない
 */
static bool indent_chain_holds(const amark_markdown_context_t *ctx, const amark_node_t *node, bool through)
{
    for (;;)
    {
        const amark_node_t *hop;
        const amark_node_t *descent;
        size_t n = indent_step(ctx, node, through, &hop, &descent);

        if ((n == 0) || (!through && (n != 2u)))
        {
            return false;
        }

        if (hop != NULL)
        {
            node = hop;
            through = false;
        }
        else if (descent != NULL)
        {
            node = descent;
            through = true;
        }
        else
        {
            return true;
        }
    }
}

/*
 * リストの直後の先頭に空白を持つ内容（2.13、3.1、9.1）: リスト list のすべての項目の印の前に書く空白の数（0〜2）。
 * 起点の段（indent_step）と、そこからたどる次の兄弟のリスト・最後の項目の最初の子のリストの連なり
 * （indent_chain_holds）がすべて成り立てば起点の段の値、そうでなければ 0。空の最初の行の後で W 以上字下げした行は
 * 項目の継続になるため、内容の列を右に移す（最後の項目だけを字下げすると前の項目の継続になるため、すべての項目を同じ
 * だけ字下げする）。最後の項目の最初の行が空でなければ印の幅を広げる（widened_marker_width）
 */
static size_t list_indent(const amark_markdown_context_t *ctx, const amark_node_t *list, bool through)
{
    const amark_node_t *hop;
    const amark_node_t *descent;
    size_t n = indent_step(ctx, list, through, &hop, &descent);

    if ((n == 0) || ((hop != NULL) && !indent_chain_holds(ctx, hop, false)) ||
        ((descent != NULL) && !indent_chain_holds(ctx, descent, true)))
    {
        return 0;
    }

    return n;
}

/*
 * 項目 item の最初の行が空か: 子がない、または最初の子を印の後で改行して書く（html_breaks_after_marker の HTML
 * block、印の前に空白を書くリスト。list_indent）
 */
static bool first_line_empty(const amark_markdown_context_t *ctx, const amark_node_t *item)
{
    const amark_node_t *first = amark_node_get_first_child(item);

    if (first == NULL)
    {
        return true;
    }

    if (amark_node_get_type(first) == AMARK_NODE_LIST)
    {
        return list_indent(ctx, first, true) > 0;
    }

    return html_breaks_after_marker(ctx, first);
}

/*
 * リスト list の次の兄弟の最初の行の先頭の空白の数（9.1）: フックのない HTML block なら内容の先頭のスペースの数
 * （4 つ以上は 4）、フックのないリストなら印の前に書く空白の数（list_indent。そのリストの次の兄弟は HTML block だけを
 * 見る）、それ以外は 0。リストの印の前の空白は 2 つまでで、2 つになるのは次の兄弟が HTML block の場合だけのため、
 * リストの連なりをたどるのは 1 つ先までで足りる（1 つでは印の幅 2 以上に届かない）
 */
static size_t next_leading_spaces(const amark_markdown_context_t *ctx, const amark_node_t *list)
{
    const amark_node_t *next = amark_node_get_next(list);

    if ((next == NULL) || has_hook(ctx, next))
    {
        return 0;
    }

    switch (amark_node_get_type(next))
    {
    case AMARK_NODE_HTML_BLOCK:
        return leading_spaces(amark_node_get_literal(next));

    case AMARK_NODE_LIST:
        return list_indent(ctx, next, false);

    default:
        return 0;
    }
}

/*
 * 印の前に空白 indent 個を書くリスト list を、親の項目の印の後で改行してから書くか: list が項目の最初の子なら真
 * （印と同じ行の空白は親の項目の印の幅に数えられ、内容の列が移らない）。親の項目の最初の行は空になる
 */
static bool list_breaks_after_marker(const amark_node_t *list, size_t indent)
{
    return (indent > 0) && is_item_first_child(list);
}

/*
 * node から list・item・block quote の最初の子を順に下った先のブロック（子がなければそのノード自身）。node の
 * 最初の行に書く内容の先頭のブロック（印の後で改行する場合を除く）
 */
static const amark_node_t *leading_block(const amark_node_t *node)
{
    for (;;)
    {
        amark_node_type_t type = amark_node_get_type(node);
        const amark_node_t *first;

        if ((type != AMARK_NODE_LIST) && (type != AMARK_NODE_ITEM) && (type != AMARK_NODE_BLOCK_QUOTE))
        {
            return node;
        }

        first = amark_node_get_first_child(node);
        if (first == NULL)
        {
            return node;
        }

        node = first;
    }
}

/* node（NULL 可）が型 7 の HTML block か */
static bool type7_html_block(const amark_node_t *node)
{
    return (node != NULL) && (amark_node_get_type(node) == AMARK_NODE_HTML_BLOCK) &&
           (amark_md_html_block_type(amark_node_get_literal(node)) == 7);
}

/*
 * 子のない項目 item の印の後に書いた定義の行の段落が、続く行を遅延継続にしないか（9.1）: item から次の兄弟を持つ
 * まで親へ上り、起点に着く（続く行を書かない）か、block quote に着く（その引用の最後に空の引用行を書いて段落を
 * 閉じる。引用の中の末尾の段落を閉じる）か、次の兄弟 next との間を空行で区切るか、next が paragraph でも型 7 の
 * HTML block でもなければ真。next が heading なら前の兄弟の末尾が定義の段落になるため ATX で書かれ、next の最初の
 * 行の先頭のブロック（leading_block）がフックのない型 7 の HTML block なら、段落を開いたまま始まるブロックの最初の
 * 型 7 の HTML block として印の後で改行するため、どちらも段落を中断する。上る段数は item を最後の子の連なりに持つ
 * ノードの数まで
 */
static bool definition_closes(const amark_markdown_context_t *ctx, const amark_node_t *item)
{
    const amark_node_t *next;
    const amark_node_t *lead;

    for (;;)
    {
        if (item == ctx->root)
        {
            return true;
        }

        next = amark_node_get_next(item);
        if (next != NULL)
        {
            break;
        }

        item = amark_node_get_parent(item);
        if ((item == NULL) || (amark_node_get_type(item) == AMARK_NODE_BLOCK_QUOTE))
        {
            return true;
        }
    }

    if (!separates_by_line(next, item))
    {
        return true;
    }

    if (amark_node_get_type(next) == AMARK_NODE_PARAGRAPH)
    {
        return false;
    }

    lead = leading_block(next);
    return !(type7_html_block(lead) && ((lead == next) || has_hook(ctx, lead)));
}

/*
 * 最初の行が空の項目 item の印の後に `[x]: #` の行を書けるか（9.1）: item の最初の子 first が、ないか（定義の行の段落が
 * 続く行を遅延継続にしない。definition_closes）、型 7 でない HTML block（型 1〜6 は段落を中断する）、blank_line
 * なら型 7 の HTML block（定義の行の後に空行を書いて段落を閉じる。定義は文書の構造に残らないため、空行は項目の
 * 直接の子の間の空行にならず、リストを loose にしない）、または箇条書きか開始番号 1 の番号付きのリスト（段落を
 * 中断する）で、その最初の項目の最初の行が空でないなら真（その行は定義の行の段落を含む項目に照合するため、行の
 * 型 7 のタグも HTML block を始める）。最初の行が空なら、その項目の印の後にも定義を書くため、その項目について同じく
 * 判定する（項目の最初の子の連なりを順に下る。ノードを下るのは、それを最初の子の連なりに持つ最も外側のリストから
 * だけ）。blank_line でない型 7 の HTML block、開始番号が 1 でない番号付きのリスト、フックのあるリストは段落を
 * 中断できず（フックの出力は定義を書かない）、定義の行の段落の継続になるため偽
 */
static bool definition_fits(const amark_markdown_context_t *ctx, const amark_node_t *item, bool blank_line)
{
    for (;;)
    {
        const amark_node_t *first = amark_node_get_first_child(item);

        if (first == NULL)
        {
            return definition_closes(ctx, item);
        }

        switch (amark_node_get_type(first))
        {
        case AMARK_NODE_HTML_BLOCK:
            return blank_line || !type7_html_block(first);

        case AMARK_NODE_LIST:
            item = amark_node_get_first_child(first);
            if ((item == NULL) || ((amark_node_get_list_type(first) != AMARK_NODE_LIST_BULLET) &&
                                   (amark_node_get_list_start(first) != 1u)))
            {
                return false;
            }

            if (!first_line_empty(ctx, item))
            {
                return true;
            }

            if (has_hook(ctx, first))
            {
                return false;
            }

            break;

        default:
            return false;
        }
    }
}

/*
 * 定義で区切る (1)（9.1）: リスト list の最初の項目の印の後に `[x]: #` を書いて改行するか。list が起点でなく、前の
 * 兄弟が paragraph そのもので、改行だけで区切り（separates_by_line）、箇条書きか開始番号 1 の番号付きで、最初の
 * 項目の最初の行が空（first_line_empty）で、その項目に定義を書ける（definition_fits）なら真。最初の行が空の
 * 項目は段落を中断できず Setext の下線や遅延継続になるため、定義を書いて段落を中断する（定義は取り除かれ、項目の
 * 内容の列は印の幅のまま）。前の兄弟が list・item・block quote なら、その中の段落は行の照合で閉じるため書かない
 * （書くと、続く段落が定義の行の遅延継続になる）。開始番号が 1 でない番号付きのリストは定義を書いても段落を中断
 * できないため書かない
 */
static bool writes_definition_marker(const amark_markdown_context_t *ctx, const amark_node_t *list)
{
    const amark_node_t *previous = amark_node_get_previous(list);
    const amark_node_t *first = amark_node_get_first_child(list);

    if ((list == ctx->root) || (previous == NULL) || (first == NULL) ||
        (amark_node_get_type(previous) != AMARK_NODE_PARAGRAPH) || !separates_by_line(list, previous) ||
        ((amark_node_get_list_type(list) != AMARK_NODE_LIST_BULLET) && (amark_node_get_list_start(list) != 1u)) ||
        !first_line_empty(ctx, first))
    {
        return false;
    }

    return definition_fits(ctx, first, true);
}

/*
 * 定義で区切る (1) の連なり: リスト list の最初の項目 item の印の後にも `[x]: #` を書くか。list が項目の最初の子で、
 * その項目の印の後に定義を書き（その項目のフレームの after_definition）、item の最初の行が空なら真（定義の行の段落を
 * 中断するため。definition_fits が同じ連なりを判定する）
 */
static bool follows_definition_marker(const amark_markdown_context_t *ctx, const amark_node_t *list,
                                      const amark_node_t *item)
{
    return is_item_first_child(list) && (ctx->frame_count >= 3) &&
           (ctx->frames[ctx->frame_count - 3].node == amark_node_get_parent(list)) &&
           ctx->frames[ctx->frame_count - 3].after_definition && first_line_empty(ctx, item);
}

/* 箇条書き記号 c の line_bullets のビット */
static unsigned bullet_bit(char c)
{
    switch (c)
    {
    case '-':
        return AMARK_MD_BULLET_DASH;

    case '*':
        return AMARK_MD_BULLET_STAR;

    default:
        return AMARK_MD_BULLET_PLUS;
    }
}

/*
 * 箇条書きの記号 mark が、同じ行のリスト記号と合わせて行全体を区切り線にしうるなら、行にない記号に替える。
 * 保留の区切りがなく印だけの行にいて（親の項目の印の直後）、mark が同じ行にあり、最初の項目の最初の行が空
 * （first_line_empty。記号だけで行が終わる）場合に、[設定の記号, '-', '*', '+'] から行にない最初の記号を
 * 選ぶ。行に 3 種類ともあれば記号が混ざるため区切り線にならず、mark のままにする
 */
static char avoid_thematic_break(const amark_markdown_context_t *ctx, const amark_node_t *list, char mark)
{
    static const char bullets[] = {'-', '*', '+'};
    const amark_md_writer_t *w = &ctx->writer;
    const amark_node_t *first = amark_node_get_first_child(list);
    size_t i;

    if ((w->pending != 0) || (w->line != AMARK_MD_LINE_MARKERS) || ((w->line_bullets & bullet_bit(mark)) == 0u) ||
        (first == NULL) || !first_line_empty(ctx, first))
    {
        return mark;
    }

    if ((w->line_bullets & bullet_bit(ctx->renderer->opts.bullet_char)) == 0u)
    {
        return ctx->renderer->opts.bullet_char;
    }

    for (i = 0; i < sizeof(bullets); ++i)
    {
        if ((w->line_bullets & bullet_bit(bullets[i])) == 0u)
        {
            return bullets[i];
        }
    }

    return mark;
}

/*
 * 描画中のリスト list の印の前に書く空白の数（list_indent(list, true) と同じ値）。list が項目の最初の子で、その項目が
 * 親のリスト（描画中のフレーム）の最後の項目で、親のリストの印の前の空白が 1 以上かつ次の兄弟が HTML block なら、
 * 親のリストの連なりは list へ下降して成り立っている（indent_chain_holds(list, true)）。list の段が次の兄弟のリストを
 * たどらなければ（hop がない）、list_indent(list, true) はその連なりと同じ判定のため、起点の段（indent_step）の値で
 * 決まる（連なりを入れ子の段ごとにたどり直さない。13.2）。次の兄弟のリストをたどる段は list_indent が最初の子の
 * リストも調べるため、list_indent で求める
 */
static size_t entered_list_indent(const amark_markdown_context_t *ctx, const amark_node_t *list)
{
    const amark_node_t *item = amark_node_get_parent(list);
    const amark_node_t *hop;
    const amark_node_t *descent;
    size_t n;

    if ((ctx->frame_count >= 3) && (item != NULL) && (ctx->frames[ctx->frame_count - 2].node == item) &&
        (ctx->frames[ctx->frame_count - 3].indent > 0) &&
        (ctx->frames[ctx->frame_count - 3].node == amark_node_get_parent(item)) &&
        (amark_node_get_first_child(item) == list) &&
        (amark_node_get_last_child(ctx->frames[ctx->frame_count - 3].node) == item) &&
        (amark_node_get_type(amark_node_get_next(ctx->frames[ctx->frame_count - 3].node)) == AMARK_NODE_HTML_BLOCK))
    {
        n = indent_step(ctx, list, true, &hop, &descent);
        if (hop == NULL)
        {
            return n;
        }
    }

    return list_indent(ctx, list, true);
}

/*
 * リスト（ENTER）: 区切り、記号と印の前の空白の数（list_indent）を決めてフレームに記録し（記号は後の兄弟のリストの
 * 記号の選択に使う）、番号を開始番号から数え始める。親の項目の印の後で改行するリストは、印が次の行に書かれるため
 * 区切り線の回避を行わない
 */
static void render_list(amark_markdown_context_t *ctx)
{
    amark_md_frame_t *frame = &ctx->frames[ctx->frame_count - 1];
    const amark_node_t *node = ctx->walk->node;

    amark_md_block_separate(ctx);

    frame->mark = list_mark(ctx, &ctx->frames[ctx->frame_count - 2], node);
    frame->indent = entered_list_indent(ctx, node);
    if ((amark_node_get_list_type(node) == AMARK_NODE_LIST_BULLET) && !list_breaks_after_marker(node, frame->indent))
    {
        frame->mark = avoid_thematic_break(ctx, node, frame->mark);
    }

    /* 項目の番号: last_child は最後に番号を付けた項目、next_number はその次の番号 */
    frame->next_number = amark_node_get_list_start(node);
    frame->last_child = NULL;
}

/*
 * 番号付きのリスト list の項目 item の番号。リストのフレーム lf（なければ NULL）に最後に番号を付けた項目が
 * あればそこから、なければ最初の項目から前の兄弟の数を数えて求め（同じ兄弟を 2 度数えない）、lf に記録する
 */
static uint32_t item_number(amark_md_frame_t *lf, const amark_node_t *list, const amark_node_t *item)
{
    uint32_t start = amark_node_get_list_start(list);
    uint32_t number = start;
    const amark_node_t *node;
    size_t steps = 0;

    for (node = amark_node_get_previous(item); node != NULL; node = amark_node_get_previous(node))
    {
        if ((lf != NULL) && (node == lf->last_child))
        {
            number = lf->next_number;
            break;
        }

        ++steps;
    }

    while (steps > 0)
    {
        number = next_item_number(number, start);
        --steps;
    }

    if (lf != NULL)
    {
        lf->last_child = item;
        lf->next_number = next_item_number(number, start);
    }

    return number;
}

/*
 * 項目 item の印の幅 width を広げた幅（3.1、9.1）。item がリスト list の最後の項目で、list の次の兄弟の最初の行の
 * 先頭の空白の数 k（next_leading_spaces。先頭に空白を持つ HTML block、印の前に空白を書くリスト）が 1〜3 で
 * width 以上なら k + 1（空行の後で印の幅以上字下げした行は項目の継続になるため）。
 * 項目の最初の行が空（first_line_empty）なら継続行の字下げは印の後の空白によらないため広げない。ただし子のない
 * 項目で定義で広げる（widens_with_definition）なら広げる（render_item が印の後に定義を書く）。
 * リストの印の前に空白を書く（indent が 1 以上。list_indent）場合も広げない
 */
static size_t widened_marker_width(const amark_markdown_context_t *ctx, const amark_node_t *list,
                                   const amark_node_t *item, size_t width, size_t indent)
{
    size_t k;

    if ((amark_node_get_next(item) != NULL) || (indent > 0))
    {
        return width;
    }

    k = next_leading_spaces(ctx, list);
    return ((k >= 1u) && (k <= 3u) && (k >= width) &&
            (!first_line_empty(ctx, item) ||
             ((amark_node_get_first_child(item) == NULL) && widens_with_definition(list, amark_node_get_next(list)))))
               ? (k + 1u)
               : width;
}

/*
 * 項目（ENTER、3.1〜3.3、3.8）: 区切り、印（箇条書きは `記号 + ' '`、番号付きは `番号 + 区切り文字 + ' '`。
 * 前にリストの list_indent の空白を書く）、継続行のプレフィックス（印と同じ幅の空白）。
 * リストのフレームが組み込みで初期化されていない（リストをフックが出力した、または項目が起点）なら
 * 記号を list_mark で（リストの親のフレームの記録、なければ木から）求めてリストのフレームに記録する
 * （フックが出力したリストの記号も後の兄弟の選択に使われる）。最初の子は区切りを行わないため印の直後から書かれ、
 * 子のない項目は印だけ（末尾の空白は行末処理で除かれる）
 */
static amark_error_t render_item(amark_markdown_context_t *ctx)
{
    const amark_node_t *node = ctx->walk->node;
    const amark_node_t *list = amark_node_get_parent(node);
    amark_md_frame_t *lf = NULL;
    char marker[16];
    size_t len = 0;
    char digits[10];
    size_t ndigits = 0;
    uint32_t number;
    char mark = ctx->renderer->opts.bullet_char;
    size_t indent = 0;
    size_t width;
    bool definition = false;
    amark_error_t err;

    amark_md_block_separate(ctx);

    if ((ctx->frame_count >= 2) && (list != NULL) && (ctx->frames[ctx->frame_count - 2].node == list))
    {
        lf = &ctx->frames[ctx->frame_count - 2];
    }

    if ((list != NULL) && (amark_node_get_type(list) == AMARK_NODE_LIST))
    {
        if ((lf != NULL) && (lf->mark != 0))
        {
            mark = lf->mark;
            indent = lf->indent;
        }
        else
        {
            mark = list_mark(ctx, ((lf != NULL) && (ctx->frame_count >= 3)) ? &ctx->frames[ctx->frame_count - 3] : NULL,
                             list);
            indent = list_indent(ctx, list, true);
            if (lf != NULL)
            {
                lf->mark = mark;
                lf->indent = indent;
                lf->next_number = amark_node_get_list_start(list);
                lf->last_child = NULL;
            }
        }

        while (len < indent)
        {
            marker[len++] = ' ';
        }

        if (amark_node_get_list_type(list) == AMARK_NODE_LIST_ORDERED)
        {
            number = item_number(lf, list, node);

            do
            {
                digits[ndigits++] = (char)('0' + (number % 10u));
                number /= 10u;
            } while (number > 0);

            while (ndigits > 0)
            {
                marker[len++] = digits[--ndigits];
            }
        }
    }

    marker[len++] = mark;
    marker[len++] = ' ';

    /*
     * リストの直後の先頭に空白を持つ HTML block が項目の継続にならないよう印の後の空白を増やす（最大 4 つ）。
     * 子のない項目の印の幅を広げたら、印の後に定義を書く（定義で広げる）
     */
    if ((list != NULL) && (amark_node_get_type(list) == AMARK_NODE_LIST))
    {
        width = widened_marker_width(ctx, list, node, len - indent, indent);
        definition = (width > (len - indent)) && (amark_node_get_first_child(node) == NULL);
        while (len < (indent + width))
        {
            marker[len++] = ' ';
        }
    }

    /* 印の前に空白を書く項目の最初の子のリストは、親の項目の印の後で改行してから書く */
    if ((amark_node_get_previous(node) == NULL) && list_breaks_after_marker(list, indent) &&
        (ctx->writer.pending == 0) && (ctx->writer.line == AMARK_MD_LINE_MARKERS))
    {
        err = amark_md_writer_newline(&ctx->writer);
        if (err != AMARK_OK)
        {
            return err;
        }
    }

    err = amark_md_writer_marker(&ctx->writer, marker, len);
    if (err != AMARK_OK)
    {
        return err;
    }

    err = amark_md_writer_push_prefix(&ctx->writer, amark_slice_make(item_indent, len));
    if ((err != AMARK_OK) ||
        !(definition || ((amark_node_get_previous(node) == NULL) && (list != NULL) &&
                         (amark_node_get_type(list) == AMARK_NODE_LIST) &&
                         (writes_definition_marker(ctx, list) || follows_definition_marker(ctx, list, node)))))
    {
        return err;
    }

    /*
     * 定義で区切る (1): 最初の行が空になる最初の項目の印の後に定義を書いて改行する。最初の子のリストの最初の項目の
     * 最初の行も空なら、そこにも書く（follows_definition_marker）。定義で広げる: 印の幅を広げた子のない項目の印の
     * 後に定義を書く
     */
    if (ctx->frames[ctx->frame_count - 1].node == node)
    {
        ctx->frames[ctx->frame_count - 1].after_definition = true;
    }

    err = amark_md_writer_content(&ctx->writer, "[x]: #", 6);
    if (err == AMARK_OK)
    {
        err = amark_md_writer_newline(&ctx->writer);
    }

    /* 最初の子が型 7 の HTML block なら、定義の行の段落を空行で閉じる（定義の行の段落の継続にしない） */
    if ((err != AMARK_OK) || !type7_html_block(amark_node_get_first_child(node)))
    {
        return err;
    }

    return amark_md_writer_newline(&ctx->writer);
}

amark_error_t amark_md_block_render(amark_markdown_context_t *ctx)
{
    const amark_node_t *node = ctx->walk->node;
    bool enter = ctx->walk->event == AMARK_NODE_ITER_ENTER;

    switch (amark_node_get_type(node))
    {
    case AMARK_NODE_DOCUMENT:
        return AMARK_OK;

    case AMARK_NODE_PARAGRAPH:
        if (!enter)
        {
            ctx->wrap_enabled = false;
            return AMARK_OK;
        }

        amark_md_block_separate(ctx);
        ctx->wrap_enabled = ctx->renderer->opts.wrap_width > 0;
        return write_definition_line(ctx, node);

    case AMARK_NODE_HEADING:
        return render_heading(ctx, enter);

    case AMARK_NODE_THEMATIC_BREAK:
        amark_md_block_separate(ctx);
        return render_thematic_break(ctx);

    case AMARK_NODE_CODE_BLOCK:
        amark_md_block_separate(ctx);
        return render_code_block(ctx);

    case AMARK_NODE_HTML_BLOCK:
        amark_md_block_separate(ctx);
        return render_html_block(ctx);

    case AMARK_NODE_BLOCK_QUOTE:
        if (!enter)
        {
            return close_quote_paragraph(ctx);
        }

        amark_md_block_separate(ctx);
        return render_block_quote(ctx);

    case AMARK_NODE_LIST:
        if (!enter)
        {
            return close_unclosed_html_block(ctx);
        }

        render_list(ctx);
        return AMARK_OK;

    case AMARK_NODE_ITEM:
        return enter ? render_item(ctx) : AMARK_OK;

    default:
        /* 標準ブロック種別はすべて上で扱う（拡張種別は amark_md_standard_render が扱う）。区切りだけを行う */
        if (enter)
        {
            amark_md_block_separate(ctx);
        }

        return AMARK_OK;
    }
}
