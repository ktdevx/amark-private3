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

void amark_md_block_separate(amark_markdown_context_t *ctx)
{
    const amark_node_t *node = ctx->walk->node;
    const amark_node_t *previous = amark_node_get_previous(node);

    /* 起点より前の兄弟との区切りは出さない。前の兄弟がなければ親の印の直後か出力の先頭 */
    if ((node == ctx->root) || (previous == NULL))
    {
        return;
    }

    /*
     * tight な項目の中で隣接する段落は改行だけでは 1 つの段落に結合するため空行で区切る（再パースで loose な
     * リストになる。近似規則、9.6）
     */
    if (in_tight_context(node) && !((amark_node_get_type(node) == AMARK_NODE_PARAGRAPH) &&
                                    (amark_node_get_type(previous) == AMARK_NODE_PARAGRAPH)))
    {
        amark_md_writer_separate(&ctx->writer, 1);
        return;
    }

    amark_md_writer_separate(&ctx->writer, 2);
}

/* 「改行だけの区切り」で前の兄弟が paragraph か（Setext の下線・区切り線が段落と結合する位置） */
static bool follows_paragraph_tightly(const amark_node_t *node)
{
    const amark_node_t *previous = amark_node_get_previous(node);

    return (previous != NULL) && (amark_node_get_type(previous) == AMARK_NODE_PARAGRAPH) && in_tight_context(node);
}

