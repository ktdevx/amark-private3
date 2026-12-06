/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 規則の層のデータと文字のテスト。非公開の共有モジュール src/base/unicode_class.c と、規則の層の共有部品
 * src/syntax/syntax_chars.c をこの実行ファイルへ直接コンパイルし（生成物の表 src/base/unicode_class_data.c と
 * src/syntax/syntax_case_fold_data.c も同じ）、src/ を include パスに加えて非公開ヘッダを include する
 * （これらのソースは公開 API だけを呼ぶ）。確かめること:
 * - amark_unicode_is_punctuation が `!`、`£`（Sc）、`、`（Po）で真、`a` で偽。amark_unicode_is_whitespace が
 *   U+3000 で真（要件 7.1、10.2）
 * - 句読点の範囲・Zs・畳み込みの表が昇順で重複がない（要件 10.2）
 * - 内容の位置の直前・直後の文字の復号（多バイト文字の直後を含む）と、先頭・末尾の行末の扱い
 * - `ẞ` の畳み込みが `ss`（要件 7.7、10.2）
 * - flanking（amark_syntax_flanking）: 直前・直後の空白・句読点・英数字の組み合わせごとの left / right と句読点の
 *   判定、内容の先頭・末尾、並びの長さ、Unicode の空白と句読点（要件 7.1。gfm の取り消し線も使う）
 * - 2 つの生成物の先頭に出典の URL・版・SHA-256・ライセンスの記録がある（ソースを読む検査、要件 10.3、10.5）
 * - 名前付き文字参照の表（src/syntax/syntax_entity_data.c）が名前の昇順で重複がなく、`amp`・2 コードポイントの
 *   `ngE`・最長の `CounterClockwiseContourIntegral` を持ち、`;` で終わる名前だけ（2125 項目）からなる。生成物の
 *   先頭に出典の URL・取得日・SHA-256・CC BY 4.0 の帰属がある（要件 10.1、10.3、10.5）
 * 生成物のパスはコンパイル定義 AMARK_SOURCE_DIR からたどる。
 */
/* MSVC の C4996（fopen は安全でない）を /W4 /WX のもとで警告にしない。標準の fopen で十分な用途のため */
#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#  define _CRT_SECURE_NO_WARNINGS
#endif

#include "base/unicode_class.h"
#include "syntax/syntax_internal.h"

#include <amark/slice.h>

#include <naos/naos.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* 文字列リテラル（NUL を含んでよい）の slice */
#define SLICE(s) amark_slice_make((s), sizeof(s) - 1)

/* 生成物の先頭として読むバイト数 */
#define TEST_HEAD_SIZE 8192u

/* ---- 句読点と空白 ---- */

NAOS_TEST(punctuation_representatives)
{
    NAOS_CHECK_TRUE(amark_unicode_is_punctuation('!'));
    NAOS_CHECK_TRUE(amark_unicode_is_punctuation(0x00A3u)); /* £（Sc） */
    NAOS_CHECK_TRUE(amark_unicode_is_punctuation(0x3001u)); /* 、（Po） */
    NAOS_CHECK_FALSE(amark_unicode_is_punctuation('a'));

    NAOS_CHECK_TRUE(amark_unicode_is_punctuation('~'));
    NAOS_CHECK_TRUE(amark_unicode_is_punctuation(0x00A9u));  /* ©（So） */
    NAOS_CHECK_TRUE(amark_unicode_is_punctuation(0x2014u));  /* —（Pd） */
    NAOS_CHECK_TRUE(amark_unicode_is_punctuation(0x1F600u)); /* 絵文字（So） */
    NAOS_CHECK_FALSE(amark_unicode_is_punctuation(' '));
    NAOS_CHECK_FALSE(amark_unicode_is_punctuation('0'));
    NAOS_CHECK_FALSE(amark_unicode_is_punctuation(0x0000u));
    NAOS_CHECK_FALSE(amark_unicode_is_punctuation(0x007Fu));
    NAOS_CHECK_FALSE(amark_unicode_is_punctuation(0x00A0u)); /* ノーブレークスペース（Zs） */
    NAOS_CHECK_FALSE(amark_unicode_is_punctuation(0x3042u)); /* あ（Lo） */
    NAOS_CHECK_FALSE(amark_unicode_is_punctuation(0x10FFFFu));
}

