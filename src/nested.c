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
 * The port side of a nested query (nested_query.h): the whole tree and every
 * predicate is checked before anything is read, the backend is asked, and the
 * rows it answers are held to the shape the rules give them.
 */

#include "model_engine.h"

#include <ghoti.io/cutil/allocator.h>
#include <string.h>

#define NONE GDEFSTOR_NONE

struct GDEFSTOR_NestedResult {
  const GDEFSTOR_Allocator * alloc;
  GDEFSTOR_ModelNestedHits hits;
  int has_total;
};

/* What the check knows of a node. */
typedef struct NodeInfo {
  size_t rec;   /* the record node: itself, or an ITEMS node's */
  size_t home;  /* the listed node whose rows it is read in, or NONE */
  size_t depth; /* listed lists on the way to it, itself included */
  int is_list;
} NodeInfo;

typedef struct Port {
  const GDEFSTOR_NestedQuery * q;
  Check c;
  NodeInfo * info;
  GDEFSTOR_Type ** types; /* every type read, each once */
  size_t ntypes;
  size_t captypes;
} Port;

static GDEFSTOR_Result load_type(Port * p, const char * name, size_t len,
    const GDEFSTOR_Type ** out) {
  GDEFSTOR_Type * t = NULL;
  GDEFSTOR_Result rc;
  size_t i;
  if (name == NULL) {
    return GDEFSTOR_ERR_INVALID;
  }
  for (i = 0; i < p->ntypes; i++) {
    if (p->types[i]->name_len == len &&
        memcmp(p->types[i]->name, name, len) == 0) {
      if (out != NULL) {
        *out = p->types[i];
      }
      return GDEFSTOR_OK;
    }
  }
  if (p->ntypes == p->captypes) {
    size_t grown = p->captypes == 0 ? 8 : p->captypes * 2;
    GDEFSTOR_Type ** next = (GDEFSTOR_Type **)gcu_allocator_realloc(
        p->c.store->alloc, p->types, grown * sizeof *next);
    if (next == NULL) {
      return GDEFSTOR_ERR_OOM;
    }
    p->types = next;
    p->captypes = grown;
  }
  rc = gdefstor_model_type_load(p->c.store, p->c.txn, p->c.tenant,
      p->c.tenant_len, name, len, &t);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  p->types[p->ntypes++] = t;
  if (out != NULL) {
    *out = t;
  }
  return GDEFSTOR_OK;
}

/* The target types of node @p n's records. */
static const GDEFSTOR_NestedTarget * targets_of(const Port * p, size_t n,
    size_t * count) {
  const GDEFSTOR_NestedNode * r = &p->q->nodes[p->info[n].rec];
  *count = r->target_count;
  return r->targets;
}

static const GDEFSTOR_Type * target_type(Port * p, const GDEFSTOR_NestedTarget * t) {
  const GDEFSTOR_Type * type = NULL;
  /* Loaded already: every target is, before anything reads a path. */
  if (load_type(p, t->type, t->type_len, &type) != GDEFSTOR_OK) {
    return NULL;
  }
  return type;
}

/* ---- paths --------------------------------------------------------------- */

/* The nearest multiple field at or above @p fi, or NONE. */
static size_t nearest_multiple(const GDEFSTOR_Type * t, size_t fi) {
  while (fi != NONE && (t->f[fi].flags & GDEFSTOR_FIELD_MULTIPLE) == 0) {
    fi = t->f[fi].parent;
  }
  return fi;
}

/* The list node @p n reads in type @p t: NONE for a record node, the field of
 * an ITEMS node; SIZE_MAX - 1 when the type has no such list. */
#define ABSENT (SIZE_MAX - 1)
static size_t list_of(const Port * p, size_t n, const GDEFSTOR_Type * t) {
  const GDEFSTOR_NestedNode * x = &p->q->nodes[n];
  size_t fi;
  if (x->kind != GDEFSTOR_NESTED_ITEMS) {
    return NONE;
  }
  if (gdefstor_type_find(t, x->field, x->field_len, &fi) != GDEFSTOR_OK) {
    return ABSENT;
  }
  return fi;
}

/* The field @p path names at node @p n in type @p t: *found 0 when the type
 * has none; ERR_INVALID for a path that leaves the node's lists. */
static GDEFSTOR_Result path_in(const Port * p, size_t n,
    const GDEFSTOR_Type * t, const char * path, size_t len, int * found,
    size_t * out) {
  size_t list = list_of(p, n, t);
  size_t fi;
  *found = 0;
  if (list == ABSENT) {
    return GDEFSTOR_OK;
  }
  if (len == 0) {
    if (list == NONE || t->f[list].type == GDEFSTOR_FIELD_GROUP) {
      return GDEFSTOR_ERR_INVALID;
    }
    fi = list;
  } else {
    if (path == NULL) {
      return GDEFSTOR_ERR_INVALID;
    }
    if (gdefstor_type_find(t, path, len, &fi) != GDEFSTOR_OK) {
      return GDEFSTOR_OK;
    }
  }
  if (t->f[fi].eff_retired || nearest_multiple(t, fi) != list) {
    return GDEFSTOR_ERR_INVALID;
  }
  *found = 1;
  *out = fi;
  return GDEFSTOR_OK;
}

/* One class for a path over every type of node @p n: *personal when the field
 * holds personal values. ERR_INVALID when no type has it or two differ. */
