/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * Markdown の描画の入口のテスト。設定の既定値と未定義値の拒否、引数エラーで何も出力しないこと、既存内容の
 * 後ろへの追記（既存内容が改行で終わらなくても先頭に改行を足さない）、段落の間の空行 1 つ、ブロックの起点の
 * 末尾の改行 1 つとインラインの起点の改行なし、同じ入力での同一出力、描画の前後で木が変わらないこと、
 * フックの登録（引数エラー、標準種別と拡張種別への登録、置き換え、解除、利用者データ、フックのエラーでの
 * 巻き戻し）、フックのない拡張種別の透過と区切り、レンダラの生成と破棄の資源、描画の失敗注入で出力先が
 * 呼び出し前に戻り作業領域が残らないことを確かめる。生成・登録・描画（出力先・フレーム・プレフィックス・
 * 折り返しの一時領域の伸長）の失敗注入の網羅パターン、深さ 10 万段のブロック引用・リスト・強調の描画、
 * 決定的な計数（訪問回数・出力のバイト数・確保回数）による線形性も確かめる。
 */
#include <amark/buffer.h>
#include <amark/error.h>
#include <amark/markdown.h>
#include <amark/memory.h>
#include <amark/node.h>
#include <amark/node_iter.h>
#include <amark/node_kind.h>
#include <amark/slice.h>

#include <naos/naos.h>

#include "support/test_allocator.h"
#include "support/test_tree.h"

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

/* フックが返す独自のエラー（巻き戻しの確認用。foundation の任意のコードでよい） */
#define TEST_HOOK_ERROR AMARK_ERROR_INVALID_STATE

/* 失敗注入の回数の上限（描画が成功しないまま続く誤りでテストが止まらないようにする） */
#define TEST_MAX_INJECTIONS 10000u

NAOS_TEARDOWN(restore_default)
{
    test_allocator_uninstall();
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_allocator_set(NULL));
}

/* text を 1 つ持つ段落を parent の末尾に加えて段落を返す */
static amark_node_t *test_add_paragraph(amark_node_t *parent, const char *text)
{
    amark_node_t *paragraph = test_tree_node(AMARK_NODE_PARAGRAPH);

    NAOS_REQUIRE_NOT_NULL(test_tree_add(parent, paragraph));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_literal(AMARK_NODE_TEXT, text)));

    return paragraph;
}

/* 2 つの段落（"alpha" と "beta"）を持つ文書を作る */
static amark_node_t *test_make_document(void)
{
    amark_node_t *doc = test_tree_node(AMARK_NODE_DOCUMENT);

    NAOS_REQUIRE_NOT_NULL(doc);
    test_add_paragraph(doc, "alpha");
    test_add_paragraph(doc, "beta");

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
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_render(root, NULL, &out));
    test_check_out(&out, expected);
    amark_buffer_deinit(&out);
}

/* レンダラで root を空のバッファへ描画し、expected と一致することを確かめる */
static void test_check_renderer(const amark_markdown_renderer_t *renderer, const amark_node_t *root,
                                const char *expected)
{
    amark_buffer_t out;

    amark_buffer_init(&out);
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_renderer_render(renderer, root, &out));
    test_check_out(&out, expected);
    amark_buffer_deinit(&out);
}

/* レジストリに拡張種別を追加してハンドルを返す */
static const amark_node_kind_t *test_add_kind(amark_node_registry_t *registry, const char *name,
                                              amark_node_category_t category, amark_node_content_t content)
{
    amark_node_kind_desc_t desc;
    const amark_node_kind_t *kind = NULL;

    memset(&desc, 0, sizeof(desc));
    desc.name = amark_slice_from_cstr(name);
    desc.category = category;
    desc.content = content;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_add(registry, &desc, &kind));
    NAOS_REQUIRE_NOT_NULL(kind);

    return kind;
}

/* kind の新しいノードを parent の末尾に加えて返す */
static amark_node_t *test_add_kind_node(amark_node_t *parent, const amark_node_kind_t *kind)
{
    amark_node_t *node = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create_with_kind(kind, &node));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(parent, node));

    return node;
}

/* フックの呼び出しの記録 */
typedef struct test_hook_log
{
    size_t enters;
    size_t exits;
    const amark_node_t *last_node;
    void *last_user_data;
    amark_error_t result;
} test_hook_log_t;

/* 呼び出しを記録して result を返すフック（何も出力しない） */
static amark_error_t test_log_hook(amark_markdown_context_t *ctx, const amark_node_t *node,
                                   amark_node_iter_event_t event, void *user_data)
{
    test_hook_log_t *log = (test_hook_log_t *)user_data;

    NAOS_CHECK_NOT_NULL(ctx);
    if (event == AMARK_NODE_ITER_ENTER)
    {
        ++log->enters;
    }
    else
    {
        ++log->exits;
    }

    log->last_node = node;
    log->last_user_data = user_data;
    return log->result;
}

/* 別の記録を使う置き換え用のフック（同じ動作） */
static amark_error_t test_other_hook(amark_markdown_context_t *ctx, const amark_node_t *node,
                                     amark_node_iter_event_t event, void *user_data)
{
    return test_log_hook(ctx, node, event, user_data);
}

/* 設定の初期化は 7.1 の既定値にする。NULL は何もしない */
NAOS_TEST(options_init_sets_defaults)
{
    amark_markdown_options_t opts;

    memset(&opts, 0x5A, sizeof(opts));
    amark_markdown_options_init(&opts);
    NAOS_CHECK_UINT_EQ(0, opts.wrap_width);
    NAOS_CHECK_INT_EQ('-', opts.bullet_char);
    NAOS_CHECK_INT_EQ('.', opts.ordered_delimiter);
    NAOS_CHECK_INT_EQ('*', opts.emphasis_char);
    NAOS_CHECK_INT_EQ('*', opts.strong_char);
    NAOS_CHECK_INT_EQ('`', opts.fence_char);
    NAOS_CHECK_INT_EQ('-', opts.thematic_break_char);
    NAOS_CHECK_INT_EQ(AMARK_MARKDOWN_HEADING_ATX, opts.heading_style);
    NAOS_CHECK_INT_EQ(AMARK_MARKDOWN_LINE_BREAK_BACKSLASH, opts.line_break);
    NAOS_CHECK_TRUE(opts.use_autolinks);

    amark_markdown_options_init(NULL);
}

/* 根または出力先が NULL なら何も出力せず不正な引数のエラーを返す（1.5）。生成と登録の NULL も拒否する */
NAOS_TEST(render_rejects_null_arguments)
{
    amark_node_t *doc = test_make_document();
    amark_markdown_renderer_t *renderer = NULL;
    amark_buffer_t out;

    amark_buffer_init(&out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&out, "keep"));

    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_markdown_render(NULL, NULL, &out));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_markdown_render(doc, NULL, NULL));
    test_check_out(&out, "keep");

    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_markdown_renderer_create(NULL, NULL));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_create(NULL, &renderer));
    NAOS_REQUIRE_NOT_NULL(renderer);

    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_markdown_renderer_render(NULL, doc, &out));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_markdown_renderer_render(renderer, NULL, &out));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_markdown_renderer_render(renderer, doc, NULL));
    test_check_out(&out, "keep");

    amark_markdown_renderer_destroy(renderer);
    amark_markdown_renderer_destroy(NULL);
    amark_buffer_deinit(&out);
    amark_node_destroy(doc);
}

/* 設定の各記法に未定義の値があれば、何も出力せず不正な引数のエラーを返し *renderer を変えない（7.3） */
NAOS_TEST(undefined_option_values_are_rejected)
{
    amark_node_t *doc = test_make_document();
    amark_markdown_renderer_t *renderer = (amark_markdown_renderer_t *)&renderer;
    amark_markdown_renderer_t *const sentinel = renderer;
    amark_markdown_options_t opts;
    amark_buffer_t out;
    size_t i;

    amark_buffer_init(&out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&out, "keep"));

    for (i = 0; i < 10; ++i)
    {
        amark_markdown_options_init(&opts);
        switch (i)
        {
        case 0:
            opts.bullet_char = '#';
            break;
        case 1:
            opts.ordered_delimiter = ':';
            break;
        case 2:
            opts.emphasis_char = '-';
            break;
        case 3:
            opts.strong_char = '+';
            break;
        case 4:
            opts.fence_char = '"';
            break;
        case 5:
            opts.thematic_break_char = '=';
            break;
        case 6:
            opts.heading_style = (amark_markdown_heading_style_t)99;
            break;
        case 7:
            opts.line_break = (amark_markdown_line_break_t)99;
            break;
        case 8:
            opts.bullet_char = '\0';
            break;
        default:
            opts.fence_char = '\'';
            break;
        }

        NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_markdown_render(doc, &opts, &out));
        test_check_out(&out, "keep");
        NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_markdown_renderer_create(&opts, &renderer));
        NAOS_CHECK_PTR_EQ(sentinel, renderer);
    }

    amark_buffer_deinit(&out);
    amark_node_destroy(doc);
}

