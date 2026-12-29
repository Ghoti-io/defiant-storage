/*
 * SPDX-License-Identifier: LGPL-3.0-only
 *
 * Copyright (C) 2026 Corey Pennycuff
 *
 * This file is part of Ghoti.io Defiant Storage.
 *
 * Ghoti.io Defiant Storage is free software: you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public License version
 * 3 as published by the Free Software Foundation.
 *
 * Ghoti.io Defiant Storage is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU Lesser
 * General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

/**
 * @file query.h
 * @brief The query form over the current entities of one declared type.
 * @stability free
 *
 * A query is **data, not code**: a bounded tree of predicates, a sort, an
 * offset and a limit. The caller builds the tree in its own memory and the
 * port reads it during one call. Nothing in it is ever spliced into SQL: a
 * backend that speaks SQL builds its statement from a fixed vocabulary, and
 * every constant, and the page, reach it as a bound value.
 * gdefstor_entity_query() and gdefstor_entity_count() ask it of the entities
 * of one declared type (model.h), over their current trees.
 *
 * ## Operands
 *
 * - ::GDEFSTOR_QUERY_FIELD: a field path (`lines.taxes.amount`) to an active,
 *   non-personal scalar field. Its set is that field's values on every current
 *   item that has one, so a comparison on a field inside a multiple, or inside
 *   a group inside one, holds when **some** item matches. Two comparisons are
 *   each decided on their own: `lines.sku = 'A' and lines.qty > 5` does not
 *   say it is the same line. An absent value adds nothing.
 * - ::GDEFSTOR_QUERY_VALUES: typed constants (GDEFSTOR_Value), all of one type.
 * - ::GDEFSTOR_QUERY_META: a fact of the entity record (::GDEFSTOR_QueryMeta).
 * - ::GDEFSTOR_QUERY_ENTITY: the entity's public id, typed as a reference.
 * - ::GDEFSTOR_QUERY_CONST: texts; only the MAC of blind-index equality.
 *
 * The two sides of a comparison have the same type (a reference compares with
 * a reference or the public id; a decimal with a decimal of the same scale).
 * `=`, `!=` and `in` take any type; `<`, `<=`, `>`, `>=` take integer, decimal,
 * float, date and date-time, and compare numbers, not text. `=` holds when
 * some value on the left equals some on the right; `!=` holds exactly when
 * `=` does not; `in` is `=` against a list. `and`, `or` and `not` are the
 * usual truth tables, and an `and` or `or` with no children is true and false.
 *
 * ## Text predicates
 *
 * ::GDEFSTOR_QUERY_CONTAINS and ::GDEFSTOR_QUERY_STARTS_WITH ask whether some
 * value on the left holds, or begins with, some value on the right. Both sides
 * are TEXT fields or TEXT constants; a reference, ::GDEFSTOR_QUERY_AS_TEXT, a
 * META fact and every other type are ::GDEFSTOR_ERR_INVALID. They ignore case:
 * each side is folded by gdefstor_text_fold() and the folded bytes are
 * compared. So `strasse` is found in a text that writes it with a sharp s,
 * composed and decomposed spellings match each other, `e` does not match an
 * accented one, and a needle may match inside an expansion (`s` in a sharp s).
 * The fold is not locale-specific. An empty right side holds for any text,
 * the empty text of a field flagged ::GDEFSTOR_QUERY_EMPTY_IF_NONE with no
 * value included. `=`, `!=`, `in`, order and sorting are by bytes, case kept.
 *
 * ## Languages
 *
 * A query binds **one fallback order of languages**
 * (GDEFSTOR_Query::languages, most wanted first, at most
 * ::GDEFSTOR_QUERY_MAX_LANGUAGES), and every FIELD operand, BLIND operand and
 * FIELD sort key in it, inside an EXISTS too, reads what that order shows of
 * each entity. Every entity's own source language (model.h) comes last,
 * without being named, and an order of no languages reads the source alone.
 * **The source stops the order:** an entity whose source is in it is read
 * from no language after it.
 *
 * - A **shared** field is its one value.
 * - A **translatable** value is, item by item, the translation of the first
 *   language of the order that has a value, else the source's value.
 * - A **per-language** list is taken whole from the first language of the
 *   order that has a list there, empty or not, else the source's list. Each
 *   item of a shared list around it chooses for its own list, and everything
 *   under a chosen list is that language's.
 *
 * So one condition may match a translated value of one item and the source's
 * value of the next, and a value the order hides matches nothing. An operand
 * flagged ::GDEFSTOR_QUERY_SOURCE reads the source alone, whatever the
 * order: a decision that must not depend on the reader's language is made
 * with it, beside conditions that read the order, in one statement. META and
 * ENTITY operands are the entity's and read alike in every language.
 *
 * ## A semi-join
 *
 * ::GDEFSTOR_QUERY_EXISTS names another declared type; its one child is a
 * predicate over that type's entities, and an operand flagged
 * ::GDEFSTOR_QUERY_OUTER reads the entity EXISTS is decided for, so the child
 * can say "the other entity's field equals this one's". An EXISTS inside an
 * EXISTS is refused, and so is an OUTER operand outside one. A relation read
 * as a condition is one of these.
 *
 * ## Order and pages
 *
 * A sort key is a single scalar field of the root group, a META fact or the
 * public id; no value sorts before every value; text sorts by bytes. The
 * final tiebreak is the internal row, ascending even under a descending sort,
 * which is creation order, so a page is always the same slice of one total
 * order. A limit above ::GDEFSTOR_QUERY_LIMIT_MAX is clamped to it; a limit
 * of 0 asks for every match. The total counts every match before the offset
 * and the limit.
 *
 * ## Flags
 *
 * ::GDEFSTOR_QUERY_SOURCE, on a FIELD operand (a BLIND node's included),
 * reads the source language ("Languages"). Three more flags read an operand or a sort key the way a caller whose own values
 * are texts reads them (core's conditions are), and are refused anywhere else:
 *
 * - ::GDEFSTOR_QUERY_EMPTY_IF_NONE on a FIELD operand of a TEXT or REFERENCE
 *   field: when no item the operand reads has a value, the
 *   operand is the single empty text instead of the empty set, so `= ""`
 *   holds on the entity and `!= ""` does not. On a sort key of such a field,
 *   no value sorts as the empty text, tied with it.
 * - ::GDEFSTOR_QUERY_AS_TEXT on an operand of type REFERENCE (a reference
 *   field, META CREATOR or REVISION_WHO, ENTITY): it is of type TEXT, so it
 *   compares by bytes with a text field or text constants.
 * - ::GDEFSTOR_QUERY_FIRST on a sort key: the key is a MULTIPLE scalar field
 *   of the root group, and an entity sorts by the value of its first item
 *   (the lowest order key, then the lowest item id) that has one.
 *
 * ## Blind-index equality
 *
 * A personal field holds ciphertext, so the comparisons above refuse it; it is
 * matched only by ::GDEFSTOR_QUERY_BLIND, blind-index equality: the left
 * operand a FIELD naming an active personal scalar field (no OUTER), the
 * right a ::GDEFSTOR_QUERY_CONST of exactly one text of
 * ::GDEFSTOR_BLIND_MAC_BYTES bytes. It holds when some item the left operand
 * reads ("Languages") has a value whose current version has a blind row with
 * that MAC (gdefstor_tree_set_blind()), so "some item matches" for multiples
 * and groups, and neither an older version's MAC nor a hidden language's
 * matches. It composes with every other node, inside an EXISTS too. A personal
 * field is never a sort key and never compared by range. On a store whose
 * backend has no blind table the node is ::GDEFSTOR_ERR_UNSUPPORTED.
 *
 * ## Limits and refusals
 *
 * A tree deeper than ::GDEFSTOR_QUERY_MAX_DEPTH, with more than
 * ::GDEFSTOR_QUERY_MAX_NODES nodes, or a constant larger than the caps below
 * is refused with ::GDEFSTOR_ERR_LIMIT. A shape that makes no sense, a flag
 * where it does not apply, and a type that was never declared are
 * ::GDEFSTOR_ERR_INVALID.
 *
 * The query sees the last commit. It checks no permission: the caller of the
 * port is the trusted layer, and a caller that serves a visitor puts the
 * visitor's access filter into the tree.
 */

