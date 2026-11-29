/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * HTML エスケープ、URL 符号化、危険な URL 判定。各バイトの扱いは変更されない表（static const）で
 * 引く。表の値は「そのまま」「%XX」「実体参照の番号」のいずれかで、そのままのバイトの連続は 1 回の
 * amark_buffer_append でまとめて追記する。値は長さどおりに処理し、NUL で止まらない。途中で追記に
 * 失敗したら出力先を呼び出し時の長さへ戻す。
 */
#include <amark/html.h>

#include <stddef.h>

/* 符号化表の値: 0 はそのまま、1 は % と大文字 16 進 2 桁、2 以上は html_entities の番号 */
#define HTML_PASS 0
#define HTML_PCT 1
#define HTML_QUOT 2
#define HTML_AMP 3
#define HTML_LT 4
#define HTML_GT 5
#define HTML_APOS 6

typedef struct html_entity
{
    const char *text;
    size_t len;
} html_entity_t;

#define HTML_ENTITY(s)       \
    {                        \
        (s), (sizeof(s) - 1) \
    }

/* 実体参照の表（添字は符号化表の値） */
static const html_entity_t html_entities[] = {
    {NULL, 0},           {NULL, 0},           HTML_ENTITY("&quot;"), HTML_ENTITY("&amp;"),
    HTML_ENTITY("&lt;"), HTML_ENTITY("&gt;"), HTML_ENTITY("&#x27;"),
};

/* HTML エスケープの表（6.1）: & < > " だけを置き換え、他はそのまま */
static const unsigned char html_escape_table[256] = {
    ['"'] = HTML_QUOT,
    ['&'] = HTML_AMP,
    ['<'] = HTML_LT,
    ['>'] = HTML_GT,
};

/*
 * URL 符号化の表（6.2、6.3）: 英数字と - _ . ! ~ * ( ) # $ % + , / : ; = ? @ はそのまま（% は再符号化
 * しない）、& と ' は実体参照、その他（0x00–0x20、" < > [ \ ] ^ ` { | }、0x7F、0x80–0xFF）は %XX
 */
#define P HTML_PASS
#define X HTML_PCT
/* clang-format off */
static const unsigned char html_url_table[256] = {
    /* 0x00 */ X, X, X, X, X, X, X, X, X, X, X, X, X, X, X, X,
    /* 0x10 */ X, X, X, X, X, X, X, X, X, X, X, X, X, X, X, X,
    /* 0x20 */ X, P, X, P, P, P, HTML_AMP, HTML_APOS, P, P, P, P, P, P, P, P,
    /* 0x30 */ P, P, P, P, P, P, P, P, P, P, P, P, X, P, X, P,
    /* 0x40 */ P, P, P, P, P, P, P, P, P, P, P, P, P, P, P, P,
    /* 0x50 */ P, P, P, P, P, P, P, P, P, P, P, X, X, X, X, P,
    /* 0x60 */ X, P, P, P, P, P, P, P, P, P, P, P, P, P, P, P,
    /* 0x70 */ P, P, P, P, P, P, P, P, P, P, P, X, X, X, P, X,
    /* 0x80 */ X, X, X, X, X, X, X, X, X, X, X, X, X, X, X, X,
    /* 0x90 */ X, X, X, X, X, X, X, X, X, X, X, X, X, X, X, X,
    /* 0xA0 */ X, X, X, X, X, X, X, X, X, X, X, X, X, X, X, X,
    /* 0xB0 */ X, X, X, X, X, X, X, X, X, X, X, X, X, X, X, X,
    /* 0xC0 */ X, X, X, X, X, X, X, X, X, X, X, X, X, X, X, X,
    /* 0xD0 */ X, X, X, X, X, X, X, X, X, X, X, X, X, X, X, X,
    /* 0xE0 */ X, X, X, X, X, X, X, X, X, X, X, X, X, X, X, X,
    /* 0xF0 */ X, X, X, X, X, X, X, X, X, X, X, X, X, X, X, X
};
/* clang-format on */
#undef P
#undef X

static const char html_hex_digits[] = "0123456789ABCDEF";

