/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * Markdown レンダラのフックのテスト。拡張種別へのフックの追加（子を取る種別は ENTER / EXIT の 2 回、葉は 1 回）、
 * 標準種別の上書き・置き換え・解除、空の種別の拒否、利用者データの受け渡し、子の省略（省略したノードの EXIT で
 * フックがちょうど 1 回呼ばれ、フレームとプレフィックスが釣り合うこと、フックがリストの子を省略しても後続の
 * リストの記号が記録から決まること）、組み込みの出力への委譲（項目と強調、拡張種別は区切りだけ）、未登録の
 * 拡張ブロック・インラインの透過と区切り、フックのエラーでの中止と出力先の巻き戻し、コンテキストの各操作
 * （そのまま・エスケープ・リンク先・title の出力、行頭保証、空行保証、プレフィックスの追加と削除、設定の参照）、
 * プレフィックスがノードを出ると自動で戻ること、積んでいない段の削除と改行を含むプレフィックスのエラーを確かめる。
 * テキストのエスケープの追加（登録した文字の前置、判定関数の引数、組み込みのエスケープとの重複の回避、引数の検査、
 * 確保の失敗で登録が変わらないこと、登録のないレンダラの出力が変わらないこと）と、フックが始めるバイトのエスケープと
 * 1 行に収める範囲（範囲の中のすべての出力への適用、範囲の外の出力が変わらないこと、入れ子の範囲で外側が保たれる
 * こと、葉の範囲の終わり、折り返しの抑止、強調の計画との整合、引数の検査、確保しないこと、描画をまたがないこと）も
 * 確かめる。強調のスコープの種別（R-M4）の設定で、フックの内容の中の強調が独立したスコープとして計画・検証される
 * こと（内容の端は句読点、外側から見たノードは不透明、リンクの中と画像の説明の中の引き継ぎ）、設定しない・解除した
 * 種別とフックのない種別の出力が変わらないこと、引数の検査と確保の失敗で設定が変わらないことも確かめる。
 * パーサを使わず、node-tree のレジストリの種別ハンドルだけでフックを結び付ける。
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
#include <stdint.h>
#include <string.h>

/* フックが返す独自のエラー（中止の確認用。foundation の任意のコードでよい） */
#define TEST_HOOK_ERROR AMARK_ERROR_OVERFLOW

/*
 * 汎用のテスト用フックの振る舞いと呼び出しの記録（フックの利用者データ）。ENTER では、要求があれば子の
 * 省略と組み込みへの委譲をしてから enter_text を書き、enter_error を返す。EXIT では exit_text を書いて
 * から、要求があれば組み込みへ委譲し、exit_error を返す。block なら各文字列の前後で行頭を保証する
 */
typedef struct test_probe
{
    const char *enter_text;    /* ENTER で書く文字列（NULL は書かない） */
    const char *exit_text;     /* EXIT で書く文字列（NULL は書かない） */
    const char *prefix;        /* ENTER で積むプレフィックス（NULL は積まない） */
    bool block;                /* 文字列の前後で行頭を保証する */
    bool skip;                 /* ENTER で子の省略を要求する */
    bool skip_on_exit;         /* EXIT でも子の省略を要求する（無視される） */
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

/* text（NULL は何もしない）をそのまま出力する。block なら前後で行頭を保証する */
static amark_error_t test_write(amark_markdown_context_t *ctx, const char *text, bool block)
{
    amark_error_t error;

    if (text == NULL)
    {
        return AMARK_OK;
    }

    if (block)
    {
        error = amark_markdown_context_ensure_newline(ctx);
        if (error != AMARK_OK)
        {
            return error;
        }
    }

    error = amark_markdown_context_write(ctx, amark_slice_from_cstr(text));
    if ((error != AMARK_OK) || !block)
    {
        return error;
    }

    return amark_markdown_context_ensure_newline(ctx);
}

/* 汎用のテスト用フック（user_data は test_probe_t） */
static amark_error_t test_probe_hook(amark_markdown_context_t *ctx, const amark_node_t *node,
                                     amark_node_iter_event_t event, void *user_data)
{
    test_probe_t *probe = (test_probe_t *)user_data;
    amark_error_t error;

    (void)node;

    if (event == AMARK_NODE_ITER_ENTER)
    {
        probe->enter_count++;

        if (probe->skip)
        {
            amark_markdown_context_skip_children(ctx);
        }

        if (probe->delegate)
        {
            error = amark_markdown_context_render_default(ctx);
            if (error != AMARK_OK)
            {
                return error;
            }
        }

        if (probe->prefix != NULL)
        {
            error = amark_markdown_context_push_prefix(ctx, amark_slice_from_cstr(probe->prefix));
            if (error != AMARK_OK)
            {
                return error;
            }
        }

        error = test_write(ctx, probe->enter_text, probe->block);
        if (error != AMARK_OK)
        {
            return error;
        }

        return probe->enter_error;
    }

    probe->exit_count++;

    if (probe->skip_on_exit)
    {
        amark_markdown_context_skip_children(ctx);
    }

    error = test_write(ctx, probe->exit_text, probe->block);
    if (error != AMARK_OK)
    {
        return error;
    }

    if (probe->delegate)
    {
        error = amark_markdown_context_render_default(ctx);
        if (error != AMARK_OK)
        {
            return error;
        }
    }

    return probe->exit_error;
}

/* 受け取った利用者データと引数を test_last_record に記録するフック（何も出力しない） */
static amark_error_t test_record_hook(amark_markdown_context_t *ctx, const amark_node_t *node,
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

/* text だけを持つ段落を parent の末尾に加えて段落を返す */
static amark_node_t *test_paragraph(amark_node_t *parent, const char *text)
{
    amark_node_t *paragraph = test_child(parent, AMARK_NODE_PARAGRAPH);

    test_text(paragraph, text);

    return paragraph;
}

/* 種類 type、tight のリストを parent の末尾に加えて返す */
static amark_node_t *test_list(amark_node_t *parent, amark_node_list_type_t type)
{
    amark_node_t *list = test_child(parent, AMARK_NODE_LIST);

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_list_type(list, type));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_list_tight(list, true));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_list_start(list, 1));

    return list;
}

/* 段落 text だけを持つ項目（text が NULL なら子のない項目）を list の末尾に加えて項目を返す */
static amark_node_t *test_item(amark_node_t *list, const char *text)
{
    amark_node_t *item = test_child(list, AMARK_NODE_ITEM);

    if (text != NULL)
    {
        (void)test_paragraph(item, text);
    }

    return item;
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
    amark_node_t *paragraph = test_paragraph(doc, "a");
    amark_node_t *emphasis = test_child(paragraph, AMARK_NODE_EMPHASIS);

    test_text(emphasis, "b");

    return doc;
}

/* 既定の設定のレンダラを作る */
static amark_markdown_renderer_t *test_renderer(void)
{
    amark_markdown_renderer_t *renderer = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_create(NULL, &renderer));
    NAOS_REQUIRE_NOT_NULL(renderer);

    return renderer;
}

/* out の内容が expected と一致することを確かめる */
static void test_check_out(const amark_buffer_t *out, const char *expected)
{
    NAOS_CHECK_MEM_EQ(expected, strlen(expected), out->data, out->len);
}

/* renderer で root を空のバッファへ描画し、expected と一致することを確かめる */
static void test_check_render(const amark_markdown_renderer_t *renderer, const amark_node_t *root, const char *expected)
{
    amark_buffer_t out;

    amark_buffer_init(&out);
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_renderer_render(renderer, root, &out));
    test_check_out(&out, expected);
    amark_buffer_deinit(&out);
}

/*
 * renderer で root を "keep" を持つバッファへ描画し、error で失敗して出力先が "keep" に戻ることを
 * 確かめる（11.9、12.3）
 */
static void test_check_render_fails(const amark_markdown_renderer_t *renderer, const amark_node_t *root,
                                    amark_error_t error)
{
    amark_buffer_t out;

    amark_buffer_init(&out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&out, "keep"));
    NAOS_CHECK_INT_EQ(error, amark_markdown_renderer_render(renderer, root, &out));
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
    amark_markdown_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_document();
    amark_node_t *node = NULL;
    test_probe_t box_probe;
    test_probe_t pin_probe;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_create(&registry));
    box = test_add_kind(registry, "box", AMARK_NODE_CATEGORY_BLOCK, AMARK_NODE_CONTENT_BLOCKS);
    pin = test_add_kind(registry, "pin", AMARK_NODE_CATEGORY_INLINE, AMARK_NODE_CONTENT_NONE);

    node = test_kind_child(test_kind_child(doc, box), box);
    node = test_paragraph(node, "a");
    (void)test_kind_child(node, pin);
    test_text(node, "b");

    test_probe_init(&box_probe);
    box_probe.enter_text = ":::";
    box_probe.exit_text = ";;;";
    box_probe.block = true;
    test_probe_init(&pin_probe);
    pin_probe.enter_text = "{pin}";
    pin_probe.exit_text = "{never}";
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, box, test_probe_hook, &box_probe));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, pin, test_probe_hook, &pin_probe));

    test_check_render(renderer, doc, ":::\n:::\na{pin}b\n;;;\n;;;\n");
    NAOS_CHECK_UINT_EQ(2, box_probe.enter_count);
    NAOS_CHECK_UINT_EQ(2, box_probe.exit_count);
    NAOS_CHECK_UINT_EQ(1, pin_probe.enter_count);
    NAOS_CHECK_UINT_EQ(0, pin_probe.exit_count);

    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
    amark_node_registry_destroy(registry);
}

/*
 * 標準種別へのフックは組み込みの出力を置き換え、再登録は後のフックで置き換え、解除（NULL）で組み込みの
 * 出力に戻る。未登録の種別の解除は何もせず成功する（10.2、10.4、10.5）
 */
NAOS_TEST(standard_hook_overrides_replaces_and_unsets)
{
    amark_markdown_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_make_emphasis_document();
    const amark_node_kind_t *emphasis = test_standard(AMARK_NODE_EMPHASIS);
    test_probe_t first;
    test_probe_t second;

    test_probe_init(&first);
    first.enter_text = "<i>";
    first.exit_text = "</i>";
    test_probe_init(&second);
    second.enter_text = "{";
    second.exit_text = "}";

    test_check_render(renderer, doc, "a*b*\n");

    NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, emphasis, test_probe_hook, &first));
    test_check_render(renderer, doc, "a<i>b</i>\n");

    NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, emphasis, test_probe_hook, &second));
    test_check_render(renderer, doc, "a{b}\n");
    NAOS_CHECK_UINT_EQ(1, first.enter_count);
    NAOS_CHECK_UINT_EQ(1, first.exit_count);
    NAOS_CHECK_UINT_EQ(1, second.enter_count);
    NAOS_CHECK_UINT_EQ(1, second.exit_count);

    NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, emphasis, NULL, &second));
    test_check_render(renderer, doc, "a*b*\n");
    NAOS_CHECK_UINT_EQ(1, second.enter_count);

    NAOS_CHECK_INT_EQ(AMARK_OK,
                      amark_markdown_renderer_set_hook(renderer, test_standard(AMARK_NODE_STRONG), NULL, NULL));
    test_check_render(renderer, doc, "a*b*\n");

    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
}

/* 拡張種別のフックの解除で、自身を出さず子を出力する既定の扱いに戻る（10.5、11.8） */
NAOS_TEST(extension_hook_unset_restores_transparency)
{
    amark_node_registry_t *registry = NULL;
    const amark_node_kind_t *box = NULL;
    amark_markdown_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_document();
    test_probe_t probe;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_create(&registry));
    box = test_add_kind(registry, "box", AMARK_NODE_CATEGORY_BLOCK, AMARK_NODE_CONTENT_BLOCKS);
    (void)test_paragraph(test_kind_child(doc, box), "in");

    test_probe_init(&probe);
    probe.enter_text = ":::";
    probe.exit_text = ":::";
    probe.block = true;
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, box, test_probe_hook, &probe));
    test_check_render(renderer, doc, ":::\nin\n:::\n");

    NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, box, NULL, NULL));
    test_check_render(renderer, doc, "in\n");
    NAOS_CHECK_UINT_EQ(1, probe.enter_count);

    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
    amark_node_registry_destroy(registry);
}

/* 種別（またはレンダラ）が NULL なら AMARK_ERROR_INVALID_ARGUMENT を返し、登録内容を変えない（10.7） */
NAOS_TEST(set_hook_rejects_null_kind)
{
    amark_markdown_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_make_emphasis_document();
    const amark_node_kind_t *emphasis = test_standard(AMARK_NODE_EMPHASIS);
    test_probe_t probe;
    test_probe_t other;

    test_probe_init(&probe);
    probe.enter_text = "<i>";
    probe.exit_text = "</i>";
    test_probe_init(&other);
    other.enter_text = "<x>";
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, emphasis, test_probe_hook, &probe));

    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_markdown_renderer_set_hook(renderer, NULL, test_probe_hook, &other));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_markdown_renderer_set_hook(renderer, NULL, NULL, NULL));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_markdown_renderer_set_hook(NULL, emphasis, test_probe_hook, &other));

    test_check_render(renderer, doc, "a<i>b</i>\n");
    NAOS_CHECK_UINT_EQ(0, other.enter_count);

    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
}

