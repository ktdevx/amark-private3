/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 強調（MarkdownEmphasis）: 文字の分類、line break・soft break の書き方の判定、区切り文字の事前計画と、計画の検証と
 * 生 HTML への切り替え（6.1〜6.7）。出力は行の書き出し部（Writer）を通してだけ行う。
 *
 * 計画は強調のスコープ（block / link / image、フックを持つ強調のスコープの種別（R-M4）と起点の外側の番兵）の ENTER で
 * 作る。スコープの内容を文書順にたどり、区切りのトークンとその間の出力の要約（最初と最後の文字の分類、置き換えられる
 * か）を作って、各強調の記号と置換を局所的な規則（隣接する区切りは異なる記号、開き・閉じの可否、同じ記号・同じ長さの
 * 開いている強調の数、置換の順）で選ぶ。選んだ区切りの並びに CommonMark 0.31.2 の強調の処理（区切りの並びの連結、
 * openers_bottom、長さの和の規則、使った区切りの消費）を模擬し、木と一致しない強調を生 HTML にして計画し直す（スコープ
 * あたり最大 3 回）。描画はスコープの計画を文書順のカーソルで引いて書く。正しさは予測ではなく模擬による検証で保証する。
 * 画像の説明で一致しない強調があれば、説明の強調をすべて内容だけで書き、先読みでもフックのない拡張インラインと同じく
 * 透過にする（強調のない説明と同じ出力。代替テキストは同じ）。
 * 強調のスコープの種別の内容の前後はフックが書く句読点とみなす。その内容は外側と同じ区切りのスタックで解析される
 * ため、外側で開いている区切りの強調の記号を数えて計画し（閉じにもなる開きはその記号を避け、内側に開きのない閉じは
 * 生 HTML にする）、外側の計画ではノード全体を不透明な句読点の 1 文字とする（フックの出力全体の最初と最後は句読点）。
 *
 * 分類は commonmark の非公開の Unicode 分類（base/unicode_class.h）をそのまま使い、text の文字は描画と同じエスケープの
 * 判定（markdown_escape.c）で求める。先読みはフックのない拡張インラインの連鎖と何も出力しないノードだけを下り・上る
 * ため、各ノードは定数回しか先読みされない。スコープは互いに素で、計画と模擬は各 3 回までの線形な走査なので全体で
 * 線形（13.2）。判定は木・設定・フックの有無だけで決まる（6.6）。
 */
#include "markdown/markdown_internal.h"

#include <amark/error.h>
#include <amark/memory.h>
#include <amark/node.h>
#include <amark/node_kind.h>
#include <amark/slice.h>
#include <amark/utf8.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* 計画の作業領域の初期容量（最初の確保。1 以上） */
#define MD_PLAN_INITIAL_CAP 16u

/* トークン・並びの番号がないことを表す値 */
#define MD_NONE SIZE_MAX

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

bool amark_md_emphasis_scope(const amark_markdown_context_t *ctx, const amark_node_t *node)
{
    const amark_markdown_renderer_t *renderer = ctx->renderer;
    const amark_node_kind_t *kind = amark_node_get_kind(node);
    size_t i;

    for (i = 0; i < renderer->emphasis_scope_count; ++i)
    {
        if (renderer->emphasis_scopes[i] == kind)
        {
            return has_hook(ctx, node);
        }
    }

    return false;
}

static bool is_emphasis(const amark_node_t *node)
{
    amark_node_type_t type = amark_node_get_type(node);

    return (type == AMARK_NODE_EMPHASIS) || (type == AMARK_NODE_STRONG);
}

/*
 * 現在の強調のスコープが、説明の強調をすべて内容だけで書く画像か。先読みは link / image を越えないため、調べる
 * ノードは常に現在のスコープの中にある（計画では計画中のスコープ、描画では最も内側のフレームのスコープ）
 */
static bool flat_scope(const amark_markdown_context_t *ctx)
{
    return (ctx->frame_count > 0) && ctx->frames[ctx->frames[ctx->frame_count - 1u].scope].emphasis_flat;
}

bool amark_md_transparent_inline(const amark_markdown_context_t *ctx, const amark_node_t *node)
{
    const amark_node_kind_t *kind = amark_node_get_kind(node);

    /* 内容だけで書く画像の説明の強調は、フックのない拡張インラインと同じく自身の記法を出さない */
    if (is_emphasis(node))
    {
        return flat_scope(ctx);
    }

    return (amark_node_kind_get_type(kind) == AMARK_NODE_EXTENSION) &&
           (amark_node_kind_get_category(kind) != AMARK_NODE_CATEGORY_BLOCK) && !has_hook(ctx, node);
}

/* 先読み（text の扱い）と描画で同じ判定を使い、出力と再パースした木を揃える */
bool amark_md_literal_as_text(const amark_markdown_context_t *ctx, const amark_node_t *node)
{
    amark_node_type_t type = amark_node_get_type(node);
    amark_md_neighbor_t before;

    if (has_hook(ctx, node) || !flat_scope(ctx))
    {
        return false;
    }

    if (type == AMARK_NODE_CODE)
    {
        return true;
    }

    if (type != AMARK_NODE_HTML_INLINE)
    {
        return false;
    }

    before = amark_md_neighbor(ctx, node, false);
    return (before == AMARK_MD_NEIGHBOR_SOFT_BREAK) || (before == AMARK_MD_NEIGHBOR_LINE_BREAK);
}

/* 何も出力しないノードか（フックのない空の text・code・HTML inline、子のないフックのない拡張インライン・強調） */
bool amark_md_outputs_nothing(const amark_markdown_context_t *ctx, const amark_node_t *node)
{
    amark_node_type_t type = amark_node_get_type(node);

    if (has_hook(ctx, node))
    {
        return false;
    }

    if ((type == AMARK_NODE_TEXT) || (type == AMARK_NODE_CODE) || (type == AMARK_NODE_HTML_INLINE))
    {
        return amark_node_get_literal(node).len == 0;
    }

    return (amark_md_transparent_inline(ctx, node) || is_emphasis(node)) && (amark_node_get_first_child(node) == NULL);
}

/* forward なら次の兄弟、そうでなければ前の兄弟 */
static const amark_node_t *sibling_of(const amark_node_t *node, bool forward)
{
    return forward ? amark_node_get_next(node) : amark_node_get_previous(node);
}

/*
 * container の子 node から文書順（forward が偽なら逆順）で最初に出力するノードを探す。何も出力しないノードは
 * 飛ばし、フックのない拡張インラインはその子へ下り、子が尽きたらフックのない拡張インラインの container を
 * （stop と起点を越えずに）1 段上る。見つかればそのノードを、尽きたら NULL を返し、*end に最後の container を書く
 */
static const amark_node_t *find_output(const amark_markdown_context_t *ctx, const amark_node_t *container,
                                       const amark_node_t *node, const amark_node_t *stop, bool forward,
                                       const amark_node_t **end)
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

            node = sibling_of(container, forward);
            container = amark_node_get_parent(container);
            continue;
        }

        if (amark_md_outputs_nothing(ctx, node))
        {
            node = sibling_of(node, forward);
            continue;
        }

        if (amark_md_transparent_inline(ctx, node))
        {
            container = node;
            node = forward ? amark_node_get_first_child(node) : amark_node_get_last_child(node);
            continue;
        }

        return node;
    }
}

