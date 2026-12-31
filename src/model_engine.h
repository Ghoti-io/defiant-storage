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
 * What the two reference engines share (model_query.c, model_nested.c): the
 * snapshots of entities as a fallback order shows them, the values of an
 * operand, the `where`-form predicates and their checking. Not installed.
 */

#ifndef GHOTI_IO_GDEFSTOR_SRC_MODEL_ENGINE_H
#define GHOTI_IO_GDEFSTOR_SRC_MODEL_ENGINE_H

#include "model_internal.h"

#include <ghoti.io/defiant-storage/macros.h>

/* Renames for symbols that are not part of the installed API. */
#define check_release GHOTIIO_DEFSTOR(gdefstor_engine_check_release)
#define check_operand GHOTIIO_DEFSTOR(gdefstor_engine_check_operand)
#define check_node GHOTIIO_DEFSTOR(gdefstor_engine_check_node)
#define snap_release GHOTIIO_DEFSTOR(gdefstor_engine_snap_release)
#define set_add GHOTIIO_DEFSTOR(gdefstor_engine_set_add)
#define set_release GHOTIIO_DEFSTOR(gdefstor_engine_set_release)
#define operand_set GHOTIIO_DEFSTOR(gdefstor_engine_operand_set)
#define relation GHOTIIO_DEFSTOR(gdefstor_engine_relation)
#define text_pair GHOTIIO_DEFSTOR(gdefstor_engine_text_pair)
#define eval_blind GHOTIIO_DEFSTOR(gdefstor_engine_eval_blind)
#define eval GHOTIIO_DEFSTOR(gdefstor_engine_eval)
#define scan_type GHOTIIO_DEFSTOR(gdefstor_engine_scan_type)
#define collect_exists GHOTIIO_DEFSTOR(gdefstor_engine_collect_exists)
#define has_blind_node GHOTIIO_DEFSTOR(gdefstor_engine_has_blind_node)
#define reads_source GHOTIIO_DEFSTOR(gdefstor_engine_reads_source)
#define reads_who GHOTIIO_DEFSTOR(gdefstor_engine_reads_who)
#define text_op GHOTIIO_DEFSTOR(gdefstor_engine_text_op)
#define same_class GHOTIIO_DEFSTOR(gdefstor_engine_same_class)
#define ordered_type GHOTIIO_DEFSTOR(gdefstor_engine_ordered_type)

typedef struct Class {
  int type;
  int scale;
} Class;

typedef struct Check {
  GDEFSTOR_Store * store;
  const char * tenant;
  size_t tenant_len;
  void * txn; /* types are read as this sees them; NULL: the last commit */
  const GDEFSTOR_Type * outer;
  const GDEFSTOR_Type ** exists; /* one per EXISTS, depth first */
  size_t nexists;
  size_t cap;
  size_t nodes;
} Check;

/* One entity and its current items, owned. */
typedef struct SItem {
  uint32_t group;
  uint64_t item;
  uint64_t parent;
  double order;
  uint64_t from;
  GDEFSTOR_Value * vals;
  size_t nvals;
  char lang[GDEFSTOR_MODEL_MAX_LANGUAGE_BYTES];
  size_t lang_len;
  /* A view's item, when the engine keeps them: the row each column's value
   * was read from. */
  const struct SItem ** held;
} SItem;

/* One blind row of an entity: the version and field it indexes, its MAC. */
typedef struct SBlind {
  uint64_t item;
  uint64_t from;
  uint32_t field;
  uint8_t mac[GDEFSTOR_BLIND_MAC_BYTES];
  char lang[GDEFSTOR_MODEL_MAX_LANGUAGE_BYTES];
  size_t lang_len;
} SBlind;

/* What a query reads of an entity: the items a fallback order shows, one row
 * an item, and the blind rows of the values shown. The values' bytes are the
 * snapshot's; a view owns its arrays only. */
typedef struct View {
  SItem * items;
  size_t nitems;
  SBlind * blinds;
  size_t nblinds;
} View;

/* The views of a snapshot: the query's order, and (only when an operand asks)
 * the source alone. */
enum { VIEW_ORDER = 0, VIEW_SOURCE = 1, VIEWS = 2 };

