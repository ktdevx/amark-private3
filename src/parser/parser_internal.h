/*
 * Copyright (c) 2026 The Amark Authors
 * SPDX-License-Identifier: MIT
 */

/*
 * 非公開: parser-core の .c が共有する構造体定義と内部関数。parser-core の .c だけが include し、
 * 公開ヘッダからは include しない。内部関数には AMARK_API を付けず、動的ライブラリから公開しない
 * （ライブラリは既定で非公開の可視性でビルドする）。
 */
#ifndef AMARK_PARSER_PARSER_INTERNAL_H
#define AMARK_PARSER_PARSER_INTERNAL_H

#include <amark/block_syntax.h>
#include <amark/buffer.h>
#include <amark/dialect.h>
#include <amark/error.h>
#include <amark/extension.h>
#include <amark/inline_syntax.h>
#include <amark/parser.h>
#include <amark/node.h>
#include <amark/node_kind.h>
#include <amark/slice.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* 拡張に結び付けた 1 つの attachment */
typedef struct amark_extension_attachment
{
    const void *key; /* アドレスの同一性で比べる */
    void *data;      /* NULL でない（NULL の設定は削除） */
    amark_extension_attachment_destroy_fn_t destroy;
    void *user_data;
} amark_extension_attachment_t;

/*
 * 拡張。記述子の配列は複製し（要素の構文・処理器・後処理の記述子は const ポインタのまま保持する）、
 * 拡張名は複製し、ノード種別は拡張ごとのレジストリに宣言順に登録する。個数が 0 の配列は NULL と個数 0
 */
struct amark_extension
{
    char *name; /* 所有（NUL 終端） */
    size_t name_len;

    amark_node_registry_t *registry; /* 種別を 1 つ以上宣言したときだけ生成、なければ NULL */
    const amark_node_kind_t **kinds; /* 宣言順の種別のハンドル（レジストリが所有） */
    size_t kind_count;

    const amark_block_syntax_t **block_syntaxes;
    size_t block_syntax_count;
    const amark_inline_syntax_t **inline_syntaxes;
    size_t inline_syntax_count;
    const amark_paragraph_processor_t **paragraph_processors;
    size_t paragraph_processor_count;
    const amark_postprocessor_t **postprocessors;
    size_t postprocessor_count;

    amark_extension_state_create_fn_t state_create; /* NULL なら state_destroy も NULL */
    amark_extension_state_destroy_fn_t state_destroy;
    void *user_data;

    amark_extension_attachment_t *attachments; /* 設定順。0 件の間は容量も 0 なら NULL */
    size_t attachment_count;
    size_t attachment_cap;

    amark_dialect_t *owner; /* 所有する方言。なければ NULL（呼び出し側が所有する） */
};

/* 部品を含む拡張がないこと（フォールバック段落、文書、コールバックの外）を表す拡張の添字 */
#define AMARK_EXTENSION_INDEX_NONE SIZE_MAX

/* 部品名に対する優先順位の上書き。名前は複製して持ち、拡張の取り外し後も残る */
typedef struct amark_dialect_priority
{
    char *name; /* 所有（NUL 終端） */
    size_t name_len;
    int priority;
} amark_dialect_priority_t;

/*
 * 凍結時の呼び出し表の 1 要素。part は分類に応じた 1 つのメンバだけが有効。extension_index は部品を
 * 含む拡張の方言内の添字（追加順。凍結後は変わらない）で、パーサが拡張ごとの解析状態を引くのに使う
 */
typedef struct amark_dialect_entry
{
    union
    {
        const amark_block_syntax_t *block;
        const amark_inline_syntax_t *inline_syntax;
        const amark_paragraph_processor_t *processor;
        const amark_postprocessor_t *postprocessor;
    } part;
    size_t extension_index;
    int priority; /* 実効優先順位（上書きがあればその値、なければ記述子の priority） */
    size_t order; /* 分類内の通し番号（方言への追加順、同じ拡張内は配列の順）。同順位の並びを決める */
} amark_dialect_entry_t;

/* トリガー文字の表の大きさ（バイト値ごと） */
#define AMARK_DIALECT_TRIGGER_COUNT 256

/*
 * 方言。拡張を追加順に所有し、凍結時に各分類の呼び出し表を「実効優先順位の昇順、同順位は追加順、
 * 拡張内は配列の順」に並べて作る。凍結前の呼び出し表は空（NULL と個数 0）。個数 0 の配列は NULL
 */
struct amark_dialect
{
    amark_extension_t **extensions; /* 追加順。各要素の owner はこの方言 */
    size_t extension_count;
    size_t extension_cap;

    amark_dialect_priority_t *priorities; /* 上書きの表（設定順） */
    size_t priority_count;
    size_t priority_cap;

    bool frozen;

    /* 開始判定の順序付き配列（start を持つブロック構文だけ。part.block） */
    amark_dialect_entry_t *block_starts;
    size_t block_start_count;

    /*
     * トリガー文字ごとのインライン構文の一覧（part.inline_syntax）。バイト値 c の一覧は
     * inline_entries[inline_offsets[c]] から inline_offsets[c + 1] の手前までで、試行順に並ぶ。
     * 1 つの構文が複数のトリガー文字を持てば、その文字ごとに 1 要素ずつ現れる
     */
    amark_dialect_entry_t *inline_entries;
    size_t inline_entry_count;
    size_t inline_offsets[AMARK_DIALECT_TRIGGER_COUNT + 1];

    /* 段落の内容の処理器（part.processor）と後処理（part.postprocessor）の順序付き配列 */
    amark_dialect_entry_t *paragraph_processors;
    size_t paragraph_processor_count;
    amark_dialect_entry_t *postprocessors;
    size_t postprocessor_count;
};

/*
 * 入力の読み取り（input_reader.c）。分割して供給された入力を未処理バッファ pending に連結し、完成した
 * 行を 1 つずつ正規化して line に書き出す。正規化: 行末（LF、CR LF、単独の CR）を除く、NUL と不正な
 * UTF-8 の最大部分列を U+FFFD 1 つに置き換える、入力全体の先頭の BOM だけを除く。断片の末尾の CR、
 * 途切れた多バイト文字、先頭 3 バイトが揃わない BOM の判定は、次の断片か終了まで保留する。
 * pending は確定した行の分を前詰めし、未完成の 1 行だけを残す
 */