/* 定義済みの値はすべて受け入れ、wrap_width は任意の値でよい（7.2、7.3） */
NAOS_TEST(defined_option_values_are_accepted)
{
    static const char bullets[] = {'-', '*', '+'};
    static const char delimiters[] = {'.', ')'};
    static const char emphasis[] = {'*', '_'};
    static const char fences[] = {'`', '~'};
    static const char breaks[] = {'-', '*', '_'};
    amark_node_t *doc = test_make_document();
    amark_markdown_renderer_t *renderer = NULL;
    amark_markdown_options_t opts;
    amark_buffer_t out;
    size_t i;

    amark_buffer_init(&out);

    for (i = 0; i < 3; ++i)
    {
        amark_markdown_options_init(&opts);
        opts.bullet_char = bullets[i];
        opts.thematic_break_char = breaks[i];
        opts.ordered_delimiter = delimiters[i % 2];
        opts.emphasis_char = emphasis[i % 2];
        opts.strong_char = emphasis[(i + 1) % 2];
        opts.fence_char = fences[i % 2];
        opts.heading_style = (i % 2) ? AMARK_MARKDOWN_HEADING_SETEXT : AMARK_MARKDOWN_HEADING_ATX;
        opts.line_break = (i % 2) ? AMARK_MARKDOWN_LINE_BREAK_SPACES : AMARK_MARKDOWN_LINE_BREAK_BACKSLASH;
        opts.use_autolinks = (i % 2) == 0;
        opts.wrap_width = (i == 2) ? (size_t)-1 : (size_t)i;

        amark_buffer_clear(&out);
        NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_render(doc, &opts, &out));
        test_check_out(&out, "alpha\n\nbeta\n");

        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_create(&opts, &renderer));
        NAOS_REQUIRE_NOT_NULL(renderer);
        test_check_renderer(renderer, doc, "alpha\n\nbeta\n");
        amark_markdown_renderer_destroy(renderer);
        renderer = NULL;
    }

    amark_buffer_deinit(&out);
    amark_node_destroy(doc);
}

/*
 * document は自身の記法を出さず、2 つの段落の間に空行を 1 つ置き、最後の行を改行 1 つで終える（2.1、2.2、
 * 1.7）。空の document は何も出力しない
 */
NAOS_TEST(render_document_paragraphs_and_text)
{
    amark_node_t *doc = test_make_document();
    amark_node_t *empty = test_tree_node(AMARK_NODE_DOCUMENT);

    test_check_render(doc, "alpha\n\nbeta\n");

    NAOS_REQUIRE_NOT_NULL(empty);
    test_check_render(empty, "");

    /* 3 つ目の段落でも空行は 1 つずつ */
    test_add_paragraph(doc, "gamma");
    test_check_render(doc, "alpha\n\nbeta\n\ngamma\n");

    amark_node_destroy(empty);
    amark_node_destroy(doc);
}

/*
 * 出力先の既存の内容の後ろに追記し、既存の内容は変えない。既存の内容が改行で終わらなくても先頭に改行を
 * 足さず、既存の内容で出力を変えない（1.1、1.9）
 */
NAOS_TEST(render_appends_after_existing_content)
{
    amark_node_t *doc = test_make_document();
    amark_markdown_renderer_t *renderer = NULL;
    amark_buffer_t out;

    amark_buffer_init(&out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&out, "prefix"));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_render(doc, NULL, &out));
    test_check_out(&out, "prefixalpha\n\nbeta\n");

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_create(NULL, &renderer));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_renderer_render(renderer, doc, &out));
    test_check_out(&out, "prefixalpha\n\nbeta\nalpha\n\nbeta\n");

    amark_buffer_clear(&out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&out, "line\n\n"));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_renderer_render(renderer, doc, &out));
    test_check_out(&out, "line\n\nalpha\n\nbeta\n");

    amark_markdown_renderer_destroy(renderer);
    amark_buffer_deinit(&out);
    amark_node_destroy(doc);
}

/*
 * ブロックの起点は最後の行を改行 1 つで終え、インラインの起点は末尾に改行を付けない（1.7、1.8）。起点より
 * 前の兄弟との区切りは出さない
 */
NAOS_TEST(render_root_block_and_inline_endings)
{
    amark_node_t *doc = test_make_document();
    amark_node_t *second = amark_node_get_last_child(doc);
    amark_node_t *text = amark_node_get_first_child(second);
    amark_node_t *empty = test_tree_node(AMARK_NODE_PARAGRAPH);
    amark_buffer_t out;

    test_check_render(second, "beta\n");
    test_check_render(text, "beta");

    /* 既存内容の後ろでも、部分木の先頭に改行を足さない */
    amark_buffer_init(&out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&out, "x"));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_render(second, NULL, &out));
    test_check_out(&out, "xbeta\n");
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_render(text, NULL, &out));
    test_check_out(&out, "xbeta\nbeta");

    /* 何も書かないブロックの起点は改行も出さない */
    NAOS_REQUIRE_NOT_NULL(empty);
    test_check_render(empty, "");

    amark_buffer_deinit(&out);
    amark_node_destroy(empty);
    amark_node_destroy(doc);
}

/* API だけで組み立てた木を出力し、同じ木と設定では毎回同一のバイト列になる（1.3、1.6） */
NAOS_TEST(render_is_deterministic)
{
    amark_node_t *doc = test_make_document();
    amark_markdown_renderer_t *renderer = NULL;
    amark_buffer_t first;
    amark_buffer_t second;
    amark_buffer_t third;

    amark_buffer_init(&first);
    amark_buffer_init(&second);
    amark_buffer_init(&third);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_create(NULL, &renderer));

    NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_render(doc, NULL, &first));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_render(doc, NULL, &second));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_renderer_render(renderer, doc, &third));
    NAOS_CHECK_MEM_EQ(first.data, first.len, second.data, second.len);
    NAOS_CHECK_MEM_EQ(first.data, first.len, third.data, third.len);
    test_check_out(&first, "alpha\n\nbeta\n");

    amark_markdown_renderer_destroy(renderer);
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
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_render(doc, NULL, &out));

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
    NAOS_CHECK_MEM_EQ("alpha", (size_t)5, literal.data, literal.len);
    literal = amark_node_get_literal(amark_node_get_first_child(last));
    NAOS_CHECK_MEM_EQ("beta", (size_t)4, literal.data, literal.len);

    amark_buffer_deinit(&out);
    amark_node_destroy(doc);
}

/*
 * フックのない拡張種別は自身の記法を出さず子を通常どおり出力する。ブロックは前後のブロックとの区切りを
 * 他のブロックと同じに保ち、インラインは何も足さない（11.8）
 */
NAOS_TEST(render_extension_kinds_are_transparent)
{
    amark_node_registry_t *registry = NULL;
    const amark_node_kind_t *box;
    const amark_node_kind_t *span;
    amark_node_t *doc = test_tree_node(AMARK_NODE_DOCUMENT);
    amark_node_t *ext;
    amark_node_t *paragraph;
    amark_node_t *inline_ext;

    NAOS_REQUIRE_NOT_NULL(doc);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_create(&registry));
    box = test_add_kind(registry, "box", AMARK_NODE_CATEGORY_BLOCK, AMARK_NODE_CONTENT_BLOCKS);
    span = test_add_kind(registry, "span", AMARK_NODE_CATEGORY_INLINE, AMARK_NODE_CONTENT_INLINES);

    test_add_paragraph(doc, "before");
    ext = test_add_kind_node(doc, box);
    test_add_paragraph(ext, "in1");
    test_add_paragraph(ext, "in2");
    paragraph = test_add_paragraph(doc, "a");
    inline_ext = test_add_kind_node(paragraph, span);
    NAOS_REQUIRE_NOT_NULL(test_tree_add(inline_ext, test_tree_literal(AMARK_NODE_TEXT, "b")));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_literal(AMARK_NODE_TEXT, "c")));

    test_check_render(doc, "before\n\nin1\n\nin2\n\nabc\n");
    test_check_render(ext, "in1\n\nin2\n");
    test_check_render(inline_ext, "b");

    amark_node_destroy(doc);
    amark_node_registry_destroy(registry);
}

/* フックの登録は renderer と kind の NULL を拒否し、登録内容を変えない（10.7） */
NAOS_TEST(set_hook_rejects_null_arguments)
{
    amark_node_t *doc = test_make_document();
    amark_markdown_renderer_t *renderer = NULL;
    const amark_node_kind_t *paragraph = amark_node_kind_get_standard(AMARK_NODE_PARAGRAPH);
    test_hook_log_t log;

    memset(&log, 0, sizeof(log));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_create(NULL, &renderer));

    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_markdown_renderer_set_hook(NULL, paragraph, test_log_hook, &log));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_markdown_renderer_set_hook(renderer, NULL, test_log_hook, &log));

    /* 登録されていないので組み込みの出力のまま */
    test_check_renderer(renderer, doc, "alpha\n\nbeta\n");
    NAOS_CHECK_UINT_EQ(0, log.enters);

    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
}

/*
 * 標準種別に登録したフックは組み込みの出力の代わりに ENTER / EXIT の 2 回、葉は ENTER の 1 回呼ばれ、
 * 利用者データがそのまま渡る。再登録は置き換え、NULL で解除すると組み込みに戻る（10.1〜10.6、10.9）
 */
