/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * テスト用の構文（test_syntax.h）。構文の記述子と関数は公開 API だけで書き、静的データとして置く
 * （拡張は構文の記述子を複製せずに保持するため）。構文は CommonMark の規則を簡略化したもので、
 * エンジンの振る舞いを観測できる最小限の判定だけを行う。
 */
#include "support/test_syntax.h"

#include <amark/inline_syntax.h>
#include <amark/memory.h>
#include <amark/node.h>
#include <amark/node_iter.h>
#include <amark/node_kind.h>

#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

/* ---- 記録と状態の数 ---- */

#define TS_LOG_CAPACITY 8192u

static char ts_log[TS_LOG_CAPACITY];
static size_t ts_log_len;

static size_t ts_states_created;
static size_t ts_states_destroyed;
static unsigned ts_next_trace_id;
static size_t ts_definitions_destroyed;

/* 記録の末尾に text[0, len) を追記する（容量を超える分は捨てる） */
static void ts_log_append(const char *text, size_t len)
{
    size_t room = (TS_LOG_CAPACITY - 1u) - ts_log_len;

    if (len > room)
    {
        len = room;
    }

    if (len > 0)
    {
        memcpy(ts_log + ts_log_len, text, len);
        ts_log_len += len;
    }

    ts_log[ts_log_len] = '\0';
}

/* 書式付きで記録に追記する（1 回の追記は 255 バイトまで） */
static void ts_logf(const char *format, ...)
{
    char text[256];
    va_list args;
    int written;

    va_start(args, format);
    written = vsnprintf(text, sizeof(text), format, args);
    va_end(args);

    if (written > 0)
    {
        ts_log_append(text, ((size_t)written < sizeof(text)) ? (size_t)written : (sizeof(text) - 1u));
    }
}

/* インライン構文 probe が番号を振ったインライン対象のノード（test_syntax_log_reset で空にする） */
#define TS_PROBE_BLOCK_CAPACITY 32u

static const amark_node_t *ts_probe_blocks[TS_PROBE_BLOCK_CAPACITY];
static size_t ts_probe_block_count;

/* インライン構文の parse の呼び出し回数（test_syntax_log_reset で 0 にする） */
static size_t ts_inline_calls;

/* デリミタ処理器の match の呼び出し回数（test_syntax_log_reset で 0 にする） */
static size_t ts_delimiter_matches;

/*
 * ブロック構文のコールバック、段落の内容の処理器、後処理、デリミタ処理器の class と create の呼び出し回数
 * （test_syntax_log_reset で 0 にする）
 */
static size_t ts_callbacks;

void test_syntax_log_reset(void)
{
    ts_log_len = 0;
    ts_log[0] = '\0';
    ts_probe_block_count = 0;
    ts_inline_calls = 0;
    ts_delimiter_matches = 0;
    ts_callbacks = 0;
}

size_t test_syntax_inline_call_count(void)
{
    return ts_inline_calls;
}

size_t test_syntax_delimiter_match_count(void)
{
    return ts_delimiter_matches;
}

size_t test_syntax_callback_count(void)
{
    return ts_callbacks;
}

const char *test_syntax_log_get(void)
{
    return ts_log;
}

/* 解析状態の生成と後片付けの数、最後に振った番号、失敗させる拡張の文字（test_syntax_state_reset で戻す） */
static size_t ts_parse_states_created;
static size_t ts_parse_states_destroyed;
static unsigned ts_parse_state_serial;
static char ts_state_fail_tag;
static char ts_post_fail_tag;

void test_syntax_state_reset(void)
{
    ts_states_created = 0;
    ts_states_destroyed = 0;
    ts_next_trace_id = 0;
    ts_definitions_destroyed = 0;
    ts_parse_states_created = 0;
    ts_parse_states_destroyed = 0;
    ts_parse_state_serial = 0;
    ts_state_fail_tag = '\0';
    ts_post_fail_tag = '\0';
}

size_t test_syntax_state_created(void)
{
    return ts_states_created;
}

size_t test_syntax_state_destroyed(void)
{
    return ts_states_destroyed;
}

size_t test_syntax_definitions_destroyed(void)
{
    return ts_definitions_destroyed;
}

/* ブロックの状態（構文ごとに使う項目が異なる） */
typedef struct ts_state
{
    unsigned id;      /* trace の番号 */
    size_t width;     /* 項目の記号と空白の幅（桁） */
    size_t fence_len; /* フェンスの記号の数 */
    size_t indent;    /* フェンスの開きの字下げ（桁） */
} ts_state_t;

/* 状態を作る。確保に失敗すれば NULL */
static ts_state_t *ts_state_create(void)
{
    ts_state_t *state = (ts_state_t *)amark_malloc(sizeof(*state));

    if (state != NULL)
    {
        memset(state, 0, sizeof(*state));
        ts_states_created++;
    }

    return state;
}

static void ts_state_destroy(void *state, void *user_data)
{
    ts_callbacks++;
    (void)user_data;

    amark_free(state);
    ts_states_destroyed++;
}

/* ---- 共通の補助 ---- */

static bool ts_is_space_or_tab(int c)
{
    return (c == ' ') || (c == '\t');
}

/* 現在の位置から行末までの残り */
static amark_slice_t ts_rest(const amark_block_context_t *ctx)
{
    amark_slice_t line = amark_block_context_get_line(ctx);
    size_t offset = amark_block_context_get_offset(ctx);

    return amark_slice_make(line.data + offset, line.len - offset);
}

/* 前後のスペースとタブを除いたスライス */
static amark_slice_t ts_trim(amark_slice_t text)
{
    while ((text.len > 0) && ts_is_space_or_tab(text.data[0]))
    {
        text.data++;
        text.len--;
    }

    while ((text.len > 0) && ts_is_space_or_tab(text.data[text.len - 1]))
    {
        text.len--;
    }

    return text;
}

/* text が needle（NUL 終端）を含むなら true */
static bool ts_contains(amark_slice_t text, const char *needle)
{
    size_t n = strlen(needle);
    size_t i;

    for (i = 0; (i + n) <= text.len; i++)
    {
        if (memcmp(text.data + i, needle, n) == 0)
        {
            return true;
        }
    }

    return false;
}

/* 現在の位置から字下げ 3 桁以下で最初の空白でない文字が c なら true（読み進めない） */
static bool ts_starts_with(const amark_block_context_t *ctx, char c)
{
    amark_slice_t line = amark_block_context_get_line(ctx);
    size_t first = amark_block_context_get_first_nonspace(ctx);

    return (amark_block_context_get_indent(ctx) <= 3) && (first < line.len) && (line.data[first] == c);
}

/* 位置 first から続く文字 c の数 */
static size_t ts_count_run(amark_slice_t line, size_t first, char c)
{
    size_t n = 0;

    while (((first + n) < line.len) && (line.data[first + n] == c))
    {
        n++;
    }

    return n;
}

/*
 * 引用相当の記号: 字下げ 3 桁以下の marker を読み、続く空白 1 桁を読む（タブは部分的に消費される）。
 * 記号でなければ読み進めずに false
 */
static bool ts_container_marker(amark_block_context_t *ctx, char marker)
{
    if (!ts_starts_with(ctx, marker))
    {
        return false;
    }

    amark_block_context_skip_to_nonspace(ctx);
    amark_block_context_advance(ctx, 1);
    if (ts_is_space_or_tab(amark_block_context_peek(ctx)))
    {
        amark_block_context_advance_columns(ctx, 1);
    }

    return true;
}

/*
 * 種別 kind（NULL なら標準種別 type）の新しいノードを syntax のブロックとして開く。ノードの生成に
 * 失敗したら状態を後片付けする（open に渡した後は成否にかかわらずエンジンが引き取る）
 */
static amark_error_t ts_open(amark_block_context_t *ctx, const amark_block_syntax_t *syntax, amark_node_type_t type,
                             const amark_node_kind_t *kind, void *state, amark_node_t **opened)
{
    amark_node_t *node = NULL;
    amark_error_t err;

    err = (kind != NULL) ? amark_node_create_with_kind(kind, &node) : amark_node_create(type, &node);
    if (err != AMARK_OK)
    {
        if ((state != NULL) && (syntax->destroy_state != NULL))
        {
            syntax->destroy_state(state, syntax->user_data);
        }

        return err;
    }

    if (opened != NULL)
    {
        *opened = node;
    }

    return amark_block_context_open(ctx, syntax, node, state);
}

/* ---- 構文の記述子（前方宣言） ---- */

static const amark_block_syntax_t ts_quote;
static const amark_block_syntax_t ts_item;
static const amark_block_syntax_t ts_list;
static const amark_block_syntax_t ts_fence;
static const amark_block_syntax_t ts_indented;
static const amark_block_syntax_t ts_heading;
static const amark_block_syntax_t ts_html;
static const amark_block_syntax_t ts_aside;
static const amark_block_syntax_t ts_trace;
static const amark_block_syntax_t ts_rule;

/* aside と box の種別（test_syntax_add_block_extensions が作った拡張のもの） */
static const amark_node_kind_t *ts_aside_kind;
static const amark_node_kind_t *ts_box_kind;

/* ---- 引用 ---- */

static amark_error_t ts_quote_start(amark_block_context_t *ctx, void *user_data, amark_block_start_result_t *result)
{
    amark_error_t err;

    ts_callbacks++;
    (void)user_data;

    if (!ts_container_marker(ctx, '>'))
    {
        *result = AMARK_BLOCK_START_NONE;
        return AMARK_OK;
    }

    err = ts_open(ctx, &ts_quote, AMARK_NODE_BLOCK_QUOTE, NULL, NULL, NULL);
    *result = AMARK_BLOCK_START_CONTAINER;

    return err;
}

static amark_error_t ts_quote_continue(amark_block_context_t *ctx, amark_node_t *node, void *state, void *user_data,
                                       amark_block_continue_result_t *result)
{
    ts_callbacks++;
    (void)node;
    (void)state;
    (void)user_data;

    *result = ts_container_marker(ctx, '>') ? AMARK_BLOCK_CONTINUE_YES : AMARK_BLOCK_CONTINUE_NO;

    return AMARK_OK;
}

/* 空行を「最後の行が空行」として記録しない（引用とフェンス。record_blank の上書き） */
static bool ts_no_blank(const amark_node_t *node, void *state, void *user_data)
{
    ts_callbacks++;
    (void)node;
    (void)state;
    (void)user_data;

    return false;
}

/* ---- 項目とリスト ---- */

static amark_error_t ts_item_start(amark_block_context_t *ctx, void *user_data, amark_block_start_result_t *result)
{
    size_t start_column = amark_block_context_get_column(ctx);
    amark_node_t *container;
    ts_state_t *state;
    int next;
    amark_error_t err;

    ts_callbacks++;
    (void)user_data;
    *result = AMARK_BLOCK_START_NONE;

    if (!ts_starts_with(ctx, '-'))
    {
        return AMARK_OK;
    }

    amark_block_context_skip_to_nonspace(ctx);
    amark_block_context_advance(ctx, 1);
    next = amark_block_context_peek(ctx);
    if ((next != -1) && !ts_is_space_or_tab(next))
    {
        return AMARK_OK; /* NONE: エンジンが位置を戻す */
    }

    if (next != -1)
    {
        amark_block_context_advance_columns(ctx, 1);
    }

    /* 追加先がリストでなければ、別の拡張のリストの構文で先に開く（1 回の開始で 2 つ） */
    container = amark_block_context_get_container(ctx);
    if (amark_node_get_type(container) != AMARK_NODE_LIST)
    {
        err = ts_open(ctx, &ts_list, AMARK_NODE_LIST, NULL, NULL, NULL);
        if (err != AMARK_OK)
        {
            return err;
        }
    }

    state = ts_state_create();
    if (state == NULL)
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    state->width = amark_block_context_get_column(ctx) - start_column;
    err = ts_open(ctx, &ts_item, AMARK_NODE_ITEM, NULL, state, NULL);
    *result = AMARK_BLOCK_START_CONTAINER;

    return err;
}

static amark_error_t ts_item_continue(amark_block_context_t *ctx, amark_node_t *node, void *state, void *user_data,
                                      amark_block_continue_result_t *result)
{
    const ts_state_t *item = (const ts_state_t *)state;

    ts_callbacks++;
    (void)node;
    (void)user_data;

    if (amark_block_context_is_blank(ctx))
    {
        *result = AMARK_BLOCK_CONTINUE_YES;
    }
    else if (amark_block_context_get_indent(ctx) >= item->width)
    {
        amark_block_context_advance_columns(ctx, item->width);
        *result = AMARK_BLOCK_CONTINUE_YES;
    }
    else
    {
        *result = AMARK_BLOCK_CONTINUE_NO;
    }

    return AMARK_OK;
}

static amark_error_t ts_list_continue(amark_block_context_t *ctx, amark_node_t *node, void *state, void *user_data,
                                      amark_block_continue_result_t *result)
{
    ts_callbacks++;
    (void)ctx;
    (void)node;
    (void)state;
    (void)user_data;

    *result = AMARK_BLOCK_CONTINUE_YES;

    return AMARK_OK;
}

/* node が空行で終わるなら true。リストと項目は最後の子をたどって調べる（深さに比例する再帰を使わない） */
static bool ts_ends_with_blank(const amark_block_context_t *ctx, const amark_node_t *node)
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

/*
 * リストの tight / loose: 最後でない項目が空行で終わるか、項目の子のうち（最後でない項目の子、または
 * 最後でない子の）いずれかが空行で終われば loose
 */
static amark_error_t ts_list_finalize(amark_block_context_t *ctx, amark_node_t *node, void *state,
                                      amark_slice_t content, void *user_data)
{
    const amark_node_t *item;
    const amark_node_t *child;
    bool tight = true;

    ts_callbacks++;
    (void)state;
    (void)content;
    (void)user_data;

    for (item = amark_node_get_first_child(node); (item != NULL) && tight; item = amark_node_get_next(item))
    {
        if ((amark_node_get_next(item) != NULL) && amark_block_context_ends_with_blank(ctx, item))
        {
            tight = false;
        }

        for (child = amark_node_get_first_child(item); (child != NULL) && tight; child = amark_node_get_next(child))
        {
            if (((amark_node_get_next(item) != NULL) || (amark_node_get_next(child) != NULL)) &&
                ts_ends_with_blank(ctx, child))
            {
                tight = false;
            }
        }
    }

    return amark_node_set_list_tight(node, tight);
}

/* ---- フェンス ---- */

static amark_error_t ts_fence_start(amark_block_context_t *ctx, void *user_data, amark_block_start_result_t *result)
{
    amark_slice_t line = amark_block_context_get_line(ctx);
    size_t indent = amark_block_context_get_indent(ctx);
    size_t count;
    amark_slice_t info;
    amark_node_t *node = NULL;
    ts_state_t *state;
    amark_error_t err;

    ts_callbacks++;
    (void)user_data;
    *result = AMARK_BLOCK_START_NONE;

    if (!ts_starts_with(ctx, '`'))
    {
        return AMARK_OK;
    }

    count = ts_count_run(line, amark_block_context_get_first_nonspace(ctx), '`');
    if (count < 3)
    {
        return AMARK_OK;
    }

    amark_block_context_skip_to_nonspace(ctx);
    amark_block_context_advance(ctx, count);
    info = ts_trim(ts_rest(ctx));

    state = ts_state_create();
    if (state == NULL)
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    state->fence_len = count;
    state->indent = indent;
    err = ts_open(ctx, &ts_fence, AMARK_NODE_CODE_BLOCK, NULL, state, &node);
    if ((err == AMARK_OK) && (info.len > 0))
    {
        err = amark_node_set_info(node, info);
    }

    *result = AMARK_BLOCK_START_LINE_DONE;

    return err;
}

static amark_error_t ts_fence_continue(amark_block_context_t *ctx, amark_node_t *node, void *state, void *user_data,
                                       amark_block_continue_result_t *result)
{
    const ts_state_t *fence = (const ts_state_t *)state;
    amark_slice_t line = amark_block_context_get_line(ctx);
    size_t first = amark_block_context_get_first_nonspace(ctx);
    size_t indent = amark_block_context_get_indent(ctx);
    size_t count;

    ts_callbacks++;
    (void)node;
    (void)user_data;

    if (indent <= 3)
    {
        count = ts_count_run(line, first, '`');
        if ((count >= fence->fence_len) &&
            (ts_trim(amark_slice_make(line.data + first + count, line.len - first - count)).len == 0))
        {
            *result = AMARK_BLOCK_CONTINUE_CLOSE;
            return AMARK_OK;
        }
    }

    amark_block_context_advance_columns(ctx, (indent < fence->indent) ? indent : fence->indent);
    *result = AMARK_BLOCK_CONTINUE_YES;

    return AMARK_OK;
}

