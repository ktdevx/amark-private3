/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 内部ハッシュ表: 開番地法（線形探査）。容量は 2 のべき乗で、負荷率 0.5 を超える挿入の前に 2 倍へ
 * 伸長する（償却定数時間、15.1）。削除は後続の枠を詰め直す（墓標を残さない）ので、探査の長さは
 * 削除の後も負荷率だけで抑えられる。キーのハッシュは枠に保持し、伸長時に再計算しない。
 * バイト列のキーは、検索では複数のスライスをつないだものとして扱う（FNV-1a は逐次に混ぜられるので、
 * つないだバイト列と同じハッシュになる）。定義テーブルが検索のたびにキーをつなぐ確保をしないためである。
 */
#include "parser/parser_internal.h"

#include <amark/memory.h>

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* 最初の挿入で確保する容量（2 のべき乗） */
#define AMARK_PARSER_MAP_INITIAL_CAPACITY 8u

/* FNV-1a（64 ビット）の初期値と乗数 */
#define AMARK_PARSER_MAP_FNV_OFFSET 14695981039346656037ull
#define AMARK_PARSER_MAP_FNV_PRIME 1099511628211ull

/* bytes[0, len) を FNV-1a の状態 h に混ぜる */
static uint64_t amark_parser_map_fnv(uint64_t h, const unsigned char *bytes, size_t len)
{
    size_t i;

    for (i = 0; i < len; i++)
    {
        h ^= bytes[i];
        h *= AMARK_PARSER_MAP_FNV_PRIME;
    }

    return h;
}

/* 種とポインタのアドレスのハッシュ（64 ビットを size_t に畳む） */
static size_t amark_parser_map_hash_pointer(const amark_parser_map_t *map, const void *key)
{
    uintptr_t addr = (uintptr_t)key;
    uint64_t h = AMARK_PARSER_MAP_FNV_OFFSET;

    h = amark_parser_map_fnv(h, (const unsigned char *)&map->seed, sizeof(map->seed));
    h = amark_parser_map_fnv(h, (const unsigned char *)&addr, sizeof(addr));

    return (size_t)(h ^ (h >> 32));
}

/*
 * ポインタのキー key（ハッシュ hash）を探す。見つかれば *index にその枠を書いて true、なければ
 * *index に挿入先の空きの枠を書いて false を返す。容量は 1 以上で、空きの枠が必ずある
 */
static bool amark_parser_map_probe_pointer(const amark_parser_map_t *map, const void *key, size_t hash, size_t *index)
{
    size_t mask = map->cap - 1;
    size_t i = hash & mask;

    while (map->entries[i].key != NULL)
    {
        if (map->entries[i].key == key)
        {
            *index = i;
            return true;
        }

        i = (i + 1) & mask;
    }

    *index = i;
    return false;
}

/* 容量を new_cap（2 のべき乗、count の 2 倍以上）にして全登録を再配置する。失敗時は表を変えない */
static amark_error_t amark_parser_map_rehash(amark_parser_map_t *map, size_t new_cap)
{
    amark_parser_map_entry_t *entries;
    size_t mask = new_cap - 1;
    size_t i;

    entries = (amark_parser_map_entry_t *)amark_malloc(new_cap * sizeof(*entries));
    if (entries == NULL)
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    for (i = 0; i < new_cap; i++)
    {
        entries[i].key = NULL;
        entries[i].key_len = 0;
        entries[i].hash = 0;
        entries[i].value = NULL;
    }

    for (i = 0; i < map->cap; i++)
    {
        size_t j;

        if (map->entries[i].key == NULL)
        {
            continue;
        }

        j = map->entries[i].hash & mask;
        while (entries[j].key != NULL)
        {
            j = (j + 1) & mask;
        }

        entries[j] = map->entries[i];
    }

    amark_free(map->entries);
    map->entries = entries;
    map->cap = new_cap;

    return AMARK_OK;
}

