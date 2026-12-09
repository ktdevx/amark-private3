# Design Document: gfm

## Overview

**Purpose**: GitHub Flavored Markdown 仕様の 5 つの拡張（テーブル、タスクリスト項目、取り消し線、拡張オートリンク、tagfilter）と、入れ子の strong をまとめる HTML 出力を、方言に属さない 6 つの「規則」として提供する。規則の HTML 出力と Markdown 出力をレンダラへ登録する関数、CommonMark の 17 規則と合わせた GFM 方言プリセット、HTML への簡易変換を提供する。

**Users**: ライブラリ利用者は GFM 方言プリセットと簡易変換で GFM を HTML にする。方言を組み立てる利用者は規則を選んで方言を作り（例: CommonMark にテーブルだけ）、登録関数 1 回で出力を揃える。ライブラリ外の拡張の作者は、構文・ノード種別・両レンダラの出力を 1 つにまとめる手本として本仕様を参照する。

**Impact**: 規則 6 つと共有部品を `src/syntax/` に、プリセットを `src/preset/` に、公開ヘッダ 5 つ（`syntax_node.h`、`syntax_html.h`、`syntax_markdown.h`、`gfm.h`、`gfm_html.h`）を追加し、`amark/syntax.h` に規則を追記する。markdown-renderer に公開 API を 4 つ追加し（R-M4 は 3.4 のレビューで追加）、commonmark の flanking の計算を共有部品へ移す。parser-core は文書（`inline_syntax.h` のコメントの例）だけを直し、node-tree、html-renderer は変更しない。

### Goals
- cmark-gfm 0.29.0.gfm.14 の `test/spec.txt` の全 672 例が、例ごとに仕様が指定する拡張を有効にした方言で、期待 HTML とバイト単位で一致する（除外なし）
- 6 つの規則のどの部分集合でも方言を作れ、登録関数 1 回で HTML と Markdown の出力が揃う
- 仕様の全例で、Markdown 出力を解析し直した木が markdown-renderer の往復の基準を満たす
- CommonMark 方言の解析結果と出力を変えない（652 例が通り続ける）
- 病的な入力の各類型が、1 件あたり CPU 時間 5 秒以内で規定の HTML になる

### Non-Goals
- CommonMark 0.29 相当の規則、GFM 仕様にない github.com の機能（脚注、アラートなど）
- cmark-gfm の `test/` にある仕様以外のテストへの準拠と、それだけが求める機能（`mailto:` / `xmpp:` の拡張オートリンク、1 個の `~` の取り消し線、smart punctuation、出力オプション）
- 方言を内部で破棄する簡易パース（拡張のノード種別は方言が所有するため。research.md「GFM の簡易パースを提供しない」）
- Markdown への簡易変換、tagfilter 以上の HTML のサニタイズ

**用語**:
- **規則**: 特定の方言に属さない拡張。識別子は `amark_syntax_*`、拡張名は方言の接頭辞を付けない（commonmark の設計と同じ）
- **出力だけの規則**: 構文もノード種別も持たず、方言に入っていることで HTML 出力を変える規則（tagfilter、strong_merge）
- **出力の結び付け**: 方言に入っている規則の出力を、レンダラのフックとして登録する関数
- **GFM 仕様**: cmark-gfm 0.29.0.gfm.14 の `test/spec.txt`
- **例ごとの方言**: 種類の付かない例は「GFM 方言から 5 つの拡張の規則を外した方言」、種類付きの例はそれに種類が示す規則を足した方言、`example disabled` の例はタスクリスト項目を足した方言

## Boundary Commitments

### This Spec Owns
- 6 つの規則（`table`、`task_list_item`、`strikethrough`、`extended_autolink`、`tagfilter`、`strong_merge`）の記述子・拡張名・既定の優先順位・解析の挙動
- 拡張のノード種別（`table`、`table_row`、`table_cell`、`strikethrough`、`task_list_marker`）の定義、値、公開のアクセサ（`amark/syntax_node.h`）
- 規則の HTML 出力と Markdown 出力、そのレンダラへの登録関数（`amark/syntax_html.h`、`amark/syntax_markdown.h`）
- GFM 方言プリセットと HTML への簡易変換（`amark/gfm.h`、`amark/gfm_html.h`、`src/preset/gfm_*`）
- 規則が共有する非公開の走査（行のセル分割、区切り行、ドメインと URL の末尾、メールアドレス、tagfilter のタグ照合）
- 病的入力への規則側の対策（空セルの補完の予算、各走査の線形性）
- GFM 仕様のテキストの固定、適合テスト、往復テスト、病的入力テスト、仕様の解釈の記録

### Out of Boundary
- エンジンの行処理、デリミタとブラケットの汎用処理、後処理の呼び出し順（parser-core。使うだけ）
- 標準ノード種別と親子の規則（node-tree。変更しない）
- HTML のエスケープ、URL の符号化、標準種別の既定の出力（html-renderer。変更しない）
- Markdown のテキストのエスケープの表、行の書き出し、強調の区切りの計画（markdown-renderer。本仕様は「Cross-Spec Change Note」の 4 つの公開 API の追加（R-M1〜R-M4）と 5.2 の判定の改訂を依頼し、使うだけ）
- CommonMark の 17 規則の挙動（commonmark。flanking の計算の置き場所だけを移す）
- エラー列挙、アロケータ、バッファ（foundation）。共有の骨組みのファイルには追記だけを行う

### Allowed Dependencies
- foundation の公開ヘッダ: `export.h`、`error.h`、`memory.h`、`slice.h`、`utf8.h`、`buffer.h`
- node-tree の公開ヘッダ: `node.h`、`node_kind.h`、`node_iter.h`
- parser-core の公開ヘッダ: `parse_shared.h`、`block_syntax.h`、`inline_syntax.h`、`extension.h`、`dialect.h`、`parser.h`
- commonmark の `amark/syntax.h`（追記する）、非公開の `src/syntax/syntax_internal.h`（追記する）、`src/base/unicode_class.h`
- html-renderer の `amark/html.h`: `syntax_html.h`、`syntax_html.c`、`gfm_html.h`、`gfm_convert.c`、テストだけが include する
- markdown-renderer の `amark/markdown.h`: `syntax_markdown.h`、`syntax_markdown.c`、テストだけが include する
- 依存方向（左ほど下位。右から左への include のみ）: `上流の公開ヘッダ → syntax_internal.h（共有の走査） → 規則のソース（syntax_table.c など。レンダラのヘッダを include しない） → 出力の結び付け（syntax_html.c は html.h を、syntax_markdown.c は markdown.h を include する。互いを include しない） → gfm_dialect.c（amark/syntax.h だけ） → gfm_convert.c（gfm.h、syntax_html.h、html.h）`
- プリセットは `syntax_internal.h` を include しない。`src/preset/gfm_*` と `src/preset/cmark_*` は互いに依存しない（GFM のプリセットは CommonMark の 17 規則を自分の表に並べる）
- テストは公開ヘッダと `tests/support/` だけを include する。例外として、非公開の部品の単体テスト（flanking は `syntax_data_test.c`、TableScan は `syntax_table_test.c`、AutolinkScan は `syntax_extended_autolink_test.c`、タグの照合は `syntax_gfm_html_test.c`）は、commonmark の既存のテストと同じ方式で、部品のソース（`syntax_chars.c`、`syntax_table_scan.c`、`syntax_extended_autolink_scan.c`、`syntax_tagfilter_scan.c`）をテスト実行ファイルへ直接コンパイルし、`src/` を include パスに加えて `syntax/syntax_internal.h` を include する

### Revalidation Triggers
- 拡張名、ノード種別の名前、値の意味、既定の優先順位、アクセサの契約の変更（方言を組み立てる利用者、ライブラリ外のフック）
- parser-core の「INLINE のブロックが継続している間の開始判定」「`open_from_paragraph`」「`add_inline_target`」「後処理が隣接テキストの結合の後に呼ばれること」の変更（テーブル、拡張オートリンクを再検証）、デリミタの照合（`match`・`closer_class` の線形性の契約、can_open / can_close を規則が渡すこと）の変更（取り消し線を再検証）
- commonmark のリンクの規則の優先順位とトリガーの変更（タスクリスト項目は `[` で先に呼ばれることに依存）、強調の flanking の変更
- html-renderer の標準種別の既定の出力（item、paragraph の tight の扱い、html_block の改行）の変更（タスクリスト項目と tagfilter の出力を再検証）
- markdown-renderer のエスケープの表、強調の区切りの計画、R-M1〜R-M4 の意味、soft break の折り返し候補・line break の形式・HTML block の開始を避ける行の判定（5.2 の改訂）の変更（往復テストを再実行）
- GFM 仕様のテキストの差し替え（cmark-gfm の新しいリリースで `test/spec.txt` が変わったとき。本仕様の改訂として扱う。steering の tech.md「互換性の方針」により解析結果と出力の非互換な変更として扱い、`AMARK_GFM_SPEC_VERSION` / `AMARK_GFM_REFERENCE_VERSION` とその問い合わせ関数の値も変える）

## Architecture

### Existing Architecture Analysis
- 規則は `amark_extension_desc_t` の静的な記述子と `amark_syntax_<rule>_create` で提供し、プリセットは生成関数の表を順に呼ぶ（`src/preset/cmark_dialect.c`）。本仕様も同じ形にする
- 拡張とレンダラを結び付ける仕組みはなく、両レンダラの設計は「拡張パッケージの側が種別ハンドルを得て `set_hook` を呼ぶ登録関数を提供する」形を推奨している。本仕様がその最初の実装になる
- 文書は方言より先に破棄する規約がある（拡張種別のノードを含む場合）。フックを登録したレンダラも方言より先に破棄する
- レンダラのフックは描画ごとの状態を持てない（`user_data` はレンダラの寿命で共有される）。出力に必要な情報は木から導出する

### Architecture Pattern & Boundary Map

```mermaid
graph TB
    subgraph Upstream
        Parser[parser core]
        Tree[node tree]
        Html[html renderer]
        Md[markdown renderer]
    end
    subgraph Rules
        Scan[shared scans]
        Table[table]
        Task[task list item]
        Strike[strikethrough]
        Auto[extended autolink]
        Tag[tagfilter]
        Strong[strong merge]
        NodeApi[node accessors]
    end
    subgraph Binding
        HtmlReg[html register]
        MdReg[markdown register]
    end
    subgraph Preset
        Dialect[gfm dialect]
        Convert[gfm convert]
    end
    Table --> Scan
    Auto --> Scan
    Tag --> Scan
    Table --> Parser
    Task --> Parser
    Strike --> Parser
    Auto --> Parser
    NodeApi --> Tree
    HtmlReg --> Html
    HtmlReg --> NodeApi
    HtmlReg --> Scan
    MdReg --> Md
    MdReg --> NodeApi
    MdReg --> Scan
    Dialect --> Table
    Dialect --> Task
    Dialect --> Strike
    Dialect --> Auto
    Dialect --> Tag
    Dialect --> Strong
    Convert --> Dialect
    Convert --> HtmlReg
```

**Key Decisions**:
- 規則のソースはレンダラを知らない。出力は「出力の結び付け」の 2 つのソースに集め、HTML 用と Markdown 用は互いを知らない。HTML だけを使う利用者の静的リンクに Markdown レンダラが入らない
- 登録関数は方言を受け取り、方言に入っている規則の分だけフックを登録する。入っていない規則は飛ばす
- 出力だけの規則は、名前だけの拡張として方言に入れる。取り外しは他の規則と同じ操作になる
- プリセットは構文のロジックを持たない

### Technology Stack

