# Roadmap

## Overview

Amark は Markdown テキストをパースする C99 ライブラリである。テキストを木（AST）へパースし、木を編集し、HTML および Markdown へレンダリングできる。構文解析は拡張可能で、拡張の組み合わせによって CommonMark や GFM などの方言を表現する。

パーサエンジンは個々の構文を一切知らず、CommonMark の各構文も将来の GFM 構文も同じ登録 API を通じて載せる。方言は「拡張セットのプリセット」として定義する。最初のフェーズでは基盤から CommonMark 方言、HTML / Markdown レンダラまでを対象とし（完了）、GFM は Phase 2 とする（下の「Phase 2: GFM」）。

## Approach Decision

- **Chosen**: 全構文を拡張として登録する方式。ブロック解析→インライン解析の 2 フェーズエンジンを構文非依存に作り、CommonMark の構文一式を拡張 API の最初の利用者として実装する。ノードの値は木に持つ（cmark 方式）。
- **Why**: 「拡張の組み合わせで方言を表現する」という要求にそのまま合致する。拡張 API がライブラリ本体によって常に使われるため、API の不足が早期に露見する。CommonMark 構文の取り外し・差し替えも可能になる。
- **Rejected alternatives**:
  - コア固定＋フック（cmark-gfm 方式）: CommonMark をハードコードするため、構文の取り外し・差し替えができず方言の表現力が限られる。
  - トークナイザ→イベント列→木（micromark 方式）: 拡張性は高いが C99 では複雑で、ロスレスを対象外とする今回には過剰。

## Scope

- **In**:
  - ビルド基盤（CMake、静的/動的ライブラリ、CI/CD、Windows / Linux / macOS）
  - グローバルアロケータ、共通エラーコード、共通ユーティリティ
  - ノード木と編集 API、走査
  - 構文非依存のパーサエンジンと拡張登録 API、方言定義
  - CommonMark 構文一式と仕様適合テスト
  - HTML レンダラ、Markdown レンダラ
- **Out**:
  - ロスレス（原文の完全復元、ソース位置を保った CST）
  - GFM（テーブル、取り消し線、タスクリスト、拡張オートリンク、tagfilter）— Phase 2 で対象にした。最初のフェーズでは、拡張 API とレンダラフックを GFM を載せられる形にするところまで
  - CLI ツール、他言語バインディング

## Constraints

### 技術

