#!/usr/bin/env python3
# Copyright (c) 2026 The Amark Authors
# SPDX-License-Identifier: MIT
"""Unicode 16.0.0 の文字データベースから Amark の静的な表を生成する（開発時だけの生成器）。

使い方:
    python3 tools/generate_unicode_tables.py <UnicodeData.txt> <CaseFolding.txt> \\
        --class-output src/base/unicode_class_data.c \\
        --fold-output src/syntax/syntax_case_fold_data.c

入力は https://www.unicode.org/Public/16.0.0/ucd/ の UnicodeData.txt と CaseFolding.txt。
- UnicodeData.txt: 範囲の行（"<..., First>" と "<..., Last>"）を展開して一般カテゴリを判定し、
  0x80 以上の句読点（一般カテゴリ P と S）の範囲（隣接するものはまとめる）と Zs の文字を
  src/base/unicode_class_data.c に出力する
- CaseFolding.txt: 状態 C と F の畳み込みを src/syntax/syntax_case_fold_data.c に出力する

各出力の先頭には、定型ヘッダ、生成物である旨、出典の URL・版・入力の SHA-256、Unicode License v3 の
全文を記す。出力は入力だけで決まる（コードポイントの昇順に並べ、日時などを含めない）。
ライブラリのビルドと CI はこの生成器を実行しない。Python 3.8 以上の標準ライブラリだけを使う。
"""

import argparse
import hashlib
import sys

UNICODE_VERSION = "16.0.0"
UCD_BASE_URL = "https://www.unicode.org/Public/" + UNICODE_VERSION + "/ucd/"
MAX_CODE_POINT = 0x10FFFF
MAX_FOLD = 3

# Unicode License v3（https://www.unicode.org/license.txt）。著作権の年は Unicode 16.0.0 の
# データファイルの表記（© 2024 Unicode®, Inc.）に合わせる
UNICODE_LICENSE = """UNICODE LICENSE V3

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
"""

COPYRIGHT_HEADER = """/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */
"""


class InputError(Exception):
    """入力のデータが期待する形式でない"""


def read_input(path):
    """入力ファイルをバイト列として読み、(UTF-8 の文字列, SHA-256 の 16 進数) を返す"""
    with open(path, "rb") as f:
        data = f.read()
    return data.decode("utf-8"), hashlib.sha256(data).hexdigest()


def parse_code_point(text, where):
    value = int(text, 16)
    if value > MAX_CODE_POINT:
        raise InputError("%s: code point out of range: %s" % (where, text))
    return value


def parse_unicode_data(text):
    """UnicodeData.txt を読み、{コードポイント: 一般カテゴリ} を返す（範囲の行は展開する）"""
    categories = {}
    range_start = None
    for number, line in enumerate(text.splitlines(), 1):
        if not line.strip():
            continue
        where = "UnicodeData.txt:%d" % number
        fields = line.split(";")
        if len(fields) != 15:
            raise InputError("%s: expected 15 fields" % where)
        cp = parse_code_point(fields[0], where)
        name = fields[1]
        category = fields[2]
        if name.endswith(", First>"):
            if range_start is not None:
                raise InputError("%s: nested range" % where)
            range_start = (cp, category)
            continue
        if name.endswith(", Last>"):
            if (range_start is None) or (range_start[1] != category) or (range_start[0] > cp):
                raise InputError("%s: unmatched range" % where)
            for c in range(range_start[0], cp + 1):
                categories[c] = category
            range_start = None
            continue
        if range_start is not None:
            raise InputError("%s: unterminated range" % where)
        if cp in categories:
            raise InputError("%s: duplicate code point" % where)
        categories[cp] = category
    if range_start is not None:
        raise InputError("UnicodeData.txt: unterminated range at end of file")
    return categories


def build_ranges(code_points):
    """昇順のコードポイントの列を、隣接するものをまとめた閉区間 [first, last] の列にする"""
    ranges = []
    for cp in code_points:
        if ranges and (ranges[-1][1] + 1 == cp):
            ranges[-1][1] = cp
        else:
            ranges.append([cp, cp])
    return ranges


