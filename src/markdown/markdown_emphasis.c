/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 強調の区切り文字の計画（MarkdownEmphasis）: 文字の分類、内容の最初の出力文字・次の出力文字の先読み、
 * left-flanking / right-flanking と開き・閉じの可否、隣接する区切りの記号の除外、スコープごとの開いている強調の
 * 数による記号と置換の選択。出力は行の書き出し部（Writer）を通してだけ行う。
 *
 * 分類は commonmark の非公開の Unicode 分類（base/unicode_class.h）をそのまま使い、直前の出力文字は foundation の
 * UTF-8 の後方復号で出力の末尾から求める。先読みはフックのない拡張インラインの連鎖と何も出力しないノードだけを
 * 下り・上るため、各ノードは定数回しか先読みされない（13.2）。判定は木・設定・この描画の出力だけで決まる（6.6）。
 */
#include "markdown/markdown_internal.h"

#include <amark/error.h>
#include <amark/node.h>
#include <amark/node_kind.h>
#include <amark/slice.h>
#include <amark/utf8.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* 置換の組: なし、内側（A 側）、外側（B 側）、両方 */
#define MD_REPLACE_NONE 0u
#define MD_REPLACE_A 1u
#define MD_REPLACE_B 2u
#define MD_REPLACE_BOTH 3u

static bool outputs_nothing(const amark_markdown_context_t *ctx, const amark_node_t *node);
static bool can_open(char c, amark_md_class_t before, amark_md_class_t after);
static bool can_close(char c, amark_md_class_t before, amark_md_class_t after);

amark_md_class_t amark_md_classify(uint32_t c)
{
    if (amark_unicode_is_whitespace(c))
    {
        return AMARK_MD_CLASS_SPACE;
    }

    if (amark_unicode_is_punctuation(c))
    {
        return AMARK_MD_CLASS_PUNCT;
    }

    return AMARK_MD_CLASS_OTHER;
}

static bool has_hook(const amark_markdown_context_t *ctx, const amark_node_t *node)
{
    return amark_node_walk_table_find(&ctx->renderer->hooks, amark_node_get_kind(node)) != NULL;
}

bool amark_md_transparent_inline(const amark_markdown_context_t *ctx, const amark_node_t *node)
{
    const amark_node_kind_t *kind = amark_node_get_kind(node);

    return (amark_node_kind_get_type(kind) == AMARK_NODE_EXTENSION) &&
           (amark_node_kind_get_category(kind) != AMARK_NODE_CATEGORY_BLOCK) && !has_hook(ctx, node);
}

static bool is_emphasis(const amark_node_t *node)
{
    amark_node_type_t type = amark_node_get_type(node);

    return (type == AMARK_NODE_EMPHASIS) || (type == AMARK_NODE_STRONG);
}

/*
 * node が emphasis / strong の端（first なら最初、そうでなければ最後）の出力か。間の兄弟が何も出力しない間は
 * 飛ばし、端の子である間だけフックのない拡張インラインを上って判定する（起点を越えない）
 */
static bool at_emphasis_edge(const amark_markdown_context_t *ctx, const amark_node_t *node, bool first)
{
    const amark_node_t *parent;
    const amark_node_t *sibling;

    for (;;)
    {
        if (node == ctx->root)
        {
            return false;
        }

        sibling = first ? amark_node_get_previous(node) : amark_node_get_next(node);
        while ((sibling != NULL) && outputs_nothing(ctx, sibling))
        {
            sibling = first ? amark_node_get_previous(sibling) : amark_node_get_next(sibling);
        }

        if (sibling != NULL)
        {
            return false;
        }

        parent = amark_node_get_parent(node);
        if (parent == NULL)
        {
            return false;
        }

        if (is_emphasis(parent))
        {
            return true;
        }

        if (!amark_md_transparent_inline(ctx, parent))
        {
            return false;
        }

        node = parent;
    }
}

bool amark_md_softbreak_entity(const amark_markdown_context_t *ctx, const amark_node_t *node)
{
    return ctx->in_atx_heading || at_emphasis_edge(ctx, node, true) || at_emphasis_edge(ctx, node, false);
}