static GDEFSTOR_Result path_class(Port * p, size_t n, const char * path,
    size_t len, Class * out, int * personal) {
  size_t count;
  const GDEFSTOR_NestedTarget * tg = targets_of(p, n, &count);
  size_t i;
  int seen = 0;
  for (i = 0; i < count; i++) {
    const GDEFSTOR_Type * t = target_type(p, &tg[i]);
    int found = 0;
    size_t fi = 0;
    int pers;
    GDEFSTOR_Result rc;
    if (t == NULL) {
      return GDEFSTOR_ERR_INTERNAL;
    }
    rc = path_in(p, n, t, path, len, &found, &fi);
    if (rc != GDEFSTOR_OK) {
      return rc;
    }
    if (!found) {
      continue;
    }
    if (t->f[fi].type == GDEFSTOR_FIELD_GROUP) {
      return GDEFSTOR_ERR_INVALID;
    }
    pers = (t->f[fi].flags & GDEFSTOR_FIELD_PERSONAL) != 0;
    if (seen && (out->type != t->f[fi].type || out->scale != t->f[fi].scale ||
                    *personal != pers)) {
      return GDEFSTOR_ERR_INVALID;
    }
    seen = 1;
    out->type = t->f[fi].type;
    out->scale = t->f[fi].scale;
    *personal = pers;
  }
  return seen ? GDEFSTOR_OK : GDEFSTOR_ERR_INVALID;
}

/* The class of a FIELD, ENTITY, TYPE or META operand read at node @p n. */
static GDEFSTOR_Result node_class(Port * p, const GDEFSTOR_QueryOperand * o,
    Class * out, int * personal) {
  *personal = 0;
  out->scale = 0;
  switch (o->kind) {
  case GDEFSTOR_QUERY_FIELD:
    return path_class(p, o->node, o->field, o->field_len, out, personal);
  case GDEFSTOR_QUERY_ENTITY:
    out->type = GDEFSTOR_FIELD_REFERENCE;
    return GDEFSTOR_OK;
  case GDEFSTOR_QUERY_TYPE:
    out->type = GDEFSTOR_FIELD_TEXT;
    return GDEFSTOR_OK;
  case GDEFSTOR_QUERY_META:
    switch (o->meta) {
    case GDEFSTOR_META_PUBLISHED:
    case GDEFSTOR_META_DELETED:
      out->type = GDEFSTOR_FIELD_BOOLEAN;
      return GDEFSTOR_OK;
    case GDEFSTOR_META_CREATOR:
    case GDEFSTOR_META_REVISION_WHO:
      out->type = GDEFSTOR_FIELD_REFERENCE;
      return GDEFSTOR_OK;
    case GDEFSTOR_META_CREATED:
      out->type = GDEFSTOR_FIELD_DATETIME;
      return GDEFSTOR_OK;
    case GDEFSTOR_META_REVISION:
      out->type = GDEFSTOR_FIELD_INTEGER;
      return GDEFSTOR_OK;
    default:
      return GDEFSTOR_ERR_INVALID;
    }
  default:
    return GDEFSTOR_ERR_INVALID;
  }
}

/* Whether node @p n is @p scope or under it. */
static int below(const Port * p, size_t n, size_t scope) {
  if (n >= p->q->node_count) {
    return 0;
  }
  while (n > scope) {
    n = p->q->nodes[n].parent;
  }
  return n == scope;
}

/* ---- path predicates ------------------------------------------------------ */

