# Research & Design Decisions: gfm

## Summary
- **Feature**: `gfm`
- **Discovery Scope**: Extension（既存の拡張 API・レンダラフックの上に規則とプリセットを足す。統合点の調査が中心）
- **Key Findings**:
  - GFM の 5 つの拡張の解析と HTML 出力は、parser-core・node-tree・html-renderer の公開 API を変えずに書ける。brief が懸念した parser-core と node-tree の改訂は不要である
  - Markdown 出力には markdown-renderer の公開 API の追加が 3 つ要る（テキストのエスケープの追加、範囲付きのバイトのエスケープ、1 行に収める範囲）
  - 仕様の例は「例ごとに指定された拡張だけ」を有効にして書かれている。全拡張を有効にすると、種類の付かない例のうち 10 個が仕様上の期待と一致しない。適合テストは例ごとに方言を組み立てる

## Research Log

### 基準の版と例の実行条件
- **Context**: 「gfm.14 の `test/spec.txt` の 672 例を除外なしで通す」の実行条件を確定する
- **Sources Consulted**: cmark-gfm 0.29.0.gfm.14（コミット `7fe8904ee31fa24b772ae565c4908b1394850de6`）の `test/spec.txt`、`test/spec_tests.py`、`test/cmark.py`、`test/CMakeLists.txt`。同タグをビルドした `cmark-gfm` での実測（2026-12-06）
- **Findings**:
  - 例の開始行は「32 個の `` ` `` + ` example`」に、空白区切りの語が 0 個以上続く。内訳: 語なし 648、`table` 8、`autolink` 11、`strikethrough` 2、`tagfilter` 1、`disabled` 2（タスクリスト項目の節）
  - `spec_tests.py` は、語をその例で有効にする拡張の一覧として扱い、`disabled` を含む例を実行しない。つまり種類の付かない例は拡張なし、種類付きの例はその拡張だけで実行される
  - cmark-gfm に全拡張を付けて全例を実行すると 670 例中 10 例が不一致（HTML ブロックの節の 5 例は tagfilter が `<script>` などを書き換えるため、オートリンクの節の 5 例は `http://example.com` や `foo@bar.example.com` がリンクになるため）。拡張なしでは種類付きの例だけが不一致
  - `disabled` の 2 例の期待値は `<input disabled="" type="checkbox">`。cmark-gfm の実際の出力は `<input type="checkbox" disabled="" />` で、仕様の例と一致しない
- **Implications**: 適合テストは例ごとに方言を作る（種類なし: 5 つの拡張を外した GFM 方言、種類付き: それに該当の規則を足す、`disabled`: タスクリスト項目を足す）。要件 10.3 をこの条件に修正した。この条件は、規則を個別に足し引きできること（要件 1）の検証も兼ねる

### 仕様に記述がない挙動（cmark-gfm gfm.14 の実測）
- **Context**: 解釈の優先順位（例 → 仕様の文章 → cmark-gfm の実装）の 3 番目を適用する箇所を確定する
- **Findings**（入力 → cmark-gfm の結果）:
  - 段落の直後の行から表が始まる（`para` / `| a | b |` / `| - | - |`）→ `para` は段落、その後の 2 行が表
  - 表の後の字下げ 4 以上の行 → 表を終えて字下げコード。`- x`、`# h`、`---` も表を終える
  - `a` / `-` → Setext 見出し。`a | b` / `- | -` → 段落とリスト（表にならない）。`a` / `:-` → 1 列の表
  - 引用の遅延継続の位置の区切り行（`> | a |` / `| - |`）→ 表にならない
  - 字下げ 4 以上のヘッダ行、字下げ 4 以上の区切り行 → 表にならない
  - `` | `\\|` x | `` → 1 つのセルで、コードスパンの内容は `\|`。`\` の直後の `|` は常に区切りにならず、その `\` 1 個だけが取り除かれる（`\\` を対として扱わない）
  - `WWW.a.b` → リンクにならない。`HTTP://a.b`、`Ftp://a.b` → リンク（スキームは大文字小文字を区別しない）。`www.a` → リンク
  - `[www.a.b]`、`"www.a.b"`、`xwww.a.b` → リンクにならない（直前の文字の条件）。`www\.a.b`、`&#119;ww.a.b` → リンクにならない
  - `a\@b.c` → メールアドレスのリンクになる（解析後のテキストに対して認識するため）。`[a@b.c](d)` → 内側はリンクにならない
  - `a@b.c@d.e` → `a@` の後に `b.c@d.e` のリンク
  - `- [x]`（マーカーだけ）→ タスクではない。`- [ ]a` → タスクではない。`- [x]<TAB>b`、`1. [ ] a` → タスク
  - `> - [x] q` → cmark-gfm ではタスクにならない（仕様の文章では「最初のブロックが段落であるリスト項目」なのでタスク。仕様に合わせる）
  - loose なリストのタスク → cmark-gfm は `<li><input ...> ` の後に `<p>`。仕様の文章は「マーカーをチェックボックスに置き換える」
  - `<title/>`、`</script>`、`<TITLE>`、行末の `<xmp` → 書き換える。`<titlex>` → 書き換えない
  - `**a **b** c**`、`__a **b** c__` → strong 1 つ。`***a** b*` → em の中の strong はそのまま
  - `~a~` → cmark-gfm は取り消し線にする（仕様の文章は 2 個の `~`。仕様に合わせる）。`~~ d ~~` → 取り消し線にならない（flanking）
