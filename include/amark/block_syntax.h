/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * ブロック構文: ブロック構文の vtable amark_block_syntax_t、内容の扱いと開始・継続の結果の列挙、
 * ブロック構文のコールバックに渡す文脈 amark_block_context_t の API、段落の内容の処理器
 * amark_paragraph_processor_t。
 *
 * 1 行の処理の順序: 継続判定（文書の直下から最も内側の開いているブロックへ continue_line）→
 * 開始判定（優先順位の順に start）→ 遅延継続 → 内容の追加。どの構文も始まらない空行でない行は、
 * エンジンが所有するフォールバック段落（標準の AMARK_NODE_PARAGRAPH）になる。
 *
 * 空行: 継続判定と開始判定で読み進めた後の現在位置から行末までがスペースとタブだけの行。
 *
 * 構文の作者の義務（amark/parse_shared.h の共通の義務に加えて）:
 * - 文脈は、それを渡されたコールバックの実行中だけ有効である。保存してコールバックの外で使っては
 *   ならない。各関数は下に書いた時点（開始・継続・クローズ・処理器）でだけ有効で、それ以外の時点の
 *   呼び出しは構文の契約違反として扱われる（AMARK_ERROR_INVALID_ARGUMENT を返す関数は解析を失敗させる）
 * - amark_block_context_open / amark_block_context_open_from_paragraph に渡したノードと状態の所有は、
 *   成功・失敗にかかわらずエンジンに移る（失敗時はエンジンが destroy_state を呼んでからノードを破棄する）
 * - 記述子 amark_block_syntax_t とその name・start_chars・user_data の参照先は、構文を含む拡張より
 *   長く生きること（静的データを想定。エンジンは複製せずポインタを保持する）
 * - 段落の内容の処理器は、渡された内容の長さに線形な時間で動くこと。エンジンは段落が中断されうる行の
 *   開始判定で処理器を適用するため（結果は段落の行が加わるまでキャッシュする）、線形でない処理器は
 *   解析全体を入力の長さに対して線形でなくする
 */
#ifndef AMARK_BLOCK_SYNTAX_H
#define AMARK_BLOCK_SYNTAX_H

#include <amark/error.h>
#include <amark/export.h>
#include <amark/node.h>
#include <amark/node_kind.h>
#include <amark/parse_shared.h>
#include <amark/slice.h>

#include <stdbool.h>
#include <stddef.h>

/* ブロック構文のコールバックに渡す文脈（opaque）。コールバックの実行中だけ有効 */
typedef struct amark_block_context amark_block_context_t;

/* ブロック構文の vtable（下で定義） */
typedef struct amark_block_syntax amark_block_syntax_t;

/* ブロックの内容の扱い */
typedef enum amark_block_content
{
    AMARK_BLOCK_CONTENT_NONE,   /* 内容を持たない（区切り線） */
    AMARK_BLOCK_CONTENT_BLOCKS, /* 子のブロックを持つ（引用、リスト、項目） */
    AMARK_BLOCK_CONTENT_RAW,    /* 行をそのまま蓄える（コードブロック、HTML ブロック） */
    AMARK_BLOCK_CONTENT_INLINE  /* インライン内容として蓄える（見出し、段落相当） */
} amark_block_content_t;

/* 開始判定の結果 */
typedef enum amark_block_start_result
{
    AMARK_BLOCK_START_NONE,      /* 開かなかった。位置は戻される */
    AMARK_BLOCK_START_CONTAINER, /* コンテナを開いた。同じ行で開始判定を続ける */
    AMARK_BLOCK_START_LEAF,      /* 葉を開いた。行の残りを内容の扱いに従って渡す */
    AMARK_BLOCK_START_LINE_DONE  /* 葉を開き、行全体を処理した。内容を渡さない */
} amark_block_start_result_t;

/* 継続判定の結果 */
typedef enum amark_block_continue_result
{
    AMARK_BLOCK_CONTINUE_NO,   /* この行で継続しない */
    AMARK_BLOCK_CONTINUE_YES,  /* 継続する。読み進めた位置から内側を調べる */
    AMARK_BLOCK_CONTINUE_CLOSE /* 行を消費し、このブロックを閉じる（フェンスの閉じ） */
} amark_block_continue_result_t;

/* INLINE のブロックが遅延継続行を受け付ける。フォールバック段落は常にこの性質を持つ */
#define AMARK_BLOCK_FLAG_LAZY 0x1u

