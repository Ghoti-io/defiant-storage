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
 * The query form over entities (query.h, "Over entities"): checking a query
 * against the declarations, and the reference engine every backend's answer
 * must equal (gdefstor_model_scan()).
 */

#include "model_engine.h"

#include <ghoti.io/cutil/allocator.h>
#include <string.h>

/* ---- checking ------------------------------------------------------------ */

/* The type an operand has: a GDEFSTOR_FieldType, and a decimal's scale. A
 * constant list with no values has type 0 and matches any type. A decimal
 * constant has scale -1: it takes the other side's. */


void check_release(Check * c) {
  size_t i;
  for (i = 0; i < c->nexists; i++) {
    gdefstor_type_free((GDEFSTOR_Type *)c->exists[i]);
  }
  gcu_allocator_free(c->store->alloc, (void *)c->exists);
  c->exists = NULL;
  c->nexists = 0;
}

/* The scalar field an operand path names, for a filter or a sort. */
static GDEFSTOR_Result resolve_field(const GDEFSTOR_Type * t,
    const GDEFSTOR_QueryOperand * o, size_t * out) {
  size_t fi;
  const GDEFSTOR_MField * f;
  if (o->field == NULL || o->field_len == 0 ||
      gdefstor_type_find(t, o->field, o->field_len, &fi) != GDEFSTOR_OK) {
    return GDEFSTOR_ERR_INVALID;
  }
  f = &t->f[fi];
  /* A personal value is ciphertext: only a blind index could match it. */
  if (f->type == GDEFSTOR_FIELD_GROUP || f->eff_retired ||
      (f->flags & GDEFSTOR_FIELD_PERSONAL) != 0) {
    return GDEFSTOR_ERR_INVALID;
  }
  *out = fi;
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result check_values(const GDEFSTOR_QueryOperand * o,
    Class * out) {
  size_t i;
  int type = 0;
  if (o->value_count > GDEFSTOR_QUERY_MAX_TEXTS) {
    return GDEFSTOR_ERR_LIMIT;
  }
  if (o->values == NULL && o->value_count != 0) {
    return GDEFSTOR_ERR_INVALID;
  }
  for (i = 0; i < o->value_count; i++) {
    const GDEFSTOR_Value * v = &o->values[i];
    if (v->type < GDEFSTOR_FIELD_TEXT || v->type >= GDEFSTOR_FIELD_GROUP ||
        (type != 0 && v->type != type) || v->subject_len != 0 ||
        (v->bytes == NULL && v->len != 0)) {
      return GDEFSTOR_ERR_INVALID;
    }
    type = v->type;
    if (v->len > GDEFSTOR_QUERY_MAX_TEXT_BYTES) {
      return GDEFSTOR_ERR_LIMIT;
    }
    if ((v->type == GDEFSTOR_FIELD_TEXT &&
            !gdefstor_model_utf8_ok(v->bytes, v->len)) ||
        (v->type == GDEFSTOR_FIELD_FLOAT &&
            !(v->real == v->real && v->real - v->real == 0.0)) ||
        (v->type == GDEFSTOR_FIELD_BOOLEAN && v->integer != 0 &&
            v->integer != 1)) {
      return GDEFSTOR_ERR_INVALID;
    }
  }
  out->type = type;
  out->scale = type == GDEFSTOR_FIELD_DECIMAL ? -1 : 0;
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result operand_class(const GDEFSTOR_QueryOperand * o,
    const GDEFSTOR_Type * t, int outer, Class * out) {
  switch (o->kind) {
  case GDEFSTOR_QUERY_FIELD: {
    size_t fi;
    GDEFSTOR_Result rc = resolve_field(t, o, &fi);
    if (rc != GDEFSTOR_OK) {
      return rc;
    }
    out->type = t->f[fi].type;
    out->scale = t->f[fi].scale;
    return GDEFSTOR_OK;
  }
  case GDEFSTOR_QUERY_VALUES:
    if (outer) {
      return GDEFSTOR_ERR_INVALID;
    }
    return check_values(o, out);
  case GDEFSTOR_QUERY_META:
    out->scale = 0;
    switch (o->meta) {
    case GDEFSTOR_META_PUBLISHED:
    case GDEFSTOR_META_DELETED:
      out->type = GDEFSTOR_FIELD_BOOLEAN;
      return GDEFSTOR_OK;
    case GDEFSTOR_META_CREATOR:
      out->type = GDEFSTOR_FIELD_REFERENCE;
      return GDEFSTOR_OK;
    case GDEFSTOR_META_CREATED:
      out->type = GDEFSTOR_FIELD_DATETIME;
      return GDEFSTOR_OK;
    case GDEFSTOR_META_REVISION:
      out->type = GDEFSTOR_FIELD_INTEGER;
      return GDEFSTOR_OK;
    case GDEFSTOR_META_REVISION_WHO:
      out->type = GDEFSTOR_FIELD_REFERENCE;
      return GDEFSTOR_OK;
    default:
      return GDEFSTOR_ERR_INVALID;
    }
  case GDEFSTOR_QUERY_ENTITY:
    out->type = GDEFSTOR_FIELD_REFERENCE;
    out->scale = 0;
    return GDEFSTOR_OK;
  default:
    /* A CONST is a blind MAC's alone (BLIND); nothing else is an operand. */
    return GDEFSTOR_ERR_INVALID;
  }
}

/* An operand of a comparison: its type, with the flags of "Over entities"
 * (query.h). EMPTY_IF_NONE reads a text or reference field with no value as
 * the single empty text; AS_TEXT makes a reference operand a text one. */
GDEFSTOR_Result check_operand(const Check * c,
    const GDEFSTOR_QueryOperand * o, const GDEFSTOR_Type * here,
    int in_exists, Class * out) {
  int outer = (o->flags & GDEFSTOR_QUERY_OUTER) != 0;
  const GDEFSTOR_Type * t = outer ? c->outer : here;
  GDEFSTOR_Result rc;
  if (o->node != 0 ||
      (o->flags & ~(GDEFSTOR_QUERY_OUTER | GDEFSTOR_QUERY_EMPTY_IF_NONE |
           GDEFSTOR_QUERY_AS_TEXT | GDEFSTOR_QUERY_SOURCE)) != 0 ||
      (outer && !in_exists) ||
      ((o->flags & GDEFSTOR_QUERY_SOURCE) != 0 &&
          o->kind != GDEFSTOR_QUERY_FIELD)) {
    return GDEFSTOR_ERR_INVALID;
  }
  rc = operand_class(o, t, outer, out);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  if ((o->flags & GDEFSTOR_QUERY_EMPTY_IF_NONE) != 0 &&
      (o->kind != GDEFSTOR_QUERY_FIELD ||
          (out->type != GDEFSTOR_FIELD_TEXT &&
              out->type != GDEFSTOR_FIELD_REFERENCE))) {
    return GDEFSTOR_ERR_INVALID;
  }
  if ((o->flags & GDEFSTOR_QUERY_AS_TEXT) != 0) {
    if (o->kind == GDEFSTOR_QUERY_VALUES ||
        out->type != GDEFSTOR_FIELD_REFERENCE) {
      return GDEFSTOR_ERR_INVALID;
    }
    out->type = GDEFSTOR_FIELD_TEXT;
  }
  return GDEFSTOR_OK;
}

int ordered_type(int type) {
  return type == 0 || type == GDEFSTOR_FIELD_INTEGER ||
         type == GDEFSTOR_FIELD_DECIMAL || type == GDEFSTOR_FIELD_FLOAT ||
         type == GDEFSTOR_FIELD_DATE || type == GDEFSTOR_FIELD_DATETIME;
}

int same_class(const Class * a, const Class * b) {
  if (a->type == 0 || b->type == 0) {
    return 1;
  }
  if (a->type != b->type) {
    return 0;
  }
  return a->type != GDEFSTOR_FIELD_DECIMAL || a->scale < 0 || b->scale < 0 ||
         a->scale == b->scale;
}

int text_op(int op) {
  return op == GDEFSTOR_QUERY_CONTAINS || op == GDEFSTOR_QUERY_STARTS_WITH;
}

GDEFSTOR_Result check_node(Check * c, const GDEFSTOR_QueryNode * n,
    const GDEFSTOR_Type * here, size_t depth, int in_exists) {
  size_t i;
  GDEFSTOR_Result rc;
  if (n == NULL) {
    return GDEFSTOR_ERR_INVALID;
  }
  if (depth > GDEFSTOR_QUERY_MAX_DEPTH) {
    return GDEFSTOR_ERR_LIMIT;
  }
  c->nodes += 1;
  if (c->nodes > GDEFSTOR_QUERY_MAX_NODES) {
    return GDEFSTOR_ERR_LIMIT;
  }
  switch (n->op) {
  case GDEFSTOR_QUERY_TRUE:
  case GDEFSTOR_QUERY_FALSE:
    return n->child_count == 0 ? GDEFSTOR_OK : GDEFSTOR_ERR_INVALID;
  case GDEFSTOR_QUERY_AND:
  case GDEFSTOR_QUERY_OR:
  case GDEFSTOR_QUERY_NOT:
    if ((n->op == GDEFSTOR_QUERY_NOT && n->child_count != 1) ||
        (n->child_count > 0 && n->children == NULL)) {
      return GDEFSTOR_ERR_INVALID;
    }
    if (n->child_count > GDEFSTOR_QUERY_MAX_NODES) {
      return GDEFSTOR_ERR_LIMIT;
    }
    for (i = 0; i < n->child_count; i++) {
      rc = check_node(c, n->children[i], here, depth + 1, in_exists);
      if (rc != GDEFSTOR_OK) {
        return rc;
      }
    }
    return GDEFSTOR_OK;
  case GDEFSTOR_QUERY_EXISTS: {
    GDEFSTOR_Type * inner = NULL;
    if (in_exists || n->child_count != 1 || n->children == NULL ||
        n->exists_type == NULL) {
      return GDEFSTOR_ERR_INVALID;
    }
    rc = gdefstor_model_type_load(c->store, c->txn, c->tenant, c->tenant_len,
        n->exists_type, n->exists_type_len, &inner);
    if (rc != GDEFSTOR_OK) {
      return rc;
    }
    if (c->nexists == c->cap) {
      size_t grown = c->cap == 0 ? 4 : c->cap * 2;
      const GDEFSTOR_Type ** next = (const GDEFSTOR_Type **)
          gcu_allocator_realloc(c->store->alloc, (void *)c->exists,
              grown * sizeof *next);
      if (next == NULL) {
        gdefstor_type_free(inner);
        return GDEFSTOR_ERR_OOM;
      }
      c->exists = next;
      c->cap = grown;
    }
    c->exists[c->nexists] = inner;
    c->nexists += 1;
    return check_node(c, n->children[0], inner, depth + 1, 1);
  }
  case GDEFSTOR_QUERY_EQ:
  case GDEFSTOR_QUERY_NE:
  case GDEFSTOR_QUERY_IN:
  case GDEFSTOR_QUERY_LT:
  case GDEFSTOR_QUERY_LE:
  case GDEFSTOR_QUERY_GT:
  case GDEFSTOR_QUERY_GE:
  case GDEFSTOR_QUERY_CONTAINS:
  case GDEFSTOR_QUERY_STARTS_WITH: {
    Class l;
    Class r;
    if (n->child_count != 0) {
      return GDEFSTOR_ERR_INVALID;
    }
    if (n->op == GDEFSTOR_QUERY_IN && n->right.kind != GDEFSTOR_QUERY_VALUES) {
      return GDEFSTOR_ERR_INVALID;
    }
    rc = check_operand(c, &n->left, here, in_exists, &l);
    if (rc == GDEFSTOR_OK) {
      rc = check_operand(c, &n->right, here, in_exists, &r);
    }
    if (rc != GDEFSTOR_OK) {
      return rc;
    }
    if (!same_class(&l, &r)) {
      return GDEFSTOR_ERR_INVALID;
    }
    /* A text predicate reads texts, and no reference read as one. */
    if (text_op(n->op) &&
        (((n->left.flags | n->right.flags) & GDEFSTOR_QUERY_AS_TEXT) != 0 ||
            (l.type != 0 && l.type != GDEFSTOR_FIELD_TEXT) ||
            (r.type != 0 && r.type != GDEFSTOR_FIELD_TEXT))) {
      return GDEFSTOR_ERR_INVALID;
    }
    if (n->op >= GDEFSTOR_QUERY_LT && n->op <= GDEFSTOR_QUERY_GE &&
        (!ordered_type(l.type) || !ordered_type(r.type))) {
      return GDEFSTOR_ERR_INVALID;
    }
    return GDEFSTOR_OK;
  }
  case GDEFSTOR_QUERY_BLIND: {
    /* Blind-index equality: a personal field of the entity this node is
     * decided on, and one MAC. */
    const GDEFSTOR_QueryOperand * l = &n->left;
    const GDEFSTOR_QueryOperand * r = &n->right;
    const GDEFSTOR_MField * f;
    size_t fi;
    if (n->child_count != 0 || l->kind != GDEFSTOR_QUERY_FIELD ||
        l->node != 0 || r->node != 0 ||
        (l->flags & ~GDEFSTOR_QUERY_SOURCE) != 0 || r->kind != GDEFSTOR_QUERY_CONST || r->flags != 0 ||
        r->text_count != 1 || r->texts == NULL || r->texts[0].bytes == NULL ||
        r->texts[0].len != GDEFSTOR_BLIND_MAC_BYTES || l->field == NULL ||
        l->field_len == 0 ||
        gdefstor_type_find(here, l->field, l->field_len, &fi) != GDEFSTOR_OK) {
      return GDEFSTOR_ERR_INVALID;
    }
    f = &here->f[fi];
    if (f->type == GDEFSTOR_FIELD_GROUP || f->eff_retired ||
        (f->flags & GDEFSTOR_FIELD_PERSONAL) == 0) {
      return GDEFSTOR_ERR_INVALID;
    }
    return gdefstor_model_has_blind(c->store) ? GDEFSTOR_OK
                                              : GDEFSTOR_ERR_UNSUPPORTED;
  }
  default:
    return GDEFSTOR_ERR_INVALID;
  }
}

static GDEFSTOR_Result check_sort(const Check * c, const GDEFSTOR_QuerySort * s) {
  const GDEFSTOR_QueryOperand * o = &s->key;
  Class k;
  if (o->node != 0 ||
      (o->flags & ~(GDEFSTOR_QUERY_EMPTY_IF_NONE | GDEFSTOR_QUERY_FIRST)) !=
          0) {
    return GDEFSTOR_ERR_INVALID;
  }
  if (o->kind == GDEFSTOR_QUERY_FIELD) {
    size_t fi;
    int first = (o->flags & GDEFSTOR_QUERY_FIRST) != 0;
    const GDEFSTOR_MField * f;
    GDEFSTOR_Result rc = resolve_field(c->outer, o, &fi);
    if (rc != GDEFSTOR_OK) {
      return rc;
    }
    f = &c->outer->f[fi];
    /* One value per entity: a single field of the root group, or with
     * FIRST a multiple one's first item. */
    if (f->parent != GDEFSTOR_NONE ||
        ((f->flags & GDEFSTOR_FIELD_MULTIPLE) != 0) != first) {
      return GDEFSTOR_ERR_INVALID;
    }
    if ((o->flags & GDEFSTOR_QUERY_EMPTY_IF_NONE) != 0 &&
        f->type != GDEFSTOR_FIELD_TEXT && f->type != GDEFSTOR_FIELD_REFERENCE) {
      return GDEFSTOR_ERR_INVALID;
    }
    return GDEFSTOR_OK;
  }
  if (o->flags != 0) {
    return GDEFSTOR_ERR_INVALID;
  }
  if (o->kind != GDEFSTOR_QUERY_META && o->kind != GDEFSTOR_QUERY_ENTITY) {
    return GDEFSTOR_ERR_INVALID;
  }
  return check_operand(c, o, c->outer, 0, &k);
}

/* ---- the entry points ---------------------------------------------------- */

static GDEFSTOR_Result run(GDEFSTOR_Store * store, const char * tenant,
    size_t tenant_len, const char * type, size_t type_len,
    const GDEFSTOR_Query * q, int count_only, GDEFSTOR_ModelHits * hits) {
  Check c;
  GDEFSTOR_Type * outer = NULL;
  GDEFSTOR_ModelPlan plan;
  size_t i;
  GDEFSTOR_Result rc = gdefstor_model_ready(store);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  if (!gdefstor_span_ok(tenant, tenant_len, store->limits.max_tenant_bytes)) {
    return GDEFSTOR_ERR_INVALID;
  }
  if (q->sort_count > GDEFSTOR_QUERY_MAX_SORTS) {
    return GDEFSTOR_ERR_LIMIT;
  }
  if (q->language_count > GDEFSTOR_QUERY_MAX_LANGUAGES) {
    return GDEFSTOR_ERR_LIMIT;
  }
  if ((q->sorts == NULL && q->sort_count != 0) ||
      (q->languages == NULL && q->language_count != 0)) {
    return GDEFSTOR_ERR_INVALID;
  }
  for (i = 0; i < q->language_count; i++) {
    if (!gdefstor_model_lang_ok(q->languages[i].tag, q->languages[i].len)) {
      return GDEFSTOR_ERR_INVALID;
    }
  }
  rc = gdefstor_model_type_load(store, NULL, tenant, tenant_len, type,
      type_len, &outer);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  memset(&c, 0, sizeof c);
  c.store = store;
  c.tenant = tenant;
  c.tenant_len = tenant_len;
  c.outer = outer;
  if (q->where != NULL) {
    rc = check_node(&c, q->where, outer, 1, 0);
  }
  for (i = 0; rc == GDEFSTOR_OK && i < q->sort_count; i++) {
    rc = check_sort(&c, &q->sorts[i]);
  }
  if (rc == GDEFSTOR_OK) {
    memset(&plan, 0, sizeof plan);
    plan.alloc = store->alloc;
    plan.type = outer;
    plan.query = q;
    plan.exists_types = c.exists;
    plan.exists_count = c.nexists;
    plan.count_only = count_only;
    plan.limit = q->limit == 0 ? UINT64_MAX
                 : (q->limit > GDEFSTOR_QUERY_LIMIT_MAX ? GDEFSTOR_QUERY_LIMIT_MAX
                                                        : q->limit);
    memset(hits, 0, sizeof *hits);
    rc = store->model.query(store->model.ctx, tenant, tenant_len, &plan, hits);
    if (rc == GDEFSTOR_OK &&
        ((hits->count > 0 && (hits->rows == NULL || hits->public_ids == NULL ||
                                 hits->public_id_lens == NULL)) ||
            hits->count > plan.limit || (count_only && hits->count != 0))) {
      rc = GDEFSTOR_ERR_INTERNAL;
    }
    if (rc != GDEFSTOR_OK) {
      gdefstor_model_hits_release(store->alloc, hits);
    }
  }
  check_release(&c);
  gdefstor_type_free(outer);
  return rc;
}

GDEFSTOR_Result gdefstor_entity_query(GDEFSTOR_Store * store,
    const char * tenant, size_t tenant_len, const char * type, size_t type_len,
    const GDEFSTOR_Query * query, GDEFSTOR_QueryResult ** out_result) {
  GDEFSTOR_ModelHits hits;
  GDEFSTOR_Result rc;
  if (store == NULL || query == NULL || out_result == NULL ||
      query->size != sizeof(GDEFSTOR_Query)) {
    return GDEFSTOR_ERR_INVALID;
  }
  rc = run(store, tenant, tenant_len, type, type_len, query, 0, &hits);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  rc = gdefstor_query_result_adopt(store->alloc, &hits, out_result);
  gdefstor_model_hits_release(store->alloc, &hits);
  return rc;
}

GDEFSTOR_Result gdefstor_entity_count(GDEFSTOR_Store * store,
    const char * tenant, size_t tenant_len, const char * type, size_t type_len,
    const GDEFSTOR_QueryLanguage * languages, size_t language_count,
    const GDEFSTOR_QueryNode * where, uint64_t * out_count) {
  GDEFSTOR_Query q;
  GDEFSTOR_ModelHits hits;
  GDEFSTOR_Result rc;
  if (store == NULL || out_count == NULL) {
    return GDEFSTOR_ERR_INVALID;
  }
  memset(&q, 0, sizeof q);
  q.size = sizeof q;
  q.where = where;
  q.languages = languages;
  q.language_count = language_count;
  rc = run(store, tenant, tenant_len, type, type_len, &q, 1, &hits);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  *out_count = hits.total;
  gdefstor_model_hits_release(store->alloc, &hits);
  return GDEFSTOR_OK;
}

void gdefstor_model_hits_release(const GDEFSTOR_Allocator * alloc,
    GDEFSTOR_ModelHits * hits) {
  size_t i;
  if (hits == NULL) {
    return;
  }
  for (i = 0; i < hits->count; i++) {
    if (hits->public_ids != NULL) {
      gcu_allocator_free(alloc, hits->public_ids[i]);
    }
  }
  gcu_allocator_free(alloc, hits->rows);
  gcu_allocator_free(alloc, hits->public_ids);
  gcu_allocator_free(alloc, hits->public_id_lens);
  memset(hits, 0, sizeof *hits);
}

/* ---- the reference engine ------------------------------------------------ */

static void view_release(const GDEFSTOR_Allocator * alloc, View * v) {
  size_t i;
  for (i = 0; i < v->nitems; i++) {
    gcu_allocator_free(alloc, v->items[i].vals);
    gcu_allocator_free(alloc, (void *)v->items[i].held);
  }
  gcu_allocator_free(alloc, v->items);
  gcu_allocator_free(alloc, v->blinds);
  memset(v, 0, sizeof *v);
}

void snap_release(const GDEFSTOR_Allocator * alloc, Snap * s) {
  size_t i;
  size_t k;
  for (i = 0; i < VIEWS; i++) {
    view_release(alloc, &s->view[i]);
  }
  for (i = 0; i < s->nitems; i++) {
    for (k = 0; k < s->items[i].nvals; k++) {
      gdefstor_model_value_clear(alloc, &s->items[i].vals[k]);
    }
    gcu_allocator_free(alloc, s->items[i].vals);
  }
  gcu_allocator_free(alloc, s->items);
  gcu_allocator_free(alloc, s->blinds);
  gcu_allocator_free(alloc, s->pid);
  gcu_allocator_free(alloc, s->creator);
  gcu_allocator_free(alloc, s->rwho);
  memset(s, 0, sizeof *s);
}


GDEFSTOR_Result set_add(Engine * e, Set * s, const GDEFSTOR_Value * v) {
  if (s->n == s->cap) {
    size_t grown = s->cap == 0 ? 8 : s->cap * 2;
    const GDEFSTOR_Value ** next = (const GDEFSTOR_Value **)
        gcu_allocator_realloc(e->alloc, (void *)s->v, grown * sizeof *next);
    if (next == NULL) {
      return GDEFSTOR_ERR_OOM;
    }
    s->v = next;
    s->cap = grown;
  }
  s->v[s->n] = v;
  s->n += 1;
  return GDEFSTOR_OK;
}

void set_release(Engine * e, Set * s) {
  gcu_allocator_free(e->alloc, (void *)s->v);
  memset(s, 0, sizeof *s);
}

/* The values an operand has on @p snap (or on @p outer for an OUTER one). */
GDEFSTOR_Result operand_set(Engine * e, const GDEFSTOR_QueryOperand * o,
    const GDEFSTOR_Type * here, const Snap * snap, const Snap * outer,
    Set * out) {
  const Snap * s = snap;
  const GDEFSTOR_Type * t = here;
  const View * view;
  size_t i;
  memset(out, 0, sizeof *out);
  if ((o->flags & GDEFSTOR_QUERY_OUTER) != 0) {
    s = outer;
    t = e->plan->type;
  }
  /* A VALUES operand is read with no record, so before any view of one. */
  if (o->kind == GDEFSTOR_QUERY_VALUES) {
    for (i = 0; i < o->value_count; i++) {
      GDEFSTOR_Result rc = set_add(e, out, &o->values[i]);
      if (rc != GDEFSTOR_OK) {
        return rc;
      }
    }
    return GDEFSTOR_OK;
  }
  view = &s->view[(o->flags & GDEFSTOR_QUERY_SOURCE) != 0 ? VIEW_SOURCE
                                                          : VIEW_ORDER];
  switch (o->kind) {
  case GDEFSTOR_QUERY_FIELD: {
    size_t fi;
    uint32_t group;
    uint32_t col;
    if (gdefstor_type_find(t, o->field, o->field_len, &fi) != GDEFSTOR_OK) {
      return GDEFSTOR_ERR_INTERNAL;
    }
    if ((t->f[fi].flags & GDEFSTOR_FIELD_MULTIPLE) != 0) {
      group = t->f[fi].group;
      col = 0;
    } else {
      group = t->f[fi].in_group;
      col = t->f[fi].column;
    }
    /* Every current item of the field's group is on the path: some item. */
    for (i = 0; i < view->nitems; i++) {
      const SItem * it = &view->items[i];
      if (it->group == group && col < it->nvals && it->vals[col].type != 0) {
        GDEFSTOR_Result rc = set_add(e, out, &it->vals[col]);
        if (rc != GDEFSTOR_OK) {
          return rc;
        }
      }
    }
    if (out->n == 0 && (o->flags & GDEFSTOR_QUERY_EMPTY_IF_NONE) != 0) {
      /* No value reads as the single empty text. */
      out->own.type = t->f[fi].type;
      out->own.bytes = NULL;
      out->own.len = 0;
      return set_add(e, out, &out->own);
    }
    return GDEFSTOR_OK;
  }
  case GDEFSTOR_QUERY_ENTITY:
    out->own.type = GDEFSTOR_FIELD_REFERENCE;
    out->own.bytes = (const uint8_t *)s->pid;
    out->own.len = s->pid_len;
    return set_add(e, out, &out->own);
  case GDEFSTOR_QUERY_META:
    switch (o->meta) {
    case GDEFSTOR_META_PUBLISHED:
      out->own.type = GDEFSTOR_FIELD_BOOLEAN;
      out->own.integer = s->published;
      break;
    case GDEFSTOR_META_DELETED:
      out->own.type = GDEFSTOR_FIELD_BOOLEAN;
      out->own.integer = s->deleted;
      break;
    case GDEFSTOR_META_CREATOR:
      if (s->creator_len == 0) {
        return GDEFSTOR_OK;
      }
      out->own.type = GDEFSTOR_FIELD_REFERENCE;
      out->own.bytes = (const uint8_t *)s->creator;
      out->own.len = s->creator_len;
      break;
    case GDEFSTOR_META_CREATED:
      out->own.type = GDEFSTOR_FIELD_DATETIME;
      out->own.integer = s->created_ms;
      break;
    case GDEFSTOR_META_REVISION:
      out->own.type = GDEFSTOR_FIELD_INTEGER;
      out->own.integer = (int64_t)s->revision;
      break;
    case GDEFSTOR_META_REVISION_WHO:
      /* None for no revision and for the system's (an empty who). */
      if (s->rwho_len == 0) {
        return GDEFSTOR_OK;
      }
      out->own.type = GDEFSTOR_FIELD_REFERENCE;
      out->own.bytes = (const uint8_t *)s->rwho;
      out->own.len = s->rwho_len;
      break;
    default:
      return GDEFSTOR_ERR_INTERNAL;
    }
    return set_add(e, out, &out->own);
  default:
    return GDEFSTOR_ERR_INTERNAL;
  }
}

int relation(int op, int c) {
  switch (op) {
  case GDEFSTOR_QUERY_LT:
    return c < 0;
  case GDEFSTOR_QUERY_LE:
    return c <= 0;
  case GDEFSTOR_QUERY_GT:
    return c > 0;
  case GDEFSTOR_QUERY_GE:
    return c >= 0;
  default:
    return c == 0;
  }
}

/* Whether some value of @p l holds (or begins with) some value of @p r, both
 * folded; each needle once. */
GDEFSTOR_Result text_pair(Engine * e, int op, const Set * l,
    const Set * r, int * out) {
  size_t a;
  size_t b;
  GDEFSTOR_Result rc = GDEFSTOR_OK;
  *out = 0;
  for (b = 0; rc == GDEFSTOR_OK && b < r->n && !*out; b++) {
    uint8_t * needle = NULL;
    size_t needle_len = 0;
    rc = gdefstor_text_fold(e->alloc, r->v[b]->bytes, r->v[b]->len, &needle,
        &needle_len);
    for (a = 0; rc == GDEFSTOR_OK && a < l->n && !*out; a++) {
      uint8_t * hay = NULL;
      size_t hay_len = 0;
      rc = gdefstor_text_fold(e->alloc, l->v[a]->bytes, l->v[a]->len, &hay,
          &hay_len);
      if (rc == GDEFSTOR_OK) {
        *out = gdefstor_text_holds(op, hay, hay_len, needle, needle_len);
      }
      gcu_allocator_free(e->alloc, hay);
    }
    gcu_allocator_free(e->alloc, needle);
  }
  return rc;
}

/* Blind equality: some current item of the field's group has a value whose
 * version (the item and its valid_from) has a blind row of this field with
 * this MAC. A blind row of an older version of the item does not count. */
GDEFSTOR_Result eval_blind(const GDEFSTOR_QueryNode * n,
    const GDEFSTOR_Type * here, const Snap * snap, int * out) {
  const uint8_t * mac = n->right.texts[0].bytes;
  const View * view = &snap->view[(n->left.flags & GDEFSTOR_QUERY_SOURCE) != 0
                                      ? VIEW_SOURCE
                                      : VIEW_ORDER];
  const GDEFSTOR_MField * f;
  uint32_t group;
  uint32_t col;
  size_t fi;
  size_t i;
  size_t k;
  *out = 0;
  if (gdefstor_type_find(here, n->left.field, n->left.field_len, &fi) !=
      GDEFSTOR_OK) {
    return GDEFSTOR_ERR_INTERNAL;
  }
  f = &here->f[fi];
  if ((f->flags & GDEFSTOR_FIELD_MULTIPLE) != 0) {
    group = f->group;
    col = 0;
  } else {
    group = f->in_group;
    col = f->column;
  }
  for (i = 0; i < view->nitems && !*out; i++) {
    const SItem * it = &view->items[i];
    if (it->group != group || col >= it->nvals || it->vals[col].type == 0) {
      continue;
    }
    for (k = 0; k < view->nblinds; k++) {
      const SBlind * b = &view->blinds[k];
      if (b->item == it->item && b->from == it->from && b->field == f->id &&
          memcmp(b->mac, mac, GDEFSTOR_BLIND_MAC_BYTES) == 0) {
        *out = 1;
        break;
      }
    }
  }
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result eval_exists(Engine * e, const GDEFSTOR_QueryNode * n,
    const Snap * snap, int * out) {
  size_t k = e->exists_at;
  const Inner * in = &e->inner[k];
  const GDEFSTOR_Type * t = e->plan->exists_types[k];
  size_t i;
  *out = 0;
  e->exists_at += 1;
  for (i = 0; i < in->n; i++) {
    int holds = 0;
    GDEFSTOR_Result rc;
    rc = eval(e, n->children[0], t, &in->v[i], snap, &holds);
    if (rc != GDEFSTOR_OK) {
      return rc;
    }
    if (holds) {
      *out = 1;
      return GDEFSTOR_OK;
    }
  }
  return GDEFSTOR_OK;
}

/* Count the EXISTS nodes under @p n, to keep exists_at depth first when a
 * branch is not evaluated. */
static size_t exists_below(const GDEFSTOR_QueryNode * n) {
  size_t i;
  size_t c = n->op == GDEFSTOR_QUERY_EXISTS ? 1 : 0;
  for (i = 0; i < n->child_count; i++) {
    c += exists_below(n->children[i]);
  }
  return c;
}

GDEFSTOR_Result eval(Engine * e, const GDEFSTOR_QueryNode * n,
    const GDEFSTOR_Type * here, const Snap * snap, const Snap * outer,
    int * out) {
  size_t i;
  GDEFSTOR_Result rc;
  switch (n->op) {
  case GDEFSTOR_QUERY_TRUE:
    *out = 1;
    return GDEFSTOR_OK;
  case GDEFSTOR_QUERY_FALSE:
    *out = 0;
    return GDEFSTOR_OK;
  case GDEFSTOR_QUERY_AND:
    for (i = 0; i < n->child_count; i++) {
      int r = 0;
      rc = eval(e, n->children[i], here, snap, outer, &r);
      if (rc != GDEFSTOR_OK) {
        return rc;
      }
      if (!r) {
        size_t j;
        for (j = i + 1; j < n->child_count; j++) {
          e->exists_at += exists_below(n->children[j]);
        }
        *out = 0;
        return GDEFSTOR_OK;
      }
    }
    *out = 1;
    return GDEFSTOR_OK;
  case GDEFSTOR_QUERY_OR:
    for (i = 0; i < n->child_count; i++) {
      int r = 0;
      rc = eval(e, n->children[i], here, snap, outer, &r);
      if (rc != GDEFSTOR_OK) {
        return rc;
      }
      if (r) {
        size_t j;
        for (j = i + 1; j < n->child_count; j++) {
          e->exists_at += exists_below(n->children[j]);
        }
        *out = 1;
        return GDEFSTOR_OK;
      }
    }
    *out = 0;
    return GDEFSTOR_OK;
  case GDEFSTOR_QUERY_NOT: {
    int r = 0;
    rc = eval(e, n->children[0], here, snap, outer, &r);
    *out = !r;
    return rc;
  }
  case GDEFSTOR_QUERY_EXISTS:
    return eval_exists(e, n, snap, out);
  case GDEFSTOR_QUERY_BLIND:
    return eval_blind(n, here, snap, out);
  default: {
    Set l;
    Set r;
    size_t a;
    size_t b;
    int found = 0;
    rc = operand_set(e, &n->left, here, snap, outer, &l);
    if (rc == GDEFSTOR_OK) {
      rc = operand_set(e, &n->right, here, snap, outer, &r);
      if (rc != GDEFSTOR_OK) {
        set_release(e, &l);
        return rc;
      }
    } else {
      set_release(e, &l);
      return rc;
    }
    if (text_op(n->op)) {
      rc = text_pair(e, n->op, &l, &r, &found);
      set_release(e, &l);
      set_release(e, &r);
      *out = found;
      return rc;
    }
    /* Some pair stands in the relation; != is "no pair is equal". */
    for (a = 0; a < l.n && !found; a++) {
      for (b = 0; b < r.n && !found; b++) {
        int c = gdefstor_model_value_compare(l.v[a], r.v[b]);
        if (relation(n->op == GDEFSTOR_QUERY_NE ? GDEFSTOR_QUERY_EQ : n->op,
                c)) {
          found = 1;
        }
      }
    }
    set_release(e, &l);
    set_release(e, &r);
    *out = n->op == GDEFSTOR_QUERY_NE ? !found : found;
    return GDEFSTOR_OK;
  }
  }
}

static int hit_cmp(const void * ctx, size_t a, size_t b) {
  const Engine * e = (const Engine *)ctx;
  const GDEFSTOR_Query * q = e->plan->query;
  const Hit * x = &e->hits[a];
  const Hit * y = &e->hits[b];
  size_t k;
  for (k = 0; k < q->sort_count; k++) {
    int c = gdefstor_model_value_compare(&x->keys[k], &y->keys[k]);
    if (c != 0) {
      return q->sorts[k].descending ? -c : c;
    }
  }
  /* The internal row, ascending, is the final tiebreak. */
  return x->row < y->row ? -1 : (x->row > y->row ? 1 : 0);
}

/* The value of a root multiple scalar field's first item: the lowest order
 * key, then the lowest item id, among its items that have a value. Type 0
 * when there is none. */
static GDEFSTOR_Result first_value(Engine * e, const GDEFSTOR_QueryOperand * o,
    const Snap * s, GDEFSTOR_Value * out) {
  const GDEFSTOR_Type * t = e->plan->type;
  const SItem * best = NULL;
  size_t fi;
  size_t i;
  const View * view = &s->view[VIEW_ORDER];
  memset(out, 0, sizeof *out);
  if (gdefstor_type_find(t, o->field, o->field_len, &fi) != GDEFSTOR_OK) {
    return GDEFSTOR_ERR_INTERNAL;
  }
  for (i = 0; i < view->nitems; i++) {
    const SItem * it = &view->items[i];
    if (it->group != t->f[fi].group || it->nvals == 0 ||
        it->vals[0].type == 0) {
      continue;
    }
    if (best == NULL || it->order < best->order ||
        (it->order == best->order && it->item < best->item)) {
      best = it;
    }
  }
  if (best == NULL) {
    return GDEFSTOR_OK;
  }
  return gdefstor_model_value_copy(e->alloc, out, &best->vals[0]);
}

static GDEFSTOR_Result keep_hit(Engine * e, const Snap * s) {
  const GDEFSTOR_Query * q = e->plan->query;
  Hit * h;
  size_t k;
  if (e->nhits == e->caphits) {
    size_t grown = e->caphits == 0 ? 64 : e->caphits * 2;
    Hit * next = (Hit *)gcu_allocator_realloc(e->alloc, e->hits,
        grown * sizeof *next);
    if (next == NULL) {
      return GDEFSTOR_ERR_OOM;
    }
    e->hits = next;
    e->caphits = grown;
  }
  h = &e->hits[e->nhits];
  memset(h, 0, sizeof *h);
  h->row = s->row;
  h->pid = gdefstor_dup(e->alloc, s->pid, s->pid_len);
  if (h->pid == NULL) {
    return GDEFSTOR_ERR_OOM;
  }
  h->pid_len = s->pid_len;
  e->nhits += 1;
  for (k = 0; k < q->sort_count; k++) {
    const GDEFSTOR_QueryOperand * key = &q->sorts[k].key;
    Set v;
    GDEFSTOR_Result rc;
    if ((key->flags & GDEFSTOR_QUERY_FIRST) != 0) {
      rc = first_value(e, key, s, &h->keys[k]);
    } else {
      rc = operand_set(e, key, e->plan->type, s, NULL, &v);
      if (rc == GDEFSTOR_OK && v.n > 0) {
        rc = gdefstor_model_value_copy(e->alloc, &h->keys[k], v.v[0]);
      }
      set_release(e, &v);
    }
    if (rc == GDEFSTOR_OK && h->keys[k].type == 0 &&
        (key->flags & GDEFSTOR_QUERY_EMPTY_IF_NONE) != 0) {
      /* No value sorts as the empty text, tied with it. */
      size_t fi;
      if (gdefstor_type_find(e->plan->type, key->field, key->field_len, &fi) !=
          GDEFSTOR_OK) {
        return GDEFSTOR_ERR_INTERNAL;
      }
      h->keys[k].type = e->plan->type->f[fi].type;
    }
    if (rc != GDEFSTOR_OK) {
      return rc;
    }
  }
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result sort_hits(Engine * e, size_t ** out) {
  return gdefstor_model_sort(e->alloc, e->nhits, hit_cmp, e, out);
}

/* One entity of the main pass is complete: decide it. */
static GDEFSTOR_Result decide(Engine * e, const Snap * s) {
  int holds = 1;
  GDEFSTOR_Result rc = GDEFSTOR_OK;
  e->exists_at = 0;
  if (e->plan->query->where != NULL) {
    rc = eval(e, e->plan->query->where, e->plan->type, s, NULL, &holds);
  }
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  if (holds) {
    e->total += 1;
    if (!e->plan->count_only) {
      rc = keep_hit(e, s);
    }
  }
  return rc;
}

static int same_lang(const char * a, size_t an, const char * b, size_t bn) {
  return an == bn && (an == 0 || memcmp(a, b, an) == 0);
}

static int snap_item_cmp(const void * ctx, size_t a, size_t b) {
  const SItem * v = (const SItem *)ctx;
  if (v[a].item != v[b].item) {
    return v[a].item < v[b].item ? -1 : 1;
  }
  return gdefstor_model_lang_cmp(v[a].lang, v[a].lang_len, v[b].lang,
      v[b].lang_len);
}

/* The row of @p item in @p lang (length 0: the '' row), or NULL. */
static const SItem * snap_row(const Snap * s, const size_t * idx,
    uint64_t item, const char * lang, size_t lang_len) {
  size_t lo = 0;
  size_t hi = s->nitems;
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    if (s->items[idx[mid]].item < item) {
      lo = mid + 1;
    } else {
      hi = mid;
    }
  }
  for (; lo < s->nitems && s->items[idx[lo]].item == item; lo++) {
    const SItem * it = &s->items[idx[lo]];
    if (same_lang(it->lang, it->lang_len, lang, lang_len)) {
      return it;
    }
  }
  return NULL;
}

static const GDEFSTOR_MField * field_by_id(const GDEFSTOR_Type * t,
    uint32_t id) {
  size_t i;
  for (i = 0; i < t->n; i++) {
    if (t->f[i].id == id) {
      return &t->f[i];
    }
  }
  return NULL;
}

/* One entity being read by one fallback order: @p n languages, those before
 * its source (which stops the order). */
typedef struct Reading {
  const GDEFSTOR_Type * t;
  const Snap * s;
  const size_t * idx; /* the rows by item, then language */
  const GDEFSTOR_QueryLanguage * order;
  size_t n;
} Reading;

/* The row that holds column @p c of the shared item @p base: a translatable
 * value's is the translation of the first language that has one. */
static const SItem * holder(const Reading * r, const SItem * base,
    uint32_t c) {
  const GDEFSTOR_MField * f =
      &r->t->f[r->t->col_field[r->t->col_base[base->group] + c]];
  size_t k;
  if (gdefstor_model_marker(f, base->group) ||
      (f->flags & GDEFSTOR_FIELD_TRANSLATABLE) == 0) {
    return base;
  }
  for (k = 0; k < r->n; k++) {
    const SItem * tr = snap_row(r->s, r->idx, base->item, r->order[k].tag,
        r->order[k].len);
    if (tr != NULL && c < tr->nvals && tr->vals[c].type != 0) {
      return tr;
    }
  }
  return base;
}

/* Whether an item of a per-language list is in the list shown: climb to the
 * item of the outermost such list, whose holder is a shared item, and take the
 * first language that marks a list on it, else the source. */
static int list_shown(const Reading * r, const SItem * it) {
  const GDEFSTOR_Type * t = r->t;
  const SItem * cur = it;
  size_t k;
  while (cur != NULL) {
    size_t owner = t->group_owner[cur->group];
    size_t top = GDEFSTOR_NONE;
    size_t f;
    for (f = owner; f != GDEFSTOR_NONE; f = t->f[f].parent) {
      if ((t->f[f].flags & GDEFSTOR_FIELD_PER_LANGUAGE) != 0) {
        top = f;
      }
    }
    if (top != owner) {
      cur = snap_row(r->s, r->idx, cur->parent, cur->lang, cur->lang_len);
      continue;
    }
    for (k = 0; k < r->n; k++) {
      const SItem * tr = snap_row(r->s, r->idx, cur->parent, r->order[k].tag,
          r->order[k].len);
      uint32_t m = t->f[top].marker;
      if (tr != NULL && m < tr->nvals && tr->vals[m].type != 0) {
        return same_lang(it->lang, it->lang_len, r->order[k].tag,
            r->order[k].len);
      }
    }
    return same_lang(it->lang, it->lang_len, r->s->source, r->s->source_len);
  }
  return 0;
}

/*
 * What a fallback order shows of an entity: each shared item with its shared
 * values and, value by value, the translatable ones of the first language
 * that has them (else the '' row's, the source's); and each per-language list
 * whole. A blind row is kept when it indexes the version that holds the value
 * shown.
 */
static GDEFSTOR_Result view_build(Engine * e, const Snap * s,
    const size_t * idx, const GDEFSTOR_QueryLanguage * order, size_t n,
    View * v) {
  const GDEFSTOR_Type * t = e->scanned;
  Reading r;
  size_t i;
  r.t = t;
  r.s = s;
  r.idx = idx;
  r.order = order;
  r.n = 0;
  while (r.n < n && !same_lang(order[r.n].tag, order[r.n].len, s->source,
                        s->source_len)) {
    r.n += 1;
  }
  if (s->nitems > 0) {
    v->items = (SItem *)gdefstor_mem0(e->alloc, s->nitems * sizeof *v->items);
    if (v->items == NULL) {
      return GDEFSTOR_ERR_OOM;
    }
  }
  for (i = 0; i < s->nitems; i++) {
    const SItem * it = &s->items[i];
    int localized = gdefstor_model_group_localized(t, it->group);
    SItem * o;
    uint32_t ncols;
    uint32_t c;
    if (localized ? !list_shown(&r, it) : it->lang_len != 0) {
      continue;
    }
    ncols = t->group_ncols[it->group];
    o = &v->items[v->nitems];
    *o = *it;
    o->vals = NULL;
    o->nvals = 0;
    if (ncols > 0) {
      o->vals = (GDEFSTOR_Value *)gdefstor_mem0(e->alloc,
          ncols * sizeof *o->vals);
      if (o->vals == NULL) {
        return GDEFSTOR_ERR_OOM;
      }
    }
    o->nvals = ncols;
    v->nitems += 1;
    if (e->keep_held && ncols > 0) {
      o->held = (const SItem **)gdefstor_mem0(e->alloc,
          ncols * sizeof *o->held);
      if (o->held == NULL) {
        return GDEFSTOR_ERR_OOM;
      }
    }
    for (c = 0; c < ncols; c++) {
      const SItem * from = localized ? it : holder(&r, it, c);
      if (c < from->nvals) {
        o->vals[c] = from->vals[c];
      }
      if (o->held != NULL) {
        o->held[c] = from;
      }
    }
  }
  if (s->nblinds > 0) {
    v->blinds = (SBlind *)gdefstor_mem(e->alloc,
        s->nblinds * sizeof *v->blinds);
    if (v->blinds == NULL) {
      return GDEFSTOR_ERR_OOM;
    }
  }
  for (i = 0; i < s->nblinds; i++) {
    const SBlind * b = &s->blinds[i];
    const GDEFSTOR_MField * f = field_by_id(t, b->field);
    const SItem * shown;
    const SItem * held;
    uint32_t col;
    if (f == NULL) {
      continue;
    }
    shown = snap_row(s, idx, b->item, "", 0);
    if (shown == NULL) {
      /* An item of a per-language list: its own language's row. */
      shown = snap_row(s, idx, b->item, b->lang, b->lang_len);
      if (shown == NULL ||
          !gdefstor_model_group_localized(t, shown->group) ||
          !list_shown(&r, shown)) {
        continue;
      }
      held = shown;
    } else {
      col = (f->flags & GDEFSTOR_FIELD_MULTIPLE) != 0 ? 0 : f->column;
      if (col >= t->group_ncols[shown->group]) {
        continue;
      }
      held = holder(&r, shown, col);
    }
    if (held->from == b->from &&
        same_lang(held->lang, held->lang_len, b->lang, b->lang_len)) {
      SBlind kept = *b;
      kept.from = shown->from;
      v->blinds[v->nblinds++] = kept;
    }
  }
  return GDEFSTOR_OK;
}

/* Build the views the query reads of a complete snapshot. */
static GDEFSTOR_Result compose(Engine * e, Snap * s) {
  const GDEFSTOR_Type * t = e->scanned;
  size_t * idx = NULL;
  size_t i;
  GDEFSTOR_Result rc;
  for (i = 0; i < s->nitems; i++) {
    if (s->items[i].group >= t->next_group ||
        s->items[i].nvals > t->group_ncols[s->items[i].group]) {
      return GDEFSTOR_ERR_CORRUPT;
    }
  }
  rc = gdefstor_model_sort(e->alloc, s->nitems, snap_item_cmp, s->items, &idx);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  rc = view_build(e, s, idx, e->plan->query->languages,
      e->plan->query->language_count, &s->view[VIEW_ORDER]);
  if (rc == GDEFSTOR_OK && e->wants_source) {
    rc = view_build(e, s, idx, NULL, 0, &s->view[VIEW_SOURCE]);
  }
  gcu_allocator_free(e->alloc, idx);
  return rc;
}

static GDEFSTOR_Result on_item(void * ctx, uint64_t row,
    const GDEFSTOR_ModelItem * i);

/* ---- the rows of a saved language copy ----------------------------------- */

/* Whether group @p g has a column a copy holds. */
static int group_copied(const GDEFSTOR_Type * t, uint32_t g) {
  uint32_t c;
  for (c = 0; c < t->group_ncols[g]; c++) {
    const GDEFSTOR_MField * f = &t->f[t->col_field[t->col_base[g] + c]];
    if (!gdefstor_model_marker(f, g) && gdefstor_model_copied(f)) {
      return 1;
    }
  }
  return 0;
}

/* Keep the rows of one composed view: its values of copied columns, the rest
 * left out. The view's value arrays are taken over. */
static GDEFSTOR_Result keep_copy_rows(const GDEFSTOR_Allocator * alloc,
    const GDEFSTOR_Type * t, uint64_t number, View * v,
    GDEFSTOR_CopyRows * out) {
  size_t i;
  for (i = 0; i < v->nitems; i++) {
    SItem * it = &v->items[i];
    GDEFSTOR_ModelCopyRow * r;
    uint32_t c;
    if (!group_copied(t, it->group)) {
      continue;
    }
    if (out->n == out->cap) {
      size_t grown = out->cap == 0 ? 8 : out->cap * 2;
      GDEFSTOR_ModelCopyRow * next = (GDEFSTOR_ModelCopyRow *)
          gcu_allocator_realloc(alloc, out->v, grown * sizeof *next);
      if (next == NULL) {
        return GDEFSTOR_ERR_OOM;
      }
      out->v = next;
      out->cap = grown;
    }
    for (c = 0; c < it->nvals; c++) {
      const GDEFSTOR_MField * f =
          &t->f[t->col_field[t->col_base[it->group] + c]];
      if (gdefstor_model_marker(f, it->group) || !gdefstor_model_copied(f)) {
        memset(&it->vals[c], 0, sizeof it->vals[c]);
      }
    }
    r = &out->v[out->n++];
    r->number = number;
    r->group = it->group;
    r->item = it->item;
    r->values = it->vals;
    r->value_count = it->nvals;
    it->vals = NULL;
  }
  return GDEFSTOR_OK;
}

void gdefstor_model_copy_rows_release(const GDEFSTOR_Allocator * alloc,
    GDEFSTOR_CopyRows * rows) {
  size_t i;
  for (i = 0; i < rows->n; i++) {
    gcu_allocator_free(alloc, (void *)rows->v[i].values);
  }
  gcu_allocator_free(alloc, rows->v);
  if (rows->snapshot != NULL) {
    snap_release(alloc, (Snap *)rows->snapshot);
    gcu_allocator_free(alloc, rows->snapshot);
  }
  memset(rows, 0, sizeof *rows);
}

GDEFSTOR_Result gdefstor_model_copy_rows(GDEFSTOR_Store * store, void * txn,
    const char * tenant, size_t tenant_len, const GDEFSTOR_Type * type,
    uint64_t row, const char * source, size_t source_len,
    const GDEFSTOR_CopyWant * copies, size_t count, GDEFSTOR_CopyRows * out) {
  Engine e;
  GDEFSTOR_ModelVisitor v;
  size_t * idx = NULL;
  size_t i;
  GDEFSTOR_Result rc;
  memset(out, 0, sizeof *out);
  if (source_len > sizeof e.cur.source) {
    return GDEFSTOR_ERR_CORRUPT;
  }
  memset(&e, 0, sizeof e);
  e.alloc = store->alloc;
  e.scanned = type;
  e.have_cur = 1;
  e.cur.row = row;
  memcpy(e.cur.source, source, source_len);
  e.cur.source_len = source_len;
  memset(&v, 0, sizeof v);
  v.ctx = &e;
  v.item = on_item;
  rc = store->model.items(store->model.ctx, txn, tenant, tenant_len, row, 0,
      NULL, 0, &v);
  for (i = 0; rc == GDEFSTOR_OK && i < e.cur.nitems; i++) {
    const SItem * it = &e.cur.items[i];
    if (it->group >= type->next_group ||
        it->nvals > type->group_ncols[it->group]) {
      rc = GDEFSTOR_ERR_CORRUPT;
    }
  }
  if (rc == GDEFSTOR_OK) {
    rc = gdefstor_model_sort(e.alloc, e.cur.nitems, snap_item_cmp,
        e.cur.items, &idx);
  }
  for (i = 0; rc == GDEFSTOR_OK && i < count; i++) {
    GDEFSTOR_QueryLanguage order[GDEFSTOR_QUERY_MAX_LANGUAGES];
    View view;
    size_t n = 0;
    size_t at = 0;
    size_t end;
    for (end = 0; end <= copies[i].chain_len; end++) {
      if (end == copies[i].chain_len || copies[i].chain[end] == ',') {
        if (n == GDEFSTOR_QUERY_MAX_LANGUAGES || end == at) {
          rc = GDEFSTOR_ERR_CORRUPT;
          break;
        }
        order[n].tag = copies[i].chain + at;
        order[n].len = end - at;
        n += 1;
        at = end + 1;
      }
    }
    if (rc != GDEFSTOR_OK) {
      break;
    }
    memset(&view, 0, sizeof view);
    rc = view_build(&e, &e.cur, idx, order, n, &view);
    if (rc == GDEFSTOR_OK) {
      rc = keep_copy_rows(e.alloc, type, copies[i].number, &view, out);
    }
    view_release(e.alloc, &view);
  }
  gcu_allocator_free(e.alloc, idx);
  if (rc == GDEFSTOR_OK) {
    out->snapshot = gdefstor_mem(e.alloc, sizeof e.cur);
    if (out->snapshot == NULL) {
      rc = GDEFSTOR_ERR_OOM;
    } else {
      *(Snap *)out->snapshot = e.cur;
    }
  }
  if (rc != GDEFSTOR_OK) {
    snap_release(e.alloc, &e.cur);
    gdefstor_model_copy_rows_release(e.alloc, out);
  }
  return rc;
}

static GDEFSTOR_Result flush(Engine * e) {
  GDEFSTOR_Result rc = GDEFSTOR_OK;
  if (!e->have_cur) {
    return GDEFSTOR_OK;
  }
  e->have_cur = 0;
  rc = compose(e, &e->cur);
  if (rc != GDEFSTOR_OK) {
    snap_release(e->alloc, &e->cur);
    return rc;
  }
  if (e->into != NULL) {
    Inner * in = e->into;
    if (in->n == in->cap) {
      size_t grown = in->cap == 0 ? 16 : in->cap * 2;
      Snap * next = (Snap *)gcu_allocator_realloc(e->alloc, in->v,
          grown * sizeof *next);
      if (next == NULL) {
        snap_release(e->alloc, &e->cur);
        return GDEFSTOR_ERR_OOM;
      }
      in->v = next;
      in->cap = grown;
    }
    in->v[in->n] = e->cur;
    in->n += 1;
    memset(&e->cur, 0, sizeof e->cur);
    return GDEFSTOR_OK;
  }
  rc = decide(e, &e->cur);
  snap_release(e->alloc, &e->cur);
  return rc;
}

static GDEFSTOR_Result on_entity(void * ctx, const GDEFSTOR_ModelEntity * x) {
  Engine * e = (Engine *)ctx;
  GDEFSTOR_Result rc = flush(e);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  memset(&e->cur, 0, sizeof e->cur);
  e->cur.row = x->row;
  e->cur.pid = gdefstor_dup(e->alloc, x->public_id, x->public_id_len);
  e->cur.creator = gdefstor_dup(e->alloc, x->creator, x->creator_len);
  if (e->cur.pid == NULL || e->cur.creator == NULL) {
    snap_release(e->alloc, &e->cur);
    return GDEFSTOR_ERR_OOM;
  }
  e->cur.pid_len = x->public_id_len;
  e->cur.creator_len = x->creator_len;
  e->cur.created_ms = x->created_ms;
  e->cur.revision = x->revision;
  e->cur.published = x->published != 0;
  e->cur.deleted = x->deleted != 0;
  if (x->source_language_len > sizeof e->cur.source) {
    snap_release(e->alloc, &e->cur);
    return GDEFSTOR_ERR_CORRUPT;
  }
  if (x->source_language_len != 0) {
    memcpy(e->cur.source, x->source_language, x->source_language_len);
  }
  e->cur.source_len = x->source_language_len;
  e->have_cur = 1;
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result on_item(void * ctx, uint64_t row,
    const GDEFSTOR_ModelItem * i) {
  Engine * e = (Engine *)ctx;
  Snap * s = &e->cur;
  SItem * it;
  size_t k;
  if (!e->have_cur || row != s->row) {
    return GDEFSTOR_ERR_INTERNAL;
  }
  if (s->nitems == s->capitems) {
    size_t grown = s->capitems == 0 ? 8 : s->capitems * 2;
    SItem * next = (SItem *)gcu_allocator_realloc(e->alloc, s->items,
        grown * sizeof *next);
    if (next == NULL) {
      return GDEFSTOR_ERR_OOM;
    }
    s->items = next;
    s->capitems = grown;
  }
  it = &s->items[s->nitems];
  memset(it, 0, sizeof *it);
  it->group = i->group;
  it->item = i->item;
  it->parent = i->parent;
  it->order = i->order;
  it->from = i->valid_from;
  if (i->language_len != 0 &&
      !gdefstor_model_lang_ok(i->language, i->language_len)) {
    return GDEFSTOR_ERR_CORRUPT;
  }
  if (i->language_len != 0) {
    memcpy(it->lang, i->language, i->language_len);
  }
  it->lang_len = i->language_len;
  if (i->value_count > 0) {
    it->vals = (GDEFSTOR_Value *)gdefstor_mem0(e->alloc,
        i->value_count * sizeof *it->vals);
    if (it->vals == NULL) {
      return GDEFSTOR_ERR_OOM;
    }
  }
  s->nitems += 1;
  for (k = 0; k < i->value_count; k++) {
    GDEFSTOR_Result rc =
        gdefstor_model_value_copy(e->alloc, &it->vals[k], &i->values[k]);
    if (rc != GDEFSTOR_OK) {
      return rc;
    }
    it->nvals = k + 1;
  }
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result on_blind(void * ctx, uint64_t row,
    const GDEFSTOR_ModelBlind * b) {
  Engine * e = (Engine *)ctx;
  Snap * s = &e->cur;
  SBlind * o;
  if (!e->have_cur || row != s->row || b->mac == NULL) {
    return GDEFSTOR_ERR_INTERNAL;
  }
  if (b->language_len != 0 &&
      !gdefstor_model_lang_ok(b->language, b->language_len)) {
    return GDEFSTOR_ERR_CORRUPT;
  }
  if (s->nblinds == s->capblinds) {
    size_t grown = s->capblinds == 0 ? 4 : s->capblinds * 2;
    SBlind * next = (SBlind *)gcu_allocator_realloc(e->alloc, s->blinds,
        grown * sizeof *next);
    if (next == NULL) {
      return GDEFSTOR_ERR_OOM;
    }
    s->blinds = next;
    s->capblinds = grown;
  }
  o = &s->blinds[s->nblinds];
  o->item = b->item;
  o->from = b->valid_from;
  o->field = b->field;
  memcpy(o->mac, b->mac, GDEFSTOR_BLIND_MAC_BYTES);
  if (b->language_len != 0) {
    memcpy(o->lang, b->language, b->language_len);
  }
  o->lang_len = b->language_len;
  s->nblinds += 1;
  return GDEFSTOR_OK;
}

/* The newest revision's who, for META REVISION_WHO. */
static GDEFSTOR_Result on_revision(void * ctx, uint64_t row,
    const GDEFSTOR_ModelRevision * r) {
  Engine * e = (Engine *)ctx;
  Snap * s = &e->cur;
  char * who;
  if (!e->have_cur || row != s->row || (r->who == NULL && r->who_len != 0)) {
    return GDEFSTOR_ERR_INTERNAL;
  }
  if (s->rwho != NULL && r->revision < s->rwho_rev) {
    return GDEFSTOR_OK;
  }
  who = gdefstor_dup(e->alloc, r->who == NULL ? "" : r->who, r->who_len);
  if (who == NULL) {
    return GDEFSTOR_ERR_OOM;
  }
  gcu_allocator_free(e->alloc, s->rwho);
  s->rwho = who;
  s->rwho_len = r->who_len;
  s->rwho_rev = r->revision;
  return GDEFSTOR_OK;
}

/* Whether an operand, a node or a query reads META REVISION_WHO: only then
 * are revisions read. */
int reads_who(const GDEFSTOR_QueryNode * n) {
  size_t i;
  if (n == NULL) {
    return 0;
  }
  if ((n->left.kind == GDEFSTOR_QUERY_META &&
          n->left.meta == GDEFSTOR_META_REVISION_WHO) ||
      (n->right.kind == GDEFSTOR_QUERY_META &&
          n->right.meta == GDEFSTOR_META_REVISION_WHO)) {
    return 1;
  }
  for (i = 0; i < n->child_count; i++) {
    if (reads_who(n->children[i])) {
      return 1;
    }
  }
  return 0;
}

static int query_reads_who(const GDEFSTOR_Query * q) {
  size_t i;
  for (i = 0; i < q->sort_count; i++) {
    if (q->sorts[i].key.kind == GDEFSTOR_QUERY_META &&
        q->sorts[i].key.meta == GDEFSTOR_META_REVISION_WHO) {
      return 1;
    }
  }
  return reads_who(q->where);
}

/* The EXISTS nodes of a tree in a depth-first walk, the order the plan's
 * types are in. */
size_t collect_exists(const GDEFSTOR_QueryNode * n,
    const GDEFSTOR_QueryNode ** out, size_t cap, size_t at) {
  size_t i;
  if (n == NULL) {
    return at;
  }
  if (n->op == GDEFSTOR_QUERY_EXISTS) {
    if (at < cap) {
      out[at] = n;
    }
    at += 1;
  }
  for (i = 0; i < n->child_count; i++) {
    at = collect_exists(n->children[i], out, cap, at);
  }
  return at;
}

/* Whether a tree asks blind equality anywhere: only then are blind rows read. */
int has_blind_node(const GDEFSTOR_QueryNode * n) {
  size_t i;
  if (n == NULL) {
    return 0;
  }
  if (n->op == GDEFSTOR_QUERY_BLIND) {
    return 1;
  }
  for (i = 0; i < n->child_count; i++) {
    if (has_blind_node(n->children[i])) {
      return 1;
    }
  }
  return 0;
}

/* Whether a tree has an operand that reads the source. */
int reads_source(const GDEFSTOR_QueryNode * n) {
  size_t i;
  if (n == NULL) {
    return 0;
  }
  if (((n->left.flags | n->right.flags) & GDEFSTOR_QUERY_SOURCE) != 0) {
    return 1;
  }
  for (i = 0; i < n->child_count; i++) {
    if (reads_source(n->children[i])) {
      return 1;
    }
  }
  return 0;
}

GDEFSTOR_Result scan_type(Engine * e, const GDEFSTOR_Type * t,
    Inner * into) {
  GDEFSTOR_ModelVisitor v;
  GDEFSTOR_Result rc;
  memset(&v, 0, sizeof v);
  v.ctx = e;
  v.entity = on_entity;
  v.item = on_item;
  if (e->wants_blind || has_blind_node(e->plan->query->where)) {
    v.blind = on_blind;
  }
  if (e->wants_who || query_reads_who(e->plan->query)) {
    v.revision = on_revision;
  }
  e->scanned = t;
  e->into = into;
  e->have_cur = 0;
  rc = e->scan(e->scan_ctx, t->name, t->name_len, &v);
  if (rc == GDEFSTOR_OK) {
    rc = flush(e);
  } else if (e->have_cur) {
    snap_release(e->alloc, &e->cur);
    e->have_cur = 0;
  }
  e->into = NULL;
  return rc;
}

GDEFSTOR_Result gdefstor_model_scan(const GDEFSTOR_ModelPlan * plan,
    GDEFSTOR_ModelScanFn scan, void * scan_ctx, GDEFSTOR_ModelHits * out) {
  Engine e;
  size_t i;
  size_t * order = NULL;
  GDEFSTOR_Result rc = GDEFSTOR_OK;
  if (plan == NULL || plan->query == NULL || plan->type == NULL ||
      scan == NULL || out == NULL ||
      (plan->exists_count > 0 && plan->exists_types == NULL)) {
    return GDEFSTOR_ERR_INVALID;
  }
  memset(&e, 0, sizeof e);
  e.plan = plan;
  e.alloc = gdefstor_alloc(plan->alloc);
  e.scan = scan;
  e.scan_ctx = scan_ctx;
  e.wants_source = reads_source(plan->query->where);
  memset(out, 0, sizeof *out);
  if (plan->exists_count > 0) {
    e.inner = (Inner *)gdefstor_mem0(e.alloc,
        plan->exists_count * sizeof *e.inner);
    if (e.inner == NULL) {
      return GDEFSTOR_ERR_OOM;
    }
  }
  if (plan->exists_count > 0) {
    e.exists = (const GDEFSTOR_QueryNode **)gdefstor_mem0(e.alloc,
        plan->exists_count * sizeof *e.exists);
    if (e.exists == NULL) {
      gcu_allocator_free(e.alloc, e.inner);
      return GDEFSTOR_ERR_OOM;
    }
    e.nexists = collect_exists(plan->query->where, e.exists,
        plan->exists_count, 0);
    if (e.nexists != plan->exists_count) {
      rc = GDEFSTOR_ERR_INTERNAL;
    }
  }
  /* Each type an EXISTS looks at is read once, whole. */
  for (i = 0; rc == GDEFSTOR_OK && i < plan->exists_count; i++) {
    rc = scan_type(&e, plan->exists_types[i], &e.inner[i]);
  }
  if (rc == GDEFSTOR_OK) {
    rc = scan_type(&e, plan->type, NULL);
  }
  if (rc == GDEFSTOR_OK && !plan->count_only) {
    rc = sort_hits(&e, &order);
  }
  if (rc == GDEFSTOR_OK) {
    uint64_t offset = plan->query->offset;
    size_t first = offset < e.nhits ? (size_t)offset : e.nhits;
    size_t count = e.nhits - first;
    if ((uint64_t)count > plan->limit) {
      count = (size_t)plan->limit;
    }
    out->total = e.total;
    if (!plan->count_only && count > 0) {
      out->rows = (uint64_t *)gdefstor_mem0(e.alloc, count * sizeof *out->rows);
      out->public_ids = (char **)gdefstor_mem0(e.alloc,
          count * sizeof *out->public_ids);
      out->public_id_lens = (size_t *)gdefstor_mem0(e.alloc,
          count * sizeof *out->public_id_lens);
      if (out->rows == NULL || out->public_ids == NULL ||
          out->public_id_lens == NULL) {
        rc = GDEFSTOR_ERR_OOM;
      }
      for (i = 0; rc == GDEFSTOR_OK && i < count; i++) {
        Hit * h = &e.hits[order[first + i]];
        out->rows[i] = h->row;
        out->public_ids[i] = h->pid;
        out->public_id_lens[i] = h->pid_len;
        h->pid = NULL;
        out->count = i + 1;
      }
    }
  }
  if (rc != GDEFSTOR_OK) {
    gdefstor_model_hits_release(e.alloc, out);
  }
  gcu_allocator_free(e.alloc, order);
  for (i = 0; i < e.nhits; i++) {
    size_t k;
    gcu_allocator_free(e.alloc, e.hits[i].pid);
    for (k = 0; k < GDEFSTOR_QUERY_MAX_SORTS; k++) {
      gdefstor_model_value_clear(e.alloc, &e.hits[i].keys[k]);
    }
  }
  gcu_allocator_free(e.alloc, e.hits);
  for (i = 0; i < plan->exists_count && e.inner != NULL; i++) {
    size_t k;
    for (k = 0; k < e.inner[i].n; k++) {
      snap_release(e.alloc, &e.inner[i].v[k]);
    }
    gcu_allocator_free(e.alloc, e.inner[i].v);
  }
  gcu_allocator_free(e.alloc, e.inner);
  gcu_allocator_free(e.alloc, (void *)e.exists);
  return rc;
}
