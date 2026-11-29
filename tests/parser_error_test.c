/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * エラーと資源の扱いのテスト。テスト用拡張の全構文を含む入力でのパーサの生成・供給・終了・リセットへの
 * 確保失敗の網羅的な注入、各種のコールバックがエラーを返した場合の伝播と失敗状態、構文の契約違反、
 * 必須引数の空ポインタを、公開 API だけで確かめる。どの失敗の経路でも未完成の文書を返さず、解析の
 * 後片付け（ブロックの状態・拡張の解析状態）が済み、破棄の後に生存ブロックが残らないことを確かめる
 * （16.2〜16.5）。
 */
#include <amark/block_syntax.h>
#include <amark/dialect.h>
#include <amark/error.h>
#include <amark/extension.h>
#include <amark/inline_syntax.h>
#include <amark/memory.h>
#include <amark/node.h>
#include <amark/parse_shared.h>
#include <amark/parser.h>
#include <amark/slice.h>

#include <naos/naos.h>

#include "support/test_allocator.h"
#include "support/test_syntax.h"
#include "support/test_tree_dump.h"

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

/* 供給の断片の数（断片の境界は行の途中にもなる） */
#define TEST_FEED_PIECES 3u

/* 段階（どこでエラーが返ったか） */
#define TEST_PHASE_CREATE 0x1u
#define TEST_PHASE_FEED 0x2u
#define TEST_PHASE_FINISH 0x4u
#define TEST_PHASE_RESET 0x8u

/* 注入の回数の上限（終わらない注入を検出する） */
#define TEST_ROUND_LIMIT 100000u

/*
 * エラーを返す拡張の構文を通る入力。fail_box（"?"）の開始・継続（供給の途中と、終了で処理する最後の行の両方）と、
 * 供給の途中（"f ?g" の行で閉じる）と終了でのクローズ、段落の内容の処理器、fail_mark（"?"）のデリミタと
 * create を通る
 */
static const char test_fail_input[] = "? a ?b? c\r\n"
                                      "? > d ??e??\n"
                                      "?\n"
                                      "f ?g\n"
                                      "h? i\n"
                                      "\n"
                                      "- x ?j? *k*\n"
                                      "? l\n"
                                      "? ? m ?n?";

#define TEST_FAIL_INPUT_LEN (sizeof(test_fail_input) - 1)

/* エラーを返さないときの test_fail_input のダンプ */
static const char test_fail_dump[] =
    "(document (block_quote (paragraph (text \"a \") (emphasis (text \"b\")) (text \" c\")) (block_quote "
    "(paragraph (text \"d \") (emphasis (emphasis (text \"e\")))))) (paragraph (text \"f \") (emphasis "
    "(text \"g\") (soft_break) (text \"h\")) (text \" i\")) (list bullet tight (item (paragraph (text \"x \") "
    "(emphasis (text \"j\")) (text \" \") (emphasis (text \"k\"))))) (block_quote (paragraph (text \"l\")) "
    "(block_quote (paragraph (text \"m \") (emphasis (text \"n\"))))))";

NAOS_SETUP(install_allocator)
{
    test_allocator_install();
    test_syntax_state_reset();
    test_syntax_log_reset();
    test_syntax_fail_arm(TEST_FAIL_NONE, 0, AMARK_OK);
}

NAOS_TEARDOWN(restore_default)
{
    /* どのテストも後片付けの後に生存ブロックを残さない */
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
    test_syntax_fail_arm(TEST_FAIL_NONE, 0, AMARK_OK);
    test_allocator_uninstall();
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_allocator_set(NULL));
}

/* ---- 補助 ---- */

/* 解析の後片付けが済んでいる（ブロックの状態・拡張の解析状態が生成と同じ数だけ後片付けされた） */
static void test_check_cleaned_up(void)
{
    NAOS_CHECK_UINT_EQ(test_syntax_state_created(), test_syntax_state_destroyed());
    NAOS_CHECK_UINT_EQ(test_syntax_parse_states_created(), test_syntax_parse_states_destroyed());
    NAOS_CHECK_UINT_EQ(0u, test_syntax_fail_states_live());
}

/* 全構文とエラーを返す拡張を持つ方言を *dialect に作る */
static void test_error_dialect(amark_dialect_t **dialect)
{
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, test_syntax_add_all_extensions(*dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, test_syntax_add_fail_extension(*dialect));
}

/*
 * input を TEST_FEED_PIECES 個の断片で供給して終了する。最初のエラーを返し、エラーなら *phase にその段階を
 * 書く。成功時だけ *doc に文書を書く
 */
static amark_error_t test_feed_finish(amark_parser_t *parser, amark_slice_t input, amark_node_t **doc, unsigned *phase)
{
    size_t start = 0;
    size_t i;
    amark_error_t err;

    for (i = 1; i <= TEST_FEED_PIECES; i++)
    {
        size_t end = (input.len * i) / TEST_FEED_PIECES;

        err = amark_parser_feed(parser, input.data + start, end - start);
        if (err != AMARK_OK)
        {
            *phase = TEST_PHASE_FEED;
            return err;
        }

        start = end;
    }

    err = amark_parser_finish(parser, doc);
    if (err != AMARK_OK)
    {
        *phase = TEST_PHASE_FINISH;
    }

    return err;
}

