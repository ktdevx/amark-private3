/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * gfm の Markdown 出力に関わるテスト。
 *
 * スイート syntax_gfm_markdown は、Markdown の登録関数 amark_syntax_markdown_register（src/syntax/syntax_markdown.c）
 * と、表のフック・区切り行に見える行のエスケープを公開 API で確かめる（要件 1.6、9.1、9.2、9.3、9.7、9.10）:
 * - 手組みの表（揃えの各種、テキスト・コードスパン・リンク先・title に '|' を含むセル、改行を含むセル、空のセル、
 *   1 列の表、引用とリスト項目の中の表、段落と隣り合う表）の出力が期待の文字列になり、テーブルを足した方言で解析し
 *   直すと同じ木（セルの揃えを含む）になり、もう一度出力すると同じ文字列になること。セルの中のソフト改行とハード
 *   改行はスペースになり、折り返し幅を指定しても行が 1 行に収まること（ソフト改行のセルは markdown-renderer の往復の
 *   基準（soft break を空白とした HTML）で一致し、ハード改行のセルは表を保ってスペースになる）
 * - 区切り行に見える行を持つ段落（手組みと解析の木、折り返しで区切り行に見える行ができる場合）が、解析し直しても
 *   段落のままで同じ木になり、もう一度出力すると同じ文字列になること（折り返し幅の指定を含む）。空白より前で区切り行の
 *   形が崩れる行の先頭はエスケープしないこと。行頭になりうる位置の多い長いテキストを長さに比例する時間で書くこと。
 *   テーブルのない方言ではエスケープを登録しないこと
 * - 改行を含む生 HTML（html_inline）を子孫に持つセルは AMARK_ERROR_INVALID_CHILD になり出力先が変わらないこと
 *   （仕様の解釈の記録: 改行を含む生 HTML のセル）。改行のない生 HTML の '|' はエスケープされて往復すること
 * - 登録の後に利用者が表の種別のフックを上書き・解除でき、登録し直すと規則の出力に戻ること
 * - 方言に入っていない規則のフックとエスケープは登録しないこと、NULL の引数、確保の失敗（失敗の位置を 1 つずつ
 *   ずらし、漏れがなく、同じレンダラに登録し直せること）、同じレンダラで描画を繰り返しても出力が変わらないこと
 * - GFM 仕様（AMARK_GFM_SPEC_PATH）の table の 8 例が、テーブルを足した方言で解析・出力・解析し直して同じ木になること
 * - 取り消し線のフックとテキストの '~' のエスケープ（要件 9.4、9.5）: 取り消し線と強調・リンクの入れ子、テキストの
 *   "~~a~~"、行頭の "~~~" の出力を、取り消し線を足した方言で解析し直すと同じ木になること（折り返し幅の指定を含む）。
 *   "<del>" に切り替わる各条件（内容が空、内容の端が空白、隣・親・内容の端が取り消し線、開きか閉じが flanking を満たさ
 *   ない、隣か内容の端が未知の拡張種別）の出力が期待どおりで、解析し直した木が同じ HTML になること。取り消し線のない
 *   方言では '~' をエスケープしないこと
 * - タスクのマーカーのフック（要件 9.6、9.7）: tight と loose、番号付き、入れ子、引用の中のリストの項目の出力を、
 *   タスクリスト項目を足した方言で解析し直すと同じ木（チェック状態を含む）になること。段落の先頭の "[ ] foo" という
 *   テキストが解析し直してもタスクにならないこと
 * - 取り消し線とマーカーのフックの上書き、GFM 仕様の strikethrough の 2 例とタスクリスト項目の 2 例（disabled）の往復
 * - 拡張オートリンクのテキストのエスケープ（要件 9.7、9.8）: テキストの "www."、"http://"、"https://"、"ftp://" が、
 *   始められる位置（内容の先頭、空白・'*'・'_'・'~'・'(' の後、折り返しで行頭になる位置）では '.' か ':' のエスケープで
 *   解析し直してもテキストのままになり、始められない位置（"xwww.a.b" など）では出力が変わらないこと。メールアドレス風の
 *   テキスト、コードスパン、リンク先と title、生 HTML はエスケープしないこと。拡張オートリンクのない方言では登録しない
 *   こと。拡張オートリンクが作った 3 種類のリンク（"www."、スキーム付き、メールアドレス）を解析・出力・解析し直すと同じ
 *   木になること（オートリンクを使わない設定と折り返し幅の指定を含む）。材料の多い字句から作った入力の往復と、GFM
 *   仕様の autolink の 11 例の往復
 */
#include <amark/buffer.h>
#include <amark/cmark.h>
#include <amark/dialect.h>
#include <amark/error.h>
#include <amark/extension.h>
#include <amark/html.h>
#include <amark/markdown.h>
#include <amark/memory.h>
#include <amark/node.h>
#include <amark/node_iter.h>
#include <amark/node_kind.h>
#include <amark/parser.h>
#include <amark/slice.h>
#include <amark/syntax.h>
#include <amark/syntax_html.h>
#include <amark/syntax_markdown.h>
#include <amark/syntax_node.h>

#include <naos/naos.h>

#include "support/test_allocator.h"
#include "support/test_spec_examples.h"
#include "support/test_tree_dump.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* 文字列リテラルの slice */
#define SLICE(s) amark_slice_make((s), sizeof(s) - 1)

NAOS_SETUP(install_allocator)
{
    test_allocator_install();
}

NAOS_TEARDOWN(restore_default)
{
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
    test_allocator_uninstall();
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_allocator_set(NULL));
}

/* ---- 方言とレンダラ ---- */

/* 方言に足す規則 */
#define TEST_RULE_TABLE 0x1u
#define TEST_RULE_STRIKETHROUGH 0x2u
#define TEST_RULE_TASK_LIST 0x4u
#define TEST_RULE_AUTOLINK 0x8u
#define TEST_RULE_ALL (TEST_RULE_TABLE | TEST_RULE_STRIKETHROUGH | TEST_RULE_TASK_LIST)

/* CommonMark 方言に rules の規則を足した方言 */
static amark_dialect_t *test_rule_dialect(unsigned int rules)
{
    amark_dialect_t *dialect = NULL;
    amark_extension_t *ext = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_dialect_create(&dialect));
    if ((rules & TEST_RULE_TABLE) != 0)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_table_create(&ext));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, ext));
    }
    if ((rules & TEST_RULE_STRIKETHROUGH) != 0)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_strikethrough_create(&ext));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, ext));
    }
    if ((rules & TEST_RULE_TASK_LIST) != 0)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_task_list_item_create(&ext));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, ext));
    }
    if ((rules & TEST_RULE_AUTOLINK) != 0)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_extended_autolink_create(&ext));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, ext));
    }

    return dialect;
}

/* 折り返し幅 wrap_width の設定で Markdown のレンダラを作り、dialect の規則の出力を登録する */
static amark_markdown_renderer_t *test_md_renderer(const amark_dialect_t *dialect, size_t wrap_width)
{
    amark_markdown_options_t opts;
    amark_markdown_renderer_t *renderer = NULL;

    amark_markdown_options_init(&opts);
    opts.wrap_width = wrap_width;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_create(&opts, &renderer));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_markdown_register(renderer, dialect));

    return renderer;
}

/* root を renderer で Markdown にした文字列（amark_free で解放する） */
static char *test_md(const amark_markdown_renderer_t *renderer, const amark_node_t *root)
{
    amark_buffer_t out;
    char *data = NULL;
    size_t len = 0;

    amark_buffer_init(&out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_render(renderer, root, &out));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&out, ""));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_detach(&out, &data, &len));

    return data;
}

/* root を renderer で Markdown にした結果が expected と一致する */
static void test_expect_md(const amark_markdown_renderer_t *renderer, const amark_node_t *root, const char *expected)
{
    char *md = test_md(renderer, root);

    NAOS_CHECK_STR_EQ(expected, md);
    amark_free(md);
}

/* dialect で text を解析した文書 */
static amark_node_t *test_parse(amark_dialect_t *dialect, const char *text)
{
    amark_node_t *doc = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(dialect, text, strlen(text), NULL, &doc));

    return doc;
}

/* name が種別名 expected の種別名か */
static bool test_kind_is(amark_slice_t name, const char *expected)
{
    return (name.len == strlen(expected)) && (memcmp(name.data, expected, name.len) == 0);
}

/*
 * doc のダンプ。末尾に、表のセルごとの揃えの文字（n、l、r、c）とタスクのマーカーごとのチェック状態の文字（未チェックは
 * u、チェック済みは x）を文書順に " [" と "]" で囲んで並べる。amark_free で解放する
 */
static char *test_dump(amark_node_t *doc)
{
    static const char alignment_chars[] = "nlrc";
    amark_buffer_t buf;
    amark_node_iter_t iter;
    amark_node_iter_event_t event;
    char *data = NULL;
    size_t len = 0;

    amark_buffer_init(&buf);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, test_tree_dump_append(&buf, doc));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&buf, " ["));

    amark_node_iter_init(&iter, doc);
    while ((event = amark_node_iter_next(&iter)) != AMARK_NODE_ITER_DONE)
    {
        amark_node_t *node = amark_node_iter_get_node(&iter);
        amark_slice_t name = amark_node_kind_get_name(amark_node_get_kind(node));

        if ((event == AMARK_NODE_ITER_ENTER) && test_kind_is(name, AMARK_SYNTAX_TABLE_CELL_KIND_NAME))
        {
            NAOS_REQUIRE_INT_EQ(AMARK_OK,
                                amark_buffer_append_char(
                                    &buf, alignment_chars[(unsigned int)amark_syntax_table_cell_get_alignment(node)]));
        }
        if ((event == AMARK_NODE_ITER_ENTER) && test_kind_is(name, AMARK_SYNTAX_TASK_LIST_MARKER_KIND_NAME))
        {
            NAOS_REQUIRE_INT_EQ(
                AMARK_OK, amark_buffer_append_char(&buf, amark_syntax_task_list_marker_is_checked(node) ? 'x' : 'u'));
        }
    }

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&buf, "]"));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_detach(&buf, &data, &len));

    return data;
}

/* doc を、生 HTML と危険な URL を許可し soft break を空白とする設定と dialect の規則の出力で HTML にした文字列 */
static char *test_html(const amark_dialect_t *dialect, const amark_node_t *doc)
{
    amark_html_options_t opts;
    amark_html_renderer_t *renderer = NULL;
    amark_buffer_t out;
    char *data = NULL;
    size_t len = 0;

    amark_html_options_init(&opts);
    opts.allow_raw_html = true;
    opts.allow_dangerous_urls = true;
    opts.softbreak = AMARK_HTML_SOFTBREAK_SPACE;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_create(&opts, &renderer));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_html_register(renderer, dialect));
    amark_buffer_init(&out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_render(renderer, doc, &out));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&out, ""));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_detach(&out, &data, &len));
    amark_html_renderer_destroy(renderer);

    return data;
}

/*
 * doc を renderer で Markdown にした結果が expected（NULL なら比べない）と一致し、dialect で解析し直した木が、
 * same_tree なら doc と同じダンプ（揃えを含む）になり、そうでなければ soft break を空白とした HTML が一致し、
 * 解析し直した木をもう一度出力すると同じ文字列になる
 */
static void test_expect_roundtrip_with(amark_dialect_t *dialect, const amark_markdown_renderer_t *renderer,
                                       amark_node_t *doc, const char *expected, bool same_tree)
{
    char *md = test_md(renderer, doc);
    amark_node_t *reparsed = test_parse(dialect, md);
    char *second = test_md(renderer, reparsed);
    char *before;
    char *after;

    if (expected != NULL)
    {
        NAOS_CHECK_STR_EQ(expected, md);
    }

    if (same_tree)
    {
        before = test_dump(doc);
        after = test_dump(reparsed);
    }
    else
    {
        before = test_html(dialect, doc);
        after = test_html(dialect, reparsed);
    }
    if (strcmp(before, after) != 0)
    {
        NAOS_NOTE("markdown: %s", md);
    }
    NAOS_CHECK_STR_EQ(before, after);
    NAOS_CHECK_STR_EQ(md, second);

    amark_free(after);
    amark_free(before);
    amark_free(second);
    amark_node_destroy(reparsed);
    amark_free(md);
}

/* 同じ木になる往復（test_expect_roundtrip_with） */
static void test_expect_roundtrip(amark_dialect_t *dialect, const amark_markdown_renderer_t *renderer,
                                  amark_node_t *doc, const char *expected)
{
    test_expect_roundtrip_with(dialect, renderer, doc, expected, true);
}

/* ---- 木の組み立て ---- */

/* 標準種別 type のノード */
static amark_node_t *test_node(amark_node_type_t type)
{
    amark_node_t *node = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create(type, &node));

    return node;
}

/* dialect の種別名 name のノード */
static amark_node_t *test_kind_node(const amark_dialect_t *dialect, const char *name)
{
    const amark_node_kind_t *kind = amark_dialect_find_kind(dialect, amark_slice_from_cstr(name));
    amark_node_t *node = NULL;

    NAOS_REQUIRE_NOT_NULL(kind);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create_with_kind(kind, &node));

    return node;
}

/* child を parent の末尾に追加して child を返す */
static amark_node_t *test_append(amark_node_t *parent, amark_node_t *child)
{
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_append_child(parent, child));

    return child;
}

/* literal を持つ標準種別 type のノードを parent の末尾に追加して返す */
static amark_node_t *test_append_literal(amark_node_t *parent, amark_node_type_t type, const char *literal)
{
    amark_node_t *node = test_node(type);

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_literal(node, amark_slice_from_cstr(literal)));

    return test_append(parent, node);
}

/* parent の末尾に、url と title を持ち text を子とするリンクを追加して返す */
static amark_node_t *test_append_link(amark_node_t *parent, const char *url, const char *title, const char *text)
{
    amark_node_t *link = test_node(AMARK_NODE_LINK);

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_url(link, amark_slice_from_cstr(url)));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_title(link, amark_slice_from_cstr(title)));
    test_append_literal(link, AMARK_NODE_TEXT, text);

    return test_append(parent, link);
}