typedef struct amark_input_reader
{
    amark_buffer_t pending; /* 未処理の生の入力。[pos, pending.len) が未消費 */
    size_t pos;             /* 次の行の先頭（pending 内の位置） */
    size_t scanned;         /* [pos, scanned) は行末（LF、CR）がないと確認済み */
    bool bom_checked;       /* 先頭の BOM の判定を終えたら true */
    amark_buffer_t line;    /* 直前に返した正規化済みの行（行末を含まない） */
} amark_input_reader_t;

/* reader を確保なしに空の状態にする。失敗しない */
void amark_input_reader_init(amark_input_reader_t *reader);

/* reader が保持する領域をすべて解放し、空の状態に戻す（再利用してよい） */
void amark_input_reader_deinit(amark_input_reader_t *reader);

/* reader を新しい入力の前の状態に戻す（保持する領域を解放する） */
void amark_input_reader_reset(amark_input_reader_t *reader);

/*
 * 断片 data[0, len) を未処理バッファへ追記する。len が 0 なら何もしない（data は NULL でよい）。
 * 追記の前に消費済みの行の分を前詰めする。確保に失敗すれば AMARK_ERROR_NO_MEMORY、len > 0 で data が
 * NULL なら AMARK_ERROR_INVALID_ARGUMENT を返し、未消費の入力を変えない
 */
amark_error_t amark_input_reader_push(amark_input_reader_t *reader, const char *data, size_t len);

/*
 * 完成した行を 1 つ正規化して取り出す。行があれば *line に行末を除いた行（data は NULL でなく
 * NUL 終端、妥当な UTF-8。次の呼び出し・push・reset・deinit まで有効）を書き、*has_line を true に
 * する。完成した行がなければ *has_line を false にし、消費済みの分を前詰めする。at_end が真なら
 * 入力の終わりとして、保留中の CR と BOM の判定を確定し、行末のない最後の行も返す。
 * 確保に失敗すれば AMARK_ERROR_NO_MEMORY を返す（パーサは失敗状態にしてリセットまで使わない）
 */
amark_error_t amark_input_reader_next_line(amark_input_reader_t *reader, bool at_end, amark_slice_t *line,
                                           bool *has_line);

/*
 * 内部ハッシュ表（parser_map.c）。開番地法（線形探査）で、容量は 2 のべき乗。負荷率 0.5 を超える挿入の
 * 前に容量を 2 倍にし、挿入・検索・削除は償却定数時間。キーはポインタ（アドレスの同一性で比べる。
 * ブロック記録のノード）またはバイト列（内容で比べる。定義テーブル）で、1 つの表ではどちらか一方だけを
 * 使う。バイト列のキーの領域は表が持たず、登録の間は呼び出し側が保つ。ハッシュは種 seed を混ぜた
 * FNV-1a（64 ビットを size_t に畳む）。初期化は確保せず（空は entries == NULL、容量 0）、最初の挿入で
 * 1 以上の初期容量を確保する。値の所有は表が持たず、後片付けは呼び出し側が amark_parser_map_next で
 * 列挙して行う
 */
typedef struct amark_parser_map_entry
{
    const void *key; /* NULL なら空きの枠。バイト列のキーなら先頭 */
    size_t key_len;  /* バイト列のキーの長さ（ポインタのキーでは 0） */
    size_t hash;     /* key のハッシュ（伸長時の再配置と削除時の詰め直しに使う） */
    void *value;
} amark_parser_map_entry_t;

typedef struct amark_parser_map
{
    amark_parser_map_entry_t *entries; /* 容量 0 の間は NULL */
    size_t cap;                        /* 0 または 2 のべき乗 */
    size_t count;
    size_t seed; /* ハッシュに混ぜる種 */
} amark_parser_map_t;

/* map を確保なしに空の表にする。seed はハッシュに混ぜる種。失敗しない */
void amark_parser_map_init(amark_parser_map_t *map, size_t seed);

/* 表の領域を解放し、空の表に戻す（種は保つ）。値は解放しない */
void amark_parser_map_deinit(amark_parser_map_t *map);

/*
 * キー key（NULL 不可）に値 value を登録する。既に登録されていれば表を変えずに
 * AMARK_ERROR_ALREADY_EXISTS を返し、existing が NULL でなければ *existing に既存の値を書く。
 * 確保に失敗すれば AMARK_ERROR_NO_MEMORY、key が NULL なら AMARK_ERROR_INVALID_ARGUMENT を返し、
 * 表を変えない
 */
amark_error_t amark_parser_map_insert_pointer(amark_parser_map_t *map, const void *key, void *value, void **existing);

/* キー key の値を返す。なければ（key が NULL を含む）NULL */
void *amark_parser_map_find_pointer(const amark_parser_map_t *map, const void *key);

/* キー key の登録を除き、その値を返す。なければ NULL を返し表を変えない。確保しない */
void *amark_parser_map_remove_pointer(amark_parser_map_t *map, const void *key);

/*
 * 登録を順不同に列挙する。*cursor を 0 にしてから繰り返し呼び、登録があれば *key と *value に書いて
 * true を返す。尽きたら false。列挙の途中で表を変更してはならない
 */
bool amark_parser_map_next(const amark_parser_map_t *map, size_t *cursor, const void **key, void **value);

/*
 * バイト列 key[0, len)（key は len が 0 でも NULL 不可）をキーとして値 value を登録する。key の領域は
 * 登録の間、呼び出し側が保つ。既に同じバイト列が登録されていれば表を変えずに AMARK_ERROR_ALREADY_EXISTS を
 * 返し、existing が NULL でなければ *existing に既存の値を書く。確保に失敗すれば AMARK_ERROR_NO_MEMORY、
 * key が NULL なら AMARK_ERROR_INVALID_ARGUMENT を返し、表を変えない
 */
amark_error_t amark_parser_map_insert_bytes(amark_parser_map_t *map, const void *key, size_t len, void *value,
                                            void **existing);