/* 危険な URL の接頭辞（7.5）と、その例外になる画像の data URL の接頭辞 */
static const html_entity_t html_dangerous_prefixes[] = {
    HTML_ENTITY("javascript:"),
    HTML_ENTITY("vbscript:"),
    HTML_ENTITY("file:"),
    HTML_ENTITY("data:"),
};

static const html_entity_t html_safe_data_prefixes[] = {
    HTML_ENTITY("data:image/png"),
    HTML_ENTITY("data:image/gif"),
    HTML_ENTITY("data:image/jpeg"),
    HTML_ENTITY("data:image/webp"),
};

/* 1 バイトを table で符号化して追記する（table の値は HTML_PASS 以外） */
static amark_error_t html_append_encoded(amark_buffer_t *out, unsigned char byte, unsigned char code)
{
    char pct[3];

    if (code == HTML_PCT)
    {
        pct[0] = '%';
        pct[1] = html_hex_digits[byte >> 4];
        pct[2] = html_hex_digits[byte & 0x0F];
        return amark_buffer_append(out, pct, sizeof(pct));
    }

    return amark_buffer_append(out, html_entities[code].text, html_entities[code].len);
}

/* text を table に従って out の後ろへ追記する。失敗したら out を呼び出し時の長さへ戻す */
static amark_error_t html_encode(amark_buffer_t *out, amark_slice_t text, const unsigned char *table)
{
    size_t start;
    size_t run;
    size_t i;
    amark_error_t err = AMARK_OK;

    if ((out == NULL) || ((text.len > 0) && (text.data == NULL)))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    if (text.len == 0)
    {
        return AMARK_OK; /* 空の data は NULL でありうるため、ポインタの演算をしない */
    }

    start = out->len;
    run = 0;
    for (i = 0; (i < text.len) && (err == AMARK_OK); i++)
    {
        unsigned char byte = (unsigned char)text.data[i];
        unsigned char code = table[byte];

        if (code == HTML_PASS)
        {
            continue;
        }

        err = amark_buffer_append(out, text.data + run, i - run);
        if (err == AMARK_OK)
        {
            err = html_append_encoded(out, byte, code);
        }
        run = i + 1;
    }

    if (err == AMARK_OK)
    {
        err = amark_buffer_append(out, text.data + run, text.len - run);
    }

    if (err != AMARK_OK)
    {
        (void)amark_buffer_truncate(out, start);
    }

    return err;
}

amark_error_t amark_html_escape(amark_buffer_t *out, amark_slice_t text)
{
    return html_encode(out, text, html_escape_table);
}

amark_error_t amark_html_escape_url(amark_buffer_t *out, amark_slice_t url)
{
    return html_encode(out, url, html_url_table);
}

/* ASCII の英大文字だけを小文字にする（ロケールに依存しない） */
static unsigned char html_ascii_lower(unsigned char c)
{
    if ((c >= 'A') && (c <= 'Z'))
    {
        return (unsigned char)(c - 'A' + 'a');
    }

    return c;
}

/* url が prefix（小文字）で始まるかを、ASCII の大文字小文字を区別せずに判定する */
static bool html_has_prefix(amark_slice_t url, const html_entity_t *prefix)
{
    size_t i;

    if (url.len < prefix->len)
    {
        return false;
    }

    for (i = 0; i < prefix->len; i++)
    {
        if (html_ascii_lower((unsigned char)url.data[i]) != (unsigned char)prefix->text[i])
        {
            return false;
        }
    }

    return true;
}

bool amark_html_url_is_dangerous(amark_slice_t url)
{
    size_t i;

    if (url.data == NULL)
    {
        return false; /* 空、または不正なスライス */
    }

    for (i = 0; i < (sizeof(html_safe_data_prefixes) / sizeof(html_safe_data_prefixes[0])); i++)
    {
        if (html_has_prefix(url, &html_safe_data_prefixes[i]))
        {
            return false;
        }
    }

    for (i = 0; i < (sizeof(html_dangerous_prefixes) / sizeof(html_dangerous_prefixes[0])); i++)
    {
        if (html_has_prefix(url, &html_dangerous_prefixes[i]))
        {
            return true;
        }
    }

    return false;
}
