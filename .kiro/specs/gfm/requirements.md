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

GFM 方言は「CommonMark 0.31.2 の既存の規則 + GFM の拡張の規則 + 入れ子の strong を 1 つにまとめる HTML 出力」で作る。規則は `src/syntax/` と `amark/syntax.h` に、プリセットは `src/preset/` に置き、`parser-core` の公開拡張 API だけを使う。既存モジュールの不足（markdown-renderer のエスケープとデリミタの拡張 API、タスクリストの状態の表現、テーブルの終了条件、flanking 判定の共有など）は裏口を作らず、該当 spec の改訂として扱う。`test/spec.txt` は手を加えずに `tests/data/` に置き、タグ・コミット・SHA-256 を記録して版を固定する（CC-BY-SA 4.0、`THIRD_PARTY_NOTICES.md` に追記）。

対象外: CommonMark 0.29 相当の規則、GFM 仕様にない github.com の機能（脚注、アラート、数式、絵文字など）、gfm.14 の `test/` にある仕様以外のテスト（`extensions.txt`、`regression.txt`、`smart_punct.txt`、オプションのテストなど）とそれらが求める機能（`mailto:` / `xmpp:` のオートリンク、smart punctuation、出力オプション）、tagfilter 以上の HTML サニタイズ。詳細は `brief.md` を参照。

## Introduction
本仕様は Amark の GFM 方言（gfm）を定義する。対象は、GitHub Flavored Markdown 仕様の 5 つの拡張（テーブル、タスクリスト項目、取り消し線、拡張オートリンク、tagfilter）を特定の方言に属さない取り外し可能な規則として提供すること、それらと CommonMark 0.31.2 の規則を集めた GFM 方言プリセットと簡易 API、拡張のノードの HTML 出力と Markdown 出力、固定した版の GFM 仕様の例による適合テスト、病的な入力に対する計算量の保証である。

準拠の基準は cmark-gfm 0.29.0.gfm.14 の `test/spec.txt`（以下「GFM 仕様」。中身は GFM 仕様 0.29-gfm、例は 672 個）とする。本仕様でいう「GFM に完全準拠」とは、この 672 個の例が除外なしですべて、例ごとに仕様が指定する拡張を有効にした方言で、例に書かれた期待 HTML と一致することである（仕様の例は、種類の付かない例を拡張なしで、種類付きの例をその拡張だけを有効にして書かれている。全拡張を有効にすると、種類の付かない例のうち 10 個は仕様上の期待と一致しない。例: `http://example.com` をリンクにしない例）。

## Boundary Context
- **In scope**: テーブル、タスクリスト項目、取り消し線、拡張オートリンク（`www.`、`http://`、`https://`、`ftp://`、メールアドレス）、tagfilter の各規則。テーブルと取り消し線のノード種別、タスクリスト項目のチェック状態の表現。それらの HTML 出力と Markdown 出力。入れ子の strong を 1 つにまとめる GFM の HTML 出力。規則の単位での方言への追加と取り外し、GFM 方言プリセット、Markdown テキストから HTML を得る簡易 API。GFM 仕様の 672 例の適合テスト、往復テスト、病的入力のテスト
- **Out of scope**: CommonMark の規則の挙動の変更（GFM 方言でも 0.31.2 のまま。CommonMark 0.29 相当の規則は作らない）。GFM 仕様にない github.com の機能（脚注、アラート、数式、絵文字、見出しのアンカー、メンション）。cmark-gfm の `test/` にある仕様以外のテスト（`extensions.txt`、`regression.txt`、`smart_punct.txt`、オプションのテストなど）への準拠と、それらだけが求める機能（`mailto:` / `xmpp:` で始まる拡張オートリンク、1 個の `~` による取り消し線、smart punctuation、`--table-prefer-style-attributes`、`--full-info-string`）。tagfilter 以上の HTML のサニタイズ。パーサエンジン、木、レンダラの機構そのもの
- **Adjacent expectations**: 規則は parser-core の公開拡張 API、node-tree の種別登録、html-renderer と markdown-renderer の公開フックだけで実装する。それらに不足があれば該当 spec の改訂として扱い、裏口を作らない。CommonMark の規則と共有部品は commonmark のものをそのまま使う。エラーコード・アロケータ・文字列の所有権は foundation の規約に従う
- **仕様の解釈の優先順位**: (1) GFM 仕様の例の期待 HTML、(2) GFM 仕様の文章、(3) 仕様に記述がない挙動に限り cmark-gfm 0.29.0.gfm.14 の実装の挙動。仕様の例または文章と cmark-gfm の実装が食い違う箇所では仕様に合わせる（例: 取り消し線は 2 個の `~` だけ、タスクリストの `<input>` は仕様の例の書き方）

