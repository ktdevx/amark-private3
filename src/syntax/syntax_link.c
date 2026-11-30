/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 規則: リンクと画像（CommonMark 0.31.2 の 6.3 Links、6.4 Images）。拡張名は AMARK_SYNTAX_LINK_NAME。
 * 記述子は本ソースの静的な定数であり、新しいノード種別を宣言せず、user_data を使わない。
 *
 * `[` はフラグ LINK_FLAG_LINK、`![` は LINK_FLAG_IMAGE のブラケットの開きとして parser-core のブラケット
 * スタックに積む。それ以外の `!` は処理しない（テキスト）。`]` では最も上の開きについて次の順に調べる:
 * 1. 開きがなければ処理しない（テキスト）
 * 2. 開きが無効（リンクの中の `[`）なら開きを除き、`]` をテキストにする
 * 3. インライン: 直後の `(`、空白（行末 1 つ可）、宛先（省略可）、空白、title（省略可）、空白、`)`
 * 4. 参照: 3 が不成立なら、直後の `[label]` で完全参照（空の `[]` なら省略の参照）、続かなければショートカット。
 *    省略とショートカットではリンクテキスト（開きの直後から `]` の直前まで）をラベルとし、ラベルとして
 *    妥当でなければ不成立。正規化したラベルで定義テーブルの名前空間 AMARK_SYNTAX_LINK_SPACE を引く
 *    （要件 7.7）。完全参照が不成立のときは `[label]` を消費しない（後で別のリンクになりうる）
 * 5. 展開量の上限（要件 9.4）: 参照で複製する url と title の長さの合計が、AMARK_SYNTAX_MIN_EXPANSION_LIMIT と
 *    それまでにこの規則が見たインライン対象の内容の合計の長さの大きい方を超えるなら、その参照を不成立とする
 * 6. 成立: 閉じの終わりまで進め、LINK または IMAGE（開きのフラグで決める）を url・title 付きで作って開きを
 *    閉じる（要件 7.3、7.4）。リンクならそれより前の `[` の開きを無効にする（要件 7.5。`![` は無効にしない）
 * 7. 不成立: 開きを除き、`]` をテキストにする（要件 7.6）
 * 宛先と title はエスケープと文字参照を一時バッファへ解決する（Implementation Note 2.2）。宛先の括弧の
 * 入れ子の上限（要件 9.5）とラベルの長さの上限は LinkScan が守る。
 *
 * 内容ごとの記憶: 拡張の解析状態に最後に見たインライン対象を持ち、amark_inline_context_get_block が
 * それと異なれば、展開量の上限の基準となる内容の合計の長さに今回の内容の長さを加える（Cross-Spec Change
 * Note C3）。
 */
#include "syntax/syntax_internal.h"

#include <amark/buffer.h>
#include <amark/error.h>
#include <amark/extension.h>
#include <amark/inline_syntax.h>
#include <amark/memory.h>
#include <amark/node.h>
#include <amark/node_kind.h>
#include <amark/parse_shared.h>
#include <amark/slice.h>
#include <amark/syntax.h>

#include <stdbool.h>
#include <stddef.h>

/* ブラケットの開きのフラグ */
#define LINK_FLAG_LINK 0x1u
#define LINK_FLAG_IMAGE 0x2u

/* 解析ごとの状態 */
typedef struct link_state
{
    const amark_node_t *block; /* 最後に見たインライン対象（NULL なら未設定） */
    size_t content_total;      /* これまでに見たインライン対象の内容の長さの合計 */
    size_t expansion;          /* 参照で複製した url と title の長さの合計 */
} link_state_t;

/* 成立したリンクの宛先と title */
typedef struct link_target
{
    amark_slice_t url;
    amark_slice_t title;
    size_t end; /* 閉じの直後の位置 */
} link_target_t;

/* インライン対象が変わっていれば、その内容の長さを合計に加える */
static void link_state_begin(link_state_t *state, const amark_node_t *block, size_t content_len)
{
    if (state->block == block)
    {
        return;
    }

    state->block = block;
    if (content_len > (((size_t)-1) - state->content_total))
    {
        state->content_total = (size_t)-1;
    }
    else
    {
        state->content_total += content_len;
    }
}