/* 登録時の利用者データ・ノード・イベントが、呼び出しのたびにそのまま渡る。置き換えで新しい利用者データになる（10.6） */
NAOS_TEST(hook_receives_user_data_node_and_event)
{
    static int first_data;
    static int second_data;
    amark_markdown_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_document();
    amark_node_t *rule = test_child(doc, AMARK_NODE_THEMATIC_BREAK);
    const amark_node_kind_t *kind = test_standard(AMARK_NODE_THEMATIC_BREAK);

    memset(&test_last_record, 0, sizeof(test_last_record));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, kind, test_record_hook, &first_data));
    test_check_render(renderer, doc, "");
    NAOS_CHECK_UINT_EQ(1, test_last_record.count);
    NAOS_CHECK_PTR_EQ(&first_data, test_last_record.user_data);
    NAOS_CHECK_PTR_EQ(rule, test_last_record.node);
    NAOS_CHECK_INT_EQ(AMARK_NODE_ITER_ENTER, test_last_record.event);

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, kind, test_record_hook, &second_data));
    test_check_render(renderer, doc, "");
    NAOS_CHECK_UINT_EQ(2, test_last_record.count);
    NAOS_CHECK_PTR_EQ(&second_data, test_last_record.user_data);

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, kind, test_record_hook, NULL));
    test_check_render(renderer, doc, "");
    NAOS_CHECK_UINT_EQ(3, test_last_record.count);
    NAOS_CHECK_NULL(test_last_record.user_data);

    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
}

/*
 * ENTER で子の省略を要求したノードは、子孫のフックが呼ばれず、同じノードの EXIT でフックがちょうど 1 回
 * 呼ばれる。上流の走査駆動部が同じノードの EXIT を 1 回訪問するため、ENTER で積んだプレフィックスはその EXIT で
 * 戻り（後の段落に付かない）、フレームも釣り合う（後の兄弟のリストの記号と強調が通常どおり）。葉での要求と
 * EXIT での要求は効果を持たない。NULL は何もしない（11.3、11.6）
 */
NAOS_TEST(skip_children_visits_exit_once)
{
    amark_node_registry_t *registry = NULL;
    const amark_node_kind_t *box = NULL;
    const amark_node_kind_t *pin = NULL;
    amark_markdown_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_document();
    amark_node_t *node = NULL;
    amark_node_t *paragraph = NULL;
    test_probe_t box_probe;
    test_probe_t pin_probe;
    test_probe_t text_probe;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_create(&registry));
    box = test_add_kind(registry, "box", AMARK_NODE_CATEGORY_BLOCK, AMARK_NODE_CONTENT_BLOCKS);
    pin = test_add_kind(registry, "pin", AMARK_NODE_CATEGORY_INLINE, AMARK_NODE_CONTENT_NONE);

    (void)test_item(test_list(doc, AMARK_NODE_LIST_BULLET), "l");
    node = test_kind_child(doc, box);
    (void)test_paragraph(test_kind_child(node, box), "hidden");
    (void)test_paragraph(node, "hidden");
    (void)test_item(test_list(doc, AMARK_NODE_LIST_BULLET), "m");
    paragraph = test_paragraph(doc, "after");
    (void)test_kind_child(paragraph, pin);
    node = test_child(paragraph, AMARK_NODE_EMPHASIS);
    test_text(node, "e");

    test_probe_init(&box_probe);
    box_probe.enter_text = "box";
    box_probe.exit_text = "end";
    box_probe.prefix = "| ";
    box_probe.block = true;
    box_probe.skip = true;
    box_probe.skip_on_exit = true;
    test_probe_init(&pin_probe);
    pin_probe.enter_text = "{pin}";
    pin_probe.skip = true;
    test_probe_init(&text_probe);
    text_probe.delegate = true;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, box, test_probe_hook, &box_probe));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, pin, test_probe_hook, &pin_probe));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, test_standard(AMARK_NODE_TEXT),
                                                                   test_probe_hook, &text_probe));

    /*
     * 外側の box だけが呼ばれ、内側の box と hidden の text は呼ばれない。box の前の区切りはフックが担う（行頭保証
     * だけ）。box を出るとプレフィックスが戻り、後のリスト・段落・強調は通常どおり
     */
    test_check_render(renderer, doc, "- l\n| box\n| end\n\n- m\n\nafter{pin}*e*\n");
    NAOS_CHECK_UINT_EQ(1, box_probe.enter_count);
    NAOS_CHECK_UINT_EQ(1, box_probe.exit_count);
    NAOS_CHECK_UINT_EQ(1, pin_probe.enter_count);
    NAOS_CHECK_UINT_EQ(0, pin_probe.exit_count);
    NAOS_CHECK_UINT_EQ(4, text_probe.enter_count);
    NAOS_CHECK_UINT_EQ(0, text_probe.exit_count);

    /* NULL のコンテキストへの要求は何もしない */
    amark_markdown_context_skip_children(NULL);

    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
    amark_node_registry_destroy(registry);
}

/* 子を省略したノードの EXIT のフックのエラーで描画が中止され、出力先が呼び出し前に戻る（11.3、11.9、12.3） */
NAOS_TEST(skip_children_exit_error_aborts)
{
    amark_node_registry_t *registry = NULL;
    const amark_node_kind_t *box = NULL;
    amark_markdown_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_document();
    test_probe_t probe;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_create(&registry));
    box = test_add_kind(registry, "box", AMARK_NODE_CATEGORY_BLOCK, AMARK_NODE_CONTENT_BLOCKS);
    (void)test_paragraph(doc, "before");
    (void)test_paragraph(test_kind_child(doc, box), "hidden");
    (void)test_paragraph(doc, "after");

    test_probe_init(&probe);
    probe.enter_text = "box";
    probe.exit_text = "end";
    probe.block = true;
    probe.skip = true;
    probe.exit_error = TEST_HOOK_ERROR;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, box, test_probe_hook, &probe));

    test_check_render_fails(renderer, doc, TEST_HOOK_ERROR);
    NAOS_CHECK_UINT_EQ(1, probe.enter_count);
    NAOS_CHECK_UINT_EQ(1, probe.exit_count);

    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
    amark_node_registry_destroy(registry);
}

/* リストのフック: user_data のノードだけ子を省略して "\nB" を書き、他のリストは組み込みに委譲する */
static amark_error_t test_skip_one_list_hook(amark_markdown_context_t *ctx, const amark_node_t *node,
                                             amark_node_iter_event_t event, void *user_data)
{
    if (node != (const amark_node_t *)user_data)
    {
        return amark_markdown_context_render_default(ctx);
    }

    if (event == AMARK_NODE_ITER_EXIT)
    {
        return AMARK_OK;
    }

    amark_markdown_context_skip_children(ctx);
    return amark_markdown_context_write(ctx, amark_slice_from_cstr("\nB"));
}

/*
 * フックがリストの子を省略して組み込みの記号を決めなかった場合も、そのリストの記号は親のフレームの記録から
 * 決まり、後の兄弟のリストの記号は記録から順に決まる（木から求め直さない）。区切り線を避けて替えた記号
 * （`- *` の `*`）の後では、木から求めると記号が異なる（3.6、3.3 の申し送り、13.2）
 */
NAOS_TEST(skipped_list_keeps_sibling_marks)
{
    amark_markdown_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_document();
    amark_node_t *outer = test_item(test_list(doc, AMARK_NODE_LIST_BULLET), NULL);
    amark_node_t *skipped = NULL;

    (void)test_item(test_list(outer, AMARK_NODE_LIST_BULLET), NULL);
    skipped = test_list(outer, AMARK_NODE_LIST_BULLET);
    (void)test_item(skipped, "hidden");
    (void)test_item(test_list(outer, AMARK_NODE_LIST_BULLET), "c");

    test_check_render(renderer, doc, "- *\n  - hidden\n  * c\n");

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, test_standard(AMARK_NODE_LIST),
                                                                   test_skip_one_list_hook, skipped));
    test_check_render(renderer, doc, "- *\n  B\n  * c\n");
    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
}

/*
 * 組み込みの出力への委譲: 項目のフックは ENTER で組み込みの印とプレフィックスを書いた後に自身の内容を足せ、
 * 強調のフックは ENTER / EXIT とも委譲すると組み込みと同じ出力になる。拡張ブロック種別の委譲は区切りだけを
 * 行い、拡張インライン種別の委譲は何も出力しない（11.4、11.8）
 */
NAOS_TEST(render_default_delegates_current_event)
{
    amark_node_registry_t *registry = NULL;
    const amark_node_kind_t *box = NULL;
    const amark_node_kind_t *span = NULL;
    amark_markdown_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_document();
    amark_node_t *list = test_list(doc, AMARK_NODE_LIST_BULLET);
    amark_node_t *item = test_item(list, "a");
    amark_node_t *paragraph = NULL;
    test_probe_t item_probe;
    test_probe_t emphasis_probe;
    test_probe_t box_probe;
    test_probe_t span_probe;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_create(&registry));
    box = test_add_kind(registry, "box", AMARK_NODE_CATEGORY_BLOCK, AMARK_NODE_CONTENT_BLOCKS);
    span = test_add_kind(registry, "span", AMARK_NODE_CATEGORY_INLINE, AMARK_NODE_CONTENT_INLINES);

    /* 項目 a の 2 行目、項目 b の強調、箇条書きの後の拡張ブロックとその中の拡張インライン */
    (void)test_paragraph(item, "a2");
    paragraph = test_paragraph(test_item(list, NULL), "b");
    test_text(test_child(paragraph, AMARK_NODE_EMPHASIS), "em");
    paragraph = test_paragraph(test_kind_child(doc, box), "x");
    test_text(test_kind_child(paragraph, span), "y");

    test_probe_init(&item_probe);
    item_probe.enter_text = "[ ] ";
    item_probe.delegate = true;
    test_probe_init(&emphasis_probe);
    emphasis_probe.delegate = true;
    test_probe_init(&box_probe);
    box_probe.enter_text = ":::";
    box_probe.delegate = true;
    test_probe_init(&span_probe);
    span_probe.delegate = true;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, test_standard(AMARK_NODE_ITEM),
                                                                   test_probe_hook, &item_probe));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, test_standard(AMARK_NODE_EMPHASIS),
                                                                   test_probe_hook, &emphasis_probe));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, box, test_probe_hook, &box_probe));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, span, test_probe_hook, &span_probe));

    test_check_render(renderer, doc, "- [ ] a\n\n  a2\n- [ ] b*em*\n\n:::xy\n");
    NAOS_CHECK_UINT_EQ(2, item_probe.enter_count);
    NAOS_CHECK_UINT_EQ(2, item_probe.exit_count);
    NAOS_CHECK_UINT_EQ(1, emphasis_probe.enter_count);
    NAOS_CHECK_UINT_EQ(1, emphasis_probe.exit_count);
    NAOS_CHECK_UINT_EQ(1, span_probe.enter_count);
    NAOS_CHECK_UINT_EQ(1, span_probe.exit_count);

    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_markdown_context_render_default(NULL));

    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
    amark_node_registry_destroy(registry);
}

/*
 * フックのない拡張種別は自身の記法を出さず子を通常どおり出力し、ブロックの種別では前後のブロックとの区切りを
 * 他のブロックと同じに保つ（11.8）
 */
NAOS_TEST(unregistered_extension_is_transparent)
{
    amark_node_registry_t *registry = NULL;
    const amark_node_kind_t *box = NULL;
    const amark_node_kind_t *span = NULL;
    amark_markdown_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_document();
    amark_node_t *node = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_create(&registry));
    box = test_add_kind(registry, "box", AMARK_NODE_CATEGORY_BLOCK, AMARK_NODE_CONTENT_BLOCKS);
    span = test_add_kind(registry, "span", AMARK_NODE_CATEGORY_INLINE, AMARK_NODE_CONTENT_INLINES);

    (void)test_paragraph(doc, "a");
    node = test_kind_child(doc, box);
    (void)test_paragraph(node, "b");
    (void)test_paragraph(node, "c");
    node = test_paragraph(doc, "x");
    test_text(test_kind_child(node, span), "*y*");
    test_text(node, "z");
    node = test_item(test_list(doc, AMARK_NODE_LIST_BULLET), "i");
    (void)test_paragraph(test_kind_child(node, box), "j");

    test_check_render(renderer, doc, "a\n\nb\n\nc\n\nx\\*y\\*z\n\n- i\n  j\n");

    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
    amark_node_registry_destroy(registry);
}

/*
 * フックのエラーで直ちに描画が中止され、以後のフックは呼ばれず、出力先は呼び出し前の内容に戻る。ENTER で
 * 書いた後のエラー、葉のエラー、プレフィックスの不正な操作のエラーを返した場合も同じ（11.9、12.3）
 */
