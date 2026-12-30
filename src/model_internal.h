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
 * @file
 *
 * Cross-file state for the entity port (model.h). Not installed.
 */

#ifndef GHOTI_IO_GDEFSTOR_SRC_MODEL_INTERNAL_H
#define GHOTI_IO_GDEFSTOR_SRC_MODEL_INTERNAL_H

#include <ghoti.io/defiant-storage/macros.h>
#include <ghoti.io/defiant-storage/model_backend.h>
#include <ghoti.io/defiant-storage/query.h>
#include "internal.h"
#include <ghoti.io/text/json.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* Renames for symbols that are not part of the installed API. */
#define gdefstor_model_id_ok GHOTIIO_DEFSTOR(gdefstor_model_id_ok)
#define gdefstor_model_name_ok GHOTIIO_DEFSTOR(gdefstor_model_name_ok)
#define gdefstor_model_lang_ok GHOTIIO_DEFSTOR(gdefstor_model_lang_ok)
#define gdefstor_model_type_name_ok GHOTIIO_DEFSTOR(gdefstor_model_type_name_ok)
#define gdefstor_model_utf8_ok GHOTIIO_DEFSTOR(gdefstor_model_utf8_ok)
#define gdefstor_model_value_check GHOTIIO_DEFSTOR(gdefstor_model_value_check)
#define gdefstor_model_value_equal GHOTIIO_DEFSTOR(gdefstor_model_value_equal)
#define gdefstor_model_value_compare \
  GHOTIIO_DEFSTOR(gdefstor_model_value_compare)
#define gdefstor_model_value_copy GHOTIIO_DEFSTOR(gdefstor_model_value_copy)
#define gdefstor_model_value_clear GHOTIIO_DEFSTOR(gdefstor_model_value_clear)
#define gdefstor_model_type_parse GHOTIIO_DEFSTOR(gdefstor_model_type_parse)
#define gdefstor_model_type_load GHOTIIO_DEFSTOR(gdefstor_model_type_load)
#define gdefstor_model_type_child GHOTIIO_DEFSTOR(gdefstor_model_type_child)
#define gdefstor_model_tree_push GHOTIIO_DEFSTOR(gdefstor_model_tree_push)
#define gdefstor_model_tree_put GHOTIIO_DEFSTOR(gdefstor_model_tree_put)
#define gdefstor_model_from_json GHOTIIO_DEFSTOR(gdefstor_model_from_json)
#define gdefstor_model_json_ok GHOTIIO_DEFSTOR(gdefstor_model_json_ok)
#define gdefstor_model_draft_pack GHOTIIO_DEFSTOR(gdefstor_model_draft_pack)
#define gdefstor_model_draft_unpack GHOTIIO_DEFSTOR(gdefstor_model_draft_unpack)
#define gdefstor_model_lang_cmp GHOTIIO_DEFSTOR(gdefstor_model_lang_cmp)
#define gdefstor_model_sort GHOTIIO_DEFSTOR(gdefstor_model_sort)
#define gdefstor_query_result_adopt GHOTIIO_DEFSTOR(gdefstor_query_result_adopt)
#define gdefstor_model_ready GHOTIIO_DEFSTOR(gdefstor_model_ready)
#define gdefstor_model_txn GHOTIIO_DEFSTOR(gdefstor_model_txn)
#define gdefstor_model_break GHOTIIO_DEFSTOR(gdefstor_model_break)
#define gdefstor_model_type_text GHOTIIO_DEFSTOR(gdefstor_model_type_text)
#define gdefstor_model_has_blind GHOTIIO_DEFSTOR(gdefstor_model_has_blind)
#define gdefstor_model_has_personal GHOTIIO_DEFSTOR(gdefstor_model_has_personal)
#define gdefstor_model_has_sys GHOTIIO_DEFSTOR(gdefstor_model_has_sys)
#define gdefstor_model_has_restore GHOTIIO_DEFSTOR(gdefstor_model_has_restore)
#define gdefstor_model_langs_ok GHOTIIO_DEFSTOR(gdefstor_model_langs_ok)
#define gdefstor_model_sys_name_ok GHOTIIO_DEFSTOR(gdefstor_model_sys_name_ok)
#define gdefstor_model_value_json GHOTIIO_DEFSTOR(gdefstor_model_value_json)
#define gdefstor_model_value_from_json \
  GHOTIIO_DEFSTOR(gdefstor_model_value_from_json)
