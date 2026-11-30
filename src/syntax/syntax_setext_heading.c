/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 規則: Setext 見出し（CommonMark 0.31.2 の 4.3 Setext headings）。拡張名は AMARK_SYNTAX_SETEXT_HEADING_NAME。
 * 記述子は本ソースの静的な定数であり、新しいノード種別を宣言せず、user_data を使わない。
 *
 * 開始（要件 5.3）: 段落を中断する位置（interrupts_paragraph が真）で、字下げ 3 以下の行の残りが `=` だけ
 * または `-` だけの並びと後ろのスペース・タブなら下線とする。下線の判定を先に行ってから
 * amark_block_context_get_paragraph で中断される段落の行数を問い合わせる（段落の内容の処理器の適用を下線の
 * 行だけに限る、要件 9.1）。処理器（リンク参照定義）を適用した後に 1 行以上残れば、段落の行全体を
 * open_from_paragraph（first_line = 0）で引き取って HEADING（`=` はレベル 1、`-` はレベル 2）を開き、下線の
 * 行を処理済みとする（LINE_DONE）。残らなければ（処理器が段落を消費し尽くした）何も開かず、行は他の構文
 * （`-` なら区切り線）か段落のテキストになる。遅延継続の位置（コンテナが継続しなかった行）では段落を中断
 * しないため、下線にならない（`---` は区切り線の規則が扱う）。区切り線との優先は方言の優先順位（Setext 見出し
 * 50 が区切り線 60 より先）で決まる（要件 5.1）。
 *
 * クローズ（finalize）: 引き取った行を '\n' で連結した内容から末尾のスペース・タブを除いて、見出しの
 * インライン内容とする（各行の先頭の空白はエンジンが除いている）。次の行では継続せず（continue_line は NULL）、
 * 空行を「最後の行が空行」として記録しない（record_blank は偽）。
 */
#include <amark/block_syntax.h>
#include <amark/error.h>
#include <amark/extension.h>
#include <amark/node.h>
#include <amark/node_kind.h>
#include <amark/slice.h>
#include <amark/syntax.h>

#include <stdbool.h>
#include <stddef.h>

static amark_error_t setext_heading_start(amark_block_context_t *ctx, void *user_data,
                                          amark_block_start_result_t *result);
static amark_error_t setext_heading_finalize(amark_block_context_t *ctx, amark_node_t *node, void *state,
                                             amark_slice_t content, void *user_data);
static bool setext_heading_record_blank(const amark_node_t *node, void *state, void *user_data);

static const amark_block_syntax_t setext_heading_syntax = {
    {"setext_heading", sizeof("setext_heading") - 1}, /* name */
    50,                                               /* priority */
    "=-",                                             /* start_chars */
    AMARK_BLOCK_CONTENT_INLINE,                       /* content */
    0u,                                               /* flags */
    setext_heading_start,                             /* start */
    NULL,                                             /* continue_line */
    setext_heading_finalize,                          /* finalize */
    NULL,                                             /* can_contain */
    setext_heading_record_blank,                      /* record_blank */
    NULL,                                             /* destroy_state */
    NULL                                              /* user_data */
};

static bool setext_heading_is_space(char c)
{
    return ((c == ' ') || (c == '\t'));
}

/*
 * 現在の位置から行の残りが下線（字下げ 3 以下、`=` だけまたは `-` だけの並びと後ろのスペース・タブ）なら
 * 見出しのレベル（1 か 2）を返し、そうでなければ 0 を返す。位置は変えない
 */
static int setext_heading_underline_level(const amark_block_context_t *ctx)
{
    amark_slice_t line = amark_block_context_get_line(ctx);
    size_t pos = amark_block_context_get_first_nonspace(ctx);
    char marker;

    if ((amark_block_context_get_indent(ctx) >= 4) || (pos >= line.len))
    {
        return 0;
    }

    marker = line.data[pos];
    if ((marker != '=') && (marker != '-'))
    {
        return 0;
    }

    while ((pos < line.len) && (line.data[pos] == marker))
    {
        pos++;
    }

    while ((pos < line.len) && setext_heading_is_space(line.data[pos]))
    {
        pos++;
    }

    if (pos < line.len)
    {
        return 0;
    }

    return (marker == '=') ? 1 : 2;
}

/* 開始の判定。段落の後の下線なら段落の行全体を引き取って HEADING を開き、LINE_DONE を返す */
static amark_error_t setext_heading_start(amark_block_context_t *ctx, void *user_data,
                                          amark_block_start_result_t *result)
{
    amark_node_t *node = NULL;
    size_t line_count = 0;
    int level;
    amark_error_t err;

    (void)user_data;

    *result = AMARK_BLOCK_START_NONE;

    if (!amark_block_context_interrupts_paragraph(ctx))
    {
        return AMARK_OK;
    }

    level = setext_heading_underline_level(ctx);
    if (level == 0)
    {
        return AMARK_OK;
    }

    err = amark_block_context_get_paragraph(ctx, &line_count);
    if ((err != AMARK_OK) || (line_count == 0))
    {
        return err;
    }

    err = amark_node_create(AMARK_NODE_HEADING, &node);
    if (err != AMARK_OK)
    {
        return err;
    }

    err = amark_node_set_heading_level(node, level);
    if (err != AMARK_OK)
    {
        amark_node_destroy(node);
        return err;
    }

    *result = AMARK_BLOCK_START_LINE_DONE;

    return amark_block_context_open_from_paragraph(ctx, &setext_heading_syntax, node, NULL, 0);
}

/* クローズ時の処理。内容の末尾のスペース・タブを除いてインライン内容とする */
static amark_error_t setext_heading_finalize(amark_block_context_t *ctx, amark_node_t *node, void *state,
                                             amark_slice_t content, void *user_data)
{
    size_t len = content.len;

    (void)node;
    (void)state;
    (void)user_data;

    while ((len > 0) && setext_heading_is_space(content.data[len - 1]))
    {
        len--;
    }

    if (len == content.len)
    {
        return AMARK_OK;
    }

    return amark_block_context_set_inline_content(ctx, amark_slice_make((len > 0) ? content.data : NULL, len));
}

/* 空行を「最後の行が空行」として記録しない */
static bool setext_heading_record_blank(const amark_node_t *node, void *state, void *user_data)
{
    (void)node;
    (void)state;
    (void)user_data;

    return false;
}

static const amark_block_syntax_t *const setext_heading_block_syntaxes[] = {&setext_heading_syntax};

static const amark_extension_desc_t setext_heading_desc = {
    {AMARK_SYNTAX_SETEXT_HEADING_NAME, sizeof(AMARK_SYNTAX_SETEXT_HEADING_NAME) - 1}, /* name */
    NULL,                                                                             /* node_kinds */
    0,                                                                                /* node_kind_count */
    setext_heading_block_syntaxes,                                                    /* block_syntaxes */
    sizeof(setext_heading_block_syntaxes) / sizeof(setext_heading_block_syntaxes[0]), /* block_syntax_count */
    NULL,                                                                             /* inline_syntaxes */
    0,                                                                                /* inline_syntax_count */
    NULL,                                                                             /* paragraph_processors */
    0,                                                                                /* paragraph_processor_count */
    NULL,                                                                             /* postprocessors */
    0,                                                                                /* postprocessor_count */
    NULL,                                                                             /* state_create */
    NULL,                                                                             /* state_destroy */
    NULL                                                                              /* user_data */
};

amark_error_t amark_syntax_setext_heading_create(amark_extension_t **ext)
{
    if (ext == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    return amark_extension_create(&setext_heading_desc, ext);
}
