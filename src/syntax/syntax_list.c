/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 規則: リストとリスト項目（CommonMark 0.31.2 の 5.2 List items、5.3 Lists）。拡張名は AMARK_SYNTAX_LIST_NAME。
 * 記述子は本ソースの静的な定数であり、新しいノード種別を宣言せず、user_data を使わない。
 * 構文 2 つを持つ: `list_item`（開始あり、子のブロックを持つ ITEM）と `list`（開始なし、項目の開始からだけ
 * 開かれる LIST）。
 *
 * 項目の開始（要件 4.2〜4.4、4.6）: 字下げ 3 以下の箇条書きの記号（`-` `+` `*`）、または 1〜9 桁の数字と `.` か
 * `)` の後に空白か行末が続けば項目とする。段落を中断する位置では、記号の後が空白だけの項目と開始番号が 1 以外の
 * 番号付きの項目を開始しない。記号の後の空白の桁 n を先読みし、n が 5 以上・0・空白の後が行末のいずれかなら
 * 内容の桁を記号の幅 + 1（空白があれば 1 桁だけ読み進める）、それ以外は記号の幅 + n とする。追加先が
 * この規則の開いているリストで、種別・箇条書きの文字・区切り文字が一致すれば項目だけを開き、そうでなければ
 * LIST（種別と開始番号）を開いてから ITEM を開く（一致しないリストは parser-core の open が閉じる）。
 *
 * 項目の継続（要件 4.7）: 空行なら、子がなければ継続せず（項目は高々 1 つの空行で始まれる）、子があれば最初の
 * 空白でない位置まで読み進めて継続する。空行でなければ、字下げが継続に必要な桁（記号の前の字下げ + 内容の桁）
 * 以上ならその桁を読み進めて継続し、それ以外は継続しない（遅延継続はエンジンが扱う）。子がなくこの行で開いた
 * 項目は空行を「最後の行が空行」として記録しない。リストは常に継続する（位置を進めない）。
 *
 * リストの記録（拡張の解析状態）: 開いているリストの {ノード, 種別, 箇条書きの文字, 区切り文字} のスタック。
 * LIST を開いたときに積み、LIST の finalize で除く。ノードには区切り文字を持たせない。
 *
 * リストのクローズ（要件 4.5）: 項目の間、または項目の直接の子の間に空行があれば loose、なければ tight を設定する
 * （末尾の空行は LIST / ITEM の最後の子へ下りながら調べる）。
 */
#include "syntax/syntax_internal.h"

#include <amark/block_syntax.h>
#include <amark/error.h>
#include <amark/extension.h>
#include <amark/memory.h>
#include <amark/node.h>
#include <amark/node_kind.h>
#include <amark/slice.h>
#include <amark/syntax.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* 記号の前の字下げの上限（これを超えると項目でない） */
#define AMARK_SYNTAX_LIST_MAX_INDENT 3u

/* 開始番号の最大の桁数 */
#define AMARK_SYNTAX_LIST_MAX_DIGITS 9u

/* 記号の後の空白がこの桁数以上なら、内容の桁は記号の幅 + 1（残りの空白は内容の字下げ） */
#define AMARK_SYNTAX_LIST_MAX_PADDING 5u

/* 開いているリストの記録 */
typedef struct list_record
{
    const amark_node_t *node;    /* LIST のノード */
    amark_node_list_type_t type; /* 箇条書きか番号付きか */
    char marker;                 /* 箇条書きの文字（`-` `+` `*`）または区切り文字（`.` `)`） */
} list_record_t;

/* 拡張の解析状態: 開いているリストの記録のスタック（空の間は records が NULL で count が 0） */
typedef struct list_parse_state
{
    list_record_t *records;
    size_t count;
    size_t capacity;
} list_parse_state_t;

/* 項目のブロックの状態 */
typedef struct list_item_state
{
    size_t required_columns; /* 継続に必要な桁（記号の前の字下げ + 内容の桁） */
    bool opened_this_line;   /* 開始の行の間だけ真（継続判定の最初で偽にする） */
} list_item_state_t;

