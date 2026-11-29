/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * テスト用の構文を集めた拡張を作るテスト補助。エンジンの振る舞い（ブロック構文の開始・継続・クローズ、
 * 段落の引き取りと内容の処理器、インライン構文、区切り文字とブラケット、解析状態と後処理）を、
 * CommonMark の規則を簡略化したテスト用の構文で確かめるために使う。構文はライブラリに入れず、
 * 公開 API（amark/extension.h、amark/block_syntax.h、amark/inline_syntax.h、amark/dialect.h）だけで作る。
 *
 * ブロック構文（test_syntax_block で得る。字下げ 3 桁以下で記号を読む）:
 * - TEST_BLOCK_QUOTE（">"）: 引用相当のコンテナ（block_quote）。記号の後の空白 1 桁を advance_columns(1) で
 *   読む（タブは部分的に消費される）。record_blank で空行を記録しない
 * - TEST_BLOCK_ITEM（"-"）と TEST_BLOCK_LIST（start なし）: 項目とリスト相当。項目の開始判定は、追加先が
 *   リストでなければリスト（別の拡張 "test_syntax_list" の構文）を開いてから項目を開く（1 回の開始で 2 つ）。
 *   項目は記号と空白 1 桁の幅を状態に持ち、その幅以上の字下げか空行で継続する。リストは常に継続し、
 *   finalize で ends_with_blank により tight / loose を設定する（CommonMark と同じく、最後でない項目か、
 *   項目の最後でない子か、最後でない項目の最後の子が空行で終われば loose。リストと項目は最後の子を
 *   たどって調べる）
 * - TEST_BLOCK_FENCE（"```"）: フェンス相当の RAW 葉（code_block、LINE_DONE）。開きの後の文字列を info に
 *   し、同じ長さ以上の閉じで CONTINUE_CLOSE。中の行は開きの字下げまでを読み飛ばす。状態を持つ。
 *   record_blank で空行を記録しない
 * - TEST_BLOCK_INDENTED（start_chars なし）: 字下げ 4 桁以上の空行でない行で、段落を中断する位置でも
 *   遅延継続の可能性がある位置でもないときに始まる RAW 葉（code_block、LEAF）。finalize で末尾の空行を除く
 * - TEST_BLOCK_HEADING（"#"）: 見出し相当の INLINE 葉（heading、LINE_DONE と add_content）。継続しない。
 *   finalize で "heading(<内容>) " を記録する
 * - TEST_BLOCK_HTML（"<"）: HTML ブロック相当の RAW 葉（html_block、LEAF）。"-->" を含む行で
 *   close_after_line（開始の行を含む）
 * - TEST_BLOCK_ASIDE（"+"）: 引用と同じ形のコンテナ（拡張種別 aside）。can_contain を上書きして heading を
 *   受け入れない（node-tree の規則では受け入れる）
 * - TEST_BLOCK_TRACE（"%"）: 呼び出しを記録するコンテナ（拡張種別 box）。開くたびに 1 から番号を振った
 *   状態を持ち、"open<n> "、"cont<n> "、"fin<n>(<内容>) "、"drop<n> " を記録する
 * - TEST_BLOCK_RULE（"*"）: 区切り線相当の内容を持たない葉（thematic_break、NONE）。"*" が 3 つ以上続けば
 *   それを読んで LEAF を返す（行の残りはエンジンが内容の扱いに従って扱う）。test_syntax_add_block_extensions の
 *   拡張には含まない
 * - TEST_BLOCK_RECORD_A〜D（start_chars なし）: 何も開かない記録用の構文。呼ばれると
 *   "<名前>@<offset>,<column>,<indent>[,blank] " を記録して NONE を返す。A は記録の後で 2 桁読み進める
 *   （位置の復元の確認用）。優先順位は A と C が 0、B と D が -1
 * - TEST_BLOCK_PROBE（start_chars なし、優先順位 -10）: 何も開かない段落の観測用の構文。呼ばれると
 *   amark_block_context_get_paragraph を 2 回呼び（2 回目は処理器のキャッシュの確認用）、
 *   "probe(i<interrupts_paragraph>l<maybe_lazy>n<行数>[:<行>|<行>...]) " を記録して NONE を返す
 *
 * 段落の構文（test_syntax_add_paragraph_extension が作る拡張 "test_paragraph" に属する）:
 * - setext（"="）: 見出し相当。字下げ 3 桁以下の "=" だけの行（末尾の空白可）が段落を中断し、処理器の後の
 *   段落が 1 行以上なら、段落を全部引き取って（open_from_paragraph の first_line = 0）INLINE の見出し
 *   （heading level=1、LINE_DONE）を開く。finalize で "heading(<内容>) " を記録する
 * - table（"|"）: テーブル相当。"|"、"-"、":"、空白だけからなり "-" を含む区切り行が段落を中断し、処理器の
 *   後の段落の最後の行が "|" を含めば、末尾 1 行を引き取って（first_line = 行数 - 1）RAW の拡張種別 table
 *   のブロックを開く（LINE_DONE。区切り行は内容にしない）。空行でなく "|" を含む行で継続する。finalize で
 *   各行を "|" で区切り（先頭と末尾の空のセルを除く）、前後の空白を除いたセルごとに拡張種別 cell の子を
 *   作って add_inline_target で登録し、"table(<行数>) " を記録する
 * - note_lazy（"~"）と note_strict（"^"）: 拡張種別 note の INLINE 葉（LEAF）。記号と空白 1 桁の後の残りを
 *   内容にし、同じ記号の行で継続する。note_lazy は AMARK_BLOCK_FLAG_LAZY を持ち、note_strict は持たない。
 *   finalize で、内容が "!set" なら set_inline_content で "replaced" に差し替え、"!self" なら自分自身を
 *   add_inline_target に渡し（子孫でないので失敗）、"note(<内容>) " を記録する
 * - take_bad（"@"）: 引き取りの契約違反をする構文。段落を中断する位置の "@q" で get_paragraph を呼ばずに、
 *   "@r" で行数と同じ first_line で、"@b" で子のブロックを持つ構文（引用）で open_from_paragraph を呼び、
 *   失敗を無視して NONE を返す
 * - 段落の内容の処理器 ref（優先順位 0）: 先頭の行が "[<鍵>]: <値>" なら名前空間 "test_ref" に鍵と値
 *   （複製）を登録して 1 行消費し、"def(<鍵>) " を記録する。既に登録されていれば複製を捨て、
 *   "dup(<鍵>=<既存の値>) " を記録して 1 行消費する。呼ばれるたびに先に "ref(<内容の行数>) " を記録する
 * - 段落の内容の処理器 skip（優先順位 1）: 先頭の行が "::" なら 1 行消費する。呼ばれるたびに
 *   "skip(<内容の行数>) " を記録する
 *   （ref と skip は、記録が容量に達した後は内容の行数を数えない。手間を内容の長さに線形に保つため）
 *
 * TEST_BLOCK_ASIDE と TEST_BLOCK_TRACE のノード種別は test_syntax_add_block_extensions が作る拡張
 * "test_syntax" に属する。これらの構文は、その拡張を含む方言でだけ使える。
 *
 * インライン構文（test_syntax_inline で得て、test_syntax_add_inline_extension で拡張にする）:
 * - TEST_INLINE_CODE（"`"、code_span）: コードスパン相当。n 個の "`" の並びから、ちょうど n 個の並びまでの
 *   間を code にする。閉じがなければ並び全体を append_text でテキストにして読み飛ばす
 *   （閉じを毎回探すので、"`" の大量の入力では二乗の手間になる。計算量の確認には使わない）
 * - TEST_INLINE_BREAK（"\n"、break）: 改行相当。trim_trailing_spaces で直前のスペースを取り除き、2 個以上なら
 *   line_break、そうでなければ soft_break を追加する。"br(<取り除いた数>) " を記録する
 * - TEST_INLINE_DOLLAR_A（"$"、dollar_a、優先順位 0）と TEST_INLINE_DOLLAR_B（"$"、dollar_b、優先順位 1）:
 *   同じトリガーを持つ 2 つの構文。a は "$a" を append_text の "A" にし、b は "$" と次の 1 バイトを
 *   append_node の text ノード "B" にする（"$" が内容の最後なら処理しない）。呼ばれるたびに
 *   "da@<位置> " / "db@<位置> " を記録する
 * - TEST_INLINE_STALL（"%"、stall）: 進まない構文。trim_trailing_spaces の後でテキスト "X"、code "Y"、
 *   テキスト "Z" を追加し、位置を進めずに handled = true と答える。"st(<取り除いた数>) " を記録する
 * - TEST_INLINE_PROBE（"?"、probe）: 観測用。"?<対象の番号>:<対象の種別名>@<位置>/<内容> t<文書の text
 *   ノードの数> " を記録して処理しない。対象の番号は get_block のノードに、記録の後で初めて見た順に
 *   1 から振る（test_syntax_log_reset で振り直す）
 * - TEST_INLINE_REST（"^"、rest）: 大きすぎる advance で内容の終わりまで進め、"rest@<前>-><後> " を記録する
 * - TEST_INLINE_REF（"&"、ref_use）: "&<鍵>;" の鍵（64 バイト以下）を名前空間 "test_ref"（段落の内容の処理器 ref が
 *   登録する）で探し、あれば値を append_text でテキストにする
 * - TEST_INLINE_BAD_NODE（"@"、bad_node）: 契約違反。解析中の対象自身（親を持つ）を append_node に渡し、
 *   失敗を無視して 1 バイト進めて処理したと答える
 * - TEST_INLINE_SPACE_TRIM（" "、space_trim）: trim_trailing_spaces を呼んで処理しない（handled は偽）
 * - TEST_INLINE_DECLINE（"+"、decline）: trim_trailing_spaces の後でテキスト "Q"、code "C"、テキスト "R  " を
 *   追加し、もう一度 trim_trailing_spaces を呼んで handled を偽のまま返す。"dc(<1 回目に取り除いた数>) " を記録する
 * - TEST_INLINE_BAD_TEXT（"<"、bad_text）: "a\0b"（NUL を含む）、"\xFF"（不正な UTF-8）、"ok" を append_text に
 *   渡し、結果を "bt(<x / o / ? の 3 文字>) "（x は AMARK_ERROR_INVALID_ARGUMENT、o は AMARK_OK）と記録し、
 *   失敗を無視して 1 バイト進めて処理したと答える
 * - TEST_INLINE_EMPHASIS（"*" と "_"、emphasis）: 強調相当。同じ文字の並び全体を、簡略化した flanking（直後に
 *   空白でない文字があれば開ける、直前に空白でない文字があれば閉じられる）で 1 つの処理器のデリミタとして
 *   積む。照合は rule of 3（どちらかが両用で、積んだときの長さの和が 3 の倍数かつ両方が 3 の倍数でなければ
 *   0、それ以外は両方 2 個以上残れば 2、そうでなければ 1）、分類は (開けるなら 3) + (積んだときの長さ % 3)。
 *   1 個で emphasis、2 個で strong を作る
 * - TEST_INLINE_STRIKE（"~"、strike）: 取り消し線相当。1〜2 個の "~" の並びを同じ flanking で積む（3 個以上の
 *   並びは全体をテキストにする）。分類は積んだときの長さ（AMARK_DELIMITER_CLASS_COUNT - 1 で頭打ち）、長さが
 *   等しく 1 か 2 ならその長さで一致し、拡張種別 strikethrough を作る
 * - TEST_INLINE_WAVE（"~"、wave、優先順位 -1）: 3 個以上の "~" の並びを、取り消し線相当と別の処理器（分類 0、
 *   短い方の長さで一致）で積む（2 個以下は処理しない）。create で "wv(<解析中のブロックの種別名>,<used>) " を
 *   記録し、拡張種別 wave を作る
 * - TEST_INLINE_DELIM_DECLINE（"="、delim_decline）: "=" の並びを開けて閉じられる取り消し線相当のデリミタとして
 *   積み、"dd(o) "（失敗なら "dd(x) "）を記録して処理しなかったと答える（取り消しの確認用）
 * - TEST_INLINE_BAD_DELIM（"#"、bad_delim）: 契約違反。処理器が NULL、match が欠けた処理器、長さ 0、残りを
 *   超える長さ、同じ文字の並びでない長さ 2 で push_delimiter を呼び、1 バイト進めて、次のバイトが非 ASCII なら
 *   その 1 バイトで push_delimiter を呼び（そうでなければ "-"）、"bd(<6 文字>) "（x は
 *   AMARK_ERROR_INVALID_ARGUMENT、o は AMARK_OK）と記録し、失敗を無視して処理したと答える
 * - TEST_INLINE_BAD_CREATE（"'"、bad_create）: "'" を常に一致する処理器のデリミタとして積む。その create は
 *   append_text、append_node、push_delimiter、trim_trailing_spaces を呼んで "bc(<4 文字>,<解析中のブロックの
 *   種別名>) " と記録し（trim は 0 なら o）、失敗を無視して emphasis を作る
 * - TEST_INLINE_BAD_NODE_CREATE（'"'、bad_node_create）: '"' の並びを、長さ 1・2・3 以上で別々の常に一致する
 *   処理器のデリミタとして積む。create は "bn(<番号>) " を記録し、長さ 1 では解析中のブロック（親を持つ）を、
 *   長さ 2 では解析中の文書を AMARK_OK で返し、長さ 3 以上では新しい emphasis を *node に書いて
 *   AMARK_ERROR_INVALID_STATE を返す
 * - TEST_INLINE_LINK_OPEN（"["、link_open）: リンク相当の開き。"[" を TEST_BRACKET_LINK のフラグで push_bracket する
 * - TEST_INLINE_IMAGE_OPEN（"!"、image_open）: 画像相当の開き。"![" を TEST_BRACKET_IMAGE のフラグで push_bracket
 *   する（次が "[" でなければ処理しない）
 * - TEST_INLINE_LINK_CLOSE（"]"、link_close）: リンクと画像の閉じ。最も上の開きがなければ処理しない。無効なら
 *   remove_bracket で取り除いて "]" をテキストにする。有効なら、後ろの "(<URL>)"（URL は空白と ")" を
 *   含まない 64 バイト以下）か、開きの直後の位置（get_content_offset）から "]" までのラベルを名前空間
 *   "test_ref" の定義テーブルで探した値（"lb(<ラベル>) " を記録する。64 バイトを超えるラベルは探さない）を
 *   URL にして、開きのフラグが TEST_BRACKET_IMAGE なら image、そうでなければ link で close_bracket し、
 *   link の後で TEST_BRACKET_LINK の開きを無効にする。どちらもなければ remove_bracket で取り除いて処理
 *   しなかったと答える（"]" はテキスト）
 * - TEST_INLINE_PUSH_DECLINE（"{"、push_decline）: "{" を push_bracket してから処理しなかったと答える
 *   （取り消しの確認用）。"pd(<o / x>,<pushed の 1 / 0>) " を記録する
 * - TEST_INLINE_CLOSE_DECLINE（"}"、close_decline）: 契約違反。最も上の開きを emphasis で close_bracket してから
 *   位置を進めずに処理しなかったと答える。"cd(<o / x>) " を記録する（開きがなければ処理しない）
 * - TEST_INLINE_BAD_BRACKET（"|"、bad_bracket）: 契約違反。"|r" は NULL の開きで remove_bracket、"|d" は範囲外の
 *   フラグで deactivate_brackets を呼んで 2 バイト進める（"br " / "bz " を記録）。それ以外は、長さ 0、残りを
 *   超える長さ、範囲外のフラグで push_bracket、NULL の開きと新しい emphasis で close_bracket、親を持つノード
 *   （解析中のブロック）で close_bracket を呼び、1 バイト進めて、次のバイトが非 ASCII ならその 1 バイトで
 *   push_bracket を呼び（そうでなければ "-"）、"bb(<6 文字>) " と記録する。いずれも失敗を無視して処理したと答える
 * strikethrough と wave の種別は test_syntax_add_delimiter_extension が作る拡張に属し、取り消し線相当と波線相当は
 * その拡張を含む方言でだけノードを作れる。各インライン構文の parse の呼び出し回数を
 * test_syntax_inline_call_count で、テスト用のデリミタ処理器の match の呼び出し回数を
 * test_syntax_delimiter_match_count で数える
 *
 * 契約違反をする構文（test_syntax_violation で得る。"!" で始まる行で呼ばれ、引用相当のコンテナとして
 * 振る舞う。同じ拡張に、開始判定を持たない区切り線相当の葉 test_syntax_violation_leaf を入れて使う）。
 *
 * スレッドセーフでない（記録と状態の数を大域の変数に持つ）。
 */
