/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 規則: 区切り線（CommonMark 0.31.2 の 4.1 Thematic breaks）。拡張名は AMARK_SYNTAX_THEMATIC_BREAK_NAME。
 * 記述子は本ソースの静的な定数であり、新しいノード種別を宣言せず、user_data を使わない。
 *
 * 開始（要件 5.1）: 字下げ 3 以下で、行の残りが同じ文字（`*`、`-`、`_`）3 個以上とスペース・タブだけなら
 * THEMATIC_BREAK を開き、行全体を処理済みとする（LINE_DONE）。Setext 見出しの下線との優先は方言の優先順位
 * （Setext 見出し 50 が区切り線 60 より先）で決まる。次の行では継続せず（continue_line は NULL）、空行を
 * 「最後の行が空行」として記録しない（record_blank は偽）。
 *
 * 不成立の位置の記憶（要件 9.1）: 1 行に `- - - … a` のようにリストの記号を並べると、入れ子の段ごとに行の残りを
 * 調べて二乗になる（cmark の thematic_break_kill_pos と同じ問題）。そこで解析ごとの状態に、最後に不成立だった
 * 走査の止まった位置 stop（行の中の位置）と、そのときの文字 marker と、stop の文字 blocker（marker でも
 * スペース・タブでもない）を記憶する。後の開始の位置 p が stop より前で、p の文字が marker、stop の文字が
 * blocker なら、p からの走査も stop までに必ず不成立になるので走査しない。この判定は今の行の 2 文字だけで
 * 決まるため、記憶が前の行のものでも正しい（行の識別を必要としない）。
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

/* 区切り線に必要な同じ文字の最小の個数 */
#define AMARK_SYNTAX_THEMATIC_BREAK_MIN_CHARS 3u

static amark_error_t thematic_break_start(amark_block_context_t *ctx, void *user_data,
                                          amark_block_start_result_t *result);
static bool thematic_break_record_blank(const amark_node_t *node, void *state, void *user_data);
static amark_error_t thematic_break_state_create(void **state, void *user_data);
static void thematic_break_state_destroy(void *state, void *user_data);

/* 解析ごとの状態: 最後に不成立だった走査の記憶 */
typedef struct thematic_break_memo
{
    bool valid;   /* 記憶があるか */
    size_t stop;  /* 走査が止まった行の中の位置 */
    char marker;  /* その走査の文字 */
    char blocker; /* stop の文字（marker でもスペース・タブでもない） */
} thematic_break_memo_t;

static const amark_block_syntax_t thematic_break_syntax = {
    {"thematic_break", sizeof("thematic_break") - 1}, /* name */
    60,                                               /* priority */
    "*-_",                                            /* start_chars */
    AMARK_BLOCK_CONTENT_NONE,                         /* content */
    0u,                                               /* flags */
    thematic_break_start,                             /* start */
    NULL,                                             /* continue_line */
    NULL,                                             /* finalize */
    NULL,                                             /* can_contain */
    thematic_break_record_blank,                      /* record_blank */
    NULL,                                             /* destroy_state */
    NULL                                              /* user_data */
};

/*
 * rest（最初の空白でない文字から行末まで）が区切り線の行なら真。偽のとき、marker でもスペース・タブでもない
 * 文字で止まったなら *stop にその rest の中の位置を書き、そうでなければ（記号でない先頭、個数の不足）rest.len を
 * 書く
 */
static bool thematic_break_line(amark_slice_t rest, size_t *stop)
{
    size_t count = 0;
    size_t i;
    char marker;

    *stop = rest.len;

    if (rest.len == 0)
    {
        return false;
    }

    marker = rest.data[0];
    if ((marker != '*') && (marker != '-') && (marker != '_'))
    {
        return false;
    }

    for (i = 0; i < rest.len; i++)
    {
        char c = rest.data[i];

        if (c == marker)
        {
            count++;
        }
        else if ((c != ' ') && (c != '\t'))
        {
            *stop = i;
            return false;
        }
    }

    return (count >= AMARK_SYNTAX_THEMATIC_BREAK_MIN_CHARS);
}