NAOS_TEST(set_hook_registers_replaces_and_removes)
{
    amark_node_t *doc = test_make_document();
    amark_node_t *first = amark_node_get_first_child(doc);
    amark_markdown_renderer_t *renderer = NULL;
    const amark_node_kind_t *paragraph = amark_node_kind_get_standard(AMARK_NODE_PARAGRAPH);
    const amark_node_kind_t *text = amark_node_kind_get_standard(AMARK_NODE_TEXT);
    test_hook_log_t log;
    test_hook_log_t other;

    memset(&log, 0, sizeof(log));
    memset(&other, 0, sizeof(other));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_create(NULL, &renderer));

    /* 段落のフックは何も書かないので、子の text だけが出る（区切りもフックの責任） */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, paragraph, test_log_hook, &log));
    test_check_renderer(renderer, doc, "alphabeta\n");
    NAOS_CHECK_UINT_EQ(2, log.enters);
    NAOS_CHECK_UINT_EQ(2, log.exits);
    NAOS_CHECK_PTR_EQ(&log, log.last_user_data);

    /* 同じレンダラは別々の描画で再利用でき、登録は残る */
    test_check_renderer(renderer, doc, "alphabeta\n");
    NAOS_CHECK_UINT_EQ(4, log.enters);

    /* 葉の text は ENTER の 1 回だけ */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, text, test_log_hook, &other));
    test_check_renderer(renderer, first, "");
    NAOS_CHECK_UINT_EQ(1, other.enters);
    NAOS_CHECK_UINT_EQ(0, other.exits);
    NAOS_CHECK_PTR_EQ(amark_node_get_first_child(first), other.last_node);

    /* 置き換え: 段落のフックを別の関数と利用者データにする */
    memset(&log, 0, sizeof(log));
    memset(&other, 0, sizeof(other));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, paragraph, test_other_hook, &other));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, text, NULL, NULL));
    test_check_renderer(renderer, doc, "alphabeta\n");
    NAOS_CHECK_UINT_EQ(0, log.enters);
    NAOS_CHECK_UINT_EQ(2, other.enters);
    NAOS_CHECK_UINT_EQ(2, other.exits);

    /* 解除で組み込みの出力に戻る。未登録の解除は何もしない */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, paragraph, NULL, NULL));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, paragraph, NULL, NULL));
    test_check_renderer(renderer, doc, "alpha\n\nbeta\n");
    NAOS_CHECK_UINT_EQ(2, other.enters);

    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
}

/* 拡張種別に登録したフックは種別ハンドルで結び付き、パーサなしで呼ばれる（10.1、10.3、10.8） */
NAOS_TEST(set_hook_on_extension_kind)
{
    amark_node_registry_t *registry = NULL;
    const amark_node_kind_t *box;
    amark_node_t *doc = test_tree_node(AMARK_NODE_DOCUMENT);
    amark_node_t *ext;
    amark_markdown_renderer_t *renderer = NULL;
    test_hook_log_t log;

    NAOS_REQUIRE_NOT_NULL(doc);
    memset(&log, 0, sizeof(log));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_create(&registry));
    box = test_add_kind(registry, "box", AMARK_NODE_CATEGORY_BLOCK, AMARK_NODE_CONTENT_BLOCKS);
    ext = test_add_kind_node(doc, box);
    test_add_paragraph(ext, "in");

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_create(NULL, &renderer));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, box, test_log_hook, &log));
    test_check_renderer(renderer, doc, "in\n");
    NAOS_CHECK_UINT_EQ(1, log.enters);
    NAOS_CHECK_UINT_EQ(1, log.exits);
    NAOS_CHECK_PTR_EQ(ext, log.last_node);

    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
    amark_node_registry_destroy(registry);
}

/* フックがエラーを返すと直ちに中止し、出力先を呼び出し前の内容に戻してそのエラーを返す（11.9、12.3） */
NAOS_TEST(hook_error_aborts_and_rolls_back)
{
    amark_node_t *doc = test_make_document();
    amark_markdown_renderer_t *renderer = NULL;
    const amark_node_kind_t *text = amark_node_kind_get_standard(AMARK_NODE_TEXT);
    test_hook_log_t log;
    amark_buffer_t out;

    memset(&log, 0, sizeof(log));
    log.result = TEST_HOOK_ERROR;
    amark_buffer_init(&out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&out, "keep"));

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_create(NULL, &renderer));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, text, test_log_hook, &log));

    /* 最初の text で失敗する */
    NAOS_CHECK_INT_EQ(TEST_HOOK_ERROR, amark_markdown_renderer_render(renderer, doc, &out));
    NAOS_CHECK_UINT_EQ(1, log.enters);
    test_check_out(&out, "keep");

    amark_markdown_renderer_destroy(renderer);
    amark_buffer_deinit(&out);
    amark_node_destroy(doc);
}

/* 段落の EXIT でのエラー: 最初の段落を出力した後でも出力先は呼び出し前に戻る（12.3） */
static amark_error_t test_fail_second_exit(amark_markdown_context_t *ctx, const amark_node_t *node,
                                           amark_node_iter_event_t event, void *user_data)
{
    test_hook_log_t *log = (test_hook_log_t *)user_data;

    (void)ctx;
    (void)node;
    if (event == AMARK_NODE_ITER_EXIT)
    {
        ++log->exits;
        if (log->exits == 2)
        {
            return TEST_HOOK_ERROR;
        }
    }

    return AMARK_OK;
}

NAOS_TEST(hook_error_after_output_rolls_back)
{
    amark_node_t *doc = test_make_document();
    amark_markdown_renderer_t *renderer = NULL;
    const amark_node_kind_t *paragraph = amark_node_kind_get_standard(AMARK_NODE_PARAGRAPH);
    test_hook_log_t log;
    amark_buffer_t out;

    memset(&log, 0, sizeof(log));
    amark_buffer_init(&out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&out, "keep"));

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_create(NULL, &renderer));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, paragraph, test_fail_second_exit, &log));
    NAOS_CHECK_INT_EQ(TEST_HOOK_ERROR, amark_markdown_renderer_render(renderer, doc, &out));
    NAOS_CHECK_UINT_EQ(2, log.exits);
    test_check_out(&out, "keep");

    amark_markdown_renderer_destroy(renderer);
    amark_buffer_deinit(&out);
    amark_node_destroy(doc);
}

/*
 * レンダラの生成で確保に失敗すれば AMARK_ERROR_NO_MEMORY を返し *renderer を変更しない。フックを登録した
 * レンダラの破棄で生存ブロック数が 0 に戻る（12.2、12.4、12.5）
 */
NAOS_TEST(renderer_lifecycle_releases_memory)
{
    amark_markdown_renderer_t *renderer = (amark_markdown_renderer_t *)&renderer;
    amark_markdown_renderer_t *const sentinel = renderer;
    test_hook_log_t log;

    memset(&log, 0, sizeof(log));
    test_allocator_install();

    test_allocator_fail_after(0);
    NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, amark_markdown_renderer_create(NULL, &renderer));
    NAOS_CHECK_PTR_EQ(sentinel, renderer);
    NAOS_CHECK_UINT_EQ(0, test_allocator_stats().live);
    test_allocator_never_fail();

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_create(NULL, &renderer));
    NAOS_REQUIRE_NOT_NULL(renderer);
    NAOS_CHECK_TRUE(test_allocator_stats().live > 0);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(
                                      renderer, amark_node_kind_get_standard(AMARK_NODE_TEXT), test_log_hook, &log));
    NAOS_REQUIRE_INT_EQ(AMARK_OK,
                        amark_markdown_renderer_set_hook(renderer, amark_node_kind_get_standard(AMARK_NODE_PARAGRAPH),
                                                         test_log_hook, &log));
    amark_markdown_renderer_destroy(renderer);
    NAOS_CHECK_UINT_EQ(0, test_allocator_stats().live);

    test_allocator_uninstall();
}

/*
 * 描画中の確保（出力先の伸長、フレーム）の n 回目の失敗を成功するまで順に注入する。各回で確保失敗のエラー
 * かつ出力先が呼び出し前のまま、または成功で期待どおりの出力であり、描画の後に作業領域が残らない（12.3、
 * 12.6）
 */
NAOS_TEST(render_failure_injection_rolls_back)
{
    amark_node_t *doc = test_tree_node(AMARK_NODE_DOCUMENT);
    amark_buffer_t out;
    amark_buffer_t expected;
    amark_error_t err;
    size_t live_before;
    size_t n;
    size_t i;

    NAOS_REQUIRE_NOT_NULL(doc);

    /* 出力先の伸長が複数回起こるよう段落を多数並べる（フレームの伸長は次のテストで確かめる） */
    for (i = 0; i < 40; ++i)
    {
        test_add_paragraph(doc, "paragraph text");
    }

    amark_buffer_init(&expected);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_render(doc, NULL, &expected));

    test_allocator_install();
    for (n = 0;; ++n)
    {
        NAOS_REQUIRE_TRUE(n < TEST_MAX_INJECTIONS);
        amark_buffer_init(&out);
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&out, "keep"));
        live_before = test_allocator_stats().live;

        test_allocator_fail_after(n);
        err = amark_markdown_render(doc, NULL, &out);
        test_allocator_never_fail();

        NAOS_CHECK_UINT_EQ(live_before, test_allocator_stats().live);
        if (err == AMARK_OK)
        {
            NAOS_CHECK_UINT_EQ(4 + expected.len, out.len);
            NAOS_CHECK_MEM_EQ("keep", (size_t)4, out.data, (size_t)4);
            NAOS_CHECK_MEM_EQ(expected.data, expected.len, out.data + 4, out.len - 4);
            amark_buffer_deinit(&out);
            break;
        }

        NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, err);
        test_check_out(&out, "keep");
        amark_buffer_deinit(&out);
    }

    NAOS_CHECK_TRUE(n > 0);
    test_allocator_uninstall();

    amark_buffer_deinit(&expected);
    amark_node_destroy(doc);
}

