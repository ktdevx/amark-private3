/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 方言: 拡張の所有、名前の衝突検査（拡張名・部品名・ノード種別名の 3 つの名前空間）、優先順位の上書き、
 * 凍結と呼び出し表の構築。
 *
 * 呼び出し表は凍結時に 1 回だけ作る。各分類の要素に「実効優先順位」と「分類内の通し番号（方言への追加順、
 * 同じ拡張内は配列の順）」を持たせ、この組で並べる。組は分類内で一意なので、並べ替えの結果は安定ソートと
 * 同じになる。インライン構文は、トリガー文字ごとの個数を数えて 1 つの配列に文字順に区切って置き、各区切りを
 * 同じ組で並べる。
 *
 * 変更系の関数は、引数の形（INVALID_ARGUMENT）→ 状態（INVALID_STATE）→ 名前（ALREADY_EXISTS・見つからない
 * 名前）→ 確保（NO_MEMORY）の順に判定し、失敗時は方言を変えない。
 */
#include "parser/parser_internal.h"

#include <amark/memory.h>

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* 拡張の配列と優先順位の上書きの表を最初に確保するときの容量 */
#define AMARK_DIALECT_INITIAL_CAPACITY 4

/* data のない空でないスライス（どの名前とも一致させない。memcmp に NULL を渡さない）なら true */
static bool amark_dialect_slice_is_broken(amark_slice_t name)
{
    return (name.len > 0) && (name.data == NULL);
}

/*
 * 要素の大きさ elem_size の配列 *items（容量 *cap、個数 count）に 1 件を加える空きを用意する。空きが
 * なければ容量を倍に伸長する（初回は初期容量で確保）。失敗時は配列を変えず AMARK_ERROR_NO_MEMORY
 */
