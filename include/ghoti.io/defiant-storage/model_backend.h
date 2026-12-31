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
 * @file model_backend.h
 * @brief What a backend implements to serve the entity port (model.h).
 * @stability free
 *
 * For the authors of a backend. The port owns the meaning: it validates
 * declarations and trees, decides which items changed, assigns item ids and
 * order keys, checks the base revision, builds trees and differences, and
 * holds the reference query engine. A backend owns storage: it keeps the
 * truth rows exactly as handed to it and the current tables beside them, and
 * answers queries. The rows map one to one onto AD-14's tables, so a SQL
 * backend writes ordinary rows (`T`, `T_state`, `T_revision`, one table per
 * group, their current tables) and needs nothing an index cannot serve; none
 * of these calls needs a scan of more than one entity, except `rebuild`,
 * `dump`, `reference_values` and `draft_list`.
 *
 * Rules every backend keeps, which the conformance suite checks:
 *
 * - **Truth is append-only.** Entity rows, states, revisions and item versions
 *   are only inserted. The one update is an item version's `valid_to`, from
 *   open (0) to a revision number, once; a close of a version that is not open
 *   is ::GDEFSTOR_ERR_INTERNAL and changes nothing.
 * - **Current tables are derived.** They hold the open versions and the newest
 *   state, are written in the same transaction as the truth, and `rebuild`
 *   recreates them from the truth alone with the same result.
 * - **Isolation.** A call with a NULL `txn` sees the last commit, even while a
 *   transaction of the same tenant is open; a call with the open `txn` sees
 *   that transaction's own writes.
 * - **The blind table is apart** (a backend that serves it, below). A MAC is
 *   written only into it, only in the `apply` that writes the version it
 *   indexes, and is read back only through it; `rebuild` leaves it alone.
 * - **Records, counters and outbox rows are truth** (a backend that serves
 *   them, below). They are written only in a transaction, `rebuild` leaves
 *   them alone, and they are visited by `dump` (GDEFSTOR_MODEL_TRUTH).
 * - **A counter's advance outlives its transaction's abort.** A value
 *   `counter_next` returned for a ::GDEFSTOR_MODEL_COUNTER is never returned
 *   again for that tenant and name, even when the transaction aborts (`abort`,
 *   or a `commit` that fails): the backend keeps a floor apart from the
 *   committed value, which is what `counter_get` and `dump` read.
 * - **Languages are a column, never a table.** Every item version, close and
 *   blind row carries a language, and the backend keeps it beside the row:
 *   the empty text for a shared item itself (its place, its shared values and
 *   the source language's translatable ones), a tag for a language's
 *   translation of that item or for an item of that language's own list.
 *   (group, item, language, valid_from) names one version. A backend reads
 *   one language's rows (with the empty-language ones) without reading the
 *   others' where it is asked for them (`items`), and has no table, column or
 *   index per language.
 * - Strings in visited rows are borrowed for the call; the port copies them.
 *   Rows are visited in no particular order, except where a member says.
 */

#ifndef GHOTI_IO_GDEFSTOR_MODEL_BACKEND_H
#define GHOTI_IO_GDEFSTOR_MODEL_BACKEND_H

#include <ghoti.io/defiant-storage/macros.h>
#include <ghoti.io/defiant-storage/core.h>
#include <ghoti.io/defiant-storage/model.h>
#include <ghoti.io/defiant-storage/nested_query.h>
#include <ghoti.io/defiant-storage/query.h>
#include <ghoti.io/defiant-storage/value.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** A piece of text, borrowed for the call. */
typedef struct GDEFSTOR_ModelText {
  const char * text; ///< The bytes.
  size_t len;        ///< How many.
} GDEFSTOR_ModelText;

/** A language a type's records have been written in (model.h, "saved
 * language copies"). */
typedef struct GDEFSTOR_ModelCopyTag {
  const char * language; ///< The tag.
  size_t language_len;   ///< Its length.
  int translated;        ///< A record of the type has a translation in it.
  int source;            ///< It is the source language of a record.
} GDEFSTOR_ModelCopyTag;

/** A copy in a tenant's catalog. */
typedef struct GDEFSTOR_ModelCopy {
  const char * type;    ///< Its type.
  size_t type_len;      ///< Its length.
  uint64_t number;      ///< Its number, never given out again.
  const char * chain;   ///< Its effective chain, tags joined by `,`.
  size_t chain_len;     ///< Its length.
  /** The ids of the fields it holds (GDEFSTOR_FieldInfo::id), ascending, in
   * decimal, joined by `,`. */
  const char * fields;
  size_t fields_len;    ///< Its length.
  uint64_t cursor;      ///< The last entity row the build has read.
  int ready;            ///< Every saved record has its rows.
  int dropped;          ///< Not wanted: never read, its rows being purged.
} GDEFSTOR_ModelCopy;

/** One row of a copy: one shared item of a record. */
typedef struct GDEFSTOR_ModelCopyRow {
  uint64_t number;     ///< The copy.
  uint32_t group;      ///< The item's group.
  uint64_t item;       ///< The item.
  /** By column number of the group, as many as the group has columns: the
   * value shown for a copied field, absent (type 0) for every other. */
  const GDEFSTOR_Value * values;
  size_t value_count;  ///< How many.
} GDEFSTOR_ModelCopyRow;

/** Where `copy_load` hands a catalog, in no particular order. */
typedef struct GDEFSTOR_ModelCopyVisitor {
  void * ctx; ///< Passed to every member.
  /** A wanted chain, tags joined by `,`. */
  GDEFSTOR_Result (*wanted)(void * ctx, const char * chain, size_t chain_len);
  /** A language of a type. */
  GDEFSTOR_Result (*tag)(void * ctx, const char * type, size_t type_len,
      const GDEFSTOR_ModelCopyTag * tag);
  /** A copy, dropped ones included. */
  GDEFSTOR_Result (*copy)(void * ctx, const GDEFSTOR_ModelCopy * copy);
} GDEFSTOR_ModelCopyVisitor;

/** An entity row (`T`), with its derived newest state. */
typedef struct GDEFSTOR_ModelEntity {
  uint64_t row;             ///< Assigned by the backend: increasing, never reused.
  const char * type;        ///< Immutable.
  size_t type_len;          ///< Its length.
  const char * public_id;   ///< Immutable, unique in the tenant.
  size_t public_id_len;     ///< Its length.
  const char * creator;     ///< Immutable; may be empty.
  size_t creator_len;       ///< Its length.
  int64_t created_ms;       ///< Immutable.
  uint64_t revision;        ///< The highest revision, 0 for none.
  uint64_t last_item;       ///< The highest item id ever given out.
  int published;            ///< Derived: the newest state row's, else 0.
  int deleted;              ///< Derived: the newest state row's, else 0.
  /** The source language: empty until revision 1, which sets it
   * (GDEFSTOR_ModelApply::source_language); immutable afterwards. */
  const char * source_language;
  size_t source_language_len; ///< Its length.
} GDEFSTOR_ModelEntity;

/** A state row (`T_state`). */
typedef struct GDEFSTOR_ModelState {
  /** Its place in the entity's state history, 1, 2, 3 ...: assigned by the
   * backend on append (one more than the entity's last), ignored on the way in. */
  uint64_t seq;
  int published;          ///< From here on.
  int deleted;            ///< From here on.
  const char * actor;     ///< Who; may be empty.
  size_t actor_len;       ///< Its length.
  int64_t when_ms;        ///< When.
} GDEFSTOR_ModelState;

/** A revision row (`T_revision`). */
typedef struct GDEFSTOR_ModelRevision {
  uint64_t revision;      ///< Its number.
  /** The tenant's commit sequence: the same for every revision one transaction
   * writes, larger for each later transaction. Assigned by the backend in
   * `apply`; ignored on the way in. */
  uint64_t commit_seq;
  const char * who;       ///< Who; may be empty.
  size_t who_len;         ///< Its length.
  int64_t when_ms;        ///< When.
  const char * why;       ///< Why; may be empty.
  size_t why_len;         ///< Its length.
  /** Added with languages: the languages whose items this revision wrote
   * (inserted or closed), sorted by bytes and joined by `,`; from the port,
   * stored as given. */
  const char * languages;
  size_t languages_len;   ///< Its length.
  /** Its schema stamp (model.h), from the port, stored as given and visited
   * as stored. An empty or malformed one is corrupt: the port refuses it. */
  const char * schema;
  size_t schema_len;      ///< Its length.
} GDEFSTOR_ModelRevision;

/** One version of one item: a row of a group table. */
typedef struct GDEFSTOR_ModelItem {
  uint32_t group;         ///< The group (table); the root group is 0.
  uint64_t item;          ///< Stable for the life of the item. The root item is 1.
  uint64_t parent;        ///< The parent item; 0 for the root item.
  double order;           ///< Order among the parent's items of this group.
  uint64_t valid_from;    ///< The revision this version first holds in.
  uint64_t valid_to;      ///< The revision that superseded it, or 0 (open).
  /** One per column of the group, by column number; a row written before a
   * column existed has fewer, and the missing ones are no value. */
  const GDEFSTOR_Value * values;
  size_t value_count;     ///< How many.
  const char * language;  ///< The language of the tree it is in (model.h).
  size_t language_len;    ///< Its length.
  /** The source revision a translation row was made from; 0 for any other. */
  uint64_t source_revision;
} GDEFSTOR_ModelItem;

/** Close one open item version. */
typedef struct GDEFSTOR_ModelClose {
  uint32_t group;         ///< Its group.
  uint64_t item;          ///< Its item.
  uint64_t valid_from;    ///< The version's valid_from; it must be open.
  const char * language;  ///< The version's language, as it was written.
  size_t language_len;    ///< Its length.
} GDEFSTOR_ModelClose;

/**
 * A blind-index row: the MAC of one personal value version (AD-14). The
 * blind table holds these, one per value version that was written with a
 * MAC, and nothing else does: never a group, revision or current row. They
 * are truth while their subject exists (a rebuild leaves them alone) and are
 * deleted per subject at erasure.
 */
typedef struct GDEFSTOR_ModelBlind {
  uint64_t item;          ///< The item version it indexes: the item ...
  uint64_t valid_from;    ///< ... and that version's valid_from.
  uint32_t field;         ///< The personal field: its GDEFSTOR_FieldInfo::id.
  const uint8_t * subject;///< The value's subject (its subject column).
  size_t subject_len;     ///< Its length.
  const uint8_t * mac;    ///< ::GDEFSTOR_BLIND_MAC_BYTES bytes.
  uint32_t key_id;        ///< GDEFSTOR_BlindMac::key_id.
  uint32_t version;       ///< GDEFSTOR_BlindMac::version.
  const char * language;  ///< The language of the version it indexes.
  size_t language_len;    ///< Its length.
} GDEFSTOR_ModelBlind;

/** One revision write, computed by the port. Applied all or nothing. */
typedef struct GDEFSTOR_ModelApply {
  uint64_t row;                       ///< The entity.
  const GDEFSTOR_ModelRevision * revision; ///< The new revision row.
  uint64_t last_item;                 ///< The entity's new highest item id.
  const GDEFSTOR_ModelClose * closes; ///< Set valid_to = the revision on each.
  size_t close_count;                 ///< How many.
  const GDEFSTOR_ModelItem * inserts; ///< New versions; valid_from is the revision, valid_to 0.
  size_t insert_count;                ///< How many.
  /** Added with the blind index: rows for the blind table, each for a
   * version among @ref inserts (its valid_from is the revision). Only a
   * backend that serves the blind index is handed any. */
  const GDEFSTOR_ModelBlind * blinds;
  size_t blind_count;                 ///< How many.
  /** Set only for revision 1: the entity's source language, which the backend
   * records on the entity row. Otherwise NULL with length 0. */
  const char * source_language;
  size_t source_language_len;         ///< Its length.
} GDEFSTOR_ModelApply;

/** A record row: non-revisioned bytes under a namespace and a key (model.h). */
typedef struct GDEFSTOR_ModelRecord {
  const char * ns;        ///< The namespace.
  size_t ns_len;          ///< Its length.
  const char * key;       ///< The key.
  size_t key_len;         ///< Its length.
  const uint8_t * bytes;  ///< The value; may be NULL when @ref len is 0.
  size_t len;             ///< Its length.
  const char * schema;    ///< Its schema stamp, as GDEFSTOR_ModelRevision::schema.
  size_t schema_len;      ///< Its length.
} GDEFSTOR_ModelRecord;

/** GDEFSTOR_ModelBackend::counter_next: a caller's counter (model.h), whose
 * advance outlives an abort. */
#define GDEFSTOR_MODEL_COUNTER 1
/** GDEFSTOR_ModelBackend::counter_next: an outbox stream's last sequence,
 * named by the stream, whose advance is undone with its transaction. */
#define GDEFSTOR_MODEL_STREAM 2

/** An outbox row (AD-33). */
typedef struct GDEFSTOR_ModelOutbox {
  const char * stream;      ///< Its stream.
  size_t stream_len;        ///< Its length.
  uint64_t seq;             ///< Its sequence in the stream, from the port.
  const char * public_id;   ///< Its public id, unique in the tenant.
  size_t public_id_len;     ///< Its length.
  const char * format;      ///< Its payload's format name.
  size_t format_len;        ///< Its length.
  const uint8_t * payload;  ///< Opaque; may be NULL when @ref payload_len is 0.
  size_t payload_len;       ///< Its length.
  int64_t lease_until_ms;   ///< 0 until claimed; then where the lease ends.
  uint32_t failures;        ///< Failed deliveries counted.
  int parked;               ///< Non-zero once parked: never claimed, never deleted.
} GDEFSTOR_ModelOutbox;

/** A draft row. */
typedef struct GDEFSTOR_ModelDraft {
  const char * public_id; ///< The entity, or the id it reserves.
  size_t public_id_len;   ///< Its length.
  const char * type;      ///< The type.
  size_t type_len;        ///< Its length.
  uint64_t base_revision; ///< Its base.
  const uint8_t * json;   ///< The tree.
  size_t json_len;        ///< Its length.
  const char * schema;    ///< Its schema stamp, as GDEFSTOR_ModelRevision::schema.
  size_t schema_len;      ///< Its length.
} GDEFSTOR_ModelDraft;

/** A current value of a reference field, from `reference_values`. Strings are
 * borrowed for the call. */
typedef struct GDEFSTOR_ModelReference {
  const char * public_id;   ///< The entity holding it.
  size_t public_id_len;     ///< Its length.
  int deleted;              ///< That entity's newest state is deleted.
  const char * value;       ///< The id the field holds.
  size_t value_len;         ///< Its length.
} GDEFSTOR_ModelReference;

/** Where `reference_values` hands its values, in no particular order. */
typedef GDEFSTOR_Result (*GDEFSTOR_ModelReferenceFn)(void * ctx,
    const GDEFSTOR_ModelReference * r);

/**
 * Where a backend hands rows to the port. Each read names the members it
 * calls; a member that read does not use may be NULL. A member's error stops
 * the read, which returns it.
 */
typedef struct GDEFSTOR_ModelVisitor {
  void * ctx; ///< Passed to every member.
  GDEFSTOR_Result (*entity)(void * ctx, const GDEFSTOR_ModelEntity * e);
  GDEFSTOR_Result (*state)(void * ctx, uint64_t row, const GDEFSTOR_ModelState * s);
  GDEFSTOR_Result (*revision)(void * ctx, uint64_t row,
      const GDEFSTOR_ModelRevision * r);
  GDEFSTOR_Result (*item)(void * ctx, uint64_t row, const GDEFSTOR_ModelItem * i);
  GDEFSTOR_Result (*draft)(void * ctx, const GDEFSTOR_ModelDraft * d);
  GDEFSTOR_Result (*type)(void * ctx, const char * name, size_t name_len,
      const uint8_t * text, size_t text_len);
  /** Added with the blind index: a blind row of entity @p row. A backend
   * calls it only when it is set, and then from `items` (every blind row of
   * the entity, which the port matches to the versions it reads), `dump`
   * (GDEFSTOR_MODEL_TRUTH: every blind row) and the scan the reference engine
   * is given (every blind row of each entity it visits, after the entity). */
  GDEFSTOR_Result (*blind)(void * ctx, uint64_t row,
      const GDEFSTOR_ModelBlind * b);
  /** Added with records: a record, from `record_get`, `record_list` and
   * `dump` (GDEFSTOR_MODEL_TRUTH, every record). Called only when set. */
  GDEFSTOR_Result (*record)(void * ctx, const GDEFSTOR_ModelRecord * r);
  /** Added with counters: a counter of @p kind and its committed value, from
   * `dump` (GDEFSTOR_MODEL_TRUTH, every counter of both kinds; the port
   * leaves out a value of 0). Called only when set. */
  GDEFSTOR_Result (*counter)(void * ctx, int kind, const char * name,
      size_t name_len, uint64_t value);
  /** Added with the outbox: an outbox row, from `outbox_claim` and `dump`
   * (GDEFSTOR_MODEL_TRUTH, every row, parked or not). Called only when set. */
  GDEFSTOR_Result (*outbox)(void * ctx, const GDEFSTOR_ModelOutbox * o);
  /** Added with languages: a language entity @p row has a tree in, from
   * `languages`. */
  GDEFSTOR_Result (*language)(void * ctx, uint64_t row, const char * language,
      size_t language_len);
  /** A copy that is not dropped, from `dump` (GDEFSTOR_MODEL_COPIES). */
  GDEFSTOR_Result (*copy)(void * ctx, const GDEFSTOR_ModelCopy * copy);
  /** A row of such a copy, of entity @p row, after its `copy`, from `dump`
   * (GDEFSTOR_MODEL_COPIES). */
  GDEFSTOR_Result (*copy_row)(void * ctx, const GDEFSTOR_ModelCopy * copy,
      uint64_t row, const GDEFSTOR_ModelCopyRow * values);
} GDEFSTOR_ModelVisitor;

/** What a backend's `query` is handed: a query the port has checked. */
typedef struct GDEFSTOR_ModelPlan {
  const GDEFSTOR_Allocator * alloc; ///< Allocate GDEFSTOR_ModelHits with this.
  const GDEFSTOR_Type * type;       ///< The queried type's declaration.
  const GDEFSTOR_Query * query;     ///< Checked: shape, limits, types, paths.
  /** The declaration of every type an EXISTS names, in the order of a
   * depth-first walk of the tree, one per EXISTS node. */
  const GDEFSTOR_Type * const * exists_types;
  size_t exists_count;              ///< How many.
  uint64_t limit;                   ///< The page after clamping; UINT64_MAX for every match.
  int count_only;                   ///< Only the total is wanted.
} GDEFSTOR_ModelPlan;

/** What a backend's `query` writes back. Arrays from GDEFSTOR_ModelPlan::alloc. */
typedef struct GDEFSTOR_ModelHits {
  uint64_t total;          ///< Matches before the offset and the limit.
  size_t count;            ///< Entities in the page, in order.
  uint64_t * rows;         ///< Their rows.
  char ** public_ids;      ///< Their public ids, each allocated.
  size_t * public_id_lens; ///< Their lengths.
} GDEFSTOR_ModelHits;

/** What a backend's `nested_query` is handed: a query the port has checked
 * (nested_query.h). */
typedef struct GDEFSTOR_ModelNestedPlan {
  const GDEFSTOR_Allocator * alloc; ///< Allocate the hits with this.
  const GDEFSTOR_NestedQuery * query; ///< Checked: shape, limits, types, paths.
  /** The declaration of every type the query reads (targets, link types and
   * EXISTS types), each once. */
  const GDEFSTOR_Type * const * types;
  size_t type_count; ///< How many.
} GDEFSTOR_ModelNestedPlan;

/** One column value of a row a `nested_query` writes. */
typedef struct GDEFSTOR_ModelNestedValue {
  GDEFSTOR_Value value; ///< Type 0 when absent. Bytes and subject allocated.
  char * language;      ///< Allocated, or NULL with length 0.
  size_t language_len;  ///< Its length.
} GDEFSTOR_ModelNestedValue;

/** One row, as GDEFSTOR_NestedRow describes it. */
typedef struct GDEFSTOR_ModelNestedRow {
  size_t node;         ///< The list node; 0 for a base row.
  uint64_t position;   ///< The base position within the page, from 1.
  size_t pair_count;   ///< The pairs used.
  size_t list_node[GDEFSTOR_NESTED_MAX_DEPTH]; ///< Unused ones are 0.
  uint64_t item[GDEFSTOR_NESTED_MAX_DEPTH];    ///< Unused ones are 0.
  uint64_t list_total; ///< 0 on base rows.
  /** One per column of the query (GDEFSTOR_ModelNestedHits::column_count). */
  GDEFSTOR_ModelNestedValue * values;
} GDEFSTOR_ModelNestedRow;

/** What a backend's `nested_query` writes back, everything from
 * GDEFSTOR_ModelNestedPlan::alloc. */
typedef struct GDEFSTOR_ModelNestedHits {
  uint64_t total;       ///< Base matches; 0 when the query skips the total.
  size_t column_count;  ///< The query's.
  size_t count;         ///< Rows, in order.
  GDEFSTOR_ModelNestedRow * rows; ///< The rows.
} GDEFSTOR_ModelNestedHits;

/** gdefstor_model_scan(): visit every current entity of @p type (entity, then its
 * current items of every language, and, when the visitor's `blind` is set,
 * its blind rows, and, when the visitor's `revision` is set, its newest
 * revision row, none for an entity with no revision), for the reference
 * engine, which composes them as the query's fallback order says. */
typedef GDEFSTOR_Result (*GDEFSTOR_ModelScanFn)(void * ctx, const char * type,
    size_t type_len, const GDEFSTOR_ModelVisitor * visitor);

/** One blind row a backend's `blind_history` found, with what the port reports
 * of it. Strings are borrowed for the call. */
typedef struct GDEFSTOR_ModelBlindHit {
  uint64_t row;             ///< The entity.
  const char * public_id;   ///< Its public id.
  size_t public_id_len;     ///< Its length.
  uint64_t item;            ///< The version's item ...
  uint64_t valid_from;      ///< ... and valid_from.
  uint64_t valid_to;        ///< That version's valid_to, or 0 while it is open.
  const uint8_t * subject;  ///< The row's subject.
  size_t subject_len;       ///< Its length.
  uint32_t key_id;          ///< As stored.
  uint32_t version;         ///< As stored.
  const char * language;    ///< The version's language.
  size_t language_len;      ///< Its length.
  const char * source_language; ///< The entity's source language.
  size_t source_language_len;   ///< Its length.
} GDEFSTOR_ModelBlindHit;

/** Where `blind_history` hands its rows, in no particular order. */
typedef GDEFSTOR_Result (*GDEFSTOR_ModelBlindFn)(void * ctx,
    const GDEFSTOR_ModelBlindHit * hit);

/** One personal value version a backend's `subject_lookup` found. Strings are
 * borrowed for the call. */
typedef struct GDEFSTOR_ModelSubjectHit {
  const char * type;        ///< The entity's type.
  size_t type_len;          ///< Its length.
  uint64_t row;             ///< The entity.
  const char * public_id;   ///< Its public id.
  size_t public_id_len;     ///< Its length.
  uint32_t group;           ///< The version's group ...
  uint32_t column;          ///< ... and the personal column naming the subject.
  uint64_t item;            ///< The item.
  uint64_t valid_from;      ///< The version's valid_from.
  uint64_t valid_to;        ///< Its valid_to, or 0 while it is open.
  const char * language;    ///< The version's language.
  size_t language_len;      ///< Its length.
  const char * source_language; ///< The entity's source language.
  size_t source_language_len;   ///< Its length.
} GDEFSTOR_ModelSubjectHit;

/** Where `subject_lookup` hands its rows, in no particular order. */
typedef GDEFSTOR_Result (*GDEFSTOR_ModelSubjectFn)(void * ctx,
    const GDEFSTOR_ModelSubjectHit * hit);

/**
 * The entity backend. A backend zeroes it, sets @ref size to
 * `sizeof(GDEFSTOR_ModelBackend)` and fills every member; all are required,
 * except those below @ref dump, which say they are optional.
 */
typedef struct GDEFSTOR_ModelBackend {
  size_t size; ///< `sizeof(GDEFSTOR_ModelBackend)`.
  void * ctx;  ///< Passed to every function.
  void (*destroy)(void * ctx);
  /** Open a transaction for one tenant. At most one per tenant at a time. */
  GDEFSTOR_Result (*begin)(void * ctx, const char * tenant, size_t tenant_len,
      void ** out_txn);
  GDEFSTOR_Result (*commit)(void * ctx, void * txn); ///< Publish it. Consumed either way.
  GDEFSTOR_Result (*abort)(void * ctx, void * txn);  ///< Drop it. Consumed.
  /** A type's declaration text, as stored; ::GDEFSTOR_ERR_INVALID when none.
   * The bytes come from the store's allocator. */
  GDEFSTOR_Result (*type_load)(void * ctx, void * txn, const char * tenant,
      size_t tenant_len, const char * type, size_t type_len, uint8_t ** out_text,
      size_t * out_len);
  /** Store a declaration: @p decl parsed, @p text as the port writes it. A SQL
   * backend runs its additive schema step for it here. */
  GDEFSTOR_Result (*type_store)(void * ctx, void * txn,
      const GDEFSTOR_Type * decl, const uint8_t * text, size_t text_len);
  /** Visit (`entity`) the row with this public id; ::GDEFSTOR_ERR_INVALID when none. */
  GDEFSTOR_Result (*entity_find)(void * ctx, void * txn, const char * tenant,
      size_t tenant_len, const char * public_id, size_t public_id_len,
      const GDEFSTOR_ModelVisitor * visitor);
  /** Insert an entity row (its row, revision and state members are ignored). */
  GDEFSTOR_Result (*entity_insert)(void * ctx, void * txn,
      const GDEFSTOR_ModelEntity * e, uint64_t * out_row);
  /** Append a state row; the entity's newest state follows it. */
  GDEFSTOR_Result (*state_append)(void * ctx, void * txn, uint64_t row,
      const GDEFSTOR_ModelState * s);
  /** Write one revision: its row, the closes, the inserts, the entity's
   * revision and last item, and the current tables. All or nothing. */
  GDEFSTOR_Result (*apply)(void * ctx, void * txn, const GDEFSTOR_ModelApply * a);
  /** Visit (`revision`, `state`) every revision and state row of an entity. */
  GDEFSTOR_Result (*history)(void * ctx, void * txn, const char * tenant,
      size_t tenant_len, uint64_t row, const GDEFSTOR_ModelVisitor * visitor);
  /** Visit (`item`) an entity's rows of @p language and its rows of the empty
   * language (every row when @p language_len is 0): with @p as_of 0, its current tables; otherwise
   * every version with valid_from <= as_of and valid_to either 0 or > as_of,
   * from the truth. When the visitor's `blind` is set (only on a backend that
   * serves the blind index), also every blind row of those rows. */
  GDEFSTOR_Result (*items)(void * ctx, void * txn, const char * tenant,
      size_t tenant_len, uint64_t row, uint64_t as_of, const char * language,
      size_t language_len, const GDEFSTOR_ModelVisitor * visitor);
  /** Insert or replace the draft of a public id. */
  GDEFSTOR_Result (*draft_put)(void * ctx, void * txn,
      const GDEFSTOR_ModelDraft * d);
  /** Visit (`draft`) the draft of a public id; ::GDEFSTOR_ERR_INVALID when none. */
  GDEFSTOR_Result (*draft_get)(void * ctx, void * txn, const char * tenant,
      size_t tenant_len, const char * public_id, size_t public_id_len,
      const GDEFSTOR_ModelVisitor * visitor);
  /** Delete a draft; ::GDEFSTOR_ERR_INVALID when none. */
  GDEFSTOR_Result (*draft_delete)(void * ctx, void * txn,
      const char * public_id, size_t public_id_len);
  /* The three below let the port check a write against what is stored, inside
   * the transaction that writes it: with the open @p txn each sees that
   * transaction's own writes, and on an engine that detects conflicts what
   * they read takes part in the detection. */
  /** Visit (`type`) every declared type of the tenant, with its declaration
   * text. */
  GDEFSTOR_Result (*type_list)(void * ctx, void * txn, const char * tenant,
      size_t tenant_len, const GDEFSTOR_ModelVisitor * visitor);
  /** Visit (@p fn) every current value of the reference field @p field (an
   * index for gdefstor_type_field()) of @p type, retired or not: of every
   * entity of the type, deleted or not, in every language and group item. A
   * field with no value hands nothing, and so does a type never declared.
   * ::GDEFSTOR_ERR_INVALID for a field that is not a reference, or is
   * personal. */
  GDEFSTOR_Result (*reference_values)(void * ctx, void * txn,
      const char * tenant, size_t tenant_len, const GDEFSTOR_Type * type,
      size_t field, GDEFSTOR_ModelReferenceFn fn, void * fn_ctx);
  /** Visit (`draft`) every draft of the type named @p type. */
  GDEFSTOR_Result (*draft_list)(void * ctx, void * txn, const char * tenant,
      size_t tenant_len, const char * type, size_t type_len,
      const GDEFSTOR_ModelVisitor * visitor);
  /** Answer a checked query over the last commit, exactly as
   * gdefstor_model_scan() would. */
  GDEFSTOR_Result (*query)(void * ctx, const char * tenant, size_t tenant_len,
      const GDEFSTOR_ModelPlan * plan, GDEFSTOR_ModelHits * out);
  /** Drop every current table and derived lookup of the tenant and rebuild
   * them from the truth. */
  GDEFSTOR_Result (*rebuild)(void * ctx, void * txn);
  /** Visit, as of the last commit: GDEFSTOR_MODEL_TRUTH, every `type`,
   * `entity`, `state`, `revision`, `item` version and `draft`;
   * GDEFSTOR_MODEL_CURRENT, every `entity` and current `item`;
   * GDEFSTOR_MODEL_COPIES, every `copy` and `copy_row` (only a backend that
   * keeps copies is asked). */
  GDEFSTOR_Result (*dump)(void * ctx, const char * tenant, size_t tenant_len,
      int which, const GDEFSTOR_ModelVisitor * visitor);
  /* ---- optional --------------------------------------------------------
   * Every member below may be NULL; a family that must come whole (the blind
   * index, records and the rest, restoring) is all set or all NULL, and the
   * store refuses a half-set one at open. The struct has one size,
   * `sizeof(GDEFSTOR_ModelBackend)` (AD-34: no size steps before the suite's
   * first release). */
  /** The context @ref index_state is called with. A member of its own, not
   * @ref ctx, so that a wrapper that copies this struct and replaces @ref ctx
   * to intercept the other members still reaches the backend that owns the
   * index. */
  void * index_ctx;
  /**
   * The state of the index of field @p field (an index for
   * gdefstor_type_field()) of @p type, as of the last commit: a
   * ::GDEFSTOR_IndexState other than NONE (the port answers NONE itself for a
   * field that is not indexed). May be NULL: every indexed field then reads
   * ::GDEFSTOR_INDEX_READY. A backend that builds an index after the
   * declaring write commits (AD-15) answers ::GDEFSTOR_INDEX_INDEXING until
   * the build is done.
   */
  GDEFSTOR_Result (*index_state)(void * index_ctx, const char * tenant,
      size_t tenant_len, const GDEFSTOR_Type * type, size_t field,
      int * out_state);
  /* ---- the blind index (AD-14): optional, all three or none ---------------
   * A backend that sets them keeps the blind table: it writes
   * GDEFSTOR_ModelApply::blinds in `apply`, visits blind rows through
   * GDEFSTOR_ModelVisitor::blind, answers ::GDEFSTOR_QUERY_BLIND in `query`
   * and leaves the table alone in `rebuild`. One that does not is never
   * handed a MAC: the port refuses those calls ::GDEFSTOR_ERR_UNSUPPORTED. */
  /** The context the three below are called with, kept apart from @ref ctx
   * for the reason @ref index_ctx is. */
  void * blind_ctx;
  /** Visit (@p fn) every blind row of field @p field (an index for
   * gdefstor_type_field()) of @p type whose MAC is @p mac
   * (::GDEFSTOR_BLIND_MAC_BYTES bytes), as of the last commit. Served by an
   * index on the MAC, never by reading ciphertext or subjects. */
  GDEFSTOR_Result (*blind_history)(void * blind_ctx, const char * tenant,
      size_t tenant_len, const GDEFSTOR_Type * type, size_t field,
      const uint8_t * mac, GDEFSTOR_ModelBlindFn fn, void * fn_ctx);
  /** Visit (@p fn) every item version, of every type and every personal
   * column, retired or not, whose subject column is @p subject, as of the
   * last commit. Served by the subject columns' indexes, never by the blind
   * table. */
  GDEFSTOR_Result (*subject_lookup)(void * blind_ctx, const char * tenant,
      size_t tenant_len, const uint8_t * subject, size_t subject_len,
      GDEFSTOR_ModelSubjectFn fn, void * fn_ctx);
  /** Delete every blind row of @p subject, of every type, in @p txn.
   * Deleting none is success. */
  GDEFSTOR_Result (*blind_delete)(void * blind_ctx, void * txn,
      const uint8_t * subject, size_t subject_len);
  /* ---- records, counters and the outbox (model.h; AD-31, AD-33): optional,
   * all of them or none -----------------------------------------------------
   * A backend that sets them keeps three more kinds of truth beside the
   * entities, written in the same transactions. One that does not is never
   * asked: the port answers those calls ::GDEFSTOR_ERR_UNSUPPORTED. The port
   * validates every name and value before it calls; a backend only stores. */
  /** The context the members below are called with, kept apart from
   * @ref ctx for the reason @ref index_ctx is. */
  void * sys_ctx;
  /** Insert record (@p r->ns, @p r->key), or replace its value, in @p txn. */
  GDEFSTOR_Result (*record_put)(void * sys_ctx, void * txn,
      const GDEFSTOR_ModelRecord * r);
  /** Delete record (@p ns, @p key) in @p txn: `*out_deleted` 1 when there was
   * one, 0 when not (which is success). */
  GDEFSTOR_Result (*record_delete)(void * sys_ctx, void * txn, const char * ns,
      size_t ns_len, const char * key, size_t key_len, int * out_deleted);
  /** Visit (`record`) record (@p ns, @p key) as @p txn sees it (NULL: the
   * last commit); visit nothing when there is none. */
  GDEFSTOR_Result (*record_get)(void * sys_ctx, void * txn,
      const char * tenant, size_t tenant_len, const char * ns, size_t ns_len,
      const char * key, size_t key_len, const GDEFSTOR_ModelVisitor * visitor);
  /** Visit (`record`), as of the last commit and in ascending byte order of
   * key, the records of @p ns whose key begins with @p prefix (every key when
   * @p prefix_len is 0), skipping the first @p offset and visiting at most
   * @p limit. */
  GDEFSTOR_Result (*record_list)(void * sys_ctx, const char * tenant,
      size_t tenant_len, const char * ns, size_t ns_len, const char * prefix,
      size_t prefix_len, uint64_t offset, size_t limit,
      const GDEFSTOR_ModelVisitor * visitor);
  /** Advance counter (@p kind, @p name) in @p txn and return its new value:
   * one more than the larger of its value and its floor (both 0 for a counter
   * never advanced), which becomes its value. ::GDEFSTOR_ERR_LIMIT when that
   * would pass INT64_MAX. For ::GDEFSTOR_MODEL_COUNTER the value is also kept
   * as the floor whatever becomes of @p txn (the rules above); for
   * ::GDEFSTOR_MODEL_STREAM it is undone with the rest of an aborted
   * transaction. */
  GDEFSTOR_Result (*counter_next)(void * sys_ctx, void * txn, int kind,
      const char * name, size_t name_len, uint64_t * out_value);
  /** A counter's committed value as of the last commit, 0 when none. */
  GDEFSTOR_Result (*counter_get)(void * sys_ctx, const char * tenant,
      size_t tenant_len, int kind, const char * name, size_t name_len,
      uint64_t * out_value);
  /** Insert an outbox row in @p txn, as the port made it (sequence, no
   * lease, no failure, not parked). ::GDEFSTOR_ERR_INVALID when its public id
   * is a row's already. */
  GDEFSTOR_Result (*outbox_insert)(void * sys_ctx, void * txn,
      const GDEFSTOR_ModelOutbox * o);
  /** In @p txn: when a row of @p stream that is not parked has
   * `lease_until_ms > now_ms`, do nothing; otherwise take the stream's rows
   * that are not parked in ascending sequence, at most @p max of them, set
   * each one's `lease_until_ms` to @p until_ms, and visit (`outbox`) each, as
   * it is now, in that order. */
  GDEFSTOR_Result (*outbox_claim)(void * sys_ctx, void * txn,
      const char * stream, size_t stream_len, int64_t now_ms, int64_t until_ms,
      size_t max, const GDEFSTOR_ModelVisitor * visitor);
  /** Delete the row with this public id in @p txn, unless it is parked:
   * `*out_deleted` 1 when it was deleted, 0 when there is none or it is
   * parked (both success). */
  GDEFSTOR_Result (*outbox_delete)(void * sys_ctx, void * txn,
      const char * public_id, size_t public_id_len, int * out_deleted);
  /** In @p txn, for the row with this public id: when it is parked, change
   * nothing; otherwise count one more failure and, when the count reaches
   * @p park_at, park it (its lease cleared to 0), else end its lease at
   * @p now_ms. `*out_found` 0 when there is no such row; `*out_parked` its
   * parked flag afterwards. */
  GDEFSTOR_Result (*outbox_fail)(void * sys_ctx, void * txn,
      const char * public_id, size_t public_id_len, int64_t now_ms,
      uint32_t park_at, int * out_found, int * out_parked);
  /** How many rows of @p stream (every stream when @p stream_len is 0) are
   * parked, as of the last commit. */
  GDEFSTOR_Result (*outbox_parked)(void * sys_ctx, const char * tenant,
      size_t tenant_len, const char * stream, size_t stream_len,
      uint64_t * out_count);
  /* ---- languages (model.h): optional ------------------------------------- */
  /** The context @ref languages is called with, kept apart from @ref ctx for
   * the reason @ref index_ctx is. */
  void * lang_ctx;
  /** Visit (`language`) each language entity @p row has a tree in, once, as
   * its root row is written (the empty text for the source language):
   * with @p as_of 0 by its current root items, otherwise by the root-group
   * versions valid at @p as_of (a language's tree is the one with a root
   * item). May be NULL: the port then reads the root items through `items`,
   * which reads every language's whole tree. */
  GDEFSTOR_Result (*languages)(void * lang_ctx, void * txn, const char * tenant,
      size_t tenant_len, uint64_t row, uint64_t as_of,
      const GDEFSTOR_ModelVisitor * visitor);
  /* ---- restoring a snapshot (snapshot.h; AD-23): optional, all three or
   * none -------------------------------------------------------------------
   * An import writes the truth a snapshot holds back as it was: the
   * revisions with their commit sequences, the counters at their values and
   * the outbox rows with their leases, failures and parked flags. A write
   * through the members above cannot say any of those, so a backend that
   * sets these can be imported into; one that does not refuses an import
   * that holds entity truth with ::GDEFSTOR_ERR_UNSUPPORTED. The port calls
   * them only in an import's own transaction, into a tenant that holds no
   * truth, with values it has validated. */
  /** The context the three below are called with, kept apart from @ref ctx
   * for the reason @ref index_ctx is. */
  void * restore_ctx;
  /** As `apply`, except that the revision row keeps
   * GDEFSTOR_ModelRevision::commit_seq as given instead of taking the
   * transaction's: the tenant's commit sequence is raised to at least it,
   * so the next transaction that writes a revision takes a larger one.
   * Every revision one import restores may carry a different sequence. */
  GDEFSTOR_Result (*restore_revision)(void * restore_ctx, void * txn,
      const GDEFSTOR_ModelApply * a);
  /** Set counter (@p kind, @p name) to @p value in @p txn, as a committed
   * value would be: `counter_get` and `dump` read it once @p txn commits,
   * and the next `counter_next` returns one more. Only a backend that keeps
   * records, counters and the outbox is called. */
  GDEFSTOR_Result (*restore_counter)(void * restore_ctx, void * txn, int kind,
      const char * name, size_t name_len, uint64_t value);
  /** As `outbox_insert`, except that the row keeps the
   * GDEFSTOR_ModelOutbox::lease_until_ms, `failures` and `parked` it is
   * given. Only a backend that keeps records, counters and the outbox is
   * called. */
  GDEFSTOR_Result (*restore_outbox)(void * restore_ctx, void * txn,
      const GDEFSTOR_ModelOutbox * o);
  /* ---- rebuilding the blind index: optional ------------------------------
   * The blind table is truth while its subject exists, but it is not in a
   * snapshot (AD-23), so a restored tenant has none, and only the caller,
   * which holds the keys, can compute its MACs again from the decryptable
   * values (AD-14, CAP-S1). gdefstor_blind_put() hands each one here, for a
   * value version the port has checked exists and is personal. */
  /** Write blind row @p b of entity @p row of @p type in @p txn, replacing
   * the row of the same entity, item, valid_from and field if there is one,
   * so that a rebuild run twice leaves one row per version. Called with
   * @ref blind_ctx, and only on a backend that serves the blind index. */
  GDEFSTOR_Result (*blind_put)(void * blind_ctx, void * txn,
      const GDEFSTOR_Type * type, uint64_t row, const GDEFSTOR_ModelBlind * b);
  /* ---- nested queries (nested_query.h) ----------------------------------- */
  /** The context @ref nested_query is called with, kept apart from @ref ctx
   * for the reason @ref index_ctx is. */
  void * nested_ctx;
  /** Answer a checked nested query over the last commit, exactly as
   * gdefstor_model_nested_scan() would, stopping with ::GDEFSTOR_ERR_BUDGET
   * at the first row past the budget. Required, as @ref query is. */
  GDEFSTOR_Result (*nested_query)(void * nested_ctx, const char * tenant,
      size_t tenant_len, const GDEFSTOR_ModelNestedPlan * plan,
      GDEFSTOR_ModelNestedHits * out);
  /* ---- saved language copies (model.h): optional, all nine or none --------
   * A backend that sets them keeps the catalog (the wanted chains; per type
   * its languages and its copies) and the copies' rows. It only stores: the
   * port decides which copies there are and what their rows hold. They are
   * derived data: `dump` visits them only for GDEFSTOR_MODEL_COPIES, and a
   * snapshot does not hold them. `rebuild` recomputes each type's languages
   * from the revision rows and each entity's source, and may delete every
   * copy row (the port drops every copy after it). A backend's queries may
   * read a copy that is ready and not dropped whose chain is exactly
   * gdefstor_model_copy_chain() of the query's order, for the fields it
   * holds, from the same snapshot as the rows the query reads; the answer
   * must be the one gdefstor_model_scan() gives. */
  /** The context the nine below are called with, kept apart from @ref ctx for
   * the reason @ref index_ctx is. */
  void * copy_ctx;
  /** Visit the catalog as @p txn sees it (NULL: the last commit): every
   * wanted chain, and the languages and copies of @p type (every type when
   * @p type_len is 0). */
  GDEFSTOR_Result (*copy_load)(void * copy_ctx, void * txn,
      const char * tenant, size_t tenant_len, const char * type,
      size_t type_len, const GDEFSTOR_ModelCopyVisitor * visitor);
  /** Replace the wanted chains, each tags joined by `,`, no two equal. */
  GDEFSTOR_Result (*copy_want)(void * copy_ctx, void * txn,
      const GDEFSTOR_ModelText * chains, size_t count);
  /** Add a language of @p type, or set the flags @p tag has on the one there
   * is. A flag is never cleared. */
  GDEFSTOR_Result (*copy_tag)(void * copy_ctx, void * txn, const char * type,
      size_t type_len, const GDEFSTOR_ModelCopyTag * tag);
  /** A number no committed copy of the tenant has had, at least 1. It is
   * never lowered, by `rebuild` neither. */
  GDEFSTOR_Result (*copy_number)(void * copy_ctx, void * txn,
      uint64_t * out_number);
  /** Insert the copy (@p copy->type, @p copy->number), or set its cursor,
   * ready and dropped. */
  GDEFSTOR_Result (*copy_put)(void * copy_ctx, void * txn,
      const GDEFSTOR_ModelCopy * copy);
  /** Remove a copy from the catalog, its rows purged. */
  GDEFSTOR_Result (*copy_remove)(void * copy_ctx, void * txn,
      const char * type, size_t type_len, uint64_t number);
  /** Visit (`entity`), in ascending row order, at most @p max entities of
   * @p type that have a revision and a row past @p after, deleted and
   * unpublished ones included. */
  GDEFSTOR_Result (*copy_records)(void * copy_ctx, void * txn,
      const char * type, size_t type_len, uint64_t after, size_t max,
      const GDEFSTOR_ModelVisitor * visitor);
  /** Replace entity @p row's rows of the copies @p numbers with @p rows. */
  GDEFSTOR_Result (*copy_write)(void * copy_ctx, void * txn,
      const GDEFSTOR_Type * type, uint64_t row, const uint64_t * numbers,
      size_t number_count, const GDEFSTOR_ModelCopyRow * rows,
      size_t row_count);
  /** Delete the rows of up to @p max entities of copy @p number:
   * `*out_purged` how many entities, `*out_more` whether rows are left. */
  GDEFSTOR_Result (*copy_purge)(void * copy_ctx, void * txn,
      const GDEFSTOR_Type * type, uint64_t number, size_t max,
      size_t * out_purged, int * out_more);
  /* ---- checks and batches: each optional, NULL meaning what it says ------ */
  /** Say whether a run of @p plan would be refused by the engine, running no
   * data statement: ::GDEFSTOR_OK, ::GDEFSTOR_ERR_LIMIT and whatever else a
   * run would answer before it reads rows. The types are read as @p txn sees
   * them. Called with @ref nested_ctx, after the port has checked the plan.
   * @p txn stays usable after ::GDEFSTOR_ERR_LIMIT. NULL: the port's checks
   * are all there is. */
  GDEFSTOR_Result (*nested_check)(void * nested_ctx, void * txn,
      const GDEFSTOR_ModelNestedPlan * plan);
  /** The committed values of @p count counters of @p kind, 0 for one never
   * advanced, all of one committed state, into @p out_values (zeroed by the
   * port). Called with @ref sys_ctx. NULL: the port asks `counter_get` for
   * each, which may answer from more than one state. */
  GDEFSTOR_Result (*counter_get_many)(void * sys_ctx, const char * tenant,
      size_t tenant_len, int kind, const char * const * names,
      const size_t * name_lens, size_t count, uint64_t * out_values);
} GDEFSTOR_ModelBackend;

/**
 * @brief The reference query engine: answer @p plan over the entities
 * @p scan visits.
 *
 * This is the meaning every backend's `query` must equal, and what a backend
 * with no engine of its own (the memory backend) calls from its `query`. For
 * a plan with EXISTS it scans each named type once.
 */
GDEFSTOR_API GDEFSTOR_Result gdefstor_model_scan(const GDEFSTOR_ModelPlan * plan,
    GDEFSTOR_ModelScanFn scan, void * scan_ctx, GDEFSTOR_ModelHits * out);

/**
 * @brief The reference engine of a nested query: answer @p plan over the
 * entities @p scan visits, which is called once for each type the plan names.
 *
 * This is the meaning every backend's `nested_query` must equal. All the
 * calls of @p scan for one query must see the same committed state.
 */
GDEFSTOR_API GDEFSTOR_Result gdefstor_model_nested_scan(
    const GDEFSTOR_ModelNestedPlan * plan, GDEFSTOR_ModelScanFn scan,
    void * scan_ctx, GDEFSTOR_ModelNestedHits * out);

/** @brief Release what a `nested_query` wrote, with
 * GDEFSTOR_ModelNestedPlan::alloc. */
GDEFSTOR_API void gdefstor_model_nested_hits_release(
    const GDEFSTOR_Allocator * alloc, GDEFSTOR_ModelNestedHits * hits);

/**
 * @brief The effective chain of @p order for a type whose languages are
 * @p tags: the copy a query with that order may read.
 *
 * The order's tags that any record of the type has a translation or its source
 * in, each once, without the trailing ones no record has a translation in.
 * Both orders show the same values. Empty: every record shows its source (the
 * shared rows), and no copy is needed.
 *
 * @param out Room for @p count entries; they borrow @p order's tags.
 * @return How many were written.
 */
GDEFSTOR_API size_t gdefstor_model_copy_chain(
    const GDEFSTOR_QueryLanguage * order, size_t count,
    const GDEFSTOR_ModelCopyTag * tags, size_t tag_count,
    GDEFSTOR_QueryLanguage * out);

/** @brief Release what a `query` wrote, with GDEFSTOR_ModelPlan::alloc. */
GDEFSTOR_API void gdefstor_model_hits_release(const GDEFSTOR_Allocator * alloc,
    GDEFSTOR_ModelHits * hits);

#ifdef __cplusplus
}
#endif

#endif /* GHOTI_IO_GDEFSTOR_MODEL_BACKEND_H */
