/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 規則: タスクリスト項目（GFM 0.29-gfm の 5.3 Task list items (extension)）。拡張名は
 * AMARK_SYNTAX_TASK_LIST_ITEM_NAME。記述子は本ソースの静的な定数であり、user_data と解析状態を持たない。
 *
 * ノード種別 task_list_marker（INLINE、葉。名前は AMARK_SYNTAX_TASK_LIST_MARKER_KIND_NAME）を定義する。
 * チェック状態はノードの付随データに確保なしで符号化する（NULL が未チェック、静的な番兵へのポインタが
 * チェック済み。destroy_data は NULL）。
 *
 * インライン構文（トリガー `[`、優先順位 5。同じトリガーの link（10）より先に呼ばれる）は、次をすべて満たす
 * ときだけ処理する（要件 4.1〜4.4）:
 * - 現在の位置がインライン対象の内容の先頭である（内容の先頭の空白はエンジンが除いているので、仕様の
 *   「省略可能なスペース」は 0 個である）
 * - インライン対象が標準の PARAGRAPH で、その親が標準の ITEM で、段落に前の兄弟がない（項目の最初の
 *   ブロック）。リストの種類と深さは見ない。引用の中のリストの項目も対象である（仕様の解釈の記録: 引用の
 *   中のリストのタスク）
 * - 内容が `[`、空白文字 1 個または `x` / `X`、`]`、1 個以上の空白文字、空白以外の文字の順に並ぶ（仕様の
 *   解釈の記録: タスクのマーカーの後。マーカーだけの項目と、マーカーの直後に空白がない項目はタスクではない）
 * 処理すると、マーカーのノードを置き、マーカーとその後の連続する空白文字を読み進める。満たさなければ処理せず、
 * `[` は link が処理する。空白文字は GFM 仕様の whitespace character（スペース、タブ、LF、VT、FF、CR）。
 * リスト項目は list の規則が作るので、方言に list がなければ何も認識しない。
 *
 * アクセサ（amark/syntax_node.h、要件 4.5）は種別を名前で照合する。
 */
#include <amark/error.h>
#include <amark/extension.h>
#include <amark/inline_syntax.h>
#include <amark/node.h>
#include <amark/node_kind.h>
#include <amark/slice.h>
#include <amark/syntax.h>
#include <amark/syntax_node.h>

#include <stdbool.h>
#include <stddef.h>

/* マーカー（`[`、1 文字、`]`）のバイト数 */
#define TASK_MARKER_LEN 3u

static const amark_slice_t task_marker_kind_name = {AMARK_SYNTAX_TASK_LIST_MARKER_KIND_NAME,
                                                    sizeof(AMARK_SYNTAX_TASK_LIST_MARKER_KIND_NAME) - 1};

static const amark_node_kind_desc_t task_node_kinds[] = {{
    {AMARK_SYNTAX_TASK_LIST_MARKER_KIND_NAME, sizeof(AMARK_SYNTAX_TASK_LIST_MARKER_KIND_NAME) - 1}, /* name */
    AMARK_NODE_CATEGORY_INLINE,                                                                     /* category */
    AMARK_NODE_CONTENT_NONE,                                                                        /* content */
    false, /* requires_explicit_parent */
    NULL,  /* can_contain */
    NULL,  /* destroy_data（チェック状態は静的な番兵なので解放しない） */
    NULL   /* user_data */
}};

/* ---- チェック状態の符号化 ---- */

/* チェック済みの番兵。書き換えず、アドレスだけを付随データとして使う */
static const char task_checked_sentinel = 'x';

/* チェック状態を付随データに符号化する（未チェックは NULL） */
static void *task_checked_encode(bool checked)
{
    return checked ? (void *)&task_checked_sentinel : NULL;
}