- 言語: C99。ビルド: CMake。静的ライブラリと動的ライブラリの両方を提供する
- 対応プラットフォーム: Windows / Linux / macOS（CI で 3 OS すべてをビルド・テストする）
- ライセンス: MIT。copyright 表記は `The Amark Authors`
- テストフレームワーク: [Naos](https://github.com/vabelorg/naos)（v0.4.0、MIT、C99、CMake 3.21 以上）。1.0 前で互換性が壊れうるため、FetchContent でタグを固定して取り込む。CTest 連携は `naos_add_executable` を使う
- ライブラリ本体をテストするためだけのコードを、ライブラリ側のソースコードに持たない

### コーディング規約

- 波括弧は Allman 方式
- 演算の順序は括弧で明示する。`&&` / `||` のオペランドになる比較は括弧で囲む。比較の左右に算術式（`+ - * / % << >>`）があれば、それも括弧で囲む。比較でないオペランド（変数、関数呼び出し、`!x`）には括弧を付けない
- 処理のまとまり（ステップ）が変わるところに空行を 1 つ入れる。1 つのステップの文は空行を挟まずに続ける
- typedef した型名には `_t` を付ける
- 構造体の中身の初期化・後片付けを行う関数名は `_init` / `_deinit`
- opaque な構造体の生成・破棄を行う関数名は `_create` / `_destroy`
- 差し替え可能なグローバルアロケータを持つ: `amark_malloc`, `amark_realloc`, `amark_calloc`, `amark_free`。ライブラリ内の動的確保はすべてこれを経由する

### 進め方

- spec という括りに縛られすぎない。エラーコード、公開 API の命名、所有権規約など spec を横断する約束事は一貫性を優先し、後続 spec の作業中に不整合や不足が見つかった場合は、完了済みの spec（要件・設計・実装）にも遡って変更する
- 横断的な約束事の正本は `foundation` spec と steering に置き、各 spec で独自のエラーコード体系や命名規則を作らない

## Boundary Strategy

- **Why this split**: 「データ構造（node-tree）」「構文非依存の解析機構（parser-core）」「具体的な構文（commonmark。方言に属さない規則と、規則を集める CommonMark 方言プリセット）」「出力（html-renderer / markdown-renderer）」を分けることで、レンダラは手組みの木だけでテストでき、パーサはレンダラなしで木を検証できる。エンジンと構文を別 spec にすることで、拡張 API が CommonMark の都合に寄りすぎていないかを境界でレビューできる。
- **Shared seams to watch**:
  - **エラーコード**: `foundation` が単一の列挙を所有する。後続 spec はそこへ追加し、独自体系を作らない
  - **ノード種別の所有**: 標準ノード種別（CommonMark が必要とするもの）とそのアクセサは `node-tree` が所有する。拡張が定義するノード種別の登録機構も `node-tree` が提供し、`parser-core` の拡張 API と整合させる
  - **エンジンと構文の境界**: 強調のデリミタ処理、リストの tight / loose 判定、リンク参照定義、遅延継続行など、CommonMark 固有に見えるが複数構文にまたがる処理をどちらが持つか。`commonmark` 実装中に `parser-core` の API 変更が必要になる前提で進める
  - **レンダラフック**: 両レンダラはノード種別ごとの出力を差し替え・追加できる同じ形の機構を持つ。将来の GFM 拡張が「構文＋ノード種別＋ HTML 出力＋ Markdown 出力」を 1 つの拡張としてまとめて登録できること
  - **文字列の所有権と入力エンコーディング**: 木が値を所有する規約、UTF-8 の扱い、長さ付き文字列か NUL 終端かを `foundation` / `node-tree` で決め、全 spec が従う
  - **仕様適合テストの所在**: CommonMark の spec テスト（Markdown → HTML）は `commonmark` が所有し、`html-renderer` に依存する

## Specs (dependency order)

- [x] foundation -- ビルド基盤（CMake、静的/動的、CI/CD、3 OS）、ライセンス、グローバルアロケータ、共通エラーコード、共通ユーティリティ、Naos 導入、コーディング規約の整備. Dependencies: none
- [x] node-tree -- 値を木に持つノード、標準ノード種別とアクセサ、拡張ノード種別の登録、木の編集 API、走査. Dependencies: foundation
- [x] parser-core -- 構文非依存の 2 フェーズ（ブロック→インライン）パーサエンジン、構文拡張の登録 API、方言（拡張セット）定義. Dependencies: foundation, node-tree
- [x] html-renderer -- 木から HTML へのレンダリング、ノード種別ごとのレンダラフック. Dependencies: foundation, node-tree
- [x] commonmark -- CommonMark 構文一式を方言に属さない規則（`src/syntax/`）として実装、規則を集める CommonMark 方言プリセット（`src/preset/cmark_*`。当初は `src/cmark/`、2026-12-09 に `src/preset/` へ移動）、仕様適合テスト. Dependencies: parser-core, html-renderer
- [x] markdown-renderer -- 木から Markdown へのレンダリング、ノード種別ごとのレンダラフック、往復テスト. Dependencies: node-tree, commonmark, html-renderer
- [ ] gfm -- GFM の 5 つの拡張（テーブル、タスクリスト項目、取り消し線、拡張オートリンク、tagfilter）と入れ子の strong の規則（`src/syntax/`）とノード種別（`amark/syntax_node.h`）、HTML / Markdown 出力の結び付け（`src/syntax/syntax_html.c`、`syntax_markdown.c`、登録関数は `amark/syntax_html.h`、`amark/syntax_markdown.h`）、GFM 方言プリセットと HTML への簡易変換（`src/preset/gfm_*`、`amark/gfm.h`、`amark/gfm_html.h`）、GFM 仕様適合テスト（`tests/data/gfm/` に固定した cmark-gfm 0.29.0.gfm.14 の `test/spec.txt` の 672 例を除外なしで通す）. Dependencies: commonmark, html-renderer, markdown-renderer

## Phase 2: GFM

2026-12-06 の discovery で着手を決めた。同日の 2 回目の discovery で、準拠の基準を cmark-gfm 0.29.0.gfm.14（2026-11-18）の `test/spec.txt` に固定し、その 672 例すべて（cmark-gfm で `disabled` のタスクリストの 2 例を含む）を除外なしでテストで通すことを gfm の完了の条件にした。仕様の例は例ごとに指定された拡張だけを有効にして書かれているため、適合テストは例ごとに方言を組み立てる（全拡張を有効にすると、種類の付かない例のうち 10 個が仕様上一致しない）。詳細は `.kiro/specs/gfm/brief.md`。

- **Chosen**: GFM 方言 = CommonMark 0.31.2 の既存の規則 + GFM の 5 つの拡張の規則 + 入れ子の strong をまとめる HTML フック。新しい spec は `gfm` の 1 つで、既存モジュールの不足は各 spec の改訂として扱う
- **Why**: GFM 仕様（gfm.14 の `test/spec.txt`。中身は 0.29-gfm）の例 672 個を今の CommonMark 方言に通したところ、0.29 と 0.31.2 の違いで落ちる例は 0 個だった。拡張以外の不一致 9 個はすべて入れ子の strong の HTML 出力の違いで、フックで対応できる。規則を二重に持たずに全例を通せる見込みである
- **Rejected alternatives**:
  - CommonMark 0.29 相当の規則（強調、生 HTML、HTML ブロック）を用意して GFM プリセットで選ぶ: 方言の仕組みには素直に載るが、GFM 仕様の例では検証できず、利点が端の入力に限られる。今回は見送り、Future Phases に残す
  - 拡張ごと、または規則とプリセットで spec を分ける: 共有部品の変更の調整が増え、適合テストによる不具合の発見が遅れる

### Existing Spec Updates

gfm の設計（2026-12-06）で要否と形を確定し、gfm の実装で行った。詳細は `.kiro/specs/gfm/design.md` の「Cross-Spec Change Note」。各 spec の requirements.md・design.md に反映済み。

- [x] markdown-renderer -- 公開 API を 4 つ追加した: テキストのエスケープの追加（R-M1。`~`、URL の接頭辞、区切り行に見える行）、範囲付きのバイトのエスケープ（R-M2。セルの中の `|`）、出力を 1 行に収める範囲（R-M3。セル）、種別を強調の独立したスコープにする設定（R-M4。取り消し線の中の強調。gfm の 3.4 のレビューで追加）。gfm の往復テスト（5.2）で、組み込みの出力の判定を 2 つ改めた（登録したエスケープの対象の文字で始まる text の前の soft break を折り返し候補にしない。フックを持つ葉の直後の line break をバックスラッシュの形式にし、HTML block の開始を避ける判定でフックを持つインラインの種別の端を越える）。requirements.md の 8.3 の括弧の例外に soft break を足した。区切りの出力計画の公開は行わない. Dependencies: none
- [x] commonmark -- flanking の計算を共有部品 `amark_syntax_flanking` へ移した。`amark/syntax.h` と `syntax_internal.h` に GFM の規則と走査を追記した。テスト補助 `test_spec_examples` が例の種類を読む。共有部品は公開しない. Dependencies: none
- [x] node-tree -- 改訂不要（タスクリスト項目は段落の先頭の拡張インラインノードで表す）
- [x] parser-core -- API と挙動の改訂は不要（テーブルは LAZY なしの INLINE のブロックにして、他のブロックの開始で終える。メールアドレスのオートリンクは後処理で作る）。`inline_syntax.h` の先頭のコメントと design.md の線形性の契約の例（取り消し線の分類）を、gfm の取り消し線（長さ 2 だけ、分類 1 つ）と食い違わない一般の例に直した

### Direct Implementation Candidates

- [x] spec-example-kinds -- `tests/support/test_spec_examples` を種類付きの例（`example table` など）と `example disabled` の例に対応させた。テスト補助だけの変更で、gfm のタスク 1.1 で行った

## Future Phases

- cmark-0.29-rules -- CommonMark 0.29 相当の規則（記号を句読点に含めない強調、0.29 の HTML コメントと宣言、0.29 の HTML ブロックのタグ一覧）を別の規則として足し、cmark-gfm と同じ挙動の方言を組めるようにする。cmark-gfm の出力との突き合わせが要る. Dependencies: gfm
- gfm-implementation-tests -- cmark-gfm 0.29.0.gfm.14 の `test/` にある仕様以外のテスト（`extensions.txt`、`regression.txt`、`smart_punct.txt`、`--table-prefer-style-attributes` と `--full-info-string` のテスト、病的入力のテスト）への準拠。`mailto:` / `xmpp:` のオートリンク、smart punctuation、2 つの出力オプションを足す。脚注を要する例は github-extras の脚注に依存する. Dependencies: gfm, github-extras（脚注）
- github-extras -- GFM 仕様にない github.com の機能（脚注、アラート、数式、絵文字など）. Dependencies: gfm
