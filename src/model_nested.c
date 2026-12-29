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
 * The reference engine of a nested query (nested_query.h), whose answer every
 * backend's must equal (gdefstor_model_nested_scan()). Each type the query
 * reads is read once, whole; records are found by sorted indexes of their ids,
 * of the references that name them, of the fields a MATCH asks and of the
 * link rows.
 */

#include "model_engine.h"

#include <ghoti.io/cutil/allocator.h>
#include <string.h>

#define NONE GDEFSTOR_NONE
/* A type that has no list an ITEMS node reads. */
#define ABSENT (SIZE_MAX - 1)

/* One record read, with the facts an operand may read of it. */
typedef struct Rec {
  const Snap * s;
  size_t type;
  GDEFSTOR_Value entity;
  GDEFSTOR_Value name;
  GDEFSTOR_Value meta[GDEFSTOR_META_REVISION_WHO + 1];
} Rec;

/* A `where`-form predicate over one type, with the records its EXISTS read. */
typedef struct Pred {
  const GDEFSTOR_QueryNode * n;
  size_t type;
  GDEFSTOR_Query q;
  GDEFSTOR_ModelPlan plan;
  const GDEFSTOR_Type ** types;
  Inner * inner;
  struct Pred * next;
} Pred;

/* A key found in a record: the id it refers to, the text a MATCH compares, or
 * a link's near end with its far one. */
typedef struct Entry {
  const uint8_t * key;
  size_t len;
  const uint8_t * far;
  size_t far_len;
  size_t rec;
} Entry;

typedef struct Index {
  Entry * v;
  size_t n;
  size_t cap;
  size_t * order; /* the entries by key, then record */
  int built;
} Index;

typedef struct IdxList {
  size_t * v;
  size_t n;
  size_t cap;
} IdxList;

/* What is known of one record node over the records. */
typedef struct NodeState {
  unsigned char * present; /* [rec]: 0 not asked, 1 yes, 2 no */
  unsigned char ** hidden; /* [rec]: [field] of its type, or NULL: none yet */
  Index index;             /* REVERSE, MATCH, LINK */
} NodeState;

/* One instance of a node. */
typedef struct Inst {
  size_t node;
  size_t rec;         /* NONE: a missing single node */
  const SItem * item; /* the list item, or the record's root item */
} Inst;

typedef struct Insts {
  Inst * v;
  size_t n;
  size_t cap;
} Insts;

typedef struct Nested {
  Engine e;
  const GDEFSTOR_ModelNestedPlan * plan;
  const GDEFSTOR_NestedQuery * q;
  const GDEFSTOR_Allocator * alloc;
  Inner * all; /* [type]: its records */
  size_t * first; /* [type]: its first record's index */
  Rec * recs;
  size_t nrecs;
  size_t * by_id; /* the records by public id */
  NodeState * state; /* [node] */
  Pred * preds;
  GDEFSTOR_ModelNestedHits * out;
  size_t caprows;
} Nested;

/* ---- small things --------------------------------------------------------- */

static int bytes_cmp(const uint8_t * a, size_t an, const uint8_t * b,
    size_t bn) {
  size_t n = an < bn ? an : bn;
  int c = n == 0 ? 0 : memcmp(a, b, n);
  if (c != 0) {
    return c;
  }
  return an < bn ? -1 : (an > bn ? 1 : 0);
}

/* The array whose pointer is at @p array, with room for one more element of
 * @p size bytes. The pointer is read and written as bytes, whatever its type. */