/* node の種別の名前が task_list_marker か（node が NULL なら偽） */
static bool task_node_is_marker(const amark_node_t *node)
{
    const amark_node_kind_t *kind = (node != NULL) ? amark_node_get_kind(node) : NULL;

    return (kind != NULL) && amark_slice_equal(amark_node_kind_get_name(kind), task_marker_kind_name);
}

/* ---- インライン構文 ---- */

/* GFM 仕様の whitespace character（スペース、タブ、LF、VT、FF、CR）なら真 */
static bool task_is_space(char c)
{
    return (c == ' ') || (c == '\t') || (c == '\n') || (c == '\v') || (c == '\f') || (c == '\r');
}

/* block が標準の ITEM の最初の子である標準の PARAGRAPH か */
static bool task_block_is_first_item_paragraph(const amark_node_t *block)
{
    return (amark_node_get_type(block) == AMARK_NODE_PARAGRAPH) &&
           (amark_node_get_type(amark_node_get_parent(block)) == AMARK_NODE_ITEM) &&
           (amark_node_get_previous(block) == NULL);
}

/*
 * 内容の先頭が項目の最初の段落のマーカーで、その後に空白文字と内容が続くなら、マーカーのノードを置いて
 * マーカーと後続の空白文字を読み進める。それ以外は処理しない
 */
static amark_error_t task_parse(amark_inline_context_t *ctx, void *user_data, bool *handled)
{
    amark_slice_t content = amark_inline_context_get_content(ctx);
    size_t end = TASK_MARKER_LEN;
    char state;
    amark_node_t *marker = NULL;
    amark_error_t err;

    (void)user_data;

    *handled = false;

    if ((amark_inline_context_get_offset(ctx) != 0) || (content.len <= TASK_MARKER_LEN) || (content.data[0] != '[') ||
        (content.data[2] != ']'))
    {
        return AMARK_OK;
    }

    state = content.data[1];
    if (!task_is_space(state) && (state != 'x') && (state != 'X'))
    {
        return AMARK_OK;
    }

    while ((end < content.len) && task_is_space(content.data[end]))
    {
        end++;
    }
    if ((end == TASK_MARKER_LEN) || (end == content.len) ||
        !task_block_is_first_item_paragraph(amark_inline_context_get_block(ctx)))
    {
        return AMARK_OK;
    }

    err = amark_node_create_with_kind(
        amark_extension_find_kind(amark_inline_context_get_extension(ctx), task_marker_kind_name), &marker);
    if (err != AMARK_OK)
    {
        return err;
    }
    err = amark_node_set_data(marker, task_checked_encode(!task_is_space(state)));
    if (err != AMARK_OK)
    {
        amark_node_destroy(marker);
        return err;
    }

    /* 所有は成否にかかわらずエンジンに移る */
    err = amark_inline_context_append_node(ctx, marker);
    if (err != AMARK_OK)
    {
        return err;
    }

    amark_inline_context_advance(ctx, end);
    *handled = true;

    return AMARK_OK;
}

static const amark_inline_syntax_t task_syntax = {
    {AMARK_SYNTAX_TASK_LIST_ITEM_NAME, sizeof(AMARK_SYNTAX_TASK_LIST_ITEM_NAME) - 1}, /* name */
    5,                                                                                /* priority */
    "[",                                                                              /* triggers */
    task_parse,                                                                       /* parse */
    NULL                                                                              /* user_data */
};

static const amark_inline_syntax_t *const task_inline_syntaxes[] = {&task_syntax};

/* ---- 拡張 ---- */