#ifndef TEST_SYNTAX_H
#define TEST_SYNTAX_H

#include <amark/block_syntax.h>
#include <amark/dialect.h>
#include <amark/error.h>
#include <amark/export.h>
#include <amark/extension.h>
#include <amark/inline_syntax.h>
#include <amark/slice.h>

#include <stddef.h>

AMARK_BEGIN_DECLS

/* テスト用の構文を集めた拡張の名前（"test_syntax"、拡張名の形式 [a-z][a-z0-9_]* を満たす） */
amark_slice_t test_syntax_extension_name(void);

/* ---- 記録と状態の数 ---- */

/* 構文が書く記録を空にする */
void test_syntax_log_reset(void);

/* 構文が書いた記録（NUL 終端）。容量を超えた分は捨てられる */
const char *test_syntax_log_get(void);

/*
 * ブロックの状態の生成と後片付けの数を 0 にする（TEST_BLOCK_TRACE の番号も 1 から振り直し、処理器 ref の
 * 定義の値の後片付けの数と、解析状態の生成と後片付けの数と番号も 0 にし、状態の生成と後処理の失敗の指定を
 * 解除する）
 */
void test_syntax_state_reset(void);

/* テスト用の構文が作ったブロックの状態の数 */
size_t test_syntax_state_created(void);