static amark_error_t ts_set_literal_finalize(amark_block_context_t *ctx, amark_node_t *node, void *state,
                                             amark_slice_t content, void *user_data)
{
    ts_callbacks++;
    (void)ctx;
    (void)state;
    (void)user_data;

    return amark_node_set_literal(node, content);
}

/* ---- 字下げコード ---- */

static amark_error_t ts_indented_start(amark_block_context_t *ctx, void *user_data, amark_block_start_result_t *result)
{
    amark_error_t err;

    ts_callbacks++;
    (void)user_data;
    *result = AMARK_BLOCK_START_NONE;

    /* 段落を中断する位置と遅延継続の可能性がある位置では始めない（段落の継続行になる） */
    if (amark_block_context_is_blank(ctx) || (amark_block_context_get_indent(ctx) < 4) ||
        amark_block_context_interrupts_paragraph(ctx) || amark_block_context_maybe_lazy(ctx))
    {
        return AMARK_OK;
    }

    amark_block_context_advance_columns(ctx, 4);
    err = ts_open(ctx, &ts_indented, AMARK_NODE_CODE_BLOCK, NULL, NULL, NULL);
    *result = AMARK_BLOCK_START_LEAF;

    return err;
}

static amark_error_t ts_indented_continue(amark_block_context_t *ctx, amark_node_t *node, void *state, void *user_data,
                                          amark_block_continue_result_t *result)
{
    ts_callbacks++;
    (void)node;
    (void)state;
    (void)user_data;

    if (amark_block_context_get_indent(ctx) >= 4)
    {
        amark_block_context_advance_columns(ctx, 4);
        *result = AMARK_BLOCK_CONTINUE_YES;
    }
    else if (amark_block_context_is_blank(ctx))
    {
        amark_block_context_skip_to_nonspace(ctx);
        *result = AMARK_BLOCK_CONTINUE_YES;
    }
    else
    {
        *result = AMARK_BLOCK_CONTINUE_NO;
    }

    return AMARK_OK;
}

/* 末尾の空行（"\n" だけの行）を除いて literal にする */
static amark_error_t ts_indented_finalize(amark_block_context_t *ctx, amark_node_t *node, void *state,
                                          amark_slice_t content, void *user_data)
{
    ts_callbacks++;
    (void)ctx;
    (void)state;
    (void)user_data;

    while ((content.len >= 2) && (content.data[content.len - 1] == '\n') && (content.data[content.len - 2] == '\n'))
    {
        content.len--;
    }

    return amark_node_set_literal(node, content);
}

/* ---- 見出し ---- */

static amark_error_t ts_heading_start(amark_block_context_t *ctx, void *user_data, amark_block_start_result_t *result)
{
    amark_slice_t line = amark_block_context_get_line(ctx);
    size_t first = amark_block_context_get_first_nonspace(ctx);
    size_t level;
    amark_node_t *node = NULL;
    amark_error_t err;

    ts_callbacks++;
    (void)user_data;
    *result = AMARK_BLOCK_START_NONE;

    if (!ts_starts_with(ctx, '#'))
    {
        return AMARK_OK;
    }

    level = ts_count_run(line, first, '#');
    if ((level > 6) || (((first + level) < line.len) && !ts_is_space_or_tab(line.data[first + level])))
    {
        return AMARK_OK;
    }

    amark_block_context_skip_to_nonspace(ctx);
    amark_block_context_advance(ctx, level);

    err = ts_open(ctx, &ts_heading, AMARK_NODE_HEADING, NULL, NULL, &node);
    if (err == AMARK_OK)
    {
        err = amark_node_set_heading_level(node, (int)level);
    }

    if (err == AMARK_OK)
    {
        err = amark_block_context_add_content(ctx, ts_trim(ts_rest(ctx)));
    }

    *result = AMARK_BLOCK_START_LINE_DONE;

    return err;
}

static amark_error_t ts_heading_finalize(amark_block_context_t *ctx, amark_node_t *node, void *state,
                                         amark_slice_t content, void *user_data)
{
    ts_callbacks++;
    (void)ctx;
    (void)node;
    (void)state;
    (void)user_data;

    ts_log_append("heading(", 8);
    ts_log_append(content.data, content.len);
    ts_log_append(") ", 2);

    return AMARK_OK;
}

/* ---- HTML ブロック ---- */

static amark_error_t ts_html_start(amark_block_context_t *ctx, void *user_data, amark_block_start_result_t *result)
{
    amark_error_t err;

    ts_callbacks++;
    (void)user_data;
    *result = AMARK_BLOCK_START_NONE;

    if (!ts_starts_with(ctx, '<'))
    {
        return AMARK_OK;
    }

    err = ts_open(ctx, &ts_html, AMARK_NODE_HTML_BLOCK, NULL, NULL, NULL);
    if ((err == AMARK_OK) && ts_contains(ts_rest(ctx), "-->"))
    {
        amark_block_context_close_after_line(ctx);
    }

    *result = AMARK_BLOCK_START_LEAF;

    return err;
}

static amark_error_t ts_html_continue(amark_block_context_t *ctx, amark_node_t *node, void *state, void *user_data,
                                      amark_block_continue_result_t *result)
{
    ts_callbacks++;
    (void)node;
    (void)state;
    (void)user_data;

    if (ts_contains(ts_rest(ctx), "-->"))
    {
        amark_block_context_close_after_line(ctx);
    }

    *result = AMARK_BLOCK_CONTINUE_YES;

    return AMARK_OK;
}

/* ---- aside（受け入れ判定の上書き） ---- */

static amark_error_t ts_aside_start(amark_block_context_t *ctx, void *user_data, amark_block_start_result_t *result)
{
    amark_error_t err;

    ts_callbacks++;
    (void)user_data;

    if ((ts_aside_kind == NULL) || !ts_container_marker(ctx, '+'))
    {
        *result = AMARK_BLOCK_START_NONE;
        return AMARK_OK;
    }

    err = ts_open(ctx, &ts_aside, AMARK_NODE_NONE, ts_aside_kind, NULL, NULL);
    *result = AMARK_BLOCK_START_CONTAINER;

    return err;
}

static amark_error_t ts_aside_continue(amark_block_context_t *ctx, amark_node_t *node, void *state, void *user_data,
                                       amark_block_continue_result_t *result)
{
    ts_callbacks++;
    (void)node;
    (void)state;
    (void)user_data;

    *result = ts_container_marker(ctx, '+') ? AMARK_BLOCK_CONTINUE_YES : AMARK_BLOCK_CONTINUE_NO;

    return AMARK_OK;
}

/* 見出しを受け入れない。それ以外は node-tree の規則に従う */
static bool ts_aside_can_contain(const amark_node_t *node, void *state, const amark_node_kind_t *child, void *user_data)
{
    ts_callbacks++;
    (void)state;
    (void)user_data;

    if (child == amark_node_kind_get_standard(AMARK_NODE_HEADING))
    {
        return false;
    }

    return amark_node_kind_can_contain(amark_node_get_kind(node), child);
}

/* ---- trace（呼び出しの記録） ---- */

static amark_error_t ts_trace_start(amark_block_context_t *ctx, void *user_data, amark_block_start_result_t *result)
{
    ts_state_t *state;
    amark_error_t err;

    ts_callbacks++;
    (void)user_data;
    *result = AMARK_BLOCK_START_NONE;

    if ((ts_box_kind == NULL) || !ts_starts_with(ctx, '%'))
    {
        return AMARK_OK;
    }

    amark_block_context_skip_to_nonspace(ctx);
    amark_block_context_advance(ctx, 1);

    state = ts_state_create();
    if (state == NULL)
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    state->id = ++ts_next_trace_id;
    ts_logf("open%u ", state->id);
    err = ts_open(ctx, &ts_trace, AMARK_NODE_NONE, ts_box_kind, state, NULL);
    *result = AMARK_BLOCK_START_CONTAINER;

    return err;
}

static amark_error_t ts_trace_continue(amark_block_context_t *ctx, amark_node_t *node, void *state, void *user_data,
                                       amark_block_continue_result_t *result)
{
    ts_callbacks++;
    (void)node;
    (void)user_data;

    ts_logf("cont%u ", ((const ts_state_t *)state)->id);
    *result = AMARK_BLOCK_CONTINUE_NO;

    if (ts_starts_with(ctx, '%'))
    {
        amark_block_context_skip_to_nonspace(ctx);
        amark_block_context_advance(ctx, 1);
        *result = AMARK_BLOCK_CONTINUE_YES;
    }

    return AMARK_OK;
}

static amark_error_t ts_trace_finalize(amark_block_context_t *ctx, amark_node_t *node, void *state,
                                       amark_slice_t content, void *user_data)
{
    ts_callbacks++;
    (void)ctx;
    (void)node;
    (void)user_data;

    ts_logf("fin%u(", ((const ts_state_t *)state)->id);
    ts_log_append(content.data, content.len);
    ts_log_append(") ", 2);

    return AMARK_OK;
}

static void ts_trace_destroy(void *state, void *user_data)
{
    ts_callbacks++;

    ts_logf("drop%u ", ((const ts_state_t *)state)->id);
    ts_state_destroy(state, user_data);
}

/* ---- 区切り線 ---- */

static amark_error_t ts_rule_start(amark_block_context_t *ctx, void *user_data, amark_block_start_result_t *result)
{
    size_t count;
    amark_error_t err;

    ts_callbacks++;
    (void)user_data;
    *result = AMARK_BLOCK_START_NONE;

    if (!ts_starts_with(ctx, '*'))
    {
        return AMARK_OK;
    }

    count = ts_count_run(amark_block_context_get_line(ctx), amark_block_context_get_first_nonspace(ctx), '*');
    if (count < 3)
    {
        return AMARK_OK;
    }

    amark_block_context_skip_to_nonspace(ctx);
    amark_block_context_advance(ctx, count);
    err = ts_open(ctx, &ts_rule, AMARK_NODE_THEMATIC_BREAK, NULL, NULL, NULL);
    *result = AMARK_BLOCK_START_LEAF;

    return err;
}

/* ---- 記録用の構文 ---- */

typedef struct ts_record
{
    const char *name;
    size_t advance_columns; /* 記録の後で読み進める桁数（NONE なのでエンジンが戻す） */
} ts_record_t;

static const ts_record_t ts_records[4] = {{"rec_a", 2}, {"rec_b", 0}, {"rec_c", 0}, {"rec_d", 0}};

static amark_error_t ts_record_start(amark_block_context_t *ctx, void *user_data, amark_block_start_result_t *result)
{
    const ts_record_t *record = (const ts_record_t *)user_data;

    ts_callbacks++;

    ts_logf("%s@%lu,%lu,%lu%s ", record->name, (unsigned long)amark_block_context_get_offset(ctx),
            (unsigned long)amark_block_context_get_column(ctx), (unsigned long)amark_block_context_get_indent(ctx),
            amark_block_context_is_blank(ctx) ? ",blank" : "");
    amark_block_context_advance_columns(ctx, record->advance_columns);
    *result = AMARK_BLOCK_START_NONE;

    return AMARK_OK;
}

/* ---- 段落の観測 ---- */

static amark_error_t ts_probe_start(amark_block_context_t *ctx, void *user_data, amark_block_start_result_t *result)
{
    bool interrupts = amark_block_context_interrupts_paragraph(ctx);
    bool lazy = amark_block_context_maybe_lazy(ctx);
    size_t count = 0;
    size_t again = 0;
    size_t i;
    amark_error_t err;

    ts_callbacks++;
    (void)user_data;
    *result = AMARK_BLOCK_START_NONE;

    /* 2 回目は処理器のキャッシュから同じ行数が返る */
    err = amark_block_context_get_paragraph(ctx, &count);
    if (err == AMARK_OK)
    {
        err = amark_block_context_get_paragraph(ctx, &again);
    }

    if (err != AMARK_OK)
    {
        return err;
    }

    ts_logf("probe(i%dl%dn%lu", interrupts ? 1 : 0, lazy ? 1 : 0, (unsigned long)count);
    if (again != count)
    {
        ts_logf(" again=%lu", (unsigned long)again);
    }

    for (i = 0; i < count; i++)
    {
        amark_slice_t line = amark_block_context_get_paragraph_line(ctx, i);

        ts_log_append((i == 0) ? ":" : "|", 1);
        ts_log_append(line.data, line.len);
    }

    if (interrupts && !amark_block_context_interrupts_paragraph(ctx))
    {
        ts_log_append(" gone", 5);
    }

    ts_log_append(") ", 2);

    return AMARK_OK;
}

/* ---- 記述子 ---- */

#define TS_SLICE(s)        \
    {                      \
        (s), sizeof(s) - 1 \
    }

static const amark_block_syntax_t ts_quote = {
    TS_SLICE("quote"), 0,    ">", AMARK_BLOCK_CONTENT_BLOCKS, 0, ts_quote_start, ts_quote_continue, NULL, NULL,
    ts_no_blank,       NULL, NULL};

static const amark_block_syntax_t ts_item = {
    TS_SLICE("item"), 0,   "-", AMARK_BLOCK_CONTENT_BLOCKS, 0, ts_item_start, ts_item_continue, NULL, NULL, NULL,
    ts_state_destroy, NULL};

static const amark_block_syntax_t ts_list = {TS_SLICE("list"),
                                             0,
                                             NULL,
                                             AMARK_BLOCK_CONTENT_BLOCKS,
                                             0,
                                             NULL,
                                             ts_list_continue,
                                             ts_list_finalize,
                                             NULL,
                                             NULL,
                                             NULL,
                                             NULL};

static const amark_block_syntax_t ts_fence = {
    TS_SLICE("fence"),       0,    "`",         AMARK_BLOCK_CONTENT_RAW, 0,   ts_fence_start, ts_fence_continue,
    ts_set_literal_finalize, NULL, ts_no_blank, ts_state_destroy,        NULL};

static const amark_block_syntax_t ts_indented = {TS_SLICE("indented"),
                                                 0,
                                                 NULL,
                                                 AMARK_BLOCK_CONTENT_RAW,
                                                 0,
                                                 ts_indented_start,
                                                 ts_indented_continue,
                                                 ts_indented_finalize,
                                                 NULL,
                                                 NULL,
                                                 NULL,
                                                 NULL};

static const amark_block_syntax_t ts_heading = {TS_SLICE("heading"),
                                                0,
                                                "#",
                                                AMARK_BLOCK_CONTENT_INLINE,
                                                0,
                                                ts_heading_start,
                                                NULL,
                                                ts_heading_finalize,
                                                NULL,
                                                NULL,
                                                NULL,
                                                NULL};

static const amark_block_syntax_t ts_html = {TS_SLICE("html"),
                                             0,
                                             "<",
                                             AMARK_BLOCK_CONTENT_RAW,
                                             0,
                                             ts_html_start,
                                             ts_html_continue,
                                             ts_set_literal_finalize,
                                             NULL,
                                             NULL,
                                             NULL,
                                             NULL};

static const amark_block_syntax_t ts_aside = {TS_SLICE("aside"),
                                              0,
                                              "+",
                                              AMARK_BLOCK_CONTENT_BLOCKS,
                                              0,
                                              ts_aside_start,
                                              ts_aside_continue,
                                              NULL,
                                              ts_aside_can_contain,
                                              NULL,
                                              NULL,
                                              NULL};

static const amark_block_syntax_t ts_trace = {
    TS_SLICE("trace"), 0,    "%",  AMARK_BLOCK_CONTENT_BLOCKS, 0,   ts_trace_start, ts_trace_continue,
    ts_trace_finalize, NULL, NULL, ts_trace_destroy,           NULL};

static const amark_block_syntax_t ts_rule = {
    TS_SLICE("rule"), 0, "*", AMARK_BLOCK_CONTENT_NONE, 0, ts_rule_start, NULL, NULL, NULL, NULL, NULL, NULL};

static const amark_block_syntax_t ts_record_a = {
    TS_SLICE("rec_a"),     0, NULL, AMARK_BLOCK_CONTENT_NONE, 0, ts_record_start, NULL, NULL, NULL, NULL, NULL,
    (void *)&ts_records[0]};

static const amark_block_syntax_t ts_record_b = {
    TS_SLICE("rec_b"),     -1, NULL, AMARK_BLOCK_CONTENT_NONE, 0, ts_record_start, NULL, NULL, NULL, NULL, NULL,
    (void *)&ts_records[1]};

static const amark_block_syntax_t ts_record_c = {
    TS_SLICE("rec_c"),     0, NULL, AMARK_BLOCK_CONTENT_NONE, 0, ts_record_start, NULL, NULL, NULL, NULL, NULL,
    (void *)&ts_records[2]};