/* parent の末尾に表を追加して返す */
static amark_node_t *test_append_table(const amark_dialect_t *dialect, amark_node_t *parent)
{
    return test_append(parent, test_kind_node(dialect, AMARK_SYNTAX_TABLE_KIND_NAME));
}

/* table の末尾に行を追加して返す */
static amark_node_t *test_append_row(const amark_dialect_t *dialect, amark_node_t *table)
{
    return test_append(table, test_kind_node(dialect, AMARK_SYNTAX_TABLE_ROW_KIND_NAME));
}

/* row の末尾に揃え alignment のセルを追加し、text が空でなければそれを内容のテキストとして足して返す */
static amark_node_t *test_append_cell(const amark_dialect_t *dialect, amark_node_t *row,
                                      amark_syntax_table_alignment_t alignment, const char *text)
{
    amark_node_t *cell = test_append(row, test_kind_node(dialect, AMARK_SYNTAX_TABLE_CELL_KIND_NAME));

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_table_cell_set_alignment(cell, alignment));
    if (text[0] != '\0')
    {
        test_append_literal(cell, AMARK_NODE_TEXT, text);
    }

    return cell;
}

/* table の末尾に、texts の各テキストを内容とし揃えなしのセルを持つ行を追加して返す */
static amark_node_t *test_append_text_row(const amark_dialect_t *dialect, amark_node_t *table, const char *const *texts,
                                          size_t count)
{
    amark_node_t *row = test_append_row(dialect, table);
    size_t i;

    for (i = 0; i < count; i++)
    {
        test_append_cell(dialect, row, AMARK_SYNTAX_TABLE_ALIGN_NONE, texts[i]);
    }

    return row;
}

/* parent の末尾に、2 列（a、b）のヘッダ行と 1 つのデータ行（c、d）の表を追加して返す */
static amark_node_t *test_append_small_table(const amark_dialect_t *dialect, amark_node_t *parent)
{
    static const char *const header[] = {"a", "b"};
    static const char *const data[] = {"c", "d"};
    amark_node_t *table = test_append_table(dialect, parent);

    test_append_text_row(dialect, table, header, 2);
    test_append_text_row(dialect, table, data, 2);

    return table;
}

/* 2 列 2 行の表の出力 */
#define TEST_SMALL_TABLE "| a | b |\n| --- | --- |\n| c | d |\n"

/* ---- 登録 ---- */

/* NULL の引数は不正な引数のエラーで、レンダラを変えない */
NAOS_TEST(register_rejects_null)
{
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_TABLE);
    amark_markdown_renderer_t *renderer = NULL;
    amark_node_t *doc = test_node(AMARK_NODE_DOCUMENT);

    test_append_small_table(dialect, doc);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_create(NULL, &renderer));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_syntax_markdown_register(NULL, dialect));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_syntax_markdown_register(renderer, NULL));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_syntax_markdown_register(NULL, NULL));

    /* フックのない拡張種別は自身を出さず子を出す（ブロックの種別は空行で区切る） */
    test_expect_md(renderer, doc, "a\n\nb\n\nc\n\nd\n");

    amark_node_destroy(doc);
    amark_markdown_renderer_destroy(renderer);
    amark_dialect_destroy(dialect);
}

/* ---- 表の出力 ---- */

/* ヘッダ行、区切り行、データ行を、各行の先頭と末尾に '|' を付けて出力する（要件 9.1） */
NAOS_TEST(table_markdown)
{
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_TABLE);
    amark_markdown_renderer_t *renderer = test_md_renderer(dialect, 0);
    amark_node_t *doc = test_node(AMARK_NODE_DOCUMENT);
    amark_node_t *table = test_append_small_table(dialect, doc);
    static const char *const more[] = {"e", "f"};

    test_expect_roundtrip(dialect, renderer, doc, TEST_SMALL_TABLE);

    /* 部分木の描画: 表を起点にしても同じ */
    test_expect_md(renderer, table, TEST_SMALL_TABLE);

    /* データ行が複数 */
    test_append_text_row(dialect, table, more, 2);
    test_expect_roundtrip(dialect, renderer, doc, TEST_SMALL_TABLE "| e | f |\n");

    amark_node_destroy(doc);
    amark_markdown_renderer_destroy(renderer);
    amark_dialect_destroy(dialect);
}

/* 区切り行はヘッダ行のセルの揃えから作る（なし、左、右、中央。要件 9.1） */
NAOS_TEST(table_alignments)
{
    static const amark_syntax_table_alignment_t alignments[] = {
        AMARK_SYNTAX_TABLE_ALIGN_NONE, AMARK_SYNTAX_TABLE_ALIGN_LEFT, AMARK_SYNTAX_TABLE_ALIGN_RIGHT,
        AMARK_SYNTAX_TABLE_ALIGN_CENTER};
    static const char *const header[] = {"a", "b", "c", "d"};
    static const char *const data[] = {"1", "2", "3", "4"};
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_TABLE);
    amark_markdown_renderer_t *renderer = test_md_renderer(dialect, 0);
    amark_node_t *doc = test_node(AMARK_NODE_DOCUMENT);
    amark_node_t *table = test_append_table(dialect, doc);
    amark_node_t *row;
    size_t i;

    row = test_append_row(dialect, table);
    for (i = 0; i < 4; i++)
    {
        test_append_cell(dialect, row, alignments[i], header[i]);
    }
    row = test_append_row(dialect, table);
    for (i = 0; i < 4; i++)
    {
        test_append_cell(dialect, row, alignments[i], data[i]);
    }

    test_expect_roundtrip(dialect, renderer, doc, "| a | b | c | d |\n| --- | :-- | --: | :-: |\n| 1 | 2 | 3 | 4 |\n");

    amark_node_destroy(doc);
    amark_markdown_renderer_destroy(renderer);
    amark_dialect_destroy(dialect);
}

/* セルの中の '|' は、テキスト・コードスパン・リンク先・title・生 HTML のどれでもエスケープする（要件 9.2） */
NAOS_TEST(table_cell_pipes)
{
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_TABLE);
    amark_markdown_renderer_t *renderer = test_md_renderer(dialect, 0);
    amark_node_t *doc = test_node(AMARK_NODE_DOCUMENT);
    amark_node_t *table = test_append_table(dialect, doc);
    amark_node_t *header = test_append_row(dialect, table);
    amark_node_t *data = test_append_row(dialect, table);
    amark_node_t *cell;

    test_append_cell(dialect, header, AMARK_SYNTAX_TABLE_ALIGN_NONE, "a|b");
    cell = test_append_cell(dialect, header, AMARK_SYNTAX_TABLE_ALIGN_NONE, "");
    test_append_literal(cell, AMARK_NODE_CODE, "c|d");
    cell = test_append_cell(dialect, header, AMARK_SYNTAX_TABLE_ALIGN_NONE, "");
    test_append_link(cell, "/e|f", "g|h", "i|j");
    test_append_cell(dialect, header, AMARK_SYNTAX_TABLE_ALIGN_NONE, "x\\|y");

    test_append_cell(dialect, data, AMARK_SYNTAX_TABLE_ALIGN_NONE, "|");
    cell = test_append_cell(dialect, data, AMARK_SYNTAX_TABLE_ALIGN_NONE, "");
    test_append_literal(cell, AMARK_NODE_CODE, "||");
    cell = test_append_cell(dialect, data, AMARK_SYNTAX_TABLE_ALIGN_NONE, "");
    test_append_literal(cell, AMARK_NODE_HTML_INLINE, "<a title=\"x|y\">");
    test_append_cell(dialect, data, AMARK_SYNTAX_TABLE_ALIGN_NONE, "| - |");

    test_expect_roundtrip(dialect, renderer, doc,
                          "| a\\|b | `c\\|d` | [i\\|j](/e\\|f \"g\\|h\") | x\\\\\\|y |\n"
                          "| --- | --- | --- | --- |\n"
                          "| \\| | `\\|\\|` | <a title=\"x\\|y\"> | \\| - \\| |\n");

    amark_node_destroy(doc);
    amark_markdown_renderer_destroy(renderer);
    amark_dialect_destroy(dialect);
}

/*
 * セルの中のソフト改行とハード改行はスペースになり、折り返し幅を指定しても行が 1 行に収まる（要件 9.3）。ソフト改行の
 * セルは soft break を空白とした HTML で一致し、ハード改行のセルは表を保ってスペースになる
 */
NAOS_TEST(table_cell_newlines)
{
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_TABLE);
    amark_markdown_renderer_t *renderer = test_md_renderer(dialect, 0);
    amark_markdown_renderer_t *narrow = test_md_renderer(dialect, 4);
    amark_node_t *doc = test_node(AMARK_NODE_DOCUMENT);
    amark_node_t *table = test_append_table(dialect, doc);
    amark_node_t *header = test_append_row(dialect, table);
    amark_node_t *data = test_append_row(dialect, table);
    amark_node_t *cell;
    amark_node_t *reparsed;
    char *md;
    char *dump;

    cell = test_append_cell(dialect, header, AMARK_SYNTAX_TABLE_ALIGN_NONE, "alpha beta");
    test_append(cell, test_node(AMARK_NODE_SOFT_BREAK));
    test_append_literal(cell, AMARK_NODE_TEXT, "gamma");
    cell = test_append_cell(dialect, header, AMARK_SYNTAX_TABLE_ALIGN_NONE, "b");
    test_append_cell(dialect, data, AMARK_SYNTAX_TABLE_ALIGN_NONE, "c");
    cell = test_append_cell(dialect, data, AMARK_SYNTAX_TABLE_ALIGN_NONE, "delta");
    test_append(cell, test_node(AMARK_NODE_SOFT_BREAK));
    test_append_literal(cell, AMARK_NODE_TEXT, "epsilon zeta");
    test_append(cell, test_node(AMARK_NODE_SOFT_BREAK));
    test_append_literal(cell, AMARK_NODE_TEXT, "eta");

    test_expect_roundtrip_with(dialect, renderer, doc,
                               "| alpha beta gamma | b |\n| --- | --- |\n| c | delta epsilon zeta eta |\n", false);
    test_expect_roundtrip_with(dialect, narrow, doc,
                               "| alpha beta gamma | b |\n| --- | --- |\n| c | delta epsilon zeta eta |\n", false);

    /*
     * セルの先頭のソフト改行は、段落の先頭と同じく数値文字参照で書かれる（markdown-renderer の近似）。行は 1 行のままで
     * 表は保たれる
     */
    cell = amark_node_get_first_child(cell);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_insert_before(cell, test_node(AMARK_NODE_SOFT_BREAK)));
    md = test_md(narrow, doc);
    NAOS_CHECK_STR_EQ("| alpha beta gamma | b |\n| --- | --- |\n| c | &#10;delta epsilon zeta eta |\n", md);
    amark_free(md);

    /* ハード改行もセルの中ではスペース。解析し直すと表を保ち、セルの内容はスペースを含むテキストになる */
    amark_node_destroy(doc);
    doc = test_node(AMARK_NODE_DOCUMENT);
    table = test_append_table(dialect, doc);
    header = test_append_row(dialect, table);
    cell = test_append_cell(dialect, header, AMARK_SYNTAX_TABLE_ALIGN_LEFT, "a");
    test_append(cell, test_node(AMARK_NODE_LINE_BREAK));
    test_append_literal(cell, AMARK_NODE_TEXT, "b");
    test_append(cell, test_node(AMARK_NODE_SOFT_BREAK));
    test_append_literal(cell, AMARK_NODE_TEXT, "c");

    md = test_md(narrow, doc);
    NAOS_CHECK_STR_EQ("| a b c |\n| :-- |\n", md);
    reparsed = test_parse(dialect, md);
    dump = test_dump(reparsed);
    NAOS_CHECK_STR_EQ("(document (table (table_row (table_cell (text \"a b c\"))))) [l]", dump);
    amark_free(dump);
    amark_node_destroy(reparsed);
    amark_free(md);

    amark_node_destroy(doc);
    amark_markdown_renderer_destroy(narrow);
    amark_markdown_renderer_destroy(renderer);
    amark_dialect_destroy(dialect);
}

/* 空のセル、1 列の表、セルのない行 */
NAOS_TEST(table_empty_cells)
{
    static const char *const header[] = {"", "a", ""};
    static const char *const data[] = {"", "", ""};
    static const char *const one[] = {"x"};
    static const char *const one_empty[] = {""};
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_TABLE);
    amark_markdown_renderer_t *renderer = test_md_renderer(dialect, 0);
    amark_node_t *doc = test_node(AMARK_NODE_DOCUMENT);
    amark_node_t *table = test_append_table(dialect, doc);

    test_append_text_row(dialect, table, header, 3);
    test_append_text_row(dialect, table, data, 3);
    test_expect_roundtrip(dialect, renderer, doc, "|  | a |  |\n| --- | --- | --- |\n|  |  |  |\n");
    amark_node_destroy(doc);

    doc = test_node(AMARK_NODE_DOCUMENT);
    table = test_append_table(dialect, doc);
    test_append_text_row(dialect, table, one, 1);
    test_append_text_row(dialect, table, one_empty, 1);
    test_append_text_row(dialect, table, one, 1);
    test_expect_roundtrip(dialect, renderer, doc, "| x |\n| --- |\n|  |\n| x |\n");
    amark_node_destroy(doc);

    /* 行のない表は何も書かない。セルのない行は '|' だけ（表現できない木の近似） */
    doc = test_node(AMARK_NODE_DOCUMENT);
    table = test_append_table(dialect, doc);
    test_expect_md(renderer, doc, "");
    test_append_row(dialect, table);
    test_expect_md(renderer, doc, "|\n|\n");
    amark_node_destroy(doc);

    amark_markdown_renderer_destroy(renderer);
    amark_dialect_destroy(dialect);
}

/* 引用とリスト項目の中の表、段落と隣り合う表 */
/*
 * doc を renderer で Markdown にした結果が expected と一致し、dialect で解析し直した木のダンプが expected_dump
 * と一致し、 解析し直した木をもう一度出力すると同じ文字列になる
 */
