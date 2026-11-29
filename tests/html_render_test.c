/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * HTML の描画の入口のテスト。設定の既定値、引数エラーで何も出力しないこと、既存内容の後ろへの追記
 * （既存内容が改行で終わらなくても先頭に改行を足さない）、段落や text を起点にした部分木の描画、
 * 同じ入力での同一出力、描画の前後で木の値とリンクが変わらないこと、未定義の soft break の拒否、
 * 未登録の拡張種別の透過、確保失敗で出力先が呼び出し前に戻ること、レンダラの生成と破棄の資源を確かめる。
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
    NAOS_ADD_TEST(render_rolls_back_on_allocation_failure)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(html_render)
)
/* clang-format on */
