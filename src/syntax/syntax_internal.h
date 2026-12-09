/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 規則の層の非公開の共有定義。src/syntax/ の .c が共有する宣言と、規則の間の内部の約束を置く。宣言に
 * AMARK_API を付けず、動的ライブラリから export しない。公開ヘッダからも、プリセットの層（src/preset/）からも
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

#include <amark/block_syntax.h>
#include <amark/buffer.h>
#include <amark/extension.h>
#include <amark/slice.h>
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
 * text の位置 offset から長さ run_len のデリミタの並び（強調の `*` `_`、取り消し線の `~~`）の flanking を
 * 判定する（CommonMark 0.31.2 の 6.2）。直前の文字は amark_syntax_char_before(text, offset)、直後の文字は
 * amark_syntax_char_at(text, offset + run_len) で、内容の端は行末（空白）とみなす。空白と句読点は Unicode の
 * 分類（amark_unicode_is_whitespace / amark_unicode_is_punctuation）に従う。
 * - *left（left-flanking）: 直後が空白でなく、かつ（直後が句読点でない、または直前が空白か句読点）
 * - *right（right-flanking）: 直前が空白でなく、かつ（直前が句読点でない、または直後が空白か句読点）
 * - *before_punct / *after_punct: 直前 / 直後が句読点か（`_` の単語内の制限に使う）
 * 出力引数は NULL なら書かない。text は妥当な UTF-8 で、offset と offset + run_len は文字の境界かつ text.len
 * 以下とする。利用者は強調（syntax_emphasis.c）と gfm の取り消し線
 */
void amark_syntax_flanking(amark_slice_t text, size_t offset, size_t run_len, bool *left, bool *right,
                           bool *before_punct, bool *after_punct);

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

/* ---- リンクの走査（LinkScan、src/syntax/syntax_link_scan.c） ----
 * リンク参照定義とインラインリンクで共有する。エスケープは `\` と続く ASCII 句読点の 2 バイトとして読み飛ばす。
 * 行末は LF、CR、CR LF。空白はスペース、タブ、行末。
 */

/*
 * text の位置 offset が '[' のとき、エスケープされない最初の ']' までのバイト数（両方の括弧を含む）を返す。
 * 内容がエスケープされない '[' を含む、閉じの ']' がない、または内容が AMARK_SYNTAX_MAX_LABEL_LENGTH 文字を
 * 超える（その時点で走査を打ち切る、要件 5.8、9.1）なら 0。offset が '[' でないか text.len 以上でも 0。
 * 空白だけの内容は不成立にしない（amark_syntax_is_valid_label で判定する）
 */
size_t amark_syntax_scan_link_label(amark_slice_t text, size_t offset);

/*
 * label（括弧を除くラベルの内容）が、AMARK_SYNTAX_MAX_LABEL_LENGTH 文字以下で、空白でない文字を含み、
 * エスケープされない角括弧を含まないなら真（要件 5.8）。ショートカット・省略の参照でリンクテキストを
 * ラベルとして使う場合にも使う
 */
bool amark_syntax_is_valid_label(amark_slice_t label);

/*
 * label（括弧を除くラベルの内容、妥当な UTF-8）を正規化して out に追記する: 各文字を大文字小文字の
 * 畳み込み（状態 C と F）で置き換え、前後の空白を除き、連続する空白を 1 個のスペースにする（要件 7.7）。
 * エスケープは解決しない。1 回の走査で、出力は入力の高々 3 倍のコードポイント。引数が不正なら
 * AMARK_ERROR_INVALID_ARGUMENT、追記に失敗すればそのエラーを返し、どちらでも out を呼び出し前の長さに戻す
 */
amark_error_t amark_syntax_normalize_label(amark_slice_t label, amark_buffer_t *out);

/*
 * text の位置 offset から始まるリンクの宛先を走査する。`<` で始まれば山括弧の形（行末とエスケープされない
 * `<` を含まず、エスケープされない `>` で閉じる。空でもよい）、そうでなければ括弧の釣り合う形（空でなく、
 * ASCII の制御文字とスペースを含まず、エスケープされない括弧が釣り合い、入れ子が AMARK_SYNTAX_MAX_PAREN_DEPTH
 * 段以下。釣り合わない `)`、スペース、制御文字、内容の末尾の手前で終わる）。成立すれば真を返し、*end に
 * 宛先の直後の位置、*raw に生の範囲（山括弧の形では括弧を除く。エスケープは未解決）、*bracketed に山括弧の
 * 形かを書く。不成立なら偽を返し、出力引数を変えない（要件 9.5）。offset が text.len 以上、または出力引数が
 * NULL なら偽
 */