NAOS_TEST(ascii_punctuation_matches_unicode_class)
{
    static const char ascii_punctuation[] = "!\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~";
    uint32_t c;

    for (c = 0; c < 0x80u; c++)
    {
        bool expected = (c != 0) && (strchr(ascii_punctuation, (int)c) != NULL);

        NAOS_CHECK_INT_EQ(expected, amark_syntax_is_ascii_punctuation(c));
        NAOS_CHECK_INT_EQ(expected, amark_unicode_is_punctuation(c));
    }

    NAOS_CHECK_FALSE(amark_syntax_is_ascii_punctuation(0x00A3u));
    NAOS_CHECK_FALSE(amark_syntax_is_ascii_punctuation(0x3001u));
}

NAOS_TEST(whitespace_representatives)
{
    NAOS_CHECK_TRUE(amark_unicode_is_whitespace(0x3000u)); /* 和文の全角スペース */
    NAOS_CHECK_TRUE(amark_unicode_is_whitespace(' '));
    NAOS_CHECK_TRUE(amark_unicode_is_whitespace('\t'));
    NAOS_CHECK_TRUE(amark_unicode_is_whitespace('\n'));
    NAOS_CHECK_TRUE(amark_unicode_is_whitespace('\f'));
    NAOS_CHECK_TRUE(amark_unicode_is_whitespace('\r'));
    NAOS_CHECK_TRUE(amark_unicode_is_whitespace(0x00A0u));
    NAOS_CHECK_TRUE(amark_unicode_is_whitespace(0x2000u));
    NAOS_CHECK_TRUE(amark_unicode_is_whitespace(0x200Au));
    NAOS_CHECK_TRUE(amark_unicode_is_whitespace(0x202Fu));

    NAOS_CHECK_FALSE(amark_unicode_is_whitespace('a'));
    NAOS_CHECK_FALSE(amark_unicode_is_whitespace('\v'));
    NAOS_CHECK_FALSE(amark_unicode_is_whitespace(0x0000u));
    NAOS_CHECK_FALSE(amark_unicode_is_whitespace(0x0085u)); /* NEL（Cc） */
    NAOS_CHECK_FALSE(amark_unicode_is_whitespace(0x200Bu)); /* ゼロ幅スペース（Cf） */
    NAOS_CHECK_FALSE(amark_unicode_is_whitespace(0x2028u)); /* 行区切り（Zl） */
    NAOS_CHECK_FALSE(amark_unicode_is_whitespace(0x3001u));
}

/* ---- 表 ---- */

NAOS_TEST(punctuation_ranges_ascending_without_duplicates)
{
    size_t i;

    NAOS_REQUIRE_TRUE(amark_unicode_punctuation_range_count > 0);
    NAOS_CHECK_TRUE(amark_unicode_punctuation_ranges[0].first >= 0x80u);

    for (i = 0; i < amark_unicode_punctuation_range_count; i++)
    {
        const amark_unicode_range_t *range = &amark_unicode_punctuation_ranges[i];

        NAOS_CHECK_TRUE(range->first <= range->last);
        NAOS_CHECK_TRUE(range->last <= 0x10FFFFu);
        NAOS_CHECK_TRUE(amark_unicode_is_punctuation(range->first));
        NAOS_CHECK_TRUE(amark_unicode_is_punctuation(range->last));

        if (i > 0)
        {
            /* 昇順で重ならず、隣接する範囲はまとめてある */
            NAOS_CHECK_TRUE((amark_unicode_punctuation_ranges[i - 1].last + 1u) < range->first);
            NAOS_CHECK_FALSE(amark_unicode_is_punctuation(range->first - 1u));
        }
    }
}

