/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * Markdown レンダラの非公開の共有定義。レンダラ・コンテキスト・フレーム・行の書き出し部（Writer）の
 * 構造体と、markdown の .c が互いに呼ぶ内部関数を宣言する。宣言に AMARK_API を付けず、動的ライブラリから
 * export しない。公開ヘッダから include しない。
 *
 * 依存の向き: Writer（markdown_writer.c）は他の Markdown ファイルに依存しない。Escape は Writer、
 * Emphasis は Escape と Writer、Block と Inline は Escape・Emphasis・Writer、Context は Block・Inline・
 * Writer、Renderer は全部を使う。各ファイルの内部関数の宣言はそのファイルを追加するときにここへ加える。
 */
#ifndef AMARK_MARKDOWN_MARKDOWN_INTERNAL_H
#define AMARK_MARKDOWN_MARKDOWN_INTERNAL_H

#include <amark/buffer.h>
#include <amark/error.h>
#include <amark/markdown.h>
#include <amark/slice.h>

#include "base/unicode_class.h"
#include "tree/node_walk.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* レンダラ: 設定の複製とフック表 */
struct amark_markdown_renderer
{
    amark_markdown_options_t opts;
    amark_node_walk_table_t hooks;
};

/* 強調の flanking の判定に使う文字の分類（空白・句読点・その他） */
typedef enum amark_md_class
{
    AMARK_MD_CLASS_SPACE,
    AMARK_MD_CLASS_PUNCT,
    AMARK_MD_CLASS_OTHER
} amark_md_class_t;

/* 子を取りうる開いているノード 1 つにつき 1 つのフレーム */
typedef struct amark_md_frame
{
    const amark_node_t *node;
    size_t prefix_depth; /* ENTER 時のプレフィックスの段数（EXIT でここへ戻す） */
    size_t scope; /* 最も内側の強調スコープのフレーム番号（block / link / image のフレーム） */
    uint32_t open_emphasis[4]; /* スコープのフレームだけ: (記号 * / _) × (長さ 1 / 2) の開いている数 */
    char mark; /* 自分の記号: 強調の区切り文字、リストの箇条書き記号・区切り文字。未決定は 0 */
    uint32_t next_number;           /* 番号付きリスト: 次の項目の番号 */
    const amark_node_t *last_child; /* 最後に終えた強調 / リストの子と、その記号 */
    char last_child_mark;
    bool emphasis_counted; /* 強調: 開きでスコープの open_emphasis を数え、まだ閉じで戻していない */
    bool saved_atx_heading; /* ENTER 前のコンテキストの in_atx_heading（降ろすときに戻す） */
    bool saved_wrap;        /* ENTER 前のコンテキストの wrap_enabled（降ろすときに戻す） */
} amark_md_frame_t;

/* 現在の行の状態: 行頭（何も書いていない）、印（プレフィックス・記号）だけ、内容あり */
typedef enum amark_md_line_state
{
    AMARK_MD_LINE_START,
    AMARK_MD_LINE_MARKERS,
    AMARK_MD_LINE_CONTENT
} amark_md_line_state_t;

/* line_bullets のビット（現在の行に書いた箇条書き記号） */
#define AMARK_MD_BULLET_DASH 1u
#define AMARK_MD_BULLET_STAR 2u
#define AMARK_MD_BULLET_PLUS 4u

