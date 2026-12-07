# Technology Stack

## Architecture

構文非依存のパーサエンジンに、構文を拡張として登録する構成を取る。

- **2 フェーズ解析**: 行単位のブロック解析の後にインライン解析を行う
- **エンジンは構文を知らない**: エンジン内に特定構文の名前による分岐を持たない。CommonMark の各構文も公開拡張 API だけを使って実装する。エンジンの内部に手を入れたくなったら、裏口を作らず拡張 API を改訂する
- **方言は拡張セット**: CommonMark などの方言は拡張の集合として定義する
- **値は木に持つ**: ノードは値を複製して所有する。解析中の一時状態（開いているブロック、デリミタスタックなど）はノードに持たせない
- **レンダラは表引き**: ノード種別ごとの出力関数を呼び出す。HTML と Markdown のレンダラは同じ形のフック機構を持つ。拡張の出力は、規則の側の登録関数（`amark_syntax_html_register` / `amark_syntax_markdown_register`）が方言を見てフックを登録する。Markdown レンダラは拡張のための口（テキストのエスケープの追加、範囲付きのバイトのエスケープ、1 行に収める範囲、強調のスコープにする種別）を持つ

## Core Technologies

- **Language**: C99（コンパイラ拡張に依存しない）
- **Build**: CMake（3.21 以上）
- **Platforms**: Windows（MSVC）/ Linux（GCC、Clang）/ macOS（Clang）
- **Artifacts**: 静的ライブラリと動的ライブラリの両方
- **License**: MIT。copyright 表記は `The Amark Authors`

## Key Libraries

