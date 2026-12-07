/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * インライン構文: インライン構文の vtable amark_inline_syntax_t、インライン構文のコールバックに渡す文脈
 * amark_inline_context_t の API、デリミタの情報と処理器 amark_delimiter_handler_t、ブラケット。
 *
 * インライン段階は、ブロック段階が登録したインライン対象を文書順に 1 つずつ、内容の終わりのブラケットと
 * デリミタの処理まで完了してから次の対象へ進む。内容を先頭から読み、トリガー文字のバイトでは優先順位の
 * 順にそのトリガーを持つ構文の parse を呼ぶ。どの構文も処理しなかったバイトとトリガーでないバイトは
 * テキストになる。全対象の解析の後に隣接するテキストはまとめられる。
 *
 * 構文の作者の義務（amark/parse_shared.h の共通の義務に加えて）:
 * - 文脈と、文脈から得たブラケットのハンドルは、それを渡されたコールバックの実行中だけ有効である。
 *   保存してコールバックの外で使ってはならない（ブラケットのハンドルはさらに、そのブラケットが
 *   スタックから除かれた時点で無効になる）
 * - amark_inline_context_append_node と amark_inline_context_close_bracket に渡したノードの所有は、
 *   成功・失敗にかかわらずエンジンに移る
 * - 記述子 amark_inline_syntax_t とその name・triggers・user_data の参照先、および
 *   amark_delimiter_handler_t は、構文を含む拡張より長く生きること（静的データを想定）
 * - デリミタの照合の線形性の契約: match は、ある分類（closer_class の値）の閉じ側と一致しなかった
 *   開き側が、同じ分類の後続の閉じ側とも一致しないように定めること（分類内で単調）。エンジンは一致しな
 *   かった閉じ側の分類ごとに探索の下限を記録し、以後同じ分類の閉じ側でその下限より下を探さないことで、
 *   デリミタの個数に対して線形の時間で処理する。契約に反する match では、一致するはずの組が見つからない
 *   ことがある。例: CommonMark の強調では closer_class = (can_open ? 3 : 0) + (original_len % 3)、
 *   match は rule of 3。長さの違う並びを積み、長さの等しい開きと閉じだけを組にする構文（記号 `~` の長さ 1 と 2
 *   の並びを積む場合など）では closer_class = original_len（AMARK_DELIMITER_CLASS_COUNT - 1 で頭打ち）、match は
 *   両方の original_len が等しく AMARK_DELIMITER_CLASS_COUNT - 1 より小さければその長さ、それ以外は 0。分類を
 *   1 つにすると、長さの違う閉じ側との不一致で下限が上がり、"~a~~b~" の外側の組が見つからなくなる。頭打ちの
 *   分類には長さの違う閉じ側が混ざるので、そこで長さの等しい組を作ると分類内で単調でなくなる（長さ 8 の開き側が
 *   長さ 7 の閉じ側と一致せず下限が上がると、後続の長さ 8 の閉じ側が見つからない）ため、頭打ちの分類では長さが
 *   等しくても 0 を返す。1 つの長さの並びだけを積む構文では、分類は 1 つ（常に 0）でよい
 */
#ifndef AMARK_INLINE_SYNTAX_H
#define AMARK_INLINE_SYNTAX_H

#include <amark/error.h>
#include <amark/export.h>
#include <amark/node.h>
#include <amark/parse_shared.h>
#include <amark/slice.h>

#include <stdbool.h>
#include <stddef.h>

/* インライン構文のコールバックに渡す文脈（opaque）。コールバックの実行中だけ有効 */
typedef struct amark_inline_context amark_inline_context_t;

/* ブラケットスタックの開き（opaque）。スタックから除かれるまで、かつコールバックの実行中だけ有効 */
typedef struct amark_inline_bracket amark_inline_bracket_t;

/* closer_class が返せる分類の数。これ以上の値は AMARK_DELIMITER_CLASS_COUNT - 1 に丸められる */
#define AMARK_DELIMITER_CLASS_COUNT 8

/* ブラケットのフラグに使えるビット数（下位 8 ビット） */
#define AMARK_BRACKET_FLAG_BITS 8

