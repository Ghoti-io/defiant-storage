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
 * The entity port (model.h): entities, states, revisions and drafts over a
 * GDEFSTOR_ModelBackend. Everything that decides what a write means is here,
 * once, so that every backend stores the same rows: which items changed, their
 * ids and order keys, the base-revision check, retired fields, as-of trees and
 * differences. A backend only keeps what it is handed (model_backend.h).
 */

#include "model_internal.h"

#include <ghoti.io/cutil/allocator.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int same_span(const char * a, size_t an, const char * b, size_t bn) {
  return an == bn && (an == 0 || memcmp(a, b, an) == 0);
}

/* ---- what a write changed, for gdefstor_write_check() -------------------- */

/* Where @p p is, or would go, in @p s (sorted by bytes). */
static size_t span_set_at(const GDEFSTOR_SpanSet * s, const char * p,
    size_t len, int * found) {
  size_t lo = 0;
  size_t hi = s->n;
  *found = 0;
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    size_t n = s->v[mid].len < len ? s->v[mid].len : len;
    int c = n == 0 ? 0 : memcmp(s->v[mid].p, p, n);
    if (c == 0 && s->v[mid].len == len) {
      *found = 1;
      return mid;
    }
    if (c < 0 || (c == 0 && s->v[mid].len < len)) {
      lo = mid + 1;
    } else {
      hi = mid;
    }
  }
  return lo;
}

static int span_set_has(const GDEFSTOR_SpanSet * s, const char * p,
    size_t len) {
  int found;
  (void)span_set_at(s, p, len, &found);
  return found;
}

static GDEFSTOR_Result span_set_add(const GDEFSTOR_Allocator * alloc,
    GDEFSTOR_SpanSet * s, const char * p, size_t len) {
  int found;
  size_t at = span_set_at(s, p, len, &found);
  char * copy;
  if (found) {
    return GDEFSTOR_OK;
  }
  if (s->n == s->cap) {
    size_t grown = s->cap == 0 ? 8 : s->cap * 2;
    GDEFSTOR_Span * next = (GDEFSTOR_Span *)gcu_allocator_realloc(alloc, s->v,
        grown * sizeof *next);
    if (next == NULL) {
      return GDEFSTOR_ERR_OOM;
    }
    s->v = next;
    s->cap = grown;
  }
  copy = gdefstor_dup(alloc, p, len);
  if (copy == NULL) {
    return GDEFSTOR_ERR_OOM;
  }
  memmove(&s->v[at + 1], &s->v[at], (s->n - at) * sizeof *s->v);
  s->v[at].p = copy;
  s->v[at].len = len;
  s->n += 1;
  return GDEFSTOR_OK;
}

static void span_set_release(const GDEFSTOR_Allocator * alloc,
    GDEFSTOR_SpanSet * s) {
  size_t i;
  for (i = 0; i < s->n; i++) {
    gcu_allocator_free(alloc, s->v[i].p);
  }
  gcu_allocator_free(alloc, s->v);
  memset(s, 0, sizeof *s);
}

/* The write is about to change record @p pid. Recorded before the backend is
 * written: a record noted and then not changed still passes the check. */
static GDEFSTOR_Result touch(GDEFSTOR_Write * write, const char * pid,
    size_t pid_len) {
  return span_set_add(write->store->alloc, &write->touched, pid, pid_len);
}

/* As touch(), for a change to the record's values or to its published or
 * deleted state. */
static GDEFSTOR_Result touch_record(GDEFSTOR_Write * write, const char * pid,
    size_t pid_len) {
  GDEFSTOR_Result rc = touch(write, pid, pid_len);
  return rc != GDEFSTOR_OK
             ? rc
             : span_set_add(write->store->alloc, &write->changed, pid, pid_len);
}

/* The narrowing of field @p id of type @p type this write made, or NULL. */
static GDEFSTOR_Narrowed * narrowed_find(const GDEFSTOR_Write * write,
    const char * type, size_t type_len, uint32_t id) {
  size_t i;
  for (i = 0; i < write->nnarrowed; i++) {
    GDEFSTOR_Narrowed * n = &write->narrowed[i];
    if (n->field == id && same_span(n->type, n->type_len, type, type_len)) {
      return n;
    }
  }
  return NULL;
}

GDEFSTOR_Result gdefstor_write_narrowed(GDEFSTOR_Write * write,
    const GDEFSTOR_Type * old, const GDEFSTOR_Type * next) {
  const GDEFSTOR_Allocator * alloc = write->store->alloc;
  size_t i;
  size_t k;
  for (i = 0; i < next->n; i++) {
    const GDEFSTOR_MField * f = &next->f[i];
    const GDEFSTOR_MField * o = NULL;
    GDEFSTOR_Narrowed * n;
    int any;
    size_t dropped = 0;
    if (!gdefstor_model_targeted(f)) {
      continue;
    }
    for (k = 0; k < old->n; k++) {
      if (old->f[k].id == f->id) {
        o = &old->f[k];
      }
    }
    /* Values that were held to no list: of a field new, opaque or retired
     * until now. (A new one has none stored, but a draft may name it.) */
    any = o == NULL || !gdefstor_model_targeted(o);
    for (k = 0; !any && k < o->ntargets; k++) {
      dropped += !gdefstor_model_allows(f, o->targets[k], o->target_lens[k]);
    }
    if (!any && dropped == 0) {
      continue;
    }
    n = narrowed_find(write, next->name, next->name_len, f->id);
    if (n == NULL) {
      GDEFSTOR_Narrowed * grown = (GDEFSTOR_Narrowed *)gcu_allocator_realloc(
          alloc, write->narrowed,
          (write->nnarrowed + 1) * sizeof *write->narrowed);
      if (grown == NULL) {
        return GDEFSTOR_ERR_OOM;
      }
      write->narrowed = grown;
      n = &grown[write->nnarrowed];
      memset(n, 0, sizeof *n);
      n->type = gdefstor_dup(alloc, next->name, next->name_len);
      if (n->type == NULL) {
        return GDEFSTOR_ERR_OOM;
      }
      n->type_len = next->name_len;
      n->field = f->id;
      write->nnarrowed += 1;
    }
    n->any |= any;
    for (k = 0; !any && k < o->ntargets; k++) {
      if (!gdefstor_model_allows(f, o->targets[k], o->target_lens[k])) {
        GDEFSTOR_Result rc = span_set_add(alloc, &n->dropped, o->targets[k],
            o->target_lens[k]);
        if (rc != GDEFSTOR_OK) {
          return rc;
        }
      }
    }
  }
  return GDEFSTOR_OK;
}

static void write_changes_release(GDEFSTOR_Write * write) {
  const GDEFSTOR_Allocator * alloc = write->store->alloc;
  size_t i;
  span_set_release(alloc, &write->touched);
  span_set_release(alloc, &write->changed);
  span_set_release(alloc, &write->gone);
  for (i = 0; i < write->nnarrowed; i++) {
    gcu_allocator_free(alloc, write->narrowed[i].type);
    span_set_release(alloc, &write->narrowed[i].dropped);
  }
  gcu_allocator_free(alloc, write->narrowed);
  write->narrowed = NULL;
  write->nnarrowed = 0;
}

/* ---- the store and the write --------------------------------------------- */

GDEFSTOR_Result gdefstor_model_ready(const GDEFSTOR_Store * store) {
  return store == NULL ? GDEFSTOR_ERR_INVALID : GDEFSTOR_OK;
}

GDEFSTOR_Result gdefstor_store_open(const GDEFSTOR_ModelBackend * model,
    const GDEFSTOR_Allocator * allocator, const GDEFSTOR_Limits * limits,
    GDEFSTOR_Store ** out_store) {
  GDEFSTOR_ModelBackend copy;
  if (model == NULL || out_store == NULL ||
      model->size != sizeof(GDEFSTOR_ModelBackend) ||
      model->destroy == NULL ||
      model->begin == NULL || model->commit == NULL || model->abort == NULL ||
      model->type_load == NULL || model->type_store == NULL ||
      model->entity_find == NULL || model->entity_insert == NULL ||
      model->state_append == NULL || model->apply == NULL ||
      model->history == NULL || model->items == NULL ||
      model->draft_put == NULL || model->draft_get == NULL ||
      model->draft_delete == NULL || model->query == NULL ||
      model->nested_query == NULL ||
      model->rebuild == NULL || model->dump == NULL ||
      model->type_list == NULL || model->reference_values == NULL ||
      model->draft_list == NULL) {
    return GDEFSTOR_ERR_INVALID;
  }
  copy = *model;
  /* The blind index is the three members together or not at all: a backend
   * that could write blind rows and not delete them would make erasure lie. */
  {
    int n = (copy.blind_history != NULL) + (copy.subject_lookup != NULL) +
            (copy.blind_delete != NULL);
    if (n != 0 && n != 3) {
      return GDEFSTOR_ERR_INVALID;
    }
  }
  /* Records, counters and the outbox together or not at all: a backend that
   * kept rows it could not list, or claimed rows it could not delete, would
   * answer half a contract. */
  {
    int n = (copy.record_put != NULL) + (copy.record_delete != NULL) +
            (copy.record_get != NULL) + (copy.record_list != NULL) +
            (copy.counter_next != NULL) + (copy.counter_get != NULL) +
            (copy.outbox_insert != NULL) + (copy.outbox_claim != NULL) +
            (copy.outbox_delete != NULL) + (copy.outbox_fail != NULL) +
            (copy.outbox_parked != NULL);
    if (n != 0 && n != 11) {
      return GDEFSTOR_ERR_INVALID;
    }
  }
  /* Restoring is the three members together or not at all: an import that
   * could write revisions back and not the counters beside them would bring
   * a tenant back with numbers it had already handed out. */
  {
    int n = (copy.restore_revision != NULL) + (copy.restore_counter != NULL) +
            (copy.restore_outbox != NULL);
    if (n != 0 && n != 3) {
      return GDEFSTOR_ERR_INVALID;
    }
  }
  /* Saved language copies are the nine together or not at all: a backend that
   * kept a catalog it could not fill, or rows it could not purge, would answer
   * a query from a copy nobody maintains. */
  {
    int n = (copy.copy_load != NULL) + (copy.copy_want != NULL) +
            (copy.copy_tag != NULL) + (copy.copy_number != NULL) +
            (copy.copy_put != NULL) + (copy.copy_remove != NULL) +
            (copy.copy_records != NULL) + (copy.copy_write != NULL) +
            (copy.copy_purge != NULL);
    if (n != 0 && n != 9) {
      return GDEFSTOR_ERR_INVALID;
    }
  }
  /* A blind row can be put back only where there is a blind table. */
  if (copy.blind_put != NULL && copy.blind_history == NULL) {
    return GDEFSTOR_ERR_INVALID;
  }
  return gdefstor_store_create_on(&copy, allocator, limits, out_store);
}

int gdefstor_model_has_blind(const GDEFSTOR_Store * store) {
  return store != NULL && store->model.blind_history != NULL;
}

int gdefstor_model_has_sys(const GDEFSTOR_Store * store) {
  return store != NULL && store->model.record_put != NULL;
}

int gdefstor_model_has_restore(const GDEFSTOR_Store * store) {
  return store != NULL && store->model.restore_revision != NULL;
}

int gdefstor_model_has_copies(const GDEFSTOR_Store * store) {
  return store != NULL && store->model.copy_load != NULL;
}

int gdefstor_model_has_personal(const GDEFSTOR_Type * t) {
  size_t i;
  for (i = 0; t != NULL && i < t->n; i++) {
    if ((t->f[i].flags & GDEFSTOR_FIELD_PERSONAL) != 0) {
      return 1;
    }
  }
  return 0;
}

GDEFSTOR_Result gdefstor_model_txn(GDEFSTOR_Write * write, void ** out_txn) {
  GDEFSTOR_Store * store;
  GDEFSTOR_Result rc;
  if (write == NULL || !write->alive || write->store == NULL) {
    return GDEFSTOR_ERR_INVALID;
  }
  store = write->store;
  if (write->model_broken != GDEFSTOR_OK) {
    return write->model_broken;
  }
  if (write->model_txn == NULL) {
    void * txn = NULL;
    rc = store->model.begin(store->model.ctx, write->tenant, write->tenant_len,
        &txn);
    if (rc != GDEFSTOR_OK) {
      return rc;
    }
    if (txn == NULL) {
      store->model.abort(store->model.ctx, txn);
      return GDEFSTOR_ERR_INTERNAL;
    }
    write->model_txn = txn;
  }
  *out_txn = write->model_txn;
  return GDEFSTOR_OK;
}

GDEFSTOR_Result gdefstor_model_break(GDEFSTOR_Write * write,
    GDEFSTOR_Result rc) {
  if (write->model_broken == GDEFSTOR_OK && rc != GDEFSTOR_OK) {
    write->model_broken = rc;
  }
  return rc;
}

GDEFSTOR_Result gdefstor_model_finish(GDEFSTOR_Write * write, int commit) {
  GDEFSTOR_Store * store = write->store;
  void * txn = write->model_txn;
  GDEFSTOR_Result refused = GDEFSTOR_OK;
  GDEFSTOR_Result rc;
  if (commit && txn != NULL && write->model_broken == GDEFSTOR_OK) {
    refused = gdefstor_write_check(write, NULL, 0);
  }
  write->model_txn = NULL;
  write_changes_release(write);
  if (txn == NULL) {
    return GDEFSTOR_OK;
  }
  if (commit && write->model_broken == GDEFSTOR_OK &&
      refused == GDEFSTOR_OK) {
    return store->model.commit(store->model.ctx, txn);
  }
  rc = store->model.abort(store->model.ctx, txn);
  if (commit) {
    return write->model_broken != GDEFSTOR_OK ? write->model_broken : refused;
  }
  return rc;
}

/* ---- reading rows through a visitor -------------------------------------- */

typedef struct Ent {
  uint64_t row;
  char * type;
  size_t type_len;
  char * pid;
  size_t pid_len;
  char * creator;
  size_t creator_len;
  int64_t created_ms;
  uint64_t revision;
  uint64_t last_item;
  int published;
  int deleted;
  char source[GDEFSTOR_MODEL_MAX_LANGUAGE_BYTES]; /* revision 1's language */
  size_t source_len;                              /* 0 before it */
} Ent;

static void ent_release(const GDEFSTOR_Allocator * alloc, Ent * e) {
  gcu_allocator_free(alloc, e->type);
  gcu_allocator_free(alloc, e->pid);
  gcu_allocator_free(alloc, e->creator);
  memset(e, 0, sizeof *e);
}

typedef struct EntCatch {
  const GDEFSTOR_Allocator * alloc;
  Ent * out;
  int seen;
} EntCatch;

static GDEFSTOR_Result catch_entity(void * ctx, const GDEFSTOR_ModelEntity * e) {
  EntCatch * c = (EntCatch *)ctx;
  Ent * o = c->out;
  if (c->seen) {
    return GDEFSTOR_ERR_INTERNAL;
  }
  /* An entity has a source language from its first revision on. */
  if ((e->revision != 0) != (e->source_language_len != 0) ||
      (e->source_language_len != 0 &&
          !gdefstor_model_lang_ok(e->source_language,
              e->source_language_len))) {
    return GDEFSTOR_ERR_CORRUPT;
  }
  o->type = gdefstor_dup(c->alloc, e->type, e->type_len);
  o->pid = gdefstor_dup(c->alloc, e->public_id, e->public_id_len);
  o->creator = gdefstor_dup(c->alloc, e->creator, e->creator_len);
  if (o->type == NULL || o->pid == NULL || o->creator == NULL) {
    ent_release(c->alloc, o);
    return GDEFSTOR_ERR_OOM;
  }
  o->type_len = e->type_len;
  o->pid_len = e->public_id_len;
  o->creator_len = e->creator_len;
  o->row = e->row;
  o->created_ms = e->created_ms;
  o->revision = e->revision;
  o->last_item = e->last_item;
  o->published = e->published != 0;
  o->deleted = e->deleted != 0;
  if (e->source_language_len != 0) {
    memcpy(o->source, e->source_language, e->source_language_len);
  }
  o->source_len = e->source_language_len;
  c->seen = 1;
  return GDEFSTOR_OK;
}

/* ERR_INVALID when there is no such entity. */
static GDEFSTOR_Result find_entity(GDEFSTOR_Store * store, void * txn,
    const char * tenant, size_t tenant_len, const char * pid, size_t pid_len,
    Ent * out) {
  EntCatch c;
  GDEFSTOR_ModelVisitor v;
  GDEFSTOR_Result rc;
  memset(out, 0, sizeof *out);
  if (!gdefstor_model_id_ok(pid, pid_len, store->limits.max_public_id_bytes,
          0)) {
    return GDEFSTOR_ERR_INVALID;
  }
  memset(&c, 0, sizeof c);
  c.alloc = store->alloc;
  c.out = out;
  memset(&v, 0, sizeof v);
  v.ctx = &c;
  v.entity = catch_entity;
  rc = store->model.entity_find(store->model.ctx, txn, tenant, tenant_len, pid,
      pid_len, &v);
  if (rc != GDEFSTOR_OK) {
    ent_release(store->alloc, out);
    return rc;
  }
  if (!c.seen) {
    return GDEFSTOR_ERR_INTERNAL;
  }
  return GDEFSTOR_OK;
}

/* An item version the port owns. */
typedef struct Item {
  uint32_t group;
  uint64_t item;
  uint64_t parent;
  double order;
  uint64_t from;
  uint64_t to;
  GDEFSTOR_Value * vals;
  size_t nvals;
  uint64_t srev;
  char lang[GDEFSTOR_MODEL_MAX_LANGUAGE_BYTES];
  size_t lang_len;
} Item;

/* ---- languages ----------------------------------------------------------- */

#define lang_cmp gdefstor_model_lang_cmp

/* A set of languages, sorted by bytes. */
typedef struct Lang {
  char tag[GDEFSTOR_MODEL_MAX_LANGUAGE_BYTES];
  size_t len;
} Lang;

typedef struct Langs {
  const GDEFSTOR_Allocator * alloc;
  Lang * v;
  size_t n;
  size_t cap;
} Langs;

static void langs_release(Langs * l) {
  gcu_allocator_free(l->alloc, l->v);
  l->v = NULL;
  l->n = 0;
  l->cap = 0;
}

/* Where @p tag is or would go. */
static size_t langs_at(const Langs * l, const char * tag, size_t len,
    int * found) {
  size_t lo = 0;
  size_t hi = l->n;
  *found = 0;
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    int c = lang_cmp(l->v[mid].tag, l->v[mid].len, tag, len);
    if (c == 0) {
      *found = 1;
      return mid;
    }
    if (c < 0) {
      lo = mid + 1;
    } else {
      hi = mid;
    }
  }
  return lo;
}

static int langs_has(const Langs * l, const char * tag, size_t len) {
  int found;
  (void)langs_at(l, tag, len, &found);
  return found;
}

/* Add a valid tag; *out_added 0 when it was there already. */
static GDEFSTOR_Result langs_add(Langs * l, const char * tag, size_t len,
    int * out_added) {
  int found;
  size_t at = langs_at(l, tag, len, &found);
  if (out_added != NULL) {
    *out_added = !found;
  }
  if (found) {
    return GDEFSTOR_OK;
  }
  if (l->n == l->cap) {
    size_t grown = l->cap == 0 ? 4 : l->cap * 2;
    Lang * next = (Lang *)gcu_allocator_realloc(l->alloc, l->v,
        grown * sizeof *next);
    if (next == NULL) {
      return GDEFSTOR_ERR_OOM;
    }
    l->v = next;
    l->cap = grown;
  }
  memmove(&l->v[at + 1], &l->v[at], (l->n - at) * sizeof *l->v);
  memcpy(l->v[at].tag, tag, len);
  l->v[at].len = len;
  l->n += 1;
  return GDEFSTOR_OK;
}


/* A blind row the port read back: which version and field it indexes, and
 * its MAC (the subject is the value's own, so it is not kept). */
typedef struct IBlind {
  char lang[GDEFSTOR_MODEL_MAX_LANGUAGE_BYTES];
  size_t lang_len;
  uint64_t item;
  uint64_t from;
  uint32_t field;
  GDEFSTOR_BlindVal b;
} IBlind;

typedef struct Items {
  const GDEFSTOR_Allocator * alloc;
  Item * v;
  size_t n;
  size_t cap;
  IBlind * bl;  /* read only when asked: sorted by item, language, from,
                 * field */
  size_t nbl;
  size_t capbl;
  /* The language asked for (with the '' rows), or none (every language): a
   * row of another is the backend's damage. */
  const char * lang;
  size_t lang_len;
} Items;

static void items_release(Items * it) {
  size_t i;
  size_t k;
  for (i = 0; i < it->n; i++) {
    for (k = 0; k < it->v[i].nvals; k++) {
      gdefstor_model_value_clear(it->alloc, &it->v[i].vals[k]);
    }
    gcu_allocator_free(it->alloc, it->v[i].vals);
  }
  gcu_allocator_free(it->alloc, it->v);
  gcu_allocator_free(it->alloc, it->bl);
  it->v = NULL;
  it->n = 0;
  it->cap = 0;
  it->bl = NULL;
  it->nbl = 0;
  it->capbl = 0;
}

/* A row's language: '' or a tag, and the one asked for when one was. */
static int row_lang_ok(const Items * it, const char * lang, size_t len) {
  return len == 0 ||
         (gdefstor_model_lang_ok(lang, len) &&
             (it->lang_len == 0 ||
                 same_span(lang, len, it->lang, it->lang_len)));
}

static GDEFSTOR_Result catch_blind(void * ctx, uint64_t row,
    const GDEFSTOR_ModelBlind * b) {
  Items * it = (Items *)ctx;
  IBlind * o;
  (void)row;
  if (b->mac == NULL ||
      it->nbl >= GDEFSTOR_MODEL_MAX_ITEMS * 4u * GDEFSTOR_MODEL_MAX_LANGUAGES ||
      !row_lang_ok(it, b->language, b->language_len)) {
    return GDEFSTOR_ERR_CORRUPT;
  }
  if (it->nbl == it->capbl) {
    size_t grown = it->capbl == 0 ? 8 : it->capbl * 2;
    IBlind * next = (IBlind *)gcu_allocator_realloc(it->alloc, it->bl,
        grown * sizeof *next);
    if (next == NULL) {
      return GDEFSTOR_ERR_OOM;
    }
    it->bl = next;
    it->capbl = grown;
  }
  o = &it->bl[it->nbl];
  memset(o, 0, sizeof *o);
  if (b->language_len != 0) {
    memcpy(o->lang, b->language, b->language_len);
  }
  o->lang_len = b->language_len;
  o->item = b->item;
  o->from = b->valid_from;
  o->field = b->field;
  o->b.set = 1;
  memcpy(o->b.mac, b->mac, GDEFSTOR_BLIND_MAC_BYTES);
  o->b.key_id = b->key_id;
  o->b.version = b->version;
  it->nbl += 1;
  return GDEFSTOR_OK;
}

static int blind_cmp(const IBlind * a, uint64_t item, const char * lang,
    size_t lang_len, uint64_t from, uint32_t field) {
  int c;
  if (a->item != item) {
    return a->item < item ? -1 : 1;
  }
  c = lang_cmp(a->lang, a->lang_len, lang, lang_len);
  if (c != 0) {
    return c;
  }
  if (a->from != from) {
    return a->from < from ? -1 : 1;
  }
  return a->field < field ? -1 : (a->field > field ? 1 : 0);
}

static int blind_qcmp(const void * a, const void * b) {
  const IBlind * y = (const IBlind *)b;
  return blind_cmp((const IBlind *)a, y->item, y->lang, y->lang_len, y->from,
      y->field);
}

/* Insertion order is the backend's; lookups want it sorted. No two rows
 * share a key, so an unstable sort is enough. */
static void blinds_sort(Items * it) {
  if (it->nbl > 1) {
    qsort(it->bl, it->nbl, sizeof *it->bl, blind_qcmp);
  }
}

/* The blind row of version (item, language, from) for field id @p field, or
 * NULL. */
static const GDEFSTOR_BlindVal * blind_of(const Items * it, uint64_t item,
    const char * lang, size_t lang_len, uint64_t from, uint32_t field) {
  size_t lo = 0;
  size_t hi = it->nbl;
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    int c = blind_cmp(&it->bl[mid], item, lang, lang_len, from, field);
    if (c == 0) {
      return &it->bl[mid].b;
    }
    if (c < 0) {
      lo = mid + 1;
    } else {
      hi = mid;
    }
  }
  return NULL;
}

static GDEFSTOR_Result catch_item(void * ctx, uint64_t row,
    const GDEFSTOR_ModelItem * i) {
  Items * it = (Items *)ctx;
  Item * o;
  size_t k;
  (void)row;
  if (it->n >= GDEFSTOR_MODEL_MAX_ITEMS * 4u * GDEFSTOR_MODEL_MAX_LANGUAGES ||
      !row_lang_ok(it, i->language, i->language_len)) {
    return GDEFSTOR_ERR_CORRUPT;
  }
  if (it->n == it->cap) {
    size_t grown = it->cap == 0 ? 16 : it->cap * 2;
    Item * next = (Item *)gcu_allocator_realloc(it->alloc, it->v,
        grown * sizeof *next);
    if (next == NULL) {
      return GDEFSTOR_ERR_OOM;
    }
    it->v = next;
    it->cap = grown;
  }
  o = &it->v[it->n];
  memset(o, 0, sizeof *o);
  o->group = i->group;
  o->item = i->item;
  o->parent = i->parent;
  o->order = i->order;
  o->from = i->valid_from;
  o->to = i->valid_to;
  o->srev = i->source_revision;
  if (i->language_len != 0) {
    memcpy(o->lang, i->language, i->language_len);
  }
  o->lang_len = i->language_len;
  if (i->value_count > 0) {
    if (i->values == NULL || i->value_count > GDEFSTOR_MODEL_MAX_FIELDS) {
      return GDEFSTOR_ERR_CORRUPT;
    }
    o->vals = (GDEFSTOR_Value *)gdefstor_mem0(it->alloc,
        i->value_count * sizeof *o->vals);
    if (o->vals == NULL) {
      return GDEFSTOR_ERR_OOM;
    }
    for (k = 0; k < i->value_count; k++) {
      GDEFSTOR_Result rc =
          gdefstor_model_value_copy(it->alloc, &o->vals[k], &i->values[k]);
      if (rc != GDEFSTOR_OK) {
        size_t j;
        for (j = 0; j < k; j++) {
          gdefstor_model_value_clear(it->alloc, &o->vals[j]);
        }
        gcu_allocator_free(it->alloc, o->vals);
        return rc;
      }
    }
    o->nvals = i->value_count;
  }
  it->n += 1;
  return GDEFSTOR_OK;
}

/* The '' rows and the rows of language @p lang (every row when @p lang_len is
 * 0).
 * @p with_blind also reads the entity's blind rows (a backend that serves the
 * blind index only). */
static GDEFSTOR_Result load_items(GDEFSTOR_Store * store, void * txn,
    const char * tenant, size_t tenant_len, uint64_t row, uint64_t as_of,
    const char * lang, size_t lang_len, int with_blind, Items * out) {
  GDEFSTOR_ModelVisitor v;
  GDEFSTOR_Result rc;
  memset(out, 0, sizeof *out);
  out->alloc = store->alloc;
  out->lang = lang;
  out->lang_len = lang_len;
  memset(&v, 0, sizeof v);
  v.ctx = out;
  v.item = catch_item;
  if (with_blind && gdefstor_model_has_blind(store)) {
    v.blind = catch_blind;
  }
  rc = store->model.items(store->model.ctx, txn, tenant, tenant_len, row,
      as_of, lang_len == 0 ? NULL : lang, lang_len, &v);
  if (rc != GDEFSTOR_OK) {
    items_release(out);
    return rc;
  }
  blinds_sort(out);
  return GDEFSTOR_OK;
}

static int cmp_u64(uint64_t a, uint64_t b) {
  return a < b ? -1 : (a > b ? 1 : 0);
}

typedef struct LangCatch {
  Langs * out;
  const char * source; /* the entity's source language */
  size_t source_len;
} LangCatch;

/* A root row's language; '' is the source's. */
static GDEFSTOR_Result catch_lang(void * ctx, uint64_t row,
    const char * language, size_t language_len) {
  LangCatch * c = (LangCatch *)ctx;
  int added = 0;
  GDEFSTOR_Result rc;
  (void)row;
  if (language_len == 0) {
    language = c->source;
    language_len = c->source_len;
  } else if (same_span(language, language_len, c->source, c->source_len)) {
    /* No row of a shared group carries the source's tag. */
    return GDEFSTOR_ERR_CORRUPT;
  }
  if (!gdefstor_model_lang_ok(language, language_len) ||
      c->out->n >= GDEFSTOR_MODEL_MAX_LANGUAGES) {
    return GDEFSTOR_ERR_CORRUPT;
  }
  rc = langs_add(c->out, language, language_len, &added);
  if (rc == GDEFSTOR_OK && !added) {
    /* One root, so one visit, per language. */
    rc = GDEFSTOR_ERR_CORRUPT;
  }
  return rc;
}