- **[Naos](https://github.com/vabelorg/naos)**: テストフレームワーク。テスト時のみ使用し、FetchContent でタグを固定して取り込む（1.0 前で互換性が壊れうるため）。CTest への登録は `naos_add_executable` で行う
- ライブラリ本体は C 標準ライブラリ以外に依存しない

## Development Standards

### メモリ

ライブラリ内の動的確保はすべて、差し替え可能なグローバルアロケータを経由する: `amark_malloc`, `amark_realloc`, `amark_calloc`, `amark_free`。`malloc` などを直接呼ばない（直接呼ぶのは `src/base/memory.c` の既定アロケータだけ）。

- アロケータは `malloc_fn` / `realloc_fn` / `calloc_fn` / `free_fn` の 4 関数で、利用者データを持たない（プロセス全体で 1 つのため）
- サイズ 0 の要求（`amark_malloc(0)`、要素数 0 の `amark_calloc`）はアロケータを呼ばずに `NULL` を返し、`amark_realloc(p, 0)` は `p` を解放して `NULL` を返す。`amark_free(NULL)` は何もしない。利用者のアロケータ関数にはサイズ 0 と `NULL` のポインタが渡らない
- したがって `NULL` が確保失敗を意味するのは要求サイズが 0 でないときだけである。**ライブラリのコードは、`NULL` を `AMARK_ERROR_NO_MEMORY` と解釈する箇所でサイズ 0 を要求しない**。個数が 0 になりうる配列・表・スタックは確保の前に個数を確かめ、空は `NULL` と個数 0 で表す（確保は個数が 1 以上のときだけ）
- 正本は `foundation` spec の設計（Memory）

### 文字列の所有権

- 借用は `amark_slice_t`（先頭とバイト長。NUL 終端を仮定せず、NUL を含みうる）。参照先の寿命は貸し手が保証する
- 所有は `amark_malloc` 系で確保した `char *` と長さの組で、常に `data[len] == '\0'`。所有者が `amark_free` で解放する
- 正本は `foundation` spec の設計（Slice）

### エラー処理

エラーコードはライブラリ全体で単一の列挙 `amark_error_t` とする。モジュールや spec ごとの独自体系を作らず、必要なコードは共通の列挙に追加する。

- 失敗しうる公開関数は `amark_error_t` を返し、結果は出力引数で返す。成功は `AMARK_OK`（一覧の先頭なので 0。`if (err)` で判定できる）
- 全コードは `include/amark/error.h` の X マクロ `AMARK_ERROR_LIST(X)` に `X(名前, 文字列)` として 1 回だけ書き、列挙と `amark_error_string` はそこから生成する。列挙子に明示的な数値を書かない（値は並び順で決まる）。一覧の中に spec ごとの区切りコメントを置かない
- **各コードの追加した spec・文字列・意味の正本は `foundation` spec の設計にあるエラーコード一覧表**（`AMARK_ERROR_LIST` と同じ並び）。他の spec の設計は表を参照し、文字列や意味を定義し直さない
- 追加は末尾のみ。並べ替え・削除・再利用は禁止（これで公開済みの値が変わらない）。新しいコードが必要な spec は一覧表の末尾へ行を追記し、`AMARK_ERROR_LIST` の末尾へ `X(...)` を 1 項目追記する。`src/base/error.c` と `tests/error_test.c` は一覧から生成・走査するため変更しない
- どの spec も、意味が合えばどのコードでも使う。「追加した spec」は使える spec を限定しない

### 命名

- 公開シンボルは `amark_`、マクロと列挙定数は `AMARK_` で始める
- typedef した型名には `_t` を付ける
- 構造体の中身の初期化・後片付けを行う関数は `_init` / `_deinit`（領域は呼び出し側が持つ）
- opaque な構造体の生成・破棄を行う関数は `_create` / `_destroy`（領域はライブラリが確保する）

```c
typedef struct amark_buffer amark_buffer_t;

void amark_buffer_init(amark_buffer_t *buf); /* 確保しないので失敗しない */
void amark_buffer_deinit(amark_buffer_t *buf);

amark_error_t amark_node_create(amark_node_type_t type, amark_node_t **node); /* 結果は出力引数 */
void amark_node_destroy(amark_node_t *node);
```

### コードスタイル

- 波括弧は Allman 方式
- 演算の順序は括弧で明示する
  - `&&` / `||` のオペランドになる比較は括弧で囲む
  - 比較の左右に算術式（`+ - * / % << >>`）があれば、それも括弧で囲む
  - 比較でないオペランド（変数、関数呼び出し、`!x`）には括弧を付けない
- 処理のまとまり（ステップ）が変わるところに空行を 1 つ入れる。1 つのステップの文は空行を挟まずに続ける

```c
amark_error_t amark_buffer_append(amark_buffer_t *buf, const char *data, size_t len)
{
    amark_error_t err;

    if (!buf || ((len > 0) && !data))
    {
        return AMARK_ERROR_INVALID_ARGUMENT;
    }

    if (len == 0)
    {
        return AMARK_OK;
    }

    err = amark_buffer_reserve(buf, len); /* あふれ・確保失敗ではバッファを変えない */
    if (err)
    {
        return err;
    }

    memcpy(buf->data + buf->len, data, len);
    buf->len += len;
    buf->data[buf->len] = '\0';

    return AMARK_OK;
}
```

比較の左右に算術式がある場合の例: `if (additional > (SIZE_MAX - buf->len - 1))`

### 機械的に検査する規約と検査しない規約

- 検査する: 整形（`clang-format` 18 の `--dry-run --Werror`、CI の format ジョブ）、ソースヘッダ表記（CTest の `amark.source_headers`）、公開ヘッダの単独 include と C++ からの利用（ヘッダ検査とテスト）
- 検査しない（レビューで確認する）: 演算順序の括弧付け、ステップ間の空行、命名規約の一部（`_init` / `_create` の使い分けなど）、モジュール間の include の向き
- 検査が不要になるよう構造で防ぐ: エラー文字列の定義漏れ（名前と文字列を `AMARK_ERROR_LIST` の 1 項目で組にするため、文字列のないコードは書けない）

```c
/* 全ソースの先頭に置く定型ヘッダ */
/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */
```

### Testing

- Naos で書き、CTest から実行する
- **ライブラリ本体をテストするためだけのコードを、ライブラリ側のソースコードに持たない**。テスト用のフック、テスト専用の関数、テスト用の条件コンパイルを本体に入れない。確保失敗の注入などはテスト側でアロケータを差し替えて実現する
- テストは公開 API を通して行う
- モジュールごとに 1 実行ファイル（`naos_add_executable(amark_<module>_test ...)`）。CTest 名は `amark_<module>_test.<suite>.<test>`
- テスト補助は `tests/support/` の静的ライブラリ `amark_test_support`。計測アロケータ（`test_allocator_*`）で確保失敗の注入、確保・解放の釣り合い、バイト数（生存・累計・最大）を検証する
- CommonMark 方言は仕様の例を適合テストとして実行する（CommonMark 0.31.2 の 652 例）
- GFM 方言は cmark-gfm 0.29.0.gfm.14 の `test/spec.txt` の 672 例を、除外なしで、例ごとに仕様が指定する拡張だけを足した方言で実行する。仕様に記述がない挙動は cmark-gfm の実測を参照し、採用した解釈は gfm の design.md の「仕様の解釈の記録」に置き、単体テストの期待値として固定する（参照実装はリポジトリに含めない）
- Markdown の往復テストは、元の木と解析し直した木の HTML の一致と、2 回目の出力の冪等性を、4 組の設定で確かめる（CommonMark と GFM の両方の例）

### CI/CD

GitHub Actions で 3 OS すべてについて、静的・動的の両方をビルドしテストする。

- 行列: `{linux-gcc, linux-clang, macos-clang, windows-msvc} × {static, shared}`。警告をエラーとし、テスト後にインストールして `tests/package/` の利用者プロジェクトを `find_package(Amark)` でビルド・実行する
- 整形検査は `ubuntu-24.04` の `clang-format-18` に版を固定して行う
- バージョンの唯一の出所は手書きの `include/amark/version.h`（`AMARK_VERSION_MAJOR` / `MINOR` / `PATCH`）。トップレベルの `CMakeLists.txt` が `project()` の前にそこから読む
- リリース: `include/amark/version.h` の 3 つの数値を上げてマージ → `vX.Y.Z` タグを push → タグと `version.h` のバージョンの一致確認と全ジョブの成功の後に `gh release create` で公開

### 互換性の方針

利用者はライブラリのバージョンを固定すれば、API と解析結果・出力の両方を固定できる。互換性を崩す変更は、`include/amark/version.h` のバージョンの上げ方で知らせる。「非互換」は 1.0 以降は MAJOR、0.x の間は MINOR を上げる。PATCH は互換な変更だけにする。

| 変更 | 扱い |
|---|---|
| 公開 API・ABI の非互換な変更 | 非互換 |
| 対象の仕様の版の変更（CommonMark、GFM、GFM の参照実装） | 非互換（解析結果と出力が変わる） |
| 生成した表の出典の版の変更（Unicode、entities.json） | 非互換（文字の分類と参照の解決が変わる） |
| 同じ仕様の版の中で、仕様に合っていなかった解析結果・出力を直す | 互換（約束どおりの挙動にする修正） |
| Markdown 出力の形式（どの仕様も決めない部分）の変更 | 未定（正規形の文書化と出力の固定テストを整えるときに決める） |

- 対象の仕様の版は、ヘッダのマクロ（`AMARK_CMARK_SPEC_VERSION`、`AMARK_GFM_SPEC_VERSION`、`AMARK_GFM_REFERENCE_VERSION`）と、同じ値を返す実行時の関数（`amark_cmark_spec_version`、`amark_gfm_spec_version`、`amark_gfm_reference_version`）で公開する。マクロはコンパイル時に見たヘッダの版、関数はリンクしたライブラリの版である（動的ライブラリの差し替えで食い違いうる）
- 版を上げるときは、マクロ、固定した仕様のテキスト（`tests/data/`）、適合テスト、該当 spec の改訂を同じ変更で行い、リリースノートに対象の版の変更を明記する
- 1 つのライブラリで複数の仕様の版を選べるようにはしない（方言プリセットは常に 1 つの版に従う）。版を上げたときに直前の系列の保守（セキュリティ修正の移植）を行うかは、そのときに判断する

## Development Environment

### Required Tools

- C99 コンパイラ（GCC / Clang / MSVC）。テストの C++ 検査用に C++11 コンパイラ
- CMake 3.21 以上
- clang-format 18（整形）

### Build Options

| Option | Default | Content |
|---|---|---|
| `BUILD_SHARED_LIBS` | `OFF` | `ON` で動的ライブラリ |
| `AMARK_BUILD_TESTS` | トップレベル時 `ON` | テストを構成する（`BUILD_TESTING` も真のときだけ。Naos の取得もこのときだけ） |
| `AMARK_INSTALL` | トップレベル時 `ON` | インストール規則を生成する |
| `AMARK_WARNINGS_AS_ERRORS` | `OFF` | 警告をエラーにする（CI では `ON`） |

利用者は `find_package(Amark)` またはサブディレクトリ取り込みで `Amark::amark` にリンクする

### Common Commands

```bash
# Configure: cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
# Build:     cmake --build build --config Release
# Test:      ctest --test-dir build -C Release --output-on-failure
# Shared:    cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=ON
# Strict:    cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DAMARK_WARNINGS_AS_ERRORS=ON
# Install:   cmake --install build --config Release --prefix <dir>
# Consumer:  cmake -S tests/package -B build-package -DCMAKE_PREFIX_PATH=<dir> -DCMAKE_BUILD_TYPE=Release
#            cmake --build build-package --config Release   # amark_package_consumer を実行する
# Format:    clang-format-18 --dry-run --Werror <files>
```

単一構成のジェネレータでも `CMAKE_BUILD_TYPE=Release` を指定する（未指定のまま `--install --config Release` とすると、構成別のターゲット情報が入らず `find_package` 後に使えない）

## Key Technical Decisions

- **全構文を拡張として登録する**: 「拡張の組み合わせで方言を表現する」ことを、コア固定＋フック方式より優先した。拡張 API がライブラリ本体によって常に使われるため、API の不足が早期に露見する
- **イベント列方式を採らない**: ロスレスを目的としないため、トークナイザ→イベント列→木の構成は過剰と判断した
- **グローバルアロケータ**: オブジェクトごとにアロケータを渡す方式ではなく、プロセス全体で 1 つを差し替える方式とする
- **標準ノード種別は木のモジュールが持つ**: レンダラがパーサに依存せず、手組みの木だけでテストできるようにするため

---
_Document standards and patterns, not every dependency_

_updated_at: 2026-12-07 — 互換性の方針（バージョンで知らせる変更の分類、仕様の版のマクロと実行時の関数、版を上げるときの手順）を追記。2026-12-06 — gfm の実装に同期: 拡張の出力の登録関数と Markdown レンダラの拡張の口、GFM の適合テストの条件と仕様の解釈の記録、往復テストの基準を追記。2026-11-27 — foundation の実装に同期: Common Commands に `CMAKE_BUILD_TYPE=Release` と利用者確認を追加、`AMARK_BUILD_TESTS` に `BUILD_TESTING` の条件を追記、例の末尾コメントを clang-format の整形どおり 1 スペースに。foundation の設計に合わせて命名例（`void amark_buffer_init`、出力引数の `amark_node_create`）とコード例を修正し、エラーコード一覧表の規則、所有権規約、ビルドオプション、検査する規約としない規約、CI とリリースを追記。foundation の設計レビューに合わせ、アロケータの形とサイズ 0 の規則、`AMARK_ERROR_LIST` によるエラーコードの規則、手書きの `version.h` を出所とするリリース手順に更新_
