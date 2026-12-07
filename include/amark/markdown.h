/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * Markdown レンダラ: node-tree の木を、CommonMark 方言で再パースすると元と同じ文書になる正規化した Markdown
 * へ変換し、出力先のバッファの既存の内容の後ろに追記する。パーサを必要とせず、API で組み立てた木もパース
 * 結果の木と同じ規則で出力する。原文の記法は保持せず、設定で選んだ記法で出力する。
 *
 * 使い方:
 * - 単発の描画: amark_markdown_options_init で設定を既定値にし、amark_markdown_render を呼ぶ
 * - フックを使う描画: amark_markdown_renderer_create でレンダラ（設定とフック表）を作り、
 *   amark_markdown_renderer_set_hook でノード種別ごとの出力関数（フック）を登録し、
 *   amark_markdown_renderer_render を繰り返し呼ぶ。不要になれば amark_markdown_renderer_destroy で破棄する
 *
 * 出力の行: 起点がブロックの種別なら出力の最後の行を改行 1 つで終え、末尾に空行を出さない。起点が
 * インラインの種別なら末尾に改行を付け加えない。行の区切りと行頭の判定は、この描画で出力した内容だけを
 * 基準にし、出力先に描画前からあった内容を見ない。
 *
 * エラー: 失敗は foundation の共通エラーコード（amark/error.h）で返し、独自のエラー体系を持たない。
 * amark_error_t を返す関数は、必須のポインタ引数が NULL、またはスライスの不変条件に反する（len > 0 で
 * data が NULL）なら AMARK_ERROR_INVALID_ARGUMENT を返し何も変更しない。出力先に書く関数は、失敗したとき
 * 出力先の内容（len と data[0..len]）を呼び出し前に戻す（容量の増加は残ってよい）。確保はすべてグローバル
 * アロケータ（amark_malloc 系）で行い、描画中の作業領域は描画の終わりに成功・失敗とも解放する。
 *
 * フックの登録: 登録の形（関数の引数、呼び出しのイベント、登録・置き換え・解除の規則）は html-renderer
 * （amark/html.h）と同じである。登録にはパーサや拡張の登録の仕組みは要らず、ノード種別のハンドルだけで
 * 行う。ハンドルは標準種別なら amark_node_kind_get_standard、拡張種別なら node-tree の
 * amark_node_registry_add / amark_node_registry_find の結果で得る。parser-core の拡張の種別は、拡張
 * パッケージの側が amark_extension_find_kind / amark_extension_get_kind_at / amark_dialect_find_kind で
 * 得たハンドルを amark_markdown_renderer_set_hook に渡して登録する（本ヘッダは parser-core のヘッダに
 * 依存しない）。
 *
 * フックの呼び出し: 子を取りうる種別のノードでは入るとき（AMARK_NODE_ITER_ENTER）と出るとき
 * （AMARK_NODE_ITER_EXIT）の 2 回、葉の種別（amark_node_kind_is_leaf が真）では ENTER の 1 回だけ呼ぶ。
 * フックが登録されていない拡張種別のノードは、自身の記法を出さず子を通常どおり出力する（ブロックの種別では
 * 前後のブロックとの区切りを他のブロックと同じに保つ）。フックが AMARK_OK 以外を返すと直ちに描画を中止し、
 * 出力先を呼び出し前の内容に戻してそのエラーを返す。
 *
 * 利用者の義務:
 * - フックとフックから呼ぶ処理は、描画中の木を変更してはならない
 * - フックに渡す amark_markdown_context_t * はそのフックの呼び出し中だけ有効であり、保持して呼び出しの外で
 *   使ってはならない
 * - 描画中に、同じレンダラへ amark_markdown_renderer_set_hook / amark_markdown_renderer_add_text_escaper /
 *   amark_markdown_renderer_set_emphasis_scope / amark_markdown_renderer_destroy を行ってはならない
 * - テキストのエスケープの判定関数（amark_markdown_text_escape_fn_t）とその利用者データは、登録したレンダラより
 *   長く生きなければならない。判定関数は状態を持たず（同じ引数には同じ結果を返し）、木とレンダラを変更しては
 *   ならない
 * - フックを登録した種別ハンドルの出所（node-tree のレジストリ、または parser-core の拡張。方言に追加済み
 *   ならその拡張を所有する方言）は、そのレンダラより長く生きなければならない。出所を破棄する前に、
 *   レンダラを破棄するかその種別のフックを解除すること
 *
 * 再パースの保証の範囲: フックが書いた内容と、フックを持つ種別のノードに隣接する強調の区切りは、再パース
 * すると元と同じ文書になること（再パースの正しさ）の保証の対象外である。フックを持つ種別のノードの内容の中の
 * 強調は、既定では優先記号だけで計画し検証しない（保証の対象外）。amark_markdown_renderer_set_emphasis_scope で
 * 強調のスコープにした種別では、内容の中の強調を link の内容と同じく独立したスコープとして計画・検証する（保証の
 * 対象。内容の前後のフックの出力は句読点とみなし、外側の強調の計画ではノード全体を句読点の 1 文字とみなすので、
 * フックは出力全体の最初と最後、および内容の直前と直後に ASCII の句読点を書くこと）。フックの作者は、自身の出力が
 * 周囲の内容と合わせて意図どおりに解釈されることに責任を持つ。フックが始めたバイトのエスケープの範囲の出力
 * （amark_markdown_context_push_byte_escape）も同じで、挿入した '\' を取り除く解釈（GFM の表のセルなど）は
 * フックの作者の責任である。
 *
 * 並行利用: 描画はレンダラを変更しない。登録が終わったレンダラは、異なる出力先に対してであれば複数の
 * スレッドから同時に描画してよい（同じ読み取り専用の木を共有してもよい）。1 つの出力先を複数のスレッドから
 * 同時に使ってはならない。本モジュールは可変のグローバル状態を持たない。
 */