#ifndef GHOTI_IO_GDEFSTOR_QUERY_H
#define GHOTI_IO_GDEFSTOR_QUERY_H

#include <ghoti.io/defiant-storage/allocator.h>
#include <ghoti.io/defiant-storage/macros.h>
#include <ghoti.io/defiant-storage/store.h>
#include <ghoti.io/defiant-storage/value.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Nesting of the predicate tree, the root being depth 1. */
#define GDEFSTOR_QUERY_MAX_DEPTH 64
/** Nodes in the tree, counted as the tree is walked. */
#define GDEFSTOR_QUERY_MAX_NODES 8192
/** Texts in one constant operand. */
#define GDEFSTOR_QUERY_MAX_TEXTS 256
/** Bytes in one text of a constant operand. */
#define GDEFSTOR_QUERY_MAX_TEXT_BYTES 65536
/** Sort keys. */
#define GDEFSTOR_QUERY_MAX_SORTS 4
/** Languages in a query's fallback order, the source not counted. */
#define GDEFSTOR_QUERY_MAX_LANGUAGES 8
/** The largest page. A larger limit is clamped to this. */
#define GDEFSTOR_QUERY_LIMIT_MAX 1000

/** An operand's flag: a text or reference field with no value is the single
 * empty text ("Flags"). */
