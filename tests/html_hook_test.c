/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * レンダラフックのテスト。拡張種別へのフックの追加（子を取る種別は ENTER / EXIT の 2 回、葉は 1 回）、
 * 標準種別の上書き、置き換え、解除で元の出力に戻ること、空の種別の拒否、利用者データの受け渡し、登録の
 * 確保失敗で登録内容が変わらないこと、子の省略（省略したノードの EXIT でフックがちょうど 1 回呼ばれ子孫は
 * 呼ばれないこと、その EXIT のエラーで中止され出力先が戻ること、image の ENTER で組み込みに委譲した後も
 * image の EXIT でフックが呼ばれること）、組み込み出力への委譲、未登録の拡張種別の透過、alt の中で
 * フックが呼ばれないこと、フックのエラーで中止され出力先が戻ること、コンテキストの各操作と設定の参照を
 * 確かめる。最後に、拡張種別を含む手組みの文書を拡張のフックのレンダラと link を上書きしたレンダラで描画する
 * 文書シナリオを確かめる。パーサを使わず、種別ハンドルだけでフックを結び付ける。
 */
#include <amark/buffer.h>
#include <amark/error.h>
#include <amark/html.h>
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

/*
 * 汎用のテスト用フックの振る舞いと呼び出しの記録（フックの利用者データ）。ENTER では、要求があれば子の
 * 省略と組み込みへの委譲をしてから enter_text を書き、enter_error を返す。EXIT では exit_text を書いて
 * から、要求があれば組み込みへ委譲し、exit_error を返す
 */
typedef struct test_probe
{
    const char *enter_text;    /* ENTER で書く文字列（NULL は書かない） */
    const char *exit_text;     /* EXIT で書く文字列（NULL は書かない） */
    bool skip;                 /* ENTER で子の省略を要求する */
    bool delegate;             /* 組み込みの出力に委譲する */
    amark_error_t enter_error; /* ENTER の戻り値 */
    amark_error_t exit_error;  /* EXIT の戻り値 */
    size_t enter_count;        /* ENTER の呼び出し回数 */
    size_t exit_count;         /* EXIT の呼び出し回数 */
} test_probe_t;

/* 利用者データと呼び出しの引数を記録するフックの記録 */
typedef struct test_record
{
    void *user_data;
    const amark_node_t *node;
    amark_node_iter_event_t event;
    size_t count;
} test_record_t;

/* test_record_hook が書き込む記録 */
static test_record_t test_last_record;

NAOS_TEARDOWN(restore_default)
{
    test_allocator_uninstall();
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_allocator_set(NULL));
}

/* probe を既定（何も書かず、省略も委譲もせず、AMARK_OK を返す）にする */
static void test_probe_init(test_probe_t *probe)
{
    memset(probe, 0, sizeof(*probe));
    probe->enter_error = AMARK_OK;
    probe->exit_error = AMARK_OK;
}

/* text（NULL は何もしない）をそのまま出力する */
static amark_error_t test_write(amark_html_context_t *ctx, const char *text)
{
    if (text == NULL)
    {
        return AMARK_OK;
    }

    return amark_html_context_write(ctx, amark_slice_from_cstr(text));
}

/* 汎用のテスト用フック（user_data は test_probe_t） */
static amark_error_t test_probe_hook(amark_html_context_t *ctx, const amark_node_t *node, amark_node_iter_event_t event,
                                     void *user_data)
{
    test_probe_t *probe = (test_probe_t *)user_data;
    amark_error_t error;

    (void)node;

    if (event == AMARK_NODE_ITER_ENTER)
    {
        probe->enter_count++;

        if (probe->skip)
        {
            amark_html_context_skip_children(ctx);
        }

        if (probe->delegate)
        {
            error = amark_html_context_render_default(ctx);
            if (error != AMARK_OK)
            {
                return error;
            }
        }

        error = test_write(ctx, probe->enter_text);
        if (error != AMARK_OK)
        {
            return error;
        }

        return probe->enter_error;
    }

    probe->exit_count++;

    error = test_write(ctx, probe->exit_text);
    if (error != AMARK_OK)
    {
        return error;
    }

    if (probe->delegate)
    {
        error = amark_html_context_render_default(ctx);
        if (error != AMARK_OK)
        {
            return error;
        }
    }

    return probe->exit_error;
}

/* 受け取った利用者データと引数を test_last_record に記録するフック */
static amark_error_t test_record_hook(amark_html_context_t *ctx, const amark_node_t *node,
                                      amark_node_iter_event_t event, void *user_data)
{
    (void)ctx;

    test_last_record.user_data = user_data;
    test_last_record.node = node;
    test_last_record.event = event;
    test_last_record.count++;

    return AMARK_OK;
}

/* 標準種別 type のハンドルを返す */
static const amark_node_kind_t *test_standard(amark_node_type_t type)
{
    const amark_node_kind_t *kind = amark_node_kind_get_standard(type);

    NAOS_REQUIRE_NOT_NULL(kind);

    return kind;
}

/* registry に拡張種別を登録してハンドルを返す */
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

/* 標準種別 type の子を parent の末尾に加えて子を返す */
static amark_node_t *test_child(amark_node_t *parent, amark_node_type_t type)
{
    amark_node_t *child = test_tree_node(type);

    NAOS_REQUIRE_NOT_NULL(test_tree_add(parent, child));

    return child;
}

/* 種別 kind の子を parent の末尾に加えて子を返す */
static amark_node_t *test_kind_child(amark_node_t *parent, const amark_node_kind_t *kind)
{
    amark_node_t *child = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create_with_kind(kind, &child));
    NAOS_REQUIRE_NOT_NULL(test_tree_add(parent, child));

    return child;
}

/* text の子を parent の末尾に加える */
static void test_text(amark_node_t *parent, const char *text)
{
    NAOS_REQUIRE_NOT_NULL(test_tree_add(parent, test_tree_literal(AMARK_NODE_TEXT, text)));
}

/* image の子を parent の末尾に加えて子を返す */
static amark_node_t *test_image(amark_node_t *parent, const char *url)
{
    amark_node_t *image = test_tree_link(AMARK_NODE_IMAGE, url, "");

    NAOS_REQUIRE_NOT_NULL(test_tree_add(parent, image));

    return image;
}

