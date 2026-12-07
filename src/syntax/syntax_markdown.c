/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 出力の結び付け MarkdownBinding: 方言に入っている GFM の規則の Markdown 出力と、出力を解析し直したときに記法と
 * して読まれないようにするテキストのエスケープを、Markdown レンダラ（amark/markdown.h）に登録する
 * （amark/syntax_markdown.h）。公開 API だけを使う。
 *
 * 表の出力（要件 9.1〜9.3）:
 *   table       ENTER: 既定の出力（前後のブロックとの区切り）。子がなければ他に何も書かない
 *               EXIT: 次の兄弟が表に取り込まれうる（表を中断して始まるブロックでない）なら空行を保証する
 *   table_row   ENTER: 行頭の保証  EXIT: "|" と行頭の保証。ヘッダ行なら続けて、ヘッダ行のセルの揃えから作る区切り行
 *               （セルごとに "| --- "、"| :-- "、"| --: "、"| :-: "、最後に "|"）と行頭の保証
 *   table_cell  ENTER: "| " を書き、1 行に収める範囲（amark_markdown_context_push_single_line）と '|' のバイトの
 *               エスケープの範囲（amark_markdown_context_push_byte_escape）を始める  EXIT: " "
 * 各行は先頭と末尾に '|' を持つ。データ行のセルの数はそのまま書く（補完と切り捨ては解析し直すときに行われる）。セルの
 * 中では、組み込みの出力（テキスト、コードスパン、リンク先、title、生 HTML）とフックが書く '|' のすべてに '\' が付き、
 * 解析し直すとセルの内容の "\|" が "|" に戻る。セルの中のソフト改行とハード改行はスペース 1 個になり、折り返さない。
 * セルの子孫に改行（LF か CR）を含む生 HTML（html_inline）があれば、行が割れて表を保てないので、何も書かずに
 * AMARK_ERROR_INVALID_CHILD を返す（仕様の解釈の記録: 改行を含む生 HTML のセル。解析で作った木には現れない）。
 *
 * テキストのエスケープ（要件 9.7）: 方言にテーブルがあるとき、'|' と ':' を対象に登録する。行の内容の先頭（折り返しで
 * 先頭になりうる位置を含む）の '|' か ':' から始まる行が区切り行になりうるとき（控えめに判定する）'\' を前置する。
 * 行頭の '-' は組み込みの規則が常にエスケープし、折り返しは '-' の前で行わないので、区切り行は '|' か ':' でしか
 * 始まらない。行頭の文字がエスケープされた行は、最初のセルが '\' を含むので区切り行にならない。
 *
 * 取り消し線の出力（要件 9.4、9.5）:
 *   strikethrough  ENTER: "~~"  EXIT: "~~"。"~~" で囲むと解析し直しても取り消し線にならない木では、代わりに
 *                  ENTER で "<del>"、EXIT で "</del>"（生 HTML）を書く。条件は次のいずれか:
 *                  - 内容が何も出力しない（子がない、または子がすべて空の text・code・html_inline）
 *                  - 前後の兄弟・親・内容の最初と最後の子が取り消し線
 *                  - 開きの "~~" が left-flanking にならない、または閉じの "~~" が right-flanking にならない
 *                  flanking は解析と同じ判定（amark_syntax_flanking）を、外側の隣の文字、"~~"、内容の端の文字を
 *                  並べた短い列に対して行う（内容の端の空白は flanking を満たさないのでここに含まれる）。何も出力
 *                  しない兄弟と子は飛ばし、文字は次のとおり決める:
 *                  - text と html_inline: 内容の端の文字（そのまま書かれる。'\' が付いても句読点のまま）。内容の
 *                    端の 1 文字の text の内側の隣が強調なら、強調の計画がその文字を数値文字参照（句読点）で書き
 *                    うるので、句読点の場合でも flanking であることを求める
 *                  - soft break と line break: 空白
 *                  - task_list_marker: 先頭は '['、末尾は空白（"[ ] " / "[x] "）
 *                  - その他の標準のインライン（強調、リンク、画像、コードスパン）: 句読点（記号で始まり終わる）
 *                  - 隣がない: 空白（段落の端、または親の記法の記号。外側では空白と句読点は同じに効く）
 *                  - 取り消し線と未知の拡張種別（フックの有無によらず出力の端が分からない）、UTF-8 として不正な
 *                    端: "<del>" にする
 *                  取り消し線の種別は強調のスコープにする（amark_markdown_renderer_set_emphasis_scope、R-M4）。内容の中の
 *                  強調は link の内容と同じく独立して計画・検証され、内容の前後（"~~"、"<del>"、"</del>"）は句読点と
 *                  みなされる。外側から見た取り消し線は不透明な出力のまま
 *   task_list_marker  ENTER（葉）: 未チェックは "[ ] "、チェック済みは "[x] "（要件 9.6）
 *
 * テキストのエスケープ（要件 9.5）: 方言に取り消し線があるとき、テキストの中の '~' に常に '\' を前置する（組み込みの
 * 規則が既にエスケープするものは除く）。段落の先頭のマーカー風の文字列（"[ ] foo"）は、組み込みの規則が '[' と ']' を
 * エスケープするので追加の処理は要らない（要件 9.7）。
 *
 * テキストのエスケープ（要件 9.7、9.8）: 方言に拡張オートリンクがあるとき、テキストの "www." の '.' と、"http://"・
 * "https://"・"ftp://"（スキームは大文字小文字を区別しない）の ':' を、"www" かスキームの先頭が拡張オートリンクを始め
 * られる位置（amark_syntax_autolink_can_start。テキストの先頭は始められるとみなす）にあればエスケープする。"www" と
 * スキームと ':' の直後の "//" は同じテキストの中にそろう場合だけを見る（仕様の解釈の記録: URL 風のテキストと
 * テキストの境界）。メールアドレス風のテキストは対象外（要件
 * 9.7）。拡張オートリンクが作ったリンクは標準の link なので、markdown-renderer の既定の出力（"<url>" か
 * "[text](url)"）で書かれ、解析し直すと同じリンクになる（"[" の後とオートリンクの中では拡張オートリンクは作られない）。
 *
 * フックと判定関数は静的な関数で user_data を使わず、描画ごとの状態を持たない。ヘッダ行かどうか、セルの揃え、取り消し線
 * の隣、マーカーのチェック状態は木から読む。本モジュールは可変のグローバル状態を持たない。取り消し線の flanking の判定
 * と拡張オートリンクを始められる位置の判定だけは、解析と同じ判定を使うために非公開の共有部品
 * （syntax/syntax_internal.h）を使い、他は公開 API だけを使う。
 */