#ifndef AMARK_MARKDOWN_H
#define AMARK_MARKDOWN_H

#include <amark/buffer.h>
#include <amark/error.h>
#include <amark/export.h>
#include <amark/node.h>
#include <amark/node_iter.h>
#include <amark/node_kind.h>
#include <amark/slice.h>

#include <stdbool.h>
#include <stddef.h>

/* 見出しの形式 */
typedef enum amark_markdown_heading_style
{
    AMARK_MARKDOWN_HEADING_ATX,   /* 既定 */
    AMARK_MARKDOWN_HEADING_SETEXT /* レベル 1・2 だけ。他は ATX */
} amark_markdown_heading_style_t;

/* line break の出力方法 */
typedef enum amark_markdown_line_break
{
    AMARK_MARKDOWN_LINE_BREAK_BACKSLASH, /* 既定: "\\\n" */
    AMARK_MARKDOWN_LINE_BREAK_SPACES     /* "  \n" */
} amark_markdown_line_break_t;

/*
 * 描画の設定。amark_markdown_options_init で既定値に初期化してから必要な項目を変える。char の項目と列挙の
 * 項目に定義されていない値があれば、設定を受け取る関数は AMARK_ERROR_INVALID_ARGUMENT を返す
 */
typedef struct amark_markdown_options
{
    size_t wrap_width;                            /* 0（既定）: 折り返さない */
    char bullet_char;                             /* '-'（既定）、'*'、'+' */
    char ordered_delimiter;                       /* '.'（既定）、')' */
    char emphasis_char;                           /* '*'（既定）、'_' */
    char strong_char;                             /* '*'（既定）、'_' */
    char fence_char;                              /* '`'（既定）、'~' */
    char thematic_break_char;                     /* '-'（既定）、'*'、'_' */
    amark_markdown_heading_style_t heading_style; /* 既定: AMARK_MARKDOWN_HEADING_ATX */
    amark_markdown_line_break_t line_break;       /* 既定: AMARK_MARKDOWN_LINE_BREAK_BACKSLASH */
    bool use_autolinks;                           /* 真（既定）: オートリンクを使う */
} amark_markdown_options_t;