static void test_expect_reparsed(amark_dialect_t *dialect, const amark_markdown_renderer_t *renderer, amark_node_t *doc,
                                 const char *expected, const char *expected_dump)
{
    char *md = test_md(renderer, doc);
    amark_node_t *reparsed = test_parse(dialect, md);
    char *dump = test_dump(reparsed);
    char *second = test_md(renderer, reparsed);

    NAOS_CHECK_STR_EQ(expected, md);
    NAOS_CHECK_STR_EQ(expected_dump, dump);
    NAOS_CHECK_STR_EQ(md, second);

    amark_free(second);
    amark_free(dump);
    amark_node_destroy(reparsed);
    amark_free(md);
}

/* tight なリストの 1 つの項目に 2 列 2 行の表を置いた文書。*item に項目を書く */
static amark_node_t *test_tight_item_table(const amark_dialect_t *dialect, amark_node_t **item)
{
    amark_node_t *doc = test_node(AMARK_NODE_DOCUMENT);
    amark_node_t *list = test_append(doc, test_node(AMARK_NODE_LIST));

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_list_tight(list, true));
    *item = test_append(list, test_node(AMARK_NODE_ITEM));
    test_append_small_table(dialect, *item);

    return doc;
}

/* 2 列 2 行の表のダンプ */
#define TEST_SMALL_TABLE_DUMP                                                                                      \
    "(table (table_row (table_cell (text \"a\")) (table_cell (text \"b\"))) (table_row (table_cell (text \"c\")) " \
    "(table_cell (text \"d\"))))"

/* 項目の中の 2 列 2 行の表の出力 */
#define TEST_ITEM_TABLE "- | a | b |\n  | --- | --- |\n  | c | d |\n"

NAOS_TEST(table_in_containers)
{
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_TABLE);
    amark_markdown_renderer_t *renderer = test_md_renderer(dialect, 0);
    amark_node_t *doc = test_node(AMARK_NODE_DOCUMENT);
    amark_node_t *quote = test_append(doc, test_node(AMARK_NODE_BLOCK_QUOTE));
    amark_node_t *list;
    amark_node_t *item;
    amark_node_t *paragraph;
    amark_node_t *heading;
    amark_markdown_renderer_t *setext = NULL;
    amark_markdown_options_t opts;

    amark_markdown_options_init(&opts);
    opts.heading_style = AMARK_MARKDOWN_HEADING_SETEXT;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_create(&opts, &setext));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_markdown_register(setext, dialect));

    test_append_small_table(dialect, quote);
    test_expect_roundtrip(dialect, renderer, doc, "> | a | b |\n> | --- | --- |\n> | c | d |\n");
    amark_node_destroy(doc);

    /* tight なリストの項目: 表だけ、段落の後の表 */
    doc = test_node(AMARK_NODE_DOCUMENT);
    list = test_append(doc, test_node(AMARK_NODE_LIST));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_list_tight(list, true));
    item = test_append(list, test_node(AMARK_NODE_ITEM));
    test_append_small_table(dialect, item);
    item = test_append(list, test_node(AMARK_NODE_ITEM));
    paragraph = test_append(item, test_node(AMARK_NODE_PARAGRAPH));
    test_append_literal(paragraph, AMARK_NODE_TEXT, "p");
    test_append_small_table(dialect, item);
    test_expect_roundtrip(dialect, renderer, doc,
                          "- | a | b |\n  | --- | --- |\n  | c | d |\n"
                          "- p\n  | a | b |\n  | --- | --- |\n  | c | d |\n");
    amark_node_destroy(doc);

    /* loose なリストの項目の中の引用の中の表 */
    doc = test_node(AMARK_NODE_DOCUMENT);
    list = test_append(doc, test_node(AMARK_NODE_LIST));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_list_tight(list, false));
    item = test_append(list, test_node(AMARK_NODE_ITEM));
    paragraph = test_append(item, test_node(AMARK_NODE_PARAGRAPH));
    test_append_literal(paragraph, AMARK_NODE_TEXT, "p");
    quote = test_append(item, test_node(AMARK_NODE_BLOCK_QUOTE));
    test_append_small_table(dialect, quote);
    test_expect_roundtrip(dialect, renderer, doc, "- p\n\n  > | a | b |\n  > | --- | --- |\n  > | c | d |\n");
    amark_node_destroy(doc);

    /*
     * tight な項目の中で表に続く段落と表は、改行だけで区切ると表の行に取り込まれるので空行で区切る（解析し直すと
     * リストは loose になる。仕様の解釈の記録: tight な文脈で表に続くブロック）
     */
    doc = test_tight_item_table(dialect, &item);
    paragraph = test_append(item, test_node(AMARK_NODE_PARAGRAPH));
    test_append_literal(paragraph, AMARK_NODE_TEXT, "q");
    test_expect_reparsed(dialect, renderer, doc, TEST_ITEM_TABLE "\n  q\n",
                         "(document (list bullet loose (item " TEST_SMALL_TABLE_DUMP
                         " (paragraph (text \"q\"))))) [nnnn]");
    amark_node_destroy(doc);

    doc = test_tight_item_table(dialect, &item);
    test_append_small_table(dialect, item);
    test_expect_reparsed(dialect, renderer, doc, TEST_ITEM_TABLE "\n  | a | b |\n  | --- | --- |\n  | c | d |\n",
                         "(document (list bullet loose (item " TEST_SMALL_TABLE_DUMP " " TEST_SMALL_TABLE_DUMP
                         "))) [nnnnnnnn]");
    amark_node_destroy(doc);

    /* 見出し（Setext で書かれうる）と HTML ブロックも空行で区切る */
    doc = test_tight_item_table(dialect, &item);
    heading = test_append(item, test_node(AMARK_NODE_HEADING));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_heading_level(heading, 2));
    test_append_literal(heading, AMARK_NODE_TEXT, "h");
    test_expect_reparsed(dialect, renderer, doc, TEST_ITEM_TABLE "\n  ## h\n",
                         "(document (list bullet loose (item " TEST_SMALL_TABLE_DUMP
                         " (heading level=2 (text \"h\"))))) [nnnn]");
    test_expect_reparsed(dialect, setext, doc, TEST_ITEM_TABLE "\n  h\n  ---\n",
                         "(document (list bullet loose (item " TEST_SMALL_TABLE_DUMP
                         " (heading level=2 (text \"h\"))))) [nnnn]");
    amark_node_destroy(doc);

    doc = test_tight_item_table(dialect, &item);
    test_append_literal(item, AMARK_NODE_HTML_BLOCK, "<div>\n");
    test_expect_reparsed(dialect, renderer, doc, TEST_ITEM_TABLE "\n  <div>\n",
                         "(document (list bullet loose (item " TEST_SMALL_TABLE_DUMP
                         " (html_block \"<div>\\n\")))) [nnnn]");
    amark_node_destroy(doc);

    /* 表を中断して始まるブロック（リスト、引用、区切り線、コードブロック）は改行だけで区切り、tight のまま */
    doc = test_tight_item_table(dialect, &item);
    paragraph = test_append(test_append(test_append(item, test_node(AMARK_NODE_LIST)), test_node(AMARK_NODE_ITEM)),
                            test_node(AMARK_NODE_PARAGRAPH));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_list_tight(amark_node_get_last_child(item), true));
    test_append_literal(paragraph, AMARK_NODE_TEXT, "l");
    paragraph = test_append(test_append(item, test_node(AMARK_NODE_BLOCK_QUOTE)), test_node(AMARK_NODE_PARAGRAPH));
    test_append_literal(paragraph, AMARK_NODE_TEXT, "r");
    test_append(item, test_node(AMARK_NODE_THEMATIC_BREAK));
    test_append_literal(item, AMARK_NODE_CODE_BLOCK, "k\n");
    test_expect_roundtrip(dialect, renderer, doc, NULL);
    amark_node_destroy(doc);

    /* 引用の中の表の後の、項目の段落 */
    doc = test_node(AMARK_NODE_DOCUMENT);
    list = test_append(doc, test_node(AMARK_NODE_LIST));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_list_tight(list, true));
    item = test_append(list, test_node(AMARK_NODE_ITEM));
    test_append_small_table(dialect, test_append(item, test_node(AMARK_NODE_BLOCK_QUOTE)));
    paragraph = test_append(item, test_node(AMARK_NODE_PARAGRAPH));
    test_append_literal(paragraph, AMARK_NODE_TEXT, "q");
    test_expect_roundtrip(dialect, renderer, doc, NULL);
    amark_node_destroy(doc);

    /* 文書の中で段落・表・段落・表の順 */
    doc = test_node(AMARK_NODE_DOCUMENT);
    paragraph = test_append(doc, test_node(AMARK_NODE_PARAGRAPH));
    test_append_literal(paragraph, AMARK_NODE_TEXT, "p");
    test_append_small_table(dialect, doc);
    paragraph = test_append(doc, test_node(AMARK_NODE_PARAGRAPH));
    test_append_literal(paragraph, AMARK_NODE_TEXT, "q");
    test_append_small_table(dialect, doc);
    test_expect_roundtrip(dialect, renderer, doc, "p\n\n" TEST_SMALL_TABLE "\nq\n\n" TEST_SMALL_TABLE);
    amark_node_destroy(doc);

    amark_markdown_renderer_destroy(setext);
    amark_markdown_renderer_destroy(renderer);
    amark_dialect_destroy(dialect);
}

/*
 * 改行を含む生 HTML を子孫に持つセルは、行が割れて表を保てないので AMARK_ERROR_INVALID_CHILD になり、出力先は変わら
 * ない（仕様の解釈の記録: 改行を含む生 HTML のセル）。セルの外の同じ生 HTML はそのまま書く
 */
NAOS_TEST(table_cell_multiline_html_is_rejected)
{
    static const char *const literals[] = {"<a\nhref=\"x\">", "<!-- a\r\nb -->", "<b\rc>"};
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_TABLE);
    amark_markdown_renderer_t *renderer = test_md_renderer(dialect, 0);
    size_t i;

    for (i = 0; i < sizeof(literals) / sizeof(literals[0]); i++)
    {
        amark_node_t *doc = test_node(AMARK_NODE_DOCUMENT);
        amark_node_t *table = test_append_table(dialect, doc);
        amark_node_t *row = test_append_row(dialect, table);
        amark_node_t *cell = test_append_cell(dialect, row, AMARK_SYNTAX_TABLE_ALIGN_NONE, "a");
        amark_node_t *emphasis = test_append(cell, test_node(AMARK_NODE_EMPHASIS));
        amark_node_t *paragraph;
        amark_buffer_t out;

        test_append_literal(emphasis, AMARK_NODE_HTML_INLINE, literals[i]);
        amark_buffer_init(&out);
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&out, "keep"));
        NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_CHILD, amark_markdown_renderer_render(renderer, doc, &out));
        NAOS_CHECK_UINT_EQ(4u, out.len);
        NAOS_CHECK_TRUE(memcmp(out.data, "keep", 4) == 0);
        amark_buffer_deinit(&out);

        /* セルの外では書ける */
        amark_node_destroy(table);
        paragraph = test_append(doc, test_node(AMARK_NODE_PARAGRAPH));
        test_append_literal(paragraph, AMARK_NODE_HTML_INLINE, literals[i]);
        amark_buffer_init(&out);
        NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_renderer_render(renderer, doc, &out));
        amark_buffer_deinit(&out);
        amark_node_destroy(doc);
    }

    amark_markdown_renderer_destroy(renderer);
    amark_dialect_destroy(dialect);
}

/* ---- 区切り行に見える行のエスケープ ---- */

/* 2 つのテキストをソフト改行でつないだ段落だけの文書 */
static amark_node_t *test_two_line_paragraph(const char *first, const char *second)
{
    amark_node_t *doc = test_node(AMARK_NODE_DOCUMENT);
    amark_node_t *paragraph = test_append(doc, test_node(AMARK_NODE_PARAGRAPH));

    test_append_literal(paragraph, AMARK_NODE_TEXT, first);
    test_append(paragraph, test_node(AMARK_NODE_SOFT_BREAK));
    test_append_literal(paragraph, AMARK_NODE_TEXT, second);

    return doc;
}

/* 区切り行に見える 2 行目と期待の出力 */
typedef struct test_delimiter_case
{
    const char *first;
    const char *second;
    const char *markdown;
} test_delimiter_case_t;

/* 区切り行に見える行を持つ段落は、解析し直しても段落のまま（要件 9.7） */
NAOS_TEST(delimiter_like_paragraph_lines)
{
    static const test_delimiter_case_t cases[] = {
        {"a", "| --- |", "a\n\\| --- |\n"},
        {"a", ":-", "a\n\\:-\n"},
        {"a", "|:-:|", "a\n\\|:-:|\n"},
        {"a | b", "| - | - |", "a | b\n\\| - | - |\n"},
        {"a | b", "|-|-", "a | b\n\\|-|-\n"},
        {"a", "|  :--  |", "a\n\\|  :--  |\n"},
        {"a", "-|-", "a\n\\-|-\n"},
        {"a", "-:", "a\n\\-:\n"},
        /*
         * 空白より前で形が崩れない行は、区切り行にならなくても控えめにエスケープする（折り返しと、後の出力に続く行の
         * ため）
         */
        {"| a |", "| --- |", "\\| a |\n\\| --- |\n"},
        {"a", "|", "a\n\\|\n"},
        {"a", "|-", "a\n\\|-\n"},
        {"a", "| | -", "a\n\\| | -\n"},
        {"a", "|- -x", "a\n\\|- -x\n"},
        {"a", ": x", "a\n\\: x\n"},
        /* 空白より前で形が崩れる行の先頭はエスケープしない */
        {"a", "|x|", "a\n|x|\n"},
        {"a", "||", "a\n||\n"},
        {"a", "|:|", "a\n|:|\n"},
        {"a", ":-)", "a\n:-)\n"},
        {"a", "::-", "a\n::-\n"},
        {"a", "|-:-|", "a\n|-:-|\n"},
        {"a", "|-x | -", "a\n|-x | -\n"},
        {"a", "x |-|", "a\nx |-|\n"},
    };
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_TABLE);
    amark_markdown_renderer_t *renderer = test_md_renderer(dialect, 0);
    size_t i;

    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
    {
        amark_node_t *doc = test_two_line_paragraph(cases[i].first, cases[i].second);

        NAOS_NOTE("case %u", (unsigned int)i);
        test_expect_roundtrip(dialect, renderer, doc, cases[i].markdown);
        amark_node_destroy(doc);
    }

    amark_markdown_renderer_destroy(renderer);
    amark_dialect_destroy(dialect);
}