/* destroy_state で後片付けされたブロックの状態の数 */
size_t test_syntax_state_destroyed(void);

/* ---- ブロック構文 ---- */

typedef enum test_block_syntax_id
{
    TEST_BLOCK_QUOTE,
    TEST_BLOCK_ITEM,
    TEST_BLOCK_LIST,
    TEST_BLOCK_FENCE,
    TEST_BLOCK_INDENTED,
    TEST_BLOCK_HEADING,
    TEST_BLOCK_HTML,
    TEST_BLOCK_ASIDE,
    TEST_BLOCK_TRACE,
    TEST_BLOCK_RULE,
    TEST_BLOCK_RECORD_A,
    TEST_BLOCK_RECORD_B,
    TEST_BLOCK_RECORD_C,
    TEST_BLOCK_RECORD_D,
    TEST_BLOCK_PROBE,
    TEST_BLOCK_SYNTAX_COUNT
} test_block_syntax_id_t;

/* id のブロック構文の記述子（静的データ）。範囲外なら NULL */
const amark_block_syntax_t *test_syntax_block(test_block_syntax_id_t id);

/*
 * 名前 name（NUL 終端）で、ブロック構文 syntaxes[0, count) だけを持つ拡張を作り、dialect に追加する。
 * 失敗時は作った拡張を破棄してエラーを返す
 */