/* レンダラ（opaque）: 設定とフック表を持ち、別々の描画で再利用できる */
typedef struct amark_markdown_renderer amark_markdown_renderer_t;

/* フックに渡すコンテキスト（opaque）: 1 回のフックの呼び出し中だけ有効 */
typedef struct amark_markdown_context amark_markdown_context_t;

/*
 * フック（ノード種別ごとの出力関数）。node は描画中のノード、event は AMARK_NODE_ITER_ENTER か
 * AMARK_NODE_ITER_EXIT、user_data は登録時に渡した値そのもの。出力は ctx の操作で行う。AMARK_OK 以外を
 * 返すと描画を中止し、その値が描画の結果になる
 */
typedef amark_error_t (*amark_markdown_render_fn_t)(amark_markdown_context_t *ctx, const amark_node_t *node,
                                                    amark_node_iter_event_t event, void *user_data);

/*
 * テキストのエスケープの判定関数（amark_markdown_renderer_add_text_escaper で登録する）。text は書いている
 * テキストの内容全体（組み込みの出力ではテキストとして書くノードの内容（text のノードのほか、画像の説明の中の
 * コードスパンと生 HTML の内容）、amark_markdown_context_write_escaped では
 * 渡された text）、offset は判定する文字の text の中の位置、at_line_start はその位置が行の内容の先頭である
 * （または折り返しで行の内容の先頭になりうる）ことを表す。user_data は登録時に渡した値そのもの。真を返すと
 * その文字の前に '\' を書く。text は呼び出しの間だけ有効
 */
typedef bool (*amark_markdown_text_escape_fn_t)(amark_slice_t text, size_t offset, bool at_line_start, void *user_data);

AMARK_BEGIN_DECLS

/*
 * 設定の全項目を既定値（折り返しなし、箇条書き記号 '-'、番号の区切り文字 '.'、emphasis と strong の
 * 区切り文字 '*'、フェンス文字 '`'、区切り線の文字 '-'、見出しは ATX、line break はバックスラッシュ、
 * オートリンクを使う）にする。opts が NULL なら何もしない
 */
AMARK_API void amark_markdown_options_init(amark_markdown_options_t *opts);

/*
 * レンダラを生成して *renderer に書く。opts が NULL なら既定値を使い、NULL でなければ内容を複製する
 * （opts は呼び出し後に保持しない）。生成直後のレンダラはフックを持たない。renderer が NULL、または
 * opts に定義されていない値があれば AMARK_ERROR_INVALID_ARGUMENT、確保に失敗すれば
 * AMARK_ERROR_NO_MEMORY を返し、*renderer を変更しない
 */
AMARK_API amark_error_t amark_markdown_renderer_create(const amark_markdown_options_t *opts,
                                                       amark_markdown_renderer_t **renderer);

/* レンダラと、フックの登録のために確保したメモリをすべて解放する。renderer が NULL なら何もしない */
AMARK_API void amark_markdown_renderer_destroy(amark_markdown_renderer_t *renderer);

/*
 * kind の種別のノードに使うフックを登録する。以後の描画で、その種別のノードには組み込みの出力の代わりに
 * render を使う。同じ種別への再登録は置き換え、render が NULL なら登録を解除して登録前の振る舞い
 * （標準種別は組み込みの出力、拡張種別は自身を出さず子を出力）に戻す。user_data は呼び出し時にそのまま
 * 渡す。renderer または kind が NULL なら AMARK_ERROR_INVALID_ARGUMENT、確保に失敗すれば
 * AMARK_ERROR_NO_MEMORY を返し、登録内容を変更しない
 */
AMARK_API amark_error_t amark_markdown_renderer_set_hook(amark_markdown_renderer_t *renderer,
                                                         const amark_node_kind_t *kind,
                                                         amark_markdown_render_fn_t render, void *user_data);