/* 空の文書を作る */
static amark_node_t *test_document(void)
{
    amark_node_t *doc = test_tree_node(AMARK_NODE_DOCUMENT);

    NAOS_REQUIRE_NOT_NULL(doc);

    return doc;
}

/* 段落 1 つ（"a" と強調の "b"）の文書を作る */
static amark_node_t *test_make_emphasis_document(void)
{
    amark_node_t *doc = test_document();
    amark_node_t *paragraph = test_child(doc, AMARK_NODE_PARAGRAPH);
    amark_node_t *emphasis = NULL;

    test_text(paragraph, "a");
    emphasis = test_child(paragraph, AMARK_NODE_EMPHASIS);
    test_text(emphasis, "b");

    return doc;
}

/* 既定の設定のレンダラを作る */
static amark_html_renderer_t *test_renderer(void)
{
    amark_html_renderer_t *renderer = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_create(NULL, &renderer));
    NAOS_REQUIRE_NOT_NULL(renderer);

    return renderer;
}

/* out の内容が expected と一致することを確かめる */
static void test_check_out(const amark_buffer_t *out, const char *expected)
{
    NAOS_CHECK_MEM_EQ(expected, strlen(expected), out->data, out->len);
}

/* renderer で root を空のバッファへ描画し、expected と一致することを確かめる */
static void test_check_render(const amark_html_renderer_t *renderer, const amark_node_t *root, const char *expected)
{
    amark_buffer_t out;

    amark_buffer_init(&out);
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_renderer_render(renderer, root, &out));
    test_check_out(&out, expected);
    amark_buffer_deinit(&out);
}

/*
 * renderer で root を "keep" を持つバッファへ描画し、error で失敗して出力先が "keep" に戻ることを
 * 確かめる（11.7、12.3）
 */
static void test_check_render_fails(const amark_html_renderer_t *renderer, const amark_node_t *root,
                                    amark_error_t error)
{
    amark_buffer_t out;

    amark_buffer_init(&out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&out, "keep"));
    NAOS_CHECK_INT_EQ(error, amark_html_renderer_render(renderer, root, &out));
    test_check_out(&out, "keep");
    amark_buffer_deinit(&out);
}

/*
 * 子を取る拡張種別のフックは ENTER と EXIT の 2 回、葉の拡張種別のフックは ENTER の 1 回だけ呼ばれ、
 * その種別のノードの出力になる。パーサなしに、レジストリの種別ハンドルだけで登録できる（10.1、10.3、
 * 10.8、11.1、11.2）
 */
NAOS_TEST(extension_hooks_are_called_per_event)
{
    amark_node_registry_t *registry = NULL;
    const amark_node_kind_t *box = NULL;
    const amark_node_kind_t *pin = NULL;
    amark_html_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_document();
    amark_node_t *node = NULL;
    test_probe_t box_probe;
    test_probe_t pin_probe;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_create(&registry));
    box = test_add_kind(registry, "box", AMARK_NODE_CATEGORY_BLOCK, AMARK_NODE_CONTENT_BLOCKS);
    pin = test_add_kind(registry, "pin", AMARK_NODE_CATEGORY_INLINE, AMARK_NODE_CONTENT_NONE);

    node = test_kind_child(doc, box);
    node = test_child(node, AMARK_NODE_PARAGRAPH);
    test_text(node, "a");
    (void)test_kind_child(node, pin);
    test_text(node, "b");

    test_probe_init(&box_probe);
    box_probe.enter_text = "<div class=\"box\">\n";
    box_probe.exit_text = "</div>\n";
    test_probe_init(&pin_probe);
    pin_probe.enter_text = "[pin]";
    pin_probe.exit_text = "[never]";
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_renderer_set_hook(renderer, box, test_probe_hook, &box_probe));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_renderer_set_hook(renderer, pin, test_probe_hook, &pin_probe));

    test_check_render(renderer, doc, "<div class=\"box\">\n<p>a[pin]b</p>\n</div>\n");
    NAOS_CHECK_UINT_EQ(1, box_probe.enter_count);
    NAOS_CHECK_UINT_EQ(1, box_probe.exit_count);
    NAOS_CHECK_UINT_EQ(1, pin_probe.enter_count);
    NAOS_CHECK_UINT_EQ(0, pin_probe.exit_count);

    amark_html_renderer_destroy(renderer);
    amark_node_destroy(doc);
    amark_node_registry_destroy(registry);
}

/*
 * 標準種別へのフックは組み込みの出力を置き換え、再登録は後のフックで置き換え、解除（NULL）で組み込みの
 * 出力に戻る。未登録の種別の解除は何もせず成功する（10.2、10.4、10.5）
 */
NAOS_TEST(standard_hook_overrides_replaces_and_unsets)
{
    amark_html_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_make_emphasis_document();
    const amark_node_kind_t *emphasis = test_standard(AMARK_NODE_EMPHASIS);
    test_probe_t first;
    test_probe_t second;

    test_probe_init(&first);
    first.enter_text = "<i>";
    first.exit_text = "</i>";
    test_probe_init(&second);
    second.enter_text = "<u>";
    second.exit_text = "</u>";

    test_check_render(renderer, doc, "<p>a<em>b</em></p>\n");

    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_renderer_set_hook(renderer, emphasis, test_probe_hook, &first));
    test_check_render(renderer, doc, "<p>a<i>b</i></p>\n");

    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_renderer_set_hook(renderer, emphasis, test_probe_hook, &second));
    test_check_render(renderer, doc, "<p>a<u>b</u></p>\n");
    NAOS_CHECK_UINT_EQ(1, first.enter_count);
    NAOS_CHECK_UINT_EQ(1, second.enter_count);

    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_renderer_set_hook(renderer, emphasis, NULL, &second));
    test_check_render(renderer, doc, "<p>a<em>b</em></p>\n");
    NAOS_CHECK_UINT_EQ(1, second.enter_count);

    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_renderer_set_hook(renderer, test_standard(AMARK_NODE_STRONG), NULL, NULL));
    test_check_render(renderer, doc, "<p>a<em>b</em></p>\n");

    amark_html_renderer_destroy(renderer);
    amark_node_destroy(doc);
}