/* 深い入れ子（拡張ブロック 1000 段）でフレームの配列が伸長し、描画後に作業領域が残らない（12.6） */
NAOS_TEST(render_nested_frames_release_memory)
{
    amark_node_registry_t *registry = NULL;
    const amark_node_kind_t *box;
    amark_node_t *doc = test_tree_node(AMARK_NODE_DOCUMENT);
    amark_node_t *parent;
    amark_buffer_t out;
    amark_error_t err;
    size_t live_before;
    size_t n;
    size_t i;

    NAOS_REQUIRE_NOT_NULL(doc);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_create(&registry));
    box = test_add_kind(registry, "box", AMARK_NODE_CATEGORY_BLOCK, AMARK_NODE_CONTENT_BLOCKS);

    parent = doc;
    for (i = 0; i < 1000; ++i)
    {
        parent = test_add_kind_node(parent, box);
    }

    test_add_paragraph(parent, "deep");
    test_check_render(doc, "deep\n");

    test_allocator_install();
    for (n = 0;; ++n)
    {
        NAOS_REQUIRE_TRUE(n < TEST_MAX_INJECTIONS);
        amark_buffer_init(&out);
        live_before = test_allocator_stats().live;

        test_allocator_fail_after(n);
        err = amark_markdown_render(doc, NULL, &out);
        test_allocator_never_fail();

        NAOS_CHECK_UINT_EQ(live_before + ((out.data != NULL) ? 1u : 0u), test_allocator_stats().live);
        amark_buffer_deinit(&out);
        if (err == AMARK_OK)
        {
            break;
        }

        NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, err);
    }

    NAOS_CHECK_TRUE(n > 1);
    test_allocator_uninstall();

    amark_node_destroy(doc);
    amark_node_registry_destroy(registry);
}

/* ---- 資源と堅牢性（12.3〜12.6、13.1、13.2） ---- */

/* 失敗注入の文書の block quote の段数（フレームの配列とプレフィックスの段の配列を複数回伸長させる） */
#define TEST_INJECT_QUOTE_DEPTH 20u

/* 失敗注入の文書の長い text の語数（出力先の伸長と折り返しを複数回起こす） */
#define TEST_INJECT_WORDS 60u

/* 失敗注入の描画の折り返し幅（block quote と項目のプレフィックスの 42 桁より広くする） */
#define TEST_INJECT_WRAP_WIDTH 60u

/* フックを登録する種別の数（フック表の伸長を複数回起こす） */
#define TEST_MARKER_HOOKS 9u

/* 深い木の段数（13.1） */
#define TEST_DEEP_DEPTH 100000u

/* 深い木の失敗の注入の回数（出力が深さの 2 乗に比例する木で、描画を途中で止める） */
#define TEST_DEEP_INJECTIONS 40u

/* 線形性の確認の基準の大きさ n（10n も確かめる） */
#define TEST_LINEAR_N 10000u
#define TEST_LINEAR_FLAT_PARAGRAPHS 5000u

/* 折り返しの線形性の確認の幅（"word" 4 つと空白 3 つの 19 桁の行になる） */
#define TEST_LINEAR_WRAP_WIDTH 20u

/*
 * 描画中に倍々に伸長しうる領域の数: 出力先、フレームの配列、プレフィックスの連結、プレフィックスの段の配列、
 * 折り返しの一時領域、強調の事前計画の配列と、その計画と模擬のトークンの配列（6.7）。確保済みの出力先では
 * 出力先を除く 6 つ
 */
#define TEST_GROWABLE_AREAS 7u

/* 失敗注入でフックを登録する種別と、各フックが ENTER で書く目印 */
static const amark_node_type_t test_marker_types[TEST_MARKER_HOOKS] = {
    AMARK_NODE_PARAGRAPH, AMARK_NODE_TEXT, AMARK_NODE_EMPHASIS, AMARK_NODE_STRONG,      AMARK_NODE_CODE,
    AMARK_NODE_LINK,      AMARK_NODE_ITEM, AMARK_NODE_HEADING,  AMARK_NODE_BLOCK_QUOTE,
};
static const char *const test_marker_names[TEST_MARKER_HOOKS] = {"[P]", "[T]", "[E]", "[S]", "[C]",
                                                                 "[L]", "[I]", "[H]", "[Q]"};

/* 組み込みの出力へ委譲し、ENTER では続けて user_data の目印を書くフック */
static amark_error_t test_marker_hook(amark_markdown_context_t *ctx, const amark_node_t *node,
                                      amark_node_iter_event_t event, void *user_data)
{
    amark_error_t err;

    (void)node;
    err = amark_markdown_context_render_default(ctx);
    if ((err == AMARK_OK) && (event == AMARK_NODE_ITER_ENTER))
    {
        err = amark_markdown_context_write(ctx, amark_slice_from_cstr((const char *)user_data));
    }

    return err;
}

/* 訪問関数の呼び出しを ENTER と EXIT に分けて数える */
typedef struct test_visit_counter
{
    size_t enters;
    size_t exits;
} test_visit_counter_t;

/* user_data の計数器で訪問を数え、組み込みの出力へ委譲するフック */
static amark_error_t test_count_hook(amark_markdown_context_t *ctx, const amark_node_t *node,
                                     amark_node_iter_event_t event, void *user_data)
{
    test_visit_counter_t *counter = (test_visit_counter_t *)user_data;

    (void)node;
    if (event == AMARK_NODE_ITER_ENTER)
    {
        ++counter->enters;
    }
    else
    {
        ++counter->exits;
    }

    return amark_markdown_context_render_default(ctx);
}

/* buf の改行の数 */
static size_t test_count_lines(const amark_buffer_t *buf)
{
    size_t lines = 0;
    size_t i;

    for (i = 0; i < buf->len; ++i)
    {
        if (buf->data[i] == '\n')
        {
            ++lines;
        }
    }

    return lines;
}

/* 失敗注入の描画の設定（折り返しあり） */
static amark_markdown_options_t test_inject_options(void)
{
    amark_markdown_options_t opts;

    amark_markdown_options_init(&opts);
    opts.wrap_width = TEST_INJECT_WRAP_WIDTH;

    return opts;
}

/*
 * 見出しと、block quote 20 段の中のリストの項目に段落（折り返す長い text、emphasis、strong、code、link、
 * soft break）を置いた文書を作る。描画は出力先・フレームの配列・プレフィックスの連結と段の配列・折り返しの
 * 一時領域の伸長を起こす
 */
static amark_node_t *test_make_rich_document(void)
{
    static char long_text[(TEST_INJECT_WORDS * 4u) + 1u];
    amark_node_t *doc = test_tree_node(AMARK_NODE_DOCUMENT);
    amark_node_t *heading = test_tree_node(AMARK_NODE_HEADING);
    amark_node_t *quote;
    amark_node_t *list = test_tree_node(AMARK_NODE_LIST);
    amark_node_t *item = test_tree_node(AMARK_NODE_ITEM);
    amark_node_t *paragraph = test_tree_node(AMARK_NODE_PARAGRAPH);
    amark_node_t *emphasis = test_tree_node(AMARK_NODE_EMPHASIS);
    amark_node_t *strong = test_tree_node(AMARK_NODE_STRONG);
    amark_node_t *link = test_tree_link(AMARK_NODE_LINK, "/u v", "t");
    size_t i;

    for (i = 0; i < TEST_INJECT_WORDS; ++i)
    {
        memcpy(long_text + (i * 4u), "abc ", 4u);
    }

    long_text[(TEST_INJECT_WORDS * 4u) - 1u] = '\0';

    NAOS_REQUIRE_NOT_NULL(doc);
    NAOS_REQUIRE_NOT_NULL(test_tree_add(doc, heading));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(heading, test_tree_literal(AMARK_NODE_TEXT, "h")));
    quote = doc;
    for (i = 0; i < TEST_INJECT_QUOTE_DEPTH; ++i)
    {
        amark_node_t *child = test_tree_node(AMARK_NODE_BLOCK_QUOTE);

        NAOS_REQUIRE_NOT_NULL(test_tree_add(quote, child));
        quote = child;
    }

    NAOS_REQUIRE_NOT_NULL(test_tree_add(quote, list));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(list, item));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(item, paragraph));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_literal(AMARK_NODE_TEXT, long_text)));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, emphasis));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(emphasis, test_tree_literal(AMARK_NODE_TEXT, "e")));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, strong));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(strong, test_tree_literal(AMARK_NODE_TEXT, "s")));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_literal(AMARK_NODE_CODE, "c")));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, link));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(link, test_tree_literal(AMARK_NODE_TEXT, "l")));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_node(AMARK_NODE_SOFT_BREAK)));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_literal(AMARK_NODE_TEXT, "tail words")));

    return doc;
}

/* renderer に先頭から count 個の目印のフックを登録する */
static amark_error_t test_register_markers(amark_markdown_renderer_t *renderer, size_t count)
{
    amark_error_t err = AMARK_OK;
    size_t i;

    for (i = 0; (err == AMARK_OK) && (i < count); ++i)
    {
        err = amark_markdown_renderer_set_hook(renderer, amark_node_kind_get_standard(test_marker_types[i]),
                                               test_marker_hook, (void *)test_marker_names[i]);
    }

    return err;
}