bool amark_syntax_scan_link_destination(amark_slice_t text, size_t offset, size_t *end, amark_slice_t *raw,
                                        bool *bracketed);

/*
 * text の位置 offset から始まるリンクの title（`"..."`、`'...'`、`(...)`）を走査する。閉じと同じ文字
 * （`(...)` では `(` と `)`）はエスケープされたものだけを含められる。行末を含んでよいが空行（行末の後に
 * スペースとタブだけが続いて行末）を含まない。成立すれば真を返し、*end に閉じの直後の位置、*raw に引用を
 * 除く生の内容（エスケープは未解決）を書く。不成立なら偽を返し、出力引数を変えない。offset が text.len 以上、
 * または出力引数が NULL なら偽
 */
bool amark_syntax_scan_link_title(amark_slice_t text, size_t offset, size_t *end, amark_slice_t *raw);

/* ---- HTML の走査（HtmlScan、src/syntax/syntax_html_scan.c） ----
 * 生 HTML（インライン）と HTML ブロックで共有する（CommonMark 0.31.2 の 4.6 HTML blocks と 6.6 Raw HTML）。
 * タグの空白はスペース、タブと高々 1 つの行末（LF、CR、CR LF）。タグ名と属性名は ASCII だけで、大文字小文字を
 * 区別しない照合は ASCII の範囲で行う。
 */

/*
 * 閉じの並びの探索の記憶（要件 9.1）。1 つのインライン対象の内容ごとに amark_syntax_html_memo_init で初期化し、
 * 同じ内容の走査で使い回す。各項目は「この位置以降から始まる閉じの並びがない」ことが分かった位置
 * （SIZE_MAX なら未調査）。閉じの並びが見つからなかった探索はその開始位置を記録し、以後その位置以降から
 * 始まる同種の探索を読まずに不成立にする（閉じのない `<!--` の連続などを線形にする）
 */
typedef struct amark_syntax_html_memo
{
    size_t no_comment_end_from;     /* この位置以降に "-->" がない（SIZE_MAX なら未調査） */
    size_t no_pi_end_from;          /* "?>" */
    size_t no_cdata_end_from;       /* "]]>" */
    size_t no_declaration_end_from; /* ">" */
} amark_syntax_html_memo_t;

/* memo のすべての項目を未調査（SIZE_MAX）にする。memo が NULL なら何もしない */
void amark_syntax_html_memo_init(amark_syntax_html_memo_t *memo);

/*
 * text の位置 offset が '<' のとき、そこから生 HTML（開きタグ、閉じタグ、コメント、処理命令、宣言、CDATA）
 * として成立するバイト数を返す（なければ 0）。offset が text.len 以上か '<' でなければ 0。memo が NULL なら
 * 記憶を使わない。memo は同じ text に対して初期化したものを渡す
 */
size_t amark_syntax_scan_html_inline(amark_slice_t text, size_t offset, amark_syntax_html_memo_t *memo);

/*
 * rest（行の最初の空白でない位置から行末まで。行末を含んでもよい）が HTML ブロックの開始条件を満たせば
 * 種類 1〜7 を返す（なければ 0）。条件は種類の番号の順に調べる。種類 7 は can_be_kind7 が真のときだけ
 * （段落を中断できない）
 */
int amark_syntax_html_block_start(amark_slice_t rest, bool can_be_kind7);

/*
 * 種類 kind（1〜5）の HTML ブロックの終了条件の並びを rest（1 行）が含めば真。種類 6・7（空行で終わる）と
 * それ以外の値では常に偽
 */
bool amark_syntax_html_block_ends(int kind, amark_slice_t rest);

/* ---- 桁の扱い（BlockUtil、src/syntax/syntax_block_util.c） ----
 * ブロックの規則が共有する、現在位置からの空白の桁の扱い。桁は parser-core の規則（amark/block_syntax.h）に
 * 従い、タブは次の 4 の倍数の桁まで進める。部分消費中のタブは残りの桁だけを数える。いずれもブロック構文の
 * 開始・継続の中でだけ使う（ctx はそのコールバックに渡された文脈）。
 */

/*
 * 現在位置から空白（スペースとタブ）を読んだときの桁数を、limit を上限として、位置を変えずに数える。
 * amark_block_context_get_line・get_offset・get_column から計算し、巻き戻しの API を使わずに「先読みしてから
 * 必要な分だけ amark_block_context_advance_columns する」ために使う
 */