/* 何も出力しないノードか（フックのない空の text、子のないフックのない拡張インライン・emphasis / strong） */
static bool outputs_nothing(const amark_markdown_context_t *ctx, const amark_node_t *node)
{
    amark_node_type_t type = amark_node_get_type(node);

    if (has_hook(ctx, node))
    {
        return false;
    }

    if (type == AMARK_NODE_TEXT)
    {
        return amark_node_get_literal(node).len == 0;
    }

    return (amark_md_transparent_inline(ctx, node) || is_emphasis(node)) && (amark_node_get_first_child(node) == NULL);
}

/* 出力するノード node 自身の最初の出力文字の分類（内容の最初の出力文字の分類の表） */
static amark_md_class_t node_class(const amark_markdown_context_t *ctx, const amark_node_t *node, bool *replaceable)
{
    amark_slice_t literal;
    uint32_t cp;
    size_t consumed;
    amark_md_class_t cls;

    *replaceable = false;

    if (has_hook(ctx, node))
    {
        /* フックの出力は保証の対象外 */
        return AMARK_MD_CLASS_OTHER;
    }

    switch (amark_node_get_type(node))
    {
    case AMARK_NODE_TEXT:
        literal = amark_node_get_literal(node);
        if (!amark_md_escape_first_plain(ctx, literal))
        {
            /* `\` の前置または `&` で始まる参照で書かれる */
            return AMARK_MD_CLASS_PUNCT;
        }

        /* 不正な UTF-8 は U+FFFD としてその他に分類する（パーサと同じ） */
        (void)amark_utf8_decode(literal, &cp, &consumed);
        cls = amark_md_classify(cp);

        *replaceable = cls != AMARK_MD_CLASS_PUNCT;
        return cls;

    case AMARK_NODE_EMPHASIS:
    case AMARK_NODE_STRONG:
    case AMARK_NODE_LINK:
    case AMARK_NODE_IMAGE:
    case AMARK_NODE_CODE:
    case AMARK_NODE_HTML_INLINE:
        /* 区切り、`[`、`!`、`` ` ``、`<` */
        return AMARK_MD_CLASS_PUNCT;

    case AMARK_NODE_SOFT_BREAK:
        return amark_md_softbreak_entity(ctx, node) ? AMARK_MD_CLASS_PUNCT : AMARK_MD_CLASS_SPACE;

    case AMARK_NODE_LINE_BREAK:
        return (ctx->renderer->opts.line_break == AMARK_MARKDOWN_LINE_BREAK_SPACES) ? AMARK_MD_CLASS_SPACE
                                                                                    : AMARK_MD_CLASS_PUNCT;

    default:
        return AMARK_MD_CLASS_OTHER;
    }
}

/*
 * container の子 node から文書順で最初に出力するノードを探す。何も出力しないノードは飛ばし、フックのない拡張
 * インラインはその子へ下り、子が尽きたらフックのない拡張インラインの container を（stop と起点を越えずに）
 * 1 段上る。見つかればそのノードを、尽きたら NULL を返し、*end に最後の container を書く
 */
static const amark_node_t *find_output(const amark_markdown_context_t *ctx, const amark_node_t *container,
                                       const amark_node_t *node, const amark_node_t *stop, const amark_node_t **end)
{
    for (;;)
    {
        if (node == NULL)
        {
            if ((container == stop) || (container == ctx->root) || !amark_md_transparent_inline(ctx, container))
            {
                *end = container;
                return NULL;
            }

            node = amark_node_get_next(container);
            container = amark_node_get_parent(container);
            continue;
        }

        if (outputs_nothing(ctx, node))
        {
            node = amark_node_get_next(node);
            continue;
        }

        if (amark_md_transparent_inline(ctx, node))
        {
            container = node;
            node = amark_node_get_first_child(node);
            continue;
        }

        return node;
    }
}

amark_md_class_t amark_md_first_class(const amark_markdown_context_t *ctx, const amark_node_t *node, bool *replaceable,
                                      bool *empty)
{
    const amark_node_t *end;
    const amark_node_t *found = find_output(ctx, node, amark_node_get_first_child(node), node, &end);

    *empty = found == NULL;
    if (found == NULL)
    {
        *replaceable = false;
        return AMARK_MD_CLASS_OTHER;
    }

    return node_class(ctx, found, replaceable);
}

