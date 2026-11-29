/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * HTML の描画の入口のテスト。設定の既定値、引数エラーで何も出力しないこと、既存内容の後ろへの追記
 * （既存内容が改行で終わらなくても先頭に改行を足さない）、段落や text を起点にした部分木の描画、
 * 同じ入力での同一出力、描画の前後で木の値とリンクが変わらないこと、未定義の soft break の拒否、
 * 未登録の拡張種別の透過、確保失敗で出力先が呼び出し前に戻ること、レンダラの生成と破棄の資源、
 * 生成・登録・描画の失敗注入の網羅パターン、深さ 10 万段の木の描画、決定的な計数（訪問回数・出力長・
 * 確保回数）による線形性を確かめる。
 */
#include <amark/buffer.h>
#include <amark/error.h>
#include <amark/html.h>
#include <amark/memory.h>
#include <amark/node.h>
#include <amark/node_kind.h>
#include <amark/slice.h>

#include <naos/naos.h>

#include "support/test_allocator.h"
#include "support/test_tree.h"

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

/* 未定義の soft break の値 */
#define TEST_SOFTBREAK_UNDEFINED ((amark_html_softbreak_t)99)

/* 確保失敗のテストで使う長い text の最大長 */
#define TEST_LONG_TEXT_MAX 4096

NAOS_TEARDOWN(restore_default)
{
    test_allocator_uninstall();
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_allocator_set(NULL));
}

/* text を 1 つ持つ段落を doc の末尾に加えて段落を返す */
static amark_node_t *test_add_paragraph(amark_node_t *doc, const char *text)
{
    amark_node_t *paragraph = test_tree_node(AMARK_NODE_PARAGRAPH);

    NAOS_REQUIRE_NOT_NULL(test_tree_add(doc, paragraph));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_literal(AMARK_NODE_TEXT, text)));

    return paragraph;
}

/* 2 つの段落（"a<b" と "c&d"）を持つ文書を作る */
static amark_node_t *test_make_document(void)
{
    amark_node_t *doc = test_tree_node(AMARK_NODE_DOCUMENT);

    NAOS_REQUIRE_NOT_NULL(doc);
    test_add_paragraph(doc, "a<b");
    test_add_paragraph(doc, "c&d");

    return doc;
}

/* out の内容が expected と一致することを確かめる */
static void test_check_out(const amark_buffer_t *out, const char *expected)
{
    NAOS_CHECK_MEM_EQ(expected, strlen(expected), out->data, out->len);
}

/* 既定の設定で root を空のバッファへ描画し、expected と一致することを確かめる */
static void test_check_render(const amark_node_t *root, const char *expected)
{
    amark_buffer_t out;

    amark_buffer_init(&out);
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_render(root, NULL, &out));
    test_check_out(&out, expected);
    amark_buffer_deinit(&out);
}

/* 設定の初期化は安全な既定値にする（1.1、8.4 の前提）。NULL は何もしない */
NAOS_TEST(options_init_sets_defaults)
{
    amark_html_options_t opts;

    memset(&opts, 0xFF, sizeof(opts));
    amark_html_options_init(&opts);
    NAOS_CHECK_FALSE(opts.allow_raw_html);
    NAOS_CHECK_FALSE(opts.allow_dangerous_urls);
    NAOS_CHECK_INT_EQ(AMARK_HTML_SOFTBREAK_NEWLINE, opts.softbreak);

    amark_html_options_init(NULL);
}

/* 根または出力先が NULL なら何も出力せず不正な引数のエラーを返す（1.5） */
NAOS_TEST(render_rejects_null_arguments)
{
    amark_node_t *doc = test_make_document();
    amark_html_renderer_t *renderer = NULL;
    amark_buffer_t out;

    amark_buffer_init(&out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&out, "keep"));

    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_html_render(NULL, NULL, &out));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_html_render(doc, NULL, NULL));
    test_check_out(&out, "keep");

    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_html_renderer_create(NULL, NULL));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_create(NULL, &renderer));
    NAOS_REQUIRE_NOT_NULL(renderer);

    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_html_renderer_render(NULL, doc, &out));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_html_renderer_render(renderer, NULL, &out));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_html_renderer_render(renderer, doc, NULL));
    test_check_out(&out, "keep");

    amark_html_renderer_destroy(renderer);
    amark_buffer_deinit(&out);
    amark_node_destroy(doc);
}

/* document は自身のタグを出さず、段落と text を出力する */
NAOS_TEST(render_document_paragraphs_and_text)
{
    amark_node_t *doc = test_make_document();
    amark_node_t *empty = test_tree_node(AMARK_NODE_DOCUMENT);

    test_check_render(doc, "<p>a&lt;b</p>\n<p>c&amp;d</p>\n");

    NAOS_REQUIRE_NOT_NULL(empty);
    test_check_render(empty, "");

    amark_node_destroy(empty);
    amark_node_destroy(doc);
}

/*
 * 出力先の既存の内容の後ろに追記し、既存の内容は変えない。既存の内容が改行で終わらなくても先頭に改行を
 * 足さない（1.1、1.7）
 */
NAOS_TEST(render_appends_after_existing_content)
{
    amark_node_t *doc = test_make_document();
    amark_html_renderer_t *renderer = NULL;
    amark_buffer_t out;

    amark_buffer_init(&out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&out, "prefix"));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_render(doc, NULL, &out));
    test_check_out(&out, "prefix<p>a&lt;b</p>\n<p>c&amp;d</p>\n");

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_create(NULL, &renderer));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_renderer_render(renderer, doc, &out));
    test_check_out(&out, "prefix<p>a&lt;b</p>\n<p>c&amp;d</p>\n<p>a&lt;b</p>\n<p>c&amp;d</p>\n");

    amark_buffer_clear(&out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&out, "line\n"));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_renderer_render(renderer, doc, &out));
    test_check_out(&out, "line\n<p>a&lt;b</p>\n<p>c&amp;d</p>\n");

    amark_html_renderer_destroy(renderer);
    amark_buffer_deinit(&out);
    amark_node_destroy(doc);
}

