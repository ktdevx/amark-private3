# Project Structure

> 以下は各 spec（`foundation` ほか）の設計で確定した構成を反映している。実装時に実際のファイルと食い違えば、spec の設計に合わせて直すか、ここを同期する。

## Organization Philosophy

責務ごとのモジュールを層として積む。下の層は上の層を知らない。

```
基盤（エクスポート、バージョン、エラーコード、アロケータ、スライス、UTF-8、バッファ）
  └─ 木（ノード、編集、走査、振り分け走査 node_walk〔非公開〕）
       ├─ パーサエンジン（拡張登録 API、方言）
       │    └─ 規則（方言に属さない構文拡張と、その共有部品）
       │         ├─ 出力の結び付け（規則の HTML / Markdown 出力をレンダラのフックとして登録する。各レンダラにも依存）
       │         └─ 方言プリセット（CommonMark、GFM。規則を選んで集めるだけ）
       ├─ HTML レンダラ
       └─ Markdown レンダラ
```

- 基盤の内部の依存方向は `export → version, error → memory → slice → utf8 → buffer → amark.h`。各モジュールは自分より下位のモジュールだけを include する。逆向きの include はレビューでエラーとして扱う
- レンダラはパーサに依存しない。パーサはレンダラに依存しない
- 構文拡張はパーサエンジンの公開拡張 API だけに依存し、エンジンの非公開部分に触れない
- **規則と方言プリセットを分ける**: 構文は特定の方言に属さない「規則」として規則の層に置く（例: 強調、フェンスコード、テーブル）。方言プリセットは構文のロジックを持たず、規則の公開 API だけで規則を集める。プリセットは規則の層の非公開ヘッダを include せず、プリセット同士も互いに依存しない。2 つの方言で共有したい部品が出たら、それは規則の層の共有部品に置く
- 1 つの拡張が構文・ノード種別・レンダラフックをまとめて提供する場合、それらを結び付けるのは拡張の側である
- **出力の結び付け**: 規則のソースはレンダラのヘッダを include しない。規則の出力はレンダラごとに 1 つのソース（`src/syntax/syntax_html.c`、`src/syntax/syntax_markdown.c`）に集め、登録関数 `amark_syntax_html_register` / `amark_syntax_markdown_register`（`amark/syntax_html.h`、`amark/syntax_markdown.h`）が、方言に入っている規則の分だけフックを登録する。2 つのソースは互いを include しない（HTML だけを使う静的リンクに Markdown レンダラが入らない）。拡張のノード種別の名前とアクセサは `amark/syntax_node.h` に置く。構文もノード種別も持たず HTML 出力だけを変える「出力だけの規則」（`tagfilter`、`strong_merge`）も、名前だけの拡張として方言に入れる
- **振り分け走査** `src/tree/node_walk.h`（非公開）は、種別ハンドルをキーとするフック表と反復の走査駆動部で、node-tree spec が所有する。利用者は HTML と Markdown の両レンダラ。変更したときは html-renderer と markdown-renderer を再検証する。公開や共有の文字列ライターの切り出しは、実際の第 2 の利用者が現れるまで行わない（Markdown の行の書き出しは markdown-renderer に置く）

## Directory Patterns

### 公開ヘッダ
**Location**: `include/amark/`
**Purpose**: 利用者と拡張の作者に公開する API。ここにあるものだけが互換性の対象になる
**Pattern**: モジュール単位で `include/amark/<module>.h`（例: `error.h`、`memory.h`、`slice.h`、`utf8.h`、`buffer.h`、`node.h`）。`export.h` が `AMARK_API` と `AMARK_BEGIN_DECLS` / `AMARK_END_DECLS` を、`version.h` がバージョンの唯一の出所（手書きの数値定数。ビルド定義とリリースがここから読む）を持つ。公開ヘッダはすべてソースツリーに手書きで置き、ビルドツリーに生成しない。包括ヘッダ `amark.h` がすべての公開ヘッダを include する
**Example**: `#include <amark/amark.h>`

### ライブラリ本体
**Location**: `src/`
**Purpose**: 実装と非公開ヘッダ。テストのためだけのコードは置かない
**Pattern**: 層・モジュール群ごとのサブディレクトリに分け、`src/` 直下にはビルド定義だけを置く