## Requirements

### Requirement 1: 拡張単位の規則
**Objective:** As a 方言を組み立てる利用者, I want GFM の各拡張を、どの方言の一部かを意識せずに個別の規則として方言に加えたり外したりしたい, so that CommonMark にテーブルだけを足した方言や、拡張オートリンクのない GFM のような用途に合った方言を作れる

#### Acceptance Criteria
1. The GFM Module shall 次の 5 つの単位を、それぞれ規則ごとの公開関数で、方言プリセットを介さずに独立した拡張として生成できるようにする: テーブル、タスクリスト項目、取り消し線、拡張オートリンク、tagfilter
2. The GFM Module shall 各規則の拡張名を、方言の名前を含まない固定の名前として公開ヘッダの定数で提供し、利用者がその名前で方言から取り外せるようにする
3. If 規則の生成関数に出力先として空ポインタが渡される, the GFM Module shall 拡張を生成せず不正な引数のエラーを返す
4. Where 方言がある規則を含まない, the GFM Module shall その拡張の記法を、その拡張が存在しない場合の残りの規則で解釈する（例: テーブルがなければ `|` を含む行を段落のテキストとして扱う）
5. When 利用者が CommonMark 方言に GFM の規則の一部だけを追加する, the GFM Module shall 追加された規則の記法だけを拡張として解釈し、それ以外の入力を CommonMark 方言と同一の木にする
6. The GFM Module shall 規則の構文とノード種別を規則の拡張で提供し、規則の HTML 出力と Markdown 出力をレンダラごとの登録関数で提供し、利用者が規則を方言に加えてレンダラごとに登録関数を 1 回呼ぶだけで、方言に入っている規則の分の解析と両方の出力が揃うようにする
7. The GFM Module shall 各規則を、ライブラリ外の拡張と同じ公開 API だけで提供する

### Requirement 2: GFM 方言プリセットと簡易 API
**Objective:** As a ライブラリ利用者, I want 1 回の呼び出しで GFM 方言を得て、Markdown テキストから HTML を得たい, so that 規則の一覧を知らなくても GFM としてパース・変換できる

#### Acceptance Criteria
1. When 利用者が GFM 方言の生成を要求する, the GFM Module shall CommonMark 方言プリセットのすべての規則と GFM の 5 つの規則と入れ子の strong をまとめる HTML 出力を含む、まだ凍結されていない方言を返す
2. When 利用者が生成した方言から規則の拡張名を指定して取り外す, the GFM Module shall 残りの規則だけで解析・出力される方言にする
3. While 生成した方言がまだ凍結されていない, the GFM Module shall 利用者がその方言に他の拡張を追加できるようにする
4. When 利用者が生成した GFM 方言を保持して parser-core の通常のパースを行う, the GFM Module shall 拡張のノードを含む文書が得られるようにし、その文書を方言の破棄まで有効とする（方言を内部で破棄する簡易パースは提供しない。拡張のノード種別は方言が所有し、文書は方言より先に破棄する規約のため）
5. When 利用者が入力全体と HTML の出力設定を指定して HTML への簡易変換を要求する, the GFM Module shall 全規則の GFM 方言で解析し、その設定と GFM の HTML 出力（拡張のノード、tagfilter、入れ子の strong）で変換した結果を出力先の末尾に追記する
6. When 解析オプションまたは HTML の出力設定が省略される, the GFM Module shall それぞれの既定値を使う（HTML は生 HTML と危険な URL を出力しない既定値）
7. If 必須の引数に空ポインタが渡される、または長さが 1 以上の入力に参照先がない, the GFM Module shall 何も変更せず不正な引数のエラーを返す
8. If 方言の生成または簡易 API の途中で失敗する, the GFM Module shall 方言も文書も返さず、出力先を呼び出し前の内容に保ち、確保したものをすべて解放してそのエラーを返す
9. When HTML への簡易変換と、GFM 方言による通常のパースに GFM の HTML 出力を登録したレンダラでの描画を組み合わせたものに、同じ入力と設定を与える, the GFM Module shall 同一の HTML を生成する
10. When 利用者が実行時に対象の版を問い合わせる, the GFM Module shall リンクされたライブラリが GFM の規則で従う GFM 仕様の版と、仕様に記述がない挙動の基準にした参照実装の版を、それぞれヘッダの版の定数と同じ表記の文字列で返す（土台の CommonMark の規則の版は CommonMark 方言の問い合わせで得られることをヘッダの文書に記す。2026-12-07 の改訂）

