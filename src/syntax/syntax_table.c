/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 規則: テーブル（GFM 0.29 の 4.10 Tables (extension)）。拡張名は AMARK_SYNTAX_TABLE_NAME。記述子は本ソースの
 * 静的な定数であり、user_data を使わない。
 *
 * ノード種別（要件 3.11）:
 * - table: BLOCK、CUSTOM。子は table_row だけ
 * - table_row: BLOCK、CUSTOM、明示の親を要する。子は table_cell だけ
 * - table_cell: BLOCK、INLINES、明示の親を要する
 * 受け入れの判定は子の種別名で行う。
 *
 * セルの揃え（要件 3.6）: ノードの付随データに確保なしで符号化する。NULL が NONE、それ以外は静的な 3 つの番兵
 * （LEFT、RIGHT、CENTER）へのポインタである。番兵は書き換えないので、種別の destroy_data は NULL とする。
 * ヘッダ行と列の揃えは木の形から導出する（ヘッダ行は表の最初の行、列の揃えはヘッダ行のセルの揃え）。
 *
 * アクセサ（amark/syntax_node.h）はノードの種別を名前で照合する。
 *
 * ブロック構文 table（優先順位 90、開始文字 "|-:"、INLINE の葉、遅延継続を受け付けない）:
 * - 開始（要件 3.1、3.2）: 段落を中断する位置（interrupts_paragraph が真）で、字下げ 3 以下の行の残りが区切り行
 *   （TableScan）なら amark_block_context_get_paragraph で段落の行数を問い合わせ、段落の最後の行をヘッダ行として
 *   セルの数を比べる。等しければ表のノードとブロックの状態（列数と列の揃え）を作り、最後の行だけを
 *   open_from_paragraph で引き取って開き、区切り行を処理済みとする（LINE_DONE）。等しくなければ何もしない。
 *   Setext 見出し（50）、区切り線（60）、リスト項目（70）は優先順位で先に試される。遅延継続の位置では
 *   段落を中断しないので表は始まらない
 * - 継続（要件 3.9、3.10、12.3）: 空行なら継続しない。そうでなければ行をセルに分けて数え、列数に足りない分を
 *   補った場合に解析ごとの予算を超えるなら継続しない（その行から表を終える）。それ以外は使用量と読んだバイト数に
 *   足して、位置を進めずに継続する。他の構文がその行でブロックを開けば、エンジンが葉である表を閉じる（表の種別は
 *   table_row しか受け入れない）。どの構文も開かなければ行は `|` の有無にかかわらず表の内容に加わる
 * - クローズ（要件 3.4、3.5、3.7、3.8）: 内容の 1 行目をヘッダ行、2 行目以降をデータ行として、行ごとに table_row
 *   と列数ぶんの table_cell を作る。足りないセルは空で補い、超過のセルは捨てる。各セルに列の揃えを設定し、
 *   `\|` を戻した内容をセルごとのインライン対象として登録する。最後に表自身のインライン内容を空にする
 *
 * 補完の予算（要件 12.3）: 解析ごとの状態に「補った空セルの数」と「表の行として読んだバイト数」（ヘッダ行と
 * 区切り行を含む）を持ち、補った空セルの数が max(TABLE_MIN_AUTOFILL, 読んだバイト数) を超える行から表を終える。
 * 他の構文がブロックを開いた行の分も数えに残るが、どちらも入力の長さを超えない。
 */
#include "syntax/syntax_internal.h"

#include <amark/block_syntax.h>
#include <amark/buffer.h>
#include <amark/error.h>
#include <amark/extension.h>
#include <amark/memory.h>
#include <amark/node.h>
#include <amark/node_kind.h>
#include <amark/slice.h>
#include <amark/syntax.h>
#include <amark/syntax_node.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ---- ノード種別 ---- */

/* 種別名の slice */
#define TABLE_KIND_SLICE(name)   \
    {                            \
        (name), sizeof(name) - 1 \
    }

