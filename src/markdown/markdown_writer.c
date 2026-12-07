/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 行の書き出し部（MarkdownWriter）。区切り（行頭保証・空行保証）の保留、行頭プレフィックスの段、
 * プレフィックスと印に由来する行末の空白の除去、行の状態と桁、折り返し、数値文字参照、組み込みの text が
 * 書いた最後の文字の置換を受け持つ。他の Markdown ファイルに依存しない。
 *
 * 行の判定はこの描画で書いた内容（out の start 以降）と自身の状態だけで行い、描画前から out にあった
 * 内容を見ない（1.9）。
 */
#include "markdown/markdown_internal.h"

#include <amark/memory.h>
#include <amark/utf8.h>

#include <stdint.h>
#include <string.h>

/* 段の配列の初期容量（容量 0 からの最初の確保） */
#define AMARK_MD_PREFIX_INITIAL_CAP 4u

/* UTF-8 の先頭バイト（継続バイト以外）の数で桁を数える */
static size_t count_columns(const char *data, size_t len)
{
    size_t columns = 0;
    size_t i;

    for (i = 0; i < len; ++i)
    {
        if ((((unsigned char)data[i]) & 0xC0u) != 0x80u)
        {
            ++columns;
        }
    }

    return columns;
}

/* バイト c が escape_bytes に含まれるか（ASCII 以外は含まれない） */
static bool escaped_byte(const amark_md_writer_t *w, unsigned char c)
{
    return (c < 0x80u) && (((w->escape_bytes[c >> 6] >> (c & 63u)) & 1u) != 0);
}

/*
 * 内容のバイト列を out に追記する。escape_bytes のバイトの前には '\' を挿入する（11.11）。集合が空なら
 * そのまま追記する。失敗時は途中まで書いた内容が残りうる（描画の入口が巻き戻す）
 */
static amark_error_t append_content(amark_md_writer_t *w, const char *data, size_t len)
{
    amark_error_t err;
    size_t start = 0;
    size_t i;

    if ((w->escape_bytes[0] | w->escape_bytes[1]) == 0)
    {
        return amark_buffer_append(w->out, data, len);
    }

    for (i = 0; i < len; ++i)
    {
        if (!escaped_byte(w, (unsigned char)data[i]))
        {
            continue;
        }

        err = amark_buffer_append(w->out, data + start, i - start);
        if (err == AMARK_OK)
        {
            err = amark_buffer_append_char(w->out, '\\');
        }

        if (err != AMARK_OK)
        {
            return err;
        }

        start = i;
    }

    return amark_buffer_append(w->out, data + start, len - start);
}

/* 内容を書いたときの「行の内容の先頭」の更新: 数字以外を書くと偽にする（数字の間は真のまま） */
static void note_content(amark_md_writer_t *w, const char *data, size_t len)
{
    size_t i;

    for (i = 0; i < len; ++i)
    {
        if ((data[i] < '0') || (data[i] > '9'))
        {
            w->begin_content = false;
            return;
        }
    }
}

/* 行頭でプレフィックス全体を書き、marker_tail をその直前に置いて MARKERS にする */
static amark_error_t write_prefix(amark_md_writer_t *w)
{
    amark_error_t err;

    w->marker_tail = w->out->len;

    if (w->prefix.len > 0)
    {
        err = amark_buffer_append(w->out, w->prefix.data, w->prefix.len);
        if (err != AMARK_OK)
        {
            return err;
        }

        w->column += count_columns(w->prefix.data, w->prefix.len);
    }

    w->line = AMARK_MD_LINE_MARKERS;
    w->begin_content = true;
    return AMARK_OK;
}

/*
 * 行末処理: 行頭ならプレフィックスを書き（プレフィックスだけの行）、marker_tail から行末までの末尾の
 * 空白（プレフィックスと印に由来するもの）を取り除いて改行を書き、行の状態を行頭に戻す
 */