#define gdefstor_write_narrowed GHOTIIO_DEFSTOR(gdefstor_write_narrowed)
#define gdefstor_model_draft_refs GHOTIIO_DEFSTOR(gdefstor_model_draft_refs)

#define gdefstor_model_copies_saved GHOTIIO_DEFSTOR(gdefstor_model_copies_saved)
#define gdefstor_model_copies_sync GHOTIIO_DEFSTOR(gdefstor_model_copies_sync)
#define gdefstor_model_copies_rebuilt \
  GHOTIIO_DEFSTOR(gdefstor_model_copies_rebuilt)
#define gdefstor_model_copy_rows GHOTIIO_DEFSTOR(gdefstor_model_copy_rows)
#define gdefstor_model_copy_rows_release \
  GHOTIIO_DEFSTOR(gdefstor_model_copy_rows_release)
#define gdefstor_model_has_copies GHOTIIO_DEFSTOR(gdefstor_model_has_copies)

/* "No field": the parent of a root-group field, an unset index. */
#define GDEFSTOR_NONE SIZE_MAX
/* "No group" or "no column". */
#define GDEFSTOR_NO_ID UINT32_MAX

/* One field of a declaration, flattened in pre-order. */
typedef struct GDEFSTOR_MField {
  char * name;
  size_t name_len;
  char * path;        /* names from the root, joined by '.' */
  size_t path_len;
  int type;
  int scale;
  unsigned flags;
  int retired;        /* this field, as stored */
  int eff_retired;    /* it or an enclosing group */
  char * subject;     /* PERSONAL: the sibling reference field, or NULL */
  size_t subject_len;
  size_t parent;      /* index of the enclosing GROUP, or GDEFSTOR_NONE */
  uint32_t id;
  uint32_t group;     /* GROUP or MULTIPLE: its group; else GDEFSTOR_NO_ID */
  uint32_t column;    /* single scalar: its column; multiple scalar: 0 */
  uint32_t in_group;  /* the group holding it */
  uint32_t columns;   /* GROUP: the columns its group has had */
  size_t depth;       /* groups enclosing it */
  uint32_t marker;    /* PER_LANGUAGE: its column in in_group; else
                       * GDEFSTOR_NO_ID */
  /* REFERENCE: the types a value may point to, in byte order; 0: any id. */
  char * targets[GDEFSTOR_FIELD_MAX_TARGETS];
  size_t target_lens[GDEFSTOR_FIELD_MAX_TARGETS];
  size_t ntargets;
} GDEFSTOR_MField;

struct GDEFSTOR_Type {
  const GDEFSTOR_Allocator * alloc;
  char * name;
  size_t name_len;
  GDEFSTOR_MField * f;
  size_t n;
  uint32_t next_id;
  uint32_t next_group;
  uint32_t root_columns;
  /* The indexes over two fields, by field id, sorted by (first, second). */
  uint32_t idx[GDEFSTOR_TYPE_MAX_INDEXES][2];
  size_t nidx;
  /* Derived on parse. */
  size_t * group_owner;   /* [group]: the field whose items it holds; root: NONE */
  uint32_t * group_ncols; /* [group]: its columns */
  uint32_t * col_base;    /* [group]: the first entry of col_field for it */
  size_t * col_field;     /* the field of each column of each group */
};

/* Whether @p f's values are held to target types now. */
static inline int gdefstor_model_targeted(const GDEFSTOR_MField * f) {
  return f->ntargets != 0 && !f->eff_retired;
}