/* デリミタの情報。match と closer_class に渡される */
typedef struct amark_delimiter_info
{
    char character;
    size_t len;          /* 残りの個数 */
    size_t original_len; /* 積んだときの個数 */
    bool can_open;
    bool can_close;
} amark_delimiter_info_t;

AMARK_BEGIN_DECLS

/*
 * インライン構文の処理。現在の位置（トリガー文字）から自分の構文を読み、処理したら位置を進めて
 * *handled を true にする。handled が偽の場合と、handled が真でも位置が進んでいない場合は「処理
 * しなかった」と扱われ、その呼び出しの間に追加したノードとテキストは取り消され（取り除いた末尾の
 * スペースも戻る）、位置は呼び出し前に戻って次の構文が試される。AMARK_OK 以外を返すと解析はそのエラーで
 * 失敗する。進まない呼び出しでノードを追加すると、確定のために、呼び出し前の保留テキストの末尾の
 * スペースの長さに比例する手間がかかる。スペースをトリガーにする構文は、処理すると決めてからノードを
 * 追加すること（そうしないと、連続するスペースに対して二乗になりうる）。
 * ブラケットとの関係: 処理しなかったと扱われた呼び出しで積んだデリミタとブラケットの開きは取り消される。
 * amark_inline_context_remove_bracket と amark_inline_context_deactivate_brackets の効果は取り消されない
 * （例: 一致しない閉じで開きを取り除いてから処理しなかったと答えると、開きは除かれたまま閉じの文字が
 * テキストになる）。amark_inline_context_close_bracket は木を組み替えて取り消せないので、それを呼んだ
 * 呼び出しは、handled を真にして位置を進めなければならない。そうしなければ契約違反として解析は
 * AMARK_ERROR_INVALID_ARGUMENT で失敗する
 */
typedef amark_error_t (*amark_inline_parse_fn_t)(amark_inline_context_t *ctx, void *user_data, bool *handled);

/* インライン構文の vtable */
typedef struct amark_inline_syntax
{
    amark_slice_t name;            /* 部品名。方言内で構文・処理器・後処理をまたいで一意 */
    int priority;                  /* 同じトリガー文字の構文の中で、小さいほど先 */
    const char *triggers;          /* NUL 終端。1 文字以上で、各バイトが 0x20〜0x7E と '\n' */
    amark_inline_parse_fn_t parse; /* 必須 */
    void *user_data;
} amark_inline_syntax_t;

/*
 * デリミタ処理器。同じ処理器・同じ文字のデリミタだけを照合する。
 * - match: 開き側 opener と閉じ側 closer が使える個数（0 なら一致しない）。上の線形性の契約に従うこと
 * - closer_class: 閉じ側の分類（0〜AMARK_DELIMITER_CLASS_COUNT - 1）
 * - create: used 個のデリミタで囲まれた範囲を子に持つ空のノードを作って *node に書く。エンジンは間の
 *   兄弟をその子へ移し、ノードの所有を引き取る。create の中で使える文脈関数は問い合わせ（get_content、
 *   get_offset、get_block、get_definitions など）だけで、出力の関数（append_text、append_node、
 *   trim_trailing_spaces、advance、push_delimiter、ブラケットの操作）の呼び出しは契約違反として解析を
 *   失敗させる。所有: create が AMARK_OK 以外を返した場合と、create の中で契約違反が記録された場合は、
 *   *node に書かれた親を持たないノードをエンジンが破棄する（自分で破棄したノードを *node に残さないこと。
 *   NULL にしておく）。返したノードが親を持つ、または解析中の文書なら、所有を引き取らず（破棄せず）に
 *   AMARK_ERROR_INVALID_ARGUMENT で解析を失敗させる。*node が NULL のまま AMARK_OK を返しても
 *   AMARK_ERROR_INVALID_ARGUMENT
 * すべての関数は必須。user_data は各関数に渡される
 */