/* 行の書き出し部の状態。判定はこの描画で書いた内容（out の start 以降）だけで行う */
typedef struct amark_md_writer
{
    amark_buffer_t *out;
    size_t start;   /* 描画開始時の out->len（巻き戻しの基準） */
    bool wrote_any; /* この描画で何かを書いたか（内容・記号・生・参照） */
    amark_md_line_state_t line;
    int pending;        /* 0: なし、1: 行頭保証、2: 空行保証 */
    size_t marker_tail; /* 現在の行でプレフィックス・記号に由来する末尾の空白の開始位置 */
    size_t column;      /* 現在の行の桁（コードポイント数。プレフィックスを含む） */
    unsigned line_bullets; /* 現在の行に書いた箇条書き記号の集合（AMARK_MD_BULLET_*） */
    bool begin_content;    /* 行の内容の先頭（数字の並びの間は真のまま） */
    amark_buffer_t prefix; /* 継続行のプレフィックスを連結したもの */
    size_t *prefix_ends;   /* 段ごとの prefix の終わりの位置（段が 0 の間は NULL と容量 0） */
    size_t prefix_depth, prefix_cap;
    size_t wrap_width; /* 折り返し幅（設定の wrap_width。0 なら折り返さない） */
    size_t break_at;   /* 現在の行の最後の折り返し候補の空白の位置（SIZE_MAX でなし） */
    size_t last_text_char; /* 組み込みの text が書いた最後の文字の位置（出力の末尾でなければ SIZE_MAX） */
    bool entity_next_text_char; /* 次に組み込みの text が書く最初の文字を数値文字参照にする */
    amark_buffer_t scratch;     /* 折り返しの挿入用の一時領域 */
    size_t delim_end; /* 強調の計画が最後に書いた区切りの並びの直後の位置（なければ SIZE_MAX。折り返しで移す） */
} amark_md_writer_t;

/*
 * 最後に書いた強調の区切りの並び（外側の置換がその直後の文字を書き換えるときの再確認に使う）。並びの直後の出力の
 * 位置は Writer の delim_end（折り返しで内容を移すと一緒に動く）、before は並びを書いたときの直前の文字の分類
 * （置換後）、free は開きのとき同じ記号・同じ長さの開いている祖先がなかったか
 */
typedef struct amark_md_last_delim
{
    char symbol;
    bool open;
    bool free;
    amark_md_class_t before;
} amark_md_last_delim_t;

/* 1 回の描画のコンテキスト（スタック上に置き、描画の間だけ有効） */
struct amark_markdown_context
{
    const amark_markdown_renderer_t *renderer; /* 設定とフック表（単発描画ではスタック上の一時レンダラ） */
    amark_md_writer_t writer;
    amark_node_walk_t *walk;
    amark_md_frame_t *frames; /* 子を取りうる開いているノードのフレーム（深さ順） */
    size_t frame_count, frame_cap;
    const amark_node_t *root;
    size_t node_prefix_depth; /* 現在のノードの ENTER 時のプレフィックスの段数（葉の pop_prefix の下限） */
    bool in_atx_heading;                /* ATX 見出しの内容の中 */
    bool wrap_enabled;                  /* 段落の中で、かつ wrap_width > 0 */
    amark_md_last_delim_t last_delim;   /* 最後に書いた強調の区切りの並び */
    const amark_node_t *break_run_next; /* 末尾を判定済みの line break の並びの次（なければ NULL） */
    bool break_run_trailing;            /* その並びが段落・見出しの末尾か */
};

/* line break / soft break の前（または後）に出力されるもの */
typedef enum amark_md_neighbor
{
    AMARK_MD_NEIGHBOR_OTHER,        /* その他（起点の外、link / image の端、フックを持つ種別） */
    AMARK_MD_NEIGHBOR_SOFT_BREAK,   /* soft break */
    AMARK_MD_NEIGHBOR_LINE_BREAK,   /* line break */
    AMARK_MD_NEIGHBOR_BLOCK_EDGE,   /* 段落・見出しなどブロックの内容の端（先頭または末尾） */
    AMARK_MD_NEIGHBOR_EMPHASIS_EDGE /* emphasis / strong の内容の端（区切りの直内側） */
} amark_md_neighbor_t;

/* line break の書き方 */
typedef enum amark_md_line_break_form
{
    AMARK_MD_LINE_BREAK_FORM_ENTITY,    /* `&#10;`（`<br />` が失われる近似） */
    AMARK_MD_LINE_BREAK_FORM_BACKSLASH, /* `\` と行末処理 */
    AMARK_MD_LINE_BREAK_FORM_SPACES     /* 空白 2 つと行末処理 */
} amark_md_line_break_form_t;