/* 段落や text を起点にすると、そのノードと子孫だけを木の中と同じ規則で出力する（1.2） */
NAOS_TEST(render_subtree_from_paragraph_and_text)
{
    amark_node_t *doc = test_make_document();
    amark_node_t *second = amark_node_get_last_child(doc);
    amark_node_t *text = amark_node_get_first_child(second);
    amark_buffer_t out;

    test_check_render(second, "<p>c&amp;d</p>\n");
    test_check_render(text, "c&amp;d");

    /* 既存内容の後ろでも、部分木の先頭に改行を足さない */
    amark_buffer_init(&out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&out, "x"));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_render(second, NULL, &out));
    test_check_out(&out, "x<p>c&amp;d</p>\n");

    amark_buffer_deinit(&out);
    amark_node_destroy(doc);
}

/* 未登録の拡張種別は自身のマークアップを出さず子を通常どおり出力する */
NAOS_TEST(render_extension_kind_is_transparent)
{
    amark_node_registry_t *registry = NULL;
    amark_node_kind_desc_t desc;
    const amark_node_kind_t *kind = NULL;
    amark_node_t *doc = test_tree_node(AMARK_NODE_DOCUMENT);
    amark_node_t *ext = NULL;

    NAOS_REQUIRE_NOT_NULL(doc);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_create(&registry));

    memset(&desc, 0, sizeof(desc));
    desc.name = amark_slice_from_cstr("box");
    desc.category = AMARK_NODE_CATEGORY_BLOCK;
    desc.content = AMARK_NODE_CONTENT_BLOCKS;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_add(registry, &desc, &kind));

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create_with_kind(kind, &ext));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(doc, ext));
    test_add_paragraph(ext, "in");
    test_add_paragraph(doc, "out");

    test_check_render(doc, "<p>in</p>\n<p>out</p>\n");
    test_check_render(ext, "<p>in</p>\n");

    amark_node_destroy(doc);
    amark_node_registry_destroy(registry);
}

/* 同じ木と同じ設定では毎回同一のバイト列を出力し、単発の描画とレンダラの描画も同じになる（1.6） */
NAOS_TEST(render_is_deterministic)
{
    amark_node_t *doc = test_make_document();
    amark_html_renderer_t *renderer = NULL;
    amark_buffer_t first;
    amark_buffer_t second;
    amark_buffer_t third;

    amark_buffer_init(&first);
    amark_buffer_init(&second);
    amark_buffer_init(&third);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_create(NULL, &renderer));

    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_render(doc, NULL, &first));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_render(doc, NULL, &second));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_renderer_render(renderer, doc, &third));
    NAOS_CHECK_MEM_EQ(first.data, first.len, second.data, second.len);
    NAOS_CHECK_MEM_EQ(first.data, first.len, third.data, third.len);

    amark_html_renderer_destroy(renderer);
    amark_buffer_deinit(&third);
    amark_buffer_deinit(&second);
    amark_buffer_deinit(&first);
    amark_node_destroy(doc);
}

/* 描画の前後で木の構造（リンク）と値を変更しない（1.4） */
NAOS_TEST(render_does_not_change_tree)
{
    amark_node_t *doc = test_make_document();
    amark_node_t *first = amark_node_get_first_child(doc);
    amark_node_t *last = amark_node_get_last_child(doc);
    amark_node_t *text = amark_node_get_first_child(first);
    amark_buffer_t out;
    amark_slice_t literal;

    amark_buffer_init(&out);
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_render(doc, NULL, &out));

    NAOS_CHECK_PTR_EQ(NULL, amark_node_get_parent(doc));
    NAOS_CHECK_PTR_EQ(first, amark_node_get_first_child(doc));
    NAOS_CHECK_PTR_EQ(last, amark_node_get_last_child(doc));
    NAOS_CHECK_PTR_EQ(last, amark_node_get_next(first));
    NAOS_CHECK_PTR_EQ(first, amark_node_get_previous(last));
    NAOS_CHECK_PTR_EQ(NULL, amark_node_get_next(last));
    NAOS_CHECK_PTR_EQ(doc, amark_node_get_parent(first));
    NAOS_CHECK_PTR_EQ(first, amark_node_get_parent(text));
    NAOS_CHECK_PTR_EQ(text, amark_node_get_last_child(first));
    NAOS_CHECK_PTR_EQ(NULL, amark_node_get_first_child(text));

    literal = amark_node_get_literal(text);
    NAOS_CHECK_MEM_EQ("a<b", (size_t)3, literal.data, literal.len);
    literal = amark_node_get_literal(amark_node_get_first_child(last));
    NAOS_CHECK_MEM_EQ("c&d", (size_t)3, literal.data, literal.len);

    amark_buffer_deinit(&out);
    amark_node_destroy(doc);
}