typedef struct amark_delimiter_handler
{
    size_t (*match)(const amark_delimiter_info_t *opener, const amark_delimiter_info_t *closer, void *user_data);
    unsigned (*closer_class)(const amark_delimiter_info_t *closer, void *user_data);
    amark_error_t (*create)(amark_inline_context_t *ctx, size_t used, void *user_data, amark_node_t **node);
    void *user_data;
} amark_delimiter_handler_t;

/* 文脈の問い合わせ */

/* 解析中のインライン対象の内容全体（妥当な UTF-8、NUL を含まない）。直前・直後の文字は構文自身が復号する */
AMARK_API amark_slice_t amark_inline_context_get_content(const amark_inline_context_t *ctx);

/* 内容中の現在の位置 */
AMARK_API size_t amark_inline_context_get_offset(const amark_inline_context_t *ctx);

/* bytes バイト進める。内容の終わりで止まる */
AMARK_API void amark_inline_context_advance(amark_inline_context_t *ctx, size_t bytes);

/*
 * 解析中のインライン対象のノード。1 つの対象の解析の間（その対象に対するすべての parse とデリミタの
 * create の呼び出し）は常に同じノードを返し、対象が変われば別のノードを返す
 */
AMARK_API amark_node_t *amark_inline_context_get_block(const amark_inline_context_t *ctx);

/* 出力 */

/*
 * text を保留テキストに追記する（text は複製される）。保留テキストは、ノードの追加・デリミタとブラケットの
 * 登録の直前と内容の終わりにだけ 1 つの text ノードとして確定する。取り消された呼び出しの中で確定した
 * 呼び出し前のテキスト（末尾のスペースを除く）は、確定したまま残る。text はそれ自体で妥当な UTF-8 で
 * NUL を含まないこと（多バイト文字を分けて追記しない）。そうでなければ追記せず
 * AMARK_ERROR_INVALID_ARGUMENT を返し、解析を失敗させる
 */
AMARK_API amark_error_t amark_inline_context_append_text(amark_inline_context_t *ctx, amark_slice_t text);

/*
 * 保留テキストを確定してから node を現在の追加先の末尾に追加する。所有は成否にかかわらずエンジンに移る。
 * 受け入れられなければ AMARK_ERROR_INVALID_CHILD。node が NULL なら AMARK_ERROR_INVALID_ARGUMENT。
 * 例外として、node が既に親を持つ（木の一部である）、または解析中の文書である場合は、所有を引き取らず
 * （破棄せず）に AMARK_ERROR_INVALID_ARGUMENT を返す。これらのエラーは解析を失敗させる
 */
AMARK_API amark_error_t amark_inline_context_append_node(amark_inline_context_t *ctx, amark_node_t *node);

/* 保留テキストの末尾の ' ' を取り除き、取り除いた数を返す（保留テキストが空なら 0） */
AMARK_API size_t amark_inline_context_trim_trailing_spaces(amark_inline_context_t *ctx);

/* 共有状態 */

/* この解析の定義テーブル（amark/parse_shared.h） */
AMARK_API amark_definition_table_t *amark_inline_context_get_definitions(amark_inline_context_t *ctx);

/* 呼び出された構文を含む拡張の、この解析の状態（拡張の state_create が作ったもの。なければ NULL） */
AMARK_API void *amark_inline_context_get_state(amark_inline_context_t *ctx);

/* 呼び出された構文を含む拡張 */
AMARK_API const amark_extension_t *amark_inline_context_get_extension(const amark_inline_context_t *ctx);

/* デリミタ */

/*
 * 現在の位置から len バイトの同じ ASCII 文字（1 バイト 0x00〜0x7F）の並びをデリミタとして積む。len が
 * 0 または残りを超える、並びでない、非 ASCII のバイト（多バイト文字の一部で、並びを text ノードにすると
 * 妥当な UTF-8 でなくなる）、handler またはその関数が欠けている場合は
 * AMARK_ERROR_INVALID_ARGUMENT。保留テキストを確定し、並びを 1 つの text ノードとして追加し、位置を len
 * 進める。can_open も can_close も偽なら積まずにテキストだけを置く。
 * 内容の終わり（およびブラケットの閉じ）で、積んだデリミタを handler の match で照合して処理し、
 * 残った文字はテキストのまま残す
 */
