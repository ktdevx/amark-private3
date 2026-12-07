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
 * Emphasis は Escape と Writer、Block と Inline は Escape・Emphasis・Writer、Inline は Block の HTML block の
 * 判定（amark_md_html_block_type、amark_md_softbreak_ends_tag_line）、Context は Escape と Writer、Renderer は
 * Block・Inline・Emphasis・Writer を使う。例外として、Escape は Emphasis の分類（amark_md_classify）、Emphasis は
 * Inline の text の先読み（amark_md_text_flags）、Context は Renderer の組み込み出力（amark_md_standard_render）と
 * ASCII の句読点の判定（amark_md_ascii_punctuation）を参照する（いずれも内部関数で、循環は宣言だけ）。各ファイルの
 * 内部関数の宣言はそのファイルを追加するときにここへ加える。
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

/* 登録したテキストのエスケープ 1 つ: 対象の文字（ASCII のバイトの集合）と判定関数 */
typedef struct amark_md_text_escaper
{
    uint64_t chars[2]; /* バイト c は chars[c >> 6] のビット (c & 63) */
    amark_markdown_text_escape_fn_t decide;
    void *user_data;
} amark_md_text_escaper_t;

/* レンダラ: 設定の複製、フック表、テキストのエスケープの登録（登録順）、強調のスコープにする種別（R-M4） */
struct amark_markdown_renderer
{
    amark_markdown_options_t opts;
    amark_node_walk_table_t hooks;
    amark_md_text_escaper_t *escapers; /* 登録がなければ NULL と 0 */
    size_t escaper_count;
    uint64_t escaper_chars[2]; /* すべての登録の対象の文字の和集合 */
    const amark_node_kind_t **emphasis_scopes; /* 強調のスコープにする種別（設定がなければ NULL と 0。順不同） */
    size_t emphasis_scope_count;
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
    size_t scope; /* 最も内側の強調スコープのフレーム番号（block / link / image / 強調のスコープの種別のフレーム） */
    size_t plan_begin; /* スコープのフレームだけ: このスコープの強調の計画の最初の要素の番号 */
    size_t plan_cursor; /* スコープのフレームだけ: 次に引く計画の要素の番号（文書順に進む） */
    size_t plan_index; /* 強調のフレームだけ: 自分の計画の要素の番号（なければ SIZE_MAX） */
    bool
        in_image; /* link / image のスコープのフレームだけ: 画像の説明の中（自身が image か外側のスコープが説明の中） */
    bool
        emphasis_flat; /* in_image のスコープのフレームだけ: 説明の強調をすべて内容だけで書く（区切りの境界にしない） */
    bool in_link; /* 組み込みで書く link / image と強調のスコープの種別のフレーム: 祖先に link がある */
    /*
     * 開いている区切りの強調の記号の集合（`*` は 1、`_` は 2 のビット）。block / link / image のスコープまでの祖先
     * （このフレームを含む）の、区切りで書く emphasis / strong の記号。強調のスコープの種別（R-M4）の内容は外側の
     * 区切りと同じ区切りのスタックで解析されるため、その計画が外側の開きと対にならないことの確認に使う
     */
    unsigned open_symbols;
    bool after_definition; /* paragraph / heading: 最初の行の前に、item: 印の後に参照されない定義の行を書いた */
    char mark; /* 自分の記号: リストの箇条書き記号・区切り文字、見出しの形式。未決定は 0 */
    size_t indent;        /* リスト: 項目の印の前に書く空白の数（mark と同時に決める） */
    uint32_t next_number; /* 番号付きリスト: 次の項目の番号 */
    const amark_node_t *last_child; /* 最後に終えたリストの子と、その記号 */
    char last_child_mark;
    bool saved_atx_heading; /* ENTER 前のコンテキストの in_atx_heading（降ろすときに戻す） */
    bool saved_wrap;        /* ENTER 前のコンテキストの wrap_enabled（降ろすときに戻す） */
    uint64_t saved_escape[2]; /* ENTER 前の Writer の escape_bytes（降ろすときに戻す。11.11 の範囲の寿命） */
    bool saved_single_line; /* ENTER 前の Writer の single_line（降ろすときに戻す。11.12 の範囲の寿命） */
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
    bool last_text_underscore; /* last_text_char の文字が前置せずに書いた `_` か */
    bool after_underscore; /* last_text_char の文字の直前が組み込みの text が前置せずに書いた `_` か */
    bool entity_next_text_char; /* 次に組み込みの text が書く最初の文字を数値文字参照にする */
    amark_buffer_t scratch;     /* 折り返しの挿入用の一時領域 */
    uint64_t escape_bytes[2]; /* 内容の書き込みで '\' を前置するバイトの集合（c は [c >> 6] のビット c & 63） */
    bool single_line; /* 1 行に収める範囲の中（折り返さない。soft break・line break は空白） */
} amark_md_writer_t;