/*
 * パーサの生成、input の供給と終了（1 つ目の文書）、リセット、もう一度の供給と終了（2 つ目の文書）を順に行う。
 * 最初のエラーを返し、*phase にその段階を書く。*parser は生成に成功したときだけ書かれる
 */
static amark_error_t test_lifecycle(amark_dialect_t *dialect, amark_slice_t input, amark_parser_t **parser,
                                    amark_node_t **doc1, amark_node_t **doc2, unsigned *phase)
{
    amark_error_t err;

    err = amark_parser_create(dialect, NULL, parser);
    if (err != AMARK_OK)
    {
        *phase = TEST_PHASE_CREATE;
        return err;
    }

    err = test_feed_finish(*parser, input, doc1, phase);
    if (err != AMARK_OK)
    {
        return err;
    }

    err = amark_parser_reset(*parser);
    if (err != AMARK_OK)
    {
        *phase = TEST_PHASE_RESET;
        return err;
    }

    return test_feed_finish(*parser, input, doc2, phase);
}

/* 文書 doc のダンプが expected であることを確かめて doc を破棄する */
static void test_check_dump_and_destroy(const char *expected, amark_node_t *doc)
{
    char *dump = test_tree_dump_create(doc);

    NAOS_REQUIRE_NOT_NULL(dump);
    NAOS_CHECK_STR_EQ(expected, dump);
    test_tree_dump_free(dump);
    amark_node_destroy(doc);
}

/* 期待するダンプを置く領域の大きさ */
#define TEST_DUMP_CAPACITY 4096u

/*
 * dialect で input を一括パースしたダンプを out（TEST_DUMP_CAPACITY バイト）に写す。計測アロケータの
 * 統計を作り直しても釣り合うように、ダンプの文字列は解放してから返す
 */
static void test_parse_dump(amark_dialect_t *dialect, amark_slice_t input, char *out)
{
    amark_node_t *doc = NULL;
    char *dump;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(dialect, input.data, input.len, NULL, &doc));
    dump = test_tree_dump_create(doc);
    amark_node_destroy(doc);
    NAOS_REQUIRE_NOT_NULL(dump);
    NAOS_REQUIRE_UINT_LT(strlen(dump), TEST_DUMP_CAPACITY);
    memcpy(out, dump, strlen(dump) + 1);
    test_tree_dump_free(dump);
}

/* 失敗した状態のパーサが、リセットまで供給と終了を拒否し、文書を書かないことを確かめる */
static void test_check_failed_state(amark_parser_t *parser)
{
    amark_node_t *sentinel = (amark_node_t *)&sentinel;
    amark_node_t *doc = sentinel;

    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_STATE, amark_parser_feed(parser, "x\n", 2));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_STATE, amark_parser_finish(parser, &doc));
    NAOS_CHECK_PTR_EQ(sentinel, doc);
}

/* ---- 確保の失敗注入の網羅（16.2、16.3、16.5） ---- */

NAOS_TEST(allocation_failure_injection_over_parser_lifetime)
{
    amark_slice_t inputs[TEST_SYNTAX_ALL_INPUT_COUNT + 1];
    size_t k;

    for (k = 0; k < TEST_SYNTAX_ALL_INPUT_COUNT; k++)
    {
        inputs[k] = test_syntax_all_input(k);
    }
    inputs[TEST_SYNTAX_ALL_INPUT_COUNT] = amark_slice_make(test_fail_input, TEST_FAIL_INPUT_LEN);

    for (k = 0; k < (sizeof(inputs) / sizeof(inputs[0])); k++)
    {
        amark_parser_t *parser_sentinel = (amark_parser_t *)&parser_sentinel;
        amark_node_t *doc_sentinel = (amark_node_t *)&doc_sentinel;
        amark_dialect_t *dialect = NULL;
        char expected[TEST_DUMP_CAPACITY];
        size_t successes;
        size_t failures = 0;
        unsigned phases = 0;

        NAOS_TRACE_PUSH("input %u", (unsigned)k);
        test_error_dialect(&dialect);
        test_parse_dump(dialect, inputs[k], expected);
        amark_dialect_destroy(dialect);

        for (successes = 0;; successes++)
        {
            amark_parser_t *parser = parser_sentinel;
            amark_node_t *doc1 = doc_sentinel;
            amark_node_t *doc2 = doc_sentinel;
            unsigned phase = 0;
            amark_error_t err;

            test_allocator_install();
            test_syntax_state_reset();
            test_error_dialect(&dialect);

            test_allocator_fail_after(successes);
            err = test_lifecycle(dialect, inputs[k], &parser, &doc1, &doc2, &phase);
            test_allocator_never_fail();

            NAOS_NOTE("successes %u", (unsigned)successes);

            /* 返した文書は失敗に関わらず完成している（リセットの後も有効） */
            if (doc1 != doc_sentinel)
            {
                test_check_dump_and_destroy(expected, doc1);
            }

            if (err == AMARK_OK)
            {
                test_check_dump_and_destroy(expected, doc2);
                amark_parser_destroy(parser);
                amark_dialect_destroy(dialect);
                test_check_cleaned_up();
                NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
                break;
            }

            /* 各回は確保失敗のエラーか成功のどちらか。未完成の文書は返さない */
            failures++;
            phases |= phase;
            NAOS_CHECK_INT_EQ(AMARK_ERROR_NO_MEMORY, err);
            NAOS_CHECK_PTR_EQ(doc_sentinel, doc2);
            if (phase == TEST_PHASE_CREATE)
            {
                NAOS_CHECK_PTR_EQ(parser_sentinel, parser);
            }
            else
            {
                /* 失敗した時点で後片付けが済み、リセットまで供給と終了を拒否する */
                test_check_cleaned_up();
                test_check_failed_state(parser);
                amark_parser_destroy(parser);
            }

            amark_dialect_destroy(dialect);
            test_check_cleaned_up();
            NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
            if (failures > TEST_ROUND_LIMIT)
            {
                NAOS_FAIL("失敗注入が終わらない");
                break;
            }
        }

        /* 生成・供給・終了・リセットのすべての段階で確保が失敗した */
        NAOS_CHECK_UINT_EQ(TEST_PHASE_CREATE | TEST_PHASE_FEED | TEST_PHASE_FINISH | TEST_PHASE_RESET, phases);
        NAOS_TRACE_POP();
    }
}