- **Implications**: design.md の「仕様の解釈の記録」の表に、合わせた箇所と仕様を優先した箇所を載せる（要件 10.9）

### テーブルを parser-core の公開 API だけで書けるか
- **Context**: brief は「RAW のブロックが継続している間は開始判定が走らない」ことを懸念していた
- **Sources Consulted**: `include/amark/block_syntax.h`、`src/parser/block_engine.c`、`src/syntax/syntax_setext_heading.c`、`tests/support/test_syntax.c` の簡易テーブル
- **Findings**:
  - RAW では開始判定が走らない（`block_engine.c` の 1 行の処理）。INLINE のブロックでは継続判定の後に開始判定が走り、他のブロックが開くと葉であるテーブルは自動で閉じられる
  - `AMARK_BLOCK_FLAG_LAZY` を付けない INLINE の葉にすると、「空行または他のブロックの開始で終える。それ以外の行はすべて行として取り込む」がエンジンの変更なしで実現できる。遅延継続の位置では `amark_block_context_interrupts_paragraph` が偽なので表は始まらない（cmark-gfm と同じ）
  - `amark_block_context_open_from_paragraph(ctx, syntax, node, state, first_line)` に `first_line = 行数 - 1` を渡すと、段落の最後の行だけを引き取り、前の行は段落として残る
  - セルは finalize で `amark_block_context_add_inline_target(ctx, cell, content)` に登録する。内容は複製されるので、`\|` を `|` に戻した一時バッファを渡せる。INLINE のブロック自身もインライン対象になるため、最後に `amark_block_context_set_inline_content(ctx, 空)` を呼ぶ
  - 行とセルのノードは finalize でまとめて作る（行が自分の内容に入ったことを知らせるコールバックはない）。木は `amark_parser_finish` まで外に出ないので支障はない
- **Implications**: parser-core の改訂は不要。空セルの補完の上限は `continue_line` で数えて、超えたら継続しない（表を終える）

### インラインの規則（取り消し線、拡張オートリンク、タスクリスト項目）
- **Sources Consulted**: `include/amark/inline_syntax.h`、`include/amark/extension.h`、`src/parser/inline_delimiter.c`、`src/parser/inline_engine.c`、`src/parser/parser.c`、`src/syntax/syntax_emphasis.c`、`src/syntax/syntax_link.c`、`src/tree/node_kind.c`
- **Findings**:
  - デリミタ API では can_open / can_close を規則が計算して渡す。長さ 2 の並びだけを積み、それ以外の長さの並びはテキストとして丸ごと消費すれば「ちょうど 2 個」が書ける。包むノードは拡張のインライン種別でよい
  - flanking の計算は `syntax_emphasis.c` の中に閉じている。部品（`amark_syntax_char_before` / `amark_syntax_char_at`、`amark_unicode_is_punctuation` / `amark_unicode_is_whitespace`）は共有済み
  - インライン構文は内容全体と現在位置を読めるので、直前の文字の条件を定数時間で判定できる。`w` などをトリガーにしても線形を保てる
  - 保留テキストを巻き戻す API はない。メールアドレスは `@` より前を既に読み進めているため、インライン構文では作れない。後処理（`amark_postprocessor_t`）は隣接テキストの結合の後に呼ばれ、TEXT を分割してリンクにできる。LINK・CODE・HTML_INLINE の中は走査で避けられる
  - 標準の ITEM は値を持てず、LIST は標準の ITEM だけを受け入れる。ノードごとの汎用の属性はない
  - `[x] foo` は、`[x]: /url` の定義があるとリンクの規則でリンクになる。`[` をトリガーとし、リンクの規則（優先順位 10）より先に呼ばれるインライン構文にすれば、解析前の内容で判定できる。構文は `amark_inline_context_get_block` で段落を得て、親が ITEM で前の兄弟がないことを確かめられる