#include "syntax/syntax_internal.h"

#include <amark/dialect.h>
#include <amark/error.h>
#include <amark/markdown.h>
#include <amark/node.h>
#include <amark/node_iter.h>
#include <amark/node_kind.h>
#include <amark/slice.h>
#include <amark/syntax.h>
#include <amark/syntax_markdown.h>
#include <amark/syntax_node.h>
#include <amark/utf8.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* 文字列リテラルの slice */
#define MD_SLICE(s) amark_slice_make((s), sizeof(s) - 1)

/* 文字列リテラル s を出力する */
#define MD_WRITE(ctx, s) amark_markdown_context_write((ctx), MD_SLICE(s))

/* 文字列リテラルとその長さ（NUL を除く）の組 */
#define MD_NAME(s) (s), (sizeof(s) - 1)

/* 配列の要素数 */
#define MD_COUNT(a) (sizeof(a) / sizeof((a)[0]))

/* ---- 表 ---- */

/*
 * 表の直後の兄弟 next が、改行だけで区切ると表の行として取り込まれうるか。表は空行か他のブロックの開始となる行でだけ
 * 終わるので、表を中断して始まることが確かなブロック（リスト、引用、区切り線、コードブロック。markdown-renderer は
 * コードブロックをフェンスで書く）以外はすべて取り込まれうるとみなす（段落、表、Setext で書かれうる見出し、HTML
 * ブロック、拡張のブロックなど）
 */
static bool md_absorbed_by_table(const amark_node_t *next)
{
    switch (amark_node_get_type(next))
    {
    case AMARK_NODE_LIST:
    case AMARK_NODE_BLOCK_QUOTE:
    case AMARK_NODE_THEMATIC_BREAK:
    case AMARK_NODE_CODE_BLOCK:
        return false;
    default:
        return true;
    }
}

static amark_error_t md_table(amark_markdown_context_t *ctx, const amark_node_t *node, amark_node_iter_event_t event,
                              void *user_data)
{
    const amark_node_t *next = amark_node_get_next(node);

    (void)user_data;

    /* ENTER で前後のブロックとの区切りだけを行う（拡張のブロックの既定の出力） */
    if (event == AMARK_NODE_ITER_ENTER)
    {
        return amark_markdown_context_render_default(ctx);
    }

    /*
     * EXIT: 次の兄弟が表に取り込まれうるなら空行で区切る。tight な文脈では markdown-renderer は兄弟を改行だけで区切る
     * ので、そのままでは解析し直すと次の段落や表が表の行になる。空行は後の区切り（改行 1 つ）で減らない。解析し直すと
     * リストは loose になる（tight な項目の中で隣接する段落と同じ近似。仕様の解釈の記録: tight
     * な文脈で表に続くブロック）
     */
    if ((next != NULL) && md_absorbed_by_table(next))
    {
        return amark_markdown_context_ensure_blank_line(ctx);
    }

    return AMARK_OK;
}