size_t amark_syntax_peek_space_columns(const amark_block_context_t *ctx, size_t limit);

/*
 * 現在位置から空白を最大 columns 桁だけ読み飛ばす。空白でない文字（と行末）の手前で止まる。タブの幅が
 * 残りの桁より大きければタブを部分的に消費する
 */
void amark_syntax_skip_space_columns(amark_block_context_t *ctx, size_t columns);

/* 現在位置から行末までのスライス（部分消費中のタブの残りの桁の補いはしない。判定用） */
amark_slice_t amark_syntax_rest_of_line(const amark_block_context_t *ctx);

/* ---- 表の行の走査（TableScan、src/syntax/syntax_table_scan.c） ----
 * gfm の表の規則（と表の Markdown 出力）が共有する。空白はスペース、タブ、LF、CR、VT、FF（GFM 仕様の
 * whitespace character）。行の分割の規則:
 * - 行の前後の空白を除く。残りが空、または `|` 1 個だけならセルは 0 個
 * - 先頭の `|` 1 個と末尾の `|` 1 個（どちらも `\` の直後でないもの。先頭と同じ `|` は末尾として数えない）を
 *   区切りではなく行の枠として除く
 * - 残りを `\` の直後でない `|` で分ける（`\` の直後の `|` は `\\|` でも区切りにならない。コードスパンの中か
 *   どうかは見ない）。残りが空なら空のセル 1 個
 * - 各セルの内容の前後の空白を除く
 * どの関数も行の長さに比例する時間で、確保しない（amark_syntax_table_unescape_cell の out を除く）。
 */

typedef struct amark_syntax_table_cell_span
{
    size_t start; /* 前後の空白を除いたセルの内容の範囲（行の先頭からのバイト位置） */
    size_t end;
} amark_syntax_table_cell_span_t;

/* 行をセルに分ける。spans が NULL なら数えるだけ。戻り値はセルの数（spans には先頭から capacity 個まで書く） */
size_t amark_syntax_table_split_row(amark_slice_t line, amark_syntax_table_cell_span_t *spans, size_t capacity);

/*
 * 区切り行ならセルの数を返し、そうでなければ 0。alignments が NULL でなければ先頭から capacity 個まで書く。
 * 区切り行は、分けた各セルが「省略可能な `:`、1 個以上の `-`、省略可能な `:`」だけからなる行（セルが 0 個、
 * または空のセルがあれば区切り行ではない）。揃えの値は amark/syntax_node.h の amark_syntax_table_alignment_t
 * （`:-` は LEFT、`-:` は RIGHT、`:-:` は CENTER、`-` は NONE）。区切り行でなければ alignments の内容は
 * 不定（途中まで書かれうる）
 */
size_t amark_syntax_table_scan_delimiter_row(amark_slice_t line, unsigned char *alignments, size_t capacity);

/*
 * セルの内容の \| を | にして out に追記する（`|` の直前の `\` 1 個だけを除く。`\\|` は `\|` になる）。
 * out が NULL、または cell.len > 0 で cell.data が NULL なら AMARK_ERROR_INVALID_ARGUMENT。追記に失敗すれば
 * そのエラーを返し、out を呼び出し前の長さに戻す
 */
amark_error_t amark_syntax_table_unescape_cell(amark_slice_t cell, amark_buffer_t *out);