amark_error_t test_syntax_add_extension(amark_dialect_t *dialect, const char *name,
                                        const amark_block_syntax_t *const *syntaxes, size_t count);

/*
 * 拡張 "test_syntax"（引用、項目、フェンス、字下げ、見出し、HTML、aside、trace の構文と、種別 aside・box）と
 * 拡張 "test_syntax_list"（リストの構文）をこの順に dialect に追加する。記録用の構文は含まない
 */
amark_error_t test_syntax_add_block_extensions(amark_dialect_t *dialect);

/*
 * 拡張 "test_paragraph"（setext、table、note_lazy、note_strict、take_bad の構文と処理器 ref・skip、種別
 * table・cell・note）を dialect に追加する
 */
amark_error_t test_syntax_add_paragraph_extension(amark_dialect_t *dialect);

/* 処理器 ref が登録した定義の値のうち、後片付けされた数 */
size_t test_syntax_definitions_destroyed(void);

/* ---- インライン構文 ---- */

typedef enum test_inline_syntax_id
{
    TEST_INLINE_CODE,
    TEST_INLINE_BREAK,
    TEST_INLINE_DOLLAR_A,
    TEST_INLINE_DOLLAR_B,
    TEST_INLINE_STALL,
    TEST_INLINE_PROBE,
    TEST_INLINE_REST,
    TEST_INLINE_REF,
    TEST_INLINE_BAD_NODE,
    TEST_INLINE_SPACE_TRIM,
    TEST_INLINE_DECLINE,
    TEST_INLINE_BAD_TEXT,
    TEST_INLINE_EMPHASIS,
    TEST_INLINE_STRIKE,
    TEST_INLINE_WAVE,
    TEST_INLINE_DELIM_DECLINE,
    TEST_INLINE_BAD_DELIM,
    TEST_INLINE_BAD_CREATE,
    TEST_INLINE_BAD_NODE_CREATE,
    TEST_INLINE_LINK_OPEN,
    TEST_INLINE_IMAGE_OPEN,
    TEST_INLINE_LINK_CLOSE,
    TEST_INLINE_PUSH_DECLINE,
    TEST_INLINE_CLOSE_DECLINE,
    TEST_INLINE_BAD_BRACKET,
    TEST_INLINE_SYNTAX_COUNT
} test_inline_syntax_id_t;

