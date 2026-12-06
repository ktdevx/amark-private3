/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * spec.txt の例の抽出器（tests/support/test_spec_examples.h）。入力を行に分け、例の外・入力・期待 HTML の
 * 3 つの状態を行ごとに遷移させて例を集める。ライブラリのアロケータの計測に混ざらないよう、メモリは
 * C の標準ライブラリの malloc 系で確保する。
 */
/* MSVC の C4996（fopen は安全でない）を /W4 /WX のもとで警告にしない。標準の fopen で十分な用途のため */
#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#  define _CRT_SECURE_NO_WARNINGS
#endif

#include "support/test_spec_examples.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* 例の開始行の先頭（この後に空白と語が 0 個以上続く）と終了行（行末の LF を含まない） */
static const char test_spec_open_line[] = "```````````````````````````````` example";
static const char test_spec_close_line[] = "````````````````````````````````";

/* → （U+2192）の UTF-8 */
static const char test_spec_arrow[] = "\xE2\x86\x92";
#define TEST_SPEC_ARROW_LEN (sizeof(test_spec_arrow) - 1)

/* 行ごとの状態 */
typedef enum test_spec_state
{
    TEST_SPEC_STATE_PROSE,    /* 例の外 */
    TEST_SPEC_STATE_MARKDOWN, /* 開始行から区切りの "." まで */
    TEST_SPEC_STATE_HTML      /* 区切りの "." から終了行まで */
} test_spec_state_t;

/* malloc で伸ばす NUL 終端のバイト列 */
typedef struct test_spec_text
{
    char *data;
    size_t len;
    size_t cap;
} test_spec_text_t;

/* 抽出の途中の状態 */
typedef struct test_spec_parser
{
    test_spec_examples_item_t *items;
    size_t count;
    size_t cap;
    char *section; /* 現在の節名（malloc で確保した NUL 終端の文字列） */
    char *info;    /* 読んでいる例の開始行の語の並び（malloc で確保。例の外では NULL） */
    test_spec_text_t markdown;
    test_spec_text_t html;
} test_spec_parser_t;

/* ---- バイト列 ---- */

/* text の末尾に data（len バイト）を追記し NUL 終端を保つ。確保に失敗すると false */
static bool test_spec_text_append(test_spec_text_t *text, const char *data, size_t len)
{
    if ((text->len + len + 1) > text->cap)
    {
        size_t cap = (text->cap == 0) ? 64 : text->cap;
        char *grown;

        while ((text->len + len + 1) > cap)
        {
            cap *= 2;
        }

        grown = (char *)realloc(text->data, cap);
        if (grown == NULL)
        {
            return false;
        }

        text->data = grown;
        text->cap = cap;
    }

    if (len > 0)
    {
        memcpy(text->data + text->len, data, len);
    }
    text->len += len;
    text->data[text->len] = '\0';

    return true;
}

/* line（len バイト、行末の LF を含む）を、→ をタブに戻して text に追記する */
static bool test_spec_text_append_line(test_spec_text_t *text, const char *line, size_t len)
{
    size_t start = 0;
    size_t i = 0;

    while (i < len)
    {
        if (((len - i) >= TEST_SPEC_ARROW_LEN) && (memcmp(line + i, test_spec_arrow, TEST_SPEC_ARROW_LEN) == 0))
        {
            if (!test_spec_text_append(text, line + start, i - start) || !test_spec_text_append(text, "\t", 1))
            {
                return false;
            }

            i += TEST_SPEC_ARROW_LEN;
            start = i;
        }
        else
        {
            i++;
        }
    }

    return test_spec_text_append(text, line + start, len - start);
}

/* text の中身を NUL 終端の文字列として取り出し（空でも確保する）、text を空に戻す。失敗すると NULL */
static char *test_spec_text_take(test_spec_text_t *text, size_t *len)
{
    char *data;

    if ((text->data == NULL) && !test_spec_text_append(text, "", 0))
    {
        return NULL;
    }

    data = text->data;
    *len = text->len;
    text->data = NULL;
    text->len = 0;
    text->cap = 0;

    return data;
}

/* ---- 抽出 ---- */

