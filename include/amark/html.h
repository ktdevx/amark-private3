/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * HTML レンダラ: node-tree の木を CommonMark の参照実装と同じ HTML へ変換し、出力先のバッファの既存の内容の
 * 後ろに追記する。パーサを必要とせず、API で組み立てた木もパース結果の木と同じ規則で出力する。
 *
 * 使い方:
 * - 単発の描画: amark_html_options_init で設定を既定値にし、amark_html_render を呼ぶ
 * - フックを使う描画: amark_html_renderer_create でレンダラ（設定とフック表）を作り、
 *   amark_html_renderer_set_hook でノード種別ごとの出力関数（フック）を登録し、
 *   amark_html_renderer_render を繰り返し呼ぶ。不要になれば amark_html_renderer_destroy で破棄する
 *
 * 安全性の既定値: 生 HTML（HTML block / inline）は "<!-- raw HTML omitted -->" に置き換え、危険な URL
 * （amark_html_url_is_dangerous）の href / src は空にする。どちらも設定で互いに独立に許可できる。
 *
 * エラー: 失敗は foundation の共通エラーコード（amark/error.h）で返し、独自のエラー体系を持たない。
 * amark_error_t を返す関数は、必須のポインタ引数が NULL なら AMARK_ERROR_INVALID_ARGUMENT を返し何も
 * 変更しない。出力先に書く関数は、失敗したとき出力先の内容（len と data[0..len]）を呼び出し前に戻す
 * （容量の増加は残ってよい）。確保はすべてグローバルアロケータ（amark_malloc 系）で行う。
 *
 * フックの登録: 登録にはパーサや拡張の登録の仕組みは要らず、ノード種別のハンドルだけで行う。ハンドルは
 * 標準種別なら amark_node_kind_get_standard、拡張種別なら node-tree の amark_node_registry_add /
 * amark_node_registry_find の結果で得る。parser-core の拡張の種別は、拡張パッケージの側が
 * amark_extension_find_kind / amark_extension_get_kind_at / amark_dialect_find_kind で得たハンドルを
 * amark_html_renderer_set_hook に渡して登録する（本ヘッダは parser-core のヘッダに依存しない）。
 *
 * フックの呼び出し: 子を取りうる種別のノードでは入るとき（AMARK_NODE_ITER_ENTER）と出るとき
 * （AMARK_NODE_ITER_EXIT）の 2 回、葉の種別（amark_node_kind_is_leaf が真）では ENTER の 1 回だけ呼ぶ。
 * フックが登録されていない拡張種別のノードは、自身のマークアップを出さず子を通常どおり出力する。フックが
 * AMARK_OK 以外を返すと直ちに描画を中止し、出力先を呼び出し前の内容に戻してそのエラーを返す。
 *
 * 利用者の義務:
 * - フックとフックから呼ぶ処理は、描画中の木を変更してはならない
 * - フックに渡す amark_html_context_t * はそのフックの呼び出し中だけ有効であり、保持して呼び出しの外で
 *   使ってはならない
 * - 描画中に、同じレンダラへ amark_html_renderer_set_hook / amark_html_renderer_destroy を行っては
 *   ならない
 * - フックを登録した種別ハンドルの出所（node-tree のレジストリ、または parser-core の拡張。方言に追加済み
 *   ならその拡張を所有する方言）は、そのレンダラより長く生きなければならない。出所を破棄する前に、
 *   レンダラを破棄するかその種別のフックを解除すること
 *
 * 並行利用: 描画はレンダラを変更しない。登録が終わったレンダラは、異なる出力先に対してであれば複数の
 * スレッドから同時に描画してよい（同じ読み取り専用の木を共有してもよい）。1 つの出力先を複数のスレッドから
 * 同時に使ってはならない。本モジュールは可変のグローバル状態を持たない。
 */
#ifndef AMARK_HTML_H
#define AMARK_HTML_H

#include <amark/buffer.h>
#include <amark/error.h>
#include <amark/export.h>
#include <amark/node.h>
#include <amark/node_iter.h>
#include <amark/node_kind.h>
#include <amark/slice.h>

#include <stdbool.h>

/* soft break の出力方法 */
typedef enum amark_html_softbreak
{
    AMARK_HTML_SOFTBREAK_NEWLINE,  /* 既定: "\n" */
    AMARK_HTML_SOFTBREAK_SPACE,    /* " " */
    AMARK_HTML_SOFTBREAK_HARDBREAK /* "<br />\n" */
} amark_html_softbreak_t;