static const amark_block_syntax_t ts_record_d = {
    TS_SLICE("rec_d"),     -1, NULL, AMARK_BLOCK_CONTENT_NONE, 0, ts_record_start, NULL, NULL, NULL, NULL, NULL,
    (void *)&ts_records[3]};

static const amark_block_syntax_t ts_probe = {
    TS_SLICE("probe"), -10, NULL, AMARK_BLOCK_CONTENT_NONE, 0, ts_probe_start, NULL, NULL, NULL, NULL, NULL, NULL};

const amark_block_syntax_t *test_syntax_block(test_block_syntax_id_t id)
{
    static const amark_block_syntax_t *const syntaxes[TEST_BLOCK_SYNTAX_COUNT] = {
        &ts_quote, &ts_item, &ts_list,     &ts_fence,    &ts_indented, &ts_heading,  &ts_html, &ts_aside,
        &ts_trace, &ts_rule, &ts_record_a, &ts_record_b, &ts_record_c, &ts_record_d, &ts_probe};

    if (((int)id < 0) || (id >= TEST_BLOCK_SYNTAX_COUNT))
    {
        return NULL;
    }

    return syntaxes[id];
}

/* ---- 拡張 ---- */

amark_slice_t test_syntax_extension_name(void)
{
    return amark_slice_from_cstr("test_syntax");
}

/* 記述子 desc で拡張を作って dialect に追加する。*created に拡張を書く。失敗時は拡張を破棄する */
static amark_error_t ts_add(amark_dialect_t *dialect, const amark_extension_desc_t *desc, amark_extension_t **created)
{
    amark_extension_t *ext = NULL;
    amark_error_t err;

    err = amark_extension_create(desc, &ext);
    if (err != AMARK_OK)
    {
        return err;
    }

    err = amark_dialect_add_extension(dialect, ext);
    if (err != AMARK_OK)
    {
        amark_extension_destroy(ext);
        return err;
    }

    if (created != NULL)
    {
        *created = ext;
    }

    return AMARK_OK;
}

amark_error_t test_syntax_add_extension(amark_dialect_t *dialect, const char *name,
                                        const amark_block_syntax_t *const *syntaxes, size_t count)
{
    amark_extension_desc_t desc;

    memset(&desc, 0, sizeof(desc));
    desc.name = amark_slice_from_cstr(name);
    desc.block_syntaxes = syntaxes;
    desc.block_syntax_count = count;

    return ts_add(dialect, &desc, NULL);
}

amark_error_t test_syntax_add_block_extensions(amark_dialect_t *dialect)
{
    static const amark_block_syntax_t *const main_syntaxes[] = {&ts_quote,   &ts_item, &ts_fence, &ts_indented,
                                                                &ts_heading, &ts_html, &ts_aside, &ts_trace};
    static const amark_block_syntax_t *const list_syntaxes[] = {&ts_list};
    amark_node_kind_desc_t kinds[2];
    amark_extension_desc_t desc;
    amark_extension_t *ext = NULL;
    amark_error_t err;

    memset(kinds, 0, sizeof(kinds));
    kinds[0].name = amark_slice_from_cstr("aside");
    kinds[0].category = AMARK_NODE_CATEGORY_BLOCK;
    kinds[0].content = AMARK_NODE_CONTENT_BLOCKS;
    kinds[1] = kinds[0];
    kinds[1].name = amark_slice_from_cstr("box");

    memset(&desc, 0, sizeof(desc));
    desc.name = test_syntax_extension_name();
    desc.node_kinds = kinds;
    desc.node_kind_count = 2;
    desc.block_syntaxes = main_syntaxes;
    desc.block_syntax_count = sizeof(main_syntaxes) / sizeof(main_syntaxes[0]);

    err = ts_add(dialect, &desc, &ext);
    if (err != AMARK_OK)
    {
        return err;
    }

    ts_aside_kind = amark_extension_find_kind(ext, amark_slice_from_cstr("aside"));
    ts_box_kind = amark_extension_find_kind(ext, amark_slice_from_cstr("box"));

    memset(&desc, 0, sizeof(desc));
    desc.name = amark_slice_from_cstr("test_syntax_list");
    desc.block_syntaxes = list_syntaxes;
    desc.block_syntax_count = 1;

    return ts_add(dialect, &desc, NULL);
}

/* ---- 段落の構文（拡張 test_paragraph） ---- */

static const amark_block_syntax_t ts_setext;
static const amark_block_syntax_t ts_table;
static const amark_block_syntax_t ts_note_lazy;
static const amark_block_syntax_t ts_note_strict;
static const amark_block_syntax_t ts_take_bad;

/* table・cell・note の種別（test_syntax_add_paragraph_extension が作った拡張のもの） */
static const amark_node_kind_t *ts_table_kind;
static const amark_node_kind_t *ts_cell_kind;
static const amark_node_kind_t *ts_note_kind;

/* text の文字が allowed（NUL 終端）だけからなるなら true */
static bool ts_only(amark_slice_t text, const char *allowed)
{
    size_t i;

    for (i = 0; i < text.len; i++)
    {
        if ((text.data[i] == '\0') || (strchr(allowed, text.data[i]) == NULL))
        {
            return false;
        }
    }

    return true;
}

/* 段落を全部引き取る見出し相当（open_from_paragraph の first_line = 0） */
static amark_error_t ts_setext_start(amark_block_context_t *ctx, void *user_data, amark_block_start_result_t *result)
{
    amark_slice_t line = amark_block_context_get_line(ctx);
    size_t first = amark_block_context_get_first_nonspace(ctx);
    size_t lines = 0;
    amark_node_t *node = NULL;
    amark_error_t err;

    ts_callbacks++;
    (void)user_data;
    *result = AMARK_BLOCK_START_NONE;

    if (!ts_starts_with(ctx, '=') || !amark_block_context_interrupts_paragraph(ctx) ||
        !ts_only(ts_trim(amark_slice_make(line.data + first, line.len - first)), "="))
    {
        return AMARK_OK;
    }

    err = amark_block_context_get_paragraph(ctx, &lines);
    if ((err != AMARK_OK) || (lines == 0))
    {
        return err;
    }

    err = amark_node_create(AMARK_NODE_HEADING, &node);
    if (err != AMARK_OK)
    {
        return err;
    }

    err = amark_node_set_heading_level(node, 1);
    if (err != AMARK_OK)
    {
        amark_node_destroy(node);
        return err;
    }

    err = amark_block_context_open_from_paragraph(ctx, &ts_setext, node, NULL, 0);
    *result = AMARK_BLOCK_START_LINE_DONE;

    return err;
}

/* 段落の末尾 1 行をヘッダとして引き取るテーブル相当（open_from_paragraph の first_line = 行数 - 1） */
static amark_error_t ts_table_start(amark_block_context_t *ctx, void *user_data, amark_block_start_result_t *result)
{
    amark_slice_t rest;
    size_t lines = 0;
    amark_node_t *node = NULL;
    amark_error_t err;

    ts_callbacks++;
    (void)user_data;
    *result = AMARK_BLOCK_START_NONE;

    rest = ts_trim(ts_rest(ctx));
    if ((ts_table_kind == NULL) || !ts_starts_with(ctx, '|') || !amark_block_context_interrupts_paragraph(ctx) ||
        !ts_only(rest, "|-: \t") || !ts_contains(rest, "-"))
    {
        return AMARK_OK;
    }

    err = amark_block_context_get_paragraph(ctx, &lines);
    if ((err != AMARK_OK) || (lines == 0) || !ts_contains(amark_block_context_get_paragraph_line(ctx, lines - 1), "|"))
    {
        return err;
    }

    err = amark_node_create_with_kind(ts_table_kind, &node);
    if (err != AMARK_OK)
    {
        return err;
    }

    err = amark_block_context_open_from_paragraph(ctx, &ts_table, node, NULL, lines - 1);
    *result = AMARK_BLOCK_START_LINE_DONE;

    return err;
}

static amark_error_t ts_table_continue(amark_block_context_t *ctx, amark_node_t *node, void *state, void *user_data,
                                       amark_block_continue_result_t *result)
{
    ts_callbacks++;
    (void)node;
    (void)state;
    (void)user_data;

    *result = (!amark_block_context_is_blank(ctx) && ts_contains(ts_rest(ctx), "|")) ? AMARK_BLOCK_CONTINUE_YES
                                                                                     : AMARK_BLOCK_CONTINUE_NO;

    return AMARK_OK;
}

/* 1 行 row を "|" で区切り、セルごとに cell の子を作ってインライン対象に登録する */
static amark_error_t ts_table_add_row(amark_block_context_t *ctx, amark_node_t *table, amark_slice_t row)
{
    size_t start = 0;
    size_t i;
    amark_error_t err;

    row = ts_trim(row);
    if ((row.len > 0) && (row.data[0] == '|'))
    {
        start = 1;
    }

    if ((row.len > start) && (row.data[row.len - 1] == '|'))
    {
        row.len--;
    }

    for (i = start; i <= row.len; i++)
    {
        amark_node_t *cell = NULL;

        if ((i < row.len) && (row.data[i] != '|'))
        {
            continue;
        }

        err = amark_node_create_with_kind(ts_cell_kind, &cell);
        if (err != AMARK_OK)
        {
            return err;
        }

        err = amark_node_append_child(table, cell);
        if (err != AMARK_OK)
        {
            amark_node_destroy(cell);
            return err;
        }

        err = amark_block_context_add_inline_target(ctx, cell, ts_trim(amark_slice_make(row.data + start, i - start)));
        if (err != AMARK_OK)
        {
            return err;
        }

        start = i + 1;
    }

    return AMARK_OK;
}

static amark_error_t ts_table_finalize(amark_block_context_t *ctx, amark_node_t *node, void *state,
                                       amark_slice_t content, void *user_data)
{
    size_t rows = 0;
    size_t start = 0;
    size_t i;
    amark_error_t err;

    ts_callbacks++;
    (void)state;
    (void)user_data;

    for (i = 0; i < content.len; i++)
    {
        if (content.data[i] != '\n')
        {
            continue;
        }

        err = ts_table_add_row(ctx, node, amark_slice_make(content.data + start, i - start));
        if (err != AMARK_OK)
        {
            return err;
        }

        rows++;
        start = i + 1;
    }

    ts_logf("table(%lu) ", (unsigned long)rows);

    return AMARK_OK;
}

/* 記号 marker の note を開く（syntax が note_lazy か note_strict） */
static amark_error_t ts_note_start(amark_block_context_t *ctx, const amark_block_syntax_t *syntax, char marker,
                                   amark_block_start_result_t *result)
{
    amark_error_t err;

    *result = AMARK_BLOCK_START_NONE;
    if ((ts_note_kind == NULL) || !ts_container_marker(ctx, marker))
    {
        return AMARK_OK;
    }

    err = ts_open(ctx, syntax, AMARK_NODE_NONE, ts_note_kind, NULL, NULL);
    *result = AMARK_BLOCK_START_LEAF;

    return err;
}

static amark_error_t ts_note_lazy_start(amark_block_context_t *ctx, void *user_data, amark_block_start_result_t *result)
{
    ts_callbacks++;
    (void)user_data;

    return ts_note_start(ctx, &ts_note_lazy, '~', result);
}

static amark_error_t ts_note_strict_start(amark_block_context_t *ctx, void *user_data,
                                          amark_block_start_result_t *result)
{
    ts_callbacks++;
    (void)user_data;

    return ts_note_start(ctx, &ts_note_strict, '^', result);
}

static amark_error_t ts_note_lazy_continue(amark_block_context_t *ctx, amark_node_t *node, void *state, void *user_data,
                                           amark_block_continue_result_t *result)
{
    ts_callbacks++;
    (void)node;
    (void)state;
    (void)user_data;

    *result = ts_container_marker(ctx, '~') ? AMARK_BLOCK_CONTINUE_YES : AMARK_BLOCK_CONTINUE_NO;

    return AMARK_OK;
}

static amark_error_t ts_note_strict_continue(amark_block_context_t *ctx, amark_node_t *node, void *state,
                                             void *user_data, amark_block_continue_result_t *result)
{
    ts_callbacks++;
    (void)node;
    (void)state;
    (void)user_data;

    *result = ts_container_marker(ctx, '^') ? AMARK_BLOCK_CONTINUE_YES : AMARK_BLOCK_CONTINUE_NO;

    return AMARK_OK;
}

/* 内容が "!set" なら差し替え、"!self" なら自分自身を対象に加えようとして（契約違反）失敗を無視する */
static amark_error_t ts_note_finalize(amark_block_context_t *ctx, amark_node_t *node, void *state,
                                      amark_slice_t content, void *user_data)
{
    amark_error_t err = AMARK_OK;

    ts_callbacks++;
    (void)state;
    (void)user_data;

    ts_log_append("note(", 5);
    ts_log_append(content.data, content.len);
    ts_log_append(") ", 2);

    if (amark_slice_equal(content, amark_slice_from_cstr("!set")))
    {
        err = amark_block_context_set_inline_content(ctx, amark_slice_from_cstr("replaced"));
    }
    else if (amark_slice_equal(content, amark_slice_from_cstr("!self")))
    {
        (void)amark_block_context_add_inline_target(ctx, node, amark_slice_from_cstr("x"));
    }

    return err;
}

/*
 * 引き取りの契約違反: "@q" は get_paragraph を呼ばずに、"@r" は行数と同じ first_line で、"@b" は子のブロックを
 * 持つ構文（引用）で open_from_paragraph を呼ぶ。失敗は無視して NONE を返す（エンジンが解析を失敗させる）
 */
static amark_error_t ts_take_bad_start(amark_block_context_t *ctx, void *user_data, amark_block_start_result_t *result)
{
    amark_slice_t rest = ts_trim(ts_rest(ctx));
    size_t lines = 0;
    amark_node_t *node = NULL;

    ts_callbacks++;
    (void)user_data;
    *result = AMARK_BLOCK_START_NONE;

    if ((rest.len != 2) || (rest.data[0] != '@') || !amark_block_context_interrupts_paragraph(ctx))
    {
        return AMARK_OK;
    }

    if ((rest.data[1] != 'q') && (amark_block_context_get_paragraph(ctx, &lines) != AMARK_OK))
    {
        return AMARK_OK;
    }

    if (amark_node_create((rest.data[1] == 'b') ? AMARK_NODE_BLOCK_QUOTE : AMARK_NODE_HEADING, &node) != AMARK_OK)
    {
        return AMARK_OK;
    }

    if (rest.data[1] == 'b')
    {
        (void)amark_block_context_open_from_paragraph(ctx, &ts_quote, node, NULL, 0);
    }
    else
    {
        (void)amark_block_context_open_from_paragraph(ctx, &ts_setext, node, NULL, lines);
    }

    return AMARK_OK;
}

/* ---- 段落の内容の処理器 ---- */

/*
 * content の行数（\n の数 + 1）。記録が容量に達していれば数えずに 0 を返す（数えた結果は記録にしか使わず、
 * 呼び出しごとに内容の全体を数えると、段落の先頭の行を 1 行ずつ消費する処理器が段落の行数の二乗の手間に
 * なるため。記録の容量で数える回数が抑えられ、手間は内容の長さに線形になる）
 */
static size_t ts_line_count(amark_slice_t content)
{
    size_t lines = 1;
    size_t i;

    if (ts_log_len >= (TS_LOG_CAPACITY - 1u))
    {
        return 0;
    }

    for (i = 0; i < content.len; i++)
    {
        if (content.data[i] == '\n')
        {
            lines++;
        }
    }

    return lines;
}

/* content の最初の行 */
static amark_slice_t ts_first_line(amark_slice_t content)
{
    size_t i = 0;

    while ((i < content.len) && (content.data[i] != '\n'))
    {
        i++;
    }

    return amark_slice_make(content.data, i);
}

static void ts_definition_destroy(void *value, void *user_data)
{
    (void)user_data;

    amark_free(value);
    ts_definitions_destroyed++;
}