NAOS_TEST(hook_error_aborts_and_rolls_back)
{
    amark_markdown_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_document();
    amark_node_t *paragraph = test_paragraph(doc, "a");
    test_probe_t paragraph_probe;
    test_probe_t text_probe;

    (void)paragraph;
    (void)test_paragraph(doc, "b");

    test_probe_init(&paragraph_probe);
    paragraph_probe.enter_text = "P";
    paragraph_probe.delegate = true;
    paragraph_probe.enter_error = TEST_HOOK_ERROR;
    test_probe_init(&text_probe);
    text_probe.enter_text = "T";
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, test_standard(AMARK_NODE_PARAGRAPH),
                                                                   test_probe_hook, &paragraph_probe));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, test_standard(AMARK_NODE_TEXT),
                                                                   test_probe_hook, &text_probe));

    test_check_render_fails(renderer, doc, TEST_HOOK_ERROR);
    NAOS_CHECK_UINT_EQ(1, paragraph_probe.enter_count);
    NAOS_CHECK_UINT_EQ(0, paragraph_probe.exit_count);
    NAOS_CHECK_UINT_EQ(0, text_probe.enter_count);

    /* 葉のエラー */
    paragraph_probe.enter_error = AMARK_OK;
    text_probe.enter_error = TEST_HOOK_ERROR;
    test_check_render_fails(renderer, doc, TEST_HOOK_ERROR);
    NAOS_CHECK_UINT_EQ(1, text_probe.enter_count);

    /* 改行を含むプレフィックスのエラー */
    text_probe.enter_error = AMARK_OK;
    text_probe.prefix = "a\nb";
    test_check_render_fails(renderer, doc, AMARK_ERROR_INVALID_ARGUMENT);

    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
}

/* 操作のフックが行う操作 */
typedef enum test_op
{
    TEST_OP_WRITE,
    TEST_OP_WRITE_ESCAPED,
    TEST_OP_WRITE_URL,
    TEST_OP_WRITE_TITLE,
    TEST_OP_ENSURE_NEWLINE,
    TEST_OP_ENSURE_BLANK_LINE,
    TEST_OP_PUSH_PREFIX,
    TEST_OP_POP_PREFIX,
    TEST_OP_POP_UNPUSHED,
    TEST_OP_INVALID_PREFIX,
    TEST_OP_INVALID_SLICE,
    TEST_OP_OPTIONS
} test_op_t;

/* 操作のフックの利用者データ: 行う操作と、各操作の戻り値の記録 */
typedef struct test_ops
{
    test_op_t op;
    amark_error_t results[8];
    size_t count;
    const amark_markdown_options_t *options;
} test_ops_t;

/* 操作の戻り値を記録する */
static void test_ops_note(test_ops_t *ops, amark_error_t error)
{
    if (ops->count < (sizeof(ops->results) / sizeof(ops->results[0])))
    {
        ops->results[ops->count] = error;
    }

    ops->count++;
}

/* s をそのまま書いて戻り値を記録する */
static void test_ops_write(amark_markdown_context_t *ctx, test_ops_t *ops, const char *s)
{
    test_ops_note(ops, amark_markdown_context_write(ctx, amark_slice_from_cstr(s)));
}

/* 葉の拡張インライン種別の操作のフック（user_data は test_ops_t）。各操作の戻り値を記録し、AMARK_OK を返す */
static amark_error_t test_ops_hook(amark_markdown_context_t *ctx, const amark_node_t *node,
                                   amark_node_iter_event_t event, void *user_data)
{
    test_ops_t *ops = (test_ops_t *)user_data;
    amark_slice_t invalid = {NULL, 1};

    (void)node;
    (void)event;

    switch (ops->op)
    {
    case TEST_OP_WRITE:
        test_ops_write(ctx, ops, "1\n2");
        break;

    case TEST_OP_WRITE_ESCAPED:
        test_ops_note(ops, amark_markdown_context_write_escaped(ctx, amark_slice_from_cstr("- *a* [b] <c> #")));
        break;

    case TEST_OP_WRITE_URL:
        test_ops_note(ops, amark_markdown_context_write_url(ctx, amark_slice_from_cstr("a b")));
        test_ops_write(ctx, ops, " ");
        test_ops_note(ops, amark_markdown_context_write_url(ctx, amark_slice_from_cstr("/p(q)")));
        test_ops_write(ctx, ops, " ");
        test_ops_note(ops, amark_markdown_context_write_url(ctx, amark_slice_from_cstr("")));
        break;

    case TEST_OP_WRITE_TITLE:
        test_ops_note(ops, amark_markdown_context_write_title(ctx, amark_slice_from_cstr("a\"b\nc")));
        break;

    case TEST_OP_ENSURE_NEWLINE:
        test_ops_note(ops, amark_markdown_context_ensure_newline(ctx));
        test_ops_write(ctx, ops, "1");
        test_ops_note(ops, amark_markdown_context_ensure_newline(ctx));
        test_ops_note(ops, amark_markdown_context_ensure_newline(ctx));
        test_ops_write(ctx, ops, "2");
        test_ops_note(ops, amark_markdown_context_ensure_newline(ctx));
        break;

    case TEST_OP_ENSURE_BLANK_LINE:
        test_ops_note(ops, amark_markdown_context_ensure_blank_line(ctx));
        test_ops_write(ctx, ops, "1");
        test_ops_note(ops, amark_markdown_context_ensure_blank_line(ctx));
        test_ops_note(ops, amark_markdown_context_ensure_newline(ctx));
        test_ops_write(ctx, ops, "2");
        test_ops_note(ops, amark_markdown_context_ensure_blank_line(ctx));
        break;

    case TEST_OP_PUSH_PREFIX:
        test_ops_note(ops, amark_markdown_context_push_prefix(ctx, amark_slice_from_cstr("| ")));
        test_ops_write(ctx, ops, "1\n2");
        break;

    case TEST_OP_POP_PREFIX:
        test_ops_note(ops, amark_markdown_context_push_prefix(ctx, amark_slice_from_cstr("| ")));
        test_ops_note(ops, amark_markdown_context_push_prefix(ctx, amark_slice_from_cstr("% ")));
        test_ops_note(ops, amark_markdown_context_pop_prefix(ctx));
        test_ops_write(ctx, ops, "1\n2");
        test_ops_note(ops, amark_markdown_context_pop_prefix(ctx));
        test_ops_note(ops, amark_markdown_context_pop_prefix(ctx));
        test_ops_write(ctx, ops, "\n3");
        break;

    case TEST_OP_POP_UNPUSHED:
        test_ops_note(ops, amark_markdown_context_pop_prefix(ctx));
        test_ops_write(ctx, ops, "1\n2");
        break;

    case TEST_OP_INVALID_PREFIX:
        test_ops_note(ops, amark_markdown_context_push_prefix(ctx, amark_slice_from_cstr("| \n")));
        test_ops_note(ops, amark_markdown_context_push_prefix(ctx, invalid));
        test_ops_write(ctx, ops, "1\n2");
        break;

    case TEST_OP_INVALID_SLICE:
        test_ops_note(ops, amark_markdown_context_write(ctx, invalid));
        test_ops_note(ops, amark_markdown_context_write_escaped(ctx, invalid));
        test_ops_note(ops, amark_markdown_context_write_url(ctx, invalid));
        test_ops_note(ops, amark_markdown_context_write_title(ctx, invalid));
        break;

    case TEST_OP_OPTIONS:
        ops->options = amark_markdown_context_get_options(ctx);
        break;
    }

    return AMARK_OK;
}

/* 操作のフックを登録した renderer で root を描画し、expected と一致し、記録した戻り値が results と一致する */
static void test_check_ops(const amark_markdown_renderer_t *renderer, const amark_node_t *root, test_ops_t *ops,
                           test_op_t op, const char *expected, const amark_error_t *results, size_t count)
{
    size_t i;

    ops->op = op;
    ops->count = 0;
    test_check_render(renderer, root, expected);
    NAOS_CHECK_UINT_EQ(count, ops->count);
    for (i = 0; (i < count) && (i < ops->count); ++i)
    {
        NAOS_CHECK_INT_EQ(results[i], ops->results[i]);
    }
}

/*
 * コンテキストの出力の操作: そのままの出力（改行の後にプレフィックス）、text と同じエスケープ、リンク先と
 * title の書式。引数の検査（NULL のコンテキスト、スライスの不変条件違反）（11.5）
 */
NAOS_TEST(context_write_operations)
{
    static const amark_error_t ok3[] = {AMARK_OK, AMARK_OK, AMARK_OK, AMARK_OK, AMARK_OK};
    static const amark_error_t invalid4[] = {AMARK_ERROR_INVALID_ARGUMENT, AMARK_ERROR_INVALID_ARGUMENT,
                                             AMARK_ERROR_INVALID_ARGUMENT, AMARK_ERROR_INVALID_ARGUMENT};
    amark_node_registry_t *registry = NULL;
    const amark_node_kind_t *op = NULL;
    amark_markdown_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_document();
    amark_node_t *paragraph = NULL;
    amark_slice_t empty = {NULL, 0};
    test_ops_t ops;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_create(&registry));
    op = test_add_kind(registry, "op", AMARK_NODE_CATEGORY_INLINE, AMARK_NODE_CONTENT_NONE);
    paragraph = test_paragraph(test_child(doc, AMARK_NODE_BLOCK_QUOTE), "x");
    (void)test_kind_child(paragraph, op);
    test_text(paragraph, "y");

    memset(&ops, 0, sizeof(ops));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, op, test_ops_hook, &ops));

    test_check_ops(renderer, doc, &ops, TEST_OP_WRITE, "> x1\n> 2y\n", ok3, 1);
    test_check_ops(renderer, doc, &ops, TEST_OP_WRITE_ESCAPED, "> x- \\*a\\* \\[b\\] \\<c> #y\n", ok3, 1);
    test_check_ops(renderer, doc, &ops, TEST_OP_WRITE_URL, "> x<a b> /p\\(q\\) <>y\n", ok3, 5);
    test_check_ops(renderer, doc, &ops, TEST_OP_WRITE_TITLE, "> x\"a\\\"b&#10;c\"y\n", ok3, 1);
    test_check_ops(renderer, doc, &ops, TEST_OP_INVALID_SLICE, "> xy\n", invalid4, 4);

    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_markdown_context_write(NULL, empty));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_markdown_context_write_escaped(NULL, empty));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_markdown_context_write_url(NULL, empty));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_markdown_context_write_title(NULL, empty));

    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
    amark_node_registry_destroy(registry);
}

/*
 * write_escaped は行の内容の先頭の記法（`#`、`-`）も組み込みの text と同じにエスケープし、ATX 見出しの中の `#`
 * も組み込みと同じに扱う（11.5）
 */
NAOS_TEST(context_write_escaped_uses_text_context)
{
    amark_node_registry_t *registry = NULL;
    const amark_node_kind_t *op = NULL;
    amark_markdown_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_document();
    amark_node_t *heading = NULL;
    test_ops_t ops;
    static const amark_error_t ok[] = {AMARK_OK, AMARK_OK};

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_create(&registry));
    op = test_add_kind(registry, "op", AMARK_NODE_CATEGORY_INLINE, AMARK_NODE_CONTENT_NONE);
    (void)test_kind_child(test_child(doc, AMARK_NODE_PARAGRAPH), op);
    heading = test_child(doc, AMARK_NODE_HEADING);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_heading_level(heading, 2));
    test_text(heading, "h");
    (void)test_kind_child(heading, op);

    memset(&ops, 0, sizeof(ops));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, op, test_ops_hook, &ops));
    test_check_ops(renderer, doc, &ops, TEST_OP_WRITE_ESCAPED,
                   "\\- \\*a\\* \\[b\\] \\<c> #\n\n## h- \\*a\\* \\[b\\] \\<c> \\#\n", ok, 2);

    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
    amark_node_registry_destroy(registry);
}

/*
 * 行頭保証と空行保証: 内容のある行でだけ改行・空行を保留し、次の内容を書くときにだけ出力して末尾には残さない。
 * 空行保証は何も書いていないとき、印だけの行では何もしない。NULL は AMARK_ERROR_INVALID_ARGUMENT（11.5）
 */
NAOS_TEST(context_ensure_operations)
{
    static const amark_error_t ok[] = {AMARK_OK, AMARK_OK, AMARK_OK, AMARK_OK, AMARK_OK, AMARK_OK};
    amark_node_registry_t *registry = NULL;
    const amark_node_kind_t *op = NULL;
    amark_markdown_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_document();
    amark_node_t *quote_doc = test_document();
    amark_node_t *item_doc = test_document();
    amark_node_t *paragraph = NULL;
    test_ops_t ops;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_create(&registry));
    op = test_add_kind(registry, "op", AMARK_NODE_CATEGORY_INLINE, AMARK_NODE_CONTENT_NONE);

    /* 文書の先頭の段落の最初の出力 */
    (void)test_kind_child(test_child(doc, AMARK_NODE_PARAGRAPH), op);

    /* ブロック引用の中の段落 "x" の後 */
    paragraph = test_paragraph(test_child(quote_doc, AMARK_NODE_BLOCK_QUOTE), "x");
    (void)test_kind_child(paragraph, op);

    /* 項目の印だけの行 */
    (void)test_kind_child(
        test_child(test_item(test_list(item_doc, AMARK_NODE_LIST_BULLET), NULL), AMARK_NODE_PARAGRAPH), op);

    memset(&ops, 0, sizeof(ops));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, op, test_ops_hook, &ops));

    test_check_ops(renderer, doc, &ops, TEST_OP_ENSURE_NEWLINE, "1\n2\n", ok, 6);
    test_check_ops(renderer, quote_doc, &ops, TEST_OP_ENSURE_NEWLINE, "> x\n> 1\n> 2\n", ok, 6);
    test_check_ops(renderer, item_doc, &ops, TEST_OP_ENSURE_NEWLINE, "- 1\n  2\n", ok, 6);

    test_check_ops(renderer, doc, &ops, TEST_OP_ENSURE_BLANK_LINE, "1\n\n2\n", ok, 6);
    test_check_ops(renderer, quote_doc, &ops, TEST_OP_ENSURE_BLANK_LINE, "> x\n>\n> 1\n>\n> 2\n", ok, 6);
    test_check_ops(renderer, item_doc, &ops, TEST_OP_ENSURE_BLANK_LINE, "- 1\n\n  2\n", ok, 6);

    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_markdown_context_ensure_newline(NULL));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_markdown_context_ensure_blank_line(NULL));

    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
    amark_node_destroy(quote_doc);
    amark_node_destroy(item_doc);
    amark_node_registry_destroy(registry);
}

