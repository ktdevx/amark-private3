/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * パーサ: 解析オプション、パーサの寿命と状態（Ready / Finished / Failed）、供給・終了・リセット・一括パース。
 *
 * パーサはブロック段階とインライン段階をつなぐ唯一の場所である。供給（feed）は入力を前処理に渡して、
 * 完成した行をすべてブロック段階で処理する。終了（finish）は残りの行と文書の終わりのクローズの後、
 * 文書を文書順に走査してブロック記録のインライン対象をインライン段階に渡し、最後に隣接テキストを
 * まとめ、後処理を凍結時の順に呼ぶ（12.1、12.2）。定義テーブルは解析ごとに作り直し、解析の後片付けで値を
 * 登録順に後片付けする（8.1、8.2）。拡張ごとの解析状態は解析の開始で方言の拡張の追加順に生成し、解析の
 * 後片付け（完了・失敗・リセット・破棄）で追加順の逆に 1 回ずつ後片付けする（8.3）。ブロック段階と
 * インライン段階は状態の配列を参照し、呼び出し中の部品を含む拡張の添字で引く。解析中に失敗したら、
 * 未完成の文書と解析の状態を解放して Failed にする（16.3）。
 */
#include "parser/parser_internal.h"

#include <amark/memory.h>
#include <amark/node_iter.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * 定義テーブルのハッシュの種: パーサのアドレスと解析を始めた回数を混ぜる。固定パターンの衝突攻撃を
 * 避けるためのもので、暗号学的な強さは求めない（同じパーサの同じ回の解析では決定的）
 */
static size_t amark_parser_definition_seed(const amark_parser_t *parser)
{
    uint64_t h = (uint64_t)(uintptr_t)parser;

    h ^= (uint64_t)parser->generation * 0x9E3779B97F4A7C15ull;
    h ^= h >> 33;
    h *= 0xFF51AFD7ED558CCDull;
    h ^= h >> 33;

    return (size_t)(h ^ (h >> 32));
}

void *amark_parser_extension_state(void *const *states, size_t extension_index)
{
    if ((states == NULL) || (extension_index == AMARK_EXTENSION_INDEX_NONE))
    {
        return NULL;
    }

    return states[extension_index];
}

/*
 * 拡張ごとの解析状態のうち、添字 [0, count) の状態を追加順の逆に後片付けし、空にする。状態を宣言しない
 * 拡張の要素は NULL のまま
 */
static void amark_parser_destroy_states(amark_parser_t *parser, size_t count)
{
    while (count > 0)
    {
        const amark_extension_t *ext;

        count--;
        ext = parser->dialect->extensions[count];
        if (ext->state_destroy != NULL)
        {
            ext->state_destroy(parser->extension_states[count], ext->user_data);
        }

        parser->extension_states[count] = NULL;
    }
}

/*
 * 拡張ごとの解析状態を方言の拡張の追加順に生成する（8.3）。state_create のエラーはそのまま返し、作成済みの
 * 状態を追加順の逆に後片付けする
 */
static amark_error_t amark_parser_create_states(amark_parser_t *parser)
{
    size_t i;
    amark_error_t err;

    for (i = 0; i < parser->extension_count; i++)
    {
        const amark_extension_t *ext = parser->dialect->extensions[i];
        void *state = NULL;

        if (ext->state_create == NULL)
        {
            continue;
        }

        err = ext->state_create(&state, ext->user_data);
        if (err != AMARK_OK)
        {
            amark_parser_destroy_states(parser, i);
            return err;
        }

        parser->extension_states[i] = state;
    }

    return AMARK_OK;
}

/*
 * 解析を始める: 子のない文書ノードを作り、それを底にブロック段階を初期化し、空の定義テーブルと拡張ごとの
 * 解析状態の配列をブロック段階とインライン段階に渡し、拡張ごとの解析状態を生成して Ready にする。失敗時は
 * 作ったものを解放し、パーサを解析中でない状態のまま（state は変えない）エラーを返す
 */
static amark_error_t amark_parser_begin(amark_parser_t *parser)
{
    amark_node_t *document = NULL;
    amark_error_t err;

    err = amark_node_create(AMARK_NODE_DOCUMENT, &document);
    if (err != AMARK_OK)
    {
        return err;
    }

    err = amark_block_engine_init(&parser->blocks, parser->dialect, &parser->options, document);
    if (err != AMARK_OK)
    {
        amark_node_destroy(document);
        return err;
    }

    parser->generation++;
    amark_definition_table_init(&parser->definitions, amark_parser_definition_seed(parser));
    parser->blocks.definitions = &parser->definitions;
    amark_inline_engine_init(&parser->inlines, parser->dialect, &parser->definitions, document,
                             parser->options.max_bracket_depth);
    parser->blocks.extension_states = parser->extension_states;
    parser->inlines.extension_states = parser->extension_states;

    err = amark_parser_create_states(parser);
    if (err != AMARK_OK)
    {
        amark_inline_engine_deinit(&parser->inlines);
        amark_definition_table_deinit(&parser->definitions);
        amark_block_engine_deinit(&parser->blocks);
        amark_node_destroy(document);
        return err;
    }

    parser->document = document;
    parser->state = AMARK_PARSER_STATE_READY;

    return AMARK_OK;
}