amark_md_class_t amark_md_next_class(const amark_markdown_context_t *ctx, const amark_node_t *node, bool *replaceable)
{
    const amark_node_t *end;
    const amark_node_t *found;
    amark_node_type_t type;

    *replaceable = false;
    if (node == ctx->root)
    {
        /* 出力の終わり */
        return AMARK_MD_CLASS_SPACE;
    }

    found = find_output(ctx, amark_node_get_parent(node), amark_node_get_next(node), NULL, &end);
    if (found != NULL)
    {
        return node_class(ctx, found, replaceable);
    }

    /* 兄弟が尽きた: 親による。ブロック・起点の拡張インラインは行末（出力の終わり）、強調・リンクは閉じの記号 */
    if ((amark_node_kind_get_category(amark_node_get_kind(end)) == AMARK_NODE_CATEGORY_BLOCK) ||
        amark_md_transparent_inline(ctx, end))
    {
        return AMARK_MD_CLASS_SPACE;
    }

    if (has_hook(ctx, end))
    {
        return AMARK_MD_CLASS_OTHER;
    }

    type = amark_node_get_type(end);
    if (is_emphasis(end) || (type == AMARK_NODE_LINK) || (type == AMARK_NODE_IMAGE))
    {
        return AMARK_MD_CLASS_PUNCT;
    }

    return AMARK_MD_CLASS_OTHER;
}

/*
 * 直前の出力文字 pos の置換が既に書いた内容を変えないか。直前が最後に書いた区切りの並びなら、その並びの直後が
 * 句読点になっても同じ開き・閉じの条件が成り立つかを再確認する。直前が区切り以外の `*` / `_`（単語内の `_`、
 * フックの出力など。`\` の前置で書いたものを除く）なら置き換えない
 */
static bool replace_keeps_previous(const amark_markdown_context_t *ctx, size_t pos)
{
    const amark_md_writer_t *w = &ctx->writer;
    const amark_md_last_delim_t *d = &ctx->last_delim;
    char c;

    if (pos <= w->start)
    {
        return true;
    }

    if (d->end == pos)
    {
        if (!d->open)
        {
            return can_close(d->symbol, d->before, AMARK_MD_CLASS_PUNCT);
        }

        return can_open(d->symbol, d->before, AMARK_MD_CLASS_PUNCT) &&
               (!can_close(d->symbol, d->before, AMARK_MD_CLASS_PUNCT) || d->free);
    }

    c = w->out->data[pos - 1];
    if ((c != '*') && (c != '_'))
    {
        return true;
    }

    return ((pos - 1) > w->start) && (w->out->data[pos - 2] == '\\');
}

/*
 * 直前の出力文字の分類 B。この描画で何も書いていない、保留の区切りがある、行頭または印だけの行なら空白。それ以外は
 * この描画で書いた範囲の最後の 1 文字を後方へ復号して分類する。*replaceable に、その文字が組み込みの text の最後の
 * 文字で分類が空白かその他で、置き換えても既に書いた内容の解釈を変えないかを書く。*delimiter に、その文字が
 * 組み込みの text 以外で書いた `*` / `_` ならその記号を（隣接する区切りの除外に使う）、そうでなければ 0 を書く
 */
static amark_md_class_t previous_class(const amark_markdown_context_t *ctx, bool *replaceable, char *delimiter)
{
    const amark_md_writer_t *w = &ctx->writer;
    amark_slice_t written;
    uint32_t cp;
    size_t consumed;
    amark_md_class_t cls;
    char last;

    *replaceable = false;
    *delimiter = 0;

    if (!w->wrote_any || (w->pending > 0) || (w->line != AMARK_MD_LINE_CONTENT) || (w->out->len <= w->start))
    {
        return AMARK_MD_CLASS_SPACE;
    }

    written.data = w->out->data + w->start;
    written.len = w->out->len - w->start;
    if (amark_utf8_decode_previous(written, written.len, &cp, &consumed) == AMARK_ERROR_INVALID_ARGUMENT)
    {
        return AMARK_MD_CLASS_SPACE;
    }

    /* AMARK_ERROR_INVALID_UTF8 では cp が U+FFFD（その他）になっている */
    cls = amark_md_classify(cp);
    *replaceable = (cls != AMARK_MD_CLASS_PUNCT) && (w->last_text_char == (w->out->len - consumed)) &&
                   replace_keeps_previous(ctx, w->out->len - consumed);

    last = w->out->data[w->out->len - 1];
    if (((last == '*') || (last == '_')) && (w->last_text_char != (w->out->len - 1)))
    {
        *delimiter = last;
    }

    return cls;
}