/* The languages entity @p e has a tree in (a root row), now or as of a
 * revision. */
static GDEFSTOR_Result load_langs(GDEFSTOR_Store * store, void * txn,
    const char * tenant, size_t tenant_len, const Ent * e, uint64_t as_of,
    Langs * out) {
  GDEFSTOR_Result rc;
  LangCatch c;
  memset(out, 0, sizeof *out);
  out->alloc = store->alloc;
  c.out = out;
  c.source = e->source;
  c.source_len = e->source_len;
  if (store->model.languages != NULL) {
    GDEFSTOR_ModelVisitor v;
    memset(&v, 0, sizeof v);
    v.ctx = &c;
    v.language = catch_lang;
    rc = store->model.languages(store->model.lang_ctx, txn, tenant,
        tenant_len, e->row, as_of, &v);
  } else {
    /* No call of its own: the root rows, from every language's items. */
    Items it;
    size_t i;
    rc = load_items(store, txn, tenant, tenant_len, e->row, as_of, NULL, 0, 0,
        &it);
    for (i = 0; rc == GDEFSTOR_OK && i < it.n; i++) {
      if (it.v[i].group == 0) {
        rc = catch_lang(&c, e->row, it.v[i].lang, it.v[i].lang_len);
      }
    }
    items_release(&it);
  }
  if (rc != GDEFSTOR_OK) {
    langs_release(out);
  }
  return rc;
}

/* A stable merge sort of the indexes 0..n-1 by @p cmp, which C's qsort cannot
 * be given a context for. */
GDEFSTOR_Result gdefstor_model_sort(const GDEFSTOR_Allocator * alloc, size_t n,
    int (*cmp)(const void * ctx, size_t a, size_t b), const void * ctx,
    size_t ** out) {
  size_t * idx = (size_t *)gdefstor_mem(alloc, (n == 0 ? 1 : n) * sizeof *idx);
  size_t * tmp = (size_t *)gdefstor_mem(alloc, (n == 0 ? 1 : n) * sizeof *tmp);
  size_t width;
  size_t i;
  if (idx == NULL || tmp == NULL) {
    gcu_allocator_free(alloc, idx);
    gcu_allocator_free(alloc, tmp);
    return GDEFSTOR_ERR_OOM;
  }
  for (i = 0; i < n; i++) {
    idx[i] = i;
  }
  for (width = 1; width < n; width *= 2) {
    size_t lo;
    for (lo = 0; lo < n; lo += 2 * width) {
      size_t mid = lo + width < n ? lo + width : n;
      size_t hi = lo + 2 * width < n ? lo + 2 * width : n;
      size_t a = lo;
      size_t b = mid;
      size_t o = lo;
      while (a < mid && b < hi) {
        tmp[o++] = cmp(ctx, idx[b], idx[a]) < 0 ? idx[b++] : idx[a++];
      }
      while (a < mid) {
        tmp[o++] = idx[a++];
      }
      while (b < hi) {
        tmp[o++] = idx[b++];
      }
    }
    memcpy(idx, tmp, n * sizeof *idx);
  }
  gcu_allocator_free(alloc, tmp);
  *out = idx;
  return GDEFSTOR_OK;
}

static int by_item_id(const void * ctx, size_t a, size_t b) {
  const Item * v = (const Item *)ctx;
  return cmp_u64(v[a].item, v[b].item);
}

static int by_parent_id(const void * ctx, size_t a, size_t b) {
  const Item * v = (const Item *)ctx;
  return cmp_u64(v[a].parent, v[b].parent);
}


static GDEFSTOR_Result sort_by_id(const GDEFSTOR_Allocator * alloc,
    const Item * v, size_t n, size_t ** out) {
  return gdefstor_model_sort(alloc, n, by_item_id, v, out);
}

/* ---- checking arguments -------------------------------------------------- */

/* @p need_schema: the revision takes its stamp from @p meta (every write but
 * a draft's apply, which takes the draft's). */
static GDEFSTOR_Result check_meta_as(const GDEFSTOR_Store * store,
    const GDEFSTOR_RevisionMeta * meta, int need_schema) {
  if (meta == NULL || meta->size != sizeof(GDEFSTOR_RevisionMeta) ||
      !gdefstor_model_id_ok(meta->who, meta->who_len,
          store->limits.max_public_id_bytes, 1) ||
      (meta->why == NULL && meta->why_len != 0) ||
      (need_schema && !gdefstor_schema_ok(meta->schema, meta->schema_len))) {
    return GDEFSTOR_ERR_INVALID;
  }
  if (meta->why_len > GDEFSTOR_MODEL_MAX_WHY_BYTES) {
    return GDEFSTOR_ERR_LIMIT;
  }
  if (!gdefstor_model_utf8_ok((const uint8_t *)meta->why, meta->why_len)) {
    return GDEFSTOR_ERR_INVALID;
  }
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result check_meta(const GDEFSTOR_Store * store,
    const GDEFSTOR_RevisionMeta * meta) {
  return check_meta_as(store, meta, 1);
}

static GDEFSTOR_Result write_store(GDEFSTOR_Write * write,
    GDEFSTOR_Store ** out) {
  if (write == NULL || write->store == NULL) {
    return GDEFSTOR_ERR_INVALID;
  }
  *out = write->store;
  return gdefstor_model_ready(write->store);
}

static GDEFSTOR_Result read_args(GDEFSTOR_Store * store, const char * tenant,
    size_t tenant_len) {
  GDEFSTOR_Result rc = gdefstor_model_ready(store);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  if (!gdefstor_span_ok(tenant, tenant_len, store->limits.max_tenant_bytes)) {
    return GDEFSTOR_ERR_INVALID;
  }
  return GDEFSTOR_OK;
}

/* ---- entities ------------------------------------------------------------ */

static GDEFSTOR_Result draft_exists(GDEFSTOR_Store * store, void * txn,
    const char * tenant, size_t tenant_len, const char * pid, size_t pid_len,
    int * out);

GDEFSTOR_Result gdefstor_entity_create(GDEFSTOR_Write * write,
    const char * type, size_t type_len, const char * public_id,
    size_t public_id_len, const char * creator, size_t creator_len,
    int64_t created_ms, uint64_t * out_row) {
  GDEFSTOR_Store * store;
  GDEFSTOR_Type * t = NULL;
  GDEFSTOR_ModelEntity e;
  Ent existing;
  void * txn = NULL;
  uint64_t row = 0;
  int reserved = 0;
  GDEFSTOR_Result rc = write_store(write, &store);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  if (!gdefstor_model_id_ok(public_id, public_id_len,
          write->limits.max_public_id_bytes, 0) ||
      !gdefstor_model_id_ok(creator, creator_len,
          write->limits.max_public_id_bytes, 1)) {
    return GDEFSTOR_ERR_INVALID;
  }
  rc = gdefstor_model_txn(write, &txn);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  rc = gdefstor_model_type_load(store, txn, write->tenant, write->tenant_len,
      type, type_len, &t);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  gdefstor_type_free(t);
  rc = find_entity(store, txn, write->tenant, write->tenant_len, public_id,
      public_id_len, &existing);
  if (rc == GDEFSTOR_OK) {
    ent_release(store->alloc, &existing);
    return GDEFSTOR_ERR_INVALID;
  }
  if (rc != GDEFSTOR_ERR_INVALID) {
    return rc;
  }
  rc = draft_exists(store, txn, write->tenant, write->tenant_len, public_id,
      public_id_len, &reserved);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  if (reserved) {
    return GDEFSTOR_ERR_INVALID;
  }
  memset(&e, 0, sizeof e);
  e.type = type;
  e.type_len = type_len;
  e.public_id = public_id;
  e.public_id_len = public_id_len;
  e.creator = creator_len == 0 ? "" : creator;
  e.creator_len = creator_len;
  e.created_ms = created_ms;
  rc = touch(write, public_id, public_id_len);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  rc = store->model.entity_insert(store->model.ctx, txn, &e, &row);
  if (rc != GDEFSTOR_OK) {
    return gdefstor_model_break(write, rc);
  }
  if (row == 0) {
    return gdefstor_model_break(write, GDEFSTOR_ERR_INTERNAL);
  }
  if (out_row != NULL) {
    *out_row = row;
  }
  return GDEFSTOR_OK;
}

struct GDEFSTOR_Entity {
  const GDEFSTOR_Allocator * alloc;
  Ent e;
};

GDEFSTOR_Result gdefstor_entity_get(GDEFSTOR_Store * store, const char * tenant,
    size_t tenant_len, const char * public_id, size_t public_id_len,
    GDEFSTOR_Entity ** out_entity) {
  GDEFSTOR_Entity * h;
  GDEFSTOR_Result rc = read_args(store, tenant, tenant_len);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  if (out_entity == NULL) {
    return GDEFSTOR_ERR_INVALID;
  }
  h = (GDEFSTOR_Entity *)gdefstor_mem0(store->alloc, sizeof *h);
  if (h == NULL) {
    return GDEFSTOR_ERR_OOM;
  }
  h->alloc = store->alloc;
  rc = find_entity(store, NULL, tenant, tenant_len, public_id, public_id_len,
      &h->e);
  if (rc != GDEFSTOR_OK) {
    gcu_allocator_free(store->alloc, h);
    return rc;
  }
  *out_entity = h;
  return GDEFSTOR_OK;
}

GDEFSTOR_Result gdefstor_entity_info(const GDEFSTOR_Entity * entity,
    GDEFSTOR_EntityInfo * out) {
  if (entity == NULL || out == NULL || out->size != sizeof *out) {
    return GDEFSTOR_ERR_INVALID;
  }
  out->row = entity->e.row;
  out->type = entity->e.type;
  out->type_len = entity->e.type_len;
  out->public_id = entity->e.pid;
  out->public_id_len = entity->e.pid_len;
  out->creator = entity->e.creator;
  out->creator_len = entity->e.creator_len;
  out->created_ms = entity->e.created_ms;
  out->revision = entity->e.revision;
  out->published = entity->e.published;
  out->deleted = entity->e.deleted;
  out->source_language = entity->e.source;
  out->source_language_len = entity->e.source_len;
  return GDEFSTOR_OK;
}

void gdefstor_entity_free(GDEFSTOR_Entity * entity) {
  if (entity == NULL) {
    return;
  }
  ent_release(entity->alloc, &entity->e);
  gcu_allocator_free(entity->alloc, entity);
}

GDEFSTOR_Result gdefstor_entity_set_state(GDEFSTOR_Write * write,
    const char * public_id, size_t public_id_len, int published, int deleted,
    const char * actor, size_t actor_len, int64_t when_ms, int * out_changed) {
  GDEFSTOR_Store * store;
  GDEFSTOR_ModelState s;
  Ent e;
  void * txn = NULL;
  GDEFSTOR_Result rc = write_store(write, &store);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  if (!gdefstor_model_id_ok(actor, actor_len, write->limits.max_public_id_bytes,
          1)) {
    return GDEFSTOR_ERR_INVALID;
  }
  rc = gdefstor_model_txn(write, &txn);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  rc = find_entity(store, txn, write->tenant, write->tenant_len, public_id,
      public_id_len, &e);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  published = published != 0;
  deleted = deleted != 0;
  if (out_changed != NULL) {
    *out_changed = 0;
  }
  if (e.published == published && e.deleted == deleted) {
    ent_release(store->alloc, &e);
    return GDEFSTOR_OK;
  }
  memset(&s, 0, sizeof s);
  s.published = published;
  s.deleted = deleted;
  s.actor = actor_len == 0 ? "" : actor;
  s.actor_len = actor_len;
  s.when_ms = when_ms;
  rc = touch_record(write, public_id, public_id_len);
  if (rc != GDEFSTOR_OK) {
    ent_release(store->alloc, &e);
    return rc;
  }
  rc = store->model.state_append(store->model.ctx, txn, e.row, &s);
  ent_release(store->alloc, &e);
  if (rc != GDEFSTOR_OK) {
    return gdefstor_model_break(write, rc);
  }
  if (out_changed != NULL) {
    *out_changed = 1;
  }
  return GDEFSTOR_OK;
}

/* ---- a save: from the trees to the rows that change ----------------------- */

/*
 * A save plans one revision over the whole entity: every current row of every
 * language in, the rows each should have out, and the difference as closes and
 * inserts. A row is one item in one language:
 *
 * - a shared group, language '': the item itself (its parent, its order, the
 *   shared values and the source language's translatable ones);
 * - a shared group, another language: that language's translation of the item
 *   (translatable columns and list markers only; no parent, no order);
 * - a localized group (of a per-language field, or under one): an item of
 *   that language's own list, the source language's included.
 */

/* One row the save will leave current. */
typedef struct Tgt {
  uint64_t id;            /* 0 until assigned */
  uint32_t group;
  size_t field;           /* the field it sits under; GDEFSTOR_NONE: the root */
  size_t parent;          /* a target index; GDEFSTOR_NONE: root, translation */
  double order;
  int has_order;          /* a key already fixed (revert, carried) */
  GDEFSTOR_Value * cols;  /* by column; bytes borrowed from a tree or a row */
  GDEFSTOR_BlindVal * bl; /* by column, when the save keeps blind rows */
  uint32_t ncols;
  uint64_t srev;          /* a translation row's source revision, else 0 */
  uint64_t stamp;         /* the source revision its tree gave, or 0 */
  size_t base;            /* the current row it continues, or NONE */
  const char * lang;      /* the row's language; lang_len 0: '' */
  size_t lang_len;
  size_t of;              /* a translation row: the '' target it translates */
  int translation;
  int in_tree;            /* a translation row a saved tree names */
  int dead;               /* dropped: its base, if any, is closed */
} Tgt;

typedef struct Save {
  GDEFSTOR_Store * store;
  const GDEFSTOR_Allocator * alloc;
  const GDEFSTOR_Type * type;
  const Ent * e;
  const char * source; /* the source language */
  size_t source_len;
  size_t id_cap;
  uint64_t revision;   /* the revision being written */
  int revert;          /* ids from history may come back */
  /* The type has a personal field and the backend serves the blind index:
   * the save reads the current versions' blind rows and writes new ones. */
  int personal;
  Tgt * t;
  size_t n;
  size_t cap;
  Items base;             /* every current row */
  Items past;             /* a revert's past rows: targets borrow them */
  size_t * base_idx;      /* base sorted by item, language */
  size_t * base_by_parent; /* base sorted by parent id */
  size_t * shared;        /* the source layer's targets, sorted by id */
  size_t nshared;
  unsigned char * used;   /* base[i] is continued by a target */
  size_t base_root;       /* base index of the '' root, or NONE */
  Langs now;              /* the languages the entity has a tree in now */
  Langs keep;             /* and after the save */
  uint64_t next_item;     /* the last item id given out */
  /* The rows to write. */
  GDEFSTOR_ModelClose * closes;
  size_t nclose;
  GDEFSTOR_ModelItem * inserts;
  size_t ninsert;
  GDEFSTOR_ModelBlind * blinds;
  size_t nblind;
} Save;

static void save_release(Save * s) {
  size_t i;
  for (i = 0; i < s->n; i++) {
    gcu_allocator_free(s->alloc, s->t[i].cols);
    gcu_allocator_free(s->alloc, s->t[i].bl);
  }
  gcu_allocator_free(s->alloc, s->t);
  gcu_allocator_free(s->alloc, s->blinds);
  gcu_allocator_free(s->alloc, s->base_idx);
  gcu_allocator_free(s->alloc, s->base_by_parent);
  gcu_allocator_free(s->alloc, s->shared);
  gcu_allocator_free(s->alloc, s->used);
  gcu_allocator_free(s->alloc, s->closes);
  gcu_allocator_free(s->alloc, s->inserts);
  items_release(&s->base);
  items_release(&s->past);
  langs_release(&s->now);
  langs_release(&s->keep);
}

static uint32_t group_of(const GDEFSTOR_Type * t, size_t field) {
  return field == GDEFSTOR_NONE ? 0 : t->f[field].group;
}

/* The field of column @p c of group @p g. */
static const GDEFSTOR_MField * col_field(const GDEFSTOR_Type * t, uint32_t g,
    uint32_t c) {
  return &t->f[t->col_field[t->col_base[g] + c]];
}

/* Whether column @p c of a shared group @p g differs by language: a
 * translatable value, or a per-language field's marker. */
static int col_layered(const GDEFSTOR_Type * t, uint32_t g, uint32_t c) {
  const GDEFSTOR_MField * f = col_field(t, g, c);
  return gdefstor_model_marker(f, g) ||
         (f->flags & GDEFSTOR_FIELD_TRANSLATABLE) != 0;
}

static int group_retired(const GDEFSTOR_Type * t, uint32_t g) {
  return g != 0 && t->f[t->group_owner[g]].eff_retired;
}

/* The language of a row of group @p g in the tree of @p lang. */
static const char * row_lang(const Save * s, uint32_t g, const char * lang,
    size_t lang_len, size_t * out_len) {
  if (gdefstor_model_group_localized(s->type, g)) {
    *out_len = lang_len;
    return lang;
  }
  *out_len = 0;
  return "";
}

static int is_source(const Save * s, const char * lang, size_t lang_len) {
  return same_span(lang, lang_len, s->source, s->source_len);
}

/* A value as stored: only the members its type uses. */
static GDEFSTOR_Value canon(const GDEFSTOR_MField * f, const GDEFSTOR_Value * v) {
  GDEFSTOR_Value c;
  memset(&c, 0, sizeof c);
  c.type = v->type;
  if (v->type == 0) {
    return c;
  }
  if ((f->flags & GDEFSTOR_FIELD_PERSONAL) != 0) {
    c.bytes = v->bytes;
    c.len = v->len;
    c.subject = v->subject;
    c.subject_len = v->subject_len;
    return c;
  }
  switch (f->type) {
  case GDEFSTOR_FIELD_TEXT:
  case GDEFSTOR_FIELD_REFERENCE:
    c.bytes = v->bytes;
    c.len = v->len;
    break;
  case GDEFSTOR_FIELD_FLOAT:
    c.real = v->real == 0.0 ? 0.0 : v->real;
    break;
  default:
    c.integer = v->integer;
    break;
  }
  return c;
}

static const GDEFSTOR_Value * base_col(const Item * b, uint32_t c) {
  static const GDEFSTOR_Value none = {0, 0, 0.0, NULL, 0, NULL, 0};
  return b != NULL && c < b->nvals ? &b->vals[c] : &none;
}

/* The base index of the current row (item @p id, language), or NONE. */
static size_t base_row(const Save * s, uint64_t id, const char * lang,
    size_t lang_len) {
  size_t lo = 0;
  size_t hi = s->base.n;
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    const Item * x = &s->base.v[s->base_idx[mid]];
    int c = cmp_u64(x->item, id);
    if (c == 0) {
      c = lang_cmp(x->lang, x->lang_len, lang, lang_len);
    }
    if (c == 0) {
      return s->base_idx[mid];
    }
    if (c < 0) {
      lo = mid + 1;
    } else {
      hi = mid;
    }
  }
  return GDEFSTOR_NONE;
}

static const Item * row_at(const Save * s, size_t i) {
  return i == GDEFSTOR_NONE ? NULL : &s->base.v[i];
}

static GDEFSTOR_Result tgt_new(Save * s, uint64_t id, size_t field,
    size_t parent, const char * lang, size_t lang_len, size_t * out) {
  Tgt * x;
  uint32_t g = group_of(s->type, field);
  if (s->n >= GDEFSTOR_MODEL_MAX_ITEMS * 4u * GDEFSTOR_MODEL_MAX_LANGUAGES) {
    return GDEFSTOR_ERR_LIMIT;
  }
  if (s->n == s->cap) {
    size_t grown = s->cap == 0 ? 16 : s->cap * 2;
    Tgt * next = (Tgt *)gcu_allocator_realloc(s->alloc, s->t,
        grown * sizeof *next);
    if (next == NULL) {
      return GDEFSTOR_ERR_OOM;
    }
    s->t = next;
    s->cap = grown;
  }
  x = &s->t[s->n];
  memset(x, 0, sizeof *x);
  x->id = id;
  x->group = g;
  x->field = field;
  x->parent = parent;
  x->base = GDEFSTOR_NONE;
  x->of = GDEFSTOR_NONE;
  x->lang = lang;
  x->lang_len = lang_len;
  x->ncols = s->type->group_ncols[g];
  if (x->ncols > 0) {
    x->cols = (GDEFSTOR_Value *)gdefstor_mem0(s->alloc,
        x->ncols * sizeof *x->cols);
    if (x->cols == NULL) {
      return GDEFSTOR_ERR_OOM;
    }
    if (s->personal) {
      x->bl = (GDEFSTOR_BlindVal *)gdefstor_mem0(s->alloc,
          x->ncols * sizeof *x->bl);
      if (x->bl == NULL) {
        gcu_allocator_free(s->alloc, x->cols);
        x->cols = NULL;
        return GDEFSTOR_ERR_OOM;
      }
    }
  }
  *out = s->n;
  s->n += 1;
  return GDEFSTOR_OK;
}

/* The source layer's target of item @p id, or NONE. */
static size_t shared_tgt(const Save * s, uint64_t id) {
  size_t lo = 0;
  size_t hi = s->nshared;
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    const Tgt * x = &s->t[s->shared[mid]];
    if (x->id == id) {
      return x->lang_len == 0 ? s->shared[mid] : GDEFSTOR_NONE;
    }
    if (x->id < id) {
      lo = mid + 1;
    } else {
      hi = mid;
    }
  }
  return GDEFSTOR_NONE;
}

/* The subject of a personal value is the named sibling reference's value. */
static int subject_matches(const Save * s, const Tgt * holder,
    size_t group_field, const GDEFSTOR_MField * d, const GDEFSTOR_Value * v) {
  const GDEFSTOR_Type * t = s->type;
  size_t sf = gdefstor_model_type_child(t, group_field, d->subject,
      d->subject_len);
  const GDEFSTOR_Value * ref;
  if (sf == GDEFSTOR_NONE) {
    return 0;
  }
  ref = &holder->cols[t->f[sf].column];
  return ref->type == GDEFSTOR_FIELD_REFERENCE &&
         same_span((const char *)ref->bytes, ref->len,
             (const char *)v->subject, v->subject_len);
}

static int personal_of(const GDEFSTOR_MField * d) {
  return !d->eff_retired && (d->flags & GDEFSTOR_FIELD_PERSONAL) != 0 &&
         d->subject != NULL;
}

static GDEFSTOR_Result check_lists(const Save * s,
    const GDEFSTOR_TreeNode * n, size_t fi);

/* An item the tree names under a retired field may only restate what is
 * stored: the same item, under the same parent, with the same values. @p lang
 * is the tree's language: a translation's translatable values are its own. */
static GDEFSTOR_Result check_restated(Save * s, const GDEFSTOR_Tree * tree,
    size_t node, uint64_t parent_id, size_t fi, const char * lang,
    size_t lang_len) {
  const GDEFSTOR_TreeNode * n = &tree->items[node];
  const GDEFSTOR_MField * owner = &s->type->f[fi];
  size_t rl_len;
  const char * rl = row_lang(s, owner->group, lang, lang_len, &rl_len);
  const Item * b =
      n->id == 0 ? NULL : row_at(s, base_row(s, n->id, rl, rl_len));
  const Item * tr = NULL;
  size_t k;
  if (b == NULL || b->group != owner->group || b->parent != parent_id) {
    return GDEFSTOR_ERR_INVALID;
  }
  {
    GDEFSTOR_Result rc = check_lists(s, n, fi);
    if (rc != GDEFSTOR_OK) {
      return rc;
    }
  }
  if (rl_len == 0 && !is_source(s, lang, lang_len)) {
    tr = row_at(s, base_row(s, n->id, lang, lang_len));
  }
  for (k = 0; k < n->nvals; k++) {
    const GDEFSTOR_TreeVal * tv = &n->vals[k];
    size_t cf;
    uint32_t col;
    if (owner->type == GDEFSTOR_FIELD_GROUP) {
      cf = gdefstor_model_type_child(s->type, fi, tv->field, tv->field_len);
      if (cf == GDEFSTOR_NONE || s->type->f[cf].type == GDEFSTOR_FIELD_GROUP ||
          (s->type->f[cf].flags & GDEFSTOR_FIELD_MULTIPLE) != 0) {
        return GDEFSTOR_ERR_INVALID;
      }
      col = s->type->f[cf].column;
    } else {
      if (tv->field_len != 0) {
        return GDEFSTOR_ERR_INVALID;
      }
      cf = fi;
      col = 0;
    }
    {
      GDEFSTOR_Value c = canon(&s->type->f[cf], &tv->v);
      int own = rl_len == 0 && !is_source(s, lang, lang_len) &&
                (s->type->f[cf].flags & GDEFSTOR_FIELD_TRANSLATABLE) != 0;
      if (!gdefstor_model_value_equal(&c, base_col(own ? tr : b, col))) {
        return GDEFSTOR_ERR_INVALID;
      }
    }
  }
  for (k = 0; k < n->nkids; k++) {
    const GDEFSTOR_TreeNode * kid = &tree->items[n->kids[k]];
    size_t kf;
    GDEFSTOR_Result rc;
    if (owner->type != GDEFSTOR_FIELD_GROUP) {
      return GDEFSTOR_ERR_INVALID;
    }
    kf = gdefstor_model_type_child(s->type, fi, kid->field, kid->field_len);
    if (kf == GDEFSTOR_NONE ||
        (s->type->f[kf].type != GDEFSTOR_FIELD_GROUP &&
            (s->type->f[kf].flags & GDEFSTOR_FIELD_MULTIPLE) == 0)) {
      return GDEFSTOR_ERR_INVALID;
    }
    rc = check_restated(s, tree, n->kids[k], n->id, kf, lang, lang_len);
    if (rc != GDEFSTOR_OK) {
      return rc;
    }
  }
  return GDEFSTOR_OK;
}

/* Resolve a tree value of an item under field @p fi to its field and column. */
static GDEFSTOR_Result resolve_value(const Save * s, size_t fi,
    const GDEFSTOR_TreeVal * tv, size_t * out_cf, uint32_t * out_col) {
  const GDEFSTOR_Type * t = s->type;
  const GDEFSTOR_MField * f;
  size_t cf;
  if (fi != GDEFSTOR_NONE && t->f[fi].type != GDEFSTOR_FIELD_GROUP) {
    if (tv->field_len != 0) {
      return GDEFSTOR_ERR_INVALID;
    }
    *out_cf = fi;
    *out_col = 0;
  } else {
    cf = tv->field_len == 0 ? GDEFSTOR_NONE
                            : gdefstor_model_type_child(t, fi, tv->field,
                                  tv->field_len);
    if (cf == GDEFSTOR_NONE || t->f[cf].type == GDEFSTOR_FIELD_GROUP ||
        (t->f[cf].flags & GDEFSTOR_FIELD_MULTIPLE) != 0) {
      return GDEFSTOR_ERR_INVALID;
    }
    *out_cf = cf;
    *out_col = t->f[cf].column;
  }
  f = &t->f[*out_cf];
  if (tv->blind.set && (f->flags & GDEFSTOR_FIELD_PERSONAL) == 0) {
    /* A MAC indexes a personal value; on any other it would be a guess
     * kept beside a plaintext. */
    return GDEFSTOR_ERR_INVALID;
  }
  if (tv->blind.set && !gdefstor_model_has_blind(s->store)) {
    return GDEFSTOR_ERR_UNSUPPORTED;
  }
  return GDEFSTOR_OK;
}

/* Every list a node names is one of a per-language field of its item. */
static GDEFSTOR_Result check_lists(const Save * s,
    const GDEFSTOR_TreeNode * n, size_t fi) {
  size_t k;
  for (k = 0; k < n->nlists; k++) {
    size_t kf;
    if (fi != GDEFSTOR_NONE && s->type->f[fi].type != GDEFSTOR_FIELD_GROUP) {
      return GDEFSTOR_ERR_INVALID;
    }
    kf = gdefstor_model_type_child(s->type, fi, n->lists[k].field,
        n->lists[k].field_len);
    if (kf == GDEFSTOR_NONE ||
        (s->type->f[kf].flags & GDEFSTOR_FIELD_PER_LANGUAGE) == 0) {
      return GDEFSTOR_ERR_INVALID;
    }
  }
  return GDEFSTOR_OK;
}

/* Set the markers of the lists node @p node has on target @p ti (the row that
 * records them; @p stored is the current one). */