### Requirement 3: テーブル
**Objective:** As a ライブラリ利用者, I want パイプで区切った表を GFM 仕様のとおりに解釈してほしい, so that 表が行・セル・列の揃えを持つ木になる

#### Acceptance Criteria
1. When ヘッダ行の次の行が区切り行（各セルが 1 個以上の `-` と、省略可能な先頭・末尾の `:` だけからなる行）で、両者のセルの数が等しい, the GFM Module shall 表を開始し、ヘッダ行と、それに続く 0 個以上のデータ行を持つ表のノードを作る
2. If ヘッダ行と区切り行のセルの数が異なる, the GFM Module shall 表を作らず、それらの行を表の規則がない場合と同じに解釈する
3. The GFM Module shall 行をエスケープされていない `|` でセルに分け、行の先頭と末尾の `|` を省略可能とし、セルの内容の前後の空白を除く
4. When セルの中に `\|` がある, the GFM Module shall それをセルの区切りとせず、コードスパンや強調など他のインラインの中にある場合も含めて `|` という内容として扱う
5. The GFM Module shall 各セルの内容をインラインとして解析し、セルの中にブロックの構造を作らない
6. The GFM Module shall 区切り行の各セルの `:` の位置から列の揃え（なし、左、右、中央）を決め、列ごとに表のノードから取得できるようにする
7. When データ行のセルの数がヘッダ行より少ない, the GFM Module shall 不足分を空のセルで補う
8. When データ行のセルの数がヘッダ行より多い, the GFM Module shall 超過分のセルを捨てる
9. When 表の途中に空行、または他のブロックの構造の開始となる行が現れる, the GFM Module shall その行の前で表を終え、その行を表の外のブロックとして解釈する
10. When 表の途中に、空行でも他のブロックの開始でもない行が現れる, the GFM Module shall `|` を含まない行であってもそれをデータ行として扱う
11. The GFM Module shall 表、行、セルを拡張のノード種別として提供し、利用者が API で表の木を組み立て、行がヘッダ行かどうかと列の揃えを読み書きできるようにする

### Requirement 4: タスクリスト項目
**Objective:** As a ライブラリ利用者, I want リスト項目の先頭の `[ ]` と `[x]` をチェックボックスとして解釈してほしい, so that タスクリストの状態を木から読み書きできる

#### Acceptance Criteria
1. When リスト項目の最初のブロックが段落で、その先頭が省略可能なスペース、`[`、空白文字 1 個または `x` か `X`、`]` の並び（タスクリスト項目のマーカー）で、その後に 1 個以上の空白文字と他の内容が続く, the GFM Module shall そのリスト項目をタスクリスト項目とし、マーカーを段落のテキストから取り除く
2. When マーカーの括弧の中が空白文字である, the GFM Module shall その項目を未チェックとし、`x` または `X` であればチェック済みとする
3. If マーカーの形の並びがリスト項目の最初の段落の先頭以外にある、またはマーカーの後に空白文字が続かない, the GFM Module shall それをタスクリスト項目とせず、通常のテキストとして扱う
4. The GFM Module shall 箇条書きと番号付きのどちらのリストの項目でも、また任意の深さに入れ子になったリストの項目でも、タスクリスト項目を認識する
5. The GFM Module shall 利用者が木の上で、リスト項目がタスクリスト項目かどうかとチェック状態を読み書きできるようにする

