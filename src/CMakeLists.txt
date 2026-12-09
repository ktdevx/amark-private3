# ライブラリターゲット amark。
# 追記専用: 後続の spec は spec 名のコメント付きブロックを末尾に追記し、自分のソースを
# target_sources(amark PRIVATE ...) で src/ からの相対パスで列挙する（glob は使わない）。

add_library(amark)
add_library(Amark::amark ALIAS amark)

# 1.0 前は 0.<minor>、以後は <major>
if(PROJECT_VERSION_MAJOR EQUAL 0)
    set(amark_soversion "0.${PROJECT_VERSION_MINOR}")
else()
    set(amark_soversion "${PROJECT_VERSION_MAJOR}")
endif()

set_target_properties(amark PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF
    C_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
    DEBUG_POSTFIX d
    OUTPUT_NAME amark
    VERSION ${PROJECT_VERSION}
    SOVERSION ${amark_soversion}
    EXPORT_NAME amark
)

target_include_directories(amark
    PUBLIC
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    PRIVATE
        ${PROJECT_SOURCE_DIR}/src
)

target_compile_definitions(amark PRIVATE AMARK_BUILDING)
if(BUILD_SHARED_LIBS)
    target_compile_definitions(amark PUBLIC AMARK_SHARED)
endif()

amark_target_warnings(amark)

# foundation
target_sources(amark PRIVATE
    base/version.c
    base/error.c
    base/memory.c
    base/slice.c
    base/utf8.c
    base/buffer.c
)

# node-tree
target_sources(amark PRIVATE
    tree/node_kind.c
    tree/node_registry.c
    tree/node.c
    tree/node_value.c
    tree/node_edit.c
    tree/node_iter.c
    tree/node_normalize.c
    tree/node_walk.c
)

# parser-core
target_sources(amark PRIVATE
    parser/extension.c
    parser/dialect.c
    parser/input_reader.c
    parser/parser_map.c
    parser/definition_table.c
    parser/block_line.c
    parser/block_context.c
    parser/paragraph.c
    parser/block_engine.c
    parser/inline_engine.c
    parser/inline_delimiter.c
    parser/inline_bracket.c
    parser/parser.c
)

# html-renderer
target_sources(amark PRIVATE
    html/html_escape.c
    html/html_standard.c
    html/html_renderer.c
    html/html_context.c
)

# commonmark
# 規則の層（src/syntax/）と CommonMark 方言プリセット（src/preset/）
target_sources(amark PRIVATE
    syntax/syntax_thematic_break.c
    syntax/syntax_atx_heading.c
    syntax/syntax_setext_heading.c
    syntax/syntax_indented_code.c
    syntax/syntax_fenced_code.c
    syntax/syntax_html_block.c
    syntax/syntax_link_reference_definition.c
    syntax/syntax_block_quote.c
    syntax/syntax_list.c
    syntax/syntax_backslash_escape.c
    syntax/syntax_entity.c
    syntax/syntax_code_span.c
    syntax/syntax_emphasis.c
    syntax/syntax_link.c
    syntax/syntax_autolink.c
    syntax/syntax_html_inline.c
    syntax/syntax_line_break.c
    preset/cmark_dialect.c
)

# commonmark: 非公開の共有モジュール UnicodeClass（markdown-renderer と共有）と、規則の層の文字の共有部品。
# unicode_class_data.c と syntax_case_fold_data.c は tools/generate_unicode_tables.py の生成物（コミット済み。
# ビルドは生成器を実行しない）。宣言に AMARK_API を付けないため動的ライブラリから export しない
target_sources(amark PRIVATE
    base/unicode_class.c
    base/unicode_class_data.c
    syntax/syntax_chars.c
    syntax/syntax_case_fold_data.c
)

# commonmark: 名前付き文字参照の表と、規則の層の文字参照の復号・エスケープの解決の共有部品。
# syntax_entity_data.c は tools/generate_entity_table.py の生成物（コミット済み。ビルドは生成器を実行しない）。
# 宣言に AMARK_API を付けないため動的ライブラリから export しない
target_sources(amark PRIVATE
    syntax/syntax_entity_data.c
    syntax/syntax_entity_decode.c
)