static GDEFSTOR_Result set_markers(Save * s, const GDEFSTOR_Tree * tree,
    size_t node, size_t ti, size_t fi, const Item * stored) {
  const GDEFSTOR_Type * t = s->type;
  size_t f;
  if (fi != GDEFSTOR_NONE && t->f[fi].type != GDEFSTOR_FIELD_GROUP) {
    return GDEFSTOR_OK;
  }
  for (f = 0; f < t->n; f++) {
    const GDEFSTOR_MField * d = &t->f[f];
    int has = 0;
    GDEFSTOR_Result rc;
    if (d->parent != fi ||
        (d->flags & GDEFSTOR_FIELD_PER_LANGUAGE) == 0) {
      continue;
    }
    rc = gdefstor_tree_has_list(tree, node, d->name, d->name_len, &has);
    if (rc != GDEFSTOR_OK) {
      return rc;
    }
    if (!has) {
      continue;
    }
    if (d->eff_retired) {
      /* Restating it is allowed; the stored marker is carried. */
      if (base_col(stored, d->marker)->type == 0) {
        return GDEFSTOR_ERR_INVALID;
      }
      continue;
    }
    memset(&s->t[ti].cols[d->marker], 0, sizeof s->t[ti].cols[d->marker]);
    s->t[ti].cols[d->marker].type = GDEFSTOR_FIELD_BOOLEAN;
    s->t[ti].cols[d->marker].integer = 1;
  }
  return GDEFSTOR_OK;
}

/* Resolve tree node @p node of the tree of @p lang, already target @p ti,
 * sitting under @p fi: the source tree, or an item of a per-language list. */
static GDEFSTOR_Result resolve_node(Save * s, const GDEFSTOR_Tree * tree,
    size_t node, size_t ti, size_t fi, const char * lang, size_t lang_len) {
  const GDEFSTOR_TreeNode * n = &tree->items[node];
  int scalar_item = fi != GDEFSTOR_NONE &&
                    s->type->f[fi].type != GDEFSTOR_FIELD_GROUP;
  uint64_t node_id = n->id;
  const Item * stored;
  size_t k;
  GDEFSTOR_Result rc = check_lists(s, n, fi);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  if (ti == 0) {
    node_id = s->base_root == GDEFSTOR_NONE ? 0 : s->base.v[s->base_root].item;
  }
  stored = node_id == 0 ? NULL
                        : row_at(s, base_row(s, node_id, s->t[ti].lang,
                                        s->t[ti].lang_len));
  if (stored != NULL && stored->group != s->t[ti].group) {
    stored = NULL;
  }
  for (k = 0; k < n->nvals; k++) {
    const GDEFSTOR_TreeVal * tv = &n->vals[k];
    size_t cf;
    uint32_t col;
    const GDEFSTOR_MField * f;
    rc = resolve_value(s, fi, tv, &cf, &col);
    if (rc != GDEFSTOR_OK) {
      return rc;
    }
    f = &s->type->f[cf];
    if (f->eff_retired) {
      /* Restating what is stored is allowed; changing it is not. A retired
       * value writes no new version of its own, so a MAC on it is unused. */
      GDEFSTOR_Value c = canon(f, &tv->v);
      if (stored == NULL ||
          !gdefstor_model_value_equal(&c, base_col(stored, col))) {
        return GDEFSTOR_ERR_INVALID;
      }
      continue;
    }
    rc = gdefstor_model_value_check(f, &tv->v, s->id_cap);
    if (rc != GDEFSTOR_OK) {
      return rc;
    }
    s->t[ti].cols[col] = canon(f, &tv->v);
    if (tv->blind.set && s->t[ti].bl != NULL) {
      s->t[ti].bl[col] = tv->blind;
    }
  }
  rc = set_markers(s, tree, node, ti, fi, stored);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  for (k = 0; k < n->nkids; k++) {
    const GDEFSTOR_TreeNode * kid = &tree->items[n->kids[k]];
    size_t kf;
    size_t child;
    size_t kl_len;
    const char * kl;
    if (scalar_item) {
      return GDEFSTOR_ERR_INVALID;
    }
    kf = gdefstor_model_type_child(s->type, fi, kid->field, kid->field_len);
    if (kf == GDEFSTOR_NONE ||
        (s->type->f[kf].type != GDEFSTOR_FIELD_GROUP &&
            (s->type->f[kf].flags & GDEFSTOR_FIELD_MULTIPLE) == 0)) {
      return GDEFSTOR_ERR_INVALID;
    }
    if (s->type->f[kf].eff_retired) {
      if (node_id == 0) {
        return GDEFSTOR_ERR_INVALID;
      }
      rc = check_restated(s, tree, n->kids[k], node_id, kf, lang, lang_len);
      if (rc != GDEFSTOR_OK) {
        return rc;
      }
      continue;
    }
    kl = row_lang(s, s->type->f[kf].group, lang, lang_len, &kl_len);
    rc = tgt_new(s, kid->id, kf, ti, kl, kl_len, &child);
    if (rc == GDEFSTOR_OK) {
      rc = resolve_node(s, tree, n->kids[k], child, kf, lang, lang_len);
    }
    if (rc != GDEFSTOR_OK) {
      return rc;
    }
  }
  return GDEFSTOR_OK;
}

/* A translation row of the '' target @p of, language @p lang. */
static GDEFSTOR_Result tgt_translation(Save * s, size_t of, const char * lang,
    size_t lang_len, size_t * out) {
  Tgt * x;
  size_t b;
  GDEFSTOR_Result rc = tgt_new(s, s->t[of].id, s->t[of].field, GDEFSTOR_NONE,
      lang, lang_len, out);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  x = &s->t[*out];
  x->of = of;
  x->translation = 1;
  x->has_order = 1;
  b = base_row(s, x->id, lang, lang_len);
  if (b != GDEFSTOR_NONE) {
    if (s->base.v[b].group != x->group || s->used[b]) {
      return GDEFSTOR_ERR_CORRUPT;
    }
    s->used[b] = 1;
    x->base = b;
  }
  return GDEFSTOR_OK;
}

typedef struct Trans {
  const GDEFSTOR_LanguageTree * lt;
  unsigned char * seen; /* by base index: a shared item the tree named */
} Trans;

/*
 * A node of a translation's tree that is a shared item: @p t its source
 * layer target (NONE when this save removes the item, whose translation is
 * then ignored) and @p b its current '' row (NONE before revision 1). The tree
 * may restate shared values and may omit them; it can change none.
 */
static GDEFSTOR_Result trans_node(Save * s, Trans * tr, size_t node, size_t t,
    size_t b, size_t fi) {
  const GDEFSTOR_Tree * tree = tr->lt->tree;
  const char * lang = tr->lt->language;
  size_t lang_len = tr->lt->language_len;
  const GDEFSTOR_TreeNode * n = &tree->items[node];
  const GDEFSTOR_Type * type = s->type;
  int scalar_item = fi != GDEFSTOR_NONE &&
                    type->f[fi].type != GDEFSTOR_FIELD_GROUP;
  uint32_t g = group_of(type, fi);
  uint64_t nid = b != GDEFSTOR_NONE ? s->base.v[b].item : s->t[t].id;
  const Item * own = b == GDEFSTOR_NONE
                         ? NULL
                         : row_at(s, base_row(s, nid, lang, lang_len));
  size_t row = GDEFSTOR_NONE;
  size_t k;
  uint32_t c;
  GDEFSTOR_Result rc = check_lists(s, n, fi);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  if (t != GDEFSTOR_NONE) {
    int layered = t == 0;
    for (c = 0; !layered && c < type->group_ncols[g]; c++) {
      layered = col_layered(type, g, c);
    }
    if (layered) {
      rc = tgt_translation(s, t, lang, lang_len, &row);
      if (rc != GDEFSTOR_OK) {
        return rc;
      }
      s->t[row].in_tree = 1;
      s->t[row].stamp = tr->lt->source_revision;
    }
  }
  for (k = 0; k < n->nvals; k++) {
    const GDEFSTOR_TreeVal * tv = &n->vals[k];
    size_t cf;
    uint32_t col;
    const GDEFSTOR_MField * f;
    GDEFSTOR_Value v;
    int translatable;
    rc = resolve_value(s, fi, tv, &cf, &col);
    if (rc != GDEFSTOR_OK) {
      return rc;
    }
    f = &type->f[cf];
    v = canon(f, &tv->v);
    translatable = (f->flags & GDEFSTOR_FIELD_TRANSLATABLE) != 0;
    if (f->eff_retired) {
      if (b == GDEFSTOR_NONE ||
          !gdefstor_model_value_equal(&v,
              base_col(translatable ? own : &s->base.v[b], col))) {
        return GDEFSTOR_ERR_INVALID;
      }
      continue;
    }
    if (!translatable) {
      if (!(b != GDEFSTOR_NONE &&
              gdefstor_model_value_equal(&v, base_col(&s->base.v[b], col))) &&
          !(t != GDEFSTOR_NONE &&
              gdefstor_model_value_equal(&v, &s->t[t].cols[col]))) {
        return GDEFSTOR_ERR_INVALID;
      }
      continue;
    }
    rc = gdefstor_model_value_check(f, &tv->v, s->id_cap);
    if (rc != GDEFSTOR_OK) {
      return rc;
    }
    if (t == GDEFSTOR_NONE) {
      continue;
    }
    if (personal_of(f) && v.type != 0) {
      const Tgt * holder =
          scalar_item ? &s->t[s->t[t].parent] : &s->t[t];
      if (!subject_matches(s, holder, scalar_item ? f->parent : fi, f, &v)) {
        /* The stored translation of the old subject, restated: it closes
         * with the change of subject. */
        if (own != NULL &&
            gdefstor_model_value_equal(&v, base_col(own, col))) {
          continue;
        }
        return GDEFSTOR_ERR_INVALID;
      }
    }
    s->t[row].cols[col] = v;
    if (tv->blind.set && s->t[row].bl != NULL) {
      s->t[row].bl[col] = tv->blind;
    }
  }
  if (t != GDEFSTOR_NONE && row != GDEFSTOR_NONE) {
    rc = set_markers(s, tree, node, row, fi, own);
    if (rc != GDEFSTOR_OK) {
      return rc;
    }
  }
  for (k = 0; k < n->nkids; k++) {
    const GDEFSTOR_TreeNode * kid = &tree->items[n->kids[k]];
    size_t kf;
    size_t child;
    size_t cb;
    size_t ct;
    if (scalar_item) {
      return GDEFSTOR_ERR_INVALID;
    }
    kf = gdefstor_model_type_child(type, fi, kid->field, kid->field_len);
    if (kf == GDEFSTOR_NONE ||
        (type->f[kf].type != GDEFSTOR_FIELD_GROUP &&
            (type->f[kf].flags & GDEFSTOR_FIELD_MULTIPLE) == 0)) {
      return GDEFSTOR_ERR_INVALID;
    }
    if (type->f[kf].eff_retired) {
      if (b == GDEFSTOR_NONE) {
        return GDEFSTOR_ERR_INVALID;
      }
      rc = check_restated(s, tree, n->kids[k], nid, kf, lang, lang_len);
      if (rc != GDEFSTOR_OK) {
        return rc;
      }
      continue;
    }
    if (gdefstor_model_group_localized(type, type->f[kf].group)) {
      /* The language's own list. */
      if (t == GDEFSTOR_NONE) {
        continue;
      }
      rc = tgt_new(s, kid->id, kf, t, lang, lang_len, &child);
      if (rc == GDEFSTOR_OK) {
        rc = resolve_node(s, tree, n->kids[k], child, kf, lang, lang_len);
      }
      if (rc != GDEFSTOR_OK) {
        return rc;
      }
      continue;
    }
    /* A shared item, by its id: it is neither made nor moved here. */
    cb = kid->id == 0 ? GDEFSTOR_NONE : base_row(s, kid->id, "", 0);
    if (cb == GDEFSTOR_NONE || s->base.v[cb].group != type->f[kf].group ||
        tr->seen[cb]) {
      return GDEFSTOR_ERR_INVALID;
    }
    tr->seen[cb] = 1;
    ct = shared_tgt(s, kid->id);
    if (s->base.v[cb].parent != nid &&
        !(ct != GDEFSTOR_NONE && s->t[ct].parent != GDEFSTOR_NONE &&
            s->t[s->t[ct].parent].id == nid)) {
      return GDEFSTOR_ERR_INVALID;
    }
    rc = trans_node(s, tr, n->kids[k], ct, cb, kf);
    if (rc != GDEFSTOR_OK) {
      return rc;
    }
  }
  return GDEFSTOR_OK;
}

/* Targets by parent, then field and language, in target order within each:
 * the runs of siblings. */
static int by_parent_field(const void * ctx, size_t a, size_t b) {
  const Tgt * t = (const Tgt *)ctx;
  if (t[a].parent != t[b].parent) {
    return t[a].parent < t[b].parent ? -1 : 1;
  }
  if (t[a].field != t[b].field) {
    return t[a].field < t[b].field ? -1 : 1;
  }
  return lang_cmp(t[a].lang, t[a].lang_len, t[b].lang, t[b].lang_len);
}

static int by_target_row(const void * ctx, size_t a, size_t b) {
  const Tgt * t = (const Tgt *)ctx;
  int c = cmp_u64(t[a].id, t[b].id);
  return c != 0 ? c
                : lang_cmp(t[a].lang, t[a].lang_len, t[b].lang, t[b].lang_len);
}

/* Every target from @p first that names an id continues that current row; a
 * revert may also bring back an id from history. A row is named once. */
static GDEFSTOR_Result map_ids(Save * s, size_t first) {
  size_t i;
  size_t * idx = NULL;
  GDEFSTOR_Result rc;
  for (i = first; i < s->n; i++) {
    Tgt * x = &s->t[i];
    size_t b;
    if (x->translation) {
      continue;
    }
    if (i == 0 && !s->revert) {
      /* The root continues the root. */
      x->id = s->base_root == GDEFSTOR_NONE ? 0 : s->base.v[s->base_root].item;
    }
    if (x->id == 0) {
      continue;
    }
    b = base_row(s, x->id, x->lang, x->lang_len);
    if (b == GDEFSTOR_NONE) {
      if (!s->revert || x->id > s->next_item) {
        return GDEFSTOR_ERR_INVALID;
      }
      continue;
    }
    if (s->used[b] || s->base.v[b].group != x->group) {
      return GDEFSTOR_ERR_INVALID;
    }
    s->used[b] = 1;
    x->base = b;
  }
  /* A revived id must not appear twice either. */
  rc = gdefstor_model_sort(s->alloc, s->n, by_target_row, s->t, &idx);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  for (i = 1; i < s->n; i++) {
    if (s->t[idx[i]].id != 0 && by_target_row(s->t, idx[i - 1], idx[i]) == 0) {
      rc = GDEFSTOR_ERR_INVALID;
      break;
    }
  }
  gcu_allocator_free(s->alloc, idx);
  return rc;
}

/*
 * The shape the declaration holds each row from @p first to the end to: an item
 * of a multiple scalar has a value, a single field or group at most one item,
 * and a personal value names its subject. A translation row is not checked.
 * Required values and items are not a save's rule: check_present() holds them
 * when a write commits, on published records only.
 */
static GDEFSTOR_Result check_structure(Save * s, size_t first) {
  const GDEFSTOR_Type * t = s->type;
  size_t * idx = NULL;
  size_t * counts = NULL;
  size_t i;
  size_t at = 0;
  GDEFSTOR_Result rc;
  rc = gdefstor_model_sort(s->alloc, s->n, by_parent_field, s->t, &idx);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  counts = (size_t *)gdefstor_mem0(s->alloc,
      (t->n == 0 ? 1 : t->n) * sizeof *counts);
  if (counts == NULL) {
    gcu_allocator_free(s->alloc, idx);
    return GDEFSTOR_ERR_OOM;
  }
  /* idx lists the parentless last; children of i are a block. */
  for (i = 0; i < s->n && rc == GDEFSTOR_OK; i++) {
    const Tgt * x = &s->t[i];
    size_t f;
    while (at < s->n && s->t[idx[at]].parent < i) {
      at += 1;
    }
    if (i < first || x->translation || x->dead) {
      continue;
    }
    if (x->field != GDEFSTOR_NONE &&
        t->f[x->field].type != GDEFSTOR_FIELD_GROUP) {
      /* An item of a multiple scalar is its value. */
      const GDEFSTOR_MField * d = &t->f[x->field];
      if (x->cols[0].type == 0) {
        rc = GDEFSTOR_ERR_INVALID;
      } else if (personal_of(d) &&
                 !subject_matches(s, &s->t[x->parent], d->parent, d,
                     &x->cols[0])) {
        rc = GDEFSTOR_ERR_INVALID;
      }
      continue;
    }
    for (f = 0; f < t->n; f++) {
      counts[f] = 0;
    }
    while (at < s->n && s->t[idx[at]].parent == i) {
      const Tgt * k = &s->t[idx[at]];
      /* A shared item's per-language lists count by language: the source's
       * here, another's never required of its parent. */
      if (!k->dead &&
          (k->lang_len == 0 ||
              (x->lang_len != 0 ? same_span(k->lang, k->lang_len, x->lang,
                                      x->lang_len)
                                : is_source(s, k->lang, k->lang_len)))) {
        counts[k->field] += 1;
      }
      at += 1;
    }
    for (f = 0; f < t->n && rc == GDEFSTOR_OK; f++) {
      const GDEFSTOR_MField * d = &t->f[f];
      if (d->parent != x->field || d->eff_retired) {
        continue;
      }
      if (d->type == GDEFSTOR_FIELD_GROUP ||
          (d->flags & GDEFSTOR_FIELD_MULTIPLE) != 0) {
        if ((d->flags & GDEFSTOR_FIELD_MULTIPLE) == 0 && counts[f] > 1) {
          rc = GDEFSTOR_ERR_INVALID;
        }
        continue;
      }
      if (personal_of(d) && x->cols[d->column].type != 0 &&
          !subject_matches(s, x, x->field, d, &x->cols[d->column])) {
        rc = GDEFSTOR_ERR_INVALID;
      }
    }
  }
  gcu_allocator_free(s->alloc, counts);
  gcu_allocator_free(s->alloc, idx);
  return rc;
}

static void assign_ids(Save * s) {
  size_t i;
  for (i = 0; i < s->n; i++) {
    if (s->t[i].id == 0) {
      s->next_item += 1;
      s->t[i].id = s->next_item;
    }
  }
}

/* Index the targets made so far by id: the source layer. */
static GDEFSTOR_Result index_shared(Save * s) {
  s->nshared = s->n;
  return gdefstor_model_sort(s->alloc, s->n, by_target_row, s->t, &s->shared);
}

static uint64_t parent_id(const Save * s, const Tgt * x) {
  return x->parent == GDEFSTOR_NONE ? 0 : s->t[x->parent].id;
}

/* The first position in base_by_parent whose parent is @p id. */
static size_t first_child(const Save * s, uint64_t id) {
  size_t lo = 0;
  size_t hi = s->base.n;
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    if (s->base.v[s->base_by_parent[mid]].parent < id) {
      lo = mid + 1;
    } else {
      hi = mid;
    }
  }
  return lo;
}

/* A target continuing current row @p j as it is, under target @p parent. */
static GDEFSTOR_Result carry_row(Save * s, size_t j, size_t parent,
    size_t * out) {
  const Item * r = &s->base.v[j];
  Tgt * x;
  uint32_t c;
  GDEFSTOR_Result rc = tgt_new(s, r->item,
      r->group == 0 ? GDEFSTOR_NONE : s->type->group_owner[r->group], parent,
      r->lang, r->lang_len, out);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  x = &s->t[*out];
  x->base = j;
  x->order = r->order;
  x->has_order = 1;
  x->srev = r->srev;
  for (c = 0; c < x->ncols; c++) {
    x->cols[c] = *base_col(r, c);
  }
  s->used[j] = 1;
  return GDEFSTOR_OK;
}

/* A row of the source layer or of a list, with everything under it in that
 * layer: rows of language '' and of @p lang. */
static GDEFSTOR_Result carry_tree(Save * s, size_t j, size_t parent,
    const char * lang, size_t lang_len, size_t depth) {
  size_t t = 0;
  uint64_t item = s->base.v[j].item;
  size_t at;
  GDEFSTOR_Result rc;
  if (depth > GDEFSTOR_MODEL_MAX_DEPTH + 2) {
    return GDEFSTOR_ERR_CORRUPT;
  }
  rc = carry_row(s, j, parent, &t);
  for (at = first_child(s, item); rc == GDEFSTOR_OK && at < s->base.n &&
       s->base.v[s->base_by_parent[at]].parent == item;
       at++) {
    size_t k = s->base_by_parent[at];
    const Item * r = &s->base.v[k];
    if (s->used[k] || r->group == 0 ||
        (r->lang_len != 0 &&
            !same_span(r->lang, r->lang_len, lang, lang_len))) {
      continue;
    }
    rc = carry_tree(s, k, t, lang, lang_len, depth + 1);
  }
  return rc;
}

/* A translation no tree of the save names stays, less the personal values of
 * a subject the item no longer names. */
static GDEFSTOR_Result carry_translation(Save * s, size_t j, size_t of) {
  const Item * r = &s->base.v[j];
  size_t row = 0;
  uint32_t c;
  GDEFSTOR_Result rc = tgt_translation(s, of, r->lang, r->lang_len, &row);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  r = &s->base.v[j];
  s->t[row].srev = r->srev;
  for (c = 0; c < s->t[row].ncols; c++) {
    const GDEFSTOR_MField * f = col_field(s->type, s->t[row].group, c);
    const Tgt * x = &s->t[of];
    s->t[row].cols[c] = *base_col(r, c);
    if (gdefstor_model_marker(f, s->t[row].group) || !personal_of(f) ||
        s->t[row].cols[c].type == 0) {
      continue;
    }
    if ((f->flags & GDEFSTOR_FIELD_MULTIPLE) != 0) {
      if (!subject_matches(s, &s->t[x->parent], f->parent, f,
              &s->t[row].cols[c])) {
        memset(&s->t[row].cols[c], 0, sizeof s->t[row].cols[c]);
      }
    } else if (!subject_matches(s, x, x->field, f, &s->t[row].cols[c])) {
      memset(&s->t[row].cols[c], 0, sizeof s->t[row].cols[c]);
    }
  }
  return GDEFSTOR_OK;
}

/* Everything of language @p lang, which the save names no tree of. */
static GDEFSTOR_Result carry_language(Save * s, const char * lang,
    size_t lang_len) {
  size_t i;
  for (i = 0; i < s->nshared; i++) {
    uint64_t item;
    size_t j;
    size_t at;
    GDEFSTOR_Result rc;
    if (s->t[i].lang_len != 0 || s->t[i].base == GDEFSTOR_NONE) {
      continue;
    }
    item = s->t[i].id;
    j = base_row(s, item, lang, lang_len);
    if (j != GDEFSTOR_NONE && s->base.v[j].group == s->t[i].group) {
      rc = carry_translation(s, j, i);
      if (rc != GDEFSTOR_OK) {
        return rc;
      }
    }
    for (at = first_child(s, item);
         at < s->base.n && s->base.v[s->base_by_parent[at]].parent == item;
         at++) {
      size_t k = s->base_by_parent[at];
      const Item * r = &s->base.v[k];
      if (s->used[k] || !same_span(r->lang, r->lang_len, lang, lang_len) ||
          !gdefstor_model_group_localized(s->type, r->group)) {
        continue;
      }
      rc = carry_tree(s, k, i, lang, lang_len, 0);
      if (rc != GDEFSTOR_OK) {
        return rc;
      }
    }
  }
  return GDEFSTOR_OK;
}

/* Another language's personal list items of a subject their holder no longer
 * names close with the change, from target @p first. */
static void drop_subjects(Save * s, size_t first) {
  size_t i;
  for (i = first; i < s->n; i++) {
    Tgt * x = &s->t[i];
    const GDEFSTOR_MField * d;
    size_t k;
    size_t left = 0;
    if (x->translation || x->dead || x->lang_len == 0 ||
        x->base == GDEFSTOR_NONE || x->field == GDEFSTOR_NONE ||
        is_source(s, x->lang, x->lang_len)) {
      continue;
    }
    d = &s->type->f[x->field];
    if (d->type == GDEFSTOR_FIELD_GROUP || !personal_of(d) ||
        !gdefstor_model_value_equal(&x->cols[0],
            base_col(&s->base.v[x->base], 0)) ||
        subject_matches(s, &s->t[x->parent], d->parent, d, &x->cols[0])) {
      continue;
    }
    x->dead = 1;
    s->used[x->base] = 0;
    for (k = 0; k < s->n; k++) {
      const Tgt * o = &s->t[k];
      left += !o->dead && !o->translation && o->parent == x->parent &&
              o->field == x->field &&
              same_span(o->lang, o->lang_len, x->lang, x->lang_len);
    }
    if (left != 0 || (d->flags & GDEFSTOR_FIELD_PER_LANGUAGE) == 0) {
      continue;
    }
    /* The list is empty now: the language has none of its own. */
    for (k = 0; k < s->n; k++) {
      Tgt * o = &s->t[k];
      if (s->t[x->parent].lang_len != 0 ? k == x->parent
                                        : o->translation &&
                                              o->of == x->parent &&
                                              same_span(o->lang, o->lang_len,
                                                  x->lang, x->lang_len)) {
        memset(&o->cols[d->marker], 0, sizeof o->cols[d->marker]);
      }
    }
  }
}

/* Retired columns keep their stored values, and the items and translations of
 * retired fields under a continued item stay as they are. */
static GDEFSTOR_Result carry_retired(Save * s) {
  size_t i;
  size_t j;
  size_t * idx = NULL;
  size_t count;
  GDEFSTOR_Result rc = GDEFSTOR_OK;
  for (i = 0; rc == GDEFSTOR_OK && i < s->n; i++) {
    uint32_t c;
    size_t at;
    uint64_t item;
    if (s->t[i].base == GDEFSTOR_NONE || s->t[i].dead) {
      continue;
    }
    {
      Tgt * x = &s->t[i];
      const Item * b = &s->base.v[x->base];
      for (c = 0; c < x->ncols; c++) {
        if (col_field(s->type, x->group, c)->eff_retired) {
          x->cols[c] = *base_col(b, c);
          if (x->bl != NULL) {
            /* Whatever MAC came with the tree or a revert was of another
             * value; carry_blind() gives this one its own. */
            memset(&x->bl[c], 0, sizeof x->bl[c]);
          }
        }
      }
      item = b->item;
      if (x->translation) {
        continue;
      }
    }
    for (at = first_child(s, item); rc == GDEFSTOR_OK && at < s->base.n &&
         s->base.v[s->base_by_parent[at]].parent == item;
         at++) {
      size_t k = s->base_by_parent[at];
      const Item * r = &s->base.v[k];
      size_t nt;
      if (s->used[k] || !group_retired(s->type, r->group) ||
          (r->lang_len != 0 && !langs_has(&s->keep, r->lang, r->lang_len))) {
        continue;
      }
      /* Its own items are retired too, and carried when the outer loop
       * reaches it. */
      rc = carry_row(s, k, i, &nt);
    }
  }
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  /* The translations of the items that stay. */
  count = s->n;
  rc = gdefstor_model_sort(s->alloc, count, by_target_row, s->t, &idx);
  for (j = 0; rc == GDEFSTOR_OK && j < s->base.n; j++) {
    const Item * r = &s->base.v[j];
    size_t lo = 0;
    size_t hi = count;
    size_t of = GDEFSTOR_NONE;
    size_t row = 0;
    uint32_t c;
    int any = 0;
    if (s->used[j] || r->lang_len == 0 ||
        gdefstor_model_group_localized(s->type, r->group) ||
        !langs_has(&s->keep, r->lang, r->lang_len)) {
      continue;
    }
    while (lo < hi) {
      size_t mid = lo + (hi - lo) / 2;
      if (s->t[idx[mid]].id < r->item) {
        lo = mid + 1;
      } else {
        hi = mid;
      }
    }
    for (; lo < count && s->t[idx[lo]].id == r->item; lo++) {
      if (s->t[idx[lo]].lang_len == 0) {
        of = idx[lo];
      }
    }
    if (of == GDEFSTOR_NONE) {
      continue;
    }
    for (c = 0; c < s->type->group_ncols[r->group]; c++) {
      any |= col_field(s->type, r->group, c)->eff_retired &&
             base_col(r, c)->type != 0;
    }
    if (!group_retired(s->type, r->group) && !any) {
      continue;
    }
    rc = tgt_translation(s, of, r->lang, r->lang_len, &row);
    if (rc != GDEFSTOR_OK) {
      break;
    }
    r = &s->base.v[j];
    s->t[row].srev = r->srev;
    for (c = 0; c < s->t[row].ncols; c++) {
      if (group_retired(s->type, r->group) ||
          col_field(s->type, r->group, c)->eff_retired) {
        s->t[row].cols[c] = *base_col(r, c);
      }
    }
  }
  gcu_allocator_free(s->alloc, idx);
  return rc;
}

/* A translation row other than the root's with no column set says nothing. */
static void drop_empty(Save * s) {
  size_t i;
  for (i = 0; i < s->n; i++) {
    Tgt * x = &s->t[i];
    uint32_t c;
    int any = 0;
    if (!x->translation || x->group == 0 || x->dead) {
      continue;
    }
    for (c = 0; c < x->ncols; c++) {
      any |= x->cols[c].type != 0;
    }
    if (!any) {
      x->dead = 1;
      if (x->base != GDEFSTOR_NONE) {
        s->used[x->base] = 0;
      }
    }
  }
}