#define GDEFSTOR_QUERY_EMPTY_IF_NONE 1
/** An operand's flag, inside an EXISTS: the operand is of the entity the
 * EXISTS is being decided for (the outer one), not of the one it looks at. */
#define GDEFSTOR_QUERY_OUTER 2
/** An operand's flag: a REFERENCE operand is compared as TEXT ("Flags"). */
#define GDEFSTOR_QUERY_AS_TEXT 4
/** A sort key's flag: a root MULTIPLE scalar field, sorted by its first
 * item's value ("Flags"). */
#define GDEFSTOR_QUERY_FIRST 8
/** An operand's flag: a FIELD (or BLIND) operand reads each entity's source
 * language, not the query's order ("Languages"). */
#define GDEFSTOR_QUERY_SOURCE 16

/** One text. Borrowed for the call that takes it. */
typedef struct GDEFSTOR_QueryText {
  const uint8_t * bytes; ///< May be NULL when @ref len is 0.
  size_t len;            ///< Length of @ref bytes.
} GDEFSTOR_QueryText;

/** One language of a query's fallback order. Borrowed for the call. */
typedef struct GDEFSTOR_QueryLanguage {
  const char * tag; ///< A language tag (model.h).
  size_t len;       ///< Its length.
} GDEFSTOR_QueryLanguage;

/** What an operand is. */
typedef enum GDEFSTOR_QueryKind {
  GDEFSTOR_QUERY_CONST = 1, ///< The texts listed: a blind MAC.
  GDEFSTOR_QUERY_ENTITY,    ///< The entity's public id.
  GDEFSTOR_QUERY_FIELD,     ///< The values of a field path.
  GDEFSTOR_QUERY_VALUES,    ///< Typed constants.
  GDEFSTOR_QUERY_META,      ///< A fact of the entity record.
  /** The record's type name, a text. A nested query's alone
   * (nested_query.h): an entity query and a count refuse it. */
  GDEFSTOR_QUERY_TYPE
} GDEFSTOR_QueryKind;

/** The facts of an entity record a ::GDEFSTOR_QUERY_META operand reads. */
typedef enum GDEFSTOR_QueryMeta {
  GDEFSTOR_META_PUBLISHED = 1, ///< Boolean: the newest state.
  GDEFSTOR_META_DELETED,       ///< Boolean: the newest state (soft delete).
  GDEFSTOR_META_CREATOR,       ///< Reference: who created it; none for the system.
  GDEFSTOR_META_CREATED,       ///< Date-time: when.
  GDEFSTOR_META_REVISION,      ///< Integer: the newest revision, 0 for none.
  /** Reference: who wrote the newest revision; none for an entity with no
   * revision and for one the system wrote (an empty who). */
  GDEFSTOR_META_REVISION_WHO
} GDEFSTOR_QueryMeta;

/** One side of a comparison, or a sort key. */
typedef struct GDEFSTOR_QueryOperand {
  int kind;                   ///< A ::GDEFSTOR_QueryKind.
  int flags;                  ///< ::GDEFSTOR_QUERY_EMPTY_IF_NONE and the others, or 0.
  const GDEFSTOR_QueryText * texts; ///< CONST: the texts.
  size_t text_count;          ///< CONST: how many.
  const char * field;         ///< FIELD: a dotted path of field names.
  size_t field_len;           ///< Length of @ref field.
  const GDEFSTOR_Value * values; ///< VALUES: the constants.
  size_t value_count;         ///< VALUES: how many, at most ::GDEFSTOR_QUERY_MAX_TEXTS.
  int meta;                   ///< META: a ::GDEFSTOR_QueryMeta.
  /** The node of a nested query the operand is read at (nested_query.h).
   * 0 everywhere else: an entity query and a count refuse another value. */
  size_t node;
} GDEFSTOR_QueryOperand;

