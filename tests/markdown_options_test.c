/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * Markdown の整形オプションのテスト。設定した箇条書き記号、番号の区切り文字、強調と強い強調の記号、見出しの形式、
 * フェンスの文字、区切り線の文字、line break の形式、オートリンクの使用が出力に反映されること（7.2）と、段落の
 * 折り返し（8.1〜8.5）: 幅 20 での折り返し、行頭が `-` `#` `1` になる位置と連続する空白で折り返さないこと、
 * ブロック引用・リスト項目の中の桁（プレフィックスを含む）、幅を超える長い単語、soft break の詰め直しと HTML
 * inline の前の soft break の保持、見出し・コードスパン・リンク先・title で折り返さないことを確かめる。各出力は
 * commonmark で再パースした木の HTML が元の木の HTML と一致し（折り返しでは soft break を空白として HTML に
 * する。9.2）、再パースした木を同じ設定で描画すると同じ出力になることも確かめる。
 */
#include <amark/buffer.h>
#include <amark/cmark.h>
#include <amark/error.h>
#include <amark/html.h>
#include <amark/markdown.h>
#include <amark/node.h>
#include <amark/node_kind.h>

#include <naos/naos.h>

#include "support/test_tree.h"

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

/* root を生 HTML と危険な URL を許可した設定で HTML にして out に書く。space_breaks なら soft break を空白にする */
static void test_html(const amark_node_t *root, bool space_breaks, amark_buffer_t *out)
{
    amark_html_options_t opts;

    amark_html_options_init(&opts);
    opts.allow_raw_html = true;
    opts.allow_dangerous_urls = true;
    if (space_breaks)
    {
        opts.softbreak = AMARK_HTML_SOFTBREAK_SPACE;
    }

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_render(root, &opts, out));
}

/*
 * root を opts で描画した出力が expected と一致し、出力を commonmark で再パースした木の HTML が root の HTML と
 * 一致し（折り返し幅が 1 以上なら soft break を空白として比べる）、再パースした木を同じ設定で描画すると expected に
 * なることを確かめる
 */
static void test_check_tree(const amark_node_t *root, const amark_markdown_options_t *opts, const char *expected)
{
    amark_node_t *doc = NULL;
    amark_buffer_t out;
    amark_buffer_t again;
    amark_buffer_t original_html;
    amark_buffer_t reparsed_html;
    bool space_breaks = opts->wrap_width > 0;

    amark_buffer_init(&out);
    amark_buffer_init(&again);
    amark_buffer_init(&original_html);
    amark_buffer_init(&reparsed_html);

    NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_render(root, opts, &out));
    NAOS_CHECK_MEM_EQ(expected, strlen(expected), out.data, out.len);

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_parse(expected, strlen(expected), NULL, &doc));
    test_html(root, space_breaks, &original_html);
    test_html(doc, space_breaks, &reparsed_html);
    NAOS_CHECK_MEM_EQ(original_html.data, original_html.len, reparsed_html.data, reparsed_html.len);

    NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_render(doc, opts, &again));
    NAOS_CHECK_MEM_EQ(expected, strlen(expected), again.data, again.len);

    amark_buffer_deinit(&out);
    amark_buffer_deinit(&again);
    amark_buffer_deinit(&original_html);
    amark_buffer_deinit(&reparsed_html);
    amark_node_destroy(doc);
}

/* input を commonmark でパースした木について test_check_tree を行う */
static void test_check(const char *input, const amark_markdown_options_t *opts, const char *expected)
{
    amark_node_t *doc = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_parse(input, strlen(input), NULL, &doc));
    test_check_tree(doc, opts, expected);
    amark_node_destroy(doc);
}

/* 既定値に折り返し幅 width を設定した設定を作る */
static amark_markdown_options_t test_wrap_options(size_t width)
{
    amark_markdown_options_t opts;

    amark_markdown_options_init(&opts);
    opts.wrap_width = width;
    return opts;
}

