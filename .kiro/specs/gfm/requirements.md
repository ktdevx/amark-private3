# Requirements Document

## Project Description (Input)
Amark は CommonMark 方言しか持たない。GitHub などで書かれた Markdown はテーブル、取り消し線、タスクリスト、`<>` のない URL を普通に含むため、利用者は CommonMark 方言ではそれらを段落やテキストとしてしか扱えない。「拡張の組み合わせで CommonMark や GFM などの方言を表現する」という製品の約束も、2 つ目の方言がないので実証されていない。現在は `parser-core`、`node-tree`、`html-renderer`、`commonmark`、`markdown-renderer` が実装済みで、CommonMark 方言（仕様 0.31.2）は仕様の例をすべて通すが、GFM の規則、ノード種別、出力、方言プリセットは存在しない。

準拠の基準は cmark-gfm 0.29.0.gfm.14（2026-11-18、コミット `7fe8904ee31fa24b772ae565c4908b1394850de6`）の `test/spec.txt`（中身は GFM 仕様 0.29-gfm、例は 672 個）とする。ライブラリの利用者、方言を組み立てる利用者、ライブラリ外の拡張の作者のために、次の状態を実現する。

- GFM の 5 つの拡張（テーブル、タスクリスト項目、取り消し線、拡張オートリンク、tagfilter）が、方言に属さない個別の規則として提供される
- それらと CommonMark 0.31.2 の規則を集めた GFM 方言プリセットと簡易 API でパースし、HTML へ変換できる
- gfm.14 の `test/spec.txt` の例 672 個が、除外なしですべてテストで通る（cmark-gfm で `example disabled` のタスクリストの 2 個も含め、仕様に書かれた期待値と一致させる）。これを「GFM に完全準拠」の定義とし、完了の条件にする
- 拡張のノードを HTML と Markdown の両方へ出力でき、Markdown 出力を GFM 方言で解析し直すと同じ木になる（往復）
- 個々の拡張を外した方言、CommonMark 方言に一部の拡張だけを足した方言を組み立てられる
- 病的な入力（大量の `~`、大量のセル、長い URL 風の文字列）で処理時間とメモリが爆発しない

GFM 方言は「CommonMark 0.31.2 の既存の規則 + GFM の拡張の規則 + 入れ子の strong を 1 つにまとめる HTML 出力」で作る。規則は `src/syntax/` と `amark/syntax.h` に、プリセットは `src/gfm/` に置き、`parser-core` の公開拡張 API だけを使う。既存モジュールの不足（markdown-renderer のエスケープとデリミタの拡張 API、タスクリストの状態の表現、テーブルの終了条件、flanking 判定の共有など）は裏口を作らず、該当 spec の改訂として扱う。`test/spec.txt` は手を加えずに `tests/data/` に置き、タグ・コミット・SHA-256 を記録して版を固定する（CC-BY-SA 4.0、`THIRD_PARTY_NOTICES.md` に追記）。

対象外: CommonMark 0.29 相当の規則、GFM 仕様にない github.com の機能（脚注、アラート、数式、絵文字など）、gfm.14 の `test/` にある仕様以外のテスト（`extensions.txt`、`regression.txt`、`smart_punct.txt`、オプションのテストなど）とそれらが求める機能（`mailto:` / `xmpp:` のオートリンク、smart punctuation、出力オプション）、tagfilter 以上の HTML サニタイズ。詳細は `brief.md` を参照。

## Requirements
<!-- Will be generated in /kiro-spec-requirements phase -->