static const amark_extension_desc_t task_desc = {
    {AMARK_SYNTAX_TASK_LIST_ITEM_NAME, sizeof(AMARK_SYNTAX_TASK_LIST_ITEM_NAME) - 1}, /* name */
    task_node_kinds,                                                                  /* node_kinds */
    sizeof(task_node_kinds) / sizeof(task_node_kinds[0]),                             /* node_kind_count */
    NULL,                                                                             /* block_syntaxes */
    0,                                                                                /* block_syntax_count */
    task_inline_syntaxes,                                                             /* inline_syntaxes */
    sizeof(task_inline_syntaxes) / sizeof(task_inline_syntaxes[0]),                   /* inline_syntax_count */
    NULL,                                                                             /* paragraph_processors */
    0,                                                                                /* paragraph_processor_count */
    NULL,                                                                             /* postprocessors */
    0,                                                                                /* postprocessor_count */
    NULL,                                                                             /* state_create */
    NULL,                                                                             /* state_destroy */
    NULL                                                                              /* user_data */
};

amark_error_t amark_syntax_task_list_item_create(amark_extension_t **ext)
{
    if (ext == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    return amark_extension_create(&task_desc, ext);
}

/* ---- アクセサ ---- */

bool amark_syntax_task_list_marker_is_checked(const amark_node_t *marker)
{
    return task_node_is_marker(marker) && (amark_node_get_data(marker) == (void *)&task_checked_sentinel);
}

amark_error_t amark_syntax_task_list_marker_set_checked(amark_node_t *marker, bool checked)
{
    if (!task_node_is_marker(marker))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    return amark_node_set_data(marker, task_checked_encode(checked));
}

/* item が標準の ITEM で最初の子が PARAGRAPH なら、その段落。それ以外は NULL */
static amark_node_t *task_item_paragraph(const amark_node_t *item)
{
    amark_node_t *paragraph;

    if (amark_node_get_type(item) != AMARK_NODE_ITEM)
    {
        return NULL;
    }

    paragraph = amark_node_get_first_child(item);

    return (amark_node_get_type(paragraph) == AMARK_NODE_PARAGRAPH) ? paragraph : NULL;
}

/* item の最初の段落の最初の子のマーカー。なければ NULL */
static amark_node_t *task_item_marker(const amark_node_t *item)
{
    amark_node_t *first = amark_node_get_first_child(task_item_paragraph(item));

    return task_node_is_marker(first) ? first : NULL;
}

amark_syntax_task_state_t amark_syntax_task_list_item_get_state(const amark_node_t *item)
{
    amark_node_t *marker = task_item_marker(item);

    if (marker == NULL)
    {
        return AMARK_SYNTAX_TASK_NONE;
    }

    return amark_syntax_task_list_marker_is_checked(marker) ? AMARK_SYNTAX_TASK_CHECKED : AMARK_SYNTAX_TASK_UNCHECKED;
}

amark_error_t amark_syntax_task_list_item_set_state(amark_node_t *item, const amark_node_kind_t *marker_kind,
                                                    amark_syntax_task_state_t state)
{
    amark_node_t *paragraph = task_item_paragraph(item);
    amark_node_t *marker;
    amark_error_t err;

    if ((paragraph == NULL) || ((unsigned int)state > (unsigned int)AMARK_SYNTAX_TASK_CHECKED))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    marker = task_item_marker(item);
    if (state == AMARK_SYNTAX_TASK_NONE)
    {
        if (marker != NULL)
        {
            amark_node_unlink(marker);
            amark_node_destroy(marker);
        }
        return AMARK_OK;
    }

    if (marker != NULL)
    {
        return amark_syntax_task_list_marker_set_checked(marker, state == AMARK_SYNTAX_TASK_CHECKED);
    }

    if ((marker_kind == NULL) || !amark_slice_equal(amark_node_kind_get_name(marker_kind), task_marker_kind_name))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    err = amark_node_create_with_kind(marker_kind, &marker);
    if (err != AMARK_OK)
    {
        return err;
    }
    err = amark_node_set_data(marker, task_checked_encode(state == AMARK_SYNTAX_TASK_CHECKED));
    if (err == AMARK_OK)
    {
        err = amark_node_prepend_child(paragraph, marker);
    }
    if (err != AMARK_OK)
    {
        amark_node_destroy(marker);
    }

    return err;
}