/* 参照定義相当: 先頭の行 "[<鍵>]: <値>" を定義テーブルに登録して 1 行消費する */
static amark_error_t ts_ref_process(amark_block_context_t *ctx, amark_slice_t content, size_t *consumed_lines,
                                    void *user_data)
{
    amark_slice_t line = ts_first_line(content);
    amark_slice_t space = amark_slice_from_cstr("test_ref");
    amark_slice_t key;
    amark_slice_t value;
    size_t close = 1;
    char *copy;
    amark_error_t err;

    ts_callbacks++;
    (void)user_data;
    *consumed_lines = 0;
    ts_logf("ref(%lu) ", (unsigned long)ts_line_count(content));

    if ((line.len < 4) || (line.data[0] != '['))
    {
        return AMARK_OK;
    }

    while (((close + 1) < line.len) && !((line.data[close] == ']') && (line.data[close + 1] == ':')))
    {
        close++;
    }

    if (((close + 1) >= line.len) || (close == 1))
    {
        return AMARK_OK;
    }

    key = amark_slice_make(line.data + 1, close - 1);
    value = ts_trim(amark_slice_make(line.data + close + 2, line.len - close - 2));

    copy = (char *)amark_malloc(value.len + 1);
    if (copy == NULL)
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    if (value.len > 0)
    {
        memcpy(copy, value.data, value.len);
    }

    copy[value.len] = '\0';

    err = amark_definition_table_add(amark_block_context_get_definitions(ctx), space, key, copy, ts_definition_destroy,
                                     NULL);
    if (err == AMARK_ERROR_ALREADY_EXISTS)
    {
        const char *existing =
            (const char *)amark_definition_table_find(amark_block_context_get_definitions(ctx), space, key);

        amark_free(copy); /* 失敗時は所有が移らない */
        ts_log_append("dup(", 4);
        ts_log_append(key.data, key.len);
        ts_logf("=%s) ", (existing != NULL) ? existing : "?");
    }
    else if (err != AMARK_OK)
    {
        amark_free(copy);
        return err;
    }
    else
    {
        ts_log_append("def(", 4);
        ts_log_append(key.data, key.len);
        ts_log_append(") ", 2);
    }

    *consumed_lines = 1;

    return AMARK_OK;
}

/* 先頭の行が "::" なら 1 行消費する */
static amark_error_t ts_skip_process(amark_block_context_t *ctx, amark_slice_t content, size_t *consumed_lines,
                                     void *user_data)
{
    ts_callbacks++;
    (void)ctx;
    (void)user_data;

    ts_logf("skip(%lu) ", (unsigned long)ts_line_count(content));
    *consumed_lines = amark_slice_equal(ts_first_line(content), amark_slice_from_cstr("::")) ? 1u : 0u;

    return AMARK_OK;
}

static const amark_block_syntax_t ts_setext = {TS_SLICE("setext"),
                                               0,
                                               "=",
                                               AMARK_BLOCK_CONTENT_INLINE,
                                               0,
                                               ts_setext_start,
                                               NULL,
                                               ts_heading_finalize,
                                               NULL,
                                               NULL,
                                               NULL,
                                               NULL};

static const amark_block_syntax_t ts_table = {TS_SLICE("table"),
                                              0,
                                              "|",
                                              AMARK_BLOCK_CONTENT_RAW,
                                              0,
                                              ts_table_start,
                                              ts_table_continue,
                                              ts_table_finalize,
                                              NULL,
                                              NULL,
                                              NULL,
                                              NULL};

static const amark_block_syntax_t ts_note_lazy = {TS_SLICE("note_lazy"),
                                                  0,
                                                  "~",
                                                  AMARK_BLOCK_CONTENT_INLINE,
                                                  AMARK_BLOCK_FLAG_LAZY,
                                                  ts_note_lazy_start,
                                                  ts_note_lazy_continue,
                                                  ts_note_finalize,
                                                  NULL,
                                                  NULL,
                                                  NULL,
                                                  NULL};

static const amark_block_syntax_t ts_note_strict = {TS_SLICE("note_strict"),
                                                    0,
                                                    "^",
                                                    AMARK_BLOCK_CONTENT_INLINE,
                                                    0,
                                                    ts_note_strict_start,
                                                    ts_note_strict_continue,
                                                    ts_note_finalize,
                                                    NULL,
                                                    NULL,
                                                    NULL,
                                                    NULL};

static const amark_block_syntax_t ts_take_bad = {
    TS_SLICE("take_bad"), 0, "@", AMARK_BLOCK_CONTENT_NONE, 0, ts_take_bad_start, NULL, NULL, NULL, NULL, NULL, NULL};

static const amark_paragraph_processor_t ts_ref_processor = {TS_SLICE("ref"), 0, ts_ref_process, NULL};
static const amark_paragraph_processor_t ts_skip_processor = {TS_SLICE("skip"), 1, ts_skip_process, NULL};

amark_error_t test_syntax_add_paragraph_extension(amark_dialect_t *dialect)
{
    static const amark_block_syntax_t *const syntaxes[] = {&ts_setext, &ts_table, &ts_note_lazy, &ts_note_strict,
                                                           &ts_take_bad};
    static const amark_paragraph_processor_t *const processors[] = {&ts_ref_processor, &ts_skip_processor};
    amark_node_kind_desc_t kinds[3];
    amark_extension_desc_t desc;
    amark_extension_t *ext = NULL;
    amark_error_t err;

    memset(kinds, 0, sizeof(kinds));
    kinds[0].name = amark_slice_from_cstr("table");
    kinds[0].category = AMARK_NODE_CATEGORY_BLOCK;
    kinds[0].content = AMARK_NODE_CONTENT_BLOCKS;
    kinds[1].name = amark_slice_from_cstr("cell");
    kinds[1].category = AMARK_NODE_CATEGORY_BLOCK;
    kinds[1].content = AMARK_NODE_CONTENT_INLINES;
    kinds[2] = kinds[1];
    kinds[2].name = amark_slice_from_cstr("note");

    memset(&desc, 0, sizeof(desc));
    desc.name = amark_slice_from_cstr("test_paragraph");
    desc.node_kinds = kinds;
    desc.node_kind_count = 3;
    desc.block_syntaxes = syntaxes;
    desc.block_syntax_count = sizeof(syntaxes) / sizeof(syntaxes[0]);
    desc.paragraph_processors = processors;
    desc.paragraph_processor_count = sizeof(processors) / sizeof(processors[0]);

    err = ts_add(dialect, &desc, &ext);
    if (err != AMARK_OK)
    {
        return err;
    }

    ts_table_kind = amark_extension_find_kind(ext, amark_slice_from_cstr("table"));
    ts_cell_kind = amark_extension_find_kind(ext, amark_slice_from_cstr("cell"));
    ts_note_kind = amark_extension_find_kind(ext, amark_slice_from_cstr("note"));

    return AMARK_OK;
}

/* ---- 契約違反をする構文 ---- */

static const amark_block_syntax_t ts_violation_leaf;
static const amark_block_syntax_t ts_violations[TEST_VIOLATION_COUNT];
static const test_violation_t ts_violation_kinds[TEST_VIOLATION_COUNT] = {
    TEST_VIOLATION_NONE_BUT_OPENED,        TEST_VIOLATION_CONTAINER_BUT_LEAF, TEST_VIOLATION_LEAF_WITHOUT_OPEN,
    TEST_VIOLATION_LINE_DONE_WITHOUT_OPEN, TEST_VIOLATION_UNKNOWN_RESULT,     TEST_VIOLATION_TOO_MANY,
    TEST_VIOLATION_OPEN_AFTER_LEAF,        TEST_VIOLATION_FOREIGN_SYNTAX,     TEST_VIOLATION_NULL_ARGUMENTS,
    TEST_VIOLATION_NODE_WITH_PARENT,       TEST_VIOLATION_DOCUMENT_NODE,      TEST_VIOLATION_CONTENT_WITHOUT_OPEN,
    TEST_VIOLATION_CONTENT_TO_CONTAINER,   TEST_VIOLATION_INVALID_CHILD,      TEST_VIOLATION_OPEN_IN_CONTINUE};

/* 契約違反をする構文 self で、新しい状態を持つ引用のノードを開く（結果は返さず無視する） */
static void ts_violation_open_self(amark_block_context_t *ctx, const amark_block_syntax_t *self)
{
    ts_state_t *state = ts_state_create();

    if (state != NULL)
    {
        (void)ts_open(ctx, self, AMARK_NODE_BLOCK_QUOTE, NULL, state, NULL);
    }
}

static amark_error_t ts_violation_start(amark_block_context_t *ctx, void *user_data, amark_block_start_result_t *result)
{
    test_violation_t kind = *(const test_violation_t *)user_data;
    const amark_block_syntax_t *self = &ts_violations[kind];
    amark_node_t *node = NULL;
    amark_node_t *child = NULL;
    int i;

    *result = AMARK_BLOCK_START_NONE;
    if (!ts_container_marker(ctx, '!'))
    {
        return AMARK_OK;
    }

    switch (kind)
    {
    case TEST_VIOLATION_NONE_BUT_OPENED:
        ts_violation_open_self(ctx, self);
        break;

    case TEST_VIOLATION_CONTAINER_BUT_LEAF:
        (void)ts_open(ctx, &ts_violation_leaf, AMARK_NODE_THEMATIC_BREAK, NULL, NULL, NULL);
        *result = AMARK_BLOCK_START_CONTAINER;
        break;

    case TEST_VIOLATION_LEAF_WITHOUT_OPEN:
        *result = AMARK_BLOCK_START_LEAF;
        break;

    case TEST_VIOLATION_LINE_DONE_WITHOUT_OPEN:
        *result = AMARK_BLOCK_START_LINE_DONE;
        break;

    case TEST_VIOLATION_UNKNOWN_RESULT:
        ts_violation_open_self(ctx, self);
        *result = (amark_block_start_result_t)99;
        break;

    case TEST_VIOLATION_TOO_MANY:
        for (i = 0; i <= AMARK_BLOCK_OPEN_MAX_PER_START; i++)
        {
            ts_violation_open_self(ctx, self);
        }
        *result = AMARK_BLOCK_START_CONTAINER;
        break;

    case TEST_VIOLATION_OPEN_AFTER_LEAF:
        (void)ts_open(ctx, &ts_violation_leaf, AMARK_NODE_THEMATIC_BREAK, NULL, NULL, NULL);
        ts_violation_open_self(ctx, self);
        *result = AMARK_BLOCK_START_LEAF;
        break;

    case TEST_VIOLATION_FOREIGN_SYNTAX:
        (void)ts_open(ctx, &ts_fence, AMARK_NODE_CODE_BLOCK, NULL, ts_state_create(), NULL);
        (void)ts_open(ctx, &ts_violation_leaf, AMARK_NODE_THEMATIC_BREAK, NULL, NULL, NULL);
        *result = AMARK_BLOCK_START_LEAF;
        break;

    case TEST_VIOLATION_NULL_ARGUMENTS:
        if (amark_node_create(AMARK_NODE_BLOCK_QUOTE, &node) == AMARK_OK)
        {
            (void)amark_block_context_open(ctx, NULL, node, NULL);
        }
        (void)amark_block_context_open(ctx, self, NULL, ts_state_create());
        break;

    case TEST_VIOLATION_NODE_WITH_PARENT:
        if ((amark_node_create(AMARK_NODE_BLOCK_QUOTE, &node) == AMARK_OK) &&
            (amark_node_create(AMARK_NODE_BLOCK_QUOTE, &child) == AMARK_OK) &&
            (amark_node_append_child(node, child) == AMARK_OK))
        {
            (void)amark_block_context_open(ctx, self, child, ts_state_create());
            child = NULL; /* node の子として node とともに破棄する */
        }
        amark_node_destroy(child);
        amark_node_destroy(node);
        break;

    case TEST_VIOLATION_DOCUMENT_NODE:
        (void)amark_block_context_open(ctx, self, amark_block_context_get_container(ctx), ts_state_create());
        break;

    case TEST_VIOLATION_CONTENT_WITHOUT_OPEN:
        (void)amark_block_context_add_content(ctx, amark_slice_from_cstr("x"));
        break;

    case TEST_VIOLATION_CONTENT_TO_CONTAINER:
        ts_violation_open_self(ctx, self);
        (void)amark_block_context_add_content(ctx, amark_slice_from_cstr("x"));
        *result = AMARK_BLOCK_START_CONTAINER;
        break;

    case TEST_VIOLATION_INVALID_CHILD:
        (void)ts_open(ctx, &ts_violation_leaf, AMARK_NODE_TEXT, NULL, NULL, NULL);
        *result = AMARK_BLOCK_START_LEAF;
        break;

    case TEST_VIOLATION_OPEN_IN_CONTINUE:
        ts_violation_open_self(ctx, self);
        *result = AMARK_BLOCK_START_CONTAINER;
        break;

    default:
        break;
    }

    return AMARK_OK;
}

static amark_error_t ts_violation_continue(amark_block_context_t *ctx, amark_node_t *node, void *state, void *user_data,
                                           amark_block_continue_result_t *result)
{
    test_violation_t kind = *(const test_violation_t *)user_data;

    (void)node;
    (void)state;

    *result = AMARK_BLOCK_CONTINUE_NO;
    if (ts_container_marker(ctx, '!'))
    {
        if (kind == TEST_VIOLATION_OPEN_IN_CONTINUE)
        {
            (void)ts_open(ctx, &ts_violation_leaf, AMARK_NODE_THEMATIC_BREAK, NULL, NULL, NULL);
        }

        *result = AMARK_BLOCK_CONTINUE_YES;
    }

    return AMARK_OK;
}

#define TS_VIOLATION(i)                                                                                                \
    {                                                                                                                  \
        TS_SLICE("violation"), 0, "!", AMARK_BLOCK_CONTENT_BLOCKS, 0, ts_violation_start, ts_violation_continue, NULL, \
            NULL, NULL, ts_state_destroy, (void *)&ts_violation_kinds[i]                                               \
    }

static const amark_block_syntax_t ts_violations[TEST_VIOLATION_COUNT] = {
    TS_VIOLATION(0),  TS_VIOLATION(1),  TS_VIOLATION(2),  TS_VIOLATION(3),  TS_VIOLATION(4),
    TS_VIOLATION(5),  TS_VIOLATION(6),  TS_VIOLATION(7),  TS_VIOLATION(8),  TS_VIOLATION(9),
    TS_VIOLATION(10), TS_VIOLATION(11), TS_VIOLATION(12), TS_VIOLATION(13), TS_VIOLATION(14)};

static const amark_block_syntax_t ts_violation_leaf = {
    TS_SLICE("violation_leaf"), 0, NULL, AMARK_BLOCK_CONTENT_NONE, 0, NULL, NULL, NULL, NULL, NULL, NULL, NULL};

const amark_block_syntax_t *test_syntax_violation(test_violation_t kind)
{
    if (((int)kind < 0) || (kind >= TEST_VIOLATION_COUNT))
    {
        return NULL;
    }

    return &ts_violations[kind];
}

const amark_block_syntax_t *test_syntax_violation_leaf(void)
{
    return &ts_violation_leaf;
}

/* ---- インライン構文 ---- */

/* 内容の offset から同じ文字 c が続く長さ */
static size_t ts_inline_run(amark_slice_t content, size_t offset, char c)
{
    size_t end = offset;

    while ((end < content.len) && (content.data[end] == c))
    {
        end++;
    }

    return end - offset;
}

/* コードスパン相当: n 個の "`" の並びから、ちょうど n 個の "`" の並びまでを code にする */
static amark_error_t ts_code_parse(amark_inline_context_t *ctx, void *user_data, bool *handled)
{
    amark_slice_t content = amark_inline_context_get_content(ctx);
    size_t offset = amark_inline_context_get_offset(ctx);
    size_t open = ts_inline_run(content, offset, '`');
    size_t i = offset + open;
    amark_error_t err;

    (void)user_data;
    ts_inline_calls++;

    while (i < content.len)
    {
        size_t run = ts_inline_run(content, i, '`');
        amark_node_t *code = NULL;

        if (run == 0)
        {
            i++;
            continue;
        }

        if (run != open)
        {
            i += run;
            continue;
        }

        err = amark_node_create(AMARK_NODE_CODE, &code);
        if (err != AMARK_OK)
        {
            return err;
        }

        err = amark_node_set_literal(code, amark_slice_make(content.data + offset + open, i - offset - open));
        if (err != AMARK_OK)
        {
            amark_node_destroy(code);
            return err;
        }

        err = amark_inline_context_append_node(ctx, code);
        if (err != AMARK_OK)
        {
            return err;
        }

        amark_inline_context_advance(ctx, i + run - offset);
        *handled = true;
        return AMARK_OK;
    }

    /* 閉じがなければ並び全体をテキストにする（並びの途中の "`" で呼ばれ直さない） */
    err = amark_inline_context_append_text(ctx, amark_slice_make(content.data + offset, open));
    if (err != AMARK_OK)
    {
        return err;
    }

    amark_inline_context_advance(ctx, open);
    *handled = true;

    return AMARK_OK;
}

/* 改行相当: 直前のスペースを取り除き、2 個以上なら line_break、そうでなければ soft_break */
static amark_error_t ts_break_parse(amark_inline_context_t *ctx, void *user_data, bool *handled)
{
    size_t trimmed = amark_inline_context_trim_trailing_spaces(ctx);
    amark_node_t *node = NULL;
    amark_error_t err;

    (void)user_data;
    ts_inline_calls++;
    ts_logf("br(%lu) ", (unsigned long)trimmed);

    err = amark_node_create((trimmed >= 2) ? AMARK_NODE_LINE_BREAK : AMARK_NODE_SOFT_BREAK, &node);
    if (err != AMARK_OK)
    {
        return err;
    }

    err = amark_inline_context_append_node(ctx, node);
    if (err != AMARK_OK)
    {
        return err;
    }

    amark_inline_context_advance(ctx, 1);
    *handled = true;

    return AMARK_OK;
}