/*
 * ---- Writer（markdown_writer.c）----
 *
 * 書き込みの関数は失敗を戻り値で返す（AMARK_ERROR_NO_MEMORY / AMARK_ERROR_OVERFLOW）。失敗時は出力に
 * 途中まで書いた内容が残りうる。呼び出し側（描画の入口）が出力を start へ切り詰め、作業領域を
 * amark_md_writer_deinit で解放する。失敗後も状態は解放と切り詰めに対して安全である。
 *
 * last_text_char は組み込みの text（amark_md_writer_text / amark_md_writer_break_space）だけが設定し、
 * それ以外の書き込みは SIZE_MAX に戻す。entity_next_text_char は text・記号・生・参照の書き込みで偽に
 * 戻る（amark_md_writer_content は変えない）。強調の計画は区切り文字を書いた後にこれを立てる。
 */

/* out の現在の末尾を起点として w を初期化する。確保しない */
void amark_md_writer_init(amark_md_writer_t *w, amark_buffer_t *out, size_t wrap_width);

/* 作業領域（プレフィックス、段の配列、一時領域）を解放する。成功・失敗とも描画の終わりに呼ぶ */
void amark_md_writer_deinit(amark_md_writer_t *w);

/*
 * 内容（組み込みの text 以外）を書く。保留の区切りを書き出し、行頭ならプレフィックスを書いてから書く。
 * 行末の空白の除去の対象外になる。len が 0 なら何もしない。data は改行を含まない
 */
amark_error_t amark_md_writer_content(amark_md_writer_t *w, const char *data, size_t len);

/* 組み込みの text として内容を書く。content と同じで、書いた最後の文字の位置を last_text_char に記録する */
amark_error_t amark_md_writer_text(amark_md_writer_t *w, const char *data, size_t len);

/*
 * 折り返し候補の空白 1 つを組み込みの text として書き、その位置を break_at に記録する。以後の内容で桁が
 * wrap_width を超えると、この位置で改行してプレフィックスを付け直す（空白は消える）
 */
amark_error_t amark_md_writer_break_space(amark_md_writer_t *w);

/*
 * 印（ブロック引用の `> `、リスト項目の印、見出しの `#` など）を書く。保留を書き出した後に書くが、
 * 印の末尾の空白は行末で取り除かれる。箇条書き記号は line_bullets に加え、行は MARKERS、
 * begin_content は真になる。len が 0 なら何もしない
 */
amark_error_t amark_md_writer_marker(amark_md_writer_t *w, const char *data, size_t len);

/*
 * 生の内容を書く（コードブロック・HTML・フックの write）。データ中の改行ごとに行末処理を行い、次の行の
 * 文字の前でプレフィックスを書く。行頭での改行はプレフィックスだけの行（末尾の空白を除く）になる
 */
amark_error_t amark_md_writer_raw(amark_md_writer_t *w, const char *data, size_t len);

/*
 * 行末処理を 1 回行う（soft break・line break・Setext の下線の前など）。先に保留を書き出す。行頭で
 * 呼ぶとプレフィックスだけの行になる
 */
amark_error_t amark_md_writer_newline(amark_md_writer_t *w);

/*
 * 区切りを保留する（失敗しない）。blank_lines が 1 なら行頭保証（内容のある行の途中なら）、2 なら
 * 空行保証（何も書いていない、または印だけの行では何もしない）。保留は次の書き込みでまとめて書き出す
 */
void amark_md_writer_ensure(amark_md_writer_t *w, int blank_lines);

/*
 * ブロックの区切りを保留する（前の兄弟があるときに組み込みのブロックが使う。失敗しない）。ensure と
 * 同じだが、印だけの行（空の項目・空の見出しなど前の兄弟の出力）も終わった行として扱う
 */
void amark_md_writer_separate(amark_md_writer_t *w, int blank_lines);

