/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 標準インライン種別の組み込み出力（MarkdownInline）。出力は行の書き出し部（Writer）を通してだけ行う。
 */
#include "markdown/markdown_internal.h"

#include <amark/error.h>
#include <amark/node.h>
#include <amark/node_kind.h>
#include <amark/slice.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/*
 * node の後に文書順で最初に出力されるノードを返す。何も出力しないノード（空の text・code・HTML inline、空の強調）は
 * 飛ばし、フックのない拡張インラインは自身の記法を出さないため子へ下り（子がなければ飛ばし）、兄弟が尽きたら親が
 * フックのない拡張インラインなら 1 段上で続ける。見つからなければ NULL を返し、*block_end に、親がブロック（または
 * 起点に達した）で後が行末かを書く（偽なら link・強調などの閉じの記法が続く）
 */
static const amark_node_t *next_output(const amark_markdown_context_t *ctx, const amark_node_t *node, bool *block_end)
{
    const amark_node_t *next;
    const amark_node_t *parent;

    *block_end = false;
    for (;;)
    {
        if (node == ctx->root)
        {
            *block_end = true;
            return NULL;
        }

        next = amark_node_get_next(node);
        if (next == NULL)
        {
            parent = amark_node_get_parent(node);
            if ((parent == NULL) ||
                (amark_node_kind_get_category(amark_node_get_kind(parent)) == AMARK_NODE_CATEGORY_BLOCK))
            {
                *block_end = true;
                return NULL;
            }

            if (!amark_md_transparent_inline(ctx, parent))
            {
                return NULL;
            }

            node = parent;
            continue;
        }

        /* フックのない拡張インラインは自身の記法を出さないため、最初の子の連鎖を下りる */
        while (amark_md_transparent_inline(ctx, next) && (amark_node_get_first_child(next) != NULL))
        {
            next = amark_node_get_first_child(next);
        }

        if (amark_md_transparent_inline(ctx, next) || amark_md_outputs_nothing(ctx, next))
        {
            /* 何も出力しないノード（子のない拡張インライン、空の text など）はその後ろから判定を続ける */
            node = next;
            continue;
        }

        return next;
    }
}

/*
 * text の後に続く出力の判定（エスケープの flags。強調の事前計画も 1 文字の text
 * の分類に使う）。次に出力されるノード（next_output）がなく親がブロック（または
 * 起点に達した）なら行末。見つかったノードが行末処理で書く soft break / line break なら行末（`&#10;` で書くものは
 * 行末でないが、参照を続けられない `&` で始まる）、link なら link が続く。フックのない text は最初のバイトが
 * ASCII 英数字・`#` でなければ参照を続けられない（text の中の `&` の判定と同じ）。フックの出力は分からないため、
 * それ以外は末尾の `&` を前置する（安全側）
 */
