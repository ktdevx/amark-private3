# Brief: gfm

## Problem

Amark は CommonMark 方言しか持たない。GitHub などで書かれた Markdown はテーブル、取り消し線、タスクリスト、`<>` のない URL を普通に含むため、利用者は CommonMark 方言ではそれらを段落やテキストとしてしか扱えない。「拡張の組み合わせで CommonMark や GFM などの方言を表現する」という製品の約束も、2 つ目の方言がないので実証されていない。

## Current State

- `parser-core`、`node-tree`、`html-renderer`、`commonmark`、`markdown-renderer` は実装済み。CommonMark 方言（仕様 0.31.2）は仕様の例をすべて通す
- GFM の規則、ノード種別、出力、方言プリセットは存在しない
- 準拠の基準は cmark-gfm の最新リリース 0.29.0.gfm.14（2026-11-18、タグのコミット `7fe8904ee31fa24b772ae565c4908b1394850de6`）の `test/spec.txt` とする。中身は GFM 仕様 0.29-gfm（2019-04-06）で、例は 672 個。うち 2 個（タスクリスト）は cmark-gfm 側で `example disabled` と印が付き、cmark-gfm 自身のテストでは実行されない（cmark-gfm の実際の出力 `<input type="checkbox" disabled="" />` が仕様の期待値と違うため）
- gfm.14 の `test/spec.txt` を今の CommonMark 方言に通した結果（2026-12-06 に測定）:
  - 拡張以外の例 648 個のうち不一致は 9 個。すべて「入れ子の `<strong>` を 1 つにまとめる」という GFM の HTML 出力の違いによる（例: `****foo****` → `<strong>foo</strong>`）
  - CommonMark 0.29 と 0.31.2 の違いで落ちる例は 0 個
  - 拡張の例 24 個（テーブル 8、タスクリスト 2、取り消し線 2、拡張オートリンク 11、tagfilter 1）のうち 22 個が不一致（未実装のため）
- 参考: gfm.14 の `test/` には `spec.txt` のほかに、実装のテスト（`extensions.txt` 30 例、`regression.txt` 26 例、`smart_punct.txt` 16 例、オプション `--table-prefer-style-attributes` と `--full-info-string` のテスト、`pathological_tests.py` など）がある。`regression.txt` の拡張なしの 15 例は今の CommonMark 方言ですべて通る。これらは脚注、`mailto:` / `xmpp:` のオートリンク、smart punctuation、出力のオプションなど仕様にない機能を含むため、本 spec の準拠の対象にしない（「Scope」の Out を参照）
- 既存の API で書けることを確認したもの: 段落の末尾の行の引き取り（`amark_block_context_open_from_paragraph`）とセルごとのインライン対象（`amark_block_context_add_inline_target`）、デリミタ処理による取り消し線（`closer_class` と `match`）、後処理（`amark_postprocessor_t`）、標準種別への HTML フックと `amark_html_context_render_default`
- 既存のモジュールに足りないもの（「Existing Spec Touchpoints」を参照）

## Desired Outcome

- GFM の 5 つの拡張（テーブル、タスクリスト項目、取り消し線、拡張オートリンク、tagfilter）が、方言に属さない個別の規則として提供される
- それらと CommonMark の規則を集めた GFM 方言プリセットと簡易 API でパースできる
- gfm.14 の `test/spec.txt` の例 672 個が、除外なしですべてテストで通る（cmark-gfm で `disabled` のタスクリストの 2 個も含め、仕様に書かれた期待値と一致させる）。これを本 spec の「GFM に完全準拠」の定義とし、完了の条件にする
- 拡張のノードを HTML と Markdown の両方へ出力でき、Markdown 出力を GFM 方言で解析し直すと同じ木になる（往復）
- 個々の拡張を外した方言、CommonMark 方言に一部の拡張だけを足した方言を組み立てられる
- 病的な入力（大量の `~`、大量のセル、長い URL 風の文字列）で処理時間とメモリが爆発しない

## Approach

GFM 方言 = CommonMark 0.31.2 の既存の規則 + GFM の拡張の規則 + 入れ子の strong をまとめる HTML フック。

- 規則は `src/syntax/` に足し、`amark/syntax.h` に同じ命名（`amark_syntax_<rule>_create`、`AMARK_SYNTAX_<RULE>_NAME`）で公開する。`parser-core` の公開拡張 API だけを使う
- プリセットは `src/gfm/`（`amark/gfm.h` など）に置き、CommonMark プリセットと同じ形（規則の生成関数の表）で作る
- 1 つの拡張が「構文＋ノード種別＋HTML 出力＋Markdown 出力」をまとめて提供する形を、ライブラリ本体の最初の利用例として示す
- 既存モジュールの不足は裏口を作らず、該当 spec の改訂として直す
- 準拠の基準: cmark-gfm 0.29.0.gfm.14 の `test/spec.txt` を正とする。期待値の HTML は仕様の例に書かれたとおりとし、cmark-gfm の実装の出力が例と違う箇所（タスクリストの `<input>` の属性の順と閉じ方など）では仕様の例に合わせる
- 理由: 測定のとおり 0.31.2 の規則のままで GFM 仕様の全例を通せる見込みで、規則の二重管理が要らない

## Scope