static bool left_flanking(amark_md_class_t before, amark_md_class_t after)
{
    return (after != AMARK_MD_CLASS_SPACE) &&
           ((after != AMARK_MD_CLASS_PUNCT) || (before == AMARK_MD_CLASS_SPACE) || (before == AMARK_MD_CLASS_PUNCT));
}

static bool right_flanking(amark_md_class_t before, amark_md_class_t after)
{
    return (before != AMARK_MD_CLASS_SPACE) &&
           ((before != AMARK_MD_CLASS_PUNCT) || (after == AMARK_MD_CLASS_SPACE) || (after == AMARK_MD_CLASS_PUNCT));
}

/* 0.31.2 の開きの可否（`*` は left-flanking、`_` はさらに right-flanking でないか直前が句読点） */
static bool can_open(char c, amark_md_class_t before, amark_md_class_t after)
{
    return left_flanking(before, after) &&
           ((c == '*') || !right_flanking(before, after) || (before == AMARK_MD_CLASS_PUNCT));
}

/* 0.31.2 の閉じの可否（`*` は right-flanking、`_` はさらに left-flanking でないか直後が句読点） */
static bool can_close(char c, amark_md_class_t before, amark_md_class_t after)
{
    return right_flanking(before, after) &&
           ((c == '*') || !left_flanking(before, after) || (after == AMARK_MD_CLASS_PUNCT));
}

/* スコープの開いている数の添字: (記号 * / _) × (長さ 1 / 2) */
static size_t open_index(char c, size_t len)
{
    return ((c == '_') ? 2u : 0u) + (len - 1u);
}

/* 置換 replace が使えるか（A 側・B 側の置換可能性）と、置換後の分類 */
static bool apply_replace(unsigned replace, bool a_ok, bool b_ok, amark_md_class_t *before, amark_md_class_t *after)
{
    if ((((replace & MD_REPLACE_A) != 0) && !a_ok) || (((replace & MD_REPLACE_B) != 0) && !b_ok))
    {
        return false;
    }

    if ((replace & MD_REPLACE_A) != 0)
    {
        *after = AMARK_MD_CLASS_PUNCT;
    }

    if ((replace & MD_REPLACE_B) != 0)
    {
        *before = AMARK_MD_CLASS_PUNCT;
    }

    return true;
}

/*
 * 採った置換を実行して区切り c を len 個書き、最後に書いた区切りの並びとして記録する。A 側の置換は区切りを
 * 書いた後にフラグを立てる（content は戻さない）。before は置換後の直前の文字の分類、free_open は開きのとき
 * 同じ記号・同じ長さの開いている祖先がなかったか
 */
static amark_error_t write_delimiters(amark_markdown_context_t *ctx, char c, size_t len, unsigned replace, bool open,
                                      amark_md_class_t before, bool free_open)
{
    amark_md_writer_t *w = &ctx->writer;
    char run[2];
    amark_error_t err;

    if ((replace & MD_REPLACE_B) != 0)
    {
        err = amark_md_writer_replace_last_text_char(w);
        if (err != AMARK_OK)
        {
            return err;
        }
    }

    run[0] = c;
    run[1] = c;
    err = amark_md_writer_content(w, run, len);
    if (err != AMARK_OK)
    {
        return err;
    }

    ctx->last_delim.end = w->out->len;
    ctx->last_delim.symbol = c;
    ctx->last_delim.open = open;
    ctx->last_delim.free = free_open;
    ctx->last_delim.before = before;

    if ((replace & MD_REPLACE_A) != 0)
    {
        w->entity_next_text_char = true;
    }

    return AMARK_OK;
}

/* 除外する記号 c を集合（`*` は 1、`_` は 2 のビット）に加える */
static unsigned exclude_bit(char c)
{
    if (c == '*')
    {
        return 1u;
    }

    return (c == '_') ? 2u : 0u;
}