/*
 * プレフィックスの追加と削除: 追加した段は以後に始まる行に付き、葉の種別ではフックの呼び出しの後に自動で
 * 取り除かれる。現在のノードで積んだ段だけを削除でき、積んでいない段（親のブロック引用の段を含む）の削除は
 * プレフィックスを変えず AMARK_ERROR_INVALID_STATE。改行を含むプレフィックスとスライスの不変条件違反は
 * AMARK_ERROR_INVALID_ARGUMENT でプレフィックスを変えない（11.5、11.6、11.7）
 */
NAOS_TEST(context_prefix_operations)
{
    static const amark_error_t push[] = {AMARK_OK, AMARK_OK};
    static const amark_error_t pop[] = {AMARK_OK, AMARK_OK, AMARK_OK, AMARK_OK, AMARK_OK, AMARK_ERROR_INVALID_STATE,
                                        AMARK_OK};
    static const amark_error_t unpushed[] = {AMARK_ERROR_INVALID_STATE, AMARK_OK};
    static const amark_error_t invalid[] = {AMARK_ERROR_INVALID_ARGUMENT, AMARK_ERROR_INVALID_ARGUMENT, AMARK_OK};
    amark_node_registry_t *registry = NULL;
    const amark_node_kind_t *op = NULL;
    amark_markdown_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_document();
    amark_node_t *paragraph = NULL;
    test_ops_t ops;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_create(&registry));
    op = test_add_kind(registry, "op", AMARK_NODE_CATEGORY_INLINE, AMARK_NODE_CONTENT_NONE);
    paragraph = test_paragraph(test_child(doc, AMARK_NODE_BLOCK_QUOTE), "x");
    (void)test_kind_child(paragraph, op);
    test_text(paragraph, "y");
    (void)test_child(paragraph, AMARK_NODE_SOFT_BREAK);
    test_text(paragraph, "z");

    memset(&ops, 0, sizeof(ops));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, op, test_ops_hook, &ops));

    /* 葉で積んだ段は呼び出しの後に取り除かれ、soft break の後の行には付かない */
    test_check_ops(renderer, doc, &ops, TEST_OP_PUSH_PREFIX, "> x1\n> | 2y\n> z\n", push, 2);
    test_check_ops(renderer, doc, &ops, TEST_OP_POP_PREFIX, "> x1\n> | 2\n> 3y\n> z\n", pop, 7);
    test_check_ops(renderer, doc, &ops, TEST_OP_POP_UNPUSHED, "> x1\n> 2y\n> z\n", unpushed, 2);
    test_check_ops(renderer, doc, &ops, TEST_OP_INVALID_PREFIX, "> x1\n> 2y\n> z\n", invalid, 3);

    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_markdown_context_push_prefix(NULL, amark_slice_from_cstr("| ")));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_markdown_context_pop_prefix(NULL));

    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
    amark_node_registry_destroy(registry);
}

/* 子を取るノードのフックの EXIT: ENTER で積んだ段を削除する、または段を数える */
static amark_error_t test_prefix_box_hook(amark_markdown_context_t *ctx, const amark_node_t *node,
                                          amark_node_iter_event_t event, void *user_data)
{
    amark_error_t *exit_pop = (amark_error_t *)user_data;
    amark_error_t error;

    (void)node;

    if (event == AMARK_NODE_ITER_ENTER)
    {
        error = amark_markdown_context_push_prefix(ctx, amark_slice_from_cstr("| "));
        if (error != AMARK_OK)
        {
            return error;
        }

        return amark_markdown_context_push_prefix(ctx, amark_slice_from_cstr(""));
    }

    /* ENTER で積んだ 2 段のうち 1 段は EXIT で削除でき、もう 1 段は自動で取り除かれる */
    *exit_pop = amark_markdown_context_pop_prefix(ctx);
    return AMARK_OK;
}

/*
 * 子を取るノードで積んだ段は子孫の行（空行を含む）に付き、同じノードの EXIT で削除でき、そのノードを出ると
 * 自動で取り除かれる（後の兄弟に付かない）（11.6）
 */
NAOS_TEST(prefix_is_restored_on_exit)
{
    amark_node_registry_t *registry = NULL;
    const amark_node_kind_t *box = NULL;
    amark_markdown_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_document();
    amark_node_t *node = NULL;
    amark_error_t exit_pop = AMARK_ERROR_NO_MEMORY;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_create(&registry));
    box = test_add_kind(registry, "box", AMARK_NODE_CATEGORY_BLOCK, AMARK_NODE_CONTENT_BLOCKS);
    node = test_kind_child(doc, box);
    (void)test_paragraph(node, "b");
    (void)test_paragraph(test_child(node, AMARK_NODE_BLOCK_QUOTE), "c");
    (void)test_paragraph(doc, "d");

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, box, test_prefix_box_hook, &exit_pop));
    test_check_render(renderer, doc, "| b\n|\n| > c\n\nd\n");
    NAOS_CHECK_INT_EQ(AMARK_OK, exit_pop);

    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
    amark_node_registry_destroy(registry);
}

/* 設定の参照: 描画に使っている設定（レンダラに複製した値）を返す。NULL は NULL（11.5） */
NAOS_TEST(context_get_options)
{
    amark_node_registry_t *registry = NULL;
    const amark_node_kind_t *op = NULL;
    amark_markdown_renderer_t *renderer = NULL;
    amark_markdown_options_t opts;
    amark_node_t *doc = test_document();
    test_ops_t ops;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_create(&registry));
    op = test_add_kind(registry, "op", AMARK_NODE_CATEGORY_INLINE, AMARK_NODE_CONTENT_NONE);
    (void)test_kind_child(test_paragraph(doc, "x"), op);

    amark_markdown_options_init(&opts);
    opts.bullet_char = '+';
    opts.wrap_width = 72;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_create(&opts, &renderer));
    opts.bullet_char = '*';

    memset(&ops, 0, sizeof(ops));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, op, test_ops_hook, &ops));
    test_check_ops(renderer, doc, &ops, TEST_OP_OPTIONS, "x\n", NULL, 0);
    NAOS_REQUIRE_NOT_NULL(ops.options);
    NAOS_CHECK_INT_EQ('+', ops.options->bullet_char);
    NAOS_CHECK_UINT_EQ(72, ops.options->wrap_width);
    NAOS_CHECK_INT_EQ('*', ops.options->emphasis_char);

    NAOS_CHECK_NULL(amark_markdown_context_get_options(NULL));

    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
    amark_node_registry_destroy(registry);
}

/*
 * フックの出力が強調に隣接しても描画は成功し、組み込みの強調の区切りは閉じる（再パースの保証の対象外だが、
 * 状態を壊さない）。フックの出力の最後の文字は強調の計画で置き換えられない
 */
NAOS_TEST(hook_output_adjacent_to_emphasis)
{
    amark_node_registry_t *registry = NULL;
    const amark_node_kind_t *pin = NULL;
    amark_markdown_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_document();
    amark_node_t *paragraph = NULL;
    amark_node_t *emphasis = NULL;
    test_probe_t probe;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_create(&registry));
    pin = test_add_kind(registry, "pin", AMARK_NODE_CATEGORY_INLINE, AMARK_NODE_CONTENT_NONE);

    /* pin "a" em["b" pin] pin "c" */
    paragraph = test_child(doc, AMARK_NODE_PARAGRAPH);
    (void)test_kind_child(paragraph, pin);
    test_text(paragraph, "a");
    emphasis = test_child(paragraph, AMARK_NODE_EMPHASIS);
    test_text(emphasis, "b");
    (void)test_kind_child(emphasis, pin);
    (void)test_kind_child(paragraph, pin);
    test_text(paragraph, "c");

    test_probe_init(&probe);
    probe.enter_text = "x";
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, pin, test_probe_hook, &probe));
    test_check_render(renderer, doc, "xa*bx*xc\n");

    /* フックが書いた `*` はそのまま出力され、強調の区切りは組み込みの計画どおりに閉じる（決定的な出力） */
    probe.enter_text = "*";
    test_check_render(renderer, doc, "*a*b***c\n");

    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
    amark_node_registry_destroy(registry);
}

/* ENTER だけを組み込みに委譲し、EXIT では user_data の文字列（NULL は何もしない）を書くフック */
static amark_error_t test_enter_only_hook(amark_markdown_context_t *ctx, const amark_node_t *node,
                                          amark_node_iter_event_t event, void *user_data)
{
    (void)node;

    if (event == AMARK_NODE_ITER_ENTER)
    {
        return amark_markdown_context_render_default(ctx);
    }

    if (user_data == NULL)
    {
        return AMARK_OK;
    }

    return amark_markdown_context_write(ctx, amark_slice_from_cstr((const char *)user_data));
}

/*
 * 見出しのフックが ENTER だけを組み込みに委譲しても、ATX 見出しの中の状態は見出しを出ると戻り、後の段落の
 * soft break と `#` は通常どおり（11.4）
 */
NAOS_TEST(enter_only_delegate_heading_state_is_confined)
{
    amark_markdown_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_document();
    amark_node_t *node = test_child(doc, AMARK_NODE_HEADING);

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_heading_level(node, 1));
    test_text(node, "H");
    node = test_paragraph(doc, "a");
    (void)test_child(node, AMARK_NODE_SOFT_BREAK);
    test_text(node, "b #c");
    node = test_child(doc, AMARK_NODE_PARAGRAPH);
    test_text(test_child(node, AMARK_NODE_EMPHASIS), "x");
    (void)test_child(node, AMARK_NODE_SOFT_BREAK);
    test_text(node, "y");

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, test_standard(AMARK_NODE_HEADING),
                                                                   test_enter_only_hook, " {#x}"));
    test_check_render(renderer, doc, "# H {#x}\n\na\nb #c\n\n*x*\ny\n");

    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
}

/*
 * 段落のフックが ENTER だけを組み込みに委譲しても、折り返しの有効は段落を出ると戻り、後の見出しは折り返さない。
 * 同じフックの段落は各自の ENTER で折り返す（8.1、11.4）
 */
NAOS_TEST(enter_only_delegate_paragraph_wrap_is_confined)
{
    amark_markdown_renderer_t *renderer = NULL;
    amark_markdown_options_t opts;
    amark_node_t *doc = test_document();
    amark_node_t *node = NULL;

    (void)test_paragraph(doc, "para");
    node = test_child(doc, AMARK_NODE_HEADING);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_heading_level(node, 1));
    test_text(node, "aaaa bbbb cccc dddd");
    (void)test_paragraph(doc, "xxxx yyyy zzzz");

    amark_markdown_options_init(&opts);
    opts.wrap_width = 10;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_create(&opts, &renderer));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, test_standard(AMARK_NODE_PARAGRAPH),
                                                                   test_enter_only_hook, NULL));
    test_check_render(renderer, doc, "para\n\n# aaaa bbbb cccc dddd\n\nxxxx yyyy\nzzzz\n");

    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
}

/* 強調のフック: user_data のノードは ENTER だけを委譲して EXIT で `*` を書き、他の強調は両方を委譲する */
static amark_error_t test_enter_only_emphasis_hook(amark_markdown_context_t *ctx, const amark_node_t *node,
                                                   amark_node_iter_event_t event, void *user_data)
{
    if ((node == (const amark_node_t *)user_data) && (event == AMARK_NODE_ITER_EXIT))
    {
        return amark_markdown_context_write(ctx, amark_slice_from_cstr("*"));
    }

    return amark_markdown_context_render_default(ctx);
}

/*
 * 強調のフックが開きだけを組み込みに委譲しても、スコープの開いている数は強調を出ると戻り、同じスコープの後の
 * 単語内の強調は `*` で開ける（同記号同長の開いている祖先がない）（6.1、11.4）
 */
NAOS_TEST(enter_only_delegate_emphasis_count_is_confined)
{
    amark_markdown_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_document();
    amark_node_t *paragraph = test_child(doc, AMARK_NODE_PARAGRAPH);
    amark_node_t *first = test_child(paragraph, AMARK_NODE_EMPHASIS);

    test_text(first, "x");
    test_text(paragraph, " a");
    test_text(test_child(paragraph, AMARK_NODE_EMPHASIS), "b");
    test_text(paragraph, "c");

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, test_standard(AMARK_NODE_EMPHASIS),
                                                                   test_enter_only_emphasis_hook, first));
    test_check_render(renderer, doc, "*x* a*b*c\n");

    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
}

/* 強調のフック: user_data のノードは子を省略して委譲し、他の強調はそのまま委譲する */
static amark_error_t test_skip_emphasis_hook(amark_markdown_context_t *ctx, const amark_node_t *node,
                                             amark_node_iter_event_t event, void *user_data)
{
    if ((node == (const amark_node_t *)user_data) && (event == AMARK_NODE_ITER_ENTER))
    {
        amark_markdown_context_skip_children(ctx);
    }

    return amark_markdown_context_render_default(ctx);
}

