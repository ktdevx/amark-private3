/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 拡張: 記述子の検証、拡張ごとのレジストリの生成と種別の登録、種別の取得、鍵付きの attachment。
 * 検証は設計の順（NULL の配列と要素 → 名前の形式・部品名の重複・必須の関数・状態の関数の対・内容の扱い・
 * 開始文字とトリガー文字 → 種別の登録）で行い、確保の前に記述子の誤りをすべて報告する。生成に
 * 失敗したときは途中で確保したもの（レジストリと登録済みの種別を含む）をすべて解放し、*ext を変えない。
 * 方言に所有された拡張（owner != NULL）の破棄は何もしない（所有する方言が owner を外してから破棄する）。
 */
#include "parser/parser_internal.h"

#include <amark/memory.h>

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* 名前の最大バイト数（ノード種別名と同じ規則） */
#define AMARK_EXTENSION_NAME_MAX_LENGTH 64

/* 最初の attachment で確保する配列の容量 */
#define AMARK_EXTENSION_ATTACHMENT_INITIAL_CAPACITY 4

/* 名前が 1〜64 バイトで、[a-z][a-z0-9_]* の形式なら true */
static bool amark_extension_name_is_valid(amark_slice_t name)
{
    size_t i;

    if ((name.len == 0) || (name.len > AMARK_EXTENSION_NAME_MAX_LENGTH) || (name.data == NULL))
    {
        return false;
    }

    if ((name.data[0] < 'a') || (name.data[0] > 'z'))
    {
        return false;
    }

    for (i = 1; i < name.len; i++)
    {
        char c = name.data[i];

        if (!(((c >= 'a') && (c <= 'z')) || ((c >= '0') && (c <= '9')) || (c == '_')))
        {
            return false;
        }
    }

    return true;
}

/* 開始文字の候補（NUL 終端）が空白でない印字可能 ASCII（0x21〜0x7E）だけなら true。NULL は「毎回呼ぶ」 */
static bool amark_extension_start_chars_are_valid(const char *chars)
{
    const unsigned char *p;

    if (chars == NULL)
    {
        return true;
    }

    for (p = (const unsigned char *)chars; *p != '\0'; p++)
    {
        if ((*p < 0x21u) || (*p > 0x7Eu))
        {
            return false;
        }
    }

    return true;
}

/* トリガー文字（NUL 終端）が 1 文字以上で、各バイトが 0x20〜0x7E または '\n' なら true */
static bool amark_extension_triggers_are_valid(const char *chars)
{
    const unsigned char *p;

    if ((chars == NULL) || (chars[0] == '\0'))
    {
        return false;
    }

    for (p = (const unsigned char *)chars; *p != '\0'; p++)
    {
        if (!(((*p >= 0x20u) && (*p <= 0x7Eu)) || (*p == '\n')))
        {
            return false;
        }
    }

    return true;
}

/* 内容の扱いが定義済みの値なら true */
static bool amark_extension_content_is_valid(amark_block_content_t content)
{
    switch (content)
    {
    case AMARK_BLOCK_CONTENT_NONE:
    case AMARK_BLOCK_CONTENT_BLOCKS:
    case AMARK_BLOCK_CONTENT_RAW:
    case AMARK_BLOCK_CONTENT_INLINE:
        return true;
    default:
        return false;
    }
}

/* ポインタの配列 items（count 個）が、count が 1 以上なら NULL でなく、要素に NULL を含まなければ true */
static bool amark_extension_ptr_array_is_valid(const void *const *items, size_t count)
{
    size_t i;

    if (count == 0)
    {
        return true;
    }

    if (items == NULL)
    {
        return false;
    }

    for (i = 0; i < count; i++)
    {
        if (items[i] == NULL)
        {
            return false;
        }
    }

    return true;
}

/* 部品（構文・処理器・後処理）の総数 */
static size_t amark_extension_part_count(const amark_extension_desc_t *desc)
{
    return desc->block_syntax_count + desc->inline_syntax_count + desc->paragraph_processor_count +
           desc->postprocessor_count;
}

/* 分類をまたいだ通し番号 index の部品名（ブロック構文、インライン構文、処理器、後処理の順） */
static amark_slice_t amark_extension_part_name(const amark_extension_desc_t *desc, size_t index)
{
    if (index < desc->block_syntax_count)
    {
        return desc->block_syntaxes[index]->name;
    }

    index -= desc->block_syntax_count;
    if (index < desc->inline_syntax_count)
    {
        return desc->inline_syntaxes[index]->name;
    }

    index -= desc->inline_syntax_count;
    if (index < desc->paragraph_processor_count)
    {
        return desc->paragraph_processors[index]->name;
    }

    index -= desc->paragraph_processor_count;

    return desc->postprocessors[index]->name;
}