- **Implications**: タスクリストは「段落の先頭の拡張インラインノード（マーカー）」で表す。node-tree の改訂は不要

### レンダラとの結び付け
- **Sources Consulted**: `include/amark/html.h`、`include/amark/markdown.h`、`src/html/html_standard.c`、`src/markdown/markdown_escape.c`、`src/markdown/markdown_emphasis.c`、html-renderer と markdown-renderer の design.md
- **Findings**:
  - 拡張の記述子にレンダラフックの欄はない。両レンダラの設計は「両方に依存する拡張パッケージの側が、種別ハンドルを得て `set_hook` を呼ぶ登録関数を提供する」形を推奨している
  - HTML のフックは標準種別も上書きでき、`amark_html_context_render_default`、`amark_html_context_get_options`、`amark_node_get_parent` で、入れ子の strong と tagfilter を書ける。既定の出力をバッファに取る手段はないので、tagfilter は literal を自分で走査して書く
  - フックの `user_data` に描画ごとの可変の状態を置くと、レンダラの並行利用の保証を壊す。状態は木から導出する
  - Markdown レンダラは、標準種別にフックがあると組み込みの判断の多くを保守側に倒す。標準種別へのフックは避ける
  - Markdown のテキストのエスケープは固定で、`~` は行頭だけ、`|` は対象外。拡張が文字を足す口、コードスパンなど組み込みの出力に介入する口、セルの中で改行と折り返しを止める口がない
  - 往復テスト（`tests/markdown_roundtrip_test.c`）の基準は「元の木と解析し直した木の HTML がバイト単位で一致」と冪等性である
- **Implications**: 規則の層に「出力の結び付け」（`syntax_html.c`、`syntax_markdown.c`）を足す。markdown-renderer に公開 API を 3 つ追加する

## Architecture Pattern Evaluation

| Option | Description | Strengths | Risks / Limitations | Notes |
|--------|-------------|-----------|---------------------|-------|
| 規則 + 出力の結び付け + プリセット | 規則は `src/syntax/` に置き、レンダラへの登録関数を別のソースと公開ヘッダに分け、プリセットは規則を集めるだけ | 既存の層の向き（レンダラはパーサを知らない、規則のソースはレンダラを知らない）を保てる。利用者が組んだ方言でも 1 回の登録で出力が揃う | 公開ヘッダが 4 つ増える | 採用 |
| プリセットが出力を持つ | フックを `src/gfm/` に置く | ファイルが少ない | CommonMark にテーブルだけ足した方言で出力が得られない（要件 1.6 に反する） | 不採用 |
| 拡張の記述子にフックの欄を足す | parser-core がレンダラのフック型を知る | 登録が自動になる | パーサとレンダラの独立が崩れる。両レンダラの設計が明示的に避けた形 | 不採用 |

## Design Decisions

### Decision: テーブルは LAZY なしの INLINE の葉にする
- **Alternatives Considered**:
  1. RAW の葉にして `continue_line` で他の構文の開始を自前で判定する — 規則の重複。方言から外された規則や優先順位の上書きと食い違う
  2. parser-core に「RAW でも開始判定を走らせる」フラグを足す — 1 行の変更だが、既存 spec の改訂と再検証が要る
  3. LAZY なしの INLINE の葉 — 変更なし
- **Selected Approach**: 3
- **Trade-offs**: 表自身がインライン対象になるので finalize の最後に空の内容へ置き換える手順が要る。各行の先頭の空白は除かれる（表には無害）

### Decision: タスクリスト項目は段落の先頭のマーカーのノードで表す
- **Alternatives Considered**:
  1. node-tree の標準の item に状態を足す — node-tree の改訂。HTML と Markdown の両方で標準の item へのフックが要り、Markdown レンダラの組み込みの判断が保守側に倒れる
  2. 拡張のインライン種別 `task_list_marker` を段落の先頭の子にする — 既存 spec の変更なし。フックは拡張種別だけ