NAOS_TEST(whitespace_table_ascending_without_duplicates)
{
    size_t i;

    /* Unicode 16.0.0 の Zs は 17 文字。0x80 未満の U+0020 を除いて 16 文字 */
    NAOS_REQUIRE_UINT_EQ(16u, amark_unicode_whitespace_char_count);
    NAOS_CHECK_UINT_EQ(0x00A0u, amark_unicode_whitespace_chars[0]);
    NAOS_CHECK_UINT_EQ(0x3000u, amark_unicode_whitespace_chars[amark_unicode_whitespace_char_count - 1u]);

    for (i = 0; i < amark_unicode_whitespace_char_count; i++)
    {
        NAOS_CHECK_TRUE(amark_unicode_whitespace_chars[i] >= 0x80u);
        NAOS_CHECK_TRUE(amark_unicode_is_whitespace(amark_unicode_whitespace_chars[i]));

        if (i > 0)
        {
            NAOS_CHECK_TRUE(amark_unicode_whitespace_chars[i - 1] < amark_unicode_whitespace_chars[i]);
        }
    }
}

NAOS_TEST(case_fold_table_ascending_without_duplicates)
{
    size_t i;

    NAOS_REQUIRE_TRUE(amark_syntax_case_fold_count > 0);

    for (i = 0; i < amark_syntax_case_fold_count; i++)
    {
        const amark_syntax_case_fold_entry_t *entry = &amark_syntax_case_folds[i];
        size_t k;

        NAOS_CHECK_TRUE((entry->count >= 1u) && (entry->count <= AMARK_SYNTAX_CASE_FOLD_MAX));

        for (k = entry->count; k < AMARK_SYNTAX_CASE_FOLD_MAX; k++)
        {
            NAOS_CHECK_UINT_EQ(0u, entry->to[k]);
        }

        if (i > 0)
        {
            NAOS_CHECK_TRUE(amark_syntax_case_folds[i - 1].from < entry->from);
        }
    }
}

/* ---- 畳み込み ---- */

NAOS_TEST(case_fold_representatives)
{
    uint32_t folded[AMARK_SYNTAX_CASE_FOLD_MAX];

    /* ẞ（U+1E9E）は状態 F で ss */
    NAOS_REQUIRE_UINT_EQ(2u, amark_syntax_case_fold(0x1E9Eu, folded));
    NAOS_CHECK_UINT_EQ('s', folded[0]);
    NAOS_CHECK_UINT_EQ('s', folded[1]);

    /* ß（U+00DF）も状態 F で ss */
    NAOS_REQUIRE_UINT_EQ(2u, amark_syntax_case_fold(0x00DFu, folded));
    NAOS_CHECK_UINT_EQ('s', folded[0]);
    NAOS_CHECK_UINT_EQ('s', folded[1]);

    /* 状態 C */
    NAOS_REQUIRE_UINT_EQ(1u, amark_syntax_case_fold('A', folded));
    NAOS_CHECK_UINT_EQ('a', folded[0]);
    NAOS_REQUIRE_UINT_EQ(1u, amark_syntax_case_fold(0x0391u, folded)); /* Α → α */
    NAOS_CHECK_UINT_EQ(0x03B1u, folded[0]);

    /* 3 個に畳み込む: ﬃ（U+FB03）→ ffi */
    NAOS_REQUIRE_UINT_EQ(3u, amark_syntax_case_fold(0xFB03u, folded));
    NAOS_CHECK_UINT_EQ('f', folded[0]);
    NAOS_CHECK_UINT_EQ('f', folded[1]);
    NAOS_CHECK_UINT_EQ('i', folded[2]);

    /* 表にない文字は自身 */
    NAOS_REQUIRE_UINT_EQ(1u, amark_syntax_case_fold('a', folded));
    NAOS_CHECK_UINT_EQ('a', folded[0]);
    NAOS_REQUIRE_UINT_EQ(1u, amark_syntax_case_fold(0x3042u, folded));
    NAOS_CHECK_UINT_EQ(0x3042u, folded[0]);
    NAOS_REQUIRE_UINT_EQ(1u, amark_syntax_case_fold(0x10FFFFu, folded));
    NAOS_CHECK_UINT_EQ(0x10FFFFu, folded[0]);
    NAOS_REQUIRE_UINT_EQ(1u, amark_syntax_case_fold(0u, folded));
    NAOS_CHECK_UINT_EQ(0u, folded[0]);
}