/* ---- コールバックのエラーの伝播と失敗状態（12.2、16.3、16.5） ---- */

typedef struct test_fail_case
{
    test_fail_point_t point;
    const char *name;
    unsigned phases; /* エラーが返るべき段階 */
} test_fail_case_t;

static const test_fail_case_t test_fail_cases[] = {
    {TEST_FAIL_STATE_CREATE, "state_create", TEST_PHASE_CREATE | TEST_PHASE_RESET},
    {TEST_FAIL_BLOCK_START, "block_start", TEST_PHASE_FEED | TEST_PHASE_FINISH},
    {TEST_FAIL_BLOCK_CONTINUE, "block_continue", TEST_PHASE_FEED | TEST_PHASE_FINISH},
    {TEST_FAIL_BLOCK_FINALIZE, "block_finalize", TEST_PHASE_FEED | TEST_PHASE_FINISH},
    {TEST_FAIL_PROCESSOR, "processor", TEST_PHASE_FEED | TEST_PHASE_FINISH},
    {TEST_FAIL_INLINE_PARSE, "inline_parse", TEST_PHASE_FINISH},
    {TEST_FAIL_DELIMITER_CREATE, "delimiter_create", TEST_PHASE_FINISH},
    {TEST_FAIL_POSTPROCESS, "postprocess", TEST_PHASE_FINISH}};

#define TEST_FAIL_CASE_COUNT (sizeof(test_fail_cases) / sizeof(test_fail_cases[0]))

NAOS_TEST(callback_errors_are_returned_unchanged_and_fail_the_parse)
{
    amark_slice_t input = amark_slice_make(test_fail_input, TEST_FAIL_INPUT_LEN);
    amark_dialect_t *dialect = NULL;
    char expected[TEST_DUMP_CAPACITY];
    size_t c;

    /* エラーを返さなければ、エラーを返す拡張の構文はすべて通る */
    test_error_dialect(&dialect);
    test_parse_dump(dialect, input, expected);
    NAOS_CHECK_STR_EQ(test_fail_dump, expected);
    amark_dialect_destroy(dialect);

    for (c = 0; c < TEST_FAIL_CASE_COUNT; c++)
    {
        const test_fail_case_t *fc = &test_fail_cases[c];
        size_t nth;
        size_t failures = 0;
        unsigned phases = 0;

        NAOS_TRACE_PUSH("point %s", fc->name);
        for (nth = 0;; nth++)
        {
            amark_parser_t *parser_sentinel = (amark_parser_t *)&parser_sentinel;
            amark_node_t *doc_sentinel = (amark_node_t *)&doc_sentinel;
            amark_parser_t *parser = parser_sentinel;
            amark_node_t *doc1 = doc_sentinel;
            amark_node_t *doc2 = doc_sentinel;
            /* エンジン自身は返さないコードで、そのまま返されること（読み替えられないこと）を見る */
            amark_error_t code = ((nth % 2u) == 0u) ? AMARK_ERROR_INVALID_UTF8 : AMARK_ERROR_OVERFLOW;
            unsigned phase = 0;
            amark_error_t err;

            NAOS_NOTE("nth %u", (unsigned)nth);
            test_syntax_state_reset();
            test_error_dialect(&dialect);

            test_syntax_fail_arm(fc->point, nth, code);
            err = test_lifecycle(dialect, input, &parser, &doc1, &doc2, &phase);
            test_syntax_fail_arm(TEST_FAIL_NONE, 0, AMARK_OK);

            if (doc1 != doc_sentinel)
            {
                test_check_dump_and_destroy(expected, doc1);
            }

            if (err == AMARK_OK)
            {
                /* nth 回目の呼び出しがなかった */
                test_check_dump_and_destroy(expected, doc2);
                amark_parser_destroy(parser);
                amark_dialect_destroy(dialect);
                test_check_cleaned_up();
                NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
                break;
            }

            failures++;
            phases |= phase;
            NAOS_CHECK_INT_EQ(code, err);
            NAOS_CHECK_PTR_EQ(doc_sentinel, doc2);
            if (phase == TEST_PHASE_CREATE)
            {
                NAOS_CHECK_PTR_EQ(parser_sentinel, parser);
                test_check_cleaned_up();
            }
            else
            {
                test_check_cleaned_up();
                test_check_failed_state(parser);

                /* 偶数回はリセットして再利用し、奇数回は失敗状態のまま破棄する */
                if ((nth % 2u) == 0u)
                {
                    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_reset(parser));
                    phase = 0;
                    NAOS_REQUIRE_INT_EQ(AMARK_OK, test_feed_finish(parser, input, &doc2, &phase));
                    test_check_dump_and_destroy(expected, doc2);
                }

                amark_parser_destroy(parser);
            }

            amark_dialect_destroy(dialect);
            test_check_cleaned_up();
            NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
            if (failures > TEST_ROUND_LIMIT)
            {
                NAOS_FAIL("エラーの注入が終わらない");
                break;
            }
        }

        /* この種類のコールバックが呼ばれ、想定したすべての段階でエラーが返った */
        NAOS_CHECK_UINT_GT(failures, 0u);
        NAOS_CHECK_UINT_EQ(fc->phases, phases);
        NAOS_TRACE_POP();
    }
}