/* 解析した段落（エスケープした区切り行を持つ）と、折り返しで区切り行に見える行ができる段落 */
NAOS_TEST(delimiter_like_lines_parsed_and_wrapped)
{
    static const char *const inputs[] = {
        "a\n\\|-|\n",    "a | b\n\\| - | - |\n", "a\n\\:-:\n",   "> a\n> \\| - |\n",
        "- a\n  \\|-\n", "a\n`|`\n|-|-\n",       "a\nb \\|-|\n", "# a\n\n\\|-|\n",
    };
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_TABLE);
    amark_markdown_renderer_t *renderer = test_md_renderer(dialect, 0);
    amark_markdown_renderer_t *narrow = test_md_renderer(dialect, 4);
    amark_node_t *doc;
    amark_node_t *paragraph;
    size_t i;

    for (i = 0; i < sizeof(inputs) / sizeof(inputs[0]); i++)
    {
        NAOS_NOTE("input %u", (unsigned int)i);
        doc = test_parse(dialect, inputs[i]);
        test_expect_roundtrip(dialect, renderer, doc, NULL);
        test_expect_roundtrip_with(dialect, narrow, doc, NULL, false);
        amark_node_destroy(doc);
    }

    /* 折り返すと "|-|"、":--"、"| -" で始まる行ができる位置もエスケープする */
    doc = test_node(AMARK_NODE_DOCUMENT);
    paragraph = test_append(doc, test_node(AMARK_NODE_PARAGRAPH));
    test_append_literal(paragraph, AMARK_NODE_TEXT, "word |-| word :-- word | - | x");
    test_expect_roundtrip_with(dialect, narrow, doc, "word\n\\|-|\nword\n\\:--\nword\n\\| -\n\\| x\n", false);
    test_expect_roundtrip(dialect, renderer, doc, "word |-| word :-- word | - | x\n");
    amark_node_destroy(doc);

    amark_markdown_renderer_destroy(narrow);
    amark_markdown_renderer_destroy(renderer);
    amark_dialect_destroy(dialect);
}

/* 区切り行に見える行の判定は空白を越えて読まない: 行頭になりうる位置の多い長いテキストも、長さに比例する時間で書く */
NAOS_TEST(delimiter_escape_scan_is_bounded)
{
    static const char *const units[] = {"|- ", ": ", "| ", "|-|-|-|-|-|-|-|-|-| "};
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_TABLE);
    amark_markdown_renderer_t *narrow = test_md_renderer(dialect, 4);
    size_t u;

    for (u = 0; u < sizeof(units) / sizeof(units[0]); u++)
    {
        amark_buffer_t text;
        amark_node_t *doc = test_node(AMARK_NODE_DOCUMENT);
        amark_node_t *paragraph = test_append(doc, test_node(AMARK_NODE_PARAGRAPH));
        amark_node_t *node = test_node(AMARK_NODE_TEXT);
        char *md;
        size_t i;

        amark_buffer_init(&text);
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&text, "a "));
        for (i = 0; i < 100000u; i++)
        {
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&text, units[u]));
        }
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&text, "a"));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_literal(node, amark_slice_make(text.data, text.len)));
        test_append(paragraph, node);
        amark_buffer_deinit(&text);

        md = test_md(narrow, doc);
        /* 折り返した各行の先頭の '|' と ':' はエスケープされる */
        NAOS_CHECK_TRUE(strstr(md, "\n\\") != NULL);
        NAOS_CHECK_TRUE(strstr(md, "\n|") == NULL);
        NAOS_CHECK_TRUE(strstr(md, "\n:") == NULL);
        amark_free(md);
        amark_node_destroy(doc);
    }

    amark_markdown_renderer_destroy(narrow);
    amark_dialect_destroy(dialect);
}

/* ---- 取り消し線の出力 ---- */

/* parent の末尾に取り消し線を追加し、text が空でなければそれを内容のテキストとして足して返す */
static amark_node_t *test_append_strike(const amark_dialect_t *dialect, amark_node_t *parent, const char *text)
{
    amark_node_t *strike = test_append(parent, test_kind_node(dialect, AMARK_SYNTAX_STRIKETHROUGH_KIND_NAME));

    if (text[0] != '\0')
    {
        test_append_literal(strike, AMARK_NODE_TEXT, text);
    }

    return strike;
}

/* 文書と、その唯一の子の段落。*paragraph に段落を書く */
static amark_node_t *test_paragraph_doc(amark_node_t **paragraph)
{
    amark_node_t *doc = test_node(AMARK_NODE_DOCUMENT);

    *paragraph = test_append(doc, test_node(AMARK_NODE_PARAGRAPH));

    return doc;
}

/* 取り消し線を "~~" で囲んで出力し、取り消し線を足した方言で解析し直すと同じ木になる（要件 9.4） */
NAOS_TEST(strikethrough_markdown)
{
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_STRIKETHROUGH);
    amark_markdown_renderer_t *renderer = test_md_renderer(dialect, 0);
    amark_node_t *paragraph;
    amark_node_t *doc = test_paragraph_doc(&paragraph);
    amark_node_t *strike;

    /* 空白に囲まれた取り消し線 */
    test_append_literal(paragraph, AMARK_NODE_TEXT, "a ");
    test_append_strike(dialect, paragraph, "b c");
    test_append_literal(paragraph, AMARK_NODE_TEXT, " d");
    test_expect_roundtrip(dialect, renderer, doc, "a ~~b c~~ d\n");
    amark_node_destroy(doc);

    /* 英数字に挟まれても、内容の端が英数字なら開きも閉じも flanking を満たす */
    doc = test_paragraph_doc(&paragraph);
    test_append_literal(paragraph, AMARK_NODE_TEXT, "a");
    test_append_strike(dialect, paragraph, "b");
    test_append_literal(paragraph, AMARK_NODE_TEXT, "c");
    test_expect_roundtrip(dialect, renderer, doc, "a~~b~~c\n");
    amark_node_destroy(doc);

    /* 内容の端が句読点でも、外側が句読点か段落の端なら flanking を満たす */
    doc = test_paragraph_doc(&paragraph);
    strike = test_append_strike(dialect, paragraph, "");
    test_append_literal(test_append(strike, test_node(AMARK_NODE_EMPHASIS)), AMARK_NODE_TEXT, "a");
    test_append_literal(paragraph, AMARK_NODE_TEXT, ".");
    test_expect_roundtrip(dialect, renderer, doc, "~~*a*~~.\n");
    amark_node_destroy(doc);

    /* 内容の中のソフト改行と、内容の中の '~'（エスケープされる）、ASCII でない内容の端 */
    doc = test_paragraph_doc(&paragraph);
    strike = test_append_strike(dialect, paragraph, "\xC3\xA9~");
    test_append(strike, test_node(AMARK_NODE_SOFT_BREAK));
    test_append_literal(strike, AMARK_NODE_TEXT, "b\xC3\xA9");
    test_expect_roundtrip(dialect, renderer, doc, "~~\xC3\xA9\\~\nb\xC3\xA9~~\n");
    amark_node_destroy(doc);

    /* 何も出力しない兄弟（空のテキスト）を挟んでも隣として扱わない */
    doc = test_paragraph_doc(&paragraph);
    test_append_literal(paragraph, AMARK_NODE_TEXT, "x ");
    test_append_strike(dialect, paragraph, "a");
    test_append_literal(paragraph, AMARK_NODE_TEXT, "");
    test_append_literal(paragraph, AMARK_NODE_TEXT, " y");
    test_expect_md(renderer, doc, "x ~~a~~ y\n");
    amark_node_destroy(doc);

    amark_markdown_renderer_destroy(renderer);
    amark_dialect_destroy(dialect);
}

/* 取り消し線と強調・リンクの入れ子を、解析・出力・解析し直して同じ木になる（要件 9.4、9.5） */
NAOS_TEST(strikethrough_nesting_roundtrip)
{
    static const char *const inputs[] = {
        "*~~a~~*\n",
        "~~*a*~~\n",
        "**a ~~b~~ c**\n",
        "~~a **b** c~~\n",
        "**~~a~~** b\n",
        "~~**a**~~ b\n",
        "*a ~~b *c* d~~ e*\n",
        "~~a [b](c) d~~\n",
        "[~~a~~](b)\n",
        "~~[a](b)~~\n",
        "[a ~~b~~ c](d \"t\")\n",
        "![~~a~~](b)\n",
        "~~`a`~~ ~~<b>~~\n",
        "~~a\nb~~ c\n",
        "a ~~b~~ c ~~d~~ e\n",
        "~~Hi~~ Hello, ~~there~~ world!\n",
        "x~~y~~z, \"~~a~~\"\n",
    };
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_STRIKETHROUGH);
    amark_markdown_renderer_t *renderer = test_md_renderer(dialect, 0);
    amark_markdown_renderer_t *narrow = test_md_renderer(dialect, 4);
    size_t i;

    for (i = 0; i < sizeof(inputs) / sizeof(inputs[0]); i++)
    {
        amark_node_t *doc = test_parse(dialect, inputs[i]);

        NAOS_NOTE("input: %s", inputs[i]);
        test_expect_roundtrip(dialect, renderer, doc, inputs[i]);
        test_expect_roundtrip_with(dialect, narrow, doc, NULL, false);
        amark_node_destroy(doc);
    }

    amark_markdown_renderer_destroy(narrow);
    amark_markdown_renderer_destroy(renderer);
    amark_dialect_destroy(dialect);
}

/* テキストの '~' は、取り消し線を含む方言では解析し直しても取り消し線にならないようにエスケープする（要件 9.5） */
NAOS_TEST(strikethrough_text_tildes)
{
    static const char *const inputs[] = {
        "\\~\\~a\\~\\~\n",
        "~a~ ~~~b~~~\n",
        "a\\~~b~~\n",
        "\\~\\~\\~\n",
    };
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_STRIKETHROUGH);
    amark_markdown_renderer_t *renderer = test_md_renderer(dialect, 0);
    amark_markdown_renderer_t *narrow = test_md_renderer(dialect, 3);
    amark_node_t *paragraph;
    amark_node_t *doc = test_paragraph_doc(&paragraph);
    size_t i;

    /* 手組みのテキスト "~~a~~" */
    test_append_literal(paragraph, AMARK_NODE_TEXT, "~~a~~");
    test_expect_roundtrip(dialect, renderer, doc, "\\~\\~a\\~\\~\n");
    amark_node_destroy(doc);

    /* 行頭の "~~~" はフェンスにも取り消し線にもならない（折り返しで行頭になる位置を含む） */
    doc = test_paragraph_doc(&paragraph);
    test_append_literal(paragraph, AMARK_NODE_TEXT, "~~~ a ~~~ b ~~ c ~~");
    test_expect_roundtrip(dialect, renderer, doc, "\\~\\~\\~ a \\~\\~\\~ b \\~\\~ c \\~\\~\n");
    test_expect_roundtrip_with(dialect, narrow, doc, "\\~\\~\\~\na \\~\\~\\~\nb \\~\\~\nc \\~\\~\n", false);
    amark_node_destroy(doc);

    /* 解析した木（テキストの '~' と取り消し線の混在） */
    for (i = 0; i < sizeof(inputs) / sizeof(inputs[0]); i++)
    {
        doc = test_parse(dialect, inputs[i]);
        NAOS_NOTE("input: %s", inputs[i]);
        test_expect_roundtrip(dialect, renderer, doc, NULL);
        test_expect_roundtrip_with(dialect, narrow, doc, NULL, false);
        amark_node_destroy(doc);
    }

    amark_markdown_renderer_destroy(narrow);
    amark_markdown_renderer_destroy(renderer);
    amark_dialect_destroy(dialect);
}

/*
 * root を renderer で Markdown にした結果が expected と一致し、dialect で解析し直した木を soft break を空白とする HTML
 * に すると元の木と同じ HTML になる（"<del>" で書いた取り消し線は解析し直すと生 HTML になるので木は比べない）
 */
static void test_expect_same_html(amark_dialect_t *dialect, const amark_markdown_renderer_t *renderer,
                                  amark_node_t *doc, const char *expected)
{
    test_expect_roundtrip_with(dialect, renderer, doc, expected, false);
}