static amark_error_t line_end(amark_md_writer_t *w)
{
    amark_error_t err;
    size_t len;

    if (w->line == AMARK_MD_LINE_START)
    {
        err = write_prefix(w);
        if (err != AMARK_OK)
        {
            return err;
        }
    }

    len = w->out->len;
    while ((len > w->marker_tail) && (len > w->start) &&
           ((w->out->data[len - 1] == ' ') || (w->out->data[len - 1] == '\t')))
    {
        --len;
    }

    (void)amark_buffer_truncate(w->out, len);

    err = amark_buffer_append_char(w->out, '\n');
    if (err != AMARK_OK)
    {
        return err;
    }

    w->wrote_any = true;
    w->line = AMARK_MD_LINE_START;
    w->marker_tail = w->out->len;
    w->column = 0;
    w->line_bullets = 0;
    w->begin_content = true;
    w->break_at = SIZE_MAX;
    w->last_text_char = SIZE_MAX;
    return AMARK_OK;
}

/* 保留の区切りを書き出す（pending 回の行末処理。2 回目は空行） */
static amark_error_t flush(amark_md_writer_t *w)
{
    amark_error_t err;

    while (w->pending > 0)
    {
        err = line_end(w);
        if (err != AMARK_OK)
        {
            return err;
        }

        --w->pending;
    }

    return AMARK_OK;
}

/* 書き込みの前処理: 保留を書き出し、行頭ならプレフィックスを書く */
static amark_error_t begin_write(amark_md_writer_t *w)
{
    amark_error_t err;

    err = flush(w);
    if (err != AMARK_OK)
    {
        return err;
    }

    if (w->line == AMARK_MD_LINE_START)
    {
        return write_prefix(w);
    }

    return AMARK_OK;
}

/*
 * 折り返し: 桁が幅を超え、現在の行に折り返し候補があれば、候補の空白の後ろを scratch へ移し、候補の
 * 位置まで切り詰めて行末処理、プレフィックス、scratch の内容の順に書き直す（空白は消える）。移した内容を指す
 * last_text_char は移した先へ動かす。候補の後ろに候補はないため、各バイトは高々 1 回だけ移される
 */
static amark_error_t wrap(amark_md_writer_t *w)
{
    amark_error_t err;
    size_t tail_start;
    size_t text_offset;

    if ((w->wrap_width == 0) || w->single_line || (w->break_at == SIZE_MAX) || (w->column <= w->wrap_width))
    {
        return AMARK_OK;
    }

    tail_start = w->break_at + 1;
    if (tail_start >= w->out->len)
    {
        return AMARK_OK;
    }

    amark_buffer_clear(&w->scratch);
    err = amark_buffer_append(&w->scratch, w->out->data + tail_start, w->out->len - tail_start);
    if (err != AMARK_OK)
    {
        return err;
    }

    text_offset = SIZE_MAX;
    if ((w->last_text_char != SIZE_MAX) && (w->last_text_char >= tail_start))
    {
        text_offset = w->last_text_char - tail_start;
    }

    (void)amark_buffer_truncate(w->out, w->break_at);
    w->marker_tail = w->break_at;
    w->break_at = SIZE_MAX;

    err = line_end(w);
    if (err != AMARK_OK)
    {
        return err;
    }

    err = write_prefix(w);
    if (err != AMARK_OK)
    {
        return err;
    }

    tail_start = w->out->len;
    err = amark_buffer_append(w->out, w->scratch.data, w->scratch.len);
    if (err != AMARK_OK)
    {
        return err;
    }

    w->column += count_columns(w->scratch.data, w->scratch.len);
    w->line = AMARK_MD_LINE_CONTENT;
    w->marker_tail = w->out->len;
    note_content(w, w->scratch.data, w->scratch.len);

    if (text_offset != SIZE_MAX)
    {
        w->last_text_char = tail_start + text_offset;
    }

    return AMARK_OK;
}

