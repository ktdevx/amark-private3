/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * テスト用の構文を集めた拡張を作るテスト補助。エンジンの振る舞い（ブロック構文の開始・継続・クローズ、
 * 段落の引き取りと内容の処理器、インライン構文、区切り文字とブラケット、解析状態と後処理）を、
 * CommonMark の規則を簡略化したテスト用の構文で確かめるために使う。構文はライブラリに入れず、
 * 公開 API（amark/extension.h、amark/block_syntax.h、amark/inline_syntax.h、amark/dialect.h）だけで作る。
 *
 * ブロック構文（test_syntax_block で得る。字下げ 3 桁以下で記号を読む）:
 * - TEST_BLOCK_QUOTE（">"）: 引用相当のコンテナ（block_quote）。記号の後の空白 1 桁を advance_columns(1) で
 *   読む（タブは部分的に消費される）
 * - TEST_BLOCK_ITEM（"-"）と TEST_BLOCK_LIST（start なし）: 項目とリスト相当。項目の開始判定は、追加先が
 *   リストでなければリスト（別の拡張 "test_syntax_list" の構文）を開いてから項目を開く（1 回の開始で 2 つ）。
 *   項目は記号と空白 1 桁の幅を状態に持ち、その幅以上の字下げか空行で継続する。リストは常に継続する
 * - TEST_BLOCK_FENCE（"```"）: フェンス相当の RAW 葉（code_block、LINE_DONE）。開きの後の文字列を info に
 *   し、同じ長さ以上の閉じで CONTINUE_CLOSE。中の行は開きの字下げまでを読み飛ばす。状態を持つ
 * - TEST_BLOCK_INDENTED（start_chars なし）: 字下げ 4 桁以上の空行でない行で始まる RAW 葉（code_block、LEAF）。
 *   finalize で末尾の空行を除く
 * - TEST_BLOCK_HEADING（"#"）: 見出し相当の INLINE 葉（heading、LINE_DONE と add_content）。継続しない。
 *   finalize で "heading(<内容>) " を記録する
 * - TEST_BLOCK_HTML（"<"）: HTML ブロック相当の RAW 葉（html_block、LEAF）。"-->" を含む行で
 *   close_after_line（開始の行を含む）
 * - TEST_BLOCK_ASIDE（"+"）: 引用と同じ形のコンテナ（拡張種別 aside）。can_contain を上書きして heading を
 *   受け入れない（node-tree の規則では受け入れる）
 * - TEST_BLOCK_TRACE（"%"）: 呼び出しを記録するコンテナ（拡張種別 box）。開くたびに 1 から番号を振った
 *   状態を持ち、"open<n> "、"cont<n> "、"fin<n>(<内容>) "、"drop<n> " を記録する
 * - TEST_BLOCK_RULE（"*"）: 区切り線相当の内容を持たない葉（thematic_break、NONE）。"*" が 3 つ以上続けば
 *   それを読んで LEAF を返す（行の残りはエンジンが内容の扱いに従って扱う）。test_syntax_add_block_extensions の
 *   拡張には含まない
 * - TEST_BLOCK_RECORD_A〜D（start_chars なし）: 何も開かない記録用の構文。呼ばれると
 *   "<名前>@<offset>,<column>,<indent>[,blank] " を記録して NONE を返す。A は記録の後で 2 桁読み進める
 *   （位置の復元の確認用）。優先順位は A と C が 0、B と D が -1
 *
 * TEST_BLOCK_ASIDE と TEST_BLOCK_TRACE のノード種別は test_syntax_add_block_extensions が作る拡張
 * "test_syntax" に属する。これらの構文は、その拡張を含む方言でだけ使える。
 *
 * 契約違反をする構文（test_syntax_violation で得る。"!" で始まる行で呼ばれ、引用相当のコンテナとして
 * 振る舞う。同じ拡張に、開始判定を持たない区切り線相当の葉 test_syntax_violation_leaf を入れて使う）。
 *
 * スレッドセーフでない（記録と状態の数を大域の変数に持つ）。
 */
#ifndef TEST_SYNTAX_H
#define TEST_SYNTAX_H

#include <amark/block_syntax.h>
#include <amark/dialect.h>
#include <amark/error.h>
#include <amark/export.h>
#include <amark/extension.h>
#include <amark/slice.h>

#include <stddef.h>

AMARK_BEGIN_DECLS

/* テスト用の構文を集めた拡張の名前（"test_syntax"、拡張名の形式 [a-z][a-z0-9_]* を満たす） */
amark_slice_t test_syntax_extension_name(void);

/* ---- 記録と状態の数 ---- */

/* 構文が書く記録を空にする */
void test_syntax_log_reset(void);

