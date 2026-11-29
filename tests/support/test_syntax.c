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

#include <amark/memory.h>
#include <amark/node.h>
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

void test_syntax_log_reset(void)
{
    ts_log_len = 0;
    ts_log[0] = '\0';
}

const char *test_syntax_log_get(void)
{
    return ts_log;
}

void test_syntax_state_reset(void)
{
    ts_states_created = 0;
    ts_states_destroyed = 0;
    ts_next_trace_id = 0;
}

size_t test_syntax_state_created(void)
{
    return ts_states_created;
}

size_t test_syntax_state_destroyed(void)
{
    return ts_states_destroyed;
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
    (void)node;
    (void)state;
    (void)user_data;

    *result = ts_container_marker(ctx, '>') ? AMARK_BLOCK_CONTINUE_YES : AMARK_BLOCK_CONTINUE_NO;

    return AMARK_OK;
}

/* ---- 項目とリスト ---- */

static amark_error_t ts_item_start(amark_block_context_t *ctx, void *user_data, amark_block_start_result_t *result)
{
    size_t start_column = amark_block_context_get_column(ctx);
    amark_node_t *container;
    ts_state_t *state;
    int next;
    amark_error_t err;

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
    (void)ctx;
    (void)node;
    (void)state;
    (void)user_data;

    *result = AMARK_BLOCK_CONTINUE_YES;

    return AMARK_OK;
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
    (void)ctx;
    (void)state;
    (void)user_data;

    return amark_node_set_literal(node, content);
}

/* ---- 字下げコード ---- */

static amark_error_t ts_indented_start(amark_block_context_t *ctx, void *user_data, amark_block_start_result_t *result)
{
    amark_error_t err;

    (void)user_data;
    *result = AMARK_BLOCK_START_NONE;

    if (amark_block_context_is_blank(ctx) || (amark_block_context_get_indent(ctx) < 4))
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
    (void)node;
    (void)state;
    (void)user_data;

    *result = ts_container_marker(ctx, '+') ? AMARK_BLOCK_CONTINUE_YES : AMARK_BLOCK_CONTINUE_NO;

    return AMARK_OK;
}

/* 見出しを受け入れない。それ以外は node-tree の規則に従う */
static bool ts_aside_can_contain(const amark_node_t *node, void *state, const amark_node_kind_t *child, void *user_data)
{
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
    ts_logf("drop%u ", ((const ts_state_t *)state)->id);
    ts_state_destroy(state, user_data);
}

/* ---- 区切り線 ---- */

static amark_error_t ts_rule_start(amark_block_context_t *ctx, void *user_data, amark_block_start_result_t *result)
{
    size_t count;
    amark_error_t err;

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

    ts_logf("%s@%lu,%lu,%lu%s ", record->name, (unsigned long)amark_block_context_get_offset(ctx),
            (unsigned long)amark_block_context_get_column(ctx), (unsigned long)amark_block_context_get_indent(ctx),
            amark_block_context_is_blank(ctx) ? ",blank" : "");
    amark_block_context_advance_columns(ctx, record->advance_columns);
    *result = AMARK_BLOCK_START_NONE;

    return AMARK_OK;
}

/* ---- 記述子 ---- */

#define TS_SLICE(s)        \
    {                      \
        (s), sizeof(s) - 1 \
    }

static const amark_block_syntax_t ts_quote = {TS_SLICE("quote"),
                                              0,
                                              ">",
                                              AMARK_BLOCK_CONTENT_BLOCKS,
                                              0,
                                              ts_quote_start,
                                              ts_quote_continue,
                                              NULL,
                                              NULL,
                                              NULL,
                                              NULL,
                                              NULL};

static const amark_block_syntax_t ts_item = {
    TS_SLICE("item"), 0,   "-", AMARK_BLOCK_CONTENT_BLOCKS, 0, ts_item_start, ts_item_continue, NULL, NULL, NULL,
    ts_state_destroy, NULL};

static const amark_block_syntax_t ts_list = {
    TS_SLICE("list"), 0, NULL, AMARK_BLOCK_CONTENT_BLOCKS, 0, NULL, ts_list_continue, NULL, NULL, NULL, NULL, NULL};

static const amark_block_syntax_t ts_fence = {
    TS_SLICE("fence"),       0,    "`",  AMARK_BLOCK_CONTENT_RAW, 0,   ts_fence_start, ts_fence_continue,
    ts_set_literal_finalize, NULL, NULL, ts_state_destroy,        NULL};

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

const amark_block_syntax_t *test_syntax_block(test_block_syntax_id_t id)
{
    static const amark_block_syntax_t *const syntaxes[TEST_BLOCK_SYNTAX_COUNT] = {
        &ts_quote, &ts_item,  &ts_list, &ts_fence,    &ts_indented, &ts_heading,  &ts_html,
        &ts_aside, &ts_trace, &ts_rule, &ts_record_a, &ts_record_b, &ts_record_c, &ts_record_d};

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