/* 拡張種別のフックの解除で、自身を出さず子を出力する既定の扱いに戻る（10.5、11.6） */
NAOS_TEST(extension_hook_unset_restores_transparency)
{
    amark_node_registry_t *registry = NULL;
    const amark_node_kind_t *box = NULL;
    amark_html_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_document();
    amark_node_t *node = NULL;
    test_probe_t probe;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_create(&registry));
    box = test_add_kind(registry, "box", AMARK_NODE_CATEGORY_BLOCK, AMARK_NODE_CONTENT_BLOCKS);
    node = test_kind_child(doc, box);
    node = test_child(node, AMARK_NODE_PARAGRAPH);
    test_text(node, "in");

    test_probe_init(&probe);
    probe.enter_text = "[";
    probe.exit_text = "]";
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_renderer_set_hook(renderer, box, test_probe_hook, &probe));
    test_check_render(renderer, doc, "[\n<p>in</p>\n]");

    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_renderer_set_hook(renderer, box, NULL, NULL));
    test_check_render(renderer, doc, "<p>in</p>\n");

    amark_html_renderer_destroy(renderer);
    amark_node_destroy(doc);
    amark_node_registry_destroy(registry);
}

/* 種別またはレンダラが NULL なら AMARK_ERROR_INVALID_ARGUMENT を返し、登録内容を変えない（10.7） */
NAOS_TEST(set_hook_rejects_null_arguments)
{
    amark_html_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_make_emphasis_document();
    const amark_node_kind_t *emphasis = test_standard(AMARK_NODE_EMPHASIS);
    test_probe_t probe;
    test_probe_t other;

    test_probe_init(&probe);
    probe.enter_text = "<i>";
    probe.exit_text = "</i>";
    test_probe_init(&other);
    other.enter_text = "<x>";
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_set_hook(renderer, emphasis, test_probe_hook, &probe));

    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_html_renderer_set_hook(renderer, NULL, test_probe_hook, &other));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_html_renderer_set_hook(renderer, NULL, NULL, NULL));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_html_renderer_set_hook(NULL, emphasis, test_probe_hook, &other));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_html_renderer_set_hook(NULL, emphasis, NULL, NULL));

    test_check_render(renderer, doc, "<p>a<i>b</i></p>\n");
    NAOS_CHECK_UINT_EQ(0, other.enter_count);

    amark_html_renderer_destroy(renderer);
    amark_node_destroy(doc);
}

/* 登録時の利用者データが、呼び出しのたびにそのまま渡る。置き換えで新しい利用者データになる（10.6） */
NAOS_TEST(hook_receives_user_data_node_and_event)
{
    static int first_data;
    static int second_data;
    amark_html_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_document();
    amark_node_t *rule = test_child(doc, AMARK_NODE_THEMATIC_BREAK);
    const amark_node_kind_t *kind = test_standard(AMARK_NODE_THEMATIC_BREAK);

    memset(&test_last_record, 0, sizeof(test_last_record));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_set_hook(renderer, kind, test_record_hook, &first_data));
    test_check_render(renderer, doc, "");
    NAOS_CHECK_UINT_EQ(1, test_last_record.count);
    NAOS_CHECK_PTR_EQ(&first_data, test_last_record.user_data);
    NAOS_CHECK_PTR_EQ(rule, test_last_record.node);
    NAOS_CHECK_INT_EQ(AMARK_NODE_ITER_ENTER, test_last_record.event);

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_set_hook(renderer, kind, test_record_hook, &second_data));
    test_check_render(renderer, doc, "");
    NAOS_CHECK_UINT_EQ(2, test_last_record.count);
    NAOS_CHECK_PTR_EQ(&second_data, test_last_record.user_data);

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_set_hook(renderer, kind, test_record_hook, NULL));
    test_check_render(renderer, doc, "");
    NAOS_CHECK_UINT_EQ(3, test_last_record.count);
    NAOS_CHECK_NULL(test_last_record.user_data);

    amark_html_renderer_destroy(renderer);
    amark_node_destroy(doc);
}

/*
 * 登録の確保に失敗すれば AMARK_ERROR_NO_MEMORY を返し、登録内容を変えない: 最初の登録の失敗では
 * フックを持たないまま、登録済みのフックがある状態での追加の失敗では既存のフックが残り、失敗した種別は
 * 登録されない。破棄で生存ブロック数が 0 に戻る（12.4、12.5）
 */
NAOS_TEST(set_hook_allocation_failure_keeps_table)
{
    static const amark_node_type_t types[] = {
        AMARK_NODE_BLOCK_QUOTE, AMARK_NODE_LIST,    AMARK_NODE_ITEM,        AMARK_NODE_CODE_BLOCK,
        AMARK_NODE_HTML_BLOCK,  AMARK_NODE_HEADING, AMARK_NODE_TEXT,        AMARK_NODE_SOFT_BREAK,
        AMARK_NODE_LINE_BREAK,  AMARK_NODE_CODE,    AMARK_NODE_HTML_INLINE, AMARK_NODE_STRONG,
        AMARK_NODE_LINK,        AMARK_NODE_IMAGE,   AMARK_NODE_PARAGRAPH,   AMARK_NODE_DOCUMENT,
    };
    amark_html_renderer_t *renderer = NULL;
    amark_node_t *doc = NULL;
    test_probe_t emphasis_probe;
    test_probe_t rule_probe;
    test_probe_t unused;
    amark_error_t error = AMARK_OK;
    size_t i;

    test_allocator_install();
    renderer = test_renderer();
    doc = test_make_emphasis_document();
    (void)test_child(doc, AMARK_NODE_THEMATIC_BREAK);

    test_probe_init(&emphasis_probe);
    emphasis_probe.enter_text = "<i>";
    emphasis_probe.exit_text = "</i>";
    test_probe_init(&rule_probe);
    rule_probe.enter_text = "<hr class=\"x\" />\n";
    test_probe_init(&unused);
    unused.enter_text = "!";
    unused.exit_text = "!";

    /* 最初の登録は表の確保を伴う */
    test_allocator_fail_after(0);
    NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, amark_html_renderer_set_hook(renderer, test_standard(AMARK_NODE_EMPHASIS),
                                                                          test_probe_hook, &emphasis_probe));
    test_allocator_never_fail();
    test_check_render(renderer, doc, "<p>a<em>b</em></p>\n<hr />\n");
    NAOS_CHECK_UINT_EQ(0, emphasis_probe.enter_count);

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_set_hook(renderer, test_standard(AMARK_NODE_EMPHASIS),
                                                               test_probe_hook, &emphasis_probe));

    /* 確保を失敗させたまま種別を足していくと、確保なしで足せる数を超えたところで表の伸長が失敗する */
    test_allocator_fail_after(0);
    for (i = 0; i < (sizeof(types) / sizeof(types[0])); i++)
    {
        error = amark_html_renderer_set_hook(renderer, test_standard(types[i]), test_probe_hook, &unused);
        if (error != AMARK_OK)
        {
            break;
        }
    }

    NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, error);
    NAOS_REQUIRE_TRUE(i < (sizeof(types) / sizeof(types[0])));
    NAOS_CHECK_INT_EQ(
        AMARK_ERROR_NO_MEMORY,
        amark_html_renderer_set_hook(renderer, test_standard(AMARK_NODE_THEMATIC_BREAK), test_probe_hook, &rule_probe));
    test_allocator_never_fail();

    /* 成功した登録を解除して、既存の emphasis のフックだけが残っていることを確かめる */
    while (i > 0)
    {
        i--;
        NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_renderer_set_hook(renderer, test_standard(types[i]), NULL, NULL));
    }

    test_check_render(renderer, doc, "<p>a<i>b</i></p>\n<hr />\n");
    NAOS_CHECK_UINT_EQ(0, rule_probe.enter_count);

    amark_html_renderer_destroy(renderer);
    amark_node_destroy(doc);
    NAOS_CHECK_UINT_EQ(0, test_allocator_stats().live);
}