/* "$" の構文 a（優先順位 0）: "$a" を保留テキスト "A" にする */
static amark_error_t ts_dollar_a_parse(amark_inline_context_t *ctx, void *user_data, bool *handled)
{
    amark_slice_t content = amark_inline_context_get_content(ctx);
    size_t offset = amark_inline_context_get_offset(ctx);
    amark_error_t err;

    (void)user_data;
    ts_inline_calls++;
    ts_logf("da@%lu ", (unsigned long)offset);

    if (((offset + 1) >= content.len) || (content.data[offset + 1] != 'a'))
    {
        return AMARK_OK;
    }

    err = amark_inline_context_append_text(ctx, amark_slice_from_cstr("A"));
    if (err != AMARK_OK)
    {
        return err;
    }

    amark_inline_context_advance(ctx, 2);
    *handled = true;

    return AMARK_OK;
}

/* "$" の構文 b（優先順位 1）: "$" と次の 1 バイトを text ノード "B" にする（ノードとして追加する） */
static amark_error_t ts_dollar_b_parse(amark_inline_context_t *ctx, void *user_data, bool *handled)
{
    amark_slice_t content = amark_inline_context_get_content(ctx);
    size_t offset = amark_inline_context_get_offset(ctx);
    amark_node_t *text = NULL;
    amark_error_t err;

    (void)user_data;
    ts_inline_calls++;
    ts_logf("db@%lu ", (unsigned long)offset);

    if ((offset + 1) >= content.len)
    {
        return AMARK_OK;
    }

    err = amark_node_create(AMARK_NODE_TEXT, &text);
    if (err != AMARK_OK)
    {
        return err;
    }

    err = amark_node_set_literal(text, amark_slice_from_cstr("B"));
    if (err != AMARK_OK)
    {
        amark_node_destroy(text);
        return err;
    }

    err = amark_inline_context_append_node(ctx, text);
    if (err != AMARK_OK)
    {
        return err;
    }

    amark_inline_context_advance(ctx, 2);
    *handled = true;

    return AMARK_OK;
}

/*
 * 進まない構文: 保留テキストの末尾のスペースを取り除き、テキスト "X"、code "Y"、テキスト "Z" を追加して、
 * 位置を進めずに handled = true と答える
 */
static amark_error_t ts_stall_parse(amark_inline_context_t *ctx, void *user_data, bool *handled)
{
    size_t trimmed = amark_inline_context_trim_trailing_spaces(ctx);
    amark_node_t *code = NULL;
    amark_error_t err;

    (void)user_data;
    ts_inline_calls++;
    ts_logf("st(%lu) ", (unsigned long)trimmed);

    err = amark_inline_context_append_text(ctx, amark_slice_from_cstr("X"));
    if (err != AMARK_OK)
    {
        return err;
    }

    err = amark_node_create(AMARK_NODE_CODE, &code);
    if (err != AMARK_OK)
    {
        return err;
    }

    err = amark_node_set_literal(code, amark_slice_from_cstr("Y"));
    if (err != AMARK_OK)
    {
        amark_node_destroy(code);
        return err;
    }

    err = amark_inline_context_append_node(ctx, code);
    if (err != AMARK_OK)
    {
        return err;
    }

    err = amark_inline_context_append_text(ctx, amark_slice_from_cstr("Z"));
    if (err != AMARK_OK)
    {
        return err;
    }

    *handled = true;

    return AMARK_OK;
}

/* block の番号（記録の後で初めて見たノードから 1, 2, ... と振る。容量を超えたら 0） */
static unsigned long ts_probe_block_id(const amark_node_t *block)
{
    size_t i;

    for (i = 0; i < ts_probe_block_count; i++)
    {
        if (ts_probe_blocks[i] == block)
        {
            return (unsigned long)(i + 1);
        }
    }

    if (ts_probe_block_count == TS_PROBE_BLOCK_CAPACITY)
    {
        return 0;
    }

    ts_probe_blocks[ts_probe_block_count++] = block;

    return (unsigned long)ts_probe_block_count;
}

/* node を含む木の根の部分木にある text ノードの数 */
static unsigned long ts_count_texts(amark_node_t *node)
{
    amark_node_iter_t iter;
    unsigned long count = 0;

    while (amark_node_get_parent(node) != NULL)
    {
        node = amark_node_get_parent(node);
    }

    amark_node_iter_init(&iter, node);
    while (amark_node_iter_next(&iter) != AMARK_NODE_ITER_DONE)
    {
        if ((amark_node_iter_get_event(&iter) == AMARK_NODE_ITER_ENTER) &&
            (amark_node_get_type(amark_node_iter_get_node(&iter)) == AMARK_NODE_TEXT))
        {
            count++;
        }
    }

    return count;
}

/*
 * 観測用の構文: 呼ばれると "?<対象の番号>:<対象の種別名>@<位置>/<内容> t<文書の text ノードの数> " を
 * 記録し、処理しない
 */
static amark_error_t ts_probe_parse(amark_inline_context_t *ctx, void *user_data, bool *handled)
{
    amark_node_t *block = amark_inline_context_get_block(ctx);
    amark_slice_t content = amark_inline_context_get_content(ctx);
    amark_slice_t kind = amark_node_kind_get_name(amark_node_get_kind(block));

    (void)user_data;
    ts_inline_calls++;
    (void)handled;

    ts_logf("?%lu:", ts_probe_block_id(block));
    ts_log_append(kind.data, kind.len);
    ts_logf("@%lu/", (unsigned long)amark_inline_context_get_offset(ctx));
    ts_log_append(content.data, content.len);
    ts_logf(" t%lu ", ts_count_texts(block));

    return AMARK_OK;
}

/* 残りを読み飛ばす構文: 大きすぎる advance で内容の終わりまで進め、"rest@<前>-><後> " を記録する */
static amark_error_t ts_rest_parse(amark_inline_context_t *ctx, void *user_data, bool *handled)
{
    size_t before = amark_inline_context_get_offset(ctx);

    (void)user_data;
    ts_inline_calls++;

    amark_inline_context_advance(ctx, (size_t)-1);
    ts_logf("rest@%lu->%lu ", (unsigned long)before, (unsigned long)amark_inline_context_get_offset(ctx));
    *handled = true;

    return AMARK_OK;
}

/* 参照の鍵の最大のバイト数（";" の走査を有界にし、"&" の大量の繰り返しで二乗の手間にしない） */
#define TS_REF_KEY_MAX 64u

/* 参照の構文: "&<鍵>;" の鍵を名前空間 "test_ref" の定義テーブルで探し、あれば値をテキストにする */
static amark_error_t ts_ref_parse(amark_inline_context_t *ctx, void *user_data, bool *handled)
{
    amark_slice_t content = amark_inline_context_get_content(ctx);
    size_t offset = amark_inline_context_get_offset(ctx);
    size_t end = offset + 1;
    size_t limit = ((content.len - end) > TS_REF_KEY_MAX) ? (end + TS_REF_KEY_MAX + 1u) : content.len;
    const char *value;
    amark_error_t err;

    (void)user_data;
    ts_inline_calls++;

    while ((end < limit) && (content.data[end] != ';'))
    {
        end++;
    }

    if (end >= limit)
    {
        return AMARK_OK;
    }

    value = (const char *)amark_definition_table_find(amark_inline_context_get_definitions(ctx),
                                                      amark_slice_from_cstr("test_ref"),
                                                      amark_slice_make(content.data + offset + 1, end - offset - 1));
    if (value == NULL)
    {
        return AMARK_OK;
    }

    err = amark_inline_context_append_text(ctx, amark_slice_from_cstr(value));
    if (err != AMARK_OK)
    {
        return err;
    }

    amark_inline_context_advance(ctx, end + 1 - offset);
    *handled = true;

    return AMARK_OK;
}

/* 契約違反をする構文: 解析中の対象自身（親を持つ）を append_node に渡し、失敗を無視して処理したと答える */
static amark_error_t ts_bad_parse(amark_inline_context_t *ctx, void *user_data, bool *handled)
{
    (void)user_data;
    ts_inline_calls++;

    (void)amark_inline_context_append_node(ctx, amark_inline_context_get_block(ctx));
    amark_inline_context_advance(ctx, 1);
    *handled = true;

    return AMARK_OK;
}

/* スペースの構文: 保留テキストの末尾のスペースを取り除いて、処理しない（取り消しで戻る） */
static amark_error_t ts_space_trim_parse(amark_inline_context_t *ctx, void *user_data, bool *handled)
{
    (void)user_data;
    ts_inline_calls++;
    (void)handled;

    (void)amark_inline_context_trim_trailing_spaces(ctx);

    return AMARK_OK;
}

/*
 * 処理しない構文: 末尾のスペースを取り除き、テキスト "Q"、code "C"、テキスト "R  " を追加し、もう一度
 * 末尾のスペースを取り除いて、handled を偽のまま返す。"dc(<1 回目に取り除いた数>) " を記録する
 */
static amark_error_t ts_decline_parse(amark_inline_context_t *ctx, void *user_data, bool *handled)
{
    size_t trimmed = amark_inline_context_trim_trailing_spaces(ctx);
    amark_node_t *code = NULL;
    amark_error_t err;

    (void)user_data;
    ts_inline_calls++;
    (void)handled;
    ts_logf("dc(%lu) ", (unsigned long)trimmed);

    err = amark_inline_context_append_text(ctx, amark_slice_from_cstr("Q"));
    if (err != AMARK_OK)
    {
        return err;
    }

    err = amark_node_create(AMARK_NODE_CODE, &code);
    if (err != AMARK_OK)
    {
        return err;
    }

    err = amark_node_set_literal(code, amark_slice_from_cstr("C"));
    if (err != AMARK_OK)
    {
        amark_node_destroy(code);
        return err;
    }

    err = amark_inline_context_append_node(ctx, code);
    if (err != AMARK_OK)
    {
        return err;
    }

    err = amark_inline_context_append_text(ctx, amark_slice_from_cstr("R  "));
    if (err != AMARK_OK)
    {
        return err;
    }

    (void)amark_inline_context_trim_trailing_spaces(ctx);

    return AMARK_OK;
}

/*
 * 不正なテキストの構文: "a\0b"、"\xFF"、"ok" を append_text に渡し、それぞれの結果が
 * AMARK_ERROR_INVALID_ARGUMENT なら "x"、AMARK_OK なら "o"、それ以外は "?" を "bt(<3 文字>) " と記録し、
 * 失敗を無視して 1 バイト進めて処理したと答える
 */
static amark_error_t ts_bad_text_parse(amark_inline_context_t *ctx, void *user_data, bool *handled)
{
    static const amark_slice_t texts[3] = {{"a\0b", 3}, {"\xFF", 1}, {"ok", 2}};
    char marks[4];
    size_t i;

    (void)user_data;
    ts_inline_calls++;

    for (i = 0; i < 3; i++)
    {
        amark_error_t err = amark_inline_context_append_text(ctx, texts[i]);

        marks[i] = (err == AMARK_ERROR_INVALID_ARGUMENT) ? 'x' : ((err == AMARK_OK) ? 'o' : '?');
    }

    marks[3] = '\0';
    ts_logf("bt(%s) ", marks);
    amark_inline_context_advance(ctx, 1);
    *handled = true;

    return AMARK_OK;
}

/* ---- デリミタの構文 ---- */

/* 拡張 test_delimiter の種別（test_syntax_add_delimiter_extension が設定する） */
static const amark_node_kind_t *ts_strike_kind;
static const amark_node_kind_t *ts_wave_kind;

/* 空白（スペース、タブ、改行）か */
static bool ts_inline_space(char c)
{
    return (c == ' ') || (c == '\t') || (c == '\n');
}

/*
 * 現在の位置の並び（長さ run）の簡略化した flanking: 直後に空白でない文字があれば開ける、直前に空白でない
 * 文字があれば閉じられる
 */
static void ts_flanking(amark_inline_context_t *ctx, size_t run, bool *can_open, bool *can_close)
{
    amark_slice_t content = amark_inline_context_get_content(ctx);
    size_t offset = amark_inline_context_get_offset(ctx);

    *can_open = ((offset + run) < content.len) && !ts_inline_space(content.data[offset + run]);
    *can_close = (offset > 0) && !ts_inline_space(content.data[offset - 1]);
}

/* 拡張種別 kind の空のノードを *node に作る（拡張を追加する前で種別がなければ AMARK_ERROR_INVALID_ARGUMENT） */
static amark_error_t ts_delimiter_node(const amark_node_kind_t *kind, amark_node_t **node)
{
    return (kind != NULL) ? amark_node_create_with_kind(kind, node) : AMARK_ERROR_INVALID_ARGUMENT;
}

/* 強調相当の rule of 3: どちらかが両用で、長さの和が 3 の倍数かつ両方が 3 の倍数でなければ 0 */
static size_t ts_emphasis_match(const amark_delimiter_info_t *opener, const amark_delimiter_info_t *closer,
                                void *user_data)
{
    (void)user_data;
    ts_delimiter_matches++;

    if (((opener->can_open && opener->can_close) || (closer->can_open && closer->can_close)) &&
        (((opener->original_len + closer->original_len) % 3u) == 0) &&
        !(((opener->original_len % 3u) == 0) && ((closer->original_len % 3u) == 0)))
    {
        return 0;
    }

    return ((opener->len >= 2) && (closer->len >= 2)) ? 2 : 1;
}

/* 強調相当の閉じ側の分類: (開けるなら 3) + (積んだときの長さ % 3) */
static unsigned ts_emphasis_class(const amark_delimiter_info_t *closer, void *user_data)
{
    ts_callbacks++;
    (void)user_data;

    return (closer->can_open ? 3u : 0u) + (unsigned)(closer->original_len % 3u);
}

/* 強調相当のノード: 1 個なら emphasis、2 個なら strong */
static amark_error_t ts_emphasis_create(amark_inline_context_t *ctx, size_t used, void *user_data, amark_node_t **node)
{
    ts_callbacks++;
    (void)ctx;
    (void)user_data;

    return amark_node_create((used >= 2) ? AMARK_NODE_STRONG : AMARK_NODE_EMPHASIS, node);
}

static const amark_delimiter_handler_t ts_emphasis_handler = {ts_emphasis_match, ts_emphasis_class, ts_emphasis_create,
                                                              NULL};

/* 取り消し線相当の照合: 長さが等しく 1 か 2 ならその長さ、それ以外は 0 */
static size_t ts_strike_match(const amark_delimiter_info_t *opener, const amark_delimiter_info_t *closer,
                              void *user_data)
{
    (void)user_data;
    ts_delimiter_matches++;

    return ((opener->len == closer->len) && (closer->len <= 2)) ? closer->len : 0;
}

/* 分類 0 だけ */
static unsigned ts_class_zero(const amark_delimiter_info_t *closer, void *user_data)
{
    ts_callbacks++;
    (void)closer;
    (void)user_data;

    return 0;
}

/*
 * 取り消し線相当の閉じ側の分類: 積んだときの長さ（AMARK_DELIMITER_CLASS_COUNT - 1 で頭打ち）。長さの等しい
 * 組だけが一致するので、ある長さの閉じ側と一致しなかった開き側は、同じ長さの後続の閉じ側とも一致しない
 */
static unsigned ts_strike_class(const amark_delimiter_info_t *closer, void *user_data)
{
    ts_callbacks++;
    (void)user_data;

    return (closer->original_len < AMARK_DELIMITER_CLASS_COUNT) ? (unsigned)closer->original_len
                                                                : (AMARK_DELIMITER_CLASS_COUNT - 1u);
}

/* 拡張種別 strikethrough のノード */
static amark_error_t ts_strike_create(amark_inline_context_t *ctx, size_t used, void *user_data, amark_node_t **node)
{
    ts_callbacks++;
    (void)ctx;
    (void)used;
    (void)user_data;

    return ts_delimiter_node(ts_strike_kind, node);
}

static const amark_delimiter_handler_t ts_strike_handler = {ts_strike_match, ts_strike_class, ts_strike_create, NULL};

/* 波線相当の照合: 短い方の長さ（取り消し線相当と同じ文字 "~" の、別の処理器） */
static size_t ts_wave_match(const amark_delimiter_info_t *opener, const amark_delimiter_info_t *closer, void *user_data)
{
    (void)user_data;
    ts_delimiter_matches++;

    return (opener->len < closer->len) ? opener->len : closer->len;
}