/* 終了処理: 保留を捨て、block_root が真で行の途中なら行末処理を 1 回行う（改行 1 つで終える） */
amark_error_t amark_md_writer_flush_end(amark_md_writer_t *w, bool block_root);

/*
 * プレフィックスの段を積む。以後に始まる行の先頭に付く。prefix が改行を含む、またはスライスの不変条件に
 * 反するなら AMARK_ERROR_INVALID_ARGUMENT。確保失敗は AMARK_ERROR_NO_MEMORY（段は変わらない）
 */
amark_error_t amark_md_writer_push_prefix(amark_md_writer_t *w, amark_slice_t prefix);

/*
 * プレフィックスの段を 1 つ降ろす。段数が min_depth（現在のノードの ENTER 時の段数）以下なら
 * AMARK_ERROR_INVALID_STATE を返し何も変えない
 */
amark_error_t amark_md_writer_pop_prefix(amark_md_writer_t *w, size_t min_depth);

/* プレフィックスの段数を depth に戻す（訪問関数が EXIT、葉では呼び出しの後に使う）。浅くするだけ */
void amark_md_writer_restore_prefix(amark_md_writer_t *w, size_t depth);

/* 数値文字参照 `&#N;`（N は 10 進）を内容として書く */
amark_error_t amark_md_writer_entity(amark_md_writer_t *w, uint32_t cp);

/*
 * 組み込みの text が書いた最後の文字（last_text_char）を数値文字参照で書き直す。その文字が出力の末尾で
 * なければ（last_text_char == SIZE_MAX）何もしない。不正な UTF-8 は U+FFFD の参照にする。置き換えた位置
 * 以降を指す折り返し候補（break_at）は無効にする。強調の計画が使う
 */
amark_error_t amark_md_writer_replace_last_text_char(amark_md_writer_t *w);

/*
 * ---- Escape（markdown_escape.c）----
 */

/* amark_md_escape_text の flags */
#define AMARK_MD_ESCAPE_LINE_END 1u    /* text の後が行末（最後の空白・タブを参照にする） */
#define AMARK_MD_ESCAPE_BEFORE_LINK 2u /* text の後に link が続く（末尾の `!` をエスケープする） */
/* text の後の出力が参照を続けられない文字で始まる（末尾の `&` をそのまま書く） */
#define AMARK_MD_ESCAPE_AMP_PLAIN 4u

/*
 * text を文脈依存のエスケープ表（5.1〜5.5）に従って組み込みの text として書く。行の内容の先頭と数字の並びの
 * 判定は Writer の状態から、ATX 見出しの中と折り返しの有効はコンテキストから得る。entity_next_text_char が
 * 立っていれば最初の文字を数値文字参照で書き、その直後の `_` は常に前置する。wrap_enabled なら折り返し候補の
 * 空白を break_space で書く
 */
amark_error_t amark_md_escape_text(amark_markdown_context_t *ctx, amark_slice_t text, unsigned flags);

/*
 * リンク先を書く（5.7、5.8）。空、または空白・制御文字を含むなら `<` `>` で囲み中の `<` `>` `\` と文字参照に
 * なりうる `&` を前置し制御文字（タブを含む）を参照にする。それ以外は `(` `)` `\` `<` `>` と文字参照になりうる
 * `&` を前置する
 */
amark_error_t amark_md_escape_url(amark_md_writer_t *w, amark_slice_t url);

/* title を `"` で囲んで書く（5.9）。`"` `\` と文字参照になりうる `&` を前置し、改行・制御文字は参照にする */
amark_error_t amark_md_escape_title(amark_md_writer_t *w, amark_slice_t title);

/* info string を書く（5.10）。`\` と文字参照になりうる `&` を前置し、制御文字と先頭・末尾の空白は参照にする */
amark_error_t amark_md_escape_info(amark_md_writer_t *w, amark_slice_t info);