/*
 * ENTER で子の省略を要求したノードは、子孫のフックが呼ばれず、同じノードの EXIT でフックがちょうど
 * 1 回呼ばれ、続く兄弟と親の EXIT は通常どおり 1 回ずつ呼ばれる。葉での要求は効果を持たない（11.3）
 */
NAOS_TEST(skip_children_visits_exit_once)
{
    amark_node_registry_t *registry = NULL;
    const amark_node_kind_t *box = NULL;
    const amark_node_kind_t *pin = NULL;
    amark_html_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_document();
    amark_node_t *node = NULL;
    amark_node_t *paragraph = NULL;
    test_probe_t box_probe;
    test_probe_t pin_probe;
    test_probe_t emphasis_probe;
    test_probe_t paragraph_probe;
    test_probe_t document_probe;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_create(&registry));
    box = test_add_kind(registry, "box", AMARK_NODE_CATEGORY_BLOCK, AMARK_NODE_CONTENT_BLOCKS);
    pin = test_add_kind(registry, "pin", AMARK_NODE_CATEGORY_INLINE, AMARK_NODE_CONTENT_NONE);

    /* doc > box > paragraph > emphasis > text、doc > paragraph > (text, pin, text) */
    node = test_kind_child(doc, box);
    node = test_child(node, AMARK_NODE_PARAGRAPH);
    node = test_child(node, AMARK_NODE_EMPHASIS);
    test_text(node, "hidden");
    paragraph = test_child(doc, AMARK_NODE_PARAGRAPH);
    test_text(paragraph, "x");
    (void)test_kind_child(paragraph, pin);
    test_text(paragraph, "y");

    test_probe_init(&box_probe);
    box_probe.enter_text = "[box]";
    box_probe.exit_text = "[/box]";
    box_probe.skip = true;
    test_probe_init(&pin_probe);
    pin_probe.enter_text = "[pin]";
    pin_probe.skip = true;
    test_probe_init(&emphasis_probe);
    test_probe_init(&paragraph_probe);
    paragraph_probe.delegate = true;
    test_probe_init(&document_probe);
    document_probe.delegate = true;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_set_hook(renderer, box, test_probe_hook, &box_probe));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_set_hook(renderer, pin, test_probe_hook, &pin_probe));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_set_hook(renderer, test_standard(AMARK_NODE_EMPHASIS),
                                                               test_probe_hook, &emphasis_probe));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_set_hook(renderer, test_standard(AMARK_NODE_PARAGRAPH),
                                                               test_probe_hook, &paragraph_probe));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_set_hook(renderer, test_standard(AMARK_NODE_DOCUMENT),
                                                               test_probe_hook, &document_probe));

    test_check_render(renderer, doc, "[box][/box]\n<p>x[pin]y</p>\n");
    NAOS_CHECK_UINT_EQ(1, box_probe.enter_count);
    NAOS_CHECK_UINT_EQ(1, box_probe.exit_count);
    NAOS_CHECK_UINT_EQ(0, emphasis_probe.enter_count);
    NAOS_CHECK_UINT_EQ(0, emphasis_probe.exit_count);
    NAOS_CHECK_UINT_EQ(1, paragraph_probe.enter_count);
    NAOS_CHECK_UINT_EQ(1, paragraph_probe.exit_count);
    NAOS_CHECK_UINT_EQ(1, pin_probe.enter_count);
    NAOS_CHECK_UINT_EQ(0, pin_probe.exit_count);
    NAOS_CHECK_UINT_EQ(1, document_probe.enter_count);
    NAOS_CHECK_UINT_EQ(1, document_probe.exit_count);

    amark_html_renderer_destroy(renderer);
    amark_node_destroy(doc);
    amark_node_registry_destroy(registry);
}