/*
 * parts[0, count) を順につないだバイト列（各スライスは不変条件を満たす）をキーとして探し、その値を返す。
 * なければ NULL。確保しない
 */
void *amark_parser_map_find_bytes(const amark_parser_map_t *map, const amark_slice_t *parts, size_t count);

/*
 * 定義テーブル（definition_table.c）。1 回の解析の間ブロック段階・インライン段階・後処理が共有する、
 * 名前空間付きの値の表（8.1）。キーは「名前空間の長さ（size_t のバイト列）+ 名前空間 + 鍵」のバイト列で、
 * 名前空間と鍵が NUL を含んでも境界があいまいにならない。登録順の配列で値の後片付けを登録順に行う
 */
typedef struct amark_definition
{
    void *value;
    amark_definition_destroy_fn_t destroy; /* NULL 可 */
    void *user_data;
    unsigned char *key; /* この確保の直後に置いたキーのバイト列 */
    size_t key_len;
} amark_definition_t;

struct amark_definition_table
{
    amark_parser_map_t map;     /* キーのバイト列 → amark_definition_t * */
    amark_definition_t **items; /* 登録順（所有） */
    size_t count;
    size_t cap;
};

/* table を確保なしに空のテーブルにする。seed はハッシュに混ぜる種（パーサごと）。失敗しない */
void amark_definition_table_init(amark_definition_table_t *table, size_t seed);

/*
 * 登録された値の後片付け（destroy を登録順に 1 回ずつ）とテーブルの領域の解放を行い、空のテーブルに
 * 戻す（種は保つ）。空のテーブルに呼んでも何もしない
 */
void amark_definition_table_deinit(amark_definition_table_t *table);

/*
 * ブロック記録。解析中に作られたブロック（文書を含む）と、インライン対象として登録されたノードごとに
 * 1 つ、ノードのポインタをキーとしてブロック段階の records に持つ。解析中の状態はノードに書かない（8.6）。
 * インライン段階の完了まで保ち、ブロック段階の後片付けで解放する
 */
typedef struct amark_block_record
{
    bool last_line_blank;          /* 最後の行が空行だったか（8.4） */
    bool inline_target;            /* インライン解析の対象として登録されたか */
    amark_buffer_t inline_content; /* インライン対象の内容（所有。対象でなければ空） */
} amark_block_record_t;

/*
 * 行カーソル（block_line.c）。行は前処理済みの 1 行（行末を含まない、妥当な UTF-8）で、次の行の処理まで
 * 有効。offset は行頭からのバイト位置、column は現在の位置の桁。桁はタブ以外の文字（コードポイント）
 * ごとに 1 つ進み、タブは次の 4 の倍数の桁へ進む（3.6）。partial_tab が 0 でなければ text.data[offset]
 * はタブで、そのタブのうち未消費の桁数（1〜3）を表し、column は消費済みの桁を含む（column + partial_tab
 * が次のタブ位置）。first_nonspace（現在の位置から最初のスペースとタブでないバイト位置、なければ行の
 * 長さ）とその桁 nonspace_column は遅延計算し、nonspace_valid の間は再計算しない。first_nonspace
 * より手前への読み進めでは結果が変わらないので計算済みのまま保つ（1 行で各バイトを定数回だけ走査、15.1）。
 * 位置の保存と復元は構造体のコピーで行う
 */
typedef struct amark_block_line
{
    amark_slice_t text;
    size_t offset;
    size_t column;
    size_t partial_tab;
    bool nonspace_valid;
    size_t first_nonspace;
    size_t nonspace_column;
} amark_block_line_t;

/* line を行 text の先頭（桁 0、部分消費なし）に置く */
void amark_block_line_set(amark_block_line_t *line, amark_slice_t text);

/* 現在の位置から最初のスペースとタブでないバイト位置（なければ行の長さ） */
size_t amark_block_line_first_nonspace(amark_block_line_t *line);

/* 現在の位置から最初のスペースとタブでない文字までの桁数（部分消費中のタブの残りを含む） */
size_t amark_block_line_indent(amark_block_line_t *line);

/* 現在の位置から行末までがスペースとタブだけ（空を含む）なら true（空行の判定、4.1） */
bool amark_block_line_is_blank(amark_block_line_t *line);

/* 現在の位置のバイト（0〜255）。部分消費中はそのタブ。行末なら -1 */
int amark_block_line_peek(const amark_block_line_t *line);

/*
 * bytes バイト進める。部分消費中のタブはその残りの桁を消費して 1 バイトと数える。bytes が 0 なら
 * 何もしない。行末で止まる
 */
void amark_block_line_advance(amark_block_line_t *line, size_t bytes);

/*
 * columns 桁進める。タブの残りの幅が残りの桁より大きければ、offset をタブに置いたまま partial_tab に
 * 未消費の桁を記録する（部分消費、3.6）。タブ以外は 1 文字（多バイト文字は全体）を 1 桁として進める。
 * 行末で止まる
 */
void amark_block_line_advance_columns(amark_block_line_t *line, size_t columns);

/* 最初のスペースとタブでない文字（なければ行末）まで進める。部分消費中のタブの残りも消費する */
void amark_block_line_skip_to_nonspace(amark_block_line_t *line);

/*
 * 現在の位置から行末までの生のバイト列を返す（部分消費中はそのタブを含む）。先頭の空白を除いて使う
 * フォールバック段落の行に用いる
 */
amark_slice_t amark_block_line_rest(const amark_block_line_t *line);

/*
 * 行の残りを内容として out に追記する。部分消費中なら、そのタブの未消費の桁数のスペースを補ってから
 * タブの次のバイト以降を続ける（6.5）。確保に失敗すれば AMARK_ERROR_NO_MEMORY（大きさがあふれれば
 * AMARK_ERROR_OVERFLOW）を返し、out を変えない
 */
amark_error_t amark_block_line_append_rest(const amark_block_line_t *line, amark_buffer_t *out);