/*
 * 豊富な文書の、目印のフックを全種別に登録したレンダラの出力（hooked）と単発の描画の出力（plain）を、
 * 確保の失敗注入なしに作る
 */
static void test_make_rich_expected(amark_buffer_t *hooked, amark_buffer_t *plain)
{
    amark_markdown_options_t opts = test_inject_options();
    amark_markdown_renderer_t *renderer = NULL;
    amark_node_t *doc = test_make_rich_document();

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_create(&opts, &renderer));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, test_register_markers(renderer, TEST_MARKER_HOOKS));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_render(renderer, doc, hooked));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_render(doc, &opts, plain));

    /* 目印が出力に現れ、段落が折り返される（折り返しなしなら見出し・空行・段落 2 行の 4 行） */
    NAOS_CHECK_TRUE(plain->len < hooked->len);
    NAOS_CHECK_UINT_GE(test_count_lines(plain), 8u);

    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
}

/*
 * renderer の登録内容が「先頭から registered 個の目印のフック」と同じであることを、同じ登録をした参照の
 * レンダラとの出力の一致で確かめる。確保の失敗注入を解除してから描画する
 */
static void test_check_registered(const amark_markdown_renderer_t *renderer, const amark_node_t *doc, size_t registered)
{
    amark_markdown_options_t opts = test_inject_options();
    amark_markdown_renderer_t *reference = NULL;
    amark_buffer_t actual;
    amark_buffer_t expected;

    test_allocator_never_fail();
    amark_buffer_init(&actual);
    amark_buffer_init(&expected);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_create(&opts, &reference));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, test_register_markers(reference, registered));

    NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_renderer_render(renderer, doc, &actual));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_renderer_render(reference, doc, &expected));
    NAOS_CHECK_MEM_EQ(expected.data, expected.len, actual.data, actual.len);

    amark_markdown_renderer_destroy(reference);
    amark_buffer_deinit(&expected);
    amark_buffer_deinit(&actual);
}

/*
 * レンダラの生成、フックの登録、出力先・フレーム・プレフィックス・折り返しの一時領域が伸長する描画
 * （レンダラと単発）の一連を、成功する確保の回数 k を 0 から 1 ずつ増やして失敗させる網羅パターンで行う。
 * 各回の失敗で AMARK_ERROR_NO_MEMORY を返し、出力引数（*renderer）・登録内容・出力先の内容が呼び出し前の
 * ままで、後片付け後に生存ブロック数が 0 に戻る。すべて成功した回の出力は期待どおりになる（12.3〜12.6）
 */
NAOS_TEST(render_failure_injection_is_exhaustive)
{
    amark_markdown_options_t opts = test_inject_options();
    amark_buffer_t hooked;
    amark_buffer_t plain;
    size_t create_failures = 0;
    size_t hook_failures = 0;
    size_t render_failures = 0;
    size_t oneshot_failures = 0;
    bool done = false;
    size_t k;

    /* 期待値は計測付きアロケータへ差し替える前に作り、差し替えを戻してから解放する */
    amark_buffer_init(&hooked);
    amark_buffer_init(&plain);
    test_make_rich_expected(&hooked, &plain);

    test_allocator_install();
    for (k = 0; !done; ++k)
    {
        amark_markdown_renderer_t *renderer = (amark_markdown_renderer_t *)&renderer;
        amark_markdown_renderer_t *const sentinel = renderer;
        amark_node_t *doc;
        amark_buffer_t out;
        amark_error_t err;

        NAOS_REQUIRE_TRUE(k < TEST_MAX_INJECTIONS);
        doc = test_make_rich_document();
        amark_buffer_init(&out);
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&out, "keep"));

        test_allocator_fail_after(k);
        err = amark_markdown_renderer_create(&opts, &renderer);
        if (err != AMARK_OK)
        {
            NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, err);
            NAOS_CHECK_PTR_EQ(sentinel, renderer);
            ++create_failures;
        }
        else
        {
            size_t i;

            for (i = 0; (err == AMARK_OK) && (i < TEST_MARKER_HOOKS); ++i)
            {
                err = amark_markdown_renderer_set_hook(renderer, amark_node_kind_get_standard(test_marker_types[i]),
                                                       test_marker_hook, (void *)test_marker_names[i]);
                if (err != AMARK_OK)
                {
                    NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, err);
                    test_check_registered(renderer, doc, i);
                    ++hook_failures;
                }
            }

            if (err == AMARK_OK)
            {
                err = amark_markdown_renderer_render(renderer, doc, &out);
                if (err != AMARK_OK)
                {
                    NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, err);
                    test_check_out(&out, "keep");
                    ++render_failures;
                }
            }

            if (err == AMARK_OK)
            {
                NAOS_CHECK_UINT_EQ(4u + hooked.len, out.len);
                NAOS_CHECK_MEM_EQ(hooked.data, hooked.len, out.data + 4, out.len - 4u);
                err = amark_markdown_render(doc, &opts, &out);
                if (err != AMARK_OK)
                {
                    NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, err);
                    NAOS_CHECK_UINT_EQ(4u + hooked.len, out.len);
                    NAOS_CHECK_MEM_EQ(hooked.data, hooked.len, out.data + 4, out.len - 4u);
                    ++oneshot_failures;
                }
            }

            if (err == AMARK_OK)
            {
                NAOS_CHECK_UINT_EQ(4u + hooked.len + plain.len, out.len);
                NAOS_CHECK_MEM_EQ("keep", (size_t)4, out.data, (size_t)4);
                NAOS_CHECK_MEM_EQ(plain.data, plain.len, out.data + 4 + hooked.len, plain.len);
                done = true;
            }

            amark_markdown_renderer_destroy(renderer);
        }

        test_allocator_never_fail();
        amark_buffer_deinit(&out);
        amark_node_destroy(doc);
        NAOS_CHECK_UINT_EQ(0, test_allocator_stats().live);
    }

    test_allocator_uninstall();
    amark_buffer_deinit(&plain);
    amark_buffer_deinit(&hooked);

    /* 生成・登録・2 つの描画のそれぞれで少なくとも 1 回ずつ失敗を注入した */
    NAOS_CHECK_UINT_EQ(1, create_failures);
    NAOS_CHECK_UINT_GT(hook_failures, 0);
    NAOS_CHECK_UINT_GT(render_failures, 0);
    NAOS_CHECK_UINT_GT(oneshot_failures, 0);
}

/*
 * 出力全体を収める容量を確保済みの出力先への描画は、出力先を伸長せず、作業領域（フレーム、プレフィックスの
 * 連結と段の配列、折り返しの一時領域）だけを確保する。その各確保の失敗を網羅的に注入し、各回で出力先の内容が
 * 呼び出し前のままで作業領域が残らないこと、成功した描画も作業領域を残さないことを確かめる（12.3、12.6）
 */
NAOS_TEST(render_work_area_failure_injection)
{
    amark_markdown_options_t opts = test_inject_options();
    amark_buffer_t hooked;
    amark_buffer_t plain;
    amark_node_t *doc;
    amark_buffer_t out;
    test_allocator_stats_t before;
    test_allocator_stats_t after;
    amark_error_t err;
    size_t n;

    amark_buffer_init(&hooked);
    amark_buffer_init(&plain);
    test_make_rich_expected(&hooked, &plain);

    test_allocator_install();
    doc = test_make_rich_document();
    amark_buffer_init(&out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&out, "keep"));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_reserve(&out, plain.len));

    for (n = 0;; ++n)
    {
        NAOS_REQUIRE_TRUE(n < TEST_MAX_INJECTIONS);
        before = test_allocator_stats();
        test_allocator_fail_after(n);
        err = amark_markdown_render(doc, &opts, &out);
        test_allocator_never_fail();
        after = test_allocator_stats();

        NAOS_CHECK_UINT_EQ(before.live, after.live);
        NAOS_CHECK_UINT_EQ(before.bytes_live, after.bytes_live);
        if (err == AMARK_OK)
        {
            /* 成功した描画も作業領域を確保し、すべて解放した */
            NAOS_CHECK_UINT_EQ(n, after.allocations - before.allocations);
            NAOS_CHECK_UINT_EQ(4u + plain.len, out.len);
            NAOS_CHECK_MEM_EQ(plain.data, plain.len, out.data + 4, plain.len);
            break;
        }

        NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, err);
        test_check_out(&out, "keep");
    }

    /* フレームの配列（2 回）、プレフィックスの段の配列（4 回）、プレフィックスの連結、一時領域の確保がある */
    NAOS_CHECK_UINT_GE(n, 8u);

    amark_buffer_deinit(&out);
    amark_node_destroy(doc);
    NAOS_CHECK_UINT_EQ(0, test_allocator_stats().live);
    test_allocator_uninstall();
    amark_buffer_deinit(&plain);
    amark_buffer_deinit(&hooked);
}

/* buf の末尾に text を count 回加える */
static void test_append_repeat(amark_buffer_t *buf, const char *text, size_t count)
{
    size_t i;

    for (i = 0; i < count; ++i)
    {
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(buf, text));
    }
}