/* 子を省略したノードの EXIT のフックがエラーを返すと描画を中止し、出力先を呼び出し前に戻す（11.3、11.7） */
NAOS_TEST(skip_children_exit_error_aborts)
{
    amark_node_registry_t *registry = NULL;
    const amark_node_kind_t *box = NULL;
    amark_html_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_document();
    amark_node_t *node = NULL;
    test_probe_t box_probe;
    test_probe_t paragraph_probe;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_create(&registry));
    box = test_add_kind(registry, "box", AMARK_NODE_CATEGORY_BLOCK, AMARK_NODE_CONTENT_BLOCKS);
    node = test_kind_child(doc, box);
    node = test_child(node, AMARK_NODE_PARAGRAPH);
    test_text(node, "hidden");
    node = test_child(doc, AMARK_NODE_PARAGRAPH);
    test_text(node, "after");

    test_probe_init(&box_probe);
    box_probe.enter_text = "[box]";
    box_probe.exit_text = "[/box]";
    box_probe.skip = true;
    box_probe.exit_error = AMARK_ERROR_INVALID_STATE;
    test_probe_init(&paragraph_probe);
    paragraph_probe.delegate = true;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_set_hook(renderer, box, test_probe_hook, &box_probe));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_set_hook(renderer, test_standard(AMARK_NODE_PARAGRAPH),
                                                               test_probe_hook, &paragraph_probe));

    test_check_render_fails(renderer, doc, AMARK_ERROR_INVALID_STATE);
    NAOS_CHECK_UINT_EQ(1, box_probe.enter_count);
    NAOS_CHECK_UINT_EQ(1, box_probe.exit_count);
    NAOS_CHECK_UINT_EQ(0, paragraph_probe.enter_count);

    amark_html_renderer_destroy(renderer);
    amark_node_destroy(doc);
    amark_node_registry_destroy(registry);
}

/*
 * image のフックが ENTER で組み込みに委譲すると組み込みの img 要素が出力され、子孫（alt の中）のフックは
 * 呼ばれず、image の EXIT でもフックが 1 回呼ばれる（5.5、11.3、11.4）
 */
NAOS_TEST(image_default_then_exit_hook)
{
    amark_html_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_document();
    amark_node_t *paragraph = test_child(doc, AMARK_NODE_PARAGRAPH);
    amark_node_t *image = NULL;
    amark_node_t *emphasis = NULL;
    test_probe_t image_probe;
    test_probe_t emphasis_probe;
    test_probe_t text_probe;

    image = test_image(paragraph, "/u");
    test_text(image, "al");
    emphasis = test_child(image, AMARK_NODE_EMPHASIS);
    test_text(emphasis, "t");
    test_text(paragraph, "z");

    test_probe_init(&image_probe);
    image_probe.delegate = true;
    image_probe.exit_text = "!";
    test_probe_init(&emphasis_probe);
    emphasis_probe.enter_text = "<i>";
    emphasis_probe.exit_text = "</i>";
    test_probe_init(&text_probe);
    text_probe.enter_text = "T";
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_set_hook(renderer, test_standard(AMARK_NODE_IMAGE),
                                                               test_probe_hook, &image_probe));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_set_hook(renderer, test_standard(AMARK_NODE_EMPHASIS),
                                                               test_probe_hook, &emphasis_probe));
    NAOS_REQUIRE_INT_EQ(
        AMARK_OK, amark_html_renderer_set_hook(renderer, test_standard(AMARK_NODE_TEXT), test_probe_hook, &text_probe));

    test_check_render(renderer, doc, "<p><img src=\"/u\" alt=\"alt\" />!T</p>\n");
    NAOS_CHECK_UINT_EQ(1, image_probe.enter_count);
    NAOS_CHECK_UINT_EQ(1, image_probe.exit_count);
    NAOS_CHECK_UINT_EQ(0, emphasis_probe.enter_count);
    NAOS_CHECK_UINT_EQ(0, emphasis_probe.exit_count);
    NAOS_CHECK_UINT_EQ(1, text_probe.enter_count);

    amark_html_renderer_destroy(renderer);
    amark_node_destroy(doc);
}

/* 組み込みの image を使うとき（フックは子孫の種別だけ）も alt の中のフックは呼ばれない（5.5） */
NAOS_TEST(alt_does_not_call_hooks)
{
    amark_html_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_document();
    amark_node_t *paragraph = test_child(doc, AMARK_NODE_PARAGRAPH);
    amark_node_t *image = NULL;
    amark_node_t *link = NULL;
    test_probe_t text_probe;
    test_probe_t link_probe;

    image = test_image(paragraph, "/i");
    test_text(image, "a&");
    link = test_tree_link(AMARK_NODE_LINK, "/l", "");
    NAOS_REQUIRE_NOT_NULL(test_tree_add(image, link));
    test_text(link, "b");

    test_probe_init(&text_probe);
    text_probe.enter_text = "T";
    test_probe_init(&link_probe);
    link_probe.enter_text = "L";
    NAOS_REQUIRE_INT_EQ(
        AMARK_OK, amark_html_renderer_set_hook(renderer, test_standard(AMARK_NODE_TEXT), test_probe_hook, &text_probe));
    NAOS_REQUIRE_INT_EQ(
        AMARK_OK, amark_html_renderer_set_hook(renderer, test_standard(AMARK_NODE_LINK), test_probe_hook, &link_probe));

    test_check_render(renderer, doc, "<p><img src=\"/i\" alt=\"a&amp;b\" /></p>\n");
    NAOS_CHECK_UINT_EQ(0, text_probe.enter_count);
    NAOS_CHECK_UINT_EQ(0, link_probe.enter_count);

    amark_html_renderer_destroy(renderer);
    amark_node_destroy(doc);
}

/*
 * 組み込みへの委譲は現在の (ノード, イベント) の組み込みの出力を行い、呼んだ回数だけ出力する。拡張種別
 * では何も出さない（11.4）
 */
NAOS_TEST(render_default_delegates_current_event)
{
    amark_node_registry_t *registry = NULL;
    const amark_node_kind_t *box = NULL;
    amark_html_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_document();
    amark_node_t *node = NULL;
    test_probe_t heading_probe;
    test_probe_t box_probe;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_create(&registry));
    box = test_add_kind(registry, "box", AMARK_NODE_CATEGORY_BLOCK, AMARK_NODE_CONTENT_BLOCKS);

    node = test_child(doc, AMARK_NODE_HEADING);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_heading_level(node, 2));
    test_text(node, "t");
    node = test_kind_child(doc, box);
    (void)test_child(node, AMARK_NODE_THEMATIC_BREAK);

    test_probe_init(&heading_probe);
    heading_probe.delegate = true;
    heading_probe.enter_text = "#";
    heading_probe.exit_text = "#";
    test_probe_init(&box_probe);
    box_probe.delegate = true;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_set_hook(renderer, test_standard(AMARK_NODE_HEADING),
                                                               test_probe_hook, &heading_probe));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_set_hook(renderer, box, test_probe_hook, &box_probe));

    test_check_render(renderer, doc, "<h2>#t#</h2>\n<hr />\n");
    NAOS_CHECK_UINT_EQ(1, box_probe.enter_count);
    NAOS_CHECK_UINT_EQ(1, box_probe.exit_count);

    amark_html_renderer_destroy(renderer);
    amark_node_destroy(doc);
    amark_node_registry_destroy(registry);
}