/* One side of a comparison of a path predicate. */
static GDEFSTOR_Result path_operand(Port * p,
    const GDEFSTOR_QueryOperand * o, size_t scope,
    const GDEFSTOR_Type * inner, Class * out) {
  int is_outer = (o->flags & GDEFSTOR_QUERY_OUTER) != 0;
  int personal = 0;
  GDEFSTOR_Result rc;
  if (o->kind == GDEFSTOR_QUERY_VALUES) {
    return check_operand(&p->c, o, inner, inner != NULL, out);
  }
  if (inner != NULL && !is_outer) {
    return check_operand(&p->c, o, inner, 1, out);
  }
  if ((o->flags & ~(GDEFSTOR_QUERY_OUTER | GDEFSTOR_QUERY_EMPTY_IF_NONE |
           GDEFSTOR_QUERY_AS_TEXT)) != 0 ||
      (is_outer && inner == NULL) || !below(p, o->node, scope)) {
    return GDEFSTOR_ERR_INVALID;
  }
  rc = node_class(p, o, out, &personal);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  if (personal ||
      ((o->flags & GDEFSTOR_QUERY_EMPTY_IF_NONE) != 0 &&
          out->type != GDEFSTOR_FIELD_TEXT &&
          out->type != GDEFSTOR_FIELD_REFERENCE)) {
    return GDEFSTOR_ERR_INVALID;
  }
  if ((o->flags & GDEFSTOR_QUERY_AS_TEXT) != 0) {
    if (out->type != GDEFSTOR_FIELD_REFERENCE) {
      return GDEFSTOR_ERR_INVALID;
    }
    out->type = GDEFSTOR_FIELD_TEXT;
  }
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result check_path(Port * p, const GDEFSTOR_QueryNode * n,
    size_t scope, const GDEFSTOR_Type * inner, size_t depth) {
  size_t i;
  GDEFSTOR_Result rc;
  if (n == NULL) {
    return GDEFSTOR_ERR_INVALID;
  }
  if (depth > GDEFSTOR_QUERY_MAX_DEPTH ||
      p->c.nodes >= GDEFSTOR_QUERY_MAX_NODES) {
    return GDEFSTOR_ERR_LIMIT;
  }
  p->c.nodes += 1;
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
      rc = check_path(p, n->children[i], scope, inner, depth + 1);
      if (rc != GDEFSTOR_OK) {
        return rc;
      }
    }
    return GDEFSTOR_OK;
  case GDEFSTOR_QUERY_EXISTS: {
    const GDEFSTOR_Type * t = NULL;
    if (inner != NULL || n->child_count != 1 || n->children == NULL) {
      return GDEFSTOR_ERR_INVALID;
    }
    rc = load_type(p, n->exists_type, n->exists_type_len, &t);
    return rc != GDEFSTOR_OK
               ? rc
               : check_path(p, n->children[0], scope, t, depth + 1);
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
    if (n->child_count != 0 || (n->op == GDEFSTOR_QUERY_IN &&
                                   n->right.kind != GDEFSTOR_QUERY_VALUES)) {
      return GDEFSTOR_ERR_INVALID;
    }
    rc = path_operand(p, &n->left, scope, inner, &l);
    if (rc == GDEFSTOR_OK) {
      rc = path_operand(p, &n->right, scope, inner, &r);
    }
    if (rc != GDEFSTOR_OK) {
      return rc;
    }
    if (!same_class(&l, &r) ||
        (text_op(n->op) &&
            (((n->left.flags | n->right.flags) & GDEFSTOR_QUERY_AS_TEXT) != 0 ||
                (l.type != 0 && l.type != GDEFSTOR_FIELD_TEXT) ||
                (r.type != 0 && r.type != GDEFSTOR_FIELD_TEXT))) ||
        (n->op >= GDEFSTOR_QUERY_LT && n->op <= GDEFSTOR_QUERY_GE &&
            (!ordered_type(l.type) || !ordered_type(r.type)))) {
      return GDEFSTOR_ERR_INVALID;
    }
    return GDEFSTOR_OK;
  }
  case GDEFSTOR_QUERY_MISSING: {
    const GDEFSTOR_QueryOperand * o = &n->left;
    Class k;
    int personal;
    if (n->child_count != 0 || n->right.kind != 0 ||
        o->flags != (inner != NULL ? GDEFSTOR_QUERY_OUTER : 0) ||
        (o->kind != GDEFSTOR_QUERY_FIELD && o->kind != GDEFSTOR_QUERY_ENTITY &&
            o->kind != GDEFSTOR_QUERY_META) ||
        !below(p, o->node, scope)) {
      return GDEFSTOR_ERR_INVALID;
    }
    return node_class(p, o, &k, &personal);
  }
  case GDEFSTOR_QUERY_BLIND: {
    const GDEFSTOR_QueryOperand * l = &n->left;
    const GDEFSTOR_QueryOperand * r = &n->right;
    Class k;
    int personal = 0;
    if (inner != NULL && (l->flags & GDEFSTOR_QUERY_OUTER) == 0) {
      p->c.nodes -= 1; /* check_node() counts it. */
      return check_node(&p->c, n, inner, depth, 1);
    }
    if (n->child_count != 0 || l->kind != GDEFSTOR_QUERY_FIELD ||
        l->flags != (inner != NULL ? GDEFSTOR_QUERY_OUTER : 0) ||
        r->kind != GDEFSTOR_QUERY_CONST || r->flags != 0 || r->node != 0 ||
        r->text_count != 1 || r->texts == NULL || r->texts[0].bytes == NULL ||
        r->texts[0].len != GDEFSTOR_BLIND_MAC_BYTES ||
        !below(p, l->node, scope)) {
      return GDEFSTOR_ERR_INVALID;
    }
    rc = path_class(p, l->node, l->field, l->field_len, &k, &personal);
    if (rc != GDEFSTOR_OK) {
      return rc;
    }
    if (!personal) {
      return GDEFSTOR_ERR_INVALID;
    }
    return gdefstor_model_has_blind(p->c.store) ? GDEFSTOR_OK
                                                : GDEFSTOR_ERR_UNSUPPORTED;
  }
  default:
    return GDEFSTOR_ERR_INVALID;
  }
}

/* A `where`-form predicate over type @p t. */
static GDEFSTOR_Result check_where(Port * p, const GDEFSTOR_QueryNode * n,
    const GDEFSTOR_Type * t) {
  p->c.outer = t;
  return check_node(&p->c, n, t, 1, 0);
}