/* 区切り行のセル（先頭の "| " と末尾の空白を含む） */
static amark_slice_t md_delimiter_cell(amark_syntax_table_alignment_t alignment)
{
    switch (alignment)
    {
    case AMARK_SYNTAX_TABLE_ALIGN_LEFT:
        return MD_SLICE("| :-- ");
    case AMARK_SYNTAX_TABLE_ALIGN_RIGHT:
        return MD_SLICE("| --: ");
    case AMARK_SYNTAX_TABLE_ALIGN_CENTER:
        return MD_SLICE("| :-: ");
    case AMARK_SYNTAX_TABLE_ALIGN_NONE:
    default:
        return MD_SLICE("| --- ");
    }
}

/* ヘッダ行 row のセルの揃えから作る区切り行を書く */
static amark_error_t md_delimiter_row(amark_markdown_context_t *ctx, const amark_node_t *row)
{
    const amark_node_t *cell;
    amark_error_t err;

    for (cell = amark_node_get_first_child(row); cell != NULL; cell = amark_node_get_next(cell))
    {
        err = amark_markdown_context_write(ctx, md_delimiter_cell(amark_syntax_table_cell_get_alignment(cell)));
        if (err != AMARK_OK)
        {
            return err;
        }
    }

    err = MD_WRITE(ctx, "|");
    if (err == AMARK_OK)
    {
        err = amark_markdown_context_ensure_newline(ctx);
    }
    return err;
}

static amark_error_t md_table_row(amark_markdown_context_t *ctx, const amark_node_t *node,
                                  amark_node_iter_event_t event, void *user_data)
{
    amark_error_t err;

    (void)user_data;

    /* 行は表の中で改行だけで区切る（拡張のブロックの既定の区切りは空行を置くので使わない） */
    if (event == AMARK_NODE_ITER_ENTER)
    {
        return amark_markdown_context_ensure_newline(ctx);
    }

    err = MD_WRITE(ctx, "|");
    if (err == AMARK_OK)
    {
        err = amark_markdown_context_ensure_newline(ctx);
    }
    if ((err == AMARK_OK) && amark_syntax_table_row_is_header(node))
    {
        err = md_delimiter_row(ctx, node);
    }
    return err;
}

/* literal が改行（LF か CR）を含むか */
static bool md_has_line_ending(amark_slice_t literal)
{
    return (literal.len > 0) &&
           ((memchr(literal.data, '\n', literal.len) != NULL) || (memchr(literal.data, '\r', literal.len) != NULL));
}

/*
 * cell の子孫に改行を含む html_inline があるか。子孫を文書順に反復で調べる（再帰しない。子孫の数に比例し、各ノードは
 * 1 つのセルにだけ属するので、表全体でもノードの数に比例する）
 */
static bool md_cell_has_multiline_html(const amark_node_t *cell)
{
    const amark_node_t *node = amark_node_get_first_child(cell);

    while (node != NULL)
    {
        if ((amark_node_get_type(node) == AMARK_NODE_HTML_INLINE) && md_has_line_ending(amark_node_get_literal(node)))
        {
            return true;
        }

        if (amark_node_get_first_child(node) != NULL)
        {
            node = amark_node_get_first_child(node);
            continue;
        }

        while ((node != cell) && (amark_node_get_next(node) == NULL))
        {
            node = amark_node_get_parent(node);
        }

        node = (node == cell) ? NULL : amark_node_get_next(node);
    }

    return false;
}

static amark_error_t md_table_cell(amark_markdown_context_t *ctx, const amark_node_t *node,
                                   amark_node_iter_event_t event, void *user_data)
{
    amark_error_t err;

    (void)user_data;

    if (event == AMARK_NODE_ITER_EXIT)
    {
        return MD_WRITE(ctx, " ");
    }

    /* 改行を含む生 HTML はそのまま書かれ、行が割れる（1 行に収める範囲は生の内容の改行を変えない） */
    if (md_cell_has_multiline_html(node))
    {
        return AMARK_ERROR_INVALID_CHILD;
    }

    /* "| " はエスケープの範囲の前に書く。範囲はこのセルの EXIT の呼び出しの後に自動で解除される */
    err = MD_WRITE(ctx, "| ");
    if (err == AMARK_OK)
    {
        err = amark_markdown_context_push_single_line(ctx);
    }
    if (err == AMARK_OK)
    {
        err = amark_markdown_context_push_byte_escape(ctx, '|');
    }
    return err;
}

/* ---- 区切り行に見える行のエスケープ ---- */