static GDEFSTOR_Result grow(const GDEFSTOR_Allocator * alloc, void * array,
    size_t n, size_t * cap, size_t size) {
  size_t grown;
  void * held;
  void * next;
  if (n < *cap) {
    return GDEFSTOR_OK;
  }
  grown = *cap == 0 ? 8 : *cap * 2;
  memcpy(&held, array, sizeof held);
  next = gcu_allocator_realloc(alloc, held, grown * size);
  if (next == NULL) {
    return GDEFSTOR_ERR_OOM;
  }
  memcpy(array, &next, sizeof next);
  *cap = grown;
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result insts_add(Nested * x, Insts * l, size_t node,
    size_t rec, const SItem * item) {
  GDEFSTOR_Result rc =
      grow(x->alloc, &l->v, l->n, &l->cap, sizeof *l->v);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  l->v[l->n].node = node;
  l->v[l->n].rec = rec;
  l->v[l->n].item = item;
  l->n += 1;
  return GDEFSTOR_OK;
}

static void insts_release(Nested * x, Insts * l) {
  gcu_allocator_free(x->alloc, l->v);
  memset(l, 0, sizeof *l);
}

static GDEFSTOR_Result idx_add(Nested * x, IdxList * l, size_t v) {
  GDEFSTOR_Result rc =
      grow(x->alloc, &l->v, l->n, &l->cap, sizeof *l->v);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  l->v[l->n++] = v;
  return GDEFSTOR_OK;
}

static size_t type_index(const Nested * x, const char * name, size_t len) {
  size_t i;
  for (i = 0; i < x->plan->type_count; i++) {
    const GDEFSTOR_Type * t = x->plan->types[i];
    if (t->name_len == len && memcmp(t->name, name, len) == 0) {
      return i;
    }
  }
  return NONE;
}

static const GDEFSTOR_Type * rec_type(const Nested * x, size_t rec) {
  return x->plan->types[x->recs[rec].type];
}

static int is_record(const Nested * x, size_t node) {
  return x->q->nodes[node].kind != GDEFSTOR_NESTED_ITEMS;
}

/* The record node of node @p n: itself, or the one whose record holds its
 * items. */
static size_t record_node(const Nested * x, size_t n) {
  while (!is_record(x, n)) {
    n = x->q->nodes[n].parent;
  }
  return n;
}

static int is_listed(const Nested * x, size_t n) {
  const GDEFSTOR_NestedNode * node = &x->q->nodes[n];
  return n == 0 || node->listed != 0;
}

static int is_list(const Nested * x, size_t n) {
  int kind = x->q->nodes[n].kind;
  return kind == GDEFSTOR_NESTED_ITEMS || kind == GDEFSTOR_NESTED_REVERSE ||
         kind == GDEFSTOR_NESTED_LINK;
}

/* The listed node whose rows node @p n is read in: through single nodes. */
static size_t home_of(const Nested * x, size_t n) {
  while (n != 0 && !is_list(x, n)) {
    n = x->q->nodes[n].parent;
  }
  return is_listed(x, n) ? n : NONE;
}

/* The target of record node @p node that takes record @p rec, or NULL. */
static const GDEFSTOR_NestedTarget * target_of(const Nested * x, size_t node,
    size_t rec) {
  const GDEFSTOR_NestedNode * n = &x->q->nodes[node];
  const GDEFSTOR_Type * t = rec_type(x, rec);
  size_t i;
  for (i = 0; i < n->target_count; i++) {
    if (n->targets[i].type_len == t->name_len &&
        memcmp(n->targets[i].type, t->name, t->name_len) == 0) {
      return &n->targets[i];
    }
  }
  return NULL;
}

/* ---- predicates of one record --------------------------------------------- */

static void pred_release(Nested * x, Pred * p) {
  gcu_allocator_free(x->alloc, (void *)p->types);
  gcu_allocator_free(x->alloc, p->inner);
  gcu_allocator_free(x->alloc, p);
}

/* The prepared form of `where`-form tree @p n over type @p type. */
static GDEFSTOR_Result pred_get(Nested * x, const GDEFSTOR_QueryNode * n,
    size_t type, Pred ** out) {
  const GDEFSTOR_QueryNode ** nodes = NULL;
  size_t count;
  size_t i;
  Pred * p;
  for (p = x->preds; p != NULL; p = p->next) {
    if (p->n == n && p->type == type) {
      *out = p;
      return GDEFSTOR_OK;
    }
  }
  p = (Pred *)gdefstor_mem0(x->alloc, sizeof *p);
  if (p == NULL) {
    return GDEFSTOR_ERR_OOM;
  }
  p->n = n;
  p->type = type;
  p->q.size = sizeof p->q;
  p->q.where = n;
  p->q.languages = x->q->languages;
  p->q.language_count = x->q->language_count;
  p->plan.alloc = x->alloc;
  p->plan.type = x->plan->types[type];
  p->plan.query = &p->q;
  count = collect_exists(n, NULL, 0, 0);
  if (count > 0) {
    nodes = (const GDEFSTOR_QueryNode **)gdefstor_mem0(x->alloc,
        count * sizeof *nodes);
    p->types = (const GDEFSTOR_Type **)gdefstor_mem0(x->alloc,
        count * sizeof *p->types);
    p->inner = (Inner *)gdefstor_mem0(x->alloc, count * sizeof *p->inner);
    if (nodes == NULL || p->types == NULL || p->inner == NULL) {
      gcu_allocator_free(x->alloc, (void *)nodes);
      pred_release(x, p);
      return GDEFSTOR_ERR_OOM;
    }
    collect_exists(n, nodes, count, 0);
    for (i = 0; i < count; i++) {
      size_t t = type_index(x, nodes[i]->exists_type,
          nodes[i]->exists_type_len);
      if (t == NONE) {
        gcu_allocator_free(x->alloc, (void *)nodes);
        pred_release(x, p);
        return GDEFSTOR_ERR_INTERNAL;
      }
      p->types[i] = x->plan->types[t];
      p->inner[i] = x->all[t];
    }
    gcu_allocator_free(x->alloc, (void *)nodes);
  }
  p->plan.exists_types = p->types;
  p->plan.exists_count = count;
  p->next = x->preds;
  x->preds = p;
  *out = p;
  return GDEFSTOR_OK;
}

/* Whether `where`-form tree @p n holds on record @p rec, exactly as an entity
 * query decides it. */
static GDEFSTOR_Result where_holds(Nested * x, const GDEFSTOR_QueryNode * n,
    size_t rec, int * out) {
  Pred * p = NULL;
  GDEFSTOR_Result rc = pred_get(x, n, x->recs[rec].type, &p);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  x->e.plan = &p->plan;
  x->e.inner = p->inner;
  x->e.exists_at = 0;
  return eval(&x->e, n, p->plan.type, x->recs[rec].s, NULL, out);
}

/* ---- field conditions ----------------------------------------------------- */

/* The fields record @p rec has no value in as record node @p node sees it. */
static GDEFSTOR_Result hidden_of(Nested * x, size_t node, size_t rec,
    const unsigned char ** out) {
  NodeState * st = &x->state[node];
  const GDEFSTOR_Type * t = rec_type(x, rec);
  const GDEFSTOR_NestedTarget * tg = target_of(x, node, rec);
  unsigned char * h;
  size_t i;
  *out = NULL;
  if (tg == NULL || tg->condition_count == 0) {
    return GDEFSTOR_OK;
  }
  if (st->hidden[rec] != NULL) {
    *out = st->hidden[rec];
    return GDEFSTOR_OK;
  }
  h = (unsigned char *)gdefstor_mem0(x->alloc, t->n + 1);
  if (h == NULL) {
    return GDEFSTOR_ERR_OOM;
  }
  for (i = 0; i < tg->condition_count; i++) {
    const GDEFSTOR_NestedCondition * c = &tg->conditions[i];
    size_t fi;
    int holds = 0;
    GDEFSTOR_Result rc = where_holds(x, c->when, rec, &holds);
    if (rc == GDEFSTOR_OK &&
        gdefstor_type_find(t, c->field, c->field_len, &fi) != GDEFSTOR_OK) {
      rc = GDEFSTOR_ERR_INTERNAL;
    }
    if (rc != GDEFSTOR_OK) {
      gcu_allocator_free(x->alloc, h);
      return rc;
    }
    if (!holds) {
      h[fi] = 1;
    }
  }
  /* Fields are in pre-order, so a group comes before what it holds. */
  for (i = 0; i < t->n; i++) {
    if (t->f[i].parent != NONE && h[t->f[i].parent]) {
      h[i] = 1;
    }
  }
  st->hidden[rec] = h;
  *out = h;
  return GDEFSTOR_OK;
}

/* ---- the values of an instance -------------------------------------------- */

static const SItem * root_item(const Snap * s) {
  const View * v = &s->view[VIEW_ORDER];
  size_t i;
  for (i = 0; i < v->nitems; i++) {
    if (v->items[i].group == 0) {
      return &v->items[i];
    }
  }
  return NULL;
}

/* The item of @p group at or under @p base, through single groups. */
static const SItem * item_of(const View * view, const GDEFSTOR_Type * t,
    const SItem * base, uint32_t group) {
  const SItem * up;
  size_t owner;
  size_t i;
  if (base == NULL || base->group == group) {
    return base;
  }
  if (group == 0) {
    return NULL;
  }
  owner = t->group_owner[group];
  up = item_of(view, t, base, t->f[owner].in_group);
  if (up == NULL) {
    return NULL;
  }
  for (i = 0; i < view->nitems; i++) {
    if (view->items[i].group == group && view->items[i].parent == up->item) {
      return &view->items[i];
    }
  }
  return NULL;
}

/* The list field node @p node reads in type @p t: NONE for a record node. */
static size_t list_of(const Nested * x, size_t node, const GDEFSTOR_Type * t) {
  const GDEFSTOR_NestedNode * n = &x->q->nodes[node];
  size_t fi;
  if (n->kind != GDEFSTOR_NESTED_ITEMS) {
    return NONE;
  }
  if (gdefstor_type_find(t, n->field, n->field_len, &fi) != GDEFSTOR_OK) {
    return ABSENT;
  }
  return fi;
}

/* The value of field @p path at instance @p in, type 0 when there is none,
 * with the item that holds it, its column and its field. */
typedef struct Found {
  const SItem * item;
  uint32_t column;
  const GDEFSTOR_MField * field;
} Found;

static GDEFSTOR_Result field_at(Nested * x, const Inst * in,
    const char * path, size_t len, const GDEFSTOR_Value ** out,
    Found * found) {
  const GDEFSTOR_Type * t;
  const unsigned char * hidden = NULL;
  const GDEFSTOR_MField * f;
  const SItem * it;
  size_t fi;
  uint32_t column;
  int multiple;
  GDEFSTOR_Result rc;
  *out = NULL;
  if (in->rec == NONE) {
    return GDEFSTOR_OK;
  }
  t = rec_type(x, in->rec);
  if (len == 0) {
    fi = list_of(x, in->node, t);
    if (fi == NONE || fi == ABSENT) {
      return GDEFSTOR_OK;
    }
  } else if (gdefstor_type_find(t, path, len, &fi) != GDEFSTOR_OK) {
    return GDEFSTOR_OK;
  }
  rc = hidden_of(x, record_node(x, in->node), in->rec, &hidden);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  if (hidden != NULL && hidden[fi]) {
    return GDEFSTOR_OK;
  }
  f = &t->f[fi];
  multiple = (f->flags & GDEFSTOR_FIELD_MULTIPLE) != 0;
  column = multiple ? 0 : f->column;
  it = item_of(&x->recs[in->rec].s->view[VIEW_ORDER], t, in->item,
      multiple ? f->group : f->in_group);
  if (it == NULL || column >= it->nvals || it->vals[column].type == 0) {
    return GDEFSTOR_OK;
  }
  *out = &it->vals[column];
  if (found != NULL) {
    found->item = it;
    found->column = column;
    found->field = f;
  }
  return GDEFSTOR_OK;
}

/* The value of a FIELD, ENTITY, TYPE or META operand at instance @p in, or
 * NULL. */
static GDEFSTOR_Result value_at(Nested * x, const Inst * in,
    const GDEFSTOR_QueryOperand * o, const GDEFSTOR_Value ** out,
    Found * found) {
  const Rec * r;
  *out = NULL;
  if (in->rec == NONE) {
    return GDEFSTOR_OK;
  }
  r = &x->recs[in->rec];
  switch (o->kind) {
  case GDEFSTOR_QUERY_FIELD:
    return field_at(x, in, o->field, o->field_len, out, found);
  case GDEFSTOR_QUERY_ENTITY:
    *out = &r->entity;
    return GDEFSTOR_OK;
  case GDEFSTOR_QUERY_TYPE:
    *out = &r->name;
    return GDEFSTOR_OK;
  case GDEFSTOR_QUERY_META:
    if (r->meta[o->meta].type != 0) {
      *out = &r->meta[o->meta];
    }
    return GDEFSTOR_OK;
  default:
    return GDEFSTOR_ERR_INTERNAL;
  }
}

/* ---- which instances a node has ------------------------------------------- */

static GDEFSTOR_Result children(Nested * x, const Inst * from, size_t node,
    Insts * out);
static GDEFSTOR_Result list_of_row(Nested * x, const Inst * up, size_t list,
    Insts * out);
static GDEFSTOR_Result path_holds(Nested * x, const GDEFSTOR_QueryNode * n,
    const Inst * scope, const Snap * inner, const GDEFSTOR_Type * inner_type,
    int * out);

/* Whether instance @p in passes its node's require and has every required
 * single child. */
static GDEFSTOR_Result complete(Nested * x, const Inst * in, int * out) {
  const GDEFSTOR_NestedNode * n = &x->q->nodes[in->node];
  GDEFSTOR_Result rc = GDEFSTOR_OK;
  size_t i;
  *out = 1;
  if (n->require != NULL) {
    rc = path_holds(x, n->require, in, NULL, NULL, out);
  }
  for (i = in->node + 1; rc == GDEFSTOR_OK && *out && i < x->q->node_count;
       i++) {
    Insts one;
    if (x->q->nodes[i].parent != in->node || !x->q->nodes[i].required) {
      continue;
    }
    memset(&one, 0, sizeof one);
    rc = children(x, in, i, &one);
    if (rc == GDEFSTOR_OK && (one.n == 0 || one.v[0].rec == NONE)) {
      *out = 0;
    }
    insts_release(x, &one);
  }
  return rc;
}

/* Whether record @p rec is a record of record node @p node. */
static GDEFSTOR_Result present(Nested * x, size_t node, size_t rec,
    int * out) {
  NodeState * st = &x->state[node];
  const GDEFSTOR_NestedTarget * tg;
  const Snap * s = x->recs[rec].s;
  GDEFSTOR_Result rc = GDEFSTOR_OK;
  Inst in;
  int holds;
  *out = 0;
  if (st->present[rec] != 0) {
    *out = st->present[rec] == 1;
    return GDEFSTOR_OK;
  }
  tg = target_of(x, node, rec);
  holds = tg != NULL && s->revision > 0 && !s->deleted;
  if (holds && tg->where != NULL) {
    rc = where_holds(x, tg->where, rec, &holds);
  }
  if (rc == GDEFSTOR_OK && holds) {
    in.node = node;
    in.rec = rec;
    in.item = root_item(s);
    rc = complete(x, &in, &holds);
  }
  if (rc == GDEFSTOR_OK) {
    st->present[rec] = holds ? 1 : 2;
    *out = holds;
  }
  return rc;
}

static size_t find_id(const Nested * x, const uint8_t * id, size_t len) {
  size_t lo = 0;
  size_t hi = x->nrecs;
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    const Rec * r = &x->recs[x->by_id[mid]];
    int c = bytes_cmp((const uint8_t *)r->s->pid, r->s->pid_len, id, len);
    if (c == 0) {
      return x->by_id[mid];
    }
    if (c < 0) {
      lo = mid + 1;
    } else {
      hi = mid;
    }
  }
  return NONE;
}