/* "~~" で囲むと解析し直しても取り消し線にならない木では "<del>" と "</del>" を書く（要件 9.4） */
NAOS_TEST(strikethrough_del_conditions)
{
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_STRIKETHROUGH);
    amark_markdown_renderer_t *renderer = test_md_renderer(dialect, 0);
    amark_node_t *paragraph;
    amark_node_t *doc;
    amark_node_t *strike;
    amark_node_t *emphasis;

    /* 内容が空（子がない、子が空のテキストだけ） */
    doc = test_paragraph_doc(&paragraph);
    test_append_literal(paragraph, AMARK_NODE_TEXT, "a ");
    test_append_strike(dialect, paragraph, "");
    test_append_literal(paragraph, AMARK_NODE_TEXT, " b");
    test_expect_same_html(dialect, renderer, doc, "a <del></del> b\n");
    amark_node_destroy(doc);

    doc = test_paragraph_doc(&paragraph);
    strike = test_append_strike(dialect, paragraph, "");
    test_append_literal(strike, AMARK_NODE_TEXT, "");
    test_append_literal(paragraph, AMARK_NODE_TEXT, "a");
    test_expect_md(renderer, doc, "<del></del>a\n");
    amark_node_destroy(doc);

    /* 内容の最初の文字が空白 */
    doc = test_paragraph_doc(&paragraph);
    test_append_literal(paragraph, AMARK_NODE_TEXT, "a ");
    test_append_strike(dialect, paragraph, " b");
    test_expect_same_html(dialect, renderer, doc, "a <del> b</del>\n");
    amark_node_destroy(doc);

    /* 内容の最後の文字が空白 */
    doc = test_paragraph_doc(&paragraph);
    test_append_strike(dialect, paragraph, "a ");
    test_append_literal(paragraph, AMARK_NODE_TEXT, " b");
    test_expect_same_html(dialect, renderer, doc, "<del>a </del> b\n");
    amark_node_destroy(doc);

    /* 内容の端がソフト改行 */
    doc = test_paragraph_doc(&paragraph);
    strike = test_append_strike(dialect, paragraph, "a");
    test_append(strike, test_node(AMARK_NODE_SOFT_BREAK));
    test_append_literal(paragraph, AMARK_NODE_TEXT, "b");
    test_expect_same_html(dialect, renderer, doc, "<del>a\n</del>b\n");
    amark_node_destroy(doc);

    /* 隣り合う取り消し線（空のテキストを挟んでも隣とみなす） */
    doc = test_paragraph_doc(&paragraph);
    test_append_strike(dialect, paragraph, "a");
    test_append_literal(paragraph, AMARK_NODE_TEXT, "");
    test_append_strike(dialect, paragraph, "b");
    test_append_literal(paragraph, AMARK_NODE_TEXT, " c ");
    test_append_strike(dialect, paragraph, "d");
    test_expect_same_html(dialect, renderer, doc, "<del>a</del><del>b</del> c ~~d~~\n");
    amark_node_destroy(doc);

    /* 取り消し線の中の取り消し線（内側は親が、外側は内容の端が取り消し線）。端でない入れ子は内側だけ */
    doc = test_paragraph_doc(&paragraph);
    strike = test_append_strike(dialect, paragraph, "");
    test_append_strike(dialect, strike, "a");
    test_append_literal(paragraph, AMARK_NODE_TEXT, " ");
    strike = test_append_strike(dialect, paragraph, "b ");
    test_append_strike(dialect, strike, "c");
    test_append_literal(strike, AMARK_NODE_TEXT, " d");
    test_expect_same_html(dialect, renderer, doc, "<del><del>a</del></del> ~~b <del>c</del> d~~\n");
    amark_node_destroy(doc);

    /*
     * 強調を挟んだ取り消し線の中の取り消し線（インラインの祖先が取り消し線）。祖先の開きは区切りのスタックに残るので、
     * right-flanking でもある内側の開きが祖先を閉じてしまう
     */
    doc = test_paragraph_doc(&paragraph);
    strike = test_append_strike(dialect, paragraph, "");
    strike = test_append_strike(dialect, test_append(strike, test_node(AMARK_NODE_EMPHASIS)), "");
    test_append_literal(test_append(strike, test_node(AMARK_NODE_EMPHASIS)), AMARK_NODE_TEXT, "b");
    test_expect_same_html(dialect, renderer, doc, "~~*<del>*b*</del>*~~\n");
    amark_node_destroy(doc);

    doc = test_paragraph_doc(&paragraph);
    strike = test_append_strike(dialect, paragraph, "");
    emphasis = test_append(strike, test_node(AMARK_NODE_EMPHASIS));
    test_append_literal(emphasis, AMARK_NODE_TEXT, "(");
    test_append_strike(dialect, emphasis, ")");
    test_expect_same_html(dialect, renderer, doc, "~~*(<del>)</del>*~~\n");
    amark_node_destroy(doc);

    doc = test_paragraph_doc(&paragraph);
    strike = test_append_strike(dialect, paragraph, "");
    test_append_strike(dialect, test_append(strike, test_node(AMARK_NODE_STRONG)), "!");
    test_expect_same_html(dialect, renderer, doc, "~~**<del>!</del>**~~\n");
    amark_node_destroy(doc);

    /* 祖先をたどるのはリンクの内容の境界まで（リンクの中は区切りのスタックが別） */
    doc = test_paragraph_doc(&paragraph);
    strike = test_append_strike(dialect, paragraph, "");
    strike = test_append_strike(dialect, test_append_link(strike, "u", "", ""), "");
    test_append_literal(test_append(strike, test_node(AMARK_NODE_EMPHASIS)), AMARK_NODE_TEXT, "b");
    test_expect_same_html(dialect, renderer, doc, "~~[~~*b*~~](u)~~\n");
    amark_node_destroy(doc);

    /* 開きが left-flanking にならない（内容の端が句読点で、外側が英数字） */
    doc = test_paragraph_doc(&paragraph);
    test_append_literal(paragraph, AMARK_NODE_TEXT, "a");
    strike = test_append_strike(dialect, paragraph, "");
    test_append_literal(test_append(strike, test_node(AMARK_NODE_EMPHASIS)), AMARK_NODE_TEXT, "b");
    test_append_literal(strike, AMARK_NODE_TEXT, "c");
    test_append_literal(paragraph, AMARK_NODE_TEXT, " d");
    test_expect_same_html(dialect, renderer, doc, "a<del>*b*c</del> d\n");
    amark_node_destroy(doc);

    /* 閉じが right-flanking にならない（内容の端が句読点で、外側が英数字） */
    doc = test_paragraph_doc(&paragraph);
    strike = test_append_strike(dialect, paragraph, "a.");
    test_append_literal(paragraph, AMARK_NODE_TEXT, "b");
    test_expect_same_html(dialect, renderer, doc, "<del>a.</del>b\n");
    amark_node_destroy(doc);

    /* 内容の端がコードスパン（句読点として扱う）で、外側が英数字 */
    doc = test_paragraph_doc(&paragraph);
    test_append_literal(paragraph, AMARK_NODE_TEXT, "a");
    strike = test_append_strike(dialect, paragraph, "");
    test_append_literal(strike, AMARK_NODE_CODE, "b");
    test_expect_same_html(dialect, renderer, doc, "a<del>`b`</del>\n");
    amark_node_destroy(doc);

    /* 外側の隣の生 HTML の端が英数字なら英数字として扱う */
    doc = test_paragraph_doc(&paragraph);
    test_append_literal(paragraph, AMARK_NODE_HTML_INLINE, "<x>y");
    strike = test_append_strike(dialect, paragraph, "");
    test_append_literal(strike, AMARK_NODE_CODE, "b");
    test_expect_md(renderer, doc, "<x>y<del>`b`</del>\n");
    amark_node_destroy(doc);

    /* 外側の隣が句読点で書かれるノード（リンク）なら、内容の端が句読点でも "~~" */
    doc = test_paragraph_doc(&paragraph);
    test_append_link(paragraph, "u", "", "a");
    strike = test_append_strike(dialect, paragraph, "");
    test_append_literal(strike, AMARK_NODE_CODE, "b");
    test_expect_roundtrip(dialect, renderer, doc, "[a](u)~~`b`~~\n");
    amark_node_destroy(doc);

    amark_markdown_renderer_destroy(renderer);
    amark_dialect_destroy(dialect);
}

/*
 * 祖先をたどる深さの上限（32）より深く強調の中にある取り消し線は、祖先に取り消し線があるかによらず "<del>" で書き、
 * 解析し直しても同じ HTML になる（たどる量を線形に保つための保守的な選択）
 */
NAOS_TEST(strikethrough_del_ancestor_depth_cap)
{
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_STRIKETHROUGH);
    amark_markdown_renderer_t *renderer = test_md_renderer(dialect, 0);
    amark_node_t *paragraph;
    amark_node_t *doc;
    amark_node_t *parent;
    char *md;
    size_t outer;
    size_t i;

    for (outer = 0; outer < 2u; outer++)
    {
        doc = test_paragraph_doc(&paragraph);
        parent = (outer != 0) ? test_append_strike(dialect, paragraph, "") : paragraph;
        for (i = 0; i < 40u; i++)
        {
            parent = test_append(parent, test_node(AMARK_NODE_EMPHASIS));
        }
        test_append_strike(dialect, parent, "b");

        md = test_md(renderer, doc);
        NAOS_NOTE("markdown: %s", md);
        NAOS_CHECK_NOT_NULL(strstr(md, "<del>b</del>"));
        amark_free(md);
        test_expect_same_html(dialect, renderer, doc, NULL);
        amark_node_destroy(doc);
    }

    amark_markdown_renderer_destroy(renderer);
    amark_dialect_destroy(dialect);
}

/*
 * 取り消し線の内容の中の記号の違う隣り合う強調と入れ子の強調が、解析・出力・解析し直して同じ木になる（取り消し線の
 * 内容は強調のスコープとして計画・検証される。R-M4）。リンクの中の取り消し線と取り消し線の中のリンクを含む
 */
NAOS_TEST(strikethrough_mixed_emphasis_roundtrip)
{
    static const char *const inputs[] = {
        "~~*a*_b_~~\n",
        "~~foo *bar*_baz_~~\n",
        "~~*_x_*~~\n",
        "**~~*_x_*~~**\n",
        "~~**a**__b__ *c*~~\n",
        "*a ~~*b*_c_~~ d*\n",
        "[~~*a*_b_~~](u)\n",
        "~~[*a*_b_](u)~~\n",
        "[x ~~*_a_* [y](v) _b_~~](u)\n",
        "![~~*a*_b_~~](u)\n",
        /* 取り消し線に直接触れる外側の強調（外側の句読点との組み合わせ） */
        "*(_~~b~~_)*\n",
        "*)_~~b~~_ c*\n",
        "*._~~b~~_.*\n",
        "**(~~b~~)**\n",
        "*~~a~~*~~b~~\n",
    };
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_STRIKETHROUGH);
    amark_markdown_renderer_t *renderer = test_md_renderer(dialect, 0);
    amark_markdown_renderer_t *narrow = test_md_renderer(dialect, 4);
    amark_node_t *paragraph;
    amark_node_t *doc;
    amark_node_t *strike;
    size_t i;

    for (i = 0; i < sizeof(inputs) / sizeof(inputs[0]); i++)
    {
        doc = test_parse(dialect, inputs[i]);
        NAOS_NOTE("input: %s", inputs[i]);
        test_expect_roundtrip(dialect, renderer, doc, NULL);
        test_expect_roundtrip_with(dialect, narrow, doc, NULL, false);
        amark_node_destroy(doc);
    }

    /*
     * 内容の端の 1 文字が強調の計画で数値文字参照に書き換えられると "~~" が flanking を満たさなくなる入力は、"<del>" で
     * 書いて同じ HTML になる。外側で開いている強調と同じ記号の区切りを内容の中で避ける入力は同じ木になる
     */
    doc = test_parse(dialect, "~~._ab_*b*b~~b~~\n");
    test_expect_same_html(dialect, renderer, doc, "<del>.*ab*_b_&#98;</del>b\\~\\~\n");
    amark_node_destroy(doc);
    doc = test_parse(dialect, "*~~. *~_~_**~~*\n");
    test_expect_roundtrip(dialect, renderer, doc, NULL);
    amark_node_destroy(doc);
    doc = test_parse(dialect, "b*_*  ~~.*.*~~_\n");
    test_expect_roundtrip(dialect, renderer, doc, NULL);
    amark_node_destroy(doc);

    /*
     * 強調を挟んだ取り消し線の中の取り消し線は、内側を "<del>" で書いて同じ HTML になる（祖先の開きが区切りのスタックに
     * 残るので、"~~" で書くと right-flanking でもある内側の開きが祖先を閉じる）
     */
    doc = test_parse(dialect, "~~_~~a*b*~~_~~\n");
    test_expect_same_html(dialect, renderer, doc, "~~*<del>&#97;*b*</del>*~~\n");
    test_expect_same_html(dialect, narrow, doc, NULL);
    amark_node_destroy(doc);

    /* "<del>" で書く取り消し線の中の、記号の違う隣り合う強調と入れ子の強調 */
    doc = test_paragraph_doc(&paragraph);
    test_append_literal(paragraph, AMARK_NODE_TEXT, "a");
    strike = test_append_strike(dialect, paragraph, "");
    test_append_literal(test_append(strike, test_node(AMARK_NODE_EMPHASIS)), AMARK_NODE_TEXT, "b");
    test_append_literal(test_append(strike, test_node(AMARK_NODE_EMPHASIS)), AMARK_NODE_TEXT, "c");
    test_append_literal(
        test_append(test_append(strike, test_node(AMARK_NODE_EMPHASIS)), test_node(AMARK_NODE_EMPHASIS)),
        AMARK_NODE_TEXT, "d");
    test_expect_same_html(dialect, renderer, doc, "a<del>*b*_c_*_d_*</del>\n");
    amark_node_destroy(doc);

    /*
     * 英数字に挟まれた強調の中の取り消し線（a、em(del(b))、c）は、強調の計画が外側の文字を数値文字参照で書き、
     * 取り消し線は "~~" のまま同じ木になる
     */
    doc = test_paragraph_doc(&paragraph);
    test_append_literal(paragraph, AMARK_NODE_TEXT, "a");
    test_append_strike(dialect, test_append(paragraph, test_node(AMARK_NODE_EMPHASIS)), "b");
    test_append_literal(paragraph, AMARK_NODE_TEXT, "c");
    test_expect_roundtrip(dialect, renderer, doc, "&#97;*~~b~~*&#99;\n");
    amark_node_destroy(doc);

    amark_markdown_renderer_destroy(narrow);
    amark_markdown_renderer_destroy(renderer);
    amark_dialect_destroy(dialect);
}

/* 固定した種から作る次の擬似乱数（線形合同法） */
static uint32_t test_next_random(uint32_t *state)
{
    *state = (*state * 1103515245u) + 12345u;
    return (*state >> 16) & 0x7FFFu;
}

/* text を dialect で解析し、renderer で出力して解析し直した木が、soft break を空白とした HTML で一致する */
static bool test_html_roundtrips(amark_dialect_t *dialect, const amark_markdown_renderer_t *renderer, const char *text)
{
    amark_node_t *doc = test_parse(dialect, text);
    char *md = test_md(renderer, doc);
    amark_node_t *reparsed = test_parse(dialect, md);
    char *before = test_html(dialect, doc);
    char *after = test_html(dialect, reparsed);
    bool same = strcmp(before, after) == 0;

    if (!same)
    {
        NAOS_NOTE("input: [%s] markdown: [%s]", text, md);
    }

    amark_free(after);
    amark_free(before);
    amark_node_destroy(reparsed);
    amark_free(md);
    amark_node_destroy(doc);

    return same;
}