static int cols_same(const Tgt * x, const Item * b) {
  uint32_t c;
  for (c = 0; c < x->ncols; c++) {
    if (!gdefstor_model_value_equal(&x->cols[c], base_col(b, c))) {
      return 0;
    }
  }
  /* A stored row with more columns than the declaration has is damage. */
  return b->nvals <= x->ncols;
}

/* Whether translation target @p x says of itself what @p b said: a list's
 * marker is left out, since what a language writes there is the list's own
 * items. */
static int content_same(const Save * s, const Tgt * x, const Item * b) {
  uint32_t c;
  for (c = 0; c < x->ncols; c++) {
    if (!gdefstor_model_marker(col_field(s->type, x->group, c), x->group) &&
        !gdefstor_model_value_equal(&x->cols[c], base_col(b, c))) {
      return 0;
    }
  }
  return b->nvals <= x->ncols;
}

/* The source revision each translation row a saved tree names records. */
static void assign_source_revisions(Save * s) {
  size_t i;
  for (i = 0; i < s->n; i++) {
    Tgt * x = &s->t[i];
    if (!x->translation || !x->in_tree || x->dead) {
      continue;
    }
    if (x->stamp != 0) {
      x->srev = x->stamp;
    } else if (x->base != GDEFSTOR_NONE &&
               content_same(s, x, &s->base.v[x->base])) {
      x->srev = s->base.v[x->base].srev;
    } else {
      x->srev = s->revision;
    }
  }
}

/* Order keys for one run of siblings (targets @p run[0..m), in order). An
 * item that stays under the same parent keeps its key when it is on the
 * longest run of keys already in order; every other item gets a key between
 * its neighbours'. When a gap is too small, the run is renumbered. */
static GDEFSTOR_Result order_run(Save * s, const size_t * run, size_t m) {
  size_t * tail = NULL;   /* LIS: index into run of the tail of each length */
  size_t * prev = NULL;
  unsigned char * keep = NULL;
  size_t len = 0;
  size_t i;
  GDEFSTOR_Result rc = GDEFSTOR_OK;
  tail = (size_t *)gdefstor_mem(s->alloc, m * sizeof *tail);
  prev = (size_t *)gdefstor_mem(s->alloc, m * sizeof *prev);
  keep = (unsigned char *)gdefstor_mem0(s->alloc, m);
  if (tail == NULL || prev == NULL || keep == NULL) {
    rc = GDEFSTOR_ERR_OOM;
    goto done;
  }
  for (i = 0; i < m; i++) {
    const Tgt * x = &s->t[run[i]];
    const Item * b;
    double key;
    size_t lo = 0;
    size_t hi = len;
    prev[i] = GDEFSTOR_NONE;
    if (x->base == GDEFSTOR_NONE) {
      continue;
    }
    b = &s->base.v[x->base];
    if (b->parent != parent_id(s, x)) {
      continue;
    }
    key = b->order;
    while (lo < hi) {
      size_t mid = lo + (hi - lo) / 2;
      if (s->base.v[s->t[run[tail[mid]]].base].order < key) {
        lo = mid + 1;
      } else {
        hi = mid;
      }
    }
    prev[i] = lo > 0 ? tail[lo - 1] : GDEFSTOR_NONE;
    tail[lo] = i;
    if (lo == len) {
      len += 1;
    }
  }
  if (len > 0) {
    size_t at = tail[len - 1];
    while (at != GDEFSTOR_NONE) {
      keep[at] = 1;
      at = prev[at];
    }
  }
  for (i = 0; i < m;) {
    size_t j = i;
    double lo_key;
    double hi_key;
    int has_lo;
    int has_hi;
    size_t gap;
    size_t k;
    if (keep[i]) {
      s->t[run[i]].order = s->base.v[s->t[run[i]].base].order;
      i += 1;
      continue;
    }
    while (j < m && !keep[j]) {
      j += 1;
    }
    gap = j - i;
    has_lo = i > 0;
    has_hi = j < m;
    lo_key = has_lo ? s->t[run[i - 1]].order : 0.0;
    hi_key = has_hi ? s->base.v[s->t[run[j]].base].order : 0.0;
    for (k = 0; k < gap; k++) {
      double key;
      if (has_lo && has_hi) {
        key = lo_key + (hi_key - lo_key) * (double)(k + 1) / (double)(gap + 1);
      } else if (has_lo) {
        key = lo_key + (double)(k + 1);
      } else if (has_hi) {
        key = hi_key - (double)(gap - k);
      } else {
        key = (double)(k + 1);
      }
      s->t[run[i + k]].order = key;
    }
    i = j;
  }
  /* Too close, or out of order through rounding: renumber the run. */
  for (i = 1; i < m; i++) {
    double gap = s->t[run[i]].order - s->t[run[i - 1]].order;
    if (!(gap >= GDEFSTOR_MODEL_ORDER_EPSILON)) {
      size_t k;
      for (k = 0; k < m; k++) {
        s->t[run[k]].order = (double)(k + 1);
      }
      break;
    }
  }
done:
  gcu_allocator_free(s->alloc, tail);
  gcu_allocator_free(s->alloc, prev);
  gcu_allocator_free(s->alloc, keep);
  return rc;
}

/* Runs are the targets with one parent, field and language, in target order,
 * which is the tree's order. */
static GDEFSTOR_Result assign_orders(Save * s) {
  size_t * idx = NULL;
  size_t * run = NULL;
  size_t i = 0;
  GDEFSTOR_Result rc;
  if (s->n == 0) {
    return GDEFSTOR_OK;
  }
  s->t[0].order = 0.0;
  rc = gdefstor_model_sort(s->alloc, s->n, by_parent_field, s->t, &idx);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  run = (size_t *)gdefstor_mem(s->alloc, s->n * sizeof *run);
  if (run == NULL) {
    gcu_allocator_free(s->alloc, idx);
    return GDEFSTOR_ERR_OOM;
  }
  while (rc == GDEFSTOR_OK && i < s->n) {
    size_t j = i;
    size_t m = 0;
    while (j < s->n && by_parent_field(s->t, idx[i], idx[j]) == 0) {
      const Tgt * x = &s->t[idx[j]];
      if (!x->has_order && !x->dead && idx[j] != 0) {
        run[m++] = idx[j];
      }
      j += 1;
    }
    if (m > 0) {
      rc = order_run(s, run, m);
    }
    i = j;
  }
  gcu_allocator_free(s->alloc, run);
  gcu_allocator_free(s->alloc, idx);
  return rc;
}

/* The items one language sees: the shared ones and its own lists'. */
static GDEFSTOR_Result check_composed(const Save * s) {
  size_t shared = 0;
  size_t i;
  size_t k;
  for (i = 0; i < s->n; i++) {
    shared += !s->t[i].dead && s->t[i].lang_len == 0;
  }
  if (shared > GDEFSTOR_MODEL_MAX_ITEMS) {
    return GDEFSTOR_ERR_LIMIT;
  }
  for (k = 0; k < s->keep.n; k++) {
    size_t own = 0;
    for (i = 0; i < s->n; i++) {
      own += !s->t[i].dead && !s->t[i].translation &&
             same_span(s->t[i].lang, s->t[i].lang_len, s->keep.v[k].tag,
                 s->keep.v[k].len);
    }
    if (own > GDEFSTOR_MODEL_MAX_ITEMS - shared) {
      return GDEFSTOR_ERR_LIMIT;
    }
  }
  return GDEFSTOR_OK;
}

/* A personal value a row carries into its next version unchanged keeps its
 * blind row: the current version's MAC goes with it, unless the tree gave
 * one. The value is the same ciphertext and subject, so the same plaintext,
 * and its MAC is the same MAC. */
static void carry_blind(Save * s) {
  size_t i;
  for (i = 0; i < s->n; i++) {
    Tgt * x = &s->t[i];
    const Item * b;
    uint32_t c;
    if (x->bl == NULL || x->base == GDEFSTOR_NONE) {
      continue;
    }
    b = &s->base.v[x->base];
    for (c = 0; c < x->ncols; c++) {
      const GDEFSTOR_MField * f = col_field(s->type, x->group, c);
      const GDEFSTOR_BlindVal * was;
      if (x->bl[c].set || x->cols[c].type == 0 ||
          (f->flags & GDEFSTOR_FIELD_PERSONAL) == 0 ||
          gdefstor_model_marker(f, x->group) ||
          !gdefstor_model_value_equal(&x->cols[c], base_col(b, c))) {
        continue;
      }
      was = blind_of(&s->base, b->item, b->lang, b->lang_len, b->from, f->id);
      if (was != NULL) {
        x->bl[c] = *was;
      }
    }
  }
}

/* The blind rows of one new version: one per personal value with a MAC. */
static void blinds_of(Save * s, const Tgt * x, int count_only, size_t * n) {
  uint32_t c;
  for (c = 0; x->bl != NULL && c < x->ncols; c++) {
    const GDEFSTOR_MField * f = col_field(s->type, x->group, c);
    GDEFSTOR_ModelBlind * o;
    if (!x->bl[c].set || x->cols[c].type == 0 ||
        (f->flags & GDEFSTOR_FIELD_PERSONAL) == 0 ||
        gdefstor_model_marker(f, x->group)) {
      continue;
    }
    if (count_only) {
      *n += 1;
      continue;
    }
    o = &s->blinds[s->nblind];
    memset(o, 0, sizeof *o);
    o->item = x->id;
    o->field = f->id;
    o->subject = x->cols[c].subject;
    o->subject_len = x->cols[c].subject_len;
    o->mac = x->bl[c].mac;
    o->key_id = x->bl[c].key_id;
    o->version = x->bl[c].version;
    o->language = x->lang;
    o->language_len = x->lang_len;
    s->nblind += 1;
  }
}

static void close_row(Save * s, const Item * b) {
  GDEFSTOR_ModelClose * c = &s->closes[s->nclose];
  c->group = b->group;
  c->item = b->item;
  c->valid_from = b->from;
  c->language = b->lang;
  c->language_len = b->lang_len;
  s->nclose += 1;
}

/* The closes and inserts that take the current versions to the targets, and
 * the blind rows of the inserts. */
static GDEFSTOR_Result diff_rows(Save * s) {
  size_t i;
  size_t nbl = 0;
  if (s->personal) {
    carry_blind(s);
    for (i = 0; i < s->n; i++) {
      blinds_of(s, &s->t[i], 1, &nbl);
    }
  }
  s->closes = (GDEFSTOR_ModelClose *)gdefstor_mem0(s->alloc,
      (s->base.n + 1) * sizeof *s->closes);
  s->inserts = (GDEFSTOR_ModelItem *)gdefstor_mem0(s->alloc,
      (s->n + 1) * sizeof *s->inserts);
  s->blinds = (GDEFSTOR_ModelBlind *)gdefstor_mem0(s->alloc,
      (nbl + 1) * sizeof *s->blinds);
  if (s->closes == NULL || s->inserts == NULL || s->blinds == NULL) {
    return GDEFSTOR_ERR_OOM;
  }
  for (i = 0; i < s->n; i++) {
    const Tgt * x = &s->t[i];
    GDEFSTOR_ModelItem * ins;
    if (x->dead) {
      continue;
    }
    if (x->base != GDEFSTOR_NONE) {
      const Item * b = &s->base.v[x->base];
      if (b->parent == parent_id(s, x) && b->order == x->order &&
          b->srev == x->srev && cols_same(x, b)) {
        /* Unchanged: no new version, so no blind row either. */
        continue;
      }
      close_row(s, b);
    }
    ins = &s->inserts[s->ninsert];
    ins->group = x->group;
    ins->item = x->id;
    ins->parent = parent_id(s, x);
    ins->order = x->order;
    ins->values = x->cols;
    ins->value_count = x->ncols;
    ins->source_revision = x->srev;
    ins->language = x->lang;
    ins->language_len = x->lang_len;
    s->ninsert += 1;
    blinds_of(s, x, 0, NULL);
  }
  for (i = 0; i < s->base.n; i++) {
    if (!s->used[i]) {
      close_row(s, &s->base.v[i]);
    }
  }
  return GDEFSTOR_OK;
}

/* Everything after the targets exist: retired data, keys and the rows. */
static GDEFSTOR_Result save_finish(Save * s) {
  GDEFSTOR_Result rc = carry_retired(s);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  drop_empty(s);
  assign_ids(s);
  assign_source_revisions(s);
  rc = check_composed(s);
  if (rc == GDEFSTOR_OK) {
    rc = assign_orders(s);
  }
  if (rc == GDEFSTOR_OK) {
    rc = diff_rows(s);
  }
  return rc;
}

/* The shape every row of an entity has (the head of this section), and the
 * languages its root rows give it. */
static GDEFSTOR_Result check_rows(const Save * s, const Items * it,
    Langs * out) {
  const GDEFSTOR_Type * type = s->type;
  size_t i;
  size_t roots = 0;
  for (i = 0; i < it->n; i++) {
    const Item * r = &it->v[i];
    int localized;
    if (r->item == 0 || r->item > s->e->last_item ||
        r->group >= type->next_group ||
        r->nvals > type->group_ncols[r->group]) {
      return GDEFSTOR_ERR_CORRUPT;
    }
    localized = gdefstor_model_group_localized(type, r->group);
    if (r->lang_len != 0 && !localized) {
      /* A translation row. */
      if (is_source(s, r->lang, r->lang_len) || r->parent != 0 ||
          r->order != 0.0 || r->srev == 0 || r->srev > s->e->revision) {
        return GDEFSTOR_ERR_CORRUPT;
      }
    } else if ((localized && r->lang_len == 0) || r->srev != 0 ||
               (r->group == 0) != (r->parent == 0)) {
      return GDEFSTOR_ERR_CORRUPT;
    }
    if (r->group == 0) {
      int added = 0;
      GDEFSTOR_Result rc;
      roots += r->lang_len == 0;
      rc = r->lang_len == 0
               ? langs_add(out, s->source, s->source_len, &added)
               : langs_add(out, r->lang, r->lang_len, &added);
      if (rc != GDEFSTOR_OK) {
        return rc;
      }
      if (!added || out->n > GDEFSTOR_MODEL_MAX_LANGUAGES) {
        return GDEFSTOR_ERR_CORRUPT;
      }
    }
  }
  if (it->n != 0 && roots != 1) {
    return GDEFSTOR_ERR_CORRUPT;
  }
  for (i = 0; i < it->n; i++) {
    if (it->v[i].lang_len != 0 &&
        !langs_has(out, it->v[i].lang, it->v[i].lang_len)) {
      return GDEFSTOR_ERR_CORRUPT;
    }
  }
  return GDEFSTOR_OK;
}

static int by_item_lang(const void * ctx, size_t a, size_t b) {
  const Item * v = (const Item *)ctx;
  int c = cmp_u64(v[a].item, v[b].item);
  return c != 0 ? c
                : lang_cmp(v[a].lang, v[a].lang_len, v[b].lang, v[b].lang_len);
}

/* Load every current row of an entity (none for a new one) and index them. */
static GDEFSTOR_Result save_begin(Save * s, GDEFSTOR_Write * write,
    const GDEFSTOR_Type * type, void * txn, const Ent * e) {
  size_t i;
  GDEFSTOR_Result rc;
  GDEFSTOR_Store * store = write->store;
  s->store = store;
  s->alloc = store->alloc;
  s->type = type;
  s->e = e;
  s->source = e->source;
  s->source_len = e->source_len;
  s->id_cap = write->limits.max_public_id_bytes;
  s->personal = gdefstor_model_has_personal(type) &&
                gdefstor_model_has_blind(store);
  s->base.alloc = store->alloc;
  s->past.alloc = store->alloc;
  s->now.alloc = store->alloc;
  s->keep.alloc = store->alloc;
  s->base_root = GDEFSTOR_NONE;
  s->next_item = e->last_item;
  if (e->revision == UINT64_MAX) {
    return GDEFSTOR_ERR_LIMIT;
  }
  s->revision = e->revision + 1;
  if (e->row != 0 && e->revision != 0) {
    rc = load_items(store, txn, write->tenant, write->tenant_len, e->row, 0,
        NULL, 0, s->personal, &s->base);
    if (rc != GDEFSTOR_OK) {
      return rc;
    }
  }
  rc = check_rows(s, &s->base, &s->now);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  rc = gdefstor_model_sort(s->alloc, s->base.n, by_item_lang, s->base.v,
      &s->base_idx);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  rc = gdefstor_model_sort(s->alloc, s->base.n, by_parent_id, s->base.v,
      &s->base_by_parent);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  s->used = (unsigned char *)gdefstor_mem0(s->alloc, s->base.n + 1);
  if (s->used == NULL) {
    return GDEFSTOR_ERR_OOM;
  }
  for (i = 0; i < s->base.n; i++) {
    const Item * b = &s->base.v[i];
    if (b->to != 0 ||
        (i > 0 && by_item_lang(s->base.v, s->base_idx[i - 1],
                      s->base_idx[i]) == 0)) {
      return GDEFSTOR_ERR_CORRUPT;
    }
    if (b->group == 0 && b->lang_len == 0) {
      s->base_root = i;
    }
  }
  return GDEFSTOR_OK;
}

/* ---- planning a save ----------------------------------------------------- */

/* The tree of @p lang among @p count, or NULL when the save names none. */
static const GDEFSTOR_LanguageTree * tree_of(
    const GDEFSTOR_LanguageTree * trees, size_t count, const char * lang,
    size_t lang_len) {
  size_t i;
  for (i = 0; i < count; i++) {
    if (same_span(trees[i].language, trees[i].language_len, lang, lang_len)) {
      return &trees[i];
    }
  }
  return NULL;
}

/* The source layer, from its tree or as it is. */
static GDEFSTOR_Result plan_source(Save * s,
    const GDEFSTOR_LanguageTree * lt) {
  size_t root;
  GDEFSTOR_Result rc;
  if (lt == NULL) {
    if (s->base_root == GDEFSTOR_NONE) {
      return GDEFSTOR_ERR_CORRUPT;
    }
    return carry_tree(s, s->base_root, GDEFSTOR_NONE, s->source,
        s->source_len, 0);
  }
  rc = tgt_new(s, 0, GDEFSTOR_NONE, GDEFSTOR_NONE, "", 0, &root);
  if (rc == GDEFSTOR_OK) {
    rc = resolve_node(s, lt->tree, 0, root, GDEFSTOR_NONE, s->source,
        s->source_len);
  }
  if (rc == GDEFSTOR_OK) {
    rc = map_ids(s, 0);
  }
  if (rc == GDEFSTOR_OK) {
    rc = check_structure(s, 0);
  }
  return rc;
}

/* A translation's tree, against the source layer already planned. */
static GDEFSTOR_Result plan_translation(Save * s,
    const GDEFSTOR_LanguageTree * lt) {
  Trans tr;
  size_t first = s->n;
  GDEFSTOR_Result rc;
  tr.lt = lt;
  tr.seen = (unsigned char *)gdefstor_mem0(s->alloc, s->base.n + 1);
  if (tr.seen == NULL) {
    return GDEFSTOR_ERR_OOM;
  }
  rc = trans_node(s, &tr, 0, 0, s->base_root, GDEFSTOR_NONE);
  gcu_allocator_free(s->alloc, tr.seen);
  if (rc == GDEFSTOR_OK) {
    rc = map_ids(s, first);
  }
  if (rc == GDEFSTOR_OK) {
    drop_subjects(s, first);
    rc = check_structure(s, first);
  }
  if (rc == GDEFSTOR_OK) {
    assign_ids(s);
  }
  return rc;
}

/* Plan the save of @p count trees (a NULL tree removes its language).
 * @p source is the tree that names the source before revision 1. */
static GDEFSTOR_Result plan_trees(Save * s,
    const GDEFSTOR_LanguageTree * trees, size_t count,
    const GDEFSTOR_LanguageTree * source) {
  const GDEFSTOR_LanguageTree * st;
  size_t i;
  GDEFSTOR_Result rc = GDEFSTOR_OK;
  if (s->e->revision == 0) {
    if (source == NULL) {
      /* Only removals of languages it does not have. */
      return GDEFSTOR_OK;
    }
    s->source = source->language;
    s->source_len = source->language_len;
  }
  for (i = 0; rc == GDEFSTOR_OK && i < s->now.n; i++) {
    const GDEFSTOR_LanguageTree * lt =
        tree_of(trees, count, s->now.v[i].tag, s->now.v[i].len);
    if (lt == NULL || lt->tree != NULL) {
      rc = langs_add(&s->keep, s->now.v[i].tag, s->now.v[i].len, NULL);
    }
  }
  for (i = 0; rc == GDEFSTOR_OK && i < count; i++) {
    if (trees[i].tree != NULL) {
      if (!langs_has(&s->keep, trees[i].language, trees[i].language_len)) {
        rc = langs_add(&s->keep, trees[i].language, trees[i].language_len,
            NULL);
      }
    } else if (is_source(s, trees[i].language, trees[i].language_len)) {
      rc = GDEFSTOR_ERR_INVALID;
    }
  }
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  if (s->keep.n > GDEFSTOR_MODEL_MAX_LANGUAGES) {
    return GDEFSTOR_ERR_LIMIT;
  }
  st = tree_of(trees, count, s->source, s->source_len);
  rc = plan_source(s, st);
  if (rc == GDEFSTOR_OK) {
    assign_ids(s);
    rc = index_shared(s);
  }
  for (i = 0; rc == GDEFSTOR_OK && i < count; i++) {
    if (trees[i].tree != NULL &&
        !is_source(s, trees[i].language, trees[i].language_len)) {
      rc = plan_translation(s, &trees[i]);
    }
  }
  for (i = 0; rc == GDEFSTOR_OK && i < s->keep.n; i++) {
    const char * lang = s->keep.v[i].tag;
    size_t lang_len = s->keep.v[i].len;
    size_t first = s->n;
    if (is_source(s, lang, lang_len) ||
        tree_of(trees, count, lang, lang_len) != NULL) {
      continue;
    }
    rc = carry_language(s, lang, lang_len);
    if (rc == GDEFSTOR_OK) {
      drop_subjects(s, first);
    }
  }
  if (rc == GDEFSTOR_OK) {
    rc = save_finish(s);
  }
  return rc;
}

/* Write the planned rows as the next revision, one apply. Nothing changed:
 * nothing is written and *out_revision is 0. */
static GDEFSTOR_Result save_apply(Save * s, GDEFSTOR_Write * write, void * txn,
    const GDEFSTOR_RevisionMeta * meta, uint64_t * out_revision) {
  const GDEFSTOR_Allocator * alloc = s->alloc;
  GDEFSTOR_ModelRevision r;
  GDEFSTOR_ModelApply a;
  Langs touched;
  char * text = NULL;
  size_t text_len = 0;
  size_t text_cap = 0;
  size_t i;
  GDEFSTOR_Result rc = GDEFSTOR_OK;
  if (out_revision != NULL) {
    *out_revision = 0;
  }
  if (s->nclose == 0 && s->ninsert == 0) {
    return GDEFSTOR_OK;
  }
  memset(&touched, 0, sizeof touched);
  touched.alloc = alloc;
  /* The revision's languages: those of the rows, sorted, joined by ','. A
   * '' row is the source language's. */
  for (i = 0; rc == GDEFSTOR_OK && i < s->nclose + s->ninsert; i++) {
    const char * lang = i < s->nclose ? s->closes[i].language
                                      : s->inserts[i - s->nclose].language;
    size_t len = i < s->nclose ? s->closes[i].language_len
                               : s->inserts[i - s->nclose].language_len;
    if (len == 0) {
      lang = s->source;
      len = s->source_len;
    }
    if (!langs_has(&touched, lang, len)) {
      rc = langs_add(&touched, lang, len, NULL);
    }
  }
  for (i = 0; rc == GDEFSTOR_OK && i < touched.n; i++) {
    if (i > 0) {
      rc = gdefstor_buf_append(&text, &text_len, &text_cap, alloc, ",", 1);
    }
    if (rc == GDEFSTOR_OK) {
      rc = gdefstor_buf_append(&text, &text_len, &text_cap, alloc,
          touched.v[i].tag, touched.v[i].len);
    }
  }
  if (rc != GDEFSTOR_OK) {
    gcu_allocator_free(alloc, text);
    langs_release(&touched);
    return rc;
  }
  memset(&r, 0, sizeof r);
  r.revision = s->revision;
  r.who = meta->who_len == 0 ? "" : meta->who;
  r.who_len = meta->who_len;
  r.when_ms = meta->when_ms;
  r.why = meta->why_len == 0 ? "" : meta->why;
  r.why_len = meta->why_len;
  r.languages = text;
  r.languages_len = text_len;
  r.schema = meta->schema;
  r.schema_len = meta->schema_len;
  for (i = 0; i < s->ninsert; i++) {
    s->inserts[i].valid_from = r.revision;
    s->inserts[i].valid_to = 0;
  }
  /* A blind row indexes the version written in this same apply. */
  for (i = 0; i < s->nblind; i++) {
    s->blinds[i].valid_from = r.revision;
  }
  memset(&a, 0, sizeof a);
  a.row = s->e->row;
  a.revision = &r;
  a.last_item = s->next_item;
  a.closes = s->closes;
  a.close_count = s->nclose;
  a.inserts = s->inserts;
  a.insert_count = s->ninsert;
  a.blinds = s->nblind == 0 ? NULL : s->blinds;
  a.blind_count = s->nblind;
  if (s->e->revision == 0) {
    a.source_language = s->source;
    a.source_language_len = s->source_len;
  }
  if (s->e->pid_len != 0) {
    rc = touch_record(write, s->e->pid, s->e->pid_len);
    if (rc != GDEFSTOR_OK) {
      gcu_allocator_free(alloc, text);
      langs_release(&touched);
      return rc;
    }
  }
  rc = write->store->model.apply(write->store->model.ctx, txn, &a);
  gcu_allocator_free(alloc, text);
  if (rc == GDEFSTOR_OK && gdefstor_model_has_copies(write->store)) {
    /* The copies, in the value's own transaction. */
    GDEFSTOR_QueryLanguage * langs = (GDEFSTOR_QueryLanguage *)gdefstor_mem0(
        alloc, (touched.n + 1) * sizeof *langs);
    if (langs == NULL) {
      rc = GDEFSTOR_ERR_OOM;
    } else {
      for (i = 0; i < touched.n; i++) {
        langs[i].tag = touched.v[i].tag;
        langs[i].len = touched.v[i].len;
      }
      rc = gdefstor_model_copies_saved(write, txn, s->type, s->e->row,
          s->source, s->source_len, langs, touched.n);
      gcu_allocator_free(alloc, langs);
    }
  }
  langs_release(&touched);
  if (rc != GDEFSTOR_OK) {
    return gdefstor_model_break(write, rc);
  }
  if (out_revision != NULL) {
    *out_revision = r.revision;
  }
  return GDEFSTOR_OK;
}

/* The entity, its type and its write, for a save, a revert or an apply.
 * ERR_CONFLICT when the head is not @p base_revision. */
static GDEFSTOR_Result open_save(GDEFSTOR_Write * write,
    const char * public_id, size_t public_id_len, uint64_t base_revision,
    const GDEFSTOR_RevisionMeta * meta, void ** txn, Ent * e,
    GDEFSTOR_Type ** type) {
  GDEFSTOR_Store * store;
  GDEFSTOR_Result rc = write_store(write, &store);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  rc = check_meta(store, meta);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  rc = gdefstor_model_txn(write, txn);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  rc = find_entity(store, *txn, write->tenant, write->tenant_len, public_id,
      public_id_len, e);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  /* Linear history: every write builds on the newest revision. */
  if (e->revision != base_revision) {
    ent_release(store->alloc, e);
    return GDEFSTOR_ERR_CONFLICT;
  }
  rc = gdefstor_model_type_load(store, *txn, write->tenant, write->tenant_len,
      e->type, e->type_len, type);
  if (rc != GDEFSTOR_OK) {
    ent_release(store->alloc, e);
    return rc == GDEFSTOR_ERR_INVALID ? GDEFSTOR_ERR_CORRUPT : rc;
  }
  return GDEFSTOR_OK;
}

/* The marks of a save's trees: on revision 1 exactly one tree is marked, or
 * there is one tree, and it is the source; afterwards only the stored source
 * may be marked. */