/* Whether field @p f lists type @p name among its targets. */
static inline int gdefstor_model_allows(const GDEFSTOR_MField * f,
    const char * name, size_t name_len) {
  size_t i;
  for (i = 0; i < f->ntargets; i++) {
    if (f->target_lens[i] == name_len &&
        memcmp(f->targets[i], name, name_len) == 0) {
      return 1;
    }
  }
  return 0;
}

/* Whether the column of group @p group whose entry in col_field is @p f is the
 * marker of a per-language field: a boolean saying a language has a list of
 * its own, whatever the field's type, and never personal. (A per-language
 * field's own items are in another group, its column 0.) */
static inline int gdefstor_model_marker(const GDEFSTOR_MField * f,
    uint32_t group) {
  return (f->flags & GDEFSTOR_FIELD_PER_LANGUAGE) != 0 && group == f->in_group;
}

/* Whether group @p g is of a per-language field or sits under one: its items
 * are each language's own, every other group's are shared. */
static inline int gdefstor_model_group_localized(const GDEFSTOR_Type * t,
    uint32_t g) {
  size_t f;
  if (g == 0) {
    return 0;
  }
  for (f = t->group_owner[g]; f != GDEFSTOR_NONE; f = t->f[f].parent) {
    if ((t->f[f].flags & GDEFSTOR_FIELD_PER_LANGUAGE) != 0) {
      return 1;
    }
  }
  return 0;
}

/* What that column of group @p group holds: @p f, or, for a marker, @p tmp
 * made into the boolean it is. */
static inline const GDEFSTOR_MField * gdefstor_model_column(
    const GDEFSTOR_MField * f, uint32_t group, GDEFSTOR_MField * tmp) {
  if (!gdefstor_model_marker(f, group)) {
    return f;
  }
  *tmp = *f;
  tmp->type = GDEFSTOR_FIELD_BOOLEAN;
  tmp->scale = 0;
  tmp->flags = 0;
  tmp->subject = NULL;
  tmp->subject_len = 0;
  tmp->ntargets = 0;
  return tmp;
}

/* A blind-index MAC, held by value (no allocation): a tree's, or one read
 * back from a backend's blind row. */
typedef struct GDEFSTOR_BlindVal {
  int set;
  uint8_t mac[GDEFSTOR_BLIND_MAC_BYTES];
  uint32_t key_id;
  uint32_t version;
} GDEFSTOR_BlindVal;

/* One value set on an item. Its bytes and subject are owned. */
typedef struct GDEFSTOR_TreeVal {
  char * field;
  size_t field_len;
  GDEFSTOR_Value v;
  GDEFSTOR_BlindVal blind; /* gdefstor_tree_set_blind(); dropped by a set */
} GDEFSTOR_TreeVal;

/* A list gdefstor_tree_set_list() named: a per-language field's, on the item
 * that holds the field. Its name is owned. */
typedef struct GDEFSTOR_TreeList {
  char * field;
  size_t field_len;
} GDEFSTOR_TreeList;

typedef struct GDEFSTOR_TreeNode {
  uint64_t id;
  size_t parent;
  char * field;
  size_t field_len;
  double order;
  uint64_t source_revision; /* a read tree: GDEFSTOR_TreeItem's */
  GDEFSTOR_TreeVal * vals;
  size_t nvals;
  size_t capvals;
  size_t * kids;
  size_t nkids;
  size_t capkids;
  GDEFSTOR_TreeList * lists;
  size_t nlists;
} GDEFSTOR_TreeNode;

struct GDEFSTOR_Tree {
  const GDEFSTOR_Allocator * alloc;
  GDEFSTOR_TreeNode * items;
  size_t n;
  size_t cap;
  size_t bytes; /* every value's bytes together */
};

/* `[0-9A-Za-z_-]`, 1 to @p cap bytes, or empty when @p allow_empty. */
int gdefstor_model_id_ok(const char * p, size_t n, size_t cap,
    int allow_empty);