amark_md_neighbor_t amark_md_neighbor(const amark_markdown_context_t *ctx, const amark_node_t *node, bool forward)
{
    const amark_node_t *end = NULL;
    const amark_node_t *found;

    if (node == ctx->root)
    {
        /* 起点の外の兄弟は出力しない */
        return AMARK_MD_NEIGHBOR_OTHER;
    }

    found = find_output(ctx, amark_node_get_parent(node), sibling_of(node, forward), NULL, forward, &end);
    if (found == NULL)
    {
        if (amark_node_kind_get_category(amark_node_get_kind(end)) == AMARK_NODE_CATEGORY_BLOCK)
        {
            return AMARK_MD_NEIGHBOR_BLOCK_EDGE;
        }

        return is_emphasis(end) ? AMARK_MD_NEIGHBOR_EMPHASIS_EDGE : AMARK_MD_NEIGHBOR_OTHER;
    }

    if (has_hook(ctx, found))
    {
        return AMARK_MD_NEIGHBOR_OTHER;
    }

    switch (amark_node_get_type(found))
    {
    case AMARK_NODE_SOFT_BREAK:
        return AMARK_MD_NEIGHBOR_SOFT_BREAK;

    case AMARK_NODE_LINE_BREAK:
        return AMARK_MD_NEIGHBOR_LINE_BREAK;

    default:
        return AMARK_MD_NEIGHBOR_OTHER;
    }
}

/* node がフックのない line break か */
static bool plain_line_break(const amark_markdown_context_t *ctx, const amark_node_t *node)
{
    return (node != NULL) && (amark_node_get_type(node) == AMARK_NODE_LINE_BREAK) && !has_hook(ctx, node);
}

/*
 * フックのない line break node から始まる line break の並びが、ブロックの内容の末尾まで続くか（書かない並び）。
 * 状態を持たない走査で、並びの長さに比例する
 */
static bool break_run_reaches_end(const amark_markdown_context_t *ctx, const amark_node_t *node)
{
    const amark_node_t *end = NULL;
    const amark_node_t *found = node;

    do
    {
        found = find_output(ctx, amark_node_get_parent(found), amark_node_get_next(found), NULL, true, &end);
    } while (plain_line_break(ctx, found));

    return (found == NULL) && (amark_node_kind_get_category(amark_node_get_kind(end)) == AMARK_NODE_CATEGORY_BLOCK);
}

bool amark_md_softbreak_entity(const amark_markdown_context_t *ctx, const amark_node_t *node)
{
    const amark_node_t *end = NULL;
    const amark_node_t *next;

    /* 前後のどちらかが段落・見出し・強調の端、soft break、line break なら、改行は空行や開けない区切りを生む */
    if (ctx->in_atx_heading || (amark_md_neighbor(ctx, node, false) != AMARK_MD_NEIGHBOR_OTHER))
    {
        return true;
    }

    if (amark_md_neighbor(ctx, node, true) == AMARK_MD_NEIGHBOR_OTHER)
    {
        return false;
    }

    /*
     * 後が行に書く line break（バックスラッシュの形式。前が soft break なら空白 2 つの形式にしない）なら、改行の
     * 後の行は `\` だけの行になり、再パースで同じ soft break と line break に戻る（9.1、9.2）。`&#10;` で書く
     * line break（強調の最後の子）や書かない末尾の並びの前は参照にする
     */
    next = find_output(ctx, amark_node_get_parent(node), amark_node_get_next(node), NULL, true, &end);
    return !plain_line_break(ctx, next) || (amark_md_neighbor(ctx, next, true) == AMARK_MD_NEIGHBOR_EMPHASIS_EDGE) ||
           break_run_reaches_end(ctx, next);
}

/*
 * node の直前の出力がフックを持つ葉のノードの出力か。葉のフックの出力は組み込みから見えず、再パースで行の内容として
 * 残るとは限らない（GFM のタスクのマーカー `[ ] ` の後の空白は、改行を含めてマーカーに読み進められる）。子を取りうる
 * 種別のフックの端は only_html_before で扱う（GFM の取り消し線の `<del>` は再パースで HTML inline になるので、
 * HTML inline の後と同じ判定にしないと 2 回目の出力が変わる）。前の出力を 1 つ探すだけなので、何も出力しない
 * ノードの並びに比例する
 */
static bool hook_output_before(const amark_markdown_context_t *ctx, const amark_node_t *node)
{
    const amark_node_t *end = NULL;
    const amark_node_t *found;

    if (node == ctx->root)
    {
        return false;
    }

    found = find_output(ctx, amark_node_get_parent(node), amark_node_get_previous(node), NULL, false, &end);

    return (found != NULL) && has_hook(ctx, found) && amark_node_kind_is_leaf(amark_node_get_kind(found));
}

/*
 * only_html_before で端を越える inline の container か: emphasis / strong と、フックを持ち子を取りうるインラインの種別
 * （フックの出力は組み込みから見えず、生 HTML のタグで書かれうる。GFM の取り消し線の `<del>` と `</del>` は再パース
 * で HTML inline になる）。開きの端はタグとして数え、閉じの端は内容へ下りる
 */
static bool html_edge_container(const amark_markdown_context_t *ctx, const amark_node_t *node)
{
    const amark_node_kind_t *kind = amark_node_get_kind(node);

    return is_emphasis(node) || (has_hook(ctx, node) && !amark_node_kind_is_leaf(kind) &&
                                 (amark_node_kind_get_category(kind) == AMARK_NODE_CATEGORY_INLINE));
}

/*
 * node の前の出力が HTML inline だけでブロックの内容の端に達するか（行が HTML のタグだけになり、空白 2 つの
 * 形式では HTML block の開始になりうる）。前の出力を HTML inline の間だけさかのぼり、emphasis / strong の端は
 * 越えて続ける（フックを持つ強調も、計画と同じく開き・閉じを組み込みに委譲するものとして扱う。フックを持ち子を
 * 取りうるインラインの種別の端も同じく越える: html_edge_container）。開きの端はタグと
 * して数え（生 HTML で書く強調の開きタグは再パースで HTML inline になる。区切りで書く強調は再パースでも強調の
 * ため同じ判定になる。9.3）、閉じの端は数えずに内容へ下りる（空でない強調の内容は出力を持ち、HTML inline なら
 * タグとして数え、それ以外なら偽になるため、閉じタグを数えるのと同じ判定になる）。line break ごとに直前の HTML
 * inline 以外の出力までしか戻らないため線形
 */
static bool only_html_before(const amark_markdown_context_t *ctx, const amark_node_t *node)
{
    const amark_node_t *end = NULL;
    const amark_node_t *container;
    const amark_node_t *found;
    bool any = false;

    if (node == ctx->root)
    {
        return false;
    }

    container = amark_node_get_parent(node);
    found = amark_node_get_previous(node);
    for (;;)
    {
        found = find_output(ctx, container, found, NULL, false, &end);
        if (found == NULL)
        {
            if (html_edge_container(ctx, end) && (end != ctx->root))
            {
                /* 強調・フックを持つインラインの開きの端（生 HTML なら開きタグ）を越えて、その前の兄弟から続ける */
                any = true;
                container = amark_node_get_parent(end);
                found = amark_node_get_previous(end);
                continue;
            }

            return any && (amark_node_kind_get_category(amark_node_get_kind(end)) == AMARK_NODE_CATEGORY_BLOCK);
        }

        if (html_edge_container(ctx, found))
        {
            /* 強調・フックを持つインラインの閉じの端を越えて、その最後の子から続ける */
            container = found;
            found = amark_node_get_last_child(found);
            continue;
        }

        if ((amark_node_get_type(found) != AMARK_NODE_HTML_INLINE) || has_hook(ctx, found) ||
            amark_md_literal_as_text(ctx, found))
        {
            return false;
        }

        any = true;
        container = amark_node_get_parent(found);
        found = amark_node_get_previous(found);
    }
}

/*
 * 前の出力が強調の開きの端（node が強調の内容の最初の出力）のとき、その強調を生 HTML で書くか。計画の中では
 * 入った強調の計画の要素を後ろから、描画では開いているフレームを内側から探す（間にあるのは何も出力しない強調か
 * フックのない拡張インラインだけで、line break ごとに別の範囲のため線形）。見つからなければ偽
 */
