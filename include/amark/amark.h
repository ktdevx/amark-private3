/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 包括ヘッダ: Amark の公開ヘッダをすべて include する。
 * 追記専用。後続の spec は自分の公開ヘッダの include を、spec 名のコメント付きブロックとして
 * 末尾に追記する（他の spec のブロックを書き換えない）。
 */
#ifndef AMARK_AMARK_H
#define AMARK_AMARK_H

/* foundation */
#include <amark/export.h>
#include <amark/version.h>
#include <amark/error.h>
#include <amark/memory.h>
#include <amark/slice.h>
#include <amark/utf8.h>
#include <amark/buffer.h>

/* node-tree */
#include <amark/node_kind.h>
#include <amark/node.h>
#include <amark/node_iter.h>

/* parser-core */
#include <amark/parse_shared.h>
#include <amark/block_syntax.h>
#include <amark/inline_syntax.h>
#include <amark/extension.h>
#include <amark/dialect.h>
#include <amark/parser.h>

/* html-renderer */
#include <amark/html.h>

/* commonmark */
#include <amark/syntax.h>
#include <amark/cmark.h>
#include <amark/cmark_html.h>

/* markdown-renderer */
#include <amark/markdown.h>

/* gfm */
#include <amark/syntax_node.h>
#include <amark/syntax_html.h>
#include <amark/syntax_markdown.h>
#include <amark/gfm.h>
#include <amark/gfm_html.h>

#endif /* AMARK_AMARK_H */
