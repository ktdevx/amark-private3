/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * GFM 仕様の例ごとの方言と、その方言の出力を登録したレンダラを作るテスト補助（gfm の設計の TestGfm）。
 *
 * 例ごとの方言（gfm の要件 10.3）: amark_gfm_dialect_create の結果から 5 つの拡張（table、task_list_item、
 * strikethrough、extended_autolink、tagfilter）を amark_dialect_remove_extension で外し（CommonMark の 17 規則と
 * strong_merge が残る）、例の開始行の語（test_spec_examples_item_t の info）に対応する規則を足して凍結する。
 *   語なし        → 足さない
 *   table         → table
 *   strikethrough → strikethrough
 *   autolink      → extended_autolink
 *   tagfilter     → tagfilter
 *   disabled      → task_list_item（タスクリスト項目の節の 2 例）
 * 語は空白（スペース・タブ）で区切った並びとして読み、同じ語の繰り返しは 1 回として扱う。
 *
 * 公開 API（amark/gfm.h、amark/syntax.h、amark/syntax_html.h、amark/syntax_markdown.h）だけを使う。
 * 返した方言・レンダラはライブラリのグローバルアロケータで確保される。レンダラは方言より先に破棄すること
 * （フックが方言の拡張の種別ハンドルを参照する）。
 */
#ifndef TEST_GFM_H
#define TEST_GFM_H

#include <amark/dialect.h>
#include <amark/export.h>
#include <amark/html.h>
#include <amark/markdown.h>

AMARK_BEGIN_DECLS

/*
 * info（例の開始行の語の並び）に応じた方言を作って凍結し、*dialect に書く。成功で 0 を返す。未知の語、
 * NULL の引数、ライブラリの失敗（確保の失敗など）では -1 を返し、作りかけの方言を破棄して *dialect を変えない
 */
int test_gfm_dialect_for_info(const char *info, amark_dialect_t **dialect);

/*
 * 生 HTML と危険な URL を許可した設定の HTML レンダラを作り、dialect の規則の HTML の出力を登録して
 * *renderer に書く。成功で 0、失敗で -1（作りかけのレンダラを破棄し、*renderer を変えない）
 */
int test_gfm_html_renderer_create(const amark_dialect_t *dialect, amark_html_renderer_t **renderer);

/*
 * opts（NULL なら既定値）の設定の Markdown レンダラを作り、dialect の規則の Markdown の出力を登録して
 * *renderer に書く。成功で 0、失敗で -1（作りかけのレンダラを破棄し、*renderer を変えない）
 */
int test_gfm_markdown_renderer_create(const amark_dialect_t *dialect, const amark_markdown_options_t *opts,
                                      amark_markdown_renderer_t **renderer);

AMARK_END_DECLS

#endif /* TEST_GFM_H */