| Layer | Choice / Version | Role in Feature | Notes |
|-------|------------------|-----------------|-------|
| 言語 | C99 | 規則、結び付け、プリセット | 新しい依存なし |
| テスト | Naos v0.4.0 | 適合・往復・病的入力・単体 | 既存と同じ |
| テストデータ | cmark-gfm 0.29.0.gfm.14 `test/spec.txt` | 適合と往復の基準 | CC BY-SA 4.0。改変しない |
| 参照実装 | cmark-gfm 0.29.0.gfm.14 | 仕様に記述がない挙動の確認（開発時だけ） | リポジトリに含めない |

## File Structure Plan

### Directory Structure
```
include/amark/
├── syntax_node.h            # 新規: 拡張のノード種別の名前の定数とアクセサ（表、セル、タスクのマーカー）
├── syntax_html.h            # 新規: amark_syntax_html_register
├── syntax_markdown.h        # 新規: amark_syntax_markdown_register
├── gfm.h                    # 新規: AMARK_GFM_SPEC_VERSION、amark_gfm_dialect_create
└── gfm_html.h               # 新規: amark_gfm_convert_to_html
src/syntax/
├── syntax_table.c               # テーブルの規則（種別 3 つ、ブロック構文、解析ごとの状態、アクセサ）
├── syntax_table_scan.c          # 行のセル分割、区切り行の判定、\| の復元（テーブルの規則が使う）
├── syntax_task_list_item.c      # マーカーの種別、インライン構文、アクセサ
├── syntax_strikethrough.c       # 取り消し線の種別、デリミタの処理器
├── syntax_extended_autolink.c   # URL のインライン構文、メールアドレスの後処理
├── syntax_extended_autolink_scan.c # ドメイン、URL の末尾の検証、メールアドレスの走査
├── syntax_tagfilter.c           # 出力だけの規則 tagfilter
├── syntax_tagfilter_scan.c      # タグの照合（公開関数を定義しない。単体テストへ直接コンパイルする）
├── syntax_strong_merge.c        # 出力だけの規則 strong_merge
├── syntax_html.c                # HTML のフックと登録関数
└── syntax_markdown.c            # Markdown のフック、テキストのエスケープ、登録関数
src/preset/
├── gfm_dialect.c            # 23 個の規則の表と amark_gfm_dialect_create
└── gfm_convert.c            # amark_gfm_convert_to_html
tests/
├── data/gfm/
│   ├── spec-0.29.0.gfm.14.txt   # cmark-gfm の test/spec.txt（改変しない）
│   └── LICENSE.txt              # 出典、コミット、SHA-256、ライセンス
├── support/test_gfm.{h,c}       # 例ごとの方言、登録済みレンダラ、HTML への変換の補助
├── syntax_table_test.c
├── syntax_task_list_item_test.c
├── syntax_strikethrough_test.c
├── syntax_extended_autolink_test.c
├── syntax_gfm_html_test.c       # HTML のフック（表、取り消し線、マーカー、tagfilter、strong_merge）
├── syntax_gfm_markdown_test.c   # Markdown のフックとエスケープ
├── gfm_dialect_test.c           # プリセット、規則の足し引き、簡易変換、失敗注入、並行利用
├── gfm_spec_test.c              # 適合テスト（672 例）
├── gfm_roundtrip_test.c         # 往復テスト
└── gfm_pathological_test.c      # 病的入力
```

### Modified Files
- `include/amark/syntax.h`（commonmark 所有）— 6 つの生成関数と拡張名の定数、先頭の表に行を追記
- `src/syntax/syntax_internal.h`（commonmark 所有）— `amark_syntax_flanking` と本仕様の共有の走査の宣言を追記
- `src/syntax/syntax_chars.c`、`src/syntax/syntax_emphasis.c`（commonmark 所有）— flanking の計算を `syntax_chars.c` へ移し、強調はそれを呼ぶ
- `include/amark/markdown.h`、`src/markdown/markdown_renderer.c`、`markdown_context.c`、`markdown_escape.c`、`markdown_inline.c`、`markdown_writer.c`、`markdown_block.c`、`markdown_emphasis.c`、`markdown_internal.h`（markdown-renderer 所有）— R-M1〜R-M3。R-M4 は `markdown.h`、`markdown_renderer.c`、`markdown_emphasis.c`、`markdown_internal.h`。5.2 の判定の改訂は `markdown_emphasis.c`、`markdown_inline.c`
- `tests/markdown_hook_test.c`（markdown-renderer 所有）— R-M1〜R-M4 と 5.2 の判定の改訂のテストを追記
- `tests/syntax_data_test.c`（commonmark 所有）— `amark_syntax_flanking` の単体テストを追記
- `tests/support/test_spec_examples.{h,c}`、`tests/test_spec_examples_test.c`（commonmark 所有）— 開始行の語（種類）を読む
- `include/amark/amark.h`、`src/CMakeLists.txt`、`tests/CMakeLists.txt`、`tests/cxx_header_test.cpp`（foundation 所有、追記専用）— `gfm` のブロックを末尾に追記
- `THIRD_PARTY_NOTICES.md` — 「4. GitHub Flavored Markdown Spec（テストデータ）」を追記
- `include/amark/inline_syntax.h`（parser-core 所有）— 先頭のコメントの線形性の契約の例を、本仕様の取り消し線と食い違わない一般の例に書き直す（文書だけ）
- `.kiro/steering/structure.md` — `src/preset/gfm_*`、出力の結び付け、`tests/data/gfm/` を追記。`.kiro/steering/tech.md`・`product.md` — GFM 方言と適合テストを追記。`.kiro/steering/roadmap.md` — Existing Spec Updates を結果に合わせる
- `.kiro/specs/markdown-renderer/` と `.kiro/specs/commonmark/` の requirements.md・design.md — 改訂内容を反映。`.kiro/specs/parser-core/design.md` — 線形性の契約の例を `inline_syntax.h` と同じく直す

## System Flows

### テーブルの開始から確定まで

```mermaid
sequenceDiagram
    participant Engine as block engine
    participant Table as table syntax
    participant Inline as inline engine
    Engine->>Table: start on delimiter row candidate
    Table->>Engine: interrupts paragraph and get paragraph
    Table->>Table: compare header cells with delimiter cells
    Table->>Engine: open from paragraph last line
    loop each following line
        Engine->>Table: continue line
        Table-->>Engine: no on blank or budget exceeded else yes
        Engine->>Engine: run block starts of other syntaxes
    end
    Engine->>Table: finalize with collected lines
    Table->>Table: split lines and create rows and cells
    Table->>Engine: add inline target per cell
    Table->>Engine: set own inline content empty
    Engine->>Inline: parse each cell
```

- 他の構文がその行でブロックを開くと、エンジンは葉である表を閉じる（finalize はその時点で呼ばれる）。どの構文も開かなければ、その行は `|` の有無にかかわらず表の内容に追加される
- 行とセルのノードは finalize でまとめて作る

### 簡易変換

```mermaid
sequenceDiagram
    participant User
    participant Convert as gfm convert
    participant Dialect as gfm dialect
    participant Parser
    participant Renderer as html renderer
    User->>Convert: convert to html
    Convert->>Dialect: create with 23 rules
    Convert->>Parser: parse
    Convert->>Renderer: create
    Convert->>Renderer: syntax html register with dialect
    Convert->>Renderer: render into out
    Convert->>Renderer: destroy
    Convert->>Parser: destroy document
    Convert->>Dialect: destroy
    Convert-->>User: error code
```

- 破棄の順はレンダラ、文書、方言。どの段階で失敗しても、それまでに作ったものを同じ順で破棄する。`out` の巻き戻しは `amark_html_renderer_render` が行う

## Requirements Traceability

| Requirement | Summary | Components | Interfaces |
|-------------|---------|------------|------------|
| 1.1, 1.2, 1.3, 1.7 | 規則の生成関数、拡張名、引数の検査、公開 API だけ | SyntaxPublicHeader、各規則 | `amark_syntax_<rule>_create`、`AMARK_SYNTAX_<RULE>_NAME` |
| 1.4, 1.5 | 規則のない方言、一部だけ足した方言 | 各規則、GfmDialect | 記述子（他の規則に依存しない） |
| 1.6 | 構文・種別・両出力をまとめて提供 | HtmlBinding、MarkdownBinding | `amark_syntax_html_register`、`amark_syntax_markdown_register` |
| 2.1, 2.2, 2.3 | プリセットの生成、取り外し、追加 | GfmDialect | `amark_gfm_dialect_create` |
| 2.4 | 方言を保持した通常のパース | GfmDialect | `amark_parser_parse`（parser-core） |
| 2.5, 2.6, 2.7, 2.8, 2.9 | HTML への簡易変換 | GfmConvert | `amark_gfm_convert_to_html` |
| 2.10 | 版の実行時の問い合わせ | GfmPublicHeader, GfmDialect | `amark_gfm_spec_version`、`amark_gfm_reference_version` |
| 3.1, 3.2, 3.9, 3.10 | 表の開始、不成立、終了、行の取り込み | TableRule | ブロック構文 `table` |
| 3.3, 3.4, 3.5, 3.7, 3.8 | セルの分割、`\|`、インライン、補完と切り捨て | TableRule、TableScan | `amark_syntax_table_split_row` |
| 3.6, 3.11 | 揃え、種別、木の組み立て | TableRule、SyntaxNodeHeader | `amark_syntax_table_*` |
| 4.1, 4.2, 4.3, 4.4 | マーカーの認識 | TaskListItemRule | インライン構文 `task_list_item` |
| 4.5 | 状態の読み書き | SyntaxNodeHeader | `amark_syntax_task_list_item_*` |
| 5.1〜5.7 | 取り消し線 | StrikethroughRule、CharClass（flanking） | デリミタの処理器 |
| 6.1〜6.7, 6.11, 6.13 | URL の拡張オートリンク | ExtendedAutolinkRule、AutolinkScan | インライン構文 `extended_autolink` |
| 6.8, 6.9, 6.10 | メールアドレス | ExtendedAutolinkRule、AutolinkScan | 後処理 `extended_autolink_email` |
| 6.12 | コード・生 HTML・リンクの中では作らない | ExtendedAutolinkRule | 開いたブラケットの間の URL の抑止、後処理での LINK の子孫の飛ばし |
| 7.1〜7.5 | tagfilter | TagfilterRule、HtmlBinding | 標準種別 HTML_INLINE / HTML_BLOCK のフック |
| 8.1, 8.2, 8.3 | 表の HTML | HtmlBinding | 表・行・セルのフック |
| 8.4, 8.5, 8.6 | 取り消し線とチェックボックスの HTML | HtmlBinding | 種別のフック |
| 8.7, 8.8 | 入れ子の strong | StrongMergeRule、HtmlBinding | 標準種別 STRONG のフック |
| 8.9, 8.10 | エスケープと差し替え | HtmlBinding | `amark_html_renderer_set_hook`（登録の後に利用者が上書きできる） |
| 9.1, 9.2, 9.3 | 表の Markdown | MarkdownBinding、R-M2、R-M3 | セルのフック |
| 9.4, 9.5 | 取り消し線の Markdown、`~` | MarkdownBinding、R-M1、R-M4 | フック、テキストのエスケープ、強調のスコープの種別 |
| 9.6, 9.7, 9.8 | マーカー、再解析の防止、オートリンクの出力 | MarkdownBinding、R-M1 | フック、テキストのエスケープ |
| 9.9 | 往復 | RoundtripTest | `gfm_roundtrip_test.c` |
| 9.10 | 差し替え | MarkdownBinding | `amark_markdown_renderer_set_hook` |
| 10.1 | 仕様の固定 | SpecFixture | `tests/data/gfm/` |
| 10.2〜10.8 | 適合テスト | SpecExamples、TestGfm、ConformanceTest | `gfm_spec_test.c` |
| 10.9 | 解釈の記録 | 本書「仕様の解釈の記録」 | — |
| 11.1〜11.4 | CommonMark との両立 | GfmDialect、既存のテスト | 既存の `cmark_spec_test`、`gfm_dialect_test.c` |
| 12.1〜12.5 | 病的な入力 | 各規則、PathologicalTest | 予算、線形の走査 |
| 13.1〜13.5 | エラーと資源 | 全コンポーネント | 共通の API 規約 |
| 14.1〜14.3 | 並行利用 | 全コンポーネント | 静的な記述子、状態を持たないフック |