/* 未定義の soft break は何も出力せず不正な引数のエラーを返し、*renderer を変更しない（8.4） */
NAOS_TEST(undefined_softbreak_is_rejected)
{
    amark_node_t *doc = test_make_document();
    amark_html_renderer_t *renderer = (amark_html_renderer_t *)&renderer;
    amark_html_renderer_t *const sentinel = renderer;
    amark_html_options_t opts;
    amark_buffer_t out;

    amark_buffer_init(&out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&out, "keep"));

    amark_html_options_init(&opts);
    opts.softbreak = TEST_SOFTBREAK_UNDEFINED;
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_html_render(doc, &opts, &out));
    test_check_out(&out, "keep");
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_html_renderer_create(&opts, &renderer));
    NAOS_CHECK_PTR_EQ(sentinel, renderer);

    /* 定義済みの 3 値は受け入れる */
    opts.softbreak = AMARK_HTML_SOFTBREAK_SPACE;
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_render(doc, &opts, &out));
    opts.softbreak = AMARK_HTML_SOFTBREAK_HARDBREAK;
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_render(doc, &opts, &out));
    opts.softbreak = AMARK_HTML_SOFTBREAK_NEWLINE;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_create(&opts, &renderer));
    NAOS_REQUIRE_NOT_NULL(renderer);
    NAOS_CHECK_TRUE(renderer != sentinel);

    amark_html_renderer_destroy(renderer);
    amark_buffer_deinit(&out);
    amark_node_destroy(doc);
}

/*
 * レンダラの生成で確保に失敗すれば AMARK_ERROR_NO_MEMORY を返し *renderer を変更しない。破棄で生存
 * ブロック数が 0 に戻る。NULL の破棄は何もしない（12.4、12.5）
 */
NAOS_TEST(renderer_lifecycle_releases_memory)
{
    amark_html_renderer_t *renderer = (amark_html_renderer_t *)&renderer;
    amark_html_renderer_t *const sentinel = renderer;
    amark_html_options_t opts;

    test_allocator_install();

    test_allocator_fail_after(0);
    NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, amark_html_renderer_create(NULL, &renderer));
    NAOS_CHECK_PTR_EQ(sentinel, renderer);
    NAOS_CHECK_UINT_EQ(0, test_allocator_stats().live);
    test_allocator_never_fail();

    amark_html_options_init(&opts);
    opts.allow_raw_html = true;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_create(&opts, &renderer));
    NAOS_REQUIRE_NOT_NULL(renderer);
    amark_html_renderer_destroy(renderer);
    NAOS_CHECK_UINT_EQ(0, test_allocator_stats().live);

    amark_html_renderer_destroy(NULL);
}

/*
 * 描画は出力先の伸長以外を確保せず、完了時に何も残さない。出力先の伸長に失敗すれば、途中まで書いた出力を
 * 取り消して出力先を呼び出し前の内容に戻してエラーを返す（12.3、12.6）
 */
NAOS_TEST(render_rolls_back_on_allocation_failure)
{
    static char long_text[TEST_LONG_TEXT_MAX + 1];
    static const char first_html[] = "<p>a&lt;b</p>\n";
    amark_node_t *doc = NULL;
    amark_node_t *partial = NULL;
    amark_html_renderer_t *renderer = NULL;
    amark_buffer_t out;
    test_allocator_stats_t before;
    size_t cap;

    test_allocator_install();
    doc = test_make_document();
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_create(NULL, &renderer));
    amark_buffer_init(&out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&out, "keep"));

    /*
     * 最初の段落は今の容量に収まり、2 つ目の段落の text は容量より長い文書を作る。伸長が失敗するのは
     * 最初の段落を書いた後なので、途中まで書いた出力の取り消しを確かめられる
     */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_reserve(&out, sizeof(first_html) - 1));
    cap = out.cap;
    NAOS_REQUIRE_TRUE(cap < TEST_LONG_TEXT_MAX);
    memset(long_text, 'x', cap);
    long_text[cap] = '\0';
    partial = test_tree_node(AMARK_NODE_DOCUMENT);
    NAOS_REQUIRE_NOT_NULL(partial);
    test_add_paragraph(partial, "a<b");
    test_add_paragraph(partial, long_text);

    test_allocator_fail_after(0);
    NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, amark_html_render(partial, NULL, &out));
    test_check_out(&out, "keep");
    NAOS_CHECK_UINT_EQ(cap, out.cap);

    NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, amark_html_renderer_render(renderer, partial, &out));
    test_check_out(&out, "keep");
    NAOS_CHECK_UINT_EQ(cap, out.cap);
    test_allocator_never_fail();

    /* 出力先を十分に伸長しておけば、描画は確保しない */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_reserve(&out, 256));
    before = test_allocator_stats();
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_render(doc, NULL, &out));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_renderer_render(renderer, doc, &out));
    NAOS_CHECK_UINT_EQ(before.allocations, test_allocator_stats().allocations);
    NAOS_CHECK_UINT_EQ(before.live, test_allocator_stats().live);
    test_check_out(&out, "keep<p>a&lt;b</p>\n<p>c&amp;d</p>\n<p>a&lt;b</p>\n<p>c&amp;d</p>\n");

    amark_buffer_deinit(&out);
    amark_html_renderer_destroy(renderer);
    amark_node_destroy(partial);
    amark_node_destroy(doc);
    NAOS_CHECK_UINT_EQ(0, test_allocator_stats().live);
}

/* 失敗注入で使う豊富な文書の長い text の長さ（出力先の伸長を複数回起こす） */
#define TEST_INJECT_TEXT_LEN 300u

/* フックを登録する種別の数（フック表の伸長を複数回起こす） */
#define TEST_MARKER_HOOKS 9u

/* 深い木の段数（13.1） */
#define TEST_DEEP_DEPTH 100000u

/* 線形性の確認の基準の大きさ n（10n も確かめる）。平坦な文書は段落数、他は段数 */
#define TEST_LINEAR_FLAT_PARAGRAPHS 5000u
#define TEST_LINEAR_IMAGE_DEPTH 1000u
#define TEST_LINEAR_QUOTE_DEPTH 10000u

