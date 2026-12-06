/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * Markdown レンダラの入口（MarkdownRenderer）: 設定の初期化と検証、レンダラの生成と破棄、フックの登録、
 * 訪問関数（ノードフレームの積み降ろし）、組み込み出力の振り分け、描画と巻き戻し。
 *
 * 描画はコンテキストをスタック上に用意し、node-tree の振り分け走査（NodeWalk）を回す。訪問関数は子を取り
 * うるノードの ENTER でフレームを積み、フックがあればフックを、なければ組み込みの出力を呼び、EXIT（葉では
 * 呼び出しの後）でプレフィックスを ENTER 時の段数に戻してフレームを降ろす。描画が失敗したら出力先を開始時の
 * 長さへ戻す。作業領域（フレーム、プレフィックス、一時領域）は成功・失敗とも描画の終わりに解放する。
 * 木は const で受け取り変更しない。可変のグローバル状態を持たない。
 */
#include "markdown/markdown_internal.h"

#include <amark/buffer.h>
#include <amark/error.h>
#include <amark/markdown.h>
#include <amark/memory.h>
#include <amark/node.h>
#include <amark/node_kind.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* フレームの配列の初期容量（番兵を置く時点の最初の確保。1 以上） */
#define AMARK_MD_FRAMES_INITIAL_CAP 16u

void amark_markdown_options_init(amark_markdown_options_t *opts)
{
    if (opts == NULL)
    {
        return;
    }

    opts->wrap_width = 0;
    opts->bullet_char = '-';
    opts->ordered_delimiter = '.';
    opts->emphasis_char = '*';
    opts->strong_char = '*';
    opts->fence_char = '`';
    opts->thematic_break_char = '-';
    opts->heading_style = AMARK_MARKDOWN_HEADING_ATX;
    opts->line_break = AMARK_MARKDOWN_LINE_BREAK_BACKSLASH;
    opts->use_autolinks = true;
}

/* 設定の検証（7.3）: 各 char が定義された値のいずれか、列挙が定義済みの値なら有効。wrap_width は任意 */
static bool options_valid(const amark_markdown_options_t *opts)
{
    if ((opts->bullet_char != '-') && (opts->bullet_char != '*') && (opts->bullet_char != '+'))
    {
        return false;
    }

    if ((opts->ordered_delimiter != '.') && (opts->ordered_delimiter != ')'))
    {
        return false;
    }

    if ((opts->emphasis_char != '*') && (opts->emphasis_char != '_'))
    {
        return false;
    }

    if ((opts->strong_char != '*') && (opts->strong_char != '_'))
    {
        return false;
    }

    if ((opts->fence_char != '`') && (opts->fence_char != '~'))
    {
        return false;
    }

    if ((opts->thematic_break_char != '-') && (opts->thematic_break_char != '*') && (opts->thematic_break_char != '_'))
    {
        return false;
    }

    switch (opts->heading_style)
    {
    case AMARK_MARKDOWN_HEADING_ATX:
    case AMARK_MARKDOWN_HEADING_SETEXT:
        break;
    default:
        return false;
    }

    switch (opts->line_break)
    {
    case AMARK_MARKDOWN_LINE_BREAK_BACKSLASH:
    case AMARK_MARKDOWN_LINE_BREAK_SPACES:
        return true;
    default:
        return false;
    }
}