## Components and Interfaces

| Component | Domain/Layer | Intent | Req Coverage | Key Dependencies (P0/P1) | Contracts |
|-----------|--------------|--------|--------------|--------------------------|-----------|
| SyntaxPublicHeader | 公開 API | 6 つの規則の生成関数と拡張名 | 1.1, 1.2, 1.3 | parser-core 拡張 (P0) | Service |
| SyntaxNodeHeader | 公開 API | 拡張のノードの名前とアクセサ | 3.6, 3.11, 4.5, 5.7 | node-tree (P0) | Service |
| TableScan | 規則・共有 | 行の分割と区切り行 | 3.1〜3.4, 12.1 | — | Service |
| AutolinkScan | 規則・共有 | ドメイン、URL、メールアドレス | 6.1〜6.10 | — | Service |
| TableRule | 規則 | テーブル | 3.1〜3.11, 12.3 | parser-core ブロック (P0) | Service, State |
| TaskListItemRule | 規則 | タスクリスト項目 | 4.1〜4.5 | parser-core インライン (P0)、link の優先順位 (P1) | Service |
| StrikethroughRule | 規則 | 取り消し線 | 5.1〜5.7 | parser-core デリミタ (P0)、flanking (P0) | Service |
| ExtendedAutolinkRule | 規則 | 拡張オートリンク | 6.1〜6.13 | parser-core インライン・後処理 (P0) | Service |
| TagfilterRule | 規則 | 出力だけの規則とタグの照合 | 7.1〜7.5 | — | Service |
| StrongMergeRule | 規則 | 出力だけの規則 | 8.7, 8.8 | — | Service |
| HtmlBinding | 出力の結び付け | HTML のフックと登録 | 1.6, 7.x, 8.x | html-renderer (P0) | Service |
| MarkdownBinding | 出力の結び付け | Markdown のフックと登録 | 1.6, 9.x | markdown-renderer と R-M1〜R-M4 (P0) | Service |
| GfmDialect | プリセット | 23 規則の方言 | 2.1〜2.4, 11.x | 規則の公開 API (P0) | Service |
| GfmConvert | プリセット | HTML への簡易変換 | 2.5〜2.9 | GfmDialect、HtmlBinding (P0) | Service |
| SpecExamples | テスト補助 | 種類付きの例の抽出 | 10.2 | — | Service |
| TestGfm | テスト補助 | 例ごとの方言とレンダラ | 10.3, 9.9 | 公開 API (P0) | Service |

### 共通の API 規約（本仕様の全公開関数）
- `amark_error_t` を返す関数は、必須のポインタが NULL なら `AMARK_ERROR_INVALID_ARGUMENT` を返し、何も変更しない。失敗したときは出力引数を呼び出し前のまま保つ
- 確保はグローバルアロケータだけを使い、確保の失敗は `AMARK_ERROR_NO_MEMORY`。新しいエラーコードは追加しない
- 記述子とフックは静的な定数で、可変のグローバル状態を持たない。フックは描画ごとの状態を持たず、木と文脈だけから出力を決める
- 値を返す問い合わせ関数は失敗しない。対象外のノードには「ない」を表す値を返す

### 公開 API

#### SyntaxPublicHeader（`amark/syntax.h` への追記）

| Field | Detail |
|-------|--------|
| Intent | 6 つの規則を、既存の 17 規則と同じ命名で公開する |
| Requirements | 1.1, 1.2, 1.3, 1.7 |

##### Service Interface
```c
#define AMARK_SYNTAX_TABLE_NAME "table"
#define AMARK_SYNTAX_TASK_LIST_ITEM_NAME "task_list_item"
#define AMARK_SYNTAX_STRIKETHROUGH_NAME "strikethrough"
#define AMARK_SYNTAX_EXTENDED_AUTOLINK_NAME "extended_autolink"
#define AMARK_SYNTAX_TAGFILTER_NAME "tagfilter"
#define AMARK_SYNTAX_STRONG_MERGE_NAME "strong_merge"

AMARK_API amark_error_t amark_syntax_table_create(amark_extension_t **ext);
AMARK_API amark_error_t amark_syntax_task_list_item_create(amark_extension_t **ext);
AMARK_API amark_error_t amark_syntax_strikethrough_create(amark_extension_t **ext);
AMARK_API amark_error_t amark_syntax_extended_autolink_create(amark_extension_t **ext);
AMARK_API amark_error_t amark_syntax_tagfilter_create(amark_extension_t **ext);
AMARK_API amark_error_t amark_syntax_strong_merge_create(amark_extension_t **ext);
```
- 事後条件: 成功すれば `*ext` は呼び出し側が所有する拡張（方言に追加すると方言が所有する）
- エラー: `ext == NULL` は `AMARK_ERROR_INVALID_ARGUMENT`、確保の失敗は `AMARK_ERROR_NO_MEMORY`。どちらも `*ext` は不変

##### 規則の表

| 拡張名 | 部品（名前 / 優先順位 / トリガー） | ノード種別 | 前提にする規則 |
|---|---|---|---|
| `table` | ブロック構文 `table` / 90 / start_chars `\|-:`、内容 INLINE、LAZY なし | `table`、`table_row`、`table_cell` | なし |
| `task_list_item` | インライン構文 `task_list_item` / 5 / `[` | `task_list_marker` | `list`（項目がなければ何も認識しない） |
| `strikethrough` | インライン構文 `strikethrough` / 10 / `~` | `strikethrough` | なし |
| `extended_autolink` | インライン構文 `extended_autolink` / 10 / `whHfF`、後処理 `extended_autolink_email` / 100 | なし（標準の link） | なし |
| `tagfilter` | なし | なし | なし（`html_inline`、`html_block` がなければ効果なし） |
| `strong_merge` | なし | なし | なし |

- テーブルの優先順位 90 は既存のどのブロック構文よりも後である（`indented_code` が 80）。`a | b` / `- | -` がリストになり、`a` / `-` が Setext 見出しになる（cmark-gfm と同じ）
- タスクリスト項目の優先順位 5 は、同じトリガー `[` を持つ `link`（10）より先に呼ばれるための値である

#### SyntaxNodeHeader（`amark/syntax_node.h`）

| Field | Detail |
|-------|--------|
| Intent | 拡張のノード種別の名前と、値のアクセサを提供する |
| Requirements | 3.6, 3.11, 4.5, 5.7, 13.4 |

**Responsibilities & Constraints**
- `amark/node.h` だけに依存する。種別のハンドルは `amark_dialect_find_kind(dialect, 名前)` または `amark_extension_find_kind` で得て、`amark_node_create_with_kind` でノードを作る（本ヘッダは生成関数を持たない）
- アクセサはノードの種別を名前で照合する。同じ名前の種別を別の拡張が定義した方言で使ってはならない（方言の中で種別名は一意なので、本仕様の規則と同時には入らない）

##### Service Interface
```c
#define AMARK_SYNTAX_TABLE_KIND_NAME "table"
#define AMARK_SYNTAX_TABLE_ROW_KIND_NAME "table_row"
#define AMARK_SYNTAX_TABLE_CELL_KIND_NAME "table_cell"
#define AMARK_SYNTAX_STRIKETHROUGH_KIND_NAME "strikethrough"
#define AMARK_SYNTAX_TASK_LIST_MARKER_KIND_NAME "task_list_marker"

typedef enum amark_syntax_table_alignment
{
    AMARK_SYNTAX_TABLE_ALIGN_NONE,
    AMARK_SYNTAX_TABLE_ALIGN_LEFT,
    AMARK_SYNTAX_TABLE_ALIGN_RIGHT,
    AMARK_SYNTAX_TABLE_ALIGN_CENTER
} amark_syntax_table_alignment_t;

typedef enum amark_syntax_task_state
{
    AMARK_SYNTAX_TASK_NONE, /* タスクリスト項目ではない */
    AMARK_SYNTAX_TASK_UNCHECKED,
    AMARK_SYNTAX_TASK_CHECKED
} amark_syntax_task_state_t;

/* セル */
AMARK_API amark_syntax_table_alignment_t amark_syntax_table_cell_get_alignment(const amark_node_t *cell);
AMARK_API amark_error_t amark_syntax_table_cell_set_alignment(amark_node_t *cell, amark_syntax_table_alignment_t alignment);

/* 行と表（木の形から導出する） */
AMARK_API bool amark_syntax_table_row_is_header(const amark_node_t *row);
AMARK_API size_t amark_syntax_table_get_column_count(const amark_node_t *table);
AMARK_API amark_syntax_table_alignment_t amark_syntax_table_get_column_alignment(const amark_node_t *table, size_t column);
AMARK_API amark_error_t amark_syntax_table_set_column_alignment(amark_node_t *table, size_t column,
                                                                amark_syntax_table_alignment_t alignment);

/* タスクリスト項目 */
AMARK_API bool amark_syntax_task_list_marker_is_checked(const amark_node_t *marker);
AMARK_API amark_error_t amark_syntax_task_list_marker_set_checked(amark_node_t *marker, bool checked);
AMARK_API amark_syntax_task_state_t amark_syntax_task_list_item_get_state(const amark_node_t *item);
AMARK_API amark_error_t amark_syntax_task_list_item_set_state(amark_node_t *item, const amark_node_kind_t *marker_kind,
                                                              amark_syntax_task_state_t state);
```
- `row_is_header`: `row` が種別 `table_row` で、親が `table` で、前の兄弟がなければ真（ヘッダ行は「表の最初の行」と定義する。ヘッダ行にしたい行は最初の子として挿入する）
- `get_column_count`: ヘッダ行のセルの数。行がなければ 0
- `get_column_alignment` / `set_column_alignment`: 前者はヘッダ行の `column` 番目のセルの揃え（なければ NONE）。後者は全行の `column` 番目のセルに設定する（`column` がヘッダ行のセルの数以上なら `AMARK_ERROR_INVALID_ARGUMENT`）。どちらも表の大きさに比例する時間
- `item_get_state`: `item` が標準の ITEM で、最初の子が PARAGRAPH で、その最初の子が `task_list_marker` なら、その状態。それ以外は NONE
- `item_set_state`: NONE ならマーカーを取り除いて破棄する。それ以外は、マーカーがあれば状態を書き換え、なければ `marker_kind` で作って最初の段落の先頭に挿入する。項目の最初の子が段落でなければ `AMARK_ERROR_INVALID_ARGUMENT`。`marker_kind` はマーカーを作るときだけ必要で、その名前が `task_list_marker` でなければ `AMARK_ERROR_INVALID_ARGUMENT`
- setter は種別が合わなければ `AMARK_ERROR_INVALID_ARGUMENT`、列挙の範囲外も同じ

#### SyntaxHtmlHeader / SyntaxMarkdownHeader（`amark/syntax_html.h`、`amark/syntax_markdown.h`）

| Field | Detail |
|-------|--------|
| Intent | 方言に入っている規則の出力を、レンダラに登録する |
| Requirements | 1.6, 8.10, 9.10 |