/* 失敗注入でフックを登録する種別と、各フックが ENTER で書く目印 */
static const amark_node_type_t test_marker_types[TEST_MARKER_HOOKS] = {
    AMARK_NODE_PARAGRAPH, AMARK_NODE_TEXT,  AMARK_NODE_EMPHASIS, AMARK_NODE_STRONG,      AMARK_NODE_CODE,
    AMARK_NODE_LINK,      AMARK_NODE_IMAGE, AMARK_NODE_HEADING,  AMARK_NODE_BLOCK_QUOTE,
};
static const char *const test_marker_names[TEST_MARKER_HOOKS] = {"[P]", "[T]", "[E]", "[S]", "[C]",
                                                                 "[L]", "[I]", "[H]", "[Q]"};

/* ENTER で user_data の目印を書き、組み込みの出力へ委譲するフック */
static amark_error_t test_marker_hook(amark_html_context_t *ctx, const amark_node_t *node,
                                      amark_node_iter_event_t event, void *user_data)
{
    amark_error_t error;

    (void)node;
    if (event == AMARK_NODE_ITER_ENTER)
    {
        error = amark_html_context_write(ctx, amark_slice_from_cstr((const char *)user_data));
        if (error != AMARK_OK)
        {
            return error;
        }
    }

    return amark_html_context_render_default(ctx);
}

/* 訪問関数の呼び出しを ENTER と EXIT に分けて数える */
typedef struct test_visit_counter
{
    size_t enters;
    size_t exits;
} test_visit_counter_t;

/* user_data の計数器で訪問を数え、組み込みの出力へ委譲するフック */
static amark_error_t test_count_hook(amark_html_context_t *ctx, const amark_node_t *node, amark_node_iter_event_t event,
                                     void *user_data)
{
    test_visit_counter_t *counter = (test_visit_counter_t *)user_data;

    (void)node;
    if (event == AMARK_NODE_ITER_ENTER)
    {
        counter->enters++;
    }
    else
    {
        counter->exits++;
    }

    return amark_html_context_render_default(ctx);
}

/*
 * heading、block quote の中の段落（長い text、強調、強い強調、コード、リンク、画像）を持つ文書を作る。
 * 描画は出力先の伸長を複数回起こし、フックの委譲と alt の平坦化を通る
 */
static amark_node_t *test_make_rich_document(void)
{
    static char long_text[TEST_INJECT_TEXT_LEN + 1];
    amark_node_t *doc = test_tree_node(AMARK_NODE_DOCUMENT);
    amark_node_t *heading = test_tree_node(AMARK_NODE_HEADING);
    amark_node_t *quote = test_tree_node(AMARK_NODE_BLOCK_QUOTE);
    amark_node_t *paragraph = test_tree_node(AMARK_NODE_PARAGRAPH);
    amark_node_t *emphasis = test_tree_node(AMARK_NODE_EMPHASIS);
    amark_node_t *strong = test_tree_node(AMARK_NODE_STRONG);
    amark_node_t *link = test_tree_link(AMARK_NODE_LINK, "/u v", "t\"");
    amark_node_t *image = test_tree_link(AMARK_NODE_IMAGE, "/i", "");

    memset(long_text, 'x', TEST_INJECT_TEXT_LEN);
    long_text[TEST_INJECT_TEXT_LEN] = '\0';
    long_text[0] = '<';

    NAOS_REQUIRE_NOT_NULL(doc);
    NAOS_REQUIRE_NOT_NULL(test_tree_add(doc, heading));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(heading, test_tree_literal(AMARK_NODE_TEXT, "h")));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(doc, quote));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(quote, paragraph));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_literal(AMARK_NODE_TEXT, long_text)));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, emphasis));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(emphasis, test_tree_literal(AMARK_NODE_TEXT, "e")));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, strong));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(strong, test_tree_literal(AMARK_NODE_TEXT, "s")));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_literal(AMARK_NODE_CODE, "c&")));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, link));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(link, test_tree_literal(AMARK_NODE_TEXT, "l")));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, image));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(image, test_tree_literal(AMARK_NODE_TEXT, "a")));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(image, test_tree_literal(AMARK_NODE_CODE, "<b>")));

    return doc;
}

/* 豊富な文書の、目印のフックを全種別に登録したときの出力（"keep" の後ろ） */
static void test_append_rich_hooked(amark_buffer_t *expected)
{
    size_t i;

    NAOS_REQUIRE_INT_EQ(AMARK_OK,
                        amark_buffer_append_cstr(expected, "[H]\n<h1>[T]h</h1>\n[Q]\n<blockquote>\n[P]\n<p>[T]&lt;"));
    for (i = 1; i < TEST_INJECT_TEXT_LEN; i++)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_char(expected, 'x'));
    }

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(expected, "[E]<em>[T]e</em>[S]<strong>[T]s</strong>"
                                                                     "[C]<code>c&amp;</code>"
                                                                     "[L]<a href=\"/u%20v\" title=\"t&quot;\">[T]l</a>"
                                                                     "[I]<img src=\"/i\" alt=\"a&lt;b&gt;\" /></p>\n"
                                                                     "</blockquote>\n"));
}

/* 豊富な文書の既定の出力 */
static void test_append_rich_default(amark_buffer_t *expected)
{
    size_t i;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(expected, "<h1>h</h1>\n<blockquote>\n<p>&lt;"));
    for (i = 1; i < TEST_INJECT_TEXT_LEN; i++)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_char(expected, 'x'));
    }

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(expected, "<em>e</em><strong>s</strong><code>c&amp;</code>"
                                                                     "<a href=\"/u%20v\" title=\"t&quot;\">l</a>"
                                                                     "<img src=\"/i\" alt=\"a&lt;b&gt;\" /></p>\n"
                                                                     "</blockquote>\n"));
}

