/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 入力の読み取り: 分割入力の連結、行末の正規化（LF、CR LF、単独の CR）、NUL と不正な UTF-8 の置換、
 * 先頭の BOM の除去、行の取り出し。
 *
 * 断片は未処理バッファに連結し、行末が見つかった行だけを正規化する。行末（LF と CR）は ASCII で
 * 多バイト文字の一部にならないため、断片の末尾で途切れた多バイト文字は行が完成するまで自然に
 * 保留される。断片の末尾の CR は、次のバイトが LF かどうか分かるまで（次の断片か終了まで）行を
 * 確定しない。行末の探索は scanned から再開し、各入力バイトを定数回だけ読む。行が尽きたら消費済みの
 * 分を前詰めし、未処理バッファには未完成の 1 行だけが残る。
 */
#include "parser/parser_internal.h"

#include <amark/utf8.h>

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* UTF-8 のバイト順マーク U+FEFF */
static const char amark_input_reader_bom[3] = {'\xEF', '\xBB', '\xBF'};

/* 置換文字 U+FFFD の UTF-8 表現 */
static const char amark_input_reader_fffd[3] = {'\xEF', '\xBF', '\xBD'};

void amark_input_reader_init(amark_input_reader_t *reader)
{
    amark_buffer_init(&reader->pending);
    reader->pos = 0;
    reader->scanned = 0;
    reader->bom_checked = false;
    amark_buffer_init(&reader->line);
}

void amark_input_reader_deinit(amark_input_reader_t *reader)
{
    amark_buffer_deinit(&reader->pending);
    amark_buffer_deinit(&reader->line);
    amark_input_reader_init(reader);
}

void amark_input_reader_reset(amark_input_reader_t *reader)
{
    amark_input_reader_deinit(reader);
}

/* 消費済みの [0, pos) を取り除き、未消費の分を先頭へ詰める。確保しないので失敗しない */
static void amark_input_reader_compact(amark_input_reader_t *reader)
{
    size_t rest;

    if (reader->pos == 0)
    {
        return;
    }

    rest = reader->pending.len - reader->pos;
    if (rest > 0)
    {
        memmove(reader->pending.data, reader->pending.data + reader->pos, rest);
    }

    (void)amark_buffer_truncate(&reader->pending, rest); /* rest <= len なので失敗しない */
    reader->scanned -= reader->pos;
    reader->pos = 0;
}

amark_error_t amark_input_reader_push(amark_input_reader_t *reader, const char *data, size_t len)
{
    if ((len > 0) && (data == NULL))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    if (len == 0)
    {
        return AMARK_OK;
    }

    /* 前詰めは未消費の入力を変えないので、追記の確保に失敗しても未消費の入力は呼び出し前と同じ */
    amark_input_reader_compact(reader);

    return amark_buffer_append(&reader->pending, data, len);
}

/*
 * 入力全体の先頭の BOM を判定する。先頭 3 バイトが揃うまで（at_end でなければ）保留し、*decided を
 * false にする。BOM なら未消費の先頭から 3 バイトを除く。揃わずに終わった接頭辞は通常のバイトとして残す
 */
static void amark_input_reader_check_bom(amark_input_reader_t *reader, bool at_end, bool *decided)
{
    size_t avail = reader->pending.len - reader->pos;
    size_t n = (avail < sizeof(amark_input_reader_bom)) ? avail : sizeof(amark_input_reader_bom);

    *decided = true;
    if ((n > 0) && (memcmp(reader->pending.data + reader->pos, amark_input_reader_bom, n) != 0))
    {
        reader->bom_checked = true;
        return;
    }

    if (n == sizeof(amark_input_reader_bom))
    {
        reader->pos += n;
        if (reader->scanned < reader->pos)
        {
            reader->scanned = reader->pos;
        }

        reader->bom_checked = true;
        return;
    }

    /* BOM の接頭辞（空を含む）。終了なら BOM ではないと確定し、そうでなければ次の断片を待つ */
    if (at_end)
    {
        reader->bom_checked = true;
        return;
    }

    *decided = false;
}

/*
 * src を正規化して reader->line に書く。NUL と不正な UTF-8 の最大部分列（amark_utf8_decode の基準）を
 * U+FFFD 1 つに置き換え、妥当な部分は連続した区間ごとにまとめて追記する
 */
static amark_error_t amark_input_reader_normalize(amark_input_reader_t *reader, const char *src, size_t len)
{
    size_t run = 0; /* 妥当なバイトの区間の先頭 */
    size_t i = 0;
    amark_error_t err;

    amark_buffer_clear(&reader->line);

    while (i < len)
    {
        unsigned char c = (unsigned char)src[i];
        size_t bad;

        if ((c != 0) && (c < 0x80u))
        {
            i++;
            continue;
        }

        if (c == 0)
        {
            bad = 1;
        }
        else
        {
            uint32_t cp;
            size_t consumed;

            if (amark_utf8_decode(amark_slice_make(src + i, len - i), &cp, &consumed) == AMARK_OK)
            {
                i += consumed;
                continue;
            }

            bad = consumed;
        }

        err = amark_buffer_append(&reader->line, src + run, i - run);
        if (err)
        {
            return err;
        }

        err = amark_buffer_append(&reader->line, amark_input_reader_fffd, sizeof(amark_input_reader_fffd));
        if (err)
        {
            return err;
        }

        i += bad;
        run = i;
    }

    return amark_buffer_append(&reader->line, src + run, len - run);
}

amark_error_t amark_input_reader_next_line(amark_input_reader_t *reader, bool at_end, amark_slice_t *line,
                                           bool *has_line)
{
    const char *data;
    size_t len;
    size_t i;
    size_t end;  /* 行の内容の終わり（行末を含まない） */
    size_t next; /* 行末の次の位置 */
    bool found = false;
    amark_error_t err;

    *has_line = false;

    if (!reader->bom_checked)
    {
        bool decided;

        amark_input_reader_check_bom(reader, at_end, &decided);
        if (!decided)
        {
            return AMARK_OK;
        }
    }

    data = reader->pending.data;
    len = reader->pending.len;
    end = len;
    next = len;

    for (i = reader->scanned; i < len; i++)
    {
        if (data[i] == '\n')
        {
            end = i;
            next = i + 1;
            found = true;
            break;
        }

        if (data[i] == '\r')
        {
            if ((i + 1) < len)
            {
                end = i;
                next = (data[i + 1] == '\n') ? (i + 2) : (i + 1);
                found = true;
            }
            else if (at_end)
            {
                end = i;
                next = i + 1;
                found = true;
            }

            /* 断片の末尾の CR は次の断片を待つ。scanned は CR の位置に留め、次回そこから探す */
            break;
        }
    }

    if (!found)
    {
        reader->scanned = i;

        /* 行末のない最後の行は終了時に 1 行として返す。空の残りは行にしない */
        if (!at_end || (reader->pos == len))
        {
            amark_input_reader_compact(reader);
            return AMARK_OK;
        }
    }

    err = amark_input_reader_normalize(reader, data + reader->pos, end - reader->pos);
    if (err)
    {
        return err;
    }

    reader->pos = next;
    reader->scanned = next;

    /* 空の行で領域がまだなければ静的な空文字列を返し、data を常に NULL でなく NUL 終端にする */
    *line = amark_slice_make((reader->line.data != NULL) ? reader->line.data : "", reader->line.len);
    *has_line = true;

    return AMARK_OK;
}