NAOS_TEST(one_shot_parse_returns_callback_errors_without_document)
{
    amark_slice_t input = amark_slice_make(test_fail_input, TEST_FAIL_INPUT_LEN);
    amark_dialect_t *dialect = NULL;
    size_t c;

    test_error_dialect(&dialect);
    for (c = 0; c < TEST_FAIL_CASE_COUNT; c++)
    {
        amark_node_t *sentinel = (amark_node_t *)&sentinel;
        amark_node_t *doc = sentinel;

        NAOS_TRACE_PUSH("point %s", test_fail_cases[c].name);
        test_syntax_state_reset();
        test_syntax_fail_arm(test_fail_cases[c].point, 0, AMARK_ERROR_ALREADY_EXISTS);
        NAOS_CHECK_INT_EQ(AMARK_ERROR_ALREADY_EXISTS, amark_parser_parse(dialect, input.data, input.len, NULL, &doc));
        NAOS_CHECK_PTR_EQ(sentinel, doc);
        NAOS_CHECK_UINT_EQ(1u, test_syntax_fail_calls());
        test_check_cleaned_up();
        NAOS_TRACE_POP();
    }

    test_syntax_fail_arm(TEST_FAIL_NONE, 0, AMARK_OK);
    amark_dialect_destroy(dialect);
}

/* ---- 契約違反（16.3、16.5） ---- */

typedef enum test_violation_family
{
    TEST_FAMILY_BLOCK,     /* test_syntax_violation(id) だけの方言 */
    TEST_FAMILY_PARAGRAPH, /* 全構文の方言（take_bad を含む） */
    TEST_FAMILY_INLINE     /* 全構文の方言にインライン構文 test_syntax_inline(id) を加える */
} test_violation_family_t;

typedef struct test_violation_case
{
    test_violation_family_t family;
    int id;
    const char *input;
    amark_error_t expected;
} test_violation_case_t;

#define TEST_BLOCK_CASE(kind, expected)                        \
    {                                                          \
        TEST_FAMILY_BLOCK, (int)(kind), "! a\n! b\n", expected \
    }

