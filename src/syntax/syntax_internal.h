/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 規則の層の非公開の共有定義。src/syntax/ の .c が共有する宣言と、規則の間の内部の約束を置く。宣言に
 * AMARK_API を付けず、動的ライブラリから export しない。公開ヘッダからも、プリセットの層（src/cmark/）からも
 * include しない（プリセットは規則の公開 API amark/syntax.h だけを使う）。
 *
 * 記述子: 各規則の拡張・構文・処理器の記述子は、その規則のソースの static const とし、ここでは宣言しない
 * （公開の生成関数 amark_syntax_<rule>_create だけが参照する）。
 *
 * リンク参照定義の約束（要件 5.7）:
 * - 定義は parser-core の定義テーブルの名前空間 AMARK_SYNTAX_LINK_SPACE に置く
 * - 鍵は正規化したラベル（Unicode の大文字小文字の畳み込みと、連続する空白の 1 個のスペースへの置き換え）
 * - 値は amark_syntax_link_definition_t。1 回の amark_malloc で構造体と 2 つの文字列を連続して確保し、
 *   1 回の amark_free で解放する
 * - 書くのは link_reference_definition の規則、読むのは link の規則だけである。同じ正規化ラベルの定義が
 *   既にあれば最初の定義を保つ
 * - 名前空間は方言に属さない規則の間の約束であり、将来の GFM の規則（脚注など）が同じ定義を参照する場合も
 *   本ヘッダの約束に従う。第三者の拡張にとっては非公開である
 */
#ifndef AMARK_SYNTAX_SYNTAX_INTERNAL_H
#define AMARK_SYNTAX_SYNTAX_INTERNAL_H

#include <amark/buffer.h>
#include <amark/extension.h>
#include <amark/syntax.h>
#include <amark/utf8.h>

#include <stddef.h>

/* 定義テーブルの名前空間（リンク参照定義） */
#define AMARK_SYNTAX_LINK_SPACE "link"

/* リンクのラベルの内容の最大文字数（要件 5.8） */
#define AMARK_SYNTAX_MAX_LABEL_LENGTH 999

/* リンクの宛先の括弧の入れ子の最大段数（要件 9.5） */
#define AMARK_SYNTAX_MAX_PAREN_DEPTH 32

/* 参照の展開量の上限の下限（要件 9.4） */
#define AMARK_SYNTAX_MIN_EXPANSION_LIMIT 100000u

/* リンク参照定義の値（定義テーブルの名前空間 AMARK_SYNTAX_LINK_SPACE の値） */
typedef struct amark_syntax_link_definition
{
    char *url;        /* 所有。エスケープと文字参照を解決済み。NUL 終端 */
    size_t url_len;   /* url のバイト数（NUL を含まない） */
    char *title;      /* 所有。url と同じく解決済み。NUL 終端。なければ空文字列 */
    size_t title_len; /* title のバイト数（NUL を含まない） */
} amark_syntax_link_definition_t;

#endif /* AMARK_SYNTAX_SYNTAX_INTERNAL_H */