NAOS_TEST(bullet_char)
{
    amark_markdown_options_t opts;

    amark_markdown_options_init(&opts);
    test_check("* a\n* b\n", &opts, "- a\n- b\n");

    opts.bullet_char = '*';
    test_check("- a\n- b\n", &opts, "* a\n* b\n");

    opts.bullet_char = '+';
    test_check("- a\n- b\n", &opts, "+ a\n+ b\n");
}

NAOS_TEST(ordered_delimiter)
{
    amark_markdown_options_t opts;

    amark_markdown_options_init(&opts);
    test_check("3) a\n4) b\n", &opts, "3. a\n4. b\n");

    opts.ordered_delimiter = ')';
    test_check("3. a\n4. b\n", &opts, "3) a\n4) b\n");
}

NAOS_TEST(emphasis_and_strong_chars)
{
    amark_markdown_options_t opts;

    amark_markdown_options_init(&opts);
    test_check("_a_ __b__\n", &opts, "*a* **b**\n");

    opts.emphasis_char = '_';
    test_check("*a* **b**\n", &opts, "_a_ **b**\n");

    opts.emphasis_char = '*';
    opts.strong_char = '_';
    test_check("*a* **b**\n", &opts, "*a* __b__\n");

    opts.emphasis_char = '_';
    test_check("*a* **b**\n", &opts, "_a_ __b__\n");
}

NAOS_TEST(heading_style)
{
    amark_markdown_options_t opts;

    amark_markdown_options_init(&opts);
    test_check("A\n=\n\nB\n-\n\n### C\n", &opts, "# A\n\n## B\n\n### C\n");

    /* Setext はレベル 1・2 だけ。レベル 3 以上は ATX のまま */
    opts.heading_style = AMARK_MARKDOWN_HEADING_SETEXT;
    test_check("# A\n\n## B\n\n### C\n", &opts, "A\n===\n\nB\n---\n\n### C\n");
}

NAOS_TEST(fence_char)
{
    amark_markdown_options_t opts;

    amark_markdown_options_init(&opts);
    test_check("~~~ c\nx\n~~~\n", &opts, "```c\nx\n```\n");

    opts.fence_char = '~';
    test_check("```c\nx\n```\n", &opts, "~~~c\nx\n~~~\n");
}

NAOS_TEST(thematic_break_char)
{
    amark_markdown_options_t opts;

    amark_markdown_options_init(&opts);
    test_check("***\n", &opts, "---\n");

    opts.thematic_break_char = '*';
    test_check("---\n", &opts, "***\n");

    opts.thematic_break_char = '_';
    test_check("---\n", &opts, "___\n");
}

NAOS_TEST(line_break_form)
{
    amark_markdown_options_t opts;

    amark_markdown_options_init(&opts);
    test_check("a  \nb\n", &opts, "a\\\nb\n");

    opts.line_break = AMARK_MARKDOWN_LINE_BREAK_SPACES;
    test_check("a\\\nb\n", &opts, "a  \nb\n");
}

NAOS_TEST(use_autolinks)
{
    amark_markdown_options_t opts;

    amark_markdown_options_init(&opts);
    test_check("<https://example.com> <a@example.com>\n", &opts, "<https://example.com> <a@example.com>\n");

    opts.use_autolinks = false;
    test_check("<https://example.com> <a@example.com>\n", &opts,
               "[https://example.com](https://example.com) [a@example.com](mailto:a@example.com)\n");
}

NAOS_TEST(no_wrap_by_default)
{
    amark_markdown_options_t opts;

    /* 幅 0（既定）では折り返さず、soft break の位置だけで改行する（8.1） */
    amark_markdown_options_init(&opts);
    test_check("aaaa bbbb cccc dddd eeee ffff gggg\nhhhh\n", &opts, "aaaa bbbb cccc dddd eeee ffff gggg\nhhhh\n");
}