### Requirement 5: 取り消し線
**Objective:** As a ライブラリ利用者, I want `~~` で囲んだテキストを取り消し線として解釈してほしい, so that 取り消したテキストが木の上で区別される

#### Acceptance Criteria
1. When ちょうど 2 個の `~` の並びで開かれ、ちょうど 2 個の `~` の並びで閉じられた範囲が同じ段落の中にある, the GFM Module shall その範囲の内容を子とする取り消し線のノードを作る
2. If 開きの `~~` に対応する閉じの `~~` が同じブロックの中にない, the GFM Module shall `~~` をテキストとして扱う
3. If `~` の並びの長さが 1 個、または 3 個以上である, the GFM Module shall その並びを取り消し線の開きにも閉じにも使わず、テキストとして扱う
4. The GFM Module shall 取り消し線の内容をインラインとして解析し、強調やリンクなど他のインラインと互いに入れ子にできるようにする
5. The GFM Module shall コードスパン、オートリンク、生 HTML の中の `~~` を取り消し線の記号として扱わない
6. The GFM Module shall 行の先頭の 3 個以上の `~` によるフェンスコードブロックの解釈を変えない
7. The GFM Module shall 取り消し線を拡張のノード種別として提供し、利用者が API で木に挿入できるようにする

### Requirement 6: 拡張オートリンク
**Objective:** As a ライブラリ利用者, I want `<` と `>` で囲まれていない URL とメールアドレスをリンクとして解釈してほしい, so that 本文に書かれた URL がそのままリンクになる

#### Acceptance Criteria
1. When 行の先頭、空白文字の後、または `*`、`_`、`~`、`(` の後に `www.` と有効なドメインが続く, the GFM Module shall 宛先が `http://` を前置した文字列、子が元の文字列のテキストであるリンクを作る
2. When 同じ位置に `http://`、`https://`、`ftp://` のいずれかと有効なドメインが続く, the GFM Module shall 宛先が元の文字列、子が元の文字列のテキストであるリンクを作る
3. The GFM Module shall 有効なドメインを、英数字、`_`、`-` からなる区間を `.` で区切ったもので、`.` を 1 個以上含み、最後の 2 つの区間に `_` を含まないものとする
4. The GFM Module shall 有効なドメインの後に続く、空白文字でも `<` でもない 0 個以上の文字をリンクに含め、`<` の直前でリンクを終える
5. When リンクの候補の末尾が `?`、`!`、`.`、`,`、`:`、`*`、`_`、`~` のいずれかである, the GFM Module shall 末尾のそれらの文字をリンクに含めない（途中にある場合は含める）
6. When リンクの候補の末尾が `)` で、候補全体の `)` の数が `(` の数より多い, the GFM Module shall 対応する `(` のない末尾の `)` をリンクに含めない
7. When リンクの候補の末尾が `;` で、その直前が `&` と 1 個以上の英数字の並びである, the GFM Module shall その `&` から `;` までをリンクに含めない
8. When テキストの中に、英数字、`.`、`-`、`_`、`+` の 1 個以上の並び、`@`、英数字、`-`、`_` からなる区間を `.` で区切った `.` を 1 個以上含む並び、がこの順に現れる, the GFM Module shall 宛先が `mailto:` を前置したアドレス、子がアドレスのテキストであるリンクを作る
9. When メールアドレスの候補の末尾が `.` である, the GFM Module shall その `.` をアドレスに含めずにリンクを作る
10. If メールアドレスの候補の末尾が `-` または `_` である, the GFM Module shall リンクを作らずテキストとして扱う
11. If 拡張オートリンクの条件を満たさない, the GFM Module shall その並びをテキストとして扱う
12. The GFM Module shall コードスパン、生 HTML、`<` と `>` で囲んだオートリンクの中、およびリンクのテキストの中に拡張オートリンクを作らない
13. The GFM Module shall 拡張オートリンクを node-tree の標準のリンクのノードとして作り、新しいノード種別を定義しない

