/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 符号化（MarkdownEscape）: text の文脈依存のエスケープ、リンク先・title・info string の書式、コードスパンの
 * バッククォートの数と両側の空白、フェンスの文字と長さ、オートリンクの形の判定。出力は行の書き出し部
 * （Writer）を通してだけ行う。
 *
 * そのまま書くバイトの連続はまとめて 1 回で書き、エスケープ（`\` の前置）と数値文字参照の位置でだけ区切る。
 * 判定は ASCII のバイトだけで行い、非 ASCII のバイトはそのまま書く。text では、表がそのまま書く文字に、レンダラに
 * 登録したテキストのエスケープ（amark_markdown_renderer_add_text_escaper）を適用する。
 */
#include "markdown/markdown_internal.h"

#include <amark/error.h>
#include <amark/node.h>
#include <amark/slice.h>
#include <amark/utf8.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* バッククォートの並びの長さを調べる窓の幅（1 回の走査で調べる長さの数） */
#define AMARK_MD_TICK_WINDOW 64u

/* オートリンクのスキームの長さの範囲 */
#define AMARK_MD_SCHEME_MIN 2u
#define AMARK_MD_SCHEME_MAX 32u

/* メールアドレスのドメインのラベルの最大長 */
#define AMARK_MD_LABEL_MAX 63u

/* 書き出しの種類: 組み込みの text として書くか、内容（リンク先・title・info）として書くか */
typedef struct md_out
{
    amark_md_writer_t *w;
    bool is_text;
} md_out_t;

static bool is_digit(unsigned char c)
{
    return (c >= '0') && (c <= '9');
}

static bool is_alpha(unsigned char c)
{
    return ((c >= 'a') && (c <= 'z')) || ((c >= 'A') && (c <= 'Z'));
}

static bool is_alnum(unsigned char c)
{
    return is_alpha(c) || is_digit(c);
}

/* 空白またはタブ */
static bool is_blank(unsigned char c)
{
    return (c == ' ') || (c == '\t');
}

/* 制御文字（0x00–0x1F のタブ以外と 0x7F） */
static bool is_control(unsigned char c)
{
    return ((c < 0x20u) && (c != '\t')) || (c == 0x7Fu);
}

/* data[i] の `&` が文字参照として解釈されうるか（直後が ASCII 英数字または `#`） */
static bool amp_starts_reference(const char *data, size_t len, size_t i)
{
    return ((i + 1) < len) && (is_alnum((unsigned char)data[i + 1]) || (data[i + 1] == '#'));
}

/* そのまま書く連続を書く */
static amark_error_t out_plain(const md_out_t *out, const char *data, size_t len)
{
    if (len == 0)
    {
        return AMARK_OK;
    }

    if (out->is_text)
    {
        return amark_md_writer_text(out->w, data, len);
    }

    return amark_md_writer_content(out->w, data, len);
}

/* `\` を前置して c を書く */
static amark_error_t out_escaped(const md_out_t *out, char c)
{
    char pair[2];

    pair[0] = '\\';
    pair[1] = c;
    return out_plain(out, pair, 2);
}

/*
 * text のエスケープ表の 1 文字の扱い: 0 はそのまま、1 は `\` の前置、2 は数値文字参照、3 は折り返し候補の空白。
 * at_start は行の内容の先頭、after_digits は行の内容の先頭から数字だけが続いた直後
 */
#define MD_TEXT_PLAIN 0
#define MD_TEXT_ESCAPE 1
#define MD_TEXT_ENTITY 2
#define MD_TEXT_BREAK 3

/*
 * text_action の flags に加える text の前の出力の判定（公開の flags と重ならない。amark_md_escape_text が Writer の
 * 状態から求める）: 直前に組み込みの text が書いた文字が ASCII 英数字か（先頭の `_` は単語内）、空白・タブでないか
 * （先頭の空白は折り返し候補）
 */
#define MD_AFTER_ALNUM 0x100u
#define MD_AFTER_WORD 0x200u