static const amark_slice_t table_kind_name = TABLE_KIND_SLICE(AMARK_SYNTAX_TABLE_KIND_NAME);
static const amark_slice_t table_row_kind_name = TABLE_KIND_SLICE(AMARK_SYNTAX_TABLE_ROW_KIND_NAME);
static const amark_slice_t table_cell_kind_name = TABLE_KIND_SLICE(AMARK_SYNTAX_TABLE_CELL_KIND_NAME);

/* kind の名前が name か */
static bool table_kind_has_name(const amark_node_kind_t *kind, amark_slice_t name)
{
    return (kind != NULL) && amark_slice_equal(amark_node_kind_get_name(kind), name);
}

/* node の種別の名前が name か（node が NULL なら偽） */
static bool table_node_has_kind(const amark_node_t *node, amark_slice_t name)
{
    return (node != NULL) && table_kind_has_name(amark_node_get_kind(node), name);
}

/* table の子の判定: table_row だけを受け入れる */
static bool table_can_contain(const amark_node_kind_t *parent, const amark_node_kind_t *child, void *user_data)
{
    (void)parent;
    (void)user_data;

    return table_kind_has_name(child, table_row_kind_name);
}

/* table_row の子の判定: table_cell だけを受け入れる */
static bool table_row_can_contain(const amark_node_kind_t *parent, const amark_node_kind_t *child, void *user_data)
{
    (void)parent;
    (void)user_data;

    return table_kind_has_name(child, table_cell_kind_name);
}

static const amark_node_kind_desc_t table_node_kinds[] = {
    {
        TABLE_KIND_SLICE(AMARK_SYNTAX_TABLE_KIND_NAME), /* name */
        AMARK_NODE_CATEGORY_BLOCK,                      /* category */
        AMARK_NODE_CONTENT_CUSTOM,                      /* content */
        false,                                          /* requires_explicit_parent */
        table_can_contain,                              /* can_contain */
        NULL,                                           /* destroy_data */
        NULL                                            /* user_data */
    },
    {
        TABLE_KIND_SLICE(AMARK_SYNTAX_TABLE_ROW_KIND_NAME), /* name */
        AMARK_NODE_CATEGORY_BLOCK,                          /* category */
        AMARK_NODE_CONTENT_CUSTOM,                          /* content */
        true,                                               /* requires_explicit_parent */
        table_row_can_contain,                              /* can_contain */
        NULL,                                               /* destroy_data */
        NULL                                                /* user_data */
    },
    {
        TABLE_KIND_SLICE(AMARK_SYNTAX_TABLE_CELL_KIND_NAME), /* name */
        AMARK_NODE_CATEGORY_BLOCK,                           /* category */
        AMARK_NODE_CONTENT_INLINES,                          /* content */
        true,                                                /* requires_explicit_parent */
        NULL,                                                /* can_contain */
        NULL, /* destroy_data（揃えは静的な番兵なので解放しない） */
        NULL  /* user_data */
    }};

/* ---- セルの揃えの符号化 ---- */

/*
 * 揃えの番兵。添字は (揃え - AMARK_SYNTAX_TABLE_ALIGN_LEFT)。書き換えず、アドレスだけを付随データとして使う
 */
static const char table_alignment_sentinels[3] = {'l', 'r', 'c'};

/* alignment が列挙の範囲内か */
static bool table_alignment_is_valid(amark_syntax_table_alignment_t alignment)
{
    return (unsigned int)alignment <= (unsigned int)AMARK_SYNTAX_TABLE_ALIGN_CENTER;
}

/* 揃えを付随データに符号化する（NONE は NULL）。alignment は範囲内であること */
static void *table_alignment_encode(amark_syntax_table_alignment_t alignment)
{
    if (alignment == AMARK_SYNTAX_TABLE_ALIGN_NONE)
    {
        return NULL;
    }

    return (void *)&table_alignment_sentinels[(unsigned int)alignment - (unsigned int)AMARK_SYNTAX_TABLE_ALIGN_LEFT];
}