| ディレクトリ | 中身 |
|---|---|
| `src/base/` | 基盤（エラー、アロケータ、スライス、UTF-8、バッファ、バージョン）と、複数のモジュールが内部で共有する文字分類（`unicode_class`） |
| `src/tree/` | ノード、種別、編集、走査、レンダラが共有する非公開の振り分け走査（`node_walk`） |
| `src/parser/` | 構文非依存のパーサエンジン、拡張、方言 |
| `src/html/`, `src/markdown/` | 各レンダラ |
| `src/syntax/` | 規則（方言に属さない構文拡張）、規則が共有する非公開の部品・表（`syntax_internal.h`。例: `syntax_table_scan.c`、`syntax_extended_autolink_scan.c`）、出力の結び付け（`syntax_html.c`、`syntax_markdown.c`） |
| `src/preset/` | 方言プリセットと簡易 API。方言ごとにファイル名の接頭辞で区別する（CommonMark は `cmark_dialect.c`、`cmark_convert.c`、GFM は `gfm_dialect.c`、`gfm_convert.c`）。規則の公開 API と出力の結び付けだけを使い、プリセット同士は互いのヘッダを include しない |

- 新しい構文（例: GFM のテーブル）は規則として `src/syntax/` に足し、新しい方言はプリセットとして `src/preset/<name>_*.c` を足す（方言ごとにディレクトリを作らない。`src/` 直下のディレクトリは層に対応させ、方言が増えても増やさない）。ディレクトリはさらに入れ子にしない（`src/syntax/` と `src/preset/` の中もフラットに置き、共有部品と規則、方言はファイル名で区別する）。`src/preset/` は方言オブジェクト（`amark_dialect_t`。本体は `src/parser/dialect.c`）の実装ではなく、規則を集めて方言を組み立てる側を置く
- 各ディレクトリの中は `<module>.c` と、必要なら非公開の `<module>.h` を対にする。生成したデータは `<module>_data.c` としてリポジトリに含める（例: `src/base/unicode_class_data.c`）
- ファイルのベース名は `src/` 全体で一意にする（静的ライブラリのメンバ名の衝突を避け、ファイル名だけで所属が分かるようにするため）
- ディレクトリは置き場所であって所有の単位ではない。たとえば `src/base/unicode_class.*` は commonmark spec が所有するが、基盤層の部品なので `base/` に置く

### テスト
**Location**: `tests/`
**Purpose**: Naos によるテスト
**Pattern**: モジュールごとに `tests/<module>_test.c` を 1 実行ファイルとし、`naos_add_executable(amark_<module>_test ...)` で登録する。`tests/cxx_header_test.cpp` が C++ からの利用を、`tests/package/` がインストール後の `find_package` を確認する（後者は本体のビルドに含めない）。方言ごとに仕様の適合（`cmark_spec_test.c`、`gfm_spec_test.c`）と病的入力（`cmark_pathological_test.c`、`gfm_pathological_test.c`）のテストを持ち、Markdown の往復は CommonMark を `markdown_roundtrip_test.c`、GFM を `gfm_roundtrip_test.c` で確かめる。非公開の部品の単体テスト（例: `syntax_table_test.c` の TableScan、`node_walk_test.c` の振り分け走査）だけは、部品のソースをテスト実行ファイルへ直接コンパイルし、`src/` を include パスに加える

### テスト補助
**Location**: `tests/support/`
**Purpose**: テスト用の補助コード（差し替えアロケータ、木の組み立てとダンプ、仕様の例の読み込みなど）。静的ライブラリ `amark_test_support` にまとめ、ライブラリ本体には含めない
**Pattern**: ファイルは `test_<area>.{h,c}`、外部に見える関数・型は `test_<area>_*`（例: `test_allocator`、`test_tree`、`test_tree_dump`、`test_spec_examples`）。`amark_` の名前空間は使わない