/* line（len バイト、LF を含まない）が NUL 終端の expected と全体で一致するか */
static bool test_spec_line_is(const char *line, size_t len, const char *expected)
{
    size_t expected_len = strlen(expected);

    return (len == expected_len) && (memcmp(line, expected, len) == 0);
}

/* c が空白（スペースかタブ）か */
static bool test_spec_is_blank(char c)
{
    return (c == ' ') || (c == '\t');
}

/*
 * line（len バイト、LF を含まない）が例の開始行（test_spec_open_line に空白と語が 0 個以上続く）か。開始行なら
 * 語の並び（前後の空白を除いた残り）の位置と長さを *info と *info_len に書く
 */
static bool test_spec_open_info(const char *line, size_t len, const char **info, size_t *info_len)
{
    size_t open_len = sizeof(test_spec_open_line) - 1;
    size_t start = open_len;
    size_t end = len;

    if ((len < open_len) || (memcmp(line, test_spec_open_line, open_len) != 0))
    {
        return false;
    }

    if ((len > open_len) && !test_spec_is_blank(line[open_len]))
    {
        return false;
    }

    while ((start < end) && test_spec_is_blank(line[start]))
    {
        start++;
    }
    while ((end > start) && test_spec_is_blank(line[end - 1]))
    {
        end--;
    }

    *info = line + start;
    *info_len = end - start;

    return true;
}

/* line（len バイト、LF を含まない）が例の開始行か */
static bool test_spec_line_is_open(const char *line, size_t len)
{
    const char *info;
    size_t info_len;

    return test_spec_open_info(line, len, &info, &info_len);
}

/* data（len バイト）の複製を NUL 終端の文字列で返す。失敗すると NULL */
static char *test_spec_strndup(const char *data, size_t len)
{
    char *copy = (char *)malloc(len + 1);

    if (copy == NULL)
    {
        return NULL;
    }

    if (len > 0)
    {
        memcpy(copy, data, len);
    }
    copy[len] = '\0';

    return copy;
}

/* line（LF を含まない）が見出し（1 個以上の # に空白が続く）なら節名を更新する。確保に失敗すると false */
static bool test_spec_update_section(test_spec_parser_t *parser, const char *line, size_t len)
{
    size_t start = 0;
    size_t end = len;
    char *section;

    while ((start < len) && (line[start] == '#'))
    {
        start++;
    }

    if ((start == 0) || (start == len) || (line[start] != ' '))
    {
        return true;
    }

    while ((start < end) && ((line[start] == ' ') || (line[start] == '\t')))
    {
        start++;
    }
    while ((end > start) && ((line[end - 1] == ' ') || (line[end - 1] == '\t')))
    {
        end--;
    }

    section = test_spec_strndup(line + start, end - start);
    if (section == NULL)
    {
        return false;
    }

    free(parser->section);
    parser->section = section;

    return true;
}

/* 集めた入力と期待 HTML で例を 1 つ確定させる。確保に失敗すると false */
static bool test_spec_finish_example(test_spec_parser_t *parser)
{
    test_spec_examples_item_t *item;

    if (parser->count == parser->cap)
    {
        size_t cap = (parser->cap == 0) ? 16 : (parser->cap * 2);
        test_spec_examples_item_t *grown =
            (test_spec_examples_item_t *)realloc(parser->items, cap * sizeof(test_spec_examples_item_t));

        if (grown == NULL)
        {
            return false;
        }

        parser->items = grown;
        parser->cap = cap;
    }

    item = &parser->items[parser->count];
    memset(item, 0, sizeof(*item));
    item->number = (int)(parser->count + 1);
    item->section = test_spec_strndup(parser->section, strlen(parser->section));
    item->markdown = test_spec_text_take(&parser->markdown, &item->markdown_len);
    item->html = test_spec_text_take(&parser->html, &item->html_len);
    item->info = parser->info;
    parser->info = NULL;

    /* 確保に失敗した項目も数に入れ、後片付けで解放する（free(NULL) は何もしない） */
    parser->count++;

    return (item->section != NULL) && (item->markdown != NULL) && (item->html != NULL) && (item->info != NULL);
}