/* 区切り行の走査の状態（セルの内容は「省略可能な ':'、1 個以上の '-'、省略可能な ':'」） */
typedef enum md_delimiter_state
{
    MD_DELIM_LEAD,   /* セルの内容の前 */
    MD_DELIM_COLON1, /* 先頭の ':' の後 */
    MD_DELIM_DASH,   /* '-' の並びの中 */
    MD_DELIM_COLON2  /* 末尾の ':' の後 */
} md_delimiter_state_t;

/*
 * text の offset（行の内容の先頭にある '|' か ':'）から始まる行が、区切り行になりうるか。行は、text の中の空白の位置で
 * 折り返されて終わりうるし、text の終わりを越えて後の出力（隣り合う text など）へ続きうる。そこで、offset から空白を
 * 含まない範囲を読み、
 * - 区切り行の形を崩す文字（空のセル、':' だけのセル、':' の重なり、区切り行にない文字）に着けば偽
 * - 形を崩さずに最初の空白（スペースかタブ。組み込みの出力がそのまま書く空白）か text の終わりに着けば真
 * とする。空白で真とするのは、そこで折り返されると、その出力を解析し直した木では行が text の終わりで終わり、text の
 * 終わりの判定と同じ結果でなければ 2 回目の出力が 1 回目と変わるため（冪等性）。真は控えめな判定で、区切り行に
 * ならない行の先頭（"| a |" など）もエスケープしうる（エスケープした '|' と ':' は解析し直すと同じテキストになる）。
 * 偽は、空白より前で形が崩れる行だけで、どこで折り返されても、後に何が続いても区切り行にならない。
 *
 * 読む範囲は空白を越えない。行の内容の先頭になりうる位置は text の先頭と空白の直後だけなので、1 つの text の中での
 * 判定の合計は text の長さに比例する
 */
static bool md_table_line_may_be_delimiter(amark_slice_t text, size_t offset)
{
    md_delimiter_state_t state = MD_DELIM_LEAD;
    size_t i = offset;
    char c;

    /* 先頭の '|' は行の枠 */
    if (text.data[i] == '|')
    {
        i++;
    }

    for (; i < text.len; i++)
    {
        c = text.data[i];

        if ((c == ' ') || (c == '\t'))
        {
            return true;
        }

        switch (state)
        {
        case MD_DELIM_LEAD:
            if (c == ':')
            {
                state = MD_DELIM_COLON1;
            }
            else if (c == '-')
            {
                state = MD_DELIM_DASH;
            }
            else
            {
                /* 空のセル、または区切り行にない文字 */
                return false;
            }
            break;

        case MD_DELIM_COLON1:
            if (c != '-')
            {
                /* ':' だけのセル、または ':' の重なり */
                return false;
            }
            state = MD_DELIM_DASH;
            break;

        case MD_DELIM_DASH:
        case MD_DELIM_COLON2:
            if (c == '|')
            {
                state = MD_DELIM_LEAD;
            }
            else if ((c == ':') && (state == MD_DELIM_DASH))
            {
                state = MD_DELIM_COLON2;
            }
            else if ((c != '-') || (state != MD_DELIM_DASH))
            {
                return false;
            }
            break;

        default:
            return false;
        }
    }

    /* text の終わり: 行は後の出力へ続きうる */
    return true;
}

/* テーブルのテキストのエスケープの判定: 行の内容の先頭の '|' か ':' で、その行が区切り行になりうる */
static bool md_table_escape(amark_slice_t text, size_t offset, bool at_line_start, void *user_data)
{
    (void)user_data;

    if (!at_line_start)
    {
        return false;
    }

    return md_table_line_may_be_delimiter(text, offset);
}

/* ---- 取り消し線 ---- */

/* 取り消し線の "~~" の長さ */
#define MD_STRIKE_RUN_LEN 2u

/* 端の文字の最大バイト数（UTF-8 の 1 文字） */
#define MD_EDGE_MAX 4u

/* node が種別名 name（長さ len）の拡張種別か */
static bool md_is_extension_kind(const amark_node_t *node, const char *name, size_t len)
{
    amark_slice_t kind_name = amark_node_kind_get_name(amark_node_get_kind(node));

    return (amark_node_get_type(node) == AMARK_NODE_EXTENSION) && (kind_name.len == len) &&
           (memcmp(kind_name.data, name, len) == 0);
}

static bool md_is_strikethrough(const amark_node_t *node)
{
    return md_is_extension_kind(node, MD_NAME(AMARK_SYNTAX_STRIKETHROUGH_KIND_NAME));
}

/* 組み込みの出力が何も書かないインライン（内容が空の text、code、html_inline）か */
static bool md_outputs_nothing(const amark_node_t *node)
{
    switch (amark_node_get_type(node))
    {
    case AMARK_NODE_TEXT:
    case AMARK_NODE_CODE:
    case AMARK_NODE_HTML_INLINE:
        return amark_node_get_literal(node).len == 0;
    default:
        return false;
    }
}