/*
 * コードスパンの囲みのバッククォートの数（内容に現れる並びの長さに含まれない最小の 1 以上の長さ）を返し、
 * 両側に空白 1 つを入れるべきか（内容がバッククォートで始まるか終わる、または空白で始まりかつ空白で終わり
 * 空白以外を含む。改行は空白とみなす）を *pad に書く（4.5、4.6）
 */
size_t amark_md_code_ticks(amark_slice_t literal, bool *pad);

/*
 * フェンスの文字を *fence_char に書き、長さを返す（2.11、2.12）。文字は preferred、ただしそれが `` ` `` で
 * info が `` ` `` を含めば `~`。長さは内容中のその文字の最長の連続 + 1、最小 3
 */
size_t amark_md_fence_len(amark_slice_t literal, amark_slice_t info, char preferred, char *fence_char);

/*
 * link をオートリンクの形で書けるか（4.10）。use_autolinks が真、title が空、子がちょうど 1 つの text で、
 * text == url かつ url がオートリンクの URI、または url == `mailto:` + text かつ text がメールアドレスなら真を
 * 返し、`<` と `>` の間に生で書く内容（URI は url、メールは text）を *inner に書く
 */
bool amark_md_autolink_form(const amark_node_t *link, bool use_autolinks, amark_slice_t *inner);

/*
 * text の最初の文字が、区切り文字の直後でそのまま書かれるか（エスケープ・数値文字参照にならないか）を返す。
 * 強調の計画が内容の最初の出力文字・次の出力文字の分類に使う。空の text は偽
 */
bool amark_md_escape_first_plain(const amark_markdown_context_t *ctx, amark_slice_t text);

/*
 * ---- Emphasis（markdown_emphasis.c）----
 */

/* 文字 c の分類（6.5）: Unicode の空白なら空白、Unicode の句読点（P と S）なら句読点、それ以外はその他 */
amark_md_class_t amark_md_classify(uint32_t c);

/* フックのない拡張インライン種別か（自身の記法を出さないため、先読みはその子へ下り、1 段上へ進む） */
bool amark_md_transparent_inline(const amark_markdown_context_t *ctx, const amark_node_t *node);

/* 何も出力しないノードか（フックのない空の text・code・HTML inline、子のないフックのない拡張インライン・強調） */
bool amark_md_outputs_nothing(const amark_markdown_context_t *ctx, const amark_node_t *node);

/*
 * node の前（forward が偽）または後に出力されるもの。何も出力しないノードは飛ばし、フックのない拡張インラインは
 * 下り・上って調べる（起点を越えない。node が起点ならその他）。兄弟が尽きたら、内容の端として親の種類を返す
 */
amark_md_neighbor_t amark_md_neighbor(const amark_markdown_context_t *ctx, const amark_node_t *node, bool forward);

/*
 * soft break を `&#10;` で書くか（近似規則、9.6）: ATX 見出しの中、または改行が空行や開けない・閉じられない区切りを
 * 生む位置（前後のどちらかが段落・見出し・強調の内容の端、soft break、line break）。soft break の出力と強調の
 * 先読みが同じ判定を使う
 */
bool amark_md_softbreak_entity(const amark_markdown_context_t *ctx, const amark_node_t *node);

/*
 * line break の書き方（4.3、4.4、9.6）: ATX 見出しの中と強調の最後の子では `&#10;`。そうでなければ設定の形式。
 * ただし空白 2 つの形式で、前が段落・見出し・強調の内容の端か line break、または前の出力が HTML inline だけで
 * 段落・見出しの先頭に達するならバックスラッシュの形式。末尾の line break を書かない判定は
 * amark_md_line_break_trailing が行う
 */
amark_md_line_break_form_t amark_md_line_break_form(const amark_markdown_context_t *ctx, const amark_node_t *node);

/*
 * line break が段落・見出しの末尾か（後に出力されるものが line break だけで、ブロックの内容の端に達する。近似規則
 * で書かない）。連続する line break の並びは先頭で 1 度だけ走査し、結果をコンテキストに記録して後ろの line break
 * に使う（描画の順に呼ぶ。線形）。node が起点なら偽
 */