/* 読み取った記号 */
typedef struct list_marker
{
    amark_node_list_type_t type;
    char marker;    /* 箇条書きの文字または区切り文字 */
    uint32_t start; /* 番号付きの開始番号 */
    size_t width;   /* 記号のバイト数（= 桁数） */
} list_marker_t;

static amark_error_t list_item_start(amark_block_context_t *ctx, void *user_data, amark_block_start_result_t *result);
static amark_error_t list_item_continue(amark_block_context_t *ctx, amark_node_t *node, void *state, void *user_data,
                                        amark_block_continue_result_t *result);
static bool list_item_record_blank(const amark_node_t *node, void *state, void *user_data);
static void list_item_destroy_state(void *state, void *user_data);
static amark_error_t list_continue(amark_block_context_t *ctx, amark_node_t *node, void *state, void *user_data,
                                   amark_block_continue_result_t *result);
static amark_error_t list_finalize(amark_block_context_t *ctx, amark_node_t *node, void *state, amark_slice_t content,
                                   void *user_data);
static amark_error_t list_state_create(void **state, void *user_data);
static void list_state_destroy(void *state, void *user_data);

static const amark_block_syntax_t list_item_syntax = {
    {"list_item", sizeof("list_item") - 1}, /* name */
    70,                                     /* priority */
    "*+-0123456789",                        /* start_chars */
    AMARK_BLOCK_CONTENT_BLOCKS,             /* content */
    0u,                                     /* flags */
    list_item_start,                        /* start */
    list_item_continue,                     /* continue_line */
    NULL,                                   /* finalize */
    NULL,                                   /* can_contain */
    list_item_record_blank,                 /* record_blank */
    list_item_destroy_state,                /* destroy_state */
    NULL                                    /* user_data */
};

/* 開始の判定を持たない（項目の開始からだけ開かれる）。優先順位は使われない */
static const amark_block_syntax_t list_syntax = {
    {"list", sizeof("list") - 1}, /* name */
    70,                           /* priority */
    NULL,                         /* start_chars */
    AMARK_BLOCK_CONTENT_BLOCKS,   /* content */
    0u,                           /* flags */
    NULL,                         /* start */
    list_continue,                /* continue_line */
    list_finalize,                /* finalize */
    NULL,                         /* can_contain */
    NULL,                         /* record_blank */
    NULL,                         /* destroy_state */
    NULL                          /* user_data */
};

/*
 * 現在位置（最初の空白でない文字）から項目の記号を読む。記号の後が空白・タブ・行末なら *marker に書いて真を
 * 返す。位置は変えない
 */
static bool list_read_marker(const amark_block_context_t *ctx, list_marker_t *marker)
{
    amark_slice_t rest = amark_syntax_rest_of_line(ctx);
    size_t width;

    if (rest.len == 0)
    {
        return false;
    }

    if ((rest.data[0] == '-') || (rest.data[0] == '+') || (rest.data[0] == '*'))
    {
        marker->type = AMARK_NODE_LIST_BULLET;
        marker->marker = rest.data[0];
        marker->start = 1u;
        width = 1;
    }
    else
    {
        uint32_t start = 0;
        size_t digits = 0;

        while ((digits < rest.len) && (rest.data[digits] >= '0') && (rest.data[digits] <= '9'))
        {
            if (digits >= AMARK_SYNTAX_LIST_MAX_DIGITS)
            {
                return false;
            }

            start = (start * 10u) + (uint32_t)(rest.data[digits] - '0');
            digits++;
        }

        if ((digits == 0) || (digits >= rest.len) || ((rest.data[digits] != '.') && (rest.data[digits] != ')')))
        {
            return false;
        }

        marker->type = AMARK_NODE_LIST_ORDERED;
        marker->marker = rest.data[digits];
        marker->start = start;
        width = digits + 1;
    }

    if ((width < rest.len) && (rest.data[width] != ' ') && (rest.data[width] != '\t'))
    {
        return false;
    }

    marker->width = width;

    return true;
}