/*
 * 強調の事前計画の要素（6.7）。スコープの ENTER で、スコープ内の emphasis / strong ごとに文書順に 1 つ積む。
 * symbol が 0 で raw が偽なら何も書かない（空の強調）。raw なら生 HTML のタグ（画像の説明の中では何も書かない）、
 * そうでなければ記号 symbol の区切りを、開き・閉じの置換（AMARK_MD_REPLACE_*）を行って書く
 */
typedef struct amark_md_emphasis_plan
{
    const amark_node_t *node;
    char symbol;
    bool raw;
    unsigned char open_replace;
    unsigned char close_replace;
} amark_md_emphasis_plan_t;

/* 置換の組: なし、内側（A 側。区切りの後の文字）、外側（B 側。区切りの前の文字）、両方 */
#define AMARK_MD_REPLACE_NONE 0u
#define AMARK_MD_REPLACE_A 1u
#define AMARK_MD_REPLACE_B 2u
#define AMARK_MD_REPLACE_BOTH 3u

/*
 * 区切りの間の出力（隙間）の要約: 最初と最後の出力文字の分類と、それを数値文字参照に置き換えられるか。single は
 * 隙間の出力が 1 文字だけの組み込みの text であること（最初の文字の置換は最後の文字も変える）
 */
typedef struct amark_md_gap
{
    bool empty;
    bool single;
    bool first_ok;
    bool last_ok;
    amark_md_class_t first;
    amark_md_class_t last;
} amark_md_gap_t;

/*
 * 強調の事前計画のトークン（区切り 1 つ。スコープの計画と模擬の間だけ使う）。gap は直前のトークン（または
 * スコープの始まり）との間の出力。模擬では並びの最初のトークンが並び全体の状態を持つ
 */
typedef struct amark_md_emphasis_token
{
    size_t entry;   /* 計画の要素の番号 */
    size_t partner; /* 開きなら閉じのトークンの番号 */
    amark_md_gap_t gap;
    amark_md_class_t before; /* 決めた直前の文字の分類（置換後） */
    bool open;
    bool free_open; /* 開きのとき、同じ記号・同じ長さの開いている強調がなかったか */
    bool consumed;  /* 模擬で自分の対と過不足なく対になったか */
    char symbol;
    size_t len;
    size_t offset; /* 模擬: 並びの左端からの位置 */
    /* 模擬: 並びの最初のトークンだけが使う */
    size_t run_last;  /* 並びの最後のトークン */
    size_t run_total; /* 並びの長さ（積んだときの長さ） */
    size_t run_lo;    /* 閉じとして左端から使った数 */
    size_t run_hi;    /* 開きとして右端から使った数 */
    size_t run_prev;  /* スタックの前後の並び（なければ SIZE_MAX） */
    size_t run_next;
    size_t left_token;  /* 左端から次に使うトークン */
    size_t right_token; /* 右端から次に使うトークン */
    bool can_open;
    bool can_close;
    bool active;
} amark_md_emphasis_token_t;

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
    const amark_node_t *break_run_next; /* 末尾を判定済みの line break の並びの次（なければ NULL） */
    bool break_run_trailing;            /* その並びが段落・見出しの末尾か */
    amark_md_emphasis_plan_t *emphasis_plan; /* スコープごとに積む強調の事前計画（6.7） */
    size_t emphasis_plan_count, emphasis_plan_cap;
    amark_md_emphasis_token_t *emphasis_tokens; /* スコープの計画と模擬の作業領域 */
    size_t emphasis_token_cap;
    size_t emphasis_plan_limit; /* 計画の中: 入った強調の計画の要素の終わり（計画の外では SIZE_MAX） */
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
 * 内容の書き込み（content・text・break_space・raw・entity と、置換で書き直す内容）は、escape_bytes のバイトの前に
 * '\' を挿入して書く（11.11）。プレフィックス・印（marker）・改行には挿入しない。single_line の間は折り返さない
 * （11.12）。どちらもコンテキストの範囲の操作が設定し、訪問関数がノードの処理の後に戻す。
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
 * なければ（last_text_char == SIZE_MAX）何もしない。直前が前置せずに書いた単語内の `_` なら、参照の後で
 * 区切りとして働かないよう `\_` に書き直す。不正な UTF-8 は U+FFFD の参照にする。置き換えた位置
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
/* text の後の出力が組み込みの text で、最初の文字が ASCII 英数字（末尾の `_` は単語内） */
#define AMARK_MD_ESCAPE_BEFORE_ALNUM 8u
/* text の後の出力が組み込みの text で、最初の文字が空白・数字・`- + = # > ~` でない（末尾の空白は折り返し候補） */
#define AMARK_MD_ESCAPE_BEFORE_WORD 16u