bool amark_md_line_break_trailing(amark_markdown_context_t *ctx, const amark_node_t *node);

/*
 * node（emphasis / strong）の内容の最初の出力文字の分類。*replaceable に、その文字を数値文字参照に置き換え
 * られるか（組み込みの text の文字で分類が空白かその他）を書く。*empty に、内容が何も出力しないかを書く
 */
amark_md_class_t amark_md_first_class(const amark_markdown_context_t *ctx, const amark_node_t *node, bool *replaceable,
                                      bool *empty);

/* node の後に出力される最初の文字の分類（閉じの区切りの後ろ側）。*replaceable は first_class と同じ */
amark_md_class_t amark_md_next_class(const amark_markdown_context_t *ctx, const amark_node_t *node, bool *replaceable);

/*
 * 開きの計画（emphasis / strong の ENTER。現在のフレームはそのノードのフレーム）: 記号と置換を選び、置換を
 * 実行して区切りを書き、フレームの mark とスコープの開いている数を更新する。内容が何も出力しなければ何も書かず
 * mark を 0 のままにする（6.1〜6.5）
 */
amark_error_t amark_md_plan_open(amark_markdown_context_t *ctx);

/*
 * 閉じの計画（EXIT）: フレームの mark の記号のまま置換を選んで区切りを書き、開いている数を戻す。mark が 0 なら
 * 何もしない
 */
amark_error_t amark_md_plan_close(amark_markdown_context_t *ctx);

/*
 * 強調のフレーム frame が開きで数えたスコープの開いている数を 1 つ戻す（数えていなければ何もしない）。閉じと、
 * フックが閉じを組み込みに委譲しなかった強調のフレームを降ろすときに使う
 */
void amark_md_uncount_emphasis(amark_markdown_context_t *ctx, amark_md_frame_t *frame);

/*
 * ---- Block（markdown_block.c）----
 */

/*
 * ブロックの区切り（現在のノードの ENTER で呼ぶ）: 現在のノードが起点でなく前の兄弟があれば、tight な文脈
 * （ノードが item で親の list が tight、またはノードの親が item でその親の list が tight）なら改行だけ、
 * それ以外は空行を保留する。ただし tight な文脈でも段落の直後の段落は空行（近似規則、9.6）。前の兄弟がなければ
 * 何もしない。失敗しない
 */
void amark_md_block_separate(amark_markdown_context_t *ctx);

/* 現在の (ノード, イベント) の標準ブロック種別の組み込み出力 */
amark_error_t amark_md_block_render(amark_markdown_context_t *ctx);

/*
 * リスト list の記号（箇条書き記号・番号の区切り文字）。直前の兄弟が同種のリストでなければ最初の記号、そうなら
 * list の親のフレーム parent（なければ NULL）に記録された直前の兄弟の記号の次、記録がなければ木から求める。
 * フックがリストの子を省略して記号が決まらなかったフレームに、降ろすときに記号を補うために使う
 */
char amark_md_list_mark(const amark_markdown_context_t *ctx, const amark_md_frame_t *parent, const amark_node_t *list);

/*
 * ---- Inline（markdown_inline.c）----
 */

/* 現在の (ノード, イベント) の標準インライン種別の組み込み出力 */
amark_error_t amark_md_inline_render(amark_markdown_context_t *ctx);

/*
 * ---- Renderer（markdown_renderer.c）----
 */

/*
 * 現在の (ノード, イベント) の組み込み出力。標準種別は Block / Inline の規則に振り分け、拡張種別は
 * ブロックなら ENTER で区切りだけを行い、インラインなら何もしない（11.8）。render_default が使う
 */
amark_error_t amark_md_standard_render(amark_markdown_context_t *ctx);

#endif /* AMARK_MARKDOWN_MARKDOWN_INTERNAL_H */
