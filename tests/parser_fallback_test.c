/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 構文を登録しない場合の解析（フォールバック）のテスト。構文を含まない方言で、空行で区切られた行の並びが
 * それぞれ 1 つの段落になること、スペースとタブだけの行が空行になること、各行の先頭の空白と最後の行の
 * 末尾の空白が除かれ行が改行文字 1 つで連結されること、各段落の子がテキスト 1 つであること、空入力と
 * 空行だけの入力で子のない文書になること、ブロック構文を登録していてもどの構文も始まらず、どのブロックにも
 * 受け入れられない行が段落の継続か新しい段落になることを確かめる。
 */
#include <amark/dialect.h>
#include <amark/error.h>
#include <amark/memory.h>
#include <amark/node.h>
#include <amark/node_kind.h>
#include <amark/parser.h>
#include <amark/slice.h>

#include <naos/naos.h>

#include "support/test_allocator.h"
#include "support/test_syntax.h"
#include "support/test_tree_dump.h"

#include <stddef.h>
#include <string.h>

/* 文字列リテラル（NUL を含んでよい）とその長さ */
#define LIT(s) (s), (sizeof(s) - 1)

/* ---- 補助 ---- */

/* 構文を含まない方言で data を一括パースした文書を返す。方言は *dialect に書く */
static amark_node_t *test_parse(amark_dialect_t **dialect, const char *data, size_t len)
{
    amark_node_t *doc = NULL;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(*dialect, data, len, NULL, &doc));
    NAOS_REQUIRE_NOT_NULL(doc);

    return doc;
}

/* data を一括パースしたダンプが expected と一致することを確かめる。方言と文書は破棄する */
static void test_expect_parse(const char *data, size_t len, const char *expected)
{
    amark_dialect_t *dialect = NULL;
    amark_node_t *doc = test_parse(&dialect, data, len);
    char *dump = test_tree_dump_create(doc);

    NAOS_REQUIRE_NOT_NULL(dump);
    NAOS_CHECK_STR_EQ(expected, dump);
    test_tree_dump_free(dump);

    amark_node_destroy(doc);
    amark_dialect_destroy(dialect);
}

NAOS_SETUP(install_allocator)
{
    test_allocator_install();
}

NAOS_TEARDOWN(restore_default)
{
    /* どのテストも後片付けの後に生存ブロックを残さない */
    NAOS_CHECK_UINT_EQ(0u, test_allocator_stats().live);
    test_allocator_uninstall();
    NAOS_CHECK_INT_EQ(AMARK_OK, amark_allocator_set(NULL));
}

/* ---- 空行（4.1、4.2） ---- */

NAOS_TEST(blank_lines_separate_paragraphs)
{
    test_expect_parse(LIT("a\n\nb"), "(document (paragraph (text \"a\")) (paragraph (text \"b\")))");

    /* スペースとタブだけの行も空行 */
    test_expect_parse(LIT("a\n \nb"), "(document (paragraph (text \"a\")) (paragraph (text \"b\")))");
    test_expect_parse(LIT("a\n\t\nb"), "(document (paragraph (text \"a\")) (paragraph (text \"b\")))");
    test_expect_parse(LIT("a\n \t \t\r\nb"), "(document (paragraph (text \"a\")) (paragraph (text \"b\")))");

    /* 連続する空行は 1 つの区切り */
    test_expect_parse(LIT("a\n\n \n\t\n\nb"), "(document (paragraph (text \"a\")) (paragraph (text \"b\")))");

    /* 先頭と末尾の空行は段落を作らない */
    test_expect_parse(LIT("\n \n\ta\n\n  \n"), "(document (paragraph (text \"a\")))");

    /* スペースとタブ以外の空白（改ページ、垂直タブ、U+00A0）だけの行は空行ではない */
    test_expect_parse(LIT("a\n\f\nb"), "(document (paragraph (text \"a\\n\\x0C\\nb\")))");
    test_expect_parse(LIT("a\n\v\nb"), "(document (paragraph (text \"a\\n\\x0B\\nb\")))");
    test_expect_parse(LIT("a\n\xC2\xA0\nb"), "(document (paragraph (text \"a\\n\xC2\xA0\\nb\")))");
}

/* ---- 空白の除去と連結（4.3、4.4） ---- */

