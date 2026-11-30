/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 規則: コードスパン（CommonMark 0.31.2 の 6.1 Code spans）。拡張名は AMARK_SYNTAX_CODE_SPAN_NAME。
 * 記述子は本ソースの静的な定数であり、新しいノード種別を宣言せず、user_data を使わない。
 *
 * 現在の位置の `` ` `` の並び（長さ n）を開きとし、後ろにちょうど n 個の `` ` `` の並びがあればその間を
 * CODE の literal にする（要件 6.4）。内容の行末はスペースに置き換え、前後の両方がスペースで内容が
 * スペースだけでなければ前後の 1 個ずつを除く（要件 6.5）。閉じがなければ開きの並び全体をテキストにして
 * n バイト進める（並びの途中から再び呼ばれない）。
 *
 * 内容ごとの記憶（要件 9.1）: 拡張の解析状態に、長さごとの「その長さの並びを最後に見つけた位置」と
 * 「内容をどこまで走査したか」を持つ（cmark の backticks[] と同じ考え方）。走査済みの範囲にその長さの
 * 並びがなければ走査済みの範囲を読み直さず、その先だけを探す。不成立の探索は内容の終わりまで読んで走査済みを
 * 終わりにし、成立した探索が読んだ範囲は閉じまで消費されるため、各バイトは内容ごとに定数回だけ前方走査
 * される。記憶はインライン対象ごとに初期化する: amark_inline_context_get_block が最後に見た対象と異なれば
 * やり直す（parser-core の契約: 対象は 1 つずつ最後まで解析され、対象ごとにノードが異なる。Cross-Spec
 * Change Note C3）。
 */
#include <amark/buffer.h>
#include <amark/error.h>
#include <amark/extension.h>
#include <amark/inline_syntax.h>
#include <amark/memory.h>
#include <amark/node.h>
#include <amark/node_kind.h>
#include <amark/slice.h>
#include <amark/syntax.h>

#include <stdbool.h>
#include <stddef.h>

/* 解析ごとの状態（固定長の構造体。長さごとの記憶の配列は最初に記録するときに確保する） */
typedef struct code_span_state
{
    const amark_node_t *block; /* 最後に見たインライン対象（NULL なら未設定） */
    size_t scanned;  /* 内容のこの位置より前の、後続の探索に関わる範囲は走査済み */
    size_t *last;    /* last[m]: 長さ m の並びを最後に見つけた位置 + 1（0 なら未発見） */
    size_t capacity; /* last の要素数（空の間は NULL と 0） */
    size_t max_len;  /* この内容で記録した最大の長さ（初期化する範囲） */
} code_span_state_t;

/* インライン対象が変わっていれば記憶をやり直す。初期化の手間は前の内容で記録した最大の長さに比例する */
static void code_span_state_begin(code_span_state_t *state, const amark_node_t *block)
{
    size_t i;

    if (state->block == block)
    {
        return;
    }

    if (state->last != NULL)
    {
        for (i = 0; i <= state->max_len; i++)
        {
            state->last[i] = 0;
        }
    }

    state->block = block;
    state->scanned = 0;
    state->max_len = 0;
}

/* 長さ len の並びを位置 pos に見つけたことを記録する（前方へ走査するので位置は増える方向だけ） */
static amark_error_t code_span_state_record(code_span_state_t *state, size_t len, size_t pos)
{
    if (len >= state->capacity)
    {
        size_t capacity = (state->capacity > 0u) ? (state->capacity * 2u) : 16u;
        size_t *last;
        size_t i;

        if (capacity <= len)
        {
            capacity = len + 1u;
        }

        last = (size_t *)amark_realloc(state->last, capacity * sizeof(*last));
        if (last == NULL)
        {
            return AMARK_ERROR_NO_MEMORY;
        }

        for (i = state->capacity; i < capacity; i++)
        {
            last[i] = 0;
        }

        state->last = last;
        state->capacity = capacity;
    }

    if ((pos + 1u) > state->last[len])
    {
        state->last[len] = pos + 1u;
    }

    if (len > state->max_len)
    {
        state->max_len = len;
    }

    return AMARK_OK;
}

/* content の pos から始まる `` ` `` の並びの長さ */
static size_t code_span_run_length(amark_slice_t content, size_t pos)
{
    size_t end = pos;

    while ((end < content.len) && (content.data[end] == '`'))
    {
        end++;
    }

    return end - pos;
}

/*
 * 位置 open_end（開きの並びの直後）以降の長さ n の閉じの並びを探し、見つかれば *found = true として
 * *close に位置を書く
 */
static amark_error_t code_span_find_closer(code_span_state_t *state, amark_slice_t content, size_t open_end, size_t n,
                                           bool *found, size_t *close)
{
    size_t pos;
    amark_error_t err;

    *found = false;

    /* 走査済みの範囲に長さ n の並びがあれば開きの直後から探し（必ず成立する）、なければ走査済みの先から探す */
    if ((n < state->capacity) && (state->last[n] > open_end))
    {
        pos = open_end;
    }
    else
    {
        pos = (state->scanned > open_end) ? state->scanned : open_end;
    }

    while (pos < content.len)
    {
        size_t len;

        if (content.data[pos] != '`')
        {
            pos++;
            continue;
        }

        len = code_span_run_length(content, pos);
        err = code_span_state_record(state, len, pos);
        if (err != AMARK_OK)
        {
            return err;
        }

        if (len == n)
        {
            if ((pos + len) > state->scanned)
            {
                state->scanned = pos + len;
            }

            *found = true;
            *close = pos;

            return AMARK_OK;
        }

        pos += len;
    }

    state->scanned = content.len;

    return AMARK_OK;
}