static int text_action(const amark_markdown_context_t *ctx, const char *data, size_t len, size_t i, unsigned flags,
                       bool at_start, bool after_digits)
{
    unsigned char c = (unsigned char)data[i];
    bool last = (i + 1) == len;
    unsigned char next;

    if (is_control(c))
    {
        return MD_TEXT_ENTITY;
    }

    switch (c)
    {
    case ' ':
    case '\t':
        if (at_start || (last && ((flags & AMARK_MD_ESCAPE_LINE_END) != 0)))
        {
            return MD_TEXT_ENTITY;
        }

        /*
         * 折り返し候補: 前後の文字が空白でない単一の空白で、直後が行頭で意味を持つ文字・数字でない（8.4）。text の
         * 端では前後の出力の判定（MD_AFTER_WORD、AMARK_MD_ESCAPE_BEFORE_WORD）を使う
         */
        if (ctx->wrap_enabled && (c == ' ') &&
            ((i > 0) ? !is_blank((unsigned char)data[i - 1]) : ((flags & MD_AFTER_WORD) != 0)))
        {
            if (last)
            {
                return ((flags & AMARK_MD_ESCAPE_BEFORE_WORD) != 0) ? MD_TEXT_BREAK : MD_TEXT_PLAIN;
            }

            next = (unsigned char)data[i + 1];
            if (!is_blank(next) && !is_digit(next) && (strchr("-+=#>~", (int)next) == NULL))
            {
                return MD_TEXT_BREAK;
            }
        }

        return MD_TEXT_PLAIN;

    case '\\':
    case '`':
    case '*':
    case '[':
    case ']':
    case '<':
        return MD_TEXT_ESCAPE;

    case '_':
        /* 単語内（前後が ASCII 英数字）ならそのまま。text の端では前後の出力の判定を使う */
        if (((i > 0) ? is_alnum((unsigned char)data[i - 1]) : ((flags & MD_AFTER_ALNUM) != 0)) &&
            (last ? ((flags & AMARK_MD_ESCAPE_BEFORE_ALNUM) != 0) : is_alnum((unsigned char)data[i + 1])))
        {
            return MD_TEXT_PLAIN;
        }

        return MD_TEXT_ESCAPE;

    case '!':
        if ((!last && (data[i + 1] == '[')) || (last && ((flags & AMARK_MD_ESCAPE_BEFORE_LINK) != 0)))
        {
            return MD_TEXT_ESCAPE;
        }

        return MD_TEXT_PLAIN;

    case '&':
        /*
         * text の末尾の `&` は後に続く出力が参照を作りうるため、行末か、後の出力が参照を続けられない文字で始まる
         * とき（AMARK_MD_ESCAPE_AMP_PLAIN）でなければ前置する。text の中の `&` と同じく、実際に後に書く文字だけで
         * 決めるため、text が 1 つにつながった再パースの木でも同じ判定になる（9.3）
         */
        if (last)
        {
            return ((flags & (AMARK_MD_ESCAPE_LINE_END | AMARK_MD_ESCAPE_AMP_PLAIN)) != 0) ? MD_TEXT_PLAIN
                                                                                           : MD_TEXT_ESCAPE;
        }

        return amp_starts_reference(data, len, i) ? MD_TEXT_ESCAPE : MD_TEXT_PLAIN;

    case '#':
        return (at_start || ctx->in_atx_heading) ? MD_TEXT_ESCAPE : MD_TEXT_PLAIN;

    case '>':
    case '-':
    case '+':
    case '=':
    case '~':
        return at_start ? MD_TEXT_ESCAPE : MD_TEXT_PLAIN;

    case '.':
    case ')':
        return after_digits ? MD_TEXT_ESCAPE : MD_TEXT_PLAIN;

    default:
        return MD_TEXT_PLAIN;
    }
}

/*
 * そのまま書く text[i] を、レンダラに登録したテキストのエスケープで前置するか。対象の文字の和集合にない文字は
 * 判定関数を呼ばない。登録順に調べ、判定関数がない登録か、判定関数が真を返す登録があれば前置する
 */