/* 1 回の開始判定（start の 1 回の呼び出し）の中で開けるブロックの最大数 */
#define AMARK_BLOCK_OPEN_MAX_PER_START 4

AMARK_BEGIN_DECLS

/*
 * 開始判定。現在の位置（構文は字下げを自分で読み飛ばす）から自分のブロックが始まるなら
 * amark_block_context_open で開き、*result に結果を書いて AMARK_OK を返す。*result が
 * AMARK_BLOCK_START_NONE ならエンジンは判定前の位置に戻す。NONE なのに開いた、CONTAINER なのに最後に
 * 開いたのがコンテナでない、LEAF / LINE_DONE なのに何も開いていない場合は契約違反
 * （AMARK_ERROR_INVALID_ARGUMENT で解析が失敗する）。AMARK_OK 以外を返すと解析はそのエラーで失敗する
 */
typedef amark_error_t (*amark_block_start_fn_t)(amark_block_context_t *ctx, void *user_data,
                                                amark_block_start_result_t *result);

/*
 * 継続判定。開いているブロック node（状態 state）がこの行で続くかを *result に書く。
 * AMARK_BLOCK_CONTINUE_NO ならエンジンは判定前の位置に戻す
 */
typedef amark_error_t (*amark_block_continue_fn_t)(amark_block_context_t *ctx, amark_node_t *node, void *state,
                                                   void *user_data, amark_block_continue_result_t *result);

/*
 * クローズ時の処理。content は RAW なら蓄えた行（各行の末尾に '\n'）、INLINE なら蓄えた行を '\n' で
 * 連結した内容（末尾の改行なし）、BLOCKS と NONE なら空。content はこの呼び出しの間だけ有効
 */
typedef amark_error_t (*amark_block_finalize_fn_t)(amark_block_context_t *ctx, amark_node_t *node, void *state,
                                                   amark_slice_t content, void *user_data);

/* 開いているブロック node（状態 state）が種別 child のブロックを子として受け入れるなら true。決定的であること */
typedef bool (*amark_block_can_contain_fn_t)(const amark_node_t *node, void *state, const amark_node_kind_t *child,
                                             void *user_data);

/* 空行がこのブロック（最も内側の開いているブロック）で終わったとき「最後の行が空行」と記録するなら true */
typedef bool (*amark_block_record_blank_fn_t)(const amark_node_t *node, void *state, void *user_data);

/*
 * ブロックの状態の後片付け。open に渡した state について、ブロックを閉じた後（finalize の後）、または
 * 解析の失敗・リセット・パーサの破棄で閉じられずに捨てられる時に、1 回だけ呼ばれる
 */
typedef void (*amark_block_state_destroy_fn_t)(void *state, void *user_data);

/* ブロック構文の vtable。各関数には user_data が渡される */
struct amark_block_syntax
{
    amark_slice_t name; /* 部品名。方言内で構文・処理器・後処理をまたいで一意 */
    int priority;       /* 小さいほど先に試す */
    const char *start_chars; /* NUL 終端。最初の空白でない文字の候補（0x21〜0x7E）。NULL なら毎回呼ぶ */
    amark_block_content_t content;
    unsigned flags;                               /* AMARK_BLOCK_FLAG_* */
    amark_block_start_fn_t start;                 /* NULL: 他の構文から open されるだけ */
    amark_block_continue_fn_t continue_line;      /* NULL: 次の行で常に継続しない */
    amark_block_finalize_fn_t finalize;           /* NULL 可 */
    amark_block_can_contain_fn_t can_contain;     /* NULL: amark_node_kind_can_contain に従う */
    amark_block_record_blank_fn_t record_blank;   /* NULL: 空行なら記録する */
    amark_block_state_destroy_fn_t destroy_state; /* NULL 可 */
    void *user_data;
};

/*
 * 行の問い合わせと読み進め（開始・継続の中で有効）。
 * 桁はタブ以外の文字（コードポイント）ごとに 1 つ数え、タブは次の 4 の倍数の桁へ進める。桁単位の
 * 読み進めがタブの途中で止まると、タブを部分的に消費した状態になり、残りの桁は後の内容の先頭に
 * スペースとして補われる
 */

/* 正規化済みの行全体（行末を含まない） */
AMARK_API amark_slice_t amark_block_context_get_line(const amark_block_context_t *ctx);

/* 現在の位置のバイト位置 */
AMARK_API size_t amark_block_context_get_offset(const amark_block_context_t *ctx);