/* 追加先 container がリストの記録と一致する（同じ種類の記号の）開いているリストなら真 */
static bool list_container_matches(const list_parse_state_t *lists, const amark_node_t *container,
                                   const list_marker_t *marker)
{
    size_t i;

    if ((container == NULL) || (amark_node_get_type(container) != AMARK_NODE_LIST))
    {
        return false;
    }

    /* 追加先より上の記録は追加先より内側の未一致のリストで、この開始の open で閉じられる */
    for (i = lists->count; i > 0; i--)
    {
        const list_record_t *record = &lists->records[i - 1];

        if (record->node == container)
        {
            return ((record->type == marker->type) && (record->marker == marker->marker));
        }
    }

    return false;
}

/* 記録を 1 つ積めるだけの容量を確保する */
static amark_error_t list_reserve_record(list_parse_state_t *lists)
{
    list_record_t *records;
    size_t capacity;

    if (lists->count < lists->capacity)
    {
        return AMARK_OK;
    }

    capacity = (lists->capacity == 0) ? 4u : (lists->capacity * 2u);
    if (capacity > (SIZE_MAX / sizeof(*records)))
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    records = (list_record_t *)amark_realloc(lists->records, capacity * sizeof(*records));
    if (records == NULL)
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    lists->records = records;
    lists->capacity = capacity;

    return AMARK_OK;
}

/* LIST を開き、記録を積む */
static amark_error_t list_open_list(amark_block_context_t *ctx, list_parse_state_t *lists, const list_marker_t *marker)
{
    amark_node_t *node = NULL;
    amark_error_t err;

    err = list_reserve_record(lists);
    if (err != AMARK_OK)
    {
        return err;
    }

    err = amark_node_create(AMARK_NODE_LIST, &node);
    if (err != AMARK_OK)
    {
        return err;
    }

    err = amark_node_set_list_type(node, marker->type);
    if ((err == AMARK_OK) && (marker->type == AMARK_NODE_LIST_ORDERED))
    {
        err = amark_node_set_list_start(node, marker->start);
    }

    if (err != AMARK_OK)
    {
        amark_node_destroy(node);
        return err;
    }

    err = amark_block_context_open(ctx, &list_syntax, node, NULL);
    if (err != AMARK_OK)
    {
        return err;
    }

    /* 容量は確保済みのため、積むことは失敗しない */
    lists->records[lists->count].node = node;
    lists->records[lists->count].type = marker->type;
    lists->records[lists->count].marker = marker->marker;
    lists->count++;

    return AMARK_OK;
}