/* 付随データから揃えを復号する。番兵以外は NONE */
static amark_syntax_table_alignment_t table_alignment_decode(const void *data)
{
    if (data == (const void *)&table_alignment_sentinels[0])
    {
        return AMARK_SYNTAX_TABLE_ALIGN_LEFT;
    }

    if (data == (const void *)&table_alignment_sentinels[1])
    {
        return AMARK_SYNTAX_TABLE_ALIGN_RIGHT;
    }

    if (data == (const void *)&table_alignment_sentinels[2])
    {
        return AMARK_SYNTAX_TABLE_ALIGN_CENTER;
    }

    return AMARK_SYNTAX_TABLE_ALIGN_NONE;
}

/* ---- ブロック構文 ---- */

/* 空セルの補完の予算の最小値（要件 12.3） */
#define TABLE_MIN_AUTOFILL 65536u

/* 区切り行の字下げの上限（これ以上は字下げコードか段落の続き） */
#define TABLE_MAX_INDENT 3u

/* 解析ごとの状態（補完の予算） */
typedef struct table_parse_state
{
    size_t autofilled; /* 補った空セルの数 */
    size_t bytes_read; /* 表の行として読んだバイト数 */
} table_parse_state_t;

/* ブロックごとの状態。alignments と spans は同じ確保の中で、この構造体の直後に置く */
typedef struct table_block_state
{
    size_t columns;                        /* 列数（1 以上） */
    const amark_node_kind_t *row_kind;     /* table_row */
    const amark_node_kind_t *cell_kind;    /* table_cell */
    amark_syntax_table_cell_span_t *spans; /* 1 行のセルの範囲（columns 個） */
    unsigned char *alignments;             /* 列の揃え（columns 個、amark_syntax_table_alignment_t の値） */
} table_block_state_t;

static amark_error_t table_start(amark_block_context_t *ctx, void *user_data, amark_block_start_result_t *result);
static amark_error_t table_continue(amark_block_context_t *ctx, amark_node_t *node, void *state, void *user_data,
                                    amark_block_continue_result_t *result);
static amark_error_t table_finalize(amark_block_context_t *ctx, amark_node_t *node, void *state, amark_slice_t content,
                                    void *user_data);
static void table_destroy_state(void *state, void *user_data);

static const amark_block_syntax_t table_syntax = {
    {"table", sizeof("table") - 1}, /* name */
    90,                             /* priority */
    "|-:",                          /* start_chars */
    AMARK_BLOCK_CONTENT_INLINE,     /* content */
    0u,                             /* flags（遅延継続を受け付けない） */
    table_start,                    /* start */
    table_continue,                 /* continue_line */
    table_finalize,                 /* finalize */
    NULL,                           /* can_contain */
    NULL,                           /* record_blank */
    table_destroy_state,            /* destroy_state */
    NULL                            /* user_data */
};

/* 現在の位置から行末まで */
static amark_slice_t table_line_rest(const amark_block_context_t *ctx)
{
    amark_slice_t line = amark_block_context_get_line(ctx);
    size_t offset = amark_block_context_get_offset(ctx);

    return amark_slice_make(line.data + offset, line.len - offset);
}

/* ブロックの状態を columns 列で作る（揃えと範囲の配列を同じ確保に置く）。確保に失敗すれば NULL */
static table_block_state_t *table_block_state_create(size_t columns)
{
    size_t per_column = sizeof(amark_syntax_table_cell_span_t) + 1u;
    table_block_state_t *state;

    if (columns > ((SIZE_MAX - sizeof(table_block_state_t)) / per_column))
    {
        return NULL;
    }

    state = (table_block_state_t *)amark_malloc(sizeof(table_block_state_t) + (columns * per_column));
    if (state == NULL)
    {
        return NULL;
    }

    state->columns = columns;
    state->row_kind = NULL;
    state->cell_kind = NULL;
    /* 構造体の直後は size_t の境界に揃っており、範囲の配列（size_t の組）を置ける */
    state->spans = (amark_syntax_table_cell_span_t *)(void *)(state + 1);
    state->alignments = (unsigned char *)(void *)(state->spans + columns);

    return state;
}

static void table_destroy_state(void *state, void *user_data)
{
    (void)user_data;

    amark_free(state);
}

/*
 * 開始の判定。段落を中断する位置の字下げ 3 以下の区切り行で、段落の最後の行のセルの数が等しければ、その行を
 * 引き取って表を開き、LINE_DONE を返す
 */