/* A language tag: `[A-Za-z0-9-]{1,35}` (model.h). */
int gdefstor_model_lang_ok(const char * p, size_t n);

/* A field name: `[A-Za-z0-9_]{1,64}`. */
int gdefstor_model_name_ok(const char * p, size_t n);

/* A type's machine name: `<module>.<name>`, 3 to 128 bytes (AD-35). */
int gdefstor_model_type_name_ok(const char * p, size_t n);

/* Well-formed UTF-8 with no NUL, no surrogate and no overlong form. */
int gdefstor_model_utf8_ok(const uint8_t * p, size_t n);

/* Whether @p f is a field a saved language copy holds. A translatable field
 * is never in a list and never per-language, so it is a root column or the
 * column of a root multiple field. */
static inline int gdefstor_model_copied(const GDEFSTOR_MField * f) {
  return f->type != GDEFSTOR_FIELD_GROUP && !f->eff_retired &&
         (f->flags & (GDEFSTOR_FIELD_TRANSLATABLE | GDEFSTOR_FIELD_INDEXED |
                         GDEFSTOR_FIELD_PERSONAL)) ==
             (GDEFSTOR_FIELD_TRANSLATABLE | GDEFSTOR_FIELD_INDEXED);
}

/* Whether the store's backend keeps saved language copies. */
int gdefstor_model_has_copies(const GDEFSTOR_Store * store);

/* What a save that has written entity @p row does for the copies: record the
 * languages it wrote (@p touched, the revision's), derive the type's copies
 * again and replace the entity's rows of each. copies.c. */
GDEFSTOR_Result gdefstor_model_copies_saved(GDEFSTOR_Write * write, void * txn,
    const GDEFSTOR_Type * type, uint64_t row, const char * source,
    size_t source_len, const GDEFSTOR_QueryLanguage * touched,
    size_t touched_count);

/* Derive @p type's copies again, after its declaration changed. */
GDEFSTOR_Result gdefstor_model_copies_sync(GDEFSTOR_Write * write, void * txn,
    const GDEFSTOR_Type * type);

/* Drop every copy and derive them again, after a rebuild. */
GDEFSTOR_Result gdefstor_model_copies_rebuilt(GDEFSTOR_Write * write,
    void * txn);

/* One copy to compose a record for. */
typedef struct GDEFSTOR_CopyWant {
  uint64_t number;
  const char * chain; /* tags joined by ',' */
  size_t chain_len;
} GDEFSTOR_CopyWant;

/* The rows of one record for some copies, and what their values borrow. */
typedef struct GDEFSTOR_CopyRows {
  GDEFSTOR_ModelCopyRow * v;
  size_t n;
  size_t cap;
  void * snapshot;
} GDEFSTOR_CopyRows;

/* Read entity @p row's current items in @p txn and compose, for each copy,
 * one row for each shared item of a group holding a copied field: what the
 * reference engine shows for that order. model_query.c. */
GDEFSTOR_Result gdefstor_model_copy_rows(GDEFSTOR_Store * store, void * txn,
    const char * tenant, size_t tenant_len, const GDEFSTOR_Type * type,
    uint64_t row, const char * source, size_t source_len,
    const GDEFSTOR_CopyWant * copies, size_t count, GDEFSTOR_CopyRows * out);

void gdefstor_model_copy_rows_release(const GDEFSTOR_Allocator * alloc,
    GDEFSTOR_CopyRows * rows);

/* A value (type != 0) fit for field @p f: ERR_INVALID or ERR_LIMIT. */
GDEFSTOR_Result gdefstor_model_value_check(const GDEFSTOR_MField * f,
    const GDEFSTOR_Value * v, size_t id_cap);

/* The same value, subject included. */
int gdefstor_model_value_equal(const GDEFSTOR_Value * a,
    const GDEFSTOR_Value * b);

/* The order of two values of one type: negative, 0, positive. No value
 * (type 0) is before every value. */
int gdefstor_model_value_compare(const GDEFSTOR_Value * a,
    const GDEFSTOR_Value * b);