/* Load the types the EXISTS of a `where`-form tree name. */
static GDEFSTOR_Result load_exists(Port * p, const GDEFSTOR_QueryNode * n) {
  size_t i;
  if (n->op == GDEFSTOR_QUERY_EXISTS) {
    return load_type(p, n->exists_type, n->exists_type_len, NULL);
  }
  for (i = 0; i < n->child_count; i++) {
    GDEFSTOR_Result rc = load_exists(p, n->children[i]);
    if (rc != GDEFSTOR_OK) {
      return rc;
    }
  }
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result where_and_exists(Port * p,
    const GDEFSTOR_QueryNode * n, const GDEFSTOR_Type * t) {
  GDEFSTOR_Result rc = check_where(p, n, t);
  return rc != GDEFSTOR_OK ? rc : load_exists(p, n);
}

/* ---- the tree ------------------------------------------------------------- */

static int list_kind(int kind) {
  return kind == GDEFSTOR_NESTED_ITEMS || kind == GDEFSTOR_NESTED_REVERSE ||
         kind == GDEFSTOR_NESTED_LINK;
}

/* The members each kind takes, the listed lists and the types. */
static GDEFSTOR_Result check_shape(Port * p, size_t i) {
  const GDEFSTOR_NestedNode * n = &p->q->nodes[i];
  NodeInfo * in = &p->info[i];
  int targets = n->kind != GDEFSTOR_NESTED_ITEMS;
  int field = n->kind == GDEFSTOR_NESTED_ITEMS ||
              n->kind == GDEFSTOR_NESTED_FOLLOW ||
              n->kind == GDEFSTOR_NESTED_MATCH ||
              n->kind == GDEFSTOR_NESTED_REVERSE;
  int link = n->kind == GDEFSTOR_NESTED_LINK;
  int listed;
  size_t k;
  if (n->size != sizeof(GDEFSTOR_NestedNode) ||
      (i == 0 ? n->kind != GDEFSTOR_NESTED_BASE || n->parent != 0
              : n->kind <= GDEFSTOR_NESTED_BASE ||
                    n->kind > GDEFSTOR_NESTED_LINK || n->parent >= i)) {
    return GDEFSTOR_ERR_INVALID;
  }
  in->is_list = list_kind(n->kind);
  if (i > 0) {
    int parent_kind = p->q->nodes[n->parent].kind;
    if (parent_kind == GDEFSTOR_NESTED_ITEMS &&
        n->kind != GDEFSTOR_NESTED_ITEMS &&
        n->kind != GDEFSTOR_NESTED_FOLLOW) {
      return GDEFSTOR_ERR_INVALID;
    }
  }
  listed = i == 0 || (in->is_list && n->listed);
  if ((n->listed && i > 0 && !in->is_list) ||
      (n->required && (in->is_list || i == 0 ||
                          (n->parent != 0 &&
                              !p->info[n->parent].is_list))) ||
      (!field && (n->field != NULL || n->field_len != 0)) ||
      (!link && (n->link_type != NULL || n->near_field != NULL ||
                    n->far_field != NULL || n->link_where != NULL)) ||
      (!targets && (n->targets != NULL || n->target_count != 0)) ||
      (i == 0 && n->target_count != 1) ||
      (targets && (n->targets == NULL || n->target_count == 0)) ||
      ((i == 0 || !listed) && (n->trim != NULL || n->cap != 0)) ||
      (!listed && n->sort_count != 0) ||
      (n->sort_count != 0 && n->sorts == NULL) ||
      (n->kind == GDEFSTOR_NESTED_ITEMS && n->field_len == 0) ||
      (n->field_len != 0 && n->field == NULL)) {
    return GDEFSTOR_ERR_INVALID;
  }
  if (n->target_count > GDEFSTOR_NESTED_MAX_TARGETS ||
      n->sort_count > GDEFSTOR_QUERY_MAX_SORTS) {
    return GDEFSTOR_ERR_LIMIT;
  }
  in->rec = targets ? i : p->info[n->parent].rec;
  in->depth = i == 0 ? 0 : p->info[n->parent].depth;
  if (i == 0) {
    in->home = 0;
  } else if (listed) {
    /* Every list above a listed list is listed. */
    for (k = n->parent; k != 0; k = p->q->nodes[k].parent) {
      if (p->info[k].is_list && p->info[k].home != k) {
        return GDEFSTOR_ERR_INVALID;
      }
    }
    in->home = i;
    in->depth += 1;
    if (in->depth > GDEFSTOR_NESTED_MAX_DEPTH) {
      return GDEFSTOR_ERR_LIMIT;
    }
  } else {
    in->home = in->is_list ? NONE : p->info[n->parent].home;
  }
  for (k = 0; k < n->target_count; k++) {
    const GDEFSTOR_NestedTarget * t = &n->targets[k];
    GDEFSTOR_Result rc;
    size_t j;
    if (t->size != sizeof(GDEFSTOR_NestedTarget) ||
        (t->condition_count != 0 && t->conditions == NULL)) {
      return GDEFSTOR_ERR_INVALID;
    }
    for (j = 0; j < k; j++) {
      if (n->targets[j].type_len == t->type_len && t->type != NULL &&
          memcmp(n->targets[j].type, t->type, t->type_len) == 0) {
        return GDEFSTOR_ERR_INVALID;
      }
    }
    rc = load_type(p, t->type, t->type_len, NULL);
    if (rc != GDEFSTOR_OK) {
      return rc;
    }
  }
  return GDEFSTOR_OK;
}

/* A field of the given types, single and outside every list, non-personal and
 * text or reference: MATCH's, and LINK's two. */
static GDEFSTOR_Result check_key(const GDEFSTOR_Type * t, const char * path,
    size_t len, int * found) {
  size_t fi;
  if (path == NULL || len == 0) {
    return GDEFSTOR_ERR_INVALID;
  }
  if (gdefstor_type_find(t, path, len, &fi) != GDEFSTOR_OK) {
    return GDEFSTOR_OK;
  }
  if (t->f[fi].eff_retired || nearest_multiple(t, fi) != NONE ||
      (t->f[fi].flags & GDEFSTOR_FIELD_PERSONAL) != 0 ||
      (t->f[fi].type != GDEFSTOR_FIELD_TEXT &&
          t->f[fi].type != GDEFSTOR_FIELD_REFERENCE)) {
    return GDEFSTOR_ERR_INVALID;
  }
  *found = 1;
  return GDEFSTOR_OK;
}

/* The field or link a node moves by. */
static GDEFSTOR_Result check_move(Port * p, size_t i) {
  const GDEFSTOR_NestedNode * n = &p->q->nodes[i];
  const GDEFSTOR_NestedTarget * tg;
  size_t count;
  size_t k;
  int found = 0;
  GDEFSTOR_Result rc;
  if (i == 0) {
    return GDEFSTOR_OK;
  }
  if (n->kind == GDEFSTOR_NESTED_LINK) {
    const GDEFSTOR_Type * t = NULL;
    int near = 0;
    int far = 0;
    if (n->link_type == NULL) {
      return n->link_where == NULL && n->link_type_len == 0 &&
                     n->near_field == NULL && n->near_field_len == 0 &&
                     n->far_field == NULL && n->far_field_len == 0
                 ? GDEFSTOR_OK
                 : GDEFSTOR_ERR_INVALID;
    }
    rc = load_type(p, n->link_type, n->link_type_len, &t);
    if (rc == GDEFSTOR_OK) {
      rc = check_key(t, n->near_field, n->near_field_len, &near);
    }
    if (rc == GDEFSTOR_OK) {
      rc = check_key(t, n->far_field, n->far_field_len, &far);
    }
    if (rc == GDEFSTOR_OK && (!near || !far)) {
      rc = GDEFSTOR_ERR_INVALID;
    }
    if (rc == GDEFSTOR_OK && n->link_where != NULL) {
      rc = where_and_exists(p, n->link_where, t);
    }
    return rc;
  }
  /* The types the field is read from: the parent's for ITEMS and FOLLOW, the
   * targets for MATCH and REVERSE. */
  tg = targets_of(p,
      n->kind == GDEFSTOR_NESTED_MATCH || n->kind == GDEFSTOR_NESTED_REVERSE
          ? i
          : n->parent,
      &count);
  for (k = 0; k < count; k++) {
    const GDEFSTOR_Type * t = target_type(p, &tg[k]);
    size_t fi = 0;
    if (t == NULL) {
      return GDEFSTOR_ERR_INTERNAL;
    }
    switch (n->kind) {
    case GDEFSTOR_NESTED_ITEMS: {
      size_t outer = list_of(p, n->parent, t);
      if (outer == ABSENT ||
          gdefstor_type_find(t, n->field, n->field_len, &fi) != GDEFSTOR_OK) {
        continue;
      }
      if (t->f[fi].eff_retired ||
          (t->f[fi].flags & GDEFSTOR_FIELD_MULTIPLE) == 0 ||
          nearest_multiple(t, t->f[fi].parent) != outer) {
        return GDEFSTOR_ERR_INVALID;
      }
      found = 1;
      break;
    }
    case GDEFSTOR_NESTED_FOLLOW: {
      int has = 0;
      rc = path_in(p, n->parent, t, n->field, n->field_len, &has, &fi);
      if (rc != GDEFSTOR_OK) {
        return rc;
      }
      if (!has) {
        continue;
      }
      if (t->f[fi].type != GDEFSTOR_FIELD_REFERENCE ||
          (t->f[fi].flags & GDEFSTOR_FIELD_PERSONAL) != 0) {
        return GDEFSTOR_ERR_INVALID;
      }
      found = 1;
      break;
    }
    case GDEFSTOR_NESTED_MATCH:
      rc = check_key(t, n->field, n->field_len, &found);
      if (rc != GDEFSTOR_OK) {
        return rc;
      }
      break;
    default: /* REVERSE */
      if (n->field == NULL ||
          gdefstor_type_find(t, n->field, n->field_len, &fi) != GDEFSTOR_OK) {
        continue;
      }
      if (t->f[fi].eff_retired || t->f[fi].type != GDEFSTOR_FIELD_REFERENCE ||
          (t->f[fi].flags & GDEFSTOR_FIELD_PERSONAL) != 0) {
        return GDEFSTOR_ERR_INVALID;
      }
      found = 1;
      break;
    }
  }
  return found ? GDEFSTOR_OK : GDEFSTOR_ERR_INVALID;
}

/* A node's targets' predicates, its require, trim and sort keys. */
static GDEFSTOR_Result check_predicates(Port * p, size_t i) {
  const GDEFSTOR_NestedNode * n = &p->q->nodes[i];
  GDEFSTOR_Result rc = GDEFSTOR_OK;
  size_t k;
  size_t j;
  for (k = 0; k < n->target_count; k++) {
    const GDEFSTOR_NestedTarget * tg = &n->targets[k];
    const GDEFSTOR_Type * t = target_type(p, tg);
    if (t == NULL) {
      return GDEFSTOR_ERR_INTERNAL;
    }
    if (tg->where != NULL) {
      rc = where_and_exists(p, tg->where, t);
    }
    for (j = 0; rc == GDEFSTOR_OK && j < tg->condition_count; j++) {
      const GDEFSTOR_NestedCondition * c = &tg->conditions[j];
      size_t fi;
      if (c->size != sizeof(GDEFSTOR_NestedCondition) || c->field == NULL ||
          c->when == NULL ||
          gdefstor_type_find(t, c->field, c->field_len, &fi) != GDEFSTOR_OK ||
          t->f[fi].eff_retired) {
        return GDEFSTOR_ERR_INVALID;
      }
      rc = where_and_exists(p, c->when, t);
    }
    if (rc != GDEFSTOR_OK) {
      return rc;
    }
  }
  if (n->require != NULL) {
    rc = check_path(p, n->require, i, NULL, 1);
  }
  if (rc == GDEFSTOR_OK && n->trim != NULL) {
    rc = check_path(p, n->trim, i, NULL, 1);
  }
  for (k = 0; rc == GDEFSTOR_OK && k < n->sort_count; k++) {
    const GDEFSTOR_NestedSort * s = &n->sorts[k];
    Class cls;
    int personal = 0;
    if (s->size != sizeof(GDEFSTOR_NestedSort) || s->key.flags != 0 ||
        s->key.node >= p->q->node_count || p->info[s->key.node].home != i ||
        !below(p, s->key.node, i)) {
      return GDEFSTOR_ERR_INVALID;
    }
    rc = node_class(p, &s->key, &cls, &personal);
    if (rc == GDEFSTOR_OK && personal) {
      rc = GDEFSTOR_ERR_INVALID;
    }
  }
  return rc;
}

static GDEFSTOR_Result check_column(Port * p,
    const GDEFSTOR_NestedColumn * col) {
  const GDEFSTOR_QueryOperand * o = &col->operand;
  Class cls;
  int personal;
  if (col->size != sizeof(GDEFSTOR_NestedColumn) || o->flags != 0 ||
      o->node >= p->q->node_count || p->info[o->node].home == NONE) {
    return GDEFSTOR_ERR_INVALID;
  }
  if (o->kind == 0) {
    size_t count;
    const GDEFSTOR_NestedTarget * tg = targets_of(p, o->node, &count);
    size_t k;
    if (col->tests == NULL || col->test_count != count) {
      return GDEFSTOR_ERR_INVALID;
    }
    for (k = 0; k < count; k++) {
      const GDEFSTOR_Type * t = target_type(p, &tg[k]);
      GDEFSTOR_Result rc;
      if (t == NULL) {
        return GDEFSTOR_ERR_INTERNAL;
      }
      if (col->tests[k] == NULL) {
        return GDEFSTOR_ERR_INVALID;
      }
      rc = where_and_exists(p, col->tests[k], t);
      if (rc != GDEFSTOR_OK) {
        return rc;
      }
    }
    return GDEFSTOR_OK;
  }
  if (col->tests != NULL || col->test_count != 0) {
    return GDEFSTOR_ERR_INVALID;
  }
  return node_class(p, o, &cls, &personal);
}

/* The whole query, before anything is read. */
static GDEFSTOR_Result check_query(Port * p) {
  const GDEFSTOR_NestedQuery * q = p->q;
  GDEFSTOR_Result rc = GDEFSTOR_OK;
  size_t lists = 0;
  size_t i;
  if (q->node_count == 0 || q->nodes == NULL ||
      (q->columns == NULL && q->column_count != 0) ||
      (q->languages == NULL && q->language_count != 0)) {
    return GDEFSTOR_ERR_INVALID;
  }
  if (q->node_count > GDEFSTOR_NESTED_MAX_NODES ||
      q->column_count > GDEFSTOR_NESTED_MAX_COLUMNS ||
      q->language_count > GDEFSTOR_QUERY_MAX_LANGUAGES) {
    return GDEFSTOR_ERR_LIMIT;
  }
  for (i = 0; i < q->language_count; i++) {
    if (!gdefstor_model_lang_ok(q->languages[i].tag, q->languages[i].len)) {
      return GDEFSTOR_ERR_INVALID;
    }
  }
  p->info = (NodeInfo *)gdefstor_mem0(p->c.store->alloc,
      q->node_count * sizeof *p->info);
  if (p->info == NULL) {
    return GDEFSTOR_ERR_OOM;
  }
  /* The tree first: a predicate reads nodes below its own. */
  for (i = 0; rc == GDEFSTOR_OK && i < q->node_count; i++) {
    rc = check_shape(p, i);
    if (rc == GDEFSTOR_OK && i > 0 && p->info[i].home == i) {
      lists += 1;
      if (lists > GDEFSTOR_NESTED_MAX_LISTS) {
        rc = GDEFSTOR_ERR_LIMIT;
      }
    }
  }
  for (i = 0; rc == GDEFSTOR_OK && i < q->node_count; i++) {
    rc = check_move(p, i);
  }
  for (i = 0; rc == GDEFSTOR_OK && i < q->node_count; i++) {
    rc = check_predicates(p, i);
  }
  for (i = 0; rc == GDEFSTOR_OK && i < q->column_count; i++) {
    rc = check_column(p, &q->columns[i]);
  }
  return rc;
}

/* ---- the rows a backend answered ------------------------------------------ */

/* One open list while the rows are walked. */
typedef struct Level {
  size_t node;
  uint64_t item;
  uint64_t total;
} Level;

static int list_done(const GDEFSTOR_NestedQuery * q, const Level * l) {
  uint64_t cap = q->nodes[l->node].cap;
  uint64_t want = cap != 0 && cap < l->total ? cap : l->total;
  return l->item == want;
}

/* Depth first, numbered from 1 to min(total, cap), within the budget. */
static int rows_ok(const Port * p, const GDEFSTOR_ModelNestedHits * h) {
  uint64_t want;
  const GDEFSTOR_NestedQuery * q = p->q;
  Level open[GDEFSTOR_NESTED_MAX_DEPTH];
  size_t depth = 0; /* the lists open */
  uint64_t position = 0;
  uint64_t base = 0;
  size_t i;
  size_t k;
  if (h->column_count != q->column_count ||
      (h->count != 0 && h->rows == NULL) ||
      (q->row_budget != 0 && h->count > q->row_budget)) {
    return 0;
  }
  for (i = 0; i < h->count; i++) {
    const GDEFSTOR_ModelNestedRow * r = &h->rows[i];
    size_t d = r->pair_count;
    if ((q->column_count != 0 && r->values == NULL) ||
        d > GDEFSTOR_NESTED_MAX_DEPTH) {
      return 0;
    }
    for (k = d; k < GDEFSTOR_NESTED_MAX_DEPTH; k++) {
      if (r->list_node[k] != 0 || r->item[k] != 0) {
        return 0;
      }
    }
    /* The lists deeper than this row are over. */
    while (depth > d) {
      if (!list_done(q, &open[--depth])) {
        return 0;
      }
    }
    if (r->node == 0) {
      if (d != 0 || r->list_total != 0 || r->position != position + 1) {
        return 0;
      }
      position += 1;
      base += 1;
      continue;
    }
    if (r->position != position || position == 0 || d == 0 ||
        r->node >= q->node_count || p->info[r->node].home != r->node ||
        p->info[r->node].depth != d || r->list_node[d - 1] != r->node ||
        r->list_total == 0 || depth < d - 1) {
      return 0;
    }
    for (k = 0; k + 1 < d; k++) {
      if (r->list_node[k] != open[k].node || r->item[k] != open[k].item) {
        return 0;
      }
    }
    /* The list above it is its nearest listed one. */
    {
      size_t up = q->nodes[r->node].parent;
      size_t above = d == 1 ? 0 : open[d - 2].node;
      if (p->info[up].home != above) {
        return 0;
      }
    }
    if (depth == d && open[d - 1].node == r->node) {
      if (r->item[d - 1] != open[d - 1].item + 1 ||
          r->list_total != open[d - 1].total) {
        return 0;
      }
      open[d - 1].item += 1;
    } else {
      if ((depth == d && (r->node < open[d - 1].node ||
                             !list_done(q, &open[d - 1]))) ||
          r->item[d - 1] != 1) {
        return 0;
      }
      open[d - 1].node = r->node;
      open[d - 1].item = 1;
      open[d - 1].total = r->list_total;
      depth = d;
    }
    if (q->nodes[r->node].cap != 0 && r->item[d - 1] > q->nodes[r->node].cap) {
      return 0;
    }
  }
  while (depth > 0) {
    if (!list_done(q, &open[--depth])) {
      return 0;
    }
  }
  if (q->skip_total) {
    return h->total == 0 && (q->limit == 0 || base <= q->limit);
  }
  /* The page is every match after the offset, up to the limit. */
  want = h->total > q->offset ? h->total - q->offset : 0;
  if (q->limit != 0 && want > q->limit) {
    want = q->limit;
  }
  return base == want;
}

/* ---- the entry points ----------------------------------------------------- */

static void port_release(Port * p) {
  size_t i;
  check_release(&p->c);
  for (i = 0; i < p->ntypes; i++) {
    gdefstor_type_free(p->types[i]);
  }
  gcu_allocator_free(p->c.store->alloc, p->types);
  gcu_allocator_free(p->c.store->alloc, p->info);
}

static void plan_of(const Port * p, GDEFSTOR_ModelNestedPlan * plan) {
  memset(plan, 0, sizeof *plan);
  plan->alloc = p->c.store->alloc;
  plan->query = p->q;
  plan->types = (const GDEFSTOR_Type * const *)p->types;
  plan->type_count = p->ntypes;
}

GDEFSTOR_Result gdefstor_write_nested_check(GDEFSTOR_Write * write,
    const GDEFSTOR_NestedQuery * query) {
  Port p;
  GDEFSTOR_ModelNestedPlan plan;
  GDEFSTOR_Store * store;
  void * txn = NULL;
  GDEFSTOR_Result rc;
  if (write == NULL || !write->alive || write->store == NULL ||
      query == NULL || query->size != sizeof(GDEFSTOR_NestedQuery)) {
    return GDEFSTOR_ERR_INVALID;
  }
  store = write->store;
  rc = gdefstor_model_ready(store);
  if (rc == GDEFSTOR_OK) {
    rc = gdefstor_model_txn(write, &txn);
  }
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  memset(&p, 0, sizeof p);
  p.q = query;
  p.c.store = store;
  p.c.tenant = write->tenant;
  p.c.tenant_len = write->tenant_len;
  p.c.txn = txn;
  rc = check_query(&p);
  if (rc == GDEFSTOR_OK && store->model.nested_check != NULL) {
    plan_of(&p, &plan);
    rc = store->model.nested_check(store->model.nested_ctx, txn, &plan);
    if (rc != GDEFSTOR_OK && rc != GDEFSTOR_ERR_LIMIT &&
        rc != GDEFSTOR_ERR_INVALID && rc != GDEFSTOR_ERR_UNSUPPORTED &&
        rc != GDEFSTOR_ERR_OOM) {
      rc = gdefstor_model_break(write, rc);
    }
  }
  port_release(&p);
  return rc;
}

GDEFSTOR_Result gdefstor_nested_query(GDEFSTOR_Store * store,
    const char * tenant, size_t tenant_len, const GDEFSTOR_NestedQuery * query,
    GDEFSTOR_NestedResult ** out_result) {
  Port p;
  GDEFSTOR_ModelNestedPlan plan;
  GDEFSTOR_NestedResult * r = NULL;
  GDEFSTOR_Result rc;
  if (store == NULL || query == NULL || out_result == NULL ||
      query->size != sizeof(GDEFSTOR_NestedQuery)) {
    return GDEFSTOR_ERR_INVALID;
  }
  rc = gdefstor_model_ready(store);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  if (!gdefstor_span_ok(tenant, tenant_len, store->limits.max_tenant_bytes)) {
    return GDEFSTOR_ERR_INVALID;
  }
  memset(&p, 0, sizeof p);
  p.q = query;
  p.c.store = store;
  p.c.tenant = tenant;
  p.c.tenant_len = tenant_len;
  rc = check_query(&p);
  if (rc == GDEFSTOR_OK) {
    r = (GDEFSTOR_NestedResult *)gdefstor_mem0(store->alloc, sizeof *r);
    if (r == NULL) {
      rc = GDEFSTOR_ERR_OOM;
    }
  }
  if (rc == GDEFSTOR_OK) {
    r->alloc = store->alloc;
    r->has_total = !query->skip_total;
    plan_of(&p, &plan);
    rc = store->model.nested_query(store->model.nested_ctx, tenant, tenant_len,
        &plan, &r->hits);
    if (r->hits.rows != NULL && r->hits.column_count != query->column_count) {
      /* The rows hold one value per column of the query, whatever the backend
       * says: the release below must go by that. */
      r->hits.column_count = query->column_count;
      rc = GDEFSTOR_ERR_INTERNAL;
    }
    if (rc == GDEFSTOR_OK && !rows_ok(&p, &r->hits)) {
      rc = GDEFSTOR_ERR_INTERNAL;
    }
  }
  if (rc == GDEFSTOR_OK) {
    *out_result = r;
  } else {
    gdefstor_nested_result_free(r);
  }
  port_release(&p);
  return rc;
}

/* ---- the result ----------------------------------------------------------- */

void gdefstor_model_nested_hits_release(const GDEFSTOR_Allocator * alloc,
    GDEFSTOR_ModelNestedHits * hits) {
  size_t i;
  size_t k;
  if (hits == NULL) {
    return;
  }
  for (i = 0; hits->rows != NULL && i < hits->count; i++) {
    GDEFSTOR_ModelNestedValue * v = hits->rows[i].values;
    for (k = 0; v != NULL && k < hits->column_count; k++) {
      gdefstor_model_value_clear(alloc, &v[k].value);
      gcu_allocator_free(alloc, v[k].language);
    }
    gcu_allocator_free(alloc, v);
  }
  gcu_allocator_free(alloc, hits->rows);
  memset(hits, 0, sizeof *hits);
}

void gdefstor_nested_result_free(GDEFSTOR_NestedResult * r) {
  if (r == NULL) {
    return;
  }
  gdefstor_model_nested_hits_release(r->alloc, &r->hits);
  gcu_allocator_free(r->alloc, r);
}

size_t gdefstor_nested_result_rows(const GDEFSTOR_NestedResult * r) {
  return r == NULL ? 0 : r->hits.count;
}

int gdefstor_nested_result_total(const GDEFSTOR_NestedResult * r,
    uint64_t * out_total) {
  if (r == NULL || out_total == NULL || !r->has_total) {
    return 0;
  }
  *out_total = r->hits.total;
  return 1;
}

GDEFSTOR_Result gdefstor_nested_result_row(const GDEFSTOR_NestedResult * r,
    size_t row, GDEFSTOR_NestedRow * out) {
  const GDEFSTOR_ModelNestedRow * x;
  size_t k;
  if (r == NULL || out == NULL || out->size != sizeof(GDEFSTOR_NestedRow) ||
      row >= r->hits.count) {
    return GDEFSTOR_ERR_INVALID;
  }
  x = &r->hits.rows[row];
  out->node = x->node;
  out->position = x->position;
  out->pair_count = x->pair_count;
  for (k = 0; k < GDEFSTOR_NESTED_MAX_DEPTH; k++) {
    out->list_node[k] = x->list_node[k];
    out->item[k] = x->item[k];
  }
  out->list_total = x->list_total;
  return GDEFSTOR_OK;
}

GDEFSTOR_Result gdefstor_nested_result_value(const GDEFSTOR_NestedResult * r,
    size_t row, size_t column, GDEFSTOR_NestedValue * out) {
  const GDEFSTOR_ModelNestedValue * v;
  if (r == NULL || out == NULL || out->size != sizeof(GDEFSTOR_NestedValue) ||
      row >= r->hits.count || column >= r->hits.column_count) {
    return GDEFSTOR_ERR_INVALID;
  }
  v = &r->hits.rows[row].values[column];
  out->value = v->value;
  out->language = v->language;
  out->language_len = v->language_len;
  return GDEFSTOR_OK;
}