static int entry_cmp(const void * ctx, size_t a, size_t b) {
  const Index * ix = (const Index *)ctx;
  int c = bytes_cmp(ix->v[a].key, ix->v[a].len, ix->v[b].key, ix->v[b].len);
  if (c != 0) {
    return c;
  }
  c = bytes_cmp(ix->v[a].far, ix->v[a].far_len, ix->v[b].far,
      ix->v[b].far_len);
  if (c != 0) {
    return c;
  }
  return ix->v[a].rec < ix->v[b].rec ? -1 : (ix->v[a].rec > ix->v[b].rec);
}

static GDEFSTOR_Result index_add(Nested * x, Index * ix,
    const GDEFSTOR_Value * key, const GDEFSTOR_Value * far, size_t rec) {
  Entry * e;
  GDEFSTOR_Result rc =
      grow(x->alloc, &ix->v, ix->n, &ix->cap, sizeof *ix->v);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  e = &ix->v[ix->n++];
  e->key = key->bytes;
  e->len = key->len;
  e->far = far == NULL ? NULL : far->bytes;
  e->far_len = far == NULL ? 0 : far->len;
  e->rec = rec;
  return GDEFSTOR_OK;
}

/* A link row's end: a single field of its root item, read in the source
 * language. */
static const GDEFSTOR_Value * row_key(const GDEFSTOR_Type * t, const Snap * s,
    const char * path, size_t len) {
  const View * v = &s->view[VIEW_SOURCE];
  const SItem * root = NULL;
  const SItem * it;
  size_t fi;
  size_t i;
  uint32_t column;
  if (gdefstor_type_find(t, path, len, &fi) != GDEFSTOR_OK) {
    return NULL;
  }
  for (i = 0; i < v->nitems; i++) {
    if (v->items[i].group == 0) {
      root = &v->items[i];
    }
  }
  it = item_of(v, t, root, t->f[fi].in_group);
  column = t->f[fi].column;
  if (it == NULL || column >= it->nvals || it->vals[column].type == 0) {
    return NULL;
  }
  return &it->vals[column];
}

/* The entries of a MATCH's records (their field's value) or a REVERSE's (every
 * id their field holds), as the node's conditions leave them. */
static GDEFSTOR_Result index_records(Nested * x, size_t node, Index * ix) {
  const GDEFSTOR_NestedNode * n = &x->q->nodes[node];
  size_t rec;
  GDEFSTOR_Result rc = GDEFSTOR_OK;
  for (rec = 0; rc == GDEFSTOR_OK && rec < x->nrecs; rec++) {
    const GDEFSTOR_Type * t;
    const unsigned char * hidden = NULL;
    const View * view;
    size_t fi;
    size_t i;
    uint32_t group;
    uint32_t column;
    int multiple;
    if (target_of(x, node, rec) == NULL) {
      continue;
    }
    t = rec_type(x, rec);
    if (gdefstor_type_find(t, n->field, n->field_len, &fi) != GDEFSTOR_OK) {
      continue;
    }
    rc = hidden_of(x, node, rec, &hidden);
    if (rc != GDEFSTOR_OK || (hidden != NULL && hidden[fi])) {
      continue;
    }
    multiple = (t->f[fi].flags & GDEFSTOR_FIELD_MULTIPLE) != 0;
    group = multiple ? t->f[fi].group : t->f[fi].in_group;
    column = multiple ? 0 : t->f[fi].column;
    view = &x->recs[rec].s->view[VIEW_ORDER];
    for (i = 0; rc == GDEFSTOR_OK && i < view->nitems; i++) {
      const SItem * it = &view->items[i];
      if (it->group == group && column < it->nvals &&
          it->vals[column].type != 0) {
        rc = index_add(x, ix, &it->vals[column], NULL, rec);
      }
    }
  }
  return rc;
}