/*
 * 開いているブロック（ブロック段階のスタックの 1 段）。syntax が NULL なのは底の文書だけ。
 * フォールバック段落の syntax は &amark_paragraph_syntax。
 * INLINE のブロックの行は content に \n で連結し、各行の終わりの位置を line_ends に持つ。段落の内容の
 * 処理器が消費した先頭の行は、閉じるか引き取られるまで content に残したまま line_start で飛ばす
 * （消費のたびに内容を詰め直さない、15.1）。処理器の適用の結果は、適用した時点の line_count を
 * processed_lines に記録し、行が加わるまで再適用しない
 */
typedef struct amark_open_block
{
    amark_node_t *node; /* 文書の木に連結済み */
    const amark_block_syntax_t *syntax;
    void *state; /* 構文の状態（destroy_state で 1 回だけ後片付けする） */
    /* 構文を含む拡張の方言内の添字（文書とフォールバック段落は AMARK_EXTENSION_INDEX_NONE） */
    size_t extension_index;
    amark_block_record_t *record; /* node のブロック記録（records が所有） */
    amark_buffer_t content;       /* INLINE: 行を \n で連結した内容 */
    size_t *line_ends;            /* 段落の各行の content 内の終わりの位置。0 件の間は NULL */
    size_t line_count;
    size_t line_cap;
    size_t line_start; /* 処理器が消費していない最初の行（[line_start, line_count) が段落の行） */
    size_t processed_lines; /* 処理器を適用した時点の line_count。未適用なら SIZE_MAX */
    bool close_after_line;  /* この行の内容を加えた後で閉じる */
} amark_open_block_t;

typedef struct amark_block_engine amark_block_engine_t;

/*
 * 文脈を渡しているコールバックの種別。文脈の公開関数は、呼び出し可能な時点かをこれで検査する
 * （行の問い合わせと読み進めは START と CONTINUE でだけ有効）
 */
typedef enum amark_block_context_phase
{
    AMARK_BLOCK_CONTEXT_PHASE_NONE,     /* コールバックの外 */
    AMARK_BLOCK_CONTEXT_PHASE_START,    /* 開始判定（start） */
    AMARK_BLOCK_CONTEXT_PHASE_CONTINUE, /* 継続判定（continue_line） */
    AMARK_BLOCK_CONTEXT_PHASE_FINALIZE, /* クローズ時の処理（finalize） */
    AMARK_BLOCK_CONTEXT_PHASE_PROCESS   /* 段落の内容の処理器（process） */
} amark_block_context_phase_t;

/* ブロック構文のコールバックに渡す文脈。ブロック段階の内部状態への窓口 */
struct amark_block_context
{
    amark_block_engine_t *engine;
    amark_block_context_phase_t phase;
};

/*
 * ブロック段階（block_engine.c）。開いているブロックのスタック（文書が底、常に 1 段以上）と、
 * ノードのポインタをキーとするブロック記録の表を持つ。1 行ごとに、外側から継続判定 → 最後に継続した
 * ブロックが RAW でなければ優先順位の順の開始判定（コンテナが開けば同じ行で続ける）→ 遅延継続の判定
 * （成り立てば行を前の行の最も内側のブロックに加えて終える）→ 未一致のブロックのクローズ → 空行の記録 →
 * 内容の追加（tip の内容の扱いに従う。tip が子のブロックを持ち行が空行でなければフォールバック段落を開く）
 * → 行の後のクローズの順に行う。文書は所有しない（パーサが所有する）。
 * スタックの添字はブロックの深さ（文書が 0）と一致し、閉じるまで変わらない
 */
struct amark_block_engine
{
    const amark_dialect_t *dialect;
    size_t max_nesting_depth;
    amark_node_t *document;

    amark_open_block_t *stack; /* [0] は文書 */
    size_t depth;              /* 開いているブロックの数（文書を含む） */
    size_t stack_cap;

    amark_parser_map_t records; /* amark_node_t * → amark_block_record_t *（所有） */

    amark_block_line_t line; /* 処理中の行 */
    amark_block_context_t ctx;

    /* 1 行の処理の一時状態 */
    bool prev_tip_lazy; /* 前の行の終わりの最も内側のブロックが遅延継続を受け付ける（7.1） */
    bool all_matched; /* この行ですべての開いているブロックが継続した */
    size_t matched;   /* 最後に継続したブロックの添字（文書は常に継続する） */
    size_t container; /* 開くブロックの追加先の添字（get_container） */
    bool unmatched_closed; /* この行で未一致のブロックを閉じ終えた（最初の open の直前に閉じる） */
    size_t continuing;       /* 継続判定中のブロックの添字（CONTINUE の間だけ有効） */
    size_t close_after_from; /* close_after_line が指示されたブロックの最小の添字。なければ SIZE_MAX */

    /* 開始判定 1 回（start の 1 回の呼び出し）の一時状態 */
    size_t start_opened; /* この開始判定で開いたブロックの数 */
    size_t last_opened; /* この開始判定で最後に開いたブロックの添字（start_opened > 0 のとき有効） */
    bool paragraph_queried; /* この開始判定で get_paragraph が中断される段落の行数を返した */

    /*
     * 文脈関数の失敗（契約違反、確保の失敗など）の最初のエラー。コールバックがそのエラーを無視して
     * AMARK_OK を返しても、エンジンはコールバックの後でこれを解析の結果とする
     */
    amark_error_t context_error;

    /* クローズ時の処理（finalize）の間、閉じているブロック（スタックから外した写し）。それ以外は NULL */
    const amark_open_block_t *closing;

    /*
     * この解析の定義テーブル（パーサが所有する）。amark_block_engine_init は設定せず、パーサが init の
     * 成功の直後に設定する
     */
    amark_definition_table_t *definitions;

    /*
     * 拡張ごとの解析状態（パーサが所有する。添字は方言内の拡張の添字）と、呼び出し中のコールバックの部品を
     * 含む拡張の添字（コールバックの外と、拡張に属さない部品では AMARK_EXTENSION_INDEX_NONE）。
     * amark_block_engine_init は extension_states を NULL にし、パーサが init の成功の直後に設定する。
     * current_extension はコールバックの呼び出しごとに「保存 → 設定 → 呼び出し → 復元」する
     */
    void *const *extension_states;
    size_t current_extension;
};