/* node から（forward なら次へ、そうでなければ前へ）兄弟をたどり、何かを出力する最初のノード（node を含む）を返す */
static const amark_node_t *md_skip_nothing(const amark_node_t *node, bool forward)
{
    while ((node != NULL) && md_outputs_nothing(node))
    {
        node = forward ? amark_node_get_next(node) : amark_node_get_previous(node);
    }

    return node;
}

/*
 * node の出力の端（last なら末尾、そうでなければ先頭）の文字を、flanking の判定に使う UTF-8 のバイト列として buf に
 * 書き、*len にそのバイト数を書く。node が NULL なら何も書かない（*len は 0。判定では空白と同じ）。端が分からない
 * （取り消し線、未知の拡張種別、UTF-8 として不正な内容）なら偽を返す
 */
static bool md_edge_char(const amark_node_t *node, bool last, char buf[MD_EDGE_MAX], size_t *len)
{
    amark_slice_t literal;
    uint32_t cp;
    size_t consumed;
    amark_error_t err;

    *len = 0;
    if (node == NULL)
    {
        return true;
    }

    switch (amark_node_get_type(node))
    {
    case AMARK_NODE_TEXT:
    case AMARK_NODE_HTML_INLINE:
        literal = amark_node_get_literal(node);
        err = last ? amark_utf8_decode_previous(literal, literal.len, &cp, &consumed)
                   : amark_utf8_decode(literal, &cp, &consumed);
        if ((err != AMARK_OK) || (consumed == 0) || (consumed > MD_EDGE_MAX))
        {
            return false;
        }
        memcpy(buf, last ? (literal.data + literal.len - consumed) : literal.data, consumed);
        *len = consumed;
        return true;

    case AMARK_NODE_SOFT_BREAK:
    case AMARK_NODE_LINE_BREAK:
        buf[0] = ' ';
        *len = 1;
        return true;

    case AMARK_NODE_EXTENSION:
        /* マーカーは "[ ] " / "[x] " と書く。他の拡張種別（取り消し線を含む）は端が分からない */
        if (!md_is_extension_kind(node, MD_NAME(AMARK_SYNTAX_TASK_LIST_MARKER_KIND_NAME)))
        {
            return false;
        }
        buf[0] = last ? ' ' : '[';
        *len = 1;
        return true;

    default:
        /* 強調、リンク、画像、コードスパンなどは記号で始まり終わる */
        buf[0] = '!';
        *len = 1;
        return true;
    }
}

/* before（長さ before_len）、"~~"、after（長さ after_len）を並べた列で、"~~" が opener なら
 * left-flanking、そうでなければ right-flanking か */
static bool md_strike_seq_flanks(const char *before, size_t before_len, const char *after, size_t after_len,
                                 bool opener)
{
    char seq[MD_EDGE_MAX + MD_STRIKE_RUN_LEN + MD_EDGE_MAX];
    bool left = false;
    bool right = false;

    memcpy(seq, before, before_len);
    memcpy(seq + before_len, "~~", MD_STRIKE_RUN_LEN);
    memcpy(seq + before_len + MD_STRIKE_RUN_LEN, after, after_len);
    amark_syntax_flanking(amark_slice_make(seq, before_len + MD_STRIKE_RUN_LEN + after_len), before_len,
                          MD_STRIKE_RUN_LEN, &left, &right, NULL, NULL);

    return opener ? left : right;
}

/*
 * 内容の端の inner（内容の最初の子なら first）が、組み込みの強調の計画で数値文字参照（句読点）に書き換えられうるか。
 * 計画は、強調の区切りの隣の文字が区切りを開閉できないとき、その文字を参照で書く。内容の端の文字が区切りの隣になるのは、
 * 1 文字だけの text の内側（first なら次、そうでなければ前）の隣が emphasis / strong のときだけである
 */
static bool md_edge_may_become_entity(const amark_node_t *inner, bool first)
{
    amark_slice_t literal;
    const amark_node_t *beside;
    uint32_t cp;
    size_t consumed;
    amark_node_type_t type;

    if (amark_node_get_type(inner) != AMARK_NODE_TEXT)
    {
        return false;
    }

    literal = amark_node_get_literal(inner);
    if ((amark_utf8_decode(literal, &cp, &consumed) != AMARK_OK) || (consumed != literal.len))
    {
        return false;
    }

    beside = md_skip_nothing(first ? amark_node_get_next(inner) : amark_node_get_previous(inner), first);
    type = (beside != NULL) ? amark_node_get_type(beside) : AMARK_NODE_NONE;
    return (type == AMARK_NODE_EMPHASIS) || (type == AMARK_NODE_STRONG);
}