/* text の位置 pos からスペースとタブと高々 1 つの行末を読み飛ばした位置 */
static size_t link_skip_whitespace(amark_slice_t text, size_t pos)
{
    while ((pos < text.len) && ((text.data[pos] == ' ') || (text.data[pos] == '\t')))
    {
        pos++;
    }

    if ((pos < text.len) && (text.data[pos] == '\n'))
    {
        pos++;
        while ((pos < text.len) && ((text.data[pos] == ' ') || (text.data[pos] == '\t')))
        {
            pos++;
        }
    }

    return pos;
}

/*
 * 位置 pos（`]` の直後）から `(`、宛先、title、`)` のインラインの形を走査する。成立すれば真を返し、生の
 * 宛先と title（エスケープは未解決）と閉じの直後の位置を *target に書く
 */
static bool link_scan_inline(amark_slice_t content, size_t pos, link_target_t *target)
{
    amark_slice_t url = amark_slice_make(NULL, 0);
    amark_slice_t title = amark_slice_make(NULL, 0);
    size_t dest_end;
    size_t before_title;
    size_t title_start;
    size_t title_end;
    bool bracketed;

    if ((pos >= content.len) || (content.data[pos] != '('))
    {
        return false;
    }

    pos = link_skip_whitespace(content, pos + 1u);
    if (pos >= content.len)
    {
        return false;
    }

    /* 宛先は省略できる（直後が `)`）。それ以外は宛先として成立しなければならない */
    if (content.data[pos] != ')')
    {
        if (!amark_syntax_scan_link_destination(content, pos, &dest_end, &url, &bracketed))
        {
            return false;
        }

        (void)bracketed;
        pos = dest_end;
    }

    /* title は前の部分と空白で隔てられていなければならない。不成立なら title なしとして続ける */
    before_title = pos;
    title_start = link_skip_whitespace(content, pos);
    if ((title_start > before_title) && amark_syntax_scan_link_title(content, title_start, &title_end, &title))
    {
        pos = title_end;
    }
    else
    {
        title = amark_slice_make(NULL, 0);
    }

    pos = link_skip_whitespace(content, pos);
    if ((pos >= content.len) || (content.data[pos] != ')'))
    {
        return false;
    }

    target->url = url;
    target->title = title;
    target->end = pos + 1u;

    return true;
}

/*
 * 参照の形を調べる。text_offset から close（`]` の位置）の直前までをリンクテキストとし、close の直後の
 * `[label]` を調べる。定義が見つかり展開量の上限内なら *def に書き、閉じの直後の位置を *end に書く
 * （見つからなければ *def は NULL）
 */
static amark_error_t link_find_reference(amark_inline_context_t *ctx, link_state_t *state, amark_slice_t content,
                                         size_t text_offset, size_t close, const amark_syntax_link_definition_t **def,
                                         size_t *end)
{
    static const amark_slice_t space = {AMARK_SYNTAX_LINK_SPACE, sizeof(AMARK_SYNTAX_LINK_SPACE) - 1};
    const amark_syntax_link_definition_t *found;
    amark_slice_t label;
    amark_buffer_t key;
    size_t after = close + 1u;
    size_t label_len;
    size_t limit;
    size_t size;
    amark_error_t err;

    *def = NULL;

    label_len = amark_syntax_scan_link_label(content, after);
    *end = after + label_len;
    if (label_len > 2u)
    {
        /* 完全参照 */
        label = amark_slice_make(content.data + after + 1u, label_len - 2u);
    }
    else
    {
        /* 省略の参照（`[]` を消費する）とショートカット: リンクテキストをラベルにする */
        label = amark_slice_make(content.data + text_offset, close - text_offset);
    }

    if (!amark_syntax_is_valid_label(label))
    {
        return AMARK_OK;
    }

    amark_buffer_init(&key);
    err = amark_syntax_normalize_label(label, &key);
    if (err != AMARK_OK)
    {
        amark_buffer_deinit(&key);
        return err;
    }

    found = (const amark_syntax_link_definition_t *)amark_definition_table_find(
        amark_inline_context_get_definitions(ctx), space, amark_buffer_as_slice(&key));
    amark_buffer_deinit(&key);

    if (found == NULL)
    {
        return AMARK_OK;
    }

    /* 展開量の上限（要件 9.4）。超える参照は複製せず不成立とする */
    limit = (state->content_total > AMARK_SYNTAX_MIN_EXPANSION_LIMIT) ? state->content_total
                                                                      : AMARK_SYNTAX_MIN_EXPANSION_LIMIT;
    size = found->url_len + found->title_len;
    if ((state->expansion > limit) || (size > (limit - state->expansion)))
    {
        return AMARK_OK;
    }

    state->expansion += size;
    *def = found;

    return AMARK_OK;
}