/*
 * 解析の後片付け（完了・失敗・リセット・破棄で共通）: ブロック段階（閉じられずに残ったブロックの状態、
 * ブロック記録とインライン対象）、インライン段階の領域、定義テーブル（値の後片付けを登録順に 1 回ずつ）、
 * 拡張ごとの解析状態（追加順の逆に 1 回ずつ）と入力の読み取りの領域を解放する。destroy_document が真なら
 * 未完成の文書も破棄する。解析中でなければ入力の読み取りの解放だけを行う（定義テーブルと解析状態は解析の
 * 終わりごとに空になっているので、後片付けは 1 回だけになる）
 */
static void amark_parser_end(amark_parser_t *parser, bool destroy_document)
{
    if (parser->document != NULL)
    {
        amark_block_engine_deinit(&parser->blocks);
        amark_inline_engine_deinit(&parser->inlines);
        amark_definition_table_deinit(&parser->definitions);
        amark_parser_destroy_states(parser, parser->extension_count);

        if (destroy_document)
        {
            amark_node_destroy(parser->document);
        }

        parser->document = NULL;
    }

    amark_input_reader_reset(&parser->reader);
}

/* 解析中の失敗: 後片付けをして Failed にし、err をそのまま返す */
static amark_error_t amark_parser_fail(amark_parser_t *parser, amark_error_t err)
{
    amark_parser_end(parser, true);
    parser->state = AMARK_PARSER_STATE_FAILED;

    return err;
}

/* 前処理が返す完成した行をすべてブロック段階で処理する。at_end が真なら行末のない最後の行も処理する */
static amark_error_t amark_parser_process_lines(amark_parser_t *parser, bool at_end)
{
    amark_slice_t line;
    bool has_line = false;
    amark_error_t err;

    for (;;)
    {
        err = amark_input_reader_next_line(&parser->reader, at_end, &line, &has_line);
        if (err != AMARK_OK)
        {
            return err;
        }

        if (!has_line)
        {
            return AMARK_OK;
        }

        err = amark_block_engine_process_line(&parser->blocks, line);
        if (err != AMARK_OK)
        {
            return err;
        }
    }
}

/*
 * インライン段階: 文書を文書順に走査し、インライン対象の記録を持つノード（ブロック自身と、クローズ時に
 * 登録された子孫）に出会うたびに、その内容をインライン段階で解析して子を加える（9.1）。インライン段階は
 * 1 つの対象の解析を内容の終わりの処理まで完了してから戻るので、対象は 1 つずつ順に完了する。追加した
 * 子は ENTER で報告されるが、記録を持たないため解析されない。ブロック記録はブロック段階の後片付けまで
 * 有効なので、その前に呼ぶ
 */
static amark_error_t amark_parser_parse_inlines(amark_parser_t *parser)
{
    amark_node_iter_t iter;
    amark_error_t err;

    amark_node_iter_init(&iter, parser->document);

    while (amark_node_iter_next(&iter) != AMARK_NODE_ITER_DONE)
    {
        amark_node_t *node = amark_node_iter_get_node(&iter);
        const amark_block_record_t *record;

        if (amark_node_iter_get_event(&iter) != AMARK_NODE_ITER_ENTER)
        {
            continue;
        }

        record = amark_block_engine_find_record(&parser->blocks, node);
        if ((record == NULL) || !record->inline_target)
        {
            continue;
        }

        err = amark_inline_engine_parse(&parser->inlines, node, amark_buffer_as_slice(&record->inline_content));
        if (err != AMARK_OK)
        {
            return err;
        }
    }

    return AMARK_OK;
}

/*
 * 後処理: 文書全体に、凍結時の順（優先順位の昇順、同順位は追加順）に後処理を呼ぶ（12.1）。各後処理には
 * この解析の定義テーブルと、後処理を含む拡張の解析状態を渡す。エラーなら以降を呼ばずにそのエラーを返す（12.2）
 */
static amark_error_t amark_parser_postprocess(amark_parser_t *parser)
{
    const amark_dialect_t *dialect = parser->dialect;
    size_t i;
    amark_error_t err;

    for (i = 0; i < dialect->postprocessor_count; i++)
    {
        const amark_postprocessor_t *postprocessor = dialect->postprocessors[i].part.postprocessor;

        err = postprocessor->process(
            parser->document, &parser->definitions,
            amark_parser_extension_state(parser->extension_states, dialect->postprocessors[i].extension_index),
            postprocessor->user_data);
        if (err != AMARK_OK)
        {
            return err;
        }
    }

    return AMARK_OK;
}

void amark_parser_options_init(amark_parser_options_t *opts)
{
    if (opts == NULL)
    {
        return;
    }

    opts->max_nesting_depth = AMARK_PARSER_DEFAULT_MAX_NESTING_DEPTH;
    opts->max_bracket_depth = AMARK_PARSER_DEFAULT_MAX_BRACKET_DEPTH;
}