/* テスト用のブラケットのフラグ（リンク相当の開きと画像相当の開き） */
#define TEST_BRACKET_LINK 1u
#define TEST_BRACKET_IMAGE 2u

/* 記録を空にしてからのインライン構文の parse の呼び出し回数（test_syntax_log_reset で 0 にする） */
size_t test_syntax_inline_call_count(void);

/* 記録を空にしてからのテスト用のデリミタ処理器の match の呼び出し回数（test_syntax_log_reset で 0 にする） */
size_t test_syntax_delimiter_match_count(void);

/*
 * 記録を空にしてからの、テスト用の構文のブロックのコールバック（開始判定・継続判定・クローズ時の処理・
 * can_contain・record_blank・destroy_state）、段落の内容の処理器、後処理、デリミタ処理器の class と create の
 * 呼び出し回数（test_syntax_log_reset で 0 にする。契約違反をする構文と拡張 "test_fail" は、他の構文と共有する
 * 関数の分だけを数える）。
 * test_syntax_inline_call_count、test_syntax_delimiter_match_count と合わせてコールバックの呼び出し回数を数える
 */
size_t test_syntax_callback_count(void);

/* id のインライン構文の記述子（静的データ）。範囲外なら NULL */
const amark_inline_syntax_t *test_syntax_inline(test_inline_syntax_id_t id);