/*
 * テキストのエスケープを追加する。以後の描画で、組み込みの text の出力と amark_markdown_context_write_escaped
 * は、chars（NUL で終わる文字の並び）に含まれる文字のうち組み込みのエスケープの規則がまだエスケープしない
 * ものについて decide を呼び、真なら '\' を前置する（組み込みの規則が既に '\' の前置や数値文字参照で書く文字は
 * 二重にエスケープせず、decide も呼ばない）。decide が NULL なら常に前置する。複数を登録すると登録順に調べ、
 * どれかが前置を求めれば前置する。登録の解除はできない。登録が 1 つもないレンダラの出力は変わらない。
 * 強調の区切りの計画は公開しない（拡張の区切りの記法はフックで書く）。
 * renderer または chars が NULL、chars が空、または chars に ASCII の句読点（!"#$%&'()*+,-./:;<=>?@[\]^_`{|}~）
 * でない文字があれば AMARK_ERROR_INVALID_ARGUMENT、確保に失敗すれば AMARK_ERROR_NO_MEMORY、登録の配列の
 * 大きさがあふれれば AMARK_ERROR_OVERFLOW を返し、登録内容を変更しない
 */
AMARK_API amark_error_t amark_markdown_renderer_add_text_escaper(amark_markdown_renderer_t *renderer, const char *chars,
                                                                 amark_markdown_text_escape_fn_t decide,
                                                                 void *user_data);

/*
 * kind の種別のノードの内容を、強調の独立したスコープにするか（enabled）を設定する。以後の描画で、その種別のノードに
 * フックがあれば、内容の中の emphasis / strong を link の内容と同じく独立したスコープとして計画し、区切りの並びを
 * 模擬して木と一致しない強調を生 HTML にする（再パースの正しさの保証の対象）。内容は（link と違い）外側と同じ区切りの
 * スタックで解析されるものとして、外側で開いている強調の区切りと対にならないように計画する。スコープの内容の前後（フックが
 * ENTER の後と EXIT の前に書く出力）は句読点とみなし、スコープの外の強調の計画ではノード全体を不透明な句読点の
 * 1 文字とみなす（中へは入らない）。そのためフックは、出力全体の最初と最後のバイト（ENTER の出力の先頭と EXIT の
 * 出力の末尾）と、内容の直前と直後のバイトに ASCII の句読点を書くこと（"~~"、"<del>" と "</del>" はどれも満たす）。
 * 画像の説明の中では説明の扱い（生 HTML の代わりに内容だけを書く）を、link
 * の中ではリンクの中の扱い（入れ子のリンクをオートリンクの形で書く）を引き継ぐ。フックのない種別のノードには効果が
 * なく（自身を出さず子を外側のスコープで出力する）、スコープにしない種別のフックの内容の強調は優先記号だけで計画
 * する（検証しない）。enabled が偽なら設定を解除する。設定していない種別の解除と、設定済みの種別の再設定は何も
 * しない。renderer または kind が NULL、または kind が子を取りうるインラインの拡張種別でなければ
 * AMARK_ERROR_INVALID_ARGUMENT、確保に失敗すれば AMARK_ERROR_NO_MEMORY、設定の配列の大きさがあふれれば
 * AMARK_ERROR_OVERFLOW を返し、設定を変更しない。フックと同じく、kind の出所はレンダラより長く生きること
 */
AMARK_API amark_error_t amark_markdown_renderer_set_emphasis_scope(amark_markdown_renderer_t *renderer,
                                                                   const amark_node_kind_t *kind, bool enabled);

/*
 * root を起点とする部分木の Markdown を、レンダラの設定とフックで out の後ろに追記する。木とレンダラを
 * 変更しない。renderer、root、out のいずれかが NULL なら AMARK_ERROR_INVALID_ARGUMENT を返し何も出力
 * しない。確保の失敗（AMARK_ERROR_NO_MEMORY）、サイズのあふれ（AMARK_ERROR_OVERFLOW）、フックのエラー
 * （プレフィックスの不正な操作を含む）では out を呼び出し前の内容に戻してそのエラーを返す
 */
