# テスト。トップレベル構成で AMARK_BUILD_TESTS と BUILD_TESTING が真のときだけ読み込まれる。
#
# 追記専用: 後続の spec は spec 名のコメント付きブロックを末尾に追記し、自分のモジュールの
# テストを次の形で登録する（他の spec のブロックや本 spec の行を書き換えない）。
#   naos_add_executable(amark_<module>_test SOURCES <module>_test.c LIBRARIES Amark::amark amark_test_support)
#   amark_target_warnings(amark_<module>_test)
# CTest 名は amark_<module>_test.<suite>.<test> になる。テストは公開ヘッダ（<amark/...>）と
# テスト補助のヘッダ（"support/test_<area>.h"）だけを include し、src/ を include しない。
# テスト補助を追加する spec は、同じブロックで support/test_<area>.{h,c} を作り、
#   target_sources(amark_test_support PRIVATE support/test_<area>.c)
# で amark_test_support のソース一覧に追記する。

# このディレクトリのターゲット（テスト実行ファイルとヘッダ検査）は C99・拡張無効、C++ は C++11 とする
set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

enable_language(CXX)
set(CMAKE_CXX_STANDARD 11)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(FetchContent)
FetchContent_Declare(Naos
    GIT_REPOSITORY https://github.com/vabelorg/naos.git
    GIT_TAG v0.4.0
)
FetchContent_MakeAvailable(Naos)