/* node の種別に登録されたフックがあるか */
static bool has_hook(const amark_markdown_context_t *ctx, const amark_node_t *node)
{
    return amark_node_walk_table_find(&ctx->renderer->hooks, amark_node_get_kind(node)) != NULL;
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
 * で前の兄弟が paragraph なら常に ATX。そうでなく、レベルが 1・2 で、改行以外の内容があり、内容が改行を含むか、
 * 設定が Setext で最初の出力が改行を含まない HTML inline でない（行頭の HTML が HTML block の開始になる）なら
 * Setext。それ以外は ATX（改行だけの内容の見出しは ATX で、soft break は `&#10;`、末尾の line break は書かない。
 * 近似規則、9.6）。内容が改行を含まず設定だけで Setext を選んだら *by_option を真にする（強調の区切りを数えずに
 * 最初の出力が生 HTML の強調なら ATX に替える。render_heading）
 */
static char heading_underline(const amark_markdown_context_t *ctx, const amark_node_t *heading, bool *by_option)
{
    int level = amark_node_get_heading_level(heading);
    bool has_break;
    bool has_content;
    bool html_first;

    *by_option = false;
    if ((level > 2) || follows_paragraph_tightly(heading))
    {
        return 0;
    }

    scan_heading(ctx, heading, &has_break, &has_content, &html_first);
    if (has_content &&
        (has_break || ((ctx->renderer->opts.heading_style == AMARK_MARKDOWN_HEADING_SETEXT) && !html_first)))
    {
        *by_option = !has_break;
        return (level == 1) ? '=' : '-';
    }

    return 0;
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
        return AMARK_OK;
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

    if (((c == '-') && (((same_line & AMARK_MD_BULLET_DASH) != 0u) || follows_paragraph_tightly(ctx->walk->node))) ||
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

/* HTML block（2.13）: 内容を変換せず生で書く。末尾の改行 1 つは書かない（後の区切りが行を終える） */
static amark_error_t render_html_block(amark_markdown_context_t *ctx)
{
    amark_slice_t literal = amark_node_get_literal(ctx->walk->node);

    if ((literal.len > 0) && (literal.data[literal.len - 1] == '\n'))
    {
        --literal.len;
    }

    return amark_md_writer_raw(&ctx->writer, literal.data, literal.len);
}

/* ブロック引用（2.14）: 印 `> ` を書き、継続行のプレフィックス `> ` を積む（EXIT で訪問関数が戻す） */
static amark_error_t render_block_quote(amark_markdown_context_t *ctx)
{
    amark_error_t err;

    err = amark_md_writer_marker(&ctx->writer, "> ", 2);
    if (err != AMARK_OK)
    {
        return err;
    }

    return amark_md_writer_push_prefix(&ctx->writer, amark_slice_from_cstr("> "));
}

/* 項目の継続行の字下げに使う空白（番号 9 桁、区切り文字、空白 1 つの幅まで） */
static const char item_indent[] = "           ";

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
 * 保留の区切りがなく印だけの行にいて（親の項目の印の直後）、mark が同じ行にあり、最初の項目が子を持たない
 * （記号だけで行が終わる）場合に、[設定の記号, '-', '*', '+'] から行にない最初の記号を選ぶ。行に 3 種類とも
 * あれば記号が混ざるため区切り線にならず、mark のままにする
 */
static char avoid_thematic_break(const amark_markdown_context_t *ctx, const amark_node_t *list, char mark)
{
    static const char bullets[] = {'-', '*', '+'};
    const amark_md_writer_t *w = &ctx->writer;
    const amark_node_t *first = amark_node_get_first_child(list);
    size_t i;

    if ((w->pending != 0) || (w->line != AMARK_MD_LINE_MARKERS) || ((w->line_bullets & bullet_bit(mark)) == 0u) ||
        (first == NULL) || (amark_node_get_first_child(first) != NULL))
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
 * リスト（ENTER）: 区切り、記号を決めてフレームに記録し（後の兄弟のリストの記号の選択に使う）、番号を
 * 開始番号から数え始める
 */
static void render_list(amark_markdown_context_t *ctx)
{
    amark_md_frame_t *frame = &ctx->frames[ctx->frame_count - 1];
    const amark_node_t *node = ctx->walk->node;

    amark_md_block_separate(ctx);

    frame->mark = list_mark(ctx, &ctx->frames[ctx->frame_count - 2], node);
    if (amark_node_get_list_type(node) == AMARK_NODE_LIST_BULLET)
    {
        frame->mark = avoid_thematic_break(ctx, node, frame->mark);
    }

    /* 項目の番号: last_child は最後に番号を付けた項目、next_number はその次の番号 */
    frame->next_number = amark_node_get_list_start(node);
    frame->last_child = NULL;
}

/* 番号 number の次の番号（9 桁の上限 AMARK_NODE_LIST_START_MAX を超えるなら開始番号 start、3.2） */
static uint32_t next_item_number(uint32_t number, uint32_t start)
{
    return (number >= AMARK_NODE_LIST_START_MAX) ? start : (number + 1);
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
 * 項目（ENTER、3.1〜3.3、3.8）: 区切り、印（箇条書きは `記号 + ' '`、番号付きは `番号 + 区切り文字 + ' '`）、
 * 継続行のプレフィックス（印と同じ幅の空白）。リストのフレームが組み込みで初期化されていない（リストを
 * フックが出力した、または項目が起点）なら記号を list_mark で（リストの親のフレームの記録、なければ木から）
 * 求めてリストのフレームに記録する（フックが出力したリストの記号も後の兄弟の選択に使われる）。最初の子は区切りを行わない
 * ため印の直後から書かれ、子のない項目は印だけ（末尾の空白は行末処理で除かれる）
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
        }
        else
        {
            mark = list_mark(ctx, ((lf != NULL) && (ctx->frame_count >= 3)) ? &ctx->frames[ctx->frame_count - 3] : NULL,
                             list);
            if (lf != NULL)
            {
                lf->mark = mark;
                lf->next_number = amark_node_get_list_start(list);
                lf->last_child = NULL;
            }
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

    err = amark_md_writer_marker(&ctx->writer, marker, len);
    if (err != AMARK_OK)
    {
        return err;
    }

    return amark_md_writer_push_prefix(&ctx->writer, amark_slice_make(item_indent, len));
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
        if (enter)
        {
            amark_md_block_separate(ctx);
            ctx->wrap_enabled = ctx->renderer->opts.wrap_width > 0;
        }
        else
        {
            ctx->wrap_enabled = false;
        }

        return AMARK_OK;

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
            return AMARK_OK;
        }

        amark_md_block_separate(ctx);
        return render_block_quote(ctx);

    case AMARK_NODE_LIST:
        if (enter)
        {
            render_list(ctx);
        }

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