static bool opening_edge_raw(const amark_markdown_context_t *ctx, const amark_node_t *node)
{
    const amark_node_t *end = NULL;
    size_t i;

    if ((node == ctx->root) ||
        (find_output(ctx, amark_node_get_parent(node), amark_node_get_previous(node), NULL, false, &end) != NULL) ||
        !is_emphasis(end))
    {
        return false;
    }

    if (ctx->emphasis_plan_limit != SIZE_MAX)
    {
        for (i = ctx->emphasis_plan_limit; i > 0u; --i)
        {
            if (ctx->emphasis_plan[i - 1u].node == end)
            {
                return ctx->emphasis_plan[i - 1u].raw;
            }
        }

        return false;
    }

    for (i = ctx->frame_count; i > 0u; --i)
    {
        if (ctx->frames[i - 1u].node == end)
        {
            return (ctx->frames[i - 1u].plan_index != SIZE_MAX) &&
                   ctx->emphasis_plan[ctx->frames[i - 1u].plan_index].raw;
        }
    }

    return false;
}

amark_md_line_break_form_t amark_md_line_break_form(const amark_markdown_context_t *ctx, const amark_node_t *node)
{
    amark_md_neighbor_t before;

    /* ATX 見出しの中では行を分けられず、強調の最後の子では閉じが行頭に来て閉じられない（`<br />` が失われる） */
    if (ctx->in_atx_heading || (amark_md_neighbor(ctx, node, true) == AMARK_MD_NEIGHBOR_EMPHASIS_EDGE))
    {
        return AMARK_MD_LINE_BREAK_FORM_ENTITY;
    }

    if (ctx->renderer->opts.line_break != AMARK_MARKDOWN_LINE_BREAK_SPACES)
    {
        return AMARK_MD_LINE_BREAK_FORM_BACKSLASH;
    }

    /*
     * 空白 2 つの形式は、行の内容がない位置（段落・見出しの先頭、soft break・line break の直後）では空行になり、
     * 区切りで書く強調の最初の子では開きの直後が空白になって開けず、行が HTML のタグだけなら HTML block の開始に
     * なりうるため、バックスラッシュの形式で書く（再パースは元と同じ）。生 HTML で書く強調の最初の子は開きタグの
     * 後で、再パースでは HTML inline の後になるため、HTML inline の後と同じに判定する（9.3）。直前の出力がフックの
     * 出力なら、その出力が行の内容として残るか分からないため、同じくバックスラッシュの形式で書く
     */
    before = amark_md_neighbor(ctx, node, false);
    if ((before == AMARK_MD_NEIGHBOR_BLOCK_EDGE) ||
        ((before == AMARK_MD_NEIGHBOR_EMPHASIS_EDGE) && !opening_edge_raw(ctx, node)) ||
        (before == AMARK_MD_NEIGHBOR_LINE_BREAK) || (before == AMARK_MD_NEIGHBOR_SOFT_BREAK) ||
        hook_output_before(ctx, node) || only_html_before(ctx, node))
    {
        return AMARK_MD_LINE_BREAK_FORM_BACKSLASH;
    }

    return AMARK_MD_LINE_BREAK_FORM_SPACES;
}