unsigned amark_md_text_flags(const amark_markdown_context_t *ctx, const amark_node_t *node)
{
    const amark_node_t *next;
    amark_node_type_t type;
    amark_slice_t literal;
    unsigned char first;
    unsigned flags;
    bool digit;
    bool alpha;
    bool block_end;

    next = next_output(ctx, node, &block_end);
    if (next == NULL)
    {
        return block_end ? AMARK_MD_ESCAPE_LINE_END : 0u;
    }

    type = amark_node_get_type(next);
    if (type == AMARK_NODE_SOFT_BREAK)
    {
        return amark_md_softbreak_entity(ctx, next) ? AMARK_MD_ESCAPE_AMP_PLAIN : AMARK_MD_ESCAPE_LINE_END;
    }

    if (type == AMARK_NODE_LINE_BREAK)
    {
        /* 末尾で書かない line break の前も行末 */
        return (amark_md_line_break_form(ctx, next) == AMARK_MD_LINE_BREAK_FORM_ENTITY) ? AMARK_MD_ESCAPE_AMP_PLAIN
                                                                                        : AMARK_MD_ESCAPE_LINE_END;
    }

    if (((type == AMARK_NODE_TEXT) &&
         (amark_node_walk_table_find(&ctx->renderer->hooks, amark_node_get_kind(next)) == NULL)) ||
        amark_md_literal_as_text(ctx, next))
    {
        /* next_output は空の text を飛ばすため、literal は 1 バイト以上 */
        literal = amark_node_get_literal(next);
        first = (unsigned char)literal.data[0];
        digit = (first >= '0') && (first <= '9');
        alpha = ((first >= 'A') && (first <= 'Z')) || ((first >= 'a') && (first <= 'z'));

        /*
         * 隣接する text が 1 つにつながった木と同じ判定にする: 末尾の `_` は次が英数字なら単語内、末尾の空白は次が
         * 行頭で意味を持たない文字なら折り返し候補、末尾の `!` は次が `[` なら前置する
         */
        flags = (digit || alpha || (first == '#')) ? 0u : AMARK_MD_ESCAPE_AMP_PLAIN;
        flags |= (digit || alpha) ? AMARK_MD_ESCAPE_BEFORE_ALNUM : 0u;
        flags |= (first == '[') ? AMARK_MD_ESCAPE_BEFORE_LINK : 0u;
        if ((first != ' ') && (first != '\t') && !digit && (strchr("-+=#>~", (int)first) == NULL))
        {
            flags |= AMARK_MD_ESCAPE_BEFORE_WORD;
        }

        return flags;
    }

    return (type == AMARK_NODE_LINK) ? AMARK_MD_ESCAPE_BEFORE_LINK : 0u;
}

/*
 * soft break の前に出力されるのが、空白・タブで終わる text か。その text は後が行末として最後の空白を参照で書くため、
 * soft break を空白にすると再パースで空白が生の文字になり、再描画の出力が変わる（9.3）。何も出力しないノードは飛ばし、
 * フックのない拡張インラインは最後の子へ下り、兄弟が尽きたら親がフックのない拡張インラインなら 1 段上で続ける
 */
static bool previous_text_ends_blank(const amark_markdown_context_t *ctx, const amark_node_t *node)
{
    const amark_node_t *prev;
    const amark_node_t *parent;
    amark_slice_t literal;
    unsigned char c;

    for (;;)
    {
        if (node == ctx->root)
        {
            return false;
        }

        prev = amark_node_get_previous(node);
        if (prev == NULL)
        {
            parent = amark_node_get_parent(node);
            if ((parent == NULL) || !amark_md_transparent_inline(ctx, parent))
            {
                return false;
            }

            node = parent;
            continue;
        }

        while (amark_md_transparent_inline(ctx, prev) && (amark_node_get_last_child(prev) != NULL))
        {
            prev = amark_node_get_last_child(prev);
        }

        if (amark_md_transparent_inline(ctx, prev) || amark_md_outputs_nothing(ctx, prev))
        {
            node = prev;
            continue;
        }

        if (((amark_node_get_type(prev) != AMARK_NODE_TEXT) ||
             (amark_node_walk_table_find(&ctx->renderer->hooks, amark_node_get_kind(prev)) != NULL)) &&
            !amark_md_literal_as_text(ctx, prev))
        {
            return false;
        }

        literal = amark_node_get_literal(prev);
        c = (unsigned char)literal.data[literal.len - 1];
        return (c == ' ') || (c == '\t');
    }
}

/*
 * frames[index] を含む最も内側の強調のスコープ（block / link / image のフレーム）が link か、祖先に link を持つ
 * link / image なら真。祖先に link がありオートリンクの構文を満たす link は、オートリンクの使用が無効でも
 * オートリンクの形で書く（`[…](…)` で書くとリンクの中のリンクになり外側が壊れる。7.2、9.1）。スコープの連なりを
 * 上らず、組み込みの link / image が ENTER で記録した in_link を使うため定数時間
 */