AMARK_API amark_error_t amark_markdown_renderer_render(const amark_markdown_renderer_t *renderer,
                                                       const amark_node_t *root, amark_buffer_t *out);

/*
 * フックを使わず、opts（NULL なら既定値）の設定で root を起点とする部分木の Markdown を out の後ろに
 * 追記する。root または out が NULL、または opts に定義されていない値があれば
 * AMARK_ERROR_INVALID_ARGUMENT を返し何も出力しない。失敗時は out を呼び出し前の内容に戻す
 */
AMARK_API amark_error_t amark_markdown_render(const amark_node_t *root, const amark_markdown_options_t *opts,
                                              amark_buffer_t *out);

/* html-renderer と同じ意味の操作 */

/*
 * raw をエスケープせずにそのまま出力する。raw に含まれる改行の後に続く行の先頭には現在の行頭プレフィックスを
 * 付ける。ctx が NULL、または raw.len > 0 で raw.data が NULL なら AMARK_ERROR_INVALID_ARGUMENT。
 * 書き込みの失敗はエラーで返す（フックはそれを返せばよい）
 */
AMARK_API amark_error_t amark_markdown_context_write(amark_markdown_context_t *ctx, amark_slice_t raw);

/*
 * text を組み込みの text と同じ文脈依存のエスケープで出力する（text の後が行末であるか、後に link が
 * 続くかの判定は行わない）。引数の検査は amark_markdown_context_write と同じ
 */
AMARK_API amark_error_t amark_markdown_context_write_escaped(amark_markdown_context_t *ctx, amark_slice_t text);

/*
 * url を組み込みの link / image のリンク先と同じ書式で出力する（空、または空白・制御文字を含めば '<' と '>'
 * で囲む）。引数の検査は amark_markdown_context_write と同じ
 */
AMARK_API amark_error_t amark_markdown_context_write_url(amark_markdown_context_t *ctx, amark_slice_t url);

/*
 * 行頭を保証する: この描画で出力した現在の行に内容があれば、次に内容を書く前に改行する。改行は次の内容を
 * 書くときにだけ出力し、出力の末尾には残さない。出力先に描画前からあった内容は判定に使わない。ctx が NULL
 * なら AMARK_ERROR_INVALID_ARGUMENT
 */
AMARK_API amark_error_t amark_markdown_context_ensure_newline(amark_markdown_context_t *ctx);

/*
 * 現在のノードの子孫を出力しないよう要求する。続けて同じノードの EXIT でフックを呼ぶ。現在のイベントが
 * ENTER で、ノードが葉の種別でないときだけ効果を持つ。ctx が NULL なら何もしない
 */
AMARK_API void amark_markdown_context_skip_children(amark_markdown_context_t *ctx);

/*
 * 現在の (ノード, イベント) について、フックが登録されていない場合と同じ組み込みの出力を行う（拡張種別は
 * 自身の記法を出さず、ブロックの種別なら前後のブロックとの区切りだけを行う）。ctx が NULL なら
 * AMARK_ERROR_INVALID_ARGUMENT
 */
AMARK_API amark_error_t amark_markdown_context_render_default(amark_markdown_context_t *ctx);

/* 描画に使っている設定を返す。返す領域は ctx と同じくフックの呼び出し中だけ有効。ctx が NULL なら NULL */
AMARK_API const amark_markdown_options_t *amark_markdown_context_get_options(const amark_markdown_context_t *ctx);

/* Markdown 固有の操作 */

/*
 * title を組み込みの link / image の title と同じ書式で、'"' で囲んで出力する（改行は数値文字参照にし、
 * 複数行に書かない）。引数の検査は amark_markdown_context_write と同じ
 */
AMARK_API amark_error_t amark_markdown_context_write_title(amark_markdown_context_t *ctx, amark_slice_t title);