/*
 * 拡張ごとの解析状態の配列 states の extension_index 番目の状態。文脈の get_state（段）と後処理（パーサ）が
 * 使う。段がパーサ（parser.c）を呼ばないよう、ここに static inline で置く。
 * states が NULL か extension_index が AMARK_EXTENSION_INDEX_NONE なら NULL
 */
static inline void *amark_parser_extension_state(void *const *states, size_t extension_index)
{
    if ((states == NULL) || (extension_index == AMARK_EXTENSION_INDEX_NONE))
    {
        return NULL;
    }

    return states[extension_index];
}

/*
 * engine を初期化し、文書 document（子を持たない文書ノード、所有しない）を底に積み、文書のブロック記録を
 * 作る。dialect は凍結済み、opts は検証済み。確保に失敗すれば AMARK_ERROR_NO_MEMORY を返し、engine に
 * 何も残さない（後片付け不要）
 */
amark_error_t amark_block_engine_init(amark_block_engine_t *engine, const amark_dialect_t *dialect,
                                      const amark_parser_options_t *opts, amark_node_t *document);

/*
 * 前処理済みの 1 行（行末を含まない）を処理する。エラー（確保の失敗、コールバックのエラー）が返れば
 * 解析は失敗であり、engine には amark_block_engine_deinit だけを呼んでよい
 */
amark_error_t amark_block_engine_process_line(amark_block_engine_t *engine, amark_slice_t line);

/* 文書の終わり: 開いているブロックを内側から閉じる（文書は開いたまま）。エラーは process_line と同じ扱い */
amark_error_t amark_block_engine_finish(amark_block_engine_t *engine);

/*
 * 開始判定の中の open（block_context.c から呼ぶ。文脈の段階、syntax と node が NULL でないこと、node が
 * 親を持たず文書でないことは呼び出し側が検査済み）。syntax が方言に含まれない、この開始判定で既に
 * AMARK_BLOCK_OPEN_MAX_PER_START 個開いた、葉を開いた後にさらに開く場合は AMARK_ERROR_INVALID_ARGUMENT。
 * 最初の open の直前に未一致のブロックを閉じ、追加先から外側へ node の種別を受け入れる最初のブロックを
 * 探して内側のブロックを閉じ（文書まで受け入れなければ AMARK_ERROR_INVALID_CHILD）、node を子として
 * 追加して積む。node と state の所有は成否にかかわらず引き取り、失敗は context_error に記録する
 */
amark_error_t amark_block_engine_open(amark_block_engine_t *engine, const amark_block_syntax_t *syntax,
                                      amark_node_t *node, void *state);

/*
 * 開始判定の中の add_content: この開始判定で最後に開いたブロックの内容に text を追記する（RAW は生の
 * 追記、INLINE は 1 行として追加）。何も開いていない、最後に開いたブロックが BLOCKS か NONE、text の
 * data が NULL で len が 1 以上なら AMARK_ERROR_INVALID_ARGUMENT。失敗は context_error に記録する
 */
amark_error_t amark_block_engine_add_start_content(amark_block_engine_t *engine, amark_slice_t text);

/*
 * 開始判定の中の open_from_paragraph（block_context.c から呼ぶ。文脈の段階、syntax と node が NULL で
 * ないこと、node が親を持たず文書でないことは呼び出し側が検査済み）。中断される段落（追加先）の行
 * [first_line, 行数) を引き取り、段落を行 [0, first_line) だけで閉じ（first_line == 0 なら段落を取り除く）、
 * 段落の親を追加先として open と同じ手順で開き、引き取った行を新しいブロックの内容の初期値にする（RAW は
 * 各行の末尾に \n、INLINE は行ごとに追加）。この開始判定で get_paragraph が呼ばれていない、追加先が
 * 中断される段落でない、first_line が行数以上、syntax の内容が RAW と INLINE 以外、open の契約に反する
 * 場合は AMARK_ERROR_INVALID_ARGUMENT。node と state の所有は成否にかかわらず引き取り、失敗は
 * context_error に記録する
 */
amark_error_t amark_block_engine_open_from_paragraph(amark_block_engine_t *engine, const amark_block_syntax_t *syntax,
                                                     amark_node_t *node, void *state, size_t first_line);

/* block が遅延継続を受け付ける（AMARK_BLOCK_FLAG_LAZY を持つ INLINE のブロック。フォールバック段落を含む） */
bool amark_block_engine_accepts_lazy(const amark_open_block_t *block);

/*
 * 開始判定の中で、追加先が中断される段落（遅延継続を受け付けるブロック）なら true。段落の内容の処理器が
 * 段落を消費し尽くした後は false
 */
bool amark_block_engine_interrupts_paragraph(const amark_block_engine_t *engine);

/*
 * 中断される段落の行数（処理器を適用した後）を *line_count に書く。中断される段落がなければ 0 で
 * AMARK_OK。処理器のエラーは context_error に記録して返す
 */
amark_error_t amark_block_engine_get_paragraph(amark_block_engine_t *engine, size_t *line_count);

/* get_paragraph の後の index 番目の段落の行。範囲外と get_paragraph の前は {NULL, 0} */
amark_slice_t amark_block_engine_get_paragraph_line(const amark_block_engine_t *engine, size_t index);

/*
 * クローズ時の処理の中の set_inline_content: クローズ中の INLINE のブロックのインライン内容を content の
 * 複製で置き換える。クローズ中のブロックが INLINE でなければ AMARK_ERROR_INVALID_ARGUMENT。失敗は
 * context_error に記録する
 */
amark_error_t amark_block_engine_set_inline_content(amark_block_engine_t *engine, amark_slice_t content);

/*
 * クローズ時の処理の中の add_inline_target: クローズ中のブロックの子孫 node（インラインの子を受け入れる
 * 種別）を content の複製でインライン対象に加える（既に対象なら内容を置き換える）。子孫でない、受け入れない
 * 場合は AMARK_ERROR_INVALID_ARGUMENT。失敗は context_error に記録する
 */
amark_error_t amark_block_engine_add_inline_target(amark_block_engine_t *engine, amark_node_t *node,
                                                   amark_slice_t content);

/*
 * close_after_line: 開始判定の中では最後に開いたブロックを、継続判定の中では継続判定中のブロックを、
 * この行の内容を加えた後で閉じるよう印を付ける。開始判定で何も開いていなければ何もしない
 */