/* 描画の設定。amark_html_options_init で既定値に初期化してから必要な項目を変える */
typedef struct amark_html_options
{
    bool allow_raw_html;              /* 偽（既定）: 生 HTML を "<!-- raw HTML omitted -->" にする */
    bool allow_dangerous_urls;        /* 偽（既定）: 危険な URL の href / src を空にする */
    amark_html_softbreak_t softbreak; /* 既定: AMARK_HTML_SOFTBREAK_NEWLINE */
} amark_html_options_t;

/* レンダラ（opaque）: 設定とフック表を持ち、別々の描画で再利用できる */
typedef struct amark_html_renderer amark_html_renderer_t;

/* フックに渡すコンテキスト（opaque）: 1 回のフックの呼び出し中だけ有効 */
typedef struct amark_html_context amark_html_context_t;

/*
 * フック（ノード種別ごとの出力関数）。node は描画中のノード、event は AMARK_NODE_ITER_ENTER か
 * AMARK_NODE_ITER_EXIT、user_data は登録時に渡した値そのもの。出力は ctx の操作で行う。AMARK_OK 以外を
 * 返すと描画を中止し、その値が描画の結果になる
 */
typedef amark_error_t (*amark_html_render_fn_t)(amark_html_context_t *ctx, const amark_node_t *node,
                                                amark_node_iter_event_t event, void *user_data);

AMARK_BEGIN_DECLS

/*
 * 設定の全項目を既定値（生 HTML を許可しない、危険な URL を許可しない、soft break は改行）にする。
 * opts が NULL なら何もしない
 */
AMARK_API void amark_html_options_init(amark_html_options_t *opts);

/*
 * レンダラを生成して *renderer に書く。opts が NULL なら既定値を使い、NULL でなければ内容を複製する
 * （opts は呼び出し後に保持しない）。生成直後のレンダラはフックを持たない。renderer が NULL、または
 * opts の softbreak が未定義の値なら AMARK_ERROR_INVALID_ARGUMENT、確保に失敗すれば
 * AMARK_ERROR_NO_MEMORY を返し、*renderer を変更しない
 */
AMARK_API amark_error_t amark_html_renderer_create(const amark_html_options_t *opts, amark_html_renderer_t **renderer);

/* レンダラと、フックの登録のために確保したメモリをすべて解放する。renderer が NULL なら何もしない */
AMARK_API void amark_html_renderer_destroy(amark_html_renderer_t *renderer);

/*
 * kind の種別のノードに使うフックを登録する。以後の描画で、その種別のノードには組み込みの出力の代わりに
 * render を使う。同じ種別への再登録は置き換え、render が NULL なら登録を解除して登録前の振る舞い
 * （標準種別は組み込みの出力、拡張種別は自身を出さず子を出力）に戻す。user_data は呼び出し時にそのまま
 * 渡す。renderer または kind が NULL なら AMARK_ERROR_INVALID_ARGUMENT、確保に失敗すれば
 * AMARK_ERROR_NO_MEMORY を返し、登録内容を変更しない
 */
AMARK_API amark_error_t amark_html_renderer_set_hook(amark_html_renderer_t *renderer, const amark_node_kind_t *kind,
                                                     amark_html_render_fn_t render, void *user_data);

/*
 * root を起点とする部分木の HTML を、レンダラの設定とフックで out の後ろに追記する。木とレンダラを変更
 * しない。renderer、root、out のいずれかが NULL なら AMARK_ERROR_INVALID_ARGUMENT を返し何も出力しない。
 * 確保の失敗（AMARK_ERROR_NO_MEMORY）、サイズのあふれ（AMARK_ERROR_OVERFLOW）、フックのエラーでは
 * out を呼び出し前の内容に戻してそのエラーを返す
 */
AMARK_API amark_error_t amark_html_renderer_render(const amark_html_renderer_t *renderer, const amark_node_t *root,
                                                   amark_buffer_t *out);

/*
 * フックを使わず、opts（NULL なら既定値）の設定で root を起点とする部分木の HTML を out の後ろに追記する。
 * 出力先の伸長以外の確保をしない。root または out が NULL、または opts の softbreak が未定義の値なら
 * AMARK_ERROR_INVALID_ARGUMENT を返し何も出力しない。失敗時は out を呼び出し前の内容に戻す
 */
