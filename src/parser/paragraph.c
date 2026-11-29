/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * フォールバック段落: エンジンが所有する内部の静的な構文と、段落の行の追加・行単位の提供・段落の内容の
 * 処理器の適用・閉じる準備。
 * 段落の内容は「各行の先頭のスペースとタブを除いた行」を \n で連結したもので、最後の行の末尾の
 * スペースとタブは閉じるときに除く（4.3）。各行の内容の中の終わりの位置を記録し、行単位の提供と
 * 引き取りに備える。行の追加（amark_paragraph_add_line / amark_paragraph_append_line）と行単位の提供は、
 * フォールバック段落に限らず INLINE のブロックに共通に使う（開始中の add_content、行の残りの追加、遅延継続、
 * 中断される段落の行の提供）。段落の内容の処理器はフォールバック段落にだけ適用する。
 * 処理器が消費した先頭の行は line_start で飛ばし、閉じるときに 1 回だけ内容から除く。処理器の適用の結果は
 * 行数とともに記録し、行が加わるまで再適用しない（15.1）。
 */
#include "parser/parser_internal.h"

#include <amark/memory.h>

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* 行の終わりの位置の配列の最初の容量 */
#define AMARK_PARAGRAPH_INITIAL_LINE_CAPACITY 4u

/* スペースかタブなら true */
static bool amark_paragraph_is_space_or_tab(char c)
{
    return (c == ' ') || (c == '\t');
}

/* 継続判定: 行が空行（現在の位置から行末までがスペースとタブだけ）でなければ継続する（4.1、4.2） */
static amark_error_t amark_paragraph_continue(amark_block_context_t *ctx, amark_node_t *node, void *state,
                                              void *user_data, amark_block_continue_result_t *result)
{
    (void)node;
    (void)state;
    (void)user_data;

    *result = amark_block_line_is_blank(&ctx->engine->line) ? AMARK_BLOCK_CONTINUE_NO : AMARK_BLOCK_CONTINUE_YES;

    return AMARK_OK;
}

const amark_block_syntax_t amark_paragraph_syntax = {
    {NULL, 0},                  /* name: 名前を持たない */
    0,                          /* priority: 方言に属さないので使わない */
    NULL,                       /* start_chars */
    AMARK_BLOCK_CONTENT_INLINE, /* content */
    AMARK_BLOCK_FLAG_LAZY,      /* flags */
    NULL,                       /* start: エンジンだけが開く */
    amark_paragraph_continue,   /* continue_line */
    NULL,                       /* finalize */
    NULL,                       /* can_contain */
    NULL,                       /* record_blank */
    NULL,                       /* destroy_state */
    NULL                        /* user_data */
};

/* 行の終わりの位置の配列に 1 件を加える空きを用意する。失敗時は配列を変えない */
static amark_error_t amark_paragraph_reserve_line(amark_open_block_t *block)
{
    size_t new_cap;
    size_t *grown;

    if (block->line_count < block->line_cap)
    {
        return AMARK_OK;
    }

    if (block->line_cap == 0)
    {
        new_cap = AMARK_PARAGRAPH_INITIAL_LINE_CAPACITY;
    }
    else
    {
        if (block->line_cap > ((SIZE_MAX / sizeof(*block->line_ends)) / 2))
        {
            return AMARK_ERROR_OVERFLOW;
        }

        new_cap = block->line_cap * 2;
    }

    grown = (size_t *)amark_realloc(block->line_ends, new_cap * sizeof(*block->line_ends));
    if (grown == NULL)
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    block->line_ends = grown;
    block->line_cap = new_cap;

    return AMARK_OK;
}

amark_error_t amark_paragraph_append_line(amark_open_block_t *block, amark_slice_t text)
{
    size_t sep = (block->line_count > 0) ? 1 : 0;
    amark_error_t err;

    /* 確保を先に済ませ、追記は失敗しないようにする（失敗時に block を変えない） */
    err = amark_paragraph_reserve_line(block);
    if (err != AMARK_OK)
    {
        return err;
    }

    if (text.len > (SIZE_MAX - sep))
    {
        return AMARK_ERROR_OVERFLOW;
    }

    err = amark_buffer_reserve(&block->content, sep + text.len);
    if (err != AMARK_OK)
    {
        return err;
    }

    if (sep > 0)
    {
        (void)amark_buffer_append_char(&block->content, '\n');
    }

    if (text.len > 0)
    {
        (void)amark_buffer_append(&block->content, text.data, text.len);
    }

    block->line_ends[block->line_count] = block->content.len;
    block->line_count++;

    return AMARK_OK;
}

amark_error_t amark_paragraph_add_line(amark_open_block_t *block, amark_slice_t rest)
{
    size_t start = 0;

    while ((start < rest.len) && amark_paragraph_is_space_or_tab(rest.data[start]))
    {
        start++;
    }

    return amark_paragraph_append_line(block, amark_slice_make(rest.data + start, rest.len - start));
}