/* thematic break の組み込みの出力に 2 回委譲するフック */
static amark_error_t test_twice_hook(amark_html_context_t *ctx, const amark_node_t *node, amark_node_iter_event_t event,
                                     void *user_data)
{
    amark_error_t error;

    (void)node;
    (void)event;
    (void)user_data;

    error = amark_html_context_render_default(ctx);
    if (error != AMARK_OK)
    {
        return error;
    }

    return amark_html_context_render_default(ctx);
}

/* 同じフックの中で組み込みへの委譲を複数回呼べば、その回数だけ出力する（11.4） */
NAOS_TEST(render_default_twice_outputs_twice)
{
    amark_html_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_document();

    (void)test_child(doc, AMARK_NODE_THEMATIC_BREAK);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_set_hook(renderer, test_standard(AMARK_NODE_THEMATIC_BREAK),
                                                               test_twice_hook, NULL));
    test_check_render(renderer, doc, "<hr />\n<hr />\n");

    amark_html_renderer_destroy(renderer);
    amark_node_destroy(doc);
}

/* 他の種別にフックがあっても、未登録の拡張種別は自身を出さず子を通常どおり出力する（11.6） */
NAOS_TEST(unregistered_extension_is_transparent)
{
    amark_node_registry_t *registry = NULL;
    const amark_node_kind_t *box = NULL;
    const amark_node_kind_t *pin = NULL;
    amark_html_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_document();
    amark_node_t *node = NULL;
    test_probe_t other;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_create(&registry));
    box = test_add_kind(registry, "box", AMARK_NODE_CATEGORY_BLOCK, AMARK_NODE_CONTENT_BLOCKS);
    pin = test_add_kind(registry, "pin", AMARK_NODE_CATEGORY_INLINE, AMARK_NODE_CONTENT_NONE);
    (void)test_add_kind(registry, "other", AMARK_NODE_CATEGORY_BLOCK, AMARK_NODE_CONTENT_BLOCKS);

    node = test_kind_child(doc, box);
    node = test_child(node, AMARK_NODE_PARAGRAPH);
    test_text(node, "a");
    (void)test_kind_child(node, pin);
    test_text(node, "b");

    test_probe_init(&other);
    other.enter_text = "!";
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_set_hook(
                                      renderer, amark_node_registry_find(registry, amark_slice_from_cstr("other")),
                                      test_probe_hook, &other));
    NAOS_REQUIRE_INT_EQ(
        AMARK_OK, amark_html_renderer_set_hook(renderer, test_standard(AMARK_NODE_STRONG), test_probe_hook, &other));

    test_check_render(renderer, doc, "<p>ab</p>\n");
    NAOS_CHECK_UINT_EQ(0, other.enter_count);

    amark_html_renderer_destroy(renderer);
    amark_node_destroy(doc);
    amark_node_registry_destroy(registry);
}

/*
 * フックが ENTER でエラーを返すと直ちに描画を中止し、出力先を呼び出し前に戻してそのエラーを返す。
 * 以後のフックは呼ばれない（11.7、12.3）
 */
NAOS_TEST(hook_error_aborts_and_rolls_back)
{
    amark_html_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_make_emphasis_document();
    amark_node_t *paragraph = test_child(doc, AMARK_NODE_PARAGRAPH);
    test_probe_t emphasis_probe;
    test_probe_t paragraph_probe;

    test_text(paragraph, "later");
    test_probe_init(&emphasis_probe);
    emphasis_probe.enter_text = "<i>";
    emphasis_probe.enter_error = AMARK_ERROR_INVALID_CHILD;
    test_probe_init(&paragraph_probe);
    paragraph_probe.delegate = true;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_set_hook(renderer, test_standard(AMARK_NODE_EMPHASIS),
                                                               test_probe_hook, &emphasis_probe));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_set_hook(renderer, test_standard(AMARK_NODE_PARAGRAPH),
                                                               test_probe_hook, &paragraph_probe));

    test_check_render_fails(renderer, doc, AMARK_ERROR_INVALID_CHILD);
    NAOS_CHECK_UINT_EQ(1, emphasis_probe.enter_count);
    NAOS_CHECK_UINT_EQ(0, emphasis_probe.exit_count);
    NAOS_CHECK_UINT_EQ(1, paragraph_probe.enter_count);
    NAOS_CHECK_UINT_EQ(0, paragraph_probe.exit_count);

    amark_html_renderer_destroy(renderer);
    amark_node_destroy(doc);
}

/* コンテキストの書き込み操作の確認の記録 */
typedef struct test_ops
{
    const char *url; /* write_url に渡す URL */
    size_t count;
} test_ops_t;

/*
 * コンテキストの各書き込み操作を順に呼び、戻り値を確かめるフック: そのままの出力、空のスライス、不正な
 * スライス、エスケープ出力、URL 出力、行頭保証
 */
static amark_error_t test_ops_hook(amark_html_context_t *ctx, const amark_node_t *node, amark_node_iter_event_t event,
                                   void *user_data)
{
    test_ops_t *ops = (test_ops_t *)user_data;
    amark_slice_t bad;

    (void)node;
    (void)event;

    ops->count++;
    bad.data = NULL;
    bad.len = 3;

    /* 描画前からあった内容は行頭保証の判定に使わない */
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_context_ensure_newline(ctx));

    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_context_write(ctx, amark_slice_from_cstr("<r&>")));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_context_write(ctx, amark_slice_make(NULL, 0)));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_html_context_write(ctx, bad));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_context_ensure_newline(ctx));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_context_ensure_newline(ctx));

    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_context_write_escaped(ctx, amark_slice_from_cstr("a<&>\"'")));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_context_write_escaped(ctx, amark_slice_make(NULL, 0)));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_html_context_write_escaped(ctx, bad));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_context_write(ctx, amark_slice_from_cstr("|")));

    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_context_write_url(ctx, amark_slice_from_cstr("a b&'")));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_context_write(ctx, amark_slice_from_cstr("|")));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_context_write_url(ctx, amark_slice_from_cstr(ops->url)));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_context_write_url(ctx, amark_slice_make(NULL, 0)));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_html_context_write_url(ctx, bad));

    return amark_html_context_ensure_newline(ctx);
}