##### Service Interface
```c
/* amark/syntax_html.h */
AMARK_API amark_error_t amark_syntax_html_register(amark_html_renderer_t *renderer, const amark_dialect_t *dialect);

/* amark/syntax_markdown.h */
AMARK_API amark_error_t amark_syntax_markdown_register(amark_markdown_renderer_t *renderer, const amark_dialect_t *dialect);
```
- 事前条件: `dialect` の内容はこの後変わらない（凍結済みが望ましい）。`renderer` は描画中でない
- 事後条件: 下の表のうち、`dialect` に入っている拡張の行のフック（と Markdown のテキストのエスケープ）が登録される。入っていない拡張の行は登録しない。既に同じ種別にフックがあれば置き換える。利用者は登録の後に `set_hook` で個別に上書きできる
- 失敗時: `AMARK_ERROR_NO_MEMORY` を返す。それまでに登録したフックは残る（レンダラは破棄するか、登録し直す）
- 寿命: レンダラは `dialect` より先に破棄する（フックが方言の拡張の種別ハンドルを参照するため）
- 並行利用: 登録が終わったレンダラは、既存の規約どおり複数のスレッドから同時に描画に使える

| 拡張 | HTML で登録する種別 | Markdown で登録するもの |
|---|---|---|
| `table` | `table`、`table_row`、`table_cell` | 同じ 3 種別のフック、区切り行に見える行のエスケープ |
| `strikethrough` | `strikethrough` | `strikethrough` のフック、`~` のエスケープ |
| `task_list_item` | `task_list_marker` | `task_list_marker` のフック |
| `extended_autolink` | なし | URL の接頭辞のエスケープ |
| `tagfilter` | 標準の HTML_INLINE、HTML_BLOCK | なし |
| `strong_merge` | 標準の STRONG | なし |

#### GfmPublicHeader / GfmHtmlHeader（`amark/gfm.h`、`amark/gfm_html.h`）

| Field | Detail |
|-------|--------|
| Intent | GFM 方言プリセットと HTML への簡易変換 |
| Requirements | 2.1〜2.10 |

##### Service Interface
```c
/* amark/gfm.h（amark/syntax.h と amark/syntax_node.h を include する） */
#define AMARK_GFM_SPEC_VERSION "0.29-gfm"
#define AMARK_GFM_REFERENCE_VERSION "0.29.0.gfm.14"

AMARK_API const char *amark_gfm_spec_version(void);
AMARK_API const char *amark_gfm_reference_version(void);
AMARK_API amark_error_t amark_gfm_dialect_create(amark_dialect_t **dialect);

/* amark/gfm_html.h（amark/gfm.h、amark/syntax_html.h、amark/html.h を include する） */
AMARK_API amark_error_t amark_gfm_convert_to_html(const char *data, size_t len, const amark_parser_options_t *parse_opts,
                                                  const amark_html_options_t *html_opts, amark_buffer_t *out);
```
- `amark_gfm_dialect_create`: CommonMark の 17 規則（`amark_cmark_dialect_create` と同じ順）の後に `table`、`task_list_item`、`strikethrough`、`extended_autolink`、`tagfilter`、`strong_merge` をこの順で追加した、凍結されていない方言を返す。途中で失敗すれば作りかけをすべて解放する
- 利用者の義務: この方言で解析した文書と、`amark_syntax_*_register` で登録したレンダラは、方言より先に破棄する
- `amark_gfm_spec_version()` / `amark_gfm_reference_version()`（2.10）: ライブラリをビルドしたときの `AMARK_GFM_SPEC_VERSION` / `AMARK_GFM_REFERENCE_VERSION` を返す。静的領域の文字列で解放不要、失敗せず、確保しない。定義は `src/preset/gfm_dialect.c`。ヘッダ冒頭のコメントに、GFM の 6 規則は GFM 仕様の版に、土台の CommonMark の 17 規則は `AMARK_CMARK_SPEC_VERSION`（`amark_cmark_spec_version`）に従うこと、マクロと関数の違い、版を上げることを非互換な変更として扱うことを記す（`amark/gfm.h` は `amark/cmark.h` を include しない）
- `amark_gfm_convert_to_html`: 「簡易変換」の流れのとおり。`out` の既存の内容の後ろに追記する。`out == NULL`、または `len > 0` で `data == NULL` なら `AMARK_ERROR_INVALID_ARGUMENT`。`html_opts` の検証と失敗時の `out` の巻き戻しは html-renderer に委ねる。`parse_opts` と `html_opts` が NULL ならそれぞれの既定値
- 2.9: 簡易変換は、利用者が同じ手順（方言の生成、`amark_parser_parse`、レンダラの生成、`amark_syntax_html_register`、描画）を書いた場合と同一の HTML を生成する

### 規則・共有

#### TableScan（`syntax_table_scan.c`、非公開）

| Field | Detail |
|-------|--------|
| Intent | 1 行をセルに分ける。区切り行を判定する |
| Requirements | 3.1, 3.2, 3.3, 3.4, 12.1 |

##### Service Interface
```c
typedef struct amark_syntax_table_cell_span
{
    size_t start; /* 前後の空白を除いたセルの内容の範囲（行の先頭からのバイト位置） */
    size_t end;
} amark_syntax_table_cell_span_t;

/* 行をセルに分ける。spans が NULL なら数えるだけ。戻り値はセルの数（spans には先頭から capacity 個まで書く） */
size_t amark_syntax_table_split_row(amark_slice_t line, amark_syntax_table_cell_span_t *spans, size_t capacity);

/* 区切り行ならセルの数を返し、そうでなければ 0。alignments が NULL でなければ先頭から capacity 個まで書く */
size_t amark_syntax_table_scan_delimiter_row(amark_slice_t line, unsigned char *alignments, size_t capacity);

/* セルの内容の \| を | にして out に追記する */
amark_error_t amark_syntax_table_unescape_cell(amark_slice_t cell, amark_buffer_t *out);
```
- 分割の規則: 行の前後の空白を除く。先頭の `|` 1 個と末尾の `|` 1 個（どちらも `\` の直後でないもの）は区切りではなく行の枠として除く。残りを、`\` の直後でない `|` で分ける。`\` の直後の `|` は常に区切りにならない（`\\|` でも同じ。cmark-gfm と同じ）。コードスパンの中かどうかは見ない
- 区切り行: 分けた各セルが「省略可能な `:`、1 個以上の `-`、省略可能な `:`」だけからなる。セルが 0 個、または空のセルがあれば区切り行ではない
- どの関数も行の長さに比例する時間で、確保しない（`unescape_cell` の `out` を除く）

#### AutolinkScan（`syntax_extended_autolink_scan.c`、非公開）

| Field | Detail |
|-------|--------|
| Intent | 仕様の「valid domain」「extended autolink path validation」「extended email autolink」を走査する |
| Requirements | 6.1〜6.10, 12.1 |

##### Service Interface
```c
/* offset が拡張オートリンクを始められる位置（内容の先頭、空白の後、* _ ~ ( の後）か */
bool amark_syntax_autolink_can_start(amark_slice_t text, size_t offset);

/* offset から www. または http:// https:// ftp:// で始まる URL を走査する。成立すればリンクの終わりの位置、しなければ 0 */
size_t amark_syntax_scan_extended_url(amark_slice_t text, size_t offset, bool *is_www);