void amark_block_engine_close_after_line(amark_block_engine_t *engine);

/*
 * 文脈関数の失敗 err を記録する（最初の 1 つだけを保つ）。文脈がコールバックの外（段階 NONE）なら
 * 記録しない
 */
void amark_block_engine_record_error(amark_block_engine_t *engine, amark_error_t err);

/*
 * node のブロック記録を返す。なければ NULL。インライン対象は inline_target が true の記録で、
 * 内容は inline_content。amark_block_engine_deinit まで有効
 */
const amark_block_record_t *amark_block_engine_find_record(const amark_block_engine_t *engine,
                                                           const amark_node_t *node);

/*
 * 閉じられずに残ったブロックの状態の後片付け（destroy_state を 1 回ずつ）、内容とブロック記録の解放を
 * 行う。文書の木は変更・解放しない。後で amark_block_engine_init で再利用してよい
 */
void amark_block_engine_deinit(amark_block_engine_t *engine);

/*
 * フォールバック段落（paragraph.c）。方言に属さない内部の静的な構文: 内容 INLINE、
 * AMARK_BLOCK_FLAG_LAZY、継続は「行が空行でなければ YES」、ノードは標準の AMARK_NODE_PARAGRAPH
 */
extern const amark_block_syntax_t amark_paragraph_syntax;

/*
 * INLINE のブロック block（フォールバック段落を含む）に行の残り rest を 1 行として加える: 先頭のスペースとタブを除き、2
 * 行目以降は前に \n を 置き、行の終わりの位置を記録する（4.3）。確保に失敗すれば AMARK_ERROR_NO_MEMORY を返し、block を
 * 変えない
 */
amark_error_t amark_paragraph_add_line(amark_open_block_t *block, amark_slice_t rest);

/*
 * INLINE のブロック block に text をそのまま 1 行として加える（先頭の空白を除かない）。2 行目以降は前に
 * \n を置き、行の終わりの位置を記録する。確保に失敗すれば AMARK_ERROR_NO_MEMORY を返し、block を
 * 変えない
 */
amark_error_t amark_paragraph_append_line(amark_open_block_t *block, amark_slice_t text);

/* block の段落の行 [line_start, line_count) を \n で連結した内容（処理器に渡す内容） */
amark_slice_t amark_paragraph_lines(const amark_open_block_t *block);

/* block の段落の index 番目（line_start から数える）の行。範囲外は {NULL, 0} */
amark_slice_t amark_paragraph_line(const amark_open_block_t *block, size_t index);

/*
 * フォールバック段落 block に段落の内容の処理器を凍結時の順に適用する（7.4）。処理器が 1 行以上消費したら
 * 先頭の行を除いて最初の処理器から繰り返し、すべてが 0 を返すか行が尽きたら終える。前回の適用から行が
 * 加わっていなければ何もしない（15.1）。フォールバック段落でなければ何もしない。処理器は段階 PROCESS の
 * 文脈で呼ぶ。処理器のエラー（と文脈関数の失敗）を返す
 */
amark_error_t amark_paragraph_process(amark_block_engine_t *engine, amark_open_block_t *block);

/*
 * block の行数を処理器が消費していない最初の count 行（[line_start, line_start + count)）に減らす。
 * 処理器の適用の結果は保つ（閉じるときに再適用しない）
 */
void amark_paragraph_truncate(amark_open_block_t *block, size_t count);

/*
 * 段落 block を閉じる準備をする。フォールバック段落なら処理器を適用し（7.4）、行が残らなければ *keep を
 * false にする（呼び出し側がノードを取り除く、7.5）。残れば処理器が消費した行を内容から除き、最後の行の
 * 末尾のスペースとタブを除き（4.3）、*keep を true にする。内容は block->content に残る
 */
amark_error_t amark_paragraph_close(amark_block_engine_t *engine, amark_open_block_t *block, bool *keep);

typedef struct amark_inline_engine amark_inline_engine_t;

/*
 * インライン文脈を渡しているコールバックの種別。文脈の公開関数は、コールバックの中（NONE 以外）でだけ
 * 有効で、それ以外の呼び出しは構文の契約違反として無い値を返す
 */
typedef enum amark_inline_context_phase
{
    AMARK_INLINE_CONTEXT_PHASE_NONE,  /* コールバックの外 */
    AMARK_INLINE_CONTEXT_PHASE_PARSE, /* インライン構文の parse */
    AMARK_INLINE_CONTEXT_PHASE_CREATE /* デリミタ処理器の create（問い合わせだけが有効で、出力は契約違反） */
} amark_inline_context_phase_t;

/* インライン構文のコールバックに渡す文脈。インライン段階の内部状態への窓口 */
struct amark_inline_context
{
    amark_inline_engine_t *engine;
    amark_inline_context_phase_t phase;
};

/* デリミタの連結の終わり（処理中の前後のデリミタがない） */
#define AMARK_INLINE_DELIMITER_NONE SIZE_MAX

/*
 * デリミタスタックの 1 要素（inline_delimiter.c）。text は並びを置いた text ノード（解析中の木が所有）で、
 * literal は処理の間は書き換えず、スタックから除くときに残りの info.len で 1 回だけ確定する（15.1）。
 * group は (handler, character) の組の番号。prev / next は処理中だけ使う、範囲内の生きているデリミタの連結で、
 * active はまだスタックから除かれていないこと
 */
typedef struct amark_inline_delimiter
{
    const amark_delimiter_handler_t *handler;
    amark_delimiter_info_t info;
    amark_node_t *text;
    size_t offset;          /* 並びの内容中の位置（確定する literal の出どころ） */
    size_t extension_index; /* 積んだ構文を含む拡張の添字（create の中の get_state / get_extension 用） */
    size_t group;
    size_t prev;
    size_t next;
    bool active;
} amark_inline_delimiter_t;

/*
 * (handler, character) の組と、閉じ側の分類ごとの探索の下限 bottom（デリミタの番号。開き側はこれ以上の
 * 番号に限る）。stamp が処理の回数と異なれば、その処理の範囲の下限に戻してから使う（10.4）
 */