/*
 * 強調の事前計画はスコープの ENTER で作り、描画は文書順のカーソルで引く: フックが子を省略して飛ばした強調の要素は
 * 読み飛ばし、後の強調は自分の計画で書く。フックを持つ拡張インラインの中の強調は、委譲されたとき優先記号で書く
 * （フックの出力は検証の対象外、11.10）。委譲するだけのフックは強調の出力を変えない（6.7、11.4）
 */
NAOS_TEST(emphasis_plan_follows_skipped_and_delegated_nodes)
{
    amark_node_registry_t *registry = NULL;
    const amark_node_kind_t *span = NULL;
    amark_markdown_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_document();
    amark_node_t *paragraph = test_child(doc, AMARK_NODE_PARAGRAPH);
    amark_node_t *skipped = test_child(paragraph, AMARK_NODE_EMPHASIS);
    amark_node_t *node = NULL;
    test_probe_t span_probe;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_create(&registry));
    span = test_add_kind(registry, "span", AMARK_NODE_CATEGORY_INLINE, AMARK_NODE_CONTENT_INLINES);

    /* em[strong["x"]] "a" strong["b"] "c" span[em["d"]] "e" */
    test_text(test_child(skipped, AMARK_NODE_STRONG), "x");
    test_text(paragraph, "a");
    test_text(test_child(paragraph, AMARK_NODE_STRONG), "b");
    test_text(paragraph, "c");
    node = test_kind_child(paragraph, span);
    test_text(test_child(node, AMARK_NODE_EMPHASIS), "d");
    test_text(paragraph, "e");

    /* フックなし: すべて計画どおり */
    test_check_render(renderer, doc, "*__x__*&#97;**b**c*d*e\n");

    /* 委譲するだけの強調のフックは出力を変えない */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, test_standard(AMARK_NODE_EMPHASIS),
                                                                   test_skip_emphasis_hook, NULL));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, test_standard(AMARK_NODE_STRONG),
                                                                   test_skip_emphasis_hook, NULL));
    test_check_render(renderer, doc, "*__x__*&#97;**b**c*d*e\n");

    /* 子を省略した強調の中の strong の要素は読み飛ばし、後の strong は自分の計画で書く */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, test_standard(AMARK_NODE_EMPHASIS),
                                                                   test_skip_emphasis_hook, skipped));
    test_check_render(renderer, doc, "**&#97;**b**c*d*e\n");

    /* フックを持つ拡張インラインの中の強調は、委譲されると優先記号で書く */
    test_probe_init(&span_probe);
    span_probe.delegate = true;
    span_probe.enter_text = "<";
    span_probe.exit_text = ">";
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, span, test_probe_hook, &span_probe));
    test_check_render(renderer, doc, "**&#97;**b**c<*d*>e\n");
    NAOS_CHECK_UINT_EQ(1, span_probe.enter_count);

    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
    amark_node_registry_destroy(registry);
}

/* ---- テキストのエスケープの追加 ---- */

/* 判定関数の呼び出しの記録と振る舞い（判定関数の利用者データ） */
#define TEST_ESCAPE_CALLS 16

typedef struct test_escape_call
{
    amark_slice_t text;
    size_t offset;
    bool at_line_start;
} test_escape_call_t;

typedef struct test_escape
{
    int mode; /* TEST_DECIDE_* */
    size_t count;
    test_escape_call_t calls[TEST_ESCAPE_CALLS];
} test_escape_t;

#define TEST_DECIDE_NEVER 0
#define TEST_DECIDE_ALWAYS 1
#define TEST_DECIDE_LINE_START 2

/* 呼び出しを記録し、mode に従って前置するかを返す判定関数（user_data は test_escape_t） */
static bool test_decide(amark_slice_t text, size_t offset, bool at_line_start, void *user_data)
{
    test_escape_t *escape = (test_escape_t *)user_data;

    if (escape->count < TEST_ESCAPE_CALLS)
    {
        escape->calls[escape->count].text = text;
        escape->calls[escape->count].offset = offset;
        escape->calls[escape->count].at_line_start = at_line_start;
    }

    escape->count++;

    if (escape->mode == TEST_DECIDE_ALWAYS)
    {
        return true;
    }

    return (escape->mode == TEST_DECIDE_LINE_START) && at_line_start;
}

/* escape を mode で初期化する */
static void test_escape_init(test_escape_t *escape, int mode)
{
    memset(escape, 0, sizeof(*escape));
    escape->mode = mode;
}

/* index 番目の呼び出しの text が expected、位置が offset、行頭の判定が at_line_start であることを確かめる */
static void test_check_call(const test_escape_t *escape, size_t index, const char *expected, size_t offset,
                            bool at_line_start)
{
    NAOS_REQUIRE_TRUE(index < escape->count);
    NAOS_CHECK_MEM_EQ(expected, strlen(expected), escape->calls[index].text.data, escape->calls[index].text.len);
    NAOS_CHECK_UINT_EQ(offset, escape->calls[index].offset);
    NAOS_CHECK_INT_EQ(at_line_start, escape->calls[index].at_line_start);
}

/* text だけの段落 1 つの文書を作る */
static amark_node_t *test_text_document(const char *text)
{
    amark_node_t *doc = test_document();

    (void)test_paragraph(doc, text);

    return doc;
}

/* 既定の設定の単発の描画と renderer の描画が同じであることを確かめる */
static void test_check_same_as_default(const amark_markdown_renderer_t *renderer, const amark_node_t *root)
{
    amark_buffer_t expected;
    amark_buffer_t out;

    amark_buffer_init(&expected);
    amark_buffer_init(&out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_render(root, NULL, &expected));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_renderer_render(renderer, root, &out));
    NAOS_CHECK_MEM_EQ(expected.data, expected.len, out.data, out.len);
    amark_buffer_deinit(&out);
    amark_buffer_deinit(&expected);
}

/*
 * 判定関数のない登録: 登録した文字は組み込みがそのまま書く位置で常に `\` が前置される。組み込みが既に前置する
 * 位置（行頭の `~`、数字の後の `.`、`*`）は二重にならない。登録していない文字は変わらない
 */
NAOS_TEST(text_escaper_without_decide_always_escapes)
{
    amark_markdown_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_text_document("~~a~b|c ~ d:e");
    amark_node_t *digits = test_text_document("1.a.b*c");

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_add_text_escaper(renderer, "~|", NULL, NULL));
    test_check_render(renderer, doc, "\\~\\~a\\~b\\|c \\~ d:e\n");

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_add_text_escaper(renderer, ".*", NULL, NULL));
    test_check_render(renderer, digits, "1\\.a\\.b\\*c\n");

    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
    amark_node_destroy(digits);
}

/*
 * 組み込みが前置・数値文字参照で書く文字では判定関数が呼ばれず、そのまま書く文字でだけ呼ばれる。偽を返す判定
 * 関数を登録したレンダラの出力は、登録のないレンダラと同じ
 */
NAOS_TEST(text_escaper_is_not_called_for_builtin_escapes)
{
    static const char all[] = "!\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~";
    amark_markdown_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_document();
    amark_node_t *heading = test_child(doc, AMARK_NODE_HEADING);
    amark_node_t *mixed = test_document();
    test_escape_t escape;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_heading_level(heading, 1));
    test_text(heading, "#");
    (void)test_paragraph(doc, "*`[]<\\~");

    test_escape_init(&escape, TEST_DECIDE_ALWAYS);
    NAOS_REQUIRE_INT_EQ(AMARK_OK,
                        amark_markdown_renderer_add_text_escaper(renderer, "#*`[]<\\~", test_decide, &escape));
    test_check_render(renderer, doc, "# \\#\n\n\\*\\`\\[\\]\\<\\\\\\~\n");
    NAOS_CHECK_UINT_EQ(1, escape.count);
    test_check_call(&escape, 0, "*`[]<\\~", 6, false);

    /* 偽を返す登録は出力を変えない（すべての句読点を、行頭・単語内・数字の後・折り返しの位置に置く） */
    (void)test_paragraph(mixed, all);
    (void)test_paragraph(mixed, "a_b 1. x ~y -z & a&b ![c] ~");
    amark_markdown_renderer_destroy(renderer);
    renderer = test_renderer();
    test_escape_init(&escape, TEST_DECIDE_NEVER);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_add_text_escaper(renderer, all, test_decide, &escape));
    test_check_same_as_default(renderer, mixed);
    NAOS_CHECK_TRUE(escape.count > 0);

    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
    amark_node_destroy(mixed);
}

/*
 * 判定関数には text のノードの内容全体、位置、行の内容の先頭かが渡る。soft break の後、ブロック引用・リスト項目の
 * 印の後は行の内容の先頭。判定関数が真を返した位置だけが前置される。利用者データはそのまま渡る
 */
NAOS_TEST(text_escaper_receives_text_offset_and_line_start)
{
    amark_markdown_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_document();
    amark_node_t *paragraph = test_paragraph(doc, "a:b");
    amark_node_t *quote = NULL;
    test_escape_t escape;

    (void)test_child(paragraph, AMARK_NODE_SOFT_BREAK);
    test_text(paragraph, ":c:");
    quote = test_child(doc, AMARK_NODE_BLOCK_QUOTE);
    (void)test_paragraph(quote, ":q");
    (void)test_item(test_list(doc, AMARK_NODE_LIST_BULLET), ":i");

    test_escape_init(&escape, TEST_DECIDE_LINE_START);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_add_text_escaper(renderer, ":", test_decide, &escape));
    test_check_render(renderer, doc, "a:b\n\\:c:\n\n> \\:q\n\n- \\:i\n");

    NAOS_REQUIRE_UINT_EQ(5, escape.count);
    test_check_call(&escape, 0, "a:b", 1, false);
    test_check_call(&escape, 1, ":c:", 0, true);
    test_check_call(&escape, 2, ":c:", 2, false);
    test_check_call(&escape, 3, ":q", 0, true);
    test_check_call(&escape, 4, ":i", 0, true);

    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
}

/*
 * 折り返しが有効な段落では、折り返し候補の空白（text の中、前の text の末尾）の直後は行の内容の先頭になりうるとして
 * 判定関数に渡る。登録の対象の文字で始まる text の前の soft break は折り返し候補にせず改行のまま書く（再パースで
 * text の中の空白になると、直前の出力によっては折り返し候補にならず、判定が変わりうる。冪等性）。折り返さない段落の
 * 空白の直後は行の内容の先頭でない
 */
NAOS_TEST(text_escaper_line_start_includes_wrap_positions)
{
    amark_markdown_options_t opts;
    amark_markdown_renderer_t *renderer = NULL;
    amark_markdown_renderer_t *plain = test_renderer();
    amark_node_t *doc = test_document();
    amark_node_t *paragraph = NULL;
    test_escape_t escape;
    test_escape_t plain_escape;

    (void)test_paragraph(doc, "aaaa :b");
    paragraph = test_paragraph(doc, "c ");
    test_text(paragraph, ":d");
    paragraph = test_paragraph(doc, "e");
    (void)test_child(paragraph, AMARK_NODE_SOFT_BREAK);
    test_text(paragraph, ":f");

    amark_markdown_options_init(&opts);
    opts.wrap_width = 5;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_create(&opts, &renderer));
    test_escape_init(&escape, TEST_DECIDE_LINE_START);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_add_text_escaper(renderer, ":", test_decide, &escape));
    test_check_render(renderer, doc, "aaaa\n\\:b\n\nc \\:d\n\ne\n\\:f\n");
    NAOS_REQUIRE_UINT_EQ(3, escape.count);
    test_check_call(&escape, 0, "aaaa :b", 5, true);
    test_check_call(&escape, 1, ":d", 0, true);
    test_check_call(&escape, 2, ":f", 0, true);

    /* 折り返さない設定では、空白の直後は行の内容の先頭でない（soft break は改行なので先頭） */
    test_escape_init(&plain_escape, TEST_DECIDE_LINE_START);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_add_text_escaper(plain, ":", test_decide, &plain_escape));
    test_check_render(plain, doc, "aaaa :b\n\nc :d\n\ne\n\\:f\n");
    NAOS_REQUIRE_UINT_EQ(3, plain_escape.count);
    test_check_call(&plain_escape, 0, "aaaa :b", 5, false);
    test_check_call(&plain_escape, 1, ":d", 0, false);
    test_check_call(&plain_escape, 2, ":f", 0, true);

    amark_markdown_renderer_destroy(renderer);
    amark_markdown_renderer_destroy(plain);
    amark_node_destroy(doc);
}

/*
 * 空白 2 つの形式の line break は、直前の出力がフックを持つ葉のノードの出力ならバックスラッシュの形式で書く（フックの
 * 出力が行の内容として残るとは限らない。GFM のタスクのマーカー `[ ] ` の後の空白は改行を含めてマーカーに読み進め
 * られる）。フックを持ち子を取りうるインラインの種別の端は強調の端と同じく越えて、行が HTML inline とその端だけなら
 * バックスラッシュの形式にする（端の出力は生 HTML のタグでありうる）。前が text なら空白 2 つの形式のまま
 */