/*
 * 小さな文字の集合（"ab"、空白、'*'、'_'、'.'、'~'、'('、')'）から固定した種で作った長さ 60 以下の入力を、"~~" で
 * 囲んだ形、強調で直接囲んだ取り消し線（"*(_~~…~~_)*"）の形、取り消し線の中で強調が取り消し線を囲む形
 * （"~~_~~…~~_~~"、"~~*(~~…~~)*~~"）にして、取り消し線を足した方言で解析・出力・解析し直して同じ HTML になる
 * （要件 9.4、9.5。強調と取り消し線の組み合わせ）
 */
NAOS_TEST(strikethrough_emphasis_fuzz_roundtrip)
{
    static const char alphabet[] = "ab *_.~()";
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_STRIKETHROUGH);
    amark_markdown_renderer_t *renderer = test_md_renderer(dialect, 0);
    uint32_t state = 20261206u;
    size_t failures = 0;
    char text[64];
    char wrapped[80];
    size_t len;
    size_t i;
    size_t k;

    for (i = 0; (i < 20000u) && (failures < 5u); i++)
    {
        len = 1u + (test_next_random(&state) % ((i % 4u == 0) ? 60u : 12u));
        for (k = 0; k < len; k++)
        {
            text[k] = alphabet[test_next_random(&state) % (sizeof(alphabet) - 1u)];
        }
        text[len] = '\0';

        /*
         * 順に "~~" で囲む形、強調で直接囲んだ取り消し線（"*(_~~…~~_)*"）、取り消し線の中で強調が取り消し線を囲む形
         * （"~~_~~…~~_~~" と "~~*(~~…~~)*~~"）にする。長い入力（i % 4 == 0）もすべての形を通るように i / 4 で選ぶ
         */
        switch ((i / 4u) % 4u)
        {
        case 0:
            memcpy(wrapped, "~~", 2);
            memcpy(wrapped + 2, text, len);
            memcpy(wrapped + 2 + len, "~~", 3);
            break;
        case 1:
            memcpy(wrapped, "*(_~~", 5);
            memcpy(wrapped + 5, text, len);
            memcpy(wrapped + 5 + len, "~~_)*", 6);
            break;
        case 2:
            memcpy(wrapped, "~~_~~", 5);
            memcpy(wrapped + 5, text, len);
            memcpy(wrapped + 5 + len, "~~_~~", 6);
            break;
        default:
            memcpy(wrapped, "~~*(~~", 6);
            memcpy(wrapped + 6, text, len);
            memcpy(wrapped + 6 + len, "~~)*~~", 7);
            break;
        }

        if (!test_html_roundtrips(dialect, renderer, text))
        {
            failures++;
        }
        if (!test_html_roundtrips(dialect, renderer, wrapped))
        {
            failures++;
        }
    }

    NAOS_CHECK_UINT_EQ(0u, failures);

    amark_markdown_renderer_destroy(renderer);
    amark_dialect_destroy(dialect);
}

/* 未知の拡張種別が隣か内容の端なら "<del>" にする（出力の端が分からない） */
NAOS_TEST(strikethrough_next_to_unknown_extension)
{
    static const amark_node_kind_desc_t unknown_desc = {{"test_unknown", sizeof("test_unknown") - 1},
                                                        AMARK_NODE_CATEGORY_INLINE,
                                                        AMARK_NODE_CONTENT_INLINES,
                                                        false,
                                                        NULL,
                                                        NULL,
                                                        NULL};
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_STRIKETHROUGH);
    amark_markdown_renderer_t *renderer = test_md_renderer(dialect, 0);
    amark_node_registry_t *registry = NULL;
    const amark_node_kind_t *unknown = NULL;
    amark_node_t *paragraph;
    amark_node_t *doc = test_paragraph_doc(&paragraph);
    amark_node_t *strike;
    amark_node_t *node = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_create(&registry));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_add(registry, &unknown_desc, &unknown));

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create_with_kind(unknown, &node));
    test_append_literal(test_append(paragraph, node), AMARK_NODE_TEXT, "a");
    test_append_strike(dialect, paragraph, "b");
    strike = test_append_strike(dialect, paragraph, "");
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create_with_kind(unknown, &node));
    test_append_literal(test_append(strike, node), AMARK_NODE_TEXT, "c");
    test_expect_md(renderer, doc, "a<del>b</del><del>c</del>\n");

    amark_node_destroy(doc);
    amark_markdown_renderer_destroy(renderer);
    amark_node_registry_destroy(registry);
    amark_dialect_destroy(dialect);
}

/* ---- タスクのマーカーの出力 ---- */

/* マーカーを未チェックは "[ ] "、チェック済みは "[x] " として出力し、解析し直すと同じ木になる（要件 9.6） */
NAOS_TEST(task_list_marker_markdown)
{
    static const struct
    {
        const char *input;
        const char *expected;
    } cases[] = {
        /* tight */
        {"- [ ] a\n- [x] b\n- c\n", "- [ ] a\n- [x] b\n- c\n"},
        {"1. [X] a\n2. [ ] *b*\n", "1. [x] a\n2. [ ] *b*\n"},
        /* loose */
        {"- [ ] a\n\n- [x] b\n\n  c\n", "- [ ] a\n\n- [x] b\n\n  c\n"},
        /* 入れ子と引用の中のリスト */
        {"- [x] a\n  - [ ] b\n  - [x] c\n- [ ] d\n", "- [x] a\n  - [ ] b\n  - [x] c\n- [ ] d\n"},
        {"> - [ ] a\n", "> - [ ] a\n"},
        /* マーカーの後の内容が行頭の記法に見えても段落の中のテキスト */
        {"- [ ] # a\n- [x] [ ] b\n", "- [ ] # a\n- [x] \\[ \\] b\n"},
    };
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_TASK_LIST);
    amark_markdown_renderer_t *renderer = test_md_renderer(dialect, 0);
    amark_node_t *doc;
    amark_node_t *list;
    amark_node_t *item;
    size_t i;

    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
    {
        doc = test_parse(dialect, cases[i].input);
        NAOS_NOTE("input: %s", cases[i].input);
        test_expect_roundtrip(dialect, renderer, doc, cases[i].expected);
        amark_node_destroy(doc);
    }

    /* アクセサで状態を設定した手組みの項目（tight と loose） */
    doc = test_node(AMARK_NODE_DOCUMENT);
    list = test_append(doc, test_node(AMARK_NODE_LIST));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_list_tight(list, true));
    item = test_append(list, test_node(AMARK_NODE_ITEM));
    test_append_literal(test_append(item, test_node(AMARK_NODE_PARAGRAPH)), AMARK_NODE_TEXT, "a");
    NAOS_REQUIRE_INT_EQ(AMARK_OK,
                        amark_syntax_task_list_item_set_state(
                            item, amark_dialect_find_kind(dialect, SLICE(AMARK_SYNTAX_TASK_LIST_MARKER_KIND_NAME)),
                            AMARK_SYNTAX_TASK_CHECKED));
    test_expect_roundtrip(dialect, renderer, doc, "- [x] a\n");
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_list_tight(list, false));
    test_append_literal(test_append(item, test_node(AMARK_NODE_PARAGRAPH)), AMARK_NODE_TEXT, "b");
    test_expect_roundtrip(dialect, renderer, doc, "- [x] a\n\n  b\n");
    amark_node_destroy(doc);

    amark_markdown_renderer_destroy(renderer);
    amark_dialect_destroy(dialect);
}

/* 段落の先頭のマーカー風のテキストは、解析し直してもタスクにならない（要件 9.7） */
NAOS_TEST(task_marker_like_text_stays_text)
{
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_ALL);
    amark_markdown_renderer_t *renderer = test_md_renderer(dialect, 0);
    amark_node_t *doc = test_node(AMARK_NODE_DOCUMENT);
    amark_node_t *list = test_append(doc, test_node(AMARK_NODE_LIST));
    amark_node_t *item = test_append(list, test_node(AMARK_NODE_ITEM));

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_list_tight(list, true));
    test_append_literal(test_append(item, test_node(AMARK_NODE_PARAGRAPH)), AMARK_NODE_TEXT, "[ ] foo");
    item = test_append(list, test_node(AMARK_NODE_ITEM));
    test_append_literal(test_append(item, test_node(AMARK_NODE_PARAGRAPH)), AMARK_NODE_TEXT, "[x] bar");
    test_expect_roundtrip(dialect, renderer, doc, "- \\[ \\] foo\n- \\[x\\] bar\n");
    NAOS_CHECK_INT_EQ(AMARK_SYNTAX_TASK_NONE, amark_syntax_task_list_item_get_state(item));
    amark_node_destroy(doc);

    /* 解析した木でも同じ */
    doc = test_parse(dialect, "- \\[ ] foo\n- [x]bar\n");
    test_expect_roundtrip(dialect, renderer, doc, "- \\[ \\] foo\n- \\[x\\]bar\n");
    amark_node_destroy(doc);

    amark_markdown_renderer_destroy(renderer);
    amark_dialect_destroy(dialect);
}

/* ---- 拡張オートリンク ---- */

/* 段落 1 つにテキスト text だけを持つ文書 */
static amark_node_t *test_text_doc(const char *text)
{
    amark_node_t *paragraph;
    amark_node_t *doc = test_paragraph_doc(&paragraph);

    test_append_literal(paragraph, AMARK_NODE_TEXT, text);

    return doc;
}

/* テキスト text の段落の出力が expected で、dialect で解析し直すと同じ木になる */
static void test_expect_text_roundtrip(amark_dialect_t *dialect, const amark_markdown_renderer_t *renderer,
                                       const char *text, const char *expected)
{
    amark_node_t *doc = test_text_doc(text);

    NAOS_NOTE("text: %s", text);
    test_expect_roundtrip(dialect, renderer, doc, expected);
    amark_node_destroy(doc);
}

/*
 * テキストの URL 風の文字列（"www." と "http://"・"https://"・"ftp://"）は、拡張オートリンクを始められる位置にあれば
 * '.' か ':' をエスケープし、解析し直してもテキストのままになる。始められない位置ではエスケープしない（要件 9.7）
 */
NAOS_TEST(autolink_like_text_stays_text)
{
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_AUTOLINK);
    amark_dialect_t *all = test_rule_dialect(TEST_RULE_ALL | TEST_RULE_AUTOLINK);
    amark_markdown_renderer_t *renderer = test_md_renderer(dialect, 0);
    amark_markdown_renderer_t *all_renderer = test_md_renderer(all, 0);
    amark_markdown_renderer_t *narrow = test_md_renderer(dialect, 3);
    amark_markdown_renderer_t *wide = test_md_renderer(dialect, 20);
    amark_node_t *doc;

    /* 始められる位置: 内容の先頭、空白、'*'、'_'、'~'、'(' の後 */
    test_expect_text_roundtrip(dialect, renderer, "www.a.b", "www\\.a.b\n");
    test_expect_text_roundtrip(dialect, renderer, "http://a.b", "http\\://a.b\n");
    test_expect_text_roundtrip(dialect, renderer, "(https://a.b)", "(https\\://a.b)\n");
    test_expect_text_roundtrip(dialect, renderer, "ftp://a.b", "ftp\\://a.b\n");
    test_expect_text_roundtrip(dialect, renderer, "x www.a.b\thttp://c.d", "x www\\.a.b\thttp\\://c.d\n");
    test_expect_text_roundtrip(dialect, renderer, "*www.a.b _http://c.d ~ftp://e.f",
                               "\\*www\\.a.b \\_http\\://c.d ~ftp\\://e.f\n");
    test_expect_text_roundtrip(all, all_renderer, "~www.a.b ~HTTPS://c.d", "\\~www\\.a.b \\~HTTPS\\://c.d\n");

    /* スキームの大文字小文字は区別しない。"www." は小文字だけ */
    test_expect_text_roundtrip(dialect, renderer, "HTTP://a.b Ftp://c.d", "HTTP\\://a.b Ftp\\://c.d\n");
    test_expect_text_roundtrip(dialect, renderer, "WWW.a.b Www.c.d", "WWW.a.b Www.c.d\n");

    /* 始められない位置と、URL の接頭辞にならない並びはエスケープしない */
    test_expect_text_roundtrip(dialect, renderer, "xwww.a.b", "xwww.a.b\n");
    test_expect_text_roundtrip(dialect, renderer, "xhttp://a.b ahttps://c.d 1ftp://e.f",
                               "xhttp://a.b ahttps://c.d 1ftp://e.f\n");
    test_expect_text_roundtrip(dialect, renderer, ".www.a.b /http://a.b", ".www.a.b /http://a.b\n");
    test_expect_text_roundtrip(dialect, renderer, "ww.a.b wwww.a.b", "ww.a.b wwww.a.b\n");
    test_expect_text_roundtrip(dialect, renderer, "http:a http:/a httpx://a sftp://a htp://a",
                               "http:a http:/a httpx://a sftp://a htp://a\n");
    test_expect_text_roundtrip(dialect, renderer, "a: b. www", "a: b. www\n");

    /* "www." の後の文字や、解析し直して有効な URL にならない並びでも、始められる位置なら控えめにエスケープする */
    test_expect_text_roundtrip(dialect, renderer, "www. http://", "www\\. http\\://\n");

    /*
     * テキストの末尾の "http:" と "https:/" はエスケープしない（直後の "//" が同じテキストの中にある場合だけ。空白と
     * テキストの終わりで同じ結果にしないと、折り返しで 2 回目の出力が変わる）
     */
    test_expect_text_roundtrip(dialect, renderer, "http:", "http:\n");
    test_expect_text_roundtrip(dialect, renderer, "a https:/", "a https:/\n");

    /* メールアドレス風のテキストは対象外（解析し直すとリンクになる。要件 9.7） */
    doc = test_text_doc("a@b.c");
    test_expect_md(renderer, doc, "a@b.c\n");
    amark_node_destroy(doc);

    /* 折り返しで行頭になる位置（空白の後）も始められる位置で、解析し直してもテキストのまま */
    doc = test_text_doc("aa www.a.b http://c.d x");
    test_expect_roundtrip_with(dialect, narrow, doc, "aa\nwww\\.a.b\nhttp\\://c.d\nx\n", false);
    amark_node_destroy(doc);

    /* 折り返し幅 20: 空白とテキストの終わりの入れ替わりで 2 回目の出力が変わらない（冪等性、要件 9.9） */
    doc = test_text_doc("Use the scheme http: for plain links.");
    test_expect_roundtrip_with(dialect, wide, doc, NULL, false);
    amark_node_destroy(doc);
    doc = test_parse(dialect, "Use the scheme https:/\nfor plain links, or www. and http:// alone.\n");
    test_expect_roundtrip_with(dialect, wide, doc, NULL, false);
    amark_node_destroy(doc);

    /* 拡張オートリンクのない方言ではエスケープしない */
    {
        amark_dialect_t *plain = test_rule_dialect(TEST_RULE_ALL);
        amark_markdown_renderer_t *plain_renderer = test_md_renderer(plain, 0);

        doc = test_text_doc("www.a.b http://c.d");
        test_expect_md(plain_renderer, doc, "www.a.b http://c.d\n");
        amark_node_destroy(doc);
        amark_markdown_renderer_destroy(plain_renderer);
        amark_dialect_destroy(plain);
    }

    amark_markdown_renderer_destroy(wide);
    amark_markdown_renderer_destroy(narrow);
    amark_markdown_renderer_destroy(all_renderer);
    amark_markdown_renderer_destroy(renderer);
    amark_dialect_destroy(all);
    amark_dialect_destroy(dialect);
}