typedef struct amark_inline_delimiter_group
{
    const amark_delimiter_handler_t *handler;
    char character;
    size_t stamp;
    size_t bottom[AMARK_DELIMITER_CLASS_COUNT];
} amark_inline_delimiter_group_t;

/* ブラケットスタックの要素を確保する単位（要素の数）。要素は塊ごとに確保し、移動しない */
#define AMARK_INLINE_BRACKET_CHUNK 64u

/*
 * ブラケットスタックの 1 要素（inline_bracket.c）。公開の amark_inline_bracket_t の実体で、ハンドルは要素の
 * アドレス。要素は塊（AMARK_INLINE_BRACKET_CHUNK 個）ごとに確保してインライン段階の後片付けまで動かさない
 * ので、後から積んでもハンドルは変わらない。text は開きを置いた text ノード（解析中の木が所有し、閉じるまで
 * 追加先の直下にある）、index はスタックの中の位置（0 が底）、delimiter_height は積んだ時点のデリミタ
 * スタックの高さ（閉じでその上のデリミタを処理する）
 */
struct amark_inline_bracket
{
    const amark_inline_engine_t *engine;
    amark_node_t *text;
    unsigned flags;
    size_t content_offset;
    size_t delimiter_height;
    size_t index;
};

/*
 * インライン段階（inline_engine.c）。インライン対象を 1 つずつ解析する（パーサが文書順に渡す）。
 * 1 つの対象の解析は、内容を先頭から読み、トリガー表に構文の一覧がないバイトの連続を保留テキストへ
 * まとめて加え、一覧があるバイトでは優先順位の順に構文の parse を呼ぶ（9.2、9.3）。採用されなかった
 * 呼び出し（handled が偽、または位置が進んでいない）は、その間に追加したノードとテキストを取り消し、
 * 位置を戻す（9.4）。内容の終わりの処理（保留テキストの確定）までを終えてから戻る（9.1）。
 *
 * 保留テキストは pending の [pending_start, pending_len) で、ノードの追加の直前と内容の終わりにだけ
 * 1 つの text ノードとして確定する（9.6）。コールバックの中の確定は pending_start を進めるだけで
 * 領域を空にしない（取り消しで確定前の保留テキストを復元するため）。末尾のスペースの数 pending_spaces を
 * 追記した分から更新し、除去を定数時間にする。call_* は 1 回の呼び出しの取り消し用の記録で、取り消しの
 * 手間を呼び出しが追加した量に比例させる（15.1、inline_engine.c の冒頭を参照）。
 * 文書と定義テーブルは所有しない（パーサが所有する）
 */
struct amark_inline_engine
{
    const amark_dialect_t *dialect;
    amark_definition_table_t *definitions; /* この解析の定義テーブル */
    const amark_node_t *document;          /* 解析中の文書（append_node の契約の検査用） */
    amark_inline_context_t ctx;

    /* 解析中のインライン対象（parse の間だけ有効） */
    amark_node_t *target;  /* 追加先。1 つの対象の間は変わらない */
    amark_slice_t content; /* 対象の内容（妥当な UTF-8） */
    size_t offset;         /* 内容中の現在の位置 */

    char *pending;         /* 保留テキストの領域（容量 0 の間は NULL） */
    size_t pending_len;    /* 領域の使用中の長さ */
    size_t pending_cap;    /* 領域の容量 */
    size_t pending_start;  /* [pending_start, pending_len) が保留テキスト（手前は確定済み） */
    size_t pending_spaces; /* 保留テキストの末尾の ' ' の数 */

    /* 1 回の呼び出しの取り消し用の記録（構文を呼ぶ直前に設定する） */
    size_t call_start;     /* 呼び出し前の pending_start */
    size_t call_len;       /* 呼び出し前の pending_len */
    size_t call_spaces;    /* 呼び出し前の pending_spaces */
    size_t call_low;       /* 呼び出しの間の pending_len の最小値 */
    size_t call_dirty_end; /* 呼び出しの間に追記した範囲の終わりの最大値（0 なら追記なし） */
    amark_node_t *call_base; /* 最初の確定で作った、呼び出し前の保留テキストの非空白部分の text ノード */
    bool call_flushed; /* 呼び出しの間に確定したか */
    size_t call_delimiter_count; /* 呼び出し前のデリミタスタックの高さ（取り消しで積んだ分を除く） */
    size_t call_bracket_low; /* 呼び出しの間のブラケットスタックの高さの最小値（取り消しでここまで戻す） */
    bool call_closed_bracket; /* 呼び出しの間にブラケットを閉じたか（閉じは取り消せない） */

    /*
     * デリミタスタック（inline_delimiter.c）。処理の外では delimiters[0, delimiter_count) がすべて生きている
     * スタックで、番号は積んだ順。groups は 1 つの対象の中で出現した (handler, character) の組
     */
    amark_inline_delimiter_t *delimiters;
    size_t delimiter_count;
    size_t delimiter_cap;
    amark_inline_delimiter_group_t *groups;
    size_t group_count;
    size_t group_cap;
    size_t process_stamp; /* デリミタ処理の回数（組の下限の遅延した初期化用） */

    /*
     * ブラケットスタック（inline_bracket.c）。i 番目の要素は bracket_chunks[i / AMARK_INLINE_BRACKET_CHUNK] の
     * i % AMARK_INLINE_BRACKET_CHUNK 番目で、[0, bracket_count) がスタック。bracket_watermarks[b] より下の
     * 番号の要素は、フラグのビット b を持てば無効（11.4）。高さを下げるときに水位線も高さまで下げるので、
     * 水位線は常にスタックの高さ以下で、後から積んだ要素は無効にならない
     */
    size_t max_bracket_depth; /* ブラケットスタックの深さの上限（解析オプション、15.3） */
    amark_inline_bracket_t **bracket_chunks;
    size_t bracket_chunk_count; /* 確保済みの塊の数 */
    size_t bracket_chunk_cap;   /* bracket_chunks の容量 */
    size_t bracket_count;
    size_t bracket_watermarks[AMARK_BRACKET_FLAG_BITS];

