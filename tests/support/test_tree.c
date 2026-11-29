/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * テストで手組みの木を簡潔に作る補助（約束は test_tree.h）。node-tree の公開 API だけを使う。
 */
#include "support/test_tree.h"

#include <amark/error.h>
#include <amark/slice.h>

#include <stddef.h>

amark_node_t *test_tree_node(amark_node_type_t type)
{
    amark_node_t *node = NULL;

    if (amark_node_create(type, &node) != AMARK_OK)
    {
        return NULL;
    }

    return node;
}

amark_node_t *test_tree_literal(amark_node_type_t type, const char *literal)
{
    amark_node_t *node = test_tree_node(type);

    if (node == NULL)
    {
        return NULL;
    }

    if (amark_node_set_literal(node, amark_slice_from_cstr(literal)) != AMARK_OK)
    {
        amark_node_destroy(node);
        return NULL;
    }

    return node;
}

amark_node_t *test_tree_add(amark_node_t *parent, amark_node_t *child)
{
    if (child == NULL)
    {
        return NULL;
    }

    if ((parent == NULL) || (amark_node_append_child(parent, child) != AMARK_OK))
    {
        amark_node_destroy(child);
        return NULL;
    }

    return parent;
}

amark_node_t *test_tree_link(amark_node_type_t type, const char *url, const char *title)
{
    amark_node_t *node = test_tree_node(type);

    if (node == NULL)
    {
        return NULL;
    }

    if ((amark_node_set_url(node, amark_slice_from_cstr(url)) != AMARK_OK) ||
        (amark_node_set_title(node, amark_slice_from_cstr(title)) != AMARK_OK))
    {
        amark_node_destroy(node);
        return NULL;
    }

    return node;
}