static amark_error_t table_start(amark_block_context_t *ctx, void *user_data, amark_block_start_result_t *result)
{
    table_parse_state_t *parse = (table_parse_state_t *)amark_block_context_get_state(ctx);
    const amark_extension_t *ext = amark_block_context_get_extension(ctx);
    table_block_state_t *state;
    amark_node_t *node = NULL;
    amark_slice_t line;
    amark_slice_t delimiter;
    amark_slice_t header;
    size_t line_count = 0;
    size_t columns;
    amark_error_t err;

    (void)user_data;

    *result = AMARK_BLOCK_START_NONE;

    if (!amark_block_context_interrupts_paragraph(ctx) || (amark_block_context_get_indent(ctx) > TABLE_MAX_INDENT))
    {
        return AMARK_OK;
    }

    line = amark_block_context_get_line(ctx);
    delimiter = amark_slice_make(line.data + amark_block_context_get_first_nonspace(ctx),
                                 line.len - amark_block_context_get_first_nonspace(ctx));
    columns = amark_syntax_table_scan_delimiter_row(delimiter, NULL, 0);
    if (columns == 0)
    {
        return AMARK_OK;
    }

    err = amark_block_context_get_paragraph(ctx, &line_count);
    if ((err != AMARK_OK) || (line_count == 0))
    {
        return err;
    }

    header = amark_block_context_get_paragraph_line(ctx, line_count - 1);
    if (amark_syntax_table_split_row(header, NULL, 0) != columns)
    {
        return AMARK_OK;
    }

    state = table_block_state_create(columns);
    if (state == NULL)
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    (void)amark_syntax_table_scan_delimiter_row(delimiter, state->alignments, columns);
    state->row_kind = amark_extension_find_kind(ext, table_row_kind_name);
    state->cell_kind = amark_extension_find_kind(ext, table_cell_kind_name);

    err = amark_node_create_with_kind(amark_extension_find_kind(ext, table_kind_name), &node);
    if (err != AMARK_OK)
    {
        table_destroy_state(state, NULL);
        return err;
    }

    parse->bytes_read += header.len + delimiter.len;

    *result = AMARK_BLOCK_START_LINE_DONE;

    return amark_block_context_open_from_paragraph(ctx, &table_syntax, node, state, line_count - 1);
}

/*
 * 継続の判定。空行と、空セルを補うと予算を超える行では継続しない。それ以外は予算の使用量と読んだバイト数に
 * 足して、位置を進めずに継続する
 */
static amark_error_t table_continue(amark_block_context_t *ctx, amark_node_t *node, void *state, void *user_data,
                                    amark_block_continue_result_t *result)
{
    table_parse_state_t *parse = (table_parse_state_t *)amark_block_context_get_state(ctx);
    const table_block_state_t *block = (const table_block_state_t *)state;
    amark_slice_t rest;
    size_t cells;
    size_t missing = 0;
    size_t autofilled;
    size_t bytes_read;

    (void)node;
    (void)user_data;

    *result = AMARK_BLOCK_CONTINUE_NO;

    if (amark_block_context_is_blank(ctx))
    {
        return AMARK_OK;
    }

    rest = table_line_rest(ctx);
    cells = amark_syntax_table_split_row(rest, NULL, 0);
    if (cells < block->columns)
    {
        missing = block->columns - cells;
    }

    /* どちらも入力の長さ（と列数）を超えないので桁あふれしない */
    autofilled = parse->autofilled + missing;
    bytes_read = parse->bytes_read + rest.len;
    if (autofilled > ((bytes_read > TABLE_MIN_AUTOFILL) ? bytes_read : TABLE_MIN_AUTOFILL))
    {
        return AMARK_OK;
    }

    parse->autofilled = autofilled;
    parse->bytes_read = bytes_read;
    *result = AMARK_BLOCK_CONTINUE_YES;

    return AMARK_OK;
}