def parse_case_folding(text):
    """CaseFolding.txt を読み、状態 C と F の [(元, [先...])] を元の昇順で返す"""
    lines = text.splitlines()
    expected = "# CaseFolding-%s.txt" % UNICODE_VERSION
    if (not lines) or (lines[0].strip() != expected):
        raise InputError("CaseFolding.txt: first line must be '%s'" % expected)
    folds = {}
    for number, line in enumerate(lines, 1):
        body = line.split("#", 1)[0].strip()
        if not body:
            continue
        where = "CaseFolding.txt:%d" % number
        fields = [field.strip() for field in body.split(";")]
        if (len(fields) != 4) or (fields[3] != ""):
            raise InputError("%s: expected '<code>; <status>; <mapping>;'" % where)
        status = fields[1]
        if status not in ("C", "F", "S", "T"):
            raise InputError("%s: unknown status %s" % (where, status))
        if status not in ("C", "F"):
            continue
        cp = parse_code_point(fields[0], where)
        mapping = [parse_code_point(part, where) for part in fields[2].split()]
        if not (1 <= len(mapping) <= MAX_FOLD):
            raise InputError("%s: mapping length must be 1 to %d" % (where, MAX_FOLD))
        if cp in folds:
            raise InputError("%s: duplicate code point for statuses C and F" % where)
        folds[cp] = mapping
    return [(cp, folds[cp]) for cp in sorted(folds)]


def comment_lines(text, indent):
    """複数行の文字列を C のブロックコメントの行（" * " で始まる）にする。空行は " *" にする"""
    out = []
    for line in text.splitlines():
        if line:
            out.append(" * " + indent + line)
        else:
            out.append(" *")
    return out


def file_header(intro, source_name, sha256, content):
    lines = [COPYRIGHT_HEADER.rstrip("\n"), "", "/*"]
    lines.append(" * Generated by tools/generate_unicode_tables.py. DO NOT EDIT.")
    lines.append(" * 生成物。手で編集せず、生成器を再実行して作り直す:")
    lines.append(" *   python3 tools/generate_unicode_tables.py <UnicodeData.txt> <CaseFolding.txt>")
    lines.append(" *       --class-output src/base/unicode_class_data.c --fold-output src/syntax/syntax_case_fold_data.c")
    lines.append(" *")
    lines.append(" * 出典: Unicode %s Unicode Character Database (UCD)" % UNICODE_VERSION)
    lines.append(" *   " + UCD_BASE_URL + source_name)
    lines.append(" *   Version: Unicode " + UNICODE_VERSION)
    lines.append(" *   SHA-256: " + sha256)
    lines.append(" * ライセンス: Unicode License v3（全文は下記。THIRD_PARTY_NOTICES.md にも記す）")
    lines.append(" *")
    lines.extend(comment_lines(intro, ""))
    lines.append(" *")
    lines.extend(comment_lines(content, ""))
    lines.append(" *")
    lines.append(" * ---- Unicode License v3 ----")
    lines.append(" *")
    lines.extend(comment_lines(UNICODE_LICENSE, "  "))
    lines.append(" */")
    return "\n".join(lines) + "\n"


def hex_cp(cp):
    return "0x%04Xu" % cp


def emit_rows(items, per_line):
    """表の項目の文字列を per_line 個ずつ 1 行に並べ、字下げした行の列を返す"""
    rows = []
    for i in range(0, len(items), per_line):
        rows.append("    " + " ".join(item + "," for item in items[i:i + per_line]))
    return rows