    /*
     * 文脈関数の失敗（契約違反、確保の失敗など）の最初のエラー。コールバックがそのエラーを無視して
     * AMARK_OK を返しても、エンジンはコールバックの後でこれを解析の結果とする
     */
    amark_error_t context_error;

    /*
     * 拡張ごとの解析状態（パーサが所有する。添字は方言内の拡張の添字）と、呼び出し中のコールバックの部品を
     * 含む拡張の添字（BlockEngine と同じ）。amark_inline_engine_init は extension_states を NULL にし、
     * パーサが init の直後に設定する
     */
    void *const *extension_states;
    size_t current_extension;
};

/*
 * engine を確保なしに初期化する。dialect は凍結済み、definitions はこの解析の定義テーブル、document は
 * 解析中の文書（いずれも所有しない）、max_bracket_depth はブラケットスタックの深さの上限（1 以上）。
 * 失敗しない
 */
void amark_inline_engine_init(amark_inline_engine_t *engine, const amark_dialect_t *dialect,
                              amark_definition_table_t *definitions, const amark_node_t *document,
                              size_t max_bracket_depth);

/*
 * インライン対象のノード target に、その内容 content（妥当な UTF-8）を解析した結果を子として追加する。
 * 内容の終わりの処理まで完了してから戻る。インライン構文がなければ、内容が空でない限りその全体が
 * 1 つの text ノードになる（4.4）。構文のエラー、文脈関数の失敗、確保の失敗を返す（解析の失敗。
 * target に途中まで追加した子は残るので、パーサが文書ごと破棄する）
 */
amark_error_t amark_inline_engine_parse(amark_inline_engine_t *engine, amark_node_t *target, amark_slice_t content);

/* engine が保持する領域を解放する。後で amark_inline_engine_init で再利用してよい */
void amark_inline_engine_deinit(amark_inline_engine_t *engine);

/*
 * 保留テキストが空でなければ 1 つの text ノードとして追加先の末尾に確定する（inline_engine.c）。
 * 保留テキストの確定はすべてこれを通す
 */
amark_error_t amark_inline_engine_flush(amark_inline_engine_t *engine);

/* 文脈関数の失敗 err を記録する（最初の 1 つだけを保つ）。コールバックの外なら記録しない */
void amark_inline_engine_record_error(amark_inline_engine_t *engine, amark_error_t err);

/* コールバックの中なら、文脈 ctx のインライン段階を返す（inline_engine.c）。それ以外（NULL の文脈を含む）は NULL */
amark_inline_engine_t *amark_inline_context_engine(const amark_inline_context_t *ctx);

/*
 * 出力の文脈関数が使えるとき（parse の中）だけ、文脈 ctx のインライン段階を返す（inline_engine.c）。
 * デリミタ処理器の create の中なら契約違反を記録して NULL、コールバックの外と NULL の文脈も NULL
 */
amark_inline_engine_t *amark_inline_context_output_engine(const amark_inline_context_t *ctx);

/* デリミタスタックと組を空にする（inline_delimiter.c。領域は保つ）。対象の解析の始めに呼ぶ */
void amark_inline_delimiters_reset(amark_inline_engine_t *engine);

/*
 * デリミタスタックの bottom 番目より上のデリミタを処理する（inline_delimiter.c、10.2〜10.5）。閉じ側を
 * 左から調べて同じ処理器・同じ文字の開き側と照合し、一致すれば処理器が作るノードで間を囲む。終わりに
 * 範囲のデリミタをすべて除き（テキストを確定し）、スタックの高さを bottom にする。内容の終わりでは
 * bottom = 0、ブラケットの閉じではブラケットを積んだ時点の高さ。処理器と確保のエラーを返す
 */
amark_error_t amark_inline_delimiters_process(amark_inline_engine_t *engine, size_t bottom);

/* デリミタスタックと組の領域を解放する（inline_delimiter.c） */
void amark_inline_delimiters_deinit(amark_inline_engine_t *engine);

/* ブラケットスタックを空にし、水位線を 0 にする（inline_bracket.c。領域は保つ）。対象の解析の始めに呼ぶ */
void amark_inline_brackets_reset(amark_inline_engine_t *engine);

/*
 * ブラケットスタックの高さを height にする（inline_bracket.c）。height が今の高さ以上なら何もしない。
 * 水位線を height までに下げ、呼び出しの間の高さの最小値 call_bracket_low を更新する（定数時間）。
 * 除いた開きの text ノードはテキストとして残る（11.5、11.6）
 */
void amark_inline_brackets_pop(amark_inline_engine_t *engine, size_t height);

/* ブラケットスタックの領域を解放する（inline_bracket.c） */
void amark_inline_brackets_deinit(amark_inline_engine_t *engine);

/* パーサの状態（parser.c）。図「パーサの状態」の Ready / Finished / Failed */
typedef enum amark_parser_state
{
    AMARK_PARSER_STATE_READY,
    AMARK_PARSER_STATE_FINISHED,
    AMARK_PARSER_STATE_FAILED
} amark_parser_state_t;

/*
 * パーサ（parser.c）。1 回の解析の状態（入力の読み取り、ブロック段階、インライン段階、定義テーブル、
 * 未完成の文書）を所有し、方言は参照するだけ。document が NULL でない間だけ解析中で、blocks と inlines は
 * 初期化済み。Finished と Failed では document は NULL（文書は呼び出し側へ渡したか、破棄した）
 */
struct amark_parser
{
    amark_dialect_t *dialect; /* 凍結済み。所有しない */
    amark_parser_options_t options;
    amark_parser_state_t state;
    amark_input_reader_t reader;
    amark_block_engine_t blocks;
    amark_inline_engine_t inlines;
    amark_definition_table_t definitions; /* 解析中だけ有効。解析の後片付けで空にする */
    void **extension_states; /* 拡張ごとの解析状態（方言の拡張の追加順）。拡張 0 個なら NULL。生成時に確保 */
    size_t extension_count; /* 方言の拡張の数（凍結済みなので変わらない） */
    size_t generation;      /* 解析を始めた回数。定義テーブルの種に混ぜる */
    amark_node_t *document; /* 未完成の文書（所有）。解析中でなければ NULL */
};

#endif /* AMARK_PARSER_PARSER_INTERNAL_H */