NAOS_TEST(case_fold_every_entry_found)
{
    size_t i;

    for (i = 0; i < amark_syntax_case_fold_count; i++)
    {
        const amark_syntax_case_fold_entry_t *entry = &amark_syntax_case_folds[i];
        uint32_t folded[AMARK_SYNTAX_CASE_FOLD_MAX];
        size_t count = amark_syntax_case_fold(entry->from, folded);
        size_t k;

        NAOS_REQUIRE_UINT_EQ(entry->count, count);

        for (k = 0; k < count; k++)
        {
            NAOS_CHECK_UINT_EQ(entry->to[k], folded[k]);
        }
    }
}

/* ---- 名前付き文字参照の表 ---- */

/* 表の名前 name を探し、見つかればその項目を返す（線形探索。表の検査用） */
static const amark_syntax_entity_t *test_find_entity(const char *name)
{
    size_t len = strlen(name);
    size_t i;

    for (i = 0; i < amark_syntax_entity_count; i++)
    {
        const amark_syntax_entity_t *entity = &amark_syntax_entities[i];

        if ((entity->name_len == len) && (memcmp(entity->name, name, len) == 0))
        {
            return entity;
        }
    }

    return NULL;
}

/* 名前のバイト順の比較（a が b より前なら負） */
static int test_compare_names(const amark_syntax_entity_t *a, const amark_syntax_entity_t *b)
{
    size_t common = (a->name_len < b->name_len) ? a->name_len : b->name_len;
    int order = memcmp(a->name, b->name, common);

    if (order != 0)
    {
        return order;
    }

    return (a->name_len < b->name_len) ? -1 : ((a->name_len > b->name_len) ? 1 : 0);
}

NAOS_TEST(entity_table_ascending_without_duplicates)
{
    size_t i;

    /* entities.json の 2231 個の名前のうち `;` で終わる 2125 個（`;` なしの旧来の 106 個は採らない） */
    NAOS_REQUIRE_UINT_EQ(2125u, amark_syntax_entity_count);

    for (i = 0; i < amark_syntax_entity_count; i++)
    {
        const amark_syntax_entity_t *entity = &amark_syntax_entities[i];
        uint32_t k;

        /* 名前は `&` と `;` を含まない [A-Za-z][A-Za-z0-9]{0,31} */
        NAOS_REQUIRE_TRUE((entity->name_len >= 1u) && (entity->name_len <= AMARK_SYNTAX_ENTITY_MAX_NAME));
        NAOS_CHECK_UINT_EQ(entity->name_len, strlen(entity->name));
        NAOS_CHECK_TRUE(((entity->name[0] >= 'A') && (entity->name[0] <= 'Z')) ||
                        ((entity->name[0] >= 'a') && (entity->name[0] <= 'z')));
        for (k = 0; k < entity->name_len; k++)
        {
            char c = entity->name[k];

            NAOS_CHECK_TRUE(((c >= 'A') && (c <= 'Z')) || ((c >= 'a') && (c <= 'z')) || ((c >= '0') && (c <= '9')));
        }

        /* コードポイントは妥当な Unicode のスカラー値。2 個目は 0（なし）か妥当な値 */
        NAOS_CHECK_TRUE((entity->code_points[0] > 0) && (entity->code_points[0] <= 0x10FFFFu));
        NAOS_CHECK_FALSE((entity->code_points[0] >= 0xD800u) && (entity->code_points[0] <= 0xDFFFu));
        NAOS_CHECK_TRUE(entity->code_points[1] <= 0x10FFFFu);
        NAOS_CHECK_FALSE((entity->code_points[1] >= 0xD800u) && (entity->code_points[1] <= 0xDFFFu));

        if (i > 0)
        {
            NAOS_CHECK_TRUE(test_compare_names(&amark_syntax_entities[i - 1], entity) < 0);
        }
    }
}