static const test_violation_case_t test_violation_cases[] = {
    TEST_BLOCK_CASE(TEST_VIOLATION_NONE_BUT_OPENED, AMARK_ERROR_INVALID_ARGUMENT),
    TEST_BLOCK_CASE(TEST_VIOLATION_CONTAINER_BUT_LEAF, AMARK_ERROR_INVALID_ARGUMENT),
    TEST_BLOCK_CASE(TEST_VIOLATION_LEAF_WITHOUT_OPEN, AMARK_ERROR_INVALID_ARGUMENT),
    TEST_BLOCK_CASE(TEST_VIOLATION_LINE_DONE_WITHOUT_OPEN, AMARK_ERROR_INVALID_ARGUMENT),
    TEST_BLOCK_CASE(TEST_VIOLATION_UNKNOWN_RESULT, AMARK_ERROR_INVALID_ARGUMENT),
    TEST_BLOCK_CASE(TEST_VIOLATION_TOO_MANY, AMARK_ERROR_INVALID_ARGUMENT),
    TEST_BLOCK_CASE(TEST_VIOLATION_OPEN_AFTER_LEAF, AMARK_ERROR_INVALID_ARGUMENT),
    TEST_BLOCK_CASE(TEST_VIOLATION_FOREIGN_SYNTAX, AMARK_ERROR_INVALID_ARGUMENT),
    TEST_BLOCK_CASE(TEST_VIOLATION_NULL_ARGUMENTS, AMARK_ERROR_INVALID_ARGUMENT),
    TEST_BLOCK_CASE(TEST_VIOLATION_NODE_WITH_PARENT, AMARK_ERROR_INVALID_ARGUMENT),
    TEST_BLOCK_CASE(TEST_VIOLATION_DOCUMENT_NODE, AMARK_ERROR_INVALID_ARGUMENT),
    TEST_BLOCK_CASE(TEST_VIOLATION_CONTENT_WITHOUT_OPEN, AMARK_ERROR_INVALID_ARGUMENT),
    TEST_BLOCK_CASE(TEST_VIOLATION_CONTENT_TO_CONTAINER, AMARK_ERROR_INVALID_ARGUMENT),
    TEST_BLOCK_CASE(TEST_VIOLATION_INVALID_CHILD, AMARK_ERROR_INVALID_CHILD),
    TEST_BLOCK_CASE(TEST_VIOLATION_OPEN_IN_CONTINUE, AMARK_ERROR_INVALID_ARGUMENT),
    /* 段落の引き取り: get_paragraph の前、行数と同じ first_line、子のブロックを持つ構文 */
    {TEST_FAMILY_PARAGRAPH, 0, "> a\n> @q\n", AMARK_ERROR_INVALID_ARGUMENT},
    {TEST_FAMILY_PARAGRAPH, 0, "a\n@r\nb\n", AMARK_ERROR_INVALID_ARGUMENT},
    {TEST_FAMILY_PARAGRAPH, 0, "- a\n  @b", AMARK_ERROR_INVALID_ARGUMENT},
    /* インライン: 親を持つノードの追加、不正なテキスト、デリミタ、create の中の出力と不正なノード、閉じの取り消し、
       ブラケット */
    {TEST_FAMILY_INLINE, TEST_INLINE_BAD_NODE, "> x@y\n", AMARK_ERROR_INVALID_ARGUMENT},
    {TEST_FAMILY_INLINE, TEST_INLINE_BAD_TEXT, "# x<y\n", AMARK_ERROR_INVALID_ARGUMENT},
    {TEST_FAMILY_INLINE, TEST_INLINE_BAD_DELIM, "x *a* #\xC3\xA9\n", AMARK_ERROR_INVALID_ARGUMENT},
    {TEST_FAMILY_INLINE, TEST_INLINE_BAD_CREATE, "'a' [b](/c)", AMARK_ERROR_INVALID_ARGUMENT},
    {TEST_FAMILY_INLINE, TEST_INLINE_BAD_NODE_CREATE, "- \"a\"\n", AMARK_ERROR_INVALID_ARGUMENT},
    {TEST_FAMILY_INLINE, TEST_INLINE_BAD_NODE_CREATE, "\"\"a\"\" ~~b~~", AMARK_ERROR_INVALID_ARGUMENT},
    {TEST_FAMILY_INLINE, TEST_INLINE_BAD_NODE_CREATE, "*\"\"\"a\"\"\"*", AMARK_ERROR_INVALID_STATE},
    {TEST_FAMILY_INLINE, TEST_INLINE_CLOSE_DECLINE, "x [*a* `c`} y", AMARK_ERROR_INVALID_ARGUMENT},
    {TEST_FAMILY_INLINE, TEST_INLINE_BAD_BRACKET, "[x|\xC3\xA9", AMARK_ERROR_INVALID_ARGUMENT},
    {TEST_FAMILY_INLINE, TEST_INLINE_BAD_BRACKET, "[a|r", AMARK_ERROR_INVALID_ARGUMENT},
    {TEST_FAMILY_INLINE, TEST_INLINE_BAD_BRACKET, "[a|d", AMARK_ERROR_INVALID_ARGUMENT}};

#define TEST_VIOLATION_CASE_COUNT (sizeof(test_violation_cases) / sizeof(test_violation_cases[0]))

/* 契約違反の事例 vc の方言を *dialect に作る */
static void test_violation_dialect(const test_violation_case_t *vc, amark_dialect_t **dialect)
{
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(dialect));
    if (vc->family == TEST_FAMILY_BLOCK)
    {
        const amark_block_syntax_t *syntaxes[2];

        syntaxes[0] = test_syntax_violation((test_violation_t)vc->id);
        syntaxes[1] = test_syntax_violation_leaf();
        NAOS_REQUIRE_NOT_NULL(syntaxes[0]);
        NAOS_REQUIRE_INT_EQ(AMARK_OK, test_syntax_add_extension(*dialect, "test_violation", syntaxes, 2));
        return;
    }

    NAOS_REQUIRE_INT_EQ(AMARK_OK, test_syntax_add_all_extensions(*dialect));
    if (vc->family == TEST_FAMILY_INLINE)
    {
        const amark_inline_syntax_t *syntax = test_syntax_inline((test_inline_syntax_id_t)vc->id);

        NAOS_REQUIRE_NOT_NULL(syntax);
        NAOS_REQUIRE_INT_EQ(AMARK_OK, test_syntax_add_inline_extension(*dialect, "test_bad", &syntax, 1));
    }
}