/* url と title を持つ LINK または IMAGE を作る。失敗すれば作りかけのノードを破棄する */
static amark_error_t link_node_create(bool image, amark_slice_t url, amark_slice_t title, amark_node_t **node)
{
    amark_node_t *created = NULL;
    amark_error_t err;

    *node = NULL;

    err = amark_node_create(image ? AMARK_NODE_IMAGE : AMARK_NODE_LINK, &created);
    if (err != AMARK_OK)
    {
        return err;
    }

    err = amark_node_set_url(created, url);
    if (err == AMARK_OK)
    {
        err = amark_node_set_title(created, title);
    }

    if (err != AMARK_OK)
    {
        amark_node_destroy(created);
        return err;
    }

    *node = created;

    return AMARK_OK;
}

/* 成立したリンクを閉じる。位置を end まで進め、ノードで開きを閉じ、リンクなら前の `[` を無効にする */
static amark_error_t link_close(amark_inline_context_t *ctx, amark_inline_bracket_t *opener, amark_slice_t url,
                                amark_slice_t title, size_t end)
{
    bool image = ((amark_inline_bracket_get_flags(opener) & LINK_FLAG_IMAGE) != 0u);
    amark_node_t *node = NULL;
    amark_error_t err;

    err = link_node_create(image, url, title, &node);
    if (err != AMARK_OK)
    {
        return err;
    }

    amark_inline_context_advance(ctx, end - amark_inline_context_get_offset(ctx));

    err = amark_inline_context_close_bracket(ctx, opener, node);
    if (err != AMARK_OK)
    {
        return err;
    }

    if (!image)
    {
        amark_inline_context_deactivate_brackets(ctx, LINK_FLAG_LINK);
    }

    return AMARK_OK;
}

/* インラインの形の宛先と title を一時バッファへ解決して閉じる */
static amark_error_t link_close_inline(amark_inline_context_t *ctx, amark_inline_bracket_t *opener,
                                       const link_target_t *target)
{
    amark_buffer_t url;
    amark_buffer_t title;
    amark_error_t err;

    amark_buffer_init(&url);
    amark_buffer_init(&title);

    err = amark_syntax_unescape(target->url, &url);
    if (err == AMARK_OK)
    {
        err = amark_syntax_unescape(target->title, &title);
    }

    if (err == AMARK_OK)
    {
        err = link_close(ctx, opener, amark_buffer_as_slice(&url), amark_buffer_as_slice(&title), target->end);
    }

    amark_buffer_deinit(&title);
    amark_buffer_deinit(&url);

    return err;
}