/* The entries of a LINK's rows: near end, far end. */
static GDEFSTOR_Result index_rows(Nested * x, size_t node, Index * ix) {
  const GDEFSTOR_NestedNode * n = &x->q->nodes[node];
  size_t type;
  size_t i;
  GDEFSTOR_Result rc = GDEFSTOR_OK;
  if (n->link_type == NULL) {
    return GDEFSTOR_OK;
  }
  type = type_index(x, n->link_type, n->link_type_len);
  if (type == NONE) {
    return GDEFSTOR_ERR_INTERNAL;
  }
  for (i = 0; rc == GDEFSTOR_OK && i < x->all[type].n; i++) {
    size_t rec = x->first[type] + i;
    const Snap * s = x->recs[rec].s;
    const GDEFSTOR_Value * near;
    const GDEFSTOR_Value * far;
    int holds = s->revision > 0 && !s->deleted;
    if (holds && n->link_where != NULL) {
      rc = where_holds(x, n->link_where, rec, &holds);
    }
    if (rc != GDEFSTOR_OK || !holds) {
      continue;
    }
    near = row_key(x->plan->types[type], s, n->near_field, n->near_field_len);
    far = row_key(x->plan->types[type], s, n->far_field, n->far_field_len);
    if (near != NULL && far != NULL) {
      rc = index_add(x, ix, near, far, rec);
    }
  }
  return rc;
}

static GDEFSTOR_Result node_index(Nested * x, size_t node, Index ** out) {
  Index * ix = &x->state[node].index;
  GDEFSTOR_Result rc;
  *out = ix;
  if (ix->built) {
    return GDEFSTOR_OK;
  }
  rc = x->q->nodes[node].kind == GDEFSTOR_NESTED_LINK
           ? index_rows(x, node, ix)
           : index_records(x, node, ix);
  if (rc == GDEFSTOR_OK) {
    rc = gdefstor_model_sort(x->alloc, ix->n, entry_cmp, ix, &ix->order);
  }
  if (rc == GDEFSTOR_OK) {
    ix->built = 1;
  }
  return rc;
}

/* The first place in the index order whose key is not below @p key. */
static size_t index_from(const Index * ix, const uint8_t * key, size_t len) {
  size_t lo = 0;
  size_t hi = ix->n;
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    const Entry * e = &ix->v[ix->order[mid]];
    if (bytes_cmp(e->key, e->len, key, len) < 0) {
      lo = mid + 1;
    } else {
      hi = mid;
    }
  }
  return lo;
}

static int key_is(const Index * ix, size_t at, const uint8_t * key,
    size_t len) {
  return at < ix->n && bytes_cmp(ix->v[ix->order[at]].key,
                           ix->v[ix->order[at]].len, key, len) == 0;
}

typedef struct Rows {
  const Nested * x;
  const size_t * v;
} Rows;

/* Records by internal row. */
static int row_cmp(const void * ctx, size_t a, size_t b) {
  const Rows * r = (const Rows *)ctx;
  uint64_t x = r->x->recs[r->v[a]].s->row;
  uint64_t y = r->x->recs[r->v[b]].s->row;
  return x < y ? -1 : (x > y);
}

/* The records of a REVERSE or LINK under record @p rec: each present one once,
 * in the order of the internal row. */
static GDEFSTOR_Result linked(Nested * x, size_t node, size_t rec,
    Insts * out) {
  const Snap * s = x->recs[rec].s;
  int link = x->q->nodes[node].kind == GDEFSTOR_NESTED_LINK;
  Index * ix = NULL;
  IdxList found;
  Rows rows;
  size_t * order = NULL;
  size_t last = NONE;
  size_t at;
  size_t i;
  GDEFSTOR_Result rc = node_index(x, node, &ix);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  memset(&found, 0, sizeof found);
  for (at = index_from(ix, (const uint8_t *)s->pid, s->pid_len);
       rc == GDEFSTOR_OK && key_is(ix, at, (const uint8_t *)s->pid, s->pid_len);
       at++) {
    const Entry * e = &ix->v[ix->order[at]];
    size_t to = link ? find_id(x, e->far, e->far_len) : e->rec;
    if (to != NONE) {
      rc = idx_add(x, &found, to);
    }
  }
  rows.x = x;
  rows.v = found.v;
  if (rc == GDEFSTOR_OK) {
    rc = gdefstor_model_sort(x->alloc, found.n, row_cmp, &rows, &order);
  }
  for (i = 0; rc == GDEFSTOR_OK && i < found.n; i++) {
    size_t to = found.v[order[i]];
    int holds = 0;
    if (to == last) {
      continue;
    }
    last = to;
    rc = present(x, node, to, &holds);
    if (rc == GDEFSTOR_OK && holds) {
      rc = insts_add(x, out, node, to, root_item(x->recs[to].s));
    }
  }
  gcu_allocator_free(x->alloc, order);
  gcu_allocator_free(x->alloc, found.v);
  return rc;
}

/* The one record of a FOLLOW or MATCH under @p from, or a missing one. */
static GDEFSTOR_Result single(Nested * x, const Inst * from, size_t node,
    Insts * out) {
  const GDEFSTOR_NestedNode * n = &x->q->nodes[node];
  size_t to = NONE;
  GDEFSTOR_Result rc = GDEFSTOR_OK;
  if (from->rec != NONE && n->kind == GDEFSTOR_NESTED_FOLLOW) {
    const GDEFSTOR_Value * v = NULL;
    rc = field_at(x, from, n->field, n->field_len, &v, NULL);
    if (rc == GDEFSTOR_OK && v != NULL) {
      size_t rec = find_id(x, v->bytes, v->len);
      int holds = 0;
      if (rec != NONE) {
        rc = present(x, node, rec, &holds);
      }
      if (holds) {
        to = rec;
      }
    }
  } else if (from->rec != NONE) {
    const Snap * s = x->recs[from->rec].s;
    Index * ix = NULL;
    if (s->creator_len != 0) {
      const uint8_t * key = (const uint8_t *)s->creator;
      size_t at;
      uint64_t best = 0;
      rc = node_index(x, node, &ix);
      for (at = rc == GDEFSTOR_OK ? index_from(ix, key, s->creator_len) : 0;
           rc == GDEFSTOR_OK && key_is(ix, at, key, s->creator_len); at++) {
        size_t rec = ix->v[ix->order[at]].rec;
        int holds = 0;
        rc = present(x, node, rec, &holds);
        /* The oldest of several: the lowest internal row. */
        if (holds && (to == NONE || x->recs[rec].s->row < best)) {
          to = rec;
          best = x->recs[rec].s->row;
        }
      }
    }
  }
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  return insts_add(x, out, node, to,
      to == NONE ? NULL : root_item(x->recs[to].s));
}

typedef struct Items {
  const SItem * const * v;
} Items;

/* Stored order, then item id. */
static int item_cmp(const void * ctx, size_t a, size_t b) {
  const Items * l = (const Items *)ctx;
  const SItem * x = l->v[a];
  const SItem * y = l->v[b];
  if (x->order != y->order) {
    return x->order < y->order ? -1 : 1;
  }
  return x->item < y->item ? -1 : (x->item > y->item);
}