NAOS_TEST(contract_violations_fail_the_parse_cleanly)
{
    size_t c;

    for (c = 0; c < TEST_VIOLATION_CASE_COUNT; c++)
    {
        const test_violation_case_t *vc = &test_violation_cases[c];
        amark_slice_t input = amark_slice_from_cstr(vc->input);
        amark_node_t *sentinel = (amark_node_t *)&sentinel;
        amark_node_t *doc = sentinel;
        amark_dialect_t *dialect = NULL;
        amark_parser_t *parser = NULL;
        unsigned phase = 0;

        NAOS_TRACE_PUSH("case %u", (unsigned)c);
        test_allocator_install();
        test_syntax_state_reset();
        test_violation_dialect(vc, &dialect);
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_create(dialect, NULL, &parser));

        /* 契約違反は解析を失敗させ、未完成の文書を返さず、失敗の時点で後片付けする */
        NAOS_CHECK_INT_EQ(vc->expected, test_feed_finish(parser, input, &doc, &phase));
        NAOS_CHECK_PTR_EQ(sentinel, doc);
        test_check_cleaned_up();
        test_check_failed_state(parser);

        /* リセットの後は再び解析できる */
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_reset(parser));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, "x", 1));
        NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_finish(parser, &doc));
        test_check_dump_and_destroy("(document (paragraph (text \"x\")))", doc);

        /* 一括パースも同じエラーで文書を返さない */
        doc = sentinel;
        NAOS_CHECK_INT_EQ(vc->expected, amark_parser_parse(dialect, input.data, input.len, NULL, &doc));
        NAOS_CHECK_PTR_EQ(sentinel, doc);

        amark_parser_destroy(parser);
        amark_dialect_destroy(dialect);
        test_check_cleaned_up();
        NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
        NAOS_TRACE_POP();
    }
}

/* ---- 必須引数の空ポインタ（16.4） ---- */

/* 後片付け関数の呼び出し回数 */
static size_t test_destroy_calls;

static void test_count_destroy(void *data, void *user_data)
{
    (void)data;
    (void)user_data;

    test_destroy_calls++;
}

/* 空のスライスであることを確かめる */
static void test_check_empty_slice(amark_slice_t slice)
{
    NAOS_CHECK_NULL(slice.data);
    NAOS_CHECK_UINT_EQ(0u, slice.len);
}

NAOS_TEST(extension_null_arguments)
{
    static const int key = 0;
    amark_extension_desc_t desc;
    amark_extension_t *sentinel = (amark_extension_t *)&sentinel;
    amark_extension_t *ext = sentinel;
    int data = 0;

    memset(&desc, 0, sizeof(desc));
    desc.name = amark_slice_from_cstr("ext");

    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_extension_create(NULL, &ext));
    NAOS_CHECK_PTR_EQ(sentinel, ext);
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_extension_create(&desc, NULL));
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
    amark_extension_destroy(NULL);

    test_check_empty_slice(amark_extension_get_name(NULL));
    NAOS_CHECK_UINT_EQ(0u, amark_extension_get_kind_count(NULL));
    NAOS_CHECK_NULL(amark_extension_get_kind_at(NULL, 0));
    NAOS_CHECK_NULL(amark_extension_find_kind(NULL, amark_slice_from_cstr("x")));
    NAOS_CHECK_NULL(amark_extension_get_attachment(NULL, &key));

    /* attachment: 失敗時はデータの所有が呼び出し側に残る（後片付けを呼ばない）。拡張は変わらない */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_extension_create(&desc, &ext));
    test_destroy_calls = 0;
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_extension_set_attachment(NULL, &key, &data, test_count_destroy, NULL));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_extension_set_attachment(ext, NULL, &data, test_count_destroy, NULL));
    NAOS_CHECK_UINT_EQ(0u, test_destroy_calls);
    NAOS_CHECK_NULL(amark_extension_get_attachment(ext, NULL));
    NAOS_CHECK_NULL(amark_extension_get_attachment(ext, &key));
    amark_extension_destroy(ext);
    NAOS_CHECK_UINT_EQ(0u, test_destroy_calls);
}