/* 現在の位置の桁（コードポイントごとに 1、タブは次の 4 の倍数へ。部分消費中のタブでは消費済みの桁を含む） */
AMARK_API size_t amark_block_context_get_column(const amark_block_context_t *ctx);

/* 現在の位置から最初の空白でない文字までの桁数（部分消費中のタブの残りを含む） */
AMARK_API size_t amark_block_context_get_indent(const amark_block_context_t *ctx);

/* 現在の位置から最初の空白でない文字のバイト位置（なければ行の長さ） */
AMARK_API size_t amark_block_context_get_first_nonspace(const amark_block_context_t *ctx);

/* 現在の位置のバイト（0〜255）。行末なら -1 */
AMARK_API int amark_block_context_peek(const amark_block_context_t *ctx);

/* 現在の位置から行末までがスペースとタブだけなら true */
AMARK_API bool amark_block_context_is_blank(const amark_block_context_t *ctx);

/*
 * bytes バイト進める（offset はちょうど bytes だけ進む）。部分消費中のタブも 1 バイトと数え、その残りの桁を
 * 消費する。行末を越えない
 */
AMARK_API void amark_block_context_advance(amark_block_context_t *ctx, size_t bytes);

/*
 * columns 桁進める。タブ以外は 1 文字（多バイト文字は全体）を 1 桁として進める。タブの幅が残りの桁より
 * 大きければタブを部分的に消費する。行末を越えない
 */
AMARK_API void amark_block_context_advance_columns(amark_block_context_t *ctx, size_t columns);

/* 最初の空白でない文字（なければ行末）まで進める */
AMARK_API void amark_block_context_skip_to_nonspace(amark_block_context_t *ctx);

/* 構造の問い合わせ（開始の中で有効） */

/* 開かれたブロックが追加される先（最後に継続したブロック、またはこの開始判定の中で直前に開いたコンテナ） */
AMARK_API amark_node_t *amark_block_context_get_container(const amark_block_context_t *ctx);

/*
 * get_container が開いているフォールバック段落（または AMARK_BLOCK_FLAG_LAZY を持つ INLINE の
 * ブロック）なら true。つまり新しいブロックがその段落を中断する
 */
AMARK_API bool amark_block_context_interrupts_paragraph(const amark_block_context_t *ctx);

/*
 * 前の行の終わりで最も内側だったブロックが遅延継続を受け付け、かつこの行ですべての開いているブロックが
 * 継続したわけではないなら true（遅延継続の可能性がある）
 */
AMARK_API bool amark_block_context_maybe_lazy(const amark_block_context_t *ctx);

/*
 * 中断される段落の行数を *line_count に書く。interrupts_paragraph が偽なら 0 で AMARK_OK。真なら
 * 段落の内容の処理器を適用した後の行数を返す（処理器のエラーはそのまま返す）。処理器が段落を消費し
 * 尽くした場合は 0 で、以降 interrupts_paragraph は偽になる
 */
AMARK_API amark_error_t amark_block_context_get_paragraph(amark_block_context_t *ctx, size_t *line_count);

/*
 * amark_block_context_get_paragraph が返した index 番目の行（先頭の空白を除いた行）。範囲外は
 * {NULL, 0}。返したスライスはこのコールバックの実行中だけ有効
 */
AMARK_API amark_slice_t amark_block_context_get_paragraph_line(const amark_block_context_t *ctx, size_t index);

/* ブロックを開く（開始の中で有効） */

/*
 * ノード node を構文 syntax のブロックとして開き、状態 state を結び付ける。node と state の所有は
 * 成否にかかわらずエンジンに移る。syntax は同じ拡張に属さなくてよいが、方言に含まれていること。
 * 開始判定の外での呼び出し、syntax または node が NULL、node が親を持つ、syntax が方言に含まれない、
 * この開始判定で既に AMARK_BLOCK_OPEN_MAX_PER_START 個開いた、葉（BLOCKS 以外）を開いた後にさらに
 * 開く場合は AMARK_ERROR_INVALID_ARGUMENT。最初の open の直前に未一致のブロックを閉じ、追加先から
 * 外側へ子として受け入れる最初のブロックを探して内側のブロックを閉じる。文書まで受け入れなければ
 * AMARK_ERROR_INVALID_CHILD。開いたブロックの深さは解析オプションの上限で制限される
 */
AMARK_API amark_error_t amark_block_context_open(amark_block_context_t *ctx, const amark_block_syntax_t *syntax,
                                                 amark_node_t *node, void *state);