/** What a node asks. */
typedef enum GDEFSTOR_QueryOp {
  GDEFSTOR_QUERY_TRUE = 1, ///< Holds.
  GDEFSTOR_QUERY_FALSE,    ///< Does not hold.
  GDEFSTOR_QUERY_AND,      ///< Every child holds.
  GDEFSTOR_QUERY_OR,       ///< Some child holds.
  GDEFSTOR_QUERY_NOT,      ///< The one child does not hold.
  GDEFSTOR_QUERY_EQ,       ///< Some left value equals some right value.
  GDEFSTOR_QUERY_NE,       ///< No left value equals any right value.
  GDEFSTOR_QUERY_IN,       ///< EQ against a list (right is VALUES).
  GDEFSTOR_QUERY_LT,       ///< Some pair, left < right.
  GDEFSTOR_QUERY_LE,       ///< Some pair, left <= right.
  GDEFSTOR_QUERY_GT,       ///< Some pair, left > right.
  GDEFSTOR_QUERY_GE,       ///< Some pair, left >= right.
  GDEFSTOR_QUERY_EXISTS,   ///< Some entity of another type satisfies the child.
  /** Blind-index equality. Left is a FIELD naming a personal field, right a
   * CONST of one text, the ::GDEFSTOR_BLIND_MAC_BYTES bytes of a MAC: holds
   * when some current value version of the field has a blind row with that
   * MAC ("Blind-index equality"). */
  GDEFSTOR_QUERY_BLIND,
  /** Some left text holds some right text, case ignored ("Text
   * predicates"). */
  GDEFSTOR_QUERY_CONTAINS,
  /** Some left text begins with some right text, case ignored. */
  GDEFSTOR_QUERY_STARTS_WITH,
  /** Some instance the left operand reads has no value. A path predicate's
   * alone (nested_query.h): an entity query and a count refuse it. */
  GDEFSTOR_QUERY_MISSING
} GDEFSTOR_QueryOp;

/** A node of the predicate tree. */
typedef struct GDEFSTOR_QueryNode {
  int op;                                   ///< A ::GDEFSTOR_QueryOp.
  GDEFSTOR_QueryOperand left;               ///< Comparisons only.
  GDEFSTOR_QueryOperand right;              ///< Comparisons only.
  const struct GDEFSTOR_QueryNode * const * children; ///< AND, OR, NOT, EXISTS.
  size_t child_count;                       ///< How many children.
  const char * exists_type;                 ///< EXISTS: the other declared type.
  size_t exists_type_len;                   ///< Length of @ref exists_type.
} GDEFSTOR_QueryNode;

/** One sort key. */
typedef struct GDEFSTOR_QuerySort {
  GDEFSTOR_QueryOperand key; ///< FIELD, META or ENTITY ("Order and pages").
  int descending;            ///< Largest first.
} GDEFSTOR_QuerySort;

/**
 * @brief Fold a text as the text predicates compare it: NFC of the full
 * default case folding (not Turkic) of the NFD of @p text.
 *
 * Every backend compares these bytes, so that they all give one answer; a
 * backend that stores a copy of a text to search stores this. Unicode's
 * stability policies keep the result for assigned code points the same in
 * later Unicode versions.
 *
 * @param alloc Allocates the result, or NULL for the default allocator.
 * @param text UTF-8 without NUL, or NULL with @p len 0.
 * @param len Its length in bytes.
 * @param[out] out The folded text, NUL-terminated, to be freed with
 *   @p alloc. Set on ::GDEFSTOR_OK for every input, the empty one included.
 * @param[out] out_len Its length, the NUL not counted.
 * @return ::GDEFSTOR_OK, ::GDEFSTOR_ERR_INVALID (a NULL output, or bytes that
 *   are not UTF-8 or hold a NUL), ::GDEFSTOR_ERR_LIMIT or
 *   ::GDEFSTOR_ERR_OOM.
 */