NAOS_TEST(dialect_null_arguments)
{
    amark_dialect_t *dialect = NULL;
    amark_extension_desc_t desc;
    amark_extension_t *ext = NULL;
    amark_slice_t name = amark_slice_from_cstr("ext");

    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_dialect_create(NULL));
    amark_dialect_destroy(NULL);
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);

    memset(&desc, 0, sizeof(desc));
    desc.name = name;
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_extension_create(&desc, &ext));

    /* 追加の失敗では拡張の所有が呼び出し側に残る */
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_dialect_add_extension(NULL, ext));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_dialect_add_extension(dialect, NULL));
    NAOS_CHECK_UINT_EQ(0u, amark_dialect_get_extension_count(dialect));
    amark_extension_destroy(ext);

    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_dialect_remove_extension(NULL, name));
    NAOS_CHECK_NULL(amark_dialect_find_extension(NULL, name));
    NAOS_CHECK_UINT_EQ(0u, amark_dialect_get_extension_count(NULL));
    NAOS_CHECK_NULL(amark_dialect_get_extension_at(NULL, 0));
    NAOS_CHECK_NULL(amark_dialect_find_kind(NULL, amark_slice_from_cstr("paragraph")));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_dialect_set_priority(NULL, name, 1));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_dialect_freeze(NULL));
    NAOS_CHECK_FALSE(amark_dialect_is_frozen(NULL));

    /* 状態は変わらない（凍結されず、変更できる） */
    NAOS_CHECK_FALSE(amark_dialect_is_frozen(dialect));
    NAOS_CHECK_INT_EQ(AMARK_OK, test_syntax_add_block_extensions(dialect));
    amark_dialect_destroy(dialect);
}

NAOS_TEST(parser_null_arguments)
{
    amark_dialect_t *dialect = NULL;
    amark_parser_t *parser_sentinel = (amark_parser_t *)&parser_sentinel;
    amark_parser_t *parser = parser_sentinel;
    amark_node_t *doc_sentinel = (amark_node_t *)&doc_sentinel;
    amark_node_t *doc = doc_sentinel;

    amark_parser_options_init(NULL);
    amark_parser_destroy(NULL);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));

    /* 生成: 方言を凍結する前に引数を検査する */
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_parser_create(NULL, NULL, &parser));
    NAOS_CHECK_PTR_EQ(parser_sentinel, parser);
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_parser_create(dialect, NULL, NULL));
    NAOS_CHECK_FALSE(amark_dialect_is_frozen(dialect));

    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_parser_reset(NULL));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_parser_feed(NULL, "a", 1));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_parser_finish(NULL, &doc));
    NAOS_CHECK_PTR_EQ(doc_sentinel, doc);

    /* 一括パース */
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_parser_parse(NULL, "a", 1, NULL, &doc));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_parser_parse(dialect, NULL, 1, NULL, &doc));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_parser_parse(dialect, "a", 1, NULL, NULL));
    NAOS_CHECK_PTR_EQ(doc_sentinel, doc);
    NAOS_CHECK_FALSE(amark_dialect_is_frozen(dialect));

    /* 解析中のパーサへの空ポインタは状態を変えない（失敗状態にならず、解析を続けられる） */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_create(dialect, NULL, &parser));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, "a\nb", 3));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_parser_feed(parser, NULL, 1));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_parser_finish(parser, NULL));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_feed(parser, "c", 1));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_finish(parser, &doc));
    test_check_dump_and_destroy("(document (paragraph (text \"a\\nbc\")))", doc);

    amark_parser_destroy(parser);
    amark_dialect_destroy(dialect);
}

NAOS_TEST(definition_table_null_arguments)
{
    int value = 0;

    /* 失敗時は値の所有が呼び出し側に残る（後片付けを呼ばない） */
    test_destroy_calls = 0;
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_definition_table_add(NULL, amark_slice_from_cstr("s"), amark_slice_from_cstr("k"), &value,
                                                 test_count_destroy, NULL));
    NAOS_CHECK_UINT_EQ(0u, test_destroy_calls);
    NAOS_CHECK_NULL(amark_definition_table_find(NULL, amark_slice_from_cstr("s"), amark_slice_from_cstr("k")));
}