/* ---- 拡張オートリンクの走査（AutolinkScan、src/syntax/syntax_extended_autolink_scan.c） ----
 * gfm の拡張オートリンクの規則が共有する。空白は GFM 仕様の whitespace character（スペース、タブ、LF、VT、FF、
 * CR）、英数字は ASCII の英数字。どの関数も読んだ範囲の長さに比例する時間で動き（括弧を数え直さない）、確保しない。
 *
 * URL の走査の規則:
 * - 接頭辞は `www.`（小文字だけ）、`http://`、`https://`、`ftp://`（スキームは大文字小文字を区別しない）
 * - ドメインは、`www.` ならその先頭から、スキームなら `://` の後から、区間の文字の 1 個以上の区間を `.` で区切って
 *   読んだ並び（`.` は直後が区間の文字のときだけ読むので、末尾の `.` と `..` の手前で終わり、残りはパスになる）。
 *   区間の文字は ASCII の英数字・`_`・`-` と、Unicode の空白（Zs など）でも句読点（P、S）でもない ASCII でない
 *   文字（1 文字ずつ UTF-8 を復号する。不正な並びは区間の文字ではない）。最初の区間が空でなく、`.` を 1 個以上
 *   含み、最後の 2 区間に `_` を含まないとき有効（valid domain）。`www.` の `.` も数えるので `www.a` は有効。
 *   ドメインの直後の `_` は最後の区間に入る（`www.a.b_` は無効）
 * - ただし、ドメインの `.`（`www.` の `.` を含む）が 10 個より多ければ最後の 2 区間の `_` を許す（cmark-gfm と
 *   同じ対策。`_` は始められる位置を作る文字でもあるので、常に禁じると `www._` の繰り返しで開始位置ごとにドメインを
 *   末尾まで読み直し、全開始位置を試す呼び出し側が入力長の 2 乗の時間になる）
 * - ドメインの後の、空白でも `<` でもない文字をリンクの候補に含める
 * - 候補の末尾を、変化がなくなるまで繰り返し除く: 末尾の `?!.,:*_~` を 1 個除く。末尾が `)` で候補全体の `)` が
 *   `(` より多ければ末尾の `)` を 1 個除く。末尾が `;` で直前が `&` と 1 個以上の ASCII の英数字なら `&` から除く
 *   （それ以外の `;` は除かない）。除去は接頭辞の後の最初の文字の直後までに留める（ドメインの末尾の `_` は、
 *   `_` を許した場合に除かれうる。それ以外のドメインの末尾の文字は除去の対象にならない）
 *
 * メールアドレスの走査の規則:
 * - `@` の左へ、英数字と `.-_+` を lower_bound まで読む（1 文字以上）
 * - `@` の右へ、URL のドメインと同じく区間を `.` で区切って読む（末尾の `.` はアドレスに含めない）。ただし区間の
 *   文字は ASCII の英数字・`-`・`_` だけで、`_` の位置は問わない。最初の区間が
 *   空でなく、`.` を 1 個以上含み、末尾が `-` でも `_` でもなく、並びの直後が `@` でなければ成立（`a@b.c@d.e` の
 *   最初の `@` は不成立で、次の `@` で `b.c@d.e` が成立する）
 */

/*
 * offset が拡張オートリンクを始められる位置か。内容の先頭（offset が 0）、空白の後、`*`、`_`、`~`、`(` の後なら
 * 真。offset が text.len より大きければ偽
 */
bool amark_syntax_autolink_can_start(amark_slice_t text, size_t offset);

/*
 * offset から `www.` または `http://`、`https://`、`ftp://` で始まる URL を走査する。成立すればリンクの終わりの
 * 位置（text の先頭からのバイト位置。offset より大きい）を返し、is_www（NULL でなければ）に接頭辞が `www.` か
 * どうかを書く。成立しなければ 0 を返し、is_www に偽を書く。始められる位置かどうかは見ない
 */
size_t amark_syntax_scan_extended_url(amark_slice_t text, size_t offset, bool *is_www);

/*
 * at（`@` の位置）を含むメールアドレスを走査する。左は lower_bound より前を読まない。成立すれば真を返し、start と
 * end（NULL でなければ）にアドレスの範囲（text の先頭からのバイト位置）を書く。成立しなければ偽を返し、start と
 * end を変えない
 */
bool amark_syntax_scan_extended_email(amark_slice_t text, size_t at, size_t lower_bound, size_t *start, size_t *end);

/* ---- tagfilter のタグの照合（src/syntax/syntax_tagfilter_scan.c） ---- */

/*
 * html[offset] が '<' のとき、そこから tagfilter の対象のタグが始まるか（GFM 仕様の 6.11 Disallowed Raw HTML）。
 * 照合: `<`、省略可能な `/`、9 つの名前（title、textarea、style、xmp、iframe、noembed、noframes、script、
 * plaintext）のいずれか（ASCII の範囲で大文字小文字を区別しない）、その直後が空白文字（GFM 仕様の whitespace
 * character: スペース、タブ、LF、VT、FF、CR）、`>`、`/>` のいずれか。名前（または名前の後の `/`）で内容が
 * 終わる場合は照合しない。offset が html.len 以上か '<' でなければ偽。読むのは offset から高々 13 バイトで、
 * 確保しない。利用者は gfm の HTML の出力（tagfilter のフック）
 */
bool amark_syntax_tagfilter_matches(amark_slice_t html, size_t offset);

#endif /* AMARK_SYNTAX_SYNTAX_INTERNAL_H */