/*
 * text を文脈依存のエスケープ表（5.1〜5.5）に従って組み込みの text として書く。行の内容の先頭と数字の並びの
 * 判定は Writer の状態から、ATX 見出しの中と折り返しの有効はコンテキストから得る。entity_next_text_char が
 * 立っていれば最初の文字を数値文字参照で書き、その直後の `_` は常に前置する。wrap_enabled なら折り返し候補の
 * 空白を break_space で書く。text の端の `_`（単語内か）と空白（折り返し候補か）は、直前に組み込みの text が
 * 書いた文字（last_text_char）と flags の後の出力の判定で決め、隣接する text が 1 つにつながった木と同じにする。
 * 表がそのまま書く文字のうちレンダラに登録したテキストのエスケープの対象の文字は、登録の判定関数が真を返せば
 * （判定関数がなければ常に）前置する。判定関数には text 全体、位置、行の内容の先頭か（折り返し候補の空白の直後
 * を含む）を渡す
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
 * text を組み込みの text として書いたときの最初と最後の出力文字の分類を gap に書く（強調の事前計画の隙間の要約）。
 * flags は text の後の判定、at_start は text が行の内容の先頭から書かれるか。`\` の前置と数値文字参照で書く文字は
 * 句読点。置き換えられるのはそのまま書く空白・その他の文字（最後の文字の直前の単語内の `_` は、置き換えるときに
 * Writer が前置する）。gap->single は text が 1 文字だけか
 */
void amark_md_escape_text_edges(const amark_markdown_context_t *ctx, amark_slice_t text, unsigned flags, bool at_start,
                                amark_md_gap_t *gap);

/*
 * ---- Emphasis（markdown_emphasis.c）----
 */

/* 文字 c の分類（6.5）: Unicode の空白なら空白、Unicode の句読点（P と S）なら句読点、それ以外はその他 */
amark_md_class_t amark_md_classify(uint32_t c);

/*
 * node が強調のスコープの種別（amark_markdown_renderer_set_emphasis_scope で設定した種別）でフックを持つか（R-M4）。
 * 真なら、そのフレームは link と同じく自身を強調のスコープとし（内容の前後は句読点）、外側のスコープの計画では
 * 不透明な句読点の 1 文字として下りない。設定した種別の数に比例する（描画の入力によらない定数）
 */
bool amark_md_emphasis_scope(const amark_markdown_context_t *ctx, const amark_node_t *node);

/* フックのない拡張インライン種別か（自身の記法を出さないため、先読みはその子へ下り、1 段上へ進む） */
bool amark_md_transparent_inline(const amark_markdown_context_t *ctx, const amark_node_t *node);

/* 何も出力しないノードか（フックのない空の text・code・HTML inline、子のないフックのない拡張インライン・強調） */
bool amark_md_outputs_nothing(const amark_markdown_context_t *ctx, const amark_node_t *node);

/*
 * 強調を内容だけで書く画像の説明のスコープで、フックのない code・HTML inline を記法を付けず text として書くか。
 * code は常に（区切りで隔てられない隣の code と backtick の並びがつながるため）、HTML inline は soft break・
 * hard break の直後（行頭に来て HTML ブロックを始めるため）。再パースした木でも text になる（6.7、9.1、9.3）
 */