/* parent の下に type のノードを depth 段の鎖として加え（親を先に付けてから子を足す）、最も深いノードを返す */
static amark_node_t *test_add_chain(amark_node_t *parent, amark_node_type_t type, size_t depth)
{
    amark_node_t *current = parent;
    size_t i;

    for (i = 0; i < depth; ++i)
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
        ++bits;
    }

    return bits;
}

/* 線形性の確認の 1 つの入力: 文書、期待する出力、フックを登録する種別、描画の設定 */
typedef struct test_linear_case
{
    amark_node_t *doc;
    amark_buffer_t expected;
    const amark_node_type_t *hooked_types;
    size_t hooked_count;
    size_t wrap_width;
} test_linear_case_t;

/* 1 回の描画の決定的な計数 */
typedef struct test_render_cost
{
    size_t visits;      /* 訪問関数（計数のフック）の呼び出し回数 */
    size_t len;         /* 出力のバイト数 */
    size_t allocations; /* 空の出力先への描画中の確保回数 */
} test_render_cost_t;

/*
 * 入力を描画して決定的な計数を返す。計数のフックを hooked_types に登録したレンダラで、空の出力先と、出力
 * 全体を収める容量を確保済みの出力先へ描画し、単発の描画（フックなし）でも描画する。どの出力も expected と
 * 一致することと、確保の上限を確かめる:
 * - 描画中に伸長しうる領域は TEST_GROWABLE_AREAS 個で、どれも容量を倍々に伸長する（出力先は amark/buffer.h の
 *   契約、フレーム・プレフィックスの段・強調の計画とトークンの配列は 2 倍、プレフィックスの連結と一時領域は
 *   foundation のバッファ）。
 *   これらの入力では各領域の最終の大きさ（要素数）は出力長 len 以下なので、各領域の確保は
 *   floor(log2(len)) + 2 回以下
 * - 空の出力先: 確保は TEST_GROWABLE_AREAS * (floor(log2(len)) + 2) 回以下。生存ブロックの増分は出力先の
 *   領域 1 つだけ（作業領域は描画の終わりに解放する）
 * - 確保済みの出力先: 出力先を除く領域だけを確保し、生存ブロックは増えない
 */
static test_render_cost_t test_measure_render(const test_linear_case_t *input)
{
    test_render_cost_t cost;
    test_visit_counter_t counter;
    amark_markdown_options_t opts;
    amark_markdown_renderer_t *renderer = NULL;
    amark_buffer_t out;
    test_allocator_stats_t before;
    test_allocator_stats_t after;
    size_t bound;
    size_t i;

    amark_markdown_options_init(&opts);
    opts.wrap_width = input->wrap_width;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_create(&opts, &renderer));
    for (i = 0; i < input->hooked_count; ++i)
    {
        NAOS_REQUIRE_INT_EQ(
            AMARK_OK, amark_markdown_renderer_set_hook(renderer, amark_node_kind_get_standard(input->hooked_types[i]),
                                                       test_count_hook, &counter));
    }

    /* 空の出力先 */
    memset(&counter, 0, sizeof(counter));
    amark_buffer_init(&out);
    before = test_allocator_stats();
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_renderer_render(renderer, input->doc, &out));
    after = test_allocator_stats();
    NAOS_CHECK_MEM_EQ(input->expected.data, input->expected.len, out.data, out.len);
    cost.visits = counter.enters + counter.exits;
    cost.len = out.len;
    cost.allocations = after.allocations - before.allocations;
    bound = test_floor_log2(cost.len) + 2u;
    NAOS_CHECK_UINT_LE(cost.allocations, TEST_GROWABLE_AREAS * bound);
    NAOS_CHECK_UINT_EQ(before.live + 1u, after.live);

    /* 確保済みの出力先 */
    memset(&counter, 0, sizeof(counter));
    amark_buffer_clear(&out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_reserve(&out, input->expected.len));
    before = test_allocator_stats();
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_renderer_render(renderer, input->doc, &out));
    after = test_allocator_stats();
    NAOS_CHECK_MEM_EQ(input->expected.data, input->expected.len, out.data, out.len);
    NAOS_CHECK_UINT_EQ(cost.visits, counter.enters + counter.exits);
    NAOS_CHECK_UINT_LE(after.allocations - before.allocations, (TEST_GROWABLE_AREAS - 1u) * bound);
    NAOS_CHECK_UINT_EQ(before.live, after.live);

    /* 単発の描画（フックなし）も同じ出力で、作業領域を残さない */
    amark_buffer_clear(&out);
    before = test_allocator_stats();
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_render(input->doc, &opts, &out));
    after = test_allocator_stats();
    NAOS_CHECK_MEM_EQ(input->expected.data, input->expected.len, out.data, out.len);
    NAOS_CHECK_UINT_LE(after.allocations - before.allocations, (TEST_GROWABLE_AREAS - 1u) * bound);
    NAOS_CHECK_UINT_EQ(before.live, after.live);

    amark_buffer_deinit(&out);
    amark_markdown_renderer_destroy(renderer);

    return cost;
}

/* 入力の大きさ size から文書と期待する出力を作る関数（期待する訪問回数と出力長は呼び出し側が閉じた式で持つ） */
typedef void (*test_linear_build_fn_t)(test_linear_case_t *input, size_t size);

/* 計数のフックを登録する種別の一覧（折り返し以外の入力に現れる全種別） */
static const amark_node_type_t test_all_types[] = {
    AMARK_NODE_DOCUMENT, AMARK_NODE_PARAGRAPH, AMARK_NODE_TEXT,     AMARK_NODE_BLOCK_QUOTE,
    AMARK_NODE_LIST,     AMARK_NODE_ITEM,      AMARK_NODE_EMPHASIS,
};

/*
 * 折り返しの入力の種別の一覧。text にはフックを登録しない（フックを持つ種別の出力は不透明なので、隣の
 * soft break が折り返し候補にならない。design.md の再パースの保証の範囲）
 */
static const amark_node_type_t test_wrap_types[] = {
    AMARK_NODE_DOCUMENT,
    AMARK_NODE_PARAGRAPH,
    AMARK_NODE_SOFT_BREAK,
};

/* 入力を初期化し、文書（document）を作る */
static amark_node_t *test_linear_begin(test_linear_case_t *input)
{
    amark_buffer_init(&input->expected);
    input->doc = test_tree_node(AMARK_NODE_DOCUMENT);
    NAOS_REQUIRE_NOT_NULL(input->doc);
    input->hooked_types = test_all_types;
    input->hooked_count = sizeof(test_all_types) / sizeof(test_all_types[0]);
    input->wrap_width = 0;

    return input->doc;
}

/* 深さ depth の block quote の最も深い所に段落（text "x"）。出力は "> " * depth + "x\n" */
static void test_build_deep_quotes(test_linear_case_t *input, size_t depth)
{
    amark_node_t *doc = test_linear_begin(input);

    test_add_paragraph(test_add_chain(doc, AMARK_NODE_BLOCK_QUOTE, depth), "x");
    test_append_repeat(&input->expected, "> ", depth);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&input->expected, "x\n"));
}

/* 深さ depth の list → item の入れ子の最も深い項目に段落（text "x"）。出力は "- " * depth + "x\n" */
static void test_build_deep_lists(test_linear_case_t *input, size_t depth)
{
    amark_node_t *current = test_linear_begin(input);
    size_t i;

    for (i = 0; i < depth; ++i)
    {
        amark_node_t *list = test_tree_node(AMARK_NODE_LIST);
        amark_node_t *item = test_tree_node(AMARK_NODE_ITEM);

        NAOS_REQUIRE_NOT_NULL(test_tree_add(current, list));
        NAOS_REQUIRE_NOT_NULL(test_tree_add(list, item));
        current = item;
    }

    test_add_paragraph(current, "x");
    test_append_repeat(&input->expected, "- ", depth);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&input->expected, "x\n"));
}

/*
 * 段落の中の深さ depth（3 で割って 1 余る数）の emphasis の最も深い所に text "x"。間に文字のない 4 段以上の入れ子の
 * 強調は区切りでは表現できない（隣接する区切りは記号を交互にするが、3 段目の開きが両用になり 1 段目と対になる）ため、
 * 区切りの並びの模擬で一致しない強調を生 HTML にする（6.7）。出力は外側の depth - 1 段の `<em>`、"*x*"、
 * depth - 1 段の `</em>`、"\n" で、長さは 9 * depth - 5
 */
static void test_build_deep_emphasis(test_linear_case_t *input, size_t depth)
{
    amark_node_t *doc = test_linear_begin(input);
    amark_node_t *paragraph = test_tree_node(AMARK_NODE_PARAGRAPH);

    NAOS_REQUIRE_INT_EQ(1, (int)(depth % 3u));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(doc, paragraph));
    NAOS_REQUIRE_NOT_NULL(
        test_tree_add(test_add_chain(paragraph, AMARK_NODE_EMPHASIS, depth), test_tree_literal(AMARK_NODE_TEXT, "x")));

    test_append_repeat(&input->expected, "<em>", depth - 1u);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&input->expected, "*x*"));
    test_append_repeat(&input->expected, "</em>", depth - 1u);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_char(&input->expected, '\n'));
}