NAOS_TEST(wrap_paragraph_at_width_20)
{
    amark_markdown_options_t opts = test_wrap_options(20);

    /* 各行は 20 桁以下で、最後の候補の空白で改行する（空白は消える。8.2） */
    test_check("The quick brown fox jumps over the lazy dog and keeps on running far away.\n", &opts,
               "The quick brown fox\njumps over the lazy\ndog and keeps on\nrunning far away.\n");

    /* ちょうど 20 桁は折り返さない */
    test_check("aaaaaaaaa bbbbbbbbbb\n", &opts, "aaaaaaaaa bbbbbbbbbb\n");
    test_check("aaaaaaaaa bbbbbbbbbbb\n", &opts, "aaaaaaaaa\nbbbbbbbbbbb\n");

    /* 桁はコードポイントの数で数える（17 桁の行は折り返さない） */
    test_check("\xE3\x81\x82\xE3\x81\x84\xE3\x81\x86\xE3\x81\x88\xE3\x81\x8A "
               "\xE3\x81\x8B\xE3\x81\x8D\xE3\x81\x8F\xE3\x81\x91\xE3\x81\x93 "
               "\xE3\x81\x95\xE3\x81\x97\xE3\x81\x99\xE3\x81\x9B\xE3\x81\x9D "
               "\xE3\x81\x9F\xE3\x81\xA1\xE3\x81\xA4\xE3\x81\xA6\xE3\x81\xA8\n",
               &opts,
               "\xE3\x81\x82\xE3\x81\x84\xE3\x81\x86\xE3\x81\x88\xE3\x81\x8A "
               "\xE3\x81\x8B\xE3\x81\x8D\xE3\x81\x8F\xE3\x81\x91\xE3\x81\x93 "
               "\xE3\x81\x95\xE3\x81\x97\xE3\x81\x99\xE3\x81\x9B\xE3\x81\x9D\n"
               "\xE3\x81\x9F\xE3\x81\xA1\xE3\x81\xA4\xE3\x81\xA6\xE3\x81\xA8\n");
}

NAOS_TEST(wrap_avoids_block_starts_at_line_start)
{
    amark_markdown_options_t opts = test_wrap_options(20);

    /* 次の行が `-` `#` `1` で始まる位置では改行せず、その前の候補で改行する（8.4） */
    test_check("aaaa bbbb cccc dddd -eeee\n", &opts, "aaaa bbbb cccc\ndddd -eeee\n");
    test_check("aaaa bbbb cccc dddd #eeee\n", &opts, "aaaa bbbb cccc\ndddd #eeee\n");
    test_check("aaaa bbbb cccc dddd 1. eeee\n", &opts, "aaaa bbbb cccc\ndddd 1. eeee\n");
    test_check("aaaa bbbb cccc dddd + > = ~ e\n", &opts, "aaaa bbbb cccc\ndddd + > = ~ e\n");

    /* 候補がほかになければ幅を超えたまま書く */
    test_check("aaaaaaaaaaaaaaaaaa -1\n", &opts, "aaaaaaaaaaaaaaaaaa -1\n");
}

NAOS_TEST(wrap_skips_consecutive_spaces)
{
    amark_markdown_options_t opts = test_wrap_options(20);

    /* 連続する空白は候補にならない（8.4） */
    test_check("aaaaaaaaaa  bbbbbbbbbbbb\n", &opts, "aaaaaaaaaa  bbbbbbbbbbbb\n");
    test_check("aaaa bbbbbb  cccccccccccc\n", &opts, "aaaa\nbbbbbb  cccccccccccc\n");
}