/* 開始の判定。項目の記号なら（必要ならリストを開いてから）ITEM を開いて CONTAINER を返す */
static amark_error_t list_item_start(amark_block_context_t *ctx, void *user_data, amark_block_start_result_t *result)
{
    list_parse_state_t *lists = (list_parse_state_t *)amark_block_context_get_state(ctx);
    list_item_state_t *state;
    amark_node_t *item = NULL;
    list_marker_t marker;
    size_t indent;
    size_t spaces;
    size_t content_columns;
    amark_error_t err;

    (void)user_data;

    *result = AMARK_BLOCK_START_NONE;

    indent = amark_block_context_get_indent(ctx);
    if (indent > AMARK_SYNTAX_LIST_MAX_INDENT)
    {
        return AMARK_OK;
    }

    amark_block_context_skip_to_nonspace(ctx);
    if (!list_read_marker(ctx, &marker))
    {
        return AMARK_OK;
    }

    amark_block_context_advance(ctx, marker.width);

    /* 段落の中断: 空の項目と、開始番号が 1 以外の番号付きの項目は開始しない（要件 4.4） */
    if (amark_block_context_interrupts_paragraph(ctx) &&
        (amark_block_context_is_blank(ctx) || ((marker.type == AMARK_NODE_LIST_ORDERED) && (marker.start != 1u))))
    {
        return AMARK_OK;
    }

    /* 内容の桁の決定（要件 4.2） */
    spaces = amark_syntax_peek_space_columns(ctx, AMARK_SYNTAX_LIST_MAX_PADDING);
    if ((spaces >= AMARK_SYNTAX_LIST_MAX_PADDING) || (spaces == 0) || amark_block_context_is_blank(ctx))
    {
        content_columns = marker.width + 1;
        if (spaces > 0)
        {
            amark_block_context_advance_columns(ctx, 1);
        }
    }
    else
    {
        content_columns = marker.width + spaces;
        amark_block_context_advance_columns(ctx, spaces);
    }

    state = (list_item_state_t *)amark_malloc(sizeof(*state));
    if (state == NULL)
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    state->required_columns = indent + content_columns;
    state->opened_this_line = true;

    err = amark_node_create(AMARK_NODE_ITEM, &item);
    if (err != AMARK_OK)
    {
        amark_free(state);
        return err;
    }

    if (!list_container_matches(lists, amark_block_context_get_container(ctx), &marker))
    {
        err = list_open_list(ctx, lists, &marker);
        if (err != AMARK_OK)
        {
            amark_node_destroy(item);
            amark_free(state);
            return err;
        }
    }

    *result = AMARK_BLOCK_START_CONTAINER;

    return amark_block_context_open(ctx, &list_item_syntax, item, state);
}

/* 項目の継続の判定（要件 4.7） */
static amark_error_t list_item_continue(amark_block_context_t *ctx, amark_node_t *node, void *state, void *user_data,
                                        amark_block_continue_result_t *result)
{
    list_item_state_t *item = (list_item_state_t *)state;

    (void)user_data;

    item->opened_this_line = false;

    if (amark_block_context_is_blank(ctx))
    {
        /* 子のない項目は空行で終わる（項目は高々 1 つの空行で始まれる） */
        if (amark_node_get_first_child(node) == NULL)
        {
            *result = AMARK_BLOCK_CONTINUE_NO;
            return AMARK_OK;
        }

        amark_block_context_skip_to_nonspace(ctx);
        *result = AMARK_BLOCK_CONTINUE_YES;
        return AMARK_OK;
    }

    if (amark_block_context_get_indent(ctx) >= item->required_columns)
    {
        amark_block_context_advance_columns(ctx, item->required_columns);
        *result = AMARK_BLOCK_CONTINUE_YES;
        return AMARK_OK;
    }

    *result = AMARK_BLOCK_CONTINUE_NO;

    return AMARK_OK;
}

/* 子がなくこの行で開いた項目は、空行を「最後の行が空行」として記録しない */
static bool list_item_record_blank(const amark_node_t *node, void *state, void *user_data)
{
    const list_item_state_t *item = (const list_item_state_t *)state;

    (void)user_data;

    return !((amark_node_get_first_child(node) == NULL) && item->opened_this_line);
}

/* 項目のブロックの状態を解放する */
static void list_item_destroy_state(void *state, void *user_data)
{
    (void)user_data;

    amark_free(state);
}

/* リストは常に継続する（位置を進めない。項目の継続は項目が判定する） */
static amark_error_t list_continue(amark_block_context_t *ctx, amark_node_t *node, void *state, void *user_data,
                                   amark_block_continue_result_t *result)
{
    (void)ctx;
    (void)node;
    (void)state;
    (void)user_data;

    *result = AMARK_BLOCK_CONTINUE_YES;

    return AMARK_OK;
}