/* renderer に先頭から count 個の目印のフックを登録する */
static amark_error_t test_register_markers(amark_html_renderer_t *renderer, size_t count)
{
    amark_error_t error = AMARK_OK;
    size_t i;

    for (i = 0; (error == AMARK_OK) && (i < count); i++)
    {
        error = amark_html_renderer_set_hook(renderer, amark_node_kind_get_standard(test_marker_types[i]),
                                             test_marker_hook, (void *)test_marker_names[i]);
    }

    return error;
}

/*
 * renderer の登録内容が「先頭から registered 個の目印のフック」と同じであることを、同じ登録をした参照の
 * レンダラとの出力の一致で確かめる。確保の失敗注入を解除してから描画する
 */
static void test_check_registered(const amark_html_renderer_t *renderer, const amark_node_t *doc, size_t registered)
{
    amark_html_renderer_t *reference = NULL;
    amark_buffer_t actual;
    amark_buffer_t expected;

    test_allocator_never_fail();
    amark_buffer_init(&actual);
    amark_buffer_init(&expected);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_create(NULL, &reference));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, test_register_markers(reference, registered));

    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_renderer_render(renderer, doc, &actual));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_renderer_render(reference, doc, &expected));
    NAOS_CHECK_MEM_EQ(expected.data, expected.len, actual.data, actual.len);

    amark_html_renderer_destroy(reference);
    amark_buffer_deinit(&expected);
    amark_buffer_deinit(&actual);
}

/*
 * レンダラの生成、フックの登録、出力先が伸長する描画（レンダラと単発）の一連を、成功する確保の回数 k を
 * 0 から 1 ずつ増やして失敗させる網羅パターンで行う。各回の失敗で AMARK_ERROR_NO_MEMORY を返し、
 * 出力引数（*renderer）・登録内容・出力先の内容が呼び出し前のままで、後片付け後に生存ブロック数が 0 に
 * 戻る。すべて成功した回の出力は期待どおりになる（12.2〜12.5）
 */
NAOS_TEST(render_failure_injection_is_exhaustive)
{
    size_t create_failures = 0;
    size_t hook_failures = 0;
    size_t render_failures = 0;
    size_t oneshot_failures = 0;
    bool done = false;
    size_t k;

    test_allocator_install();

    for (k = 0; !done; k++)
    {
        amark_html_renderer_t *renderer = (amark_html_renderer_t *)&renderer;
        amark_html_renderer_t *const sentinel = renderer;
        amark_node_t *doc = test_make_rich_document();
        amark_buffer_t out;
        amark_buffer_t expected;
        size_t hooked_len = 0;
        amark_error_t error;

        amark_buffer_init(&out);
        amark_buffer_init(&expected);
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&out, "keep"));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&expected, "keep"));
        test_append_rich_hooked(&expected);
        hooked_len = expected.len;
        test_append_rich_default(&expected);

        test_allocator_fail_after(k);
        error = amark_html_renderer_create(NULL, &renderer);
        if (error != AMARK_OK)
        {
            NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, error);
            NAOS_CHECK_PTR_EQ(sentinel, renderer);
            create_failures++;
        }
        else
        {
            size_t i;

            for (i = 0; (error == AMARK_OK) && (i < TEST_MARKER_HOOKS); i++)
            {
                error = amark_html_renderer_set_hook(renderer, amark_node_kind_get_standard(test_marker_types[i]),
                                                     test_marker_hook, (void *)test_marker_names[i]);
                if (error != AMARK_OK)
                {
                    NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, error);
                    test_check_registered(renderer, doc, i);
                    hook_failures++;
                }
            }

            if (error == AMARK_OK)
            {
                error = amark_html_renderer_render(renderer, doc, &out);
                if (error != AMARK_OK)
                {
                    NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, error);
                    test_check_out(&out, "keep");
                    render_failures++;
                }
            }

            if (error == AMARK_OK)
            {
                NAOS_CHECK_MEM_EQ(expected.data, hooked_len, out.data, out.len);
                error = amark_html_render(doc, NULL, &out);
                if (error != AMARK_OK)
                {
                    NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, error);
                    NAOS_CHECK_MEM_EQ(expected.data, hooked_len, out.data, out.len);
                    oneshot_failures++;
                }
            }

            if (error == AMARK_OK)
            {
                NAOS_CHECK_MEM_EQ(expected.data, expected.len, out.data, out.len);
                done = true;
            }

            amark_html_renderer_destroy(renderer);
        }

        test_allocator_never_fail();
        amark_buffer_deinit(&expected);
        amark_buffer_deinit(&out);
        amark_node_destroy(doc);
        NAOS_CHECK_UINT_EQ(0, test_allocator_stats().live);
    }

    /* 生成・登録・2 つの描画のそれぞれで少なくとも 1 回ずつ失敗を注入した */
    NAOS_CHECK_UINT_EQ(1, create_failures);
    NAOS_CHECK_UINT_GT(hook_failures, 0);
    NAOS_CHECK_UINT_GT(render_failures, 0);
    NAOS_CHECK_UINT_GT(oneshot_failures, 0);
}