/*
 * 名前 name（NUL 終端）で、インライン構文 syntaxes[0, count) だけを持つ拡張を作り、dialect に追加する。
 * 失敗時は作った拡張を破棄してエラーを返す
 */
amark_error_t test_syntax_add_inline_extension(amark_dialect_t *dialect, const char *name,
                                               const amark_inline_syntax_t *const *syntaxes, size_t count);

/*
 * 名前 name（NUL 終端）で、インライン構文 syntaxes[0, count) と種別 strikethrough・wave（インラインの子を持つ
 * インライン）を持つ拡張を作り、dialect に追加する。失敗時は作った拡張を破棄してエラーを返す
 */
amark_error_t test_syntax_add_delimiter_extension(amark_dialect_t *dialect, const char *name,
                                                  const amark_inline_syntax_t *const *syntaxes, size_t count);

/* ---- 解析状態と後処理 ---- */

/*
 * 解析状態を持つ拡張（test_syntax_add_state_extension で方言に追加する）。拡張 "state_<t>"（t は a・b・c）は
 * 次の部品を持つ（部品名は "<t>_" で始まる）。<状態> は呼ばれた文脈の get_extension の拡張名と get_state の
 * 状態を "<拡張名>:<状態>" と書いたもの（状態は "<t><番号>"、なければ "-"、拡張がなければ拡張名は "?"）:
 * - ブロック構文 <t>_box（a は ":"、b は ";"、c は ","）: 引用と同じ形のコンテナ。開始判定・継続判定・
 *   クローズ時の処理で "start(<状態>) "、"cont(<状態>) "、"fin(<状態>) " を記録する。開始判定は open の後に
 *   もう一度 "opened(<状態>) " を記録する（open の中で他のブロックが閉じられた後の文脈の確認用）
 * - 段落の内容の処理器 <t>_proc: 何も消費せず "proc(<状態>) " を記録する
 * - インライン構文 <t>_mark（a は "+"、b は "="、c は "/"）: 1 文字を開けて閉じられるデリミタとして積み、
 *   "parse(<状態>) " を記録する。処理器は常に 1 個で一致し、create で "create(<状態>) " を記録して emphasis を作る
 * - b だけ、インライン構文 b_open（"("）と b_close（")"）: "(" をブラケットとして積み、")" で最も上の開きを
 *   emphasis で閉じる（開きがなければ処理しない）。どちらも "parse(<状態>) " を記録し、閉じは閉じた後に
 *   "closed(<状態>) " も記録する。閉じは範囲のデリミタを処理するので、他の拡張のデリミタの create が
 *   b_close の parse の中から呼ばれる
 * - 後処理 <t>_post（優先順位 0）: "post(<状態>,t<文書の text ノードの数>,d<定義テーブルがあれば 1>) " を
 *   記録する。test_syntax_postprocess_fail で指定された拡張なら、記録の後に "!" を加えて
 *   AMARK_ERROR_INVALID_STATE を返す
 * a と b は解析ごとの状態を宣言する（c は宣言しない）。状態の生成は amark_malloc で確保し（失敗は
 * AMARK_ERROR_NO_MEMORY）、番号を 1 から振って "new(<t><番号>) " を、後片付けは "del(<t><番号>) " を記録する。
 * test_syntax_state_fail で指定された拡張の生成は "new(<t>!) " を記録して AMARK_ERROR_INVALID_STATE を返す
 */