/* The items of an ITEMS node under @p from, in stored order. */
static GDEFSTOR_Result items(Nested * x, const Inst * from, size_t node,
    Insts * out) {
  const GDEFSTOR_Type * t;
  const unsigned char * hidden = NULL;
  const SItem ** found = NULL;
  const SItem * holder;
  const View * view;
  size_t nfound = 0;
  size_t capfound = 0;
  size_t * order = NULL;
  Items sorted;
  size_t fi;
  size_t i;
  GDEFSTOR_Result rc;
  if (from->rec == NONE) {
    return GDEFSTOR_OK;
  }
  t = rec_type(x, from->rec);
  fi = list_of(x, node, t);
  if (fi == ABSENT) {
    return GDEFSTOR_OK;
  }
  rc = hidden_of(x, record_node(x, node), from->rec, &hidden);
  if (rc != GDEFSTOR_OK || (hidden != NULL && hidden[fi])) {
    return rc;
  }
  view = &x->recs[from->rec].s->view[VIEW_ORDER];
  holder = item_of(view, t, from->item, t->f[fi].in_group);
  if (holder == NULL) {
    return GDEFSTOR_OK;
  }
  for (i = 0; rc == GDEFSTOR_OK && i < view->nitems; i++) {
    const SItem * it = &view->items[i];
    if (it->group != t->f[fi].group || it->parent != holder->item) {
      continue;
    }
    rc = grow(x->alloc, &found, nfound, &capfound, sizeof *found);
    if (rc == GDEFSTOR_OK) {
      found[nfound++] = it;
    }
  }
  sorted.v = found;
  if (rc == GDEFSTOR_OK) {
    rc = gdefstor_model_sort(x->alloc, nfound, item_cmp, &sorted, &order);
  }
  for (i = 0; rc == GDEFSTOR_OK && i < nfound; i++) {
    Inst in;
    int holds = 0;
    in.node = node;
    in.rec = from->rec;
    in.item = found[order[i]];
    rc = complete(x, &in, &holds);
    if (rc == GDEFSTOR_OK && holds) {
      rc = insts_add(x, out, node, in.rec, in.item);
    }
  }
  gcu_allocator_free(x->alloc, order);
  gcu_allocator_free(x->alloc, (void *)found);
  return rc;
}

/* The instances of node @p node under instance @p from of its parent,
 * appended to @p out: a single node's one (maybe missing), a list's members,
 * not yet trimmed or sorted. */
static GDEFSTOR_Result children(Nested * x, const Inst * from, size_t node,
    Insts * out) {
  switch (x->q->nodes[node].kind) {
  case GDEFSTOR_NESTED_ITEMS:
    return items(x, from, node, out);
  case GDEFSTOR_NESTED_FOLLOW:
  case GDEFSTOR_NESTED_MATCH:
    return single(x, from, node, out);
  default:
    return from->rec == NONE ? GDEFSTOR_OK
                             : linked(x, node, from->rec, out);
  }
}

/* Every instance of node @p node reached from @p scope (its ancestor or
 * itself), appended to @p out. */
static GDEFSTOR_Result reach(Nested * x, const Inst * scope, size_t node,
    Insts * out) {
  Insts above;
  size_t i;
  GDEFSTOR_Result rc;
  if (node == scope->node) {
    return insts_add(x, out, node, scope->rec, scope->item);
  }
  memset(&above, 0, sizeof above);
  rc = reach(x, scope, x->q->nodes[node].parent, &above);
  for (i = 0; rc == GDEFSTOR_OK && i < above.n; i++) {
    rc = children(x, &above.v[i], node, out);
  }
  insts_release(x, &above);
  return rc;
}

/* ---- path predicates ------------------------------------------------------ */

static GDEFSTOR_Value empty_value(int type) {
  GDEFSTOR_Value v;
  memset(&v, 0, sizeof v);
  v.type = type;
  return v;
}

/* The values of one side of a comparison. */
static GDEFSTOR_Result side(Nested * x, const GDEFSTOR_QueryOperand * o,
    const Inst * scope, const Snap * inner, const GDEFSTOR_Type * inner_type,
    Set * out) {
  Insts at;
  size_t i;
  int none = 0;
  GDEFSTOR_Result rc;
  if (o->kind == GDEFSTOR_QUERY_VALUES ||
      (inner != NULL && (o->flags & GDEFSTOR_QUERY_OUTER) == 0)) {
    return operand_set(&x->e, o, inner_type, inner, NULL, out);
  }
  memset(out, 0, sizeof *out);
  memset(&at, 0, sizeof at);
  rc = reach(x, scope, o->node, &at);
  for (i = 0; rc == GDEFSTOR_OK && i < at.n; i++) {
    const GDEFSTOR_Value * v = NULL;
    rc = value_at(x, &at.v[i], o, &v, NULL);
    if (rc != GDEFSTOR_OK) {
      break;
    }
    if (v != NULL) {
      rc = set_add(&x->e, out, v);
    } else {
      none = 1;
    }
  }
  if (rc == GDEFSTOR_OK && none &&
      (o->flags & GDEFSTOR_QUERY_EMPTY_IF_NONE) != 0) {
    /* An instance with no value adds the empty text. */
    out->own = empty_value(GDEFSTOR_FIELD_TEXT);
    rc = set_add(&x->e, out, &out->own);
  }
  insts_release(x, &at);
  return rc;
}

/* Blind equality at some instance of the operand's node. */
static GDEFSTOR_Result path_blind(Nested * x, const GDEFSTOR_QueryNode * n,
    const Inst * scope, int * out) {
  const uint8_t * mac = n->right.texts[0].bytes;
  Insts at;
  size_t i;
  size_t k;
  GDEFSTOR_Result rc;
  *out = 0;
  memset(&at, 0, sizeof at);
  rc = reach(x, scope, n->left.node, &at);
  for (i = 0; rc == GDEFSTOR_OK && !*out && i < at.n; i++) {
    const GDEFSTOR_Value * v = NULL;
    const View * view;
    Found f;
    rc = value_at(x, &at.v[i], &n->left, &v, &f);
    if (rc != GDEFSTOR_OK || v == NULL) {
      continue;
    }
    view = &x->recs[at.v[i].rec].s->view[VIEW_ORDER];
    for (k = 0; k < view->nblinds; k++) {
      const SBlind * b = &view->blinds[k];
      if (b->item == f.item->item && b->from == f.item->from &&
          b->field == f.field->id &&
          memcmp(b->mac, mac, GDEFSTOR_BLIND_MAC_BYTES) == 0) {
        *out = 1;
        break;
      }
    }
  }
  insts_release(x, &at);
  return rc;
}

static GDEFSTOR_Result path_compare(Nested * x, const GDEFSTOR_QueryNode * n,
    const Inst * scope, const Snap * inner, const GDEFSTOR_Type * inner_type,
    int * out) {
  Set l;
  Set r;
  size_t a;
  size_t b;
  int found = 0;
  GDEFSTOR_Result rc;
  memset(&r, 0, sizeof r);
  rc = side(x, &n->left, scope, inner, inner_type, &l);
  if (rc == GDEFSTOR_OK) {
    rc = side(x, &n->right, scope, inner, inner_type, &r);
  }
  if (rc == GDEFSTOR_OK && text_op(n->op)) {
    rc = text_pair(&x->e, n->op, &l, &r, &found);
    *out = found;
  } else if (rc == GDEFSTOR_OK) {
    /* Some pair stands in the relation; != is "no pair is equal". */
    for (a = 0; a < l.n && !found; a++) {
      for (b = 0; b < r.n && !found; b++) {
        found = relation(n->op == GDEFSTOR_QUERY_NE ? GDEFSTOR_QUERY_EQ : n->op,
            gdefstor_model_value_compare(l.v[a], r.v[b]));
      }
    }
    *out = n->op == GDEFSTOR_QUERY_NE ? !found : found;
  }
  set_release(&x->e, &l);
  set_release(&x->e, &r);
  return rc;
}

/* Whether path predicate @p n holds at scope instance @p scope, @p inner the
 * record an enclosing EXISTS looks at. */