NAOS_TEST(spaces_line_break_after_hook_output_uses_backslash)
{
    amark_node_registry_t *registry = NULL;
    const amark_node_kind_t *pin = NULL;
    const amark_node_kind_t *span = NULL;
    amark_markdown_options_t opts;
    amark_markdown_renderer_t *renderer = NULL;
    amark_node_t *doc = test_document();
    amark_node_t *node = NULL;
    test_probe_t pin_probe;
    test_probe_t span_probe;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_create(&registry));
    pin = test_add_kind(registry, "pin", AMARK_NODE_CATEGORY_INLINE, AMARK_NODE_CONTENT_NONE);
    span = test_add_kind(registry, "span", AMARK_NODE_CATEGORY_INLINE, AMARK_NODE_CONTENT_INLINES);

    node = test_paragraph(doc, "a");
    (void)test_child(node, AMARK_NODE_LINE_BREAK);
    test_text(node, "b");
    node = test_paragraph(doc, "a");
    (void)test_kind_child(node, pin);
    (void)test_child(node, AMARK_NODE_LINE_BREAK);
    test_text(node, "b");
    node = test_kind_child(test_paragraph(doc, "a"), span);
    (void)test_child(node, AMARK_NODE_LINE_BREAK);
    test_text(node, "c");
    node = test_kind_child(test_child(doc, AMARK_NODE_PARAGRAPH), span);
    (void)test_child(node, AMARK_NODE_LINE_BREAK);
    test_text(node, "c");
    node = test_child(doc, AMARK_NODE_PARAGRAPH);
    (void)test_kind_child(node, span);
    (void)test_child(node, AMARK_NODE_LINE_BREAK);
    test_text(node, "d");

    amark_markdown_options_init(&opts);
    opts.line_break = AMARK_MARKDOWN_LINE_BREAK_SPACES;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_create(&opts, &renderer));
    test_probe_init(&pin_probe);
    pin_probe.enter_text = "[ ] ";
    test_probe_init(&span_probe);
    span_probe.enter_text = "<s>";
    span_probe.exit_text = "</s>";
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, pin, test_probe_hook, &pin_probe));
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, span, test_probe_hook, &span_probe));

    test_check_render(renderer, doc, "a  \nb\n\na[ ] \\\nb\n\na<s>  \nc</s>\n\n<s>\\\nc</s>\n\n<s></s>\\\nd\n");

    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
    amark_node_registry_destroy(registry);
}

/* user_data の文字列を amark_markdown_context_write_escaped で書くフック */
static amark_error_t test_escaped_hook(amark_markdown_context_t *ctx, const amark_node_t *node,
                                       amark_node_iter_event_t event, void *user_data)
{
    (void)node;
    (void)event;

    return amark_markdown_context_write_escaped(ctx, amark_slice_from_cstr((const char *)user_data));
}

/* フックの amark_markdown_context_write_escaped にも適用され、判定関数にはフックが渡した text が渡る */
NAOS_TEST(text_escaper_applies_to_write_escaped)
{
    static const char written[] = "~y~";
    amark_node_registry_t *registry = NULL;
    const amark_node_kind_t *op = NULL;
    amark_markdown_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_document();
    amark_node_t *paragraph = test_paragraph(doc, "x");
    test_escape_t escape;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_create(&registry));
    op = test_add_kind(registry, "op", AMARK_NODE_CATEGORY_INLINE, AMARK_NODE_CONTENT_NONE);
    (void)test_kind_child(paragraph, op);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, op, test_escaped_hook, (void *)written));

    test_escape_init(&escape, TEST_DECIDE_ALWAYS);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_add_text_escaper(renderer, "~", test_decide, &escape));
    test_check_render(renderer, doc, "x\\~y\\~\n");
    NAOS_REQUIRE_UINT_EQ(2, escape.count);
    NAOS_CHECK_PTR_EQ(written, escape.calls[0].text.data);
    test_check_call(&escape, 0, written, 0, false);
    test_check_call(&escape, 1, written, 2, false);

    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
    amark_node_registry_destroy(registry);
}

/* 複数の登録は登録順に調べ、どれかが真を返せば前置する。前置が決まった後の登録は呼ばれない */
NAOS_TEST(text_escaper_multiple_registrations)
{
    amark_markdown_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_text_document("a~b|c");
    test_escape_t never;
    test_escape_t always;
    test_escape_t last;

    test_escape_init(&never, TEST_DECIDE_NEVER);
    test_escape_init(&always, TEST_DECIDE_ALWAYS);
    test_escape_init(&last, TEST_DECIDE_ALWAYS);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_add_text_escaper(renderer, "~|", test_decide, &never));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_add_text_escaper(renderer, "~", test_decide, &always));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_add_text_escaper(renderer, "~|", test_decide, &last));
    test_check_render(renderer, doc, "a\\~b\\|c\n");
    NAOS_CHECK_UINT_EQ(2, never.count);
    NAOS_CHECK_UINT_EQ(1, always.count);
    NAOS_CHECK_UINT_EQ(1, last.count);
    test_check_call(&last, 0, "a~b|c", 3, false);

    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
}

/*
 * 引数の検査: レンダラ・文字の並びが NULL、空の並び、ASCII の句読点でない文字（英数字、空白、制御文字、非 ASCII）を
 * 含む並びは AMARK_ERROR_INVALID_ARGUMENT で、登録を変えない。ASCII の句読点 32 文字はすべて受け付ける
 */
NAOS_TEST(text_escaper_rejects_invalid_arguments)
{
    static const char *const invalid[] = {"", "a", "~a", "0", " ", "\t", "~\n", "\x7f", "\xc3\xa9", "~\x80"};
    amark_markdown_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_text_document("a~b0 \xc3\xa9:");
    size_t i;

    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_markdown_renderer_add_text_escaper(NULL, "~", NULL, NULL));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_markdown_renderer_add_text_escaper(renderer, NULL, NULL, NULL));
    for (i = 0; i < (sizeof(invalid) / sizeof(invalid[0])); i++)
    {
        NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                          amark_markdown_renderer_add_text_escaper(renderer, invalid[i], NULL, NULL));
    }

    test_check_render(renderer, doc, "a~b0 \xc3\xa9:\n");

    NAOS_CHECK_INT_EQ(
        AMARK_OK, amark_markdown_renderer_add_text_escaper(renderer, "!\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~", NULL, NULL));
    test_check_render(renderer, doc, "a\\~b0 \xc3\xa9\\:\n");

    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
}

/* 確保の失敗は AMARK_ERROR_NO_MEMORY で、登録を変えない（前の登録は保たれ、失敗した登録は効かない）（12.4） */
NAOS_TEST(text_escaper_allocation_failure_keeps_renderer)
{
    amark_markdown_renderer_t *renderer = NULL;
    amark_node_t *doc = NULL;

    test_allocator_install();
    renderer = test_renderer();
    doc = test_text_document("a~b|c");

    test_allocator_fail_after(0);
    NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, amark_markdown_renderer_add_text_escaper(renderer, "~", NULL, NULL));
    test_allocator_never_fail();
    test_check_render(renderer, doc, "a~b|c\n");

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_add_text_escaper(renderer, "~", NULL, NULL));
    test_allocator_fail_after(0);
    NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, amark_markdown_renderer_add_text_escaper(renderer, "|", NULL, NULL));
    test_allocator_never_fail();
    test_check_render(renderer, doc, "a\\~b|c\n");

    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
    NAOS_CHECK_UINT_EQ(0, test_allocator_stats().live);
}

/* 登録のないレンダラ、対象の文字が text にない登録のレンダラの出力は、既定の単発の描画と同じ */
NAOS_TEST(text_escaper_absent_keeps_output)
{
    amark_markdown_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_document();

    (void)test_paragraph(doc, "~a~ |b| -c 1. *d* _e_ & f");
    (void)test_paragraph(doc, "~~x~~");
    test_check_same_as_default(renderer, doc);

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_add_text_escaper(renderer, "@$", NULL, NULL));
    test_check_same_as_default(renderer, doc);

    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
}

/*
 * 範囲を始めるフックの振る舞い（利用者データ）。ENTER で（block なら空行を保証してから）enter_text を書き、byte が
 * 0 でなければバイトのエスケープの範囲を、single_line なら 1 行に収める範囲を始め、続けて body_text を書く。EXIT で
 * exit_text を書く。範囲の操作の戻り値を記録する
 */
typedef struct test_range
{
    const char *enter_text;
    const char *body_text;
    const char *exit_text;
    char byte;
    bool single_line;
    bool block; /* ENTER の最初に空行を保証する */
    amark_error_t escape_result;
    amark_error_t single_result;
} test_range_t;

/* test_range_t の既定（何も書かず、範囲を始めない） */
static void test_range_init(test_range_t *range)
{
    memset(range, 0, sizeof(*range));
    range->escape_result = AMARK_OK;
    range->single_result = AMARK_OK;
}

/* 範囲を始めるフック（user_data は test_range_t） */
static amark_error_t test_range_hook(amark_markdown_context_t *ctx, const amark_node_t *node,
                                     amark_node_iter_event_t event, void *user_data)
{
    test_range_t *range = (test_range_t *)user_data;
    amark_error_t error;

    (void)node;

    if (event == AMARK_NODE_ITER_EXIT)
    {
        return test_write(ctx, range->exit_text, false);
    }

    if (range->block)
    {
        error = amark_markdown_context_ensure_blank_line(ctx);
        if (error != AMARK_OK)
        {
            return error;
        }
    }

    error = test_write(ctx, range->enter_text, false);
    if (error != AMARK_OK)
    {
        return error;
    }

    if (range->byte != 0)
    {
        range->escape_result = amark_markdown_context_push_byte_escape(ctx, range->byte);
    }

    if (range->single_line)
    {
        range->single_result = amark_markdown_context_push_single_line(ctx);
    }

    return test_write(ctx, range->body_text, false);
}

/*
 * 表のセルのようにバイト `|` のエスケープの範囲を始めると、範囲の中のテキスト、コードスパン、リンクのテキスト・
 * リンク先・title、生 HTML、組み込みのエスケープの `\` の後、フックの生の書き込み（ENTER の範囲の開始後と EXIT）の
 * `|` がすべて `\|` になる。範囲を始める前のフックの書き込みと、範囲の外の段落は変わらない
 */
NAOS_TEST(byte_escape_applies_to_all_output_in_range)
{
    amark_node_registry_t *registry = NULL;
    const amark_node_kind_t *cell = NULL;
    amark_markdown_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_document();
    amark_node_t *node = NULL;
    amark_node_t *link = NULL;
    test_range_t range;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_create(&registry));
    cell = test_add_kind(registry, "cell", AMARK_NODE_CATEGORY_BLOCK, AMARK_NODE_CONTENT_INLINES);
    (void)test_paragraph(doc, "x|y");
    node = test_kind_child(doc, cell);
    test_text(node, "a|b\\| ");
    NAOS_REQUIRE_NOT_NULL(test_tree_add(node, test_tree_literal(AMARK_NODE_CODE, "c|d")));
    test_text(node, " ");
    link = test_tree_link(AMARK_NODE_LINK, "/u|v", "t|i");
    NAOS_REQUIRE_NOT_NULL(test_tree_add(node, link));
    test_text(link, "l|");
    test_text(node, " ");
    NAOS_REQUIRE_NOT_NULL(test_tree_add(node, test_tree_literal(AMARK_NODE_HTML_INLINE, "<b title=\"|\">")));
    (void)test_paragraph(doc, "z|w");

    test_range_init(&range);
    range.enter_text = "| ";
    range.body_text = "h|";
    range.exit_text = " |";
    range.byte = '|';
    range.block = true;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, cell, test_range_hook, &range));
    test_check_render(renderer, doc,
                      "x|y\n\n| h\\|a\\|b\\\\\\| `c\\|d` [l\\|](/u\\|v \"t\\|i\") <b title=\"\\|\"> \\|\n\nz|w\n");
    NAOS_CHECK_INT_EQ(AMARK_OK, range.escape_result);

    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
    amark_node_registry_destroy(registry);
}

/*
 * 範囲の入れ子: 内側のノードが別のバイトの範囲を始めても、内側のノードを出ると内側のバイトだけが元に戻り、外側の
 * 範囲は続く。同じバイトを重ねても `\` は 1 つ。子を取らない種別のフックが始めた範囲は、そのフックの呼び出しの後に
 * 終わる。範囲を始めたノードの外では出力は変わらない
 */