/* 拡張種別 wave のノード。"wv(<解析中のブロックの種別名>,<used>) " を記録する */
static amark_error_t ts_wave_create(amark_inline_context_t *ctx, size_t used, void *user_data, amark_node_t **node)
{
    amark_slice_t name = amark_node_kind_get_name(amark_node_get_kind(amark_inline_context_get_block(ctx)));

    ts_callbacks++;
    (void)user_data;
    ts_logf("wv(%.*s,%lu) ", (int)name.len, (name.data != NULL) ? name.data : "", (unsigned long)used);

    return ts_delimiter_node(ts_wave_kind, node);
}

static const amark_delimiter_handler_t ts_wave_handler = {ts_wave_match, ts_class_zero, ts_wave_create, NULL};

/* 強調相当: "*" と "_" の並びを、簡略化した flanking で強調相当の処理器のデリミタとして積む */
static amark_error_t ts_emphasis_parse(amark_inline_context_t *ctx, void *user_data, bool *handled)
{
    amark_slice_t content = amark_inline_context_get_content(ctx);
    size_t offset = amark_inline_context_get_offset(ctx);
    size_t run = ts_inline_run(content, offset, content.data[offset]);
    bool can_open = false;
    bool can_close = false;
    amark_error_t err;

    (void)user_data;
    ts_inline_calls++;

    ts_flanking(ctx, run, &can_open, &can_close);
    err = amark_inline_context_push_delimiter(ctx, &ts_emphasis_handler, run, can_open, can_close);
    if (err != AMARK_OK)
    {
        return err;
    }

    *handled = true;

    return AMARK_OK;
}

/*
 * 取り消し線相当: 1〜2 個の "~" の並びを取り消し線相当の処理器のデリミタとして積む。3 個以上の並びは
 * 全体をテキストにする
 */
static amark_error_t ts_strike_parse(amark_inline_context_t *ctx, void *user_data, bool *handled)
{
    amark_slice_t content = amark_inline_context_get_content(ctx);
    size_t offset = amark_inline_context_get_offset(ctx);
    size_t run = ts_inline_run(content, offset, '~');
    bool can_open = false;
    bool can_close = false;
    amark_error_t err;

    (void)user_data;
    ts_inline_calls++;

    if (run > 2)
    {
        err = amark_inline_context_append_text(ctx, amark_slice_make(content.data + offset, run));
        if (err != AMARK_OK)
        {
            return err;
        }

        amark_inline_context_advance(ctx, run);
        *handled = true;
        return AMARK_OK;
    }

    ts_flanking(ctx, run, &can_open, &can_close);
    err = amark_inline_context_push_delimiter(ctx, &ts_strike_handler, run, can_open, can_close);
    if (err != AMARK_OK)
    {
        return err;
    }

    *handled = true;

    return AMARK_OK;
}

/* 波線相当（取り消し線相当より先に試す）: 3 個以上の "~" の並びを波線相当の処理器のデリミタとして積む */
static amark_error_t ts_wave_parse(amark_inline_context_t *ctx, void *user_data, bool *handled)
{
    amark_slice_t content = amark_inline_context_get_content(ctx);
    size_t offset = amark_inline_context_get_offset(ctx);
    size_t run = ts_inline_run(content, offset, '~');
    bool can_open = false;
    bool can_close = false;
    amark_error_t err;

    (void)user_data;
    ts_inline_calls++;

    if (run < 3)
    {
        return AMARK_OK;
    }

    ts_flanking(ctx, run, &can_open, &can_close);
    err = amark_inline_context_push_delimiter(ctx, &ts_wave_handler, run, can_open, can_close);
    if (err != AMARK_OK)
    {
        return err;
    }

    *handled = true;

    return AMARK_OK;
}

/* "=" の並びを開けて閉じられる取り消し線相当のデリミタとして積んでから、処理しなかったと答える */
static amark_error_t ts_delim_decline_parse(amark_inline_context_t *ctx, void *user_data, bool *handled)
{
    amark_slice_t content = amark_inline_context_get_content(ctx);
    size_t offset = amark_inline_context_get_offset(ctx);
    amark_error_t err;

    (void)user_data;
    (void)handled;
    ts_inline_calls++;

    err = amark_inline_context_push_delimiter(ctx, &ts_strike_handler, ts_inline_run(content, offset, '='), true, true);
    ts_logf("dd(%s) ", (err == AMARK_OK) ? "o" : "x");

    return err;
}

/* match が欠けた処理器 */
static const amark_delimiter_handler_t ts_no_match_handler = {NULL, ts_class_zero, ts_strike_create, NULL};

/* エラーの記録の 1 文字: AMARK_ERROR_INVALID_ARGUMENT なら x、AMARK_OK なら o、それ以外は ? */
static char ts_error_mark(amark_error_t err)
{
    return (err == AMARK_ERROR_INVALID_ARGUMENT) ? 'x' : ((err == AMARK_OK) ? 'o' : '?');
}

/*
 * デリミタの契約違反: 処理器が NULL、match が欠けた処理器、長さ 0、残りを超える長さ、同じ文字の並びで
 * ない長さ（"#" の次の 1 バイトまで）で push_delimiter を呼び、1 バイト進めて、次のバイトが非 ASCII なら
 * その 1 バイトの並びで push_delimiter を呼ぶ（そうでなければ "-"）。結果を "bd(<6 文字>) " と記録して、
 * 失敗を無視して処理したと答える
 */
static amark_error_t ts_bad_delim_parse(amark_inline_context_t *ctx, void *user_data, bool *handled)
{
    size_t rest = amark_inline_context_get_content(ctx).len - amark_inline_context_get_offset(ctx);
    amark_slice_t content = amark_inline_context_get_content(ctx);
    char marks[7];

    (void)user_data;
    ts_inline_calls++;

    marks[0] = ts_error_mark(amark_inline_context_push_delimiter(ctx, NULL, 1, true, true));
    marks[1] = ts_error_mark(amark_inline_context_push_delimiter(ctx, &ts_no_match_handler, 1, true, true));
    marks[2] = ts_error_mark(amark_inline_context_push_delimiter(ctx, &ts_strike_handler, 0, true, true));
    marks[3] = ts_error_mark(amark_inline_context_push_delimiter(ctx, &ts_strike_handler, rest + 1, true, true));
    marks[4] = ts_error_mark(amark_inline_context_push_delimiter(ctx, &ts_strike_handler, 2, true, true));

    /* "#" の次の非 ASCII のバイト（多バイト文字の先頭）から 1 バイトの並び */
    amark_inline_context_advance(ctx, 1);
    marks[5] = '-';
    if ((rest > 1) && (((unsigned char)content.data[amark_inline_context_get_offset(ctx)]) >= 0x80u))
    {
        marks[5] = ts_error_mark(amark_inline_context_push_delimiter(ctx, &ts_strike_handler, 1, true, true));
    }

    marks[6] = '\0';
    ts_logf("bd(%s) ", marks);
    *handled = true;

    return AMARK_OK;
}

/*
 * create の中で出力の文脈関数を呼ぶ処理器: append_text、append_node（text ノード）、push_delimiter、
 * trim_trailing_spaces を呼び、結果と解析中のブロックの種別名を "bc(<4 文字>,<種別名>) " と記録して
 * （trim は 0 なら o）、失敗を無視して emphasis を作る
 */
static amark_error_t ts_bad_create(amark_inline_context_t *ctx, size_t used, void *user_data, amark_node_t **node)
{
    amark_slice_t name = amark_node_kind_get_name(amark_node_get_kind(amark_inline_context_get_block(ctx)));
    amark_node_t *text = NULL;
    char marks[5];
    amark_error_t err;

    (void)used;
    (void)user_data;

    marks[0] = ts_error_mark(amark_inline_context_append_text(ctx, amark_slice_from_cstr("t")));
    err = amark_node_create(AMARK_NODE_TEXT, &text);
    if (err != AMARK_OK)
    {
        return err;
    }

    marks[1] = ts_error_mark(amark_inline_context_append_node(ctx, text));
    marks[2] = ts_error_mark(amark_inline_context_push_delimiter(ctx, &ts_strike_handler, 1, true, true));
    marks[3] = (amark_inline_context_trim_trailing_spaces(ctx) == 0) ? 'o' : '?';
    marks[4] = '\0';
    ts_logf("bc(%s,%.*s) ", marks, (int)name.len, (name.data != NULL) ? name.data : "");

    return amark_node_create(AMARK_NODE_EMPHASIS, node);
}

/* 常に一致する処理器（create が契約違反をする） */
static size_t ts_always_match(const amark_delimiter_info_t *opener, const amark_delimiter_info_t *closer,
                              void *user_data)
{
    (void)opener;
    (void)closer;
    (void)user_data;
    ts_delimiter_matches++;

    return 1;
}

static const amark_delimiter_handler_t ts_bad_create_handler = {ts_always_match, ts_class_zero, ts_bad_create, NULL};

/* "'" を、create で契約違反をする処理器の開けて閉じられるデリミタとして積む */
static amark_error_t ts_bad_create_parse(amark_inline_context_t *ctx, void *user_data, bool *handled)
{
    amark_error_t err;

    (void)user_data;
    ts_inline_calls++;

    err = amark_inline_context_push_delimiter(ctx, &ts_bad_create_handler, 1, true, true);
    if (err != AMARK_OK)
    {
        return err;
    }

    *handled = true;

    return AMARK_OK;
}

/*
 * create が不正なノードを返す処理器（user_data の番号で振る舞いを選ぶ）: 0 は解析中のブロック（親を持つ）を、
 * 1 は解析中の文書を AMARK_OK で返し、2 は新しい emphasis を *node に書いて AMARK_ERROR_INVALID_STATE を返す。
 * "bn(<番号>) " を記録する
 */
static amark_error_t ts_bad_node_create(amark_inline_context_t *ctx, size_t used, void *user_data, amark_node_t **node)
{
    int mode = *(const int *)user_data;
    amark_node_t *block = amark_inline_context_get_block(ctx);
    amark_error_t err;

    (void)used;
    ts_logf("bn(%d) ", mode);

    if (mode == 0)
    {
        *node = block;
        return AMARK_OK;
    }

    if (mode == 1)
    {
        while (amark_node_get_parent(block) != NULL)
        {
            block = amark_node_get_parent(block);
        }

        *node = block;
        return AMARK_OK;
    }

    err = amark_node_create(AMARK_NODE_EMPHASIS, node);
    if (err != AMARK_OK)
    {
        return err;
    }

    return AMARK_ERROR_INVALID_STATE;
}

static int ts_bad_node_modes[3] = {0, 1, 2};

static const amark_delimiter_handler_t ts_bad_node_handlers[3] = {
    {ts_always_match, ts_class_zero, ts_bad_node_create, &ts_bad_node_modes[0]},
    {ts_always_match, ts_class_zero, ts_bad_node_create, &ts_bad_node_modes[1]},
    {ts_always_match, ts_class_zero, ts_bad_node_create, &ts_bad_node_modes[2]}};

/* '"' の並び（長さ 1〜3、それ以上は 3 と同じ処理器）を、create が不正なノードを返す処理器のデリミタとして積む */
static amark_error_t ts_bad_node_parse(amark_inline_context_t *ctx, void *user_data, bool *handled)
{
    amark_slice_t content = amark_inline_context_get_content(ctx);
    size_t run = ts_inline_run(content, amark_inline_context_get_offset(ctx), '"');
    size_t index = (run > 3) ? 2 : (run - 1);
    amark_error_t err;

    (void)user_data;
    ts_inline_calls++;

    err = amark_inline_context_push_delimiter(ctx, &ts_bad_node_handlers[index], run, true, true);
    if (err != AMARK_OK)
    {
        return err;
    }

    *handled = true;

    return AMARK_OK;
}

/* ---- ブラケットの構文 ---- */

/* ラベルの取り出しで定義テーブルを探すラベルの長さの上限（長いラベルを探さず、閉じの手間を定数に抑える） */
#define TS_LABEL_MAX 64u

/* リンク相当の開き: "[" を TEST_BRACKET_LINK のフラグで積む */
static amark_error_t ts_link_open_parse(amark_inline_context_t *ctx, void *user_data, bool *handled)
{
    amark_error_t err;

    (void)user_data;
    ts_inline_calls++;

    err = amark_inline_context_push_bracket(ctx, 1, TEST_BRACKET_LINK, NULL);
    if (err != AMARK_OK)
    {
        return err;
    }

    *handled = true;

    return AMARK_OK;
}

/* 画像相当の開き: "![" を TEST_BRACKET_IMAGE のフラグで積む（"!" だけなら処理しない） */
static amark_error_t ts_image_open_parse(amark_inline_context_t *ctx, void *user_data, bool *handled)
{
    amark_slice_t content = amark_inline_context_get_content(ctx);
    size_t offset = amark_inline_context_get_offset(ctx);
    amark_error_t err;

    (void)user_data;
    ts_inline_calls++;

    if (((offset + 1) >= content.len) || (content.data[offset + 1] != '['))
    {
        return AMARK_OK;
    }

    err = amark_inline_context_push_bracket(ctx, 2, TEST_BRACKET_IMAGE, NULL);
    if (err != AMARK_OK)
    {
        return err;
    }

    *handled = true;

    return AMARK_OK;
}

/* 閉じの後ろの URL の最大のバイト数（走査を有界にし、"[a](" の大量の繰り返しで二乗の手間にしない） */
#define TS_DESTINATION_MAX 64u

/*
 * 閉じの後ろの "(<URL>)"（URL は空白と ")" を含まず、TS_DESTINATION_MAX バイト以下）を読み、あれば URL を *url に、
 * "](URL)" の長さを *consumed に書いて true を返す
 */
static bool ts_inline_destination(amark_slice_t content, size_t offset, amark_slice_t *url, size_t *consumed)
{
    size_t end = offset + 2;
    size_t limit;

    if (((offset + 1) >= content.len) || (content.data[offset + 1] != '('))
    {
        return false;
    }

    limit = ((content.len - end) > TS_DESTINATION_MAX) ? (end + TS_DESTINATION_MAX + 1u) : content.len;
    while ((end < limit) && (content.data[end] != ')') && !ts_inline_space(content.data[end]))
    {
        end++;
    }

    if ((end >= limit) || (content.data[end] != ')'))
    {
        return false;
    }

    *url = amark_slice_make(content.data + offset + 2, end - offset - 2);
    *consumed = end + 1 - offset;

    return true;
}

/*
 * リンクと画像の閉じ "]": 最も上の開きが無効なら取り除いて "]" をテキストにする。有効なら、後ろの
 * "(<URL>)" か、開きの直後から "]" までのラベルを名前空間 "test_ref" の定義テーブルで探した値を URL にして
 * 閉じる（画像の開きなら image、そうでなければ link を作り、link の後でリンクの開きを無効にする）。
 * どちらもなければ開きを取り除いて処理しなかったと答える（"]" はテキストになり、取り除きは取り消されない）。
 * 開きがなければ処理しない。ラベルを探すたびに "lb(<ラベル>) " を記録する
 */
static amark_error_t ts_link_close_parse(amark_inline_context_t *ctx, void *user_data, bool *handled)
{
    amark_slice_t content = amark_inline_context_get_content(ctx);
    size_t offset = amark_inline_context_get_offset(ctx);
    amark_inline_bracket_t *opener = amark_inline_context_get_top_bracket(ctx);
    amark_slice_t url = amark_slice_make(NULL, 0);
    size_t consumed = 0;
    bool image;
    amark_node_t *node = NULL;
    amark_error_t err;

    (void)user_data;
    ts_inline_calls++;

    if (opener == NULL)
    {
        return AMARK_OK;
    }

    if (!amark_inline_bracket_is_active(opener))
    {
        amark_inline_context_remove_bracket(ctx, opener);
        err = amark_inline_context_append_text(ctx, amark_slice_from_cstr("]"));
        if (err != AMARK_OK)
        {
            return err;
        }

        amark_inline_context_advance(ctx, 1);
        *handled = true;
        return AMARK_OK;
    }

    if (!ts_inline_destination(content, offset, &url, &consumed))
    {
        size_t start = amark_inline_bracket_get_content_offset(opener);
        amark_slice_t label = amark_slice_make(content.data + start, offset - start);
        const char *value = NULL;

        ts_log_append("lb(", 3);
        ts_log_append(label.data, (label.len <= TS_LABEL_MAX) ? label.len : TS_LABEL_MAX);
        ts_log_append(") ", 2);
        if (label.len <= TS_LABEL_MAX)
        {
            value = (const char *)amark_definition_table_find(amark_inline_context_get_definitions(ctx),
                                                              amark_slice_from_cstr("test_ref"), label);
        }

        if (value == NULL)
        {
            amark_inline_context_remove_bracket(ctx, opener);
            return AMARK_OK;
        }

        url = amark_slice_from_cstr(value);
        consumed = 1;
    }

    image = (amark_inline_bracket_get_flags(opener) & TEST_BRACKET_IMAGE) != 0;
    err = amark_node_create(image ? AMARK_NODE_IMAGE : AMARK_NODE_LINK, &node);
    if (err != AMARK_OK)
    {
        return err;
    }

    err = amark_node_set_url(node, url);
    if (err != AMARK_OK)
    {
        amark_node_destroy(node);
        return err;
    }

    amark_inline_context_advance(ctx, consumed);
    err = amark_inline_context_close_bracket(ctx, opener, node);
    if (err != AMARK_OK)
    {
        return err;
    }

    /* リンクの中にリンクを作らない: リンクの後で、それより前のリンクの開きを無効にする（画像では無効にしない） */
    if (!image)
    {
        amark_inline_context_deactivate_brackets(ctx, TEST_BRACKET_LINK);
    }

    *handled = true;

    return AMARK_OK;
}

