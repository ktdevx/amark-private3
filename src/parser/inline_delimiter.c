/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * デリミタスタックとデリミタ処理（10.1〜10.5、15.1）。
 *
 * 構文が amark_inline_context_push_delimiter で登録した同じ 1 文字の並びは、1 つの text ノードとして
 * 木に置かれ、開けるか閉じられる並びだけがスタックに積まれる。内容の終わり（とブラケットの閉じ）で、
 * 範囲の下限より上の閉じ側を左から調べ、同じ処理器・同じ文字の開き側を近い順に探し、処理器の match が
 * 一致と判定した最初の開き側との間の兄弟を、処理器の create が作るノードの子にする。
 *
 * 線形性（10.4、15.1）: 一致しなかった閉じ側について、(処理器, 文字) の組と閉じ側の分類ごとに探索の
 * 下限をその閉じ側の番号に更新し、以後同じ分類の閉じ側はそれより下を探さない（match の分類内の単調性の
 * 契約による）。一致した組の間のデリミタはスタックから除くので、各デリミタが探索で飛ばされるのは
 * 定数回にとどまる。下限は処理の回数 stamp で遅延して初期化し、処理のたびに全組を初期化しない。
 * デリミタの text ノードの literal は処理の間は書き換えず、スタックから除くときに残りの個数で 1 回だけ
 * 確定する（並びの長さに比例する再設定の繰り返しを避ける）。再帰を使わない。
 *
 * スタックは配列で、番号は積んだ順。処理の外では配列のすべての要素が生きている。処理は範囲の要素を
 * prev / next で連結して途中の要素を除き、終わりに範囲の要素をすべて除いて高さを下限に戻す。
 */
#include "parser/parser_internal.h"

#include <amark/memory.h>
#include <amark/node.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* デリミタスタックと組の配列の最初の容量 */
#define AMARK_INLINE_DELIMITER_INITIAL_CAPACITY 16u

/* 要素の大きさ elem_size の配列 *items（容量 *cap）に、count 個の次の 1 個の空きを用意する */
static amark_error_t amark_inline_delimiter_reserve(void **items, size_t *cap, size_t count, size_t elem_size)
{
    size_t new_cap;
    void *grown;

    if (count < *cap)
    {
        return AMARK_OK;
    }

    if (*cap == 0)
    {
        new_cap = AMARK_INLINE_DELIMITER_INITIAL_CAPACITY;
    }
    else
    {
        if (*cap > ((SIZE_MAX / elem_size) / 2))
        {
            return AMARK_ERROR_OVERFLOW;
        }

        new_cap = *cap * 2;
    }

    grown = amark_realloc(*items, new_cap * elem_size);
    if (grown == NULL)
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    *items = grown;
    *cap = new_cap;

    return AMARK_OK;
}

void amark_inline_delimiters_reset(amark_inline_engine_t *engine)
{
    engine->delimiter_count = 0;
    engine->group_count = 0;
}

void amark_inline_delimiters_deinit(amark_inline_engine_t *engine)
{
    amark_free(engine->delimiters);
    amark_free(engine->groups);
    engine->delimiters = NULL;
    engine->delimiter_cap = 0;
    engine->groups = NULL;
    engine->group_cap = 0;
    amark_inline_delimiters_reset(engine);
}

/*
 * (handler, character) の組の番号を *group に書く。なければ加える。組の数は処理器と文字の組み合わせで
 * 抑えられ入力の長さによらないので、直前に加えた・使った組から順に探す
 */
static amark_error_t amark_inline_delimiter_find_group(amark_inline_engine_t *engine,
                                                       const amark_delimiter_handler_t *handler, char character,
                                                       size_t *group)
{
    amark_inline_delimiter_group_t *item;
    void *items = engine->groups;
    size_t i;
    amark_error_t err;

    for (i = engine->group_count; i > 0; i--)
    {
        item = &engine->groups[i - 1];
        if ((item->handler == handler) && (item->character == character))
        {
            *group = i - 1;
            return AMARK_OK;
        }
    }

    err = amark_inline_delimiter_reserve(&items, &engine->group_cap, engine->group_count, sizeof(*engine->groups));
    engine->groups = (amark_inline_delimiter_group_t *)items;
    if (err != AMARK_OK)
    {
        return err;
    }

    item = &engine->groups[engine->group_count];
    memset(item, 0, sizeof(*item));
    item->handler = handler;
    item->character = character;
    item->stamp = 0; /* process_stamp は処理のたびに 1 から増えるので、最初の使用で初期化される */
    *group = engine->group_count;
    engine->group_count++;

    return AMARK_OK;
}