AMARK_API amark_error_t amark_html_render(const amark_node_t *root, const amark_html_options_t *opts,
                                          amark_buffer_t *out);

/*
 * raw をそのまま出力する。ctx が NULL、または raw.len > 0 で raw.data が NULL なら
 * AMARK_ERROR_INVALID_ARGUMENT。書き込みの失敗はエラーで返す（フックはそれを返せばよい）
 */
AMARK_API amark_error_t amark_html_context_write(amark_html_context_t *ctx, amark_slice_t raw);

/* text を amark_html_escape と同じ規則でエスケープして出力する。引数の検査は amark_html_context_write と同じ */
AMARK_API amark_error_t amark_html_context_write_escaped(amark_html_context_t *ctx, amark_slice_t text);

/*
 * url を組み込みの link / image の属性値と同じ規則で出力する。危険な URL の出力が許可されていない設定で
 * url が危険（amark_html_url_is_dangerous）なら何も出力せず、そうでなければ amark_html_escape_url と同じ
 * 規則で符号化して出力する。引数の検査は amark_html_context_write と同じ
 */
AMARK_API amark_error_t amark_html_context_write_url(amark_html_context_t *ctx, amark_slice_t url);

/*
 * この描画で出力した内容が空でなく改行で終わっていなければ改行を 1 つ出力する（組み込みのブロックの前後の
 * 改行と同じ）。出力先に描画前からあった内容は判定に使わない。ctx が NULL なら AMARK_ERROR_INVALID_ARGUMENT
 */
AMARK_API amark_error_t amark_html_context_ensure_newline(amark_html_context_t *ctx);

/*
 * 現在のノードの子孫を出力しないよう要求する。続けて同じノードの EXIT でフックを呼ぶ。現在のイベントが
 * ENTER で、ノードが葉の種別でないときだけ効果を持つ。ctx が NULL なら何もしない
 */
AMARK_API void amark_html_context_skip_children(amark_html_context_t *ctx);

/*
 * 現在の (ノード, イベント) について、フックが登録されていない場合と同じ組み込みの出力を行う（拡張種別は
 * 何も出力しない）。同じフックの中で複数回呼べばその回数だけ出力する。ctx が NULL なら
 * AMARK_ERROR_INVALID_ARGUMENT
 */
AMARK_API amark_error_t amark_html_context_render_default(amark_html_context_t *ctx);

/* 描画に使っている設定を返す。返す領域は ctx と同じくフックの呼び出し中だけ有効。ctx が NULL なら NULL */
AMARK_API const amark_html_options_t *amark_html_context_get_options(const amark_html_context_t *ctx);

/*
 * text を HTML エスケープして out の後ろに追記する。& < > " をそれぞれ &amp; &lt; &gt; &quot; にし、
 * その他のバイト（'、NUL、0x80 以上を含む）はそのまま出す。長さどおりに処理し NUL で止まらない。
 * 空の text は何もしない。out が NULL、または text.len > 0 で text.data が NULL なら
 * AMARK_ERROR_INVALID_ARGUMENT。確保の失敗・あふれでは out を呼び出し前の内容に戻してエラーを返す
 */
AMARK_API amark_error_t amark_html_escape(amark_buffer_t *out, amark_slice_t text);

/*
 * url を属性値用に符号化して out の後ろに追記する。英数字と - _ . ! ~ * ( ) # $ % + , / : ; = ? @ は
 * そのまま（% は再符号化しない）、& は &amp;、' は &#x27;、その他のバイトは % と大文字 16 進 2 桁にする。
 * 危険な URL の判定は行わない。引数の検査と失敗時の扱いは amark_html_escape と同じ
 */
AMARK_API amark_error_t amark_html_escape_url(amark_buffer_t *out, amark_slice_t url);

/*
 * url が危険な URL なら真を返す。ASCII の大文字小文字を区別しない接頭辞一致で、data:image/png、
 * data:image/gif、data:image/jpeg、data:image/webp のいずれかで始まれば偽、そうでなく javascript:、
 * vbscript:、file:、data: のいずれかで始まれば真。それ以外（空、不正なスライスを含む）は偽。先頭の空白は
 * 除去しない
 */
AMARK_API bool amark_html_url_is_dangerous(amark_slice_t url);

AMARK_END_DECLS

#endif /* AMARK_HTML_H */