static GDEFSTOR_Result path_holds(Nested * x, const GDEFSTOR_QueryNode * n,
    const Inst * scope, const Snap * inner, const GDEFSTOR_Type * inner_type,
    int * out) {
  size_t i;
  GDEFSTOR_Result rc = GDEFSTOR_OK;
  switch (n->op) {
  case GDEFSTOR_QUERY_TRUE:
  case GDEFSTOR_QUERY_FALSE:
    *out = n->op == GDEFSTOR_QUERY_TRUE;
    return GDEFSTOR_OK;
  case GDEFSTOR_QUERY_AND:
  case GDEFSTOR_QUERY_OR: {
    int want = n->op == GDEFSTOR_QUERY_OR;
    *out = !want;
    for (i = 0; rc == GDEFSTOR_OK && i < n->child_count; i++) {
      int r = 0;
      rc = path_holds(x, n->children[i], scope, inner, inner_type, &r);
      if (rc == GDEFSTOR_OK && r == want) {
        *out = want;
        break;
      }
    }
    return rc;
  }
  case GDEFSTOR_QUERY_NOT:
    rc = path_holds(x, n->children[0], scope, inner, inner_type, out);
    *out = !*out;
    return rc;
  case GDEFSTOR_QUERY_EXISTS: {
    size_t type = type_index(x, n->exists_type, n->exists_type_len);
    if (type == NONE) {
      return GDEFSTOR_ERR_INTERNAL;
    }
    *out = 0;
    for (i = 0; rc == GDEFSTOR_OK && !*out && i < x->all[type].n; i++) {
      rc = path_holds(x, n->children[0], scope, &x->all[type].v[i],
          x->plan->types[type], out);
    }
    return rc;
  }
  case GDEFSTOR_QUERY_MISSING: {
    Insts at;
    memset(&at, 0, sizeof at);
    *out = 0;
    rc = reach(x, scope, n->left.node, &at);
    for (i = 0; rc == GDEFSTOR_OK && !*out && i < at.n; i++) {
      const GDEFSTOR_Value * v = NULL;
      rc = value_at(x, &at.v[i], &n->left, &v, NULL);
      *out = v == NULL;
    }
    insts_release(x, &at);
    return rc;
  }
  case GDEFSTOR_QUERY_BLIND:
    if (inner != NULL && (n->left.flags & GDEFSTOR_QUERY_OUTER) == 0) {
      return eval_blind(n, inner_type, inner, out);
    }
    return path_blind(x, n, scope, out);
  default:
    return path_compare(x, n, scope, inner, inner_type, out);
  }
}

/* ---- order ---------------------------------------------------------------- */

typedef struct Sorting {
  const GDEFSTOR_NestedNode * n;
  const GDEFSTOR_Value ** keys; /* [instance * sort_count]; NULL: no value */
} Sorting;

static int key_cmp(const void * ctx, size_t a, size_t b) {
  const Sorting * s = (const Sorting *)ctx;
  size_t count = s->n->sort_count;
  size_t k;
  for (k = 0; k < count; k++) {
    const GDEFSTOR_Value * x = s->keys[a * count + k];
    const GDEFSTOR_Value * y = s->keys[b * count + k];
    /* No value sorts before every value. */
    int c = x == NULL || y == NULL ? (x != NULL) - (y != NULL)
                                   : gdefstor_model_value_compare(x, y);
    if (c != 0) {
      return s->n->sorts[k].descending ? -c : c;
    }
  }
  return 0; /* The sort is stable: the tiebreak is the order gathered. */
}

/* The order of the instances of listed node @p node, whose given order (row,
 * or stored order and item id) is the tiebreak. */
static GDEFSTOR_Result order_of(Nested * x, size_t node, const Insts * in,
    size_t ** out) {
  Sorting s;
  size_t count = x->q->nodes[node].sort_count;
  size_t i;
  size_t k;
  GDEFSTOR_Result rc = GDEFSTOR_OK;
  s.n = &x->q->nodes[node];
  s.keys = NULL;
  if (count > 0 && in->n > 0) {
    s.keys = (const GDEFSTOR_Value **)gdefstor_mem0(x->alloc,
        in->n * count * sizeof *s.keys);
    if (s.keys == NULL) {
      return GDEFSTOR_ERR_OOM;
    }
  }
  for (i = 0; rc == GDEFSTOR_OK && i < in->n; i++) {
    for (k = 0; rc == GDEFSTOR_OK && k < count; k++) {
      const GDEFSTOR_QueryOperand * key = &s.n->sorts[k].key;
      Insts at;
      memset(&at, 0, sizeof at);
      rc = reach(x, &in->v[i], key->node, &at);
      if (rc == GDEFSTOR_OK && at.n > 0) {
        rc = value_at(x, &at.v[0], key, &s.keys[i * count + k], NULL);
      }
      insts_release(x, &at);
    }
  }
  if (rc == GDEFSTOR_OK) {
    rc = gdefstor_model_sort(x->alloc, in->n, key_cmp, &s, out);
  }
  gcu_allocator_free(x->alloc, (void *)s.keys);
  return rc;
}

/* ---- rows ----------------------------------------------------------------- */

/* One column of the row of instance @p row. */
static GDEFSTOR_Result column_value(Nested * x, const Inst * row,
    const GDEFSTOR_NestedColumn * c, GDEFSTOR_ModelNestedValue * out) {
  const GDEFSTOR_QueryOperand * o = &c->operand;
  const GDEFSTOR_Value * v = NULL;
  GDEFSTOR_Value test;
  const char * lang = NULL;
  size_t lang_len = 0;
  Insts at;
  Found f;
  GDEFSTOR_Result rc;
  if (home_of(x, o->node) != row->node) {
    return GDEFSTOR_OK;
  }
  memset(&f, 0, sizeof f);
  memset(&at, 0, sizeof at);
  rc = reach(x, row, o->node, &at);
  if (rc != GDEFSTOR_OK || at.n == 0 || at.v[0].rec == NONE) {
    insts_release(x, &at);
    return rc;
  }
  if (o->kind == 0) {
    size_t node = record_node(x, o->node);
    const GDEFSTOR_NestedTarget * tg = target_of(x, node, at.v[0].rec);
    int holds = 0;
    if (tg == NULL) {
      rc = GDEFSTOR_ERR_INTERNAL;
    } else {
      rc = where_holds(x, c->tests[tg - x->q->nodes[node].targets],
          at.v[0].rec, &holds);
    }
    if (rc == GDEFSTOR_OK) {
      test = empty_value(GDEFSTOR_FIELD_BOOLEAN);
      test.integer = holds;
      v = &test;
    }
  } else {
    rc = value_at(x, &at.v[0], o, &v, &f);
  }
  if (rc == GDEFSTOR_OK && v != NULL && o->kind == GDEFSTOR_QUERY_FIELD) {
    const Snap * s = x->recs[at.v[0].rec].s;
    const GDEFSTOR_Type * t = rec_type(x, at.v[0].rec);
    const SItem * from = NULL;
    if (gdefstor_model_group_localized(t, f.item->group)) {
      /* A list of its language's own: the list's. */
      from = f.item;
    } else if ((f.field->flags & GDEFSTOR_FIELD_TRANSLATABLE) != 0) {
      from = f.item->held[f.column];
    }
    if (from != NULL) {
      lang = from->lang_len != 0 ? from->lang : s->source;
      lang_len = from->lang_len != 0 ? from->lang_len : s->source_len;
    }
  }
  if (rc == GDEFSTOR_OK && v != NULL) {
    rc = gdefstor_model_value_copy(x->alloc, &out->value, v);
  }
  if (rc == GDEFSTOR_OK && lang_len != 0) {
    out->language = gdefstor_dup(x->alloc, lang, lang_len);
    if (out->language == NULL) {
      rc = GDEFSTOR_ERR_OOM;
    } else {
      out->language_len = lang_len;
    }
  }
  insts_release(x, &at);
  return rc;
}