NAOS_TEST(wrap_counts_prefix_columns)
{
    amark_markdown_options_t opts = test_wrap_options(20);

    /* ブロック引用とリスト項目の行頭プレフィックスも桁に含め、改行後にプレフィックスを付け直す */
    test_check("> aaaa bbbb cccc dddd eeee ffff\n", &opts, "> aaaa bbbb cccc\n> dddd eeee ffff\n");
    test_check("- aaaa bbbb cccc dddd eeee ffff\n", &opts, "- aaaa bbbb cccc\n  dddd eeee ffff\n");
    test_check("> 1. aaaa bbbb cccc dddd eeee\n", &opts, "> 1. aaaa bbbb cccc\n>    dddd eeee\n");
}

NAOS_TEST(wrap_keeps_emphasis_plan)
{
    amark_markdown_options_t opts = test_wrap_options(8);

    /*
     * 折り返しで移した区切りの位置も移す: 開きの `*` の直後の `b` を閉じの計画が参照にする判定は、区切りを
     * 次の行へ移した後も折り返しなしと同じになる
     */
    test_check(">x b*_b*a***_\n", &opts, "> x\n> b\\**&#98;*a*\\*\\**\n");
}

NAOS_TEST(wrap_long_words_exceed_width)
{
    amark_markdown_options_t opts = test_wrap_options(20);

    /* 改行できる位置がなければ幅を超えたまま書く（8.5） */
    test_check("aaaaaaaaaaaaaaaaaaaaaaaaa bb\n", &opts, "aaaaaaaaaaaaaaaaaaaaaaaaa\nbb\n");
    test_check("x aaaaaaaaaaaaaaaaaaaaaaaaa\n", &opts, "x\naaaaaaaaaaaaaaaaaaaaaaaaa\n");
    test_check("aaaaaaaaaaaaaaaaaaaaaaaaa\n", &opts, "aaaaaaaaaaaaaaaaaaaaaaaaa\n");
}

NAOS_TEST(wrap_reflows_soft_breaks)
{
    amark_markdown_options_t opts = test_wrap_options(20);

    /* soft break は空白と同じ候補として詰め直す（8.3） */
    test_check("aaa\nbbb\nccc\n", &opts, "aaa bbb ccc\n");
    test_check("aaaa\nbbbb cccc dddd eeee\nffff\n", &opts, "aaaa bbbb cccc dddd\neeee ffff\n");
    test_check("*aaaa*\n**bbbb**\n`cccc`\n[dddd](/u)\n![e](/i)\n", &opts,
               "*aaaa* **bbbb**\n`cccc` [dddd](/u)\n![e](/i)\n");

    /* 直後が行頭で意味を持つ text・HTML inline・オートリンクの soft break は改行のまま（8.3、8.4） */
    test_check("aaa\n<span>b</span>\n", &opts, "aaa\n<span>b</span>\n");
    test_check("aaa\n\\- b\n", &opts, "aaa\n\\- b\n");
    test_check("aaa\n1\\. b\n", &opts, "aaa\n1\\. b\n");
    test_check("aaa\n<https://example.com>\n", &opts, "aaa\n<https://example.com>\n");
}

NAOS_TEST(wrap_soft_break_before_leading_space)
{
    amark_markdown_options_t opts = test_wrap_options(20);
    amark_node_t *doc = test_tree_node(AMARK_NODE_DOCUMENT);
    amark_node_t *paragraph = test_tree_node(AMARK_NODE_PARAGRAPH);

    /* 手で組んだ木: 空白で始まる text の前の soft break は改行のまま（連続する空白を作らない） */
    NAOS_REQUIRE_NOT_NULL(doc);
    NAOS_REQUIRE_NOT_NULL(test_tree_add(doc, paragraph));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_literal(AMARK_NODE_TEXT, "a")));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_node(AMARK_NODE_SOFT_BREAK)));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_literal(AMARK_NODE_TEXT, " b")));

    test_check_tree(doc, &opts, "a\n&#32;b\n");
    amark_node_destroy(doc);
}

