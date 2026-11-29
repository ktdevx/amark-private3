/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * テスト用の構文（test_syntax.h）。構文の記述子と関数は公開 API だけで書き、静的データとして置く
 * （拡張は構文の記述子を複製せずに保持するため）。構文は parser-core の後続のタスクで追加する。
 */
#include "support/test_syntax.h"

amark_slice_t test_syntax_extension_name(void)
{
    return amark_slice_from_cstr("test_syntax");
}