### Requirement 7: tagfilter
**Objective:** As a GFM を HTML に変換する利用者, I want HTML の解釈を変えてしまうタグを無害化してほしい, so that 生 HTML を許可しても文書の残りの表示が壊れない

#### Acceptance Criteria
1. Where 方言が tagfilter を含み、HTML の出力設定が生 HTML を許可している, the GFM Module shall 生 HTML と HTML ブロックの出力の中の `title`、`textarea`、`style`、`xmp`、`iframe`、`noembed`、`noframes`、`script`、`plaintext` のタグの先頭の `<` を `&lt;` に置き換える
2. The GFM Module shall タグ名を大文字と小文字を区別せずに照合する
3. The GFM Module shall それ以外のタグと、タグ以外の内容を変更せずに出力する
4. While HTML の出力設定が生 HTML を許可していない, the GFM Module shall html-renderer の既定の扱い（生 HTML を出力しない）を変えない
5. The GFM Module shall tagfilter で木と Markdown 出力を変えない

### Requirement 8: HTML 出力
**Objective:** As a GFM を HTML に変換する利用者, I want 拡張のノードと GFM 固有の出力が GFM 仕様の例のとおりの HTML になってほしい, so that GFM 仕様に準拠した表示が得られる

#### Acceptance Criteria
1. When 表のノードを HTML に出力する, the GFM Module shall `<table>`、ヘッダ行を含む `<thead>`、データ行を含む `<tbody>`、行ごとの `<tr>`、ヘッダのセルの `<th>`、データのセルの `<td>` を GFM 仕様の例と同じ改行の位置で出力する
2. When 表にデータ行がない, the GFM Module shall `<tbody>` を出力しない
3. When 列に揃えが指定されている, the GFM Module shall その列の `<th>` と `<td>` に `align="left"`、`align="right"`、`align="center"` のいずれかの属性を付け、指定がなければ属性を付けない
4. When 取り消し線のノードを HTML に出力する, the GFM Module shall 内容を `<del>` と `</del>` で囲む
5. When 未チェックのタスクリスト項目を HTML に出力する, the GFM Module shall 項目の内容の先頭に `<input disabled="" type="checkbox">` とスペース 1 個を出力する
6. When チェック済みのタスクリスト項目を HTML に出力する, the GFM Module shall 項目の内容の先頭に `<input checked="" disabled="" type="checkbox">` とスペース 1 個を出力する
7. When strong のノードの親が strong である, the GFM Module shall 内側の strong の `<strong>` と `</strong>` を出力せず、内容だけを出力する（例: `****foo****` は `<strong>foo</strong>`）
8. Where 方言が入れ子の strong をまとめる HTML 出力を含まない, the GFM Module shall strong を html-renderer の既定どおりに出力する
9. The GFM Module shall 拡張のノードのセルと取り消し線の内容を、html-renderer の既定と同じエスケープと出力設定で出力する
10. The GFM Module shall 拡張のノードの HTML 出力を、利用者が html-renderer のフックで差し替えられるようにする

### Requirement 9: Markdown 出力と往復
**Objective:** As a 文書を木として書き換えて書き戻す利用者, I want 拡張のノードを GFM の記法の Markdown として出力したい, so that GFM の文書を編集して保存できる