/* "{" を開きとして積んでから処理しなかったと答える。"pd(<o / x>,<pushed の 1 / 0>) " を記録する */
static amark_error_t ts_push_decline_parse(amark_inline_context_t *ctx, void *user_data, bool *handled)
{
    bool pushed = false;
    amark_error_t err;

    (void)user_data;
    (void)handled;
    ts_inline_calls++;

    err = amark_inline_context_push_bracket(ctx, 1, TEST_BRACKET_LINK, &pushed);
    ts_logf("pd(%s,%d) ", (err == AMARK_OK) ? "o" : "x", pushed ? 1 : 0);

    return AMARK_OK;
}

/*
 * 最も上の開きを emphasis で閉じてから、位置を進めずに処理しなかったと答える（閉じは取り消せないので
 * 契約違反）。"cd(<o / x>) " を記録する。開きがなければ処理しない
 */
static amark_error_t ts_close_decline_parse(amark_inline_context_t *ctx, void *user_data, bool *handled)
{
    amark_inline_bracket_t *opener = amark_inline_context_get_top_bracket(ctx);
    amark_node_t *node = NULL;
    amark_error_t err;

    (void)user_data;
    (void)handled;
    ts_inline_calls++;

    if (opener == NULL)
    {
        return AMARK_OK;
    }

    err = amark_node_create(AMARK_NODE_EMPHASIS, &node);
    if (err != AMARK_OK)
    {
        return err;
    }

    err = amark_inline_context_close_bracket(ctx, opener, node);
    ts_logf("cd(%s) ", (err == AMARK_OK) ? "o" : "x");

    return AMARK_OK;
}

/*
 * ブラケットの契約違反: "|r" は NULL の開きで remove_bracket、"|d" は範囲外のフラグで deactivate_brackets を
 * 呼んで 2 バイト進める（"br " / "bz " を記録）。それ以外は、長さ 0、残りを超える長さ、範囲外のフラグで
 * push_bracket、NULL の開きで close_bracket（新しい emphasis。所有は移る）、親を持つノード（解析中の
 * ブロック）で close_bracket を呼び、1 バイト進めて、次のバイトが非 ASCII ならその 1 バイトで push_bracket を
 * 呼び（そうでなければ "-"）、"bb(<6 文字>) "（x は AMARK_ERROR_INVALID_ARGUMENT、o は AMARK_OK）と記録する。
 * いずれも失敗を無視して処理したと答える
 */
static amark_error_t ts_bad_bracket_parse(amark_inline_context_t *ctx, void *user_data, bool *handled)
{
    amark_slice_t content = amark_inline_context_get_content(ctx);
    size_t offset = amark_inline_context_get_offset(ctx);
    char next = ((offset + 1) < content.len) ? content.data[offset + 1] : '\0';
    amark_node_t *node = NULL;
    char marks[7];

    (void)user_data;
    ts_inline_calls++;

    if ((next == 'r') || (next == 'd'))
    {
        if (next == 'r')
        {
            amark_inline_context_remove_bracket(ctx, NULL);
        }
        else
        {
            amark_inline_context_deactivate_brackets(ctx, 1u << AMARK_BRACKET_FLAG_BITS);
        }

        ts_logf("b%c ", (next == 'r') ? 'r' : 'z');
        amark_inline_context_advance(ctx, 2);
        *handled = true;
        return AMARK_OK;
    }

    marks[0] = ts_error_mark(amark_inline_context_push_bracket(ctx, 0, 0, NULL));
    marks[1] = ts_error_mark(amark_inline_context_push_bracket(ctx, content.len - offset + 1, 0, NULL));
    marks[2] = ts_error_mark(amark_inline_context_push_bracket(ctx, 1, 1u << AMARK_BRACKET_FLAG_BITS, NULL));
    if (amark_node_create(AMARK_NODE_EMPHASIS, &node) != AMARK_OK)
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    marks[3] = ts_error_mark(amark_inline_context_close_bracket(ctx, NULL, node));
    marks[4] = ts_error_mark(amark_inline_context_close_bracket(ctx, amark_inline_context_get_top_bracket(ctx),
                                                                amark_inline_context_get_block(ctx)));
    amark_inline_context_advance(ctx, 1);
    marks[5] = '-';
    if (((offset + 1) < content.len) && (((unsigned char)content.data[offset + 1]) >= 0x80u))
    {
        marks[5] = ts_error_mark(amark_inline_context_push_bracket(ctx, 1, 0, NULL));
    }

    marks[6] = '\0';
    ts_logf("bb(%s) ", marks);
    *handled = true;

    return AMARK_OK;
}

static const amark_inline_syntax_t ts_inline_syntaxes[TEST_INLINE_SYNTAX_COUNT] = {
    {TS_SLICE("code_span"), 0, "`", ts_code_parse, NULL},
    {TS_SLICE("break"), 0, "\n", ts_break_parse, NULL},
    {TS_SLICE("dollar_a"), 0, "$", ts_dollar_a_parse, NULL},
    {TS_SLICE("dollar_b"), 1, "$", ts_dollar_b_parse, NULL},
    {TS_SLICE("stall"), 0, "%", ts_stall_parse, NULL},
    {TS_SLICE("probe"), 0, "?", ts_probe_parse, NULL},
    {TS_SLICE("rest"), 0, "^", ts_rest_parse, NULL},
    {TS_SLICE("ref_use"), 0, "&", ts_ref_parse, NULL},
    {TS_SLICE("bad_node"), 0, "@", ts_bad_parse, NULL},
    {TS_SLICE("space_trim"), 0, " ", ts_space_trim_parse, NULL},
    {TS_SLICE("decline"), 0, "+", ts_decline_parse, NULL},
    {TS_SLICE("bad_text"), 0, "<", ts_bad_text_parse, NULL},
    {TS_SLICE("emphasis"), 0, "*_", ts_emphasis_parse, NULL},
    {TS_SLICE("strike"), 0, "~", ts_strike_parse, NULL},
    {TS_SLICE("wave"), -1, "~", ts_wave_parse, NULL},
    {TS_SLICE("delim_decline"), 0, "=", ts_delim_decline_parse, NULL},
    {TS_SLICE("bad_delim"), 0, "#", ts_bad_delim_parse, NULL},
    {TS_SLICE("bad_create"), 0, "'", ts_bad_create_parse, NULL},
    {TS_SLICE("bad_node_create"), 0, "\"", ts_bad_node_parse, NULL},
    {TS_SLICE("link_open"), 0, "[", ts_link_open_parse, NULL},
    {TS_SLICE("image_open"), 0, "!", ts_image_open_parse, NULL},
    {TS_SLICE("link_close"), 0, "]", ts_link_close_parse, NULL},
    {TS_SLICE("push_decline"), 0, "{", ts_push_decline_parse, NULL},
    {TS_SLICE("close_decline"), 0, "}", ts_close_decline_parse, NULL},
    {TS_SLICE("bad_bracket"), 0, "|", ts_bad_bracket_parse, NULL}};

const amark_inline_syntax_t *test_syntax_inline(test_inline_syntax_id_t id)
{
    if (((int)id < 0) || (id >= TEST_INLINE_SYNTAX_COUNT))
    {
        return NULL;
    }

    return &ts_inline_syntaxes[id];
}

amark_error_t test_syntax_add_inline_extension(amark_dialect_t *dialect, const char *name,
                                               const amark_inline_syntax_t *const *syntaxes, size_t count)
{
    amark_extension_desc_t desc;

    memset(&desc, 0, sizeof(desc));
    desc.name = amark_slice_from_cstr(name);
    desc.inline_syntaxes = syntaxes;
    desc.inline_syntax_count = count;

    return ts_add(dialect, &desc, NULL);
}

amark_error_t test_syntax_add_delimiter_extension(amark_dialect_t *dialect, const char *name,
                                                  const amark_inline_syntax_t *const *syntaxes, size_t count)
{
    amark_node_kind_desc_t kinds[2];
    amark_extension_desc_t desc;
    amark_extension_t *ext = NULL;
    amark_error_t err;

    memset(kinds, 0, sizeof(kinds));
    kinds[0].name = amark_slice_from_cstr("strikethrough");
    kinds[0].category = AMARK_NODE_CATEGORY_INLINE;
    kinds[0].content = AMARK_NODE_CONTENT_INLINES;
    kinds[1] = kinds[0];
    kinds[1].name = amark_slice_from_cstr("wave");

    memset(&desc, 0, sizeof(desc));
    desc.name = amark_slice_from_cstr(name);
    desc.node_kinds = kinds;
    desc.node_kind_count = 2;
    desc.inline_syntaxes = syntaxes;
    desc.inline_syntax_count = count;

    err = ts_add(dialect, &desc, &ext);
    if (err != AMARK_OK)
    {
        return err;
    }

    ts_strike_kind = amark_extension_find_kind(ext, amark_slice_from_cstr("strikethrough"));
    ts_wave_kind = amark_extension_find_kind(ext, amark_slice_from_cstr("wave"));

    return AMARK_OK;
}

/* ---- 解析状態と後処理（拡張 state_a・state_b・state_c） ---- */

/* 拡張ごとの区別（部品の user_data） */
typedef struct ts_state_slot
{
    char tag;    /* 'a'、'b'、'c' */
    char marker; /* ブロック構文の記号 */
} ts_state_slot_t;

/* 解析ごとの状態 */
typedef struct ts_parse_state
{
    char tag;
    unsigned serial;
} ts_parse_state_t;

static ts_state_slot_t ts_state_slots[TEST_STATE_EXTENSION_COUNT] = {{'a', ':'}, {'b', ';'}, {'c', ','}};

void test_syntax_state_fail(char tag)
{
    ts_state_fail_tag = tag;
}

void test_syntax_postprocess_fail(char tag)
{
    ts_post_fail_tag = tag;
}

size_t test_syntax_parse_states_created(void)
{
    return ts_parse_states_created;
}

size_t test_syntax_parse_states_destroyed(void)
{
    return ts_parse_states_destroyed;
}

static amark_error_t ts_parse_state_create(void **state, void *user_data)
{
    const ts_state_slot_t *slot = (const ts_state_slot_t *)user_data;
    ts_parse_state_t *created;

    if (slot->tag == ts_state_fail_tag)
    {
        ts_logf("new(%c!) ", slot->tag);
        return AMARK_ERROR_INVALID_STATE;
    }

    created = (ts_parse_state_t *)amark_malloc(sizeof(*created));
    if (created == NULL)
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    created->tag = slot->tag;
    created->serial = ++ts_parse_state_serial;
    ts_parse_states_created++;
    ts_logf("new(%c%u) ", created->tag, created->serial);
    *state = created;

    return AMARK_OK;
}

static void ts_parse_state_destroy(void *state, void *user_data)
{
    ts_parse_state_t *destroyed = (ts_parse_state_t *)state;

    (void)user_data;
    ts_parse_states_destroyed++;
    ts_logf("del(%c%u) ", destroyed->tag, destroyed->serial);
    amark_free(destroyed);
}

/* "<event>(<拡張名>:<状態>) " を記録する（拡張がなければ拡張名は "?"、状態がなければ "-"） */
static void ts_log_state(const char *event, const amark_extension_t *ext, const void *state)
{
    amark_slice_t name = (ext != NULL) ? amark_extension_get_name(ext) : amark_slice_from_cstr("?");
    const ts_parse_state_t *s = (const ts_parse_state_t *)state;

    ts_logf("%s(", event);
    ts_log_append(name.data, name.len);
    if (s != NULL)
    {
        ts_logf(":%c%u) ", s->tag, s->serial);
    }
    else
    {
        ts_log_append(":-) ", 4);
    }
}

static void ts_log_block_state(const char *event, amark_block_context_t *ctx)
{
    ts_log_state(event, amark_block_context_get_extension(ctx), amark_block_context_get_state(ctx));
}

static void ts_log_inline_state(const char *event, amark_inline_context_t *ctx)
{
    ts_log_state(event, amark_inline_context_get_extension(ctx), amark_inline_context_get_state(ctx));
}

static const amark_block_syntax_t ts_state_boxes[TEST_STATE_EXTENSION_COUNT];

static amark_error_t ts_state_box_start(amark_block_context_t *ctx, void *user_data, amark_block_start_result_t *result)
{
    const ts_state_slot_t *slot = (const ts_state_slot_t *)user_data;
    amark_error_t err;

    ts_callbacks++;

    *result = AMARK_BLOCK_START_NONE;
    if (!ts_container_marker(ctx, slot->marker))
    {
        return AMARK_OK;
    }

    ts_log_block_state("start", ctx);
    err = ts_open(ctx, &ts_state_boxes[slot - ts_state_slots], AMARK_NODE_BLOCK_QUOTE, NULL, NULL, NULL);
    *result = AMARK_BLOCK_START_CONTAINER;

    /* open の中で閉じられたブロックの finalize と処理器の後も、文脈は自分の拡張を返す */
    ts_log_block_state("opened", ctx);

    return err;
}

static amark_error_t ts_state_box_continue(amark_block_context_t *ctx, amark_node_t *node, void *state, void *user_data,
                                           amark_block_continue_result_t *result)
{
    const ts_state_slot_t *slot = (const ts_state_slot_t *)user_data;

    ts_callbacks++;
    (void)node;
    (void)state;

    ts_log_block_state("cont", ctx);
    *result = ts_container_marker(ctx, slot->marker) ? AMARK_BLOCK_CONTINUE_YES : AMARK_BLOCK_CONTINUE_NO;

    return AMARK_OK;
}

static amark_error_t ts_state_box_finalize(amark_block_context_t *ctx, amark_node_t *node, void *state,
                                           amark_slice_t content, void *user_data)
{
    ts_callbacks++;
    (void)node;
    (void)state;
    (void)content;
    (void)user_data;

    ts_log_block_state("fin", ctx);

    return AMARK_OK;
}

static const amark_block_syntax_t ts_state_boxes[TEST_STATE_EXTENSION_COUNT] = {
    {TS_SLICE("a_box"), 0, ":", AMARK_BLOCK_CONTENT_BLOCKS, 0, ts_state_box_start, ts_state_box_continue,
     ts_state_box_finalize, NULL, NULL, NULL, &ts_state_slots[0]},
    {TS_SLICE("b_box"), 0, ";", AMARK_BLOCK_CONTENT_BLOCKS, 0, ts_state_box_start, ts_state_box_continue,
     ts_state_box_finalize, NULL, NULL, NULL, &ts_state_slots[1]},
    {TS_SLICE("c_box"), 0, ",", AMARK_BLOCK_CONTENT_BLOCKS, 0, ts_state_box_start, ts_state_box_continue,
     ts_state_box_finalize, NULL, NULL, NULL, &ts_state_slots[2]}};

static amark_error_t ts_state_process(amark_block_context_t *ctx, amark_slice_t content, size_t *consumed_lines,
                                      void *user_data)
{
    ts_callbacks++;
    (void)content;
    (void)user_data;

    ts_log_block_state("proc", ctx);
    *consumed_lines = 0;

    return AMARK_OK;
}

static const amark_paragraph_processor_t ts_state_processors[TEST_STATE_EXTENSION_COUNT] = {
    {TS_SLICE("a_proc"), 0, ts_state_process, NULL},
    {TS_SLICE("b_proc"), 0, ts_state_process, NULL},
    {TS_SLICE("c_proc"), 0, ts_state_process, NULL}};

static size_t ts_state_match(const amark_delimiter_info_t *opener, const amark_delimiter_info_t *closer,
                             void *user_data)
{
    ts_delimiter_matches++;
    (void)opener;
    (void)closer;
    (void)user_data;

    return 1;
}