### テストデータ
**Location**: `tests/data/`
**Purpose**: テストが読むデータ（例: `tests/data/commonmark/`、`tests/data/gfm/` の仕様の例）
**Pattern**: 上流から取得したデータは改変せずに固定し、版をファイル名に含める（例: `tests/data/commonmark/spec-0.31.2.txt`、`tests/data/gfm/spec-0.29.0.gfm.14.txt`。後者は cmark-gfm 0.29.0.gfm.14 の `test/spec.txt`）。ライセンス・出典・SHA-256 を同じディレクトリの `LICENSE.txt` に記し、`THIRD_PARTY_NOTICES.md` にも載せる。SHA-256 はテスト（`test_spec_examples_test.c`）でも照合する。パスはコンパイル定義（例: `AMARK_CMARK_SPEC_PATH`、`AMARK_GFM_SPEC_PATH`）でテストに渡す

### 生成ツール
**Location**: `tools/`
**Purpose**: 表などを生成するスクリプト（例: Unicode の分類表、HTML の実体参照表）。手で実行し、生成物を `src/` にコミットする。ビルドや CI からは実行しない
**Pattern**: 開発時だけの Python スクリプト（ビルドは Python を必要としない）。生成物の先頭に著作権ヘッダと出典・版・SHA-256・ライセンスを書く。現在の生成器: `tools/generate_unicode_tables.py`（UnicodeData.txt と CaseFolding.txt → `src/base/unicode_class_data.c`、`src/syntax/syntax_case_fold_data.c`）、`tools/generate_entity_table.py`（entities.json → `src/syntax/syntax_entity_data.c`）

### ビルド補助
**Location**: `cmake/`
**Purpose**: package config のテンプレート、警告設定、ソースヘッダ検査のスクリプトなど CMake の補助ファイル

## Shared Skeleton Files（追記専用）

次のファイルは `foundation` spec が所有し、後続 spec は spec 名のコメント付きブロックを末尾に追記するだけとする。他の spec のブロックを書き換えない。並行する spec の変更が衝突したら、両方のブロックを残して解消する。

- `include/amark/amark.h`（包括ヘッダの include 一覧）
- `src/CMakeLists.txt`（ライブラリのソース一覧）
- `tests/CMakeLists.txt`（テストの登録）と `amark_test_support` のソース一覧
- `tests/cxx_header_test.cpp`（C++ からの呼び出し確認）

## Naming Conventions

- **Files**: 小文字のスネークケース。モジュール名をファイル名にする
- **Functions**: `amark_<モジュール>_<動作>`（例: `amark_node_append_child`）
- **Types**: `amark_<名前>_t`
- **Macros / 列挙定数**: `AMARK_<名前>`
- **生成・破棄**: opaque 型は `_create` / `_destroy`、中身を呼び出し側が持つ構造体は `_init` / `_deinit`
- **非公開シンボル**: ファイル内に閉じるものは `static` とする。翻訳単位をまたぐ非公開シンボルは動的ライブラリから export しない
- **テスト補助**: `test_<area>_*`（上記「テスト補助」）
- **規則の名前**: 識別子・ファイル・ヘッダは `syntax` を使う（`amark_syntax_<rule>_create`、`AMARK_SYNTAX_<RULE>_NAME`、`src/syntax/syntax_*`、`amark/syntax.h`）。規則のソースは `syntax_<規則名>.c`。拡張名・構文名は方言の接頭辞を付けない規則の名前（例: `emphasis`、`html_block`）。方言の出身ではなく規則として参照できるようにするため
- **CommonMark プリセットの名前**: 識別子・ファイル・ヘッダは `cmark` を使う（`amark_cmark_*`、`AMARK_CMARK_*`、`src/preset/cmark_*`、`amark/cmark.h`）。仕様そのものは「CommonMark」、kiro の spec 名とテストデータの置き場（`tests/data/commonmark/`）は `commonmark` のまま。文書中で接頭辞やパスを伴わない単独の「cmark」は参照実装 commonmark/cmark を指す
- **GFM プリセットの名前**: 識別子・ファイル・ヘッダは `gfm` を使う（`amark_gfm_*`、`AMARK_GFM_*`、`src/preset/gfm_*`、`amark/gfm.h`、HTML への簡易変換は `amark/gfm_html.h`）。GFM の拡張は規則なので `syntax` の名前を使う（`amark_syntax_table_create`、拡張名 `table`）
- **出力の結び付けの名前**: `amark_syntax_<レンダラ>_register`、ヘッダ `amark/syntax_<レンダラ>.h`、ソース `src/syntax/syntax_<レンダラ>.c`