/*
 * 中断される段落の行 [first_line, count) を引き取って新しいブロックを開く。interrupts_paragraph が
 * 真で amark_block_context_get_paragraph が呼ばれた後でだけ有効（それ以外、first_line が行数以上なら
 * AMARK_ERROR_INVALID_ARGUMENT）。syntax の内容の扱いが RAW / INLINE 以外（BLOCKS / NONE）なら
 * AMARK_ERROR_INVALID_ARGUMENT（契約違反）。段落は行 [0, first_line) だけで閉じる（first_line == 0 なら段落を
 * 取り除く）。段落の親を追加先として open と同じ手順で開き、引き取った行を '\n' で連結して新しい
 * ブロックの内容の初期値とする。node と state の所有は成否にかかわらずエンジンに移る
 */
AMARK_API amark_error_t amark_block_context_open_from_paragraph(amark_block_context_t *ctx,
                                                                const amark_block_syntax_t *syntax, amark_node_t *node,
                                                                void *state, size_t first_line);

/*
 * この開始判定で最後に開いたブロックの内容に text を追記する（RAW は '\n' を付けない生の追記、
 * INLINE は 1 行として追加）。text は複製される
 */
AMARK_API amark_error_t amark_block_context_add_content(amark_block_context_t *ctx, amark_slice_t text);

/*
 * 開始では最後に開いたブロックを、継続では継続判定中のブロックを、この行の内容を加えた後で閉じる
 * （開始・継続の中で有効）
 */
AMARK_API void amark_block_context_close_after_line(amark_block_context_t *ctx);

/* クローズ時（finalize の中で有効） */

/* INLINE のブロック自身のインライン内容を content で置き換える（content は複製される） */
AMARK_API amark_error_t amark_block_context_set_inline_content(amark_block_context_t *ctx, amark_slice_t content);

/*
 * クローズ中のブロックの子孫 node（インラインの子を受け入れる種別）を、内容 content（複製される）で
 * インライン解析の対象に加える。node が子孫でない、子を受け入れない場合は AMARK_ERROR_INVALID_ARGUMENT。
 * 既に対象として登録されたノードを再び渡すと内容を置き換える（対象はノードごとに 1 つ）
 */
AMARK_API amark_error_t amark_block_context_add_inline_target(amark_block_context_t *ctx, amark_node_t *node,
                                                              amark_slice_t content);

/*
 * この解析で作られたブロック node について、記録された「最後の行が空行」を返す（記録がなければ false）。
 * リストの tight の判定などに使う
 */
AMARK_API bool amark_block_context_ends_with_blank(const amark_block_context_t *ctx, const amark_node_t *node);

/* 共有状態（すべてのブロック側コールバックで有効） */

/* この解析の定義テーブル（amark/parse_shared.h） */
AMARK_API amark_definition_table_t *amark_block_context_get_definitions(amark_block_context_t *ctx);

/* 呼び出された構文・処理器を含む拡張の、この解析の状態（拡張の state_create が作ったもの。なければ NULL） */
AMARK_API void *amark_block_context_get_state(amark_block_context_t *ctx);

/* 呼び出された構文・処理器を含む拡張 */
AMARK_API const amark_extension_t *amark_block_context_get_extension(const amark_block_context_t *ctx);

/* 段落の内容の処理器 */

/*
 * 段落の内容の処理。content は段落の行（先頭の空白を除いた行）を '\n' で連結したもの。段落の先頭から
 * 消費した行数を *consumed_lines に書く（0 なら何も消費しない。残りの行数を超えれば切り詰められる）。
 * 1 行以上消費されると、エンジンは先頭の行を除いて最初の処理器から適用を繰り返す。
 * 線形性の契約: content の長さに線形な時間で動くこと
 */
typedef amark_error_t (*amark_paragraph_process_fn_t)(amark_block_context_t *ctx, amark_slice_t content,
                                                      size_t *consumed_lines, void *user_data);

/* 段落の内容の処理器（リンク参照定義など）。段落が中断されるとき・閉じるときに適用される */
typedef struct amark_paragraph_processor
{
    amark_slice_t name; /* 部品名。方言内で構文・処理器・後処理をまたいで一意 */
    int priority;       /* 小さいほど先 */
    amark_paragraph_process_fn_t process; /* 必須 */
    void *user_data;
} amark_paragraph_processor_t;

AMARK_END_DECLS

#endif /* AMARK_BLOCK_SYNTAX_H */