/* 内容の書き込みの本体。is_text なら書いた最後の文字の位置を last_text_char に記録する */
static amark_error_t put(amark_md_writer_t *w, const char *data, size_t len, bool is_text, bool check_wrap)
{
    amark_error_t err;
    const char *written;
    size_t begin;
    size_t last;
    bool after;

    if (len == 0)
    {
        return AMARK_OK;
    }

    if (data == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    err = begin_write(w);
    if (err != AMARK_OK)
    {
        return err;
    }

    /* 直前の出力が組み込みの text の前置しない `_` で終わるか（保留の区切りを書き出した後で判定する） */
    after = (w->last_text_char != SIZE_MAX) && w->last_text_underscore;

    begin = w->out->len;
    err = append_content(w, data, len);
    if (err != AMARK_OK)
    {
        return err;
    }

    /* 以下の判定は実際に書いたバイト列（範囲のエスケープの '\' を含む）で行う */
    written = w->out->data + begin;
    len = w->out->len - begin;

    w->wrote_any = true;
    w->line = AMARK_MD_LINE_CONTENT;
    w->marker_tail = w->out->len;
    w->column += count_columns(written, len);
    note_content(w, written, len);

    w->last_text_char = SIZE_MAX;
    if (is_text)
    {
        /* 最後の文字の先頭バイトまで遡る（UTF-8 の 1 文字は高々 4 バイト） */
        last = len - 1;
        while ((last > 0) && ((len - last) < 4) && ((((unsigned char)written[last]) & 0xC0u) == 0x80u))
        {
            --last;
        }

        w->last_text_char = begin + last;

        /*
         * 組み込みの text は `\` を必ず前置するため、1 回の書き込みの中の `_` は、前置の 2 バイトの組（`\_`）の
         * 後ろでなければ前置せずに書いた `_`。範囲のエスケープが `_` に前置した場合は前置せずに書いた `_` でない
         */
        w->after_underscore = (last > 0) ? ((written[last - 1] == '_') && !escaped_byte(w, '_')) : after;
        w->last_text_underscore = (written[last] == '_') && ((last == 0) || (written[last - 1] != '\\'));
    }

    if (!check_wrap)
    {
        return AMARK_OK;
    }

    return wrap(w);
}

void amark_md_writer_init(amark_md_writer_t *w, amark_buffer_t *out, size_t wrap_width)
{
    w->out = out;
    w->start = out->len;
    w->wrote_any = false;
    w->line = AMARK_MD_LINE_START;
    w->pending = 0;
    w->marker_tail = out->len;
    w->column = 0;
    w->line_bullets = 0;
    w->begin_content = true;
    amark_buffer_init(&w->prefix);
    w->prefix_ends = NULL;
    w->prefix_depth = 0;
    w->prefix_cap = 0;
    w->wrap_width = wrap_width;
    w->break_at = SIZE_MAX;
    w->last_text_char = SIZE_MAX;
    w->last_text_underscore = false;
    w->after_underscore = false;
    w->entity_next_text_char = false;
    amark_buffer_init(&w->scratch);
    w->escape_bytes[0] = 0;
    w->escape_bytes[1] = 0;
    w->single_line = false;
}

void amark_md_writer_deinit(amark_md_writer_t *w)
{
    amark_buffer_deinit(&w->prefix);
    amark_free(w->prefix_ends);
    w->prefix_ends = NULL;
    w->prefix_depth = 0;
    w->prefix_cap = 0;
    amark_buffer_deinit(&w->scratch);
}

amark_error_t amark_md_writer_content(amark_md_writer_t *w, const char *data, size_t len)
{
    return put(w, data, len, false, true);
}

amark_error_t amark_md_writer_text(amark_md_writer_t *w, const char *data, size_t len)
{
    w->entity_next_text_char = false;
    return put(w, data, len, true, true);
}

amark_error_t amark_md_writer_break_space(amark_md_writer_t *w)
{
    amark_error_t err;

    w->entity_next_text_char = false;

    /* 空白だけでは折り返さない（次の内容が幅を超えたときにこの候補で折り返す） */
    err = put(w, " ", 1, true, false);
    if (err != AMARK_OK)
    {
        return err;
    }

    w->break_at = w->out->len - 1;
    return AMARK_OK;
}

amark_error_t amark_md_writer_marker(amark_md_writer_t *w, const char *data, size_t len)
{
    amark_error_t err;
    size_t i;

    if (len == 0)
    {
        return AMARK_OK;
    }

    if (data == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    w->last_text_char = SIZE_MAX;
    w->entity_next_text_char = false;

    err = begin_write(w);
    if (err != AMARK_OK)
    {
        return err;
    }

    err = amark_buffer_append(w->out, data, len);
    if (err != AMARK_OK)
    {
        return err;
    }

    for (i = 0; i < len; ++i)
    {
        if (data[i] == '-')
        {
            w->line_bullets |= AMARK_MD_BULLET_DASH;
        }
        else if (data[i] == '*')
        {
            w->line_bullets |= AMARK_MD_BULLET_STAR;
        }
        else if (data[i] == '+')
        {
            w->line_bullets |= AMARK_MD_BULLET_PLUS;
        }
    }

    w->wrote_any = true;
    w->line = AMARK_MD_LINE_MARKERS;
    w->column += count_columns(data, len);
    w->begin_content = true;
    return AMARK_OK;
}

amark_error_t amark_md_writer_raw(amark_md_writer_t *w, const char *data, size_t len)
{
    amark_error_t err;
    const char *end;
    const char *nl;
    size_t seg;

    if (len == 0)
    {
        return AMARK_OK;
    }

    if (data == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    w->last_text_char = SIZE_MAX;
    w->entity_next_text_char = false;

    err = flush(w);
    if (err != AMARK_OK)
    {
        return err;
    }

    end = data + len;
    while (data < end)
    {
        nl = (const char *)memchr(data, '\n', (size_t)(end - data));
        seg = (nl == NULL) ? (size_t)(end - data) : (size_t)(nl - data);

        if (seg > 0)
        {
            err = put(w, data, seg, false, true);
            if (err != AMARK_OK)
            {
                return err;
            }
        }

        if (nl == NULL)
        {
            break;
        }

        err = line_end(w);
        if (err != AMARK_OK)
        {
            return err;
        }

        data = nl + 1;
    }

    return AMARK_OK;
}

amark_error_t amark_md_writer_newline(amark_md_writer_t *w)
{
    amark_error_t err;

    w->entity_next_text_char = false;

    err = flush(w);
    if (err != AMARK_OK)
    {
        return err;
    }

    return line_end(w);
}

void amark_md_writer_ensure(amark_md_writer_t *w, int blank_lines)
{
    if (blank_lines <= 1)
    {
        if ((w->line == AMARK_MD_LINE_CONTENT) && (w->pending < 1))
        {
            w->pending = 1;
            w->last_text_char = SIZE_MAX;
        }

        return;
    }

    if ((!w->wrote_any) || (w->line == AMARK_MD_LINE_MARKERS))
    {
        return;
    }

    if (w->line == AMARK_MD_LINE_CONTENT)
    {
        w->pending = 2;
    }
    else if (w->pending < 1)
    {
        w->pending = 1;
    }

    w->last_text_char = SIZE_MAX;
}

void amark_md_writer_separate(amark_md_writer_t *w, int blank_lines)
{
    if (blank_lines <= 1)
    {
        if ((w->line != AMARK_MD_LINE_START) && (w->pending < 1))
        {
            w->pending = 1;
            w->last_text_char = SIZE_MAX;
        }

        return;
    }

    if (!w->wrote_any)
    {
        return;
    }

    if (w->line != AMARK_MD_LINE_START)
    {
        w->pending = 2;
    }
    else if (w->pending < 1)
    {
        w->pending = 1;
    }

    w->last_text_char = SIZE_MAX;
}

amark_error_t amark_md_writer_flush_end(amark_md_writer_t *w, bool block_root)
{
    w->pending = 0;

    if (block_root && (w->line != AMARK_MD_LINE_START))
    {
        return line_end(w);
    }

    return AMARK_OK;
}

amark_error_t amark_md_writer_push_prefix(amark_md_writer_t *w, amark_slice_t prefix)
{
    amark_error_t err;
    size_t new_cap;
    size_t *ends;

    if ((prefix.len > 0) && (prefix.data == NULL))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    if ((prefix.len > 0) && (memchr(prefix.data, '\n', prefix.len) != NULL))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    if (w->prefix_depth == w->prefix_cap)
    {
        if (w->prefix_cap == 0)
        {
            new_cap = AMARK_MD_PREFIX_INITIAL_CAP;
        }
        else
        {
            if (w->prefix_cap > ((SIZE_MAX / 2) / sizeof(size_t)))
            {
                return AMARK_ERROR_OVERFLOW;
            }

            new_cap = w->prefix_cap * 2;
        }

        ends = (size_t *)amark_realloc(w->prefix_ends, new_cap * sizeof(size_t));
        if (ends == NULL)
        {
            return AMARK_ERROR_NO_MEMORY;
        }

        w->prefix_ends = ends;
        w->prefix_cap = new_cap;
    }

    err = amark_buffer_append(&w->prefix, prefix.data, prefix.len);
    if (err != AMARK_OK)
    {
        return err;
    }

    w->prefix_ends[w->prefix_depth] = w->prefix.len;
    ++w->prefix_depth;
    return AMARK_OK;
}

amark_error_t amark_md_writer_pop_prefix(amark_md_writer_t *w, size_t min_depth)
{
    if (w->prefix_depth <= min_depth)
    {
        return AMARK_ERROR_INVALID_STATE;
    }

    amark_md_writer_restore_prefix(w, w->prefix_depth - 1);
    return AMARK_OK;
}

void amark_md_writer_restore_prefix(amark_md_writer_t *w, size_t depth)
{
    if (depth >= w->prefix_depth)
    {
        return;
    }

    w->prefix_depth = depth;
    (void)amark_buffer_truncate(&w->prefix, (depth == 0) ? 0 : w->prefix_ends[depth - 1]);
}

amark_error_t amark_md_writer_entity(amark_md_writer_t *w, uint32_t cp)
{
    char text[16];
    char digits[10];
    size_t n = 0;
    size_t len = 0;

    do
    {
        digits[n++] = (char)('0' + (cp % 10u));
        cp /= 10u;
    } while (cp > 0);

    text[len++] = '&';
    text[len++] = '#';
    while (n > 0)
    {
        text[len++] = digits[--n];
    }

    text[len++] = ';';

    w->entity_next_text_char = false;
    return put(w, text, len, false, true);
}

amark_error_t amark_md_writer_replace_last_text_char(amark_md_writer_t *w)
{
    amark_slice_t rest;
    uint32_t cp;
    size_t consumed;
    size_t removed;
    size_t pos = w->last_text_char;
    bool underscore;
    amark_error_t err;

    if ((pos == SIZE_MAX) || (pos < w->start) || (pos >= w->out->len))
    {
        return AMARK_OK;
    }

    rest.data = w->out->data + pos;
    rest.len = w->out->len - pos;
    if ((amark_utf8_decode(rest, &cp, &consumed) != AMARK_OK) || (consumed != rest.len))
    {
        /* 不正な UTF-8 はパーサと同じく U+FFFD として扱い、末尾までを 1 つの参照に置き換える */
        cp = 0xFFFDu;
    }

    /* 直前の前置しない単語内の `_` は、参照（句読点）の前で区切りとして働かないよう一緒に書き直す */
    underscore = w->after_underscore && (pos > w->start) && (w->out->data[pos - 1] == '_');
    if (underscore)
    {
        --pos;
    }

    removed = count_columns(w->out->data + pos, w->out->len - pos);
    w->column = (w->column > removed) ? (w->column - removed) : 0;
    (void)amark_buffer_truncate(w->out, pos);
    w->marker_tail = pos;
    w->last_text_char = SIZE_MAX;

    /* 置き換えた文字が折り返し候補の空白なら、その候補は消えたので無効にする */
    if ((w->break_at != SIZE_MAX) && (w->break_at >= pos))
    {
        w->break_at = SIZE_MAX;
    }

    if (underscore)
    {
        err = put(w, "\\_", 2, false, true);
        if (err != AMARK_OK)
        {
            return err;
        }
    }

    return amark_md_writer_entity(w, cp);
}