/* A copy that owns its bytes; -0.0 becomes 0.0. */
GDEFSTOR_Result gdefstor_model_value_copy(const GDEFSTOR_Allocator * alloc,
    GDEFSTOR_Value * dst, const GDEFSTOR_Value * src);

/* Free what gdefstor_model_value_copy() allocated and zero the value. */
void gdefstor_model_value_clear(const GDEFSTOR_Allocator * alloc,
    GDEFSTOR_Value * v);

/* Parse a stored declaration; ERR_CORRUPT for one that is not well formed. */
GDEFSTOR_Result gdefstor_model_type_parse(const GDEFSTOR_Allocator * alloc,
    const uint8_t * text, size_t len, GDEFSTOR_Type ** out);

/* Load and parse a type through the backend; ERR_INVALID when undeclared. */
GDEFSTOR_Result gdefstor_model_type_load(GDEFSTOR_Store * store, void * txn,
    const char * tenant, size_t tenant_len, const char * name,
    size_t name_len, GDEFSTOR_Type ** out);

/* The child of group-field @p parent (GDEFSTOR_NONE: the root group) named
 * @p name, or GDEFSTOR_NONE. */
size_t gdefstor_model_type_child(const GDEFSTOR_Type * t, size_t parent,
    const char * name, size_t name_len);

/* Append an item with a known order key, for trees read from storage. */
GDEFSTOR_Result gdefstor_model_tree_push(GDEFSTOR_Tree * tree, size_t parent,
    const char * field, size_t field_len, uint64_t id, double order,
    size_t * out_item);

/* Set a value without the caps a caller's tree is held to. */
GDEFSTOR_Result gdefstor_model_tree_put(GDEFSTOR_Tree * tree, size_t item,
    const char * field, size_t field_len, const GDEFSTOR_Value * value);

/* Parse a JSON tree with the given allocator; the work behind
 * gdefstor_tree_from_json(). */
GDEFSTOR_Result gdefstor_model_from_json(const GDEFSTOR_Type * type,
    const uint8_t * json, size_t len, const GDEFSTOR_Allocator * alloc,
    GDEFSTOR_Tree ** out_tree);

/* Well-formed JSON whose format is `defiant-tree/1`: what a draft put checks
 * before the type is consulted at apply. */
GDEFSTOR_Result gdefstor_model_json_ok(const GDEFSTOR_Allocator * alloc,
    const uint8_t * json, size_t len);

/* Two language tags in byte order: negative, 0, positive. */
int gdefstor_model_lang_cmp(const char * a, size_t an, const char * b,
    size_t bn);

/* One language of a stored draft: its tag, and where its tree's JSON is in
 * the draft document. */
typedef struct GDEFSTOR_DraftPart {
  char lang[GDEFSTOR_MODEL_MAX_LANGUAGE_BYTES];
  size_t lang_len;
  size_t off;
  size_t len;
  int is_source; /* the document's "source" names it */
} GDEFSTOR_DraftPart;

/* The draft document (`defiant-draft/1`, model.md) of @p count trees already
 * checked and sorted by language: ERR_LIMIT past the draft limit. */
GDEFSTOR_Result gdefstor_model_draft_pack(const GDEFSTOR_Allocator * alloc,
    const GDEFSTOR_DraftTree * const * trees, size_t count, uint8_t ** out,
    size_t * out_len);

/* The languages of a stored draft document, in order: ERR_CORRUPT for one
 * this port did not write, ERR_UNSUPPORTED for a newer version. */
GDEFSTOR_Result gdefstor_model_draft_unpack(const GDEFSTOR_Allocator * alloc,
    const uint8_t * json, size_t len, GDEFSTOR_DraftPart ** out,
    size_t * out_count);

/* One value a draft gives a targeted field. */
typedef GDEFSTOR_Result (*GDEFSTOR_DraftRefFn)(void * ctx, size_t field,
    const char * id, size_t id_len);