/* 検証の手順 1: 配列が NULL なのに個数が 1 以上、または配列の要素が NULL なら false */
static bool amark_extension_arrays_are_valid(const amark_extension_desc_t *desc)
{
    if ((desc->node_kind_count > 0) && (desc->node_kinds == NULL))
    {
        return false;
    }

    return amark_extension_ptr_array_is_valid((const void *const *)desc->block_syntaxes, desc->block_syntax_count) &&
           amark_extension_ptr_array_is_valid((const void *const *)desc->inline_syntaxes, desc->inline_syntax_count) &&
           amark_extension_ptr_array_is_valid((const void *const *)desc->paragraph_processors,
                                              desc->paragraph_processor_count) &&
           amark_extension_ptr_array_is_valid((const void *const *)desc->postprocessors, desc->postprocessor_count);
}

/*
 * 検証の手順 2〜3: 名前の形式、部品名の重複（分類をまたぐ）、必須の関数、状態の関数の対、内容の扱い、
 * 開始文字とトリガー文字。すべて満たせば true
 */
static bool amark_extension_parts_are_valid(const amark_extension_desc_t *desc)
{
    size_t total = amark_extension_part_count(desc);
    size_t i;
    size_t j;

    if (!amark_extension_name_is_valid(desc->name))
    {
        return false;
    }

    for (i = 0; i < total; i++)
    {
        if (!amark_extension_name_is_valid(amark_extension_part_name(desc, i)))
        {
            return false;
        }
    }

    for (i = 0; i < total; i++)
    {
        amark_slice_t name = amark_extension_part_name(desc, i);

        for (j = i + 1; j < total; j++)
        {
            if (amark_slice_equal(name, amark_extension_part_name(desc, j)))
            {
                return false;
            }
        }
    }

    if ((desc->state_create == NULL) != (desc->state_destroy == NULL))
    {
        return false;
    }

    for (i = 0; i < desc->block_syntax_count; i++)
    {
        const amark_block_syntax_t *syntax = desc->block_syntaxes[i];

        if (!amark_extension_content_is_valid(syntax->content) ||
            !amark_extension_start_chars_are_valid(syntax->start_chars))
        {
            return false;
        }
    }

    for (i = 0; i < desc->inline_syntax_count; i++)
    {
        const amark_inline_syntax_t *syntax = desc->inline_syntaxes[i];

        if ((syntax->parse == NULL) || !amark_extension_triggers_are_valid(syntax->triggers))
        {
            return false;
        }
    }

    for (i = 0; i < desc->paragraph_processor_count; i++)
    {
        if (desc->paragraph_processors[i]->process == NULL)
        {
            return false;
        }
    }

    for (i = 0; i < desc->postprocessor_count; i++)
    {
        if (desc->postprocessors[i]->process == NULL)
        {
            return false;
        }
    }

    return true;
}

/*
 * ポインタの配列 items（count 個）を複製して *copy に書く。count が 0 なら確保せず NULL を書く。
 * 確保に失敗したら AMARK_ERROR_NO_MEMORY
 */
static amark_error_t amark_extension_dup_ptr_array(const void *const *items, size_t count, void ***copy)
{
    void **created;

    if (count == 0)
    {
        *copy = NULL;
        return AMARK_OK;
    }

    if (count > (SIZE_MAX / sizeof(*created)))
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    created = (void **)amark_malloc(count * sizeof(*created));
    if (created == NULL)
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    memcpy((void *)created, (const void *)items, count * sizeof(*created));
    *copy = created;

    return AMARK_OK;
}

/* 生成途中・生成済みの拡張の確保をすべて解放する（attachment の後片付けは呼ばない） */
static void amark_extension_free(amark_extension_t *ext)
{
    amark_free(ext->attachments);
    amark_node_registry_destroy(ext->registry);
    amark_free((void *)ext->kinds);
    amark_free((void *)ext->postprocessors);
    amark_free((void *)ext->paragraph_processors);
    amark_free((void *)ext->inline_syntaxes);
    amark_free((void *)ext->block_syntaxes);
    amark_free(ext->name);
    amark_free(ext);
}

