/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 木を S 式風の文字列にするテスト補助（書式は test_tree_dump.h）。amark_node_iter の ENTER で
 * "(種別名 値..." を、子を取れる種別の EXIT と葉の ENTER の直後に ")" を出す。起点以外のノードの
 * ENTER の前には区切りの空白を出す。走査は反復で、木の深さに比例するスタックを使わない。
 */
#include "support/test_tree_dump.h"

#include <amark/memory.h>
#include <amark/node_iter.h>
#include <amark/node_kind.h>
#include <amark/slice.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* 符号なしの値を 10 進で追記する */
static amark_error_t test_tree_dump_append_decimal(amark_buffer_t *buf, uint32_t value)
{
    char digits[10];
    size_t count = 0;

    do
    {
        digits[sizeof(digits) - 1u - count] = (char)('0' + (int)(value % 10u));
        count++;
        value /= 10u;
    } while (value != 0u);

    return amark_buffer_append(buf, digits + sizeof(digits) - count, count);
}

/* 文字列の値を二重引用符で囲み、エスケープして追記する */
static amark_error_t test_tree_dump_append_quoted(amark_buffer_t *buf, amark_slice_t value)
{
    amark_error_t err = amark_buffer_append_char(buf, '"');
    size_t i;

    for (i = 0; (err == AMARK_OK) && (i < value.len); i++)
    {
        unsigned char c = (unsigned char)value.data[i];

        if ((c == '"') || (c == '\\'))
        {
            char escaped[2];

            escaped[0] = '\\';
            escaped[1] = (char)c;
            err = amark_buffer_append(buf, escaped, sizeof(escaped));
        }
        else if (c == '\n')
        {
            err = amark_buffer_append_cstr(buf, "\\n");
        }
        else if (c == '\r')
        {
            err = amark_buffer_append_cstr(buf, "\\r");
        }
        else if (c == '\t')
        {
            err = amark_buffer_append_cstr(buf, "\\t");
        }
        else if ((c < 0x20u) || (c == 0x7Fu))
        {
            static const char hex[] = "0123456789ABCDEF";
            char escaped[4];

            escaped[0] = '\\';
            escaped[1] = 'x';
            escaped[2] = hex[c >> 4];
            escaped[3] = hex[c & 0x0Fu];
            err = amark_buffer_append(buf, escaped, sizeof(escaped));
        }
        else
        {
            err = amark_buffer_append_char(buf, (char)c);
        }
    }

    if (err == AMARK_OK)
    {
        err = amark_buffer_append_char(buf, '"');
    }

    return err;
}

/* " 名前=" に続けて引用した文字列の値を追記する */
static amark_error_t test_tree_dump_append_named(amark_buffer_t *buf, const char *name, amark_slice_t value)
{
    amark_error_t err = amark_buffer_append_char(buf, ' ');

    if (err == AMARK_OK)
    {
        err = amark_buffer_append_cstr(buf, name);
    }

    if (err == AMARK_OK)
    {
        err = amark_buffer_append_char(buf, '=');
    }

    if (err == AMARK_OK)
    {
        err = test_tree_dump_append_quoted(buf, value);
    }

    return err;
}

/* " " に続けて引用した文字列の値を追記する */
static amark_error_t test_tree_dump_append_literal(amark_buffer_t *buf, amark_slice_t value)
{
    amark_error_t err = amark_buffer_append_char(buf, ' ');

    if (err == AMARK_OK)
    {
        err = test_tree_dump_append_quoted(buf, value);
    }

    return err;
}

/* リストの値（種別、ordered なら開始番号、tight / loose）を追記する */
static amark_error_t test_tree_dump_append_list(amark_buffer_t *buf, const amark_node_t *node)
{
    amark_error_t err;

    if (amark_node_get_list_type(node) == AMARK_NODE_LIST_ORDERED)
    {
        err = amark_buffer_append_cstr(buf, " ordered start=");
        if (err == AMARK_OK)
        {
            err = test_tree_dump_append_decimal(buf, amark_node_get_list_start(node));
        }
    }
    else
    {
        err = amark_buffer_append_cstr(buf, " bullet");
    }

    if (err == AMARK_OK)
    {
        err = amark_buffer_append_cstr(buf, amark_node_get_list_tight(node) ? " tight" : " loose");
    }

    return err;
}