amark_error_t amark_parser_create(amark_dialect_t *dialect, const amark_parser_options_t *opts, amark_parser_t **parser)
{
    amark_parser_t *created;
    amark_error_t err;

    if ((dialect == NULL) || (parser == NULL))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    if ((opts != NULL) && ((opts->max_nesting_depth == 0) || (opts->max_bracket_depth == 0)))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    err = amark_dialect_freeze(dialect);
    if (err != AMARK_OK)
    {
        return err;
    }

    created = (amark_parser_t *)amark_malloc(sizeof(*created));
    if (created == NULL)
    {
        return AMARK_ERROR_NO_MEMORY;
    }

    created->dialect = dialect;
    if (opts != NULL)
    {
        created->options = *opts;
    }
    else
    {
        amark_parser_options_init(&created->options);
    }

    created->state = AMARK_PARSER_STATE_FAILED;
    created->generation = 0;
    amark_input_reader_init(&created->reader);
    created->document = NULL;

    /* 拡張ごとの解析状態の配列（方言は凍結済みで拡張の数は変わらない。0 個なら確保しない） */
    created->extension_count = dialect->extension_count;
    created->extension_states = NULL;
    if (created->extension_count > 0)
    {
        size_t i;

        created->extension_states = (void **)amark_malloc(created->extension_count * sizeof(void *));
        if (created->extension_states == NULL)
        {
            amark_free(created);
            return AMARK_ERROR_NO_MEMORY;
        }

        for (i = 0; i < created->extension_count; i++)
        {
            created->extension_states[i] = NULL;
        }
    }

    err = amark_parser_begin(created);
    if (err != AMARK_OK)
    {
        amark_input_reader_deinit(&created->reader);
        amark_free(created->extension_states);
        amark_free(created);
        return err;
    }

    *parser = created;

    return AMARK_OK;
}

void amark_parser_destroy(amark_parser_t *parser)
{
    if (parser == NULL)
    {
        return;
    }

    amark_parser_end(parser, true);
    amark_input_reader_deinit(&parser->reader);
    amark_free(parser->extension_states);
    amark_free(parser);
}

amark_error_t amark_parser_reset(amark_parser_t *parser)
{
    amark_error_t err;

    if (parser == NULL)
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    amark_parser_end(parser, true);

    err = amark_parser_begin(parser);
    if (err != AMARK_OK)
    {
        parser->state = AMARK_PARSER_STATE_FAILED;
        return err;
    }

    return AMARK_OK;
}

amark_error_t amark_parser_feed(amark_parser_t *parser, const char *data, size_t len)
{
    amark_error_t err;

    if ((parser == NULL) || ((len > 0) && (data == NULL)))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    if (parser->state != AMARK_PARSER_STATE_READY)
    {
        return AMARK_ERROR_INVALID_STATE;
    }

    if (len == 0)
    {
        return AMARK_OK;
    }

    err = amark_input_reader_push(&parser->reader, data, len);
    if (err == AMARK_OK)
    {
        err = amark_parser_process_lines(parser, false);
    }

    if (err != AMARK_OK)
    {
        return amark_parser_fail(parser, err);
    }

    return AMARK_OK;
}

amark_error_t amark_parser_finish(amark_parser_t *parser, amark_node_t **doc)
{
    amark_node_t *document;
    amark_error_t err;

    if ((parser == NULL) || (doc == NULL))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    if (parser->state != AMARK_PARSER_STATE_READY)
    {
        return AMARK_ERROR_INVALID_STATE;
    }

    err = amark_parser_process_lines(parser, true);
    if (err == AMARK_OK)
    {
        err = amark_block_engine_finish(&parser->blocks);
    }

    if (err == AMARK_OK)
    {
        err = amark_parser_parse_inlines(parser);
    }

    if (err == AMARK_OK)
    {
        err = amark_node_normalize(parser->document);
    }

    if (err == AMARK_OK)
    {
        err = amark_parser_postprocess(parser);
    }

    if (err != AMARK_OK)
    {
        return amark_parser_fail(parser, err);
    }

    document = parser->document;
    amark_parser_end(parser, false);
    parser->state = AMARK_PARSER_STATE_FINISHED;
    *doc = document;

    return AMARK_OK;
}

amark_error_t amark_parser_parse(amark_dialect_t *dialect, const char *data, size_t len,
                                 const amark_parser_options_t *opts, amark_node_t **doc)
{
    amark_parser_t *parser = NULL;
    amark_error_t err;

    if ((dialect == NULL) || (doc == NULL) || ((len > 0) && (data == NULL)))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    err = amark_parser_create(dialect, opts, &parser);
    if (err != AMARK_OK)
    {
        return err;
    }

    err = amark_parser_feed(parser, data, len);
    if (err == AMARK_OK)
    {
        err = amark_parser_finish(parser, doc);
    }

    amark_parser_destroy(parser);

    return err;
}