/*
 * コードスパン、リンク先、リンクの title、生 HTML はテキストのエスケープの対象ではないので変わらない。リンクの
 * テキストの URL 風の文字列は、テキストの先頭を始められる位置とみなすのでエスケープする（解析し直すと同じテキスト）
 */
NAOS_TEST(autolink_escape_outside_text)
{
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_AUTOLINK);
    amark_markdown_renderer_t *renderer = test_md_renderer(dialect, 0);
    amark_node_t *paragraph;
    amark_node_t *doc = test_paragraph_doc(&paragraph);

    test_append_literal(paragraph, AMARK_NODE_CODE, "www.a.b");
    test_append_literal(paragraph, AMARK_NODE_TEXT, " ");
    test_append_link(paragraph, "http://a.b", "www.c.d", "x");
    test_append_literal(paragraph, AMARK_NODE_TEXT, " ");
    test_append_link(paragraph, "www.e.f", "", "http://g.h");
    test_append_literal(paragraph, AMARK_NODE_TEXT, " ");
    test_append_literal(paragraph, AMARK_NODE_HTML_INLINE, "<a href=\"http://i.j\">");
    test_expect_roundtrip(dialect, renderer, doc,
                          "`www.a.b` [x](http://a.b \"www.c.d\") [http\\://g.h](www.e.f) <a href=\"http://i.j\">\n");
    amark_node_destroy(doc);

    /*
     * エスケープは 1 つのテキストの内容だけで判定するので、API で組んだ隣り合うテキストにまたがる URL 風の文字列は
     * エスケープしない（仕様の解釈の記録: URL 風のテキストとテキストの境界。要件 9.7 の範囲外として受け入れる）
     */
    doc = test_paragraph_doc(&paragraph);
    test_append_literal(paragraph, AMARK_NODE_TEXT, "ww");
    test_append_literal(paragraph, AMARK_NODE_TEXT, "w.a.b http");
    test_append_literal(paragraph, AMARK_NODE_TEXT, "://c.d");
    test_expect_md(renderer, doc, "www.a.b http://c.d\n");
    amark_node_destroy(doc);

    amark_markdown_renderer_destroy(renderer);
    amark_dialect_destroy(dialect);
}

/* text を dialect で解析し、renderer で出力した結果が expected（NULL なら比べない）で、解析し直すと同じ木になる */
static void test_expect_parsed_roundtrip(amark_dialect_t *dialect, const amark_markdown_renderer_t *renderer,
                                         const char *text, const char *expected)
{
    amark_node_t *doc = test_parse(dialect, text);

    NAOS_NOTE("input: %s", text);
    test_expect_roundtrip(dialect, renderer, doc, expected);
    amark_node_destroy(doc);
}

/*
 * 拡張オートリンクが作ったリンク（"www."、スキーム付き、メールアドレス）は、Markdown レンダラの既定の出力（"<url>" か
 * "[text](url)"）で書かれ、解析し直すと同じ宛先と子を持つリンクになる（要件 9.8）。リンクの外のテキストは要件 9.7 の
 * エスケープで、リンクの中は "[" の後なので、解析し直しても新しいリンクにならない
 */
NAOS_TEST(autolink_links_roundtrip)
{
    static const char *const inputs[] = {
        "x www.a.b/c?d=e&f y\n",
        "(http://a.b/(c)d)) *https://a.b* _www.a.b_ ~ftp://a.b\n",
        "www.a.b_ x www.a.b. y www.a.b/c_ http://a.b/&amp;c; http://a.b/&c;\n",
        "http://a.b/>x http://a.b/`c` www.a.b/\\_ http://a.b/\"c\" www.a.b/[c]\n",
        "www.\xc3\xa4.b ftp://\xc3\xa4.b/\xc3\xa4\n",
        "a@b.c a.b-c_d+e@f-g.h_i. a@b_c.d a@b.c@d.e a@b-.c x@y.z.\n",
        "[x www.a.b](c) ![x http://a.b](c) [a@b.c](d) [a [b](c) www.a.b\n",
        "`www.a.b` <http://a.b> <a@b.c> <span title=\"www.a.b\">\n",
        "*www.a.b*www.c.d www.a.b*c* http://a.b_c www\\.a.b http\\://a.b\n",
        "www.a.b\nhttp://a.b  \na@b.c\\\nwww.a.b\n",
        "> www.a.b\n\n- http://a.b\n- a@b.c\n\n# www.a.b\n",
    };
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_AUTOLINK);
    amark_dialect_t *all = test_rule_dialect(TEST_RULE_ALL | TEST_RULE_AUTOLINK);
    amark_markdown_renderer_t *renderer = test_md_renderer(dialect, 0);
    amark_markdown_renderer_t *all_renderer = test_md_renderer(all, 0);
    amark_markdown_renderer_t *narrow = test_md_renderer(dialect, 4);
    amark_markdown_renderer_t *no_autolinks = NULL;
    amark_markdown_options_t opts;
    size_t i;

    amark_markdown_options_init(&opts);
    opts.use_autolinks = false;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_create(&opts, &no_autolinks));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_markdown_register(no_autolinks, dialect));

    /* 3 種類のリンクの出力 */
    test_expect_parsed_roundtrip(dialect, renderer, "www.a.b\n", "[www\\.a.b](http://www.a.b)\n");
    test_expect_parsed_roundtrip(dialect, renderer, "http://a.b\n", "<http://a.b>\n");
    test_expect_parsed_roundtrip(dialect, renderer, "a@b.c\n", "<a@b.c>\n");
    test_expect_parsed_roundtrip(dialect, no_autolinks, "http://a.b\n", "[http\\://a.b](http://a.b)\n");
    test_expect_parsed_roundtrip(dialect, no_autolinks, "a@b.c\n", "[a@b.c](mailto:a@b.c)\n");

    /* リンクの後の、始められない位置の URL 風のテキストはエスケープしない */
    test_expect_parsed_roundtrip(dialect, renderer, "http://a.b/<www.c.d\n", "<http://a.b/>\\<www.c.d\n");

    for (i = 0; i < sizeof(inputs) / sizeof(inputs[0]); i++)
    {
        test_expect_parsed_roundtrip(dialect, renderer, inputs[i], NULL);
        test_expect_parsed_roundtrip(dialect, no_autolinks, inputs[i], NULL);
        test_expect_parsed_roundtrip(all, all_renderer, inputs[i], NULL);

        {
            amark_node_t *doc = test_parse(dialect, inputs[i]);

            test_expect_roundtrip_with(dialect, narrow, doc, NULL, false);
            amark_node_destroy(doc);
        }
    }

    amark_markdown_renderer_destroy(no_autolinks);
    amark_markdown_renderer_destroy(narrow);
    amark_markdown_renderer_destroy(all_renderer);
    amark_markdown_renderer_destroy(renderer);
    amark_dialect_destroy(all);
    amark_dialect_destroy(dialect);
}

/*
 * 拡張オートリンクの材料の多い字句（"www."、"http://"、'@'、'.'、'_'、括弧、'<'、'['、'~'、改行など）から固定した種で
 * 作った入力を、拡張オートリンク・取り消し線・テーブルを足した方言で解析・出力・解析し直して同じ木になる（折り返しの
 * ない設定）か同じ HTML になる（折り返し幅 5 の設定）（要件 9.7、9.8）
 */
NAOS_TEST(autolink_fuzz_roundtrip)
{
    static const char *const tokens[] = {
        "www.", "http://", "HTTPS://", "ftp://", "a", "b", "w", ".",  ":", "/", "@",  "_", "-", "(", ")", "<",
        ">",    "[",       "]",        "~",      "*", " ", " ", "\n", "&", ";", "\\", "`", "h", "p", "x", "|",
    };
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_TABLE | TEST_RULE_STRIKETHROUGH | TEST_RULE_AUTOLINK);
    amark_markdown_renderer_t *renderer = test_md_renderer(dialect, 0);
    amark_markdown_renderer_t *narrow = test_md_renderer(dialect, 5);
    uint32_t state = 20261207u;
    size_t failures = 0;
    char text[160];
    size_t len;
    size_t count;
    size_t i;
    size_t k;

    for (i = 0; (i < 4000u) && (failures < 5u); i++)
    {
        amark_node_t *doc;
        char *md;
        amark_node_t *reparsed;
        char *before;
        char *after;

        len = 0;
        count = 1u + (test_next_random(&state) % 24u);
        for (k = 0; k < count; k++)
        {
            const char *token = tokens[test_next_random(&state) % (sizeof(tokens) / sizeof(tokens[0]))];
            size_t token_len = strlen(token);

            memcpy(text + len, token, token_len);
            len += token_len;
        }
        text[len] = '\0';

        /* 同じ木（ダンプ）で比べる */
        doc = test_parse(dialect, text);
        md = test_md(renderer, doc);
        reparsed = test_parse(dialect, md);
        before = test_dump(doc);
        after = test_dump(reparsed);
        if (strcmp(before, after) != 0)
        {
            NAOS_NOTE("input: [%s] markdown: [%s]", text, md);
            failures++;
        }
        amark_free(after);
        amark_free(before);
        amark_node_destroy(reparsed);
        amark_free(md);
        amark_node_destroy(doc);

        if (!test_html_roundtrips(dialect, narrow, text))
        {
            failures++;
        }
    }

    NAOS_CHECK_UINT_EQ(0u, failures);

    amark_markdown_renderer_destroy(narrow);
    amark_markdown_renderer_destroy(renderer);
    amark_dialect_destroy(dialect);
}

/* GFM 仕様の autolink の 11 例が、拡張オートリンクを足した方言で解析・出力・解析し直して同じ木になる */
NAOS_TEST(spec_autolink_examples_roundtrip)
{
    test_spec_examples_item_t *examples = NULL;
    size_t count = 0;
    size_t autolinks = 0;
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_AUTOLINK);
    amark_markdown_renderer_t *renderer = test_md_renderer(dialect, 0);
    amark_markdown_renderer_t *narrow = test_md_renderer(dialect, 4);
    size_t i;

    NAOS_REQUIRE_INT_EQ(0, test_spec_examples_load(AMARK_GFM_SPEC_PATH, &examples, &count));

    for (i = 0; i < count; i++)
    {
        amark_node_t *doc = NULL;

        if (strcmp(examples[i].info, "autolink") != 0)
        {
            continue;
        }
        autolinks++;

        NAOS_NOTE("example %d", examples[i].number);
        NAOS_REQUIRE_INT_EQ(AMARK_OK,
                            amark_parser_parse(dialect, examples[i].markdown, examples[i].markdown_len, NULL, &doc));
        test_expect_roundtrip(dialect, renderer, doc, NULL);
        test_expect_roundtrip_with(dialect, narrow, doc, NULL, false);
        amark_node_destroy(doc);
    }

    NAOS_CHECK_UINT_EQ(11u, autolinks);

    test_spec_examples_free(examples, count);
    amark_markdown_renderer_destroy(narrow);
    amark_markdown_renderer_destroy(renderer);
    amark_dialect_destroy(dialect);
}

/* ---- 上書きと登録 ---- */

/* 利用者のフック: ENTER で user_data の文字列、EXIT で "]" を書く */
static amark_error_t test_user_hook(amark_markdown_context_t *ctx, const amark_node_t *node,
                                    amark_node_iter_event_t event, void *user_data)
{
    (void)node;

    if (event == AMARK_NODE_ITER_ENTER)
    {
        return amark_markdown_context_write(ctx, amark_slice_from_cstr((const char *)user_data));
    }

    return amark_markdown_context_write(ctx, SLICE("]"));
}

/* 登録の後に利用者が表の種別のフックを上書き・解除でき、登録し直すと規則の出力に戻る（要件 9.10） */
NAOS_TEST(user_can_override_hooks)
{
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_TABLE);
    amark_markdown_renderer_t *renderer = test_md_renderer(dialect, 0);
    amark_node_t *doc = test_node(AMARK_NODE_DOCUMENT);
    const amark_node_kind_t *cell_kind = amark_dialect_find_kind(dialect, SLICE(AMARK_SYNTAX_TABLE_CELL_KIND_NAME));
    const amark_node_kind_t *table_kind = amark_dialect_find_kind(dialect, SLICE(AMARK_SYNTAX_TABLE_KIND_NAME));
    static char cell_text[] = "[c:";
    static char table_text[] = "[t:";

    test_append_small_table(dialect, doc);
    test_expect_md(renderer, doc, TEST_SMALL_TABLE);

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, cell_kind, test_user_hook, cell_text));
    test_expect_md(renderer, doc, "[c:a][c:b]|\n| --- | --- |\n[c:c][c:d]|\n");

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, table_kind, test_user_hook, table_text));
    test_expect_md(renderer, doc, "[t:\n[c:a][c:b]|\n| --- | --- |\n[c:c][c:d]|\n]\n");

    /* 解除すると、フックのない拡張種別として子だけを出す */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, cell_kind, NULL, NULL));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, table_kind, NULL, NULL));
    test_expect_md(renderer, doc, "a\n\nb|\n| --- | --- |\nc\n\nd|\n");

    /* 登録し直すと規則の出力に戻る */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_markdown_register(renderer, dialect));
    test_expect_md(renderer, doc, TEST_SMALL_TABLE);

    amark_node_destroy(doc);
    amark_markdown_renderer_destroy(renderer);
    amark_dialect_destroy(dialect);
}