NAOS_TEST(entity_table_representatives)
{
    const amark_syntax_entity_t *entity;

    entity = test_find_entity("amp");
    NAOS_REQUIRE_NOT_NULL(entity);
    NAOS_CHECK_UINT_EQ('&', entity->code_points[0]);
    NAOS_CHECK_UINT_EQ(0u, entity->code_points[1]);

    /* 2 コードポイント: ≧（U+2267）と結合用の斜線（U+0338） */
    entity = test_find_entity("ngE");
    NAOS_REQUIRE_NOT_NULL(entity);
    NAOS_CHECK_UINT_EQ(0x2267u, entity->code_points[0]);
    NAOS_CHECK_UINT_EQ(0x0338u, entity->code_points[1]);

    /* 最長の名前（31 文字） */
    entity = test_find_entity("CounterClockwiseContourIntegral");
    NAOS_REQUIRE_NOT_NULL(entity);
    NAOS_CHECK_UINT_EQ(31u, entity->name_len);
    NAOS_CHECK_UINT_EQ(0x2233u, entity->code_points[0]);

    /* `&` や `;` を含む名前、大文字小文字の違う名前はない */
    NAOS_CHECK_NULL(test_find_entity("amp;"));
    NAOS_CHECK_NULL(test_find_entity("&amp;"));
    NAOS_CHECK_NULL(test_find_entity("Amp"));
}

NAOS_TEST(entity_table_longest_name)
{
    size_t longest = 0;
    size_t i;

    for (i = 0; i < amark_syntax_entity_count; i++)
    {
        if (amark_syntax_entities[i].name_len > longest)
        {
            longest = amark_syntax_entities[i].name_len;
        }
    }

    NAOS_CHECK_UINT_EQ(31u, longest);
}

/* ---- 前後の文字 ---- */

NAOS_TEST(char_before_and_at)
{
    /* a, é（2 バイト）, あ（3 バイト）, 😀（4 バイト）, * */
    amark_slice_t text = SLICE("a\xC3\xA9\xE3\x81\x82\xF0\x9F\x98\x80*");

    /* 先頭と末尾は行末 */
    NAOS_CHECK_UINT_EQ('\n', amark_syntax_char_before(text, 0));
    NAOS_CHECK_UINT_EQ('\n', amark_syntax_char_at(text, text.len));

    NAOS_CHECK_UINT_EQ('a', amark_syntax_char_at(text, 0));
    NAOS_CHECK_UINT_EQ('a', amark_syntax_char_before(text, 1));
    NAOS_CHECK_UINT_EQ(0x00E9u, amark_syntax_char_at(text, 1));
    NAOS_CHECK_UINT_EQ(0x00E9u, amark_syntax_char_before(text, 3));
    NAOS_CHECK_UINT_EQ(0x3042u, amark_syntax_char_at(text, 3));
    NAOS_CHECK_UINT_EQ(0x3042u, amark_syntax_char_before(text, 6));
    NAOS_CHECK_UINT_EQ(0x1F600u, amark_syntax_char_at(text, 6));
    NAOS_CHECK_UINT_EQ(0x1F600u, amark_syntax_char_before(text, 10));
    NAOS_CHECK_UINT_EQ('*', amark_syntax_char_at(text, 10));
    NAOS_CHECK_UINT_EQ('*', amark_syntax_char_before(text, 11));
}