GDEFSTOR_API GDEFSTOR_Result gdefstor_text_fold(
    const GDEFSTOR_Allocator * alloc, const uint8_t * text, size_t len,
    uint8_t ** out, size_t * out_len);

/**
 * @brief Whether @p needle stands in @p hay as a text predicate asks.
 *
 * Both are texts already folded by gdefstor_text_fold(); they are compared by
 * bytes. The empty needle stands in every text.
 *
 * @param op ::GDEFSTOR_QUERY_STARTS_WITH for a needle at the start of @p hay;
 *   any other value for one anywhere in it.
 * @param hay The folded text searched, or NULL with @p hay_len 0.
 * @param hay_len Its length in bytes.
 * @param needle The folded text looked for, or NULL with @p needle_len 0.
 * @param needle_len Its length in bytes.
 * @return Nonzero when it does.
 */
GDEFSTOR_API int gdefstor_text_holds(int op, const uint8_t * hay,
    size_t hay_len, const uint8_t * needle, size_t needle_len);

/** A query. Begins with @ref size. */
typedef struct GDEFSTOR_Query {
  size_t size;                            ///< `sizeof(GDEFSTOR_Query)`.
  const GDEFSTOR_QueryNode * where;       ///< NULL is every row.
  const GDEFSTOR_QuerySort * sorts;       ///< Sort keys, or NULL.
  size_t sort_count;                      ///< How many.
  uint64_t offset;                        ///< Matches skipped.
  uint64_t limit;                         ///< Rows returned, 0 for all.
  /** The fallback order every field operand and sort key reads, most wanted
   * first ("Languages"), or NULL with @ref language_count 0 for each entity's
   * source alone. */
  const GDEFSTOR_QueryLanguage * languages;
  size_t language_count; ///< At most ::GDEFSTOR_QUERY_MAX_LANGUAGES.
} GDEFSTOR_Query;

/** The rows of a query. Opaque. */
typedef struct GDEFSTOR_QueryResult GDEFSTOR_QueryResult;

/** @return How many rows this page holds. */
GDEFSTOR_API size_t gdefstor_query_result_rows(const GDEFSTOR_QueryResult * r);

/** @return The matches before the offset and the limit. */
GDEFSTOR_API uint64_t gdefstor_query_result_total(
    const GDEFSTOR_QueryResult * r);

/**
 * @brief The public id of a row's entity. Valid until the result is freed.
 *
 * @return ::GDEFSTOR_OK or ::GDEFSTOR_ERR_INVALID for an index out of range.
 */
GDEFSTOR_API GDEFSTOR_Result gdefstor_query_result_entity(
    const GDEFSTOR_QueryResult * r, size_t row, const char ** out_entity,
    size_t * out_len);

/** @brief Release a result. NULL is ignored. */
GDEFSTOR_API void gdefstor_query_result_free(GDEFSTOR_QueryResult * r);

/**
 * @brief Run a query over the current entities of one declared type.
 *
 * See the file comment. gdefstor_query_result_entity() gives each entity's
 * public id.
 *
 * @return ::GDEFSTOR_OK, ::GDEFSTOR_ERR_INVALID, ::GDEFSTOR_ERR_LIMIT,
 *   ::GDEFSTOR_ERR_UNSUPPORTED (a blind node on a backend without the blind
 *   table), ::GDEFSTOR_ERR_OOM, or a backend's error.
 */
GDEFSTOR_API GDEFSTOR_Result gdefstor_entity_query(GDEFSTOR_Store * store,
    const char * tenant, size_t tenant_len, const char * type, size_t type_len,
    const GDEFSTOR_Query * query, GDEFSTOR_QueryResult ** out_result);

/**
 * @brief Count the current entities of one declared type that match, with
 * the predicate's fields read by the fallback order @p languages
 * (GDEFSTOR_Query::languages).
 *
 * The same predicate and refusals as gdefstor_entity_query().
 */
GDEFSTOR_API GDEFSTOR_Result gdefstor_entity_count(GDEFSTOR_Store * store,
    const char * tenant, size_t tenant_len, const char * type, size_t type_len,
    const GDEFSTOR_QueryLanguage * languages, size_t language_count,
    const GDEFSTOR_QueryNode * where, uint64_t * out_count);

#ifdef __cplusplus
}
#endif

#endif /* GHOTI_IO_GDEFSTOR_QUERY_H */