/*
 * 内容の最初の出力が 1 文字だけの text で、その直後の出力が emphasis / strong か。その文字は後続の強調の開きの
 * 外側の置換で参照に書き換えられうるため、開きの計画はその置換の後も条件が成り立つ組を先に探す
 */
static bool single_char_before_emphasis(const amark_markdown_context_t *ctx, const amark_node_t *node)
{
    const amark_node_t *end;
    const amark_node_t *first = find_output(ctx, node, amark_node_get_first_child(node), node, &end);
    const amark_node_t *next;
    amark_slice_t literal;
    uint32_t cp;
    size_t consumed;

    if ((first == NULL) || (amark_node_get_type(first) != AMARK_NODE_TEXT) || has_hook(ctx, first))
    {
        return false;
    }

    literal = amark_node_get_literal(first);
    if ((amark_utf8_decode(literal, &cp, &consumed) != AMARK_OK) || (consumed != literal.len))
    {
        return false;
    }

    next = find_output(ctx, amark_node_get_parent(first), amark_node_get_next(first), node, &end);
    return (next != NULL) && is_emphasis(next) && !has_hook(ctx, next);
}

/* 開きの計画の入力 */
typedef struct md_open_input
{
    const char *symbols;
    size_t symbol_count;
    size_t len;
    const uint32_t *open_counts;
    amark_md_class_t before;
    amark_md_class_t after;
    bool a_ok;
    bool b_ok;
} md_open_input_t;

/* 記号 c の開きが条件（開きになり、閉じにならないか同じ記号・同じ長さの開いている祖先がない）を満たすか */
static bool open_valid(const md_open_input_t *in, char c, amark_md_class_t before, amark_md_class_t after)
{
    return can_open(c, before, after) &&
           (!can_close(c, before, after) || (in->open_counts[open_index(c, in->len)] == 0));
}

/*
 * 3〜4. (記号, なし) を記号の順に試し、次に記号ごとに A 側・B 側・両方の置換を試して、条件を満たす最初の組を
 * 探す。keep_inner なら、内容の最初の文字が後で参照（句読点）に書き換えられても条件が成り立つことも求める
 */
static bool search_open(const md_open_input_t *in, bool keep_inner, size_t *symbol, unsigned *replace)
{
    size_t r;
    size_t i;
    unsigned rep;
    amark_md_class_t b2;
    amark_md_class_t a2;

    for (r = 0; r < (in->symbol_count * 4u); ++r)
    {
        if (r < in->symbol_count)
        {
            i = r;
            rep = MD_REPLACE_NONE;
        }
        else
        {
            i = (r - in->symbol_count) / 3u;
            rep = (unsigned)((r - in->symbol_count) % 3u) + 1u;
        }

        b2 = in->before;
        a2 = in->after;
        if (!apply_replace(rep, in->a_ok, in->b_ok, &b2, &a2))
        {
            continue;
        }

        if (open_valid(in, in->symbols[i], b2, a2) &&
            (!keep_inner || open_valid(in, in->symbols[i], b2, AMARK_MD_CLASS_PUNCT)))
        {
            *symbol = i;
            *replace = rep;
            return true;
        }
    }

    return false;
}