/*
 * outer、"~~"、inner の端の文字を並べた列で、"~~" が opener なら left-flanking、そうでなければ right-flanking か。
 * opener なら outer は前の兄弟（末尾の文字）、inner は内容の最初の子（先頭の文字）。閉じなら inner は内容の最後の子
 * （末尾の文字）、outer は次の兄弟（先頭の文字）。端が分からなければ偽。内容の端の文字が強調の計画で数値文字参照に
 * 書き換えられうるなら、書き換えた場合（句読点）でも flanking であることを求める（外側の文字の書き換えは句読点に
 * なるだけで、left / right-flanking を偽にしない）
 */
static bool md_strike_run_flanks(const amark_node_t *outer, const amark_node_t *inner, bool opener)
{
    char before[MD_EDGE_MAX];
    char after[MD_EDGE_MAX];
    size_t before_len;
    size_t after_len;

    if (!md_edge_char(opener ? outer : inner, true, before, &before_len) ||
        !md_edge_char(opener ? inner : outer, false, after, &after_len) ||
        !md_strike_seq_flanks(before, before_len, after, after_len, opener))
    {
        return false;
    }

    if (!md_edge_may_become_entity(inner, opener))
    {
        return true;
    }

    /* 書き換えた参照（"&#N;"）の端の文字は句読点（開きの内側は '&'、閉じの内側は ';'） */
    return opener ? md_strike_seq_flanks(before, before_len, "&", 1, true)
                  : md_strike_seq_flanks(";", 1, after, after_len, false);
}

/*
 * 取り消し線の祖先をたどる深さの上限。上限まで境界に届かなければ "<del>" にする（保守的な選択）。上限がないと、
 * 多数の取り消し線を含む深く入れ子になった強調で、取り消し線ごとのたどりの合計が 2 乗になる
 */
#define MD_STRIKE_ANCESTOR_DEPTH_MAX 32u

/*
 * node（取り消し線）のインラインの祖先に、リンク・画像の内容の境界（またはブロック）までに取り消し線があるか。
 * 祖先の取り消し線の開きは解析で区切りのスタックに残るので、right-flanking でもある内側の開きがそれを閉じてしまう。
 * リンク・画像の内容は区切りのスタックが別なので境界で止める。強調・その他の拡張種別は通り抜ける。
 * MD_STRIKE_ANCESTOR_DEPTH_MAX 段たどっても境界に届かなければ真（"<del>" にする）
 */
static bool md_strike_has_open_ancestor(const amark_node_t *node)
{
    const amark_node_t *ancestor = amark_node_get_parent(node);
    unsigned int depth;

    for (depth = 0; depth < MD_STRIKE_ANCESTOR_DEPTH_MAX; depth++)
    {
        amark_node_type_t type = amark_node_get_type(ancestor);

        if ((ancestor == NULL) || (type == AMARK_NODE_LINK) || (type == AMARK_NODE_IMAGE) ||
            (amark_node_kind_get_category(amark_node_get_kind(ancestor)) != AMARK_NODE_CATEGORY_INLINE))
        {
            return false;
        }
        if (md_is_strikethrough(ancestor))
        {
            return true;
        }
        ancestor = amark_node_get_parent(ancestor);
    }

    return true;
}

/* node（取り消し線）を "~~" で囲んで書くと、解析し直しても同じ取り消し線になるか */
static bool md_strike_as_tildes(const amark_node_t *node)
{
    const amark_node_t *prev = md_skip_nothing(amark_node_get_previous(node), false);
    const amark_node_t *next = md_skip_nothing(amark_node_get_next(node), true);
    const amark_node_t *first = md_skip_nothing(amark_node_get_first_child(node), true);
    const amark_node_t *last = md_skip_nothing(amark_node_get_last_child(node), false);

    /* 内容が何も出力しない */
    if (first == NULL)
    {
        return false;
    }

    /*
     * 隣が取り消し線か、リンク・画像の内容の境界までのインラインの祖先に取り消し線がある（内容の端の取り消し線は
     * md_edge_char が偽を返す）
     */
    if (((prev != NULL) && md_is_strikethrough(prev)) || ((next != NULL) && md_is_strikethrough(next)) ||
        md_strike_has_open_ancestor(node))
    {
        return false;
    }

    return md_strike_run_flanks(prev, first, true) && md_strike_run_flanks(next, last, false);
}