## Include Organization

```c
#include <amark/node.h> /* 公開ヘッダ: 山括弧、amark/ 付き */

#include "tree/node_internal.h" /* 非公開ヘッダ: 二重引用符、src/ からの相対パス */
```

- 非公開ヘッダは `src/` を起点にディレクトリ付きで include する。同じディレクトリ内のヘッダも同じ書き方にする
- 公開ヘッダは非公開ヘッダを include しない
- テストとテスト補助は公開ヘッダとテスト補助のヘッダ（`tests/` を起点とする `"support/test_<area>.h"`）だけを include し、`src/` のヘッダを include しない。例外は非公開の部品の単体テストだけで、部品のソースを直接コンパイルし、その非公開ヘッダ（例: `syntax/syntax_internal.h`、`tree/node_walk.h`）を include する（上記「テスト」）
- 公開ヘッダは単体で include でき、C++ からも使える。include ガードは `AMARK_<NAME>_H`、宣言は `AMARK_BEGIN_DECLS` / `AMARK_END_DECLS` で囲む
- 公開関数には `AMARK_API` を付け、静的・動的の両方のビルドで同じヘッダを使う

## Code Organization Principles

- **横断的な約束事は一か所に置く**: エラーコード（一覧表は foundation の設計が唯一の正本）、アロケータ、文字列の所有権規約は基盤モジュールが持ち、各モジュールが独自に定義しない
- **公開 API を最小にする**: 公開ヘッダに出すのは利用者か拡張の作者が必要とするものに限る。複数のモジュールが内部で共有するだけのもの（Unicode の分類、振り分け走査 `node_walk`）は非公開ヘッダに置く
- **本体と拡張で同じ API を使う**: ライブラリ同梱の構文拡張だけが使える特別な入口を作らない
- **spec の境界はコードの境界ではない**: モジュールの切り方が spec の切り方と食い違ったら、あるべきモジュール構成を優先する

---
_Document patterns, not file trees. New files following patterns shouldn't require updates_

_updated_at: 2026-12-09 — 方言プリセットを `src/cmark/`、`src/gfm/` から `src/preset/` にまとめた（`src/` 直下を層ごとに揃え、方言が増えてもディレクトリを増やさないため。名前は役割を表す `preset` とし、方言オブジェクトの本体 `src/parser/dialect.c` と紛れる `dialect` は避けた）。2026-12-06 — gfm の実装に同期: 出力の結び付け（`syntax_html.c`、`syntax_markdown.c` と登録関数）、GFM プリセット（`src/gfm/`、`amark/gfm.h`、`amark/gfm_html.h`）、`tests/data/gfm/` の固定と SHA-256 の照合、方言ごとの適合・往復・病的入力のテスト、非公開の共有部品の単体テストの直接コンパイルを追記。2026-11-30 — 開発用の生成器（`tools/generate_unicode_tables.py`、`tools/generate_entity_table.py`）と固定したテストデータ（`tests/data/commonmark/`）の約束を追記。2026-11-28 — 規則（`src/syntax/`、`amark/syntax.h`、方言の接頭辞なしの拡張名）と方言プリセット（`src/cmark/`）を分ける構成に変更。2026-11-27 — foundation の実装に同期: テストからの include の書き方を追記、例の末尾コメントを clang-format の整形どおり 1 スペースに。CommonMark モジュールの名前を `cmark` に。`src/` をサブディレクトリに分割。各 spec の設計に合わせて公開ヘッダの配置、テスト補助の命名、テストデータ・生成ツールの置き場所、共有の骨組みファイルの追記規則を反映。レンダラ共通層（旧 `src/render/`）を廃し、フック表と走査駆動部を node-tree の非公開モジュール `src/tree/node_walk` へ移した。`version.h` を生成から手書き（バージョンの唯一の出所）に変更_
