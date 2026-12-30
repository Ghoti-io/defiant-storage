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
 * The saved language copies (model.h): which copies each type has, keeping
 * their rows in the write that changes a value, and building them in
 * batches. A backend stores the catalog and the rows (model_backend.h); what
 * they are is decided here, and what a row holds is composed by the reference
 * engine (model_query.c).
 */

#include <ghoti.io/defiant-storage/defiant-storage.h>
#include "model_internal.h"

#include <ghoti.io/cutil/allocator.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- the reduction ------------------------------------------------------- */

static int tag_is(const char * a, size_t an, const char * b, size_t bn) {
  return an == bn && memcmp(a, b, an) == 0;
}

size_t gdefstor_model_copy_chain(const GDEFSTOR_QueryLanguage * order,
    size_t count, const GDEFSTOR_ModelCopyTag * tags, size_t tag_count,
    GDEFSTOR_QueryLanguage * out) {
  size_t n = 0;
  size_t last = 0; /* one past the last translated tag kept */
  size_t i;
  if (order == NULL || out == NULL || (tags == NULL && tag_count != 0)) {
    return 0;
  }
  for (i = 0; i < count; i++) {
    int used = 0;
    int translated = 0;
    int again = 0;
    size_t k;
    for (k = 0; k < tag_count; k++) {
      if (tag_is(order[i].tag, order[i].len, tags[k].language,
              tags[k].language_len)) {
        used = used || tags[k].translated || tags[k].source;
        translated = translated || tags[k].translated;
      }
    }
    for (k = 0; k < n; k++) {
      again = again || tag_is(order[i].tag, order[i].len, out[k].tag,
                           out[k].len);
    }
    if (!used || again) {
      continue;
    }
    out[n++] = order[i];
    if (translated) {
      last = n;
    }
  }
  return last;
}

/* ---- the catalog, loaded ------------------------------------------------- */

typedef struct Text {
  char * p;
  size_t len;
} Text;

typedef struct Texts {
  Text * v;
  size_t n;
  size_t cap;
} Texts;

typedef struct CTag {
  Text type;
  Text language;
  int translated;
  int source;
} CTag;

typedef struct CCopy {
  Text type;
  uint64_t number;
  Text chain;
  Text fields;
  uint64_t cursor;
  int ready;
  int dropped;
} CCopy;

typedef struct Cat {
  const GDEFSTOR_Allocator * alloc;
  Texts wanted;
  CTag * tags;
  size_t ntags;
  size_t captags;
  CCopy * copies;
  size_t ncopies;
  size_t capcopies;
} Cat;

static GDEFSTOR_Result text_set(const GDEFSTOR_Allocator * alloc, Text * t,
    const char * p, size_t n) {
  t->p = gdefstor_dup(alloc, n == 0 ? "" : p, n);
  t->len = n;
  return t->p == NULL ? GDEFSTOR_ERR_OOM : GDEFSTOR_OK;
}