static amark_error_t md_strikethrough(amark_markdown_context_t *ctx, const amark_node_t *node,
                                      amark_node_iter_event_t event, void *user_data)
{
    bool tildes = md_strike_as_tildes(node);

    (void)user_data;

    if (event == AMARK_NODE_ITER_ENTER)
    {
        return tildes ? MD_WRITE(ctx, "~~") : MD_WRITE(ctx, "<del>");
    }

    return tildes ? MD_WRITE(ctx, "~~") : MD_WRITE(ctx, "</del>");
}

/* ---- タスクのマーカー ---- */

static amark_error_t md_task_list_marker(amark_markdown_context_t *ctx, const amark_node_t *node,
                                         amark_node_iter_event_t event, void *user_data)
{
    (void)event;
    (void)user_data;

    /* 葉の種別なので ENTER でだけ呼ばれる */
    return amark_syntax_task_list_marker_is_checked(node) ? MD_WRITE(ctx, "[x] ") : MD_WRITE(ctx, "[ ] ");
}

/* ---- 拡張オートリンクの URL 風のテキストのエスケープ ---- */

/* "www." の "www" の長さ */
#define MD_WWW_LEN 3u

/* ASCII の英大文字を小文字にする（それ以外はそのまま） */
static char md_ascii_lower(char c)
{
    return ((c >= 'A') && (c <= 'Z')) ? (char)(c - 'A' + 'a') : c;
}

/* text の start から len バイトが、小文字の並び lower と ASCII の大文字小文字を区別せずに一致するか */
static bool md_matches_ignoring_case(amark_slice_t text, size_t start, const char *lower, size_t len)
{
    size_t i;

    for (i = 0; i < len; i++)
    {
        if (md_ascii_lower(text.data[start + i]) != lower[i])
        {
            return false;
        }
    }

    return true;
}

/*
 * '.' の判定: 直前が "www"（小文字だけ）で、その先頭の 'w' が拡張オートリンクを始められる位置
 * （amark_syntax_autolink_can_start。テキストの先頭は始められるとみなす）。テキストの前の出力は読めないので、テキストの
 * 中に "www" がそろう場合だけを見る（解析した木では、テキストの直前の出力は記法の記号か別のテキストでない
 * ノードの出力なので、"www" がテキストの境界にまたがることはない）。判定は定数時間
 */
static bool md_autolink_dot_escape(amark_slice_t text, size_t offset, bool at_line_start, void *user_data)
{
    size_t start;

    (void)at_line_start;
    (void)user_data;

    if (offset < MD_WWW_LEN)
    {
        return false;
    }
    start = offset - MD_WWW_LEN;

    return (memcmp(text.data + start, "www", MD_WWW_LEN) == 0) && amark_syntax_autolink_can_start(text, start);
}

/* スキーム（小文字）とその長さ */
typedef struct md_autolink_scheme
{
    const char *name;
    size_t len;
} md_autolink_scheme_t;

/*
 * ':' の判定: 直前が "http"、"https"、"ftp"（大文字小文字を区別しない）で、そのスキームの先頭が拡張オートリンクを
 * 始められる位置で、直後の "//" が同じテキストの中にある。テキストの終わりで途切れる場合（"http:" や "http:/" で
 * 終わる）は偽とする: 折り返しでは空白とテキストの終わり（ソフト改行）が入れ替わりうるので、空白の場合と同じ結果に
 * しないと 2 回目の出力が変わる（冪等性）。解析した木では "//" がテキストの境界にまたがることはない。判定は定数時間
 */
static bool md_autolink_colon_escape(amark_slice_t text, size_t offset, bool at_line_start, void *user_data)
{
    static const md_autolink_scheme_t schemes[] = {
        {MD_NAME("http")},
        {MD_NAME("https")},
        {MD_NAME("ftp")},
    };
    size_t i;

    (void)at_line_start;
    (void)user_data;

    /* 直後の "//" が同じテキストの中にある */
    if ((text.len - offset < 3u) || (text.data[offset + 1] != '/') || (text.data[offset + 2] != '/'))
    {
        return false;
    }

    for (i = 0; i < MD_COUNT(schemes); i++)
    {
        size_t len = schemes[i].len;

        if ((offset >= len) && md_matches_ignoring_case(text, offset - len, schemes[i].name, len) &&
            amark_syntax_autolink_can_start(text, offset - len))
        {
            return true;
        }
    }

    return false;
}

/* ---- 登録 ---- */

/*
 * 種別とフックの組（方言の種別名 kind_name の拡張の種別）。emphasis_scope なら、その種別の内容を強調の独立した
 * スコープにする（amark_markdown_renderer_set_emphasis_scope。内容の中の強調を計画・検証する）
 */
typedef struct md_kind_hook
{
    const char *kind_name;
    size_t kind_name_len;
    amark_markdown_render_fn_t render;
    bool emphasis_scope;
} md_kind_hook_t;