NAOS_TEST(char_before_and_at_empty_text)
{
    amark_slice_t empty = amark_slice_make(NULL, 0);

    NAOS_CHECK_UINT_EQ('\n', amark_syntax_char_before(empty, 0));
    NAOS_CHECK_UINT_EQ('\n', amark_syntax_char_at(empty, 0));
}

/* ---- flanking ---- */

/* flanking の 1 つの場合: text の位置 offset から長さ run_len の並びについての期待値 */
typedef struct test_flanking_case
{
    const char *text;
    size_t offset;
    size_t run_len;
    bool left;
    bool right;
    bool before_punct;
    bool after_punct;
} test_flanking_case_t;

static void test_check_flanking_cases(const test_flanking_case_t *cases, size_t count)
{
    size_t i;

    for (i = 0; i < count; i++)
    {
        const test_flanking_case_t *c = &cases[i];
        amark_slice_t text = amark_slice_make(c->text, strlen(c->text));
        /* 書かれたことを確かめるため、期待値の否定で初期化する */
        bool left = !c->left;
        bool right = !c->right;
        bool before_punct = !c->before_punct;
        bool after_punct = !c->after_punct;

        amark_syntax_flanking(text, c->offset, c->run_len, &left, &right, &before_punct, &after_punct);
        NAOS_CHECK_INT_EQ(c->left, left);
        NAOS_CHECK_INT_EQ(c->right, right);
        NAOS_CHECK_INT_EQ(c->before_punct, before_punct);
        NAOS_CHECK_INT_EQ(c->after_punct, after_punct);
    }
}

NAOS_TEST(flanking_ascii_combinations)
{
    /* 直前と直後の分類（空白・句読点・英数字）の 9 通り。内容の端は行末（空白）とみなす */
    static const test_flanking_case_t cases[] = {
        /* text, offset, run_len, left, right, before_punct, after_punct */
        {"a*b", 1, 1, true, true, false, false},     /* 英数字 | 英数字 */
        {"a*.", 1, 1, false, true, false, true},     /* 英数字 | 句読点 */
        {"a* ", 1, 1, false, true, false, false},    /* 英数字 | 空白 */
        {".*b", 1, 1, true, false, true, false},     /* 句読点 | 英数字 */
        {".*.", 1, 1, true, true, true, true},       /* 句読点 | 句読点 */
        {".* ", 1, 1, false, true, true, false},     /* 句読点 | 空白 */
        {" *b", 1, 1, true, false, false, false},    /* 空白 | 英数字 */
        {" *.", 1, 1, true, false, false, true},     /* 空白 | 句読点 */
        {" * ", 1, 1, false, false, false, false},   /* 空白 | 空白 */
        {"\t*\n", 1, 1, false, false, false, false}, /* タブと行末も空白 */
        /* 仕様の例の形: a**"foo"** の開き（right だけ）、"**foo** の形の閉じ */
        {"a**\"foo\"", 1, 2, false, true, false, true},
        {"\"**a", 1, 2, true, false, true, false},
    };

    test_check_flanking_cases(cases, sizeof(cases) / sizeof(cases[0]));
}

NAOS_TEST(flanking_content_edges)
{
    /* 内容の先頭の直前と末尾の直後は行末（空白）とみなす */
    static const test_flanking_case_t cases[] = {
        {"*a", 0, 1, true, false, false, false},  {"*.", 0, 1, true, false, false, true},
        {"* ", 0, 1, false, false, false, false}, {"a*", 1, 1, false, true, false, false},
        {".*", 1, 1, false, true, true, false},   {"**", 0, 2, false, false, false, false},
        {"*", 0, 1, false, false, false, false},
    };

    test_check_flanking_cases(cases, sizeof(cases) / sizeof(cases[0]));
}