NAOS_TEST(whitespace_is_stripped_and_lines_are_joined)
{
    /* 各行の先頭のスペースとタブを除き、最後の行の末尾のスペースとタブを除く */
    test_expect_parse(LIT("  a  \n\tb\t\n \t c \t"), "(document (paragraph (text \"a  \\nb\\t\\nc\")))");

    /* 1 行の段落は先頭と末尾の両方が除かれる */
    test_expect_parse(LIT(" \t x y \t "), "(document (paragraph (text \"x y\")))");

    /* 途中の空白は残る */
    test_expect_parse(LIT("a \t b"), "(document (paragraph (text \"a \\t b\")))");

    /* 空行の直前の行が段落の最後の行になる */
    test_expect_parse(LIT("a  \nb  \n\nc  "), "(document (paragraph (text \"a  \\nb\")) (paragraph (text \"c\")))");

    /* 行は改行文字 1 つで連結される（CR LF・CR も LF 1 つ） */
    test_expect_parse(LIT("a\r\nb\rc\nd"), "(document (paragraph (text \"a\\nb\\nc\\nd\")))");
}

NAOS_TEST(each_paragraph_has_one_text)
{
    amark_dialect_t *dialect = NULL;
    amark_node_t *doc = test_parse(&dialect, LIT("a\nb\nc\n\n d \ne\n\n\nf"));
    amark_node_t *paragraph;
    size_t count = 0;
    static const char *const expected[3] = {"a\nb\nc", "d \ne", "f"};

    NAOS_CHECK_INT_EQ(AMARK_NODE_DOCUMENT, amark_node_get_type(doc));
    for (paragraph = amark_node_get_first_child(doc); paragraph != NULL; paragraph = amark_node_get_next(paragraph))
    {
        amark_node_t *text = amark_node_get_first_child(paragraph);

        NAOS_REQUIRE_UINT_LT(count, 3u);
        NAOS_CHECK_INT_EQ(AMARK_NODE_PARAGRAPH, amark_node_get_type(paragraph));
        NAOS_REQUIRE_NOT_NULL(text);
        NAOS_CHECK_INT_EQ(AMARK_NODE_TEXT, amark_node_get_type(text));
        NAOS_CHECK_NULL(amark_node_get_next(text));
        NAOS_CHECK_NULL(amark_node_get_first_child(text));
        NAOS_CHECK_TRUE(amark_slice_equal(amark_slice_from_cstr(expected[count]), amark_node_get_literal(text)));
        count++;
    }
    NAOS_CHECK_UINT_EQ(3u, count);

    amark_node_destroy(doc);
    amark_dialect_destroy(dialect);
}

/* ---- 空入力と空行だけの入力（4.5、2.8） ---- */

NAOS_TEST(empty_and_blank_only_input)
{
    test_expect_parse(NULL, 0, "(document)");
    test_expect_parse(LIT(""), "(document)");
    test_expect_parse(LIT("\n"), "(document)");
    test_expect_parse(LIT("\n\n\n"), "(document)");
    test_expect_parse(LIT("   "), "(document)");
    test_expect_parse(LIT("\t"), "(document)");
    test_expect_parse(LIT(" \t\r\n\t \r \n"), "(document)");

    /* 子のない文書 */
    {
        amark_dialect_t *dialect = NULL;
        amark_node_t *doc = test_parse(&dialect, LIT(" \n\t\n"));

        NAOS_CHECK_INT_EQ(AMARK_NODE_DOCUMENT, amark_node_get_type(doc));
        NAOS_CHECK_NULL(amark_node_get_first_child(doc));
        NAOS_CHECK_NULL(amark_node_get_parent(doc));

        amark_node_destroy(doc);
        amark_dialect_destroy(dialect);
    }
}

/* ---- 多数の段落 ---- */