static amark_error_t ts_state_create_node(amark_inline_context_t *ctx, size_t used, void *user_data,
                                          amark_node_t **node)
{
    ts_callbacks++;
    (void)used;
    (void)user_data;

    ts_log_inline_state("create", ctx);

    return amark_node_create(AMARK_NODE_EMPHASIS, node);
}

static const amark_delimiter_handler_t ts_state_handler = {ts_state_match, ts_class_zero, ts_state_create_node, NULL};

static amark_error_t ts_state_mark_parse(amark_inline_context_t *ctx, void *user_data, bool *handled)
{
    amark_error_t err;

    ts_inline_calls++;
    (void)user_data;

    ts_log_inline_state("parse", ctx);
    err = amark_inline_context_push_delimiter(ctx, &ts_state_handler, 1, true, true);
    if (err != AMARK_OK)
    {
        return err;
    }

    *handled = true;

    return AMARK_OK;
}

static amark_error_t ts_state_open_parse(amark_inline_context_t *ctx, void *user_data, bool *handled)
{
    amark_error_t err;

    ts_inline_calls++;
    (void)user_data;

    ts_log_inline_state("parse", ctx);
    err = amark_inline_context_push_bracket(ctx, 1, 0, NULL);
    if (err != AMARK_OK)
    {
        return err;
    }

    *handled = true;

    return AMARK_OK;
}

static amark_error_t ts_state_close_parse(amark_inline_context_t *ctx, void *user_data, bool *handled)
{
    amark_inline_bracket_t *opener = amark_inline_context_get_top_bracket(ctx);
    amark_node_t *node = NULL;
    amark_error_t err;

    ts_inline_calls++;
    (void)user_data;

    ts_log_inline_state("parse", ctx);
    if (opener == NULL)
    {
        return AMARK_OK;
    }

    err = amark_node_create(AMARK_NODE_EMPHASIS, &node);
    if (err != AMARK_OK)
    {
        return err;
    }

    amark_inline_context_advance(ctx, 1);
    err = amark_inline_context_close_bracket(ctx, opener, node);
    if (err != AMARK_OK)
    {
        return err;
    }

    /* 閉じの中のデリミタ処理の create の後も、文脈は自分の拡張を返す */
    ts_log_inline_state("closed", ctx);
    *handled = true;

    return AMARK_OK;
}

static const amark_inline_syntax_t ts_state_marks[TEST_STATE_EXTENSION_COUNT] = {
    {TS_SLICE("a_mark"), 0, "+", ts_state_mark_parse, NULL},
    {TS_SLICE("b_mark"), 0, "=", ts_state_mark_parse, NULL},
    {TS_SLICE("c_mark"), 0, "/", ts_state_mark_parse, NULL}};

static const amark_inline_syntax_t ts_state_open = {TS_SLICE("b_open"), 0, "(", ts_state_open_parse, NULL};
static const amark_inline_syntax_t ts_state_close = {TS_SLICE("b_close"), 0, ")", ts_state_close_parse, NULL};

static amark_error_t ts_state_postprocess(amark_node_t *doc, amark_definition_table_t *definitions, void *state,
                                          void *user_data)
{
    const ts_state_slot_t *slot = (const ts_state_slot_t *)user_data;
    const ts_parse_state_t *s = (const ts_parse_state_t *)state;

    ts_callbacks++;

    ts_log_append("post(", 5);
    if (s != NULL)
    {
        ts_logf("%c%u", s->tag, s->serial);
    }
    else
    {
        ts_log_append("-", 1);
    }

    ts_logf(",t%lu,d%d) ", ts_count_texts(doc), (definitions != NULL) ? 1 : 0);
    if (slot->tag == ts_post_fail_tag)
    {
        ts_log_append("! ", 2);
        return AMARK_ERROR_INVALID_STATE;
    }

    return AMARK_OK;
}

static const amark_postprocessor_t ts_state_posts[TEST_STATE_EXTENSION_COUNT] = {
    {TS_SLICE("a_post"), 0, ts_state_postprocess, &ts_state_slots[0]},
    {TS_SLICE("b_post"), 0, ts_state_postprocess, &ts_state_slots[1]},
    {TS_SLICE("c_post"), 0, ts_state_postprocess, &ts_state_slots[2]}};

amark_error_t test_syntax_add_state_extension(amark_dialect_t *dialect, test_state_extension_id_t id)
{
    static const char *const names[TEST_STATE_EXTENSION_COUNT] = {"state_a", "state_b", "state_c"};
    const amark_block_syntax_t *blocks[1];
    const amark_paragraph_processor_t *processors[1];
    const amark_inline_syntax_t *inlines[3];
    const amark_postprocessor_t *posts[1];
    amark_extension_desc_t desc;

    if (((int)id < 0) || (id >= TEST_STATE_EXTENSION_COUNT))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    blocks[0] = &ts_state_boxes[id];
    processors[0] = &ts_state_processors[id];
    inlines[0] = &ts_state_marks[id];
    inlines[1] = &ts_state_open;
    inlines[2] = &ts_state_close;
    posts[0] = &ts_state_posts[id];

    memset(&desc, 0, sizeof(desc));
    desc.name = amark_slice_from_cstr(names[id]);
    desc.block_syntaxes = blocks;
    desc.block_syntax_count = 1;
    desc.paragraph_processors = processors;
    desc.paragraph_processor_count = 1;
    desc.inline_syntaxes = inlines;
    desc.inline_syntax_count = (id == TEST_STATE_B) ? 3u : 1u;
    desc.postprocessors = posts;
    desc.postprocessor_count = 1;
    if (id != TEST_STATE_PLAIN)
    {
        desc.state_create = ts_parse_state_create;
        desc.state_destroy = ts_parse_state_destroy;
        desc.user_data = &ts_state_slots[id];
    }

    return ts_add(dialect, &desc, NULL);
}

/* ---- 全構文の方言と入力 ---- */

amark_error_t test_syntax_add_all_extensions(amark_dialect_t *dialect)
{
    static const amark_inline_syntax_t *const inlines[] = {
        &ts_inline_syntaxes[TEST_INLINE_CODE],      &ts_inline_syntaxes[TEST_INLINE_BREAK],
        &ts_inline_syntaxes[TEST_INLINE_DOLLAR_A],  &ts_inline_syntaxes[TEST_INLINE_DOLLAR_B],
        &ts_inline_syntaxes[TEST_INLINE_REF],       &ts_inline_syntaxes[TEST_INLINE_EMPHASIS],
        &ts_inline_syntaxes[TEST_INLINE_LINK_OPEN], &ts_inline_syntaxes[TEST_INLINE_IMAGE_OPEN],
        &ts_inline_syntaxes[TEST_INLINE_LINK_CLOSE]};
    static const amark_inline_syntax_t *const delimiters[] = {&ts_inline_syntaxes[TEST_INLINE_STRIKE],
                                                              &ts_inline_syntaxes[TEST_INLINE_WAVE]};
    amark_error_t err;
    int id;

    for (id = 0; id < (int)TEST_STATE_EXTENSION_COUNT; id++)
    {
        err = test_syntax_add_state_extension(dialect, (test_state_extension_id_t)id);
        if (err != AMARK_OK)
        {
            return err;
        }
    }

    err = test_syntax_add_block_extensions(dialect);
    if (err == AMARK_OK)
    {
        err = test_syntax_add_paragraph_extension(dialect);
    }

    if (err == AMARK_OK)
    {
        err = test_syntax_add_inline_extension(dialect, "test_inline", inlines, sizeof(inlines) / sizeof(inlines[0]));
    }

    if (err == AMARK_OK)
    {
        err = test_syntax_add_delimiter_extension(dialect, "test_delimiter", delimiters,
                                                  sizeof(delimiters) / sizeof(delimiters[0]));
    }

    return err;
}

static const char ts_all_input_0[] = "\xEF\xBB\xBF[r]: /u\r\n"
                                     "> *a* **\xE3\x81\x82** `c\xC0`\r\n"
                                     "lazy ~~s~~ ~~~w~~~  \r\n"
                                     "\r\n"
                                     "- [l](/x) ![i](/p) [r] &r;\n"
                                     "- b\xC0 $a$b\0\n"
                                     "\n"
                                     "  c  \r"
                                     "  d\n"
                                     "```z\n"
                                     "\xF0\x9F\x98\x80 *raw*\r\n"
                                     "```\n"
                                     "# h *e* #\r\n"
                                     "t _u_\n"
                                     "===\n"
                                     "a|\xE3\x81\x82\n"
                                     "|-|\n"
                                     "c|d\n";

static const char ts_all_input_1[] = ": x+y+ (z+w+)\r\n"
                                     "; m=n=/o/ [k](/q)\r\n"
                                     ", d/e/ (+f+ *g\xE2\x82*\n"
                                     "<div>\r\n"
                                     "-->\r\n"
                                     "    code\xFF\n"
                                     "\n"
                                     "\tmore\n"
                                     "%% q `x`\n"
                                     "% r\n"
                                     "+ ~ n *m*\n"
                                     "lazy\n"
                                     "^ s\r"
                                     "x ~~a ~b~~ [x][r]\xE3\x81";

amark_slice_t test_syntax_all_input(size_t index)
{
    switch (index)
    {
    case 0:
        return amark_slice_make(ts_all_input_0, sizeof(ts_all_input_0) - 1);
    case 1:
        return amark_slice_make(ts_all_input_1, sizeof(ts_all_input_1) - 1);
    default:
        return amark_slice_make(NULL, 0);
    }
}

/* ---- 求めに応じてエラーを返す拡張（拡張 test_fail） ---- */

static test_fail_point_t ts_fail_point;
static size_t ts_fail_nth;
static amark_error_t ts_fail_error;
static size_t ts_fail_call_count;
static size_t ts_fail_live_states;

void test_syntax_fail_arm(test_fail_point_t point, size_t nth, amark_error_t err)
{
    ts_fail_point = point;
    ts_fail_nth = nth;
    ts_fail_error = err;
    ts_fail_call_count = 0;
}

size_t test_syntax_fail_calls(void)
{
    return ts_fail_call_count;
}

size_t test_syntax_fail_states_live(void)
{
    return ts_fail_live_states;
}

/* point の種類の呼び出しを数え、指定された回なら返すエラーを、そうでなければ AMARK_OK を返す */
static amark_error_t ts_fail_check(test_fail_point_t point)
{
    if ((point != ts_fail_point) || (point == TEST_FAIL_NONE))
    {
        return AMARK_OK;
    }

    ts_fail_call_count++;

    return (ts_fail_call_count == (ts_fail_nth + 1u)) ? ts_fail_error : AMARK_OK;
}

static const amark_block_syntax_t ts_fail_box;

static amark_error_t ts_fail_box_start(amark_block_context_t *ctx, void *user_data, amark_block_start_result_t *result)
{
    ts_state_t *state;
    amark_error_t err;

    (void)user_data;

    *result = AMARK_BLOCK_START_NONE;
    if (!ts_container_marker(ctx, '?'))
    {
        return AMARK_OK;
    }

    state = ts_state_create();
    if (state == NULL)
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    err = ts_open(ctx, &ts_fail_box, AMARK_NODE_BLOCK_QUOTE, NULL, state, NULL);
    *result = AMARK_BLOCK_START_CONTAINER;
    if (err != AMARK_OK)
    {
        return err;
    }

    /* 開いた後でエラーを返す（開いたブロックと状態はエンジンが後片付けする） */
    return ts_fail_check(TEST_FAIL_BLOCK_START);
}

static amark_error_t ts_fail_box_continue(amark_block_context_t *ctx, amark_node_t *node, void *state, void *user_data,
                                          amark_block_continue_result_t *result)
{
    (void)node;
    (void)state;
    (void)user_data;

    *result = ts_container_marker(ctx, '?') ? AMARK_BLOCK_CONTINUE_YES : AMARK_BLOCK_CONTINUE_NO;

    return ts_fail_check(TEST_FAIL_BLOCK_CONTINUE);
}

static amark_error_t ts_fail_box_finalize(amark_block_context_t *ctx, amark_node_t *node, void *state,
                                          amark_slice_t content, void *user_data)
{
    (void)ctx;
    (void)node;
    (void)state;
    (void)content;
    (void)user_data;

    return ts_fail_check(TEST_FAIL_BLOCK_FINALIZE);
}

static const amark_block_syntax_t ts_fail_box = {
    TS_SLICE("fail_box"), 0,    "?",  AMARK_BLOCK_CONTENT_BLOCKS, 0,   ts_fail_box_start, ts_fail_box_continue,
    ts_fail_box_finalize, NULL, NULL, ts_state_destroy,           NULL};

static amark_error_t ts_fail_process(amark_block_context_t *ctx, amark_slice_t content, size_t *consumed_lines,
                                     void *user_data)
{
    (void)ctx;
    (void)content;
    (void)user_data;

    *consumed_lines = 0;

    return ts_fail_check(TEST_FAIL_PROCESSOR);
}

static const amark_paragraph_processor_t ts_fail_processor = {TS_SLICE("fail_proc"), 0, ts_fail_process, NULL};

static amark_error_t ts_fail_create(amark_inline_context_t *ctx, size_t used, void *user_data, amark_node_t **node)
{
    amark_error_t err;

    (void)ctx;
    (void)used;
    (void)user_data;

    err = amark_node_create(AMARK_NODE_EMPHASIS, node);
    if (err != AMARK_OK)
    {
        return err;
    }

    /* エラーを返すときも *node に書いたノードはエンジンが破棄する */
    return ts_fail_check(TEST_FAIL_DELIMITER_CREATE);
}

static const amark_delimiter_handler_t ts_fail_handler = {ts_state_match, ts_class_zero, ts_fail_create, NULL};

static amark_error_t ts_fail_mark_parse(amark_inline_context_t *ctx, void *user_data, bool *handled)
{
    amark_slice_t content = amark_inline_context_get_content(ctx);
    size_t offset = amark_inline_context_get_offset(ctx);
    amark_node_t *node = NULL;
    amark_error_t err;

    (void)user_data;

    err = ts_fail_check(TEST_FAIL_INLINE_PARSE);
    if (err != AMARK_OK)
    {
        /* 追加したテキストとノードを残したままエラーを返す */
        (void)amark_inline_context_append_text(ctx, amark_slice_from_cstr("f"));
        if (amark_node_create(AMARK_NODE_CODE, &node) == AMARK_OK)
        {
            (void)amark_inline_context_append_node(ctx, node);
        }

        return err;
    }

    err = amark_inline_context_push_delimiter(ctx, &ts_fail_handler, ts_inline_run(content, offset, '?'), true, true);
    if (err != AMARK_OK)
    {
        return err;
    }

    *handled = true;

    return AMARK_OK;
}

static const amark_inline_syntax_t ts_fail_mark = {TS_SLICE("fail_mark"), 0, "?", ts_fail_mark_parse, NULL};

static amark_error_t ts_fail_postprocess(amark_node_t *doc, amark_definition_table_t *definitions, void *state,
                                         void *user_data)
{
    (void)doc;
    (void)definitions;
    (void)state;
    (void)user_data;

    return ts_fail_check(TEST_FAIL_POSTPROCESS);
}

static const amark_postprocessor_t ts_fail_post = {TS_SLICE("fail_post"), 0, ts_fail_postprocess, NULL};

static amark_error_t ts_fail_state_create(void **state, void *user_data)
{
    amark_error_t err;

    (void)user_data;

    err = ts_fail_check(TEST_FAIL_STATE_CREATE);
    if (err != AMARK_OK)
    {
        return err;
    }

    *state = amark_malloc(sizeof(int));
    if (*state == NULL)
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    ts_fail_live_states++;

    return AMARK_OK;
}

static void ts_fail_parse_state_destroy(void *state, void *user_data)
{
    (void)user_data;

    amark_free(state);
    ts_fail_live_states--;
}

amark_error_t test_syntax_add_fail_extension(amark_dialect_t *dialect)
{
    static const amark_block_syntax_t *const blocks[] = {&ts_fail_box};
    static const amark_paragraph_processor_t *const processors[] = {&ts_fail_processor};
    static const amark_inline_syntax_t *const inlines[] = {&ts_fail_mark};
    static const amark_postprocessor_t *const posts[] = {&ts_fail_post};
    amark_extension_desc_t desc;

    memset(&desc, 0, sizeof(desc));
    desc.name = amark_slice_from_cstr("test_fail");
    desc.block_syntaxes = blocks;
    desc.block_syntax_count = 1;
    desc.paragraph_processors = processors;
    desc.paragraph_processor_count = 1;
    desc.inline_syntaxes = inlines;
    desc.inline_syntax_count = 1;
    desc.postprocessors = posts;
    desc.postprocessor_count = 1;
    desc.state_create = ts_fail_state_create;
    desc.state_destroy = ts_fail_parse_state_destroy;

    return ts_add(dialect, &desc, NULL);
}