/* 1 行（line は len バイト、LF を含まない。has_newline は行末に LF があるか）を処理する。失敗で false */
static bool test_spec_process_line(test_spec_parser_t *parser, test_spec_state_t *state, const char *line, size_t len,
                                   bool has_newline)
{
    size_t full_len = len + (has_newline ? 1 : 0);
    const char *info;
    size_t info_len;

    switch (*state)
    {
    case TEST_SPEC_STATE_PROSE:
        if (test_spec_open_info(line, len, &info, &info_len))
        {
            parser->info = test_spec_strndup(info, info_len);
            *state = TEST_SPEC_STATE_MARKDOWN;
            return (parser->info != NULL);
        }

        return test_spec_update_section(parser, line, len);

    case TEST_SPEC_STATE_MARKDOWN:
        if (test_spec_line_is(line, len, "."))
        {
            *state = TEST_SPEC_STATE_HTML;
            return true;
        }

        if (test_spec_line_is(line, len, test_spec_close_line) || test_spec_line_is_open(line, len))
        {
            return false;
        }

        return test_spec_text_append_line(&parser->markdown, line, full_len);

    case TEST_SPEC_STATE_HTML:
        if (test_spec_line_is(line, len, test_spec_close_line))
        {
            *state = TEST_SPEC_STATE_PROSE;
            return test_spec_finish_example(parser);
        }

        if (test_spec_line_is(line, len, ".") || test_spec_line_is_open(line, len))
        {
            return false;
        }

        return test_spec_text_append_line(&parser->html, line, full_len);
    }

    return false;
}

int test_spec_examples_parse(const char *data, size_t len, test_spec_examples_item_t **examples, size_t *count)
{
    test_spec_parser_t parser;
    test_spec_state_t state = TEST_SPEC_STATE_PROSE;
    size_t pos = 0;
    bool ok = true;

    if ((examples == NULL) || (count == NULL) || ((data == NULL) && (len > 0)))
    {
        return -1;
    }

    memset(&parser, 0, sizeof(parser));
    parser.section = test_spec_strndup("", 0);
    ok = (parser.section != NULL);

    while (ok && (pos < len))
    {
        const char *line = data + pos;
        const char *newline = (const char *)memchr(line, '\n', len - pos);
        size_t line_len = (newline != NULL) ? (size_t)(newline - line) : (len - pos);

        ok = test_spec_process_line(&parser, &state, line, line_len, (newline != NULL));
        pos += line_len + ((newline != NULL) ? 1 : 0);
    }

    /* 終了行のない例は書式の誤り */
    if (ok && (state != TEST_SPEC_STATE_PROSE))
    {
        ok = false;
    }

    free(parser.section);
    free(parser.info);
    free(parser.markdown.data);
    free(parser.html.data);

    if (!ok)
    {
        test_spec_examples_free(parser.items, parser.count);
        return -1;
    }

    if (parser.count == 0)
    {
        free(parser.items);
        parser.items = NULL;
    }

    *examples = parser.items;
    *count = parser.count;

    return 0;
}

int test_spec_examples_load(const char *path, test_spec_examples_item_t **examples, size_t *count)
{
    FILE *file;
    test_spec_text_t text;
    char chunk[4096];
    size_t got;
    bool ok = true;
    int result;

    if ((path == NULL) || (examples == NULL) || (count == NULL))
    {
        return -1;
    }

    file = fopen(path, "rb");
    if (file == NULL)
    {
        return -1;
    }

    memset(&text, 0, sizeof(text));
    while (ok && ((got = fread(chunk, 1, sizeof(chunk), file)) > 0))
    {
        ok = test_spec_text_append(&text, chunk, got);
    }

    if (ferror(file))
    {
        ok = false;
    }
    fclose(file);

    result = ok ? test_spec_examples_parse(text.data, text.len, examples, count) : -1;
    free(text.data);

    return result;
}

void test_spec_examples_free(test_spec_examples_item_t *examples, size_t count)
{
    size_t i;

    if (examples == NULL)
    {
        return;
    }

    for (i = 0; i < count; i++)
    {
        free(examples[i].section);
        free(examples[i].markdown);
        free(examples[i].html);
        free(examples[i].info);
    }

    free(examples);
}
