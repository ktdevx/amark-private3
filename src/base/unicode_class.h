/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * Unicode 16.0.0 の句読点・空白の判定（非公開の基盤層の部品）。commonmark の規則の層（flanking・エスケープ）と
 * markdown-renderer（出力側の flanking）が同じ分類を使う。include/ に置かず、宣言に AMARK_API を付けないため、
 * 動的ライブラリから export しない。ほかの spec が使う場合もこのヘッダだけを include する。
 *
 * 表は生成物 src/base/unicode_class_data.c（tools/generate_unicode_tables.py が UnicodeData.txt から作る）に
 * あり、0x80 以上のコードポイントだけを昇順に持つ。ASCII は表を引かずに判定する。
 * 所有と変更: commonmark の spec が所有する。関数・意味・表の変更は markdown-renderer の再検証を伴う。
 */
#ifndef AMARK_BASE_UNICODE_CLASS_H
#define AMARK_BASE_UNICODE_CLASS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* コードポイントの閉区間 [first, last] */
typedef struct amark_unicode_range
{
    uint32_t first;
    uint32_t last;
} amark_unicode_range_t;

/*
 * 句読点（一般カテゴリ P: Pc Pd Pe Pf Pi Po Ps、S: Sc Sk Sm So）のうち 0x80 以上の範囲。first の昇順で、
 * 範囲は重ならず隣接もしない（隣接する範囲は 1 つにまとめてある）
 */
extern const amark_unicode_range_t amark_unicode_punctuation_ranges[];
extern const size_t amark_unicode_punctuation_range_count;

/* 一般カテゴリ Zs のうち 0x80 以上のコードポイント。昇順で重複がない */
extern const uint32_t amark_unicode_whitespace_chars[];
extern const size_t amark_unicode_whitespace_char_count;

/* ASCII 句読点（!"#$%&'()*+,-./:;<=>?@[\]^_`{|}~）、または一般カテゴリ P / S の文字なら真 */
bool amark_unicode_is_punctuation(uint32_t c);

/* 一般カテゴリ Zs の文字、タブ（U+0009）、LF（U+000A）、FF（U+000C）、CR（U+000D）なら真 */
bool amark_unicode_is_whitespace(uint32_t c);

#endif /* AMARK_BASE_UNICODE_CLASS_H */