/* ---- 処理 ---- */

/* 範囲の生きているデリミタの連結から index を外す */
static void amark_inline_delimiter_unlink(amark_inline_engine_t *engine, size_t index)
{
    amark_inline_delimiter_t *d = &engine->delimiters[index];

    if (d->prev != AMARK_INLINE_DELIMITER_NONE)
    {
        engine->delimiters[d->prev].next = d->next;
    }

    if (d->next != AMARK_INLINE_DELIMITER_NONE)
    {
        engine->delimiters[d->next].prev = d->prev;
    }

    d->prev = AMARK_INLINE_DELIMITER_NONE;
    d->next = AMARK_INLINE_DELIMITER_NONE;
    d->active = false;
}

/*
 * デリミタ d の text ノードを確定する: 残りが 0 なら取り外して破棄し、積んだときから減っていれば
 * 残りの個数の literal を 1 回だけ設定する（10.3、10.5、15.1）。減っていなければ何もしない
 */
static amark_error_t amark_inline_delimiter_settle(amark_inline_engine_t *engine, amark_inline_delimiter_t *d)
{
    if (d->info.len == 0)
    {
        amark_node_destroy(d->text);
        d->text = NULL;
        return AMARK_OK;
    }

    if (d->info.len == d->info.original_len)
    {
        return AMARK_OK;
    }

    return amark_node_set_literal(d->text, amark_slice_make(engine->content.data + d->offset, d->info.len));
}

/* index のデリミタを範囲の連結から外し、text ノードを確定する */
static amark_error_t amark_inline_delimiter_remove(amark_inline_engine_t *engine, size_t index)
{
    amark_inline_delimiter_unlink(engine, index);

    return amark_inline_delimiter_settle(engine, &engine->delimiters[index]);
}

/*
 * 開き側 opener と閉じ側 closer の used 個で囲む: 処理器の create でノードを作り（解析中のブロックの
 * 問い合わせが有効な文脈で呼ぶ）、開き側の text ノードと閉じ側の text ノードの間の兄弟を順にその子へ
 * 移し、ノードを開き側の text ノードの直後に置く（10.2）。間のデリミタは呼び出し側が除く
 */
static amark_error_t amark_inline_delimiter_wrap(amark_inline_engine_t *engine, const amark_inline_delimiter_t *opener,
                                                 const amark_inline_delimiter_t *closer, size_t used)
{
    const amark_delimiter_handler_t *handler = closer->handler;
    amark_inline_context_phase_t saved_phase = engine->ctx.phase;
    size_t saved_extension = engine->current_extension;
    amark_node_t *node = NULL;
    amark_node_t *child;
    amark_error_t err;

    /*
     * 保存 → 設定 → 呼び出し → 復元（ブラケットの閉じでは parse の中から呼ばれる）。create の文脈の拡張は、
     * 閉じ側のデリミタを積んだ構文の拡張（処理器は閉じ側のもの）
     */
    engine->ctx.phase = AMARK_INLINE_CONTEXT_PHASE_CREATE;
    engine->current_extension = closer->extension_index;
    err = handler->create(&engine->ctx, used, handler->user_data, &node);
    engine->current_extension = saved_extension;
    engine->ctx.phase = saved_phase;

    if ((err == AMARK_OK) && (engine->context_error != AMARK_OK))
    {
        err = engine->context_error;
    }

    if (err != AMARK_OK)
    {
        /* 失敗時に書かれたノードが木の外なら所有は移っているので破棄する */
        if ((node != NULL) && (amark_node_get_parent(node) == NULL) && (node != engine->document))
        {
            amark_node_destroy(node);
        }

        return err;
    }

    /* 作られたノードは木の外の根であること。木の一部（親を持つ、解析中の文書）は所有を引き取れない */
    if ((node == NULL) || (amark_node_get_parent(node) != NULL) || (node == engine->document))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    /* 子を先に移す（ノードはまだ根なので、移動の循環の検査は定数時間） */
    child = amark_node_get_next(opener->text);
    while ((child != NULL) && (child != closer->text))
    {
        amark_node_t *next = amark_node_get_next(child);

        err = amark_node_append_child(node, child);
        if (err != AMARK_OK)
        {
            amark_node_destroy(node);
            return err;
        }

        child = next;
    }

    err = amark_node_insert_after(opener->text, node);
    if (err != AMARK_OK)
    {
        amark_node_destroy(node);
        return err;
    }

    return AMARK_OK;
}