# foundation
# テスト補助の静的ライブラリ。ライブラリ本体には含めず、公開 API だけを使う。補助のヘッダは
# tests/ からの相対パス（"support/test_<area>.h"）で include する
add_library(amark_test_support STATIC support/test_allocator.c)
target_include_directories(amark_test_support PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(amark_test_support PUBLIC Amark::amark)
amark_target_warnings(amark_test_support)

naos_add_executable(amark_version_test SOURCES version_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_version_test)
# ビルド定義が version.h から読んだバージョンをテストへ渡し、ヘッダの値と一致することを確かめる
target_compile_definitions(amark_version_test PRIVATE TEST_PROJECT_VERSION="${PROJECT_VERSION}")

naos_add_executable(amark_error_test SOURCES error_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_error_test)

naos_add_executable(amark_memory_test SOURCES memory_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_memory_test)

naos_add_executable(amark_slice_test SOURCES slice_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_slice_test)

naos_add_executable(amark_utf8_test SOURCES utf8_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_utf8_test)

naos_add_executable(amark_buffer_test SOURCES buffer_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_buffer_test)

# C++ から包括ヘッダを include して公開 API を呼べることを確かめる（後続 spec は
# cxx_header_test.cpp に自分のブロックを追記する。ここの登録は変えない）
naos_add_executable(amark_cxx_header_test SOURCES cxx_header_test.cpp LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_cxx_header_test)

# 公開ヘッダの単独 include 検査。include/amark/*.h のそれぞれについて、そのヘッダだけを
# include する翻訳単位をビルドツリーに生成し、オブジェクトライブラリとして既定のビルドに含める。
# Amark::amark からは公開の include パスと定義だけが伝わり、src/ は include パスに入らないため、
# 公開ヘッダが非公開ヘッダに依存していればコンパイルに失敗する。公開ヘッダを追加すると
# 次の構成で自動的に対象になる（ここを書き換える必要はない）。
file(GLOB amark_public_headers CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/include/amark/*.h")
set(amark_header_check_sources "")
foreach(amark_header IN LISTS amark_public_headers)
    get_filename_component(amark_header_name "${amark_header}" NAME_WE)
    set(amark_header_check_source "${CMAKE_CURRENT_BINARY_DIR}/header_check/${amark_header_name}_header_check.c")
    # ヘッダがマクロだけでも空の翻訳単位にならないよう、ダミーの宣言を 1 つ置く
    file(CONFIGURE OUTPUT "${amark_header_check_source}" CONTENT
"/* tests/CMakeLists.txt が生成: <amark/${amark_header_name}.h> が単独でコンパイルできることを確かめる */
#include <amark/${amark_header_name}.h>

extern int header_check_${amark_header_name};
" @ONLY)
    list(APPEND amark_header_check_sources "${amark_header_check_source}")
endforeach()
add_library(amark_header_check OBJECT ${amark_header_check_sources})
target_link_libraries(amark_header_check PRIVATE Amark::amark)
amark_target_warnings(amark_header_check)

# ソースヘッダ表記の検査。include/、src/、tests/ の *.c、*.h、*.cpp の先頭 5 行以内に
# 著作権表記と SPDX 表記があることを cmake -P で確かめる（コンパイラに依存せず全 OS で動く）。
# 対象のファイルは実行のたびに列挙するため、後続 spec のソースは自動的に対象になる。
add_test(NAME amark.source_headers
    COMMAND "${CMAKE_COMMAND}" "-DAMARK_SOURCE_DIR=${PROJECT_SOURCE_DIR}"
            -P "${PROJECT_SOURCE_DIR}/cmake/AmarkCheckSourceHeaders.cmake")

# node-tree
naos_add_executable(amark_node_kind_test SOURCES node_kind_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_node_kind_test)

naos_add_executable(amark_node_registry_test SOURCES node_registry_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_node_registry_test)

naos_add_executable(amark_node_test SOURCES node_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_node_test)

naos_add_executable(amark_node_value_test SOURCES node_value_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_node_value_test)

naos_add_executable(amark_node_edit_test SOURCES node_edit_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_node_edit_test)

naos_add_executable(amark_node_iter_test SOURCES node_iter_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_node_iter_test)

naos_add_executable(amark_node_normalize_test SOURCES node_normalize_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_node_normalize_test)

# 振り分け走査は非公開で export しないため、src/tree/node_walk.c をテスト実行ファイルへ直接コンパイルし、
# src/ を include パスに加えて tree/node_walk.h を include する（node_walk.c は公開 API だけを呼ぶ）
naos_add_executable(amark_node_walk_test
    SOURCES node_walk_test.c ${PROJECT_SOURCE_DIR}/src/tree/node_walk.c
    LIBRARIES Amark::amark amark_test_support)
target_include_directories(amark_node_walk_test PRIVATE ${PROJECT_SOURCE_DIR}/src)
amark_target_warnings(amark_node_walk_test)

# parser-core
# 木を S 式風の文字列にする補助と、テスト用の構文（拡張）を作る補助をテスト補助ライブラリへ加える
target_sources(amark_test_support PRIVATE support/test_tree_dump.c support/test_syntax.c)

naos_add_executable(amark_test_tree_dump_test SOURCES test_tree_dump_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_test_tree_dump_test)

naos_add_executable(amark_extension_test SOURCES extension_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_extension_test)

naos_add_executable(amark_dialect_test SOURCES dialect_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_dialect_test)

naos_add_executable(amark_parser_input_test SOURCES parser_input_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_parser_input_test)

naos_add_executable(amark_parser_fallback_test SOURCES parser_fallback_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_parser_fallback_test)

naos_add_executable(amark_parser_stream_test SOURCES parser_stream_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_parser_stream_test)

naos_add_executable(amark_block_syntax_test SOURCES block_syntax_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_block_syntax_test)

naos_add_executable(amark_paragraph_test SOURCES paragraph_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_paragraph_test)

naos_add_executable(amark_inline_syntax_test SOURCES inline_syntax_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_inline_syntax_test)

naos_add_executable(amark_inline_delimiter_test SOURCES inline_delimiter_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_inline_delimiter_test)

naos_add_executable(amark_inline_bracket_test SOURCES inline_bracket_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_inline_bracket_test)

naos_add_executable(amark_parser_error_test SOURCES parser_error_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_parser_error_test)

naos_add_executable(amark_parser_limits_test SOURCES parser_limits_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_parser_limits_test)

# html-renderer
# 手組みの木を簡潔に作る補助をテスト補助ライブラリへ加える
target_sources(amark_test_support PRIVATE support/test_tree.c)

naos_add_executable(amark_test_tree_test SOURCES test_tree_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_test_tree_test)

naos_add_executable(amark_html_escape_test SOURCES html_escape_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_html_escape_test)

naos_add_executable(amark_html_render_test SOURCES html_render_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_html_render_test)

naos_add_executable(amark_html_block_test SOURCES html_block_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_html_block_test)

naos_add_executable(amark_html_inline_test SOURCES html_inline_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_html_inline_test)

naos_add_executable(amark_html_options_test SOURCES html_options_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_html_options_test)

naos_add_executable(amark_html_hook_test SOURCES html_hook_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_html_hook_test)

naos_add_executable(amark_html_commonmark_test SOURCES html_commonmark_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_html_commonmark_test)

# commonmark
# 規則（src/syntax/）のテストと、CommonMark 方言プリセット（src/preset/）のテスト
naos_add_executable(amark_syntax_rule_test SOURCES syntax_rule_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_syntax_rule_test)

naos_add_executable(amark_cmark_dialect_test SOURCES cmark_dialect_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_cmark_dialect_test)

# commonmark: 適合テストの土台
# spec.txt（tests/data/commonmark/spec-0.31.2.txt）の例の抽出器をテスト補助ライブラリへ加え、そのテストを
# 登録する。spec.txt のパスはコンパイル定義 AMARK_CMARK_SPEC_PATH で渡す
set(amark_cmark_spec_path "${PROJECT_SOURCE_DIR}/tests/data/commonmark/spec-0.31.2.txt")
target_sources(amark_test_support PRIVATE support/test_spec_examples.c)

naos_add_executable(amark_test_spec_examples_test SOURCES test_spec_examples_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_test_spec_examples_test)
target_compile_definitions(amark_test_spec_examples_test PRIVATE AMARK_CMARK_SPEC_PATH="${amark_cmark_spec_path}")

# 適合テスト。CTest の合格条件は、例の数 652、全例の期待 HTML とのバイト比較（生 HTML と危険な URL を許可した
# HTML）、全例の 1 バイトずつの供給と一括の解析の同一性、木の文字列の UTF-8 妥当性、処理後の生存ブロック数 0。
# 手動の報告として `amark_cmark_spec_test --summary [spec.txt のパス]` で節ごとの一致数を出せる（Naos を通さない）
naos_add_executable(amark_cmark_spec_test SOURCES cmark_spec_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_cmark_spec_test)
target_compile_definitions(amark_cmark_spec_test PRIVATE AMARK_CMARK_SPEC_PATH="${amark_cmark_spec_path}")

# commonmark: データと文字のテスト
# 共有の文字分類（src/base/unicode_class.c）と規則の層の文字の共有部品（src/syntax/syntax_chars.c）は非公開で
# export しないため、生成物の表とともにテスト実行ファイルへ直接コンパイルし、src/ を include パスに加えて
# base/unicode_class.h と syntax/syntax_internal.h を include する（これらのソースは公開 API だけを呼ぶ）。
# 名前付き文字参照の表（src/syntax/syntax_entity_data.c）も同じく直接コンパイルして検査する。
# 生成物の先頭の記録を読む検査のため、ソースディレクトリをコンパイル定義 AMARK_SOURCE_DIR で渡す
naos_add_executable(amark_syntax_data_test
    SOURCES syntax_data_test.c
        ${PROJECT_SOURCE_DIR}/src/base/unicode_class.c
        ${PROJECT_SOURCE_DIR}/src/base/unicode_class_data.c
        ${PROJECT_SOURCE_DIR}/src/syntax/syntax_chars.c
        ${PROJECT_SOURCE_DIR}/src/syntax/syntax_case_fold_data.c
        ${PROJECT_SOURCE_DIR}/src/syntax/syntax_entity_data.c
    LIBRARIES Amark::amark amark_test_support)
target_include_directories(amark_syntax_data_test PRIVATE ${PROJECT_SOURCE_DIR}/src)
amark_target_warnings(amark_syntax_data_test)
target_compile_definitions(amark_syntax_data_test PRIVATE AMARK_SOURCE_DIR="${PROJECT_SOURCE_DIR}")

# commonmark: インライン構文の境界のテスト
# 規則の層の共有部品（文字参照の復号とエスケープの解決 src/syntax/syntax_entity_decode.c と、その依存の文字の
# 共有部品・共有の文字分類・生成物の表）は非公開で export しないため、テスト実行ファイルへ直接コンパイルし、
# src/ を include パスに加えて syntax/syntax_internal.h を include する（これらのソースは公開 API だけを呼ぶ）
naos_add_executable(amark_syntax_inline_test
    SOURCES syntax_inline_test.c
        ${PROJECT_SOURCE_DIR}/src/base/unicode_class.c
        ${PROJECT_SOURCE_DIR}/src/base/unicode_class_data.c
        ${PROJECT_SOURCE_DIR}/src/syntax/syntax_chars.c
        ${PROJECT_SOURCE_DIR}/src/syntax/syntax_case_fold_data.c
        ${PROJECT_SOURCE_DIR}/src/syntax/syntax_entity_data.c
        ${PROJECT_SOURCE_DIR}/src/syntax/syntax_entity_decode.c
        ${PROJECT_SOURCE_DIR}/src/syntax/syntax_link_scan.c
        ${PROJECT_SOURCE_DIR}/src/syntax/syntax_html_scan.c
    LIBRARIES Amark::amark amark_test_support)
target_include_directories(amark_syntax_inline_test PRIVATE ${PROJECT_SOURCE_DIR}/src)
amark_target_warnings(amark_syntax_inline_test)

# commonmark: ブロック構文の境界のテスト
# 規則は公開 API（amark_syntax_*_create と amark_dialect_*）で組み立てた方言の解析で確かめる。規則の層の
# 桁の共有部品（src/syntax/syntax_block_util.c）は非公開で export しないため、テスト実行ファイルへ直接
# コンパイルし、src/ を include パスに加えて syntax/syntax_internal.h を include する（このソースは公開 API
# だけを呼ぶ）
naos_add_executable(amark_syntax_block_test
    SOURCES syntax_block_test.c
        ${PROJECT_SOURCE_DIR}/src/syntax/syntax_block_util.c
    LIBRARIES Amark::amark amark_test_support)
target_include_directories(amark_syntax_block_test PRIVATE ${PROJECT_SOURCE_DIR}/src)
amark_target_warnings(amark_syntax_block_test)

# commonmark: 病的入力のテスト
# cmark の病的入力の類型ごとに、簡易変換の CPU 時間（1 類型 5 秒以内）と計測アロケータの bytes_peak（入力長の
# 定数倍）の上限と、規定の HTML を確かめる。実行ファイル全体の上限として CTest の TIMEOUT 300 秒を設ける
naos_add_executable(amark_cmark_pathological_test
    SOURCES cmark_pathological_test.c
    LIBRARIES Amark::amark amark_test_support
    PROPERTIES TIMEOUT 300)
amark_target_warnings(amark_cmark_pathological_test)

# commonmark: 失敗注入のテスト
# 17 の規則の生成、方言プリセットの生成、全構文を含む代表的な文書の解析（一括・断片の供給・簡易パース）、
# 簡易変換について、確保の n 回目の失敗を成功するまで順に注入し、各回で確保失敗かつ出力先が不変、または成功で
# あることと、後片付けの後の生存ブロック数 0 を確かめる
naos_add_executable(amark_cmark_error_test SOURCES cmark_error_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_cmark_error_test)

# markdown-renderer
# 描画の入口のテスト（引数、設定の検証、追記、区切り、起点の末尾、決定性、フックの登録、巻き戻し、資源）
naos_add_executable(amark_markdown_render_test SOURCES markdown_render_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_markdown_render_test)

# 文脈依存のエスケープのテスト（text のエスケープ表の各行の出力と、commonmark で再パースした text の一致）
naos_add_executable(amark_markdown_escape_test SOURCES markdown_escape_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_markdown_escape_test)

# 標準ブロック種別（リスト以外）の出力のテスト（見出しの形式の選択、区切り線の文字、フェンス、HTML block、
# ブロック引用のプレフィックスと空行の `>`、空白の保持と除去、commonmark で再パースした HTML の一致）
naos_add_executable(amark_markdown_block_test SOURCES markdown_block_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_markdown_block_test)

# 標準インライン種別（強調以外）の出力のテスト（soft break、line break の 2 形式、コードスパン、リンクと画像、
# オートリンクの形と子の省略、HTML inline、commonmark で再パースした HTML の一致）
naos_add_executable(amark_markdown_inline_test SOURCES markdown_inline_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_markdown_inline_test)

# 強調の区切り文字の計画のテスト（単語内、日本語の文、非 ASCII の句読点の隣の置換、入れ子と隣接の区切り、両用の開き、
# 内容の先頭・末尾の空白、リンクの中の強調、優先記号の設定、commonmark で再パースした HTML の一致）
naos_add_executable(amark_markdown_emphasis_test SOURCES markdown_emphasis_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_markdown_emphasis_test)

# 整形オプションのテスト（各記法の選択の出力、段落の折り返し: 幅 20、行頭がブロックの構文を始めうる位置と連続する
# 空白で折り返さないこと、プレフィックスを含む桁、長い単語、soft break の詰め直しと保持、見出し・コード・リンク先・
# title で折り返さないこと、commonmark で再パースした HTML の一致と再描画の同一性）
naos_add_executable(amark_markdown_options_test SOURCES markdown_options_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_markdown_options_test)

# フックのテスト（拡張種別への追加と呼び出しの回数、標準種別の上書き・置き換え・解除、利用者データ、子の省略の後の
# EXIT とフレーム・プレフィックスの釣り合い、組み込みへの委譲、未登録の拡張種別の透過と区切り、フックのエラーでの
# 中止と巻き戻し、コンテキストの各操作、プレフィックスの自動の戻しと不正な操作、パーサなしの登録）
naos_add_executable(amark_markdown_hook_test SOURCES markdown_hook_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_markdown_hook_test)

# 往復テストと冪等性テスト（CommonMark 仕様 0.31.2 の全 652 例。設定 4 組: 既定、別記法 A、別記法 B、折り返し幅 20。
# 各組で、元の木と出力を再パースした木の HTML（生 HTML と危険な URL を許可。折り返しでは soft break を空白）の
# バイト比較と、再パースした木の再描画の同一性を確かめる。除外一覧（初期は空）、失敗の報告、処理後の生存ブロック数 0）
naos_add_executable(amark_markdown_roundtrip_test SOURCES markdown_roundtrip_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_markdown_roundtrip_test)
target_compile_definitions(amark_markdown_roundtrip_test PRIVATE AMARK_CMARK_SPEC_PATH="${amark_cmark_spec_path}")

# gfm: 固定した GFM 仕様（tests/data/gfm/spec-0.29.0.gfm.14.txt。cmark-gfm 0.29.0.gfm.14 の test/spec.txt）の
# パスをコンパイル定義 AMARK_GFM_SPEC_PATH で渡す。抽出器のテストは固定したファイルの SHA-256 と例の数を確かめる
set(amark_gfm_spec_path "${PROJECT_SOURCE_DIR}/tests/data/gfm/spec-0.29.0.gfm.14.txt")
target_compile_definitions(amark_test_spec_examples_test PRIVATE AMARK_GFM_SPEC_PATH="${amark_gfm_spec_path}")

# gfm: テーブルの規則のテスト。規則の層の共有部品 TableScan（src/syntax/syntax_table_scan.c）の単体テストと、
# テーブルの規則の公開 API（生成関数とアクセサ）と、テーブルだけを足した CommonMark 方言でのブロック構文のテスト。
# 共有部品は非公開で export しないため、テスト実行ファイルへ直接コンパイルし、src/ を include パスに加えて
# syntax/syntax_internal.h を include する（このソースは公開 API だけを呼ぶ）。静的リンクでは、直接コンパイルした
# 定義でライブラリの syntax_table.c の参照が解決され、アーカイブの syntax_table_scan.c は取り込まれないため
# 二重定義にならない
naos_add_executable(amark_syntax_table_test
    SOURCES syntax_table_test.c
        ${PROJECT_SOURCE_DIR}/src/syntax/syntax_table_scan.c
    LIBRARIES Amark::amark amark_test_support)
target_include_directories(amark_syntax_table_test PRIVATE ${PROJECT_SOURCE_DIR}/src)
amark_target_warnings(amark_syntax_table_test)

# gfm: 拡張オートリンクの規則のテスト。規則の層の共有部品 AutolinkScan（src/syntax/syntax_extended_autolink_scan.c）の
# 単体テストと、拡張オートリンクの規則の生成関数と、拡張オートリンクだけを足した CommonMark 方言での URL のインライン
# 構文とメールアドレスの後処理のテスト。共有部品と、その依存の共有の文字分類（src/base/unicode_class.c と生成物の表）は非公開で export しない
# ため、テスト実行ファイルへ直接コンパイルし、src/ を include パスに加えて syntax/syntax_internal.h を include する。
# 静的リンクでは、直接コンパイルした定義でライブラリの syntax_extended_autolink.c などの参照が解決され、アーカイブの
# 同じソースのオブジェクトは取り込まれないため二重定義にならない
naos_add_executable(amark_syntax_extended_autolink_test
    SOURCES syntax_extended_autolink_test.c
        ${PROJECT_SOURCE_DIR}/src/base/unicode_class.c
        ${PROJECT_SOURCE_DIR}/src/base/unicode_class_data.c
        ${PROJECT_SOURCE_DIR}/src/syntax/syntax_extended_autolink_scan.c
    LIBRARIES Amark::amark amark_test_support)
target_include_directories(amark_syntax_extended_autolink_test PRIVATE ${PROJECT_SOURCE_DIR}/src)
amark_target_warnings(amark_syntax_extended_autolink_test)

# gfm: HTML 出力に関わるテスト。tagfilter のタグの照合（src/syntax/syntax_tagfilter_scan.c の非公開の部品）の単体テストと、
# 出力だけの規則 tagfilter・strong_merge の生成関数と、それらを足した CommonMark 方言の木が変わらないことのテストと、
# HTML の登録関数とフックのテスト（手組みの木と、固定した GFM 仕様の table・strikethrough・task list items の例）。
# 照合は非公開で export しないため、syntax_tagfilter_scan.c（公開関数を定義しない）をテスト実行ファイルへ直接
# コンパイルし、src/ を include パスに加えて syntax/syntax_internal.h を include する。静的リンクでは、直接コンパイルした定義でテストの参照が解決され、
# アーカイブの同じソースのオブジェクトは取り込まれないため二重定義にならない
naos_add_executable(amark_syntax_gfm_html_test
    SOURCES syntax_gfm_html_test.c
        ${PROJECT_SOURCE_DIR}/src/syntax/syntax_tagfilter_scan.c
    LIBRARIES Amark::amark amark_test_support)
target_include_directories(amark_syntax_gfm_html_test PRIVATE ${PROJECT_SOURCE_DIR}/src)
amark_target_warnings(amark_syntax_gfm_html_test)
target_compile_definitions(amark_syntax_gfm_html_test PRIVATE AMARK_GFM_SPEC_PATH="${amark_gfm_spec_path}")

# gfm: Markdown 出力に関わるテスト。Markdown の登録関数と、表のフック・区切り行に見える行のエスケープ（手組みの表と
# 段落の出力、テーブルを足した方言で解析し直した木の一致、フックの上書き、確保の失敗、固定した GFM 仕様の table の例の
# 往復）、取り消し線とタスクのマーカーのフック・'~' のエスケープ（入れ子の往復、"<del>" に切り替わる条件、マーカーの
# tight と loose の項目、GFM 仕様の strikethrough とタスクリスト項目の例の往復）、拡張オートリンクのための URL 風の
# テキストのエスケープ（始められる位置とそうでない位置の出力、3 種類のリンクの往復、字句の組み合わせの往復、GFM 仕様の
# autolink の例の往復）。公開 API だけを使う
naos_add_executable(amark_syntax_gfm_markdown_test SOURCES syntax_gfm_markdown_test.c
    LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_syntax_gfm_markdown_test)
target_compile_definitions(amark_syntax_gfm_markdown_test PRIVATE AMARK_GFM_SPEC_PATH="${amark_gfm_spec_path}")

# gfm: 取り消し線の規則のテスト。生成関数とノード種別、API での木の組み立てと、取り消し線だけを足した CommonMark
# 方言でのインライン構文（GFM 仕様の strikethrough の 2 例、長さ 2 以外の並び、flanking、強調・リンクとの入れ子、
# コードスパン・オートリンク・生 HTML の優先、ブロックをまたがないこと、行頭のフェンス、1 バイトずつの供給）
naos_add_executable(amark_syntax_strikethrough_test SOURCES syntax_strikethrough_test.c
    LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_syntax_strikethrough_test)

# gfm: タスクリスト項目の規則のテスト。生成関数とノード種別、タスクリスト項目だけを足した CommonMark 方言での
# インライン構文（GFM 仕様の task list items の 2 例、番号付き・入れ子・引用の中のリスト、リンクの規則より先の解釈、
# マーカーの後の空白、テキストのままの入力、1 バイトずつの供給）と、マーカー・項目の状態のアクセサ
naos_add_executable(amark_syntax_task_list_item_test SOURCES syntax_task_list_item_test.c
    LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_syntax_task_list_item_test)

# gfm: GFM 方言プリセットのテスト。23 個の拡張の名前と順、規則の拡張名での取り外し、CommonMark 方言に一部の規則だけを
# 足した方言、拡張の記法を含まない入力と CommonMark 方言の木と HTML の一致、凍結前の自作の拡張の追加、方言を保持した
# 通常のパースで拡張のノードを含む文書が得られること、空ポインタの拒否、方言の生成の確保の失敗の注入。HTML への簡易変換
# （期待の HTML、追記、手順を書いた場合との一致、安全な既定値、引数の誤り、CommonMark の簡易変換との一致、確保の失敗の
# 注入）。GFM の全規則の経路を通る文書での失敗注入（6 規則の生成、一括と断片の供給の解析、HTML と Markdown の
# レンダラの生成・登録・描画、簡易変換）と、凍結した方言を共有するパーサと簡易変換の複数のスレッドからの同時利用。
# 公開 API だけを使う。C99 には標準のスレッドの API がないため、POSIX スレッドが使える構成でだけスレッドを作る
# （AMARK_TEST_HAVE_PTHREAD。それ以外の構成では同じ仕事を順に実行する）
naos_add_executable(amark_gfm_dialect_test SOURCES gfm_dialect_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_gfm_dialect_test)
set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads)
if(CMAKE_USE_PTHREADS_INIT)
    target_link_libraries(amark_gfm_dialect_test PRIVATE Threads::Threads)
    target_compile_definitions(amark_gfm_dialect_test PRIVATE AMARK_TEST_HAVE_PTHREAD)
endif()

# gfm: 適合テスト。例の開始行の語ごとの方言（語なしは GFM 方言から 5 つの拡張を外したもの、種類付きはそれに該当の
# 規則を足したもの、disabled はタスクリスト項目を足したもの）と、その方言の出力を登録したレンダラを作るテスト補助
# （support/test_gfm.{h,c}）をテスト補助ライブラリへ加える。CTest の合格条件は、例の数 672（語なし 648）、全例の
# 期待 HTML とのバイト比較（生 HTML と危険な URL を許可した HTML。除外の一覧なし）、全例の 1 バイトずつの供給と
# 一括の解析の同一性、木の文字列の UTF-8 妥当性、テスト補助の方言の構成、処理後の生存ブロック数 0。
# 手動の報告として `amark_gfm_spec_test --summary [spec.txt のパス]` で節ごとの一致数を出せる（Naos を通さない）
target_sources(amark_test_support PRIVATE support/test_gfm.c)

naos_add_executable(amark_gfm_spec_test SOURCES gfm_spec_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_gfm_spec_test)
target_compile_definitions(amark_gfm_spec_test PRIVATE AMARK_GFM_SPEC_PATH="${amark_gfm_spec_path}")

# gfm: 往復テスト（要件 9.9）。固定した GFM 仕様の全 672 例を、適合テストと同じ例ごとの方言で「解析 → Markdown →
# 解析」し、元の木と解析し直した木の HTML（方言の規則の出力を登録し、生 HTML と危険な URL を許可。折り返しでは
# soft break を空白）のバイト比較と、解析し直した木の再描画の同一性を、markdown-renderer の往復テストと同じ設定 4 組
# （既定、別記法 A、別記法 B、折り返し幅 20）で確かめる。全規則の GFM 方言で、表・取り消し線・タスクのマーカー・URL を
# 混ぜた乱択入力（固定の種、件数固定。メールアドレス風のテキストを生む `@` と `&` は字句に含めない）も同じ 4 組で
# 確かめる。除外の一覧なし、失敗の報告、処理後の生存ブロック数 0
naos_add_executable(amark_gfm_roundtrip_test SOURCES gfm_roundtrip_test.c LIBRARIES Amark::amark amark_test_support)
amark_target_warnings(amark_gfm_roundtrip_test)
target_compile_definitions(amark_gfm_roundtrip_test PRIVATE AMARK_GFM_SPEC_PATH="${amark_gfm_spec_path}")

# gfm: 病的入力のテスト（要件 12.1〜12.5）。取り消し線・表・拡張オートリンク・タスクリスト項目・tagfilter の病的入力の
# 類型と、CommonMark の病的入力の代表の類型を全規則の GFM 方言の簡易変換にかけ、CommonMark の病的入力テストと同じ
# CPU 時間（1 類型 5 秒以内）と計測アロケータの bytes_peak（入力長の定数倍）の上限、規定の HTML、列の多いヘッダと
# 短い行の組み合わせで表が補完の予算で終わり出力が入力長の定数倍に収まることを確かめる。実行ファイル全体の上限として
# CTest の TIMEOUT 300 秒を設ける
naos_add_executable(amark_gfm_pathological_test
    SOURCES gfm_pathological_test.c
    LIBRARIES Amark::amark amark_test_support
    PROPERTIES TIMEOUT 300)
amark_target_warnings(amark_gfm_pathological_test)