typedef enum test_state_extension_id
{
    TEST_STATE_A,     /* "state_a" */
    TEST_STATE_B,     /* "state_b" */
    TEST_STATE_PLAIN, /* "state_c"（解析状態なし） */
    TEST_STATE_EXTENSION_COUNT
} test_state_extension_id_t;

/* id の解析状態を持つ拡張を作って dialect に追加する。失敗時は作った拡張を破棄してエラーを返す */
amark_error_t test_syntax_add_state_extension(amark_dialect_t *dialect, test_state_extension_id_t id);

/* 解析状態の生成を失敗させる拡張の文字（'a'、'b'。'\0' で失敗させない） */
void test_syntax_state_fail(char tag);

/* エラーを返す後処理の拡張の文字（'a'、'b'、'c'。'\0' でエラーを返さない） */
void test_syntax_postprocess_fail(char tag);

/* 解析状態の生成と後片付けの数（test_syntax_state_reset で 0 にし、番号も 1 から振り直す） */
size_t test_syntax_parse_states_created(void);
size_t test_syntax_parse_states_destroyed(void);

/* ---- 契約違反をする構文 ---- */

typedef enum test_violation
{
    TEST_VIOLATION_NONE_BUT_OPENED,        /* 開いたのに NONE を返す */
    TEST_VIOLATION_CONTAINER_BUT_LEAF,     /* 葉を開いて CONTAINER を返す */
    TEST_VIOLATION_LEAF_WITHOUT_OPEN,      /* 何も開かずに LEAF を返す */
    TEST_VIOLATION_LINE_DONE_WITHOUT_OPEN, /* 何も開かずに LINE_DONE を返す */
    TEST_VIOLATION_UNKNOWN_RESULT,         /* 未定義の結果を返す */
    TEST_VIOLATION_TOO_MANY,         /* 1 回の開始で上限 + 1 個開く（失敗を無視して CONTAINER） */
    TEST_VIOLATION_OPEN_AFTER_LEAF,  /* 葉を開いた後にコンテナを開く（失敗を無視して LEAF） */
    TEST_VIOLATION_FOREIGN_SYNTAX,   /* 方言にない構文で開く（失敗を無視し、葉を開いて LEAF） */
    TEST_VIOLATION_NULL_ARGUMENTS,   /* syntax・node が NULL の open（失敗を無視して NONE） */
    TEST_VIOLATION_NODE_WITH_PARENT, /* 親を持つノードで開く（失敗を無視して NONE） */
    TEST_VIOLATION_DOCUMENT_NODE,    /* 追加先の文書ノード自身で開く（失敗を無視して NONE） */
    TEST_VIOLATION_CONTENT_WITHOUT_OPEN, /* 何も開かずに add_content（失敗を無視して NONE） */
    TEST_VIOLATION_CONTENT_TO_CONTAINER, /* コンテナに add_content（失敗を無視して CONTAINER） */
    TEST_VIOLATION_INVALID_CHILD,        /* どのブロックも受け入れないノード（text）で開く */
    TEST_VIOLATION_OPEN_IN_CONTINUE,     /* コンテナとして開き、継続判定の中で open する */
    TEST_VIOLATION_COUNT
} test_violation_t;

/* 契約違反 kind をする構文（"violation"）。範囲外なら NULL */
const amark_block_syntax_t *test_syntax_violation(test_violation_t kind);

/* 契約違反をする構文が開く、開始判定を持たない葉（"violation_leaf"、thematic_break、内容 NONE） */
const amark_block_syntax_t *test_syntax_violation_leaf(void);