static amark_error_t amark_dialect_reserve(void **items, size_t *cap, size_t count, size_t elem_size)
{
    void *grown;
    size_t new_cap;

    if (count < *cap)
    {
        return AMARK_OK;
    }

    if (*cap == 0)
    {
        new_cap = AMARK_DIALECT_INITIAL_CAPACITY;
    }
    else
    {
        if (*cap > ((SIZE_MAX / elem_size) / 2))
        {
            return AMARK_ERROR_NO_MEMORY;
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

/* 拡張の部品（構文・処理器・後処理）の総数 */
static size_t amark_dialect_part_count(const amark_extension_t *ext)
{
    return ext->block_syntax_count + ext->inline_syntax_count + ext->paragraph_processor_count +
           ext->postprocessor_count;
}

/* 分類をまたいだ通し番号 index の部品名（ブロック構文、インライン構文、処理器、後処理の順） */
static amark_slice_t amark_dialect_part_name(const amark_extension_t *ext, size_t index)
{
    if (index < ext->block_syntax_count)
    {
        return ext->block_syntaxes[index]->name;
    }

    index -= ext->block_syntax_count;
    if (index < ext->inline_syntax_count)
    {
        return ext->inline_syntaxes[index]->name;
    }

    index -= ext->inline_syntax_count;
    if (index < ext->paragraph_processor_count)
    {
        return ext->paragraph_processors[index]->name;
    }

    index -= ext->paragraph_processor_count;

    return ext->postprocessors[index]->name;
}

/* 拡張 ext が部品名 name の部品を持てば true */
static bool amark_dialect_extension_has_part(const amark_extension_t *ext, amark_slice_t name)
{
    size_t total = amark_dialect_part_count(ext);
    size_t i;

    for (i = 0; i < total; i++)
    {
        if (amark_slice_equal(amark_dialect_part_name(ext, i), name))
        {
            return true;
        }
    }

    return false;
}

/* 方言内のいずれかの拡張が部品名 name の部品を持てば true */
static bool amark_dialect_has_part(const amark_dialect_t *dialect, amark_slice_t name)
{
    size_t i;

    for (i = 0; i < dialect->extension_count; i++)
    {
        if (amark_dialect_extension_has_part(dialect->extensions[i], name))
        {
            return true;
        }
    }

    return false;
}

/* 拡張名 name の拡張の添字。なければ extension_count */
static size_t amark_dialect_index_of(const amark_dialect_t *dialect, amark_slice_t name)
{
    size_t i;

    for (i = 0; i < dialect->extension_count; i++)
    {
        const amark_extension_t *ext = dialect->extensions[i];

        if (amark_slice_equal(amark_slice_make(ext->name, ext->name_len), name))
        {
            return i;
        }
    }

    return dialect->extension_count;
}

/* 追加される拡張 ext の拡張名・部品名・ノード種別名のいずれかが方言内の同じ名前空間の名前と一致すれば true */
static bool amark_dialect_collides(const amark_dialect_t *dialect, const amark_extension_t *ext)
{
    size_t total = amark_dialect_part_count(ext);
    size_t i;
    size_t j;

    if (amark_dialect_index_of(dialect, amark_slice_make(ext->name, ext->name_len)) != dialect->extension_count)
    {
        return true;
    }

    for (i = 0; i < total; i++)
    {
        if (amark_dialect_has_part(dialect, amark_dialect_part_name(ext, i)))
        {
            return true;
        }
    }

    for (i = 0; i < ext->kind_count; i++)
    {
        amark_slice_t kind_name = amark_node_kind_get_name(ext->kinds[i]);

        for (j = 0; j < dialect->extension_count; j++)
        {
            if (amark_extension_find_kind(dialect->extensions[j], kind_name) != NULL)
            {
                return true;
            }
        }
    }

    return false;
}

/* 部品名 name の優先順位の上書きの添字。なければ priority_count */
static size_t amark_dialect_find_priority(const amark_dialect_t *dialect, amark_slice_t name)
{
    size_t i;

    for (i = 0; i < dialect->priority_count; i++)
    {
        const amark_dialect_priority_t *entry = &dialect->priorities[i];

        if (amark_slice_equal(amark_slice_make(entry->name, entry->name_len), name))
        {
            return i;
        }
    }

    return dialect->priority_count;
}

/* 部品名 name・記述子の優先順位 declared の部品の実効優先順位 */
static int amark_dialect_effective_priority(const amark_dialect_t *dialect, amark_slice_t name, int declared)
{
    size_t index = amark_dialect_find_priority(dialect, name);

    if (index == dialect->priority_count)
    {
        return declared;
    }

    return dialect->priorities[index].priority;
}

/* 呼び出し表の要素の順序: x が y より先に試すべきなら
 * true（実効優先順位の昇順、同じ値なら分類内の通し番号の昇順。組は一意） */
static bool amark_dialect_entry_precedes(const amark_dialect_entry_t *x, const amark_dialect_entry_t *y)
{
    if (x->priority != y->priority)
    {
        return (x->priority < y->priority);
    }

    return (x->order < y->order);
}

/*
 * 呼び出し表の配列 entries（count 個）を試行順に並べる。標準ライブラリの並べ替えは内部で基盤の
 * アロケータを経ない確保をしうるため使わず、追加の確保をしない挿入ソートで並べる。計算量は方言の部品数 k に
 * 対して O(k²) で、入力の長さには依存しない（凍結時に 1 回だけ行う）
 */
static void amark_dialect_sort_entries(amark_dialect_entry_t *entries, size_t count)
{
    size_t i;

    for (i = 1; i < count; i++)
    {
        amark_dialect_entry_t item = entries[i];
        size_t j = i;

        while ((j > 0) && amark_dialect_entry_precedes(&item, &entries[j - 1]))
        {
            entries[j] = entries[j - 1];
            j--;
        }

        entries[j] = item;
    }
}

/* count 個の要素の呼び出し表を確保して *entries に書く。count が 0 なら確保せず NULL を書く */
static amark_error_t amark_dialect_alloc_entries(size_t count, amark_dialect_entry_t **entries)
{
    *entries = NULL;
    if (count == 0)
    {
        return AMARK_OK;
    }

    if (count > (SIZE_MAX / sizeof(**entries)))
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    *entries = (amark_dialect_entry_t *)amark_malloc(count * sizeof(**entries));
    if (*entries == NULL)
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    return AMARK_OK;
}

/* トリガー文字の並び triggers の pos バイト目が、それより前に現れていなければ true（構文ごとに 1 文字 1 回） */
static bool amark_dialect_trigger_is_first(const char *triggers, size_t pos)
{
    return memchr(triggers, (unsigned char)triggers[pos], pos) == NULL;
}

/* 開始判定の配列を作る（start を持つブロック構文だけ） */
static amark_error_t amark_dialect_build_block_starts(const amark_dialect_t *dialect, amark_dialect_entry_t **entries,
                                                      size_t *count)
{
    size_t total = 0;
    size_t n = 0;
    size_t order = 0;
    size_t i;
    size_t j;
    amark_error_t err;

    for (i = 0; i < dialect->extension_count; i++)
    {
        const amark_extension_t *ext = dialect->extensions[i];

        for (j = 0; j < ext->block_syntax_count; j++)
        {
            if (ext->block_syntaxes[j]->start != NULL)
            {
                total++;
            }
        }
    }

    err = amark_dialect_alloc_entries(total, entries);
    if (err)
    {
        return err;
    }

    for (i = 0; i < dialect->extension_count; i++)
    {
        const amark_extension_t *ext = dialect->extensions[i];

        for (j = 0; j < ext->block_syntax_count; j++)
        {
            const amark_block_syntax_t *syntax = ext->block_syntaxes[j];

            if (syntax->start == NULL)
            {
                continue;
            }

            (*entries)[n].part.block = syntax;
            (*entries)[n].extension_index = i;
            (*entries)[n].priority = amark_dialect_effective_priority(dialect, syntax->name, syntax->priority);
            (*entries)[n].order = order++;
            n++;
        }
    }

    amark_dialect_sort_entries(*entries, n);
    *count = n;

    return AMARK_OK;
}

/*
 * トリガー文字ごとのインライン構文の一覧を作る。offsets[c] から offsets[c + 1] の手前までがバイト値 c の
 * 一覧になるように、文字ごとの個数を数えて区切りを決め、各構文をそのトリガー文字の区切りへ置いてから
 * 区切りごとに並べる
 */
static amark_error_t amark_dialect_build_inline(const amark_dialect_t *dialect, amark_dialect_entry_t **entries,
                                                size_t *count, size_t offsets[AMARK_DIALECT_TRIGGER_COUNT + 1])
{
    size_t cursor[AMARK_DIALECT_TRIGGER_COUNT];
    size_t order = 0;
    size_t i;
    size_t j;
    size_t k;
    size_t c;
    amark_error_t err;

    memset(offsets, 0, (AMARK_DIALECT_TRIGGER_COUNT + 1) * sizeof(*offsets));

    /* 文字ごとの個数を offsets[c + 1] に数える */
    for (i = 0; i < dialect->extension_count; i++)
    {
        const amark_extension_t *ext = dialect->extensions[i];

        for (j = 0; j < ext->inline_syntax_count; j++)
        {
            const char *triggers = ext->inline_syntaxes[j]->triggers;

            for (k = 0; triggers[k] != '\0'; k++)
            {
                if (amark_dialect_trigger_is_first(triggers, k))
                {
                    offsets[(unsigned char)triggers[k] + 1]++;
                }
            }
        }
    }

    for (c = 0; c < AMARK_DIALECT_TRIGGER_COUNT; c++)
    {
        offsets[c + 1] += offsets[c];
        cursor[c] = offsets[c];
    }

    err = amark_dialect_alloc_entries(offsets[AMARK_DIALECT_TRIGGER_COUNT], entries);
    if (err)
    {
        return err;
    }

    for (i = 0; i < dialect->extension_count; i++)
    {
        const amark_extension_t *ext = dialect->extensions[i];

        for (j = 0; j < ext->inline_syntax_count; j++)
        {
            const amark_inline_syntax_t *syntax = ext->inline_syntaxes[j];
            int priority = amark_dialect_effective_priority(dialect, syntax->name, syntax->priority);

            for (k = 0; syntax->triggers[k] != '\0'; k++)
            {
                amark_dialect_entry_t *entry;

                if (!amark_dialect_trigger_is_first(syntax->triggers, k))
                {
                    continue;
                }

                entry = &(*entries)[cursor[(unsigned char)syntax->triggers[k]]++];
                entry->part.inline_syntax = syntax;
                entry->extension_index = i;
                entry->priority = priority;
                entry->order = order;
            }

            order++;
        }
    }

    for (c = 0; c < AMARK_DIALECT_TRIGGER_COUNT; c++)
    {
        if (*entries != NULL)
        {
            amark_dialect_sort_entries(*entries + offsets[c], offsets[c + 1] - offsets[c]);
        }
    }

    *count = offsets[AMARK_DIALECT_TRIGGER_COUNT];

    return AMARK_OK;
}

/* 段落の内容の処理器の配列を作る */
static amark_error_t amark_dialect_build_processors(const amark_dialect_t *dialect, amark_dialect_entry_t **entries,
                                                    size_t *count)
{
    size_t total = 0;
    size_t n = 0;
    size_t i;
    size_t j;
    amark_error_t err;

    for (i = 0; i < dialect->extension_count; i++)
    {
        total += dialect->extensions[i]->paragraph_processor_count;
    }

    err = amark_dialect_alloc_entries(total, entries);
    if (err)
    {
        return err;
    }

    for (i = 0; i < dialect->extension_count; i++)
    {
        const amark_extension_t *ext = dialect->extensions[i];

        for (j = 0; j < ext->paragraph_processor_count; j++)
        {
            const amark_paragraph_processor_t *processor = ext->paragraph_processors[j];

            (*entries)[n].part.processor = processor;
            (*entries)[n].extension_index = i;
            (*entries)[n].priority = amark_dialect_effective_priority(dialect, processor->name, processor->priority);
            (*entries)[n].order = n;
            n++;
        }
    }

    amark_dialect_sort_entries(*entries, n);
    *count = n;

    return AMARK_OK;
}

/* 後処理の配列を作る */
static amark_error_t amark_dialect_build_postprocessors(const amark_dialect_t *dialect, amark_dialect_entry_t **entries,
                                                        size_t *count)
{
    size_t total = 0;
    size_t n = 0;
    size_t i;
    size_t j;
    amark_error_t err;

    for (i = 0; i < dialect->extension_count; i++)
    {
        total += dialect->extensions[i]->postprocessor_count;
    }

    err = amark_dialect_alloc_entries(total, entries);
    if (err)
    {
        return err;
    }

    for (i = 0; i < dialect->extension_count; i++)
    {
        const amark_extension_t *ext = dialect->extensions[i];

        for (j = 0; j < ext->postprocessor_count; j++)
        {
            const amark_postprocessor_t *postprocessor = ext->postprocessors[j];

            (*entries)[n].part.postprocessor = postprocessor;
            (*entries)[n].extension_index = i;
            (*entries)[n].priority =
                amark_dialect_effective_priority(dialect, postprocessor->name, postprocessor->priority);
            (*entries)[n].order = n;
            n++;
        }
    }

    amark_dialect_sort_entries(*entries, n);
    *count = n;

    return AMARK_OK;
}

amark_error_t amark_dialect_create(amark_dialect_t **dialect)
{
    amark_dialect_t *created;

    if (dialect == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    created = (amark_dialect_t *)amark_calloc(1, sizeof(*created));
    if (created == NULL)
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    *dialect = created;

    return AMARK_OK;
}

void amark_dialect_destroy(amark_dialect_t *dialect)
{
    size_t i;

    if (dialect == NULL)
    {
        return;
    }

    for (i = 0; i < dialect->extension_count; i++)
    {
        amark_extension_t *ext = dialect->extensions[i];

        ext->owner = NULL;
        amark_extension_destroy(ext);
    }

    for (i = 0; i < dialect->priority_count; i++)
    {
        amark_free(dialect->priorities[i].name);
    }

    amark_free(dialect->postprocessors);
    amark_free(dialect->paragraph_processors);
    amark_free(dialect->inline_entries);
    amark_free(dialect->block_starts);
    amark_free(dialect->priorities);
    amark_free((void *)dialect->extensions);
    amark_free(dialect);
}

amark_error_t amark_dialect_add_extension(amark_dialect_t *dialect, amark_extension_t *ext)
{
    void *items;
    amark_error_t err;

    if ((dialect == NULL) || (ext == NULL))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    if (dialect->frozen || (ext->owner != NULL))
    {
        return AMARK_ERROR_INVALID_STATE;
    }

    if (amark_dialect_collides(dialect, ext))
    {
        return AMARK_ERROR_ALREADY_EXISTS;
    }

    items = (void *)dialect->extensions;
    err =
        amark_dialect_reserve(&items, &dialect->extension_cap, dialect->extension_count, sizeof(*dialect->extensions));
    dialect->extensions = (amark_extension_t **)items;
    if (err)
    {
        return err;
    }

    dialect->extensions[dialect->extension_count] = ext;
    dialect->extension_count++;
    ext->owner = dialect;

    return AMARK_OK;
}

amark_error_t amark_dialect_remove_extension(amark_dialect_t *dialect, amark_slice_t name)
{
    amark_extension_t *ext;
    size_t index;

    if ((dialect == NULL) || amark_dialect_slice_is_broken(name))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    if (dialect->frozen)
    {
        return AMARK_ERROR_INVALID_STATE;
    }

    index = amark_dialect_index_of(dialect, name);
    if (index == dialect->extension_count)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    /* 配列から除いてから破棄する（追加順を保って詰める） */
    ext = dialect->extensions[index];
    memmove((void *)&dialect->extensions[index], (const void *)&dialect->extensions[index + 1],
            (dialect->extension_count - index - 1) * sizeof(*dialect->extensions));
    dialect->extension_count--;

    ext->owner = NULL;
    amark_extension_destroy(ext);

    return AMARK_OK;
}

amark_extension_t *amark_dialect_find_extension(const amark_dialect_t *dialect, amark_slice_t name)
{
    size_t index;

    if ((dialect == NULL) || amark_dialect_slice_is_broken(name))
    {
        return NULL;
    }

    index = amark_dialect_index_of(dialect, name);
    if (index == dialect->extension_count)
    {
        return NULL;
    }

    return dialect->extensions[index];
}

size_t amark_dialect_get_extension_count(const amark_dialect_t *dialect)
{
    if (dialect == NULL)
    {
        return 0;
    }

    return dialect->extension_count;
}

amark_extension_t *amark_dialect_get_extension_at(const amark_dialect_t *dialect, size_t index)
{
    if ((dialect == NULL) || (index >= dialect->extension_count))
    {
        return NULL;
    }

    return dialect->extensions[index];
}

const amark_node_kind_t *amark_dialect_find_kind(const amark_dialect_t *dialect, amark_slice_t name)
{
    int type;
    size_t i;

    if ((dialect == NULL) || amark_dialect_slice_is_broken(name))
    {
        return NULL;
    }

    for (type = (int)AMARK_NODE_DOCUMENT; type <= (int)AMARK_NODE_IMAGE; type++)
    {
        const amark_node_kind_t *standard = amark_node_kind_get_standard((amark_node_type_t)type);

        if (amark_slice_equal(amark_node_kind_get_name(standard), name))
        {
            return standard;
        }
    }

    for (i = 0; i < dialect->extension_count; i++)
    {
        const amark_node_kind_t *kind = amark_extension_find_kind(dialect->extensions[i], name);

        if (kind != NULL)
        {
            return kind;
        }
    }

    return NULL;
}

amark_error_t amark_dialect_set_priority(amark_dialect_t *dialect, amark_slice_t name, int priority)
{
    amark_dialect_priority_t *entry;
    void *items;
    char *copy;
    size_t index;
    amark_error_t err;

    if ((dialect == NULL) || amark_dialect_slice_is_broken(name))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    if (dialect->frozen)
    {
        return AMARK_ERROR_INVALID_STATE;
    }

    if (!amark_dialect_has_part(dialect, name))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    index = amark_dialect_find_priority(dialect, name);
    if (index < dialect->priority_count)
    {
        dialect->priorities[index].priority = priority;
        return AMARK_OK;
    }

    /* 新しい名前: 名前を複製してから表の空きを用意する（失敗時は複製を解放し、表を変えない） */
    copy = amark_slice_dup(name);
    if (copy == NULL)
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    items = dialect->priorities;
    err = amark_dialect_reserve(&items, &dialect->priority_cap, dialect->priority_count, sizeof(*dialect->priorities));
    dialect->priorities = (amark_dialect_priority_t *)items;
    if (err)
    {
        amark_free(copy);
        return err;
    }

    entry = &dialect->priorities[dialect->priority_count];
    entry->name = copy;
    entry->name_len = name.len;
    entry->priority = priority;
    dialect->priority_count++;

    return AMARK_OK;
}

amark_error_t amark_dialect_freeze(amark_dialect_t *dialect)
{
    amark_dialect_entry_t *block_starts = NULL;
    amark_dialect_entry_t *inline_entries = NULL;
    amark_dialect_entry_t *processors = NULL;
    amark_dialect_entry_t *postprocessors = NULL;
    size_t block_start_count = 0;
    size_t inline_entry_count = 0;
    size_t processor_count = 0;
    size_t postprocessor_count = 0;
    size_t offsets[AMARK_DIALECT_TRIGGER_COUNT + 1];
    amark_error_t err;

    if (dialect == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    if (dialect->frozen)
    {
        return AMARK_OK;
    }

    err = amark_dialect_build_block_starts(dialect, &block_starts, &block_start_count);
    if (!err)
    {
        err = amark_dialect_build_inline(dialect, &inline_entries, &inline_entry_count, offsets);
    }

    if (!err)
    {
        err = amark_dialect_build_processors(dialect, &processors, &processor_count);
    }

    if (!err)
    {
        err = amark_dialect_build_postprocessors(dialect, &postprocessors, &postprocessor_count);
    }

    if (err)
    {
        amark_free(postprocessors);
        amark_free(processors);
        amark_free(inline_entries);
        amark_free(block_starts);
        return err;
    }

    dialect->block_starts = block_starts;
    dialect->block_start_count = block_start_count;
    dialect->inline_entries = inline_entries;
    dialect->inline_entry_count = inline_entry_count;
    memcpy(dialect->inline_offsets, offsets, sizeof(offsets));
    dialect->paragraph_processors = processors;
    dialect->paragraph_processor_count = processor_count;
    dialect->postprocessors = postprocessors;
    dialect->postprocessor_count = postprocessor_count;
    dialect->frozen = true;

    return AMARK_OK;
}

bool amark_dialect_is_frozen(const amark_dialect_t *dialect)
{
    if (dialect == NULL)
    {
        return false;
    }

    return dialect->frozen;
}