NAOS_TEST(many_paragraphs)
{
    enum
    {
        TEST_PARAGRAPHS = 20000
    };
    char *input;
    size_t len = 0;
    size_t i;
    size_t count = 0;
    amark_dialect_t *dialect = NULL;
    amark_node_t *doc;
    amark_node_t *paragraph;

    input = (char *)amark_malloc((size_t)TEST_PARAGRAPHS * 4u);
    NAOS_REQUIRE_NOT_NULL(input);
    for (i = 0; i < (size_t)TEST_PARAGRAPHS; i++)
    {
        input[len++] = 'p';
        input[len++] = ' ';
        input[len++] = '\n';
        input[len++] = '\n';
    }

    doc = test_parse(&dialect, input, len);
    for (paragraph = amark_node_get_first_child(doc); paragraph != NULL; paragraph = amark_node_get_next(paragraph))
    {
        amark_node_t *text = amark_node_get_first_child(paragraph);

        NAOS_REQUIRE_NOT_NULL(text);
        NAOS_CHECK_NULL(amark_node_get_next(text));
        NAOS_CHECK_TRUE(amark_slice_equal(amark_slice_from_cstr("p"), amark_node_get_literal(text)));
        count++;
    }
    NAOS_CHECK_UINT_EQ((size_t)TEST_PARAGRAPHS, count);

    amark_node_destroy(doc);
    amark_dialect_destroy(dialect);
    amark_free(input);
}

/* ---- ブロック構文が登録されている場合（4.6） ---- */

/* dialect で data を一括パースしたダンプが expected と一致することを確かめる */
static void test_expect_with(amark_dialect_t *dialect, const char *data, size_t len, const char *expected)
{
    amark_node_t *doc = NULL;
    char *dump;

    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_parser_parse(dialect, data, len, NULL, &doc));
    dump = test_tree_dump_create(doc);
    NAOS_REQUIRE_NOT_NULL(dump);
    NAOS_CHECK_STR_EQ(expected, dump);
    test_tree_dump_free(dump);
    amark_node_destroy(doc);
}

NAOS_TEST(lines_no_syntax_takes_become_paragraphs)
{
    amark_dialect_t *dialect = NULL;
    const amark_block_syntax_t *records[2];

    /* 開始判定を持つが何も開かない構文だけの方言 */
    records[0] = test_syntax_block(TEST_BLOCK_RECORD_A);
    records[1] = test_syntax_block(TEST_BLOCK_RECORD_B);
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, test_syntax_add_extension(dialect, "records", records, 2));
    test_expect_with(dialect, LIT("  a  \nb\n\n\tc"),
                     "(document (paragraph (text \"a  \\nb\")) (paragraph (text \"c\")))");
    test_expect_with(dialect, LIT(" \n\t\n"), "(document)");
    amark_dialect_destroy(dialect);

    /* 構文の記号で始まらない行は段落の継続か新しい段落になる */
    NAOS_REQUIRE_INT_EQ(AMARK_OK, amark_dialect_create(&dialect));
    NAOS_REQUIRE_INT_EQ(AMARK_OK, test_syntax_add_block_extensions(dialect));
    test_expect_with(dialect, LIT("plain\n  text  \n\nmore"),
                     "(document (paragraph (text \"plain\\ntext\")) (paragraph (text \"more\")))");

    /* 開いているブロックに受け入れられない行（ブロックが閉じた後の行）は文書の下の新しい段落になる */
    test_expect_with(dialect, LIT("> q\n\nb\nc"),
                     "(document (block_quote (paragraph (text \"q\"))) (paragraph (text \"b\\nc\")))");
    test_expect_with(dialect, LIT("```\nx\n```\ny\nz"),
                     "(document (code_block \"x\\n\") (paragraph (text \"y\\nz\")))");
    test_expect_with(dialect, LIT("# h\ny"), "(document (heading level=1 (text \"h\")) (paragraph (text \"y\")))");

    /* 子のブロックを持つブロックの中では、その中の段落になる */
    test_expect_with(dialect, LIT("> q\n>\n> r"),
                     "(document (block_quote (paragraph (text \"q\")) (paragraph (text \"r\"))))");
    amark_dialect_destroy(dialect);
}

/* clang-format off */
NAOS_SUITE(parser_fallback,
    NAOS_SET_SETUP(install_allocator),
    NAOS_SET_TEARDOWN(restore_default),
    NAOS_ADD_TEST(blank_lines_separate_paragraphs),
    NAOS_ADD_TEST(whitespace_is_stripped_and_lines_are_joined),
    NAOS_ADD_TEST(each_paragraph_has_one_text),
    NAOS_ADD_TEST(empty_and_blank_only_input),
    NAOS_ADD_TEST(many_paragraphs),
    NAOS_ADD_TEST(lines_no_syntax_takes_become_paragraphs)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(parser_fallback)
)
/* clang-format on */