/* kind のノードを作って parent の最後の子にし、*child に書く */
static amark_error_t table_append_new(amark_node_t *parent, const amark_node_kind_t *kind, amark_node_t **child)
{
    amark_node_t *node = NULL;
    amark_error_t err;

    err = amark_node_create_with_kind(kind, &node);
    if (err != AMARK_OK)
    {
        return err;
    }

    err = amark_node_append_child(parent, node);
    if (err != AMARK_OK)
    {
        amark_node_destroy(node);
        return err;
    }

    *child = node;

    return AMARK_OK;
}

/*
 * 表 table に 1 行 line の table_row を足す。列数ぶんのセルを作り（足りなければ空のセル、超過は捨てる）、揃えを
 * 設定し、`\|` を戻した内容をインライン対象として登録する。cell_content は作業用のバッファ
 */
static amark_error_t table_add_row(amark_block_context_t *ctx, amark_node_t *table, const table_block_state_t *state,
                                   amark_slice_t line, amark_buffer_t *cell_content)
{
    amark_node_t *row = NULL;
    amark_node_t *cell = NULL;
    size_t cells;
    size_t i;
    amark_error_t err;

    err = table_append_new(table, state->row_kind, &row);
    if (err != AMARK_OK)
    {
        return err;
    }

    cells = amark_syntax_table_split_row(line, state->spans, state->columns);

    for (i = 0; i < state->columns; i++)
    {
        const amark_syntax_table_cell_span_t *span = &state->spans[i];

        err = table_append_new(row, state->cell_kind, &cell);
        if (err == AMARK_OK)
        {
            err =
                amark_node_set_data(cell, table_alignment_encode((amark_syntax_table_alignment_t)state->alignments[i]));
        }

        if ((err == AMARK_OK) && (i < cells) && (span->end > span->start))
        {
            amark_buffer_clear(cell_content);
            err = amark_syntax_table_unescape_cell(amark_slice_make(line.data + span->start, span->end - span->start),
                                                   cell_content);
            if (err == AMARK_OK)
            {
                err = amark_block_context_add_inline_target(ctx, cell, amark_buffer_as_slice(cell_content));
            }
        }

        if (err != AMARK_OK)
        {
            return err;
        }
    }

    return AMARK_OK;
}

/*
 * クローズ時の処理。内容の各行（1 行目がヘッダ行）から行とセルを作ってセルをインライン対象に登録し、最後に
 * 表自身のインライン内容を空にする（content はそれで無効になるので最後に呼ぶ）
 */
static amark_error_t table_finalize(amark_block_context_t *ctx, amark_node_t *node, void *state, amark_slice_t content,
                                    void *user_data)
{
    const table_block_state_t *block = (const table_block_state_t *)state;
    amark_buffer_t cell_content;
    size_t start = 0;
    size_t end;
    amark_error_t err = AMARK_OK;

    (void)user_data;

    amark_buffer_init(&cell_content);

    while ((err == AMARK_OK) && (start <= content.len))
    {
        end = start;
        while ((end < content.len) && (content.data[end] != '\n'))
        {
            end++;
        }

        err = table_add_row(ctx, node, block, amark_slice_make(content.data + start, end - start), &cell_content);
        start = end + 1;
    }

    amark_buffer_deinit(&cell_content);

    if (err != AMARK_OK)
    {
        return err;
    }

    return amark_block_context_set_inline_content(ctx, amark_slice_make(NULL, 0));
}

/* 解析ごとの状態（補完の予算）を作る */
static amark_error_t table_state_create(void **state, void *user_data)
{
    table_parse_state_t *parse;

    (void)user_data;

    parse = (table_parse_state_t *)amark_malloc(sizeof(*parse));
    if (parse == NULL)
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    parse->autofilled = 0;
    parse->bytes_read = 0;
    *state = parse;

    return AMARK_OK;
}

static void table_state_destroy(void *state, void *user_data)
{
    (void)user_data;

    amark_free(state);
}

/* ---- 拡張 ---- */

static const amark_block_syntax_t *const table_block_syntaxes[] = {&table_syntax};