NAOS_TEST(flanking_uses_run_length)
{
    /* 直後の文字は並びの終わり（offset + run_len）の文字。長さ 1 として読むと直後が `*`（句読点）になる */
    static const test_flanking_case_t cases[] = {
        {"a**b", 1, 2, true, true, false, false},
        {"a***b", 1, 3, true, true, false, false},
        {"a**b", 1, 1, false, true, false, true},
        {"x a__ b", 3, 2, false, true, false, false},
    };

    test_check_flanking_cases(cases, sizeof(cases) / sizeof(cases[0]));
}

NAOS_TEST(flanking_unicode)
{
    static const test_flanking_case_t cases[] = {
        /* Unicode の空白（U+3000 全角スペース、U+00A0 ノーブレークスペース） */
        {"\xE3\x80\x80*a", 3, 1, true, false, false, false},
        {"a*\xE3\x80\x80", 1, 1, false, true, false, false},
        {"\xC2\xA0*a\xC2\xA0", 2, 1, true, false, false, false},
        /* Unicode の句読点（`£` は Sc、`、` は Po）。仕様の例 354 の形: a*£ は開けない */
        {"a*\xC2\xA3", 1, 1, false, true, false, true},
        {"\xC2\xA3*a", 2, 1, true, false, true, false},
        {"\xE3\x80\x81*\xE3\x80\x81", 3, 1, true, true, true, true},
        /* 多バイトの英字（あ、é）は英数字と同じ */
        {"\xE3\x81\x82*\xC3\xA9", 3, 1, true, true, false, false},
        {"\xE3\x81\x82**", 3, 2, false, true, false, false},
    };

    test_check_flanking_cases(cases, sizeof(cases) / sizeof(cases[0]));
}

NAOS_TEST(flanking_optional_outputs)
{
    amark_slice_t text = SLICE(".*a");
    bool left = false;
    bool right = true;

    /* 句読点の出力は NULL なら書かない */
    amark_syntax_flanking(text, 1, 1, &left, &right, NULL, NULL);
    NAOS_CHECK_TRUE(left);
    NAOS_CHECK_FALSE(right);
}

/* ---- 生成物の記録 ---- */

/* src_dir からの相対パス path のファイルの先頭を head に読み、読んだバイト数を返す（失敗なら 0） */
static size_t test_read_head(const char *path, char head[TEST_HEAD_SIZE + 1u])
{
    char full[1024];
    FILE *file;
    size_t len;

    if (snprintf(full, sizeof(full), "%s/%s", AMARK_SOURCE_DIR, path) >= (int)sizeof(full))
    {
        return 0;
    }

    file = fopen(full, "rb");
    if (file == NULL)
    {
        return 0;
    }

    len = fread(head, 1, TEST_HEAD_SIZE, file);
    fclose(file);
    head[len] = '\0';
    return len;
}

/* head に "SHA-256: " と 64 桁の小文字 16 進数が続く行があれば真 */
static bool test_has_sha256(const char *head)
{
    const char *p = strstr(head, "SHA-256: ");
    size_t i;

    if (p == NULL)
    {
        return false;
    }

    p += strlen("SHA-256: ");
    for (i = 0; i < 64u; i++)
    {
        bool hex = ((p[i] >= '0') && (p[i] <= '9')) || ((p[i] >= 'a') && (p[i] <= 'f'));

        if (!hex)
        {
            return false;
        }
    }

    return true;
}