bool amark_md_literal_as_text(const amark_markdown_context_t *ctx, const amark_node_t *node);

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
 * 強調のスコープの事前計画（6.7、MarkdownEmphasis の「区切りの検証と生 HTML への切り替え」）。現在のフレームは
 * スコープのフレーム（block / link / image、または起点の外側の番兵）で、組み込みの ENTER の後に呼ぶ。スコープ内の
 * emphasis / strong の計画を文書順にコンテキストへ積み、区切りの並びに CommonMark 0.31.2 の強調の処理を模擬して
 * 木と一致しない強調を生 HTML にする（最大 3 回）。確保失敗は AMARK_ERROR_NO_MEMORY、容量のあふれは
 * AMARK_ERROR_OVERFLOW。積んだ計画はスコープのフレームを降ろすときに下ろす
 */
amark_error_t amark_md_emphasis_prepare(amark_markdown_context_t *ctx);

/*
 * 現在のフレーム（emphasis / strong の ENTER で積んだもの）に、スコープの計画のカーソルを文書順に進めて自分の
 * 要素を結び付ける（フックが子を省略して飛ばした要素は読み飛ばす）。見つからなければ SIZE_MAX
 */
void amark_md_emphasis_bind(amark_markdown_context_t *ctx);

/*
 * 開きの出力（emphasis / strong の ENTER。現在のフレームはそのノードのフレーム）: 計画の置換を実行して区切りを書く。
 * 生 HTML の計画は `<em>` / `<strong>`（画像の説明の中では何も書かない）、空の強調は何も書かない（4.7、6.1〜6.7）
 */
amark_error_t amark_md_plan_open(amark_markdown_context_t *ctx);

/* 閉じの出力（EXIT）: 開きと同じ計画の要素で閉じの区切り（または `</em>` / `</strong>`）を書く */
amark_error_t amark_md_plan_close(amark_markdown_context_t *ctx);

/*
 * ---- Block（markdown_block.c）----
 */

/*
 * ブロックの区切り（現在のノードの ENTER で呼ぶ）: 現在のノードが起点でなく前の兄弟があれば、tight な文脈
 * （ノードが item で親の list が tight、またはノードの親が item でその親の list が tight）なら改行だけ、
 * それ以外は空行を保留する。ただし tight な文脈でも段落の直後の段落は空行（近似規則、9.6）。区切りの例外
 * （閉じていない HTML block で終わるリストの後。9.1）は改行だけ。
 * 前の兄弟がなければ何もしない。失敗しない
 */
void amark_md_block_separate(amark_markdown_context_t *ctx);

/*
 * HTML block の型: content の最初の行（行頭の空白 3 つまでを除く）が満たす CommonMark 0.31.2 の開始条件 1〜7 の
 * うち最小のものを返し、どれも満たさなければ 0。content の末尾は行末とみなす（HTML inline の内容にも使える）
 */
int amark_md_html_block_type(amark_slice_t content);

/*
 * soft break node が段落の最初の行の終わりで、その行がフックのない HTML inline 1 つと空白だけの text（タグの前は
 * 空の text だけ）で、HTML inline の内容が HTML block の開始条件 7 を満たすなら真。折り返しでもこの soft break は
 * 改行で書く（参照されない定義で始める段落かは最初の行がタグだけかで決めるため、出力の最初の行を木と揃える。9.3）。
 * 前の兄弟を前の改行か段落の先頭まで調べる
 */
bool amark_md_softbreak_ends_tag_line(const amark_markdown_context_t *ctx, const amark_node_t *node);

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

/* 組み込みの text node のエスケープの flags（後が行末か、後に link が続くか、末尾の `&` をそのまま書くか） */
unsigned amark_md_text_flags(const amark_markdown_context_t *ctx, const amark_node_t *node);

/*
 * ---- Renderer（markdown_renderer.c）----
 */

/*
 * 現在の (ノード, イベント) の組み込み出力。標準種別は Block / Inline の規則に振り分け、拡張種別は
 * ブロックなら ENTER で区切りだけを行い、インラインなら何もしない（11.8）。render_default が使う
 */
amark_error_t amark_md_standard_render(amark_markdown_context_t *ctx);

/* ASCII の句読点（CommonMark の ASCII punctuation character の 32 文字）か */
bool amark_md_ascii_punctuation(unsigned char c);

#endif /* AMARK_MARKDOWN_MARKDOWN_INTERNAL_H */