/* The list instances of listed node @p list under listed instance @p up:
 * members that pass the trim. */
static GDEFSTOR_Result list_of_row(Nested * x, const Inst * up, size_t list,
    Insts * out) {
  const GDEFSTOR_NestedNode * n = &x->q->nodes[list];
  Insts parent;
  Insts all;
  size_t i;
  GDEFSTOR_Result rc;
  memset(&parent, 0, sizeof parent);
  memset(&all, 0, sizeof all);
  rc = reach(x, up, n->parent, &parent);
  if (rc == GDEFSTOR_OK && parent.n > 0) {
    rc = children(x, &parent.v[0], list, &all);
  }
  for (i = 0; rc == GDEFSTOR_OK && i < all.n; i++) {
    int holds = 1;
    if (n->trim != NULL) {
      rc = path_holds(x, n->trim, &all.v[i], NULL, NULL, &holds);
    }
    if (rc == GDEFSTOR_OK && holds) {
      rc = insts_add(x, out, list, all.v[i].rec, all.v[i].item);
    }
  }
  insts_release(x, &parent);
  insts_release(x, &all);
  return rc;
}

/* Emit the row of @p in, then everything under it, depth first. @p at is the
 * row's place: its position and pairs. */
static GDEFSTOR_Result emit(Nested * x, const Inst * in,
    const GDEFSTOR_ModelNestedRow * at) {
  GDEFSTOR_ModelNestedHits * out = x->out;
  GDEFSTOR_ModelNestedRow * row;
  size_t list;
  size_t i;
  GDEFSTOR_Result rc;
  if (x->q->row_budget != 0 && out->count >= x->q->row_budget) {
    return GDEFSTOR_ERR_BUDGET;
  }
  rc = grow(x->alloc, &out->rows, out->count, &x->caprows,
      sizeof *out->rows);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  row = &out->rows[out->count];
  *row = *at;
  row->values = NULL;
  if (out->column_count != 0) {
    row->values = (GDEFSTOR_ModelNestedValue *)gdefstor_mem0(x->alloc,
        out->column_count * sizeof *row->values);
    if (row->values == NULL) {
      return GDEFSTOR_ERR_OOM;
    }
  }
  out->count += 1;
  for (i = 0; rc == GDEFSTOR_OK && i < out->column_count; i++) {
    rc = column_value(x, in, &x->q->columns[i], &row->values[i]);
  }
  /* The lists under this row, sibling lists by node index. */
  for (list = in->node + 1; rc == GDEFSTOR_OK && list < x->q->node_count;
       list++) {
    const GDEFSTOR_NestedNode * n = &x->q->nodes[list];
    Insts members;
    size_t * order = NULL;
    size_t keep;
    if (!is_list(x, list) || !is_listed(x, list) ||
        home_of(x, n->parent) != in->node) {
      continue;
    }
    memset(&members, 0, sizeof members);
    rc = list_of_row(x, in, list, &members);
    if (rc == GDEFSTOR_OK) {
      rc = order_of(x, list, &members, &order);
    }
    keep = n->cap != 0 && n->cap < members.n ? (size_t)n->cap : members.n;
    for (i = 0; rc == GDEFSTOR_OK && i < keep; i++) {
      GDEFSTOR_ModelNestedRow under = *at;
      under.node = list;
      under.list_node[under.pair_count] = list;
      under.item[under.pair_count] = i + 1;
      under.pair_count += 1;
      under.list_total = members.n;
      rc = emit(x, &members.v[order[i]], &under);
    }
    gcu_allocator_free(x->alloc, order);
    insts_release(x, &members);
  }
  return rc;
}

/* The base: every present record of its type, sorted and paged. */
static GDEFSTOR_Result run(Nested * x) {
  const GDEFSTOR_NestedNode * base = &x->q->nodes[0];
  size_t type = type_index(x, base->targets[0].type, base->targets[0].type_len);
  Insts matches;
  Rows rows;
  IdxList recs;
  size_t * by_row = NULL;
  size_t * order = NULL;
  size_t first;
  size_t count;
  size_t i;
  GDEFSTOR_Result rc = GDEFSTOR_OK;
  if (type == NONE) {
    return GDEFSTOR_ERR_INTERNAL;
  }
  memset(&matches, 0, sizeof matches);
  memset(&recs, 0, sizeof recs);
  for (i = 0; rc == GDEFSTOR_OK && i < x->all[type].n; i++) {
    rc = idx_add(x, &recs, x->first[type] + i);
  }
  rows.x = x;
  rows.v = recs.v;
  if (rc == GDEFSTOR_OK) {
    rc = gdefstor_model_sort(x->alloc, recs.n, row_cmp, &rows, &by_row);
  }
  for (i = 0; rc == GDEFSTOR_OK && i < recs.n; i++) {
    size_t rec = recs.v[by_row[i]];
    int holds = 0;
    rc = present(x, 0, rec, &holds);
    if (rc == GDEFSTOR_OK && holds) {
      rc = insts_add(x, &matches, 0, rec, root_item(x->recs[rec].s));
    }
  }
  if (rc == GDEFSTOR_OK) {
    rc = order_of(x, 0, &matches, &order);
  }
  if (rc == GDEFSTOR_OK) {
    x->out->total = x->q->skip_total ? 0 : matches.n;
    first = x->q->offset < matches.n ? (size_t)x->q->offset : matches.n;
    count = matches.n - first;
    if (x->q->limit != 0 && x->q->limit < count) {
      count = (size_t)x->q->limit;
    }
    for (i = 0; rc == GDEFSTOR_OK && i < count; i++) {
      GDEFSTOR_ModelNestedRow at;
      memset(&at, 0, sizeof at);
      at.position = i + 1;
      rc = emit(x, &matches.v[order[first + i]], &at);
    }
  }
  gcu_allocator_free(x->alloc, order);
  gcu_allocator_free(x->alloc, by_row);
  gcu_allocator_free(x->alloc, recs.v);
  insts_release(x, &matches);
  return rc;
}

/* ---- reading -------------------------------------------------------------- */

typedef struct Needs {
  int source;
  int blind;
  int who;
} Needs;

static void needs_of(Needs * n, const GDEFSTOR_QueryNode * q) {
  if (q != NULL) {
    n->source |= reads_source(q);
    n->blind |= has_blind_node(q);
    n->who |= reads_who(q);
  }
}

static void needs_operand(Needs * n, const GDEFSTOR_QueryOperand * o) {
  n->who |= o->kind == GDEFSTOR_QUERY_META &&
            o->meta == GDEFSTOR_META_REVISION_WHO;
}

/* What the scan must hand over beyond entities and items. */
static Needs query_needs(const GDEFSTOR_NestedQuery * q) {
  Needs n;
  size_t i;
  size_t k;
  size_t j;
  memset(&n, 0, sizeof n);
  for (i = 0; i < q->node_count; i++) {
    const GDEFSTOR_NestedNode * node = &q->nodes[i];
    /* A link's ends are read in the source language. */
    n.source |= node->kind == GDEFSTOR_NESTED_LINK;
    needs_of(&n, node->require);
    needs_of(&n, node->trim);
    needs_of(&n, node->link_where);
    for (k = 0; k < node->sort_count; k++) {
      needs_operand(&n, &node->sorts[k].key);
    }
    for (k = 0; k < node->target_count; k++) {
      needs_of(&n, node->targets[k].where);
      for (j = 0; j < node->targets[k].condition_count; j++) {
        needs_of(&n, node->targets[k].conditions[j].when);
      }
    }
  }
  for (i = 0; i < q->column_count; i++) {
    needs_operand(&n, &q->columns[i].operand);
    for (k = 0; k < q->columns[i].test_count; k++) {
      needs_of(&n, q->columns[i].tests[k]);
    }
  }
  return n;
}

