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
 * 呼び出し前に戻り作業領域が残らないことを確かめる。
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
    NAOS_ADD_TEST(render_nested_frames_release_memory)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(markdown_render)
)
/* clang-format on */