static bool in_link_scope(const amark_markdown_context_t *ctx, size_t index)
{
    const amark_md_frame_t *scope = &ctx->frames[ctx->frames[index].scope];

    return ((scope->node != NULL) && (amark_node_get_type(scope->node) == AMARK_NODE_LINK)) || scope->in_link;
}

/*
 * text の最初の文字 c が行頭で安全か: `- + = # > ~`・数字・空白・タブでなく、レンダラに登録したテキストのエスケープの
 * 対象の文字でもない。登録のエスケープは行の内容の先頭になりうるか（折り返し候補の直後を含む）で判定を変えうるが、
 * 折り返し候補にした soft break は再パースで text の中の空白になり、その空白は直前の出力によって折り返し候補に
 * ならない（code や link の開きの直後など）。そのため、対象の文字の前の soft break を折り返し候補にすると、2 回目の
 * 出力でエスケープの判定が変わりうる（冪等性、9.3）。改行のまま書けば、再パースした木でも soft break のままになる
 */
static bool line_start_char_safe(const amark_markdown_context_t *ctx, unsigned char c)
{
    if ((c == ' ') || (c == '\t') || ((c >= '0') && (c <= '9')) || (strchr("-+=#>~", (int)c) != NULL))
    {
        return false;
    }

    return (c >= 0x80u) || ((ctx->renderer->escaper_chars[c >> 6] & (((uint64_t)1u) << (c & 63u))) == 0);
}

/*
 * soft break の次の出力が行頭で安全か（8.3、8.4）: 次に出力されるノードが text で最初の文字が行頭で安全
 * （line_start_char_safe。行の内容の途中で書いたエスケープのまま行頭に来ても、ブロックの構文を始めず、行頭の空白
 * として除かれず、登録のエスケープの判定を変えない）、または emphasis / strong / code / オートリンクの形でない
 * link / image。それ以外（HTML inline、オートリンク、soft break・line break、フックを持つ種別、閉じの記法、
 * ブロックの端）は安全でない
 */