static int id_cmp(const void * ctx, size_t a, size_t b) {
  const Rec * recs = (const Rec *)ctx;
  return bytes_cmp((const uint8_t *)recs[a].s->pid, recs[a].s->pid_len,
      (const uint8_t *)recs[b].s->pid, recs[b].s->pid_len);
}

static GDEFSTOR_Value ref_value(int type, const char * bytes, size_t len) {
  GDEFSTOR_Value v = empty_value(type);
  v.bytes = (const uint8_t *)bytes;
  v.len = len;
  return v;
}

static void rec_fill(Rec * r, const Snap * s, size_t type,
    const GDEFSTOR_Type * t) {
  r->s = s;
  r->type = type;
  r->entity = ref_value(GDEFSTOR_FIELD_REFERENCE, s->pid, s->pid_len);
  r->name = ref_value(GDEFSTOR_FIELD_TEXT, t->name, t->name_len);
  r->meta[GDEFSTOR_META_PUBLISHED] = empty_value(GDEFSTOR_FIELD_BOOLEAN);
  r->meta[GDEFSTOR_META_PUBLISHED].integer = s->published;
  r->meta[GDEFSTOR_META_DELETED] = empty_value(GDEFSTOR_FIELD_BOOLEAN);
  r->meta[GDEFSTOR_META_DELETED].integer = s->deleted;
  r->meta[GDEFSTOR_META_CREATED] = empty_value(GDEFSTOR_FIELD_DATETIME);
  r->meta[GDEFSTOR_META_CREATED].integer = s->created_ms;
  r->meta[GDEFSTOR_META_REVISION] = empty_value(GDEFSTOR_FIELD_INTEGER);
  r->meta[GDEFSTOR_META_REVISION].integer = (int64_t)s->revision;
  if (s->creator_len != 0) {
    r->meta[GDEFSTOR_META_CREATOR] =
        ref_value(GDEFSTOR_FIELD_REFERENCE, s->creator, s->creator_len);
  }
  if (s->rwho_len != 0) {
    r->meta[GDEFSTOR_META_REVISION_WHO] =
        ref_value(GDEFSTOR_FIELD_REFERENCE, s->rwho, s->rwho_len);
  }
}

/* Read every type the query names, once, and index the records by id. */
static GDEFSTOR_Result read_all(Nested * x) {
  size_t ntypes = x->plan->type_count;
  GDEFSTOR_Query q;
  GDEFSTOR_ModelPlan plan;
  Needs needs = query_needs(x->q);
  size_t i;
  size_t k;
  size_t n = 0;
  GDEFSTOR_Result rc = GDEFSTOR_OK;
  memset(&q, 0, sizeof q);
  q.size = sizeof q;
  q.languages = x->q->languages;
  q.language_count = x->q->language_count;
  memset(&plan, 0, sizeof plan);
  plan.alloc = x->alloc;
  plan.query = &q;
  x->e.plan = &plan;
  x->e.wants_source = needs.source;
  x->e.wants_blind = needs.blind;
  x->e.wants_who = needs.who;
  x->e.keep_held = 1;
  x->all = (Inner *)gdefstor_mem0(x->alloc, ntypes * sizeof *x->all);
  x->first = (size_t *)gdefstor_mem0(x->alloc, ntypes * sizeof *x->first);
  if (x->all == NULL || x->first == NULL) {
    return GDEFSTOR_ERR_OOM;
  }
  for (i = 0; rc == GDEFSTOR_OK && i < ntypes; i++) {
    plan.type = x->plan->types[i];
    rc = scan_type(&x->e, x->plan->types[i], &x->all[i]);
    n += x->all[i].n;
  }
  x->e.plan = NULL;
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  x->recs = (Rec *)gdefstor_mem0(x->alloc, (n + 1) * sizeof *x->recs);
  if (x->recs == NULL) {
    return GDEFSTOR_ERR_OOM;
  }
  for (i = 0; i < ntypes; i++) {
    x->first[i] = x->nrecs;
    for (k = 0; k < x->all[i].n; k++) {
      rec_fill(&x->recs[x->nrecs++], &x->all[i].v[k], i, x->plan->types[i]);
    }
  }
  rc = gdefstor_model_sort(x->alloc, x->nrecs, id_cmp, x->recs, &x->by_id);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  x->state = (NodeState *)gdefstor_mem0(x->alloc,
      x->q->node_count * sizeof *x->state);
  if (x->state == NULL) {
    return GDEFSTOR_ERR_OOM;
  }
  for (i = 0; i < x->q->node_count; i++) {
    if (!is_record(x, i)) {
      continue;
    }
    x->state[i].present =
        (unsigned char *)gdefstor_mem0(x->alloc, x->nrecs + 1);
    x->state[i].hidden = (unsigned char **)gdefstor_mem0(x->alloc,
        (x->nrecs + 1) * sizeof *x->state[i].hidden);
    if (x->state[i].present == NULL || x->state[i].hidden == NULL) {
      return GDEFSTOR_ERR_OOM;
    }
  }
  return GDEFSTOR_OK;
}

static void nested_release(Nested * x) {
  size_t i;
  size_t k;
  while (x->preds != NULL) {
    Pred * p = x->preds;
    x->preds = p->next;
    pred_release(x, p);
  }
  for (i = 0; x->state != NULL && i < x->q->node_count; i++) {
    for (k = 0; x->state[i].hidden != NULL && k < x->nrecs; k++) {
      gcu_allocator_free(x->alloc, x->state[i].hidden[k]);
    }
    gcu_allocator_free(x->alloc, x->state[i].hidden);
    gcu_allocator_free(x->alloc, x->state[i].present);
    gcu_allocator_free(x->alloc, x->state[i].index.v);
    gcu_allocator_free(x->alloc, x->state[i].index.order);
  }
  gcu_allocator_free(x->alloc, x->state);
  gcu_allocator_free(x->alloc, x->by_id);
  gcu_allocator_free(x->alloc, x->recs);
  for (i = 0; x->all != NULL && i < x->plan->type_count; i++) {
    for (k = 0; k < x->all[i].n; k++) {
      snap_release(x->alloc, &x->all[i].v[k]);
    }
    gcu_allocator_free(x->alloc, x->all[i].v);
  }
  gcu_allocator_free(x->alloc, x->all);
  gcu_allocator_free(x->alloc, x->first);
}

GDEFSTOR_Result gdefstor_model_nested_scan(
    const GDEFSTOR_ModelNestedPlan * plan, GDEFSTOR_ModelScanFn scan,
    void * scan_ctx, GDEFSTOR_ModelNestedHits * out) {
  Nested x;
  GDEFSTOR_Result rc;
  if (plan == NULL || plan->query == NULL || plan->types == NULL ||
      plan->type_count == 0 || scan == NULL || out == NULL) {
    return GDEFSTOR_ERR_INVALID;
  }
  memset(&x, 0, sizeof x);
  memset(out, 0, sizeof *out);
  x.plan = plan;
  x.q = plan->query;
  x.alloc = gdefstor_alloc(plan->alloc);
  x.out = out;
  x.e.alloc = x.alloc;
  x.e.scan = scan;
  x.e.scan_ctx = scan_ctx;
  out->column_count = x.q->column_count;
  rc = read_all(&x);
  if (rc == GDEFSTOR_OK) {
    rc = run(&x);
  }
  if (rc != GDEFSTOR_OK) {
    gdefstor_model_nested_hits_release(x.alloc, out);
  }
  nested_release(&x);
  return rc;
}