#### Acceptance Criteria
1. When 表のノードを Markdown に出力する, the GFM Module shall ヘッダ行、列の揃えを表す区切り行、データ行を、各行の先頭と末尾に `|` を付けて出力する
2. When セルの内容に `|` が含まれる, the GFM Module shall 解析し直したときに同じセルの内容になるようにそれをエスケープして出力する
3. When セルの内容に改行（ソフト改行またはハード改行）が含まれる, the GFM Module shall 行が 1 行に収まり、解析し直したときに表が保たれる形で出力する
4. When 取り消し線のノードを Markdown に出力する, the GFM Module shall 内容を `~~` で囲んで出力する（`~~` で囲むと解析し直しても取り消し線にならない木では、代わりに `<del>` と `</del>` で囲んで出力する）
5. Where 方言が取り消し線を含む, the GFM Module shall テキストの中の `~` を、解析し直したときに取り消し線の記号として解釈されないように出力する
6. When タスクリスト項目を Markdown に出力する, the GFM Module shall 項目の内容の先頭に未チェックなら `[ ] `、チェック済みなら `[x] ` を出力する
7. Where 方言が拡張オートリンク、タスクリスト項目、またはテーブルを含む, the GFM Module shall テキストとして木にある URL 風の文字列（`www.`、`http://`、`https://`、`ftp://` で始まるもの）、段落の先頭のマーカー風の文字列、区切り行に見える行を、解析し直したときにテキストのままになるように出力する。メールアドレス風の文字列は対象外とする（拡張オートリンクのメールアドレスは解析後のテキストに対して認識されるため、記法では防げない。そのようなテキストは解析し直すとリンクになる）
8. When 拡張オートリンクで作られたリンクを Markdown に出力する, the GFM Module shall 解析し直したときに同じ宛先と同じ子を持つリンクになる記法で出力する
9. When GFM 仕様の各例の入力を、適合テストと同じ例ごとの方言で解析し、Markdown に出力し、その出力を同じ方言で解析し直す, the GFM Module shall markdown-renderer の往復の基準で最初の解析と同じ木を得られる出力にする
10. The GFM Module shall 拡張のノードの Markdown 出力を、利用者が markdown-renderer のフックで差し替えられるようにする

### Requirement 10: GFM 仕様適合
**Objective:** As a Amark の開発者, I want 固定した版の GFM 仕様の例がすべて通ることを自動で確かめたい, so that 「GFM に完全準拠」を機械的に保証し、逸脱を早期に検出できる

#### Acceptance Criteria
1. The GFM Module shall 対象とする GFM 仕様を cmark-gfm 0.29.0.gfm.14（コミット `7fe8904ee31fa24b772ae565c4908b1394850de6`）の `test/spec.txt`（SHA-256 `7d8e5814befec287ac116786d81ff14e0adc9b13295b4494649e995408fd871c`）に固定し、改変せず、ライセンス（CC BY-SA 4.0）と出典を示す表記とともにリポジトリのテスト側に保持する
2. When 適合テストが実行される, the GFM Test Suite shall 仕様のテキストから、種類の付かない例、種類付きの例（`example table`、`example strikethrough`、`example autolink`、`example tagfilter`）、`example disabled` の例をすべて抽出し（例中の `→` はタブに戻す）、抽出した例の数が 672 であることを確かめる
3. When 各例を検査する, the GFM Test Suite shall 種類の付かない例を「GFM 方言から 5 つの拡張の規則を外した方言」（CommonMark の規則と入れ子の strong をまとめる HTML 出力）で、種類付きの例をそれに種類が示す規則（`table`、`strikethrough`、`autolink`、`tagfilter`）を足した方言で、`example disabled` の例（タスクリスト項目の節の 2 個）をタスクリスト項目の規則を足した方言で解析し、生 HTML と危険な URL を許可した HTML の出力設定で変換した結果を、期待 HTML とバイト単位で比較する
4. The GFM Module shall 672 個のすべての例で、上の例ごとの方言により、例に書かれた期待 HTML と一致する出力を生成する
5. The GFM Test Suite shall 除外する例の一覧を持たず、`example disabled` の 2 個の例も他の例と同じに検査する
6. If ある例が一致しない, the GFM Test Suite shall 失敗とし、例の番号、節、入力、期待 HTML、実際の出力を報告する
7. When 各例の入力を 1 バイトずつ供給して解析する, the GFM Module shall 一括で解析した場合と同一の HTML を生成する
8. The GFM Module shall 例の抽出・比較・報告のためのコードをライブラリ本体に含めず、テスト側に置く
9. The GFM Module shall 仕様に記述がなく cmark-gfm 0.29.0.gfm.14 の実装の挙動に合わせた箇所と、仕様と実装が食い違い仕様に合わせた箇所を、設計の文書に一覧として記録する

### Requirement 11: CommonMark 方言との両立
**Objective:** As a CommonMark 方言の利用者, I want GFM の追加で CommonMark 方言の挙動が変わらないでほしい, so that 既存の利用を壊さずに GFM を使い始められる