static const amark_extension_desc_t table_desc = {
    {AMARK_SYNTAX_TABLE_NAME, sizeof(AMARK_SYNTAX_TABLE_NAME) - 1}, /* name */
    table_node_kinds,                                               /* node_kinds */
    sizeof(table_node_kinds) / sizeof(table_node_kinds[0]),         /* node_kind_count */
    table_block_syntaxes,                                           /* block_syntaxes */
    sizeof(table_block_syntaxes) / sizeof(table_block_syntaxes[0]), /* block_syntax_count */
    NULL,                                                           /* inline_syntaxes */
    0,                                                              /* inline_syntax_count */
    NULL,                                                           /* paragraph_processors */
    0,                                                              /* paragraph_processor_count */
    NULL,                                                           /* postprocessors */
    0,                                                              /* postprocessor_count */
    table_state_create,                                             /* state_create */
    table_state_destroy,                                            /* state_destroy */
    NULL                                                            /* user_data */
};

amark_error_t amark_syntax_table_create(amark_extension_t **ext)
{
    if (ext == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    return amark_extension_create(&table_desc, ext);
}

/* ---- アクセサ（amark/syntax_node.h） ---- */

/* table（種別 table であること）のヘッダ行。行がなければ NULL */
static amark_node_t *table_header_row(const amark_node_t *table)
{
    return amark_node_get_first_child(table);
}

/* row の column 番目（0 始まり）のセル。なければ NULL */
static amark_node_t *table_row_cell_at(const amark_node_t *row, size_t column)
{
    amark_node_t *cell = amark_node_get_first_child(row);

    while ((cell != NULL) && (column > 0))
    {
        cell = amark_node_get_next(cell);
        column--;
    }

    return cell;
}

amark_syntax_table_alignment_t amark_syntax_table_cell_get_alignment(const amark_node_t *cell)
{
    if (!table_node_has_kind(cell, table_cell_kind_name))
    {
        return AMARK_SYNTAX_TABLE_ALIGN_NONE;
    }

    return table_alignment_decode(amark_node_get_data(cell));
}

amark_error_t amark_syntax_table_cell_set_alignment(amark_node_t *cell, amark_syntax_table_alignment_t alignment)
{
    if (!table_node_has_kind(cell, table_cell_kind_name) || !table_alignment_is_valid(alignment))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    return amark_node_set_data(cell, table_alignment_encode(alignment));
}

bool amark_syntax_table_row_is_header(const amark_node_t *row)
{
    return table_node_has_kind(row, table_row_kind_name) &&
           table_node_has_kind(amark_node_get_parent(row), table_kind_name) && (amark_node_get_previous(row) == NULL);
}

size_t amark_syntax_table_get_column_count(const amark_node_t *table)
{
    amark_node_t *cell;
    size_t count = 0;

    if (!table_node_has_kind(table, table_kind_name))
    {
        return 0;
    }

    for (cell = amark_node_get_first_child(table_header_row(table)); cell != NULL; cell = amark_node_get_next(cell))
    {
        count++;
    }

    return count;
}

amark_syntax_table_alignment_t amark_syntax_table_get_column_alignment(const amark_node_t *table, size_t column)
{
    if (!table_node_has_kind(table, table_kind_name))
    {
        return AMARK_SYNTAX_TABLE_ALIGN_NONE;
    }

    return amark_syntax_table_cell_get_alignment(table_row_cell_at(table_header_row(table), column));
}

amark_error_t amark_syntax_table_set_column_alignment(amark_node_t *table, size_t column,
                                                      amark_syntax_table_alignment_t alignment)
{
    amark_node_t *row;
    amark_node_t *cell;
    amark_error_t err;

    if (!table_node_has_kind(table, table_kind_name) || !table_alignment_is_valid(alignment) ||
        (table_row_cell_at(table_header_row(table), column) == NULL))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    /* 検証を終えた後は失敗しない（番兵の設定は確保せず、後片付け関数もない） */
    for (row = amark_node_get_first_child(table); row != NULL; row = amark_node_get_next(row))
    {
        cell = table_row_cell_at(row, column);
        if (cell != NULL)
        {
            err = amark_syntax_table_cell_set_alignment(cell, alignment);
            if (err != AMARK_OK)
            {
                return err;
            }
        }
    }

    return AMARK_OK;
}