/*
 * count 個の隣接する箇条書きのリスト（各リストは段落 "a" の項目 1 つ）。隣接するリストは記号 '-' と '*' を
 * 交互に使い、空行で区切る。出力は "- a\n\n* a\n\n...- a\n"（count が奇数）で長さ 5 * count - 1
 */
static void test_build_adjacent_lists(test_linear_case_t *input, size_t count)
{
    amark_node_t *doc = test_linear_begin(input);
    size_t i;

    for (i = 0; i < count; ++i)
    {
        amark_node_t *list = test_tree_node(AMARK_NODE_LIST);
        amark_node_t *item = test_tree_node(AMARK_NODE_ITEM);

        NAOS_REQUIRE_NOT_NULL(test_tree_add(doc, list));
        NAOS_REQUIRE_NOT_NULL(test_tree_add(list, item));
        test_add_paragraph(item, "a");
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&input->expected, (i > 0) ? "\n\n" : ""));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&input->expected, ((i % 2u) == 0) ? "- a" : "* a"));
    }

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_char(&input->expected, '\n'));
}

/*
 * 1 つの段落の中の count 個の隣接する emphasis（各 text "a"）。区切り文字は '*' と '_' を交互に使い、出力は
 * "*a*_a_*a*...\n" で長さ 3 * count + 1
 */
static void test_build_adjacent_emphasis(test_linear_case_t *input, size_t count)
{
    amark_node_t *doc = test_linear_begin(input);
    amark_node_t *paragraph = test_tree_node(AMARK_NODE_PARAGRAPH);
    size_t i;

    NAOS_REQUIRE_NOT_NULL(test_tree_add(doc, paragraph));
    for (i = 0; i < count; ++i)
    {
        amark_node_t *emphasis = test_tree_node(AMARK_NODE_EMPHASIS);

        NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, emphasis));
        NAOS_REQUIRE_NOT_NULL(test_tree_add(emphasis, test_tree_literal(AMARK_NODE_TEXT, "a")));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&input->expected, ((i % 2u) == 0) ? "*a*" : "_a_"));
    }

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_char(&input->expected, '\n'));
}

/* count 個の段落（各 text "a"）の平坦な文書。ノード数は 2 * count + 1、出力は長さ 3 * count - 1 */
static void test_build_flat_document(test_linear_case_t *input, size_t count)
{
    amark_node_t *doc = test_linear_begin(input);
    size_t i;

    for (i = 0; i < count; ++i)
    {
        test_add_paragraph(doc, "a");
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&input->expected, (i > 0) ? "\n\na" : "a"));
    }

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_char(&input->expected, '\n'));
}

/*
 * 折り返し幅 20 の 1 つの長い段落: count 個（4 の倍数）の text "word" を soft break で区切る。soft break は
 * 折り返し候補の空白になり、各行は "word" 4 つ（19 桁）。出力は "word word word word\n" * (count / 4) で
 * 長さ 5 * count
 */
static void test_build_wrapped_paragraph(test_linear_case_t *input, size_t count)
{
    amark_node_t *doc = test_linear_begin(input);
    amark_node_t *paragraph = test_tree_node(AMARK_NODE_PARAGRAPH);
    size_t i;

    NAOS_REQUIRE_TRUE((count % 4u) == 0);
    input->hooked_types = test_wrap_types;
    input->hooked_count = sizeof(test_wrap_types) / sizeof(test_wrap_types[0]);
    input->wrap_width = TEST_LINEAR_WRAP_WIDTH;
    NAOS_REQUIRE_NOT_NULL(test_tree_add(doc, paragraph));
    for (i = 0; i < count; ++i)
    {
        if (i > 0)
        {
            NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_node(AMARK_NODE_SOFT_BREAK)));
        }

        NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, test_tree_literal(AMARK_NODE_TEXT, "word")));
    }

    test_append_repeat(&input->expected, "word word word word\n", count / 4u);
}

/*
 * 大きさ n と 10n の入力を build で作って計数する。訪問回数が木のイベント数 visits_per * size + visits_fixed
 * （非葉 2 回、葉 1 回の合計）に一致し、出力長が期待値 len_per * size + len_fixed に一致して線形に増える
 * （10n の可変部が n の可変部の 10 倍）。len_fixed は符号なしの剰余で負の値も表す（-1 は (size_t)-1）。確保回数の上限は
 * test_measure_render が確かめる。描画の後に木を ライブラリの解放（反復）で破棄し、生存ブロック数が 0 に戻る
 */
static void test_check_linear(test_linear_build_fn_t build, size_t n, size_t visits_per, size_t visits_fixed,
                              size_t len_per, size_t len_fixed)
{
    test_render_cost_t costs[2];
    size_t sizes[2];
    size_t i;

    test_allocator_install();
    sizes[0] = n;
    sizes[1] = n * 10u;
    for (i = 0; i < 2u; ++i)
    {
        test_linear_case_t input;

        build(&input, sizes[i]);
        costs[i] = test_measure_render(&input);
        NAOS_CHECK_UINT_EQ((visits_per * sizes[i]) + visits_fixed, costs[i].visits);
        NAOS_CHECK_UINT_EQ((len_per * sizes[i]) + len_fixed, costs[i].len);
        amark_buffer_deinit(&input.expected);
        amark_node_destroy(input.doc);
    }

    NAOS_CHECK_UINT_EQ((costs[0].len - len_fixed) * 10u, costs[1].len - len_fixed);
    NAOS_CHECK_UINT_EQ(0, test_allocator_stats().live);
    test_allocator_uninstall();
}

/*
 * 深い block quote（n = 1 万、10n = 10 万段。10 万段の描画がスタックあふれなく完了することも確かめる）:
 * 訪問は document・block quote・段落が 2 回、text が 1 回で 2n + 5 回、出力長は 2n + 2（13.1、13.2）
 */
NAOS_TEST(render_deep_block_quotes_is_linear)
{
    NAOS_REQUIRE_UINT_EQ(TEST_LINEAR_N * 10u, TEST_DEEP_DEPTH);
    test_check_linear(test_build_deep_quotes, TEST_LINEAR_N, 2u, 5u, 2u, 2u);
}

/*
 * list > item > [list > item > [...], 先頭に空白 2 つの HTML block] を depth 段（最も内側の項目は空）作り、文書の
 * 直後にも同じ HTML block を置いた文書を返す。各段のリストは直後の HTML block のため印の前に空白を書く
 * （リストの直後の先頭に空白を持つ内容、9.1）
 */
static amark_node_t *test_make_lists_before_indented_html(size_t depth)
{
    amark_node_t *doc = test_tree_node(AMARK_NODE_DOCUMENT);
    amark_node_t *inner = NULL;
    size_t i;

    NAOS_REQUIRE_NOT_NULL(doc);
    for (i = 0; i < depth; ++i)
    {
        amark_node_t *list = test_tree_node(AMARK_NODE_LIST);
        amark_node_t *item = test_tree_node(AMARK_NODE_ITEM);

        NAOS_REQUIRE_NOT_NULL(list);
        NAOS_REQUIRE_TRUE(amark_node_set_list_tight(list, true) == AMARK_OK);
        NAOS_REQUIRE_NOT_NULL(test_tree_add(list, item));
        if (inner != NULL)
        {
            NAOS_REQUIRE_NOT_NULL(test_tree_add(item, inner));
            NAOS_REQUIRE_NOT_NULL(test_tree_add(item, test_tree_literal(AMARK_NODE_HTML_BLOCK, "  <a>\n")));
        }

        inner = list;
    }

    NAOS_REQUIRE_NOT_NULL(test_tree_add(doc, inner));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(doc, test_tree_literal(AMARK_NODE_HTML_BLOCK, "  <a>\n")));
    return doc;
}

/*
 * 深い入れ子の、先頭に空白を持つ HTML block の前のリスト（13.1、9.1）: 印の前の空白と項目の最初の行が空かの判定が
 * 木の深さに比例する再帰を使わない。出力は深さの 2 乗に比例するため、10 万段の木は確保の失敗の注入で途中で止め、
 * どの回もスタックを使い尽くさずに NO_MEMORY で戻り、作業領域が残らないことを確かめる。浅い木で出力の形も確かめる
 */
NAOS_TEST(render_deep_lists_before_indented_html)
{
    amark_node_t *doc = test_make_lists_before_indented_html(3u);
    amark_buffer_t out;
    amark_error_t err;
    size_t live_before;
    size_t n;

    test_check_render(doc, " -\n    -\n       -\n        <a>\n     <a>\n\n  <a>\n");
    amark_node_destroy(doc);

    doc = test_make_lists_before_indented_html(TEST_DEEP_DEPTH);
    test_allocator_install();
    for (n = 0; n < TEST_DEEP_INJECTIONS; ++n)
    {
        amark_buffer_init(&out);
        live_before = test_allocator_stats().live;

        test_allocator_fail_after(n);
        err = amark_markdown_render(doc, NULL, &out);
        test_allocator_never_fail();

        NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, err);
        NAOS_CHECK_UINT_EQ(live_before + ((out.data != NULL) ? 1u : 0u), test_allocator_stats().live);
        amark_buffer_deinit(&out);
    }

    test_allocator_uninstall();
    amark_node_destroy(doc);
}

/* 項目の子を省略する計数のフックの設定: 訪問の計数器と、子を省略する項目 */
typedef struct test_skip_item
{
    test_visit_counter_t counter;
    const amark_node_t *item;
} test_skip_item_t;