/* node が末尾に空行を持つか。LIST / ITEM なら最後の子へ下りながら記録を調べる（反復） */
static bool list_ends_with_blank(const amark_block_context_t *ctx, const amark_node_t *node)
{
    while (node != NULL)
    {
        amark_node_type_t type;

        if (amark_block_context_ends_with_blank(ctx, node))
        {
            return true;
        }

        type = amark_node_get_type(node);
        if ((type != AMARK_NODE_LIST) && (type != AMARK_NODE_ITEM))
        {
            return false;
        }

        node = amark_node_get_last_child(node);
    }

    return false;
}

/* リストが tight か（要件 4.5）。項目の間または項目の直接の子の間に空行があれば偽 */
static bool list_is_tight(const amark_block_context_t *ctx, const amark_node_t *list)
{
    const amark_node_t *item;

    for (item = amark_node_get_first_child(list); item != NULL; item = amark_node_get_next(item))
    {
        const amark_node_t *next_item = amark_node_get_next(item);
        const amark_node_t *child;

        if ((next_item != NULL) && amark_block_context_ends_with_blank(ctx, item))
        {
            return false;
        }

        for (child = amark_node_get_first_child(item); child != NULL; child = amark_node_get_next(child))
        {
            if (((next_item != NULL) || (amark_node_get_next(child) != NULL)) && list_ends_with_blank(ctx, child))
            {
                return false;
            }
        }
    }

    return true;
}

/* リストのクローズ。tight / loose を設定し、リストの記録を除く */
static amark_error_t list_finalize(amark_block_context_t *ctx, amark_node_t *node, void *state, amark_slice_t content,
                                   void *user_data)
{
    list_parse_state_t *lists = (list_parse_state_t *)amark_block_context_get_state(ctx);
    size_t i;

    (void)state;
    (void)content;
    (void)user_data;

    /* 内側のリストは先に閉じられるため、記録は通常スタックの先頭にある */
    for (i = lists->count; i > 0; i--)
    {
        if (lists->records[i - 1].node == node)
        {
            memmove(&lists->records[i - 1], &lists->records[i], (lists->count - i) * sizeof(lists->records[0]));
            lists->count--;
            break;
        }
    }

    return amark_node_set_list_tight(node, list_is_tight(ctx, node));
}

/* 解析ごとの状態の生成（固定長の構造体。記録の配列は最初に積むときに確保する） */
static amark_error_t list_state_create(void **state, void *user_data)
{
    list_parse_state_t *lists;

    (void)user_data;

    lists = (list_parse_state_t *)amark_malloc(sizeof(*lists));
    if (lists == NULL)
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    lists->records = NULL;
    lists->count = 0;
    lists->capacity = 0;
    *state = lists;

    return AMARK_OK;
}

/* 解析ごとの状態の後片付け */
static void list_state_destroy(void *state, void *user_data)
{
    list_parse_state_t *lists = (list_parse_state_t *)state;

    (void)user_data;

    if (lists == NULL)
    {
        return;
    }

    amark_free(lists->records);
    amark_free(lists);
}

static const amark_block_syntax_t *const list_block_syntaxes[] = {&list_item_syntax, &list_syntax};

static const amark_extension_desc_t list_desc = {
    {AMARK_SYNTAX_LIST_NAME, sizeof(AMARK_SYNTAX_LIST_NAME) - 1}, /* name */
    NULL,                                                         /* node_kinds */
    0,                                                            /* node_kind_count */
    list_block_syntaxes,                                          /* block_syntaxes */
    sizeof(list_block_syntaxes) / sizeof(list_block_syntaxes[0]), /* block_syntax_count */
    NULL,                                                         /* inline_syntaxes */
    0,                                                            /* inline_syntax_count */
    NULL,                                                         /* paragraph_processors */
    0,                                                            /* paragraph_processor_count */
    NULL,                                                         /* postprocessors */
    0,                                                            /* postprocessor_count */
    list_state_create,                                            /* state_create */
    list_state_destroy,                                           /* state_destroy */
    NULL                                                          /* user_data */
};

amark_error_t amark_syntax_list_create(amark_extension_t **ext)
{
    if (ext == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    return amark_extension_create(&list_desc, ext);
}