/* もう 1 件を加えても負荷率が 0.5 以下になるよう容量を用意する。失敗時は表を変えない */
static amark_error_t amark_parser_map_reserve_one(amark_parser_map_t *map)
{
    if (map->cap == 0)
    {
        return amark_parser_map_rehash(map, AMARK_PARSER_MAP_INITIAL_CAPACITY);
    }

    if ((map->count + 1) <= (map->cap / 2))
    {
        return AMARK_OK;
    }

    if (map->cap > ((SIZE_MAX / sizeof(*map->entries)) / 2))
    {
        return AMARK_ERROR_OVERFLOW;
    }

    return amark_parser_map_rehash(map, map->cap * 2);
}

void amark_parser_map_init(amark_parser_map_t *map, size_t seed)
{
    map->entries = NULL;
    map->cap = 0;
    map->count = 0;
    map->seed = seed;
}

void amark_parser_map_deinit(amark_parser_map_t *map)
{
    amark_free(map->entries);
    amark_parser_map_init(map, map->seed);
}

amark_error_t amark_parser_map_insert_pointer(amark_parser_map_t *map, const void *key, void *value, void **existing)
{
    size_t hash;
    size_t index;
    amark_error_t err;

    if (key == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    hash = amark_parser_map_hash_pointer(map, key);
    if ((map->cap > 0) && amark_parser_map_probe_pointer(map, key, hash, &index))
    {
        if (existing != NULL)
        {
            *existing = map->entries[index].value;
        }

        return AMARK_ERROR_ALREADY_EXISTS;
    }

    err = amark_parser_map_reserve_one(map);
    if (err != AMARK_OK)
    {
        return err;
    }

    (void)amark_parser_map_probe_pointer(map, key, hash, &index); /* 伸長で枠が変わりうるので探し直す */
    map->entries[index].key = key;
    map->entries[index].key_len = 0;
    map->entries[index].hash = hash;
    map->entries[index].value = value;
    map->count++;

    return AMARK_OK;
}

void *amark_parser_map_find_pointer(const amark_parser_map_t *map, const void *key)
{
    size_t index;

    if ((key == NULL) || (map->cap == 0))
    {
        return NULL;
    }

    if (!amark_parser_map_probe_pointer(map, key, amark_parser_map_hash_pointer(map, key), &index))
    {
        return NULL;
    }

    return map->entries[index].value;
}

void *amark_parser_map_remove_pointer(amark_parser_map_t *map, const void *key)
{
    size_t mask;
    size_t hole;
    size_t j;
    void *value;

    if ((key == NULL) || (map->cap == 0))
    {
        return NULL;
    }

    if (!amark_parser_map_probe_pointer(map, key, amark_parser_map_hash_pointer(map, key), &hole))
    {
        return NULL;
    }

    value = map->entries[hole].value;

    /*
     * 後続の連続した枠を詰め直す: 本来の位置 home から j までの探査が穴 hole を通る登録だけを穴へ移す。
     * home が巡回区間 (hole, j] にある登録は穴を通らずに見つかるので動かさない
     */
    mask = map->cap - 1;
    j = hole;
    for (;;)
    {
        size_t home;
        bool stays;

        j = (j + 1) & mask;
        if (map->entries[j].key == NULL)
        {
            break;
        }

        home = map->entries[j].hash & mask;
        if (hole <= j)
        {
            stays = (hole < home) && (home <= j);
        }
        else
        {
            stays = (hole < home) || (home <= j);
        }

        if (stays)
        {
            continue;
        }

        map->entries[hole] = map->entries[j];
        hole = j;
    }

    map->entries[hole].key = NULL;
    map->entries[hole].key_len = 0;
    map->entries[hole].hash = 0;
    map->entries[hole].value = NULL;
    map->count--;

    return value;
}

bool amark_parser_map_next(const amark_parser_map_t *map, size_t *cursor, const void **key, void **value)
{
    while (*cursor < map->cap)
    {
        const amark_parser_map_entry_t *entry = &map->entries[*cursor];

        (*cursor)++;
        if (entry->key != NULL)
        {
            *key = entry->key;
            *value = entry->value;
            return true;
        }
    }

    return false;
}

/* 種とスライス parts[0, count) をつないだバイト列のハッシュ（64 ビットを size_t に畳む） */
static size_t amark_parser_map_hash_parts(const amark_parser_map_t *map, const amark_slice_t *parts, size_t count)
{
    uint64_t h = AMARK_PARSER_MAP_FNV_OFFSET;
    size_t i;

    h = amark_parser_map_fnv(h, (const unsigned char *)&map->seed, sizeof(map->seed));
    for (i = 0; i < count; i++)
    {
        h = amark_parser_map_fnv(h, (const unsigned char *)parts[i].data, parts[i].len);
    }

    return (size_t)(h ^ (h >> 32));
}

/* 枠 entry のバイト列のキーが、parts[0, count) をつないだバイト列（長さ len）と一致するなら true */
static bool amark_parser_map_bytes_equal(const amark_parser_map_entry_t *entry, const amark_slice_t *parts,
                                         size_t count, size_t len)
{
    const unsigned char *key = (const unsigned char *)entry->key;
    size_t offset = 0;
    size_t i;

    if (entry->key_len != len)
    {
        return false;
    }

    for (i = 0; i < count; i++)
    {
        if ((parts[i].len > 0) && (memcmp(key + offset, parts[i].data, parts[i].len) != 0))
        {
            return false;
        }

        offset += parts[i].len;
    }

    return true;
}

/*
 * parts[0, count) をつないだ長さ len のバイト列のキー（ハッシュ hash）を探す。見つかれば *index にその枠を
 * 書いて true、なければ *index に挿入先の空きの枠を書いて false を返す。容量は 1 以上で、空きの枠が必ずある
 */
static bool amark_parser_map_probe_bytes(const amark_parser_map_t *map, const amark_slice_t *parts, size_t count,
                                         size_t len, size_t hash, size_t *index)
{
    size_t mask = map->cap - 1;
    size_t i = hash & mask;

    while (map->entries[i].key != NULL)
    {
        if ((map->entries[i].hash == hash) && amark_parser_map_bytes_equal(&map->entries[i], parts, count, len))
        {
            *index = i;
            return true;
        }

        i = (i + 1) & mask;
    }

    *index = i;
    return false;
}

amark_error_t amark_parser_map_insert_bytes(amark_parser_map_t *map, const void *key, size_t len, void *value,
                                            void **existing)
{
    amark_slice_t part;
    size_t hash;
    size_t index;
    amark_error_t err;

    if (key == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    part = amark_slice_make((const char *)key, len);
    hash = amark_parser_map_hash_parts(map, &part, 1);
    if ((map->cap > 0) && amark_parser_map_probe_bytes(map, &part, 1, len, hash, &index))
    {
        if (existing != NULL)
        {
            *existing = map->entries[index].value;
        }

        return AMARK_ERROR_ALREADY_EXISTS;
    }

    err = amark_parser_map_reserve_one(map);
    if (err != AMARK_OK)
    {
        return err;
    }

    (void)amark_parser_map_probe_bytes(map, &part, 1, len, hash, &index); /* 伸長で枠が変わりうるので探し直す */
    map->entries[index].key = key;
    map->entries[index].key_len = len;
    map->entries[index].hash = hash;
    map->entries[index].value = value;
    map->count++;

    return AMARK_OK;
}

void *amark_parser_map_find_bytes(const amark_parser_map_t *map, const amark_slice_t *parts, size_t count)
{
    size_t len = 0;
    size_t index;
    size_t i;

    if (map->cap == 0)
    {
        return NULL;
    }

    for (i = 0; i < count; i++)
    {
        len += parts[i].len;
    }

    if (!amark_parser_map_probe_bytes(map, parts, count, len, amark_parser_map_hash_parts(map, parts, count), &index))
    {
        return NULL;
    }

    return map->entries[index].value;
}