/*
 * 行 line の位置 offset から始まる行の残りが区切り線の行か。記憶 memo で不成立が分かるなら走査せず偽を返し、
 * 走査して不成立なら記憶を更新する
 */
static bool thematic_break_line_at(thematic_break_memo_t *memo, amark_slice_t line, size_t offset)
{
    amark_slice_t rest;
    size_t stop;

    if (offset >= line.len)
    {
        return false;
    }

    if (memo->valid && (offset < memo->stop) && (memo->stop < line.len) && (line.data[offset] == memo->marker) &&
        (line.data[memo->stop] == memo->blocker))
    {
        return false;
    }

    rest = amark_slice_make(line.data + offset, line.len - offset);
    if (thematic_break_line(rest, &stop))
    {
        return true;
    }

    if (stop < rest.len)
    {
        memo->valid = true;
        memo->stop = offset + stop;
        memo->marker = rest.data[0];
        memo->blocker = rest.data[stop];
    }

    return false;
}

/* 開始の判定。字下げ 3 以下の区切り線の行なら THEMATIC_BREAK を開いて LINE_DONE を返す */
static amark_error_t thematic_break_start(amark_block_context_t *ctx, void *user_data,
                                          amark_block_start_result_t *result)
{
    amark_node_t *node = NULL;
    amark_error_t err;

    (void)user_data;

    *result = AMARK_BLOCK_START_NONE;

    if (amark_block_context_get_indent(ctx) >= 4)
    {
        return AMARK_OK;
    }

    amark_block_context_skip_to_nonspace(ctx);
    if (!thematic_break_line_at((thematic_break_memo_t *)amark_block_context_get_state(ctx),
                                amark_block_context_get_line(ctx), amark_block_context_get_offset(ctx)))
    {
        return AMARK_OK;
    }

    err = amark_node_create(AMARK_NODE_THEMATIC_BREAK, &node);
    if (err != AMARK_OK)
    {
        return err;
    }

    *result = AMARK_BLOCK_START_LINE_DONE;

    return amark_block_context_open(ctx, &thematic_break_syntax, node, NULL);
}

/* 空行を「最後の行が空行」として記録しない */
static bool thematic_break_record_blank(const amark_node_t *node, void *state, void *user_data)
{
    (void)node;
    (void)state;
    (void)user_data;

    return false;
}

/* 解析ごとの状態の生成（固定長の構造体） */
static amark_error_t thematic_break_state_create(void **state, void *user_data)
{
    thematic_break_memo_t *memo;

    (void)user_data;

    memo = (thematic_break_memo_t *)amark_malloc(sizeof(*memo));
    if (memo == NULL)
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    memo->valid = false;
    memo->stop = 0;
    memo->marker = '\0';
    memo->blocker = '\0';
    *state = memo;

    return AMARK_OK;
}

/* 解析ごとの状態の後片付け */
static void thematic_break_state_destroy(void *state, void *user_data)
{
    (void)user_data;

    amark_free(state);
}

static const amark_block_syntax_t *const thematic_break_block_syntaxes[] = {&thematic_break_syntax};

static const amark_extension_desc_t thematic_break_desc = {
    {AMARK_SYNTAX_THEMATIC_BREAK_NAME, sizeof(AMARK_SYNTAX_THEMATIC_BREAK_NAME) - 1}, /* name */
    NULL,                                                                             /* node_kinds */
    0,                                                                                /* node_kind_count */
    thematic_break_block_syntaxes,                                                    /* block_syntaxes */
    sizeof(thematic_break_block_syntaxes) / sizeof(thematic_break_block_syntaxes[0]), /* block_syntax_count */
    NULL,                                                                             /* inline_syntaxes */
    0,                                                                                /* inline_syntax_count */
    NULL,                                                                             /* paragraph_processors */
    0,                                                                                /* paragraph_processor_count */
    NULL,                                                                             /* postprocessors */
    0,                                                                                /* postprocessor_count */
    thematic_break_state_create,                                                      /* state_create */
    thematic_break_state_destroy,                                                     /* state_destroy */
    NULL                                                                              /* user_data */
};

amark_error_t amark_syntax_thematic_break_create(amark_extension_t **ext)
{
    if (ext == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    return amark_extension_create(&thematic_break_desc, ext);
}