static bool escaper_wants(const amark_markdown_context_t *ctx, amark_slice_t text, size_t i, bool line_start)
{
    const amark_markdown_renderer_t *renderer = ctx->renderer;
    const amark_md_text_escaper_t *escaper;
    unsigned char c = (unsigned char)text.data[i];
    uint64_t bit;
    size_t k;

    if (c >= 0x80u)
    {
        return false;
    }

    bit = ((uint64_t)1u) << (c & 63u);
    if ((renderer->escaper_chars[c >> 6] & bit) == 0)
    {
        return false;
    }

    for (k = 0; k < renderer->escaper_count; ++k)
    {
        escaper = &renderer->escapers[k];
        if (((escaper->chars[c >> 6] & bit) != 0) &&
            ((escaper->decide == NULL) || escaper->decide(text, i, line_start, escaper->user_data)))
        {
            return true;
        }
    }

    return false;
}

void amark_md_escape_text_edges(const amark_markdown_context_t *ctx, amark_slice_t text, unsigned flags, bool at_start,
                                amark_md_gap_t *gap)
{
    uint32_t cp;
    size_t consumed;
    size_t last;
    int action;

    gap->empty = false;
    gap->single = false;
    gap->first_ok = false;
    gap->last_ok = false;
    gap->first = AMARK_MD_CLASS_PUNCT;
    gap->last = AMARK_MD_CLASS_PUNCT;
    if ((text.len == 0) || (text.data == NULL))
    {
        gap->empty = true;
        return;
    }

    /* 最初の文字: そのまま書くならその分類（不正な UTF-8 は U+FFFD としてその他）、前置・参照なら句読点 */
    (void)amark_utf8_decode(text, &cp, &consumed);
    gap->single = consumed == text.len;
    if (text_action(ctx, text.data, text.len, 0, flags, at_start, false) == MD_TEXT_PLAIN)
    {
        gap->first = amark_md_classify(cp);
        gap->first_ok = gap->first != AMARK_MD_CLASS_PUNCT;
    }

    /*
     * 最後の文字: 折り返し候補の空白もそのまま書く文字と同じ。直前にそのまま書く単語内の `_` があっても置き換え
     * られる（Writer が置き換えるときにその `_` を前置する）
     */
    (void)amark_utf8_decode_previous(text, text.len, &cp, &consumed);
    last = text.len - consumed;
    action = text_action(ctx, text.data, text.len, last, flags, at_start && (last == 0), false);
    if ((action == MD_TEXT_PLAIN) || (action == MD_TEXT_BREAK))
    {
        gap->last = amark_md_classify(cp);
        gap->last_ok = gap->last != AMARK_MD_CLASS_PUNCT;
    }
}