/* at（'@' の位置）を含むメールアドレスを走査する。成立すれば true と範囲 */
bool amark_syntax_scan_extended_email(amark_slice_t text, size_t at, size_t lower_bound, size_t *start, size_t *end);
```
- URL: 接頭辞（`www.` は小文字だけ、スキームは大文字小文字を区別しない）の後に valid domain（英数字、`_`、`-` の区間を `.` で区切る。最後の 2 区間に `_` を含まない。`www.` の `.` を含めて `.` が 1 個以上）、続けて空白でも `<` でもない文字を読む。その後、末尾の検証を、変化がなくなるまで末尾から繰り返す: 末尾の `?!.,:*_~` を除く、末尾が `)` で `)` が `(` より多ければ末尾の `)` を 1 個除く、末尾が `;` で直前が `&` と 1 個以上の英数字なら `&` から除く
- 括弧の数は 1 回の走査で数え、末尾を除くたびに数え直さない（線形）
- メールアドレス: `@` の左へ英数字と `.-_+` を `lower_bound` まで、右へ英数字と `-_` の区間を `.` で区切って読む。左が 1 文字以上、右に `.` が 1 個以上、末尾の `.` は除く、除いた後の末尾が `-` か `_` なら不成立
- 直前の文字の条件は ASCII のバイトで判定する（空白は仕様の whitespace character）

#### TableRule（`syntax_table.c`）

| Field | Detail |
|-------|--------|
| Intent | テーブルのブロック構文、3 つの種別、補完の予算 |
| Requirements | 3.1〜3.11, 12.1, 12.3, 12.4, 13.4 |

**Responsibilities & Constraints**
- 種別: `table`（BLOCK、CUSTOM、子は `table_row` だけ）、`table_row`（BLOCK、CUSTOM、子は `table_cell` だけ、`requires_explicit_parent`）、`table_cell`（BLOCK、INLINES、`requires_explicit_parent`）。受け入れの判定は子の種別名で行う
- セルの揃えはノードの付随データに、確保なしで符号化する（NULL が NONE、それ以外は静的な 3 つの番兵へのポインタ。`destroy_data` は NULL）
- **start**: `amark_block_context_interrupts_paragraph` が真、字下げが 3 以下、現在の行が区切り行であることを確かめてから `amark_block_context_get_paragraph` を呼ぶ。段落の最後の行をセルに分け、数が区切り行と等しければ、`table` のノードと状態（列数、揃えの配列）を作り、`AMARK_BLOCK_START_LINE_DONE` として `amark_block_context_open_from_paragraph(ctx, &table_syntax, node, state, 行数 - 1)` を呼ぶ。等しくなければ何もしない（3.2）
- **continue_line**: 空行なら継続しない。この行の不足分を補うと解析ごとの予算を超えるなら継続しない（その行から表を終える）。それ以外は、行をセルに分けて数え、列数に足りない分を予算の使用量に、行の長さを「表の行として読んだバイト数」に足して、位置を進めずに継続する
- **finalize**: 内容の 1 行目をヘッダ行、2 行目以降をデータ行として、行ごとに `table_row` と列数ぶんの `table_cell` を作る。セルが足りなければ空のセルを補い、多ければ捨てる。各セルに揃えを設定し、`\|` を戻した内容を `amark_block_context_add_inline_target` に登録する。最後に `amark_block_context_set_inline_content(ctx, 空)` を呼ぶ
- 予算（12.3）: 解析ごとの状態に「補った空セルの数」と「表の行として読んだバイト数」を持つ。空セルの数が `max(AMARK_SYNTAX_TABLE_MIN_AUTOFILL, 読んだバイト数)` を超えたら、その行から表を終える（`AMARK_SYNTAX_TABLE_MIN_AUTOFILL` は 65536）

##### State Management
- 解析ごとの状態（`state_create` / `state_destroy`）: 上の 2 つのカウンタ
- ブロックごとの状態（`open` の `state` と `destroy_state`）: 列数と揃えの配列。列数が 1 以上なので確保のサイズは 0 にならない
- 並行利用: 状態は解析ごとに作られ、共有されない

**Implementation Notes**
- Integration: 他の構文がその行でブロックを開いた場合、`continue_line` で数えた分は使用量に残る。表はその行で終わるので、予算は実際より先に尽きる方向にしか狂わない
- Validation: 表の後の字下げ 4 以上の行は字下げコードになる（cmark-gfm と同じ）。引用の遅延継続の位置では表は始まらない
- Risks: finalize の `content` は `set_inline_content` で無効になる。セルの登録をすべて終えてから呼ぶ

#### TaskListItemRule（`syntax_task_list_item.c`）

| Field | Detail |
|-------|--------|
| Intent | 項目の最初の段落の先頭のマーカーを、マーカーのノードにする |
| Requirements | 4.1〜4.5 |

**Responsibilities & Constraints**
- 種別 `task_list_marker`: INLINE、内容なし（葉）。状態は付随データに確保なしで符号化する（NULL が未チェック、静的な番兵へのポインタがチェック済み）
- インライン構文（トリガー `[`、優先順位 5）: 次をすべて満たすときだけ処理する。現在位置が内容の先頭である。`amark_inline_context_get_block` が標準の PARAGRAPH で、その親が標準の ITEM で、段落に前の兄弟がない。内容が省略可能なスペース、`[`、空白文字 1 個または `x` / `X`、`]`、1 個以上の空白文字、空白以外の文字、の順に並ぶ
- 処理: マーカーのノードを `amark_inline_context_append_node` で置き、マーカーとその後の連続する空白文字を読み進める。満たさなければ処理せず、`[` は `link` が処理する
- 内容の先頭の空白はエンジンが除いているので、「省略可能なスペース」は実際には 0 個である
- リストの種類（箇条書き、番号付き）と深さは見ない（4.4）。引用の中のリストの項目も対象である（cmark-gfm と違う。仕様の文章に合わせる）

#### StrikethroughRule（`syntax_strikethrough.c`）

| Field | Detail |
|-------|--------|
| Intent | ちょうど 2 個の `~` の対を取り消し線のノードにする |
| Requirements | 5.1〜5.7, 12.1 |

**Responsibilities & Constraints**
- 種別 `strikethrough`: INLINE、INLINES
- インライン構文（トリガー `~`）: 現在位置からの `~` の並びの長さ n を数える。n が 2 でなければ、並び全体をテキストとして読み進める（1 文字ずつ戻さない）。n が 2 なら `amark_syntax_flanking` で left-flanking と right-flanking を求め、`amark_inline_context_push_delimiter(ctx, &handler, 2, left, right)` を呼ぶ
- 処理器: `match` は常に 2、`closer_class` は常に 0、`create` は `amark_inline_context_get_extension` と `amark_extension_find_kind` で得た種別のノードを作る
- 強調との入れ子、ブロックをまたがないこと、コードスパンなどが先に解釈されることは、エンジンのデリミタ処理と既存の規則の優先に従う（5.2, 5.4, 5.5）。行頭の 3 個以上の `~` はブロックの段階でフェンスになる（5.6）

#### ExtendedAutolinkRule（`syntax_extended_autolink.c`）

| Field | Detail |
|-------|--------|
| Intent | URL をインライン構文で、メールアドレスを後処理でリンクにする |
| Requirements | 6.1〜6.13, 12.1 |

**Responsibilities & Constraints**
- インライン構文（トリガー `w`、`h`、`H`、`f`、`F`）: `amark_syntax_autolink_can_start` が偽なら、または開いたブラケット（`[` か `![`。有効・無効を問わず、閉じられずに残ったものを含む）があれば（`amark_inline_context_get_top_bracket` が NULL でない）、すぐに処理しないで返す（定数時間）。URL は空白か `<` まで読むので、ブラケットの中で始めると `](宛先)` まで飲み込んで外側のリンクや画像を壊すため（cmark-gfm と同じ。6.12）。真なら `amark_syntax_scan_extended_url` で走査し、成立すれば標準の LINK（宛先は `www.` なら `http://` を前置した文字列、それ以外は元の文字列。子は元の文字列の TEXT）を置いて読み進める
- 後処理（`extended_autolink_email`）: 文書を 1 回走査する
  - LINK に入ったら、その子孫を飛ばす（リンクのテキストの中のメールアドレスをリンクにしない。6.12）。インライン構文はブラケットの中で URL を作らないので、入れ子のリンクは生じない
  - それ以外の TEXT は、`@` を左から順に探して `amark_syntax_scan_extended_email` で走査する（`lower_bound` は直前のリンクの終わり）。1 つ以上成立すれば、元の文字列を 1 回だけ読んで「テキスト、LINK、テキスト…」の新しいノードを元のノードの前に並べ、元のノードを破棄する。空のテキストは作らない
- コードスパン、生 HTML、`<` `>` のオートリンクの中は、TEXT でないか LINK の中なので対象にならない
- スキームの大文字小文字は区別しない。`www.` は小文字だけ（cmark-gfm と同じ）

#### TagfilterRule / StrongMergeRule（`syntax_tagfilter.c`、`syntax_tagfilter_scan.c`、`syntax_strong_merge.c`）

| Field | Detail |
|-------|--------|
| Intent | 出力だけの規則の拡張と、tagfilter のタグの照合 |
| Requirements | 7.1〜7.3, 8.7, 8.8 |

##### Service Interface
```c
/* html[offset] が '<' のとき、そこから tagfilter の対象のタグが始まるか（非公開、syntax_internal.h） */
bool amark_syntax_tagfilter_matches(amark_slice_t html, size_t offset);
```
- 照合: `<`、省略可能な `/`、9 つの名前のいずれか（大文字小文字を区別しない）、その直後が空白文字、`>`、`/>` のいずれか。名前の後で内容が終わる場合は照合しない
- 記述子は拡張名だけを持ち、構文・種別・後処理・状態を持たない。したがって解析結果と Markdown 出力に影響しない（7.5）

### 出力の結び付け

#### HtmlBinding（`syntax_html.c`）

| Field | Detail |
|-------|--------|
| Intent | 規則の HTML 出力 |
| Requirements | 7.1〜7.4, 8.1〜8.10 |

| 種別 | ENTER | EXIT |
|---|---|---|
| `table` | 改行の確保、`<table>\n` | `</table>\n` |
| `table_row`（ヘッダ行） | `<thead>\n<tr>\n` | `</tr>\n</thead>\n`、次の兄弟があれば続けて `<tbody>\n` |
| `table_row`（データ行） | `<tr>\n` | `</tr>\n`、次の兄弟がなければ続けて `</tbody>\n` |
| `table_cell` | 親がヘッダ行なら `<th`、そうでなければ `<td`。揃えがあれば ` align="left"` などを付けて `>` | `</th>\n` または `</td>\n` |
| `strikethrough` | `<del>` | `</del>` |
| `task_list_marker` | 未チェックは `<input disabled="" type="checkbox"> `、チェック済みは `<input checked="" disabled="" type="checkbox"> `（末尾にスペース 1 個） | — |
| STRONG（`strong_merge`） | 親が STRONG なら何も書かない。そうでなければ既定の出力 | 同じ |
| HTML_INLINE、HTML_BLOCK（`tagfilter`） | 生 HTML を許可していなければ既定の出力。許可していれば、HTML_INLINE は literal の先頭（offset 0）だけを照合し（インラインの生 HTML は 1 つのタグなので、属性値やコメントの中の `<` はタグではない）、HTML_BLOCK は literal の中のすべての `<` を照合する（cmark-gfm と同じ）。照合した `<` を `&lt;` に、それ以外をそのまま書く。HTML_BLOCK は前後で改行を確保する | — |

- セルと取り消し線の子は html-renderer の組み込みの出力がそのまま書く（8.9）
- フックは `user_data` を使わない。ヘッダ行かどうか、次の兄弟の有無、セルの揃えは木から定数時間で読む
- データ行がなければ `<tbody>` は出ない（8.2）。行のない表は `<table>\n</table>\n`
- `<tbody>` の開閉は木の兄弟関係で決まるので、`table` 以外（`table_row` など）を根とする部分木を描画すると `<thead>`・`<tbody>` の開閉が対にならないことがある（ヘッダ行だけの描画は `<tbody>\n` で終わり、最後のデータ行だけの描画は `</tbody>\n` で終わる）。表の HTML は `table` か、それを含む木を根として描画する前提とする
- tight なリストでは段落のタグが出ないので、`<li><input ...> foo</li>` になる。loose なリストでは `<p>` の中に出る

#### MarkdownBinding（`syntax_markdown.c`）

| Field | Detail |
|-------|--------|
| Intent | 規則の Markdown 出力と、解析し直しを防ぐエスケープ |
| Requirements | 9.1〜9.8, 9.10 |

**フック**

| 種別 | 出力 |
|---|---|
| `table` | ENTER で既定の出力（ブロックの区切り）。子がなければ他に何も書かない。EXIT で、次の兄弟が表を中断して始まるブロック（リスト、引用、区切り線、コードブロック）でなければ `amark_markdown_context_ensure_blank_line` で空行を保証する（仕様の解釈の記録: tight な文脈で表に続くブロック） |
| `table_row` | ENTER で行頭を保証する（行の間は改行だけで区切る）。EXIT で `|` と改行。ヘッダ行の EXIT では続けて区切り行（ヘッダ行のセルごとに `| --- `、`| :-- `、`| --: `、`| :-: `、最後に `|` と改行）を書く |
| `table_cell` | ENTER で `| ` を書き、`amark_markdown_context_push_single_line` と `amark_markdown_context_push_byte_escape(ctx, '|')` を呼ぶ。EXIT で ` ` を書く。子孫に改行を含む `html_inline` があれば何も書かずに `AMARK_ERROR_INVALID_CHILD` を返す（仕様の解釈の記録） |
| `strikethrough` | ENTER と EXIT で `~~`。下の条件に当たれば `<del>` と `</del>`。登録のときに種別を強調のスコープの種別にする（R-M4。内容の中の強調を計画・検証させる） |
| `task_list_marker` | 未チェックは `[ ] `、チェック済みは `[x] ` |

- データ行のセルの数はそのまま書く（補完と切り捨ては解析し直すときに行われる）
- 取り消し線を `<del>` にする条件: 子がない、内容の最初か最後の文字が空白、前後の兄弟か最初・最後の子が取り消し線、リンク・画像の内容の境界（またはブロック）までのインラインの祖先に取り消し線がある（祖先の開きは区切りのスタックに残るので、right-flanking でもある内側の開きが祖先を閉じてしまう。強調・その他の拡張種別は通り抜け、リンク・画像の内容は区切りのスタックが別なので境界で止める。たどる深さは 32 段までとし、上限まで境界に届かなければ `<del>` にする（取り消し線ごとのたどりを定数に抑え、全体を線形に保つ保守的な選択）。3.4 の 3 回目のレビューで、親だけを見ていたため `~~_~~a*b*~~_~~` が `~~*~~&#97;*b*~~*~~` と書かれて往復しないことが分かり改めた）、開きが left-flanking にならない、閉じが right-flanking にならない。flanking は、内容の端と外側の隣の文字で判定する（解析と同じ `amark_syntax_flanking` を使う。何も出力しない空の text・code・html_inline は飛ばし、それだけからなる内容は子がないものとする）。隣がテキストでなければ句読点として、隣がなければ空白として扱う。ただし、html_inline はそのまま書かれるので内容の端の文字で、soft break と line break は空白として、task_list_marker は先頭を `[`・末尾を空白として扱う。未知の拡張種別（フックの有無によらず出力の端が分からない）が隣か内容の端なら `<del>` にする。内容の端が 1 文字の text で、その内側の隣が強調なら、markdown-renderer の強調の計画がその文字を数値文字参照（句読点）で書きうるので、句読点の場合でも flanking を満たすことを求める

**テキストのエスケープ（R-M1 で登録する）**

| 拡張 | 対象の文字 | エスケープする条件 |
|---|---|---|
| `strikethrough` | `~` | 常に |
| `extended_autolink` | `.` | 直前が `www` で、その `w` の位置が拡張オートリンクを始められる（テキストの先頭は始められるとみなす） |
| `extended_autolink` | `:` | 直前が `http`、`https`、`ftp`（大文字小文字を区別しない）で、直後が同じテキストの中の `//` で、スキームの位置が拡張オートリンクを始められる（テキストの先頭は始められるとみなす） |
| `table` | `\|`、`:` | 行頭（折り返しで行頭になりうる位置を含む）で、そこから最初の空白（スペースかタブ）またはテキストの終わりまでが区切り行の形を崩さない（空のセル、`:` だけのセル、`:` の重なり、区切り行にない文字がない） |

- 拡張オートリンクが作ったリンクは標準の LINK なので、markdown-renderer の既定の出力（`<url>` の形、または `[text](url)` の形）で書かれる。`[www.a.b](http://www.a.b)` のテキストは `[` の直後なので解析し直してもリンクにならない（9.8）
- 段落の先頭のマーカー風の文字列は、既定で `[` と `]` がエスケープされるので追加の処理は要らない
- メールアドレス風のテキストは保護しない（9.7 の対象外）
- 拡張オートリンクの 2 つの判定は、判定する文字の前後の数バイトだけを読む（定数時間）。`www`、スキーム、`:` の直後の `//` はテキストの中にそろう場合だけを見る（仕様の解釈の記録: URL 風のテキストとテキストの境界）。リンクのテキストも同じ判定でエスケープする（`[www\.a.b](http://www.a.b)`。判定関数はノードの文脈を知らない）
- 区切り行に見える行の判定は控えめにする（区切り行にならない `| a |` で始まる行もエスケープしうる。エスケープした `|` と `:` は解析し直すと同じテキストになる）。行は空白の位置で折り返されて終わりうるし、テキストの終わりを越えて隣り合うテキストへ続きうるので「テキストの終わりまでが区切り行」だけでは足りない。また、空白の位置で折り返した出力を解析し直すと行がテキストの終わりで終わるので、空白とテキストの終わりで同じ判定にしないと 2 回目の出力が変わる（冪等性、9.9）。行頭の `-` は markdown-renderer の組み込みの規則が常にエスケープし、折り返しは `-` の前で行わないので、区切り行は `|` か `:` でしか始まらない。読む範囲は最初の空白までなので、判定の合計はテキストの長さに比例する。判定に渡る「行頭になりうるか」（R-M1 の `at_line_start`）は、soft break を折り返し候補の空白にすると 1 回目と 2 回目で変わりうる（再パースで text の中の空白になり、code や link の開きの直後では折り返し候補にならない。`` `|` `` / `:` を幅 20 で出力すると 1 回目は `` `|` \: ``、2 回目は `` `|` : ``）。そのため markdown-renderer は登録のエスケープの対象の文字で始まる text の前の soft break を折り返し候補にせず改行のまま書く（Cross-Spec Change Note。5.2 の往復テストの乱択入力で見つかり改めた）

### プリセット

#### GfmDialect / GfmConvert（`gfm_dialect.c`、`gfm_convert.c`）
- `gfm_dialect.c` は 23 個の生成関数の表を持ち、`cmark_dialect.c` と同じ手順（順に生成して追加、失敗したら全部破棄）で方言を作る。include するのは公開ヘッダだけ
- `gfm_convert.c` は「簡易変換」の流れを実装する。本体で `amark/html.h` を include するのは `syntax_html.c` と `gfm_convert.c`（と既存の `cmark_convert.c`）だけ

### テスト

#### SpecExamples（`tests/support/test_spec_examples` の改訂）
- 開始行を「32 個の `` ` `` + ` example`」の完全一致から、「それに空白と語が 0 個以上続く行」に広げる。項目の末尾に `char *info`（語の並び。なければ空文字列）を足す
- 既存の利用者（`cmark_spec_test.c`、`markdown_roundtrip_test.c`）は `info` を見ないので変更しない。CommonMark の仕様には語の付いた開始行がなく、652 個のままである

#### TestGfm（`tests/support/test_gfm.{h,c}`）
```c
/* info（例の開始行の語）に応じた方言を作って凍結する。未知の語があれば -1 */
int test_gfm_dialect_for_info(const char *info, amark_dialect_t **dialect);
/* dialect の規則の出力を登録した HTML レンダラ（生 HTML と危険な URL を許可）と Markdown レンダラを作る */
int test_gfm_html_renderer_create(const amark_dialect_t *dialect, amark_html_renderer_t **renderer);
int test_gfm_markdown_renderer_create(const amark_dialect_t *dialect, const amark_markdown_options_t *opts,
                                      amark_markdown_renderer_t **renderer);
```
- 方言は `amark_gfm_dialect_create` の結果から 5 つの拡張を `amark_dialect_remove_extension` で外し、`info` の語（`table`、`strikethrough`、`autolink`、`tagfilter`、`disabled`）に対応する規則を足して作る（`disabled` は `task_list_item`）

#### ConformanceTest（`gfm_spec_test.c`）
- `example_count`: 抽出した例が 672、うち語のないものが 648
- `all_examples_match`: 例ごとの方言で解析して HTML にし、期待とバイト単位で比べる。不一致は例の番号、節、語、入力、期待、実際を報告する。除外の一覧を持たない
- `byte_by_byte_feed_matches_whole_input`: 1 バイトずつ供給した結果が一括と一致する
- `tree_strings_are_valid_utf8`

#### RoundtripTest（`gfm_roundtrip_test.c`）
- 仕様の各例を、例ごとの方言で「解析 → Markdown → 解析」し、元の木と解析し直した木の HTML が一致すること、2 回目の Markdown が 1 回目と一致すること（冪等）を確かめる。設定は markdown-renderer の往復テストと同じ 4 組
- 加えて、全規則の GFM 方言で、拡張の記法を混ぜた乱択入力の往復を確かめる。メールアドレス風のテキストを生む入力（`@` のエスケープ、文字参照）は生成しない
- 乱択入力は固定の種と線形合同法で作り、字句の集合は表・取り消し線・タスクのマーカー・URL・それらの混合の 5 つ（各 10000 件 × 4 組の設定 × 往復と冪等性）。字句に `@` と `&` を含めない。乱択入力とその近傍で見つかった形は固定の回帰入力として 4 組の設定で確かめる。失敗は設定・番号・節（字句の集合と種）・入力・出力した Markdown・比べた 2 つの出力を報告する
- 除外の一覧を持たない。`<del>` の生 HTML を含む出力も 2 つの基準（HTML の一致と 2 回目の Markdown の一致）で比べる（672 例 × 4 組と乱択入力で例外なく満たす）

#### PathologicalTest（`gfm_pathological_test.c`）
- 上限は `cmark_pathological_test.c` と同じ（1 件あたり CPU 時間 5000 ミリ秒、メモリは入力の長さに比例する上限）
- 類型: `~~` の開きだけ 50000 個、閉じだけ 50000 個、長さ 1〜2499 の `~` の並び、5000 列のヘッダと区切り行、2 行の表に続く 50000 行、ヘッダと区切り行の候補が 25000 回続いて表にならない入力（セルの数が合わない）、5000 列のヘッダに `a` だけの 50000 行（予算で表が終わることと出力の大きさを確かめる）、`\|` が 50000 個のセル、`www.` 50000 個、`http://` 50000 個、`@` 50000 個、`a@` と `.b` の繰り返し、100000 文字のドメイン、`(` と `)` が 50000 個ずつの URL、末尾の句読点が 50000 個の URL、1000 段のタスクリスト、`<title` に似た `<t` の 50000 個の並び、リンクのテキストの中の `www.a.b ` 25000 個
- CommonMark の病的入力の類型のうち代表（入れ子の強調、開きだけのブラケット、深い引用、閉じのない HTML コメント）を GFM 方言でも実行する（12.5）

#### 単体テストと失敗注入
- 規則ごとのテストは、その規則だけを足した CommonMark 方言で木（`test_tree_dump`）と HTML を確かめる。「仕様の解釈の記録」の各項目を 1 つ以上の期待値として固定する
- `gfm_dialect_test.c`: 23 個の拡張、名前での取り外し、取り外した記法の解釈（1.4）、一部だけ足した方言（1.5）、拡張の記法のない入力で CommonMark 方言と同じ木になること（11.4）、簡易変換と手順を書いた場合の一致（2.9）、引数の検査、確保の失敗の注入（確保の回数を 1 つずつずらして全経路で漏れがないこと）、凍結した方言の複数スレッドからの利用は既存の parser-core のテストの方針に合わせる
- アクセサ: API で表を組み立てて HTML と Markdown にする。行でない子を表に、セルでない子を行に挿入すると `AMARK_ERROR_INVALID_CHILD` になる（13.4）

## Data Models

### Domain Model
- **表**: `table` の子は `table_row` の列。最初の行がヘッダ行。行の子は `table_cell` の列。セルは揃え（NONE / LEFT / RIGHT / CENTER）とインラインの子を持つ。解析で作った表は、全行のセルの数がヘッダ行と等しく、各列のセルの揃えが等しい。API で組んだ表はこの不変条件を満たさなくてよい（出力は各ノードの値に従う）
- **取り消し線**: 値を持たないインラインの入れ物
- **タスクのマーカー**: チェック状態を持つインラインの葉。解析では、項目の最初の段落の最初の子にだけ現れる
- **拡張オートリンク**: 標準の LINK と子の TEXT。由来を区別しない

## Error Handling

### Error Strategy
- すべて foundation の共通のエラーコードで返す。本仕様は新しいコードを追加しない
- 構文のコールバックの中の失敗（確保の失敗）は、そのまま返して解析を失敗させる。作りかけのノードは、エンジンに渡す前なら自分で破棄する

### Error Categories and Responses
- **引数の誤り**（`AMARK_ERROR_INVALID_ARGUMENT`）: NULL、種別の合わないノード、範囲外の列挙値・列番号
- **確保の失敗**（`AMARK_ERROR_NO_MEMORY`）: 規則の生成、方言の生成、解析、登録、描画。どの経路でも漏らさない
- **木の構造の誤り**（`AMARK_ERROR_INVALID_CHILD`）: 表・行への不正な子の挿入（node-tree が種別の受け入れ判定で拒否する）
- **予算の超過**: エラーにしない。表をその行で終え、残りを通常のブロックとして解釈する

## Testing Strategy
- **適合**（10.x）: `gfm_spec_test.c` の 4 テスト。672 例、除外なし、例ごとの方言
- **CommonMark との両立**（11.x）: 既存の `amark_cmark_spec_test`、`amark_markdown_roundtrip_test`、`amark_cmark_pathological_test` が改訂の後も通ること。`gfm_dialect_test.c` の「拡張の記法のない入力」の比較
- **規則の単体**（3.x〜7.x）: 規則ごとのテスト。仕様の解釈の記録の各項目、境界（セルの数の不一致、`~` の長さ 1・3、直前の文字、末尾の検証の各規則、メールアドレスの末尾）
- **出力**（8.x, 9.x）: `syntax_gfm_html_test.c` と `syntax_gfm_markdown_test.c`。手組みの木から期待の文字列。フックの上書き。loose なリストのチェックボックス、行のない表、セルの中の `|`・コードスパン・改行、`<del>` に切り替わる条件
- **往復**（9.9）: `gfm_roundtrip_test.c`
- **病的入力**（12.x）: `gfm_pathological_test.c`（CTest の TIMEOUT 300）
- **資源と並行**（13.x, 14.x）: 計測アロケータでの失敗注入と釣り合いの確認。記述子とフックが静的な定数であることのレビュー
- **利用者の視点**: `tests/cxx_header_test.cpp` に GFM のブロックを追記（方言の拡張が 23 個、簡易変換の出力）。`tests/package/` は変更しない

## Security Considerations
- tagfilter は HTML のサニタイザではない。9 つのタグ名の先頭の `<` を置き換えるだけで、属性や他のタグは通す。生 HTML を許可しない既定の設定では、生 HTML は html-renderer が出力しない
- 拡張オートリンクの宛先は html-renderer の URL の出力を通るので、危険な URL の扱いは既存の設定に従う（作るスキームは `http`、`https`、`ftp`、`mailto` だけ）
- 入力は信頼できないものとして扱う。走査はすべて境界を確かめ、処理時間と確保量を入力の長さに比例させる

## Performance & Scalability
- 各構文のコールバックは、読み進めた長さに比例する時間で動く。`w` などのトリガーは、直前の文字の検査で定数時間で抜ける
- 後処理は文書を 1 回走査し、TEXT ごとに内容を 1 回読む。リンクの解消はリンクの大きさに比例する
- 空セルの補完は解析ごとの予算で入力の長さに比例する範囲に抑える。予算の下限 65536 個により、補ったセルのメモリは「入力の長さに比例する量 + 定数（最大 65536 個のセル）」になる。小さな入力でも列の多いヘッダでは数 MB に達しうるが、補ったセルは作るノードそのものなので 12.4 の「入力の長さと作るノードの数に比例する範囲」に収まり、12.3 の 2 乗の増加も防ぐ（5.3 のレビューで確認）。HTML のフックは行と列の位置を数えない
- 目標: 病的入力の各類型で CPU 時間 5 秒以内、メモリは既存の病的入力テストと同じ上限の式

## 仕様の解釈の記録

要件 10.9 の一覧。「仕様」は GFM 仕様の文章と例、「実装」は cmark-gfm 0.29.0.gfm.14 の実測（research.md）。

### 仕様に記述がなく、実装に合わせた箇所
| 項目 | 挙動 |
|---|---|
| 表と段落 | 段落の最後の行をヘッダ行として表を始める。前の行は段落として残る |
| 表の開始の優先 | Setext 見出し、区切り線、リスト項目の開始が区切り行より優先する（`a` / `-` は見出し、`a \| b` / `- \| -` は段落とリスト） |
| 表と字下げ | 字下げ 4 以上の区切り行では始まらない。表の後の字下げ 4 以上の行は表を終えて字下げコードになる |
| 表と遅延継続 | 遅延継続の位置の区切り行では表は始まらない |
| `\` と `\|` | `\` の直後の `\|` は常に区切りにならず、その `\` 1 個を除く。`\\` を対として扱わない |
| 1 列の表 | `\|` のないヘッダ行と区切り行（`a` / `:-`）も表になる |
| 取り消し線の開閉 | `~~` は left-flanking のとき開け、right-flanking のとき閉じられる |
| URL のスキーム | 大文字小文字を区別しない。`www.` は小文字だけ |
| `www.` のドメイン | `www.` の `.` を「1 個以上の `.`」に数える（`www.a` はリンク） |
| リンクの中 | リンクのテキストの中には拡張オートリンクを作らない。開いたブラケットがある間は（閉じられずに残ったブラケットの後ろを含む）URL を作らない（`[x www.a.b](c)` は宛先 `c` のリンク、`[a [b](c) www.a.b` の URL はテキスト）。メールアドレスは後処理で LINK の外のテキストだけを対象にする |
| 連続する `@` | `a@b.c@d.e` は `b.c@d.e` をリンクにする |
| URL のドメインの ASCII でない文字 | 「alphanumeric」に定義がないため、Unicode の空白でも句読点でもない ASCII でない文字を区間の文字とする（`www.例え.jp`、`https://bücher.de` はリンク。cmark-gfm は ASCII でない文字の 2 バイト目でドメインの読みを終えるのでその後の `_` を数えないが、本仕様は文字単位で読み、`www.a.é_x` はリンクにならない） |
| メールアドレスの英数字 | ASCII の英数字だけ（`é@a.b`、`a@b.é` はリンクにならない） |
| tagfilter のタグ | 閉じタグ（`</script>`）と自己終了（`<title/>`）も対象。名前の直後が空白・`>`・`/>` のときだけ。インラインの生 HTML は先頭だけ（`a <a title="<script>"> b` は変えない）、HTML ブロックは中のすべての `<`（`<!-- <script> -->` も置き換える）を照合する |
| 入れ子の strong | 親が strong である strong のタグを出さない（間に em などがあれば出す） |

### 仕様と実装が食い違い、仕様に合わせた箇所
| 項目 | 仕様（採用） | 実装 |
|---|---|---|
| 取り消し線の `~` の数 | 2 個だけ | 1 個または 2 個 |
| チェックボックスの HTML | `<input disabled="" type="checkbox">`、`<input checked="" disabled="" type="checkbox">` | `<input type="checkbox" disabled="" />` など |
| 引用の中のリストのタスク | タスクリスト項目になる | ならない |
| loose なリストのチェックボックス | マーカーの位置（段落の中）に出す | `<p>` の前に出す |
| 拡張オートリンクのスキーム | `www.`、`http://`、`https://`、`ftp://`、メールアドレス | 加えて `mailto:`、`xmpp:` |
| スキーム付き URL のドメインの `.` | `.` が 1 個以上要る（`http://a` はリンクにならない） | `.` がなくてもリンクにする |
| スキームの直後のドメインの最初の文字 | 区間の文字なら `_` や `-` でもよい（`http://_x.a.b` はリンク） | スキームの直後が句読点ならリンクにしない |
| URL の末尾の `'` と `"` | 除かない（除く文字は `?!.,:*_~` だけ） | 除く |
| 文字参照に似ない末尾の `;` | 除かない（`www.a.b/x;` は `;` を含めてリンク） | `;` を 1 個除く |
| 文字参照に似た末尾 | `&` と 1 個以上の英数字（数字を含む）と `;` を除く（`&a1;`、`&1;` も除く） | 英字だけを数える。`&a1;` と `&1;` は `;` だけを除く |
| ドメインの直後の `_` | ドメインは区間の文字が続く限り読むので、`_` は最後の区間に入りドメインが無効になる（`www.a.b_ x` も内容の末尾の `www.a.b_` もリンクにならない。`_www.a.b_` は強調だけ） | 内容の最後の 1 文字をドメインとして数えないので、内容の末尾の `www.a.b_` はリンクになる（内容の途中では仕様と同じ） |
| ドメインの空の区間 | 区間は 1 文字以上（`www..a`、`a@.b.c` はリンクにならない） | 空の区間を許す |
| メールアドレスの最後の文字 | `-` と `_` 以外なら数字でもよい（`a@b.c1` はリンク） | 英字か `.` だけ |
| 成立しなかった `@` の後のメールアドレスの始まり | ローカル部は `@` の左へ、同じテキストで直前に成立したアドレスの終わり（なければテキストの先頭）まで英数字と `.-_+` を読む。成立しなかった `@` の右で読んだ文字もローカル部に入る（`a@b.@c.d` は `b.@c.d`、`a@b..c@d.e` は `b..c@d.e` をリンクにする） | 右へのドメインの読みが英数字の続かない `.` で止まって不成立になると、そこまで読んだ文字を次の `@` のローカル部に含めない（`a@b.@c.d` は `.@c.d`、`a@b..c@d.e` は `..c@d.e` をリンクにする） |
| tagfilter のタグ名の後の空白 | GFM 仕様の whitespace character（スペース、タブ、LF、VT、FF、CR）。`<title\v>` も対象（CommonMark の生 HTML のタグの中の空白はスペース・タブ・改行だけなので、違いが出るのは HTML ブロックの中だけ） | VT と FF を空白としない |
| タスクのマーカーの後 | マーカーの後に、段落の内容として 1 個以上の空白文字と空白以外の内容が要る。段落の行末の空白は内容に含まれないので `- [x]` も `- [x]   ` もタスクではない。改行も空白文字なので `- [x]` / `  b` はタスクになり、改行を含む後続の空白をすべて読み進める | 行末に空白があれば内容がなくてもタスクになる（`- [x]   `）。`- [x]` / `  b` はタスクにならない |
| マーカーの中の空白文字 | スペース以外の空白文字（タブ、改行など）も未チェックのマーカーになる（`- [\t] b`、`- [` / `  ] b`） | スペースだけ |
| 項目の最初のブロックが段落でない | `- [x] a` / `  ---`（Setext 見出し）はタスクではない | タスクになり、中身は見出しになる |
| 区切り行のセルの空白 | 仕様の文章「Spaces between pipes and cell content are trimmed」の Spaces を GFM 仕様の whitespace character（スペース、タブ、LF、VT、FF、CR）と解釈し、セルの前後のどれも除いて揃えを読む（`:-:\v` と `\v:-:` は中央揃え、`\f-:\f` は右揃え） | セルの先頭の VT と FF は除くが、末尾の VT と FF は除かずに残す（実測: `:-:\v` と `:-:\f` は左揃え、`\f-:\f` は揃えなし、`\v:-:` は中央揃え） |
| 表の後の `\|` だけの行 | 空のセルだけのデータ行（空行でも他のブロックの開始でもないので表は続く。要件 3.10） | 表を終えて段落 |
| 段落の中の表の再判定 | セルの数が合わない組の後でも、同じ段落の後のヘッダ行と区切り行の組で表を始める | 一度不成立になった段落では表を始めない |
| 段落の先頭のリンク参照定義 | 定義として消費した後の最後の行をヘッダ行にする。`[x]: /u` / `a\|b` / `-\|-` は定義と表。定義だけの段落の直後の区切り行（`[x]: /u` / `:-`）は表を始めず段落になる（Setext 見出しの例 `[foo]: /url` / `===` と同じ） | 定義が `<p>[x]: /u</p>` として残り解決されない。直後の区切り行では定義の文字列をヘッダ行とする表になる |

### 仕様と実装が食い違い、実装に合わせた箇所
| 項目 | 仕様 | 採用（実装と同じ） | 理由 |
|---|---|---|---|
| ドメインの `_` | 最後の 2 区間の `_` を常に禁じる | `.`（`www.` の `.` を含む）が 11 個以上なら最後の 2 区間の `_` を許し、末尾の除去で `_` を除ける | 常に禁じると、`_` が始められる位置を作る文字でもあるため、`www._` の繰り返しのような入力で開始位置ごとにドメインを末尾まで読み直し、解析が入力長の 2 乗の時間になる（実測で 400KB に 14.7 秒。要件 12.1、12.2）。仕様の文章どおりのまま線形にするには規則に状態を持たせる設計の変更が要るので、cmark-gfm と同じ対策を採る。仕様の例には影響しない |

### 本仕様が独自に決めた箇所（仕様にも記述がなく、実装とも違う）
| 項目 | 本仕様 | 実装 | 理由 |
|---|---|---|---|
| 空セルの補完の上限 | 解析ごとに `max(65536, 表の行として読んだバイト数)`。その行の不足分を補うと上限を超える行から表を終える（その行は表に含めず、読んだバイト数にはその行を含めて比べる） | 表ごとに 524288。超えた行までを含める | 表ごとの上限では、表を繰り返すと確保量が入力の長さの定数倍（大きな定数）になる |
| 列数の上限 | なし | 65535 列 | 処理が線形なので不要 |
| 項目の先頭のリンク参照定義 | `- [x]: /u` / `  [ ] a` は、定義を除いた後の段落の先頭のマーカーでタスクになる | タスクにならない | 定義は木のブロックにならず、インライン構文から定義の有無は見えない（engine の API に段落の元の開始位置がない） |
| tight な文脈で表に続くブロック（Markdown 出力） | 表の次の兄弟が、表を中断して始まることが確かなブロック（リスト、引用、区切り線、コードブロック。markdown-renderer はコードブロックをフェンスで書く）でなければ、表の EXIT で空行を保証する（段落、表、見出し、HTML ブロック、拡張のブロックなど）。tight なリストの項目の中では、解析し直すとリストは loose になる | —（API で組んだ木の出力なので、実装の挙動との比較の対象外） | markdown-renderer は tight な文脈の兄弟を改行だけで区切り（例外は段落と段落）、表は空行か他のブロックの開始となる行でだけ終わるので、そのままでは次の段落や表が表の行として取り込まれ、表の後の内容が失われる（9.1、9.3）。tight な項目の中で隣接する段落を空行で区切る markdown-renderer の近似（9.6）と同じ扱い。空行は `ensure_blank_line` で保証し、次の兄弟の区切り（改行 1 つ）で減らない。見出しは設定や内容によって Setext で書かれ（内容の行が表の行に取り込まれる）、HTML ブロックは種類によって表を中断しないので、控えめにどれも空行で区切る（ATX で書かれる見出しの前でもリストは loose になる） |
| URL 風のテキストとテキストの境界（Markdown 出力） | 拡張オートリンクのためのテキストのエスケープは、1 つのテキストの内容だけで判定する。`.` は直前の `www` が、`:` は直前のスキームと直後の `//` が同じテキストの中にそろうときだけエスケープし、テキストの先頭は始められる位置とみなす。テキストが `http:` や `http:/` で終わる場合はエスケープしない。リンクのテキストの中の URL 風の文字列もエスケープする（`[www\.a.b](http://www.a.b)`。解析し直すと同じテキスト） | —（Markdown 出力なので、実装の挙動との比較の対象外） | 判定関数（R-M1）はテキストの内容しか受け取らない。解析で作った木では隣り合うテキストは 1 つにまとまり、テキストの直前・直後の出力は記法の記号（強調の区切り、`[`、`]`、`` ` ``、`<`、`>`、`~~`、改行など）なので、`www`・スキーム・`//` がテキストの境界にまたがることはない。テキストの先頭の `.` と `:` を控えめにエスケープすると、強調やリンクの後の `.`・`:` という普通の文章のすべてに `\` が付くので行わない。そのため、API で組んだ木の隣り合うテキスト（`ww` と `w.a.b` など）にまたがる URL 風の文字列は、解析し直すとリンクになりうる（要件 9.7 の範囲外として受け入れる）。テキストの終わりで途切れる `//` も同じ理由で見ない。加えて、折り返しでは空白の位置がソフト改行（テキストの終わり）になり、解析し直した木を出力すると逆にソフト改行が空白に戻りうるので、`:` の後が空白の場合とテキストの終わりの場合で同じ結果（偽）にしないと 2 回目の出力が 1 回目と変わる（冪等性、9.9。`Use the scheme http: for plain links.` を折り返し幅 20 で出力する場合など）。リンクのテキストを区別するにはノードの文脈が要り、R-M1 の公開の形を変えるので行わない |
| 改行を含む生 HTML のセル（Markdown 出力） | API で組んだ表のセルの子孫に、改行（LF か CR）を含む `html_inline` があれば、セルのフックが何も書かずに `AMARK_ERROR_INVALID_CHILD` を返し描画を中止する（出力先は呼び出し前に戻る）。セルの外の同じ生 HTML はそのまま書く | —（API で組んだ木の出力なので、実装の挙動との比較の対象外） | 生 HTML の内容はそのまま書くので（markdown-renderer の 1 行に収める範囲は生の内容の改行を変えない）、改行で行が割れ、解析し直すと表が保てない（9.3）。改行をスペースに置き換える近似は、標準種別 `html_inline` にフックを登録しないとできず、フックを持つ `html_inline` は markdown-renderer の強調の計画と行の判定で扱いが変わる（表の外の出力まで変わる）。解析で作った木のセルは 1 行から作られるので現れず、表の構造を満たさない木をエラーにする 13.4 と同じ扱いにする。`AMARK_ERROR_INVALID_CHILD` は「表のセルに置けない子孫」を表す（新しいエラーコードは足さない） |

## Cross-Spec Change Note

本仕様の実装のために、次の既存 spec を改訂する。各 spec の requirements.md と design.md に反映し、その spec のテストを再実行する。

### markdown-renderer（公開 API の追加 4 つ）
```c
/* R-M1: テキストのエスケープの追加 */
typedef bool (*amark_markdown_text_escape_fn_t)(amark_slice_t text, size_t offset, bool at_line_start, void *user_data);
AMARK_API amark_error_t amark_markdown_renderer_add_text_escaper(amark_markdown_renderer_t *renderer, const char *chars,
                                                                 amark_markdown_text_escape_fn_t decide, void *user_data);

/* R-M2: 現在のノードの EXIT まで、出力されるバイト c のすべての前に '\' を書く */
AMARK_API amark_error_t amark_markdown_context_push_byte_escape(amark_markdown_context_t *ctx, char c);

/* R-M3: 現在のノードの EXIT まで、出力を 1 行に収める */
AMARK_API amark_error_t amark_markdown_context_push_single_line(amark_markdown_context_t *ctx);

/* R-M4: kind（フックを持つ、子を取りうるインラインの拡張種別）の内容を強調の独立したスコープにする */
AMARK_API amark_error_t amark_markdown_renderer_set_emphasis_scope(amark_markdown_renderer_t *renderer,
                                                                   const amark_node_kind_t *kind, bool enabled);
```
- **R-M1**: `chars` は ASCII の句読点の並び。組み込みのテキストの出力と `amark_markdown_context_write_escaped` は、`chars` の文字で、組み込みの規則がまだエスケープしていないものについて `decide` を呼び、真なら `\` を前置する。`decide` が NULL なら常に前置する。`text` はそのテキストのノードの内容全体、`at_line_start` はその位置が行の内容の先頭である（または折り返しで先頭になりうる）ことを表す。`decide` と `user_data` はレンダラより長く生き、状態を持たない。登録が 1 つもなければ出力は変わらない
- **R-M2**: 組み込みの出力（テキスト、コードスパン、URL、title、生 HTML）とフックの `write` のどちらが書くバイトにも適用する。`c` は ASCII の句読点。現在のノードの EXIT で自動的に解除される（`push_prefix` と同じ寿命）
- **R-M3**: 範囲の中では、ソフト改行とハード改行をスペース 1 個として書き、折り返しを行わない
- **R-M4**: 設定した種別のノードにフックがあれば、内容の中の emphasis / strong を link の内容と同じく独立したスコープとして計画し、模擬で検証して一致しない強調を生 HTML にする（設定しない種別のフックの内容の強調は、従来どおり優先記号だけで計画し検証しない）。スコープの端（フックが内容の前後に書く出力）は句読点とみなす。パーサは取り消し線の内容を外側と同じ区切りのスタックで処理するので、外側で開いている区切りの強調の記号を、開きの計画では開いているものとして数え、模擬では内側に開きのない閉じがその記号なら生 HTML にする。外側のスコープからは、ノード全体を不透明な句読点の 1 文字とみなす（フックの出力全体の最初と最後は ASCII の句読点であることを利用者の義務とする。`~~`、`<del>`、`</del>` はどれも満たす。3.4 の 3 回目のレビューで、その他の文字とみなすと `*(_~~b~~_)*` などが往復しないことが分かり改めた）。画像の説明の中とリンクの中の扱いは外側から引き継ぐ。フックのない種別には効果がない。`kind` が子を取りうるインラインの拡張種別でなければ不正な引数のエラー。設定の解除と再設定ができる。設定を使わないレンダラの出力は変わらない（往復テスト 652 例 × 4 設定で確かめる）。計画は種別ごとのスコープが互いに素なので線形のまま
- 追加の口を使わないレンダラの出力は変わらない。既存の往復テスト（652 例 × 4 設定）と単体テストで確かめる
- 区切りの計画の公開は行わない（research.md「取り消し線の Markdown 出力は区切りの計画に参加しない」）。markdown-renderer の設計の該当の記述を改める。R-M4 は計画を公開せず、種別をスコープにするかだけを指定する
- R-M4 は 3.4 のレビューで追加した（取り消し線の中の `~~*a*_b_~~` などが、優先記号だけの計画で `~~*a**b*~~` になり往復しなかった）。markdown-renderer の requirements.md（10.14、10.15、11.10）と design.md に反映した
- 5.2 の往復テストで、組み込みの出力の判定を 2 つ改めた（公開 API は変えない。登録のエスケープもフックもないレンダラの出力は変わらず、CommonMark の往復テスト 652 例 × 4 設定で確かめる）:
  - **soft break の折り返し**: 次の text（text として書く code・HTML inline を含む）の最初の文字が、登録したテキストのエスケープ（R-M1）の対象の文字なら、行頭で安全でないものとして soft break を折り返し候補にせず改行のまま書く。登録の判定は行頭になりうるか（`at_line_start`）で結果を変えうるが、折り返し候補にした soft break は再パースで text の中の空白になり、その空白は直前の出力によっては折り返し候補にならない（code や link の開きの直後）ため、2 回目の出力でエスケープが変わっていた（`` `|` `` / `:`、`[` / `\| - \|](u)` を幅 20 で出力する場合。表を含む方言で乱択入力 4000 件あたり数十件）
  - **空白 2 つの形式の line break**: 直前の出力がフックを持つ葉のノードの出力ならバックスラッシュの形式で書く（タスクのマーカー `[ ] ` の後の空白 2 つと改行は、再パースでマーカーの後の空白として読み進められ line break が失われていた。`- [ ] \` / `| - |` を別記法 A で出力する場合）。また、行が HTML inline だけかの判定（HTML block の開始を避ける判定）で、強調と同じくフックを持ち子を取りうるインラインの種別の端を越える（開きの端はタグとして数え、閉じの端は内容へ下りる）。内容の最初が line break の取り消し線は `<del>` で書かれ、段落の先頭では `<del>` だけの行が型 7 の HTML block を始めていた（`~~\` / `b~~` を別記法 A で出力する場合）。`<del>` は再パースで HTML inline になるので、同じ判定で 2 回目の出力も変わらない
  - markdown-renderer の requirements.md（8.3 の括弧の例外に「直後の text が登録したテキストのエスケープの対象の文字で始まる soft break」を追加。soft break に限り、text の中の空白での折り返しは従来どおり候補で、行頭のエスケープは判定関数の `at_line_start` で扱う。line break の形式は 4.4 の既存の例外と 7.2 の範囲なので要件は変えない）と design.md の該当の記述（soft break の行頭で安全な次の出力、line break の形式、`at_line_start` の説明）に反映した

### commonmark
- `syntax_emphasis.c` の flanking の計算を `syntax_chars.c` の `void amark_syntax_flanking(amark_slice_t content, size_t offset, size_t run_len, bool *left, bool *right, bool *before_punct, bool *after_punct)` へ移す。強調の挙動は変えない（652 例で確かめる）
- `amark/syntax.h` と `syntax_internal.h` に本仕様の宣言を追記する。共有部品（`syntax_internal.h`）は公開しない（ライブラリ外の拡張の作者に必要な部品は、実際の要望が出てから公開を検討する）
- テスト補助 `test_spec_examples` に `info` を足す

### parser-core（文書だけ）
- `include/amark/inline_syntax.h` の先頭のコメントと design.md の線形性の契約の例は「GFM の取り消し線では `closer_class = original_len`、`match` は長さが等しく 1 か 2 なら長さ」と書いていたが、本仕様の取り消し線は長さ 2 の並びだけを積み、分類は 0、`match` は常に 2 である（2.4）。例を「長さの違う並びを積み、長さの等しい組だけを作る構文」の一般の例（`closer_class = original_len` で頭打ち、`match` は両方の `original_len` が等しく `AMARK_DELIMITER_CLASS_COUNT - 1` より小さければその長さ、頭打ちの分類では長さが等しくても 0。頭打ちの分類には長さの違う閉じ側が混ざり、長さの等しい組を作ると分類内で単調でなくなるため）に書き直し、1 つの長さだけを積む構文では分類が 1 つでよいことを足した（5.5）。API と挙動は変えない

### 変更しない spec
- node-tree、html-renderer、foundation（共有の骨組みへの追記を除く）。parser-core は上記の文書だけ。roadmap の「Existing Spec Updates」の parser-core と node-tree の項目は改訂不要（API と挙動の変更なし）として閉じる