/* 記述子の配列を複製する */
static amark_error_t amark_extension_copy_parts(amark_extension_t *ext, const amark_extension_desc_t *desc)
{
    void **copy;
    amark_error_t err;

    err = amark_extension_dup_ptr_array((const void *const *)desc->block_syntaxes, desc->block_syntax_count, &copy);
    if (err)
    {
        return err;
    }

    ext->block_syntaxes = (const amark_block_syntax_t **)copy;
    ext->block_syntax_count = desc->block_syntax_count;

    err = amark_extension_dup_ptr_array((const void *const *)desc->inline_syntaxes, desc->inline_syntax_count, &copy);
    if (err)
    {
        return err;
    }

    ext->inline_syntaxes = (const amark_inline_syntax_t **)copy;
    ext->inline_syntax_count = desc->inline_syntax_count;

    err = amark_extension_dup_ptr_array((const void *const *)desc->paragraph_processors,
                                        desc->paragraph_processor_count, &copy);
    if (err)
    {
        return err;
    }

    ext->paragraph_processors = (const amark_paragraph_processor_t **)copy;
    ext->paragraph_processor_count = desc->paragraph_processor_count;

    err = amark_extension_dup_ptr_array((const void *const *)desc->postprocessors, desc->postprocessor_count, &copy);
    if (err)
    {
        return err;
    }

    ext->postprocessors = (const amark_postprocessor_t **)copy;
    ext->postprocessor_count = desc->postprocessor_count;

    return AMARK_OK;
}

/*
 * 検証の手順 4: 拡張ごとのレジストリを生成し、ノード種別を宣言順に登録する。node-tree が返す
 * INVALID_ARGUMENT（記述子の矛盾）・ALREADY_EXISTS（拡張内または標準種別との名前の重複）・NO_MEMORY を
 * そのまま返す（レジストリは呼び出し側が amark_extension_free で破棄する）
 */
static amark_error_t amark_extension_register_kinds(amark_extension_t *ext, const amark_extension_desc_t *desc)
{
    size_t i;
    amark_error_t err;

    if (desc->node_kind_count == 0)
    {
        return AMARK_OK;
    }

    if (desc->node_kind_count > (SIZE_MAX / sizeof(*ext->kinds)))
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    ext->kinds = (const amark_node_kind_t **)amark_malloc(desc->node_kind_count * sizeof(*ext->kinds));
    if (ext->kinds == NULL)
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    err = amark_node_registry_create(&ext->registry);
    if (err)
    {
        return err;
    }

    for (i = 0; i < desc->node_kind_count; i++)
    {
        err = amark_node_registry_add(ext->registry, &desc->node_kinds[i], &ext->kinds[i]);
        if (err)
        {
            return err;
        }
    }

    ext->kind_count = desc->node_kind_count;

    return AMARK_OK;
}

amark_error_t amark_extension_create(const amark_extension_desc_t *desc, amark_extension_t **ext)
{
    amark_extension_t *created;
    amark_error_t err;

    if ((desc == NULL) || (ext == NULL) || !amark_extension_arrays_are_valid(desc))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    if (!amark_extension_parts_are_valid(desc))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    created = (amark_extension_t *)amark_calloc(1, sizeof(*created));
    if (created == NULL)
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    created->name = amark_slice_dup(desc->name);
    if (created->name == NULL)
    {
        amark_extension_free(created);
        return AMARK_ERROR_NO_MEMORY;
    }

    created->name_len = desc->name.len;

    err = amark_extension_copy_parts(created, desc);
    if (!err)
    {
        err = amark_extension_register_kinds(created, desc);
    }

    if (err)
    {
        amark_extension_free(created);
        return err;
    }

    created->state_create = desc->state_create;
    created->state_destroy = desc->state_destroy;
    created->user_data = desc->user_data;
    created->owner = NULL;
    *ext = created;

    return AMARK_OK;
}

void amark_extension_destroy(amark_extension_t *ext)
{
    size_t i;

    if ((ext == NULL) || (ext->owner != NULL))
    {
        return;
    }

    for (i = 0; i < ext->attachment_count; i++)
    {
        amark_extension_attachment_t *attachment = &ext->attachments[i];

        if (attachment->destroy != NULL)
        {
            attachment->destroy(attachment->data, attachment->user_data);
        }
    }

    amark_extension_free(ext);
}

amark_slice_t amark_extension_get_name(const amark_extension_t *ext)
{
    if (ext == NULL)
    {
        return amark_slice_make(NULL, 0);
    }

    return amark_slice_make(ext->name, ext->name_len);
}