AMARK_API amark_error_t amark_inline_context_push_delimiter(amark_inline_context_t *ctx,
                                                            const amark_delimiter_handler_t *handler, size_t len,
                                                            bool can_open, bool can_close);

/* ブラケット */

/*
 * 現在の位置から len バイト（"[" や "![" など）をブラケットの開きとして積む。len が 0 または残りを
 * 超える、flags が下位 AMARK_BRACKET_FLAG_BITS ビットを超える、len バイトがそれ自体で妥当な UTF-8 でない
 * （多バイト文字を分ける）場合は AMARK_ERROR_INVALID_ARGUMENT で、解析を失敗させる。
 * 保留テキストを確定し、len バイトを text ノードとして置き、位置を進める。スタックの深さが解析
 * オプションの上限未満なら積んで *pushed = true、上限なら積まずに *pushed = false（テキストとして残る）。
 * pushed は NULL でもよい
 */
AMARK_API amark_error_t amark_inline_context_push_bracket(amark_inline_context_t *ctx, size_t len, unsigned flags,
                                                          bool *pushed);

/* 最も上の開き。なければ NULL */
AMARK_API amark_inline_bracket_t *amark_inline_context_get_top_bracket(amark_inline_context_t *ctx);

/* 開きを積んだときのフラグ */
AMARK_API unsigned amark_inline_bracket_get_flags(const amark_inline_bracket_t *bracket);

/*
 * 開きが有効なら true。積んだ後に、開きのフラグのいずれかのビットで amark_inline_context_deactivate_brackets
 * が呼ばれていれば無効（false）
 */
AMARK_API bool amark_inline_bracket_is_active(const amark_inline_bracket_t *bracket);

/* 開きの直後の内容中の位置（参照リンクのラベルの取り出し用） */
AMARK_API size_t amark_inline_bracket_get_content_offset(const amark_inline_bracket_t *bracket);

/*
 * 開き bracket を閉じ、その後ろの兄弟を node の子へ移して、node を開きの位置に置く（開きの text ノードは
 * 破棄される）。node の所有は成否にかかわらずエンジンに移る。bracket がスタックにない、node が NULL の場合は
 * AMARK_ERROR_INVALID_ARGUMENT、node が子を受け入れなければ AMARK_ERROR_INVALID_CHILD。例外として、node が
 * 既に親を持つ、または解析中の文書である場合は、所有を引き取らず（破棄せず）に AMARK_ERROR_INVALID_ARGUMENT を
 * 返す。これらのエラーは解析を失敗させる。開きより上のデリミタを node の子の範囲で処理し（処理器のエラーも
 * 返す）、開きとそれより上のブラケットをスタックから除く。閉じの文字（"]" や "](url)"）は構文が
 * amark_inline_context_advance で読み飛ばしておく。閉じは取り消せないので、これを呼んだ parse は処理したと
 * 答えて位置を進めること（amark_inline_parse_fn_t を参照）
 */
AMARK_API amark_error_t amark_inline_context_close_bracket(amark_inline_context_t *ctx, amark_inline_bracket_t *bracket,
                                                           amark_node_t *node);

/*
 * 開き bracket とそれより上のブラケットをスタックから除く。開きの text ノードはテキストとして残る。
 * bracket がスタックにない場合は契約違反として解析を失敗させる（AMARK_ERROR_INVALID_ARGUMENT）
 */
AMARK_API void amark_inline_context_remove_bracket(amark_inline_context_t *ctx, amark_inline_bracket_t *bracket);

/*
 * 現在スタックにある開きのうち、flags のいずれかのビットを持つものを無効にする（スタックの深さによらない
 * 時間）。後から積む開きは無効にならない。flags が下位 AMARK_BRACKET_FLAG_BITS ビットを超える場合は
 * 契約違反として解析を失敗させる（AMARK_ERROR_INVALID_ARGUMENT）
 */
AMARK_API void amark_inline_context_deactivate_brackets(amark_inline_context_t *ctx, unsigned flags);

AMARK_END_DECLS

#endif /* AMARK_INLINE_SYNTAX_H */
