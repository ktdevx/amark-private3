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
 * フックと判定関数は静的な関数で user_data を使わず、描画ごとの状態を持たない。ヘッダ行かどうか、セルの揃えは木から
 * 読む。本モジュールは可変のグローバル状態を持たない。
 */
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

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

/* 文字列リテラルの slice */
#define MD_SLICE(s) amark_slice_make((s), sizeof(s) - 1)

/* 文字列リテラル s を出力する */
#define MD_WRITE(ctx, s) amark_markdown_context_write((ctx), MD_SLICE(s))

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

/* ---- 登録 ---- */

/* 種別とフックの組（方言の種別名 kind_name の拡張の種別） */
typedef struct md_kind_hook
{
    const char *kind_name;
    size_t kind_name_len;
    amark_markdown_render_fn_t render;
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

#define MD_NAME(s) (s), (sizeof(s) - 1)

#define MD_COUNT(a) (sizeof(a) / sizeof((a)[0]))

static const md_kind_hook_t md_table_hooks[] = {
    {MD_NAME(AMARK_SYNTAX_TABLE_KIND_NAME), md_table},
    {MD_NAME(AMARK_SYNTAX_TABLE_ROW_KIND_NAME), md_table_row},
    {MD_NAME(AMARK_SYNTAX_TABLE_CELL_KIND_NAME), md_table_cell},
};

static const md_text_escaper_t md_table_escapers[] = {
    {"|:", md_table_escape},
};

static const md_rule_outputs_t md_rules[] = {
    {MD_NAME(AMARK_SYNTAX_TABLE_NAME), md_table_hooks, MD_COUNT(md_table_hooks), md_table_escapers,
     MD_COUNT(md_table_escapers)},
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