static GDEFSTOR_Result trees_source(const Ent * e,
    const GDEFSTOR_LanguageTree * trees, size_t count,
    const GDEFSTOR_LanguageTree ** out_source) {
  const GDEFSTOR_LanguageTree * marked = NULL;
  const GDEFSTOR_LanguageTree * only = NULL;
  size_t ntrees = 0;
  size_t nmarked = 0;
  size_t i;
  *out_source = NULL;
  for (i = 0; i < count; i++) {
    const GDEFSTOR_LanguageTree * t = &trees[i];
    /* A translation cannot be of a revision that does not exist yet. */
    if (t->source_revision > e->revision &&
        t->source_revision - e->revision > 1) {
      return GDEFSTOR_ERR_INVALID;
    }
    if (t->tree != NULL) {
      only = t;
      ntrees += 1;
    }
    if (!t->is_source) {
      continue;
    }
    marked = t;
    nmarked += 1;
    if (e->revision != 0 && !same_span(t->language, t->language_len,
                                e->source, e->source_len)) {
      return GDEFSTOR_ERR_INVALID;
    }
  }
  if (e->revision != 0) {
    return GDEFSTOR_OK;
  }
  if (nmarked > 1 || (marked != NULL && marked->tree == NULL) ||
      (nmarked == 0 && ntrees > 1)) {
    return GDEFSTOR_ERR_INVALID;
  }
  *out_source = marked != NULL ? marked : only;
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result check_trees(const GDEFSTOR_LanguageTree * trees,
    size_t count) {
  size_t i;
  size_t k;
  if (trees == NULL && count != 0) {
    return GDEFSTOR_ERR_INVALID;
  }
  if (count > GDEFSTOR_MODEL_MAX_LANGUAGES) {
    return GDEFSTOR_ERR_LIMIT;
  }
  for (i = 0; i < count; i++) {
    if (trees[i].size != sizeof trees[i] ||
        !gdefstor_model_lang_ok(trees[i].language, trees[i].language_len)) {
      return GDEFSTOR_ERR_INVALID;
    }
    for (k = 0; k < i; k++) {
      /* A language named twice in one save. */
      if (same_span(trees[k].language, trees[k].language_len,
              trees[i].language, trees[i].language_len)) {
        return GDEFSTOR_ERR_INVALID;
      }
    }
  }
  return GDEFSTOR_OK;
}

GDEFSTOR_Result gdefstor_entity_save_languages(GDEFSTOR_Write * write,
    const char * public_id, size_t public_id_len, uint64_t base_revision,
    const GDEFSTOR_RevisionMeta * meta, const GDEFSTOR_LanguageTree * trees,
    size_t count, uint64_t * out_revision) {
  void * txn = NULL;
  Ent e;
  GDEFSTOR_Type * type = NULL;
  const GDEFSTOR_LanguageTree * source = NULL;
  Save s;
  GDEFSTOR_Result rc = check_trees(trees, count);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  rc = open_save(write, public_id, public_id_len, base_revision, meta, &txn,
      &e, &type);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  memset(&s, 0, sizeof s);
  if (out_revision != NULL) {
    *out_revision = 0;
  }
  rc = trees_source(&e, trees, count, &source);
  if (rc == GDEFSTOR_OK) {
    rc = save_begin(&s, write, type, txn, &e);
  }
  if (rc == GDEFSTOR_OK) {
    rc = plan_trees(&s, trees, count, source);
  }
  if (rc == GDEFSTOR_OK) {
    rc = save_apply(&s, write, txn, meta, out_revision);
  }
  save_release(&s);
  gdefstor_type_free(type);
  ent_release(write->store->alloc, &e);
  return rc;
}

GDEFSTOR_Result gdefstor_entity_save(GDEFSTOR_Write * write,
    const char * public_id, size_t public_id_len, uint64_t base_revision,
    const GDEFSTOR_RevisionMeta * meta, const char * language,
    size_t language_len, const GDEFSTOR_Tree * tree, uint64_t * out_revision) {
  GDEFSTOR_LanguageTree one;
  if (tree == NULL) {
    return GDEFSTOR_ERR_INVALID;
  }
  memset(&one, 0, sizeof one);
  one.size = sizeof one;
  one.language = language;
  one.language_len = language_len;
  one.tree = tree;
  return gdefstor_entity_save_languages(write, public_id, public_id_len,
      base_revision, meta, &one, 1, out_revision);
}

GDEFSTOR_Result gdefstor_entity_remove_language(GDEFSTOR_Write * write,
    const char * public_id, size_t public_id_len, uint64_t base_revision,
    const GDEFSTOR_RevisionMeta * meta, const char * language,
    size_t language_len, uint64_t * out_revision) {
  GDEFSTOR_LanguageTree one;
  memset(&one, 0, sizeof one);
  one.size = sizeof one;
  one.language = language;
  one.language_len = language_len;
  return gdefstor_entity_save_languages(write, public_id, public_id_len,
      base_revision, meta, &one, 1, out_revision);
}

/* ---- reverting ----------------------------------------------------------- */

/* A target holding past row @p x. The old values come back with the blind rows
 * they had (those of a subject erased since are gone, and are not brought
 * back); a row brought back has no retired columns restored either. */
static GDEFSTOR_Result revert_row(Save * s, size_t ti, const Item * x) {
  const GDEFSTOR_Type * type = s->type;
  uint32_t c;
  int gone = base_row(s, x->item, x->lang, x->lang_len) == GDEFSTOR_NONE;
  s->t[ti].order = x->order;
  s->t[ti].has_order = 1;
  s->t[ti].srev = x->srev;
  for (c = 0; c < s->t[ti].ncols; c++) {
    const GDEFSTOR_MField * f = col_field(type, x->group, c);
    const GDEFSTOR_BlindVal * was;
    s->t[ti].cols[c] = *base_col(x, c);
    if (gone && f->eff_retired) {
      memset(&s->t[ti].cols[c], 0, sizeof s->t[ti].cols[c]);
    }
    if (s->t[ti].bl == NULL || (f->flags & GDEFSTOR_FIELD_PERSONAL) == 0 ||
        gdefstor_model_marker(f, x->group) || s->t[ti].cols[c].type == 0) {
      continue;
    }
    was = blind_of(&s->past, x->item, x->lang, x->lang_len, x->from, f->id);
    if (was != NULL) {
      s->t[ti].bl[c] = *was;
    }
  }
  return GDEFSTOR_OK;
}

/* Plan the entity back to its rows as of @p to_revision: the past tree,
 * parents first, as targets with their old ids and keys, then the past
 * translations. Retired fields are left out here: carry_retired() keeps the
 * current ones. */
static GDEFSTOR_Result plan_revert(Save * s, void * txn,
    const GDEFSTOR_Write * write, uint64_t to_revision) {
  const GDEFSTOR_Type * type = s->type;
  Items * old = &s->past;
  size_t * by_parent = NULL;
  size_t * stack_items = NULL;
  size_t * stack_tgts = NULL;
  size_t root = GDEFSTOR_NONE;
  size_t top = 0;
  size_t i;
  GDEFSTOR_Result rc;
  s->revert = 1;
  rc = load_items(s->store, txn, write->tenant, write->tenant_len, s->e->row,
      to_revision, NULL, 0, s->personal, old);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  rc = check_rows(s, old, &s->keep);
  if (rc == GDEFSTOR_OK && old->n == 0) {
    rc = GDEFSTOR_ERR_CORRUPT;
  }
  if (rc == GDEFSTOR_OK) {
    rc = gdefstor_model_sort(s->alloc, old->n, by_parent_id, old->v,
        &by_parent);
  }
  if (rc == GDEFSTOR_OK) {
    stack_items = (size_t *)gdefstor_mem(s->alloc,
        (old->n + 1) * sizeof(size_t));
    stack_tgts = (size_t *)gdefstor_mem(s->alloc,
        (old->n + 1) * sizeof(size_t));
    if (stack_items == NULL || stack_tgts == NULL) {
      rc = GDEFSTOR_ERR_OOM;
    }
  }
  if (rc == GDEFSTOR_OK) {
    for (i = 0; i < old->n; i++) {
      if (old->v[i].group == 0 && old->v[i].lang_len == 0) {
        root = i;
      }
    }
    stack_items[0] = root;
    stack_tgts[0] = GDEFSTOR_NONE;
    top = 1;
  }
  while (rc == GDEFSTOR_OK && top > 0) {
    size_t oi;
    size_t parent_t;
    size_t field;
    size_t ti;
    size_t lo = 0;
    size_t hi = old->n;
    const Item * x;
    top -= 1;
    oi = stack_items[top];
    parent_t = stack_tgts[top];
    x = &old->v[oi];
    field = type->group_owner[x->group];
    if (x->group != 0 && type->f[field].eff_retired) {
      continue;
    }
    rc = tgt_new(s, x->item, x->group == 0 ? GDEFSTOR_NONE : field, parent_t,
        x->lang, x->lang_len, &ti);
    if (rc == GDEFSTOR_OK) {
      rc = revert_row(s, ti, x);
    }
    if (rc != GDEFSTOR_OK) {
      break;
    }
    while (lo < hi) {
      size_t mid = lo + (hi - lo) / 2;
      if (old->v[by_parent[mid]].parent < x->item) {
        lo = mid + 1;
      } else {
        hi = mid;
      }
    }
    for (; lo < old->n && old->v[by_parent[lo]].parent == x->item; lo++) {
      /* A list's items hang from their own language's parent or a shared
       * one. */
      const Item * k = &old->v[by_parent[lo]];
      if (x->lang_len != 0 &&
          !same_span(k->lang, k->lang_len, x->lang, x->lang_len)) {
        rc = GDEFSTOR_ERR_CORRUPT;
        break;
      }
      if (top >= old->n) {
        rc = GDEFSTOR_ERR_CORRUPT;
        break;
      }
      stack_items[top] = by_parent[lo];
      stack_tgts[top] = ti;
      top += 1;
    }
  }
  if (rc == GDEFSTOR_OK) {
    rc = map_ids(s, 0);
  }
  if (rc == GDEFSTOR_OK) {
    rc = index_shared(s);
  }
  for (i = 0; rc == GDEFSTOR_OK && i < old->n; i++) {
    const Item * x = &old->v[i];
    size_t of;
    size_t ti;
    if (x->lang_len == 0 || gdefstor_model_group_localized(type, x->group)) {
      continue;
    }
    of = shared_tgt(s, x->item);
    if (of == GDEFSTOR_NONE) {
      continue; /* of a retired field's item */
    }
    rc = tgt_translation(s, of, x->lang, x->lang_len, &ti);
    if (rc == GDEFSTOR_OK) {
      rc = revert_row(s, ti, x);
    }
  }
  if (rc == GDEFSTOR_OK) {
    rc = check_structure(s, 0);
  }
  if (rc == GDEFSTOR_OK) {
    rc = save_finish(s);
  }
  gcu_allocator_free(s->alloc, by_parent);
  gcu_allocator_free(s->alloc, stack_items);
  gcu_allocator_free(s->alloc, stack_tgts);
  return rc;
}

GDEFSTOR_Result gdefstor_entity_revert(GDEFSTOR_Write * write,
    const char * public_id, size_t public_id_len, uint64_t base_revision,
    uint64_t to_revision, const GDEFSTOR_RevisionMeta * meta,
    uint64_t * out_revision) {
  void * txn = NULL;
  Ent e;
  GDEFSTOR_Type * type = NULL;
  Save s;
  GDEFSTOR_Result rc;
  rc = open_save(write, public_id, public_id_len, base_revision, meta, &txn,
      &e, &type);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  memset(&s, 0, sizeof s);
  if (out_revision != NULL) {
    *out_revision = 0;
  }
  if (to_revision == 0 || to_revision > e.revision) {
    rc = GDEFSTOR_ERR_INVALID;
  }
  if (rc == GDEFSTOR_OK) {
    rc = save_begin(&s, write, type, txn, &e);
  }
  if (rc == GDEFSTOR_OK) {
    rc = plan_revert(&s, txn, write, to_revision);
  }
  if (rc == GDEFSTOR_OK) {
    rc = save_apply(&s, write, txn, meta, out_revision);
  }
  save_release(&s);
  gdefstor_type_free(type);
  ent_release(write->store->alloc, &e);
  return rc;
}


/* ---- reading trees ------------------------------------------------------- */

typedef struct Build {
  const GDEFSTOR_Type * type;
  const Items * it;
  size_t * by_parent;
  GDEFSTOR_Tree * tree;
  const GDEFSTOR_Allocator * alloc;
} Build;

typedef struct Kid {
  size_t item;
  size_t field;
} Kid;

static int kid_before(const Build * b, const Kid * x, const Kid * y) {
  const Item * a = &b->it->v[x->item];
  const Item * c = &b->it->v[y->item];
  if (x->field != y->field) {
    return x->field < y->field;
  }
  if (a->order != c->order) {
    return a->order < c->order;
  }
  return a->item < c->item;
}

static GDEFSTOR_Result build_node(Build * b, size_t oi, size_t node,
    size_t field, size_t depth) {
  const Item * x = &b->it->v[oi];
  const GDEFSTOR_Type * t = b->type;
  uint32_t c;
  size_t lo = 0;
  size_t hi = b->it->n;
  size_t first;
  size_t count = 0;
  Kid * kids;
  size_t k;
  GDEFSTOR_Result rc = GDEFSTOR_OK;
  if (depth > GDEFSTOR_MODEL_MAX_DEPTH + 2) {
    return GDEFSTOR_ERR_CORRUPT;
  }
  for (c = 0; c < x->nvals; c++) {
    size_t cf;
    const GDEFSTOR_MField * f;
    if (x->vals[c].type == 0) {
      continue;
    }
    cf = t->col_field[t->col_base[x->group] + c];
    f = &t->f[cf];
    if (gdefstor_model_marker(f, x->group)) {
      /* Not a value of the tree: the language has a list of the field. */
      if (x->vals[c].type != GDEFSTOR_FIELD_BOOLEAN) {
        return GDEFSTOR_ERR_CORRUPT;
      }
      rc = gdefstor_tree_set_list(b->tree, node, f->name, f->name_len);
      if (rc != GDEFSTOR_OK) {
        return rc;
      }
      continue;
    }
    if (x->vals[c].type != f->type) {
      return GDEFSTOR_ERR_CORRUPT;
    }
    rc = (f->type != GDEFSTOR_FIELD_GROUP && field == cf)
             ? gdefstor_model_tree_put(b->tree, node, NULL, 0, &x->vals[c])
             : gdefstor_model_tree_put(b->tree, node, f->name, f->name_len,
                   &x->vals[c]);
    if (rc != GDEFSTOR_OK) {
      return rc;
    }
  }
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    if (b->it->v[b->by_parent[mid]].parent < x->item) {
      lo = mid + 1;
    } else {
      hi = mid;
    }
  }
  first = lo;
  while (lo < b->it->n && b->it->v[b->by_parent[lo]].parent == x->item) {
    lo += 1;
    count += 1;
  }
  if (count == 0) {
    return GDEFSTOR_OK;
  }
  kids = (Kid *)gdefstor_mem(b->alloc, count * sizeof *kids);
  if (kids == NULL) {
    return GDEFSTOR_ERR_OOM;
  }
  for (k = 0; k < count; k++) {
    const Item * y = &b->it->v[b->by_parent[first + k]];
    size_t owner;
    if (y->group == 0 || y->group >= t->next_group) {
      gcu_allocator_free(b->alloc, kids);
      return GDEFSTOR_ERR_CORRUPT;
    }
    owner = t->group_owner[y->group];
    if (t->f[owner].parent != field ||
        (field != GDEFSTOR_NONE && t->f[field].type != GDEFSTOR_FIELD_GROUP) ||
        /* A per-language item is in a list its holder's row marks. */
        ((t->f[owner].flags & GDEFSTOR_FIELD_PER_LANGUAGE) != 0 &&
            base_col(x, t->f[owner].marker)->type == 0)) {
      gcu_allocator_free(b->alloc, kids);
      return GDEFSTOR_ERR_CORRUPT;
    }
    kids[k].item = b->by_parent[first + k];
    kids[k].field = owner;
  }
  /* Insertion sort: siblings are few next to the cost of reading them. */
  for (k = 1; k < count; k++) {
    Kid v = kids[k];
    size_t j = k;
    while (j > 0 && kid_before(b, &v, &kids[j - 1])) {
      kids[j] = kids[j - 1];
      j -= 1;
    }
    kids[j] = v;
  }
  for (k = 0; k < count && rc == GDEFSTOR_OK; k++) {
    const Item * y = &b->it->v[kids[k].item];
    const GDEFSTOR_MField * f = &t->f[kids[k].field];
    size_t at;
    rc = gdefstor_model_tree_push(b->tree, node, f->name, f->name_len, y->item,
        y->order, &at);
    if (rc == GDEFSTOR_OK) {
      b->tree->items[at].source_revision = y->srev;
      rc = build_node(b, kids[k].item, at, kids[k].field, depth + 1);
    }
  }
  gcu_allocator_free(b->alloc, kids);
  return rc;
}

static GDEFSTOR_Result build_tree(const GDEFSTOR_Allocator * alloc,
    const GDEFSTOR_Type * type, const Items * it, GDEFSTOR_Tree ** out) {
  Build b;
  size_t i;
  size_t root = GDEFSTOR_NONE;
  GDEFSTOR_Result rc;
  for (i = 0; i < it->n; i++) {
    if (it->v[i].group == 0) {
      if (root != GDEFSTOR_NONE || it->v[i].parent != 0) {
        return GDEFSTOR_ERR_CORRUPT;
      }
      root = i;
    }
  }
  if (root == GDEFSTOR_NONE) {
    return GDEFSTOR_ERR_CORRUPT;
  }
  memset(&b, 0, sizeof b);
  b.type = type;
  b.it = it;
  b.alloc = alloc;
  rc = gdefstor_model_sort(alloc, it->n, by_parent_id, it->v, &b.by_parent);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  rc = gdefstor_tree_create(alloc, &b.tree);
  if (rc == GDEFSTOR_OK) {
    b.tree->items[0].id = it->v[root].item;
    b.tree->items[0].source_revision = it->v[root].srev;
    rc = build_node(&b, root, 0, GDEFSTOR_NONE, 0);
  }
  /* Every item must hang from the root: anything else is damage. */
  if (rc == GDEFSTOR_OK && b.tree->n != it->n) {
    rc = GDEFSTOR_ERR_CORRUPT;
  }
  gcu_allocator_free(alloc, b.by_parent);
  if (rc != GDEFSTOR_OK) {
    gdefstor_tree_free(b.tree);
    return rc;
  }
  *out = b.tree;
  return GDEFSTOR_OK;
}

/* The entity and its type, as of the last commit. */
static GDEFSTOR_Result open_read(GDEFSTOR_Store * store, const char * tenant,
    size_t tenant_len, const char * public_id, size_t public_id_len, Ent * e,
    GDEFSTOR_Type ** type) {
  GDEFSTOR_Result rc = read_args(store, tenant, tenant_len);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  rc = find_entity(store, NULL, tenant, tenant_len, public_id, public_id_len,
      e);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  if (type == NULL) {
    return GDEFSTOR_OK;
  }
  rc = gdefstor_model_type_load(store, NULL, tenant, tenant_len, e->type,
      e->type_len, type);
  if (rc != GDEFSTOR_OK) {
    ent_release(store->alloc, e);
    return rc == GDEFSTOR_ERR_INVALID ? GDEFSTOR_ERR_CORRUPT : rc;
  }
  return GDEFSTOR_OK;
}

/* Make the rows loaded for language @p lang its tree: a translation's '' rows
 * take its translatable values, markers and source revision, and keep nothing
 * of the source's in those columns. ERR_INVALID: no tree in the language. */
static GDEFSTOR_Result compose(const GDEFSTOR_Type * type, const Ent * e,
    const char * lang, size_t lang_len, Items * it) {
  int source = same_span(lang, lang_len, e->source, e->source_len);
  size_t * idx = NULL;
  size_t i;
  size_t kept = 0;
  int root = 0;
  GDEFSTOR_Result rc;
  for (i = 0; i < it->n; i++) {
    const Item * r = &it->v[i];
    if (r->group >= type->next_group ||
        r->nvals > type->group_ncols[r->group]) {
      return GDEFSTOR_ERR_CORRUPT;
    }
    if (r->group == 0 && (source ? r->lang_len == 0 : r->lang_len != 0)) {
      root = 1;
    }
  }
  if (!root) {
    return GDEFSTOR_ERR_INVALID;
  }
  if (source) {
    return GDEFSTOR_OK;
  }
  rc = sort_by_id(it->alloc, it->v, it->n, &idx);
  for (i = 0; rc == GDEFSTOR_OK && i < it->n; i++) {
    Item * r = &it->v[i];
    Item * tr = NULL;
    size_t lo = 0;
    size_t hi = it->n;
    uint32_t c;
    uint32_t ncols;
    if (r->lang_len != 0 || gdefstor_model_group_localized(type, r->group)) {
      continue;
    }
    while (lo < hi) {
      size_t mid = lo + (hi - lo) / 2;
      if (it->v[idx[mid]].item < r->item) {
        lo = mid + 1;
      } else {
        hi = mid;
      }
    }
    for (; lo < it->n && it->v[idx[lo]].item == r->item; lo++) {
      if (it->v[idx[lo]].lang_len != 0) {
        tr = &it->v[idx[lo]];
      }
    }
    ncols = type->group_ncols[r->group];
    if (ncols > r->nvals) {
      GDEFSTOR_Value * next = (GDEFSTOR_Value *)gcu_allocator_realloc(
          it->alloc, r->vals, ncols * sizeof *next);
      if (next == NULL) {
        rc = GDEFSTOR_ERR_OOM;
        break;
      }
      memset(next + r->nvals, 0, (ncols - r->nvals) * sizeof *next);
      r->vals = next;
      r->nvals = ncols;
    }
    for (c = 0; c < ncols; c++) {
      if (!col_layered(type, r->group, c)) {
        continue;
      }
      gdefstor_model_value_clear(it->alloc, &r->vals[c]);
      memset(&r->vals[c], 0, sizeof r->vals[c]);
      if (tr != NULL && c < tr->nvals) {
        r->vals[c] = tr->vals[c];
        memset(&tr->vals[c], 0, sizeof tr->vals[c]);
      }
    }
    r->srev = tr != NULL ? tr->srev : 0;
  }
  gcu_allocator_free(it->alloc, idx);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  /* The translation rows are spent: their items are the '' rows. */
  for (i = 0; i < it->n; i++) {
    Item * r = &it->v[i];
    if (r->lang_len != 0 && !gdefstor_model_group_localized(type, r->group)) {
      size_t k;
      for (k = 0; k < r->nvals; k++) {
        gdefstor_model_value_clear(it->alloc, &r->vals[k]);
      }
      gcu_allocator_free(it->alloc, r->vals);
    } else {
      it->v[kept++] = *r;
    }
  }
  it->n = kept;
  return GDEFSTOR_OK;
}

GDEFSTOR_Result gdefstor_entity_tree(GDEFSTOR_Store * store,
    const char * tenant, size_t tenant_len, const char * public_id,
    size_t public_id_len, const char * language, size_t language_len,
    uint64_t revision, GDEFSTOR_Tree ** out_tree) {
  Ent e;
  GDEFSTOR_Type * type = NULL;
  Items it;
  GDEFSTOR_Result rc;
  if (out_tree == NULL || !gdefstor_model_lang_ok(language, language_len)) {
    return GDEFSTOR_ERR_INVALID;
  }
  rc = open_read(store, tenant, tenant_len, public_id, public_id_len, &e,
      &type);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  if (e.revision == 0 || revision > e.revision) {
    rc = GDEFSTOR_ERR_INVALID;
  }
  if (rc == GDEFSTOR_OK) {
    /* 0 reads the current tables; a number reads history. */
    rc = load_items(store, NULL, tenant, tenant_len, e.row, revision, language,
        language_len, 0, &it);
  }
  if (rc == GDEFSTOR_OK) {
    /* No root row of it: no tree in that language then. */
    rc = compose(type, &e, language, language_len, &it);
    if (rc == GDEFSTOR_OK) {
      rc = build_tree(store->alloc, type, &it, out_tree);
    }
    items_release(&it);
  }
  gdefstor_type_free(type);
  ent_release(store->alloc, &e);
  return rc;
}

struct GDEFSTOR_Languages {
  Langs l;
};

GDEFSTOR_Result gdefstor_entity_languages(GDEFSTOR_Store * store,
    const char * tenant, size_t tenant_len, const char * public_id,
    size_t public_id_len, uint64_t revision, GDEFSTOR_Languages ** out) {
  Ent e;
  GDEFSTOR_Languages * l;
  GDEFSTOR_Result rc;
  if (out == NULL) {
    return GDEFSTOR_ERR_INVALID;
  }
  rc = open_read(store, tenant, tenant_len, public_id, public_id_len, &e,
      NULL);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  if (revision > e.revision) {
    ent_release(store->alloc, &e);
    return GDEFSTOR_ERR_INVALID;
  }
  l = (GDEFSTOR_Languages *)gdefstor_mem0(store->alloc, sizeof *l);
  if (l == NULL) {
    ent_release(store->alloc, &e);
    return GDEFSTOR_ERR_OOM;
  }
  l->l.alloc = store->alloc;
  if (e.revision != 0) {
    rc = load_langs(store, NULL, tenant, tenant_len, &e, revision, &l->l);
  }
  ent_release(store->alloc, &e);
  if (rc != GDEFSTOR_OK) {
    gcu_allocator_free(store->alloc, l);
    return rc;
  }
  *out = l;
  return GDEFSTOR_OK;
}

size_t gdefstor_languages_count(const GDEFSTOR_Languages * l) {
  return l == NULL ? 0 : l->l.n;
}

GDEFSTOR_Result gdefstor_languages_get(const GDEFSTOR_Languages * l,
    size_t index, const char ** out_language, size_t * out_len) {
  if (l == NULL || out_language == NULL || out_len == NULL ||
      index >= l->l.n) {
    return GDEFSTOR_ERR_INVALID;
  }
  *out_language = l->l.v[index].tag;
  *out_len = l->l.v[index].len;
  return GDEFSTOR_OK;
}

void gdefstor_languages_free(GDEFSTOR_Languages * l) {
  const GDEFSTOR_Allocator * alloc;
  if (l == NULL) {
    return;
  }
  alloc = l->l.alloc;
  langs_release(&l->l);
  gcu_allocator_free(alloc, l);
}

/* ---- history ------------------------------------------------------------- */

struct GDEFSTOR_History {
  const GDEFSTOR_Allocator * alloc;
  GDEFSTOR_ModelRevision * revs;
  size_t nrev;
  size_t caprev;
  GDEFSTOR_ModelState * states;
  size_t nstate;
  size_t capstate;
};

void gdefstor_history_free(GDEFSTOR_History * h) {
  size_t i;
  if (h == NULL) {
    return;
  }
  for (i = 0; i < h->nrev; i++) {
    gcu_allocator_free(h->alloc, (void *)h->revs[i].who);
    gcu_allocator_free(h->alloc, (void *)h->revs[i].why);
    gcu_allocator_free(h->alloc, (void *)h->revs[i].languages);
    gcu_allocator_free(h->alloc, (void *)h->revs[i].schema);
  }
  for (i = 0; i < h->nstate; i++) {
    gcu_allocator_free(h->alloc, (void *)h->states[i].actor);
  }
  gcu_allocator_free(h->alloc, h->revs);
  gcu_allocator_free(h->alloc, h->states);
  gcu_allocator_free(h->alloc, h);
}

/* A revision's languages as stored: tags in ascending byte order, each once,
 * joined by ','; at least one, since a revision writes a row. */
static int langs_text_ok(const char * p, size_t n) {
  size_t at = 0;
  const char * prev = NULL;
  size_t prev_len = 0;
  if (p == NULL || n == 0) {
    return 0;
  }
  while (at <= n) {
    size_t end = at;
    while (end < n && p[end] != ',') {
      end += 1;
    }
    if (!gdefstor_model_lang_ok(p + at, end - at) ||
        (prev != NULL && lang_cmp(prev, prev_len, p + at, end - at) >= 0)) {
      return 0;
    }
    prev = p + at;
    prev_len = end - at;
    at = end + 1;
  }
  return 1;
}

int gdefstor_model_langs_ok(const char * p, size_t n) {
  return langs_text_ok(p, n);
}

/* Whether a revision's language text names @p tag. */
static int langs_text_has(const char * p, size_t n, const char * tag,
    size_t len) {
  size_t at = 0;
  while (at <= n) {
    size_t end = at;
    while (end < n && p[end] != ',') {
      end += 1;
    }
    if (same_span(p + at, end - at, tag, len)) {
      return 1;
    }
    at = end + 1;
  }
  return 0;
}