/* ---- 全構文の方言と入力 ---- */

/*
 * テスト用拡張の全構文（ブロック、段落の引き取りと内容の処理器、インライン、デリミタ、ブラケット、解析状態と
 * 後処理）を dialect に追加する。追加順は state_a、state_b、state_c、test_syntax、test_syntax_list、
 * test_paragraph、test_inline（コードスパン、改行、"$" の 2 つ、参照、強調、リンクと画像の開きと閉じ）、
 * test_delimiter（取り消し線、波線）。契約違反や観測用の構文は含まない。失敗時はエラーを返す
 */
amark_error_t test_syntax_add_all_extensions(amark_dialect_t *dialect);

/* 全構文を通る入力の数 */
#define TEST_SYNTAX_ALL_INPUT_COUNT 2u

/*
 * 全構文を通る index 番目の入力（BOM、CR LF・LF・単独の CR、多バイト文字、不正バイト、NUL を含む）。参照定義、
 * 引用と遅延継続、リストと loose、フェンスと字下げのコード、見出し、setext、テーブル、注記、HTML、aside、trace、
 * 強調、取り消し線、波線、コードスパン、改行、"$"、参照、リンクと画像、解析状態を持つ拡張の構文を通る。
 * 範囲外なら空のスライス
 */
amark_slice_t test_syntax_all_input(size_t index);

/* ---- 求めに応じてエラーを返す拡張 ---- */

/*
 * 拡張 "test_fail" は、test_syntax_fail_arm で指定したコールバックの種類の nth 回目（0 から数える）の呼び出しで
 * 指定したエラーを返す。指定がなければ（TEST_FAIL_NONE）すべて成功する。部品:
 * - ブロック構文 fail_box（"?"）: 引用と同じ形のコンテナ（block_quote、状態を持つ）。開始判定は開いた後に、
 *   継続判定は判定の後に、クローズ時の処理は呼ばれた時にエラーを返す
 * - 段落の内容の処理器 fail_proc: 何も消費しない
 * - インライン構文 fail_mark（"?"）: "?" の並びを開けて閉じられるデリミタとして積む。エラーを返す呼び出しでは、
 *   テキスト "f" と code ノードを追加してからエラーを返す。処理器は常に 1 個で一致し、create は emphasis を
 *   作る。エラーを返す create は、新しい emphasis を *node に書いてからエラーを返す（エンジンが破棄する）
 * - 後処理 fail_post
 * - 解析ごとの状態（amark_malloc で確保する。エラーを返す生成は確保しない）
 */
typedef enum test_fail_point
{
    TEST_FAIL_NONE,
    TEST_FAIL_STATE_CREATE,     /* 拡張の解析状態の生成 */
    TEST_FAIL_BLOCK_START,      /* fail_box の開始判定 */
    TEST_FAIL_BLOCK_CONTINUE,   /* fail_box の継続判定 */
    TEST_FAIL_BLOCK_FINALIZE,   /* fail_box のクローズ時の処理 */
    TEST_FAIL_PROCESSOR,        /* 段落の内容の処理器 fail_proc */
    TEST_FAIL_INLINE_PARSE,     /* インライン構文 fail_mark */
    TEST_FAIL_DELIMITER_CREATE, /* fail_mark のデリミタ処理器の create */
    TEST_FAIL_POSTPROCESS,      /* 後処理 fail_post */
    TEST_FAIL_POINT_COUNT
} test_fail_point_t;

/* 拡張 "test_fail" を作って dialect に追加する。失敗時は作った拡張を破棄してエラーを返す */
amark_error_t test_syntax_add_fail_extension(amark_dialect_t *dialect);

/*
 * point の種類のコールバックの nth 回目の呼び出しで err を返すように指定し、呼び出し回数を 0 にする
 * （TEST_FAIL_NONE で指定を解除する）
 */
void test_syntax_fail_arm(test_fail_point_t point, size_t nth, amark_error_t err);

/* 指定してからの point の種類のコールバックの呼び出し回数（エラーを返した呼び出しを含む） */
size_t test_syntax_fail_calls(void);

/* 拡張 "test_fail" の解析状態のうち、生成されて後片付けされていない数 */
size_t test_syntax_fail_states_live(void);

AMARK_END_DECLS

#endif /* TEST_SYNTAX_H */