NAOS_TEST(byte_escape_nested_ranges_restore_outer)
{
    amark_node_registry_t *registry = NULL;
    const amark_node_kind_t *pipe = NULL;
    const amark_node_kind_t *tilde = NULL;
    const amark_node_kind_t *again = NULL;
    const amark_node_kind_t *leaf = NULL;
    amark_markdown_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_document();
    amark_node_t *paragraph = test_paragraph(doc, "0|~");
    amark_node_t *outer = NULL;
    amark_node_t *inner = NULL;
    test_range_t pipe_range;
    test_range_t tilde_range;
    test_range_t again_range;
    test_range_t leaf_range;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_create(&registry));
    pipe = test_add_kind(registry, "pipe", AMARK_NODE_CATEGORY_INLINE, AMARK_NODE_CONTENT_INLINES);
    tilde = test_add_kind(registry, "tilde", AMARK_NODE_CATEGORY_INLINE, AMARK_NODE_CONTENT_INLINES);
    again = test_add_kind(registry, "again", AMARK_NODE_CATEGORY_INLINE, AMARK_NODE_CONTENT_INLINES);
    leaf = test_add_kind(registry, "leaf", AMARK_NODE_CATEGORY_INLINE, AMARK_NODE_CONTENT_NONE);

    outer = test_kind_child(paragraph, pipe);
    test_text(outer, "a|~");
    inner = test_kind_child(outer, tilde);
    test_text(inner, "b|~");
    inner = test_kind_child(outer, again);
    test_text(inner, "c|~");
    test_text(outer, "d|~");
    test_text(paragraph, "e|~");
    (void)test_kind_child(paragraph, leaf);
    test_text(paragraph, "f|~");

    test_range_init(&pipe_range);
    pipe_range.byte = '|';
    pipe_range.exit_text = "|~";
    test_range_init(&tilde_range);
    tilde_range.byte = '~';
    tilde_range.exit_text = "|~";
    test_range_init(&again_range);
    again_range.byte = '|';
    test_range_init(&leaf_range);
    leaf_range.byte = '~';
    leaf_range.body_text = "|~";
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, pipe, test_range_hook, &pipe_range));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, tilde, test_range_hook, &tilde_range));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, again, test_range_hook, &again_range));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, leaf, test_range_hook, &leaf_range));
    test_check_render(renderer, doc, "0|~a\\|~b\\|\\~\\|\\~c\\|~d\\|~\\|~e|~|\\~f|~\n");

    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
    amark_node_registry_destroy(registry);
}

/*
 * 1 行に収める範囲: soft break と line break（バックスラッシュの形式・空白 2 つの形式）はスペース 1 個になり、
 * 折り返し幅を指定しても範囲の中は折り返さない。範囲の中の段落（組み込みが折り返しを有効にする）も折り返さない。
 * 範囲を始めたノードを出ると、後の段落は折り返す
 */
NAOS_TEST(single_line_range_writes_breaks_as_space_without_wrap)
{
    static const amark_markdown_line_break_t forms[] = {AMARK_MARKDOWN_LINE_BREAK_BACKSLASH,
                                                        AMARK_MARKDOWN_LINE_BREAK_SPACES};
    amark_node_registry_t *registry = NULL;
    const amark_node_kind_t *cell = NULL;
    const amark_node_kind_t *box = NULL;
    amark_markdown_options_t opts;
    amark_markdown_renderer_t *renderer = NULL;
    amark_node_t *doc = test_document();
    amark_node_t *node = NULL;
    amark_node_t *paragraph = NULL;
    test_range_t cell_range;
    test_range_t box_range;
    size_t i;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_create(&registry));
    cell = test_add_kind(registry, "cell", AMARK_NODE_CATEGORY_BLOCK, AMARK_NODE_CONTENT_INLINES);
    box = test_add_kind(registry, "box", AMARK_NODE_CATEGORY_BLOCK, AMARK_NODE_CONTENT_BLOCKS);

    node = test_kind_child(doc, cell);
    test_text(node, "aaa bbb");
    (void)test_child(node, AMARK_NODE_SOFT_BREAK);
    test_text(node, "ccc ddd");
    (void)test_child(node, AMARK_NODE_LINE_BREAK);
    test_text(node, "eee fff");
    node = test_kind_child(doc, box);
    paragraph = test_paragraph(node, "ggg hhh");
    (void)test_child(paragraph, AMARK_NODE_SOFT_BREAK);
    test_text(paragraph, "iii");
    (void)test_paragraph(doc, "jjj kkk");

    test_range_init(&cell_range);
    cell_range.enter_text = "| ";
    cell_range.exit_text = " |";
    cell_range.single_line = true;
    cell_range.block = true;
    test_range_init(&box_range);
    box_range.single_line = true;
    box_range.block = true;

    for (i = 0; i < (sizeof(forms) / sizeof(forms[0])); i++)
    {
        amark_markdown_options_init(&opts);
        opts.wrap_width = 4;
        opts.line_break = forms[i];
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_create(&opts, &renderer));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, cell, test_range_hook, &cell_range));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, box, test_range_hook, &box_range));
        test_check_render(renderer, doc, "| aaa bbb ccc ddd eee fff |\n\nggg hhh iii\n\njjj\nkkk\n");
        NAOS_CHECK_INT_EQ(AMARK_OK, cell_range.single_result);
        NAOS_CHECK_INT_EQ(AMARK_OK, box_range.single_result);
        amark_markdown_renderer_destroy(renderer);
        renderer = NULL;
    }

    amark_node_destroy(doc);
    amark_node_registry_destroy(registry);
}

/*
 * 範囲の入れ子と 1 行の範囲の組み合わせ: 1 行の範囲を始めた子を出ても、外側のノードの 1 行の範囲は続く。子を取ら
 * ない種別のフックが始めた 1 行の範囲は呼び出しの後に終わり、後の soft break は改行のまま
 */
NAOS_TEST(single_line_nested_ranges_restore_outer)
{
    amark_node_registry_t *registry = NULL;
    const amark_node_kind_t *outer_kind = NULL;
    const amark_node_kind_t *inner_kind = NULL;
    const amark_node_kind_t *leaf = NULL;
    amark_markdown_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_document();
    amark_node_t *paragraph = test_paragraph(doc, "a");
    amark_node_t *outer = NULL;
    amark_node_t *inner = NULL;
    test_range_t outer_range;
    test_range_t inner_range;
    test_range_t leaf_range;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_create(&registry));
    outer_kind = test_add_kind(registry, "outer", AMARK_NODE_CATEGORY_INLINE, AMARK_NODE_CONTENT_INLINES);
    inner_kind = test_add_kind(registry, "inner", AMARK_NODE_CATEGORY_INLINE, AMARK_NODE_CONTENT_INLINES);
    leaf = test_add_kind(registry, "leaf", AMARK_NODE_CATEGORY_INLINE, AMARK_NODE_CONTENT_NONE);

    outer = test_kind_child(paragraph, outer_kind);
    test_text(outer, "b");
    inner = test_kind_child(outer, inner_kind);
    test_text(inner, "c");
    (void)test_child(inner, AMARK_NODE_SOFT_BREAK);
    test_text(inner, "d");
    (void)test_child(outer, AMARK_NODE_SOFT_BREAK);
    test_text(outer, "e");
    (void)test_child(paragraph, AMARK_NODE_SOFT_BREAK);
    test_text(paragraph, "f");
    (void)test_kind_child(paragraph, leaf);
    (void)test_child(paragraph, AMARK_NODE_SOFT_BREAK);
    test_text(paragraph, "g");

    test_range_init(&outer_range);
    outer_range.single_line = true;
    test_range_init(&inner_range);
    inner_range.single_line = true;
    test_range_init(&leaf_range);
    leaf_range.single_line = true;
    NAOS_REQUIRE_INT_EQ(AMARK_OK,
                        amark_markdown_renderer_set_hook(renderer, outer_kind, test_range_hook, &outer_range));
    NAOS_REQUIRE_INT_EQ(AMARK_OK,
                        amark_markdown_renderer_set_hook(renderer, inner_kind, test_range_hook, &inner_range));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, leaf, test_range_hook, &leaf_range));
    test_check_render(renderer, doc, "abc d e\nf\ng\n");

    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
    amark_node_registry_destroy(registry);
}

/*
 * 1 行に収める範囲の中の強調: 強調の計画も soft break・line break を空白として数える。最初の子の line break が
 * 空白になって開きが left-flanking にならない強調は生 HTML で書き、内側の line break は空白、強調の最後の子の
 * soft break は従来どおり `&#10;` で書く
 */
NAOS_TEST(single_line_breaks_follow_emphasis_plan)
{
    amark_node_registry_t *registry = NULL;
    const amark_node_kind_t *cell = NULL;
    amark_markdown_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_document();
    amark_node_t *node = NULL;
    amark_node_t *emphasis = NULL;
    test_range_t range;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_create(&registry));
    cell = test_add_kind(registry, "cell", AMARK_NODE_CATEGORY_BLOCK, AMARK_NODE_CONTENT_INLINES);
    node = test_kind_child(doc, cell);
    emphasis = test_child(node, AMARK_NODE_EMPHASIS);
    (void)test_child(emphasis, AMARK_NODE_LINE_BREAK);
    test_text(emphasis, "a");
    test_text(node, " x ");
    emphasis = test_child(node, AMARK_NODE_STRONG);
    test_text(emphasis, "b");
    (void)test_child(emphasis, AMARK_NODE_SOFT_BREAK);
    (void)test_child(node, AMARK_NODE_SOFT_BREAK);
    emphasis = test_child(node, AMARK_NODE_EMPHASIS);
    test_text(emphasis, "c");
    (void)test_child(emphasis, AMARK_NODE_LINE_BREAK);
    test_text(emphasis, "d");

    test_range_init(&range);
    range.enter_text = "| ";
    range.exit_text = " |";
    range.single_line = true;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, cell, test_range_hook, &range));
    test_check_render(renderer, doc, "| <em> a</em> x **b&#10;** *c d* |\n");

    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
    amark_node_registry_destroy(registry);
}

/* 範囲の操作と、確保の失敗を予約したまま呼ぶ（範囲の操作は確保しない）フック */
static amark_error_t test_range_args_hook(amark_markdown_context_t *ctx, const amark_node_t *node,
                                          amark_node_iter_event_t event, void *user_data)
{
    /* 文字列リテラルで書く（MSVC は (char)0x80 などの定数の切り詰めを C4310 で警告する）。末尾の NUL は数えない */
    static const char invalid[] = "a0 \t\n\0\x7f\x80\xff";
    static const char valid[] = "!\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~";
    size_t *failures = (size_t *)user_data;
    size_t i;

    (void)node;
    (void)event;

    for (i = 0; i < sizeof(invalid) - 1; i++)
    {
        if (amark_markdown_context_push_byte_escape(ctx, invalid[i]) != AMARK_ERROR_INVALID_ARGUMENT)
        {
            ++*failures;
        }
    }

    test_allocator_fail_after(0);
    for (i = 0; i < (sizeof(valid) - 1u); i++)
    {
        if ((valid[i] != '~') && (amark_markdown_context_push_byte_escape(ctx, valid[i]) != AMARK_OK))
        {
            ++*failures;
        }
    }

    if (amark_markdown_context_push_single_line(ctx) != AMARK_OK)
    {
        ++*failures;
    }

    test_allocator_never_fail();
    return amark_markdown_context_write(ctx, amark_slice_from_cstr("a~b#c"));
}

/*
 * 引数の検査: ctx が NULL なら AMARK_ERROR_INVALID_ARGUMENT。ASCII の句読点でないバイトは
 * AMARK_ERROR_INVALID_ARGUMENT で範囲を変えない。句読点 32 文字はすべて受け付け、範囲の操作は確保しない
 * （確保の失敗を予約していても成功する）
 */
NAOS_TEST(range_operations_reject_invalid_arguments)
{
    amark_node_registry_t *registry = NULL;
    const amark_node_kind_t *leaf = NULL;
    amark_markdown_renderer_t *renderer = NULL;
    amark_node_t *doc = NULL;
    amark_node_t *paragraph = NULL;
    size_t failures = 0;

    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_markdown_context_push_byte_escape(NULL, '|'));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_markdown_context_push_single_line(NULL));

    test_allocator_install();
    renderer = test_renderer();
    doc = test_document();
    paragraph = test_paragraph(doc, "x");
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_create(&registry));
    leaf = test_add_kind(registry, "leaf", AMARK_NODE_CATEGORY_INLINE, AMARK_NODE_CONTENT_NONE);
    (void)test_kind_child(paragraph, leaf);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, leaf, test_range_args_hook, &failures));
    test_check_render(renderer, doc, "xa~b\\#c\n");
    NAOS_CHECK_UINT_EQ(0, failures);

    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
    amark_node_registry_destroy(registry);
    NAOS_CHECK_UINT_EQ(0, test_allocator_stats().live);
}

/*
 * 範囲を始めても書き込みが失敗すれば、出力先は呼び出し前に戻り、作業領域は残らない。続く描画は範囲のない状態から
 * 始まる（範囲は描画をまたがない）
 */
NAOS_TEST(range_does_not_leak_across_renders)
{
    amark_node_registry_t *registry = NULL;
    const amark_node_kind_t *cell = NULL;
    amark_markdown_renderer_t *renderer = NULL;
    amark_node_t *doc = NULL;
    amark_node_t *node = NULL;
    amark_buffer_t out;
    test_range_t range;
    size_t n;
    amark_error_t error = AMARK_ERROR_NO_MEMORY;

    test_allocator_install();
    renderer = test_renderer();
    doc = test_document();
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_create(&registry));
    cell = test_add_kind(registry, "cell", AMARK_NODE_CATEGORY_BLOCK, AMARK_NODE_CONTENT_INLINES);
    node = test_kind_child(doc, cell);
    test_text(node, "a|b");
    (void)test_child(node, AMARK_NODE_SOFT_BREAK);
    test_text(node, "c");
    test_range_init(&range);
    range.byte = '|';
    range.single_line = true;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, cell, test_range_hook, &range));

    amark_buffer_init(&out);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_buffer_append(&out, "keep", 4));
    for (n = 0; error == AMARK_ERROR_NO_MEMORY; n++)
    {
        test_allocator_fail_after(n);
        error = amark_markdown_renderer_render(renderer, doc, &out);
        test_allocator_never_fail();
        if (error != AMARK_OK)
        {
            NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, error);
            test_check_out(&out, "keep");
        }
    }

    test_check_out(&out, "keepa\\|b c\n");
    amark_buffer_deinit(&out);

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, cell, NULL, NULL));
    test_check_render(renderer, doc, "a|b\nc\n");

    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
    amark_node_registry_destroy(registry);
    NAOS_CHECK_UINT_EQ(0, test_allocator_stats().live);
}