/* 構文が書いた記録（NUL 終端）。容量を超えた分は捨てられる */
const char *test_syntax_log_get(void);

/* ブロックの状態の生成と後片付けの数を 0 にする（TEST_BLOCK_TRACE の番号も 1 から振り直す） */
void test_syntax_state_reset(void);

/* テスト用の構文が作ったブロックの状態の数 */
size_t test_syntax_state_created(void);

/* destroy_state で後片付けされたブロックの状態の数 */
size_t test_syntax_state_destroyed(void);

/* ---- ブロック構文 ---- */

typedef enum test_block_syntax_id
{
    TEST_BLOCK_QUOTE,
    TEST_BLOCK_ITEM,
    TEST_BLOCK_LIST,
    TEST_BLOCK_FENCE,
    TEST_BLOCK_INDENTED,
    TEST_BLOCK_HEADING,
    TEST_BLOCK_HTML,
    TEST_BLOCK_ASIDE,
    TEST_BLOCK_TRACE,
    TEST_BLOCK_RULE,
    TEST_BLOCK_RECORD_A,
    TEST_BLOCK_RECORD_B,
    TEST_BLOCK_RECORD_C,
    TEST_BLOCK_RECORD_D,
    TEST_BLOCK_SYNTAX_COUNT
} test_block_syntax_id_t;

/* id のブロック構文の記述子（静的データ）。範囲外なら NULL */
const amark_block_syntax_t *test_syntax_block(test_block_syntax_id_t id);

/*
 * 名前 name（NUL 終端）で、ブロック構文 syntaxes[0, count) だけを持つ拡張を作り、dialect に追加する。
 * 失敗時は作った拡張を破棄してエラーを返す
 */
amark_error_t test_syntax_add_extension(amark_dialect_t *dialect, const char *name,
                                        const amark_block_syntax_t *const *syntaxes, size_t count);

/*
 * 拡張 "test_syntax"（引用、項目、フェンス、字下げ、見出し、HTML、aside、trace の構文と、種別 aside・box）と
 * 拡張 "test_syntax_list"（リストの構文）をこの順に dialect に追加する。記録用の構文は含まない
 */
amark_error_t test_syntax_add_block_extensions(amark_dialect_t *dialect);

/* ---- 契約違反をする構文 ---- */

typedef enum test_violation
{
    TEST_VIOLATION_NONE_BUT_OPENED,        /* 開いたのに NONE を返す */
    TEST_VIOLATION_CONTAINER_BUT_LEAF,     /* 葉を開いて CONTAINER を返す */
    TEST_VIOLATION_LEAF_WITHOUT_OPEN,      /* 何も開かずに LEAF を返す */
    TEST_VIOLATION_LINE_DONE_WITHOUT_OPEN, /* 何も開かずに LINE_DONE を返す */
    TEST_VIOLATION_UNKNOWN_RESULT,         /* 未定義の結果を返す */
    TEST_VIOLATION_TOO_MANY,         /* 1 回の開始で上限 + 1 個開く（失敗を無視して CONTAINER） */
    TEST_VIOLATION_OPEN_AFTER_LEAF,  /* 葉を開いた後にコンテナを開く（失敗を無視して LEAF） */
    TEST_VIOLATION_FOREIGN_SYNTAX,   /* 方言にない構文で開く（失敗を無視し、葉を開いて LEAF） */
    TEST_VIOLATION_NULL_ARGUMENTS,   /* syntax・node が NULL の open（失敗を無視して NONE） */
    TEST_VIOLATION_NODE_WITH_PARENT, /* 親を持つノードで開く（失敗を無視して NONE） */
    TEST_VIOLATION_DOCUMENT_NODE,    /* 追加先の文書ノード自身で開く（失敗を無視して NONE） */
    TEST_VIOLATION_CONTENT_WITHOUT_OPEN, /* 何も開かずに add_content（失敗を無視して NONE） */
    TEST_VIOLATION_CONTENT_TO_CONTAINER, /* コンテナに add_content（失敗を無視して CONTAINER） */
    TEST_VIOLATION_INVALID_CHILD,        /* どのブロックも受け入れないノード（text）で開く */
    TEST_VIOLATION_OPEN_IN_CONTINUE,     /* コンテナとして開き、継続判定の中で open する */
    TEST_VIOLATION_COUNT
} test_violation_t;

/* 契約違反 kind をする構文（"violation"）。範囲外なら NULL */
const amark_block_syntax_t *test_syntax_violation(test_violation_t kind);

/* 契約違反をする構文が開く、開始判定を持たない葉（"violation_leaf"、thematic_break、内容 NONE） */
const amark_block_syntax_t *test_syntax_violation_leaf(void);

AMARK_END_DECLS

#endif /* TEST_SYNTAX_H */