/* 生成物の先頭に、定型ヘッダ・生成物である旨・出典 URL・版・SHA-256・ライセンスの記録があることを確かめる */
static void test_check_generated_head(const char *path, const char *source_url)
{
    static const char test_copyright_header[] =
        "/*\n * Copyright (c) 2026 The Amark Authors\n * SPDX-License-Identifier: MIT\n */\n";
    static char head[TEST_HEAD_SIZE + 1u];

    NAOS_REQUIRE_TRUE(test_read_head(path, head) > 0);
    NAOS_CHECK_TRUE(strncmp(head, test_copyright_header, strlen(test_copyright_header)) == 0);
    NAOS_CHECK_NOT_NULL(strstr(head, "tools/generate_unicode_tables.py"));
    NAOS_CHECK_NOT_NULL(strstr(head, "DO NOT EDIT"));
    NAOS_CHECK_NOT_NULL(strstr(head, source_url));
    NAOS_CHECK_NOT_NULL(strstr(head, "Unicode 16.0.0"));
    NAOS_CHECK_TRUE(test_has_sha256(head));
    NAOS_CHECK_NOT_NULL(strstr(head, "UNICODE LICENSE V3"));
    NAOS_CHECK_NOT_NULL(strstr(head, "Unicode, Inc."));
}

NAOS_TEST(entity_table_records_provenance)
{
    static const char test_copyright_header[] =
        "/*\n * Copyright (c) 2026 The Amark Authors\n * SPDX-License-Identifier: MIT\n */\n";
    static char head[TEST_HEAD_SIZE + 1u];

    NAOS_REQUIRE_TRUE(test_read_head("src/syntax/syntax_entity_data.c", head) > 0);
    NAOS_CHECK_TRUE(strncmp(head, test_copyright_header, strlen(test_copyright_header)) == 0);
    NAOS_CHECK_NOT_NULL(strstr(head, "tools/generate_entity_table.py"));
    NAOS_CHECK_NOT_NULL(strstr(head, "DO NOT EDIT"));
    NAOS_CHECK_NOT_NULL(strstr(head, "https://html.spec.whatwg.org/entities.json"));
    NAOS_CHECK_NOT_NULL(strstr(head, "Retrieved"));
    NAOS_CHECK_TRUE(test_has_sha256(head));
    NAOS_CHECK_NOT_NULL(strstr(head, "CC BY 4.0"));
    NAOS_CHECK_NOT_NULL(strstr(head, "WHATWG"));
}

NAOS_TEST(generated_files_record_provenance)
{
    test_check_generated_head("src/base/unicode_class_data.c",
                              "https://www.unicode.org/Public/16.0.0/ucd/UnicodeData.txt");
    test_check_generated_head("src/syntax/syntax_case_fold_data.c",
                              "https://www.unicode.org/Public/16.0.0/ucd/CaseFolding.txt");
}

/* clang-format off */
NAOS_SUITE(syntax_data,
    NAOS_ADD_TEST(punctuation_representatives),
    NAOS_ADD_TEST(ascii_punctuation_matches_unicode_class),
    NAOS_ADD_TEST(whitespace_representatives),
    NAOS_ADD_TEST(punctuation_ranges_ascending_without_duplicates),
    NAOS_ADD_TEST(whitespace_table_ascending_without_duplicates),
    NAOS_ADD_TEST(case_fold_table_ascending_without_duplicates),
    NAOS_ADD_TEST(case_fold_representatives),
    NAOS_ADD_TEST(case_fold_every_entry_found),
    NAOS_ADD_TEST(entity_table_ascending_without_duplicates),
    NAOS_ADD_TEST(entity_table_representatives),
    NAOS_ADD_TEST(entity_table_longest_name),
    NAOS_ADD_TEST(char_before_and_at),
    NAOS_ADD_TEST(char_before_and_at_empty_text),
    NAOS_ADD_TEST(flanking_ascii_combinations),
    NAOS_ADD_TEST(flanking_content_edges),
    NAOS_ADD_TEST(flanking_uses_run_length),
    NAOS_ADD_TEST(flanking_unicode),
    NAOS_ADD_TEST(flanking_optional_outputs),
    NAOS_ADD_TEST(generated_files_record_provenance),
    NAOS_ADD_TEST(entity_table_records_provenance)
)

NAOS_MAIN(
    NAOS_ADD_SUITE(syntax_data)
)
/* clang-format on */