/* `]` の処理 */
static amark_error_t link_parse_close(amark_inline_context_t *ctx, bool *handled)
{
    link_state_t *state = (link_state_t *)amark_inline_context_get_state(ctx);
    amark_slice_t content = amark_inline_context_get_content(ctx);
    size_t offset = amark_inline_context_get_offset(ctx);
    amark_inline_bracket_t *opener = amark_inline_context_get_top_bracket(ctx);
    const amark_syntax_link_definition_t *def = NULL;
    link_target_t target;
    size_t end = 0;
    amark_error_t err;

    if (opener == NULL)
    {
        return AMARK_OK;
    }

    if (amark_inline_bracket_is_active(opener))
    {
        if (link_scan_inline(content, offset + 1u, &target))
        {
            err = link_close_inline(ctx, opener, &target);
            if (err == AMARK_OK)
            {
                *handled = true;
            }

            return err;
        }

        err = link_find_reference(ctx, state, content, amark_inline_bracket_get_content_offset(opener), offset, &def,
                                  &end);
        if (err != AMARK_OK)
        {
            return err;
        }

        if (def != NULL)
        {
            err = link_close(ctx, opener, amark_slice_make(def->url, def->url_len),
                             amark_slice_make(def->title, def->title_len), end);
            if (err == AMARK_OK)
            {
                *handled = true;
            }

            return err;
        }
    }

    /* 無効な開き、または宛先も定義もない: 開きを除き `]` をテキストにする */
    amark_inline_context_remove_bracket(ctx, opener);

    err = amark_inline_context_append_text(ctx, amark_slice_make(content.data + offset, 1));
    if (err != AMARK_OK)
    {
        return err;
    }

    amark_inline_context_advance(ctx, 1);
    *handled = true;

    return AMARK_OK;
}

/* インラインの解析。現在の位置は `[`、`]`、`!` のいずれか */
static amark_error_t link_parse(amark_inline_context_t *ctx, void *user_data, bool *handled)
{
    amark_slice_t content = amark_inline_context_get_content(ctx);
    size_t offset = amark_inline_context_get_offset(ctx);
    amark_error_t err = AMARK_OK;

    (void)user_data;

    *handled = false;

    link_state_begin((link_state_t *)amark_inline_context_get_state(ctx), amark_inline_context_get_block(ctx),
                     content.len);

    switch (content.data[offset])
    {
    case '[':
        err = amark_inline_context_push_bracket(ctx, 1, LINK_FLAG_LINK, NULL);
        *handled = (err == AMARK_OK);
        break;
    case '!':
        if (((offset + 1u) < content.len) && (content.data[offset + 1u] == '['))
        {
            err = amark_inline_context_push_bracket(ctx, 2, LINK_FLAG_IMAGE, NULL);
            *handled = (err == AMARK_OK);
        }
        break;
    case ']':
        err = link_parse_close(ctx, handled);
        break;
    default:
        break;
    }

    return err;
}

/* 解析ごとの状態の生成 */
static amark_error_t link_state_create(void **state, void *user_data)
{
    link_state_t *links;

    (void)user_data;

    links = (link_state_t *)amark_malloc(sizeof(*links));
    if (links == NULL)
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    links->block = NULL;
    links->content_total = 0;
    links->expansion = 0;
    *state = links;

    return AMARK_OK;
}

/* 解析ごとの状態の後片付け */
static void link_state_destroy(void *state, void *user_data)
{
    (void)user_data;

    amark_free(state);
}

static const amark_inline_syntax_t link_syntax = {
    {"link", sizeof("link") - 1}, /* name */
    10,                           /* priority */
    "[]!",                        /* triggers */
    link_parse,                   /* parse */
    NULL                          /* user_data */
};

static const amark_inline_syntax_t *const link_inline_syntaxes[] = {&link_syntax};

static const amark_extension_desc_t link_desc = {
    {AMARK_SYNTAX_LINK_NAME, sizeof(AMARK_SYNTAX_LINK_NAME) - 1},   /* name */
    NULL,                                                           /* node_kinds */
    0,                                                              /* node_kind_count */
    NULL,                                                           /* block_syntaxes */
    0,                                                              /* block_syntax_count */
    link_inline_syntaxes,                                           /* inline_syntaxes */
    sizeof(link_inline_syntaxes) / sizeof(link_inline_syntaxes[0]), /* inline_syntax_count */
    NULL,                                                           /* paragraph_processors */
    0,                                                              /* paragraph_processor_count */
    NULL,                                                           /* postprocessors */
    0,                                                              /* postprocessor_count */
    link_state_create,                                              /* state_create */
    link_state_destroy,                                             /* state_destroy */
    NULL                                                            /* user_data */
};

amark_error_t amark_syntax_link_create(amark_extension_t **ext)
{
    if (ext == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    return amark_extension_create(&link_desc, ext);
}