NAOS_TEST(block_context_null_arguments)
{
    size_t baseline = test_allocator_stats().live;
    size_t line_count = 7;
    amark_node_t *node = NULL;

    test_check_empty_slice(amark_block_context_get_line(NULL));
    NAOS_CHECK_UINT_EQ(0u, amark_block_context_get_offset(NULL));
    NAOS_CHECK_UINT_EQ(0u, amark_block_context_get_column(NULL));
    NAOS_CHECK_UINT_EQ(0u, amark_block_context_get_indent(NULL));
    NAOS_CHECK_UINT_EQ(0u, amark_block_context_get_first_nonspace(NULL));
    NAOS_CHECK_INT_EQ(-1, amark_block_context_peek(NULL));
    NAOS_CHECK_FALSE(amark_block_context_is_blank(NULL));
    amark_block_context_advance(NULL, 1);
    amark_block_context_advance_columns(NULL, 1);
    amark_block_context_skip_to_nonspace(NULL);
    NAOS_CHECK_NULL(amark_block_context_get_container(NULL));
    NAOS_CHECK_FALSE(amark_block_context_interrupts_paragraph(NULL));
    NAOS_CHECK_FALSE(amark_block_context_maybe_lazy(NULL));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_block_context_get_paragraph(NULL, &line_count));
    NAOS_CHECK_UINT_EQ(0u, line_count);
    test_check_empty_slice(amark_block_context_get_paragraph_line(NULL, 0));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_block_context_add_content(NULL, amark_slice_from_cstr("x")));
    amark_block_context_close_after_line(NULL);
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_block_context_set_inline_content(NULL, amark_slice_from_cstr("x")));
    NAOS_CHECK_NULL(amark_block_context_get_definitions(NULL));
    NAOS_CHECK_NULL(amark_block_context_get_state(NULL));
    NAOS_CHECK_NULL(amark_block_context_get_extension(NULL));

    /* open と open_from_paragraph は文脈がなくてもノードの所有を引き取って破棄する */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create(AMARK_NODE_BLOCK_QUOTE, &node));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_block_context_open(NULL, test_syntax_block(TEST_BLOCK_QUOTE), node, NULL));
    NAOS_CHECK_UINT_EQ(baseline, test_allocator_stats().live);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create(AMARK_NODE_BLOCK_QUOTE, &node));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_block_context_open_from_paragraph(
                                                        NULL, test_syntax_block(TEST_BLOCK_QUOTE), node, NULL, 0));
    NAOS_CHECK_UINT_EQ(baseline, test_allocator_stats().live);
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_block_context_open(NULL, NULL, NULL, NULL));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_block_context_open_from_paragraph(NULL, NULL, NULL, NULL, 0));

    /* add_inline_target と ends_with_blank はノードの所有を引き取らない */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create(AMARK_NODE_PARAGRAPH, &node));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT,
                      amark_block_context_add_inline_target(NULL, node, amark_slice_from_cstr("x")));
    NAOS_CHECK_FALSE(amark_block_context_ends_with_blank(NULL, node));
    amark_node_destroy(node);
    NAOS_CHECK_UINT_EQ(baseline, test_allocator_stats().live);
}

NAOS_TEST(inline_context_null_arguments)
{
    size_t baseline = test_allocator_stats().live;
    amark_node_t *node = NULL;
    bool pushed = true;

    test_check_empty_slice(amark_inline_context_get_content(NULL));
    NAOS_CHECK_UINT_EQ(0u, amark_inline_context_get_offset(NULL));
    amark_inline_context_advance(NULL, 1);
    NAOS_CHECK_NULL(amark_inline_context_get_block(NULL));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_inline_context_append_text(NULL, amark_slice_from_cstr("x")));
    NAOS_CHECK_UINT_EQ(0u, amark_inline_context_trim_trailing_spaces(NULL));
    NAOS_CHECK_NULL(amark_inline_context_get_definitions(NULL));
    NAOS_CHECK_NULL(amark_inline_context_get_state(NULL));
    NAOS_CHECK_NULL(amark_inline_context_get_extension(NULL));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_inline_context_push_delimiter(NULL, NULL, 1, true, true));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_inline_context_push_bracket(NULL, 1, 0, &pushed));
    NAOS_CHECK_FALSE(pushed);
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_inline_context_push_bracket(NULL, 1, 0, NULL));
    NAOS_CHECK_NULL(amark_inline_context_get_top_bracket(NULL));
    NAOS_CHECK_UINT_EQ(0u, amark_inline_bracket_get_flags(NULL));
    NAOS_CHECK_FALSE(amark_inline_bracket_is_active(NULL));
    NAOS_CHECK_UINT_EQ(0u, amark_inline_bracket_get_content_offset(NULL));
    amark_inline_context_remove_bracket(NULL, NULL);
    amark_inline_context_deactivate_brackets(NULL, 1u);

    /* append_node と close_bracket は文脈がなくてもノードの所有を引き取って破棄する */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create(AMARK_NODE_EMPHASIS, &node));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_inline_context_append_node(NULL, node));
    NAOS_CHECK_UINT_EQ(baseline, test_allocator_stats().live);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_node_create(AMARK_NODE_EMPHASIS, &node));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_inline_context_close_bracket(NULL, NULL, node));
    NAOS_CHECK_UINT_EQ(baseline, test_allocator_stats().live);
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_inline_context_append_node(NULL, NULL));
    NAOS_CHECK_INT_EQ(AMARK_ERROR_INVALID_ARGUMENT, amark_inline_context_close_bracket(NULL, NULL, NULL));
}

/* clang-format off */
NAOS_SUITE(parser_error,
    NAOS_SET_SETUP(install_allocator),
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(allocation_failure_injection_over_parser_lifetime),
    NAOS_ADD_TEST(callback_errors_are_returned_unchanged_and_fail_the_parse),
    NAOS_ADD_TEST(one_shot_parse_returns_callback_errors_without_document),
    NAOS_ADD_TEST(contract_violations_fail_the_parse_cleanly),
    NAOS_ADD_TEST(extension_null_arguments),
    NAOS_ADD_TEST(dialect_null_arguments),
    NAOS_ADD_TEST(parser_null_arguments),
    NAOS_ADD_TEST(definition_table_null_arguments),
    NAOS_ADD_TEST(block_context_null_arguments),
    NAOS_ADD_TEST(inline_context_null_arguments)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(parser_error)
)
/* clang-format on */