/* 訪問を数えて組み込みの出力へ委譲し、user_data の項目の ENTER では子を省略するフック */
static amark_error_t test_skip_item_hook(amark_markdown_context_t *ctx, const amark_node_t *node,
                                         amark_node_iter_event_t event, void *user_data)
{
    test_skip_item_t *skip = (test_skip_item_t *)user_data;
    amark_error_t err = test_count_hook(ctx, node, event, &skip->counter);

    if ((node == skip->item) && (event == AMARK_NODE_ITER_ENTER))
    {
        amark_markdown_context_skip_children(ctx);
    }

    return err;
}

/*
 * 先頭に空白を持つ HTML block の前のリストの連なりの途中の項目の子をフックが省略する（13.2、9.1）:
 * test_make_lists_before_indented_html の木（visible + hidden + 1 段）の上から visible 段目の最初の子のリストの項目に
 * 項目のフックを登録し、その子（hidden 段）を省略する。フックのある項目・リストは字下げの連なりを成り立たせない
 * （連なりは省略された部分木をたどらない）ため、どのリストも印の前に空白を書かず、出力と訪問は hidden によらない。
 * hidden が 1 万と 10 万で出力と訪問回数が同じことを確かめる（連なりが省略された部分木を各段からたどると
 * visible × hidden に比例する）
 */
static void test_check_skipped_chain(size_t visible, size_t hidden, const char *expected, size_t visits)
{
    amark_node_t *doc = test_make_lists_before_indented_html(visible + hidden + 1u);
    amark_markdown_renderer_t *renderer = NULL;
    const amark_node_t *item = amark_node_get_first_child(amark_node_get_first_child(doc));
    test_skip_item_t skip;
    size_t i;

    for (i = 0; i < visible; ++i)
    {
        item = amark_node_get_first_child(amark_node_get_first_child(item));
    }

    memset(&skip, 0, sizeof(skip));
    skip.item = item;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_create(NULL, &renderer));
    NAOS_REQUIRE_INT_EQ(AMARK_OK,
                        amark_markdown_renderer_set_hook(renderer, amark_node_kind_get_standard(AMARK_NODE_ITEM),
                                                         test_skip_item_hook, &skip));
    test_check_renderer(renderer, doc, expected);
    NAOS_CHECK_UINT_EQ(visits, skip.counter.enters + skip.counter.exits);
    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
}

NAOS_TEST(render_skipped_lists_before_indented_html_is_linear)
{
    static const char expected[] = "-  -  -  -\n           <a>\n        <a>\n     <a>\n\n  <a>\n";

    test_check_skipped_chain(3u, 2u, expected, 8u);
    test_check_skipped_chain(3u, TEST_LINEAR_N, expected, 8u);
    test_check_skipped_chain(3u, TEST_LINEAR_N * 10u, expected, 8u);
}

/* 種別 type に test_count_hook（組み込みの出力へ委譲するだけ）を登録して doc を描画し、expected と比べる */
static void test_check_pass_through(amark_node_type_t type, const amark_node_t *doc, const char *expected)
{
    amark_markdown_renderer_t *renderer = NULL;
    test_visit_counter_t counter;

    memset(&counter, 0, sizeof(counter));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_create(NULL, &renderer));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, amark_node_kind_get_standard(type),
                                                                   test_count_hook, &counter));
    test_check_renderer(renderer, doc, expected);
    NAOS_CHECK_UINT_EQ(counter.enters, counter.exits);
    NAOS_CHECK_TRUE(counter.enters > 0);
    amark_markdown_renderer_destroy(renderer);
}

NAOS_TEST(render_hooked_lists_before_indented_html_widen)
{
    amark_node_t *doc = test_make_lists_before_indented_html(2u);

    /*
     * 先頭に空白を持つ HTML block の前のリスト（9.1）: リストか項目の種別にフックがあれば、組み込みの出力へ委譲する
     * だけのフックでも字下げの段は成り立たない（フックの出力は不透明）。内側のリストは印の前に空白を書かず、
     * 外側のリストの最後の項目の最初の行は空でなくなるため、外側のリストは字下げせず印の幅を広げる
     */
    test_check_render(doc, " -\n    -\n     <a>\n\n  <a>\n");
    test_check_pass_through(AMARK_NODE_LIST, doc, "-  *\n     <a>\n\n  <a>\n");
    test_check_pass_through(AMARK_NODE_ITEM, doc, "-  *\n     <a>\n\n  <a>\n");
    amark_node_destroy(doc);
}

/* 深いリスト（n = 1 万、10n = 10 万段の list → item）: 訪問は 4n + 5 回、出力長は 2n + 2（13.1、13.2） */
NAOS_TEST(render_deep_lists_is_linear)
{
    test_check_linear(test_build_deep_lists, TEST_LINEAR_N, 4u, 5u, 2u, 2u);
}

/*
 * 深い emphasis（n = 1 万、10n = 10 万段）: 訪問は 2n + 5 回、出力長は 9n - 5（13.1、13.2）。スコープの事前計画は
 * 区切りの計画・模擬・生 HTML への切り替えを含めて線形
 */
NAOS_TEST(render_deep_emphasis_is_linear)
{
    test_check_linear(test_build_deep_emphasis, TEST_LINEAR_N, 2u, 5u, 9u, (size_t)-5);
}

/*
 * 隣接するリスト（n = 1 万、10n = 10 万個）: 記号の選択が隣接するリストの数に比例しない。訪問は
 * document の 2 回と各リストの list・item・段落の 2 回と text の 1 回で 7n + 2 回、出力長は 5n - 1（13.2）
 */
NAOS_TEST(render_adjacent_lists_is_linear)
{
    test_check_linear(test_build_adjacent_lists, TEST_LINEAR_N, 7u, 2u, 5u, (size_t)-1);
}

/*
 * 隣接する emphasis（n = 1 万、10n = 10 万個）: 区切りの計画が隣接する強調の数に比例しない。訪問は 3n + 4 回、
 * 出力長は 3n + 1（13.2）
 */
NAOS_TEST(render_adjacent_emphasis_is_linear)
{
    test_check_linear(test_build_adjacent_emphasis, TEST_LINEAR_N, 3u, 4u, 3u, 1u);
}

/* 平坦な文書（段落 n = 5000、10n = 5 万。10 万ノード）: 訪問は 3n + 2 回、出力長は 3n - 1（13.2） */
NAOS_TEST(render_flat_document_is_linear)
{
    test_check_linear(test_build_flat_document, TEST_LINEAR_FLAT_PARAGRAPHS, 3u, 2u, 3u, (size_t)-1);
}

/*
 * 折り返しを有効にした長い段落（語 n = 1 万、10n = 10 万）: 折り返しで一時領域へ移す量が行の長さに限られ、
 * 出力長に比例する。訪問は document・段落の 2 回ずつと soft break の 1 回ずつで n + 3 回、出力長は 5n（13.2）
 */
NAOS_TEST(render_wrapped_paragraph_is_linear)
{
    test_check_linear(test_build_wrapped_paragraph, TEST_LINEAR_N, 1u, 3u, 5u, 0u);
}

/* clang-format off */
NAOS_SUITE(markdown_render,
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(options_init_sets_defaults),
    NAOS_ADD_TEST(render_rejects_null_arguments),
    NAOS_ADD_TEST(undefined_option_values_are_rejected),
    NAOS_ADD_TEST(defined_option_values_are_accepted),
    NAOS_ADD_TEST(render_document_paragraphs_and_text),
    NAOS_ADD_TEST(render_appends_after_existing_content),
    NAOS_ADD_TEST(render_root_block_and_inline_endings),
    NAOS_ADD_TEST(render_is_deterministic),
    NAOS_ADD_TEST(render_does_not_change_tree),
    NAOS_ADD_TEST(render_extension_kinds_are_transparent),
    NAOS_ADD_TEST(set_hook_rejects_null_arguments),
    NAOS_ADD_TEST(set_hook_registers_replaces_and_removes),
    NAOS_ADD_TEST(set_hook_on_extension_kind),
    NAOS_ADD_TEST(hook_error_aborts_and_rolls_back),
    NAOS_ADD_TEST(hook_error_after_output_rolls_back),
    NAOS_ADD_TEST(renderer_lifecycle_releases_memory),
    NAOS_ADD_TEST(render_failure_injection_rolls_back),
    NAOS_ADD_TEST(render_nested_frames_release_memory),
    NAOS_ADD_TEST(render_failure_injection_is_exhaustive),
    NAOS_ADD_TEST(render_work_area_failure_injection),
    NAOS_ADD_TEST(render_deep_block_quotes_is_linear),
    NAOS_ADD_TEST(render_deep_lists_is_linear),
    NAOS_ADD_TEST(render_deep_lists_before_indented_html),
    NAOS_ADD_TEST(render_skipped_lists_before_indented_html_is_linear),
    NAOS_ADD_TEST(render_hooked_lists_before_indented_html_widen),
    NAOS_ADD_TEST(render_deep_emphasis_is_linear),
    NAOS_ADD_TEST(render_adjacent_lists_is_linear),
    NAOS_ADD_TEST(render_adjacent_emphasis_is_linear),
    NAOS_ADD_TEST(render_flat_document_is_linear),
    NAOS_ADD_TEST(render_wrapped_paragraph_is_linear)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(markdown_render)
)
/* clang-format on */