static bool next_line_start_safe(const amark_markdown_context_t *ctx, const amark_node_t *node)
{
    const amark_node_t *next;
    amark_slice_t literal;
    amark_slice_t inner;
    unsigned char c;
    bool block_end;

    next = next_output(ctx, node, &block_end);
    if ((next == NULL) || (amark_node_walk_table_find(&ctx->renderer->hooks, amark_node_get_kind(next)) != NULL))
    {
        return false;
    }

    if (amark_md_literal_as_text(ctx, next))
    {
        /* text として書く code・HTML inline は text と同じく最初の文字で判定する（literal は 1 バイト以上） */
        literal = amark_node_get_literal(next);
        c = (unsigned char)literal.data[0];
        return line_start_char_safe(ctx, c);
    }

    switch (amark_node_get_type(next))
    {
    case AMARK_NODE_TEXT:
        /* 何も出力しない空の text は next_output が飛ばすため、literal は 1 文字以上 */
        literal = amark_node_get_literal(next);
        c = (unsigned char)literal.data[0];
        return line_start_char_safe(ctx, c);

    case AMARK_NODE_EMPHASIS:
    case AMARK_NODE_STRONG:
    case AMARK_NODE_CODE:
    case AMARK_NODE_IMAGE:
        return true;

    case AMARK_NODE_LINK:
        /* next は soft break と同じスコープの中にある（スコープの端を越えない） */
        return !amark_md_autolink_form(
            next, ctx->renderer->opts.use_autolinks || in_link_scope(ctx, ctx->frame_count - 1u), &inner);

    default:
        return false;
    }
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
 * コードスパン（4.5、4.6）: 内容に現れない最短のバッククォートの並び、必要なら両側に空白 1 つ、内容、同じ並び。
 * 内容はエスケープせず（5.11）、改行は空白として書く（パーサの正規化と同じ）。空の内容は表現できないため何も
 * 書かない（近似規則、9.6）
 */
static amark_error_t render_code(amark_md_writer_t *w, amark_slice_t literal)
{
    bool pad = false;
    size_t ticks = amark_md_code_ticks(literal, &pad);
    size_t start = 0;
    size_t i;
    amark_error_t err;

    if (literal.len == 0)
    {
        return AMARK_OK;
    }

    err = write_repeated(w, '`', ticks);
    if ((err == AMARK_OK) && pad)
    {
        err = amark_md_writer_content(w, " ", 1);
    }

    for (i = 0; (err == AMARK_OK) && (i <= literal.len); ++i)
    {
        if ((i < literal.len) && (literal.data[i] != '\n'))
        {
            continue;
        }

        err = amark_md_writer_content(w, literal.data + start, i - start);
        if ((err == AMARK_OK) && (i < literal.len))
        {
            err = amark_md_writer_content(w, " ", 1);
        }

        start = i + 1;
    }

    if ((err == AMARK_OK) && pad)
    {
        err = amark_md_writer_content(w, " ", 1);
    }

    if (err == AMARK_OK)
    {
        err = write_repeated(w, '`', ticks);
    }

    return err;
}

/*
 * line break（4.3、4.4）: 設定の形式の記法（`\` または空白 2 つ）と行末処理。近似規則（9.6）: 段落・見出しの
 * 末尾では書かず、ATX 見出しの中と強調の最後の子では `&#10;`、空白 2 つでは空行・開けない区切りになる位置では
 * バックスラッシュの形式（amark_md_line_break_form）
 */
static amark_error_t render_line_break(amark_markdown_context_t *ctx, const amark_node_t *node)
{
    amark_md_line_break_form_t form;
    amark_error_t err;

    if (amark_md_line_break_trailing(ctx, node))
    {
        return AMARK_OK;
    }

    form = amark_md_line_break_form(ctx, node);
    if (form == AMARK_MD_LINE_BREAK_FORM_ENTITY)
    {
        return amark_md_writer_entity(&ctx->writer, 0x0Au);
    }

    /* 1 行に収める範囲の中では `\` と改行・空白 2 つと改行の代わりに空白 1 個（11.12。強調の計画も空白として数える） */
    if (ctx->writer.single_line)
    {
        return amark_md_writer_content(&ctx->writer, " ", 1);
    }

    if (form == AMARK_MD_LINE_BREAK_FORM_SPACES)
    {
        err = amark_md_writer_content(&ctx->writer, "  ", 2);
    }
    else
    {
        err = amark_md_writer_content(&ctx->writer, "\\", 1);
    }

    if (err != AMARK_OK)
    {
        return err;
    }

    return amark_md_writer_newline(&ctx->writer);
}

/*
 * link / image（4.8〜4.10）。ENTER: オートリンクの形の link なら `<` 内容 `>` を書いて子の省略を要求し、
 * そうでなければ `[`（image は `![`）。EXIT: オートリンクの形なら何もせず、そうでなければ `](`、リンク先、
 * title が空でなければ空白と title、`)`。強調のスコープのフレームはフレームを積むときに用意される
 */
static amark_error_t render_link(amark_markdown_context_t *ctx, const amark_node_t *node, bool image)
{
    amark_md_writer_t *w = &ctx->writer;
    amark_md_frame_t *frame = &ctx->frames[ctx->frame_count - 1];
    amark_slice_t inner = amark_slice_make(NULL, 0);
    amark_slice_t title;
    amark_error_t err;
    bool autolink;

    /* 自身のフレームは ENTER で積まれ EXIT の後に降ろされる。祖先に link があるかは ENTER で決めて EXIT でも使う */
    if (ctx->walk->event == AMARK_NODE_ITER_ENTER)
    {
        frame->in_link = in_link_scope(ctx, ctx->frame_count - 2u);
    }

    autolink = !image && amark_md_autolink_form(node, ctx->renderer->opts.use_autolinks || frame->in_link, &inner);

    if (ctx->walk->event == AMARK_NODE_ITER_ENTER)
    {
        if (!autolink)
        {
            return image ? amark_md_writer_content(w, "![", 2) : amark_md_writer_content(w, "[", 1);
        }

        /* 内容は空白・山括弧・制御文字を含まないため、生のまま囲む */
        err = amark_md_writer_content(w, "<", 1);
        if (err == AMARK_OK)
        {
            err = amark_md_writer_content(w, inner.data, inner.len);
        }

        if (err == AMARK_OK)
        {
            err = amark_md_writer_content(w, ">", 1);
        }

        amark_node_walk_skip_children(ctx->walk);
        return err;
    }

    if (autolink)
    {
        return AMARK_OK;
    }

    err = amark_md_writer_content(w, "](", 2);
    if (err == AMARK_OK)
    {
        err = amark_md_escape_url(w, amark_node_get_url(node));
    }

    title = amark_node_get_title(node);
    if ((err == AMARK_OK) && (title.len > 0))
    {
        err = amark_md_writer_content(w, " ", 1);
        if (err == AMARK_OK)
        {
            err = amark_md_escape_title(w, title);
        }
    }

    if (err == AMARK_OK)
    {
        err = amark_md_writer_content(w, ")", 1);
    }

    return err;
}

/* 内容だけで書く画像の説明の code・HTML inline を、記法を付けず text として書く（6.7） */
static amark_error_t render_literal_as_text(amark_markdown_context_t *ctx, const amark_node_t *node)
{
    amark_slice_t literal = amark_node_get_literal(node);

    if (literal.len == 0)
    {
        return AMARK_OK;
    }

    return amark_md_escape_text(ctx, literal, amark_md_text_flags(ctx, node));
}

/*
 * 行頭の HTML inline（9.1）: node（フックのない HTML inline）の内容が HTML block の開始条件 1〜6 を満たしうるもので、
 * かつ node が、行末処理で書いた soft break・line break の直後（次の行の最初の出力）か、参照されない定義の行の後の
 * 段落・見出しの最初の子（MarkdownBlock がフレームに記録する）なら真。行末処理の後は行に何も書いていない
 * （`&#10;` で書く改行や折り返し候補の空白の後は行の途中）。前の出力の探索は何も出力しないノードを飛ばす
 */
static bool html_inline_at_line_start(const amark_markdown_context_t *ctx, const amark_node_t *node)
{
    const amark_md_frame_t *frame = &ctx->frames[ctx->frame_count - 1];
    int type;

    if (node == ctx->root)
    {
        return false;
    }

    type = amark_md_html_block_type(amark_node_get_literal(node));
    if ((type < 1) || (type > 6))
    {
        return false;
    }

    /* 参照されない定義の行の後の、段落（または Setext で書く見出し）の最初の子 */
    if (frame->after_definition && (frame->node == amark_node_get_parent(node)) &&
        (amark_node_get_first_child(frame->node) == node))
    {
        return true;
    }

    if (ctx->writer.line == AMARK_MD_LINE_START)
    {
        amark_md_neighbor_t previous = amark_md_neighbor(ctx, node, false);

        return (previous == AMARK_MD_NEIGHBOR_SOFT_BREAK) || (previous == AMARK_MD_NEIGHBOR_LINE_BREAK);
    }

    return false;
}

/*
 * HTML inline（4.11、5.11）: 内容を変換せずに書く。内容の改行の後には行頭プレフィックスが付く。フックのない
 * HTML inline は、行頭の HTML inline（html_inline_at_line_start）の前と、内容の改行の後の空でない行の先頭に
 * 空白 4 つを書く（段落の継続行の先頭の空白は再パースで除かれ、4 つ以上の字下げは HTML block を始めず、内容の
 * 続きの行がブロックを始めない。9.1）
 */
static amark_error_t render_html_inline(amark_markdown_context_t *ctx, const amark_node_t *node)
{
    amark_md_writer_t *w = &ctx->writer;
    amark_slice_t literal = amark_node_get_literal(node);
    const char *rest = literal.data;
    size_t left = literal.len;
    const char *eol;
    amark_error_t err = AMARK_OK;

    if (amark_node_walk_table_find(&ctx->renderer->hooks, amark_node_get_kind(node)) != NULL)
    {
        return amark_md_writer_raw(w, literal.data, literal.len);
    }

    if ((left > 0) && html_inline_at_line_start(ctx, node))
    {
        err = amark_md_writer_content(w, "    ", 4);
    }

    while ((err == AMARK_OK) && (left > 0))
    {
        size_t len;

        eol = memchr(rest, '\n', left);
        len = (eol == NULL) ? left : ((size_t)(eol - rest) + 1u);
        err = amark_md_writer_raw(w, rest, len);
        rest += len;
        left -= len;
        if ((err == AMARK_OK) && (eol != NULL) && (left > 0) && (rest[0] != '\n'))
        {
            err = amark_md_writer_content(w, "    ", 4);
        }
    }

    return err;
}

amark_error_t amark_md_inline_render(amark_markdown_context_t *ctx)
{
    const amark_node_t *node = ctx->walk->node;
    amark_slice_t literal;

    switch (amark_node_get_type(node))
    {
    case AMARK_NODE_TEXT:
        /* 文脈依存のエスケープを適用して組み込みの text として書く（4.1） */
        literal = amark_node_get_literal(node);
        if (literal.len == 0)
        {
            /* 空の text は何も書かない（後続の判定の先読みもしない。連続する空の text で 2 乗にならない） */
            return AMARK_OK;
        }

        return amark_md_escape_text(ctx, literal, amark_md_text_flags(ctx, node));

    case AMARK_NODE_SOFT_BREAK:
        /*
         * ATX 見出しの中では行を分けられず、空行を生む位置（前後が段落・見出しの内容の端、soft break、line break）
         * では段落が分かれ、強調の区切りの直内側では区切りが行頭・行末に接して開き・閉じにならないため数値文字
         * 参照にする（9.6）。それ以外は行末処理（4.2）。段落の折り返しでは次の出力が行頭で安全で、前の出力が空白・
         * タブで終わる text でなく、型 7 の HTML タグだけの段落の最初の行の終わりでなければ折り返し候補の空白にする
         * （8.3、9.3）
         */
        if (amark_md_softbreak_entity(ctx, node))
        {
            return amark_md_writer_entity(&ctx->writer, 0x0Au);
        }

        /* 1 行に収める範囲の中では行末処理の代わりに空白 1 個（11.12。強調の計画も空白として数える） */
        if (ctx->writer.single_line)
        {
            return amark_md_writer_content(&ctx->writer, " ", 1);
        }

        if (ctx->wrap_enabled && next_line_start_safe(ctx, node) && !previous_text_ends_blank(ctx, node) &&
            !amark_md_softbreak_ends_tag_line(ctx, node))
        {
            return amark_md_writer_break_space(&ctx->writer);
        }

        return amark_md_writer_newline(&ctx->writer);

    case AMARK_NODE_LINE_BREAK:
        return render_line_break(ctx, node);

    case AMARK_NODE_CODE:
        if (amark_md_literal_as_text(ctx, node))
        {
            return render_literal_as_text(ctx, node);
        }

        return render_code(&ctx->writer, amark_node_get_literal(node));

    case AMARK_NODE_LINK:
        return render_link(ctx, node, false);

    case AMARK_NODE_IMAGE:
        return render_link(ctx, node, true);

    case AMARK_NODE_HTML_INLINE:
        if (amark_md_literal_as_text(ctx, node))
        {
            return render_literal_as_text(ctx, node);
        }

        return render_html_inline(ctx, node);

    case AMARK_NODE_EMPHASIS:
    case AMARK_NODE_STRONG:
        /* 区切り文字の事前計画に従った出力（4.7、6.1〜6.7） */
        if (ctx->walk->event == AMARK_NODE_ITER_ENTER)
        {
            return amark_md_plan_open(ctx);
        }

        return amark_md_plan_close(ctx);

    default:
        return AMARK_OK;
    }
}