# commonmark: 規則の層の共有部品 LinkScan（リンクのラベル・宛先・title の走査とラベルの正規化）。
# 宣言に AMARK_API を付けないため動的ライブラリから export しない
target_sources(amark PRIVATE
    syntax/syntax_link_scan.c
)

# commonmark: 規則の層の共有部品 HtmlScan（HTML の構造の走査と HTML ブロックの開始・終了条件）。
# 宣言に AMARK_API を付けないため動的ライブラリから export しない
target_sources(amark PRIVATE
    syntax/syntax_html_scan.c
)

# commonmark: 規則の層の共有部品 BlockUtil（字下げの桁の先読み、指定桁までの空白の読み飛ばし、行の残りの
# 取り出し）。宣言に AMARK_API を付けないため動的ライブラリから export しない
target_sources(amark PRIVATE
    syntax/syntax_block_util.c
)

# gfm: 規則の層の共有部品 TableScan（表の行のセル分割、区切り行の判定、セルの内容の \| の復元）。
# 宣言に AMARK_API を付けないため動的ライブラリから export しない
target_sources(amark PRIVATE
    syntax/syntax_table_scan.c
)

# gfm: 規則の層の共有部品 AutolinkScan（拡張オートリンクを始められる位置、URL とメールアドレスの走査）。
# 宣言に AMARK_API を付けないため動的ライブラリから export しない
target_sources(amark PRIVATE
    syntax/syntax_extended_autolink_scan.c
)

# gfm: 規則（src/syntax/ の GFM の規則。公開関数は amark/syntax.h と amark/syntax_node.h で宣言する）
target_sources(amark PRIVATE
    syntax/syntax_table.c
    syntax/syntax_strikethrough.c
    syntax/syntax_task_list_item.c
    syntax/syntax_extended_autolink.c
    syntax/syntax_strong_merge.c
)

# gfm: 出力だけの規則 tagfilter（syntax_tagfilter.c）と、tagfilter のタグの照合（syntax_tagfilter_scan.c。
# amark_syntax_tagfilter_matches は宣言に AMARK_API を付けないため動的ライブラリから export しない）
target_sources(amark PRIVATE
    syntax/syntax_tagfilter.c
    syntax/syntax_tagfilter_scan.c
)

# gfm: 出力の結び付け HtmlBinding（方言に入っている GFM の規則の HTML のフックの登録。公開関数は amark/syntax_html.h で
# 宣言する。amark/html.h を include する）
target_sources(amark PRIVATE
    syntax/syntax_html.c
)

# gfm: 出力の結び付け MarkdownBinding（方言に入っている GFM の規則の Markdown のフックとテキストのエスケープの登録。
# 公開関数は amark/syntax_markdown.h で宣言する。amark/markdown.h を include する）
target_sources(amark PRIVATE
    syntax/syntax_markdown.c
)

# gfm: GFM 方言プリセット（src/preset/。規則の公開の生成関数だけで 23 規則の方言を組み立てる。公開関数は amark/gfm.h で
# 宣言する。CommonMark 方言プリセットに依存しない）
target_sources(amark PRIVATE
    preset/gfm_dialect.c
)

# gfm: HTML への簡易変換 GfmConvert（方言の生成、解析、レンダラの生成、HTML の登録、描画。公開関数は amark/gfm_html.h で
# 宣言する。amark/html.h を include する）
target_sources(amark PRIVATE
    preset/gfm_convert.c
)

# commonmark: HTML への簡易変換（commonmark の本体ソースで amark/html.h を include する唯一のソース）
target_sources(amark PRIVATE
    preset/cmark_convert.c
)

# markdown-renderer
# 宣言に AMARK_API を付けない内部関数（amark_md_*）は動的ライブラリから export しない
target_sources(amark PRIVATE
    markdown/markdown_writer.c
    markdown/markdown_escape.c
    markdown/markdown_emphasis.c
    markdown/markdown_block.c
    markdown/markdown_inline.c
    markdown/markdown_context.c
    markdown/markdown_renderer.c
)