/*
 * 閉じ側 closer について、同じ組の開き側を closer の直前から下限 lower まで近い順に探し、match が正の
 * 最初の開き側の番号を *opener に、その結果を *matched に書く。見つからなければ *matched は 0
 */
static void amark_inline_delimiter_find_opener(amark_inline_engine_t *engine, size_t closer, size_t lower,
                                               size_t *opener, size_t *matched)
{
    const amark_inline_delimiter_t *c = &engine->delimiters[closer];
    size_t index = c->prev;

    *matched = 0;
    while ((index != AMARK_INLINE_DELIMITER_NONE) && (index >= lower))
    {
        const amark_inline_delimiter_t *o = &engine->delimiters[index];

        if ((o->group == c->group) && o->info.can_open)
        {
            size_t result = c->handler->match(&o->info, &c->info, c->handler->user_data);

            if (result > 0)
            {
                *opener = index;
                *matched = result;
                return;
            }
        }

        index = o->prev;
    }
}

/* 範囲 [bottom, delimiter_count) の処理の本体。処理の後片付け（範囲のデリミタを除く）は呼び出し側 */
static amark_error_t amark_inline_delimiter_run(amark_inline_engine_t *engine, size_t bottom)
{
    size_t closer = bottom;
    size_t i;
    amark_error_t err;

    engine->process_stamp++;

    for (i = bottom; i < engine->delimiter_count; i++)
    {
        engine->delimiters[i].prev = (i == bottom) ? AMARK_INLINE_DELIMITER_NONE : (i - 1);
        engine->delimiters[i].next = ((i + 1) < engine->delimiter_count) ? (i + 1) : AMARK_INLINE_DELIMITER_NONE;
        engine->delimiters[i].active = true;
    }

    while (closer != AMARK_INLINE_DELIMITER_NONE)
    {
        amark_inline_delimiter_t *c = &engine->delimiters[closer];
        amark_inline_delimiter_group_t *group;
        size_t opener = 0;
        size_t matched = 0;
        size_t next;
        unsigned cls;

        if (!c->info.can_close)
        {
            closer = c->next;
            continue;
        }

        group = &engine->groups[c->group];
        if (group->stamp != engine->process_stamp)
        {
            size_t k;

            group->stamp = engine->process_stamp;
            for (k = 0; k < AMARK_DELIMITER_CLASS_COUNT; k++)
            {
                group->bottom[k] = bottom;
            }
        }

        cls = c->handler->closer_class(&c->info, c->handler->user_data);
        if (cls >= AMARK_DELIMITER_CLASS_COUNT)
        {
            cls = AMARK_DELIMITER_CLASS_COUNT - 1;
        }

        amark_inline_delimiter_find_opener(engine, closer, group->bottom[cls], &opener, &matched);

        if (matched == 0)
        {
            /* 不一致: 同じ分類の後続の閉じ側は、この閉じ側より下を探さない（10.4） */
            group->bottom[cls] = closer;
            next = c->next;
            if (!c->info.can_open)
            {
                err = amark_inline_delimiter_remove(engine, closer);
                if (err != AMARK_OK)
                {
                    return err;
                }
            }

            closer = next;
            continue;
        }

        {
            amark_inline_delimiter_t *o = &engine->delimiters[opener];
            size_t used = matched;
            size_t between = c->prev;

            if (used > o->info.len)
            {
                used = o->info.len;
            }

            if (used > c->info.len)
            {
                used = c->info.len;
            }

            err = amark_inline_delimiter_wrap(engine, o, c, used);
            if (err != AMARK_OK)
            {
                return err;
            }

            /* 間のデリミタを除く（text ノードは囲んだノードの子として残る） */
            while (between != opener)
            {
                size_t prev = engine->delimiters[between].prev;

                err = amark_inline_delimiter_remove(engine, between);
                if (err != AMARK_OK)
                {
                    return err;
                }

                between = prev;
            }

            o->info.len -= used;
            c->info.len -= used;

            if (o->info.len == 0)
            {
                err = amark_inline_delimiter_remove(engine, opener);
                if (err != AMARK_OK)
                {
                    return err;
                }
            }

            /* 閉じ側が残っていれば、同じ閉じ側でさらに開き側を探す（10.3） */
            if (c->info.len == 0)
            {
                next = c->next;
                err = amark_inline_delimiter_remove(engine, closer);
                if (err != AMARK_OK)
                {
                    return err;
                }

                closer = next;
            }
        }
    }

    /* 範囲に残ったデリミタを除く。残りの文字はテキストのまま（10.5） */
    for (i = bottom; i < engine->delimiter_count; i++)
    {
        if (!engine->delimiters[i].active)
        {
            continue;
        }

        err = amark_inline_delimiter_remove(engine, i);
        if (err != AMARK_OK)
        {
            return err;
        }
    }

    return AMARK_OK;
}