amark_error_t amark_md_escape_text(amark_markdown_context_t *ctx, amark_slice_t text, unsigned flags)
{
    amark_md_writer_t *w = &ctx->writer;
    md_out_t out;
    amark_error_t err;
    uint32_t cp;
    size_t consumed;
    size_t run;
    size_t i = 0;
    bool at_start;
    bool after_digits;
    bool line_start;
    bool escape_underscore = false;
    unsigned char c;
    int action;

    if (text.len == 0)
    {
        return AMARK_OK;
    }

    if (text.data == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    out.w = w;
    out.is_text = true;

    /*
     * 行の内容の先頭: 保留の区切りがあれば次の書き込みは新しい行の先頭。そうでなければ行頭か印だけの行。
     * Writer の begin_content は数字の間も真のままなので、内容のある行で真なら数字だけが続いた直後
     */
    at_start = (w->pending > 0) || (w->begin_content && (w->line != AMARK_MD_LINE_CONTENT));
    after_digits = (w->pending == 0) && w->begin_content && (w->line == AMARK_MD_LINE_CONTENT);

    /*
     * 登録したエスケープに渡す「行の内容の先頭になりうるか」: 行の内容の先頭か、直前の出力が折り返し候補の空白
     * （前の text・soft break が書いたもの、または text の中の折り返し候補）で、折り返すとその直後が行頭になる。1 行に
     * 収める範囲（11.12）の中では折り返さないので、候補の直後は行頭にならない
     */
    line_start = at_start || (!w->single_line && (w->pending == 0) && (w->break_at != SIZE_MAX) &&
                              ((w->break_at + 1) == w->out->len));

    /*
     * 直前に組み込みの text が書いた文字（同じ行の出力の末尾）。text の端の `_` と空白の判定を、隣接する text が
     * つながった木と同じにする
     */
    flags &= ~(MD_AFTER_ALNUM | MD_AFTER_WORD);
    if ((w->pending == 0) && (w->last_text_char != SIZE_MAX))
    {
        c = (unsigned char)w->out->data[w->last_text_char];
        flags |= is_alnum(c) ? MD_AFTER_ALNUM : 0u;
        flags |= is_blank(c) ? 0u : MD_AFTER_WORD;
    }

    /* 強調の計画が求めた場合は最初の文字を表に関係なく数値文字参照で書く */
    if (w->entity_next_text_char)
    {
        if (amark_utf8_decode(text, &cp, &consumed) == AMARK_ERROR_INVALID_ARGUMENT)
        {
            return AMARK_ERROR_INVALID_ARGUMENT;
        }

        err = amark_md_writer_entity(w, cp);
        if (err != AMARK_OK)
        {
            return err;
        }

        i = consumed;
        at_start = false;
        after_digits = false;
        line_start = false;

        /* 直後の単語内の `_` は参照の `;` の後で区切りとして働きうるため前置する */
        escape_underscore = (i < text.len) && (text.data[i] == '_');
    }

    run = i;
    for (; i < text.len; ++i)
    {
        action = text_action(ctx, text.data, text.len, i, flags, at_start, after_digits);
        if (escape_underscore)
        {
            action = MD_TEXT_ESCAPE;
            escape_underscore = false;
        }
        else if ((action == MD_TEXT_PLAIN) && escaper_wants(ctx, text, i, line_start))
        {
            /* 組み込みの表がそのまま書く文字だけを登録のエスケープの対象にする（二重に前置しない） */
            action = MD_TEXT_ESCAPE;
        }

        line_start = action == MD_TEXT_BREAK;

        if (is_digit((unsigned char)text.data[i]) && (at_start || after_digits))
        {
            after_digits = true;
        }
        else
        {
            after_digits = false;
        }

        at_start = false;

        if (action == MD_TEXT_PLAIN)
        {
            continue;
        }

        err = out_plain(&out, text.data + run, i - run);
        if (err != AMARK_OK)
        {
            return err;
        }

        run = i + 1;

        if (action == MD_TEXT_ESCAPE)
        {
            err = out_escaped(&out, text.data[i]);
        }
        else if (action == MD_TEXT_ENTITY)
        {
            err = amark_md_writer_entity(w, (uint32_t)(unsigned char)text.data[i]);
        }
        else
        {
            err = amark_md_writer_break_space(w);
        }

        if (err != AMARK_OK)
        {
            return err;
        }
    }

    return out_plain(&out, text.data + run, text.len - run);
}

/*
 * 内容として 1 バイトずつ書く共通部。escape_set のバイトと文字参照になりうる `&` に `\` を前置し、制御文字
 * （entity_tab が真ならタブも）と、entity_edges が真なら先頭と末尾の空白・タブを数値文字参照にする
 */
static amark_error_t write_field(amark_md_writer_t *w, amark_slice_t field, const char *escape_set, bool entity_tab,
                                 bool entity_edges)
{
    md_out_t out;
    amark_error_t err;
    size_t run = 0;
    size_t i;
    unsigned char c;
    bool entity;

    if ((field.len > 0) && (field.data == NULL))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    out.w = w;
    out.is_text = false;

    for (i = 0; i < field.len; ++i)
    {
        c = (unsigned char)field.data[i];
        entity = is_control(c) || (entity_tab && (c == '\t')) ||
                 (entity_edges && is_blank(c) && ((i == 0) || ((i + 1) == field.len)));

        if (!entity && (c != 0) && (strchr(escape_set, (int)c) == NULL) &&
            ((c != '&') || !amp_starts_reference(field.data, field.len, i)))
        {
            continue;
        }

        err = out_plain(&out, field.data + run, i - run);
        if (err != AMARK_OK)
        {
            return err;
        }

        run = i + 1;
        err = entity ? amark_md_writer_entity(w, (uint32_t)c) : out_escaped(&out, (char)c);
        if (err != AMARK_OK)
        {
            return err;
        }
    }

    return out_plain(&out, field.data + run, field.len - run);
}

amark_error_t amark_md_escape_url(amark_md_writer_t *w, amark_slice_t url)
{
    amark_error_t err;
    bool angle = url.len == 0;
    size_t i;

    if ((url.len > 0) && (url.data == NULL))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    for (i = 0; (i < url.len) && !angle; ++i)
    {
        angle = (((unsigned char)url.data[i]) <= 0x20u) || (((unsigned char)url.data[i]) == 0x7Fu);
    }

    if (!angle)
    {
        /* 囲まない形（5.8）: 括弧・`\`・山括弧と文字参照になりうる `&` を前置する */
        return write_field(w, url, "()\\<>", false, false);
    }

    /* 山括弧の形（5.7）: 中の `<` `>` `\` と文字参照になりうる `&` を前置し、改行・制御文字は参照にする */
    err = amark_md_writer_content(w, "<", 1);
    if (err == AMARK_OK)
    {
        err = write_field(w, url, "<>\\", true, false);
    }

    if (err == AMARK_OK)
    {
        err = amark_md_writer_content(w, ">", 1);
    }

    return err;
}

amark_error_t amark_md_escape_title(amark_md_writer_t *w, amark_slice_t title)
{
    amark_error_t err;

    /* `"` で囲み、`"` `\` と文字参照になりうる `&` を前置し、改行・制御文字は参照にする（5.9） */
    err = amark_md_writer_content(w, "\"", 1);
    if (err == AMARK_OK)
    {
        err = write_field(w, title, "\"\\", false, false);
    }

    if (err == AMARK_OK)
    {
        err = amark_md_writer_content(w, "\"", 1);
    }

    return err;
}

amark_error_t amark_md_escape_info(amark_md_writer_t *w, amark_slice_t info)
{
    /* `\` と文字参照になりうる `&` を前置し、改行・制御文字と先頭・末尾の空白は参照にする（5.10） */
    return write_field(w, info, "\\", false, true);
}

/* コードスパンの内容で空白として扱う文字（改行は空白として書く） */
static bool is_code_space(unsigned char c)
{
    return (c == ' ') || (c == '\n') || (c == '\r');
}

size_t amark_md_code_ticks(amark_slice_t literal, bool *pad)
{
    uint64_t seen;
    size_t base = 1;
    size_t i;
    size_t run;
    size_t n;
    bool only_space = true;

    *pad = false;
    if ((literal.len == 0) || (literal.data == NULL))
    {
        return 1;
    }

    for (i = 0; i < literal.len; ++i)
    {
        if (!is_code_space((unsigned char)literal.data[i]))
        {
            only_space = false;
            break;
        }
    }

    *pad = (literal.data[0] == '`') || (literal.data[literal.len - 1] == '`') ||
           (is_code_space((unsigned char)literal.data[0]) &&
            is_code_space((unsigned char)literal.data[literal.len - 1]) && !only_space);

    /*
     * 内容に現れない最小の長さ: 長さ base..base+63 の窓ごとに 1 回走査し、現れる長さの印を付ける。異なる長さ
     * 1..k が現れるには k(k+1)/2 バイトが要るため、走査の回数は内容の長さの平方根の 1/64 程度に収まる
     */
    for (;;)
    {
        seen = 0;
        i = 0;
        while (i < literal.len)
        {
            if (literal.data[i] != '`')
            {
                ++i;
                continue;
            }

            run = 0;
            while ((i < literal.len) && (literal.data[i] == '`'))
            {
                ++run;
                ++i;
            }

            if ((run >= base) && ((run - base) < AMARK_MD_TICK_WINDOW))
            {
                seen |= ((uint64_t)1u) << (run - base);
            }
        }

        for (n = 0; n < AMARK_MD_TICK_WINDOW; ++n)
        {
            if ((seen & (((uint64_t)1u) << n)) == 0)
            {
                return base + n;
            }
        }

        base += AMARK_MD_TICK_WINDOW;
    }
}

size_t amark_md_fence_len(amark_slice_t literal, amark_slice_t info, char preferred, char *fence_char)
{
    char c = preferred;
    size_t longest = 0;
    size_t run = 0;
    size_t i;

    /* info にバッククォートがあればバッククォートのフェンスは使えない（2.12） */
    if ((c == '`') && (info.len > 0) && (info.data != NULL) && (memchr(info.data, '`', info.len) != NULL))
    {
        c = '~';
    }

    *fence_char = c;

    for (i = 0; (i < literal.len) && (literal.data != NULL); ++i)
    {
        if (literal.data[i] == c)
        {
            ++run;
            if (run > longest)
            {
                longest = run;
            }
        }
        else
        {
            run = 0;
        }
    }

    return (longest < 3) ? 3 : (longest + 1);
}

/* オートリンクの URI（スキーム、`:`、空白・`<`・`>`・制御文字を含まない並び）か */
static bool is_autolink_uri(amark_slice_t url)
{
    size_t i = 0;
    unsigned char c;

    if ((url.len == 0) || !is_alpha((unsigned char)url.data[0]))
    {
        return false;
    }

    while ((i < url.len) && (is_alnum((unsigned char)url.data[i]) || (url.data[i] == '+') || (url.data[i] == '.') ||
                             (url.data[i] == '-')))
    {
        ++i;
    }

    if ((i < AMARK_MD_SCHEME_MIN) || (i > AMARK_MD_SCHEME_MAX) || (i >= url.len) || (url.data[i] != ':'))
    {
        return false;
    }

    for (++i; i < url.len; ++i)
    {
        c = (unsigned char)url.data[i];
        if ((c <= 0x20u) || (c == 0x7Fu) || (c == '<') || (c == '>'))
        {
            return false;
        }
    }

    return true;
}

/* 0.31.2 のメールアドレスの文法（ローカル部 `@` ドメイン。ラベルは英数字で始まり終わる 63 文字以下） */
static bool is_autolink_email(amark_slice_t text)
{
    size_t i = 0;
    size_t label;
    unsigned char c;

    while (i < text.len)
    {
        c = (unsigned char)text.data[i];
        if (!is_alnum(c) && ((c == 0) || (strchr(".!#$%&'*+/=?^_`{|}~-", (int)c) == NULL)))
        {
            break;
        }

        ++i;
    }

    if ((i == 0) || (i >= text.len) || (text.data[i] != '@'))
    {
        return false;
    }

    ++i;
    for (;;)
    {
        label = i;
        while ((i < text.len) && (is_alnum((unsigned char)text.data[i]) || (text.data[i] == '-')))
        {
            ++i;
        }

        if ((i == label) || ((i - label) > AMARK_MD_LABEL_MAX) || (text.data[label] == '-') ||
            (text.data[i - 1] == '-'))
        {
            return false;
        }

        if (i == text.len)
        {
            return true;
        }

        if (text.data[i] != '.')
        {
            return false;
        }

        ++i;
    }
}

bool amark_md_autolink_form(const amark_node_t *link, bool use_autolinks, amark_slice_t *inner)
{
    static const char mailto[] = "mailto:";
    const size_t mailto_len = sizeof(mailto) - 1;
    const amark_node_t *child;
    amark_slice_t url;
    amark_slice_t text;

    if (!use_autolinks || (amark_node_get_type(link) != AMARK_NODE_LINK) || (amark_node_get_title(link).len > 0))
    {
        return false;
    }

    child = amark_node_get_first_child(link);
    if ((child == NULL) || (amark_node_get_next(child) != NULL) || (amark_node_get_type(child) != AMARK_NODE_TEXT))
    {
        return false;
    }

    url = amark_node_get_url(link);
    text = amark_node_get_literal(child);

    if ((text.len == url.len) && (text.len > 0) && (memcmp(text.data, url.data, url.len) == 0) && is_autolink_uri(url))
    {
        *inner = url;
        return true;
    }

    if ((url.len == (mailto_len + text.len)) && (text.len > 0) && (memcmp(url.data, mailto, mailto_len) == 0) &&
        (memcmp(url.data + mailto_len, text.data, text.len) == 0) && is_autolink_email(text))
    {
        *inner = text;
        return true;
    }

    return false;
}