- **Selected Approach**: 2。項目の状態の読み書きは、項目を受け取る補助関数で提供する
- **Rationale**: 仕様の文章「マーカーはチェックボックスの要素に置き換えられる」とそのまま対応し、tight なリストで仕様の例の HTML（`<li><input ...> foo</li>`）になる
- **Trade-offs**: loose なリストでは `<p>` の中にチェックボックスが出る（cmark-gfm は `<p>` の前）。マーカーのノードは API で段落の先頭以外にも置ける（その場合もその位置にチェックボックスを出す）

### Decision: 拡張オートリンクは URL をインライン構文、メールアドレスを後処理で作る
- **Alternatives Considered**:
  1. すべて後処理 — URL の中の `*` や `_` が先に強調として消費される。エスケープした `www\.a.b` もリンクになる
  2. メールアドレスも英数字をトリガーとするインライン構文 — すべての英数字で構文が呼ばれ、`_` で強調と競合する。仕様の「テキストの中で認識する」とも合わない
  3. URL はインライン構文（トリガー `w`、`h`、`H`、`f`、`F`）、メールアドレスは後処理
- **Selected Approach**: 3（cmark-gfm と同じ分担）
- **Trade-offs**: メールアドレス風のテキストは Markdown の記法で保護できない（要件 9.7 で対象外とした）

### Decision: 列の揃えはセルの値にする
- **Context**: HTML のフックはセルごとに呼ばれ、描画ごとの状態を持てない。セルが自分の列番号を前の兄弟を数えて求めると、列の多い行で列数の 2 乗の時間になる
- **Selected Approach**: 揃えをセルのノードの値（確保なしの符号化）として持つ。解析時は区切り行の揃えをその列の全セルに設定する。表の列の揃えは「ヘッダ行の n 番目のセルの揃え」と定義し、表を受け取る補助関数で読み書きする
- **Trade-offs**: API で組んだ木ではデータ行のセルの揃えがヘッダと食い違いうる。HTML はセルの値を、Markdown は区切り行にヘッダの値を出す

### Decision: 取り消し線の Markdown 出力は区切りの計画に参加しない
- **Context**: markdown-renderer の設計は「区切り文字の計画を公開操作として追加する必要がある」と予告していた
- **Selected Approach**: フックが `~~` を書く。前後の文字から `~~` が解析し直せないと判断した場合（内容が空、内容の端が空白、隣が取り消し線、内容の端が句読点で外側が英数字、など）は `<del>` と `</del>` を生 HTML として書く。テキストの中の `~` はテキストのエスケープの追加（R-M1）で `\~` にする
- **Rationale**: テキスト以外のインラインの出力は句読点か空白で始まり終わるので、隣がテキストでなければ句読点として扱えば判定は保守的に正しい。計画の公開という大きな API を足さずに済む
- **Trade-offs**: 解析で作られない形の木（API で組んだもの）では `<del>` になり、解析し直すと生 HTML になる（HTML の表示は同じ）
- **Revision（3.4 のレビュー、R-M4）**: 取り消し線の内容の中の強調が、markdown-renderer の「フックを持つノードの中は優先記号だけで計画し検証しない」扱いで往復しなかった（`~~*a*_b_~~` が `~~*a**b*~~` になる。固定した入力のファジングで 200k 中 5055 件）。区切りの計画は引き続き公開せず、markdown-renderer に種別を強調のスコープにする設定（`amark_markdown_renderer_set_emphasis_scope`）を足し、取り消し線の種別を登録のときにスコープにする。内容の中の強調は link の内容と同じく独立して計画・検証され、内容の前後（`~~`、`<del>`、`</del>`）は句読点とみなす。パーサは取り消し線の内容を外側と同じ区切りのスタックで処理するので、外側で開いている強調の記号を計画で避ける。取り消し線自体は外側の計画では不透明なその他の出力のまま（`~~` は計画に参加しない）
- **Revision（3.4 の 3 回目のレビュー、R-M4）**: 外側の強調の計画が取り消し線をその他の文字（英数字と同じ）として数えていたため、強調が取り消し線を直接囲み外側が句読点の形（`*(_~~b~~_)*`、`*)_~~b~~_ c*`、`*._~~b~~_.*`）で、内側の `_` を開けない・閉じられないと誤って計画し `*(*~~b~~*)*` と書いて往復しなかった。フックの出力全体の最初と最後を ASCII の句読点とすることを利用者の義務に加え、外側の計画では強調のスコープの種別のノードを句読点の 1 文字として数えるようにした。これにより API で組んだ `a*~~b~~*c` の木も `&#97;*~~b~~*&#99;` と書かれて往復するので、仕様の解釈の記録の該当の行は削除した。長さ 60 以下の入力（取り消し線だけの方言と表を足した方言、折り返し幅 0 / 3 / 7、5〜6 の囲み方）のファジングで不一致がないことを確かめた
- **Revision（3.4 の 3 回目のレビューの後、`<del>` の条件）**: `<del>` にする条件が親の取り消し線だけを見ていたため、強調を挟んだ取り消し線の中の取り消し線（`~~_~~a*b*~~_~~`、手組みの del>em>del>em など）で、祖先の開きが区切りのスタックに残ったまま right-flanking でもある内側の開きがそれを閉じ、往復しなかった。条件をリンク・画像の内容の境界までのインラインの祖先に広げ、たどる深さを 32 段に制限した（上限に当たれば `<del>`）

