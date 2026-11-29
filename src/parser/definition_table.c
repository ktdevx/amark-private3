/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 定義テーブル: 1 回の解析の間ブロック段階・インライン段階・後処理で共有する、名前空間付きの値の表（8.1）。
 * 内部ハッシュ表（parser_map.c）のバイト列のキーに「名前空間の長さ（size_t のバイト列）+ 名前空間 + 鍵」を
 * 使う。長さを前に置くので、名前空間と鍵が NUL を含んでも組の境界があいまいにならない。検索はこの 3 つの
 * 部分をつながずにハッシュ表へ渡すので確保しない。登録は定義 1 つにつき 1 回の確保（記録とキーを
 * まとめる）と、登録順の配列の伸長（償却定数時間）だけで、失敗時はテーブルを変えず値の所有を移さない（8.2）。
 * 後片付けは登録順の配列をたどり、各値の destroy を 1 回ずつ呼ぶ。
 */
#include "parser/parser_internal.h"

#include <amark/memory.h>

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* 登録順の配列の最初の容量 */
#define AMARK_DEFINITION_TABLE_INITIAL_CAPACITY 8u

/* スライスの不変条件（len が 1 以上なら data は NULL でない）を満たすなら true */
static bool amark_definition_slice_valid(amark_slice_t slice)
{
    return (slice.len == 0) || (slice.data != NULL);
}

/* キーを構成する 3 つの部分（名前空間の長さのバイト列、名前空間、鍵）を parts に書く */
static void amark_definition_key_parts(const size_t *space_len, amark_slice_t space, amark_slice_t key,
                                       amark_slice_t parts[3])
{
    parts[0] = amark_slice_make((const char *)space_len, sizeof(*space_len));
    parts[1] = space;
    parts[2] = key;
}

/* 登録順の配列にもう 1 つ入る容量を用意する。失敗時はテーブルを変えない */
static amark_error_t amark_definition_table_reserve_one(amark_definition_table_t *table)
{
    amark_definition_t **items;
    size_t new_cap;

    if (table->count < table->cap)
    {
        return AMARK_OK;
    }

    if (table->cap == 0)
    {
        new_cap = AMARK_DEFINITION_TABLE_INITIAL_CAPACITY;
    }
    else
    {
        if (table->cap > ((SIZE_MAX / sizeof(*items)) / 2))
        {
            return AMARK_ERROR_NO_MEMORY;
        }

        new_cap = table->cap * 2;
    }

    items = (amark_definition_t **)amark_realloc(table->items, new_cap * sizeof(*items));
    if (items == NULL)
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    table->items = items;
    table->cap = new_cap;

    return AMARK_OK;
}

void amark_definition_table_init(amark_definition_table_t *table, size_t seed)
{
    amark_parser_map_init(&table->map, seed);
    table->items = NULL;
    table->count = 0;
    table->cap = 0;
}

void amark_definition_table_deinit(amark_definition_table_t *table)
{
    size_t i;

    for (i = 0; i < table->count; i++)
    {
        amark_definition_t *def = table->items[i];

        if (def->destroy != NULL)
        {
            def->destroy(def->value, def->user_data);
        }

        amark_free(def);
    }

    amark_free(table->items);
    amark_parser_map_deinit(&table->map);
    table->items = NULL;
    table->count = 0;
    table->cap = 0;
}

amark_error_t amark_definition_table_add(amark_definition_table_t *table, amark_slice_t space, amark_slice_t key,
                                         void *value, amark_definition_destroy_fn_t destroy, void *user_data)
{
    amark_slice_t parts[3];
    amark_definition_t *def;
    size_t key_len;
    amark_error_t err;

    if ((table == NULL) || (space.len == 0) || !amark_definition_slice_valid(space) ||
        !amark_definition_slice_valid(key))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    amark_definition_key_parts(&space.len, space, key, parts);
    if (amark_parser_map_find_bytes(&table->map, parts, 3) != NULL)
    {
        return AMARK_ERROR_ALREADY_EXISTS;
    }

    if ((space.len > (SIZE_MAX - sizeof(*def) - sizeof(space.len))) ||
        (key.len > (SIZE_MAX - sizeof(*def) - sizeof(space.len) - space.len)))
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    key_len = sizeof(space.len) + space.len + key.len;

    err = amark_definition_table_reserve_one(table);
    if (err != AMARK_OK)
    {
        return err;
    }

    def = (amark_definition_t *)amark_malloc(sizeof(*def) + key_len);
    if (def == NULL)
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    def->value = value;
    def->destroy = destroy;
    def->user_data = user_data;
    def->key = (unsigned char *)(def + 1);
    def->key_len = key_len;
    memcpy(def->key, &space.len, sizeof(space.len));
    memcpy(def->key + sizeof(space.len), space.data, space.len);
    if (key.len > 0)
    {
        memcpy(def->key + sizeof(space.len) + space.len, key.data, key.len);
    }

    err = amark_parser_map_insert_bytes(&table->map, def->key, def->key_len, def, NULL);
    if (err != AMARK_OK)
    {
        amark_free(def);
        return (err == AMARK_ERROR_OVERFLOW) ? AMARK_ERROR_NO_MEMORY : err;
    }

    table->items[table->count] = def;
    table->count++;

    return AMARK_OK;
}

void *amark_definition_table_find(const amark_definition_table_t *table, amark_slice_t space, amark_slice_t key)
{
    amark_slice_t parts[3];
    const amark_definition_t *def;

    if ((table == NULL) || !amark_definition_slice_valid(space) || !amark_definition_slice_valid(key))
    {
        return NULL;
    }

    amark_definition_key_parts(&space.len, space, key, parts);
    def = (const amark_definition_t *)amark_parser_map_find_bytes(&table->map, parts, 3);

    return (def == NULL) ? NULL : def->value;
}