static GDEFSTOR_Result catch_revision(void * ctx, uint64_t row,
    const GDEFSTOR_ModelRevision * r) {
  GDEFSTOR_History * h = (GDEFSTOR_History *)ctx;
  GDEFSTOR_ModelRevision * o;
  (void)row;
  if (h->nrev == h->caprev) {
    size_t grown = h->caprev == 0 ? 8 : h->caprev * 2;
    GDEFSTOR_ModelRevision * next = (GDEFSTOR_ModelRevision *)
        gcu_allocator_realloc(h->alloc, h->revs, grown * sizeof *next);
    if (next == NULL) {
      return GDEFSTOR_ERR_OOM;
    }
    h->revs = next;
    h->caprev = grown;
  }
  if (!langs_text_ok(r->languages, r->languages_len) ||
      !gdefstor_schema_ok(r->schema, r->schema_len)) {
    return GDEFSTOR_ERR_CORRUPT;
  }
  o = &h->revs[h->nrev];
  *o = *r;
  o->who = gdefstor_dup(h->alloc, r->who, r->who_len);
  o->why = gdefstor_dup(h->alloc, r->why, r->why_len);
  o->languages = gdefstor_dup(h->alloc, r->languages, r->languages_len);
  o->schema = gdefstor_dup(h->alloc, r->schema, r->schema_len);
  if (o->who == NULL || o->why == NULL || o->languages == NULL ||
      o->schema == NULL) {
    gcu_allocator_free(h->alloc, (void *)o->who);
    gcu_allocator_free(h->alloc, (void *)o->why);
    gcu_allocator_free(h->alloc, (void *)o->languages);
    gcu_allocator_free(h->alloc, (void *)o->schema);
    return GDEFSTOR_ERR_OOM;
  }
  h->nrev += 1;
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result catch_state(void * ctx, uint64_t row,
    const GDEFSTOR_ModelState * s) {
  GDEFSTOR_History * h = (GDEFSTOR_History *)ctx;
  GDEFSTOR_ModelState * o;
  (void)row;
  if (h->nstate == h->capstate) {
    size_t grown = h->capstate == 0 ? 8 : h->capstate * 2;
    GDEFSTOR_ModelState * next = (GDEFSTOR_ModelState *)gcu_allocator_realloc(
        h->alloc, h->states, grown * sizeof *next);
    if (next == NULL) {
      return GDEFSTOR_ERR_OOM;
    }
    h->states = next;
    h->capstate = grown;
  }
  o = &h->states[h->nstate];
  *o = *s;
  o->actor = gdefstor_dup(h->alloc, s->actor, s->actor_len);
  if (o->actor == NULL) {
    return GDEFSTOR_ERR_OOM;
  }
  h->nstate += 1;
  return GDEFSTOR_OK;
}

static int rev_cmp(const void * ctx, size_t a, size_t b) {
  const GDEFSTOR_ModelRevision * r = (const GDEFSTOR_ModelRevision *)ctx;
  return cmp_u64(r[a].revision, r[b].revision);
}

static int state_cmp(const void * ctx, size_t a, size_t b) {
  const GDEFSTOR_ModelState * s = (const GDEFSTOR_ModelState *)ctx;
  return cmp_u64(s[a].seq, s[b].seq);
}

/* Put @p n elements of @p size bytes at @p base into the order of @p idx. */
static GDEFSTOR_Result permute(const GDEFSTOR_Allocator * alloc, void * base,
    size_t n, size_t size, const size_t * idx) {
  unsigned char * tmp = (unsigned char *)gdefstor_mem(alloc, n * size + 1);
  size_t i;
  if (tmp == NULL) {
    return GDEFSTOR_ERR_OOM;
  }
  for (i = 0; i < n; i++) {
    memcpy(tmp + i * size, (unsigned char *)base + idx[i] * size, size);
  }
  if (n > 0) {
    memcpy(base, tmp, n * size);
  }
  gcu_allocator_free(alloc, tmp);
  return GDEFSTOR_OK;
}

GDEFSTOR_Result gdefstor_entity_history(GDEFSTOR_Store * store,
    const char * tenant, size_t tenant_len, const char * public_id,
    size_t public_id_len, const char * language, size_t language_len,
    GDEFSTOR_History ** out_history) {
  Ent e;
  GDEFSTOR_History * h;
  GDEFSTOR_ModelVisitor v;
  size_t * idx = NULL;
  size_t i;
  GDEFSTOR_Result rc;
  if (out_history == NULL ||
      (language_len == 0 ? language != NULL
                         : !gdefstor_model_lang_ok(language, language_len))) {
    return GDEFSTOR_ERR_INVALID;
  }
  rc = open_read(store, tenant, tenant_len, public_id, public_id_len, &e,
      NULL);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  h = (GDEFSTOR_History *)gdefstor_mem0(store->alloc, sizeof *h);
  if (h == NULL) {
    ent_release(store->alloc, &e);
    return GDEFSTOR_ERR_OOM;
  }
  h->alloc = store->alloc;
  memset(&v, 0, sizeof v);
  v.ctx = h;
  v.revision = catch_revision;
  v.state = catch_state;
  rc = store->model.history(store->model.ctx, NULL, tenant, tenant_len, e.row,
      &v);
  ent_release(store->alloc, &e);
  if (rc == GDEFSTOR_OK) {
    rc = gdefstor_model_sort(h->alloc, h->nrev, rev_cmp, h->revs, &idx);
  }
  if (rc == GDEFSTOR_OK) {
    rc = permute(h->alloc, h->revs, h->nrev, sizeof *h->revs, idx);
    gcu_allocator_free(h->alloc, idx);
    idx = NULL;
  }
  if (rc == GDEFSTOR_OK) {
    rc = gdefstor_model_sort(h->alloc, h->nstate, state_cmp, h->states, &idx);
  }
  if (rc == GDEFSTOR_OK) {
    rc = permute(h->alloc, h->states, h->nstate, sizeof *h->states, idx);
    gcu_allocator_free(h->alloc, idx);
  }
  /* Numbers are 1, 2, 3 ... with none missing: anything else is damage. */
  for (i = 0; rc == GDEFSTOR_OK && i < h->nrev; i++) {
    if (h->revs[i].revision != i + 1) {
      rc = GDEFSTOR_ERR_CORRUPT;
    }
  }
  for (i = 0; rc == GDEFSTOR_OK && i < h->nstate; i++) {
    if (h->states[i].seq != i + 1) {
      rc = GDEFSTOR_ERR_CORRUPT;
    }
  }
  if (rc == GDEFSTOR_OK && language_len != 0) {
    /* One language's history: the revisions that changed its tree. */
    size_t k = 0;
    for (i = 0; i < h->nrev; i++) {
      GDEFSTOR_ModelRevision * r = &h->revs[i];
      if (langs_text_has(r->languages, r->languages_len, language,
              language_len)) {
        h->revs[k++] = *r;
      } else {
        gcu_allocator_free(h->alloc, (void *)r->who);
        gcu_allocator_free(h->alloc, (void *)r->why);
        gcu_allocator_free(h->alloc, (void *)r->languages);
        gcu_allocator_free(h->alloc, (void *)r->schema);
      }
    }
    h->nrev = k;
  }
  if (rc != GDEFSTOR_OK) {
    gdefstor_history_free(h);
    return rc;
  }
  *out_history = h;
  return GDEFSTOR_OK;
}

size_t gdefstor_history_revision_count(const GDEFSTOR_History * h) {
  return h == NULL ? 0 : h->nrev;
}

GDEFSTOR_Result gdefstor_history_revision(const GDEFSTOR_History * h,
    size_t index, GDEFSTOR_RevisionInfo * out) {
  const GDEFSTOR_ModelRevision * r;
  if (h == NULL || out == NULL || out->size != sizeof *out ||
      index >= h->nrev) {
    return GDEFSTOR_ERR_INVALID;
  }
  r = &h->revs[index];
  out->revision = r->revision;
  out->commit_seq = r->commit_seq;
  out->who = r->who;
  out->who_len = r->who_len;
  out->when_ms = r->when_ms;
  out->why = r->why;
  out->why_len = r->why_len;
  out->languages = r->languages;
  out->languages_len = r->languages_len;
  out->schema = r->schema;
  out->schema_len = r->schema_len;
  return GDEFSTOR_OK;
}

size_t gdefstor_history_state_count(const GDEFSTOR_History * h) {
  return h == NULL ? 0 : h->nstate;
}

GDEFSTOR_Result gdefstor_history_state(const GDEFSTOR_History * h,
    size_t index, GDEFSTOR_StateInfo * out) {
  const GDEFSTOR_ModelState * s;
  if (h == NULL || out == NULL || out->size != sizeof *out ||
      index >= h->nstate) {
    return GDEFSTOR_ERR_INVALID;
  }
  s = &h->states[index];
  out->published = s->published;
  out->deleted = s->deleted;
  out->actor = s->actor;
  out->actor_len = s->actor_len;
  out->when_ms = s->when_ms;
  return GDEFSTOR_OK;
}

/* ---- differences --------------------------------------------------------- */

typedef struct DItem {
  int kind;
  unsigned what;
  uint64_t item;
  size_t field; /* GDEFSTOR_NONE: the root */
  char lang[GDEFSTOR_MODEL_MAX_LANGUAGE_BYTES];
  size_t lang_len;
} DItem;

struct GDEFSTOR_Diff {
  const GDEFSTOR_Allocator * alloc;
  GDEFSTOR_Type * type;
  DItem * v;
  size_t n;
};

void gdefstor_diff_free(GDEFSTOR_Diff * diff) {
  if (diff == NULL) {
    return;
  }
  gdefstor_type_free(diff->type);
  gcu_allocator_free(diff->alloc, diff->v);
  gcu_allocator_free(diff->alloc, diff);
}

/* Whether @p it holds an item of group @p g under @p parent in @p lang. */
static int list_in(const Items * it, uint32_t g, uint64_t parent,
    const char * lang, size_t lang_len) {
  size_t i;
  for (i = 0; i < it->n; i++) {
    const Item * r = &it->v[i];
    if (r->group == g && r->parent == parent &&
        same_span(r->lang, r->lang_len, lang, lang_len)) {
      return 1;
    }
  }
  return 0;
}

/* Whether column @p c of rows @p a (before) and @p b differs in a way their
 * lists' items do not already say. A list's marker does not when it is set on
 * @p b over items that say so themselves; a marker cleared, or set over an
 * empty list, does. */
static int column_differs(const GDEFSTOR_Type * t, const Items * in_b, const Item * a, const Item * b, uint32_t c,
    const char * source, size_t source_len) {
  const GDEFSTOR_MField * f;
  const char * lang = a->lang_len != 0 ? a->lang : source;
  size_t lang_len = a->lang_len != 0 ? a->lang_len : source_len;
  if (gdefstor_model_value_equal(base_col(a, c), base_col(b, c))) {
    return 0;
  }
  if (a->group >= t->next_group || c >= t->group_ncols[a->group]) {
    return 1;
  }
  f = col_field(t, a->group, c);
  if (!gdefstor_model_marker(f, a->group)) {
    return 1;
  }
  return base_col(b, c)->type == 0 ||
         !list_in(in_b, f->group, b->item, lang, lang_len);
}

static unsigned item_delta(const GDEFSTOR_Type * t, const Items * in_b, const Item * a, const Item * b, const char * source,
    size_t source_len) {
  unsigned what = 0;
  size_t c;
  size_t n = a->nvals > b->nvals ? a->nvals : b->nvals;
  if (a->parent != b->parent) {
    what |= GDEFSTOR_DIFF_PARENT;
  }
  if (a->order != b->order) {
    what |= GDEFSTOR_DIFF_ORDER;
  }
  if (a->srev != b->srev) {
    what |= GDEFSTOR_DIFF_SOURCE_REVISION;
  }
  for (c = 0; c < n; c++) {
    if (column_differs(t, in_b, a, b, (uint32_t)c, source, source_len)) {
      what |= GDEFSTOR_DIFF_VALUES;
    }
  }
  return what;
}

static void drop_shared_rows(Items * it) {
  size_t i;
  size_t kept = 0;
  for (i = 0; i < it->n; i++) {
    Item * r = &it->v[i];
    if (r->lang_len == 0) {
      size_t k;
      for (k = 0; k < r->nvals; k++) {
        gdefstor_model_value_clear(it->alloc, &r->vals[k]);
      }
      gcu_allocator_free(it->alloc, r->vals);
    } else {
      it->v[kept++] = *r;
    }
  }
  it->n = kept;
}

GDEFSTOR_Result gdefstor_entity_diff(GDEFSTOR_Store * store,
    const char * tenant, size_t tenant_len, const char * public_id,
    size_t public_id_len, const char * language, size_t language_len,
    uint64_t from, uint64_t to, GDEFSTOR_Diff ** out_diff) {
  Ent e;
  GDEFSTOR_Type * type = NULL;
  Items a;
  Items b;
  size_t * ia = NULL;
  size_t * ib = NULL;
  GDEFSTOR_Diff * d = NULL;
  size_t i;
  size_t j;
  GDEFSTOR_Result rc;
  if (out_diff == NULL ||
      (language_len == 0 ? language != NULL
                         : !gdefstor_model_lang_ok(language, language_len))) {
    return GDEFSTOR_ERR_INVALID;
  }
  rc = open_read(store, tenant, tenant_len, public_id, public_id_len, &e,
      &type);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  memset(&a, 0, sizeof a);
  memset(&b, 0, sizeof b);
  a.alloc = store->alloc;
  b.alloc = store->alloc;
  if (from > e.revision || to > e.revision) {
    rc = GDEFSTOR_ERR_INVALID;
  }
  /* Revision 0 is the empty tree; for the backend 0 would mean "current". */
  if (rc == GDEFSTOR_OK && from > 0) {
    rc = load_items(store, NULL, tenant, tenant_len, e.row, from, language,
        language_len, 0, &a);
  }
  if (rc == GDEFSTOR_OK && to > 0) {
    rc = load_items(store, NULL, tenant, tenant_len, e.row, to, language,
        language_len, 0, &b);
  }
  /* A translation's own rows: the '' rows are the source language's. */
  if (rc == GDEFSTOR_OK && language_len != 0 &&
      !same_span(language, language_len, e.source, e.source_len)) {
    drop_shared_rows(&a);
    drop_shared_rows(&b);
  }
  if (rc == GDEFSTOR_OK) {
    rc = gdefstor_model_sort(store->alloc, a.n, by_item_lang, a.v, &ia);
  }
  if (rc == GDEFSTOR_OK) {
    rc = gdefstor_model_sort(store->alloc, b.n, by_item_lang, b.v, &ib);
  }
  if (rc == GDEFSTOR_OK) {
    d = (GDEFSTOR_Diff *)gdefstor_mem0(store->alloc, sizeof *d);
    if (d != NULL) {
      d->alloc = store->alloc;
      d->v = (DItem *)gdefstor_mem0(store->alloc,
          (a.n + b.n + 1) * sizeof *d->v);
    }
    if (d == NULL || d->v == NULL) {
      rc = GDEFSTOR_ERR_OOM;
    }
  }
  /* A merge of the two lists, sorted by item and language. */
  i = 0;
  j = 0;
  while (rc == GDEFSTOR_OK && (i < a.n || j < b.n)) {
    const Item * x = i < a.n ? &a.v[ia[i]] : NULL;
    const Item * y = j < b.n ? &b.v[ib[j]] : NULL;
    DItem * o = &d->v[d->n];
    const Item * which;
    int c = x == NULL ? 1 : (y == NULL ? -1 : cmp_u64(x->item, y->item));
    if (c == 0) {
      c = lang_cmp(x->lang, x->lang_len, y->lang, y->lang_len);
    }
    if (c < 0) {
      o->kind = GDEFSTOR_DIFF_REMOVED;
      which = x;
      i += 1;
    } else if (c > 0) {
      o->kind = GDEFSTOR_DIFF_ADDED;
      which = y;
      j += 1;
    } else {
      unsigned what = item_delta(type, &b, x, y, e.source, e.source_len);
      i += 1;
      j += 1;
      if (what == 0) {
        continue;
      }
      o->kind = GDEFSTOR_DIFF_CHANGED;
      o->what = what;
      which = y;
    }
    if (which->group >= type->next_group) {
      rc = GDEFSTOR_ERR_CORRUPT;
      break;
    }
    o->item = which->item;
    o->field = type->group_owner[which->group];
    o->lang_len = which->lang_len != 0 ? which->lang_len : e.source_len;
    memcpy(o->lang, which->lang_len != 0 ? which->lang : e.source,
        o->lang_len);
    d->n += 1;
  }
  gcu_allocator_free(store->alloc, ia);
  gcu_allocator_free(store->alloc, ib);
  items_release(&a);
  items_release(&b);
  ent_release(store->alloc, &e);
  if (rc != GDEFSTOR_OK) {
    gdefstor_type_free(type);
    if (d != NULL) {
      d->type = NULL;
      gdefstor_diff_free(d);
    }
    return rc;
  }
  d->type = type;
  *out_diff = d;
  return GDEFSTOR_OK;
}

size_t gdefstor_diff_count(const GDEFSTOR_Diff * diff) {
  return diff == NULL ? 0 : diff->n;
}

GDEFSTOR_Result gdefstor_diff_item(const GDEFSTOR_Diff * diff, size_t index,
    GDEFSTOR_DiffItem * out) {
  const DItem * x;
  if (diff == NULL || out == NULL || out->size != sizeof *out ||
      index >= diff->n) {
    return GDEFSTOR_ERR_INVALID;
  }
  x = &diff->v[index];
  out->kind = x->kind;
  out->what = x->what;
  out->item = x->item;
  if (x->field == GDEFSTOR_NONE) {
    out->field = "";
    out->field_len = 0;
  } else {
    out->field = diff->type->f[x->field].path;
    out->field_len = diff->type->f[x->field].path_len;
  }
  out->language = x->lang;
  out->language_len = x->lang_len;
  return GDEFSTOR_OK;
}

/* ---- drafts -------------------------------------------------------------- */

typedef struct DraftCatch {
  const GDEFSTOR_Allocator * alloc;
  int seen;
  char * type;
  size_t type_len;
  uint64_t base;
  uint8_t * json;     /* the draft document */
  size_t json_len;
  GDEFSTOR_DraftPart * parts; /* its languages, in order */
  size_t nparts;
  char * schema;      /* its schema stamp, as put */
  size_t schema_len;
} DraftCatch;

static void draft_catch_release(DraftCatch * c) {
  gcu_allocator_free(c->alloc, c->type);
  gcu_allocator_free(c->alloc, c->json);
  gcu_allocator_free(c->alloc, c->parts);
  gcu_allocator_free(c->alloc, c->schema);
  c->type = NULL;
  c->json = NULL;
  c->parts = NULL;
  c->nparts = 0;
  c->schema = NULL;
  c->schema_len = 0;
}

static GDEFSTOR_Result catch_draft(void * ctx, const GDEFSTOR_ModelDraft * d) {
  DraftCatch * c = (DraftCatch *)ctx;
  if (c->seen) {
    return GDEFSTOR_ERR_INTERNAL;
  }
  if (!gdefstor_schema_ok(d->schema, d->schema_len)) {
    return GDEFSTOR_ERR_CORRUPT;
  }
  c->type = gdefstor_dup(c->alloc, d->type, d->type_len);
  c->json = (uint8_t *)gdefstor_mem(c->alloc, d->json_len + 1);
  c->schema = gdefstor_dup(c->alloc, d->schema, d->schema_len);
  if (c->type == NULL || c->json == NULL || c->schema == NULL) {
    draft_catch_release(c);
    return GDEFSTOR_ERR_OOM;
  }
  c->schema_len = d->schema_len;
  if (d->json_len > 0) {
    memcpy(c->json, d->json, d->json_len);
  }
  c->type_len = d->type_len;
  c->json_len = d->json_len;
  c->base = d->base_revision;
  c->seen = 1;
  {
    GDEFSTOR_Result rc = gdefstor_model_draft_unpack(c->alloc, c->json,
        c->json_len, &c->parts, &c->nparts);
    if (rc != GDEFSTOR_OK) {
      draft_catch_release(c);
      c->seen = 0;
      return rc;
    }
  }
  return GDEFSTOR_OK;
}

/* ERR_INVALID when there is none. */
static GDEFSTOR_Result load_draft(GDEFSTOR_Store * store, void * txn,
    const char * tenant, size_t tenant_len, const char * pid, size_t pid_len,
    DraftCatch * out) {
  GDEFSTOR_ModelVisitor v;
  GDEFSTOR_Result rc;
  memset(out, 0, sizeof *out);
  out->alloc = store->alloc;
  if (!gdefstor_model_id_ok(pid, pid_len, store->limits.max_public_id_bytes,
          0)) {
    return GDEFSTOR_ERR_INVALID;
  }
  memset(&v, 0, sizeof v);
  v.ctx = out;
  v.draft = catch_draft;
  rc = store->model.draft_get(store->model.ctx, txn, tenant, tenant_len, pid,
      pid_len, &v);
  if (rc != GDEFSTOR_OK) {
    draft_catch_release(out);
    return rc;
  }
  return out->seen ? GDEFSTOR_OK : GDEFSTOR_ERR_INTERNAL;
}

static GDEFSTOR_Result draft_exists(GDEFSTOR_Store * store, void * txn,
    const char * tenant, size_t tenant_len, const char * pid, size_t pid_len,
    int * out) {
  DraftCatch c;
  GDEFSTOR_Result rc = load_draft(store, txn, tenant, tenant_len, pid, pid_len,
      &c);
  *out = 0;
  if (rc == GDEFSTOR_ERR_INVALID) {
    return GDEFSTOR_OK;
  }
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  draft_catch_release(&c);
  *out = 1;
  return GDEFSTOR_OK;
}

static int by_draft_lang(const void * ctx, size_t a, size_t b) {
  const GDEFSTOR_DraftTree * t = (const GDEFSTOR_DraftTree *)ctx;
  return lang_cmp(t[a].language, t[a].language_len, t[b].language,
      t[b].language_len);
}

/* The draft document of @p count trees: each checked, in language order. */
static GDEFSTOR_Result draft_document(const GDEFSTOR_Allocator * alloc,
    const GDEFSTOR_DraftTree * trees, size_t count, uint8_t ** out,
    size_t * out_len) {
  const GDEFSTOR_DraftTree ** sorted = NULL;
  size_t * idx = NULL;
  size_t i;
  GDEFSTOR_Result rc = GDEFSTOR_OK;
  size_t marked = 0;
  if (trees == NULL && count != 0) {
    return GDEFSTOR_ERR_INVALID;
  }
  if (count > GDEFSTOR_MODEL_MAX_LANGUAGES) {
    return GDEFSTOR_ERR_LIMIT;
  }
  for (i = 0; rc == GDEFSTOR_OK && i < count; i++) {
    if (trees[i].size != sizeof trees[i] || trees[i].json == NULL ||
        !gdefstor_model_lang_ok(trees[i].language, trees[i].language_len)) {
      rc = GDEFSTOR_ERR_INVALID;
    } else {
      rc = gdefstor_model_json_ok(alloc, trees[i].json, trees[i].json_len);
      marked += trees[i].is_source != 0;
    }
  }
  if (rc == GDEFSTOR_OK && marked > 1) {
    rc = GDEFSTOR_ERR_INVALID;
  }
  if (rc == GDEFSTOR_OK) {
    rc = gdefstor_model_sort(alloc, count, by_draft_lang, trees, &idx);
  }
  if (rc == GDEFSTOR_OK) {
    sorted = (const GDEFSTOR_DraftTree **)gdefstor_mem(alloc,
        (count + 1) * sizeof *sorted);
    if (sorted == NULL) {
      rc = GDEFSTOR_ERR_OOM;
    }
  }
  for (i = 0; rc == GDEFSTOR_OK && i < count; i++) {
    sorted[i] = &trees[idx[i]];
    if (i > 0 && by_draft_lang(trees, idx[i - 1], idx[i]) == 0) {
      /* A language named twice. */
      rc = GDEFSTOR_ERR_INVALID;
    }
  }
  if (rc == GDEFSTOR_OK) {
    rc = gdefstor_model_draft_pack(alloc, sorted, count, out, out_len);
  }
  gcu_allocator_free(alloc, (void *)sorted);
  gcu_allocator_free(alloc, idx);
  return rc;
}

static GDEFSTOR_Result draft_store(GDEFSTOR_Write * write,
    GDEFSTOR_Store * store, void * txn, const char * type, size_t type_len,
    const char * public_id, size_t public_id_len, uint64_t base_revision,
    const char * schema, size_t schema_len, const uint8_t * json,
    size_t json_len);

GDEFSTOR_Result gdefstor_draft_put(GDEFSTOR_Write * write, const char * type,
    size_t type_len, const char * public_id, size_t public_id_len,
    uint64_t base_revision, const char * schema, size_t schema_len,
    const GDEFSTOR_DraftTree * trees, size_t count) {
  GDEFSTOR_Store * store;
  void * txn = NULL;
  uint8_t * json = NULL;
  size_t json_len = 0;
  GDEFSTOR_Result rc = write_store(write, &store);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  if (!gdefstor_model_id_ok(public_id, public_id_len,
          write->limits.max_public_id_bytes, 0) ||
      !gdefstor_schema_ok(schema, schema_len)) {
    return GDEFSTOR_ERR_INVALID;
  }
  rc = draft_document(store->alloc, trees, count, &json, &json_len);
  if (rc == GDEFSTOR_OK) {
    rc = gdefstor_model_txn(write, &txn);
  }
  if (rc == GDEFSTOR_OK) {
    rc = draft_store(write, store, txn, type, type_len, public_id,
        public_id_len, base_revision, schema, schema_len, json, json_len);
  }
  gcu_allocator_free(store->alloc, json);
  return rc;
}

/* A draft of the entity @p e follows a save's rule for the source mark
 * (trees_source()). */
static GDEFSTOR_Result draft_source(const GDEFSTOR_Allocator * alloc,
    const uint8_t * json, size_t json_len, const Ent * e) {
  GDEFSTOR_DraftPart * parts = NULL;
  size_t n = 0;
  size_t i;
  size_t nmarked = 0;
  GDEFSTOR_Result rc =
      gdefstor_model_draft_unpack(alloc, json, json_len, &parts, &n);
  for (i = 0; rc == GDEFSTOR_OK && i < n; i++) {
    if (!parts[i].is_source) {
      continue;
    }
    nmarked += 1;
    if (e->revision != 0 &&
        !same_span(parts[i].lang, parts[i].lang_len, e->source,
            e->source_len)) {
      rc = GDEFSTOR_ERR_INVALID;
    }
  }
  if (rc == GDEFSTOR_OK && e->revision == 0 && n > 1 && nmarked == 0) {
    rc = GDEFSTOR_ERR_INVALID;
  }
  gcu_allocator_free(alloc, parts);
  return rc;
}

/* Store a draft document after the entity or the reservation is checked. */
static GDEFSTOR_Result draft_store(GDEFSTOR_Write * write,
    GDEFSTOR_Store * store, void * txn, const char * type, size_t type_len,
    const char * public_id, size_t public_id_len, uint64_t base_revision,
    const char * schema, size_t schema_len, const uint8_t * json,
    size_t json_len) {
  GDEFSTOR_ModelDraft d;
  GDEFSTOR_Type * t = NULL;
  Ent e;
  int exists;
  GDEFSTOR_Result rc;
  rc = find_entity(store, txn, write->tenant, write->tenant_len, public_id,
      public_id_len, &e);
  if (rc != GDEFSTOR_OK && rc != GDEFSTOR_ERR_INVALID) {
    return rc;
  }
  exists = rc == GDEFSTOR_OK;
  memset(&d, 0, sizeof d);
  if (exists) {
    if ((type != NULL && !same_span(type, type_len, e.type, e.type_len)) ||
        base_revision > e.revision) {
      ent_release(store->alloc, &e);
      return GDEFSTOR_ERR_INVALID;
    }
  } else {
    /* A draft of an entity never saved reserves its public id. */
    if (type == NULL || base_revision != 0) {
      return GDEFSTOR_ERR_INVALID;
    }
    rc = gdefstor_model_type_load(store, txn, write->tenant,
        write->tenant_len, type, type_len, &t);
    if (rc != GDEFSTOR_OK) {
      return rc;
    }
    gdefstor_type_free(t);
  }
  /* A reservation holds no tree when the write commits, so there is nothing
   * of one to hold to a source language. */
  rc = exists ? draft_source(store->alloc, json, json_len, &e) : GDEFSTOR_OK;
  if (rc != GDEFSTOR_OK) {
    ent_release(store->alloc, &e);
    return rc;
  }
  d.public_id = public_id;
  d.public_id_len = public_id_len;
  d.type = exists ? e.type : type;
  d.type_len = exists ? e.type_len : type_len;
  d.base_revision = base_revision;
  d.json = json;
  d.json_len = json_len;
  d.schema = schema;
  d.schema_len = schema_len;
  rc = touch(write, public_id, public_id_len);
  if (rc == GDEFSTOR_OK && !exists) {
    /* A reserved id given another type: whoever holds it may no longer
     * fit. */
    DraftCatch old;
    rc = load_draft(store, txn, write->tenant, write->tenant_len, public_id,
        public_id_len, &old);
    if (rc == GDEFSTOR_OK) {
      if (!same_span(old.type, old.type_len, type, type_len)) {
        rc = span_set_add(store->alloc, &write->gone, public_id,
            public_id_len);
      }
      draft_catch_release(&old);
    } else if (rc == GDEFSTOR_ERR_INVALID) {
      rc = GDEFSTOR_OK;
    }
  }
  if (rc != GDEFSTOR_OK) {
    if (exists) {
      ent_release(store->alloc, &e);
    }
    return rc;
  }
  rc = store->model.draft_put(store->model.ctx, txn, &d);
  if (exists) {
    ent_release(store->alloc, &e);
  }
  return rc == GDEFSTOR_OK ? rc : gdefstor_model_break(write, rc);
}

struct GDEFSTOR_Draft {
  DraftCatch c;
};

GDEFSTOR_Result gdefstor_draft_get(GDEFSTOR_Store * store, const char * tenant,
    size_t tenant_len, const char * public_id, size_t public_id_len,
    GDEFSTOR_Draft ** out_draft) {
  GDEFSTOR_Draft * d;
  GDEFSTOR_Result rc = read_args(store, tenant, tenant_len);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  if (out_draft == NULL) {
    return GDEFSTOR_ERR_INVALID;
  }
  d = (GDEFSTOR_Draft *)gdefstor_mem0(store->alloc, sizeof *d);
  if (d == NULL) {
    return GDEFSTOR_ERR_OOM;
  }
  rc = load_draft(store, NULL, tenant, tenant_len, public_id, public_id_len,
      &d->c);
  if (rc != GDEFSTOR_OK) {
    gcu_allocator_free(store->alloc, d);
    return rc;
  }
  *out_draft = d;
  return GDEFSTOR_OK;
}

GDEFSTOR_Result gdefstor_draft_info(const GDEFSTOR_Draft * draft,
    GDEFSTOR_DraftInfo * out) {
  if (draft == NULL || out == NULL || out->size != sizeof *out) {
    return GDEFSTOR_ERR_INVALID;
  }
  out->type = draft->c.type;
  out->type_len = draft->c.type_len;
  out->base_revision = draft->c.base;
  out->language_count = draft->c.nparts;
  out->schema = draft->c.schema;
  out->schema_len = draft->c.schema_len;
  out->source_language = "";
  out->source_language_len = 0;
  {
    size_t i;
    for (i = 0; i < draft->c.nparts; i++) {
      if (draft->c.parts[i].is_source) {
        out->source_language = draft->c.parts[i].lang;
        out->source_language_len = draft->c.parts[i].lang_len;
      }
    }
  }
  return GDEFSTOR_OK;
}

GDEFSTOR_Result gdefstor_draft_tree(const GDEFSTOR_Draft * draft,
    size_t index, GDEFSTOR_DraftTree * out) {
  const GDEFSTOR_DraftPart * p;
  if (draft == NULL || out == NULL || out->size != sizeof *out ||
      index >= draft->c.nparts) {
    return GDEFSTOR_ERR_INVALID;
  }
  p = &draft->c.parts[index];
  out->language = p->lang;
  out->language_len = p->lang_len;
  out->json = draft->c.json + p->off;
  out->json_len = p->len;
  out->is_source = p->is_source;
  return GDEFSTOR_OK;
}

void gdefstor_draft_free(GDEFSTOR_Draft * draft) {
  const GDEFSTOR_Allocator * alloc;
  if (draft == NULL) {
    return;
  }
  alloc = draft->c.alloc;
  draft_catch_release(&draft->c);
  gcu_allocator_free(alloc, draft);
}

/* ---- the drafts of a tenant ---------------------------------------------- */

typedef struct DraftListEntry {
  char * pid;
  size_t pid_len;
  char * type;
  size_t type_len;
} DraftListEntry;

struct GDEFSTOR_DraftList {
  const GDEFSTOR_Allocator * alloc;
  DraftListEntry * v;
  size_t n;
  size_t cap;
  size_t * order; /* v by public id */
};

static GDEFSTOR_Result list_skip_entity(void * ctx,
    const GDEFSTOR_ModelEntity * e) {
  (void)ctx;
  (void)e;
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result list_skip_state(void * ctx, uint64_t row,
    const GDEFSTOR_ModelState * s) {
  (void)ctx;
  (void)row;
  (void)s;
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result list_skip_revision(void * ctx, uint64_t row,
    const GDEFSTOR_ModelRevision * r) {
  (void)ctx;
  (void)row;
  (void)r;
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result list_skip_item(void * ctx, uint64_t row,
    const GDEFSTOR_ModelItem * i) {
  (void)ctx;
  (void)row;
  (void)i;
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result list_skip_type(void * ctx, const char * name,
    size_t name_len, const uint8_t * text, size_t text_len) {
  (void)ctx;
  (void)name;
  (void)name_len;
  (void)text;
  (void)text_len;
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result list_draft(void * ctx, const GDEFSTOR_ModelDraft * d) {
  GDEFSTOR_DraftList * l = (GDEFSTOR_DraftList *)ctx;
  DraftListEntry * e;
  if (d == NULL || d->public_id == NULL || d->public_id_len == 0 ||
      d->type == NULL) {
    return GDEFSTOR_ERR_CORRUPT;
  }
  if (l->n == l->cap) {
    size_t ncap = l->cap == 0 ? 8 : l->cap * 2;
    DraftListEntry * grown;
    if (ncap > SIZE_MAX / sizeof *grown) {
      return GDEFSTOR_ERR_OOM;
    }
    grown = (DraftListEntry *)gcu_allocator_realloc(l->alloc, l->v,
        ncap * sizeof *grown);
    if (grown == NULL) {
      return GDEFSTOR_ERR_OOM;
    }
    l->v = grown;
    l->cap = ncap;
  }
  e = &l->v[l->n];
  memset(e, 0, sizeof *e);
  e->pid = gdefstor_dup(l->alloc, d->public_id, d->public_id_len);
  e->type = gdefstor_dup(l->alloc, d->type, d->type_len);
  if (e->pid == NULL || e->type == NULL) {
    gcu_allocator_free(l->alloc, e->pid);
    gcu_allocator_free(l->alloc, e->type);
    return GDEFSTOR_ERR_OOM;
  }
  e->pid_len = d->public_id_len;
  e->type_len = d->type_len;
  l->n += 1;
  return GDEFSTOR_OK;
}

static int draft_list_cmp(const void * ctx, size_t a, size_t b) {
  const DraftListEntry * v = (const DraftListEntry *)ctx;
  size_t n = v[a].pid_len < v[b].pid_len ? v[a].pid_len : v[b].pid_len;
  int c = memcmp(v[a].pid, v[b].pid, n);
  if (c != 0) {
    return c;
  }
  return v[a].pid_len < v[b].pid_len ? -1 : (v[a].pid_len > v[b].pid_len);
}

GDEFSTOR_Result gdefstor_draft_list(GDEFSTOR_Store * store,
    const char * tenant, size_t tenant_len, GDEFSTOR_DraftList ** out_list) {
  GDEFSTOR_DraftList * l;
  GDEFSTOR_ModelVisitor v;
  GDEFSTOR_Result rc = read_args(store, tenant, tenant_len);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  if (out_list == NULL) {
    return GDEFSTOR_ERR_INVALID;
  }
  l = (GDEFSTOR_DraftList *)gdefstor_mem0(store->alloc, sizeof *l);
  if (l == NULL) {
    return GDEFSTOR_ERR_OOM;
  }
  l->alloc = store->alloc;
  /* The truth's dump, of which only the drafts are kept: there is no other
   * way to a draft that reserves an id with no entity. */
  memset(&v, 0, sizeof v);
  v.ctx = l;
  v.type = list_skip_type;
  v.entity = list_skip_entity;
  v.state = list_skip_state;
  v.revision = list_skip_revision;
  v.item = list_skip_item;
  v.draft = list_draft;
  rc = store->model.dump(store->model.ctx, tenant, tenant_len,
      GDEFSTOR_MODEL_TRUTH, &v);
  if (rc == GDEFSTOR_OK) {
    rc = gdefstor_model_sort(l->alloc, l->n, draft_list_cmp, l->v, &l->order);
  }
  if (rc != GDEFSTOR_OK) {
    gdefstor_draft_list_free(l);
    return rc;
  }
  *out_list = l;
  return GDEFSTOR_OK;
}

size_t gdefstor_draft_list_count(const GDEFSTOR_DraftList * list) {
  return list == NULL ? 0 : list->n;
}

GDEFSTOR_Result gdefstor_draft_list_item(const GDEFSTOR_DraftList * list,
    size_t index, const char ** out_public_id, size_t * out_public_id_len,
    const char ** out_type, size_t * out_type_len) {
  const DraftListEntry * e;
  if (list == NULL || index >= list->n || out_public_id == NULL ||
      out_public_id_len == NULL || out_type == NULL || out_type_len == NULL) {
    return GDEFSTOR_ERR_INVALID;
  }
  e = &list->v[list->order == NULL ? index : list->order[index]];
  *out_public_id = e->pid;
  *out_public_id_len = e->pid_len;
  *out_type = e->type;
  *out_type_len = e->type_len;
  return GDEFSTOR_OK;
}

void gdefstor_draft_list_free(GDEFSTOR_DraftList * list) {
  size_t i;
  if (list == NULL) {
    return;
  }
  for (i = 0; i < list->n; i++) {
    gcu_allocator_free(list->alloc, list->v[i].pid);
    gcu_allocator_free(list->alloc, list->v[i].type);
  }
  gcu_allocator_free(list->alloc, list->v);
  gcu_allocator_free(list->alloc, list->order);
  gcu_allocator_free(list->alloc, list);
}

GDEFSTOR_Result gdefstor_draft_delete(GDEFSTOR_Write * write,
    const char * public_id, size_t public_id_len) {
  GDEFSTOR_Store * store;
  void * txn = NULL;
  int exists = 0;
  GDEFSTOR_Result rc = write_store(write, &store);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  rc = gdefstor_model_txn(write, &txn);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  rc = draft_exists(store, txn, write->tenant, write->tenant_len, public_id,
      public_id_len, &exists);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  if (!exists) {
    return GDEFSTOR_ERR_INVALID;
  }
  rc = touch(write, public_id, public_id_len);
  if (rc == GDEFSTOR_OK) {
    Ent e;
    rc = find_entity(store, txn, write->tenant, write->tenant_len, public_id,
        public_id_len, &e);
    if (rc == GDEFSTOR_OK) {
      ent_release(store->alloc, &e);
    } else if (rc == GDEFSTOR_ERR_INVALID) {
      /* The draft was all there was of the id. */
      rc = span_set_add(store->alloc, &write->gone, public_id, public_id_len);
    }
  }
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  rc = store->model.draft_delete(store->model.ctx, txn, public_id,
      public_id_len);
  return rc == GDEFSTOR_OK ? rc : gdefstor_model_break(write, rc);
}

GDEFSTOR_Result gdefstor_draft_apply(GDEFSTOR_Write * write,
    const char * public_id, size_t public_id_len,
    const GDEFSTOR_RevisionMeta * meta, uint64_t * out_revision) {
  GDEFSTOR_Store * store;
  DraftCatch c;
  GDEFSTOR_Type * type = NULL;
  GDEFSTOR_Tree ** trees = NULL;
  GDEFSTOR_LanguageTree * lt = NULL;
  const GDEFSTOR_LanguageTree * source = NULL;
  Save s;
  size_t i;
  Ent e;
  void * txn = NULL;
  int exists;
  GDEFSTOR_RevisionMeta stamped;
  GDEFSTOR_Result rc = write_store(write, &store);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  rc = check_meta_as(store, meta, 0);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  rc = gdefstor_model_txn(write, &txn);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  rc = load_draft(store, txn, write->tenant, write->tenant_len, public_id,
      public_id_len, &c);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  /* The revision is data of the shape the draft was written in. The draft's
   * stamp was checked as the backend gave it up (catch_draft). */
  stamped = *meta;
  stamped.schema = c.schema;
  stamped.schema_len = c.schema_len;
  rc = find_entity(store, txn, write->tenant, write->tenant_len, public_id,
      public_id_len, &e);
  exists = rc == GDEFSTOR_OK;
  if (rc == GDEFSTOR_ERR_INVALID) {
    /* A reservation: there is no published content for it to be an edit of,
     * and one made from a revision says there was an entity. */
    memset(&e, 0, sizeof e);
    rc = c.base != 0 ? GDEFSTOR_ERR_CORRUPT : GDEFSTOR_ERR_INVALID;
  }
  /* The draft was made from its base; the head may not have moved since. */
  if (rc == GDEFSTOR_OK && e.revision != c.base) {
    rc = GDEFSTOR_ERR_CONFLICT;
  }
  if (rc == GDEFSTOR_OK) {
    rc = gdefstor_model_type_load(store, txn, write->tenant,
        write->tenant_len, c.type, c.type_len, &type);
  }
  if (rc == GDEFSTOR_OK) {
    trees = (GDEFSTOR_Tree **)gdefstor_mem0(store->alloc,
        (c.nparts + 1) * sizeof *trees);
    lt = (GDEFSTOR_LanguageTree *)gdefstor_mem0(store->alloc,
        (c.nparts + 1) * sizeof *lt);
    if (trees == NULL || lt == NULL) {
      rc = GDEFSTOR_ERR_OOM;
    }
  }
  for (i = 0; rc == GDEFSTOR_OK && i < c.nparts; i++) {
    const GDEFSTOR_DraftPart * p = &c.parts[i];
    rc = gdefstor_model_from_json(type, c.json + p->off, p->len, store->alloc,
        &trees[i]);
    if (rc == GDEFSTOR_ERR_FORMAT || rc == GDEFSTOR_ERR_CORRUPT) {
      rc = GDEFSTOR_ERR_INVALID;
    }
    lt[i].size = sizeof lt[i];
    lt[i].language = p->lang;
    lt[i].language_len = p->lang_len;
    lt[i].tree = trees[i];
    lt[i].is_source = p->is_source;
  }
  memset(&s, 0, sizeof s);
  if (rc == GDEFSTOR_OK) {
    rc = check_trees(lt, c.nparts);
  }
  if (rc == GDEFSTOR_OK) {
    rc = trees_source(&e, lt, c.nparts, &source);
  }
  if (rc == GDEFSTOR_OK) {
    rc = save_begin(&s, write, type, txn, &e);
  }
  if (rc == GDEFSTOR_OK) {
    rc = plan_trees(&s, lt, c.nparts, source);
  }
  /* The draft goes, even where the save writes nothing. */
  if (rc == GDEFSTOR_OK) {
    rc = touch(write, public_id, public_id_len);
  }
  if (rc == GDEFSTOR_OK) {
    rc = save_apply(&s, write, txn, &stamped, out_revision);
  }
  if (rc == GDEFSTOR_OK) {
    rc = store->model.draft_delete(store->model.ctx, txn, public_id,
        public_id_len);
    if (rc != GDEFSTOR_OK) {
      rc = gdefstor_model_break(write, rc);
    }
  }
  save_release(&s);
  for (i = 0; trees != NULL && i < c.nparts; i++) {
    gdefstor_tree_free(trees[i]);
  }
  gcu_allocator_free(store->alloc, trees);
  gcu_allocator_free(store->alloc, lt);
  gdefstor_type_free(type);
  draft_catch_release(&c);
  if (exists) {
    ent_release(store->alloc, &e);
  }
  return rc;
}

/* ---- what a commit holds: target types and required values ---------------- */

/* A record id and the type it resolves to, or NULL for an id of nothing. */
typedef struct Resolved {
  char * pid;
  size_t pid_len;
  char * type;
  size_t type_len;
} Resolved;

typedef struct Check {
  GDEFSTOR_Write * write;
  GDEFSTOR_Store * store;
  const GDEFSTOR_Allocator * alloc;
  void * txn;
  char * reason;
  size_t cap;
  int violated; /* the rule does not hold, as opposed to a read's error */
  GDEFSTOR_Type ** types;
  size_t ntypes;
  size_t captypes;
  Resolved * ids; /* by id */
  size_t nids;
  size_t capids;
} Check;

static void check_release(Check * c) {
  size_t i;
  for (i = 0; i < c->ntypes; i++) {
    gdefstor_type_free(c->types[i]);
  }
  gcu_allocator_free(c->alloc, c->types);
  for (i = 0; i < c->nids; i++) {
    gcu_allocator_free(c->alloc, c->ids[i].pid);
    gcu_allocator_free(c->alloc, c->ids[i].type);
  }
  gcu_allocator_free(c->alloc, c->ids);
}

/* A declaration as the write leaves it. A record, a draft or a type list
 * named it, so an undeclared one is damage. */
static GDEFSTOR_Result check_type(Check * c, const char * name,
    size_t name_len, const GDEFSTOR_Type ** out) {
  GDEFSTOR_Type * t = NULL;
  GDEFSTOR_Result rc;
  size_t i;
  for (i = 0; i < c->ntypes; i++) {
    if (same_span(c->types[i]->name, c->types[i]->name_len, name, name_len)) {
      *out = c->types[i];
      return GDEFSTOR_OK;
    }
  }
  if (c->ntypes == c->captypes) {
    size_t grown = c->captypes == 0 ? 4 : c->captypes * 2;
    GDEFSTOR_Type ** next = (GDEFSTOR_Type **)gcu_allocator_realloc(c->alloc,
        c->types, grown * sizeof *next);
    if (next == NULL) {
      return GDEFSTOR_ERR_OOM;
    }
    c->types = next;
    c->captypes = grown;
  }
  rc = gdefstor_model_type_load(c->store, c->txn, c->write->tenant,
      c->write->tenant_len, name, name_len, &t);
  if (rc != GDEFSTOR_OK) {
    return rc == GDEFSTOR_ERR_INVALID ? GDEFSTOR_ERR_CORRUPT : rc;
  }
  c->types[c->ntypes++] = t;
  *out = t;
  return GDEFSTOR_OK;
}

static int type_targeted(const GDEFSTOR_Type * t) {
  size_t i;
  for (i = 0; i < t->n; i++) {
    if (gdefstor_model_targeted(&t->f[i])) {
      return 1;
    }
  }
  return 0;
}

static int id_cmp(const char * a, size_t an, const char * b, size_t bn) {
  size_t n = an < bn ? an : bn;
  int r = n == 0 ? 0 : memcmp(a, b, n);
  if (r != 0) {
    return r;
  }
  return an < bn ? -1 : (an > bn);
}

/* The type of the record or reservation @p pid, remembered. */
static GDEFSTOR_Result check_resolve(Check * c, const char * pid,
    size_t pid_len, const Resolved ** out) {
  size_t lo = 0;
  size_t hi = c->nids;
  Resolved r;
  Ent e;
  GDEFSTOR_Result rc;
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    int d = id_cmp(c->ids[mid].pid, c->ids[mid].pid_len, pid, pid_len);
    if (d == 0) {
      *out = &c->ids[mid];
      return GDEFSTOR_OK;
    }
    if (d < 0) {
      lo = mid + 1;
    } else {
      hi = mid;
    }
  }
  if (c->nids == c->capids) {
    size_t grown = c->capids == 0 ? 16 : c->capids * 2;
    Resolved * next = (Resolved *)gcu_allocator_realloc(c->alloc, c->ids,
        grown * sizeof *next);
    if (next == NULL) {
      return GDEFSTOR_ERR_OOM;
    }
    c->ids = next;
    c->capids = grown;
  }
  memset(&r, 0, sizeof r);
  /* A string that is no id (a draft's may be anything) finds nothing. */
  rc = find_entity(c->store, c->txn, c->write->tenant, c->write->tenant_len,
      pid, pid_len, &e);
  if (rc == GDEFSTOR_OK) {
    r.type = gdefstor_dup(c->alloc, e.type, e.type_len);
    r.type_len = e.type_len;
    ent_release(c->alloc, &e);
    if (r.type == NULL) {
      return GDEFSTOR_ERR_OOM;
    }
  } else if (rc == GDEFSTOR_ERR_INVALID) {
    DraftCatch d;
    rc = load_draft(c->store, c->txn, c->write->tenant, c->write->tenant_len,
        pid, pid_len, &d);
    if (rc == GDEFSTOR_OK) {
      r.type = gdefstor_dup(c->alloc, d.type, d.type_len);
      r.type_len = d.type_len;
      draft_catch_release(&d);
      if (r.type == NULL) {
        return GDEFSTOR_ERR_OOM;
      }
    } else if (rc != GDEFSTOR_ERR_INVALID) {
      return rc;
    }
  } else {
    return rc;
  }
  r.pid = gdefstor_dup(c->alloc, pid, pid_len);
  r.pid_len = pid_len;
  if (r.pid == NULL) {
    gcu_allocator_free(c->alloc, r.type);
    return GDEFSTOR_ERR_OOM;
  }
  memmove(&c->ids[lo + 1], &c->ids[lo], (c->nids - lo) * sizeof *c->ids);
  c->ids[lo] = r;
  c->nids += 1;
  *out = &c->ids[lo];
  return GDEFSTOR_OK;
}

/* One value of targeted field @p field: ERR_INVALID, with the reason, unless
 * it is the id of a record or reservation of a listed type. */
static GDEFSTOR_Result check_value(Check * c, const GDEFSTOR_Type * type,
    size_t field, const char * value, size_t value_len) {
  const GDEFSTOR_MField * f = &type->f[field];
  const GDEFSTOR_Narrowed * n;
  const Resolved * r = NULL;
  GDEFSTOR_Result rc = check_resolve(c, value, value_len, &r);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  if (r->type != NULL && gdefstor_model_allows(f, r->type, r->type_len)) {
    return GDEFSTOR_OK;
  }
  c->violated = 1;
  if (c->reason != NULL && c->cap > 0) {
    n = narrowed_find(c->write, type->name, type->name_len, f->id);
    if (n != NULL && r->type != NULL &&
        (n->any || span_set_has(&n->dropped, r->type, r->type_len))) {
      snprintf(c->reason, c->cap,
          "field %.*s of %.*s: its targets cannot leave out %.*s while a "
          "value still points to a record of it",
          (int)f->path_len, f->path, (int)type->name_len, type->name,
          (int)r->type_len, r->type);
    } else {
      snprintf(c->reason, c->cap,
          "field %.*s of %.*s: a value is not a record of an allowed type",
          (int)f->path_len, f->path, (int)type->name_len, type->name);
    }
  }
  return GDEFSTOR_ERR_INVALID;
}

/* What a walk over a draft checks: every targeted field, or one; every value,
 * or those in a set. */
typedef struct DraftCheck {
  Check * c;
  const GDEFSTOR_Type * type;
  size_t field;                 /* GDEFSTOR_NONE: every one */
  const GDEFSTOR_SpanSet * only; /* NULL: every value */
} DraftCheck;

static GDEFSTOR_Result check_draft_value(void * ctx, size_t field,
    const char * id, size_t id_len) {
  DraftCheck * d = (DraftCheck *)ctx;
  if ((d->field != GDEFSTOR_NONE && d->field != field) ||
      (d->only != NULL && !span_set_has(d->only, id, id_len))) {
    return GDEFSTOR_OK;
  }
  return check_value(d->c, d->type, field, id, id_len);
}

/* The draft of @p pid, if it has one. */
static GDEFSTOR_Result check_draft(Check * c, const char * pid,
    size_t pid_len, size_t field, const GDEFSTOR_SpanSet * only) {
  DraftCatch d;
  DraftCheck dc;
  const GDEFSTOR_Type * type = NULL;
  GDEFSTOR_Result rc = load_draft(c->store, c->txn, c->write->tenant,
      c->write->tenant_len, pid, pid_len, &d);
  if (rc != GDEFSTOR_OK) {
    return rc == GDEFSTOR_ERR_INVALID ? GDEFSTOR_OK : rc;
  }
  rc = check_type(c, d.type, d.type_len, &type);
  if (rc == GDEFSTOR_OK && type_targeted(type)) {
    dc.c = c;
    dc.type = type;
    dc.field = field;
    dc.only = only;
    rc = gdefstor_model_draft_refs(c->alloc, type, d.json, d.json_len,
        check_draft_value, &dc);
  }
  draft_catch_release(&d);
  return rc;
}

/* A draft that holds a tree is unfinished edits to published content, and
 * @p pid has none: ERR_INVALID, with the reason, if it has such a draft. A
 * draft with no tree (a reservation) is not one. */
static GDEFSTOR_Result check_unheld(Check * c, const char * pid,
    size_t pid_len) {
  DraftCatch d;
  GDEFSTOR_Result rc = load_draft(c->store, c->txn, c->write->tenant,
      c->write->tenant_len, pid, pid_len, &d);
  if (rc != GDEFSTOR_OK) {
    return rc == GDEFSTOR_ERR_INVALID ? GDEFSTOR_OK : rc;
  }
  if (d.nparts > 0) {
    c->violated = 1;
    if (c->reason != NULL && c->cap > 0) {
      snprintf(c->reason, c->cap,
          "record %.*s: a draft holds unfinished edits to published content, "
          "and the record is not published",
          (int)pid_len, pid);
    }
    rc = GDEFSTOR_ERR_INVALID;
  }
  draft_catch_release(&d);
  return rc;
}

static int type_requires(const GDEFSTOR_Type * t) {
  size_t i;
  for (i = 0; i < t->n; i++) {
    if ((t->f[i].flags & GDEFSTOR_FIELD_REQUIRED) != 0 &&
        !t->f[i].eff_retired) {
      return 1;
    }
  }
  return 0;
}

static GDEFSTOR_Result missing(Check * c, const GDEFSTOR_Type * type,
    const GDEFSTOR_MField * f) {
  c->violated = 1;
  if (c->reason != NULL && c->cap > 0) {
    snprintf(c->reason, c->cap,
        "field %.*s of %.*s: it is required, and a published record cannot be "
        "without it",
        (int)f->path_len, f->path, (int)type->name_len, type->name);
  }
  return GDEFSTOR_ERR_INVALID;
}

/* A translation's row: a language's values for a shared item, never an item of
 * its own. (A row of a per-language list has a language and is one.) */
static int translation_row(const GDEFSTOR_Type * type, const Item * it) {
  return it->lang_len != 0 &&
         !gdefstor_model_group_localized(type, it->group);
}

/*
 * The required values and items of the current rows @p items of a record of
 * @p type whose source language is @p source: of the source language, and, in
 * a per-language list, of each list's own items. A translation leaves out what
 * it likes. No rows at all (no revision yet) is a record with no values.
 */
static GDEFSTOR_Result check_present(Check * c, const GDEFSTOR_Type * type,
    const Items * items, const char * source, size_t source_len) {
  size_t * by_parent = NULL;
  size_t * counts = NULL;
  size_t i;
  size_t f;
  GDEFSTOR_Result rc;
  if (items->n == 0) {
    for (f = 0; f < type->n; f++) {
      const GDEFSTOR_MField * d = &type->f[f];
      if (d->parent == GDEFSTOR_NONE && !d->eff_retired &&
          (d->flags & GDEFSTOR_FIELD_REQUIRED) != 0) {
        return missing(c, type, d);
      }
    }
    return GDEFSTOR_OK;
  }
  rc = gdefstor_model_sort(c->alloc, items->n, by_parent_id, items->v,
      &by_parent);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  counts = (size_t *)gdefstor_mem0(c->alloc,
      (type->n == 0 ? 1 : type->n) * sizeof *counts);
  if (counts == NULL) {
    gcu_allocator_free(c->alloc, by_parent);
    return GDEFSTOR_ERR_OOM;
  }
  for (i = 0; rc == GDEFSTOR_OK && i < items->n; i++) {
    const Item * x = &items->v[i];
    size_t owner;
    size_t lo = 0;
    size_t hi = items->n;
    if (translation_row(type, x)) {
      continue;
    }
    /* A group's items (and the root) hold fields; a multiple scalar's item is
     * a value. */
    owner = x->group == 0 ? GDEFSTOR_NONE : type->group_owner[x->group];
    if (owner != GDEFSTOR_NONE &&
        (type->f[owner].type != GDEFSTOR_FIELD_GROUP ||
            type->f[owner].eff_retired)) {
      continue;
    }
    for (f = 0; f < type->n; f++) {
      counts[f] = 0;
    }
    while (lo < hi) {
      size_t mid = lo + (hi - lo) / 2;
      if (items->v[by_parent[mid]].parent < x->item) {
        lo = mid + 1;
      } else {
        hi = mid;
      }
    }
    for (; lo < items->n && items->v[by_parent[lo]].parent == x->item; lo++) {
      const Item * k = &items->v[by_parent[lo]];
      if (k->group != 0 && !translation_row(type, k) &&
          (k->lang_len == 0 ||
              (x->lang_len != 0
                      ? same_span(k->lang, k->lang_len, x->lang, x->lang_len)
                      : same_span(k->lang, k->lang_len, source, source_len)))) {
        counts[type->group_owner[k->group]] += 1;
      }
    }
    for (f = 0; rc == GDEFSTOR_OK && f < type->n; f++) {
      const GDEFSTOR_MField * d = &type->f[f];
      if (d->parent != owner || d->eff_retired ||
          (d->flags & GDEFSTOR_FIELD_REQUIRED) == 0) {
        continue;
      }
      if (d->type == GDEFSTOR_FIELD_GROUP ||
          (d->flags & GDEFSTOR_FIELD_MULTIPLE) != 0) {
        if (counts[f] == 0) {
          rc = missing(c, type, d);
        }
      } else if (d->column >= x->nvals || x->vals[d->column].type == 0) {
        rc = missing(c, type, d);
      }
    }
  }
  gcu_allocator_free(c->alloc, counts);
  gcu_allocator_free(c->alloc, by_parent);
  return rc;
}

/* A record the write touched. Only one left published and not deleted may hold
 * a draft of anything. Unless it is left deleted: the targets of its current
 * values and draft, and, where the write changed the values or state of a
 * record it leaves published, its required values. */
static GDEFSTOR_Result check_record(Check * c, const char * pid,
    size_t pid_len) {
  const GDEFSTOR_Type * type = NULL;
  Items items;
  Ent e;
  size_t i;
  int required;
  GDEFSTOR_Result rc = find_entity(c->store, c->txn, c->write->tenant,
      c->write->tenant_len, pid, pid_len, &e);
  if (rc == GDEFSTOR_ERR_INVALID) {
    /* A reservation, or nothing. */
    return check_unheld(c, pid, pid_len);
  }
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  if (e.deleted) {
    ent_release(c->alloc, &e);
    return check_unheld(c, pid, pid_len);
  }
  rc = check_type(c, e.type, e.type_len, &type);
  if (rc != GDEFSTOR_OK) {
    ent_release(c->alloc, &e);
    return rc;
  }
  required = e.published && span_set_has(&c->write->changed, pid, pid_len) &&
             type_requires(type);
  memset(&items, 0, sizeof items);
  items.alloc = c->alloc;
  if (e.revision != 0 && (required || type_targeted(type))) {
    rc = load_items(c->store, c->txn, c->write->tenant, c->write->tenant_len,
        e.row, 0, NULL, 0, 0, &items);
    for (i = 0; rc == GDEFSTOR_OK && i < items.n; i++) {
      const Item * it = &items.v[i];
      size_t col;
      if (it->group >= type->next_group ||
          it->nvals > type->group_ncols[it->group]) {
        rc = GDEFSTOR_ERR_CORRUPT;
        break;
      }
      for (col = 0; type_targeted(type) && rc == GDEFSTOR_OK &&
                    col < it->nvals;
           col++) {
        size_t field = type->col_field[type->col_base[it->group] + col];
        const GDEFSTOR_MField * f = &type->f[field];
        if (it->vals[col].type == GDEFSTOR_FIELD_REFERENCE &&
            gdefstor_model_targeted(f) &&
            !gdefstor_model_marker(f, it->group)) {
          rc = check_value(c, type, field, (const char *)it->vals[col].bytes,
              it->vals[col].len);
        }
      }
    }
  }
  if (rc == GDEFSTOR_OK && required) {
    rc = check_present(c, type, &items, e.source, e.source_len);
  }
  items_release(&items);
  if (rc == GDEFSTOR_OK && !e.published) {
    rc = check_unheld(c, pid, pid_len);
  } else if (rc == GDEFSTOR_OK && type_targeted(type)) {
    /* An entity's draft is of its type, so there is nothing in one to check
     * where the type has no targeted field. */
    rc = check_draft(c, pid, pid_len, GDEFSTOR_NONE, NULL);
  }
  ent_release(c->alloc, &e);
  return rc;
}

/* What a scan collects before it checks: a backend's visitor is not the place
 * to read from that backend again. */
typedef struct Scan {
  Check * c;
  GDEFSTOR_SpanSet holders; /* drafts: ids; types: names */
  GDEFSTOR_SpanSet values;
  const GDEFSTOR_SpanSet * only; /* NULL: every value */
} Scan;

static GDEFSTOR_Result scan_value(void * ctx,
    const GDEFSTOR_ModelReference * r) {
  Scan * s = (Scan *)ctx;
  const GDEFSTOR_Allocator * alloc = s->c->alloc;
  /* A deleted referrer does not count, and a touched one was checked. */
  if (r->deleted ||
      span_set_has(&s->c->write->touched, r->public_id, r->public_id_len) ||
      (s->only != NULL && !span_set_has(s->only, r->value, r->value_len))) {
    return GDEFSTOR_OK;
  }
  return span_set_add(alloc, &s->values, r->value, r->value_len);
}

static GDEFSTOR_Result scan_draft(void * ctx, const GDEFSTOR_ModelDraft * d) {
  Scan * s = (Scan *)ctx;
  if (span_set_has(&s->c->write->touched, d->public_id, d->public_id_len)) {
    return GDEFSTOR_OK;
  }
  return span_set_add(s->c->alloc, &s->holders, d->public_id,
      d->public_id_len);
}

static GDEFSTOR_Result scan_type(void * ctx, const char * name,
    size_t name_len, const uint8_t * text, size_t text_len) {
  Scan * s = (Scan *)ctx;
  (void)text;
  (void)text_len;
  return span_set_add(s->c->alloc, &s->holders, name, name_len);
}

/* The current values of one targeted field across the tenant. */
static GDEFSTOR_Result scan_field(Check * c, const GDEFSTOR_Type * type,
    size_t field, const GDEFSTOR_SpanSet * only) {
  Scan s;
  size_t i;
  GDEFSTOR_Result rc;
  memset(&s, 0, sizeof s);
  s.c = c;
  s.only = only;
  rc = c->store->model.reference_values(c->store->model.ctx, c->txn,
      c->write->tenant, c->write->tenant_len, type, field, scan_value, &s);
  for (i = 0; rc == GDEFSTOR_OK && i < s.values.n; i++) {
    rc = check_value(c, type, field, s.values.v[i].p, s.values.v[i].len);
  }
  span_set_release(c->alloc, &s.values);
  return rc;
}

/* The drafts of one type, in one field or (GDEFSTOR_NONE) every one. */
static GDEFSTOR_Result scan_drafts(Check * c, const GDEFSTOR_Type * type,
    size_t field, const GDEFSTOR_SpanSet * only) {
  GDEFSTOR_ModelVisitor v;
  Scan s;
  size_t i;
  GDEFSTOR_Result rc;
  memset(&s, 0, sizeof s);
  s.c = c;
  memset(&v, 0, sizeof v);
  v.ctx = &s;
  v.draft = scan_draft;
  rc = c->store->model.draft_list(c->store->model.ctx, c->txn,
      c->write->tenant, c->write->tenant_len, type->name, type->name_len, &v);
  /* A draft the write did not touch holds values only where its record is
   * published and not deleted, so every one that holds any counts. */
  for (i = 0; rc == GDEFSTOR_OK && i < s.holders.n; i++) {
    rc = check_draft(c, s.holders.v[i].p, s.holders.v[i].len, field, only);
  }
  span_set_release(c->alloc, &s.holders);
  return rc;
}

static GDEFSTOR_Result check_all(Check * c) {
  const GDEFSTOR_Write * write = c->write;
  const GDEFSTOR_Type * type = NULL;
  GDEFSTOR_Result rc = GDEFSTOR_OK;
  size_t i;
  size_t f;
  for (i = 0; rc == GDEFSTOR_OK && i < write->touched.n; i++) {
    rc = check_record(c, write->touched.v[i].p, write->touched.v[i].len);
  }
  /* Narrowed fields: everything the write did not touch. */
  for (i = 0; rc == GDEFSTOR_OK && i < write->nnarrowed; i++) {
    const GDEFSTOR_Narrowed * n = &write->narrowed[i];
    rc = check_type(c, n->type, n->type_len, &type);
    for (f = 0; rc == GDEFSTOR_OK && f < type->n; f++) {
      if (type->f[f].id != n->field || !gdefstor_model_targeted(&type->f[f])) {
        continue;
      }
      rc = scan_field(c, type, f, NULL);
      if (rc == GDEFSTOR_OK) {
        rc = scan_drafts(c, type, f, NULL);
      }
    }
  }
  /* A reserved id that went away or changed type: any field may hold it. */
  if (rc == GDEFSTOR_OK && write->gone.n > 0) {
    GDEFSTOR_ModelVisitor v;
    Scan s;
    memset(&s, 0, sizeof s);
    s.c = c;
    memset(&v, 0, sizeof v);
    v.ctx = &s;
    v.type = scan_type;
    rc = c->store->model.type_list(c->store->model.ctx, c->txn, write->tenant,
        write->tenant_len, &v);
    for (i = 0; rc == GDEFSTOR_OK && i < s.holders.n; i++) {
      rc = check_type(c, s.holders.v[i].p, s.holders.v[i].len, &type);
      if (rc != GDEFSTOR_OK || !type_targeted(type)) {
        continue;
      }
      for (f = 0; rc == GDEFSTOR_OK && f < type->n; f++) {
        if (gdefstor_model_targeted(&type->f[f])) {
          rc = scan_field(c, type, f, &write->gone);
        }
      }
      if (rc == GDEFSTOR_OK) {
        rc = scan_drafts(c, type, GDEFSTOR_NONE, &write->gone);
      }
    }
    span_set_release(c->alloc, &s.holders);
  }
  return rc;
}

GDEFSTOR_Result gdefstor_write_check(GDEFSTOR_Write * write, char * reason,
    size_t cap) {
  Check c;
  GDEFSTOR_Result rc;
  if (write == NULL || !write->alive || write->store == NULL) {
    return GDEFSTOR_ERR_INVALID;
  }
  if (reason != NULL && cap > 0) {
    reason[0] = '\0';
  }
  if (write->model_broken != GDEFSTOR_OK) {
    return write->model_broken;
  }
  if (write->model_txn == NULL) {
    return GDEFSTOR_OK;
  }
  memset(&c, 0, sizeof c);
  c.write = write;
  c.store = write->store;
  c.alloc = write->store->alloc;
  c.txn = write->model_txn;
  c.reason = reason;
  c.cap = cap;
  rc = check_all(&c);
  check_release(&c);
  if (rc != GDEFSTOR_OK && !c.violated) {
    /* A read failed: the transaction may no longer be usable, and no read's
     * ERR_INVALID is the rule's. */
    if (rc == GDEFSTOR_ERR_INVALID) {
      rc = GDEFSTOR_ERR_INTERNAL;
    }
    return gdefstor_model_break(write, rc);
  }
  return rc;
}

/* ---- derived data -------------------------------------------------------- */

GDEFSTOR_Result gdefstor_model_rebuild(GDEFSTOR_Write * write) {
  GDEFSTOR_Store * store;
  void * txn = NULL;
  GDEFSTOR_Result rc = write_store(write, &store);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  rc = gdefstor_model_txn(write, &txn);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  rc = store->model.rebuild(store->model.ctx, txn);
  if (rc == GDEFSTOR_OK && gdefstor_model_has_copies(store)) {
    rc = gdefstor_model_copies_rebuilt(write, txn);
  }
  return rc == GDEFSTOR_OK ? rc : gdefstor_model_break(write, rc);
}

/* ---- putting a blind row back ------------------------------------------- */

GDEFSTOR_Result gdefstor_blind_put(GDEFSTOR_Write * write, const char * type,
    size_t type_len, const char * public_id, size_t public_id_len,
    const char * field, size_t field_len, uint64_t item, uint64_t valid_from,
    const char * language, size_t language_len, const GDEFSTOR_BlindMac * mac) {
  GDEFSTOR_Store * store;
  void * txn = NULL;
  GDEFSTOR_Type * t = NULL;
  Ent e;
  Items it;
  size_t fi = 0;
  size_t i;
  const GDEFSTOR_MField * f;
  const GDEFSTOR_Value * v = NULL;
  uint32_t group;
  uint32_t column;
  GDEFSTOR_ModelBlind b;
  GDEFSTOR_Result rc = write_store(write, &store);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  if (!gdefstor_model_has_blind(store) || store->model.blind_put == NULL) {
    return GDEFSTOR_ERR_UNSUPPORTED;
  }
  if (mac == NULL || mac->size != sizeof *mac || mac->mac == NULL ||
      mac->mac_len != GDEFSTOR_BLIND_MAC_BYTES || item == 0 ||
      valid_from == 0 || field == NULL || field_len == 0 ||
      !gdefstor_model_lang_ok(language, language_len)) {
    return GDEFSTOR_ERR_INVALID;
  }
  rc = gdefstor_model_txn(write, &txn);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  rc = gdefstor_model_type_load(store, txn, write->tenant, write->tenant_len,
      type, type_len, &t);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  /* A personal scalar: the only fields with blind rows. A retired one keeps
   * its history, and its rows can be put back. */
  if (gdefstor_type_find(t, field, field_len, &fi) != GDEFSTOR_OK ||
      t->f[fi].type == GDEFSTOR_FIELD_GROUP ||
      (t->f[fi].flags & GDEFSTOR_FIELD_PERSONAL) == 0) {
    gdefstor_type_free(t);
    return GDEFSTOR_ERR_INVALID;
  }
  f = &t->f[fi];
  rc = find_entity(store, txn, write->tenant, write->tenant_len, public_id,
      public_id_len, &e);
  if (rc != GDEFSTOR_OK) {
    gdefstor_type_free(t);
    return rc;
  }
  if (!same_span(e.type, e.type_len, type, type_len)) {
    ent_release(store->alloc, &e);
    gdefstor_type_free(t);
    return GDEFSTOR_ERR_INVALID;
  }
  /* The version as stored: the item of the field's group that held the
   * value from valid_from on, in that language. The row indexes it, so it
   * must exist and hold a value, whose subject the row takes. */
  rc = load_items(store, txn, write->tenant, write->tenant_len, e.row,
      valid_from, language, language_len, 0, &it);
  if (rc != GDEFSTOR_OK) {
    ent_release(store->alloc, &e);
    gdefstor_type_free(t);
    return rc;
  }
  group = (f->flags & GDEFSTOR_FIELD_MULTIPLE) != 0 ? f->group : f->in_group;
  column = (f->flags & GDEFSTOR_FIELD_MULTIPLE) != 0 ? 0u : f->column;
  /* A shared group's source values are in its '' rows. */
  if (!gdefstor_model_group_localized(t, group) &&
      same_span(language, language_len, e.source, e.source_len)) {
    language_len = 0;
  }
  for (i = 0; i < it.n; i++) {
    const Item * x = &it.v[i];
    if (x->item == item && x->from == valid_from && x->group == group &&
        same_span(x->lang, x->lang_len, language, language_len)) {
      if (column < x->nvals && x->vals[column].type != 0) {
        v = &x->vals[column];
      }
      break;
    }
  }
  if (v == NULL || v->subject == NULL || v->subject_len == 0) {
    items_release(&it);
    ent_release(store->alloc, &e);
    gdefstor_type_free(t);
    return GDEFSTOR_ERR_INVALID;
  }
  memset(&b, 0, sizeof b);
  b.item = item;
  b.valid_from = valid_from;
  b.field = f->id;
  b.subject = v->subject;
  b.subject_len = v->subject_len;
  b.mac = mac->mac;
  b.key_id = mac->key_id;
  b.version = mac->version;
  b.language = language;
  b.language_len = language_len;
  rc = store->model.blind_put(store->model.blind_ctx, txn, t, e.row, &b);
  items_release(&it);
  ent_release(store->alloc, &e);
  gdefstor_type_free(t);
  return rc == GDEFSTOR_OK ? rc : gdefstor_model_break(write, rc);
}

typedef struct Lines {
  const GDEFSTOR_Allocator * alloc;
  char ** v;
  size_t * lens;
  size_t n;
  size_t cap;
  /* the line being written */
  char * buf;
  size_t len;
  size_t bcap;
  GDEFSTOR_Result rc;
} Lines;

static void l_put(Lines * l, const char * s, size_t n) {
  if (l->rc == GDEFSTOR_OK) {
    l->rc = gdefstor_buf_append(&l->buf, &l->len, &l->bcap, l->alloc, s, n);
  }
}

static void l_str(Lines * l, const char * s) {
  l_put(l, s, strlen(s));
}

static void l_hex(Lines * l, const void * p, size_t n) {
  static const char hex[] = "0123456789abcdef";
  const unsigned char * b = (const unsigned char *)p;
  size_t i;
  l_put(l, " ", 1);
  if (n == 0) {
    l_put(l, "-", 1);
  }
  for (i = 0; i < n; i++) {
    char pair[2];
    pair[0] = hex[b[i] >> 4];
    pair[1] = hex[b[i] & 0xF];
    l_put(l, pair, 2);
  }
}

static void l_u64(Lines * l, uint64_t v) {
  char tmp[32];
  snprintf(tmp, sizeof tmp, " %llu", (unsigned long long)v);
  l_str(l, tmp);
}

static void l_i64(Lines * l, int64_t v) {
  char tmp[32];
  snprintf(tmp, sizeof tmp, " %lld", (long long)v);
  l_str(l, tmp);
}

/* A double's bits: exact, and no locale in it. */
static void l_bits(Lines * l, double d) {
  uint64_t bits;
  char tmp[32];
  memcpy(&bits, &d, sizeof bits);
  snprintf(tmp, sizeof tmp, " %016llx", (unsigned long long)bits);
  l_str(l, tmp);
}

static void l_value(Lines * l, const GDEFSTOR_Value * v) {
  char tmp[32];
  snprintf(tmp, sizeof tmp, " v%d", v->type);
  l_str(l, tmp);
  if (v->type == 0) {
    return;
  }
  l_i64(l, v->integer);
  l_bits(l, v->real);
  l_hex(l, v->bytes, v->len);
  l_hex(l, v->subject, v->subject_len);
}

static void l_end(Lines * l) {
  if (l->rc != GDEFSTOR_OK) {
    return;
  }
  if (l->n == l->cap) {
    size_t grown = l->cap == 0 ? 64 : l->cap * 2;
    char ** v = (char **)gcu_allocator_realloc(l->alloc, l->v,
        grown * sizeof *v);
    size_t * lens;
    if (v == NULL) {
      l->rc = GDEFSTOR_ERR_OOM;
      return;
    }
    l->v = v;
    lens = (size_t *)gcu_allocator_realloc(l->alloc, l->lens,
        grown * sizeof *lens);
    if (lens == NULL) {
      l->rc = GDEFSTOR_ERR_OOM;
      return;
    }
    l->lens = lens;
    l->cap = grown;
  }
  l->v[l->n] = l->buf == NULL ? gdefstor_dup(l->alloc, "", 0) : l->buf;
  l->lens[l->n] = l->len;
  if (l->v[l->n] == NULL) {
    l->rc = GDEFSTOR_ERR_OOM;
    return;
  }
  l->n += 1;
  l->buf = NULL;
  l->len = 0;
  l->bcap = 0;
}

static GDEFSTOR_Result dump_type(void * ctx, const char * name,
    size_t name_len, const uint8_t * text, size_t text_len) {
  Lines * l = (Lines *)ctx;
  l_str(l, "T");
  l_hex(l, name, name_len);
  l_hex(l, text, text_len);
  l_end(l);
  return l->rc;
}

static GDEFSTOR_Result dump_entity(void * ctx, const GDEFSTOR_ModelEntity * e) {
  Lines * l = (Lines *)ctx;
  l_str(l, "E");
  l_u64(l, e->row);
  l_hex(l, e->type, e->type_len);
  l_hex(l, e->public_id, e->public_id_len);
  l_hex(l, e->creator, e->creator_len);
  l_i64(l, e->created_ms);
  l_u64(l, e->revision);
  l_u64(l, e->last_item);
  l_u64(l, (uint64_t)(e->published != 0));
  l_u64(l, (uint64_t)(e->deleted != 0));
  l_hex(l, e->source_language, e->source_language_len);
  l_end(l);
  return l->rc;
}

static GDEFSTOR_Result dump_state(void * ctx, uint64_t row,
    const GDEFSTOR_ModelState * s) {
  Lines * l = (Lines *)ctx;
  l_str(l, "S");
  l_u64(l, row);
  l_u64(l, s->seq);
  l_u64(l, (uint64_t)(s->published != 0));
  l_u64(l, (uint64_t)(s->deleted != 0));
  l_hex(l, s->actor, s->actor_len);
  l_i64(l, s->when_ms);
  l_end(l);
  return l->rc;
}

static GDEFSTOR_Result dump_revision(void * ctx, uint64_t row,
    const GDEFSTOR_ModelRevision * r) {
  Lines * l = (Lines *)ctx;
  l_str(l, "R");
  l_u64(l, row);
  l_u64(l, r->revision);
  l_u64(l, r->commit_seq);
  l_hex(l, r->who, r->who_len);
  l_i64(l, r->when_ms);
  l_hex(l, r->why, r->why_len);
  l_hex(l, r->languages, r->languages_len);
  l_hex(l, r->schema, r->schema_len);
  l_end(l);
  return l->rc;
}

static GDEFSTOR_Result dump_item(void * ctx, uint64_t row,
    const GDEFSTOR_ModelItem * i) {
  Lines * l = (Lines *)ctx;
  size_t k;
  l_str(l, "I");
  l_u64(l, row);
  l_u64(l, i->group);
  l_u64(l, i->item);
  l_u64(l, i->valid_from);
  l_u64(l, i->valid_to);
  l_u64(l, i->parent);
  l_bits(l, i->order);
  /* Trailing no-values are not stored differences: a row written before a
   * column existed and one written after with that column empty read alike. */
  k = i->value_count;
  while (k > 0 && i->values[k - 1].type == 0) {
    k -= 1;
  }
  l_u64(l, k);
  {
    size_t j;
    for (j = 0; j < k; j++) {
      l_value(l, &i->values[j]);
    }
  }
  l_u64(l, i->source_revision);
  /* Last, so that it is found without counting the values. */
  l_hex(l, i->language, i->language_len);
  l_end(l);
  return l->rc;
}

static GDEFSTOR_Result dump_draft(void * ctx, const GDEFSTOR_ModelDraft * d) {
  Lines * l = (Lines *)ctx;
  l_str(l, "D");
  l_hex(l, d->public_id, d->public_id_len);
  l_hex(l, d->type, d->type_len);
  l_u64(l, d->base_revision);
  l_hex(l, d->json, d->json_len);
  l_hex(l, d->schema, d->schema_len);
  l_end(l);
  return l->rc;
}

/* A copy is told by its chain, never its number. */
static GDEFSTOR_Result dump_copy(void * ctx, const GDEFSTOR_ModelCopy * c) {
  Lines * l = (Lines *)ctx;
  l_str(l, "CP");
  l_hex(l, c->type, c->type_len);
  l_hex(l, c->chain, c->chain_len);
  l_u64(l, (uint64_t)(c->ready != 0));
  l_u64(l, c->ready ? 0 : c->cursor);
  l_end(l);
  return l->rc;
}

static GDEFSTOR_Result dump_copy_row(void * ctx, const GDEFSTOR_ModelCopy * c,
    uint64_t row, const GDEFSTOR_ModelCopyRow * r) {
  Lines * l = (Lines *)ctx;
  size_t k = r->value_count;
  size_t j;
  l_str(l, "CR");
  l_hex(l, c->type, c->type_len);
  l_hex(l, c->chain, c->chain_len);
  l_u64(l, row);
  l_u64(l, r->group);
  l_u64(l, r->item);
  while (k > 0 && r->values[k - 1].type == 0) {
    k -= 1;
  }
  l_u64(l, k);
  for (j = 0; j < k; j++) {
    l_value(l, &r->values[j]);
  }
  l_end(l);
  return l->rc;
}

static GDEFSTOR_Result dump_blind(void * ctx, uint64_t row,
    const GDEFSTOR_ModelBlind * b) {
  Lines * l = (Lines *)ctx;
  if (b->mac == NULL) {
    return GDEFSTOR_ERR_CORRUPT;
  }
  l_str(l, "B");
  l_u64(l, row);
  l_u64(l, b->item);
  l_u64(l, b->valid_from);
  l_u64(l, b->field);
  l_hex(l, b->subject, b->subject_len);
  l_hex(l, b->mac, GDEFSTOR_BLIND_MAC_BYTES);
  l_u64(l, b->key_id);
  l_u64(l, b->version);
  l_hex(l, b->language, b->language_len);
  l_end(l);
  return l->rc;
}

static GDEFSTOR_Result dump_record(void * ctx, const GDEFSTOR_ModelRecord * r) {
  Lines * l = (Lines *)ctx;
  if (r == NULL || (r->bytes == NULL && r->len != 0)) {
    return GDEFSTOR_ERR_CORRUPT;
  }
  l_str(l, "K");
  l_hex(l, r->ns, r->ns_len);
  l_hex(l, r->key, r->key_len);
  l_hex(l, r->bytes, r->len);
  l_hex(l, r->schema, r->schema_len);
  l_end(l);
  return l->rc;
}

/* A counter never advanced reads 0 and is not a row: a backend that keeps a
 * row for its floor alone lists it at 0, which is left out. */
static GDEFSTOR_Result dump_counter(void * ctx, int kind, const char * name,
    size_t name_len, uint64_t value) {
  Lines * l = (Lines *)ctx;
  if (kind != GDEFSTOR_MODEL_COUNTER && kind != GDEFSTOR_MODEL_STREAM) {
    return GDEFSTOR_ERR_CORRUPT;
  }
  if (value == 0) {
    return GDEFSTOR_OK;
  }
  l_str(l, "C");
  l_u64(l, (uint64_t)kind);
  l_hex(l, name, name_len);
  l_u64(l, value);
  l_end(l);
  return l->rc;
}

static GDEFSTOR_Result dump_outbox(void * ctx, const GDEFSTOR_ModelOutbox * o) {
  Lines * l = (Lines *)ctx;
  if (o == NULL || (o->payload == NULL && o->payload_len != 0)) {
    return GDEFSTOR_ERR_CORRUPT;
  }
  l_str(l, "O");
  l_hex(l, o->stream, o->stream_len);
  l_u64(l, o->seq);
  l_hex(l, o->public_id, o->public_id_len);
  l_hex(l, o->format, o->format_len);
  l_hex(l, o->payload, o->payload_len);
  l_i64(l, o->lease_until_ms);
  l_u64(l, o->failures);
  l_u64(l, (uint64_t)(o->parked != 0));
  l_end(l);
  return l->rc;
}

static int line_cmp(const void * ctx, size_t a, size_t b) {
  const Lines * l = (const Lines *)ctx;
  size_t n = l->lens[a] < l->lens[b] ? l->lens[a] : l->lens[b];
  int c = memcmp(l->v[a], l->v[b], n);
  if (c != 0) {
    return c;
  }
  return l->lens[a] < l->lens[b] ? -1 : (l->lens[a] > l->lens[b] ? 1 : 0);
}

GDEFSTOR_Result gdefstor_model_dump(GDEFSTOR_Store * store,
    const char * tenant, size_t tenant_len, int which, uint8_t ** out_text,
    size_t * out_len) {
  Lines l;
  GDEFSTOR_ModelVisitor v;
  size_t * idx = NULL;
  char * text = NULL;
  size_t len = 0;
  size_t cap = 0;
  size_t i;
  GDEFSTOR_Result rc = read_args(store, tenant, tenant_len);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  if (out_text == NULL || out_len == NULL ||
      (which != GDEFSTOR_MODEL_TRUTH && which != GDEFSTOR_MODEL_CURRENT &&
          which != GDEFSTOR_MODEL_COPIES)) {
    return GDEFSTOR_ERR_INVALID;
  }
  if (which == GDEFSTOR_MODEL_COPIES && !gdefstor_model_has_copies(store)) {
    return GDEFSTOR_ERR_UNSUPPORTED;
  }
  memset(&l, 0, sizeof l);
  l.alloc = store->alloc;
  memset(&v, 0, sizeof v);
  v.ctx = &l;
  v.type = dump_type;
  v.entity = dump_entity;
  v.state = dump_state;
  v.revision = dump_revision;
  v.item = dump_item;
  v.draft = dump_draft;
  v.copy = dump_copy;
  v.copy_row = dump_copy_row;
  if (gdefstor_model_has_blind(store)) {
    v.blind = dump_blind;
  }
  if (gdefstor_model_has_sys(store)) {
    v.record = dump_record;
    v.counter = dump_counter;
    v.outbox = dump_outbox;
  }
  rc = store->model.dump(store->model.ctx, tenant, tenant_len, which, &v);
  if (rc == GDEFSTOR_OK) {
    rc = l.rc;
  }
  if (rc == GDEFSTOR_OK) {
    rc = gdefstor_model_sort(l.alloc, l.n, line_cmp, &l, &idx);
  }
  for (i = 0; rc == GDEFSTOR_OK && i < l.n; i++) {
    rc = gdefstor_buf_append(&text, &len, &cap, l.alloc, l.v[idx[i]],
        l.lens[idx[i]]);
    if (rc == GDEFSTOR_OK) {
      rc = gdefstor_buf_append(&text, &len, &cap, l.alloc, "\n", 1);
    }
  }
  for (i = 0; i < l.n; i++) {
    gcu_allocator_free(l.alloc, l.v[i]);
  }
  gcu_allocator_free(l.alloc, l.v);
  gcu_allocator_free(l.alloc, l.lens);
  gcu_allocator_free(l.alloc, l.buf);
  gcu_allocator_free(l.alloc, idx);
  if (rc != GDEFSTOR_OK) {
    gcu_allocator_free(l.alloc, text);
    return rc;
  }
  if (text == NULL) {
    text = gdefstor_dup(l.alloc, "", 0);
    if (text == NULL) {
      return GDEFSTOR_ERR_OOM;
    }
  }
  *out_text = (uint8_t *)text;
  *out_len = len;
  return GDEFSTOR_OK;
}