/*
 * コンテキストのそのままの出力、エスケープ出力、安全性の設定を適用した URL 出力（危険な URL は既定で
 * 何も出さず、許可すれば符号化して出す）、行頭保証（この描画の出力だけを見る）を確かめる。NULL の
 * コンテキストは拒否する（11.5）
 */
NAOS_TEST(context_write_operations)
{
    amark_html_renderer_t *renderer = test_renderer();
    amark_html_renderer_t *permissive = NULL;
    amark_html_options_t opts;
    amark_node_t *doc = test_document();
    const amark_node_kind_t *kind = test_standard(AMARK_NODE_THEMATIC_BREAK);
    amark_buffer_t out;
    test_ops_t ops;

    amark_html_options_init(&opts);
    opts.allow_dangerous_urls = true;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_create(&opts, &permissive));
    (void)test_child(doc, AMARK_NODE_THEMATIC_BREAK);

    memset(&ops, 0, sizeof(ops));
    ops.url = "javascript:x";
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_set_hook(renderer, kind, test_ops_hook, &ops));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_set_hook(permissive, kind, test_ops_hook, &ops));

    amark_buffer_init(&out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&out, "keep"));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_renderer_render(renderer, doc, &out));
    test_check_out(&out, "keep<r&>\na&lt;&amp;&gt;&quot;'|a%20b&amp;&#x27;|\n");
    amark_buffer_deinit(&out);

    amark_buffer_init(&out);
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_renderer_render(permissive, doc, &out));
    test_check_out(&out, "<r&>\na&lt;&amp;&gt;&quot;'|a%20b&amp;&#x27;|javascript:x\n");
    amark_buffer_deinit(&out);
    NAOS_CHECK_UINT_EQ(2, ops.count);

    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_html_context_write(NULL, amark_slice_from_cstr("x")));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_html_context_write_escaped(NULL, amark_slice_from_cstr("x")));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_html_context_write_url(NULL, amark_slice_from_cstr("x")));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_html_context_ensure_newline(NULL));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_html_context_render_default(NULL));
    amark_html_context_skip_children(NULL);

    amark_html_renderer_destroy(permissive);
    amark_html_renderer_destroy(renderer);
    amark_node_destroy(doc);
}

/* 設定の参照の確認の記録 */
typedef struct test_options_seen
{
    amark_html_options_t opts; /* 参照した設定の写し */
    size_t count;
} test_options_seen_t;

/* 描画に使っている設定を写すフック */
static amark_error_t test_options_hook(amark_html_context_t *ctx, const amark_node_t *node,
                                       amark_node_iter_event_t event, void *user_data)
{
    test_options_seen_t *seen = (test_options_seen_t *)user_data;
    const amark_html_options_t *opts = amark_html_context_get_options(ctx);

    (void)node;
    (void)event;

    seen->count++;
    NAOS_CHECK_NOT_NULL(opts);
    if (opts != NULL)
    {
        seen->opts = *opts;
    }

    return AMARK_OK;
}

/* フックは描画に使っている設定（レンダラの生成時の設定の写し）を参照できる。NULL は NULL（11.5） */
NAOS_TEST(context_get_options)
{
    amark_html_renderer_t *renderer = NULL;
    amark_html_options_t opts;
    amark_node_t *doc = test_document();
    test_options_seen_t seen;
    amark_buffer_t out;

    amark_html_options_init(&opts);
    opts.allow_raw_html = true;
    opts.softbreak = AMARK_HTML_SOFTBREAK_HARDBREAK;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_create(&opts, &renderer));
    amark_html_options_init(&opts);
    (void)test_child(doc, AMARK_NODE_THEMATIC_BREAK);

    memset(&seen, 0, sizeof(seen));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_set_hook(renderer, test_standard(AMARK_NODE_THEMATIC_BREAK),
                                                               test_options_hook, &seen));
    amark_buffer_init(&out);
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_renderer_render(renderer, doc, &out));
    amark_buffer_deinit(&out);

    NAOS_CHECK_UINT_EQ(1, seen.count);
    NAOS_CHECK_TRUE(seen.opts.allow_raw_html);
    NAOS_CHECK_FALSE(seen.opts.allow_dangerous_urls);
    NAOS_CHECK_INT_EQ(AMARK_HTML_SOFTBREAK_HARDBREAK, seen.opts.softbreak);
    NAOS_CHECK_NULL(amark_html_context_get_options(NULL));

    amark_html_renderer_destroy(renderer);
    amark_node_destroy(doc);
}

/* 文書シナリオの callout のフック: 子を <aside class="callout"> で囲む（user_data は未使用） */
static amark_error_t test_callout_hook(amark_html_context_t *ctx, const amark_node_t *node,
                                       amark_node_iter_event_t event, void *user_data)
{
    amark_error_t error;

    (void)node;
    (void)user_data;

    error = amark_html_context_ensure_newline(ctx);
    if (error != AMARK_OK)
    {
        return error;
    }

    if (event == AMARK_NODE_ITER_ENTER)
    {
        return test_write(ctx, "<aside class=\"callout\">\n");
    }

    return test_write(ctx, "</aside>\n");
}

/* 文書シナリオの badge（葉）のフック: 利用者データの文字列をエスケープして <span> で出す */
static amark_error_t test_badge_hook(amark_html_context_t *ctx, const amark_node_t *node, amark_node_iter_event_t event,
                                     void *user_data)
{
    amark_error_t error;

    (void)node;
    (void)event;

    error = test_write(ctx, "<span class=\"badge\">");
    if (error != AMARK_OK)
    {
        return error;
    }

    error = amark_html_context_write_escaped(ctx, amark_slice_from_cstr((const char *)user_data));
    if (error != AMARK_OK)
    {
        return error;
    }

    return test_write(ctx, "</span>");
}

/*
 * 文書シナリオの link の上書き: URL が "https:" で始まるときは class を付けた自前のマークアップを出し、
 * それ以外は組み込みの出力へ委譲する（user_data は呼び出し回数を数える size_t）
 */