amark_error_t amark_md_plan_open(amark_markdown_context_t *ctx)
{
    amark_md_frame_t *frame = &ctx->frames[ctx->frame_count - 1];
    const amark_md_frame_t *parent_frame = (ctx->frame_count >= 2) ? &ctx->frames[ctx->frame_count - 2] : NULL;
    const amark_node_t *node = frame->node;
    const amark_node_t *parent = amark_node_get_parent(node);
    uint32_t *open_counts = ctx->frames[frame->scope].open_emphasis;
    size_t len = (amark_node_get_type(node) == AMARK_NODE_STRONG) ? 2u : 1u;
    char preferred = (len == 2u) ? ctx->renderer->opts.strong_char : ctx->renderer->opts.emphasis_char;
    char symbols[2];
    size_t symbol_count = 0;
    unsigned excluded;
    size_t chosen = 0;
    unsigned chosen_replace = MD_REPLACE_NONE;
    char delimiter;
    char c;
    bool empty;
    bool free_open;
    md_open_input_t in;
    amark_md_class_t b2;
    amark_md_class_t a2;

    in.after = amark_md_first_class(ctx, node, &in.a_ok, &empty);
    if (empty)
    {
        /* 空の強調は区切りを書かない（近似規則）。mark が 0 のままなので閉じも書かない */
        return AMARK_OK;
    }

    in.before = previous_class(ctx, &in.b_ok, &delimiter);

    /* 1. 除外する記号: 直前に書いた区切り、直前の兄弟の強調の記号、親の強調の端の子なら親の記号（6.2） */
    excluded = exclude_bit(delimiter);
    if ((node != ctx->root) && (parent_frame != NULL) && (parent_frame->node == parent))
    {
        if ((amark_node_get_previous(node) != NULL) && (amark_node_get_previous(node) == parent_frame->last_child))
        {
            excluded |= exclude_bit(parent_frame->last_child_mark);
        }

        if (is_emphasis(parent) && ((amark_node_get_previous(node) == NULL) || (amark_node_get_next(node) == NULL)))
        {
            excluded |= exclude_bit(parent_frame->mark);
        }
    }

    /* 2. 候補の記号の順: 優先記号、もう一方。除外されたものを除き、両方除かれたら優先記号だけ */
    if ((excluded & exclude_bit(preferred)) == 0)
    {
        symbols[symbol_count++] = preferred;
    }

    if ((excluded & exclude_bit((preferred == '*') ? '_' : '*')) == 0)
    {
        symbols[symbol_count++] = (preferred == '*') ? '_' : '*';
    }

    if (symbol_count == 0)
    {
        symbols[symbol_count++] = preferred;
    }

    in.symbols = symbols;
    in.symbol_count = symbol_count;
    in.len = len;
    in.open_counts = open_counts;

    /*
     * 3〜5. 内容の最初の文字が後続の開きの外側の置換で書き換えられうるなら、書き換え後も成り立つ組を先に探す。
     * どちらもなければ最初の候補の記号で置換なし（6.3、6.4）
     */
    if (!(single_char_before_emphasis(ctx, node) && search_open(&in, true, &chosen, &chosen_replace)) &&
        !search_open(&in, false, &chosen, &chosen_replace))
    {
        chosen = 0;
        chosen_replace = MD_REPLACE_NONE;
    }

    /* 6. 置換を実行して区切りを書き、記号とスコープの開いている数を記録する */
    c = symbols[chosen];
    b2 = in.before;
    a2 = in.after;
    (void)apply_replace(chosen_replace, in.a_ok, in.b_ok, &b2, &a2);
    free_open = open_counts[open_index(c, len)] == 0;
    frame->mark = c;
    ++open_counts[open_index(c, len)];
    return write_delimiters(ctx, c, len, chosen_replace, true, b2, free_open);
}

amark_error_t amark_md_plan_close(amark_markdown_context_t *ctx)
{
    const amark_md_frame_t *frame = &ctx->frames[ctx->frame_count - 1];
    uint32_t *open_counts = ctx->frames[frame->scope].open_emphasis;
    size_t len = (amark_node_get_type(frame->node) == AMARK_NODE_STRONG) ? 2u : 1u;
    char c = frame->mark;
    unsigned replace;
    unsigned chosen_replace = MD_REPLACE_NONE;
    bool a_ok;
    bool b_ok;
    char delimiter;
    amark_md_class_t before;
    amark_md_class_t after;
    amark_md_class_t b2;
    amark_md_class_t a2;

    if (c == 0)
    {
        return AMARK_OK;
    }

    before = previous_class(ctx, &b_ok, &delimiter);
    after = amark_md_next_class(ctx, frame->node, &a_ok);

    /* 置換の順（なし → A 側 → B 側 → 両方）で閉じになる最初を採り、なければ置換なし */
    for (replace = MD_REPLACE_NONE; replace <= MD_REPLACE_BOTH; ++replace)
    {
        b2 = before;
        a2 = after;
        if (apply_replace(replace, a_ok, b_ok, &b2, &a2) && can_close(c, b2, a2))
        {
            chosen_replace = replace;
            break;
        }
    }

    if (open_counts[open_index(c, len)] > 0)
    {
        --open_counts[open_index(c, len)];
    }

    b2 = before;
    a2 = after;
    (void)apply_replace(chosen_replace, a_ok, b_ok, &b2, &a2);
    return write_delimiters(ctx, c, len, chosen_replace, false, b2, true);
}