/*
 * 空行を保証する: 次に内容を書く前に、前の内容との間に空行を 1 つ置く。この描画でまだ何も出力していない
 * とき、または現在の行にリスト記号などの行頭の記号しかないときは何もしない。空行は次の内容を書くときにだけ
 * 出力し、出力の末尾には残さない。ctx が NULL なら AMARK_ERROR_INVALID_ARGUMENT
 */
AMARK_API amark_error_t amark_markdown_context_ensure_blank_line(amark_markdown_context_t *ctx);

/*
 * 行頭プレフィックスを 1 段追加する。以後に始まる行の先頭に、外側の段から順にすべてのプレフィックスを付ける。
 * 現在のノードで追加した段は、そのノードを出るとき（葉の種別ではフックの呼び出しの後）に自動で取り除く。
 * ctx が NULL、prefix.len > 0 で prefix.data が NULL、または prefix が改行を含むなら
 * AMARK_ERROR_INVALID_ARGUMENT、確保に失敗すれば AMARK_ERROR_NO_MEMORY を返し、プレフィックスを変更
 * しない
 */
AMARK_API amark_error_t amark_markdown_context_push_prefix(amark_markdown_context_t *ctx, amark_slice_t prefix);

/*
 * 現在のノードで追加した行頭プレフィックスのうち最後の段を取り除く。現在のノードで追加した段がなければ
 * プレフィックスを変更せず AMARK_ERROR_INVALID_STATE を返す。ctx が NULL なら AMARK_ERROR_INVALID_ARGUMENT
 */
AMARK_API amark_error_t amark_markdown_context_pop_prefix(amark_markdown_context_t *ctx);

/*
 * バイトのエスケープの範囲を始める。以後、現在のノードの処理を終えるまで（子を取りうる種別ではそのノードの EXIT の
 * 呼び出しの後、子を取らない種別ではフックの呼び出しの後）、出力するバイト c のすべての前に '\' を書く。組み込みの
 * 出力（テキスト、コードスパン、リンク先、title、生 HTML、強調の区切り、エスケープの '\' を含む）とフックの書き込み
 * （amark_markdown_context_write ほか）の両方に適用する。行頭プレフィックス、ブロックの行頭の印（引用の '>'、
 * リストの印、ATX 見出しの '#'）と改行には適用しない。範囲の中の出力は、範囲がない場合の出力の c の前に '\' を
 * 挿入したものになる（c の前の '\' を 1 つずつ取り除くと範囲がない場合の出力に戻る。GFM の表のセルの '|' の
 * 扱いと同じ）。範囲は入れ子にでき、内側のノードの範囲が終わっても外側のノードの範囲は続く。同じバイトを重ねて
 * 指定しても '\' は 1 つ。確保しない。ctx が NULL、または c が ASCII の句読点
 * （!"#$%&'()*+,-./:;<=>?@[\]^_`{|}~）でなければ AMARK_ERROR_INVALID_ARGUMENT を返し何も変えない
 */
AMARK_API amark_error_t amark_markdown_context_push_byte_escape(amark_markdown_context_t *ctx, char c);

/*
 * 1 行に収める範囲を始める。以後、現在のノードの処理を終えるまで（期間は amark_markdown_context_push_byte_escape
 * と同じ）、組み込みの出力が行末処理で書く soft break と line break をスペース 1 個として書き（数値文字参照
 * "&#10;" で書く位置と、書かない段落・見出しの末尾の line break はそのまま）、設定の wrap_width によらず折り返さ
 * ない。範囲は入れ子にでき、内側のノードの範囲が終わっても外側のノードの範囲は続く。フックの書き込みと生の内容
 * （HTML、コードブロック）に含まれる改行、ブロックの区切りはそのまま書く。確保しない。ctx が NULL なら
 * AMARK_ERROR_INVALID_ARGUMENT
 */
AMARK_API amark_error_t amark_markdown_context_push_single_line(amark_markdown_context_t *ctx);

AMARK_END_DECLS

#endif /* AMARK_MARKDOWN_H */