/* 種別ごとの値を、書式の順で追記する */
static amark_error_t test_tree_dump_append_values(amark_buffer_t *buf, const amark_node_t *node)
{
    amark_error_t err = AMARK_OK;

    switch (amark_node_get_type(node))
    {
    case AMARK_NODE_HEADING:
        err = amark_buffer_append_cstr(buf, " level=");
        if (err == AMARK_OK)
        {
            err = test_tree_dump_append_decimal(buf, (uint32_t)amark_node_get_heading_level(node));
        }
        break;
    case AMARK_NODE_LIST:
        err = test_tree_dump_append_list(buf, node);
        break;
    case AMARK_NODE_CODE_BLOCK:
        if (amark_node_get_info(node).len > 0u)
        {
            err = test_tree_dump_append_named(buf, "info", amark_node_get_info(node));
        }

        if (err == AMARK_OK)
        {
            err = test_tree_dump_append_literal(buf, amark_node_get_literal(node));
        }
        break;
    case AMARK_NODE_HTML_BLOCK:
    case AMARK_NODE_TEXT:
    case AMARK_NODE_CODE:
    case AMARK_NODE_HTML_INLINE:
        err = test_tree_dump_append_literal(buf, amark_node_get_literal(node));
        break;
    case AMARK_NODE_LINK:
    case AMARK_NODE_IMAGE:
        err = test_tree_dump_append_named(buf, "url", amark_node_get_url(node));
        if ((err == AMARK_OK) && (amark_node_get_title(node).len > 0u))
        {
            err = test_tree_dump_append_named(buf, "title", amark_node_get_title(node));
        }
        break;
    default:
        break;
    }

    return err;
}

/* ノードの開き（区切りの空白、"("、種別名、値）を追記する */
static amark_error_t test_tree_dump_append_open(amark_buffer_t *buf, const amark_node_t *node, bool separate)
{
    amark_error_t err = AMARK_OK;

    if (separate)
    {
        err = amark_buffer_append_char(buf, ' ');
    }

    if (err == AMARK_OK)
    {
        err = amark_buffer_append_char(buf, '(');
    }

    if (err == AMARK_OK)
    {
        err = amark_buffer_append_slice(buf, amark_node_kind_get_name(amark_node_get_kind(node)));
    }

    if (err == AMARK_OK)
    {
        err = test_tree_dump_append_values(buf, node);
    }

    return err;
}

amark_error_t test_tree_dump_append(amark_buffer_t *buf, amark_node_t *root)
{
    amark_node_iter_t iter;
    amark_node_iter_event_t event;
    size_t original_len;
    amark_error_t err = AMARK_OK;

    if (buf == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    original_len = buf->len;
    amark_node_iter_init(&iter, root);

    while ((err == AMARK_OK) && ((event = amark_node_iter_next(&iter)) != AMARK_NODE_ITER_DONE))
    {
        amark_node_t *node = amark_node_iter_get_node(&iter);

        if (event == AMARK_NODE_ITER_ENTER)
        {
            err = test_tree_dump_append_open(buf, node, node != root);
            if ((err == AMARK_OK) && amark_node_kind_is_leaf(amark_node_get_kind(node)))
            {
                err = amark_buffer_append_char(buf, ')');
            }
        }
        else
        {
            err = amark_buffer_append_char(buf, ')');
        }
    }

    if (err != AMARK_OK)
    {
        (void)amark_buffer_truncate(buf, original_len);
    }

    return err;
}

char *test_tree_dump_create(amark_node_t *root)
{
    amark_buffer_t buf;
    char *dump = NULL;
    size_t len = 0;

    amark_buffer_init(&buf);

    if ((test_tree_dump_append(&buf, root) != AMARK_OK) || (amark_buffer_detach(&buf, &dump, &len) != AMARK_OK))
    {
        dump = NULL;
    }

    amark_buffer_deinit(&buf);

    return dump;
}

void test_tree_dump_free(char *dump)
{
    amark_free(dump);
}