bool amark_md_line_break_trailing(amark_markdown_context_t *ctx, const amark_node_t *node)
{
    const amark_node_t *end = NULL;
    const amark_node_t *found;
    const amark_node_t *next_break;
    bool cached = node == ctx->break_run_next;

    if (node == ctx->root)
    {
        ctx->break_run_next = NULL;
        return false;
    }

    found = find_output(ctx, amark_node_get_parent(node), amark_node_get_next(node), NULL, true, &end);
    next_break = plain_line_break(ctx, found) ? found : NULL;

    if (!cached)
    {
        /* 連続する line break の並びは先頭で 1 度だけ走査し、後ろの line break は記録した結果を使う（線形） */
        while (plain_line_break(ctx, found))
        {
            found = find_output(ctx, amark_node_get_parent(found), amark_node_get_next(found), NULL, true, &end);
        }

        ctx->break_run_trailing =
            (found == NULL) && (amark_node_kind_get_category(amark_node_get_kind(end)) == AMARK_NODE_CATEGORY_BLOCK);
    }

    ctx->break_run_next = next_break;
    return ctx->break_run_trailing;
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

/* 区切りの長さ（emphasis は 1、strong は 2） */
static size_t emphasis_len(const amark_node_t *node)
{
    return (amark_node_get_type(node) == AMARK_NODE_STRONG) ? 2u : 1u;
}

/* 優先記号（設定の emphasis_char / strong_char） */
static char preferred_symbol(const amark_markdown_context_t *ctx, const amark_node_t *node)
{
    return (emphasis_len(node) == 2u) ? ctx->renderer->opts.strong_char : ctx->renderer->opts.emphasis_char;
}

/* スコープの開いている数の添字: (記号 * / _) × (長さ 1 / 2) */
static size_t open_index(char c, size_t len)
{
    return ((c == '_') ? 2u : 0u) + (len - 1u);
}

/* 置換 replace が使えるか（A 側・B 側の置換可能性）と、置換後の分類 */
static bool apply_replace(unsigned replace, bool a_ok, bool b_ok, amark_md_class_t *before, amark_md_class_t *after)
{
    if ((((replace & AMARK_MD_REPLACE_A) != 0) && !a_ok) || (((replace & AMARK_MD_REPLACE_B) != 0) && !b_ok))
    {
        return false;
    }

    if ((replace & AMARK_MD_REPLACE_A) != 0)
    {
        *after = AMARK_MD_CLASS_PUNCT;
    }

    if ((replace & AMARK_MD_REPLACE_B) != 0)
    {
        *before = AMARK_MD_CLASS_PUNCT;
    }

    return true;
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

/* emphasis / strong の内容が何も出力しないか（空の強調。区切りを書かない近似規則） */
static bool content_empty(const amark_markdown_context_t *ctx, const amark_node_t *node)
{
    const amark_node_t *end = NULL;

    return find_output(ctx, node, amark_node_get_first_child(node), node, true, &end) == NULL;
}

/*
 * 伸長する配列の容量を need 以上にする（初期容量 MD_PLAN_INITIAL_CAP から 2 倍ずつ）。新しい領域を *out に書く。
 * 容量計算のあふれは AMARK_ERROR_OVERFLOW、確保失敗は AMARK_ERROR_NO_MEMORY（配列は変わらない）
 */
static amark_error_t grow_array(void *data, size_t *cap, size_t need, size_t elem, void **out)
{
    size_t new_cap = (*cap == 0) ? MD_PLAN_INITIAL_CAP : *cap;
    void *grown;

    *out = data;
    if (need <= *cap)
    {
        return AMARK_OK;
    }

    while (new_cap < need)
    {
        if (new_cap > ((SIZE_MAX / 2u) / elem))
        {
            return AMARK_ERROR_OVERFLOW;
        }

        new_cap *= 2u;
    }

    grown = amark_realloc(data, new_cap * elem);
    if (grown == NULL)
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    *out = grown;
    *cap = new_cap;
    return AMARK_OK;
}

/* ---- 事前計画: スコープの出力の要約（区切りのトークンとその間の隙間） ---- */

/* 1 つのスコープの計画の状態 */
typedef struct md_plan_state
{
    amark_markdown_context_t *ctx;
    const amark_node_t *scope; /* スコープのノード（起点の外側の番兵なら NULL） */
    amark_md_class_t edge; /* スコープの内容の前後の文字の分類（行頭・行末は空白、link / image は `[` `]`） */
    bool image;         /* 画像の説明のスコープ（生 HTML の代わりに内容だけを書く） */
    bool create;        /* 1 回目: 計画の要素を積む（2 回目以降は同じ順に引く） */
    size_t base;        /* このスコープの最初の計画の要素 */
    size_t next_entry;  /* 次に積む・引く計画の要素 */
    size_t token_count; /* 作ったトークンの数（番兵を除く） */
    size_t open_top;    /* 閉じていない開きのトークンの最も内側（なければ MD_NONE） */
    size_t shadow; /* フックを持つノードの中の深さ（出力は不透明で、計画は優先記号だけ） */
    unsigned outer_open; /* 強調のスコープの種別（R-M4）: 外側で開いている区切りの強調の記号（exclude_bit の集合） */
    bool line_start;     /* 次の出力が行の内容の先頭か */
    amark_md_gap_t gap;  /* 直前のトークンからの隙間 */
} md_plan_state_t;

static void gap_reset(amark_md_gap_t *gap)
{
    gap->empty = true;
    gap->single = false;
    gap->first_ok = false;
    gap->last_ok = false;
    gap->first = AMARK_MD_CLASS_SPACE;
    gap->last = AMARK_MD_CLASS_SPACE;
}

/* 出力 atom を隙間の終わりに加える */
static void gap_add(md_plan_state_t *st, const amark_md_gap_t *atom)
{
    if (st->gap.empty)
    {
        st->gap.empty = false;
        st->gap.single = atom->single;
        st->gap.first = atom->first;
        st->gap.first_ok = atom->first_ok;
    }
    else
    {
        st->gap.single = false;
    }

    st->gap.last = atom->last;
    st->gap.last_ok = atom->last_ok;
}

/* 置き換えられない出力（最初の文字の分類 first、最後の文字の分類 last）を加え、後が行頭かを line_start にする */
static void add_atom(md_plan_state_t *st, amark_md_class_t first, amark_md_class_t last, bool line_start)
{
    amark_md_gap_t atom;

    gap_reset(&atom);
    atom.empty = false;
    atom.first = first;
    atom.last = last;
    gap_add(st, &atom);
    st->line_start = line_start;
}

/* node の計画の要素を積む（1 回目）か、同じ順の要素を引く。*index に要素の番号を書く */
static amark_error_t add_entry(md_plan_state_t *st, const amark_node_t *node, size_t *index)
{
    amark_markdown_context_t *ctx = st->ctx;
    amark_md_emphasis_plan_t *entry;
    void *grown;
    amark_error_t err;

    if (st->create)
    {
        err = grow_array(ctx->emphasis_plan, &ctx->emphasis_plan_cap, ctx->emphasis_plan_count + 1u,
                         sizeof(amark_md_emphasis_plan_t), &grown);
        ctx->emphasis_plan = (amark_md_emphasis_plan_t *)grown;
        if (err != AMARK_OK)
        {
            return err;
        }

        entry = &ctx->emphasis_plan[ctx->emphasis_plan_count++];
        entry->node = node;
        entry->symbol = 0;
        entry->raw = false;
        entry->open_replace = AMARK_MD_REPLACE_NONE;
        entry->close_replace = AMARK_MD_REPLACE_NONE;
    }

    *index = st->next_entry++;
    return AMARK_OK;
}

/* 区切りのトークンを加える（直前の隙間を持たせ、隙間を空にする）。番兵の分も容量を用意する */
static amark_error_t add_token(md_plan_state_t *st, size_t entry, bool open)
{
    amark_markdown_context_t *ctx = st->ctx;
    amark_md_emphasis_token_t *token;
    void *grown;
    amark_error_t err;

    err = grow_array(ctx->emphasis_tokens, &ctx->emphasis_token_cap, st->token_count + 2u,
                     sizeof(amark_md_emphasis_token_t), &grown);
    ctx->emphasis_tokens = (amark_md_emphasis_token_t *)grown;
    if (err != AMARK_OK)
    {
        return err;
    }

    token = &ctx->emphasis_tokens[st->token_count];
    token->entry = entry;
    token->gap = st->gap;
    token->open = open;
    token->len = emphasis_len(ctx->emphasis_plan[entry].node);
    token->symbol = 0;
    token->before = AMARK_MD_CLASS_SPACE;
    token->free_open = false;
    token->consumed = false;

    if (open)
    {
        /* 閉じていない開きの連なり（partner を外側の開きへのつなぎに使い、閉じで対の番号に置き換える） */
        token->partner = st->open_top;
        st->open_top = st->token_count;
    }
    else
    {
        token->partner = st->open_top;
        st->open_top = ctx->emphasis_tokens[token->partner].partner;
        ctx->emphasis_tokens[token->partner].partner = st->token_count;
    }

    ++st->token_count;
    gap_reset(&st->gap);
    st->line_start = false;
    return AMARK_OK;
}

/* フックのない text の出力を加える（エスケープ・数値文字参照を書く文字は句読点） */
static void add_text(md_plan_state_t *st, const amark_node_t *node)
{
    amark_slice_t literal = amark_node_get_literal(node);
    unsigned flags = 0;
    amark_md_gap_t atom;

    /* 1 文字の空白・タブは後が行末なら参照で書かれる（最初の文字の分類が変わるのはこの場合だけ） */
    if ((literal.len == 1u) && ((literal.data[0] == ' ') || (literal.data[0] == '\t')))
    {
        flags = amark_md_text_flags(st->ctx, node);
    }

    amark_md_escape_text_edges(st->ctx, literal, flags, st->line_start, &atom);
    gap_add(st, &atom);
    st->line_start = false;
}

/* HTML inline の出力を加える（内容をそのまま書くため、最初と最後の文字の分類。改行は空白） */
static void add_html(md_plan_state_t *st, const amark_node_t *node)
{
    amark_slice_t literal = amark_node_get_literal(node);
    uint32_t first;
    uint32_t last;
    size_t consumed;

    (void)amark_utf8_decode(literal, &first, &consumed);
    (void)amark_utf8_decode_previous(literal, literal.len, &last, &consumed);
    add_atom(st, amark_md_classify(first), amark_md_classify(last), literal.data[literal.len - 1u] == '\n');
}

/* emphasis / strong の ENTER: 空なら何も書かず、生 HTML なら開きタグ（画像の中では何も書かない）、それ以外は開き */
static amark_error_t enter_emphasis(md_plan_state_t *st, const amark_node_t *node)
{
    amark_md_emphasis_plan_t *entry;
    size_t index;
    amark_error_t err = add_entry(st, node, &index);

    if (err != AMARK_OK)
    {
        return err;
    }

    entry = &st->ctx->emphasis_plan[index];
    if (content_empty(st->ctx, node))
    {
        entry->symbol = 0;
        entry->raw = false;
        return AMARK_OK;
    }

    if (entry->raw)
    {
        if (!st->image)
        {
            add_atom(st, AMARK_MD_CLASS_PUNCT, AMARK_MD_CLASS_PUNCT, false);
        }

        return AMARK_OK;
    }

    return add_token(st, index, true);
}

/* スコープ内のノードの ENTER を要約する。*descend に子へ下りるかを書く */
static amark_error_t plan_enter(md_plan_state_t *st, const amark_node_t *node, bool *descend)
{
    amark_markdown_context_t *ctx = st->ctx;
    const amark_node_kind_t *kind = amark_node_get_kind(node);
    amark_node_type_t type = amark_node_get_type(node);
    bool hooked = has_hook(ctx, node);
    size_t index;
    amark_md_line_break_form_t form;
    amark_error_t err = AMARK_OK;

    *descend = false;

    /* ブロックと入れ子の link / image は別のスコープ（行の区切り、`[` `!` と `)` `>` の不透明な出力） */
    if (amark_node_kind_get_category(kind) == AMARK_NODE_CATEGORY_BLOCK)
    {
        if (st->shadow == 0)
        {
            add_atom(st, AMARK_MD_CLASS_SPACE, AMARK_MD_CLASS_SPACE, true);
        }

        return AMARK_OK;
    }

    if ((type == AMARK_NODE_LINK) || (type == AMARK_NODE_IMAGE))
    {
        if (st->shadow == 0)
        {
            add_atom(st, hooked ? AMARK_MD_CLASS_OTHER : AMARK_MD_CLASS_PUNCT,
                     hooked ? AMARK_MD_CLASS_OTHER : AMARK_MD_CLASS_PUNCT, false);
        }

        return AMARK_OK;
    }

    /*
     * フックを持つノードは不透明なその他の出力。中の強調は委譲されたときのために優先記号で計画する（検証の対象外）。
     * ただし emphasis / strong のフックは開き・閉じを組み込みに委譲する前提で、フックのない強調と同じに計画する
     * （委譲しない出力は保証の対象外。数えるだけのフックで出力が変わらない）
     */
    if ((hooked && !is_emphasis(node)) || (st->shadow > 0))
    {
        /*
         * 強調のスコープの種別（R-M4）は、link と同じく自身のスコープで計画するので下りない。フックの出力全体の最初と
         * 最後は ASCII の句読点（利用者の義務）なので句読点の 1 文字とみなす
         */
        if (amark_md_emphasis_scope(ctx, node))
        {
            if (st->shadow == 0)
            {
                add_atom(st, AMARK_MD_CLASS_PUNCT, AMARK_MD_CLASS_PUNCT, false);
            }

            return AMARK_OK;
        }

        if (st->shadow == 0)
        {
            add_atom(st, AMARK_MD_CLASS_OTHER, AMARK_MD_CLASS_OTHER, false);
        }

        if (is_emphasis(node))
        {
            err = add_entry(st, node, &index);
            if ((err == AMARK_OK) && !content_empty(ctx, node))
            {
                ctx->emphasis_plan[index].symbol = preferred_symbol(ctx, node);
            }
        }

        if (!amark_node_kind_is_leaf(kind))
        {
            ++st->shadow;
            *descend = true;
        }

        return err;
    }

    if (is_emphasis(node))
    {
        *descend = true;
        return enter_emphasis(st, node);
    }

    if (amark_md_outputs_nothing(ctx, node))
    {
        return AMARK_OK;
    }

    switch (type)
    {
    case AMARK_NODE_TEXT:
        add_text(st, node);
        break;

    case AMARK_NODE_SOFT_BREAK:
        /* 1 行に収める範囲（11.12）の中では空白 1 個で、後は行頭でない */
        if (amark_md_softbreak_entity(ctx, node))
        {
            add_atom(st, AMARK_MD_CLASS_PUNCT, AMARK_MD_CLASS_PUNCT, false);
        }
        else
        {
            add_atom(st, AMARK_MD_CLASS_SPACE, AMARK_MD_CLASS_SPACE, !ctx->writer.single_line);
        }

        break;

    case AMARK_NODE_LINE_BREAK:
        /* 書かない末尾の並びは出力なし。`&#10;` は句読点、`\` と改行、空白 2 つと改行 */
        if (amark_md_line_break_trailing(ctx, node))
        {
            break;
        }

        ctx->emphasis_plan_limit = st->next_entry;
        form = amark_md_line_break_form(ctx, node);
        ctx->emphasis_plan_limit = SIZE_MAX;
        if (ctx->writer.single_line && (form != AMARK_MD_LINE_BREAK_FORM_ENTITY))
        {
            /* 1 行に収める範囲（11.12）の中では `&#10;` 以外の形式は空白 1 個で、後は行頭でない */
            add_atom(st, AMARK_MD_CLASS_SPACE, AMARK_MD_CLASS_SPACE, false);
            break;
        }

        switch (form)
        {
        case AMARK_MD_LINE_BREAK_FORM_ENTITY:
            add_atom(st, AMARK_MD_CLASS_PUNCT, AMARK_MD_CLASS_PUNCT, false);
            break;

        case AMARK_MD_LINE_BREAK_FORM_BACKSLASH:
            add_atom(st, AMARK_MD_CLASS_PUNCT, AMARK_MD_CLASS_SPACE, true);
            break;

        default:
            add_atom(st, AMARK_MD_CLASS_SPACE, AMARK_MD_CLASS_SPACE, true);
            break;
        }

        break;

    case AMARK_NODE_CODE:
        add_atom(st, AMARK_MD_CLASS_PUNCT, AMARK_MD_CLASS_PUNCT, false);
        break;

    case AMARK_NODE_HTML_INLINE:
        add_html(st, node);
        break;

    default:
        /* フックのない拡張インラインは自身の記法を出さず子へ下りる */
        *descend = amark_md_transparent_inline(ctx, node);
        break;
    }

    return AMARK_OK;
}

/* 下りたノードの EXIT を要約する（強調の閉じ、生 HTML の閉じタグ、フックを持つノードの深さ） */
static amark_error_t plan_leave(md_plan_state_t *st, const amark_node_t *node)
{
    amark_markdown_context_t *ctx = st->ctx;

    if (st->shadow > 0)
    {
        --st->shadow;
        return AMARK_OK;
    }

    if (!is_emphasis(node))
    {
        return AMARK_OK;
    }

    if ((st->open_top != MD_NONE) && (ctx->emphasis_plan[ctx->emphasis_tokens[st->open_top].entry].node == node))
    {
        return add_token(st, ctx->emphasis_tokens[st->open_top].entry, false);
    }

    /* 開きのトークンがない強調は空か生 HTML */
    if (!st->image && !content_empty(ctx, node))
    {
        add_atom(st, AMARK_MD_CLASS_PUNCT, AMARK_MD_CLASS_PUNCT, false);
    }

    return AMARK_OK;
}

/* node がスコープの内容の最上位か（番兵のスコープでは起点そのもの） */
static bool plan_top(const md_plan_state_t *st, const amark_node_t *node)
{
    return (st->scope == NULL) ? (node == st->ctx->root) : (amark_node_get_parent(node) == st->scope);
}

/*
 * スコープの内容を文書順に反復でたどり、トークンの列と隙間を作る（入れ子の link / image とブロックの中へは
 * 入らない）。最後の隙間は番兵のトークンに置く
 */
static amark_error_t plan_build(md_plan_state_t *st)
{
    amark_markdown_context_t *ctx = st->ctx;
    const amark_node_t *node = (st->scope == NULL) ? ctx->root : amark_node_get_first_child(st->scope);
    const amark_node_t *next;
    void *grown;
    bool descend;
    amark_error_t err;

    st->next_entry = st->base;
    st->token_count = 0;
    st->open_top = MD_NONE;
    st->shadow = 0;
    st->line_start = st->edge == AMARK_MD_CLASS_SPACE;
    gap_reset(&st->gap);
    ctx->break_run_next = NULL;

    err = grow_array(ctx->emphasis_tokens, &ctx->emphasis_token_cap, 1u, sizeof(amark_md_emphasis_token_t), &grown);
    ctx->emphasis_tokens = (amark_md_emphasis_token_t *)grown;
    if (err != AMARK_OK)
    {
        return err;
    }

    while (node != NULL)
    {
        err = plan_enter(st, node, &descend);
        if (err != AMARK_OK)
        {
            return err;
        }

        if (descend)
        {
            next = amark_node_get_first_child(node);
            if (next != NULL)
            {
                node = next;
                continue;
            }

            err = plan_leave(st, node);
            if (err != AMARK_OK)
            {
                return err;
            }
        }

        /* 次の兄弟へ。兄弟が尽きたら親の EXIT を要約して上る（スコープの最上位で終わる） */
        for (;;)
        {
            if (plan_top(st, node))
            {
                node = (st->scope == NULL) ? NULL : amark_node_get_next(node);
                break;
            }

            next = amark_node_get_next(node);
            if (next != NULL)
            {
                node = next;
                break;
            }

            node = amark_node_get_parent(node);
            err = plan_leave(st, node);
            if (err != AMARK_OK)
            {
                return err;
            }
        }
    }

    ctx->emphasis_tokens[st->token_count].gap = st->gap;
    return AMARK_OK;
}

/* ---- 事前計画: 記号と置換の選択（文書順） ---- */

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

/* 記号 c の開きが条件（開きになり、閉じにならないか同じ記号・同じ長さの開いている強調がない）を満たすか */
static bool open_valid(const md_open_input_t *in, char c, amark_md_class_t before, amark_md_class_t after)
{
    return can_open(c, before, after) &&
           (!can_close(c, before, after) || (in->open_counts[open_index(c, in->len)] == 0));
}

/*
 * (記号, なし) を記号の順に試し、次に記号ごとに A 側・B 側・両方の置換を試して、条件を満たす最初の組を探す。
 * keep_inner なら、内容の最初の文字が後で参照（句読点）に書き換えられても条件が成り立つことも求める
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
            rep = AMARK_MD_REPLACE_NONE;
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

/* 決めたトークン t の条件が、直後の文字が参照（句読点）に書き換えられても成り立つか */
static bool keeps_after_replace(const amark_md_emphasis_token_t *t)
{
    if (!t->open)
    {
        return can_close(t->symbol, t->before, AMARK_MD_CLASS_PUNCT);
    }

    return can_open(t->symbol, t->before, AMARK_MD_CLASS_PUNCT) &&
           (!can_close(t->symbol, t->before, AMARK_MD_CLASS_PUNCT) || t->free_open);
}

/* トークン i の前後の文字の分類と置換可能性 */
static void token_sides(const md_plan_state_t *st, size_t i, amark_md_class_t *before, bool *b_ok,
                        amark_md_class_t *after, bool *a_ok)
{
    const amark_md_emphasis_token_t *tokens = st->ctx->emphasis_tokens;
    const amark_md_gap_t *g = &tokens[i].gap;
    const amark_md_gap_t *h = &tokens[i + 1u].gap;

    if (!g->empty)
    {
        *before = g->last;
        /* 1 文字の隙間の置換は直前のトークンの直後の文字も変えるため、その条件が保たれるときだけ */
        *b_ok = g->last_ok && (!g->single || (i == 0) || keeps_after_replace(&tokens[i - 1u]));
    }
    else
    {
        *before = (i == 0) ? st->edge : AMARK_MD_CLASS_PUNCT;
        *b_ok = false;
    }

    if (!h->empty)
    {
        *after = h->first;
        *a_ok = h->first_ok;
    }
    else
    {
        *after = ((i + 1u) < st->token_count) ? AMARK_MD_CLASS_PUNCT : st->edge;
        *a_ok = false;
    }
}

/* トークン i の置換を隙間に反映する（置き換えた文字は句読点になり、再び置き換えない） */
static void apply_to_gaps(md_plan_state_t *st, size_t i, unsigned replace)
{
    amark_md_gap_t *g = &st->ctx->emphasis_tokens[i].gap;
    amark_md_gap_t *h = &st->ctx->emphasis_tokens[i + 1u].gap;

    if ((replace & AMARK_MD_REPLACE_A) != 0)
    {
        h->first = AMARK_MD_CLASS_PUNCT;
        h->first_ok = false;
        if (h->single)
        {
            h->last = AMARK_MD_CLASS_PUNCT;
            h->last_ok = false;
        }
    }

    if ((replace & AMARK_MD_REPLACE_B) != 0)
    {
        g->last = AMARK_MD_CLASS_PUNCT;
        g->last_ok = false;
        if (g->single)
        {
            g->first = AMARK_MD_CLASS_PUNCT;
            g->first_ok = false;
        }
    }
}

/*
 * 開きのトークン i の記号と置換を選ぶ（6.1〜6.4）:
 * 1. 除外する記号: 間に出力のない直前のトークンの記号と、自分の閉じの直後に間なく続く外側の閉じの記号（6.2）
 * 2. 候補の記号の順: 優先記号、もう一方。除外されたものを除き、両方除かれたら優先記号だけ
 * 3. 記号を先に、置換（なし → A → B → 両方）を後に試し、開きになり閉じにならないか同じ記号・同じ長さの開いている
 *    強調がない最初の組。内容が 1 文字で直後に開きが続く（その文字が後で外側の置換を受けうる）なら、置換後も成り立つ
 *    組を先に探す。どれもなければ最初の候補で置換なし
 */
static void decide_open(md_plan_state_t *st, size_t i, uint32_t *open_counts)
{
    amark_md_emphasis_token_t *tokens = st->ctx->emphasis_tokens;
    amark_md_emphasis_token_t *t = &tokens[i];
    amark_md_emphasis_plan_t *entry = &st->ctx->emphasis_plan[t->entry];
    char preferred = preferred_symbol(st->ctx, entry->node);
    char other = (preferred == '*') ? '_' : '*';
    size_t close = t->partner;
    const amark_md_gap_t *h = &tokens[i + 1u].gap;
    unsigned excluded = 0;
    char symbols[2];
    size_t chosen = 0;
    unsigned chosen_replace = AMARK_MD_REPLACE_NONE;
    md_open_input_t in;
    amark_md_class_t b2;
    amark_md_class_t a2;

    token_sides(st, i, &in.before, &in.b_ok, &in.after, &in.a_ok);

    if ((i > 0) && t->gap.empty)
    {
        excluded |= exclude_bit(tokens[i - 1u].symbol);
    }

    if (((close + 1u) < st->token_count) && tokens[close + 1u].gap.empty && !tokens[close + 1u].open)
    {
        excluded |= exclude_bit(st->ctx->emphasis_plan[tokens[close + 1u].entry].symbol);
    }

    in.symbol_count = 0;
    if ((excluded & exclude_bit(preferred)) == 0)
    {
        symbols[in.symbol_count++] = preferred;
    }

    if ((excluded & exclude_bit(other)) == 0)
    {
        symbols[in.symbol_count++] = other;
    }

    if (in.symbol_count == 0)
    {
        symbols[in.symbol_count++] = preferred;
    }

    in.symbols = symbols;
    in.len = t->len;
    in.open_counts = open_counts;

    if (!(!h->empty && h->single && ((i + 1u) < st->token_count) && tokens[i + 1u].open &&
          search_open(&in, true, &chosen, &chosen_replace)) &&
        !search_open(&in, false, &chosen, &chosen_replace))
    {
        chosen = 0;
        chosen_replace = AMARK_MD_REPLACE_NONE;
    }

    b2 = in.before;
    a2 = in.after;
    (void)apply_replace(chosen_replace, in.a_ok, in.b_ok, &b2, &a2);
    t->symbol = symbols[chosen];
    t->before = b2;
    t->free_open = open_counts[open_index(t->symbol, t->len)] == 0;
    ++open_counts[open_index(t->symbol, t->len)];
    entry->symbol = t->symbol;
    entry->open_replace = (unsigned char)chosen_replace;
    apply_to_gaps(st, i, chosen_replace);
}

/* 閉じのトークン i: 開きの記号のまま、置換の順（なし → A → B → 両方）で閉じになる最初を採り、なければ置換なし */
static void decide_close(md_plan_state_t *st, size_t i, uint32_t *open_counts)
{
    amark_md_emphasis_token_t *t = &st->ctx->emphasis_tokens[i];
    amark_md_emphasis_plan_t *entry = &st->ctx->emphasis_plan[t->entry];
    unsigned replace;
    unsigned chosen_replace = AMARK_MD_REPLACE_NONE;
    bool a_ok;
    bool b_ok;
    amark_md_class_t before;
    amark_md_class_t after;
    amark_md_class_t b2;
    amark_md_class_t a2;

    t->symbol = entry->symbol;
    token_sides(st, i, &before, &b_ok, &after, &a_ok);
    for (replace = AMARK_MD_REPLACE_NONE; replace <= AMARK_MD_REPLACE_BOTH; ++replace)
    {
        b2 = before;
        a2 = after;
        if (apply_replace(replace, a_ok, b_ok, &b2, &a2) && can_close(t->symbol, b2, a2))
        {
            chosen_replace = replace;
            break;
        }
    }

    b2 = before;
    a2 = after;
    (void)apply_replace(chosen_replace, a_ok, b_ok, &b2, &a2);
    t->before = b2;
    --open_counts[open_index(t->symbol, t->len)];
    entry->close_replace = (unsigned char)chosen_replace;
    apply_to_gaps(st, i, chosen_replace);
}

static void plan_decide(md_plan_state_t *st)
{
    uint32_t open_counts[4] = {0, 0, 0, 0};
    size_t i;

    /*
     * 強調のスコープの種別（R-M4）の内容は外側と同じ区切りのスタックで解析されるので、外側で開いている記号は両方の
     * 長さで開いているものとして数える（閉じにもなる開きはその記号を避ける）
     */
    for (i = 0; i < 2u; ++i)
    {
        if ((st->outer_open & exclude_bit((i == 0) ? '*' : '_')) != 0)
        {
            open_counts[open_index((i == 0) ? '*' : '_', 1u)] = 1u;
            open_counts[open_index((i == 0) ? '*' : '_', 2u)] = 1u;
        }
    }

    for (i = 0; i < st->token_count; ++i)
    {
        if (st->ctx->emphasis_tokens[i].open)
        {
            decide_open(st, i, open_counts);
        }
        else
        {
            decide_close(st, i, open_counts);
        }
    }
}

/* ---- 模擬: CommonMark 0.31.2 の process emphasis（parser-core の照合と同じ手順） ---- */

/* 計画の要素を生 HTML にする（次の回は区切りを書かない） */
static void mark_raw(md_plan_state_t *st, size_t token)
{
    amark_md_emphasis_plan_t *entry = &st->ctx->emphasis_plan[st->ctx->emphasis_tokens[token].entry];

    entry->raw = true;
    entry->symbol = 0;
    entry->open_replace = AMARK_MD_REPLACE_NONE;
    entry->close_replace = AMARK_MD_REPLACE_NONE;
}

/*
 * 間に出力のない同じ記号のトークンを 1 つの区切りの並びにまとめ、並びの両端の文字から開き・閉じの可否を決める。
 * 並びの最初のトークンが並びの状態を持ち、並びはスタックの順に run_prev / run_next でつなぐ。最初の並びを返す
 */
static size_t simulate_runs(md_plan_state_t *st)
{
    amark_md_emphasis_token_t *tokens = st->ctx->emphasis_tokens;
    size_t first = MD_NONE;
    size_t previous = MD_NONE;
    size_t r = 0;
    size_t t;
    size_t last;
    size_t total;
    amark_md_class_t before;
    amark_md_class_t after;
    amark_md_emphasis_token_t *run;

    while (r < st->token_count)
    {
        last = r;
        while (((last + 1u) < st->token_count) && tokens[last + 1u].gap.empty &&
               (tokens[last + 1u].symbol == tokens[r].symbol))
        {
            ++last;
        }

        if (!tokens[r].gap.empty)
        {
            before = tokens[r].gap.last;
        }
        else
        {
            before = (r == 0) ? st->edge : AMARK_MD_CLASS_PUNCT;
        }

        if (!tokens[last + 1u].gap.empty)
        {
            after = tokens[last + 1u].gap.first;
        }
        else
        {
            after = ((last + 1u) < st->token_count) ? AMARK_MD_CLASS_PUNCT : st->edge;
        }

        total = 0;
        for (t = r; t <= last; ++t)
        {
            tokens[t].offset = total;
            total += tokens[t].len;
        }

        run = &tokens[r];
        run->run_last = last;
        run->run_total = total;
        run->run_lo = 0;
        run->run_hi = 0;
        run->left_token = r;
        run->right_token = last;
        run->can_open = can_open(run->symbol, before, after);
        run->can_close = can_close(run->symbol, before, after);
        run->active = true;
        run->run_prev = previous;
        run->run_next = MD_NONE;
        if (previous != MD_NONE)
        {
            tokens[previous].run_next = r;
        }
        else
        {
            first = r;
        }

        previous = r;
        r = last + 1u;
    }

    return first;
}

/* 並び r をスタックから除く（残った文字は text になる） */
static void remove_run(amark_md_emphasis_token_t *tokens, size_t r)
{
    amark_md_emphasis_token_t *run = &tokens[r];

    if (run->run_prev != MD_NONE)
    {
        tokens[run->run_prev].run_next = run->run_next;
    }

    if (run->run_next != MD_NONE)
    {
        tokens[run->run_next].run_prev = run->run_prev;
    }

    run->active = false;
}

/*
 * 開きの並び o の右端から used 個、閉じの並び c の左端から used 個を使う。使った文字がちょうど 1 つの強調の開きと
 * 閉じのトークン全体（長さ used）なら、そのトークンを対になったとして真を返す。そうでなければ使った文字にかかる
 * トークンは対にならないまま残り、模擬の終わりに生 HTML の印が付く
 */
static bool consume(md_plan_state_t *st, size_t o, size_t c, size_t used)
{
    amark_md_emphasis_token_t *tokens = st->ctx->emphasis_tokens;
    amark_md_emphasis_token_t *opener = &tokens[o];
    amark_md_emphasis_token_t *closer = &tokens[c];
    size_t ot = opener->right_token;
    size_t ct = closer->left_token;
    bool exact;

    exact = tokens[ot].open && !tokens[ct].open && (tokens[ot].partner == ct) && (tokens[ot].len == used) &&
            ((tokens[ot].offset + used) == (opener->run_total - opener->run_hi)) &&
            (tokens[ot].offset >= opener->run_lo) && (tokens[ct].offset == closer->run_lo) &&
            ((tokens[ct].offset + used) <= (closer->run_total - closer->run_hi));

    opener->run_hi += used;
    closer->run_lo += used;
    if (exact)
    {
        tokens[ot].consumed = true;
        tokens[ct].consumed = true;
    }

    /* 次に使うトークンへ進める（使い切ったトークンを越える） */
    while ((opener->right_token > o) && (tokens[opener->right_token].offset >= (opener->run_total - opener->run_hi)))
    {
        --opener->right_token;
    }

    while ((closer->left_token < closer->run_last) &&
           ((tokens[closer->left_token].offset + tokens[closer->left_token].len) <= closer->run_lo))
    {
        ++closer->left_token;
    }

    return exact;
}

/*
 * トークンの列に強調の処理を模擬する。閉じになる並びごとに、同じ記号の開きを直前から (記号, 開きにもなるか,
 * 積んだ長さ mod 3) ごとの下限まで探し、長さの和の規則（3 の倍数）に当たらない最初の開きと 2 個（両方に 2 個以上
 * 残るとき）または 1 個で対にし、間の並びを除く。見つからなければ下限をその閉じにし、開きにならない閉じは除く。
 * すべての強調の開きと閉じが自分の対と過不足なく対になれば真。偽なら、対にならなかったトークン（他と対になった、
 * 間の並びとして除かれた、文字のまま残った）の強調を生 HTML にしてある
 */
static bool plan_simulate(md_plan_state_t *st)
{
    amark_md_emphasis_token_t *tokens = st->ctx->emphasis_tokens;
    size_t bottom[2][6];
    size_t closer = simulate_runs(st);
    size_t opener;
    size_t next;
    size_t used;
    size_t i;
    size_t k;
    unsigned cls;
    bool ok = true;

    for (k = 0; k < 6u; ++k)
    {
        bottom[0][k] = 0;
        bottom[1][k] = 0;
    }

    while (closer != MD_NONE)
    {
        amark_md_emphasis_token_t *c = &tokens[closer];
        size_t group = (c->symbol == '_') ? 1u : 0u;

        if (!c->can_close)
        {
            closer = c->run_next;
            continue;
        }

        cls = (c->can_open ? 3u : 0u) + (unsigned)(c->run_total % 3u);
        used = 0;
        for (opener = c->run_prev; (opener != MD_NONE) && (opener >= bottom[group][cls]);
             opener = tokens[opener].run_prev)
        {
            const amark_md_emphasis_token_t *o = &tokens[opener];

            if ((o->symbol != c->symbol) || !o->can_open)
            {
                continue;
            }

            if ((c->can_open || o->can_close) && (((o->run_total + c->run_total) % 3u) == 0) &&
                ((c->run_total % 3u) != 0))
            {
                continue;
            }

            used = (((o->run_total - o->run_lo - o->run_hi) >= 2u) && ((c->run_total - c->run_lo - c->run_hi) >= 2u))
                       ? 2u
                       : 1u;
            break;
        }

        if ((used == 0) && ((st->outer_open & exclude_bit(c->symbol)) != 0))
        {
            /*
             * 強調のスコープの種別（R-M4）: 内側に開きのない閉じは、外側で開いている同じ記号の強調と対になりうるので、
             * 並びの強調を生 HTML にする（長さの和の規則で対にならない場合も控えめに一致しないとみなす）
             */
            for (i = closer; i <= c->run_last; ++i)
            {
                mark_raw(st, i);
            }

            ok = false;
        }

        if (used == 0)
        {
            bottom[group][cls] = closer;
            next = c->run_next;
            if (!c->can_open)
            {
                remove_run(tokens, closer);
            }

            closer = next;
            continue;
        }

        if (!consume(st, opener, closer, used))
        {
            ok = false;
        }

        /* 間の並びを除く（残った文字は text になる） */
        for (next = c->run_prev; next != opener; next = tokens[next].run_prev)
        {
            remove_run(tokens, next);
        }

        if (tokens[opener].run_lo + tokens[opener].run_hi == tokens[opener].run_total)
        {
            remove_run(tokens, opener);
        }

        if (c->run_lo + c->run_hi == c->run_total)
        {
            next = c->run_next;
            remove_run(tokens, closer);
            closer = next;
        }
    }

    /* 対にならなかった区切りは文字のまま残り、木の強調にならない */
    for (i = 0; i < st->token_count; ++i)
    {
        if (!tokens[i].consumed)
        {
            mark_raw(st, i);
            ok = false;
        }
    }

    return ok;
}

/* ---- 入口 ---- */

amark_error_t amark_md_emphasis_prepare(amark_markdown_context_t *ctx)
{
    amark_md_frame_t *frame = &ctx->frames[ctx->frame_count - 1u];
    const amark_node_t *saved_break_next = ctx->break_run_next;
    bool saved_break_trailing = ctx->break_run_trailing;
    md_plan_state_t st;
    amark_node_type_t type;
    size_t round;
    size_t i;
    amark_error_t err = AMARK_OK;

    st.ctx = ctx;
    st.scope = frame->node;
    st.edge = AMARK_MD_CLASS_SPACE;
    st.image = false;
    st.outer_open = 0;
    if (frame->node != NULL)
    {
        type = amark_node_get_type(frame->node);
        if ((type == AMARK_NODE_LINK) || (type == AMARK_NODE_IMAGE) ||
            ((type == AMARK_NODE_EXTENSION) &&
             (amark_node_kind_get_category(amark_node_get_kind(frame->node)) != AMARK_NODE_CATEGORY_BLOCK)))
        {
            /* link / image の `[` `]` と、強調のスコープの種別のフックが内容の前後に書く句読点（R-M4） */
            st.edge = AMARK_MD_CLASS_PUNCT;
            st.image = frame->in_image;
            st.outer_open = (type == AMARK_NODE_EXTENSION) ? frame->open_symbols : 0u;
        }
    }

    st.base = ctx->emphasis_plan_count;
    frame->plan_begin = st.base;
    frame->plan_cursor = st.base;

    /*
     * 1 回目は全部を区切りで計画し、模擬で一致しない強調に印を付ける。2 回目は印の付いた強調を生 HTML として計画し
     * 直し、まだ一致しなければスコープ内の区切りの強調をすべて生 HTML にする（区切りがないので必ず一致する）
     */
    for (round = 0; round < 2u; ++round)
    {
        st.create = round == 0;
        err = plan_build(&st);
        if ((err != AMARK_OK) || (st.token_count == 0))
        {
            break;
        }

        plan_decide(&st);
        if (plan_simulate(&st))
        {
            break;
        }

        if (st.image)
        {
            /*
             * 画像の説明は代替テキストだけが HTML に残るため、一致しない強調があれば説明の強調をすべて内容だけで
             * 書き、先読みでも区切りの境界にしない（強調のない説明と同じ出力。計画し直す区切りはない）
             */
            frame->emphasis_flat = true;
            for (i = st.base; i < ctx->emphasis_plan_count; ++i)
            {
                ctx->emphasis_plan[i].raw = true;
                ctx->emphasis_plan[i].symbol = 0;
                ctx->emphasis_plan[i].open_replace = AMARK_MD_REPLACE_NONE;
                ctx->emphasis_plan[i].close_replace = AMARK_MD_REPLACE_NONE;
            }

            break;
        }

        if (round == 1u)
        {
            for (i = 0; i < st.token_count; ++i)
            {
                mark_raw(&st, i);
            }
        }
    }

    ctx->break_run_next = saved_break_next;
    ctx->break_run_trailing = saved_break_trailing;
    return err;
}

void amark_md_emphasis_bind(amark_markdown_context_t *ctx)
{
    amark_md_frame_t *frame = &ctx->frames[ctx->frame_count - 1u];
    amark_md_frame_t *scope = &ctx->frames[frame->scope];
    size_t i = scope->plan_cursor;

    frame->plan_index = SIZE_MAX;
    while ((i < ctx->emphasis_plan_count) && (ctx->emphasis_plan[i].node != frame->node))
    {
        ++i;
    }

    if (i < ctx->emphasis_plan_count)
    {
        frame->plan_index = i;
        scope->plan_cursor = i + 1u;

        /* 区切りで書く強調は、内側の強調のスコープの種別の計画のために開いている記号に加える（R-M4） */
        if (!ctx->emphasis_plan[i].raw)
        {
            frame->open_symbols |= exclude_bit(ctx->emphasis_plan[i].symbol);
        }
    }
}

/* 計画の要素 entry（なければ優先記号で置換なし）の開き（open）または閉じを書く */
static amark_error_t write_plan(amark_markdown_context_t *ctx, bool open)
{
    const amark_md_frame_t *frame = &ctx->frames[ctx->frame_count - 1u];
    const amark_md_emphasis_plan_t *entry =
        (frame->plan_index != SIZE_MAX) ? &ctx->emphasis_plan[frame->plan_index] : NULL;
    const amark_node_t *scope = ctx->frames[frame->scope].node;
    amark_md_writer_t *w = &ctx->writer;
    bool strong = emphasis_len(frame->node) == 2u;
    char symbol = (entry != NULL) ? entry->symbol : preferred_symbol(ctx, frame->node);
    unsigned replace = AMARK_MD_REPLACE_NONE;
    char run[2];
    amark_error_t err;

    if ((entry != NULL) && entry->raw)
    {
        /*
         * 生 HTML（`<`・`>` は句読点）。画像の説明の中（説明の中のリンク・画像も含む）では内容だけを書く
         * （代替テキストは同じ）
         */
        if ((scope != NULL) && ctx->frames[frame->scope].in_image)
        {
            return AMARK_OK;
        }

        if (open)
        {
            return strong ? amark_md_writer_content(w, "<strong>", 8) : amark_md_writer_content(w, "<em>", 4);
        }

        return strong ? amark_md_writer_content(w, "</strong>", 9) : amark_md_writer_content(w, "</em>", 5);
    }

    if ((symbol == 0) || ((entry == NULL) && content_empty(ctx, frame->node)))
    {
        /* 空の強調は区切りを書かない（近似規則） */
        return AMARK_OK;
    }

    if (entry != NULL)
    {
        replace = open ? entry->open_replace : entry->close_replace;
    }

    if ((replace & AMARK_MD_REPLACE_B) != 0)
    {
        err = amark_md_writer_replace_last_text_char(w);
        if (err != AMARK_OK)
        {
            return err;
        }
    }

    run[0] = symbol;
    run[1] = symbol;
    err = amark_md_writer_content(w, run, strong ? 2u : 1u);
    if ((err == AMARK_OK) && ((replace & AMARK_MD_REPLACE_A) != 0))
    {
        /* content は参照の予約を戻さないため、区切りを書いた後に立てる */
        w->entity_next_text_char = true;
    }

    return err;
}

amark_error_t amark_md_plan_open(amark_markdown_context_t *ctx)
{
    return write_plan(ctx, true);
}

amark_error_t amark_md_plan_close(amark_markdown_context_t *ctx)
{
    return write_plan(ctx, false);
}