/* テキストのエスケープ（対象の文字の並びと判定関数） */
typedef struct md_text_escaper
{
    const char *chars;
    amark_markdown_text_escape_fn_t decide;
} md_text_escaper_t;

/* 拡張名と、その拡張が方言に入っているときに登録する種別のフックとテキストのエスケープの並び */
typedef struct md_rule_outputs
{
    const char *extension_name;
    size_t extension_name_len;
    const md_kind_hook_t *hooks;
    size_t hook_count;
    const md_text_escaper_t *escapers;
    size_t escaper_count;
} md_rule_outputs_t;

static const md_kind_hook_t md_table_hooks[] = {
    {MD_NAME(AMARK_SYNTAX_TABLE_KIND_NAME), md_table, false},
    {MD_NAME(AMARK_SYNTAX_TABLE_ROW_KIND_NAME), md_table_row, false},
    {MD_NAME(AMARK_SYNTAX_TABLE_CELL_KIND_NAME), md_table_cell, false},
};

static const md_text_escaper_t md_table_escapers[] = {
    {"|:", md_table_escape},
};

/* 取り消し線の内容は強調のスコープにする（"~~" と "<del>" / "</del>" は内容の前後で句読点） */
static const md_kind_hook_t md_strikethrough_hooks[] = {
    {MD_NAME(AMARK_SYNTAX_STRIKETHROUGH_KIND_NAME), md_strikethrough, true},
};

/* テキストの '~' は常にエスケープする（判定関数なし） */
static const md_text_escaper_t md_strikethrough_escapers[] = {
    {"~", NULL},
};

static const md_kind_hook_t md_task_list_item_hooks[] = {
    {MD_NAME(AMARK_SYNTAX_TASK_LIST_MARKER_KIND_NAME), md_task_list_marker, false},
};

/* テキストの "www." の '.' と "http://"・"https://"・"ftp://" の ':' を、始められる位置でエスケープする */
static const md_text_escaper_t md_extended_autolink_escapers[] = {
    {".", md_autolink_dot_escape},
    {":", md_autolink_colon_escape},
};

static const md_rule_outputs_t md_rules[] = {
    {MD_NAME(AMARK_SYNTAX_TABLE_NAME), md_table_hooks, MD_COUNT(md_table_hooks), md_table_escapers,
     MD_COUNT(md_table_escapers)},
    {MD_NAME(AMARK_SYNTAX_STRIKETHROUGH_NAME), md_strikethrough_hooks, MD_COUNT(md_strikethrough_hooks),
     md_strikethrough_escapers, MD_COUNT(md_strikethrough_escapers)},
    {MD_NAME(AMARK_SYNTAX_TASK_LIST_ITEM_NAME), md_task_list_item_hooks, MD_COUNT(md_task_list_item_hooks), NULL, 0},
    {MD_NAME(AMARK_SYNTAX_EXTENDED_AUTOLINK_NAME), NULL, 0, md_extended_autolink_escapers,
     MD_COUNT(md_extended_autolink_escapers)},
};

amark_error_t amark_syntax_markdown_register(amark_markdown_renderer_t *renderer, const amark_dialect_t *dialect)
{
    size_t r;
    size_t i;
    amark_error_t err;

    if ((renderer == NULL) || (dialect == NULL))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    for (r = 0; r < MD_COUNT(md_rules); r++)
    {
        const md_rule_outputs_t *rule = &md_rules[r];

        /* 方言に入っていない規則は飛ばす */
        if (amark_dialect_find_extension(dialect, amark_slice_make(rule->extension_name, rule->extension_name_len)) ==
            NULL)
        {
            continue;
        }

        for (i = 0; i < rule->hook_count; i++)
        {
            const md_kind_hook_t *hook = &rule->hooks[i];
            const amark_node_kind_t *kind =
                amark_dialect_find_kind(dialect, amark_slice_make(hook->kind_name, hook->kind_name_len));

            /* 同じ拡張名の別の拡張で種別がなければ登録しない */
            if (kind == NULL)
            {
                continue;
            }

            /* 失敗したときは、それまでに登録したものを残して返す（amark/syntax_markdown.h の規約） */
            err = amark_markdown_renderer_set_hook(renderer, kind, hook->render, NULL);
            if ((err == AMARK_OK) && hook->emphasis_scope)
            {
                err = amark_markdown_renderer_set_emphasis_scope(renderer, kind, true);
            }
            if (err != AMARK_OK)
            {
                return err;
            }
        }

        for (i = 0; i < rule->escaper_count; i++)
        {
            err = amark_markdown_renderer_add_text_escaper(renderer, rule->escapers[i].chars, rule->escapers[i].decide,
                                                           NULL);
            if (err != AMARK_OK)
            {
                return err;
            }
        }
    }

    return AMARK_OK;
}
