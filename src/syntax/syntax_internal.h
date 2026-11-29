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
#include "base/unicode_class.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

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

/* ---- 文字（CharClass、src/syntax/syntax_chars.c） ----
 * Unicode の句読点・空白の判定は base/unicode_class.h の amark_unicode_is_punctuation /
 * amark_unicode_is_whitespace を使い、ここでは同じ意味の関数を定義しない。
 */

/* 大文字小文字の畳み込みの先の最大個数 */
#define AMARK_SYNTAX_CASE_FOLD_MAX 3

/* 畳み込みの表の 1 項目（CaseFolding.txt の状態 C と F） */
typedef struct amark_syntax_case_fold_entry
{
    uint32_t from;                           /* 元のコードポイント */
    uint32_t count;                          /* 先の個数（1〜AMARK_SYNTAX_CASE_FOLD_MAX） */
    uint32_t to[AMARK_SYNTAX_CASE_FOLD_MAX]; /* 先のコードポイント（count 個を超える分は 0） */
} amark_syntax_case_fold_entry_t;

/* 畳み込みの表（生成物 src/syntax/syntax_case_fold_data.c）。from の昇順で重複がない */
extern const amark_syntax_case_fold_entry_t amark_syntax_case_folds[];
extern const size_t amark_syntax_case_fold_count;

/* ASCII 句読点（!"#$%&'()*+,-./:;<=>?@[\]^_`{|}~）なら真。0x80 以上は常に偽 */
bool amark_syntax_is_ascii_punctuation(uint32_t c);

/*
 * text の位置 offset の直前の 1 文字を amark_utf8_decode_previous で復号して返す。offset が 0（内容の先頭）
 * なら行末として '\n' を返す。text は妥当な UTF-8 で、offset は文字の境界かつ text.len 以下とする
 */
uint32_t amark_syntax_char_before(amark_slice_t text, size_t offset);

/*
 * text の位置 offset から始まる 1 文字を amark_utf8_decode で復号して返す。offset が text.len 以上
 * （内容の末尾）なら行末として '\n' を返す。text は妥当な UTF-8 で、offset は文字の境界とする
 */
uint32_t amark_syntax_char_at(amark_slice_t text, size_t offset);

/*
 * c の大文字小文字の畳み込み（状態 C と F）を folded に書き、その個数（1〜AMARK_SYNTAX_CASE_FOLD_MAX）を返す。
 * 表になければ c 自身を folded[0] に書いて 1 を返す。表は二分探索で引く
 */
size_t amark_syntax_case_fold(uint32_t c, uint32_t folded[AMARK_SYNTAX_CASE_FOLD_MAX]);

/* ---- 文字参照とエスケープ（EntityAndEscape、src/syntax/syntax_entity_decode.c） ---- */

/* 名前付き文字参照の名前（`&` と `;` を除く）の最大バイト数（`[A-Za-z][A-Za-z0-9]{0,31}`） */
#define AMARK_SYNTAX_ENTITY_MAX_NAME 32

/* 名前付き文字参照の表の 1 項目 */
typedef struct amark_syntax_entity
{
    const char *name;        /* 名前（`&` と `;` を除く。ASCII。NUL 終端） */
    uint32_t name_len;       /* name のバイト数 */
    uint32_t code_points[2]; /* 復号した文字（2 個目がなければ 0） */
} amark_syntax_entity_t;

/* 名前付き文字参照の表（生成物 src/syntax/syntax_entity_data.c）。名前のバイト順の昇順で重複がない */
extern const amark_syntax_entity_t amark_syntax_entities[];
extern const size_t amark_syntax_entity_count;

/*
 * text の位置 offset が '&' のとき、そこから成立する文字参照（名前付き `&name;`、10 進 `&#` + 1〜7 桁 + `;`、
 * 16 進 `&#x` / `&#X` + 1〜6 桁 + `;`）を照合し、成立すれば復号した文字を UTF-8 で out に追記して、参照の
 * バイト数を *consumed に書く。数値の値が 0、サロゲート（0xD800〜0xDFFF）、0x10FFFF 超なら U+FFFD を追記する
 * （要件 6.2）。成立しなければ *consumed を 0 にして out を変えない（要件 6.3）。走査は '&' から高々
 * AMARK_SYNTAX_ENTITY_MAX_NAME + 2 バイトで終わる。引数が不正なら AMARK_ERROR_INVALID_ARGUMENT、追記に
 * 失敗すればそのエラー（*consumed は 0）
 */
amark_error_t amark_syntax_decode_entity(amark_slice_t text, size_t offset, amark_buffer_t *out, size_t *consumed);

/*
 * text のバックスラッシュエスケープ（ASCII 句読点の前の `\` を除く）と文字参照を解決して out に追記する。
 * リンクの宛先・title、フェンスコードの info 文字列に使う。それ以外のバイトはそのまま写す（text が妥当な
 * UTF-8 なら出力も妥当な UTF-8）。追記に失敗すればそのエラー（out には途中までが残る）
 */
amark_error_t amark_syntax_unescape(amark_slice_t text, amark_buffer_t *out);

#endif /* AMARK_SYNTAX_SYNTAX_INTERNAL_H */