/* Room for one more element of @p size bytes. */
static GDEFSTOR_Result grow(const GDEFSTOR_Allocator * alloc, void * array,
    size_t n, size_t * cap, size_t size) {
  void ** v = (void **)array;
  void * next;
  size_t grown;
  if (n < *cap) {
    return GDEFSTOR_OK;
  }
  grown = *cap == 0 ? 8 : *cap * 2;
  next = gcu_allocator_realloc(alloc, *v, grown * size);
  if (next == NULL) {
    return GDEFSTOR_ERR_OOM;
  }
  *v = next;
  *cap = grown;
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result texts_add(const GDEFSTOR_Allocator * alloc, Texts * l,
    const char * p, size_t n) {
  GDEFSTOR_Result rc = grow(alloc, &l->v, l->n, &l->cap, sizeof *l->v);
  if (rc == GDEFSTOR_OK) {
    rc = text_set(alloc, &l->v[l->n], p, n);
  }
  if (rc == GDEFSTOR_OK) {
    l->n += 1;
  }
  return rc;
}

static int texts_has(const Texts * l, const char * p, size_t n) {
  size_t i;
  for (i = 0; i < l->n; i++) {
    if (tag_is(l->v[i].p, l->v[i].len, p, n)) {
      return 1;
    }
  }
  return 0;
}

static void texts_release(const GDEFSTOR_Allocator * alloc, Texts * l) {
  size_t i;
  for (i = 0; i < l->n; i++) {
    gcu_allocator_free(alloc, l->v[i].p);
  }
  gcu_allocator_free(alloc, l->v);
  memset(l, 0, sizeof *l);
}

static void cat_release(Cat * c) {
  size_t i;
  texts_release(c->alloc, &c->wanted);
  for (i = 0; i < c->ntags; i++) {
    gcu_allocator_free(c->alloc, c->tags[i].type.p);
    gcu_allocator_free(c->alloc, c->tags[i].language.p);
  }
  gcu_allocator_free(c->alloc, c->tags);
  for (i = 0; i < c->ncopies; i++) {
    gcu_allocator_free(c->alloc, c->copies[i].type.p);
    gcu_allocator_free(c->alloc, c->copies[i].chain.p);
    gcu_allocator_free(c->alloc, c->copies[i].fields.p);
  }
  gcu_allocator_free(c->alloc, c->copies);
  memset(c, 0, sizeof *c);
}

static GDEFSTOR_Result on_wanted(void * ctx, const char * chain,
    size_t chain_len) {
  Cat * c = (Cat *)ctx;
  return texts_add(c->alloc, &c->wanted, chain, chain_len);
}

static GDEFSTOR_Result on_tag(void * ctx, const char * type, size_t type_len,
    const GDEFSTOR_ModelCopyTag * tag) {
  Cat * c = (Cat *)ctx;
  CTag * t;
  GDEFSTOR_Result rc;
  if (!gdefstor_model_lang_ok(tag->language, tag->language_len)) {
    return GDEFSTOR_ERR_CORRUPT;
  }
  rc = grow(c->alloc, &c->tags, c->ntags, &c->captags, sizeof *c->tags);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  t = &c->tags[c->ntags];
  memset(t, 0, sizeof *t);
  c->ntags += 1;
  t->translated = tag->translated != 0;
  t->source = tag->source != 0;
  rc = text_set(c->alloc, &t->type, type, type_len);
  if (rc == GDEFSTOR_OK) {
    rc = text_set(c->alloc, &t->language, tag->language, tag->language_len);
  }
  return rc;
}

static GDEFSTOR_Result on_copy(void * ctx, const GDEFSTOR_ModelCopy * copy) {
  Cat * c = (Cat *)ctx;
  CCopy * o;
  GDEFSTOR_Result rc = grow(c->alloc, &c->copies, c->ncopies, &c->capcopies,
      sizeof *c->copies);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  o = &c->copies[c->ncopies];
  memset(o, 0, sizeof *o);
  c->ncopies += 1;
  o->number = copy->number;
  o->cursor = copy->cursor;
  o->ready = copy->ready != 0;
  o->dropped = copy->dropped != 0;
  rc = text_set(c->alloc, &o->type, copy->type, copy->type_len);
  if (rc == GDEFSTOR_OK) {
    rc = text_set(c->alloc, &o->chain, copy->chain, copy->chain_len);
  }
  if (rc == GDEFSTOR_OK) {
    rc = text_set(c->alloc, &o->fields, copy->fields, copy->fields_len);
  }
  return rc;
}

static GDEFSTOR_Result cat_load(GDEFSTOR_Store * store, void * txn,
    const char * tenant, size_t tenant_len, const char * type,
    size_t type_len, Cat * out) {
  GDEFSTOR_ModelCopyVisitor v;
  GDEFSTOR_Result rc;
  memset(out, 0, sizeof *out);
  out->alloc = store->alloc;
  memset(&v, 0, sizeof v);
  v.ctx = out;
  v.wanted = on_wanted;
  v.tag = on_tag;
  v.copy = on_copy;
  rc = store->model.copy_load(store->model.copy_ctx, txn, tenant, tenant_len,
      type, type_len, &v);
  if (rc != GDEFSTOR_OK) {
    cat_release(out);
  }
  return rc;
}

static GDEFSTOR_ModelCopy as_model(const CCopy * c) {
  GDEFSTOR_ModelCopy m;
  memset(&m, 0, sizeof m);
  m.type = c->type.p;
  m.type_len = c->type.len;
  m.number = c->number;
  m.chain = c->chain.p;
  m.chain_len = c->chain.len;
  m.fields = c->fields.p;
  m.fields_len = c->fields.len;
  m.cursor = c->cursor;
  m.ready = c->ready;
  m.dropped = c->dropped;
  return m;
}

static GDEFSTOR_Result put_copy(GDEFSTOR_Store * store, void * txn,
    const CCopy * c) {
  GDEFSTOR_ModelCopy m = as_model(c);
  return store->model.copy_put(store->model.copy_ctx, txn, &m);
}

/* ---- deriving a type's copies -------------------------------------------- */

static int u32_cmp(const void * a, const void * b) {
  uint32_t x = *(const uint32_t *)a;
  uint32_t y = *(const uint32_t *)b;
  return x < y ? -1 : (x > y ? 1 : 0);
}

/* The ids of the fields a copy of @p type holds, as the catalog spells them:
 * empty for a type with none. */
static GDEFSTOR_Result copied_fields(const GDEFSTOR_Allocator * alloc,
    const GDEFSTOR_Type * type, char ** out, size_t * out_len) {
  uint32_t * ids;
  size_t n = 0;
  size_t i;
  size_t cap = 0;
  GDEFSTOR_Result rc = GDEFSTOR_OK;
  *out = NULL;
  *out_len = 0;
  ids = (uint32_t *)gdefstor_mem(alloc, (type->n + 1) * sizeof *ids);
  if (ids == NULL) {
    return GDEFSTOR_ERR_OOM;
  }
  for (i = 0; i < type->n; i++) {
    if (gdefstor_model_copied(&type->f[i])) {
      ids[n++] = type->f[i].id;
    }
  }
  qsort(ids, n, sizeof *ids, u32_cmp);
  for (i = 0; rc == GDEFSTOR_OK && i < n; i++) {
    char one[16];
    int w = snprintf(one, sizeof one, "%s%u", i == 0 ? "" : ",",
        (unsigned)ids[i]);
    rc = gdefstor_buf_append(out, out_len, &cap, alloc, one, (size_t)w);
  }
  gcu_allocator_free(alloc, ids);
  if (rc != GDEFSTOR_OK) {
    gcu_allocator_free(alloc, *out);
    *out = NULL;
    *out_len = 0;
  }
  return rc;
}

/* The effective chain of the wanted chain @p chain for a type whose languages
 * are @p tags, as text: appended to @p out unless empty or there already. */
static GDEFSTOR_Result wanted_chain(const GDEFSTOR_Allocator * alloc,
    const Text * chain, const GDEFSTOR_ModelCopyTag * tags, size_t ntags,
    Texts * out) {
  GDEFSTOR_QueryLanguage order[GDEFSTOR_QUERY_MAX_LANGUAGES];
  GDEFSTOR_QueryLanguage kept[GDEFSTOR_QUERY_MAX_LANGUAGES];
  char * text = NULL;
  size_t len = 0;
  size_t cap = 0;
  size_t n = 0;
  size_t at = 0;
  size_t end;
  size_t m;
  size_t i;
  GDEFSTOR_Result rc = GDEFSTOR_OK;
  for (end = 0; end <= chain->len; end++) {
    if (end == chain->len || chain->p[end] == ',') {
      if (n == GDEFSTOR_QUERY_MAX_LANGUAGES || end == at) {
        return GDEFSTOR_ERR_CORRUPT;
      }
      order[n].tag = chain->p + at;
      order[n].len = end - at;
      n += 1;
      at = end + 1;
    }
  }
  m = gdefstor_model_copy_chain(order, n, tags, ntags, kept);
  for (i = 0; rc == GDEFSTOR_OK && i < m; i++) {
    if (i > 0) {
      rc = gdefstor_buf_append(&text, &len, &cap, alloc, ",", 1);
    }
    if (rc == GDEFSTOR_OK) {
      rc = gdefstor_buf_append(&text, &len, &cap, alloc, kept[i].tag,
          kept[i].len);
    }
  }
  if (rc == GDEFSTOR_OK && m > 0 && !texts_has(out, text, len)) {
    rc = texts_add(alloc, out, text, len);
  }
  gcu_allocator_free(alloc, text);
  return rc;
}

static GDEFSTOR_Result saw_entity(void * ctx,
    const GDEFSTOR_ModelEntity * e) {
  (void)e;
  *(int *)ctx = 1;
  return GDEFSTOR_OK;
}

/*
 * Derive the copies @p type should have from the wanted chains, its languages
 * and its copied fields, and make the catalog say so: a copy that is wanted
 * and there is left alone; one that is wanted and not there is added, pending
 * (ready at once when the type has no saved record); one there and not wanted
 * is marked dropped, its rows purged later by its number. @p cat holds the
 * type's tags and copies, and is brought up to date.
 */
static GDEFSTOR_Result copy_sync(GDEFSTOR_Store * store, void * txn,
    const GDEFSTOR_Type * type, Cat * cat) {
  const GDEFSTOR_Allocator * alloc = store->alloc;
  GDEFSTOR_ModelCopyTag * tags = NULL;
  Texts want;
  char * fields = NULL;
  size_t fields_len = 0;
  size_t ntags = 0;
  size_t i;
  size_t k;
  int saved = -1; /* unknown until a copy is added */
  GDEFSTOR_Result rc;
  memset(&want, 0, sizeof want);
  rc = copied_fields(alloc, type, &fields, &fields_len);
  if (rc == GDEFSTOR_OK) {
    tags = (GDEFSTOR_ModelCopyTag *)gdefstor_mem0(alloc,
        (cat->ntags + 1) * sizeof *tags);
    if (tags == NULL) {
      rc = GDEFSTOR_ERR_OOM;
    }
  }
  for (i = 0; rc == GDEFSTOR_OK && i < cat->ntags; i++) {
    const CTag * t = &cat->tags[i];
    if (tag_is(t->type.p, t->type.len, type->name, type->name_len)) {
      tags[ntags].language = t->language.p;
      tags[ntags].language_len = t->language.len;
      tags[ntags].translated = t->translated;
      tags[ntags].source = t->source;
      ntags += 1;
    }
  }
  for (i = 0; rc == GDEFSTOR_OK && fields_len != 0 && i < cat->wanted.n; i++) {
    rc = wanted_chain(alloc, &cat->wanted.v[i], tags, ntags, &want);
  }
  /* What is there: kept when wanted as it is, else dropped. */
  for (i = 0; rc == GDEFSTOR_OK && i < cat->ncopies; i++) {
    CCopy * c = &cat->copies[i];
    if (c->dropped ||
        !tag_is(c->type.p, c->type.len, type->name, type->name_len)) {
      continue;
    }
    for (k = 0; k < want.n; k++) {
      if (tag_is(want.v[k].p, want.v[k].len, c->chain.p, c->chain.len) &&
          tag_is(fields == NULL ? "" : fields, fields_len, c->fields.p,
              c->fields.len)) {
        break;
      }
    }
    if (k < want.n) {
      /* There already: not to be added. */
      gcu_allocator_free(alloc, want.v[k].p);
      want.v[k] = want.v[--want.n];
      continue;
    }
    c->dropped = 1;
    rc = put_copy(store, txn, c);
  }
  /* What is left is new. */
  for (i = 0; rc == GDEFSTOR_OK && i < want.n; i++) {
    CCopy c;
    if (saved < 0) {
      GDEFSTOR_ModelVisitor v;
      memset(&v, 0, sizeof v);
      saved = 0;
      v.ctx = &saved;
      v.entity = saw_entity;
      rc = store->model.copy_records(store->model.copy_ctx, txn, type->name,
          type->name_len, 0, 1, &v);
      if (rc != GDEFSTOR_OK) {
        break;
      }
    }
    memset(&c, 0, sizeof c);
    c.type.p = type->name;
    c.type.len = type->name_len;
    c.chain = want.v[i];
    c.fields.p = fields;
    c.fields.len = fields_len;
    c.ready = !saved;
    rc = store->model.copy_number(store->model.copy_ctx, txn, &c.number);
    if (rc == GDEFSTOR_OK) {
      rc = put_copy(store, txn, &c);
    }
    if (rc == GDEFSTOR_OK) {
      CCopy * o;
      rc = grow(alloc, &cat->copies, cat->ncopies, &cat->capcopies,
          sizeof *cat->copies);
      if (rc != GDEFSTOR_OK) {
        break;
      }
      o = &cat->copies[cat->ncopies];
      memset(o, 0, sizeof *o);
      cat->ncopies += 1;
      o->number = c.number;
      o->ready = c.ready;
      rc = text_set(alloc, &o->type, c.type.p, c.type.len);
      if (rc == GDEFSTOR_OK) {
        rc = text_set(alloc, &o->chain, c.chain.p, c.chain.len);
      }
      if (rc == GDEFSTOR_OK) {
        rc = text_set(alloc, &o->fields, c.fields.p, c.fields.len);
      }
    }
  }
  texts_release(alloc, &want);
  gcu_allocator_free(alloc, fields);
  gcu_allocator_free(alloc, tags);
  return rc;
}

/* ---- keeping rows -------------------------------------------------------- */

/* Replace entity @p row's rows of the @p count copies @p wants with what its
 * current items show. */
static GDEFSTOR_Result copy_entity(GDEFSTOR_Store * store, void * txn,
    const char * tenant, size_t tenant_len, const GDEFSTOR_Type * type,
    uint64_t row, const char * source, size_t source_len,
    const GDEFSTOR_CopyWant * wants, size_t count) {
  GDEFSTOR_CopyRows rows;
  uint64_t * numbers;
  size_t i;
  GDEFSTOR_Result rc;
  numbers = (uint64_t *)gdefstor_mem(store->alloc, count * sizeof *numbers);
  if (numbers == NULL) {
    return GDEFSTOR_ERR_OOM;
  }
  for (i = 0; i < count; i++) {
    numbers[i] = wants[i].number;
  }
  rc = gdefstor_model_copy_rows(store, txn, tenant, tenant_len, type, row,
      source, source_len, wants, count, &rows);
  if (rc == GDEFSTOR_OK) {
    rc = store->model.copy_write(store->model.copy_ctx, txn, type, row,
        numbers, count, rows.v, rows.n);
    gdefstor_model_copy_rows_release(store->alloc, &rows);
  }
  gcu_allocator_free(store->alloc, numbers);
  return rc;
}

/* Record that @p type has a record written in @p tag, when that is new. */
static GDEFSTOR_Result note_tag(GDEFSTOR_Store * store, void * txn,
    const GDEFSTOR_Type * type, Cat * cat, const char * tag, size_t len,
    int translated, int source) {
  GDEFSTOR_ModelCopyTag m;
  CTag * t = NULL;
  size_t i;
  GDEFSTOR_Result rc;
  for (i = 0; i < cat->ntags; i++) {
    if (tag_is(cat->tags[i].type.p, cat->tags[i].type.len, type->name,
            type->name_len) &&
        tag_is(cat->tags[i].language.p, cat->tags[i].language.len, tag, len)) {
      t = &cat->tags[i];
      break;
    }
  }
  if (t != NULL && t->translated >= translated && t->source >= source) {
    return GDEFSTOR_OK;
  }
  memset(&m, 0, sizeof m);
  m.language = tag;
  m.language_len = len;
  m.translated = translated;
  m.source = source;
  rc = store->model.copy_tag(store->model.copy_ctx, txn, type->name,
      type->name_len, &m);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  if (t != NULL) {
    t->translated = t->translated || translated;
    t->source = t->source || source;
    return GDEFSTOR_OK;
  }
  return on_tag(cat, type->name, type->name_len, &m);
}

GDEFSTOR_Result gdefstor_model_copies_saved(GDEFSTOR_Write * write, void * txn,
    const GDEFSTOR_Type * type, uint64_t row, const char * source,
    size_t source_len, const GDEFSTOR_QueryLanguage * touched,
    size_t touched_count) {
  GDEFSTOR_Store * store = write->store;
  GDEFSTOR_CopyWant * wants = NULL;
  size_t n = 0;
  size_t i;
  Cat cat;
  GDEFSTOR_Result rc = cat_load(store, txn, write->tenant, write->tenant_len,
      type->name, type->name_len, &cat);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  rc = note_tag(store, txn, type, &cat, source, source_len, 0, 1);
  for (i = 0; rc == GDEFSTOR_OK && i < touched_count; i++) {
    if (!tag_is(touched[i].tag, touched[i].len, source, source_len)) {
      rc = note_tag(store, txn, type, &cat, touched[i].tag, touched[i].len, 1,
          0);
    }
  }
  if (rc == GDEFSTOR_OK) {
    rc = copy_sync(store, txn, type, &cat);
  }
  if (rc == GDEFSTOR_OK && cat.ncopies > 0) {
    wants = (GDEFSTOR_CopyWant *)gdefstor_mem(store->alloc,
        cat.ncopies * sizeof *wants);
    if (wants == NULL) {
      rc = GDEFSTOR_ERR_OOM;
    }
  }
  /* Every copy of the type, ready or pending. */
  for (i = 0; rc == GDEFSTOR_OK && i < cat.ncopies; i++) {
    const CCopy * c = &cat.copies[i];
    if (!c->dropped) {
      wants[n].number = c->number;
      wants[n].chain = c->chain.p;
      wants[n].chain_len = c->chain.len;
      n += 1;
    }
  }
  if (rc == GDEFSTOR_OK && n > 0) {
    rc = copy_entity(store, txn, write->tenant, write->tenant_len, type, row,
        source, source_len, wants, n);
  }
  gcu_allocator_free(store->alloc, wants);
  cat_release(&cat);
  return rc;
}

GDEFSTOR_Result gdefstor_model_copies_sync(GDEFSTOR_Write * write, void * txn,
    const GDEFSTOR_Type * type) {
  Cat cat;
  GDEFSTOR_Result rc = cat_load(write->store, txn, write->tenant,
      write->tenant_len, type->name, type->name_len, &cat);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  rc = copy_sync(write->store, txn, type, &cat);
  cat_release(&cat);
  return rc;
}

/* ---- every declared type ------------------------------------------------- */

typedef struct Names {
  const GDEFSTOR_Allocator * alloc;
  Texts l;
} Names;

static GDEFSTOR_Result on_type_name(void * ctx, const char * name,
    size_t name_len, const uint8_t * text, size_t text_len) {
  Names * n = (Names *)ctx;
  (void)text;
  (void)text_len;
  return texts_add(n->alloc, &n->l, name, name_len);
}

static GDEFSTOR_Result sync_all(GDEFSTOR_Write * write, void * txn) {
  GDEFSTOR_Store * store = write->store;
  GDEFSTOR_ModelVisitor v;
  Names names;
  size_t i;
  GDEFSTOR_Result rc;
  memset(&names, 0, sizeof names);
  names.alloc = store->alloc;
  memset(&v, 0, sizeof v);
  v.ctx = &names;
  v.type = on_type_name;
  rc = store->model.type_list(store->model.ctx, txn, write->tenant,
      write->tenant_len, &v);
  for (i = 0; rc == GDEFSTOR_OK && i < names.l.n; i++) {
    GDEFSTOR_Type * type = NULL;
    rc = gdefstor_model_type_load(store, txn, write->tenant, write->tenant_len,
        names.l.v[i].p, names.l.v[i].len, &type);
    if (rc == GDEFSTOR_OK) {
      rc = gdefstor_model_copies_sync(write, txn, type);
    }
    gdefstor_type_free(type);
  }
  texts_release(store->alloc, &names.l);
  return rc;
}

GDEFSTOR_Result gdefstor_model_copies_rebuilt(GDEFSTOR_Write * write,
    void * txn) {
  Cat cat;
  size_t i;
  GDEFSTOR_Result rc = cat_load(write->store, txn, write->tenant,
      write->tenant_len, NULL, 0, &cat);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  for (i = 0; rc == GDEFSTOR_OK && i < cat.ncopies; i++) {
    if (!cat.copies[i].dropped) {
      cat.copies[i].dropped = 1;
      rc = put_copy(write->store, txn, &cat.copies[i]);
    }
  }
  cat_release(&cat);
  return rc == GDEFSTOR_OK ? sync_all(write, txn) : rc;
}

/* ---- the wanted chains --------------------------------------------------- */

GDEFSTOR_Result gdefstor_copies_set(GDEFSTOR_Write * write,
    const GDEFSTOR_CopyChain * chains, size_t count) {
  GDEFSTOR_Store * store;
  const GDEFSTOR_Allocator * alloc;
  GDEFSTOR_ModelText * list = NULL;
  Texts want;
  Cat cat;
  void * txn = NULL;
  size_t i;
  size_t k;
  int same;
  GDEFSTOR_Result rc = GDEFSTOR_OK;
  if (write == NULL || !write->alive || write->store == NULL ||
      count > GDEFSTOR_COPIES_MAX_CHAINS || (chains == NULL && count != 0)) {
    return GDEFSTOR_ERR_INVALID;
  }
  store = write->store;
  alloc = store->alloc;
  if (!gdefstor_model_has_copies(store)) {
    return GDEFSTOR_ERR_UNSUPPORTED;
  }
  memset(&want, 0, sizeof want);
  for (i = 0; rc == GDEFSTOR_OK && i < count; i++) {
    char * text = NULL;
    size_t len = 0;
    size_t cap = 0;
    if (chains[i].languages == NULL || chains[i].language_count == 0 ||
        chains[i].language_count > GDEFSTOR_QUERY_MAX_LANGUAGES) {
      rc = GDEFSTOR_ERR_INVALID;
      break;
    }
    for (k = 0; rc == GDEFSTOR_OK && k < chains[i].language_count; k++) {
      const GDEFSTOR_QueryLanguage * l = &chains[i].languages[k];
      if (l->tag == NULL || !gdefstor_model_lang_ok(l->tag, l->len)) {
        rc = GDEFSTOR_ERR_INVALID;
        break;
      }
      if (k > 0) {
        rc = gdefstor_buf_append(&text, &len, &cap, alloc, ",", 1);
      }
      if (rc == GDEFSTOR_OK) {
        rc = gdefstor_buf_append(&text, &len, &cap, alloc, l->tag, l->len);
      }
    }
    if (rc == GDEFSTOR_OK && !texts_has(&want, text, len)) {
      rc = texts_add(alloc, &want, text, len);
    }
    gcu_allocator_free(alloc, text);
  }
  if (rc == GDEFSTOR_OK) {
    rc = gdefstor_model_txn(write, &txn);
  }
  if (rc != GDEFSTOR_OK) {
    texts_release(alloc, &want);
    return rc;
  }
  rc = cat_load(store, txn, write->tenant, write->tenant_len, NULL, 0, &cat);
  if (rc != GDEFSTOR_OK) {
    texts_release(alloc, &want);
    return rc;
  }
  same = cat.wanted.n == want.n;
  for (i = 0; same && i < want.n; i++) {
    same = texts_has(&cat.wanted, want.v[i].p, want.v[i].len);
  }
  cat_release(&cat);
  if (!same) {
    list = (GDEFSTOR_ModelText *)gdefstor_mem0(alloc,
        (want.n + 1) * sizeof *list);
    if (list == NULL) {
      rc = GDEFSTOR_ERR_OOM;
    } else {
      for (i = 0; i < want.n; i++) {
        list[i].text = want.v[i].p;
        list[i].len = want.v[i].len;
      }
      rc = store->model.copy_want(store->model.copy_ctx, txn, list, want.n);
      if (rc == GDEFSTOR_OK) {
        rc = sync_all(write, txn);
      }
      if (rc != GDEFSTOR_OK) {
        rc = gdefstor_model_break(write, rc);
      }
    }
  }
  gcu_allocator_free(alloc, list);
  texts_release(alloc, &want);
  return rc;
}

/* ---- reading the catalog ------------------------------------------------- */

struct GDEFSTOR_CopyList {
  const GDEFSTOR_Allocator * alloc;
  Cat cat;
  int wanted; /* the entries are the wanted chains, else the copies kept */
};

static GDEFSTOR_Result copy_list(GDEFSTOR_Store * store, const char * tenant,
    size_t tenant_len, int wanted, GDEFSTOR_CopyList ** out) {
  GDEFSTOR_CopyList * l;
  GDEFSTOR_Result rc;
  size_t i;
  size_t n = 0;
  if (store == NULL || out == NULL ||
      !gdefstor_span_ok(tenant, tenant_len, store->limits.max_tenant_bytes)) {
    return GDEFSTOR_ERR_INVALID;
  }
  if (!gdefstor_model_has_copies(store)) {
    return GDEFSTOR_ERR_UNSUPPORTED;
  }
  l = (GDEFSTOR_CopyList *)gdefstor_mem0(store->alloc, sizeof *l);
  if (l == NULL) {
    return GDEFSTOR_ERR_OOM;
  }
  l->alloc = store->alloc;
  l->wanted = wanted;
  rc = cat_load(store, NULL, tenant, tenant_len, NULL, 0, &l->cat);
  if (rc != GDEFSTOR_OK) {
    gcu_allocator_free(store->alloc, l);
    return rc;
  }
  /* A dropped copy is not listed: swap it past the end of what is. */
  for (i = 0; i < l->cat.ncopies; i++) {
    if (!l->cat.copies[i].dropped) {
      CCopy swap = l->cat.copies[n];
      l->cat.copies[n++] = l->cat.copies[i];
      l->cat.copies[i] = swap;
    }
  }
  *out = l;
  return GDEFSTOR_OK;
}

GDEFSTOR_Result gdefstor_copies_get(GDEFSTOR_Store * store,
    const char * tenant, size_t tenant_len, GDEFSTOR_CopyList ** out) {
  return copy_list(store, tenant, tenant_len, 1, out);
}

GDEFSTOR_Result gdefstor_copies_state(GDEFSTOR_Store * store,
    const char * tenant, size_t tenant_len, GDEFSTOR_CopyList ** out) {
  return copy_list(store, tenant, tenant_len, 0, out);
}

size_t gdefstor_copies_count(const GDEFSTOR_CopyList * list) {
  size_t i;
  size_t n = 0;
  if (list == NULL) {
    return 0;
  }
  if (list->wanted) {
    return list->cat.wanted.n;
  }
  for (i = 0; i < list->cat.ncopies; i++) {
    n += !list->cat.copies[i].dropped;
  }
  return n;
}

GDEFSTOR_Result gdefstor_copies_entry(const GDEFSTOR_CopyList * list,
    size_t index, const char ** out_type, size_t * out_type_len,
    const char ** out_chain, size_t * out_chain_len, int * out_ready) {
  if (list == NULL || index >= gdefstor_copies_count(list) ||
      out_type == NULL || out_type_len == NULL || out_chain == NULL ||
      out_chain_len == NULL || out_ready == NULL) {
    return GDEFSTOR_ERR_INVALID;
  }
  if (list->wanted) {
    *out_type = NULL;
    *out_type_len = 0;
    *out_chain = list->cat.wanted.v[index].p;
    *out_chain_len = list->cat.wanted.v[index].len;
    *out_ready = 1;
  } else {
    const CCopy * c = &list->cat.copies[index];
    *out_type = c->type.p;
    *out_type_len = c->type.len;
    *out_chain = c->chain.p;
    *out_chain_len = c->chain.len;
    *out_ready = c->ready;
  }
  return GDEFSTOR_OK;
}

void gdefstor_copies_free(GDEFSTOR_CopyList * list) {
  if (list != NULL) {
    cat_release(&list->cat);
    gcu_allocator_free(list->alloc, list);
  }
}

/* ---- building ------------------------------------------------------------ */

typedef struct Record {
  uint64_t row;
  char source[GDEFSTOR_MODEL_MAX_LANGUAGE_BYTES];
  size_t source_len;
} Record;

typedef struct Records {
  const GDEFSTOR_Allocator * alloc;
  Record * v;
  size_t n;
  size_t cap;
} Records;

static GDEFSTOR_Result on_record(void * ctx, const GDEFSTOR_ModelEntity * e) {
  Records * l = (Records *)ctx;
  Record * r;
  GDEFSTOR_Result rc = grow(l->alloc, &l->v, l->n, &l->cap, sizeof *l->v);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  r = &l->v[l->n];
  if (e->source_language_len > sizeof r->source ||
      e->source_language_len == 0 || (l->n > 0 && e->row <= l->v[l->n - 1].row)) {
    return GDEFSTOR_ERR_CORRUPT;
  }
  r->row = e->row;
  memcpy(r->source, e->source_language, e->source_language_len);
  r->source_len = e->source_language_len;
  l->n += 1;
  return GDEFSTOR_OK;
}

/* Build up to @p max records of copy @p c. */
static GDEFSTOR_Result build_step(GDEFSTOR_Store * store, void * txn,
    const char * tenant, size_t tenant_len, CCopy * c, size_t max) {
  GDEFSTOR_Type * type = NULL;
  GDEFSTOR_ModelVisitor v;
  GDEFSTOR_CopyWant want;
  Records records;
  size_t i;
  size_t take;
  GDEFSTOR_Result rc = gdefstor_model_type_load(store, txn, tenant, tenant_len,
      c->type.p, c->type.len, &type);
  if (rc != GDEFSTOR_OK) {
    return rc == GDEFSTOR_ERR_INVALID ? GDEFSTOR_ERR_CORRUPT : rc;
  }
  memset(&records, 0, sizeof records);
  records.alloc = store->alloc;
  memset(&v, 0, sizeof v);
  v.ctx = &records;
  v.entity = on_record;
  /* One more than is built, to know whether any is left. */
  rc = store->model.copy_records(store->model.copy_ctx, txn, c->type.p,
      c->type.len, c->cursor, max < SIZE_MAX ? max + 1 : max, &v);
  take = records.n < max ? records.n : max;
  want.number = c->number;
  want.chain = c->chain.p;
  want.chain_len = c->chain.len;
  for (i = 0; rc == GDEFSTOR_OK && i < take; i++) {
    rc = copy_entity(store, txn, tenant, tenant_len, type, records.v[i].row,
        records.v[i].source, records.v[i].source_len, &want, 1);
  }
  if (rc == GDEFSTOR_OK) {
    if (take > 0) {
      c->cursor = records.v[take - 1].row;
    }
    c->ready = records.n <= max;
    rc = put_copy(store, txn, c);
  }
  gcu_allocator_free(store->alloc, records.v);
  gdefstor_type_free(type);
  return rc;
}

/* One batch in @p txn: purge, or else build. */
static GDEFSTOR_Result build_batch(GDEFSTOR_Store * store, void * txn,
    const char * tenant, size_t tenant_len, size_t max, int * out_remaining) {
  Cat cat;
  size_t i;
  size_t budget = max;
  size_t left = 0; /* copies still to purge or build */
  int purged = 0;
  GDEFSTOR_Result rc = cat_load(store, txn, tenant, tenant_len, NULL, 0, &cat);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  for (i = 0; rc == GDEFSTOR_OK && i < cat.ncopies; i++) {
    CCopy * c = &cat.copies[i];
    GDEFSTOR_Type * type = NULL;
    size_t n = 0;
    int more = 0;
    if (!c->dropped) {
      continue;
    }
    purged = 1;
    if (budget == 0) {
      left += 1;
      continue;
    }
    rc = gdefstor_model_type_load(store, txn, tenant, tenant_len, c->type.p,
        c->type.len, &type);
    if (rc == GDEFSTOR_ERR_INVALID) {
      rc = GDEFSTOR_ERR_CORRUPT;
    }
    if (rc == GDEFSTOR_OK) {
      rc = store->model.copy_purge(store->model.copy_ctx, txn, type,
          c->number, budget, &n, &more);
    }
    gdefstor_type_free(type);
    if (rc == GDEFSTOR_OK && more) {
      left += 1;
      budget = 0;
    } else if (rc == GDEFSTOR_OK) {
      budget -= n < budget ? n : budget;
      rc = store->model.copy_remove(store->model.copy_ctx, txn, c->type.p,
          c->type.len, c->number);
    }
  }
  if (rc == GDEFSTOR_OK) {
    CCopy * next = NULL;
    for (i = 0; i < cat.ncopies; i++) {
      CCopy * c = &cat.copies[i];
      if (c->dropped || c->ready) {
        continue;
      }
      left += 1;
      if (next == NULL || c->number < next->number) {
        next = c;
      }
    }
    if (!purged && next != NULL) {
      rc = build_step(store, txn, tenant, tenant_len, next, max);
      if (rc == GDEFSTOR_OK && next->ready) {
        left -= 1;
      }
    }
  }
  cat_release(&cat);
  *out_remaining = left != 0;
  return rc;
}

GDEFSTOR_Result gdefstor_copies_build(GDEFSTOR_Store * store,
    const char * tenant, size_t tenant_len, size_t max_records,
    int * out_remaining) {
  GDEFSTOR_Write * w = NULL;
  void * txn = NULL;
  int remaining = 0;
  GDEFSTOR_Result rc;
  if (store == NULL || out_remaining == NULL || max_records == 0 ||
      !gdefstor_span_ok(tenant, tenant_len, store->limits.max_tenant_bytes)) {
    return GDEFSTOR_ERR_INVALID;
  }
  if (!gdefstor_model_has_copies(store)) {
    return GDEFSTOR_ERR_UNSUPPORTED;
  }
  *out_remaining = 1;
  rc = gdefstor_write_begin(store, tenant, tenant_len, NULL, &w);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  rc = gdefstor_model_txn(w, &txn);
  if (rc == GDEFSTOR_OK) {
    rc = build_batch(store, txn, tenant, tenant_len, max_records, &remaining);
  }
  if (rc != GDEFSTOR_OK) {
    gdefstor_write_abort(w);
    return rc;
  }
  rc = gdefstor_write_commit(w);
  if (rc == GDEFSTOR_OK) {
    *out_remaining = remaining;
  }
  return rc;
}