#### Acceptance Criteria
1. The GFM Module shall CommonMark 方言プリセットに含まれる規則と、CommonMark 方言の解析結果・HTML 出力・Markdown 出力を変えない
2. When 本仕様のための既存モジュールの改訂の後に CommonMark の適合テストが実行される, the CommonMark Module shall CommonMark 0.31.2 の 652 個のすべての例で期待 HTML と一致する出力を生成する
3. The GFM Module shall GFM 方言の CommonMark の構文を、CommonMark 方言と同じ規則（0.31.2）で解釈する
4. When GFM の拡張の記法を含まない入力が GFM 方言で解析される, the GFM Module shall 入れ子の strong の HTML 出力を除き、CommonMark 方言と同一の木と HTML を生成する

### Requirement 12: 病的な入力
**Objective:** As a 信頼できない入力を扱う利用者, I want 悪意ある入力でも GFM 方言の解析と出力が入力長に対して線形に近い時間とメモリで終わってほしい, so that 外部から受け取った文書を安全に変換できる

#### Acceptance Criteria
1. The GFM Module shall 各規則の処理時間を、その規則が読み進めた入力の長さに比例させ、GFM 方言の解析全体を入力の長さに対して線形に近い時間で完了する
2. When 次の類型の入力が与えられる, the GFM Module shall それぞれを規定の時間内に解析し、規定の HTML を生成する: 大量の開きだけ・閉じだけの `~~`、長さの異なる `~` の並びの連続、列の多い表、行の多い表、ヘッダ行の候補と区切り行の候補が大量に続いて表にならない入力、`\|` の多いセル、`www.` や `http://` や `@` が大量に並びリンクにならない入力、非常に長いドメインやパスを持つ URL 風の文字列、括弧の多い URL、深く入れ子になったタスクリスト、tagfilter の対象のタグに似た `<` の大量の並び
3. When データ行の不足分のセルを補う, the GFM Module shall 補うセルの総数を入力の長さに比例する範囲に抑え、列の多いヘッダと大量の短い行の組み合わせで出力とメモリが入力の長さの 2 乗に比例して増えないようにする
4. The GFM Module shall 解析中に確保するメモリの総量を、入力の長さと作るノードの数に比例する範囲に収める
5. The GFM Module shall CommonMark 方言の病的入力テストの各類型を、GFM 方言でも規定の時間内に処理する

### Requirement 13: エラーと資源
**Objective:** As a ライブラリ利用者, I want 失敗が共通のエラーコードで報告され、失敗してもメモリが漏れないでほしい, so that ライブラリ全体で一貫したエラー処理が書ける

#### Acceptance Criteria
1. The GFM Module shall すべての失敗を foundation の共通エラーコードで返し、独自のエラー体系を作らない
2. The GFM Module shall すべての動的確保を foundation のグローバルアロケータ経由で行う
3. If 解析中、出力中、または方言・拡張の生成中にメモリの確保が失敗する, the GFM Module shall 確保失敗のエラーを返し、それまでに確保したものを漏らさない
4. If 利用者が API で組み立てた表の木が表の構造（表の子は行、行の子はセル、最初の行がヘッダ行）を満たさない, the GFM Module shall 未定義の動作を起こさず、node-tree と各レンダラの規約に従って挿入を拒否するかエラーを返す
5. The GFM Module shall 入力として妥当な UTF-8 を受け取った規則が木に置くすべての文字列を妥当な UTF-8 にする

### Requirement 14: 並行利用
**Objective:** As a マルチスレッドのアプリケーションの開発者, I want 同じ GFM 方言や簡易 API を複数のスレッドから使いたい, so that 変換を並列に行える

#### Acceptance Criteria
1. The GFM Module shall 可変のグローバル状態を持たない
2. While GFM の方言が凍結されている, the GFM Module shall その方言を使う異なるパーサを別々のスレッドから同時に使えるようにする
3. The GFM Module shall 簡易 API を、異なる入力と出力先に対して複数のスレッドから同時に呼べるようにする