- **In**:
  - テーブル: 規則、ノード種別（表・行・セル、列の揃え）、HTML 出力、Markdown 出力
  - 取り消し線: 規則、ノード種別、HTML 出力（`<del>`）、Markdown 出力
  - タスクリスト項目: 規則、チェック状態の表現、HTML 出力（`<input type="checkbox">`）、Markdown 出力
  - 拡張オートリンク: `www.`、`http://`、`https://`、メールアドレス（仕様 0.29-gfm の範囲）
  - tagfilter: HTML 出力時の 9 つのタグの無害化
  - 入れ子の strong を 1 つにまとめる HTML 出力（GFM 方言の HTML 出力の設定として）
  - GFM 方言プリセット、簡易パース API、HTML への簡易変換 API
  - GFM 仕様適合テスト: gfm.14 の `test/spec.txt` をそのまま `tests/data/` に置き（タグ、コミット、SHA-256 `7d8e5814befec287ac116786d81ff14e0adc9b13295b4494649e995408fd871c` を記録して固定）、672 個すべてを実行する。`example table` などの種類付きの例と `example disabled` の例の抽出を含む。除外の一覧は持たない
  - 往復テスト、病的入力テスト
- **Out**:
  - CommonMark 0.29 相当の規則（強調、生 HTML、HTML ブロックの 0.29 版）。GFM 仕様の例では検証できないため今回は作らない。必要になれば同じ形の別の規則として後から足す
  - GFM 仕様にない github.com の機能: 脚注、アラート（`> [!NOTE]`）、数式、絵文字、見出しのアンカー、メンション
  - gfm.14 の `test/` にある仕様以外のテスト（`extensions.txt`、`regression.txt`、`smart_punct.txt`、オプションのテスト、`pathological_tests.py`、`entity_tests.py`、`roundtrip_tests.py`）への準拠。それらが求める脚注、`mailto:` / `xmpp:` のオートリンク、smart punctuation、`--table-prefer-style-attributes`、`--full-info-string` も対象外（Future Phases の gfm-implementation-tests と github-extras で扱う）
  - HTML のサニタイズ（tagfilter 以上のもの）

## Boundary Candidates

- テーブル（ブロックの規則、ノード種別、両レンダラの出力）
- 取り消し線（インラインの規則、ノード種別、両レンダラの出力）
- タスクリスト項目（検出、状態の表現、両レンダラの出力）
- 拡張オートリンク（検出と境界の規則。ノードは標準の link を使う想定）
- HTML 出力だけの差分（tagfilter、入れ子の strong）
- GFM 方言プリセットと簡易 API
- GFM 仕様適合テスト基盤（種類付きの例と `disabled` の例の抽出）

## Out of Boundary

- エンジン本体、木、レンダラの機構そのもの（不足は各 spec の改訂で扱い、本 spec は利用者に徹する）
- CommonMark の規則の挙動の変更（GFM 方言でも 0.31.2 のまま）
- GFM 仕様の例と cmark-gfm の実装が食い違う箇所での cmark-gfm への追従（gfm.14 の `test/spec.txt` の例を正とする。既知の食い違いはタスクリストの 2 例。ほかに見つかれば設計で記録する）

## Upstream / Downstream

- **Upstream**: commonmark（規則と共有部品）、parser-core、node-tree、html-renderer、markdown-renderer、foundation
- **Downstream**: 将来の 0.29 相当の規則、GitHub 固有の機能（脚注、アラートなど）、ライブラリ外の拡張の作者（本 spec が手本になる）

## Existing Spec Touchpoints

- **Extends**（設計で要否と形を確定する。確定したら該当 spec の要件・設計・実装を改訂する）:
  - markdown-renderer: 拡張がエスケープ対象の文字（`~`、テーブルのセル内の `|`）とデリミタの出力計画を足す公開 API がない（同 spec の design.md に gfm で追加する旨の記述がある）
  - node-tree: 標準の item はデータを持てず、list は拡張種別の項目を受け入れない。タスクリストのチェック状態を「item の値」にするなら改訂が要る。「段落の先頭の拡張インラインノード」にするなら不要
  - parser-core: RAW のブロックが継続している間は開始判定が走らない（`block_engine.c`）。テーブルを「他のブロックの開始で終える」には、INLINE のブロックとして作る回避か、エンジンの改訂が要る。メールアドレスのオートリンクをインライン構文で作るなら、保留テキストを巻き戻す API も要る（後処理で作るなら不要）
  - commonmark: 強調の left / right-flanking の判定が `syntax_emphasis.c` に閉じている。取り消し線と共有するなら `syntax_internal.h` へ移す。規則の層の共有部品を外部の拡張の作者に公開するかもここで判断する
  - テスト補助（`tests/support/test_spec_examples`）: `example` だけの行しか認識しない。種類付きの例（`example table` など）と `example disabled` の例を読めるようにする
- **Adjacent**: commonmark（リストの規則とタスクリスト、オートリンクの規則と拡張オートリンク、フェンスコードの `~~~` と取り消し線、優先順位の割り当て）、html-renderer（標準種別のフックの上書き）

## Constraints

- 規則は `parser-core` の公開拡張 API だけを使い、プリセットは規則の公開 API だけを使う
- 対象の版を cmark-gfm 0.29.0.gfm.14 の `test/spec.txt` に固定し、手を加えずに `tests/data/` に置く（ライセンスは CC-BY-SA 4.0。出典のタグとコミットを添えて `THIRD_PARTY_NOTICES.md` に追記する）。cmark-gfm の新しいリリースへの追従は、`test/spec.txt` が変わったときに本 spec の改訂として扱う
- テストのためだけのコードをライブラリ本体に入れない
- CommonMark 方言の挙動と適合テストの結果を変えない（共有部品の移動や既存 spec の改訂の後も 652 個の例が通る）
- C99、3 OS、静的・動的の両方、コーディング規約は steering に従う