size_t amark_extension_get_kind_count(const amark_extension_t *ext)
{
    if (ext == NULL)
    {
        return 0;
    }

    return ext->kind_count;
}

const amark_node_kind_t *amark_extension_get_kind_at(const amark_extension_t *ext, size_t index)
{
    if ((ext == NULL) || (index >= ext->kind_count))
    {
        return NULL;
    }

    return ext->kinds[index];
}

const amark_node_kind_t *amark_extension_find_kind(const amark_extension_t *ext, amark_slice_t name)
{
    size_t i;

    /* data のない空でないスライスはどの名前とも一致しない（memcmp に NULL を渡さない） */
    if ((ext == NULL) || ((name.len > 0) && (name.data == NULL)))
    {
        return NULL;
    }

    for (i = 0; i < ext->kind_count; i++)
    {
        if (amark_slice_equal(amark_node_kind_get_name(ext->kinds[i]), name))
        {
            return ext->kinds[i];
        }
    }

    return NULL;
}

/* 鍵 key の attachment の添字。なければ attachment_count */
static size_t amark_extension_find_attachment(const amark_extension_t *ext, const void *key)
{
    size_t i;

    for (i = 0; i < ext->attachment_count; i++)
    {
        if (ext->attachments[i].key == key)
        {
            return i;
        }
    }

    return ext->attachment_count;
}

/* attachment の配列に 1
 * 件を加える空きを用意する。空きがなければ容量を倍に伸長する（初回は確保）。失敗時は配列を変えない */
static amark_error_t amark_extension_reserve_attachment(amark_extension_t *ext)
{
    amark_extension_attachment_t *items;
    size_t cap;

    if (ext->attachment_count < ext->attachment_cap)
    {
        return AMARK_OK;
    }

    if (ext->attachment_cap == 0)
    {
        cap = AMARK_EXTENSION_ATTACHMENT_INITIAL_CAPACITY;
    }
    else
    {
        if (ext->attachment_cap > ((SIZE_MAX / sizeof(*items)) / 2))
        {
            return AMARK_ERROR_NO_MEMORY;
        }

        cap = ext->attachment_cap * 2;
    }

    items = (amark_extension_attachment_t *)amark_realloc(ext->attachments, cap * sizeof(*items));
    if (items == NULL)
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    ext->attachments = items;
    ext->attachment_cap = cap;

    return AMARK_OK;
}

amark_error_t amark_extension_set_attachment(amark_extension_t *ext, const void *key, void *data,
                                             amark_extension_attachment_destroy_fn_t destroy, void *user_data)
{
    amark_extension_attachment_t old;
    size_t index;
    amark_error_t err;

    if ((ext == NULL) || (key == NULL))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    index = amark_extension_find_attachment(ext, key);
    if (index == ext->attachment_count)
    {
        /* 新しい鍵。data == NULL（無い鍵の削除）は何もしない */
        if (data == NULL)
        {
            return AMARK_OK;
        }

        err = amark_extension_reserve_attachment(ext);
        if (err)
        {
            return err;
        }

        ext->attachments[index].key = key;
        ext->attachments[index].data = data;
        ext->attachments[index].destroy = destroy;
        ext->attachments[index].user_data = user_data;
        ext->attachment_count++;

        return AMARK_OK;
    }

    old = ext->attachments[index];
    if (old.data == data)
    {
        return AMARK_OK;
    }

    /* 表を更新してから旧データの後片付けを呼ぶ（後片付けの中から拡張を読んでも新しい状態が見える） */
    if (data == NULL)
    {
        memmove(&ext->attachments[index], &ext->attachments[index + 1],
                (ext->attachment_count - index - 1) * sizeof(*ext->attachments));
        ext->attachment_count--;
    }
    else
    {
        /* 置換は設定順の位置を保つ */
        ext->attachments[index].data = data;
        ext->attachments[index].destroy = destroy;
        ext->attachments[index].user_data = user_data;
    }

    if (old.destroy != NULL)
    {
        old.destroy(old.data, old.user_data);
    }

    return AMARK_OK;
}

void *amark_extension_get_attachment(const amark_extension_t *ext, const void *key)
{
    size_t index;

    if ((ext == NULL) || (key == NULL))
    {
        return NULL;
    }

    index = amark_extension_find_attachment(ext, key);
    if (index == ext->attachment_count)
    {
        return NULL;
    }

    return ext->attachments[index].data;
}