amark_error_t amark_inline_delimiters_process(amark_inline_engine_t *engine, size_t bottom)
{
    amark_error_t err = AMARK_OK;

    if (bottom < engine->delimiter_count)
    {
        err = amark_inline_delimiter_run(engine, bottom);
        engine->delimiter_count = bottom;
    }

    return err;
}

/* ---- インライン文脈の公開関数 ---- */

amark_error_t amark_inline_context_push_delimiter(amark_inline_context_t *ctx, const amark_delimiter_handler_t *handler,
                                                  size_t len, bool can_open, bool can_close)
{
    amark_inline_engine_t *engine = amark_inline_context_output_engine(ctx);
    const char *run;
    amark_inline_delimiter_t *d;
    amark_node_t *text = NULL;
    void *items;
    size_t group = 0;
    size_t i;
    amark_error_t err;

    if (engine == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    /* 引数の検査: 処理器とその関数、現在の位置からの len バイトが同じ 1 文字（ASCII）の並びであること */
    run = engine->content.data + engine->offset;
    if ((handler == NULL) || (handler->match == NULL) || (handler->closer_class == NULL) || (handler->create == NULL) ||
        (len == 0) || (len > (engine->content.len - engine->offset)) || (((unsigned char)run[0]) >= 0x80u))
    {
        amark_inline_engine_record_error(engine, AMARK_ERROR_INVALID_ARGUMENT);
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    for (i = 1; i < len; i++)
    {
        if (run[i] != run[0])
        {
            amark_inline_engine_record_error(engine, AMARK_ERROR_INVALID_ARGUMENT);
            return AMARK_ERROR_INVALID_ARGUMENT;
        }
    }

    /* 積む空きと組を先に用意する（確保の失敗で木を変えない） */
    if (can_open || can_close)
    {
        items = engine->delimiters;
        err = amark_inline_delimiter_reserve(&items, &engine->delimiter_cap, engine->delimiter_count,
                                             sizeof(*engine->delimiters));
        engine->delimiters = (amark_inline_delimiter_t *)items;
        if (err == AMARK_OK)
        {
            err = amark_inline_delimiter_find_group(engine, handler, run[0], &group);
        }

        if (err != AMARK_OK)
        {
            amark_inline_engine_record_error(engine, err);
            return err;
        }
    }

    /* 保留テキストを確定してから、並びを 1 つの text ノードとして置く（10.1） */
    err = amark_inline_engine_flush(engine);
    if (err == AMARK_OK)
    {
        err = amark_node_create(AMARK_NODE_TEXT, &text);
    }

    if (err == AMARK_OK)
    {
        err = amark_node_set_literal(text, amark_slice_make(run, len));
        if (err == AMARK_OK)
        {
            err = amark_node_append_child(engine->target, text);
        }

        if (err != AMARK_OK)
        {
            amark_node_destroy(text);
        }
    }

    if (err != AMARK_OK)
    {
        amark_inline_engine_record_error(engine, err);
        return err;
    }

    /* 開けも閉じもできない並びは積まない（テキストとしてだけ残る） */
    if (can_open || can_close)
    {
        d = &engine->delimiters[engine->delimiter_count];
        d->handler = handler;
        d->info.character = run[0];
        d->info.len = len;
        d->info.original_len = len;
        d->info.can_open = can_open;
        d->info.can_close = can_close;
        d->text = text;
        d->offset = engine->offset;
        d->extension_index = engine->current_extension;
        d->group = group;
        d->prev = AMARK_INLINE_DELIMITER_NONE;
        d->next = AMARK_INLINE_DELIMITER_NONE;
        d->active = true;
        engine->delimiter_count++;
    }

    engine->offset += len;

    return AMARK_OK;
}