/* raw の行末をスペースに置き換え、規則どおり前後のスペースを除いた literal の CODE を置く */
static amark_error_t code_span_append(amark_inline_context_t *ctx, amark_slice_t raw)
{
    amark_buffer_t literal;
    amark_slice_t text;
    amark_node_t *node = NULL;
    bool only_spaces = true;
    size_t i;
    amark_error_t err;

    text.data = NULL; /* MSVC の C4701（未初期化の可能性）を避ける。使うのは err == AMARK_OK で代入した後だけ */
    text.len = 0;
    amark_buffer_init(&literal);
    err = amark_buffer_reserve(&literal, raw.len);

    for (i = 0; (err == AMARK_OK) && (i < raw.len); i++)
    {
        char c = (raw.data[i] == '\n') ? ' ' : raw.data[i];

        if (c != ' ')
        {
            only_spaces = false;
        }

        err = amark_buffer_append_char(&literal, c);
    }

    if (err == AMARK_OK)
    {
        text = amark_buffer_as_slice(&literal);
        if (!only_spaces && (text.len >= 2u) && (text.data[0] == ' ') && (text.data[text.len - 1u] == ' '))
        {
            text.data++;
            text.len -= 2u;
        }

        err = amark_node_create(AMARK_NODE_CODE, &node);
    }

    if (err == AMARK_OK)
    {
        err = amark_node_set_literal(node, text);
        if (err != AMARK_OK)
        {
            amark_node_destroy(node);
            node = NULL;
        }
    }

    amark_buffer_deinit(&literal);

    if (err != AMARK_OK)
    {
        return err;
    }

    return amark_inline_context_append_node(ctx, node);
}

/* インラインの解析。現在の位置は `` ` `` */
static amark_error_t code_span_parse(amark_inline_context_t *ctx, void *user_data, bool *handled)
{
    code_span_state_t *state = (code_span_state_t *)amark_inline_context_get_state(ctx);
    amark_slice_t content = amark_inline_context_get_content(ctx);
    size_t offset = amark_inline_context_get_offset(ctx);
    size_t n;
    size_t close = 0;
    bool found = false;
    amark_error_t err;

    (void)user_data;

    *handled = false;

    code_span_state_begin(state, amark_inline_context_get_block(ctx));
    n = code_span_run_length(content, offset);

    err = code_span_find_closer(state, content, offset + n, n, &found, &close);
    if (err != AMARK_OK)
    {
        return err;
    }

    if (found)
    {
        err = code_span_append(ctx, amark_slice_make(content.data + offset + n, close - (offset + n)));
        if (err != AMARK_OK)
        {
            return err;
        }

        amark_inline_context_advance(ctx, (close + n) - offset);
    }
    else
    {
        /* 閉じのない開きの並びは全体をテキストにする */
        err = amark_inline_context_append_text(ctx, amark_slice_make(content.data + offset, n));
        if (err != AMARK_OK)
        {
            return err;
        }

        amark_inline_context_advance(ctx, n);
    }

    *handled = true;

    return AMARK_OK;
}

/* 解析ごとの状態の生成 */
static amark_error_t code_span_state_create(void **state, void *user_data)
{
    code_span_state_t *spans;

    (void)user_data;

    spans = (code_span_state_t *)amark_malloc(sizeof(*spans));
    if (spans == NULL)
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    spans->block = NULL;
    spans->scanned = 0;
    spans->last = NULL;
    spans->capacity = 0;
    spans->max_len = 0;
    *state = spans;

    return AMARK_OK;
}

/* 解析ごとの状態の後片付け */
static void code_span_state_destroy(void *state, void *user_data)
{
    code_span_state_t *spans = (code_span_state_t *)state;

    (void)user_data;

    if (spans == NULL)
    {
        return;
    }

    amark_free(spans->last);
    amark_free(spans);
}

static const amark_inline_syntax_t code_span_syntax = {
    {"code_span", sizeof("code_span") - 1}, /* name */
    10,                                     /* priority */
    "`",                                    /* triggers */
    code_span_parse,                        /* parse */
    NULL                                    /* user_data */
};

static const amark_inline_syntax_t *const code_span_inline_syntaxes[] = {&code_span_syntax};

static const amark_extension_desc_t code_span_desc = {
    {AMARK_SYNTAX_CODE_SPAN_NAME, sizeof(AMARK_SYNTAX_CODE_SPAN_NAME) - 1},   /* name */
    NULL,                                                                     /* node_kinds */
    0,                                                                        /* node_kind_count */
    NULL,                                                                     /* block_syntaxes */
    0,                                                                        /* block_syntax_count */
    code_span_inline_syntaxes,                                                /* inline_syntaxes */
    sizeof(code_span_inline_syntaxes) / sizeof(code_span_inline_syntaxes[0]), /* inline_syntax_count */
    NULL,                                                                     /* paragraph_processors */
    0,                                                                        /* paragraph_processor_count */
    NULL,                                                                     /* postprocessors */
    0,                                                                        /* postprocessor_count */
    code_span_state_create,                                                   /* state_create */
    code_span_state_destroy,                                                  /* state_destroy */
    NULL                                                                      /* user_data */
};

amark_error_t amark_syntax_code_span_create(amark_extension_t **ext)
{
    if (ext == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    return amark_extension_create(&code_span_desc, ext);
}