static amark_error_t test_external_link_hook(amark_html_context_t *ctx, const amark_node_t *node,
                                             amark_node_iter_event_t event, void *user_data)
{
    static const char prefix[] = "https:";
    amark_slice_t url = amark_node_get_url(node);
    amark_error_t error;

    (*(size_t *)user_data)++;

    if ((url.len < (sizeof(prefix) - 1)) || (memcmp(url.data, prefix, sizeof(prefix) - 1) != 0))
    {
        return amark_html_context_render_default(ctx);
    }

    if (event == AMARK_NODE_ITER_EXIT)
    {
        return test_write(ctx, "</a>");
    }

    error = test_write(ctx, "<a class=\"external\" href=\"");
    if (error != AMARK_OK)
    {
        return error;
    }

    error = amark_html_context_write_url(ctx, url);
    if (error != AMARK_OK)
    {
        return error;
    }

    return test_write(ctx, "\">");
}

/*
 * 文書シナリオの文書を手組みする: callout の中の段落に外部リンクと badge、続く段落に内部リンク
 */
static amark_node_t *test_make_callout_document(const amark_node_kind_t *callout, const amark_node_kind_t *badge)
{
    amark_node_t *doc = test_document();
    amark_node_t *box = test_kind_child(doc, callout);
    amark_node_t *paragraph = test_child(box, AMARK_NODE_PARAGRAPH);
    amark_node_t *link = test_tree_link(AMARK_NODE_LINK, "https://example.com/a b", "T&");

    test_text(paragraph, "See ");
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, link));
    test_text(link, "docs");
    (void)test_kind_child(paragraph, badge);
    test_text(paragraph, ".");

    paragraph = test_child(doc, AMARK_NODE_PARAGRAPH);
    link = test_tree_link(AMARK_NODE_LINK, "/local", "");
    NAOS_REQUIRE_NOT_NULL(test_tree_add(paragraph, link));
    test_text(link, "home");

    return doc;
}

/*
 * 文書シナリオ: レジストリに拡張ブロック種別 callout と拡張インライン種別 badge（葉）を登録し、両方を
 * 含む文書を手組みする。(1) 登録で得た callout のハンドルと、名前による検索で得た badge のハンドルに
 * フックを登録したレンダラは拡張の出力を使う。(2) 標準の link だけを上書きし、URL により組み込みへ委譲
 * するレンダラは、拡張種別を透過して子だけを出す。パーサを使わず種別ハンドルだけで結び付き、木・
 * レンダラ・レジストリの破棄後に生存ブロックが残らない（10.1、10.2、10.3、10.8、11.6）
 */
NAOS_TEST(extension_document_scenario)
{
    static const char extended[] = "<aside class=\"callout\">\n"
                                   "<p>See <a href=\"https://example.com/a%20b\" title=\"T&amp;\">docs</a>"
                                   "<span class=\"badge\">new &amp; hot</span>.</p>\n"
                                   "</aside>\n"
                                   "<p><a href=\"/local\">home</a></p>\n";
    static const char overridden[] = "<p>See <a class=\"external\" href=\"https://example.com/a%20b\">docs</a>.</p>\n"
                                     "<p><a href=\"/local\">home</a></p>\n";
    amark_node_registry_t *registry = NULL;
    const amark_node_kind_t *callout = NULL;
    const amark_node_kind_t *badge = NULL;
    const amark_node_kind_t *found = NULL;
    amark_html_renderer_t *extension = NULL;
    amark_html_renderer_t *linker = NULL;
    amark_node_t *doc = NULL;
    size_t link_calls = 0;

    test_allocator_install();
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_create(&registry));
    callout = test_add_kind(registry, "callout", AMARK_NODE_CATEGORY_BLOCK, AMARK_NODE_CONTENT_BLOCKS);
    badge = test_add_kind(registry, "badge", AMARK_NODE_CATEGORY_INLINE, AMARK_NODE_CONTENT_NONE);
    found = amark_node_registry_find(registry, amark_slice_from_cstr("badge"));
    NAOS_CHECK_PTR_EQ(badge, found);
    doc = test_make_callout_document(callout, badge);

    extension = test_renderer();
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_set_hook(extension, callout, test_callout_hook, NULL));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_set_hook(extension, found, test_badge_hook, "new & hot"));
    test_check_render(extension, doc, extended);

    linker = test_renderer();
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_set_hook(linker, test_standard(AMARK_NODE_LINK),
                                                               test_external_link_hook, &link_calls));
    test_check_render(linker, doc, overridden);
    NAOS_CHECK_UINT_EQ(4, link_calls);

    /* 片方の描画は他方の登録に影響されず、同じ設定を再利用できる */
    test_check_render(extension, doc, extended);

    amark_html_renderer_destroy(linker);
    amark_html_renderer_destroy(extension);
    amark_node_destroy(doc);
    amark_node_registry_destroy(registry);
    NAOS_CHECK_UINT_EQ(0, test_allocator_stats().live);
}

/* clang-format off */
NAOS_SUITE(html_hook,
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(extension_hooks_are_called_per_event),
    NAOS_ADD_TEST(standard_hook_overrides_replaces_and_unsets),
    NAOS_ADD_TEST(extension_hook_unset_restores_transparency),
    NAOS_ADD_TEST(set_hook_rejects_null_arguments),
    NAOS_ADD_TEST(hook_receives_user_data_node_and_event),
    NAOS_ADD_TEST(set_hook_allocation_failure_keeps_table),
    NAOS_ADD_TEST(skip_children_visits_exit_once),
    NAOS_ADD_TEST(skip_children_exit_error_aborts),
    NAOS_ADD_TEST(image_default_then_exit_hook),
    NAOS_ADD_TEST(alt_does_not_call_hooks),
    NAOS_ADD_TEST(render_default_delegates_current_event),
    NAOS_ADD_TEST(render_default_twice_outputs_twice),
    NAOS_ADD_TEST(unregistered_extension_is_transparent),
    NAOS_ADD_TEST(hook_error_aborts_and_rolls_back),
    NAOS_ADD_TEST(context_write_operations),
    NAOS_ADD_TEST(context_get_options),
    NAOS_ADD_TEST(extension_document_scenario)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(html_hook)
)
/* clang-format on */
