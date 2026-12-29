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
 * @file nested_query.h
 * @brief A query over a tree of nodes: records, the records they reach and
 * the lists under them, returned as flat rows with their provenance.
 * @stability free
 *
 * Like query.h, a nested query is data: the caller builds it in its own memory
 * and the port reads it during one call. The port checks it whole before
 * anything is read. The rules below are the whole meaning; every backend that
 * serves the call gives exactly this answer, over one committed state, and the
 * same answer for equal input and data. It checks no permission: a caller that
 * serves a visitor puts the visitor's access rules into the targets.
 *
 * ## The tree
 *
 * Node 0 is the base (::GDEFSTOR_NESTED_BASE): one target, one type. Every
 * other node names a parent with a smaller index. A **record node** (the base,
 * FOLLOW, MATCH, REVERSE, LINK) stands for a record; an ITEMS node stands for
 * an item of a list inside a record.
 *
 * - ::GDEFSTOR_NESTED_ITEMS: the items of a multiple or per-language field or
 *   group (`field`) of the parent's record or item. A list. No targets.
 * - ::GDEFSTOR_NESTED_FOLLOW: the record a reference field of the parent names;
 *   under an ITEMS node of references, `field` "" (or the list's own path) is
 *   the item's own value. Single.
 * - ::GDEFSTOR_NESTED_MATCH: the record whose field `field` (a single,
 *   non-personal text or reference field, outside any list) equals the parent
 *   record's creator, compared by bytes. Single: of several, the one with the
 *   lowest internal row among those present. A parent with no creator, or an
 *   empty one, has none.
 * - ::GDEFSTOR_NESTED_REVERSE: the records of the target types where some item
 *   of the reference field `field` holds the parent record's id. A list.
 * - ::GDEFSTOR_NESTED_LINK: the records reached through rows of `link_type`:
 *   rows that have a revision, are not deleted, satisfy `link_where`, and
 *   whose field `near_field` equals the parent record's id; `far_field` names
 *   the record. Both fields are single, non-personal text or reference fields,
 *   read in the source language. A NULL `link_type` has no rows. Publication
 *   is not implied: `link_where` asks it. A list.
 *
 * The parent of MATCH, REVERSE and LINK is a record node, and so may be that
 * of FOLLOW; FOLLOW and ITEMS may also hang under an ITEMS node. REVERSE and
 * LINK lists are sets: a record appears once per parent however many items or
 * rows link it.
 *
 * A list node is **listed** (it has rows) or not; node 0 always is, a single
 * node never. Every list above a listed list is listed. Only listed lists have
 * a `trim`, `sorts` (node 0 too) or a `cap`. An unlisted list serves
 * predicates only.
 *
 * ## Field paths
 *
 * The field of a node, an operand, a sort key or a column is dotted from the
 * root of the node's record type, as in an entity query. It passes through no
 * multiple or per-language field or group that is not the node's own ITEMS
 * chain: that is a child ITEMS node. An ITEMS node of a list nested in a list
 * is a child of the outer list's ITEMS node, and its `field` is the full path.
 * On an ITEMS node of plain values the item's value is the path "" (or the
 * list's own path). ENTITY, TYPE and META there are those of the record that
 * holds the items. `where`, `link_where`, tests and field conditions keep the
 * entity query's path rules, through lists included.
 *
 * With several target types a path need exist in only some of them (it has no
 * value in the others), but must have one class (type, scale, personal) and
 * the same list shape in all that have it.
 *
 * ## Which records a node has
 *
 * A target is **present** when the record exists, is of an allowed type, has a
 * revision, is not deleted, satisfies that type's `where`, and satisfies the
 * node's `require`. Otherwise it is absent: a single node is **missing**, a
 * list omits it, and nothing below it exists. The base obeys the same rule; an
 * ITEMS node's `require` drops items the same way. Published is never implied.
 *
 * `where`, `link_where`, tests and field conditions are the entity query
 * language (query.h), with exactly the meaning gdefstor_entity_query() gives
 * them over that type and language order, EXISTS (whose type may be any
 * declared one, deleted and unsaved records included, as there), OUTER (the
 * record being decided), SOURCE and EMPTY_IF_NONE included. They read stored
 * values, never a field condition's effect.
 *
 * A field whose **condition** is false for a record has no value wherever the
 * query reads it: column, predicate path, sort key, and the nodes that read it
 * (ITEMS, FOLLOW, MATCH, REVERSE). A list field then has no items. A condition
 * on a group or list field covers every field under it. A target's conditions
 * are those of the record as that node has it, and cover the ITEMS nodes under
 * it. Several conditions on one path must all hold.
 *
 * A **required** single node (`required`) makes its parent's list item (or
 * base record) absent when it is missing. Absent items are not numbered or
 * counted. It is refused on a node whose parent is a single node.
 *
 * ## Languages
 *
 * Every read uses the query's order with query.h's fallback ("Languages"),
 * unless an operand is SOURCE. A shared list's items fall back value by value.
 * A per-language list is chosen whole, per record and per holder item: the
 * first language of the order that has a list there, empty or not, else the
 * source's; the source stops the order. Predicates, sorts, REVERSE, FOLLOW and
 * totals see only the chosen list.
 *
 * SOURCE is for `where`, `link_where`, tests, field conditions and the inner
 * operands of an EXISTS. On a path operand, an OUTER operand, a sort key or a
 * column it is ::GDEFSTOR_ERR_INVALID.
 *
 * ## Path predicates
 *
 * `require` (node 0's is the base filter) and `trim` are GDEFSTOR_QueryNode
 * trees whose operands read **instances**. The **scope** is the node carrying
 * the predicate. Every FIELD, ENTITY, TYPE and META operand names a node
 * (GDEFSTOR_QueryOperand::node): the scope or a node below it. VALUES and
 * CONST name none (0). Inside an EXISTS only OUTER operands name a node; the
 * others mean what they do in an entity query.
 *
 * - An operand's values are those at every instance of its node reached from
 *   the scope instance, by the membership rules above; trim, sort and cap
 *   never apply. A list yields zero or more instances; a single node yields
 *   one, possibly missing, under which lists are empty.
 * - Without EMPTY_IF_NONE an instance with no value adds nothing. With it (a
 *   text or reference operand, ENTITY included) it adds the empty text. No
 *   instances is the empty set, so `not` of a comparison holds.
 * - ::GDEFSTOR_QUERY_MISSING(left), with a FIELD (personal allowed), ENTITY or
 *   META operand: some instance has no value.
 * - Comparisons stay "some pair", `!=` "no pair equal", each decided on its
 *   own; each side gathers its set over all instances, so two fields of one
 *   list are not tied to one item.
 * - ::GDEFSTOR_QUERY_TYPE is the type name of the node's record, a text.
 * - BLIND matches a personal field at some instance.
 *
 * `where` and `require` differ on purpose: `where` reads one record as an
 * entity query does (EMPTY_IF_NONE over a multiple field with no item is the
 * empty text), `require` reads instances (a list with no item matches
 * nothing). Access rules go in `where`.
 *
 * ## Order, limits and rows
 *
 * Sort keys (at most ::GDEFSTOR_QUERY_MAX_SORTS) read from the listed node
 * through single nodes only: a single, non-personal scalar FIELD, ENTITY,
 * TYPE or META, with no flags. No value sorts before every value, so last when
 * descending; texts by bytes. Tiebreaks, always ascending: node 0, internal
 * row (creation order); ITEMS, stored order, then item id; REVERSE and LINK,
 * internal row.
 *
 * The base has `offset`, `limit` (0 is all; **no clamp**) and a total of all
 * matches, given also when the page is past the end; `skip_total` asks for
 * none. A list's items that are present and pass its `trim` are numbered from
 * 1 per parent instance; `cap` (0 is none) keeps the first ones; every row of
 * the list carries `list_total`, counted before the cap. An empty list has no
 * rows.
 *
 * A **row** is one base record or one list item: the node of its list (0 is
 * the base), its base position (from 1, within the page), up to
 * ::GDEFSTOR_NESTED_MAX_DEPTH pairs of (listed list node, item number), one
 * for each listed list on the way to it, and `list_total` (0 on base rows).
 * Rows are ordered by (base position, pairs) ascending, unused pairs being
 * (0, 0): depth first, a parent before its children, sibling lists by node
 * index.
 *
 * `row_budget` (0 is none) bounds the rows returned, base rows and items
 * together: over it the call returns ::GDEFSTOR_ERR_BUDGET and no result. It
 * does not bound the records a backend reads or sorts to find those rows.
 *
 * ## Columns
 *
 * A column is read at node 0, a listed list, or a single node reached from one
 * through single nodes; a row holds the columns of its own list node and of
 * the single nodes under it (every other column of the row is absent). It is
 * either an operand with no flags (a single field, ENTITY, TYPE or a META
 * fact), or a **test** (`tests`): one `where`-form predicate for each target
 * of the node's record, in the targets' order, giving a boolean for that
 * record. A value is typed; absent is type 0. Under a missing single node
 * every column is absent. A personal value is returned sealed, with its
 * subject.
 *
 * Each value carries a language: for a translatable field the tag it was read
 * from (the record's source language when the source's value is shown), for
 * any value in a per-language list of its own record the list's tag,
 * otherwise none.
 *
 * ## Limits and refusals
 *
 * ::GDEFSTOR_ERR_LIMIT: more than ::GDEFSTOR_NESTED_MAX_NODES nodes,
 * ::GDEFSTOR_NESTED_MAX_COLUMNS columns, ::GDEFSTOR_NESTED_MAX_LISTS listed
 * lists (node 0 not counted), ::GDEFSTOR_NESTED_MAX_DEPTH listed lists one
 * under another, ::GDEFSTOR_NESTED_MAX_TARGETS targets on a node,
 * ::GDEFSTOR_QUERY_MAX_LANGUAGES languages, ::GDEFSTOR_QUERY_MAX_SORTS sort
 * keys; more than ::GDEFSTOR_QUERY_MAX_NODES predicate nodes in the whole
 * query together, or a predicate deeper than ::GDEFSTOR_QUERY_MAX_DEPTH.
 * Everything else the rules above do not allow (a forward parent, an operand
 * above its scope, a sort through a list, an unknown type, a field no target
 * has, a personal field compared or sorted, a member set on a node it does not
 * apply to) is ::GDEFSTOR_ERR_INVALID. A backend that does not serve the call
 * is ::GDEFSTOR_ERR_UNSUPPORTED.
 */

#ifndef GHOTI_IO_GDEFSTOR_NESTED_QUERY_H
#define GHOTI_IO_GDEFSTOR_NESTED_QUERY_H

#include <ghoti.io/defiant-storage/macros.h>
#include <ghoti.io/defiant-storage/query.h>
#include <ghoti.io/defiant-storage/store.h>
#include <ghoti.io/defiant-storage/value.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Nodes of one query. */
#define GDEFSTOR_NESTED_MAX_NODES 512
/** Columns. */
#define GDEFSTOR_NESTED_MAX_COLUMNS 256
/** Listed lists, node 0 not counted. */
#define GDEFSTOR_NESTED_MAX_LISTS 32
/** Listed lists one under another, and the pairs of a row. */
#define GDEFSTOR_NESTED_MAX_DEPTH 4
/** Target types of one node. */
#define GDEFSTOR_NESTED_MAX_TARGETS 8

/** What a node is ("The tree"). */
typedef enum GDEFSTOR_NestedKind {
  GDEFSTOR_NESTED_BASE = 1, ///< Node 0.
  GDEFSTOR_NESTED_ITEMS,    ///< The items of a list in a record.
  GDEFSTOR_NESTED_FOLLOW,   ///< The record a reference names.
  GDEFSTOR_NESTED_MATCH,    ///< The record matching the parent's creator.
  GDEFSTOR_NESTED_REVERSE,  ///< The records that refer to the parent.
  GDEFSTOR_NESTED_LINK      ///< The records linked to the parent by rows.
} GDEFSTOR_NestedKind;

/** A field of a target that has a value only while @ref when holds. */
typedef struct GDEFSTOR_NestedCondition {
  size_t size;        ///< `sizeof(GDEFSTOR_NestedCondition)`.
  const char * field; ///< A field or group path of the target's type.
  size_t field_len;   ///< Its length.
  const GDEFSTOR_QueryNode * when; ///< A `where`-form predicate.
} GDEFSTOR_NestedCondition;

/** One type a record node may reach. */
typedef struct GDEFSTOR_NestedTarget {
  size_t size;       ///< `sizeof(GDEFSTOR_NestedTarget)`.
  const char * type; ///< A declared type.
  size_t type_len;   ///< Its length.
  const GDEFSTOR_QueryNode * where; ///< NULL: every record.
  const GDEFSTOR_NestedCondition * conditions; ///< Field conditions.
  size_t condition_count;                      ///< How many.
} GDEFSTOR_NestedTarget;

/** A sort key of node 0 or of a listed list. */
typedef struct GDEFSTOR_NestedSort {
  size_t size;               ///< `sizeof(GDEFSTOR_NestedSort)`.
  GDEFSTOR_QueryOperand key; ///< FIELD, ENTITY, TYPE or META.
  int descending;            ///< Largest first.
} GDEFSTOR_NestedSort;

/** One node. A member its kind does not use is zero or NULL. */
typedef struct GDEFSTOR_NestedNode {
  size_t size;   ///< `sizeof(GDEFSTOR_NestedNode)`.
  int kind;      ///< A ::GDEFSTOR_NestedKind.
  size_t parent; ///< A smaller index; 0 for node 0.
  const char * field; ///< ITEMS, FOLLOW, MATCH, REVERSE: a field path.
  size_t field_len;   ///< Its length.
  const char * link_type; ///< LINK: the row type, or NULL for no rows.
  size_t link_type_len;   ///< Its length.
  const char * near_field; ///< LINK: the field matched with the parent's id.
  size_t near_field_len;   ///< Its length.
  const char * far_field;  ///< LINK: the field naming the record reached.
  size_t far_field_len;    ///< Its length.
  const GDEFSTOR_QueryNode * link_where; ///< LINK: over the row type, or NULL.
  const GDEFSTOR_NestedTarget * targets; ///< Record nodes: the types.
  size_t target_count;                   ///< How many.
  const GDEFSTOR_QueryNode * require; ///< A path predicate, or NULL.
  int required; ///< Single: missing makes the parent item absent.
  int listed;   ///< List: it has rows. Ignored on node 0.
  const GDEFSTOR_QueryNode * trim;  ///< Listed list: a path predicate.
  const GDEFSTOR_NestedSort * sorts; ///< Node 0 and listed lists.
  size_t sort_count;                 ///< How many.
  uint64_t cap; ///< Listed list: items kept per parent, 0 for all.
} GDEFSTOR_NestedNode;

/** One column ("Columns"). */
typedef struct GDEFSTOR_NestedColumn {
  size_t size; ///< `sizeof(GDEFSTOR_NestedColumn)`.
  /** The value read. A test column has `kind` 0 and names its node here. */
  GDEFSTOR_QueryOperand operand;
  /** A test column: one predicate per target of the node's record. */
  const GDEFSTOR_QueryNode * const * tests;
  size_t test_count; ///< How many; 0 for an operand column.
} GDEFSTOR_NestedColumn;

/** A nested query. */
typedef struct GDEFSTOR_NestedQuery {
  size_t size;                        ///< `sizeof(GDEFSTOR_NestedQuery)`.
  const GDEFSTOR_NestedNode * nodes;  ///< The tree; node 0 is the base.
  size_t node_count;                  ///< At least 1.
  const GDEFSTOR_NestedColumn * columns; ///< The columns, or NULL.
  size_t column_count;                   ///< How many.
  const GDEFSTOR_QueryLanguage * languages; ///< The fallback order.
  size_t language_count;                    ///< How many.
  uint64_t offset;     ///< Base matches skipped.
  uint64_t limit;      ///< Base rows returned, 0 for all.
  uint64_t row_budget; ///< Rows of any kind allowed, 0 for no budget.
  int skip_total;      ///< Do not count the matches.
} GDEFSTOR_NestedQuery;

/** The rows of a nested query. Opaque. */
typedef struct GDEFSTOR_NestedResult GDEFSTOR_NestedResult;

/** Where a row is. */
typedef struct GDEFSTOR_NestedRow {
  size_t size; ///< `sizeof(GDEFSTOR_NestedRow)`, set by the caller.
  size_t node; ///< Its list node; 0 for a base row.
  uint64_t position; ///< Its base row's place in the page, from 1.
  size_t pair_count; ///< The pairs used.
  size_t list_node[GDEFSTOR_NESTED_MAX_DEPTH]; ///< The list of each pair.
  uint64_t item[GDEFSTOR_NESTED_MAX_DEPTH];    ///< The item number, from 1.
  uint64_t list_total; ///< Items of its list before the cap; 0 on base rows.
} GDEFSTOR_NestedRow;

/** One value of a row. */
typedef struct GDEFSTOR_NestedValue {
  size_t size; ///< `sizeof(GDEFSTOR_NestedValue)`, set by the caller.
  GDEFSTOR_Value value;  ///< Type 0 when absent.
  const char * language; ///< Its language, or NULL.
  size_t language_len;   ///< Its length, 0 for none.
} GDEFSTOR_NestedValue;

/**
 * @brief Run a nested query over the last commit.
 *
 * @return ::GDEFSTOR_OK; ::GDEFSTOR_ERR_INVALID, ::GDEFSTOR_ERR_LIMIT,
 *   ::GDEFSTOR_ERR_BUDGET, ::GDEFSTOR_ERR_UNSUPPORTED (the backend does not
 *   serve it, or a blind node without the blind table), ::GDEFSTOR_ERR_OOM, or
 *   a backend's error. On any error @p out_result is left alone.
 */
GDEFSTOR_API GDEFSTOR_Result gdefstor_nested_query(GDEFSTOR_Store * store,
    const char * tenant, size_t tenant_len, const GDEFSTOR_NestedQuery * query,
    GDEFSTOR_NestedResult ** out_result);

/** @return How many rows the result holds, base rows and items. */
GDEFSTOR_API size_t gdefstor_nested_result_rows(const GDEFSTOR_NestedResult * r);

/**
 * @brief The base matches before the offset and the limit.
 *
 * @return Nonzero and @p out_total set; 0 for a query with `skip_total` (or a
 *   NULL argument).
 */
GDEFSTOR_API int gdefstor_nested_result_total(const GDEFSTOR_NestedResult * r,
    uint64_t * out_total);

/** @brief Where row @p row is. ::GDEFSTOR_ERR_INVALID for no such row or a
 * wrong `size`. */
GDEFSTOR_API GDEFSTOR_Result gdefstor_nested_result_row(
    const GDEFSTOR_NestedResult * r, size_t row, GDEFSTOR_NestedRow * out);

/** @brief Column @p column of row @p row. Valid until the result is freed.
 * ::GDEFSTOR_ERR_INVALID for no such cell or a wrong `size`. */
GDEFSTOR_API GDEFSTOR_Result gdefstor_nested_result_value(
    const GDEFSTOR_NestedResult * r, size_t row, size_t column,
    GDEFSTOR_NestedValue * out);

/** @brief Release a result. NULL is ignored. */
GDEFSTOR_API void gdefstor_nested_result_free(GDEFSTOR_NestedResult * r);

#ifdef __cplusplus
}
#endif

#endif /* GHOTI_IO_GDEFSTOR_NESTED_QUERY_H */