/*
 * parent の末尾に、チェック済みのマーカー、テキスト "~ "、内容 "b" の取り消し線を段落に持つ項目 1 つの tight なリストを
 * 追加して返す
 */
static amark_node_t *test_append_inline_rules_list(const amark_dialect_t *dialect, amark_node_t *parent)
{
    amark_node_t *list = test_append(parent, test_node(AMARK_NODE_LIST));
    amark_node_t *item = test_append(list, test_node(AMARK_NODE_ITEM));
    amark_node_t *paragraph = test_append(item, test_node(AMARK_NODE_PARAGRAPH));
    amark_node_t *marker = test_append(paragraph, test_kind_node(dialect, AMARK_SYNTAX_TASK_LIST_MARKER_KIND_NAME));

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_list_tight(list, true));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_task_list_marker_set_checked(marker, true));
    test_append_literal(paragraph, AMARK_NODE_TEXT, "~ ");
    test_append_strike(dialect, paragraph, "b");

    return list;
}

/* test_append_inline_rules_list のリストの出力 */
#define TEST_INLINE_RULES_LIST "- [x] \\~ ~~b~~\n"

/* 登録の後に利用者が取り消し線とマーカーのフックを上書き・解除でき、登録し直すと規則の出力に戻る（要件 9.10） */
NAOS_TEST(user_can_override_inline_hooks)
{
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_ALL);
    amark_markdown_renderer_t *renderer = test_md_renderer(dialect, 0);
    amark_node_t *doc = test_node(AMARK_NODE_DOCUMENT);
    const amark_node_kind_t *strike_kind =
        amark_dialect_find_kind(dialect, SLICE(AMARK_SYNTAX_STRIKETHROUGH_KIND_NAME));
    const amark_node_kind_t *marker_kind =
        amark_dialect_find_kind(dialect, SLICE(AMARK_SYNTAX_TASK_LIST_MARKER_KIND_NAME));
    static char strike_text[] = "[s:";
    static char marker_text[] = "[m:";

    test_append_inline_rules_list(dialect, doc);
    test_expect_md(renderer, doc, TEST_INLINE_RULES_LIST);

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, strike_kind, test_user_hook, strike_text));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, marker_kind, test_user_hook, marker_text));
    test_expect_md(renderer, doc, "- [m:\\~ [s:b]\n");

    /* 解除すると、フックのない拡張種別として子だけを出す */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, strike_kind, NULL, NULL));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, marker_kind, NULL, NULL));
    test_expect_md(renderer, doc, "- \\~ b\n");

    /* 登録し直すと規則の出力に戻る */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_markdown_register(renderer, dialect));
    test_expect_md(renderer, doc, TEST_INLINE_RULES_LIST);

    amark_node_destroy(doc);
    amark_markdown_renderer_destroy(renderer);
    amark_dialect_destroy(dialect);
}

/* 方言に入っていない規則のフックとエスケープは登録しない（要件 1.6） */
NAOS_TEST(register_only_rules_in_dialect)
{
    amark_dialect_t *with_table = test_rule_dialect(TEST_RULE_TABLE);
    amark_dialect_t *plain = test_rule_dialect(0);
    amark_markdown_renderer_t *renderer = test_md_renderer(plain, 0);
    amark_node_t *table_doc = test_node(AMARK_NODE_DOCUMENT);
    amark_node_t *paragraph_doc = test_two_line_paragraph("a", "|-|");

    amark_dialect_t *with_all = test_rule_dialect(TEST_RULE_ALL);
    amark_markdown_renderer_t *table_only = test_md_renderer(with_table, 0);
    amark_node_t *inline_doc = test_node(AMARK_NODE_DOCUMENT);
    amark_node_t *list = test_append(inline_doc, test_node(AMARK_NODE_LIST));
    amark_node_t *item = test_append(list, test_node(AMARK_NODE_ITEM));
    amark_node_t *paragraph = test_append(item, test_node(AMARK_NODE_PARAGRAPH));

    test_append_small_table(with_table, table_doc);
    test_expect_md(renderer, table_doc, "a\n\nb\n\nc\n\nd\n");
    test_expect_md(renderer, paragraph_doc, "a\n|-|\n");

    /* 取り消し線とタスクリスト項目がない方言では、そのフックと '~' のエスケープを登録しない */
    test_append(paragraph, test_kind_node(with_all, AMARK_SYNTAX_TASK_LIST_MARKER_KIND_NAME));
    test_append_literal(paragraph, AMARK_NODE_TEXT, "x ~~a~~ ");
    test_append_literal(test_append(paragraph, test_kind_node(with_all, AMARK_SYNTAX_STRIKETHROUGH_KIND_NAME)),
                        AMARK_NODE_TEXT, "b");
    test_expect_md(renderer, inline_doc, "- x ~~a~~ b\n");
    test_expect_md(table_only, inline_doc, "- x ~~a~~ b\n");

    amark_node_destroy(inline_doc);
    amark_markdown_renderer_destroy(table_only);
    amark_dialect_destroy(with_all);
    amark_node_destroy(paragraph_doc);
    amark_node_destroy(table_doc);
    amark_markdown_renderer_destroy(renderer);
    amark_dialect_destroy(plain);
    amark_dialect_destroy(with_table);
}

/* 確保の失敗: NO_MEMORY を返し、漏れがなく、同じレンダラに登録し直せる */
NAOS_TEST(register_reports_no_memory)
{
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_ALL);
    amark_node_t *doc = test_node(AMARK_NODE_DOCUMENT);
    size_t successes;
    amark_error_t err = AMARK_ERROR_NO_MEMORY;

    test_append_small_table(dialect, doc);
    test_append_inline_rules_list(dialect, doc);
    for (successes = 0; err != AMARK_OK; successes++)
    {
        amark_markdown_renderer_t *renderer = NULL;

        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_create(NULL, &renderer));
        test_allocator_fail_after(successes);
        err = amark_syntax_markdown_register(renderer, dialect);
        test_allocator_never_fail();
        NAOS_REQUIRE_TRUE((err == AMARK_OK) || (err == AMARK_ERROR_NO_MEMORY));
        if (err != AMARK_OK)
        {
            /* 同じレンダラに登録し直せる */
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_markdown_register(renderer, dialect));
        }
        test_expect_md(renderer, doc, TEST_SMALL_TABLE "\n" TEST_INLINE_RULES_LIST);
        amark_markdown_renderer_destroy(renderer);
        NAOS_REQUIRE_TRUE(successes < 100u);
    }
    /* 少なくとも 1 回は確保の失敗を経た */
    NAOS_CHECK_TRUE(successes > 1u);

    amark_node_destroy(doc);
    amark_dialect_destroy(dialect);
}

/* 1 つのレンダラを複数の木の描画に続けて使っても出力が同じ（フックは描画ごとの状態を持たない） */
NAOS_TEST(hooks_have_no_render_state)
{
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_TABLE);
    amark_markdown_renderer_t *renderer = test_md_renderer(dialect, 0);
    amark_node_t *table_doc = test_node(AMARK_NODE_DOCUMENT);
    amark_node_t *paragraph_doc = test_two_line_paragraph("a", "|-|");
    size_t i;

    test_append_small_table(dialect, table_doc);
    for (i = 0; i < 3; i++)
    {
        test_expect_md(renderer, table_doc, TEST_SMALL_TABLE);
        test_expect_md(renderer, paragraph_doc, "a\n\\|-|\n");
    }

    amark_node_destroy(paragraph_doc);
    amark_node_destroy(table_doc);
    amark_markdown_renderer_destroy(renderer);
    amark_dialect_destroy(dialect);
}

/* GFM 仕様の table の 8 例が、テーブルを足した方言で解析・出力・解析し直して同じ木になる */
NAOS_TEST(spec_table_examples_roundtrip)
{
    test_spec_examples_item_t *examples = NULL;
    size_t count = 0;
    size_t tables = 0;
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_TABLE);
    amark_markdown_renderer_t *renderer = test_md_renderer(dialect, 0);
    amark_markdown_renderer_t *narrow = test_md_renderer(dialect, 4);
    size_t i;

    NAOS_REQUIRE_INT_EQ(0, test_spec_examples_load(AMARK_GFM_SPEC_PATH, &examples, &count));

    for (i = 0; i < count; i++)
    {
        amark_node_t *doc = NULL;

        if (strcmp(examples[i].info, "table") != 0)
        {
            continue;
        }
        tables++;

        NAOS_NOTE("example %d", examples[i].number);
        NAOS_REQUIRE_INT_EQ(AMARK_OK,
                            amark_parser_parse(dialect, examples[i].markdown, examples[i].markdown_len, NULL, &doc));
        test_expect_roundtrip(dialect, renderer, doc, NULL);
        test_expect_roundtrip_with(dialect, narrow, doc, NULL, false);
        amark_node_destroy(doc);
    }

    NAOS_CHECK_UINT_EQ(8u, tables);

    test_spec_examples_free(examples, count);
    amark_markdown_renderer_destroy(narrow);
    amark_markdown_renderer_destroy(renderer);
    amark_dialect_destroy(dialect);
}

/*
 * GFM 仕様の strikethrough の 2 例と、タスクリスト項目の 2 例（disabled）が、取り消し線とタスクリスト項目を足した方言で
 * 解析・出力・解析し直して同じ木になる
 */
NAOS_TEST(spec_inline_rule_examples_roundtrip)
{
    test_spec_examples_item_t *examples = NULL;
    size_t count = 0;
    size_t strikes = 0;
    size_t tasks = 0;
    amark_dialect_t *dialect = test_rule_dialect(TEST_RULE_STRIKETHROUGH | TEST_RULE_TASK_LIST);
    amark_markdown_renderer_t *renderer = test_md_renderer(dialect, 0);
    amark_markdown_renderer_t *narrow = test_md_renderer(dialect, 4);
    size_t i;

    NAOS_REQUIRE_INT_EQ(0, test_spec_examples_load(AMARK_GFM_SPEC_PATH, &examples, &count));

    for (i = 0; i < count; i++)
    {
        amark_node_t *doc = NULL;

        if (strcmp(examples[i].info, "strikethrough") == 0)
        {
            strikes++;
        }
        else if (strcmp(examples[i].info, "disabled") == 0)
        {
            tasks++;
        }
        else
        {
            continue;
        }

        NAOS_NOTE("example %d", examples[i].number);
        NAOS_REQUIRE_INT_EQ(AMARK_OK,
                            amark_parser_parse(dialect, examples[i].markdown, examples[i].markdown_len, NULL, &doc));
        test_expect_roundtrip(dialect, renderer, doc, NULL);
        test_expect_roundtrip_with(dialect, narrow, doc, NULL, false);
        amark_node_destroy(doc);
    }

    NAOS_CHECK_UINT_EQ(2u, strikes);
    NAOS_CHECK_UINT_EQ(2u, tasks);

    test_spec_examples_free(examples, count);
    amark_markdown_renderer_destroy(narrow);
    amark_markdown_renderer_destroy(renderer);
    amark_dialect_destroy(dialect);
}

/* clang-format off */
NAOS_SUITE(syntax_gfm_markdown,
    NAOS_SET_SETUP(install_allocator),
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(register_rejects_null),
    NAOS_ADD_TEST(table_markdown),
    NAOS_ADD_TEST(table_alignments),
    NAOS_ADD_TEST(table_cell_pipes),
    NAOS_ADD_TEST(table_cell_newlines),
    NAOS_ADD_TEST(table_empty_cells),
    NAOS_ADD_TEST(table_in_containers),
    NAOS_ADD_TEST(table_cell_multiline_html_is_rejected),
    NAOS_ADD_TEST(delimiter_like_paragraph_lines),
    NAOS_ADD_TEST(delimiter_like_lines_parsed_and_wrapped),
    NAOS_ADD_TEST(delimiter_escape_scan_is_bounded),
    NAOS_ADD_TEST(strikethrough_markdown),
    NAOS_ADD_TEST(strikethrough_nesting_roundtrip),
    NAOS_ADD_TEST(strikethrough_text_tildes),
    NAOS_ADD_TEST(strikethrough_del_conditions),
    NAOS_ADD_TEST(strikethrough_del_ancestor_depth_cap),
    NAOS_ADD_TEST(strikethrough_mixed_emphasis_roundtrip),
    NAOS_ADD_TEST(strikethrough_emphasis_fuzz_roundtrip),
    NAOS_ADD_TEST(strikethrough_next_to_unknown_extension),
    NAOS_ADD_TEST(task_list_marker_markdown),
    NAOS_ADD_TEST(task_marker_like_text_stays_text),
    NAOS_ADD_TEST(autolink_like_text_stays_text),
    NAOS_ADD_TEST(autolink_escape_outside_text),
    NAOS_ADD_TEST(autolink_links_roundtrip),
    NAOS_ADD_TEST(autolink_fuzz_roundtrip),
    NAOS_ADD_TEST(spec_autolink_examples_roundtrip),
    NAOS_ADD_TEST(user_can_override_hooks),
    NAOS_ADD_TEST(user_can_override_inline_hooks),
    NAOS_ADD_TEST(register_only_rules_in_dialect),
    NAOS_ADD_TEST(register_reports_no_memory),
    NAOS_ADD_TEST(hooks_have_no_render_state),
    NAOS_ADD_TEST(spec_table_examples_roundtrip),
    NAOS_ADD_TEST(spec_inline_rule_examples_roundtrip)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(syntax_gfm_markdown)
)
/* clang-format on */
