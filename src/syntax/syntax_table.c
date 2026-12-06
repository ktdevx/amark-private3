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
 */
#include <amark/error.h>
#include <amark/extension.h>
#include <amark/node.h>
#include <amark/node_kind.h>
#include <amark/slice.h>
#include <amark/syntax.h>
#include <amark/syntax_node.h>

#include <stdbool.h>
#include <stddef.h>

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

/* ---- 拡張 ---- */

static const amark_extension_desc_t table_desc = {
    {AMARK_SYNTAX_TABLE_NAME, sizeof(AMARK_SYNTAX_TABLE_NAME) - 1}, /* name */
    table_node_kinds,                                               /* node_kinds */
    sizeof(table_node_kinds) / sizeof(table_node_kinds[0]),         /* node_kind_count */
    NULL,                                                           /* block_syntaxes */
    0,                                                              /* block_syntax_count */
    NULL,                                                           /* inline_syntaxes */
    0,                                                              /* inline_syntax_count */
    NULL,                                                           /* paragraph_processors */
    0,                                                              /* paragraph_processor_count */
    NULL,                                                           /* postprocessors */
    0,                                                              /* postprocessor_count */
    NULL,                                                           /* state_create */
    NULL,                                                           /* state_destroy */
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