amark_error_t amark_markdown_renderer_create(const amark_markdown_options_t *opts, amark_markdown_renderer_t **renderer)
{
    amark_markdown_renderer_t *created;

    if (renderer == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    if ((opts != NULL) && !options_valid(opts))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    created = (amark_markdown_renderer_t *)amark_malloc(sizeof(*created));
    if (created == NULL)
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    if (opts != NULL)
    {
        created->opts = *opts;
    }
    else
    {
        amark_markdown_options_init(&created->opts);
    }

    amark_node_walk_table_init(&created->hooks);
    created->escapers = NULL;
    created->escaper_count = 0;
    created->escaper_chars[0] = 0;
    created->escaper_chars[1] = 0;
    created->emphasis_scopes = NULL;
    created->emphasis_scope_count = 0;
    *renderer = created;

    return AMARK_OK;
}

void amark_markdown_renderer_destroy(amark_markdown_renderer_t *renderer)
{
    if (renderer == NULL)
    {
        return;
    }

    amark_node_walk_table_deinit(&renderer->hooks);
    amark_free(renderer->escapers);
    amark_free(renderer->emphasis_scopes);
    amark_free(renderer);
}

/*
 * フックの登録: 振り分け走査の表に、汎用の関数ポインタ型へ変換して保持する（型変換の 1 か所目。2 か所目は
 * 訪問関数での呼び出し）。置き換え・解除（render == NULL）・確保失敗で表を変えないことは表の操作が保証する
 */
amark_error_t amark_markdown_renderer_set_hook(amark_markdown_renderer_t *renderer, const amark_node_kind_t *kind,
                                               amark_markdown_render_fn_t render, void *user_data)
{
    if ((renderer == NULL) || (kind == NULL))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    return amark_node_walk_table_set(&renderer->hooks, kind, (amark_node_walk_hook_fn_t)render, user_data);
}

bool amark_md_ascii_punctuation(unsigned char c)
{
    return ((c >= 0x21u) && (c <= 0x2Fu)) || ((c >= 0x3Au) && (c <= 0x40u)) || ((c >= 0x5Bu) && (c <= 0x60u)) ||
           ((c >= 0x7Bu) && (c <= 0x7Eu));
}

/*
 * テキストのエスケープの登録: 対象の文字を検証してビットの集合にし、配列の末尾に足す（登録順）。検証と確保が
 * 済むまでレンダラを変えない。確保の失敗では realloc が元の配列を残す
 */
amark_error_t amark_markdown_renderer_add_text_escaper(amark_markdown_renderer_t *renderer, const char *chars,
                                                       amark_markdown_text_escape_fn_t decide, void *user_data)
{
    amark_md_text_escaper_t entry;
    amark_md_text_escaper_t *escapers;
    const unsigned char *p;

    if ((renderer == NULL) || (chars == NULL) || (chars[0] == '\0'))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    entry.chars[0] = 0;
    entry.chars[1] = 0;
    entry.decide = decide;
    entry.user_data = user_data;
    for (p = (const unsigned char *)chars; *p != 0; ++p)
    {
        if (!amark_md_ascii_punctuation(*p))
        {
            return AMARK_ERROR_INVALID_ARGUMENT;
        }

        entry.chars[*p >> 6] |= ((uint64_t)1u) << (*p & 63u);
    }

    if (renderer->escaper_count >= (SIZE_MAX / sizeof(amark_md_text_escaper_t)))
    {
        return AMARK_ERROR_OVERFLOW;
    }

    escapers = (amark_md_text_escaper_t *)amark_realloc(renderer->escapers, (renderer->escaper_count + 1) *
                                                                                sizeof(amark_md_text_escaper_t));
    if (escapers == NULL)
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    escapers[renderer->escaper_count] = entry;
    renderer->escapers = escapers;
    ++renderer->escaper_count;
    renderer->escaper_chars[0] |= entry.chars[0];
    renderer->escaper_chars[1] |= entry.chars[1];

    return AMARK_OK;
}

/*
 * 強調のスコープにする種別の設定（R-M4）: 種別を検証し、設定なら配列の末尾に足し（設定済みなら何もしない）、解除なら
 * 最後の要素で埋める（確保しない）。検証と確保が済むまでレンダラを変えない。確保の失敗では realloc が元の配列を残す
 */
amark_error_t amark_markdown_renderer_set_emphasis_scope(amark_markdown_renderer_t *renderer,
                                                         const amark_node_kind_t *kind, bool enabled)
{
    const amark_node_kind_t **scopes;
    size_t i;

    if ((renderer == NULL) || (kind == NULL) || (amark_node_kind_get_type(kind) != AMARK_NODE_EXTENSION) ||
        (amark_node_kind_get_category(kind) != AMARK_NODE_CATEGORY_INLINE) || amark_node_kind_is_leaf(kind))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    for (i = 0; i < renderer->emphasis_scope_count; ++i)
    {
        if (renderer->emphasis_scopes[i] == kind)
        {
            break;
        }
    }

    if (!enabled)
    {
        if (i < renderer->emphasis_scope_count)
        {
            renderer->emphasis_scopes[i] = renderer->emphasis_scopes[renderer->emphasis_scope_count - 1];
            --renderer->emphasis_scope_count;
        }

        return AMARK_OK;
    }

    if (i < renderer->emphasis_scope_count)
    {
        return AMARK_OK;
    }

    if (renderer->emphasis_scope_count >= (SIZE_MAX / sizeof(*scopes)))
    {
        return AMARK_ERROR_OVERFLOW;
    }

    scopes = (const amark_node_kind_t **)amark_realloc((void *)renderer->emphasis_scopes,
                                                       (renderer->emphasis_scope_count + 1) * sizeof(*scopes));
    if (scopes == NULL)
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    scopes[renderer->emphasis_scope_count] = kind;
    renderer->emphasis_scopes = scopes;
    ++renderer->emphasis_scope_count;

    return AMARK_OK;
}

amark_error_t amark_md_standard_render(amark_markdown_context_t *ctx)
{
    const amark_node_kind_t *kind = amark_node_get_kind(ctx->walk->node);
    bool block = amark_node_kind_get_category(kind) == AMARK_NODE_CATEGORY_BLOCK;

    if (amark_node_kind_get_type(kind) == AMARK_NODE_EXTENSION)
    {
        /* フックのない拡張種別: 自身の記法を出さず、ブロックなら区切りだけを行う（11.8） */
        if (block && (ctx->walk->event == AMARK_NODE_ITER_ENTER))
        {
            amark_md_block_separate(ctx);
        }

        return AMARK_OK;
    }

    if (block)
    {
        return amark_md_block_render(ctx);
    }

    return amark_md_inline_render(ctx);
}

/*
 * フレームを積む。node が NULL なら起点の外側の番兵（強調のスコープ）。block / link / image のフレームと、フックを
 * 持つ強調のスコープの種別（R-M4）のフレームは自身を強調のスコープとし、それ以外は親のスコープを引き継ぐ。強調の
 * スコープの種別のフレームは、外側のスコープから画像の説明の中か（in_image）とリンクの中か（in_link）を引き継ぐ。
 * 開いている区切りの強調の記号の集合（open_symbols）は、block / link / image と番兵では空、それ以外は親から引き継ぐ
 * （強調は自分の計画の要素を引いた後に自分の記号を加える）。伸長は 2 倍で、容量計算のあふれは
 * AMARK_ERROR_OVERFLOW、確保失敗は AMARK_ERROR_NO_MEMORY（フレームは変わらない）
 */
static amark_error_t push_frame(amark_markdown_context_t *ctx, const amark_node_t *node)
{
    amark_md_frame_t *frames;
    amark_md_frame_t *frame;
    const amark_md_frame_t *outer;
    size_t new_cap;
    amark_node_type_t type;

    if (ctx->frame_count == ctx->frame_cap)
    {
        if (ctx->frame_cap == 0)
        {
            new_cap = AMARK_MD_FRAMES_INITIAL_CAP;
        }
        else
        {
            if (ctx->frame_cap > ((SIZE_MAX / 2) / sizeof(amark_md_frame_t)))
            {
                return AMARK_ERROR_OVERFLOW;
            }

            new_cap = ctx->frame_cap * 2;
        }

        frames = (amark_md_frame_t *)amark_realloc(ctx->frames, new_cap * sizeof(amark_md_frame_t));
        if (frames == NULL)
        {
            return AMARK_ERROR_NO_MEMORY;
        }

        ctx->frames = frames;
        ctx->frame_cap = new_cap;
    }

    frame = &ctx->frames[ctx->frame_count];
    memset(frame, 0, sizeof(*frame));
    frame->node = node;
    frame->prefix_depth = ctx->writer.prefix_depth;
    frame->scope = ctx->frame_count;
    frame->plan_begin = ctx->emphasis_plan_count;
    frame->plan_cursor = ctx->emphasis_plan_count;
    frame->plan_index = SIZE_MAX;
    frame->emphasis_flat = false;
    frame->last_child = NULL;
    frame->saved_atx_heading = ctx->in_atx_heading;
    frame->saved_wrap = ctx->wrap_enabled;
    frame->saved_escape[0] = ctx->writer.escape_bytes[0];
    frame->saved_escape[1] = ctx->writer.escape_bytes[1];
    frame->saved_single_line = ctx->writer.single_line;

    if (node != NULL)
    {
        type = amark_node_get_type(node);
        if (amark_md_emphasis_scope(ctx, node))
        {
            frame->open_symbols = ctx->frames[ctx->frame_count - 1].open_symbols;
            /* 外側のスコープ（番兵を含む）の説明の中・リンクの中を引き継ぐ（link のフレームは自身が link） */
            outer = &ctx->frames[ctx->frames[ctx->frame_count - 1].scope];
            frame->in_image = outer->in_image;
            frame->in_link =
                ((outer->node != NULL) && (amark_node_get_type(outer->node) == AMARK_NODE_LINK)) || outer->in_link;
        }
        else if ((amark_node_kind_get_category(amark_node_get_kind(node)) != AMARK_NODE_CATEGORY_BLOCK) &&
                 (type != AMARK_NODE_LINK) && (type != AMARK_NODE_IMAGE))
        {
            frame->scope = ctx->frames[ctx->frame_count - 1].scope;
            frame->open_symbols = ctx->frames[ctx->frame_count - 1].open_symbols;
        }
        else if ((type == AMARK_NODE_LINK) || (type == AMARK_NODE_IMAGE))
        {
            /* 画像の説明の中か: 自身が image か、外側のスコープ（説明の中のリンク・画像）が説明の中 */
            frame->in_image = (type == AMARK_NODE_IMAGE) ||
                              ((ctx->frame_count > 0) && ctx->frames[ctx->frames[ctx->frame_count - 1].scope].in_image);
        }
    }

    ++ctx->frame_count;
    return AMARK_OK;
}

/*
 * フレームを降ろす。降ろしたノードが list なら、親のフレームに「最後に終えた子」とその記号を記録する（隣接する
 * リストの記号の選択に使う）。フックがリストの子を省略するなどして記号が決まっていないリストは、親のフレームの
 * 記録から記号を補ってから記録する（後続のリストが木をさかのぼらず、隣接するリストの数に比例しない）。強調の
 * スコープのフレームなら、そのスコープで積んだ強調の計画を下ろす。
 *
 * 組み込みが ENTER で設定するノード単位の状態（ATX 見出しの中、折り返しの有効）は、フックが ENTER だけを組み込みに
 * 委譲した場合も、ここで ENTER 前の値に戻す（ノードの外へ漏らさない）。フックが始めたバイトのエスケープと 1 行に
 * 収める範囲（11.11、11.12）も ENTER 前の値に戻す（そのノードで始めた範囲だけが終わり、外側の範囲は続く）
 */
static void pop_frame(amark_markdown_context_t *ctx)
{
    amark_md_frame_t *frame = &ctx->frames[ctx->frame_count - 1];
    amark_md_frame_t *parent;
    char mark = frame->mark;

    --ctx->frame_count;

    ctx->in_atx_heading = frame->saved_atx_heading;
    ctx->wrap_enabled = frame->saved_wrap;
    ctx->writer.escape_bytes[0] = frame->saved_escape[0];
    ctx->writer.escape_bytes[1] = frame->saved_escape[1];
    ctx->writer.single_line = frame->saved_single_line;
    if (frame->scope == ctx->frame_count)
    {
        ctx->emphasis_plan_count = frame->plan_begin;
    }

    if (amark_node_get_type(frame->node) == AMARK_NODE_LIST)
    {
        parent = &ctx->frames[ctx->frame_count - 1];
        if (mark == 0)
        {
            mark = amark_md_list_mark(ctx, parent, frame->node);
        }

        parent->last_child = frame->node;
        parent->last_child_mark = mark;
    }
}

/* 訪問関数: 「1 イベントの処理」の流れでフレームを積み降ろし、フックか組み込みの出力を呼ぶ */
static amark_error_t markdown_renderer_visit(void *c, amark_node_walk_t *walk, const amark_node_walk_hook_t *hook)
{
    amark_markdown_context_t *ctx = (amark_markdown_context_t *)c;
    bool leaf = amark_node_kind_is_leaf(amark_node_get_kind(walk->node));
    amark_node_type_t type;
    amark_error_t err;
    uint64_t leaf_escape[2];
    bool leaf_single_line;
    bool leaf_wrap;

    if (!leaf && (walk->event == AMARK_NODE_ITER_ENTER))
    {
        err = push_frame(ctx, walk->node);
        if (err != AMARK_OK)
        {
            return err;
        }

        /* 強調はスコープの計画から自分の要素を引く（フックの有無によらず文書順） */
        type = amark_node_get_type(walk->node);
        if ((type == AMARK_NODE_EMPHASIS) || (type == AMARK_NODE_STRONG))
        {
            amark_md_emphasis_bind(ctx);
        }
    }

    ctx->node_prefix_depth = leaf ? ctx->writer.prefix_depth : ctx->frames[ctx->frame_count - 1].prefix_depth;

    /* 葉はフレームを積まないので、フックが始めた範囲（11.11、11.12）を呼び出しの後に戻すためここで覚える */
    leaf_escape[0] = ctx->writer.escape_bytes[0];
    leaf_escape[1] = ctx->writer.escape_bytes[1];
    leaf_single_line = ctx->writer.single_line;
    leaf_wrap = ctx->wrap_enabled;

    if (hook != NULL)
    {
        err = ((amark_markdown_render_fn_t)hook->fn)(ctx, walk->node, walk->event, hook->user_data);
    }
    else
    {
        err = amark_md_standard_render(ctx);
    }

    if (err != AMARK_OK)
    {
        return err;
    }

    if (leaf)
    {
        ctx->writer.escape_bytes[0] = leaf_escape[0];
        ctx->writer.escape_bytes[1] = leaf_escape[1];
        ctx->writer.single_line = leaf_single_line;
        ctx->wrap_enabled = leaf_wrap;
    }

    /*
     * 強調のスコープ（block / link / image / 強調のスコープの種別）の ENTER の後で、スコープ内の強調を前もって計画
     * する（6.7）。ENTER の出力が設定する状態（ATX 見出しの中など）を計画が使うため後で行う。子を省略したスコープは
     * 計画しない
     */
    if (!leaf && (walk->event == AMARK_NODE_ITER_ENTER) && !walk->skip_children &&
        (ctx->frames[ctx->frame_count - 1].scope == (ctx->frame_count - 1)))
    {
        err = amark_md_emphasis_prepare(ctx);
        if (err != AMARK_OK)
        {
            return err;
        }
    }

    if (leaf || (walk->event == AMARK_NODE_ITER_EXIT))
    {
        amark_md_writer_restore_prefix(&ctx->writer, ctx->node_prefix_depth);
    }

    if (!leaf && (walk->event == AMARK_NODE_ITER_EXIT))
    {
        pop_frame(ctx);
    }

    return AMARK_OK;
}

/*
 * 検証済みの設定とフック表を持つレンダラで root を out に描画する。起点のフレームの外側に強調のスコープと
 * なる番兵のフレームを置く。成功なら終了処理を行い、成功・失敗とも作業領域を解放し、失敗なら out を開始時の
 * 長さへ戻す
 */
static amark_error_t markdown_renderer_run(const amark_markdown_renderer_t *renderer, const amark_node_t *root,
                                           amark_buffer_t *out)
{
    amark_node_walk_t walk;
    amark_markdown_context_t ctx;
    amark_error_t err;
    bool block_root = amark_node_kind_get_category(amark_node_get_kind(root)) == AMARK_NODE_CATEGORY_BLOCK;

    ctx.renderer = renderer;
    amark_md_writer_init(&ctx.writer, out, renderer->opts.wrap_width);
    ctx.walk = &walk;
    ctx.frames = NULL;
    ctx.frame_count = 0;
    ctx.frame_cap = 0;
    ctx.root = root;
    ctx.node_prefix_depth = 0;
    ctx.in_atx_heading = false;
    ctx.wrap_enabled = false;
    ctx.break_run_next = NULL;
    ctx.break_run_trailing = false;
    ctx.emphasis_plan = NULL;
    ctx.emphasis_plan_count = 0;
    ctx.emphasis_plan_cap = 0;
    ctx.emphasis_tokens = NULL;
    ctx.emphasis_token_cap = 0;
    ctx.emphasis_plan_limit = SIZE_MAX;

    /* 起点の外側の番兵は起点を内容とする強調のスコープ（起点が強調・インラインのとき） */
    err = push_frame(&ctx, NULL);
    if (err == AMARK_OK)
    {
        err = amark_md_emphasis_prepare(&ctx);
    }

    if (err == AMARK_OK)
    {
        err = amark_node_walk_run(&walk, root, &renderer->hooks, markdown_renderer_visit, &ctx);
    }

    if (err == AMARK_OK)
    {
        err = amark_md_writer_flush_end(&ctx.writer, block_root);
    }

    amark_free(ctx.frames);
    amark_free(ctx.emphasis_plan);
    amark_free(ctx.emphasis_tokens);
    amark_md_writer_deinit(&ctx.writer);

    if (err != AMARK_OK)
    {
        (void)amark_buffer_truncate(out, ctx.writer.start);
    }

    return err;
}

amark_error_t amark_markdown_renderer_render(const amark_markdown_renderer_t *renderer, const amark_node_t *root,
                                             amark_buffer_t *out)
{
    if ((renderer == NULL) || (root == NULL) || (out == NULL))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    return markdown_renderer_run(renderer, root, out);
}

amark_error_t amark_markdown_render(const amark_node_t *root, const amark_markdown_options_t *opts, amark_buffer_t *out)
{
    amark_markdown_renderer_t temporary;

    if ((root == NULL) || (out == NULL))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    if (opts == NULL)
    {
        amark_markdown_options_init(&temporary.opts);
    }
    else if (!options_valid(opts))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }
    else
    {
        temporary.opts = *opts;
    }

    /* 空のフック表とエスケープの登録のないスタック上の一時レンダラ（確保しない） */
    amark_node_walk_table_init(&temporary.hooks);
    temporary.escapers = NULL;
    temporary.escaper_count = 0;
    temporary.escaper_chars[0] = 0;
    temporary.escaper_chars[1] = 0;
    temporary.emphasis_scopes = NULL;
    temporary.emphasis_scope_count = 0;

    return markdown_renderer_run(&temporary, root, out);
}