/* ---- 強調のスコープの種別（R-M4） ---- */

/* 強調のスコープの試験の木: 段落 1 つに、span の中の em "a" と em "b"、span の中の em の中の em "x" を並べた文書 */
static amark_node_t *test_make_scope_document(const amark_node_kind_t *span)
{
    amark_node_t *doc = test_document();
    amark_node_t *paragraph = test_child(doc, AMARK_NODE_PARAGRAPH);
    amark_node_t *box = test_kind_child(paragraph, span);

    test_text(test_child(box, AMARK_NODE_EMPHASIS), "a");
    test_text(test_child(box, AMARK_NODE_EMPHASIS), "b");
    test_text(paragraph, " ");
    box = test_kind_child(paragraph, span);
    test_text(test_child(test_child(box, AMARK_NODE_EMPHASIS), AMARK_NODE_EMPHASIS), "x");

    return doc;
}

/*
 * 強調のスコープにした種別では、フックの内容の中の強調を独立したスコープとして計画・検証する（隣り合う強調は異なる
 * 記号になる）。設定しない種別・解除した種別のフックの内容の強調は優先記号だけで計画する（従来どおり）。フックの
 * ない種別には効果がない（自身を出さず子を外側のスコープで出力する）
 */
NAOS_TEST(emphasis_scope_validates_hooked_content)
{
    amark_node_registry_t *registry = NULL;
    const amark_node_kind_t *span = NULL;
    amark_markdown_renderer_t *renderer = test_renderer();
    amark_node_t *doc = NULL;
    test_probe_t probe;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_create(&registry));
    span = test_add_kind(registry, "span", AMARK_NODE_CATEGORY_INLINE, AMARK_NODE_CONTENT_INLINES);
    doc = test_make_scope_document(span);

    /* フックのない種別: 設定しても子を外側のスコープで計画する */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_emphasis_scope(renderer, span, true));
    test_check_render(renderer, doc, "*a*_b_ *_x_*\n");

    test_probe_init(&probe);
    probe.enter_text = "~~";
    probe.exit_text = "~~";
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, span, test_probe_hook, &probe));
    test_check_render(renderer, doc, "~~*a*_b_~~ ~~*_x_*~~\n");

    /* 再設定は何もしない */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_emphasis_scope(renderer, span, true));
    test_check_render(renderer, doc, "~~*a*_b_~~ ~~*_x_*~~\n");

    /* 生 HTML の形の句読点で囲むフックでも同じ */
    probe.enter_text = "<del>";
    probe.exit_text = "</del>";
    test_check_render(renderer, doc, "<del>*a*_b_</del> <del>*_x_*</del>\n");

    /* 解除すると優先記号だけで計画する（検証しない従来の出力） */
    probe.enter_text = "~~";
    probe.exit_text = "~~";
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_emphasis_scope(renderer, span, false));
    test_check_render(renderer, doc, "~~*a**b*~~ ~~**x**~~\n");

    /* 設定していない種別の解除は何もしない */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_emphasis_scope(renderer, span, false));
    test_check_render(renderer, doc, "~~*a**b*~~ ~~**x**~~\n");

    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
    amark_node_registry_destroy(registry);
}

/*
 * スコープの内容の端は句読点とみなす: 内容の端の強調は句読点の隣で開閉し、内容の中の検証で一致しない強調は生 HTML に
 * なる。スコープの外から見たノードは不透明な句読点の 1 文字（外側の強調は句読点の隣で開閉する）
 */
NAOS_TEST(emphasis_scope_edges_are_punctuation)
{
    amark_node_registry_t *registry = NULL;
    const amark_node_kind_t *span = NULL;
    amark_markdown_renderer_t *renderer = test_renderer();
    amark_node_t *doc = test_document();
    amark_node_t *paragraph = test_child(doc, AMARK_NODE_PARAGRAPH);
    amark_node_t *outer = NULL;
    amark_node_t *box = NULL;
    test_probe_t probe;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_create(&registry));
    span = test_add_kind(registry, "span", AMARK_NODE_CATEGORY_INLINE, AMARK_NODE_CONTENT_INLINES);
    test_probe_init(&probe);
    probe.enter_text = "~~";
    probe.exit_text = "~~";
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, span, test_probe_hook, &probe));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_emphasis_scope(renderer, span, true));

    /* strong[span[em "a" em["b"] strong "c"]] "d" */
    outer = test_child(paragraph, AMARK_NODE_STRONG);
    box = test_kind_child(outer, span);
    test_text(test_child(box, AMARK_NODE_EMPHASIS), "a");
    test_text(test_child(test_child(box, AMARK_NODE_EMPHASIS), AMARK_NODE_STRONG), "b");
    test_text(test_child(box, AMARK_NODE_STRONG), "c");
    test_text(paragraph, " d");
    test_check_render(renderer, doc, "**~~*a*_**b**_**c**~~** d\n");

    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
    amark_node_registry_destroy(registry);
}

/* 強調のスコープは、外側のスコープからリンクの中（入れ子のリンクのオートリンクの形）と画像の説明の中を引き継ぐ */
NAOS_TEST(emphasis_scope_inherits_link_and_image)
{
    amark_node_registry_t *registry = NULL;
    const amark_node_kind_t *span = NULL;
    amark_markdown_options_t opts;
    amark_markdown_renderer_t *renderer = NULL;
    amark_node_t *doc = test_document();
    amark_node_t *paragraph = test_child(doc, AMARK_NODE_PARAGRAPH);
    amark_node_t *link = NULL;
    amark_node_t *box = NULL;
    test_probe_t probe;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_create(&registry));
    span = test_add_kind(registry, "span", AMARK_NODE_CATEGORY_INLINE, AMARK_NODE_CONTENT_INLINES);
    amark_markdown_options_init(&opts);
    opts.use_autolinks = false;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_create(&opts, &renderer));
    test_probe_init(&probe);
    probe.enter_text = "~~";
    probe.exit_text = "~~";
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, span, test_probe_hook, &probe));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_emphasis_scope(renderer, span, true));

    /* link(u)[span[link(http://x)["http://x"] em "a" em "b"]] */
    link = test_child(paragraph, AMARK_NODE_LINK);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_url(link, amark_slice_from_cstr("u")));
    box = test_kind_child(link, span);
    link = test_child(box, AMARK_NODE_LINK);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_url(link, amark_slice_from_cstr("http://x")));
    test_text(link, "http://x");
    test_text(test_child(box, AMARK_NODE_EMPHASIS), "a");
    test_text(test_child(box, AMARK_NODE_EMPHASIS), "b");

    /* image(v)[span[em "c" em "d"]] */
    link = test_child(paragraph, AMARK_NODE_IMAGE);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_set_url(link, amark_slice_from_cstr("v")));
    box = test_kind_child(link, span);
    test_text(test_child(box, AMARK_NODE_EMPHASIS), "c");
    test_text(test_child(box, AMARK_NODE_EMPHASIS), "d");

    test_check_render(renderer, doc, "[~~<http://x>*a*_b_~~](u)![~~*c*_d_~~](v)\n");

    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
    amark_node_registry_destroy(registry);
}

/* 引数の検査（NULL、ブロック・葉・標準の種別）と確保の失敗では設定を変えない */
NAOS_TEST(emphasis_scope_rejects_invalid_arguments)
{
    amark_node_registry_t *registry = NULL;
    const amark_node_kind_t *span = NULL;
    const amark_node_kind_t *box = NULL;
    const amark_node_kind_t *pin = NULL;
    amark_markdown_renderer_t *renderer = NULL;
    amark_node_t *doc = NULL;
    test_probe_t probe;

    test_allocator_install();
    renderer = test_renderer();
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_registry_create(&registry));
    span = test_add_kind(registry, "span", AMARK_NODE_CATEGORY_INLINE, AMARK_NODE_CONTENT_INLINES);
    box = test_add_kind(registry, "box", AMARK_NODE_CATEGORY_BLOCK, AMARK_NODE_CONTENT_BLOCKS);
    pin = test_add_kind(registry, "pin", AMARK_NODE_CATEGORY_INLINE, AMARK_NODE_CONTENT_NONE);
    doc = test_make_scope_document(span);
    test_probe_init(&probe);
    probe.enter_text = "~~";
    probe.exit_text = "~~";
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(renderer, span, test_probe_hook, &probe));

    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_markdown_renderer_set_emphasis_scope(NULL, span, true));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_markdown_renderer_set_emphasis_scope(renderer, NULL, true));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_markdown_renderer_set_emphasis_scope(renderer, box, true));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_markdown_renderer_set_emphasis_scope(renderer, pin, true));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_markdown_renderer_set_emphasis_scope(renderer, test_standard(AMARK_NODE_EMPHASIS), true));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_markdown_renderer_set_emphasis_scope(renderer, test_standard(AMARK_NODE_LINK), false));

    test_allocator_fail_after(0);
    NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, amark_markdown_renderer_set_emphasis_scope(renderer, span, true));
    test_allocator_never_fail();
    test_check_render(renderer, doc, "~~*a**b*~~ ~~**x**~~\n");

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_set_emphasis_scope(renderer, span, true));
    test_check_render(renderer, doc, "~~*a*_b_~~ ~~*_x_*~~\n");

    /* 描画の確保の失敗（スコープの計画を含む）は出力先を戻す */
    test_allocator_fail_after(2);
    test_check_render_fails(renderer, doc, AMARK_ERROR_NO_MEMORY);
    test_allocator_never_fail();

    amark_markdown_renderer_destroy(renderer);
    amark_node_destroy(doc);
    amark_node_registry_destroy(registry);
    NAOS_CHECK_UINT_EQ(0, test_allocator_stats().live);
}

/* clang-format off */
NAOS_SUITE(markdown_hook,
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(extension_hooks_are_called_per_event),
    NAOS_ADD_TEST(standard_hook_overrides_replaces_and_unsets),
    NAOS_ADD_TEST(extension_hook_unset_restores_transparency),
    NAOS_ADD_TEST(set_hook_rejects_null_kind),
    NAOS_ADD_TEST(hook_receives_user_data_node_and_event),
    NAOS_ADD_TEST(skip_children_visits_exit_once),
    NAOS_ADD_TEST(skip_children_exit_error_aborts),
    NAOS_ADD_TEST(skipped_list_keeps_sibling_marks),
    NAOS_ADD_TEST(render_default_delegates_current_event),
    NAOS_ADD_TEST(unregistered_extension_is_transparent),
    NAOS_ADD_TEST(hook_error_aborts_and_rolls_back),
    NAOS_ADD_TEST(context_write_operations),
    NAOS_ADD_TEST(context_write_escaped_uses_text_context),
    NAOS_ADD_TEST(context_ensure_operations),
    NAOS_ADD_TEST(context_prefix_operations),
    NAOS_ADD_TEST(prefix_is_restored_on_exit),
    NAOS_ADD_TEST(context_get_options),
    NAOS_ADD_TEST(hook_output_adjacent_to_emphasis),
    NAOS_ADD_TEST(enter_only_delegate_heading_state_is_confined),
    NAOS_ADD_TEST(enter_only_delegate_paragraph_wrap_is_confined),
    NAOS_ADD_TEST(enter_only_delegate_emphasis_count_is_confined),
    NAOS_ADD_TEST(emphasis_plan_follows_skipped_and_delegated_nodes),
    NAOS_ADD_TEST(text_escaper_without_decide_always_escapes),
    NAOS_ADD_TEST(text_escaper_is_not_called_for_builtin_escapes),
    NAOS_ADD_TEST(text_escaper_receives_text_offset_and_line_start),
    NAOS_ADD_TEST(text_escaper_line_start_includes_wrap_positions),
    NAOS_ADD_TEST(spaces_line_break_after_hook_output_uses_backslash),
    NAOS_ADD_TEST(text_escaper_applies_to_write_escaped),
    NAOS_ADD_TEST(text_escaper_multiple_registrations),
    NAOS_ADD_TEST(text_escaper_rejects_invalid_arguments),
    NAOS_ADD_TEST(text_escaper_allocation_failure_keeps_renderer),
    NAOS_ADD_TEST(text_escaper_absent_keeps_output),
    NAOS_ADD_TEST(byte_escape_applies_to_all_output_in_range),
    NAOS_ADD_TEST(byte_escape_nested_ranges_restore_outer),
    NAOS_ADD_TEST(single_line_range_writes_breaks_as_space_without_wrap),
    NAOS_ADD_TEST(single_line_nested_ranges_restore_outer),
    NAOS_ADD_TEST(single_line_breaks_follow_emphasis_plan),
    NAOS_ADD_TEST(range_operations_reject_invalid_arguments),
    NAOS_ADD_TEST(range_does_not_leak_across_renders),
    NAOS_ADD_TEST(emphasis_scope_validates_hooked_content),
    NAOS_ADD_TEST(emphasis_scope_edges_are_punctuation),
    NAOS_ADD_TEST(emphasis_scope_inherits_link_and_image),
    NAOS_ADD_TEST(emphasis_scope_rejects_invalid_arguments)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(markdown_hook)
)
/* clang-format on */
