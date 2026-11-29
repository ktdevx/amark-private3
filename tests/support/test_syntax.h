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
 * 構文と拡張を作る関数（test_syntax_*）は、parser-core の後続のタスクがこのファイルに追加する。
 * 現時点では、テスト用の拡張が共通に使う名前だけを提供する。
 *
 * スレッドセーフでない（テスト用の構文の記録などの状態を持つ場合がある）。
 */
#ifndef TEST_SYNTAX_H
#define TEST_SYNTAX_H

#include <amark/dialect.h>
#include <amark/error.h>
#include <amark/export.h>
#include <amark/extension.h>
#include <amark/slice.h>

AMARK_BEGIN_DECLS

/* テスト用の構文を集めた拡張の名前（"test_syntax"、拡張名の形式 [a-z][a-z0-9_]* を満たす） */
amark_slice_t test_syntax_extension_name(void);

AMARK_END_DECLS

#endif /* TEST_SYNTAX_H */
