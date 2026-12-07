/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * C++ から包括ヘッダを include し、公開 API を C リンケージで呼べる（リンクできる）ことを確かめる。
 * 追記専用。後続の spec は自分の主要 API の呼び出しを、spec 名のコメント付きブロックとして
 * calls_public_api の末尾に追記する（他の spec のブロックを書き換えない）。
 * 呼び出しの確認には NAOS_CHECK* だけを使う（NAOS_REQUIRE* は longjmp で抜けるため、
 * デストラクタを持つ局所変数と併用できない）。
 */
#include <amark/amark.h>

#include <naos/naos.h>

#include <cstring>

NAOS_TEST(calls_public_api)
{
    /* foundation */
    {
        const char *version = amark_version_string();

        NAOS_CHECK_UINT_EQ(AMARK_VERSION_NUMBER, amark_version_number());
        NAOS_CHECK_TRUE(version != nullptr);
        NAOS_CHECK_TRUE((version != nullptr) && (std::strcmp(version, AMARK_VERSION_STRING) == 0));
    }

    /* foundation: エラーの文字列化、スライスの生成、バッファの追記と後片付け */
    {
        const char *message = amark_error_string(AMARK_ERROR_NO_MEMORY);
        amark_slice_t slice = amark_slice_from_cstr("abc");
        amark_buffer_t buf;

        NAOS_CHECK_TRUE((message != nullptr) && (message[0] != '\0'));
        NAOS_CHECK_UINT_EQ(3u, slice.len);

        amark_buffer_init(&buf);
        NAOS_CHECK_INT_EQ(AMARK_OK, amark_buffer_append_slice(&buf, slice));
        NAOS_CHECK_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&buf, "def"));
        NAOS_CHECK_UINT_EQ(6u, buf.len);
        NAOS_CHECK_TRUE((buf.data != nullptr) && (std::strcmp(buf.data, "abcdef") == 0));
        amark_buffer_deinit(&buf);
        NAOS_CHECK_TRUE(buf.data == nullptr);
        NAOS_CHECK_UINT_EQ(0u, buf.len);
    }

    /* node-tree: 木の生成、子の追加、走査、破棄 */
    {
        amark_node_t *doc = nullptr;
        amark_node_t *paragraph = nullptr;
        amark_node_t *text = nullptr;
        amark_node_iter_t iter;
        amark_node_iter_event_t event;
        unsigned events = 0;

        NAOS_CHECK_INT_EQ(AMARK_OK, amark_node_create(AMARK_NODE_DOCUMENT, &doc));
        NAOS_CHECK_INT_EQ(AMARK_OK, amark_node_create(AMARK_NODE_PARAGRAPH, &paragraph));
        NAOS_CHECK_INT_EQ(AMARK_OK, amark_node_create(AMARK_NODE_TEXT, &text));
        NAOS_CHECK_INT_EQ(AMARK_OK, amark_node_set_literal(text, amark_slice_from_cstr("hi")));
        NAOS_CHECK_INT_EQ(AMARK_OK, amark_node_append_child(paragraph, text));
        NAOS_CHECK_INT_EQ(AMARK_OK, amark_node_append_child(doc, paragraph));
        NAOS_CHECK_TRUE(amark_node_get_parent(text) == paragraph);
        NAOS_CHECK_TRUE(amark_node_get_first_child(doc) == paragraph);

        /* doc ENTER、paragraph ENTER、text ENTER、paragraph EXIT、doc EXIT */
        amark_node_iter_init(&iter, doc);
        while ((event = amark_node_iter_next(&iter)) != AMARK_NODE_ITER_DONE)
        {
            if ((events == 2u) && (event == AMARK_NODE_ITER_ENTER))
            {
                NAOS_CHECK_TRUE(amark_node_iter_get_node(&iter) == text);
            }

            events++;
        }

        NAOS_CHECK_UINT_EQ(5u, events);
        NAOS_CHECK_INT_EQ(AMARK_NODE_ITER_DONE, amark_node_iter_get_event(&iter));

        amark_node_destroy(doc);
    }

    /*
     * parser-core: 方言の生成、テスト用でない最小の拡張（"***" だけの行を区切り線にするブロック構文。
     * C++11 の値初期化と代入で記述子を作り、コールバックは捕捉のないラムダを関数ポインタに変換する）の追加、
     * 一括パース、文書と方言の破棄
     */
    {
        amark_block_syntax_t rule = amark_block_syntax_t();
        const amark_block_syntax_t *blocks[1] = {&rule};
        amark_extension_desc_t desc = amark_extension_desc_t();
        amark_extension_t *ext = nullptr;
        amark_dialect_t *dialect = nullptr;
        amark_node_t *doc = nullptr;
        static const char input[] = "a\r\n  ***\nb";

        rule.name = amark_slice_from_cstr("cxx_rule");
        rule.start_chars = "*";
        rule.content = AMARK_BLOCK_CONTENT_NONE;
        rule.user_data = &rule;
        rule.start = [](amark_block_context_t *ctx, void *user_data,
                        amark_block_start_result_t *result) -> amark_error_t
        {
            amark_slice_t line = amark_block_context_get_line(ctx);
            size_t pos = amark_block_context_get_first_nonspace(ctx);
            size_t count = 0;
            amark_node_t *node = nullptr;
            amark_error_t err;

            *result = AMARK_BLOCK_START_NONE;
            while (((pos + count) < line.len) && (line.data[pos + count] == '*'))
            {
                count++;
            }

            if ((amark_block_context_get_indent(ctx) > 3u) || (count < 3u) || ((pos + count) != line.len))
            {
                return AMARK_OK;
            }

            err = amark_node_create(AMARK_NODE_THEMATIC_BREAK, &node);
            if (err != AMARK_OK)
            {
                return err;
            }

            amark_block_context_skip_to_nonspace(ctx);
            amark_block_context_advance(ctx, count);
            *result = AMARK_BLOCK_START_LEAF;

            /* node の所有は成否にかかわらずエンジンに移る */
            return amark_block_context_open(ctx, static_cast<const amark_block_syntax_t *>(user_data), node, nullptr);
        };

        desc.name = amark_slice_from_cstr("cxx_rule");
        desc.block_syntaxes = blocks;
        desc.block_syntax_count = 1;

        NAOS_CHECK_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
        NAOS_CHECK_INT_EQ(AMARK_OK, amark_extension_create(&desc, &ext));
        NAOS_CHECK_INT_EQ(AMARK_OK, amark_dialect_add_extension(dialect, ext));
        NAOS_CHECK_TRUE(amark_dialect_find_extension(dialect, amark_slice_from_cstr("cxx_rule")) == ext);
        NAOS_CHECK_INT_EQ(AMARK_OK, amark_parser_parse(dialect, input, sizeof(input) - 1, nullptr, &doc));

        /* 段落 "a"、区切り線、段落 "b" */
        if (doc != nullptr)
        {
            amark_node_t *first = amark_node_get_first_child(doc);
            amark_node_t *second = amark_node_get_next(first);
            amark_node_t *third = amark_node_get_next(second);
            amark_slice_t text = amark_node_get_literal(amark_node_get_first_child(third));

            NAOS_CHECK_INT_EQ(AMARK_NODE_DOCUMENT, amark_node_get_type(doc));
            NAOS_CHECK_INT_EQ(AMARK_NODE_PARAGRAPH, amark_node_get_type(first));
            NAOS_CHECK_INT_EQ(AMARK_NODE_THEMATIC_BREAK, amark_node_get_type(second));
            NAOS_CHECK_INT_EQ(AMARK_NODE_PARAGRAPH, amark_node_get_type(third));
            NAOS_CHECK_TRUE(amark_node_get_next(third) == nullptr);
            NAOS_CHECK_TRUE((text.len == 1u) && (text.data != nullptr) && (text.data[0] == 'b'));
        }

        amark_node_destroy(doc);
        amark_dialect_destroy(dialect);
    }

    /*
     * html-renderer: API で組んだ木の単発描画と、標準種別（段落）にフックを登録したレンダラでの描画。
     * フックは捕捉のないラムダを関数ポインタに変換し、組み込みの出力を前後のマークで囲む（段落の ENTER
     * の組み込みの出力は、直前の "[" の後に改行を補う）
     */
    {
        amark_node_t *doc = nullptr;
        amark_node_t *paragraph = nullptr;
        amark_node_t *text = nullptr;
        amark_html_options_t opts;
        amark_html_renderer_t *renderer = nullptr;
        amark_html_render_fn_t hook = nullptr;
        amark_buffer_t out;
        int calls = 0;

        NAOS_CHECK_INT_EQ(AMARK_OK, amark_node_create(AMARK_NODE_DOCUMENT, &doc));
        NAOS_CHECK_INT_EQ(AMARK_OK, amark_node_create(AMARK_NODE_PARAGRAPH, &paragraph));
        NAOS_CHECK_INT_EQ(AMARK_OK, amark_node_create(AMARK_NODE_TEXT, &text));
        NAOS_CHECK_INT_EQ(AMARK_OK, amark_node_set_literal(text, amark_slice_from_cstr("a<b")));
        NAOS_CHECK_INT_EQ(AMARK_OK, amark_node_append_child(paragraph, text));
        NAOS_CHECK_INT_EQ(AMARK_OK, amark_node_append_child(doc, paragraph));

        amark_html_options_init(&opts);
        amark_buffer_init(&out);
        NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_render(doc, &opts, &out));
        NAOS_CHECK_TRUE((out.data != nullptr) && (std::strcmp(out.data, "<p>a&lt;b</p>\n") == 0));
        amark_buffer_deinit(&out);

        hook = [](amark_html_context_t *ctx, const amark_node_t *node, amark_node_iter_event_t event,
                  void *user_data) -> amark_error_t
        {
            amark_error_t err;

            (void)node;
            (*static_cast<int *>(user_data))++;
            if (event == AMARK_NODE_ITER_EXIT)
            {
                err = amark_html_context_render_default(ctx);
                if (err != AMARK_OK)
                {
                    return err;
                }

                return amark_html_context_write(ctx, amark_slice_from_cstr("]"));
            }

            err = amark_html_context_write(ctx, amark_slice_from_cstr("["));
            if (err != AMARK_OK)
            {
                return err;
            }

            return amark_html_context_render_default(ctx);
        };

        NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_renderer_create(&opts, &renderer));
        NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_renderer_set_hook(
                                        renderer, amark_node_kind_get_standard(AMARK_NODE_PARAGRAPH), hook, &calls));

        amark_buffer_init(&out);
        NAOS_CHECK_INT_EQ(AMARK_OK, amark_html_renderer_render(renderer, doc, &out));
        NAOS_CHECK_INT_EQ(2, calls);
        NAOS_CHECK_TRUE((out.data != nullptr) && (std::strcmp(out.data, "[\n<p>a&lt;b</p>\n]") == 0));
        amark_buffer_deinit(&out);

        amark_html_renderer_destroy(renderer);
        amark_node_destroy(doc);
    }

    /* commonmark: 規則の生成（amark/syntax.h）、プリセットの生成（amark/cmark.h）、簡易変換（amark/cmark_html.h） */
    {
        amark_extension_t *ext = nullptr;
        amark_dialect_t *dialect = nullptr;
        amark_buffer_t out;
        static const char input[] = "# a\n\n*b* <i>c</i>";

        NAOS_CHECK_INT_EQ(AMARK_OK, amark_syntax_emphasis_create(&ext));
        NAOS_CHECK_NOT_NULL(ext);
        amark_extension_destroy(ext);

        NAOS_CHECK_TRUE(std::strcmp(amark_cmark_spec_version(), AMARK_CMARK_SPEC_VERSION) == 0);

        NAOS_CHECK_INT_EQ(AMARK_OK, amark_cmark_dialect_create(&dialect));
        NAOS_CHECK_UINT_EQ(17u, amark_dialect_get_extension_count(dialect));
        amark_dialect_destroy(dialect);

        amark_buffer_init(&out);
        NAOS_CHECK_INT_EQ(AMARK_OK, amark_cmark_convert_to_html(input, sizeof(input) - 1, nullptr, nullptr, &out));
        NAOS_CHECK_TRUE((out.data != nullptr) &&
                        (std::strcmp(out.data, "<h1>a</h1>\n<p><em>b</em> <!-- raw HTML omitted -->c"
                                               "<!-- raw HTML omitted --></p>\n") == 0));
        amark_buffer_deinit(&out);
    }

    /*
     * markdown-renderer: API で組んだ木の単発描画と、標準種別（段落）にフックを登録したレンダラでの描画。
     * フックは捕捉のないラムダを関数ポインタに変換し、組み込みの出力を前後のマークで囲む（段落の ENTER の
     * 組み込みの出力はブロックの区切りだけで、文書の先頭では何も出さない。text の '*' はエスケープされる）
     */
    {
        amark_node_t *doc = nullptr;
        amark_node_t *paragraph = nullptr;
        amark_node_t *text = nullptr;
        amark_markdown_options_t opts;
        amark_markdown_renderer_t *renderer = nullptr;
        amark_markdown_render_fn_t hook = nullptr;
        amark_buffer_t out;
        int calls = 0;

        NAOS_CHECK_INT_EQ(AMARK_OK, amark_node_create(AMARK_NODE_DOCUMENT, &doc));
        NAOS_CHECK_INT_EQ(AMARK_OK, amark_node_create(AMARK_NODE_PARAGRAPH, &paragraph));
        NAOS_CHECK_INT_EQ(AMARK_OK, amark_node_create(AMARK_NODE_TEXT, &text));
        NAOS_CHECK_INT_EQ(AMARK_OK, amark_node_set_literal(text, amark_slice_from_cstr("a*b")));
        NAOS_CHECK_INT_EQ(AMARK_OK, amark_node_append_child(paragraph, text));
        NAOS_CHECK_INT_EQ(AMARK_OK, amark_node_append_child(doc, paragraph));

        amark_markdown_options_init(&opts);
        NAOS_CHECK_INT_EQ('-', opts.bullet_char);
        NAOS_CHECK_INT_EQ(AMARK_MARKDOWN_HEADING_ATX, opts.heading_style);
        amark_buffer_init(&out);
        NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_render(doc, &opts, &out));
        NAOS_CHECK_TRUE((out.data != nullptr) && (std::strcmp(out.data, "a\\*b\n") == 0));
        amark_buffer_deinit(&out);

        hook = [](amark_markdown_context_t *ctx, const amark_node_t *node, amark_node_iter_event_t event,
                  void *user_data) -> amark_error_t
        {
            amark_error_t err;

            (void)node;
            (*static_cast<int *>(user_data))++;
            if (event == AMARK_NODE_ITER_EXIT)
            {
                err = amark_markdown_context_render_default(ctx);
                if (err != AMARK_OK)
                {
                    return err;
                }

                return amark_markdown_context_write(ctx, amark_slice_from_cstr("]"));
            }

            err = amark_markdown_context_render_default(ctx);
            if (err != AMARK_OK)
            {
                return err;
            }

            return amark_markdown_context_write(ctx, amark_slice_from_cstr("["));
        };

        NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_renderer_create(&opts, &renderer));
        NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_renderer_set_hook(
                                        renderer, amark_node_kind_get_standard(AMARK_NODE_PARAGRAPH), hook, &calls));
        /* 強調のスコープ（R-M4）は子を取りうるインラインの拡張種別だけ（標準種別は不正な引数。bool の引数） */
        NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                          amark_markdown_renderer_set_emphasis_scope(
                              renderer, amark_node_kind_get_standard(AMARK_NODE_PARAGRAPH), true));

        amark_buffer_init(&out);
        NAOS_CHECK_INT_EQ(AMARK_OK, amark_markdown_renderer_render(renderer, doc, &out));
        NAOS_CHECK_INT_EQ(2, calls);
        NAOS_CHECK_TRUE((out.data != nullptr) && (std::strcmp(out.data, "[a\\*b]\n") == 0));
        amark_buffer_deinit(&out);

        amark_markdown_renderer_destroy(renderer);
        amark_node_destroy(doc);
    }

    /*
     * gfm: 規則の拡張名（amark/syntax.h）、拡張のノード種別の名前と列挙（amark/syntax_node.h）、仕様の版
     * （amark/gfm.h）が C++ から使えること。関数の呼び出しは、定義を足すタスクがこのブロックに追記する
     */
    {
        amark_syntax_table_alignment_t alignment = AMARK_SYNTAX_TABLE_ALIGN_CENTER;
        amark_syntax_task_state_t state = AMARK_SYNTAX_TASK_CHECKED;

        NAOS_CHECK_TRUE(std::strcmp(AMARK_SYNTAX_TABLE_NAME, "table") == 0);
        NAOS_CHECK_TRUE(std::strcmp(AMARK_SYNTAX_TASK_LIST_ITEM_NAME, "task_list_item") == 0);
        NAOS_CHECK_TRUE(std::strcmp(AMARK_SYNTAX_STRIKETHROUGH_NAME, "strikethrough") == 0);
        NAOS_CHECK_TRUE(std::strcmp(AMARK_SYNTAX_EXTENDED_AUTOLINK_NAME, "extended_autolink") == 0);
        NAOS_CHECK_TRUE(std::strcmp(AMARK_SYNTAX_TAGFILTER_NAME, "tagfilter") == 0);
        NAOS_CHECK_TRUE(std::strcmp(AMARK_SYNTAX_STRONG_MERGE_NAME, "strong_merge") == 0);
        NAOS_CHECK_TRUE(std::strcmp(AMARK_SYNTAX_TABLE_KIND_NAME, "table") == 0);
        NAOS_CHECK_TRUE(std::strcmp(AMARK_SYNTAX_TABLE_ROW_KIND_NAME, "table_row") == 0);
        NAOS_CHECK_TRUE(std::strcmp(AMARK_SYNTAX_TABLE_CELL_KIND_NAME, "table_cell") == 0);
        NAOS_CHECK_TRUE(std::strcmp(AMARK_SYNTAX_STRIKETHROUGH_KIND_NAME, "strikethrough") == 0);
        NAOS_CHECK_TRUE(std::strcmp(AMARK_SYNTAX_TASK_LIST_MARKER_KIND_NAME, "task_list_marker") == 0);
        NAOS_CHECK_INT_EQ(3, static_cast<int>(alignment));
        NAOS_CHECK_INT_EQ(2, static_cast<int>(state));
        NAOS_CHECK_TRUE(std::strcmp(AMARK_GFM_SPEC_VERSION, "0.29-gfm") == 0);
        NAOS_CHECK_TRUE(std::strcmp(AMARK_GFM_REFERENCE_VERSION, "0.29.0.gfm.14") == 0);
        NAOS_CHECK_TRUE(std::strcmp(amark_gfm_spec_version(), AMARK_GFM_SPEC_VERSION) == 0);
        NAOS_CHECK_TRUE(std::strcmp(amark_gfm_reference_version(), AMARK_GFM_REFERENCE_VERSION) == 0);

        /* テーブルの規則: 生成関数と、表・行・セルのアクセサ */
        {
            amark_extension_t *table_ext = nullptr;
            amark_node_t *table = nullptr;
            amark_node_t *row = nullptr;
            amark_node_t *cell = nullptr;

            NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_syntax_table_create(nullptr));
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_table_create(&table_ext));
            NAOS_REQUIRE_INT_EQ(
                AMARK_OK,
                amark_node_create_with_kind(
                    amark_extension_find_kind(table_ext, amark_slice_from_cstr(AMARK_SYNTAX_TABLE_KIND_NAME)), &table));
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create_with_kind(
                                              amark_extension_find_kind(
                                                  table_ext, amark_slice_from_cstr(AMARK_SYNTAX_TABLE_ROW_KIND_NAME)),
                                              &row));
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create_with_kind(
                                              amark_extension_find_kind(
                                                  table_ext, amark_slice_from_cstr(AMARK_SYNTAX_TABLE_CELL_KIND_NAME)),
                                              &cell));
            NAOS_CHECK_INT_EQ(AMARK_OK, amark_node_append_child(table, row));
            NAOS_CHECK_INT_EQ(AMARK_OK, amark_node_append_child(row, cell));

            NAOS_CHECK_TRUE(amark_syntax_table_row_is_header(row));
            NAOS_CHECK_UINT_EQ(1u, amark_syntax_table_get_column_count(table));
            NAOS_CHECK_INT_EQ(AMARK_OK, amark_syntax_table_cell_set_alignment(cell, AMARK_SYNTAX_TABLE_ALIGN_LEFT));
            NAOS_CHECK_INT_EQ(AMARK_SYNTAX_TABLE_ALIGN_LEFT, amark_syntax_table_cell_get_alignment(cell));
            NAOS_CHECK_INT_EQ(AMARK_OK,
                              amark_syntax_table_set_column_alignment(table, 0, AMARK_SYNTAX_TABLE_ALIGN_RIGHT));
            NAOS_CHECK_INT_EQ(AMARK_SYNTAX_TABLE_ALIGN_RIGHT, amark_syntax_table_get_column_alignment(table, 0));

            amark_node_destroy(table);
            amark_extension_destroy(table_ext);
        }

        /* 取り消し線の規則: 生成関数と、種別のノードの作成 */
        {
            amark_extension_t *strike_ext = nullptr;
            amark_node_t *strike = nullptr;

            NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_syntax_strikethrough_create(nullptr));
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_strikethrough_create(&strike_ext));
            NAOS_REQUIRE_INT_EQ(
                AMARK_OK,
                amark_node_create_with_kind(
                    amark_extension_find_kind(strike_ext, amark_slice_from_cstr(AMARK_SYNTAX_STRIKETHROUGH_KIND_NAME)),
                    &strike));

            amark_node_destroy(strike);
            amark_extension_destroy(strike_ext);
        }

        /* 拡張オートリンクの規則: 生成関数（ノード種別を持たない） */
        {
            amark_extension_t *autolink_ext = nullptr;

            NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_syntax_extended_autolink_create(nullptr));
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_extended_autolink_create(&autolink_ext));
            NAOS_CHECK_UINT_EQ(0u, amark_extension_get_kind_count(autolink_ext));

            amark_extension_destroy(autolink_ext);
        }

        /* タスクリスト項目の規則: 生成関数と、マーカー・項目の状態のアクセサ */
        {
            amark_extension_t *task_ext = nullptr;
            amark_node_t *item = nullptr;
            amark_node_t *paragraph = nullptr;

            NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_syntax_task_list_item_create(nullptr));
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_task_list_item_create(&task_ext));
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create(AMARK_NODE_ITEM, &item));
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create(AMARK_NODE_PARAGRAPH, &paragraph));
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_append_child(item, paragraph));

            NAOS_CHECK_INT_EQ(AMARK_SYNTAX_TASK_NONE, amark_syntax_task_list_item_get_state(item));
            NAOS_CHECK_INT_EQ(
                AMARK_OK,
                amark_syntax_task_list_item_set_state(
                    item,
                    amark_extension_find_kind(task_ext, amark_slice_from_cstr(AMARK_SYNTAX_TASK_LIST_MARKER_KIND_NAME)),
                    AMARK_SYNTAX_TASK_UNCHECKED));
            NAOS_CHECK_FALSE(amark_syntax_task_list_marker_is_checked(amark_node_get_first_child(paragraph)));
            NAOS_CHECK_INT_EQ(AMARK_OK,
                              amark_syntax_task_list_marker_set_checked(amark_node_get_first_child(paragraph), true));
            NAOS_CHECK_INT_EQ(AMARK_SYNTAX_TASK_CHECKED, amark_syntax_task_list_item_get_state(item));

            amark_node_destroy(item);
            amark_extension_destroy(task_ext);
        }

        /* 出力だけの規則 tagfilter と strong_merge: 生成関数（ノード種別を持たない） */
        {
            amark_extension_t *tagfilter_ext = nullptr;
            amark_extension_t *strong_merge_ext = nullptr;

            NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_syntax_tagfilter_create(nullptr));
            NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_syntax_strong_merge_create(nullptr));
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_tagfilter_create(&tagfilter_ext));
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_strong_merge_create(&strong_merge_ext));
            NAOS_CHECK_UINT_EQ(0u, amark_extension_get_kind_count(tagfilter_ext));
            NAOS_CHECK_UINT_EQ(0u, amark_extension_get_kind_count(strong_merge_ext));

            amark_extension_destroy(strong_merge_ext);
            amark_extension_destroy(tagfilter_ext);
        }

        /* HTML の登録関数: 取り消し線を足した方言のフックを登録し、取り消し線が <del> で出力される */
        {
            amark_dialect_t *strike_dialect = nullptr;
            amark_extension_t *strike_ext = nullptr;
            amark_html_renderer_t *gfm_renderer = nullptr;
            amark_node_t *strike_doc = nullptr;
            amark_node_t *strike_para = nullptr;
            amark_node_t *strike = nullptr;
            amark_buffer_t strike_out;

            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_dialect_create(&strike_dialect));
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_strikethrough_create(&strike_ext));
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(strike_dialect, strike_ext));
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_create(nullptr, &gfm_renderer));
            NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_syntax_html_register(nullptr, strike_dialect));
            NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_syntax_html_register(gfm_renderer, nullptr));
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_html_register(gfm_renderer, strike_dialect));

            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(strike_dialect, "~~a~~", 5, nullptr, &strike_doc));
            strike_para = amark_node_get_first_child(strike_doc);
            strike = amark_node_get_first_child(strike_para);
            NAOS_CHECK_TRUE(
                amark_node_get_kind(strike) ==
                amark_dialect_find_kind(strike_dialect, amark_slice_from_cstr(AMARK_SYNTAX_STRIKETHROUGH_KIND_NAME)));
            amark_buffer_init(&strike_out);
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_html_renderer_render(gfm_renderer, strike_doc, &strike_out));
            NAOS_CHECK_STR_EQ("<p><del>a</del></p>\n", strike_out.data);

            amark_buffer_deinit(&strike_out);
            amark_node_destroy(strike_doc);
            amark_html_renderer_destroy(gfm_renderer);
            amark_dialect_destroy(strike_dialect);
        }

        /* Markdown の登録関数: テーブルを足した方言のフックを登録し、表が Markdown の表として出力される */
        {
            amark_dialect_t *table_dialect = nullptr;
            amark_extension_t *table_ext = nullptr;
            amark_markdown_renderer_t *md_renderer = nullptr;
            amark_node_t *table_doc = nullptr;
            amark_buffer_t table_out;

            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_cmark_dialect_create(&table_dialect));
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_table_create(&table_ext));
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_add_extension(table_dialect, table_ext));
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_create(nullptr, &md_renderer));
            NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_syntax_markdown_register(nullptr, table_dialect));
            NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_syntax_markdown_register(md_renderer, nullptr));
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_syntax_markdown_register(md_renderer, table_dialect));

            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(table_dialect, "a|b\n-|:-\n", 9, nullptr, &table_doc));
            amark_buffer_init(&table_out);
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_markdown_renderer_render(md_renderer, table_doc, &table_out));
            NAOS_CHECK_STR_EQ("| a | b |\n| --- | :-- |\n", table_out.data);

            amark_buffer_deinit(&table_out);
            amark_node_destroy(table_doc);
            amark_markdown_renderer_destroy(md_renderer);
            amark_dialect_destroy(table_dialect);
        }

        /* GFM 方言プリセット: 23 個の拡張を含む、凍結されていない方言 */
        {
            amark_dialect_t *gfm_dialect = nullptr;

            NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_gfm_dialect_create(nullptr));
            NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_gfm_dialect_create(&gfm_dialect));
            NAOS_CHECK_UINT_EQ(23u, amark_dialect_get_extension_count(gfm_dialect));
            NAOS_CHECK_FALSE(amark_dialect_is_frozen(gfm_dialect));
            NAOS_CHECK_NOT_NULL(
                amark_dialect_find_extension(gfm_dialect, amark_slice_from_cstr(AMARK_SYNTAX_STRONG_MERGE_NAME)));

            amark_dialect_destroy(gfm_dialect);
        }

        /* HTML への簡易変換: 既存の内容の後ろに、拡張のノードと入れ子の strong の HTML を追記する */
        {
            static const char gfm_input[] = "a|b\n-|-\n~~c~~|****d****\n";
            amark_buffer_t gfm_out;

            amark_buffer_init(&gfm_out);
            NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                              amark_gfm_convert_to_html(gfm_input, sizeof(gfm_input) - 1, nullptr, nullptr, nullptr));
            NAOS_CHECK_INT_EQ(AMARK_OK, amark_buffer_append_cstr(&gfm_out, "pre:"));
            NAOS_CHECK_INT_EQ(AMARK_OK,
                              amark_gfm_convert_to_html(gfm_input, sizeof(gfm_input) - 1, nullptr, nullptr, &gfm_out));
            NAOS_CHECK_TRUE(
                (gfm_out.data != nullptr) &&
                (std::strcmp(gfm_out.data, "pre:<table>\n<thead>\n<tr>\n<th>a</th>\n<th>b</th>\n</tr>\n"
                                           "</thead>\n<tbody>\n<tr>\n<td><del>c</del></td>\n"
                                           "<td><strong>d</strong></td>\n</tr>\n</tbody>\n</table>\n") == 0));
            amark_buffer_deinit(&gfm_out);
        }
    }
}

/* clang-format off */
NAOS_SUITE(cxx_header,
    NAOS_ADD_TEST(calls_public_api)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(cxx_header)
)
/* clang-format on */