/* 豊富な文書の描画は、出力先の伸長以外を確保せず、完了時に出力先の領域以外を残さない（12.6） */
NAOS_TEST(render_keeps_only_output_growth)
{
    amark_node_t *doc = NULL;
    amark_html_renderer_t *renderer = NULL;
    amark_buffer_t expected;
    amark_buffer_t out;
    test_allocator_stats_t before;
    test_allocator_stats_t after;

    test_allocator_install();
    doc = test_make_rich_document();
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_create(NULL, &renderer));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, test_register_markers(renderer, TEST_MARKER_HOOKS));
    amark_buffer_init(&expected);
    test_append_rich_hooked(&expected);
    test_append_rich_default(&expected);

    /* 空の出力先: 描画で増える生存ブロックは出力先の領域 1 つだけで、解放は起きない */
    amark_buffer_init(&out);
    before = test_allocator_stats();
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_renderer_render(renderer, doc, &out));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_render(doc, NULL, &out));
    after = test_allocator_stats();
    NAOS_CHECK_MEM_EQ(expected.data, expected.len, out.data, out.len);
    NAOS_CHECK_UINT_EQ(before.live + 1u, after.live);
    NAOS_CHECK_UINT_EQ(before.deallocations, after.deallocations);
    NAOS_CHECK_UINT_EQ(before.bytes_live + out.cap + 1u, after.bytes_live);

    /* 出力全体を収める容量を確保済みの出力先: 描画は 1 回も確保しない */
    amark_buffer_clear(&out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_reserve(&out, expected.len));
    before = test_allocator_stats();
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_renderer_render(renderer, doc, &out));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_render(doc, NULL, &out));
    after = test_allocator_stats();
    NAOS_CHECK_MEM_EQ(expected.data, expected.len, out.data, out.len);
    NAOS_CHECK_UINT_EQ(before.allocations, after.allocations);
    NAOS_CHECK_UINT_EQ(before.deallocations, after.deallocations);
    NAOS_CHECK_UINT_EQ(before.live, after.live);

    amark_buffer_deinit(&out);
    amark_buffer_deinit(&expected);
    amark_html_renderer_destroy(renderer);
    amark_node_destroy(doc);
    NAOS_CHECK_UINT_EQ(0, test_allocator_stats().live);
}

/* buf の末尾に text を count 回加える */
static void test_append_repeat(amark_buffer_t *buf, const char *text, size_t count)
{
    size_t i;

    for (i = 0; i < count; i++)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(buf, text));
    }
}

/* parent の下に type のノードを depth 段の鎖として加え（親を先に付けてから子を足す）、最も深いノードを返す */
static amark_node_t *test_add_chain(amark_node_t *parent, amark_node_type_t type, size_t depth)
{
    amark_node_t *current = parent;
    size_t i;

    for (i = 0; i < depth; i++)
    {
        amark_node_t *child = test_tree_node(type);

        NAOS_REQUIRE_NOT_NULL(test_tree_add(current, child));
        current = child;
    }

    return current;
}

/* 2 以上の value について floor(log2(value))、1 以下は 0 */
static size_t test_floor_log2(size_t value)
{
    size_t bits = 0;

    while (value > 1u)
    {
        value >>= 1;
        bits++;
    }

    return bits;
}

/* 1 回の描画の決定的な計数 */
typedef struct test_render_cost
{
    size_t visits;      /* 訪問関数（計数のフック）の呼び出し回数 */
    size_t len;         /* 出力のバイト数 */
    size_t allocations; /* 空の出力先への描画中の確保回数 */
} test_render_cost_t;

/*
 * doc を描画して決定的な計数を返す。計数のフックを doc の全種別（document、paragraph、text、block quote、
 * emphasis、image）に登録したレンダラで、空の出力先と、出力全体を収める容量を確保済みの出力先へ描画し、
 * 単発の描画（フックなし）でも描画する。どの出力も expected と一致することと、確保の上限を確かめる:
 * - 空の出力先: 出力先の容量は倍々に伸長する（amark/buffer.h の契約）ので、k 回目の伸長は直前の容量
 *   （1 回目の容量の 2^(k-2) 倍以上、1 回目の容量は 1 以上）を超える長さを要求したときに起き、要求は
 *   最終の出力長 len 以下。よって伸長は floor(log2(len)) + 2 回以下。生存ブロックの増分は出力先の領域 1 つ
 * - 確保済みの出力先: 確保は 0 回（フック表・走査・alt の平坦化は描画中に確保しない）
 */
static test_render_cost_t test_measure_render(const amark_node_t *doc, const amark_buffer_t *expected)
{
    static const amark_node_type_t types[] = {
        AMARK_NODE_DOCUMENT,    AMARK_NODE_PARAGRAPH, AMARK_NODE_TEXT,
        AMARK_NODE_BLOCK_QUOTE, AMARK_NODE_EMPHASIS,  AMARK_NODE_IMAGE,
    };
    test_render_cost_t cost;
    test_visit_counter_t counter;
    amark_html_renderer_t *renderer = NULL;
    amark_buffer_t out;
    test_allocator_stats_t before;
    test_allocator_stats_t after;
    size_t i;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_create(NULL, &renderer));
    for (i = 0; i < (sizeof(types) / sizeof(types[0])); i++)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_set_hook(renderer, amark_node_kind_get_standard(types[i]),
                                                                   test_count_hook, &counter));
    }

    /* 空の出力先 */
    memset(&counter, 0, sizeof(counter));
    amark_buffer_init(&out);
    before = test_allocator_stats();
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_renderer_render(renderer, doc, &out));
    after = test_allocator_stats();
    NAOS_CHECK_MEM_EQ(expected->data, expected->len, out.data, out.len);
    cost.visits = counter.enters + counter.exits;
    cost.len = out.len;
    cost.allocations = after.allocations - before.allocations;
    NAOS_CHECK_UINT_LE(cost.allocations, test_floor_log2(cost.len) + 2u);
    NAOS_CHECK_UINT_EQ(before.live + 1u, after.live);
    NAOS_CHECK_UINT_EQ(before.deallocations, after.deallocations);

    /* 確保済みの出力先 */
    memset(&counter, 0, sizeof(counter));
    amark_buffer_clear(&out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_reserve(&out, expected->len));
    before = test_allocator_stats();
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_renderer_render(renderer, doc, &out));
    after = test_allocator_stats();
    NAOS_CHECK_MEM_EQ(expected->data, expected->len, out.data, out.len);
    NAOS_CHECK_UINT_EQ(cost.visits, counter.enters + counter.exits);
    NAOS_CHECK_UINT_EQ(before.allocations, after.allocations);
    NAOS_CHECK_UINT_EQ(before.live, after.live);

    /* 単発の描画（フックなし）も同じ出力で、確保済みなら確保しない */
    amark_buffer_clear(&out);
    before = test_allocator_stats();
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_render(doc, NULL, &out));
    after = test_allocator_stats();
    NAOS_CHECK_MEM_EQ(expected->data, expected->len, out.data, out.len);
    NAOS_CHECK_UINT_EQ(before.allocations, after.allocations);

    amark_buffer_deinit(&out);
    amark_html_renderer_destroy(renderer);

    return cost;
}