def generate_class_data(categories, sha256):
    punctuation = sorted(cp for cp, cat in categories.items() if (cp >= 0x80) and (cat[0] in ("P", "S")))
    whitespace = sorted(cp for cp, cat in categories.items() if (cp >= 0x80) and (cat == "Zs"))
    ranges = build_ranges(punctuation)
    if (not ranges) or (not whitespace):
        raise InputError("UnicodeData.txt: no punctuation or Zs code points found")

    intro = (
        "Amark の非公開の共有モジュール UnicodeClass（src/base/unicode_class.h）の表。\n"
        "0x80 未満（ASCII）は src/base/unicode_class.c が表を引かずに判定するため、0x80 以上だけを持つ。"
    )
    content = (
        "内容:\n"
        "- amark_unicode_punctuation_ranges: 一般カテゴリ P（Pc Pd Pe Pf Pi Po Ps）と S（Sc Sk Sm So）の\n"
        "  コードポイントの閉区間 {first, last}。first の昇順で、隣接する区間はまとめてある（%d 区間、%d 文字）\n"
        "- amark_unicode_whitespace_chars: 一般カテゴリ Zs のコードポイントの昇順（%d 文字）\n"
        "変更: UnicodeData.txt の範囲の行を展開し、C の配列へ変換した" % (len(ranges), len(punctuation), len(whitespace))
    )

    out = [file_header(intro, "UnicodeData.txt", sha256, content)]
    out.append('#include "base/unicode_class.h"\n')
    out.append("\n#include <stddef.h>\n#include <stdint.h>\n")
    out.append("\n/* 句読点（P と S）の閉区間。first の昇順 */\n")
    out.append("/* clang-format off */\n")
    out.append("const amark_unicode_range_t amark_unicode_punctuation_ranges[] = {\n")
    items = ["{%s, %s}" % (hex_cp(first), hex_cp(last)) for first, last in ranges]
    out.append("\n".join(emit_rows(items, 4)) + "\n")
    out.append("};\n")
    out.append("/* clang-format on */\n")
    out.append("\nconst size_t amark_unicode_punctuation_range_count =\n")
    out.append("    sizeof(amark_unicode_punctuation_ranges) / sizeof(amark_unicode_punctuation_ranges[0]);\n")
    out.append("\n/* 空白（Zs）。昇順 */\n")
    out.append("/* clang-format off */\n")
    out.append("const uint32_t amark_unicode_whitespace_chars[] = {\n")
    out.append("\n".join(emit_rows([hex_cp(cp) for cp in whitespace], 8)) + "\n")
    out.append("};\n")
    out.append("/* clang-format on */\n")
    out.append("\nconst size_t amark_unicode_whitespace_char_count =\n")
    out.append("    sizeof(amark_unicode_whitespace_chars) / sizeof(amark_unicode_whitespace_chars[0]);\n")
    return "".join(out)


def generate_fold_data(folds, sha256):
    intro = (
        "Amark の規則の層（src/syntax/）専用の大文字小文字の畳み込みの表。リンクのラベルの正規化だけが\n"
        "amark_syntax_case_fold（src/syntax/syntax_chars.c）から二分探索で引く。"
    )
    content = (
        "内容:\n"
        "- amark_syntax_case_folds: CaseFolding.txt の状態 C と F の {元, 先の個数, 先 3 個}（%d 項目）。\n"
        "  元の昇順で重複がない。先の個数を超える分は 0\n"
        "変更: 状態 C と F の行だけを採り（S と T は採らない）、C の配列へ変換した" % len(folds)
    )

    out = [file_header(intro, "CaseFolding.txt", sha256, content)]
    out.append('#include "syntax/syntax_internal.h"\n')
    out.append("\n#include <stddef.h>\n")
    out.append("\n/* 畳み込み（状態 C と F）。元の昇順 */\n")
    out.append("/* clang-format off */\n")
    out.append("const amark_syntax_case_fold_entry_t amark_syntax_case_folds[] = {\n")
    items = []
    for cp, mapping in folds:
        padded = mapping + [0] * (MAX_FOLD - len(mapping))
        items.append("{%s, %du, {%s}}" % (hex_cp(cp), len(mapping), ", ".join(hex_cp(c) for c in padded)))
    out.append("\n".join(emit_rows(items, 2)) + "\n")
    out.append("};\n")
    out.append("/* clang-format on */\n")
    out.append("\nconst size_t amark_syntax_case_fold_count = sizeof(amark_syntax_case_folds) / sizeof(amark_syntax_case_folds[0]);\n")
    return "".join(out)


def write_output(path, text):
    # 改行を LF に固定する（OS によらず同じバイト列を出力する）
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


def main(argv):
    parser = argparse.ArgumentParser(description="Generate Amark Unicode tables from the Unicode %s UCD." % UNICODE_VERSION)
    parser.add_argument("unicode_data", help="path to UnicodeData.txt")
    parser.add_argument("case_folding", help="path to CaseFolding.txt")
    parser.add_argument("--class-output", required=True, help="output path of src/base/unicode_class_data.c")
    parser.add_argument("--fold-output", required=True, help="output path of src/syntax/syntax_case_fold_data.c")
    args = parser.parse_args(argv)

    try:
        unicode_text, unicode_sha = read_input(args.unicode_data)
        folding_text, folding_sha = read_input(args.case_folding)
        class_data = generate_class_data(parse_unicode_data(unicode_text), unicode_sha)
        fold_data = generate_fold_data(parse_case_folding(folding_text), folding_sha)
    except (OSError, UnicodeDecodeError, ValueError, InputError) as e:
        print("generate_unicode_tables.py: error: %s" % e, file=sys.stderr)
        return 1

    write_output(args.class_output, class_data)
    write_output(args.fold_output, fold_data)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