/* Call @p fn for every string a stored draft document gives a targeted field
 * of @p type, in every language and item. The trees are read by the names of
 * the declaration, not validated against it: what does not fit is left for
 * the apply to refuse. */
GDEFSTOR_Result gdefstor_model_draft_refs(const GDEFSTOR_Allocator * alloc,
    const GDEFSTOR_Type * type, const uint8_t * json, size_t len,
    GDEFSTOR_DraftRefFn fn, void * ctx);

/* A stable merge sort of the indexes 0..n-1 by @p cmp (C's qsort takes no
 * context). The array comes from @p alloc. */
GDEFSTOR_Result gdefstor_model_sort(const GDEFSTOR_Allocator * alloc, size_t n,
    int (*cmp)(const void * ctx, size_t a, size_t b), const void * ctx,
    size_t ** out);

/* Build a query result from a backend's hits, taking their public ids. */
GDEFSTOR_Result gdefstor_query_result_adopt(const GDEFSTOR_Allocator * alloc,
    GDEFSTOR_ModelHits * hits, GDEFSTOR_QueryResult ** out);

/* ERR_INVALID for a NULL store. */
GDEFSTOR_Result gdefstor_model_ready(const GDEFSTOR_Store * store);

/* The write's entity transaction, opened on first use. ERR_INVALID for a
 * write that is not alive; the broken error for a write already broken. */
GDEFSTOR_Result gdefstor_model_txn(GDEFSTOR_Write * write, void ** out_txn);

/* Mark the write broken by @p rc (an error after the backend was written). */
GDEFSTOR_Result gdefstor_model_break(GDEFSTOR_Write * write,
    GDEFSTOR_Result rc);

/* Note the fields of @p next whose targets take less than @p old's did, for
 * the write's check. model.c. */
GDEFSTOR_Result gdefstor_write_narrowed(GDEFSTOR_Write * write,
    const GDEFSTOR_Type * old, const GDEFSTOR_Type * next);

/* The canonical stored text of a declaration. */
GDEFSTOR_Result gdefstor_model_type_text(const GDEFSTOR_Type * t,
    char ** out, size_t * out_len);

/* Whether the store's backend serves the blind index (model_backend.h). */
int gdefstor_model_has_blind(const GDEFSTOR_Store * store);

/* Whether the store's backend keeps records, counters and the outbox
 * (model_backend.h). */
int gdefstor_model_has_sys(const GDEFSTOR_Store * store);

/* Whether a declaration has a personal field, retired ones included. */
int gdefstor_model_has_personal(const GDEFSTOR_Type * t);

/* Whether the store's backend can be imported into (model_backend.h). */
int gdefstor_model_has_restore(const GDEFSTOR_Store * store);

/* A revision's languages as stored: tags in ascending byte order, each once,
 * joined by ','. */
int gdefstor_model_langs_ok(const char * p, size_t n);

/* 1 to @p cap bytes of `[A-Za-z0-9_.:-]`, and `/` with @p slash: the names of
 * records, counters, streams and outbox formats. */
int gdefstor_model_sys_name_ok(const char * p, size_t n, size_t cap,
    int slash);

/* Append value @p v of field @p f as `defiant-tree/1` spells a scalar. */
GDEFSTOR_Result gdefstor_model_value_json(const GDEFSTOR_Allocator * alloc,
    const GDEFSTOR_MField * f, const GDEFSTOR_Value * v, char ** buf,
    size_t * len, size_t * cap);

/* Read a scalar spelled as `defiant-tree/1` spells one, into @p out, which
 * owns its bytes (gdefstor_model_value_clear()). A JSON null is no value.
 * The value is not checked against the field's limits. */
GDEFSTOR_Result gdefstor_model_value_from_json(
    const GDEFSTOR_Allocator * alloc, const GDEFSTOR_MField * f,
    const GTEXT_JSON_Value * j, GDEFSTOR_Value * out);

#endif /* GHOTI_IO_GDEFSTOR_SRC_MODEL_INTERNAL_H */