/* count 個の段落（それぞれ text "a<" を 1 つ持つ）を持つ平坦な文書。ノード数は 2 * count + 1 */
static amark_node_t *test_make_flat_document(size_t count, amark_buffer_t *expected)
{
    amark_node_t *doc = test_tree_node(AMARK_NODE_DOCUMENT);
    size_t i;

    NAOS_REQUIRE_NOT_NULL(doc);
    for (i = 0; i < count; i++)
    {
        test_add_paragraph(doc, "a<");
    }

    test_append_repeat(expected, "<p>a&lt;</p>\n", count);

    return doc;
}

/*
 * 平坦な文書（n = 1 万、10n = 10 万ノード）: 訪問回数は木のイベント数（document と段落は 2 回、text は
 * 1 回）に一致し、出力長は期待値と一致して段落数に比例し、確保は出力先の伸長による対数回だけ（13.2）
 */
NAOS_TEST(render_flat_document_is_linear)
{
    test_render_cost_t costs[2];
    size_t counts[2];
    size_t i;

    test_allocator_install();
    counts[0] = TEST_LINEAR_FLAT_PARAGRAPHS;
    counts[1] = TEST_LINEAR_FLAT_PARAGRAPHS * 10u;

    for (i = 0; i < 2u; i++)
    {
        amark_buffer_t expected;
        amark_node_t *doc;

        amark_buffer_init(&expected);
        doc = test_make_flat_document(counts[i], &expected);
        costs[i] = test_measure_render(doc, &expected);
        NAOS_CHECK_UINT_EQ(2u + (3u * counts[i]), costs[i].visits);
        NAOS_CHECK_UINT_EQ(13u * counts[i], costs[i].len);
        amark_buffer_deinit(&expected);
        amark_node_destroy(doc);
    }

    NAOS_CHECK_UINT_EQ(costs[0].len * 10u, costs[1].len);
    NAOS_CHECK_UINT_EQ(0, test_allocator_stats().live);
}

/*
 * depth 段の入れ子の画像（各画像は text "a" と次の画像を持ち、最も深い画像は text だけ）を段落に置いた文書。
 * 出力は <p><img src="u" alt="a...a" /></p>（alt は depth 個の a）
 */
static amark_node_t *test_make_nested_images(size_t depth, amark_buffer_t *expected)
{
    amark_node_t *doc = test_tree_node(AMARK_NODE_DOCUMENT);
    amark_node_t *paragraph = test_tree_node(AMARK_NODE_PARAGRAPH);
    amark_node_t *current;
    size_t i;

    NAOS_REQUIRE_NOT_NULL(doc);
    NAOS_REQUIRE_NOT_NULL(test_tree_add(doc, paragraph));
    current = paragraph;
    for (i = 0; i < depth; i++)
    {
        amark_node_t *image = test_tree_link(AMARK_NODE_IMAGE, "u", "");

        NAOS_REQUIRE_NOT_NULL(test_tree_add(current, image));
        NAOS_REQUIRE_NOT_NULL(test_tree_add(image, test_tree_literal(AMARK_NODE_TEXT, "a")));
        current = image;
    }

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(expected, "<p><img src=\"u\" alt=\""));
    test_append_repeat(expected, "a", depth);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(expected, "\" /></p>\n"));

    return doc;
}

/*
 * 入れ子の画像（n = 1000、10n = 1 万段）: 外側の走査の訪問は document・段落・最も外側の画像の ENTER /
 * EXIT の 6 回だけで、子を省略した画像の子孫（入れ子の画像と text）は 0 回。alt の平坦化は 1 回の走査で、
 * 出力長は期待値と一致して段数に比例し、確保は出力先の伸長による対数回だけ（13.2）
 */
NAOS_TEST(render_nested_images_is_linear)
{
    static const size_t fixed = sizeof("<p><img src=\"u\" alt=\"") - 1u + sizeof("\" /></p>\n") - 1u;
    test_render_cost_t costs[2];
    size_t depths[2];
    size_t i;

    test_allocator_install();
    depths[0] = TEST_LINEAR_IMAGE_DEPTH;
    depths[1] = TEST_LINEAR_IMAGE_DEPTH * 10u;

    for (i = 0; i < 2u; i++)
    {
        amark_buffer_t expected;
        amark_node_t *doc;

        amark_buffer_init(&expected);
        doc = test_make_nested_images(depths[i], &expected);
        costs[i] = test_measure_render(doc, &expected);
        NAOS_CHECK_UINT_EQ(6u, costs[i].visits);
        NAOS_CHECK_UINT_EQ(fixed + depths[i], costs[i].len);
        amark_buffer_deinit(&expected);
        amark_node_destroy(doc);
    }

    NAOS_CHECK_UINT_EQ((costs[0].len - fixed) * 10u, costs[1].len - fixed);
    NAOS_CHECK_UINT_EQ(0, test_allocator_stats().live);
}