typedef struct Snap {
  uint64_t row;
  char * pid;
  size_t pid_len;
  char * creator;
  size_t creator_len;
  int64_t created_ms;
  uint64_t revision;
  int published;
  int deleted;
  char source[GDEFSTOR_MODEL_MAX_LANGUAGE_BYTES]; /* the source language */
  size_t source_len;
  char * rwho;      /* the newest revision's who, when the query reads it */
  size_t rwho_len;
  uint64_t rwho_rev;
  SItem * items;
  size_t nitems;
  size_t capitems;
  SBlind * blinds; /* read only when the query has a blind node */
  size_t nblinds;
  size_t capblinds;
  View view[VIEWS];
} Snap;

typedef struct Hit {
  uint64_t row;
  char * pid;
  size_t pid_len;
  GDEFSTOR_Value keys[GDEFSTOR_QUERY_MAX_SORTS]; /* owned copies */
} Hit;

typedef struct Inner {
  Snap * v;
  size_t n;
  size_t cap;
} Inner;

typedef struct Engine {
  const GDEFSTOR_ModelPlan * plan;
  const GDEFSTOR_Allocator * alloc;
  GDEFSTOR_ModelScanFn scan;
  void * scan_ctx;
  Inner * inner;      /* one per EXISTS */
  size_t exists_at;   /* the EXISTS being evaluated, depth first */
  const GDEFSTOR_QueryNode ** exists; /* the EXISTS nodes, depth first */
  size_t nexists;
  int wants_source; /* some operand reads the source */
  int wants_blind;  /* a nested query: read blind rows */
  int wants_who;    /* a nested query: read newest revisions */
  int keep_held;    /* a nested query: views say where values came from */
  const GDEFSTOR_Type * scanned; /* the type being scanned */
  /* collecting */
  Snap cur;
  int have_cur;
  Inner * into;       /* collecting an inner type: keep every entity */
  /* the main pass */
  Hit * hits;
  size_t nhits;
  size_t caphits;
  uint64_t total;
  GDEFSTOR_Result rc;
} Engine;


/* A set of values: pointers into a snapshot or the query, or into `own`. */
typedef struct Set {
  const GDEFSTOR_Value ** v;
  size_t n;
  size_t cap;
  GDEFSTOR_Value own;
} Set;

void check_release(Check * c);

GDEFSTOR_Result check_operand(const Check * c,
    const GDEFSTOR_QueryOperand * o, const GDEFSTOR_Type * here,
    int in_exists, Class * out);

GDEFSTOR_Result check_node(Check * c, const GDEFSTOR_QueryNode * n,
    const GDEFSTOR_Type * here, size_t depth, int in_exists);

void snap_release(const GDEFSTOR_Allocator * alloc, Snap * s);

GDEFSTOR_Result set_add(Engine * e, Set * s, const GDEFSTOR_Value * v);

void set_release(Engine * e, Set * s);

GDEFSTOR_Result operand_set(Engine * e, const GDEFSTOR_QueryOperand * o,
    const GDEFSTOR_Type * here, const Snap * snap, const Snap * outer,
    Set * out);

int relation(int op, int c);

GDEFSTOR_Result text_pair(Engine * e, int op, const Set * l,
    const Set * r, int * out);

GDEFSTOR_Result eval_blind(const GDEFSTOR_QueryNode * n,
    const GDEFSTOR_Type * here, const Snap * snap, int * out);

GDEFSTOR_Result eval(Engine * e, const GDEFSTOR_QueryNode * n,
    const GDEFSTOR_Type * here, const Snap * snap, const Snap * outer,
    int * out);

GDEFSTOR_Result scan_type(Engine * e, const GDEFSTOR_Type * t,
    Inner * into);

size_t collect_exists(const GDEFSTOR_QueryNode * n,
    const GDEFSTOR_QueryNode ** out, size_t cap, size_t at);

int has_blind_node(const GDEFSTOR_QueryNode * n);

int reads_source(const GDEFSTOR_QueryNode * n);

int reads_who(const GDEFSTOR_QueryNode * n);

int text_op(int op);

int same_class(const Class * a, const Class * b);

int ordered_type(int type);

#endif /* GHOTI_IO_GDEFSTOR_SRC_MODEL_ENGINE_H */