NAOS_TEST(wrap_soft_break_after_trailing_blank)
{
    amark_markdown_options_t opts = test_wrap_options(20);
    amark_node_t *doc = test_tree_node(AMARK_NODE_DOCUMENT);
    amark_node_t *paragraph = test_tree_node(AMARK_NODE_PARAGRAPH);

    /*
     * 空白・タブで終わる text の後の soft break は改行のまま（最後の空白は行末の直前として参照になる。空白にすると
     * 再パースで生の空白になり、再描画の出力が変わる。9.3）
     */
    test_check("a\t\nb\n", &opts, "a&#9;\nb\n");
    test_check("aaaa bbbb\t\ncccc\n", &opts, "aaaa bbbb&#9;\ncccc\n");

    /* 手で組んだ木: 空白で終わる text（パーサは soft break の前の空白を除く） */
    NAOS_REQUIRE_NOT_NULL(doc);
    NAOS_REQUIRE_NOT_NULL(test_tree_add(doc, paragraph));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_literal(AMARK_NODE_TEXT, "a ")));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_node(AMARK_NODE_SOFT_BREAK)));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_literal(AMARK_NODE_TEXT, "b")));

    test_check_tree(doc, &opts, "a&#32;\nb\n");
    amark_node_destroy(doc);
}

NAOS_TEST(wrap_not_in_headings_code_and_links)
{
    amark_markdown_options_t opts = test_wrap_options(20);

    /* 見出し・コードスパン・コードブロックの中、リンク先・title では折り返さない（8.4） */
    test_check("# aaaa bbbb cccc dddd eeee\n", &opts, "# aaaa bbbb cccc dddd eeee\n");
    test_check("aaaa bbbb cccc dddd\n===\n", &opts, "# aaaa bbbb cccc dddd\n");
    test_check("`aaaa bbbb cccc dddd eeee`\n", &opts, "`aaaa bbbb cccc dddd eeee`\n");
    test_check("    aaaa bbbb cccc dddd eeee\n", &opts, "```\naaaa bbbb cccc dddd eeee\n```\n");
    test_check("[a](<https://example.com/a b c d e f>)\n", &opts, "[a](<https://example.com/a b c d e f>)\n");
    test_check("[a](/u \"aaaa bbbb cccc dddd\")\n", &opts, "[a](/u \"aaaa bbbb cccc dddd\")\n");

    /* リンクの text の中の候補では改行し、リンク先はそのまま後に続ける */
    test_check("[aaaa bbbb](https://example.com/aaaa)\n", &opts, "[aaaa\nbbbb](https://example.com/aaaa)\n");
}

/* clang-format off */
NAOS_SUITE(markdown_options,
    NAOS_ADD_TEST(bullet_char),
    NAOS_ADD_TEST(ordered_delimiter),
    NAOS_ADD_TEST(emphasis_and_strong_chars),
    NAOS_ADD_TEST(heading_style),
    NAOS_ADD_TEST(fence_char),
    NAOS_ADD_TEST(thematic_break_char),
    NAOS_ADD_TEST(line_break_form),
    NAOS_ADD_TEST(use_autolinks),
    NAOS_ADD_TEST(no_wrap_by_default),
    NAOS_ADD_TEST(wrap_paragraph_at_width_20),
    NAOS_ADD_TEST(wrap_avoids_block_starts_at_line_start),
    NAOS_ADD_TEST(wrap_skips_consecutive_spaces),
    NAOS_ADD_TEST(wrap_counts_prefix_columns),
    NAOS_ADD_TEST(wrap_keeps_emphasis_plan),
    NAOS_ADD_TEST(wrap_long_words_exceed_width),
    NAOS_ADD_TEST(wrap_reflows_soft_breaks),
    NAOS_ADD_TEST(wrap_soft_break_before_leading_space),
    NAOS_ADD_TEST(wrap_soft_break_after_trailing_blank),
    NAOS_ADD_TEST(wrap_not_in_headings_code_and_links)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(markdown_options)
)
/* clang-format on */