/* depth 段の block quote の最も深い所に段落（text "x"）を置いた文書 */
static amark_node_t *test_make_deep_quotes(size_t depth, amark_buffer_t *expected)
{
    amark_node_t *doc = test_tree_node(AMARK_NODE_DOCUMENT);

    NAOS_REQUIRE_NOT_NULL(doc);
    test_add_paragraph(test_add_chain(doc, AMARK_NODE_BLOCK_QUOTE, depth), "x");

    test_append_repeat(expected, "<blockquote>\n", depth);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(expected, "<p>x</p>\n"));
    test_append_repeat(expected, "</blockquote>\n", depth);

    return doc;
}

/*
 * 深い block quote（n = 1 万、10n = 10 万段。10 万段の描画がスタックあふれなく完了することも確かめる）:
 * 訪問回数は木のイベント数（document・block quote・段落は 2 回、text は 1 回）に一致し、出力長は期待値と
 * 一致して段数に比例し、確保は出力先の伸長による対数回だけ（13.1、13.2）
 */
NAOS_TEST(render_deep_block_quotes_is_linear)
{
    static const size_t fixed = sizeof("<p>x</p>\n") - 1u;
    static const size_t per_level = sizeof("<blockquote>\n") - 1u + sizeof("</blockquote>\n") - 1u;
    test_render_cost_t costs[2];
    size_t depths[2];
    size_t i;

    test_allocator_install();
    depths[0] = TEST_LINEAR_QUOTE_DEPTH;
    depths[1] = TEST_DEEP_DEPTH;
    NAOS_REQUIRE_UINT_EQ(depths[0] * 10u, depths[1]);

    for (i = 0; i < 2u; i++)
    {
        amark_buffer_t expected;
        amark_node_t *doc;

        amark_buffer_init(&expected);
        doc = test_make_deep_quotes(depths[i], &expected);
        costs[i] = test_measure_render(doc, &expected);
        NAOS_CHECK_UINT_EQ(5u + (2u * depths[i]), costs[i].visits);
        NAOS_CHECK_UINT_EQ(fixed + (per_level * depths[i]), costs[i].len);
        amark_buffer_deinit(&expected);
        amark_node_destroy(doc);
    }

    NAOS_CHECK_UINT_EQ((costs[0].len - fixed) * 10u, costs[1].len - fixed);
    NAOS_CHECK_UINT_EQ(0, test_allocator_stats().live);
}

/* 深さ 10 万段の emphasis の木の描画がスタックあふれなく完了し、期待どおりの出力になる（13.1） */
NAOS_TEST(render_deep_emphasis_tree)
{
    amark_node_t *doc = NULL;
    amark_node_t *paragraph = NULL;
    amark_node_t *deepest = NULL;
    amark_buffer_t expected;
    test_render_cost_t cost;

    test_allocator_install();
    doc = test_tree_node(AMARK_NODE_DOCUMENT);
    paragraph = test_tree_node(AMARK_NODE_PARAGRAPH);
    NAOS_REQUIRE_NOT_NULL(doc);
    NAOS_REQUIRE_NOT_NULL(test_tree_add(doc, paragraph));
    deepest = test_add_chain(paragraph, AMARK_NODE_EMPHASIS, TEST_DEEP_DEPTH);
    NAOS_REQUIRE_NOT_NULL(test_tree_add(deepest, test_tree_literal(AMARK_NODE_TEXT, "x")));

    amark_buffer_init(&expected);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&expected, "<p>"));
    test_append_repeat(&expected, "<em>", TEST_DEEP_DEPTH);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_char(&expected, 'x'));
    test_append_repeat(&expected, "</em>", TEST_DEEP_DEPTH);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&expected, "</p>\n"));

    cost = test_measure_render(doc, &expected);
    NAOS_CHECK_UINT_EQ(5u + (2u * TEST_DEEP_DEPTH), cost.visits);

    amark_buffer_deinit(&expected);
    amark_node_destroy(doc);
    NAOS_CHECK_UINT_EQ(0, test_allocator_stats().live);
}

/* clang-format off */
NAOS_SUITE(html_render,
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(options_init_sets_defaults),
    NAOS_ADD_TEST(render_rejects_null_arguments),
    NAOS_ADD_TEST(render_document_paragraphs_and_text),
    NAOS_ADD_TEST(render_appends_after_existing_content),
    NAOS_ADD_TEST(render_subtree_from_paragraph_and_text),
    NAOS_ADD_TEST(render_extension_kind_is_transparent),
    NAOS_ADD_TEST(render_is_deterministic),
    NAOS_ADD_TEST(render_does_not_change_tree),
    NAOS_ADD_TEST(undefined_softbreak_is_rejected),
    NAOS_ADD_TEST(renderer_lifecycle_releases_memory),
    NAOS_ADD_TEST(render_rolls_back_on_allocation_failure),
    NAOS_ADD_TEST(render_failure_injection_is_exhaustive),
    NAOS_ADD_TEST(render_keeps_only_output_growth),
    NAOS_ADD_TEST(render_flat_document_is_linear),
    NAOS_ADD_TEST(render_nested_images_is_linear),
    NAOS_ADD_TEST(render_deep_block_quotes_is_linear),
    NAOS_ADD_TEST(render_deep_emphasis_tree)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(html_render)
)
/* clang-format on */
