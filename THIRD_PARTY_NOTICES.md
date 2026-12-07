# 第三者のライセンス表記（Third-Party Notices）

Amark 本体は MIT License（`LICENSE`）で配布する。ただし、以下のファイルは第三者のデータから生成したもの、
または第三者の文書をそのまま同梱したものであり、それぞれのライセンスに従う。生成物は開発用の生成器
（`tools/`）で作り、リポジトリにコミットしている（ビルドは生成器を実行しない）。

## 1. WHATWG HTML Standard の名前付き文字参照

- 対象ファイル: `src/syntax/syntax_entity_data.c`（ライブラリに含まれる）
- 出典: HTML Standard の名前付き文字参照（Named character references）の一覧
  - https://html.spec.whatwg.org/entities.json
  - 取得日: 2026-11-29
  - SHA-256: d741d877ac77c4194c4ad526b5b4a19aef8dfe411ab840a466891cdbb9f362e6
- 著作権: Copyright © WHATWG (Apple, Google, Mozilla, Microsoft)
- ライセンス: Creative Commons Attribution 4.0 International（CC BY 4.0）
  - https://creativecommons.org/licenses/by/4.0/
- 変更: `;` で終わる名前だけを採り、`&` と `;` を除いた名前のバイト順の昇順に並べて C の配列へ変換した
  （生成器 `tools/generate_entity_table.py`）

This product includes data derived from the HTML Standard's list of named character references
(https://html.spec.whatwg.org/entities.json), © WHATWG (Apple, Google, Mozilla, Microsoft),
licensed under the Creative Commons Attribution 4.0 International License
(https://creativecommons.org/licenses/by/4.0/). The data was converted to a C table.

## 2. Unicode Character Database 16.0.0

- 対象ファイル（ライブラリに含まれる）:
  - `src/base/unicode_class_data.c`（句読点（一般カテゴリ P と S）の範囲と Zs の表）
    - 出典: https://www.unicode.org/Public/16.0.0/ucd/UnicodeData.txt
    - SHA-256: ff58e5823bd095166564a006e47d111130813dcf8bf234ef79fa51a870edb48f
  - `src/syntax/syntax_case_fold_data.c`（大文字小文字の畳み込み（状態 C と F）の表）
    - 出典: https://www.unicode.org/Public/16.0.0/ucd/CaseFolding.txt
    - SHA-256: 6f1f9c588eb4a5c718d9e8f93b782685e5c7fec872cf05e8e6878053599e09bb
- 版: Unicode 16.0.0
- ライセンス: Unicode License v3（全文は下記）
  - https://www.unicode.org/license.txt
- 変更: 必要な性質だけを採り、C の配列へ変換した（生成器 `tools/generate_unicode_tables.py`）

```text
UNICODE LICENSE V3

COPYRIGHT AND PERMISSION NOTICE

Copyright © 1991-2024 Unicode, Inc.

NOTICE TO USER: Carefully read the following legal agreement. BY
DOWNLOADING, INSTALLING, COPYING OR OTHERWISE USING DATA FILES, AND/OR
SOFTWARE, YOU UNEQUIVOCALLY ACCEPT, AND AGREE TO BE BOUND BY, ALL OF THE
TERMS AND CONDITIONS OF THIS AGREEMENT. IF YOU DO NOT AGREE, DO NOT
DOWNLOAD, INSTALL, COPY, DISTRIBUTE OR USE THE DATA FILES OR SOFTWARE.

Permission is hereby granted, free of charge, to any person obtaining a
copy of data files and any associated documentation (the "Data Files") or
software and any associated documentation (the "Software") to deal in the
Data Files or Software without restriction, including without limitation
the rights to use, copy, modify, merge, publish, distribute, and/or sell
copies of the Data Files or Software, and to permit persons to whom the
Data Files or Software are furnished to do so, provided that either (a)
this copyright and permission notice appear with all copies of the Data
Files or Software, or (b) this copyright and permission notice appear in
associated Documentation.

THE DATA FILES AND SOFTWARE ARE PROVIDED "AS IS", WITHOUT WARRANTY OF ANY
KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT OF
THIRD PARTY RIGHTS.

IN NO EVENT SHALL THE COPYRIGHT HOLDER OR HOLDERS INCLUDED IN THIS NOTICE
BE LIABLE FOR ANY CLAIM, OR ANY SPECIAL INDIRECT OR CONSEQUENTIAL DAMAGES,
OR ANY DAMAGES WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS,
WHETHER IN AN ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION,
ARISING OUT OF OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THE DATA
FILES OR SOFTWARE.

Except as contained in this notice, the name of a copyright holder shall
not be used in advertising or otherwise to promote the sale, use or other
dealings in these Data Files or Software without prior written
authorization of the copyright holder.
```

## 3. CommonMark Spec 0.31.2（テストデータ）

- 対象ファイル: `tests/data/commonmark/spec-0.31.2.txt`（テストデータとしてだけ同梱する。ライブラリには
  含まれず、インストールもされない）
- 著者: John MacFarlane
- 出典: https://github.com/commonmark/commonmark-spec のタグ 0.31.2 の spec.txt
- ライセンス: Creative Commons Attribution-ShareAlike 4.0 International（CC BY-SA 4.0）
  - https://creativecommons.org/licenses/by-sa/4.0/
- 変更: していない。詳細（SHA-256 など）は `tests/data/commonmark/LICENSE.txt` に記す

## 4. GitHub Flavored Markdown Spec（テストデータ）

- 対象ファイル: `tests/data/gfm/spec-0.29.0.gfm.14.txt`（テストデータとしてだけ同梱する。ライブラリには
  含まれず、インストールもされない）
- 著者: John MacFarlane（元になった CommonMark Spec）。GFM の拡張の節は GitHub による
- 出典: https://github.com/github/cmark-gfm のタグ 0.29.0.gfm.14（コミット
  `7fe8904ee31fa24b772ae565c4908b1394850de6`）の test/spec.txt
- ライセンス: Creative Commons Attribution-ShareAlike 4.0 International（CC BY-SA 4.0）
  - https://creativecommons.org/licenses/by-sa/4.0/
- 変更: していない。詳細（SHA-256 など）は `tests/data/gfm/LICENSE.txt` に記す