/* 行 line（絶対の添字）の content 内の始まりの位置 */
static size_t amark_paragraph_line_begin(const amark_open_block_t *block, size_t line)
{
    return (line > 0) ? (block->line_ends[line - 1] + 1) : 0;
}

amark_slice_t amark_paragraph_lines(const amark_open_block_t *block)
{
    size_t begin;

    if ((block->line_start >= block->line_count) || (block->content.data == NULL))
    {
        return amark_slice_make(NULL, 0);
    }

    begin = amark_paragraph_line_begin(block, block->line_start);

    return amark_slice_make(block->content.data + begin, block->content.len - begin);
}

amark_slice_t amark_paragraph_line(const amark_open_block_t *block, size_t index)
{
    size_t line;
    size_t begin;

    if ((index >= (block->line_count - block->line_start)) || (block->content.data == NULL))
    {
        return amark_slice_make(NULL, 0);
    }

    line = block->line_start + index;
    begin = amark_paragraph_line_begin(block, line);

    return amark_slice_make(block->content.data + begin, block->line_ends[line] - begin);
}

amark_error_t amark_paragraph_process(amark_block_engine_t *engine, amark_open_block_t *block)
{
    const amark_dialect_t *dialect = engine->dialect;
    amark_block_context_phase_t prev_phase = engine->ctx.phase;
    size_t prev_extension = engine->current_extension;
    size_t i = 0;
    amark_error_t err = AMARK_OK;

    if ((block->syntax != &amark_paragraph_syntax) || (block->processed_lines == block->line_count))
    {
        return AMARK_OK;
    }

    engine->ctx.phase = AMARK_BLOCK_CONTEXT_PHASE_PROCESS;

    /* 消費があれば最初の処理器から繰り返す。各回は 1 行以上消費するか次の処理器へ進むので必ず終わる */
    while ((i < dialect->paragraph_processor_count) && (block->line_start < block->line_count))
    {
        const amark_paragraph_processor_t *processor = dialect->paragraph_processors[i].part.processor;
        size_t remaining = block->line_count - block->line_start;
        size_t consumed = 0;

        engine->current_extension = dialect->paragraph_processors[i].extension_index;
        err = processor->process(&engine->ctx, amark_paragraph_lines(block), &consumed, processor->user_data);
        if (err == AMARK_OK)
        {
            err = engine->context_error;
        }

        if (err != AMARK_OK)
        {
            break;
        }

        if (consumed == 0)
        {
            i++;
            continue;
        }

        block->line_start += (consumed < remaining) ? consumed : remaining;
        i = 0;
    }

    engine->current_extension = prev_extension;
    engine->ctx.phase = prev_phase;

    if (err != AMARK_OK)
    {
        amark_block_engine_record_error(engine, err);
        return err;
    }

    block->processed_lines = block->line_count;

    return AMARK_OK;
}

void amark_paragraph_truncate(amark_open_block_t *block, size_t count)
{
    size_t lines = block->line_start + count;
    bool processed = (block->processed_lines == block->line_count);

    if (lines >= block->line_count)
    {
        return;
    }

    /* 行の終わりの位置は内容の長さ以下なので失敗しない */
    (void)amark_buffer_truncate(&block->content, (lines > 0) ? block->line_ends[lines - 1] : 0);
    block->line_count = lines;
    if (processed)
    {
        block->processed_lines = lines;
    }
}

/* 処理器が消費した先頭の行 [0, line_start) を内容から除き、行の終わりの位置を詰め直す */
static void amark_paragraph_drop_consumed(amark_open_block_t *block)
{
    size_t begin;
    size_t i;

    if (block->line_start == 0)
    {
        return;
    }

    begin = amark_paragraph_line_begin(block, block->line_start);
    memmove(block->content.data, block->content.data + begin, block->content.len - begin);
    (void)amark_buffer_truncate(&block->content, block->content.len - begin); /* 短くするだけなので失敗しない */

    for (i = block->line_start; i < block->line_count; i++)
    {
        block->line_ends[i - block->line_start] = block->line_ends[i] - begin;
    }

    block->line_count -= block->line_start;
    block->line_start = 0;
    block->processed_lines = block->line_count;
}

amark_error_t amark_paragraph_close(amark_block_engine_t *engine, amark_open_block_t *block, bool *keep)
{
    size_t last_start;
    size_t len;
    amark_error_t err;

    err = amark_paragraph_process(engine, block);
    if (err != AMARK_OK)
    {
        return err;
    }

    if (block->line_start >= block->line_count)
    {
        *keep = false;
        return AMARK_OK;
    }

    amark_paragraph_drop_consumed(block);

    last_start = (block->line_count > 1) ? (block->line_ends[block->line_count - 2] + 1) : 0;
    len = block->content.len;
    while ((len > last_start) && amark_paragraph_is_space_or_tab(block->content.data[len - 1]))
    {
        len--;
    }

    (void)amark_buffer_truncate(&block->content, len); /* len <= 現在の長さなので失敗しない */
    block->line_ends[block->line_count - 1] = len;
    *keep = true;

    return AMARK_OK;
}