### Decision: tagfilter と入れ子の strong は「出力だけの規則」にする
- **Selected Approach**: 構文もノード種別も持たない拡張（名前だけ）として方言に入れる。HTML の登録関数が、方言にその拡張があるときだけ標準種別（HTML_INLINE / HTML_BLOCK、STRONG）のフックを登録する
- **Rationale**: 取り外しを他の規則と同じ `amark_dialect_remove_extension` で表せる。レンダラの設定を方言の外に別に持たずに済む

### Decision: GFM の簡易パースを提供しない
- **Context**: `amark_cmark_parse` は方言を内部で破棄できる（文書が標準種別だけからなるため）。GFM の文書は方言が所有する拡張種別のノードを含む
- **Alternatives Considered**:
  1. node-tree に「文書に寿命を預ける資源」を足し、文書の破棄で方言を破棄する — node-tree の改訂。レンダラへの登録に方言が要るため、結局利用者に方言を見せる口も要る
  2. 提供しない。利用者は `amark_gfm_dialect_create` と `amark_parser_parse` を使い、方言を保持する
- **Selected Approach**: 2。HTML への簡易変換は内部で寿命を管理できるので提供する
- **Follow-up**: 需要があれば 1 を node-tree の改訂として別に検討する

### Synthesis（一般化・既存の利用・単純化）
- **一般化**: テーブルのセルの `|` とコードスパンの中の `|` は「範囲の中で出力されるバイトを一律にエスケープする」という 1 つの操作にまとめた。`~`、URL、区切り行は「テキストのエスケープの追加」の 1 つの口にまとめた
- **既存の利用**: flanking は commonmark の計算を共有部品へ移して使う。タグ名の照合、ドメインの走査は新規（既存の走査は `<` `>` で囲む形に依存している）
- **単純化**: parser-core と node-tree の改訂をやめた。列数の上限、表のノードのデータ、区切りの計画の公開、簡易パースを持たない

## Risks & Mitigations
- markdown-renderer の API 追加が既存の出力を変える — 追加の口を使わない限り出力が変わらないことを、既存の往復テスト（652 例 × 4 設定）で確かめる
- 全拡張を有効にした方言での往復の不一致 — 適合テストと同じ例ごとの方言に加え、全拡張の GFM 方言でも往復テストを実行し、不一致を記録する（メールアドレス風のテキストは既知の対象外）
- 空セルの補完による増幅 — 解析ごとの予算（65536 と、表の行として読んだバイト数の大きい方）を超えたら表を終える
- 仕様の例にない挙動の食い違い — cmark-gfm gfm.14 をビルドして、「仕様の解釈の記録」の各項目を単体テストの期待値として固定する

## References
- [cmark-gfm 0.29.0.gfm.14](https://github.com/github/cmark-gfm/tree/0.29.0.gfm.14) — `test/spec.txt`（基準）、`test/spec_tests.py`（例の実行条件）、`extensions/*.c`（仕様に記述がない挙動の参照）
- `.kiro/specs/parser-core/design.md`、`.kiro/specs/html-renderer/design.md`、`.kiro/specs/markdown-renderer/design.md` — 拡張とレンダラの結び付けの推奨形
