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
 * A scratch entity backend, written apart from the memory library's, so the
 * port runs the entity conformance suite (model.inc) without depending on
 * that library. It is deliberately plain: a transaction is a copy of the
 * tenant, and a query visits entities newest first, so an engine that forgot
 * the final tiebreak would answer in an order this backend does not give it.
 */

#include <gtest/gtest.h>

#include <ghoti.io/cutil/allocator.h>
#include <ghoti.io/defiant-storage/defiant-storage.h>

#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace {

/* The kinds of row this backend gives up with an empty schema stamp, as a
 * backend would whose rows had lost theirs (model_backend.h: the port refuses
 * such a row as corrupt). Set by the tests that look at that, and nowhere
 * else. */
enum { BLANK_REVISIONS = 1, BLANK_DRAFTS = 2, BLANK_RECORDS = 4 };
int g_blank_stamps = 0;

struct OVal {
  int type = 0;
  int64_t integer = 0;
  double real = 0.0;
  std::string bytes;
  std::string subject;
};

struct Ver {
  uint32_t group = 0;
  uint64_t item = 0;
  uint64_t parent = 0;
  double order = 0.0;
  uint64_t from = 0;
  uint64_t to = 0;
  std::vector<OVal> vals;
  std::string lang;
  uint64_t srev = 0; /* the source revision, 0 but for a translation */
};

struct Rev {
  uint64_t revision = 0;
  uint64_t commit_seq = 0;
  std::string who;
  int64_t when = 0;
  std::string why;
  std::string langs;
  std::string schema;
};

struct State {
  uint64_t seq = 0;
  int published = 0;
  int deleted = 0;
  std::string actor;
  int64_t when = 0;
};

struct Blind {
  uint64_t item = 0;
  uint64_t from = 0;
  uint32_t field = 0;
  std::string subject;
  std::string mac;
  uint32_t key_id = 0;
  uint32_t version = 0;
  std::string lang;
};

/* One row of a saved language copy, and a copy's catalog entry. */
struct CRow {
  uint64_t number = 0;
  uint32_t group = 0;
  uint64_t item = 0;
  std::vector<OVal> vals;
};

struct CopyE {
  std::string type;
  uint64_t number = 0;
  std::string chain;
  std::string fields;
  uint64_t cursor = 0;
  int ready = 0;
  int dropped = 0;
};

struct Ent {
  std::vector<CRow> crows; /* derived: its rows of every copy */
  uint64_t row = 0;
  std::string type;
  std::string pid;
  std::string creator;
  int64_t created = 0;
  uint64_t revision = 0;
  uint64_t last_item = 0;
  std::string source; /* the source language, set once by revision 1 */
  std::vector<State> states;
  std::vector<Rev> revs;
  std::vector<Ver> versions; /* truth */
  std::vector<Blind> blinds; /* truth while the subject exists */
  /* derived */
  std::vector<Ver> current;
  int published = 0;
  int deleted = 0;
};

struct Draft {
  std::string type;
  uint64_t base = 0;
  std::string json;
  std::string schema;
};

struct Rec {
  std::string bytes;
  std::string schema;
};

struct Ob {
  std::string pid;
  std::string format;
  std::string payload;
  int64_t until = 0;
  uint32_t fails = 0;
  int parked = 0;
};

struct Tenant {
  /* The saved language copies: the wanted chains, each (type, language)'s
   * (translated, source), the copies and the last number given out. */
  std::vector<std::string> wanted;
  std::map<std::pair<std::string, std::string>, std::pair<int, int>> tags;
  std::vector<CopyE> copies;
  uint64_t last_copy = 0;
  std::map<std::string, std::string> types;
  std::vector<Ent> ents;                 /* row - 1 */
  std::map<std::string, uint64_t> pids;  /* derived */
  std::map<std::string, Draft> drafts;
  uint64_t commit_seq = 0;
  /* Records, counters and the outbox: truth, which derive() leaves alone. */
  std::map<std::string, std::map<std::string, Rec>> recs; /* ns, key */
  std::map<std::pair<int, std::string>, uint64_t> counters;
  std::map<std::pair<std::string, uint64_t>, Ob> outbox; /* stream, seq */
};

struct Txn {
  std::string tenant;
  Tenant copy;
  uint64_t seq = 0;
};

struct Scratch {
  const GDEFSTOR_Allocator * alloc = nullptr;
  std::map<std::string, Tenant> tenants;
  std::map<std::string, Txn *> open;
  /* Each counter's floor, kept apart from every transaction: the values an
   * aborted write took stay taken. */
  std::map<std::string, std::map<std::string, uint64_t>> floors;
};

Tenant * view(Scratch * s, void * txn, const char * t, size_t tl) {
  if (txn != nullptr) {
    return &static_cast<Txn *>(txn)->copy;
  }
  auto it = s->tenants.find(std::string(t, tl));
  return it == s->tenants.end() ? nullptr : &it->second;
}

OVal own(const GDEFSTOR_Value & v) {
  OVal o;
  o.type = v.type;
  o.integer = v.integer;
  o.real = v.real;
  o.bytes.assign(reinterpret_cast<const char *>(v.bytes), v.len);
  o.subject.assign(reinterpret_cast<const char *>(v.subject), v.subject_len);
  return o;
}

std::vector<GDEFSTOR_Value> lend(const std::vector<OVal> & vals) {
  std::vector<GDEFSTOR_Value> out(vals.size());
  for (size_t i = 0; i < vals.size(); i++) {
    std::memset(&out[i], 0, sizeof out[i]);
    out[i].type = vals[i].type;
    out[i].integer = vals[i].integer;
    out[i].real = vals[i].real;
    out[i].bytes = reinterpret_cast<const uint8_t *>(vals[i].bytes.data());
    out[i].len = vals[i].bytes.size();
    out[i].subject = reinterpret_cast<const uint8_t *>(vals[i].subject.data());
    out[i].subject_len = vals[i].subject.size();
  }
  return out;
}

GDEFSTOR_ModelEntity lend(const Ent & e) {
  GDEFSTOR_ModelEntity m;
  std::memset(&m, 0, sizeof m);
  m.row = e.row;
  m.type = e.type.data();
  m.type_len = e.type.size();
  m.public_id = e.pid.data();
  m.public_id_len = e.pid.size();
  m.creator = e.creator.data();
  m.creator_len = e.creator.size();
  m.created_ms = e.created;
  m.revision = e.revision;
  m.last_item = e.last_item;
  m.source_language = e.source.data();
  m.source_language_len = e.source.size();
  m.published = e.published;
  m.deleted = e.deleted;
  return m;
}

GDEFSTOR_Result visit_item(const GDEFSTOR_ModelVisitor * v, uint64_t row,
    const Ver & x) {
  std::vector<GDEFSTOR_Value> vals = lend(x.vals);
  GDEFSTOR_ModelItem m;
  std::memset(&m, 0, sizeof m);
  m.group = x.group;
  m.item = x.item;
  m.parent = x.parent;
  m.order = x.order;
  m.valid_from = x.from;
  m.valid_to = x.to;
  m.values = vals.empty() ? nullptr : vals.data();
  m.value_count = vals.size();
  m.language = x.lang.data();
  m.language_len = x.lang.size();
  m.source_revision = x.srev;
  return v->item(v->ctx, row, &m);
}

GDEFSTOR_Result visit_blinds(const GDEFSTOR_ModelVisitor * v, const Ent & e,
    const std::string * lang = nullptr) {
  if (v->blind == nullptr) {
    return GDEFSTOR_OK;
  }
  for (const Blind & b : e.blinds) {
    if (lang != nullptr && !b.lang.empty() && b.lang != *lang) {
      continue;
    }
    GDEFSTOR_ModelBlind m;
    std::memset(&m, 0, sizeof m);
    m.item = b.item;
    m.valid_from = b.from;
    m.field = b.field;
    m.subject = reinterpret_cast<const uint8_t *>(b.subject.data());
    m.subject_len = b.subject.size();
    m.mac = reinterpret_cast<const uint8_t *>(b.mac.data());
    m.key_id = b.key_id;
    m.version = b.version;
    m.language = b.lang.data();
    m.language_len = b.lang.size();
    GDEFSTOR_Result rc = v->blind(v->ctx, e.row, &m);
    if (rc != GDEFSTOR_OK) {
      return rc;
    }
  }
  return GDEFSTOR_OK;
}

/* The blind table is truth: derive() leaves it alone. */
void derive(Tenant & t) {
  t.pids.clear();
  for (Ent & e : t.ents) {
    t.pids[e.pid] = e.row;
    e.current.clear();
    for (const Ver & x : e.versions) {
      if (x.to == 0) {
        e.current.push_back(x);
      }
    }
    e.published = e.states.empty() ? 0 : e.states.back().published;
    e.deleted = e.states.empty() ? 0 : e.states.back().deleted;
  }
}

extern "C" {

static void s_destroy(void * ctx) {
  Scratch * s = static_cast<Scratch *>(ctx);
  for (auto & kv : s->open) {
    delete kv.second;
  }
  delete s;
}

static GDEFSTOR_Result s_begin(void * ctx, const char * t, size_t tl,
    void ** out) {
  Scratch * s = static_cast<Scratch *>(ctx);
  std::string name(t, tl);
  if (s->open.count(name) != 0) {
    return GDEFSTOR_ERR_INTERNAL;
  }
  Txn * x = new Txn();
  x->tenant = name;
  x->copy = s->tenants[name];
  s->open[name] = x;
  *out = x;
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result s_commit(void * ctx, void * txn) {
  Scratch * s = static_cast<Scratch *>(ctx);
  Txn * x = static_cast<Txn *>(txn);
  s->tenants[x->tenant] = x->copy;
  s->open.erase(x->tenant);
  delete x;
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result s_abort(void * ctx, void * txn) {
  Scratch * s = static_cast<Scratch *>(ctx);
  Txn * x = static_cast<Txn *>(txn);
  s->open.erase(x->tenant);
  delete x;
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result s_type_load(void * ctx, void * txn, const char * t,
    size_t tl, const char * type, size_t type_len, uint8_t ** out,
    size_t * out_len) {
  Scratch * s = static_cast<Scratch *>(ctx);
  Tenant * v = view(s, txn, t, tl);
  if (v == nullptr) {
    return GDEFSTOR_ERR_INVALID;
  }
  auto it = v->types.find(std::string(type, type_len));
  if (it == v->types.end()) {
    return GDEFSTOR_ERR_INVALID;
  }
  *out = static_cast<uint8_t *>(gcu_allocator_malloc(s->alloc,
      it->second.size() + 1));
  if (*out == nullptr) {
    return GDEFSTOR_ERR_OOM;
  }
  std::memcpy(*out, it->second.data(), it->second.size());
  *out_len = it->second.size();
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result s_type_store(void * ctx, void * txn,
    const GDEFSTOR_Type * decl, const uint8_t * text, size_t len) {
  (void)ctx;
  GDEFSTOR_FieldInfo info;
  std::memset(&info, 0, sizeof info);
  info.size = sizeof info;
  /* The declaration's name is the first thing the text says after the format;
   * a backend would generate tables here. This one keeps the text. */
  std::string body(reinterpret_cast<const char *>(text), len);
  size_t at = body.find("\"name\":\"");
  size_t end = at == std::string::npos ? at : body.find('"', at + 8);
  if (at == std::string::npos || end == std::string::npos || decl == nullptr) {
    return GDEFSTOR_ERR_INTERNAL;
  }
  static_cast<Txn *>(txn)->copy.types[body.substr(at + 8, end - at - 8)] = body;
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result s_entity_find(void * ctx, void * txn, const char * t,
    size_t tl, const char * pid, size_t pid_len,
    const GDEFSTOR_ModelVisitor * v) {
  Tenant * ten = view(static_cast<Scratch *>(ctx), txn, t, tl);
  if (ten == nullptr) {
    return GDEFSTOR_ERR_INVALID;
  }
  auto it = ten->pids.find(std::string(pid, pid_len));
  if (it == ten->pids.end()) {
    return GDEFSTOR_ERR_INVALID;
  }
  GDEFSTOR_ModelEntity m = lend(ten->ents[it->second - 1]);
  return v->entity(v->ctx, &m);
}

static GDEFSTOR_Result s_entity_insert(void * ctx, void * txn,
    const GDEFSTOR_ModelEntity * e, uint64_t * out_row) {
  (void)ctx;
  Tenant & t = static_cast<Txn *>(txn)->copy;
  Ent n;
  n.row = t.ents.size() + 1;
  n.type.assign(e->type, e->type_len);
  n.pid.assign(e->public_id, e->public_id_len);
  n.creator.assign(e->creator, e->creator_len);
  n.created = e->created_ms;
  t.ents.push_back(n);
  t.pids[n.pid] = n.row;
  *out_row = n.row;
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result s_state_append(void * ctx, void * txn, uint64_t row,
    const GDEFSTOR_ModelState * st) {
  (void)ctx;
  Tenant & t = static_cast<Txn *>(txn)->copy;
  if (row == 0 || row > t.ents.size()) {
    return GDEFSTOR_ERR_INTERNAL;
  }
  Ent & e = t.ents[row - 1];
  State s;
  s.seq = e.states.size() + 1;
  s.published = st->published;
  s.deleted = st->deleted;
  s.actor.assign(st->actor, st->actor_len);
  s.when = st->when_ms;
  e.states.push_back(s);
  e.published = s.published;
  e.deleted = s.deleted;
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result s_apply(void * ctx, void * txn,
    const GDEFSTOR_ModelApply * a) {
  (void)ctx;
  Txn * x = static_cast<Txn *>(txn);
  Tenant & t = x->copy;
  if (a->row == 0 || a->row > t.ents.size()) {
    return GDEFSTOR_ERR_INTERNAL;
  }
  Ent e = t.ents[a->row - 1];
  uint64_t n = a->revision->revision;
  for (size_t i = 0; i < a->close_count; i++) {
    const GDEFSTOR_ModelClose & c = a->closes[i];
    bool done = false;
    std::string lang(c.language, c.language_len);
    for (Ver & v : e.versions) {
      if (v.group == c.group && v.item == c.item && v.from == c.valid_from &&
          v.lang == lang) {
        if (v.to != 0) {
          return GDEFSTOR_ERR_INTERNAL; /* valid_to is written once */
        }
        v.to = n;
        done = true;
      }
    }
    if (!done) {
      return GDEFSTOR_ERR_INTERNAL;
    }
    for (size_t k = 0; k < e.current.size(); k++) {
      if (e.current[k].group == c.group && e.current[k].item == c.item &&
          e.current[k].lang == lang) {
        e.current.erase(e.current.begin() + static_cast<long>(k));
        break;
      }
    }
  }
  for (size_t i = 0; i < a->insert_count; i++) {
    const GDEFSTOR_ModelItem & m = a->inserts[i];
    Ver v;
    v.group = m.group;
    v.item = m.item;
    v.parent = m.parent;
    v.order = m.order;
    v.from = n;
    v.to = 0;
    v.lang.assign(m.language, m.language_len);
    v.srev = m.source_revision;
    for (size_t k = 0; k < m.value_count; k++) {
      v.vals.push_back(own(m.values[k]));
    }
    e.versions.push_back(v);
    e.current.push_back(v);
  }
  for (size_t i = 0; i < a->blind_count; i++) {
    const GDEFSTOR_ModelBlind & m = a->blinds[i];
    bool indexed = false;
    /* A blind row indexes a version this same apply writes. */
    for (size_t k = 0; k < a->insert_count; k++) {
      const GDEFSTOR_ModelItem & i = a->inserts[k];
      indexed |= i.item == m.item &&
          std::string(i.language, i.language_len) ==
              std::string(m.language, m.language_len);
    }
    if (!indexed || m.valid_from != n || m.mac == nullptr) {
      return GDEFSTOR_ERR_INTERNAL;
    }
    Blind b;
    b.item = m.item;
    b.from = m.valid_from;
    b.field = m.field;
    b.subject.assign(reinterpret_cast<const char *>(m.subject), m.subject_len);
    b.mac.assign(reinterpret_cast<const char *>(m.mac), GDEFSTOR_BLIND_MAC_BYTES);
    b.key_id = m.key_id;
    b.version = m.version;
    b.lang.assign(m.language, m.language_len);
    e.blinds.push_back(b);
  }
  if (x->seq == 0) {
    x->seq = t.commit_seq + 1;
    t.commit_seq = x->seq;
  }
  Rev r;
  r.revision = n;
  r.commit_seq = x->seq;
  r.who.assign(a->revision->who, a->revision->who_len);
  r.when = a->revision->when_ms;
  r.why.assign(a->revision->why, a->revision->why_len);
  r.langs.assign(a->revision->languages, a->revision->languages_len);
  r.schema.assign(a->revision->schema, a->revision->schema_len);
  e.revs.push_back(r);
  e.revision = n;
  e.last_item = a->last_item;
  if (a->source_language_len != 0) {
    if (!e.source.empty()) {
      return GDEFSTOR_ERR_INTERNAL; /* set once */
    }
    e.source.assign(a->source_language, a->source_language_len);
  }
  t.ents[a->row - 1] = e;
  return GDEFSTOR_OK;
}

/* An import's revision (model_backend.h): an apply that keeps the commit
 * sequence it is given and raises the tenant's to at least it. */
static GDEFSTOR_Result s_restore_revision(void * ctx, void * txn,
    const GDEFSTOR_ModelApply * a) {
  Txn * x = static_cast<Txn *>(txn);
  uint64_t seq = x->seq;
  uint64_t tenant_seq = x->copy.commit_seq;
  GDEFSTOR_Result rc = s_apply(ctx, txn, a);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  x->seq = seq;
  x->copy.ents[a->row - 1].revs.back().commit_seq = a->revision->commit_seq;
  x->copy.commit_seq = tenant_seq > a->revision->commit_seq
                           ? tenant_seq
                           : a->revision->commit_seq;
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result s_history(void * ctx, void * txn, const char * t,
    size_t tl, uint64_t row, const GDEFSTOR_ModelVisitor * v) {
  Tenant * ten = view(static_cast<Scratch *>(ctx), txn, t, tl);
  if (ten == nullptr || row == 0 || row > ten->ents.size()) {
    return GDEFSTOR_ERR_INVALID;
  }
  const Ent & e = ten->ents[row - 1];
  for (const Rev & r : e.revs) {
    GDEFSTOR_ModelRevision m;
    std::memset(&m, 0, sizeof m);
    m.revision = r.revision;
    m.commit_seq = r.commit_seq;
    m.who = r.who.data();
    m.who_len = r.who.size();
    m.when_ms = r.when;
    m.why = r.why.data();
    m.why_len = r.why.size();
    m.languages = r.langs.data();
    m.languages_len = r.langs.size();
    m.schema = r.schema.data();
    m.schema_len = (g_blank_stamps & BLANK_REVISIONS) ? 0 : r.schema.size();
    GDEFSTOR_Result rc = v->revision(v->ctx, row, &m);
    if (rc != GDEFSTOR_OK) {
      return rc;
    }
  }
  for (const State & s : e.states) {
    GDEFSTOR_ModelState m;
    std::memset(&m, 0, sizeof m);
    m.seq = s.seq;
    m.published = s.published;
    m.deleted = s.deleted;
    m.actor = s.actor.data();
    m.actor_len = s.actor.size();
    m.when_ms = s.when;
    GDEFSTOR_Result rc = v->state(v->ctx, row, &m);
    if (rc != GDEFSTOR_OK) {
      return rc;
    }
  }
  return GDEFSTOR_OK;
}

/* This backend has no `languages` member: the port reads the root items
 * through here, which is the fallback the header promises. */
static GDEFSTOR_Result s_items(void * ctx, void * txn, const char * t,
    size_t tl, uint64_t row, uint64_t as_of, const char * lang,
    size_t lang_len, const GDEFSTOR_ModelVisitor * v) {
  Tenant * ten = view(static_cast<Scratch *>(ctx), txn, t, tl);
  if (ten == nullptr || row == 0 || row > ten->ents.size()) {
    return GDEFSTOR_ERR_INVALID;
  }
  const Ent & e = ten->ents[row - 1];
  const std::vector<Ver> & from = as_of == 0 ? e.current : e.versions;
  std::string want(lang_len == 0 ? "" : std::string(lang, lang_len));
  for (const Ver & x : from) {
    if (as_of != 0 && !(x.from <= as_of && (x.to == 0 || x.to > as_of))) {
      continue;
    }
    /* The '' rows are every language's. */
    if (lang_len != 0 && !x.lang.empty() && x.lang != want) {
      continue;
    }
    GDEFSTOR_Result rc = visit_item(v, row, x);
    if (rc != GDEFSTOR_OK) {
      return rc;
    }
  }
  return visit_blinds(v, e, lang_len == 0 ? nullptr : &want);
}

static GDEFSTOR_Result s_draft_put(void * ctx, void * txn,
    const GDEFSTOR_ModelDraft * d) {
  (void)ctx;
  Draft x;
  x.type.assign(d->type, d->type_len);
  x.base = d->base_revision;
  x.json.assign(reinterpret_cast<const char *>(d->json), d->json_len);
  x.schema.assign(d->schema, d->schema_len);
  static_cast<Txn *>(txn)->copy.drafts[std::string(d->public_id,
      d->public_id_len)] = x;
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result s_draft_get(void * ctx, void * txn, const char * t,
    size_t tl, const char * pid, size_t pid_len,
    const GDEFSTOR_ModelVisitor * v) {
  Tenant * ten = view(static_cast<Scratch *>(ctx), txn, t, tl);
  if (ten == nullptr) {
    return GDEFSTOR_ERR_INVALID;
  }
  auto it = ten->drafts.find(std::string(pid, pid_len));
  if (it == ten->drafts.end()) {
    return GDEFSTOR_ERR_INVALID;
  }
  GDEFSTOR_ModelDraft m;
  std::memset(&m, 0, sizeof m);
  m.public_id = it->first.data();
  m.public_id_len = it->first.size();
  m.type = it->second.type.data();
  m.type_len = it->second.type.size();
  m.base_revision = it->second.base;
  m.json = reinterpret_cast<const uint8_t *>(it->second.json.data());
  m.json_len = it->second.json.size();
  m.schema = it->second.schema.data();
  m.schema_len = (g_blank_stamps & BLANK_DRAFTS) ? 0 : it->second.schema.size();
  return v->draft(v->ctx, &m);
}

static GDEFSTOR_Result s_draft_delete(void * ctx, void * txn,
    const char * pid, size_t pid_len) {
  (void)ctx;
  Tenant & t = static_cast<Txn *>(txn)->copy;
  return t.drafts.erase(std::string(pid, pid_len)) == 1 ? GDEFSTOR_OK
                                                       : GDEFSTOR_ERR_INVALID;
}

static GDEFSTOR_Result s_type_list(void * ctx, void * txn, const char * t,
    size_t tl, const GDEFSTOR_ModelVisitor * v) {
  Tenant * ten = view(static_cast<Scratch *>(ctx), txn, t, tl);
  if (ten == nullptr) {
    return GDEFSTOR_OK;
  }
  for (const auto & kv : ten->types) {
    GDEFSTOR_Result rc = v->type(v->ctx, kv.first.data(), kv.first.size(),
        reinterpret_cast<const uint8_t *>(kv.second.data()), kv.second.size());
    if (rc != GDEFSTOR_OK) {
      return rc;
    }
  }
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result s_reference_values(void * ctx, void * txn,
    const char * t, size_t tl, const GDEFSTOR_Type * type, size_t field,
    GDEFSTOR_ModelReferenceFn fn, void * fn_ctx) {
  Tenant * ten = view(static_cast<Scratch *>(ctx), txn, t, tl);
  GDEFSTOR_FieldInfo f;
  const char * name = nullptr;
  size_t name_len = 0;
  std::memset(&f, 0, sizeof f);
  f.size = sizeof f;
  if (gdefstor_type_name(type, &name, &name_len) != GDEFSTOR_OK ||
      gdefstor_type_field(type, field, &f) != GDEFSTOR_OK ||
      f.type != GDEFSTOR_FIELD_REFERENCE ||
      (f.flags & GDEFSTOR_FIELD_PERSONAL) != 0) {
    return GDEFSTOR_ERR_INVALID;
  }
  uint32_t group =
      (f.flags & GDEFSTOR_FIELD_MULTIPLE) != 0 ? f.group : f.in_group;
  for (size_t i = 0; ten != nullptr && i < ten->ents.size(); i++) {
    const Ent & e = ten->ents[i];
    if (e.type != std::string(name, name_len)) {
      continue;
    }
    for (const Ver & x : e.current) {
      if (x.group != group || f.column >= x.vals.size() ||
          x.vals[f.column].type != GDEFSTOR_FIELD_REFERENCE) {
        continue;
      }
      GDEFSTOR_ModelReference r;
      r.public_id = e.pid.data();
      r.public_id_len = e.pid.size();
      r.deleted = e.deleted;
      r.value = x.vals[f.column].bytes.data();
      r.value_len = x.vals[f.column].bytes.size();
      GDEFSTOR_Result rc = fn(fn_ctx, &r);
      if (rc != GDEFSTOR_OK) {
        return rc;
      }
    }
  }
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result s_draft_list(void * ctx, void * txn, const char * t,
    size_t tl, const char * type, size_t type_len,
    const GDEFSTOR_ModelVisitor * v) {
  Tenant * ten = view(static_cast<Scratch *>(ctx), txn, t, tl);
  if (ten == nullptr) {
    return GDEFSTOR_OK;
  }
  for (const auto & kv : ten->drafts) {
    if (kv.second.type != std::string(type, type_len)) {
      continue;
    }
    GDEFSTOR_Result rc = s_draft_get(ctx, txn, t, tl, kv.first.data(),
        kv.first.size(), v);
    if (rc != GDEFSTOR_OK) {
      return rc;
    }
  }
  return GDEFSTOR_OK;
}

struct ScanCtx {
  Tenant * tenant;
};

static GDEFSTOR_Result s_scan(void * ctx, const char * type, size_t type_len,
    const GDEFSTOR_ModelVisitor * v) {
  Tenant * t = static_cast<ScanCtx *>(ctx)->tenant;
  if (t == nullptr) {
    return GDEFSTOR_OK;
  }
  std::string want(type, type_len);
  /* Newest first: see the file comment. */
  for (size_t i = t->ents.size(); i > 0; i--) {
    const Ent & e = t->ents[i - 1];
    if (e.type != want) {
      continue;
    }
    GDEFSTOR_ModelEntity m = lend(e);
    GDEFSTOR_Result rc = v->entity(v->ctx, &m);
    for (size_t k = 0; rc == GDEFSTOR_OK && k < e.current.size(); k++) {
      rc = visit_item(v, e.row, e.current[k]);
    }
    if (rc == GDEFSTOR_OK) {
      rc = visit_blinds(v, e);
    }
    if (rc == GDEFSTOR_OK && v->revision != nullptr && !e.revs.empty()) {
      /* The newest revision, for META REVISION_WHO. */
      const Rev & r = e.revs.back();
      GDEFSTOR_ModelRevision m;
      std::memset(&m, 0, sizeof m);
      m.revision = r.revision;
      m.commit_seq = r.commit_seq;
      m.who = r.who.data();
      m.who_len = r.who.size();
      m.when_ms = r.when;
      m.why = r.why.data();
      m.why_len = r.why.size();
      m.languages = r.langs.data();
      m.languages_len = r.langs.size();
      m.schema = r.schema.data();
      m.schema_len = (g_blank_stamps & BLANK_REVISIONS) ? 0 : r.schema.size();
      rc = v->revision(v->ctx, e.row, &m);
    }
    if (rc != GDEFSTOR_OK) {
      return rc;
    }
  }
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result s_query(void * ctx, const char * t, size_t tl,
    const GDEFSTOR_ModelPlan * plan, GDEFSTOR_ModelHits * out) {
  ScanCtx sc;
  sc.tenant = view(static_cast<Scratch *>(ctx), nullptr, t, tl);
  return gdefstor_model_scan(plan, s_scan, &sc, out);
}

static GDEFSTOR_Result s_nested_query(void * ctx, const char * t, size_t tl,
    const GDEFSTOR_ModelNestedPlan * plan, GDEFSTOR_ModelNestedHits * out) {
  ScanCtx sc;
  sc.tenant = view(static_cast<Scratch *>(ctx), nullptr, t, tl);
  return gdefstor_model_nested_scan(plan, s_scan, &sc, out);
}

static GDEFSTOR_Result s_rebuild(void * ctx, void * txn) {
  (void)ctx;
  Tenant & t = static_cast<Txn *>(txn)->copy;
  derive(t);
  t.tags.clear();
  for (const Ent & e : t.ents) {
    if (e.revision == 0) {
      continue;
    }
    t.tags[{e.type, e.source}].second = 1;
    for (const Rev & r : e.revs) {
      size_t at = 0;
      while (at < r.langs.size()) {
        size_t end = r.langs.find(',', at);
        end = end == std::string::npos ? r.langs.size() : end;
        std::string tag = r.langs.substr(at, end - at);
        if (tag != e.source) {
          t.tags[{e.type, tag}].first = 1;
        }
        at = end + 1;
      }
    }
  }
  return GDEFSTOR_OK;
}

static GDEFSTOR_ModelCopy lend_copy(const CopyE & c) {
  GDEFSTOR_ModelCopy m;
  std::memset(&m, 0, sizeof m);
  m.type = c.type.data();
  m.type_len = c.type.size();
  m.number = c.number;
  m.chain = c.chain.data();
  m.chain_len = c.chain.size();
  m.fields = c.fields.data();
  m.fields_len = c.fields.size();
  m.cursor = c.cursor;
  m.ready = c.ready;
  m.dropped = c.dropped;
  return m;
}

static GDEFSTOR_Result s_copy_load(void * ctx, void * txn, const char * t,
    size_t tl, const char * type, size_t type_len,
    const GDEFSTOR_ModelCopyVisitor * v) {
  Tenant * ten = view(static_cast<Scratch *>(ctx), txn, t, tl);
  std::string only(type_len == 0 ? "" : type, type_len);
  GDEFSTOR_Result rc = GDEFSTOR_OK;
  if (ten == nullptr) {
    return GDEFSTOR_OK;
  }
  for (const std::string & w : ten->wanted) {
    rc = rc != GDEFSTOR_OK ? rc : v->wanted(v->ctx, w.data(), w.size());
  }
  for (const auto & kv : ten->tags) {
    GDEFSTOR_ModelCopyTag tag;
    if (rc != GDEFSTOR_OK || (!only.empty() && kv.first.first != only)) {
      continue;
    }
    std::memset(&tag, 0, sizeof tag);
    tag.language = kv.first.second.data();
    tag.language_len = kv.first.second.size();
    tag.translated = kv.second.first;
    tag.source = kv.second.second;
    rc = v->tag(v->ctx, kv.first.first.data(), kv.first.first.size(), &tag);
  }
  for (const CopyE & c : ten->copies) {
    if (rc != GDEFSTOR_OK || (!only.empty() && c.type != only)) {
      continue;
    }
    GDEFSTOR_ModelCopy m = lend_copy(c);
    rc = v->copy(v->ctx, &m);
  }
  return rc;
}

static GDEFSTOR_Result s_copy_want(void * ctx, void * txn,
    const GDEFSTOR_ModelText * chains, size_t count) {
  (void)ctx;
  Tenant & t = static_cast<Txn *>(txn)->copy;
  t.wanted.clear();
  for (size_t i = 0; i < count; i++) {
    t.wanted.emplace_back(chains[i].text, chains[i].len);
  }
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result s_copy_tag(void * ctx, void * txn, const char * type,
    size_t type_len, const GDEFSTOR_ModelCopyTag * tag) {
  (void)ctx;
  Tenant & t = static_cast<Txn *>(txn)->copy;
  std::pair<int, int> & f = t.tags[{std::string(type, type_len),
      std::string(tag->language, tag->language_len)}];
  f.first |= tag->translated;
  f.second |= tag->source;
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result s_copy_number(void * ctx, void * txn, uint64_t * out) {
  (void)ctx;
  *out = ++static_cast<Txn *>(txn)->copy.last_copy;
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result s_copy_put(void * ctx, void * txn,
    const GDEFSTOR_ModelCopy * m) {
  (void)ctx;
  Tenant & t = static_cast<Txn *>(txn)->copy;
  std::string type(m->type, m->type_len);
  for (CopyE & c : t.copies) {
    if (c.number == m->number && c.type == type) {
      c.cursor = m->cursor;
      c.ready = m->ready;
      c.dropped = m->dropped;
      return GDEFSTOR_OK;
    }
  }
  CopyE c;
  c.type = type;
  c.number = m->number;
  c.chain.assign(m->chain, m->chain_len);
  c.fields.assign(m->fields, m->fields_len);
  c.cursor = m->cursor;
  c.ready = m->ready;
  c.dropped = m->dropped;
  t.copies.push_back(c);
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result s_copy_remove(void * ctx, void * txn, const char * type,
    size_t type_len, uint64_t number) {
  (void)ctx;
  Tenant & t = static_cast<Txn *>(txn)->copy;
  for (size_t i = 0; i < t.copies.size(); i++) {
    if (t.copies[i].number == number &&
        t.copies[i].type == std::string(type, type_len)) {
      t.copies.erase(t.copies.begin() + static_cast<long>(i));
      break;
    }
  }
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result s_copy_records(void * ctx, void * txn,
    const char * type, size_t type_len, uint64_t after, size_t max,
    const GDEFSTOR_ModelVisitor * v) {
  (void)ctx;
  Tenant & t = static_cast<Txn *>(txn)->copy;
  size_t n = 0;
  for (const Ent & e : t.ents) {
    if (e.row <= after || e.revision == 0 ||
        e.type != std::string(type, type_len) || n == max) {
      continue;
    }
    GDEFSTOR_ModelEntity m = lend(e);
    GDEFSTOR_Result rc = v->entity(v->ctx, &m);
    if (rc != GDEFSTOR_OK) {
      return rc;
    }
    n++;
  }
  return GDEFSTOR_OK;
}

static void drop_crows(Ent & e, const uint64_t * numbers, size_t count) {
  std::vector<CRow> kept;
  for (const CRow & r : e.crows) {
    bool gone = false;
    for (size_t i = 0; i < count; i++) {
      gone = gone || numbers[i] == r.number;
    }
    if (!gone) {
      kept.push_back(r);
    }
  }
  e.crows = kept;
}

static GDEFSTOR_Result s_copy_write(void * ctx, void * txn,
    const GDEFSTOR_Type * type, uint64_t row, const uint64_t * numbers,
    size_t number_count, const GDEFSTOR_ModelCopyRow * rows,
    size_t row_count) {
  (void)ctx;
  (void)type;
  Tenant & t = static_cast<Txn *>(txn)->copy;
  if (row == 0 || row > t.ents.size()) {
    return GDEFSTOR_ERR_INTERNAL;
  }
  Ent & e = t.ents[row - 1];
  drop_crows(e, numbers, number_count);
  for (size_t i = 0; i < row_count; i++) {
    CRow r;
    r.number = rows[i].number;
    r.group = rows[i].group;
    r.item = rows[i].item;
    for (size_t k = 0; k < rows[i].value_count; k++) {
      r.vals.push_back(own(rows[i].values[k]));
    }
    e.crows.push_back(r);
  }
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result s_copy_purge(void * ctx, void * txn,
    const GDEFSTOR_Type * type, uint64_t number, size_t max,
    size_t * out_purged, int * out_more) {
  (void)ctx;
  (void)type;
  Tenant & t = static_cast<Txn *>(txn)->copy;
  *out_purged = 0;
  *out_more = 0;
  for (Ent & e : t.ents) {
    bool has = false;
    for (const CRow & r : e.crows) {
      has = has || r.number == number;
    }
    if (!has) {
      continue;
    }
    if (*out_purged == max) {
      *out_more = 1;
      break;
    }
    drop_crows(e, &number, 1);
    *out_purged += 1;
  }
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result s_dump_system(Tenant * ten,
    const GDEFSTOR_ModelVisitor * v);

static GDEFSTOR_Result s_dump(void * ctx, const char * t, size_t tl, int which,
    const GDEFSTOR_ModelVisitor * v) {
  Tenant * ten = view(static_cast<Scratch *>(ctx), nullptr, t, tl);
  GDEFSTOR_Result rc = GDEFSTOR_OK;
  if (ten == nullptr) {
    return GDEFSTOR_OK;
  }
  if (which == GDEFSTOR_MODEL_COPIES) {
    for (const CopyE & c : ten->copies) {
      if (c.dropped) {
        continue;
      }
      GDEFSTOR_ModelCopy m = lend_copy(c);
      rc = v->copy(v->ctx, &m);
      for (const Ent & e : ten->ents) {
        for (const CRow & r : e.crows) {
          if (rc != GDEFSTOR_OK || r.number != c.number || e.type != c.type) {
            continue;
          }
          std::vector<GDEFSTOR_Value> vals = lend(r.vals);
          GDEFSTOR_ModelCopyRow row;
          std::memset(&row, 0, sizeof row);
          row.number = r.number;
          row.group = r.group;
          row.item = r.item;
          row.values = vals.empty() ? nullptr : vals.data();
          row.value_count = vals.size();
          rc = v->copy_row(v->ctx, &m, e.row, &row);
        }
      }
      if (rc != GDEFSTOR_OK) {
        return rc;
      }
    }
    return GDEFSTOR_OK;
  }
  if (which == GDEFSTOR_MODEL_TRUTH) {
    rc = s_dump_system(ten, v);
    if (rc != GDEFSTOR_OK) {
      return rc;
    }
    for (const auto & kv : ten->types) {
      rc = v->type(v->ctx, kv.first.data(), kv.first.size(),
          reinterpret_cast<const uint8_t *>(kv.second.data()), kv.second.size());
      if (rc != GDEFSTOR_OK) {
        return rc;
      }
    }
    for (const auto & kv : ten->drafts) {
      GDEFSTOR_ModelDraft m;
      std::memset(&m, 0, sizeof m);
      m.public_id = kv.first.data();
      m.public_id_len = kv.first.size();
      m.type = kv.second.type.data();
      m.type_len = kv.second.type.size();
      m.base_revision = kv.second.base;
      m.json = reinterpret_cast<const uint8_t *>(kv.second.json.data());
      m.json_len = kv.second.json.size();
      m.schema = kv.second.schema.data();
      m.schema_len = (g_blank_stamps & BLANK_DRAFTS) ? 0 : kv.second.schema.size();
      rc = v->draft(v->ctx, &m);
      if (rc != GDEFSTOR_OK) {
        return rc;
      }
    }
  }
  for (const Ent & e : ten->ents) {
    GDEFSTOR_ModelEntity m = lend(e);
    rc = v->entity(v->ctx, &m);
    if (rc != GDEFSTOR_OK) {
      return rc;
    }
    if (which == GDEFSTOR_MODEL_TRUTH) {
      rc = s_history(ctx, nullptr, t, tl, e.row, v);
      for (size_t k = 0; rc == GDEFSTOR_OK && k < e.versions.size(); k++) {
        rc = visit_item(v, e.row, e.versions[k]);
      }
      if (rc == GDEFSTOR_OK) {
        rc = visit_blinds(v, e);
      }
    } else {
      for (size_t k = 0; rc == GDEFSTOR_OK && k < e.current.size(); k++) {
        rc = visit_item(v, e.row, e.current[k]);
      }
    }
    if (rc != GDEFSTOR_OK) {
      return rc;
    }
  }
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result s_blind_history(void * ctx, const char * t, size_t tl,
    const GDEFSTOR_Type * type, size_t field, const uint8_t * mac,
    GDEFSTOR_ModelBlindFn fn, void * fn_ctx) {
  Tenant * ten = view(static_cast<Scratch *>(ctx), nullptr, t, tl);
  const char * name = nullptr;
  size_t name_len = 0;
  GDEFSTOR_FieldInfo f;
  std::memset(&f, 0, sizeof f);
  f.size = sizeof f;
  if (gdefstor_type_name(type, &name, &name_len) != GDEFSTOR_OK ||
      gdefstor_type_field(type, field, &f) != GDEFSTOR_OK) {
    return GDEFSTOR_ERR_INVALID;
  }
  if (ten == nullptr) {
    return GDEFSTOR_OK;
  }
  std::string want(name, name_len);
  std::string m(reinterpret_cast<const char *>(mac), GDEFSTOR_BLIND_MAC_BYTES);
  for (const Ent & e : ten->ents) {
    if (e.type != want) {
      continue;
    }
    for (const Blind & b : e.blinds) {
      if (b.field != f.id || b.mac != m) {
        continue;
      }
      uint64_t to = UINT64_MAX;
      for (const Ver & x : e.versions) {
        if (x.item == b.item && x.from == b.from) {
          to = x.to;
        }
      }
      if (to == UINT64_MAX) {
        return GDEFSTOR_ERR_CORRUPT; /* a blind row with no version */
      }
      GDEFSTOR_ModelBlindHit h;
      std::memset(&h, 0, sizeof h);
      h.row = e.row;
      h.public_id = e.pid.data();
      h.public_id_len = e.pid.size();
      h.item = b.item;
      h.valid_from = b.from;
      h.valid_to = to;
      h.subject = reinterpret_cast<const uint8_t *>(b.subject.data());
      h.subject_len = b.subject.size();
      h.key_id = b.key_id;
      h.version = b.version;
      h.language = b.lang.data();
      h.language_len = b.lang.size();
      h.source_language = e.source.data();
      h.source_language_len = e.source.size();
      GDEFSTOR_Result rc = fn(fn_ctx, &h);
      if (rc != GDEFSTOR_OK) {
        return rc;
      }
    }
  }
  return GDEFSTOR_OK;
}

/* Every version's subject columns: a personal value is the one kind that
 * carries a subject. */
static GDEFSTOR_Result s_subject_lookup(void * ctx, const char * t, size_t tl,
    const uint8_t * subject, size_t subject_len, GDEFSTOR_ModelSubjectFn fn,
    void * fn_ctx) {
  Tenant * ten = view(static_cast<Scratch *>(ctx), nullptr, t, tl);
  if (ten == nullptr) {
    return GDEFSTOR_OK;
  }
  std::string want(reinterpret_cast<const char *>(subject), subject_len);
  for (const Ent & e : ten->ents) {
    for (const Ver & x : e.versions) {
      for (size_t k = 0; k < x.vals.size(); k++) {
        if (x.vals[k].type == 0 || x.vals[k].subject != want) {
          continue;
        }
        GDEFSTOR_ModelSubjectHit h;
        std::memset(&h, 0, sizeof h);
        h.type = e.type.data();
        h.type_len = e.type.size();
        h.row = e.row;
        h.public_id = e.pid.data();
        h.public_id_len = e.pid.size();
        h.group = x.group;
        h.column = static_cast<uint32_t>(k);
        h.item = x.item;
        h.valid_from = x.from;
        h.valid_to = x.to;
        h.language = x.lang.data();
        h.language_len = x.lang.size();
        h.source_language = e.source.data();
        h.source_language_len = e.source.size();
        GDEFSTOR_Result rc = fn(fn_ctx, &h);
        if (rc != GDEFSTOR_OK) {
          return rc;
        }
      }
    }
  }
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result s_blind_delete(void * ctx, void * txn,
    const uint8_t * subject, size_t subject_len) {
  (void)ctx;
  Tenant & t = static_cast<Txn *>(txn)->copy;
  std::string want(reinterpret_cast<const char *>(subject), subject_len);
  for (Ent & e : t.ents) {
    std::vector<Blind> kept;
    for (const Blind & b : e.blinds) {
      if (b.subject != want) {
        kept.push_back(b);
      }
    }
    e.blinds = kept;
  }
  return GDEFSTOR_OK;
}

/* One blind row put back for a version the port found, replacing the row of
 * the same item, valid_from and field. */
static GDEFSTOR_Result s_blind_put(void * ctx, void * txn,
    const GDEFSTOR_Type * type, uint64_t row, const GDEFSTOR_ModelBlind * m) {
  (void)ctx;
  (void)type;
  Tenant & t = static_cast<Txn *>(txn)->copy;
  if (row == 0 || row > t.ents.size() || m->mac == nullptr) {
    return GDEFSTOR_ERR_INTERNAL;
  }
  Ent & e = t.ents[row - 1];
  std::vector<Blind> kept;
  for (const Blind & b : e.blinds) {
    if (!(b.item == m->item && b.from == m->valid_from && b.field == m->field &&
            b.lang == std::string(m->language, m->language_len))) {
      kept.push_back(b);
    }
  }
  Blind b;
  b.item = m->item;
  b.from = m->valid_from;
  b.field = m->field;
  b.subject.assign(reinterpret_cast<const char *>(m->subject), m->subject_len);
  b.mac.assign(reinterpret_cast<const char *>(m->mac), GDEFSTOR_BLIND_MAC_BYTES);
  b.key_id = m->key_id;
  b.version = m->version;
  b.lang.assign(m->language, m->language_len);
  kept.push_back(b);
  e.blinds = kept;
  return GDEFSTOR_OK;
}

/* ---- records, counters and the outbox ---------------------------------- */

static GDEFSTOR_Result visit_record(const GDEFSTOR_ModelVisitor * v,
    const std::string & ns, const std::string & key, const Rec & rec) {
  const std::string & b = rec.bytes;
  GDEFSTOR_ModelRecord r;
  std::memset(&r, 0, sizeof r);
  r.ns = ns.data();
  r.ns_len = ns.size();
  r.key = key.data();
  r.key_len = key.size();
  r.bytes = b.empty() ? nullptr : reinterpret_cast<const uint8_t *>(b.data());
  r.len = b.size();
  r.schema = rec.schema.data();
  r.schema_len = (g_blank_stamps & BLANK_RECORDS) ? 0 : rec.schema.size();
  return v->record(v->ctx, &r);
}

static GDEFSTOR_Result visit_outbox(const GDEFSTOR_ModelVisitor * v,
    const std::string & stream, uint64_t seq, const Ob & o) {
  GDEFSTOR_ModelOutbox m;
  std::memset(&m, 0, sizeof m);
  m.stream = stream.data();
  m.stream_len = stream.size();
  m.seq = seq;
  m.public_id = o.pid.data();
  m.public_id_len = o.pid.size();
  m.format = o.format.data();
  m.format_len = o.format.size();
  m.payload = o.payload.empty() ? nullptr
                                : reinterpret_cast<const uint8_t *>(o.payload.data());
  m.payload_len = o.payload.size();
  m.lease_until_ms = o.until;
  m.failures = o.fails;
  m.parked = o.parked;
  return v->outbox(v->ctx, &m);
}

static GDEFSTOR_Result s_record_put(void * ctx, void * txn,
    const GDEFSTOR_ModelRecord * r) {
  (void)ctx;
  Tenant & t = static_cast<Txn *>(txn)->copy;
  Rec rec;
  rec.bytes.assign(reinterpret_cast<const char *>(r->bytes), r->len);
  rec.schema.assign(r->schema, r->schema_len);
  t.recs[std::string(r->ns, r->ns_len)][std::string(r->key, r->key_len)] = rec;
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result s_record_delete(void * ctx, void * txn, const char * ns,
    size_t ns_len, const char * key, size_t key_len, int * out) {
  (void)ctx;
  Tenant & t = static_cast<Txn *>(txn)->copy;
  auto it = t.recs.find(std::string(ns, ns_len));
  *out = it != t.recs.end() && it->second.erase(std::string(key, key_len)) == 1;
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result s_record_get(void * ctx, void * txn, const char * tn,
    size_t tl, const char * ns, size_t ns_len, const char * key,
    size_t key_len, const GDEFSTOR_ModelVisitor * v) {
  Tenant * t = view(static_cast<Scratch *>(ctx), txn, tn, tl);
  if (t == nullptr) {
    return GDEFSTOR_OK;
  }
  auto it = t->recs.find(std::string(ns, ns_len));
  if (it == t->recs.end()) {
    return GDEFSTOR_OK;
  }
  auto k = it->second.find(std::string(key, key_len));
  if (k == it->second.end()) {
    return GDEFSTOR_OK;
  }
  return visit_record(v, it->first, k->first, k->second);
}

static GDEFSTOR_Result s_record_list(void * ctx, const char * tn, size_t tl,
    const char * ns, size_t ns_len, const char * prefix, size_t prefix_len,
    uint64_t offset, size_t limit, const GDEFSTOR_ModelVisitor * v) {
  Tenant * t = view(static_cast<Scratch *>(ctx), nullptr, tn, tl);
  if (t == nullptr) {
    return GDEFSTOR_OK;
  }
  auto it = t->recs.find(std::string(ns, ns_len));
  if (it == t->recs.end()) {
    return GDEFSTOR_OK;
  }
  std::string p(prefix == nullptr ? "" : prefix, prefix_len);
  uint64_t skipped = 0;
  size_t given = 0;
  for (auto k = it->second.lower_bound(p);
       k != it->second.end() && k->first.compare(0, p.size(), p) == 0 &&
       given < limit;
       ++k) {
    if (skipped < offset) {
      skipped++;
      continue;
    }
    GDEFSTOR_Result rc = visit_record(v, it->first, k->first, k->second);
    if (rc != GDEFSTOR_OK) {
      return rc;
    }
    given++;
  }
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result s_counter_next(void * ctx, void * txn, int kind,
    const char * name, size_t name_len, uint64_t * out) {
  Scratch * s = static_cast<Scratch *>(ctx);
  Txn * x = static_cast<Txn *>(txn);
  std::string n(name, name_len);
  uint64_t cur = x->copy.counters[std::make_pair(kind, n)];
  uint64_t fl = kind == GDEFSTOR_MODEL_COUNTER ? s->floors[x->tenant][n] : 0;
  uint64_t base = cur > fl ? cur : fl;
  if (base >= static_cast<uint64_t>(INT64_MAX)) {
    return GDEFSTOR_ERR_LIMIT;
  }
  x->copy.counters[std::make_pair(kind, n)] = base + 1;
  if (kind == GDEFSTOR_MODEL_COUNTER) {
    s->floors[x->tenant][n] = base + 1;
  }
  *out = base + 1;
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result s_counter_get(void * ctx, const char * tn, size_t tl,
    int kind, const char * name, size_t name_len, uint64_t * out) {
  Tenant * t = view(static_cast<Scratch *>(ctx), nullptr, tn, tl);
  *out = 0;
  if (t != nullptr) {
    auto it = t->counters.find(std::make_pair(kind, std::string(name, name_len)));
    *out = it == t->counters.end() ? 0 : it->second;
  }
  return GDEFSTOR_OK;
}

static Ob * find_ob(Tenant & t, const char * pid, size_t len) {
  for (auto & kv : t.outbox) {
    if (kv.second.pid == std::string(pid, len)) {
      return &kv.second;
    }
  }
  return nullptr;
}

static GDEFSTOR_Result s_outbox_insert(void * ctx, void * txn,
    const GDEFSTOR_ModelOutbox * o) {
  (void)ctx;
  Tenant & t = static_cast<Txn *>(txn)->copy;
  if (find_ob(t, o->public_id, o->public_id_len) != nullptr) {
    return GDEFSTOR_ERR_INVALID;
  }
  Ob b;
  b.pid.assign(o->public_id, o->public_id_len);
  b.format.assign(o->format, o->format_len);
  b.payload.assign(reinterpret_cast<const char *>(o->payload), o->payload_len);
  t.outbox[std::make_pair(std::string(o->stream, o->stream_len), o->seq)] = b;
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result s_restore_counter(void * ctx, void * txn, int kind,
    const char * name, size_t name_len, uint64_t value) {
  (void)ctx;
  static_cast<Txn *>(txn)->copy.counters[std::make_pair(kind,
      std::string(name, name_len))] = value;
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result s_restore_outbox(void * ctx, void * txn,
    const GDEFSTOR_ModelOutbox * o) {
  GDEFSTOR_Result rc = s_outbox_insert(ctx, txn, o);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  Tenant & t = static_cast<Txn *>(txn)->copy;
  Ob & b = t.outbox[std::make_pair(std::string(o->stream, o->stream_len),
      o->seq)];
  b.until = o->lease_until_ms;
  b.fails = o->failures;
  b.parked = o->parked != 0;
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result s_outbox_claim(void * ctx, void * txn,
    const char * stream, size_t stream_len, int64_t now, int64_t until,
    size_t max, const GDEFSTOR_ModelVisitor * v) {
  (void)ctx;
  Tenant & t = static_cast<Txn *>(txn)->copy;
  std::string st(stream, stream_len);
  for (const auto & kv : t.outbox) {
    if (kv.first.first == st && !kv.second.parked && kv.second.until > now) {
      return GDEFSTOR_OK; /* a live claim holds the stream */
    }
  }
  size_t n = 0;
  for (auto & kv : t.outbox) {
    if (kv.first.first != st || kv.second.parked) {
      continue;
    }
    if (n == max) {
      break;
    }
    kv.second.until = until;
    GDEFSTOR_Result rc = visit_outbox(v, kv.first.first, kv.first.second,
        kv.second);
    if (rc != GDEFSTOR_OK) {
      return rc;
    }
    n++;
  }
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result s_outbox_delete(void * ctx, void * txn, const char * pid,
    size_t pid_len, int * out) {
  (void)ctx;
  Tenant & t = static_cast<Txn *>(txn)->copy;
  *out = 0;
  for (auto it = t.outbox.begin(); it != t.outbox.end(); ++it) {
    if (it->second.pid == std::string(pid, pid_len)) {
      if (!it->second.parked) {
        t.outbox.erase(it);
        *out = 1;
      }
      break;
    }
  }
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result s_outbox_fail(void * ctx, void * txn, const char * pid,
    size_t pid_len, int64_t now, uint32_t park_at, int * found, int * parked) {
  (void)ctx;
  Ob * o = find_ob(static_cast<Txn *>(txn)->copy, pid, pid_len);
  *found = o != nullptr;
  *parked = 0;
  if (o == nullptr) {
    return GDEFSTOR_OK;
  }
  if (!o->parked) {
    o->fails += 1;
    if (o->fails >= park_at) {
      o->parked = 1;
      o->until = 0;
    } else {
      o->until = now;
    }
  }
  *parked = o->parked;
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result s_outbox_parked(void * ctx, const char * tn, size_t tl,
    const char * stream, size_t stream_len, uint64_t * out) {
  Tenant * t = view(static_cast<Scratch *>(ctx), nullptr, tn, tl);
  *out = 0;
  if (t == nullptr) {
    return GDEFSTOR_OK;
  }
  for (const auto & kv : t->outbox) {
    if (kv.second.parked && (stream_len == 0 ||
                                kv.first.first == std::string(stream, stream_len))) {
      *out += 1;
    }
  }
  return GDEFSTOR_OK;
}

static GDEFSTOR_Result s_dump_system(Tenant * ten, const GDEFSTOR_ModelVisitor * v) {
  GDEFSTOR_Result rc = GDEFSTOR_OK;
  if (v->record != nullptr) {
    for (const auto & ns : ten->recs) {
      for (const auto & kv : ns.second) {
        rc = visit_record(v, ns.first, kv.first, kv.second);
        if (rc != GDEFSTOR_OK) {
          return rc;
        }
      }
    }
  }
  if (v->counter != nullptr) {
    for (const auto & kv : ten->counters) {
      rc = v->counter(v->ctx, kv.first.first, kv.first.second.data(),
          kv.first.second.size(), kv.second);
      if (rc != GDEFSTOR_OK) {
        return rc;
      }
    }
  }
  if (v->outbox != nullptr) {
    for (const auto & kv : ten->outbox) {
      rc = visit_outbox(v, kv.first.first, kv.first.second, kv.second);
      if (rc != GDEFSTOR_OK) {
        return rc;
      }
    }
  }
  return rc;
}

} /* extern "C" */

} /* namespace */

extern "C" GDEFSTOR_Result ModelOpen(GDEFSTOR_Store ** out,
    const GDEFSTOR_Allocator * alloc);
extern "C" void ModelClose(GDEFSTOR_Store * store);

/* The backend of a scratch store, owning a new Scratch. */
static void ScratchBackend(const GDEFSTOR_Allocator * alloc,
    GDEFSTOR_ModelBackend * out_mb) {
  GDEFSTOR_ModelBackend & mb = *out_mb;
  Scratch * s = new Scratch();
  s->alloc = alloc == nullptr ? gdefstor_allocator_default() : alloc;
  std::memset(&mb, 0, sizeof mb);
  mb.size = sizeof mb;
  mb.ctx = s;
  mb.destroy = s_destroy;
  mb.begin = s_begin;
  mb.commit = s_commit;
  mb.abort = s_abort;
  mb.type_load = s_type_load;
  mb.type_store = s_type_store;
  mb.entity_find = s_entity_find;
  mb.entity_insert = s_entity_insert;
  mb.state_append = s_state_append;
  mb.apply = s_apply;
  mb.history = s_history;
  mb.items = s_items;
  mb.draft_put = s_draft_put;
  mb.draft_get = s_draft_get;
  mb.draft_delete = s_draft_delete;
  mb.type_list = s_type_list;
  mb.reference_values = s_reference_values;
  mb.draft_list = s_draft_list;
  mb.query = s_query;
  mb.nested_ctx = mb.ctx;
  mb.nested_query = s_nested_query;
  mb.rebuild = s_rebuild;
  mb.dump = s_dump;
  mb.blind_ctx = s;
  mb.blind_history = s_blind_history;
  mb.subject_lookup = s_subject_lookup;
  mb.blind_delete = s_blind_delete;
  mb.sys_ctx = s;
  mb.record_put = s_record_put;
  mb.record_delete = s_record_delete;
  mb.record_get = s_record_get;
  mb.record_list = s_record_list;
  mb.counter_next = s_counter_next;
  mb.counter_get = s_counter_get;
  mb.outbox_insert = s_outbox_insert;
  mb.outbox_claim = s_outbox_claim;
  mb.outbox_delete = s_outbox_delete;
  mb.outbox_fail = s_outbox_fail;
  mb.outbox_parked = s_outbox_parked;
  mb.restore_ctx = s;
  mb.restore_revision = s_restore_revision;
  mb.restore_counter = s_restore_counter;
  mb.restore_outbox = s_restore_outbox;
  mb.blind_put = s_blind_put;
  mb.copy_ctx = s;
  mb.copy_load = s_copy_load;
  mb.copy_want = s_copy_want;
  mb.copy_tag = s_copy_tag;
  mb.copy_number = s_copy_number;
  mb.copy_put = s_copy_put;
  mb.copy_remove = s_copy_remove;
  mb.copy_records = s_copy_records;
  mb.copy_write = s_copy_write;
  mb.copy_purge = s_copy_purge;
}

void (*ModelBackendHook)(GDEFSTOR_ModelBackend *) = nullptr;

GDEFSTOR_Result ModelOpen(GDEFSTOR_Store ** out,
    const GDEFSTOR_Allocator * alloc) {
  GDEFSTOR_ModelBackend mb;
  ScratchBackend(alloc, &mb);
  if (ModelBackendHook != nullptr) {
    ModelBackendHook(&mb);
  }
  GDEFSTOR_Result rc = gdefstor_store_open(&mb, alloc, nullptr, out);
  if (rc != GDEFSTOR_OK) {
    mb.destroy(mb.ctx);
  }
  return rc;
}

void ModelClose(GDEFSTOR_Store * store) {
  gdefstor_store_destroy(store);
}

#include "model.inc"

namespace model_conformance {

/* A backend that gives up a revision, a draft or a record with an empty schema
 * stamp is corrupt, wherever the row is read: every row is written with a
 * stamp (model.h), so no store holds one without. */
class ModelBackendStamp : public ModelSnapshot {
 public:
  void TearDown() override {
    g_blank_stamps = 0;
    ModelSnapshot::TearDown();
  }
};

TEST_F(ModelBackendStamp, AnEmptyRevisionStampIsCorrupt) {
  ASSERT_EQ(GDEFSTOR_OK, PopulateStamped(store));
  EXPECT_EQ("blog/1 blog/2 blog/12", RevisionStamps(store, "p1"));
  g_blank_stamps = BLANK_REVISIONS;
  GDEFSTOR_History * h = nullptr;
  EXPECT_EQ(GDEFSTOR_ERR_CORRUPT, gdefstor_entity_history(store, kTenant, 2,
      "p1", 2, nullptr, 0, &h));
  EXPECT_EQ(nullptr, h);
  uint8_t * zip = nullptr;
  size_t len = 0;
  EXPECT_EQ(GDEFSTOR_ERR_CORRUPT, gdefstor_snapshot_export_at(store, kTenant,
      2, nullptr, 1234, &zip, &len));
  EXPECT_EQ(nullptr, zip);
}

TEST_F(ModelBackendStamp, AnEmptyDraftStampIsCorrupt) {
  ASSERT_EQ(GDEFSTOR_OK, PopulateStamped(store));
  EXPECT_EQ("blog/2", DraftStamp(store, "p1"));
  g_blank_stamps = BLANK_DRAFTS;
  GDEFSTOR_Draft * d = nullptr;
  EXPECT_EQ(GDEFSTOR_ERR_CORRUPT, gdefstor_draft_get(store, kTenant, 2, "p1",
      2, &d));
  EXPECT_EQ(nullptr, d);
  EXPECT_EQ(GDEFSTOR_ERR_CORRUPT, snapshot_fixture::InWrite(store, kTenant,
      [](GDEFSTOR_Write * w) {
    GDEFSTOR_RevisionMeta m = snapshot_fixture::Meta("u1", 2000);
    return gdefstor_draft_apply(w, "p1", 2, &m, nullptr);
  }));
  uint8_t * zip = nullptr;
  size_t len = 0;
  EXPECT_EQ(GDEFSTOR_ERR_CORRUPT, gdefstor_snapshot_export_at(store, kTenant,
      2, nullptr, 1234, &zip, &len));
  EXPECT_EQ(nullptr, zip);
}

TEST_F(ModelBackendStamp, AnEmptyRecordStampIsCorrupt) {
  ASSERT_EQ(GDEFSTOR_OK, PopulateStamped(store));
  EXPECT_EQ("core/1", RecordStamp(store, "core.x", "k"));
  g_blank_stamps = BLANK_RECORDS;
  int found = 0;
  uint8_t * bytes = nullptr;
  size_t len = 0;
  char stamp[GDEFSTOR_SCHEMA_MAX_BYTES + 1];
  size_t stamp_len = 0;
  EXPECT_EQ(GDEFSTOR_ERR_CORRUPT, gdefstor_record_get(store, kTenant, 2,
      "core.x", 6, "k", 1, &found, &bytes, &len, stamp, &stamp_len));
  GDEFSTOR_RecordList * l = nullptr;
  EXPECT_EQ(GDEFSTOR_ERR_CORRUPT, gdefstor_record_list(store, kTenant, 2,
      "core.x", 6, nullptr, 0, 0, 10, &l));
  EXPECT_EQ(nullptr, l);
  uint8_t * zip = nullptr;
  EXPECT_EQ(GDEFSTOR_ERR_CORRUPT, gdefstor_snapshot_export_at(store, kTenant,
      2, nullptr, 1234, &zip, &len));
  EXPECT_EQ(nullptr, zip);
}

/* The reference engine compiles no statement. */
const int kNestedSweepLimited = 0;
#include "nested.inc"

/* ---- a backend that keeps no saved language copies ----------------------- */

namespace model_conformance {
namespace {

void WithoutCopies(GDEFSTOR_ModelBackend * mb) {
  mb->copy_ctx = nullptr;
  mb->copy_load = nullptr;
  mb->copy_want = nullptr;
  mb->copy_tag = nullptr;
  mb->copy_number = nullptr;
  mb->copy_put = nullptr;
  mb->copy_remove = nullptr;
  mb->copy_records = nullptr;
  mb->copy_write = nullptr;
  mb->copy_purge = nullptr;
}

class ModelNoCopies : public ModelLanguage {
 protected:
  void SetUp() override {
    ::ModelBackendHook = WithoutCopies;
    ModelLanguage::SetUp();
    ::ModelBackendHook = nullptr;
  }
};

/* The copy calls are refused as unsupported, and a declaration, saves with a
 * translation and a rebuild go on as they would. */
TEST_F(ModelNoCopies, EverythingButTheCopiesWorks) {
  const char * const kPlain = "nc.page";
  ASSERT_EQ(GDEFSTOR_OK, Declare(kPlain, {F("title", GDEFSTOR_FIELD_TEXT,
      GDEFSTOR_FIELD_INDEXED | GDEFSTOR_FIELD_TRANSLATABLE)}));
  ASSERT_EQ(GDEFSTOR_OK, Create(kPlain, "p1"));
  Node en;
  en.Set("title", Text("Car"));
  Node fr;
  fr.Set("title", Text("Voiture"));
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("p1", 0, {{"en", &en}}));
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("p1", Head("p1"), {{"fr", &fr}}));
  ASSERT_EQ(GDEFSTOR_OK, InWrite([](GDEFSTOR_Write * w) {
    return gdefstor_model_rebuild(w);
  }));
  EXPECT_EQ(GDEFSTOR_ERR_UNSUPPORTED, InWrite([](GDEFSTOR_Write * w) {
    return gdefstor_copies_set(w, nullptr, 0);
  }));
  GDEFSTOR_CopyList * list = nullptr;
  EXPECT_EQ(GDEFSTOR_ERR_UNSUPPORTED,
      gdefstor_copies_get(store, kTenant, 2, &list));
  EXPECT_EQ(GDEFSTOR_ERR_UNSUPPORTED,
      gdefstor_copies_state(store, kTenant, 2, &list));
  int remaining = 0;
  EXPECT_EQ(GDEFSTOR_ERR_UNSUPPORTED,
      gdefstor_copies_build(store, kTenant, 2, 10, &remaining));
  uint8_t * text = nullptr;
  size_t len = 0;
  EXPECT_EQ(GDEFSTOR_ERR_UNSUPPORTED, gdefstor_model_dump(store, kTenant, 2,
      GDEFSTOR_MODEL_COPIES, &text, &len));
}

} /* namespace */
} /* namespace model_conformance */

/* A backend with some of the copy members and not all is refused. */
TEST(ModelPort, ABackendWithPartOfTheCopyFamilyIsRefused) {
  GDEFSTOR_ModelBackend mb;
  ScratchBackend(nullptr, &mb);
  GDEFSTOR_Store * store = nullptr;
  GDEFSTOR_ModelBackend part = mb;
  part.copy_purge = nullptr;
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, gdefstor_store_open(&part, nullptr, nullptr,
      &store));
  part = mb;
  part.copy_load = nullptr;
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, gdefstor_store_open(&part, nullptr, nullptr,
      &store));
  mb.destroy(mb.ctx);
}

/* ---- a backend whose nested rows are wrong ------------------------------- */

namespace nested {
namespace {

enum Damage {
  kSwapRows,
  kSkipItem,
  kDropLastItem,
  kShortPage,
  kOverCap,
  kOverBudget,
  kFewerColumns,
  kMoreColumns,
  kTotalUnasked,
};

int g_damage;
decltype(GDEFSTOR_ModelBackend::nested_query) g_answer;

/* Ask for something else than was asked, or spoil the rows afterwards. */
GDEFSTOR_Result Damaged(void * ctx, const char * tenant, size_t tenant_len,
    const GDEFSTOR_ModelNestedPlan * plan, GDEFSTOR_ModelNestedHits * out) {
  GDEFSTOR_NestedQuery q = *plan->query;
  std::vector<GDEFSTOR_NestedNode> nodes(q.nodes, q.nodes + q.node_count);
  q.nodes = nodes.data();
  switch (g_damage) {
  case kDropLastItem:
    nodes[2].cap = 1;
    break;
  case kShortPage:
    q.limit = 1;
    break;
  case kOverCap:
    nodes[2].cap = 0;
    break;
  case kOverBudget:
    q.row_budget = 0;
    break;
  case kTotalUnasked:
    q.skip_total = 0;
    break;
  default:
    break;
  }
  GDEFSTOR_ModelNestedPlan other = *plan;
  other.query = &q;
  GDEFSTOR_Result rc = g_answer(ctx, tenant, tenant_len, &other, out);
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  if (g_damage == kSwapRows) {
    std::swap(out->rows[1], out->rows[2]);
  } else if (g_damage == kSkipItem) {
    out->rows[2].item[0] += 1;
  } else if (g_damage == kFewerColumns) {
    out->column_count = 1;
  } else if (g_damage == kMoreColumns) {
    out->column_count = 99;
  }
  return rc;
}

class ModelNestedDamaged : public ModelNested {
 protected:
  void SetUp() override {
    ::ModelBackendHook = [](GDEFSTOR_ModelBackend * mb) {
      g_answer = mb->nested_query;
      mb->nested_query = Damaged;
    };
    ModelNested::SetUp();
    ::ModelBackendHook = nullptr;
  }
};

TEST_F(ModelNestedDamaged, RowsThatDoNotAnswerTheQueryAreNoResult) {
  Blog();
  auto run = [&](int damage) {
    g_damage = damage;
    Tree t;
    BlogTree(t);
    if (damage == kShortPage) {
      t.limit = 2;
    } else if (damage == kOverCap) {
      t.nodes[2].cap = 1;
    } else if (damage == kOverBudget) {
      t.budget = 3;
    } else if (damage == kTotalUnasked) {
      t.skip = true;
    }
    return Fetch(store, t).rc;
  };
  /* The wrapper alone damages nothing. */
  EXPECT_EQ(GDEFSTOR_OK, run(-1));
  for (int damage = kSwapRows; damage <= kTotalUnasked; damage++) {
    EXPECT_EQ(GDEFSTOR_ERR_INTERNAL, run(damage)) << damage;
  }
}

} /* namespace */
} /* namespace nested */

} /* namespace model_conformance */

/* A backend without records, counters and the outbox (their members NULL):
 * those calls are refused as unsupported and nothing else changes; and a
 * backend with some of the members and not all is refused when the store is
 * opened. */
TEST(ModelPort, ABackendWithoutTheSystemFamiliesServesTheRest) {
  GDEFSTOR_ModelBackend mb;
  ScratchBackend(nullptr, &mb);
  GDEFSTOR_ModelBackend v3 = mb;
  v3.destroy = [](void *) {}; /* the last store below destroys the Scratch */
  v3.sys_ctx = nullptr;
  v3.record_put = nullptr;
  v3.record_delete = nullptr;
  v3.record_get = nullptr;
  v3.record_list = nullptr;
  v3.counter_next = nullptr;
  v3.counter_get = nullptr;
  v3.outbox_insert = nullptr;
  v3.outbox_claim = nullptr;
  v3.outbox_delete = nullptr;
  v3.outbox_fail = nullptr;
  v3.outbox_parked = nullptr;
  GDEFSTOR_Store * old = nullptr;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_store_open(&v3, nullptr,
      nullptr, &old));
  GDEFSTOR_Write * w = nullptr;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_write_begin(old, "t1", 2, nullptr, &w));
  uint64_t v = 0;
  EXPECT_EQ(GDEFSTOR_ERR_UNSUPPORTED, gdefstor_record_put(w, "a", 1, "b", 1,
      kStamp, kStampLen,
      nullptr, 0));
  EXPECT_EQ(GDEFSTOR_ERR_UNSUPPORTED, gdefstor_counter_next(w, "a", 1, &v));
  EXPECT_EQ(GDEFSTOR_ERR_UNSUPPORTED, gdefstor_model_outbox_append(w, "s", 1,
      "p", 1, "f", 1, nullptr, 0, nullptr));
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_write_commit(w));
  EXPECT_EQ(GDEFSTOR_ERR_UNSUPPORTED, gdefstor_counter_peek(old, "t1", 2, "a",
      1, &v));
  GDEFSTOR_OutboxClaim * c = nullptr;
  EXPECT_EQ(GDEFSTOR_ERR_UNSUPPORTED, gdefstor_model_outbox_claim(old, "t1", 2,
      "s", 1, 10, 0, 1, &c));
  uint8_t * text = nullptr;
  size_t len = 0;
  EXPECT_EQ(GDEFSTOR_OK, gdefstor_model_dump(old, "t1", 2, GDEFSTOR_MODEL_TRUTH,
      &text, &len));
  gdefstor_bytes_free(nullptr, text);
  gdefstor_store_destroy(old);
  GDEFSTOR_ModelBackend part = mb;
  part.outbox_parked = nullptr;
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, gdefstor_store_open(&part,
      nullptr, nullptr, &old));
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_store_open(&mb, nullptr,
      nullptr, &old));
  gdefstor_store_destroy(old); /* destroys the backends, once */
}

/* A backend without gdefstor_blind_put()'s member serves everything else and
 * refuses the put as unsupported; a put without a blind table is refused when
 * the store is opened. */
TEST(ModelPort, ABackendWithoutBlindPutRefusesOnlyThePut) {
  GDEFSTOR_ModelBackend mb;
  ScratchBackend(nullptr, &mb);
  GDEFSTOR_ModelBackend v6 = mb;
  v6.destroy = [](void *) {}; /* the last store below destroys the Scratch */
  v6.blind_put = nullptr;
  GDEFSTOR_Store * old = nullptr;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_store_open(&v6, nullptr,
      nullptr, &old));
  GDEFSTOR_Write * w = nullptr;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_write_begin(old, "t1", 2, nullptr, &w));
  uint8_t mac[GDEFSTOR_BLIND_MAC_BYTES] = {0};
  GDEFSTOR_BlindMac m;
  std::memset(&m, 0, sizeof m);
  m.size = sizeof m;
  m.mac = mac;
  m.mac_len = sizeof mac;
  EXPECT_EQ(GDEFSTOR_ERR_UNSUPPORTED, gdefstor_blind_put(w, "a.b", 3, "p", 1,
      "f", 1, 1, 1, "en", 2, &m));
  EXPECT_EQ(GDEFSTOR_OK, gdefstor_blind_delete_subject(w, "s", 1));
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_write_commit(w));
  gdefstor_store_destroy(old);
  GDEFSTOR_ModelBackend lone = mb;
  lone.destroy = [](void *) {};
  lone.blind_history = nullptr;
  lone.subject_lookup = nullptr;
  lone.blind_delete = nullptr;
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, gdefstor_store_open(&lone,
      nullptr, nullptr, &old));
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_store_open(&mb, nullptr,
      nullptr, &old));
  gdefstor_store_destroy(old); /* destroys the backends, once */
}

/* The backend struct has one size (AD-34: no size steps before the suite's
 * first release): a backend that says another, the size of the struct at an
 * earlier member included, is refused when the store is opened. */
TEST(ModelPort, ABackendOfAnotherSizeIsRefused) {
  GDEFSTOR_ModelBackend mb;
  ScratchBackend(nullptr, &mb);
  GDEFSTOR_Store * store = nullptr;
  for (size_t size : {offsetof(GDEFSTOR_ModelBackend, index_ctx),
           offsetof(GDEFSTOR_ModelBackend, blind_put), sizeof mb - 1,
           sizeof mb + 1, (size_t)0}) {
    GDEFSTOR_ModelBackend other = mb;
    other.size = size;
    EXPECT_EQ(GDEFSTOR_ERR_INVALID, gdefstor_store_open(&other, nullptr,
        nullptr, &store)) << size;
  }
  /* A nested query is no optional family: a backend without one is refused. */
  GDEFSTOR_ModelBackend without = mb;
  without.nested_query = nullptr;
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, gdefstor_store_open(&without, nullptr,
      nullptr, &store));
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_store_open(&mb, nullptr, nullptr, &store));
  gdefstor_store_destroy(store); /* destroys the backend, once */
}

/* A scratch key store over the cipher it is given, apart from the memory
 * library's, so the port runs keystore.inc on its own. */
namespace {

struct KSub {
  std::string key;
  std::string sealed; /* material a caller put; key is empty then */
  bool erased = false;
};

struct KScratch {
  const GDEFSTOR_Allocator * alloc = nullptr;
  GDEFSTOR_KeyCipher cipher;
  std::map<std::string, KSub> subjects; /* tenant NUL subject */
  std::map<std::string, std::string> secrets; /* tenant NUL name */
  std::vector<std::pair<std::string, std::pair<std::string, int64_t>>> ledger;
};

uint8_t * KCopy(const GDEFSTOR_Allocator * a, const std::string & s) {
  uint8_t * p = static_cast<uint8_t *>(gcu_allocator_malloc(a, s.size()));
  if (p != nullptr) {
    std::memcpy(p, s.data(), s.size());
  }
  return p;
}

std::string KName(const char * t, size_t tl, const char * s, size_t sl) {
  return std::string(t, tl) + std::string(1, '\0') + std::string(s, sl);
}

extern "C" {
static void ks_destroy(void * ctx) {
  delete static_cast<KScratch *>(ctx);
}
static GDEFSTOR_Result ks_create(void * ctx, const char * t, size_t tl,
    const char * s, size_t sl) {
  KScratch * k = static_cast<KScratch *>(ctx);
  std::string name = KName(t, tl, s, sl);
  if (k->subjects.count(name) != 0) {
    return GDEFSTOR_ERR_INVALID;
  }
  std::string key(k->cipher.key_bytes, '\0');
  GDEFSTOR_Result rc = k->cipher.random(k->cipher.ctx,
      reinterpret_cast<uint8_t *>(&key[0]), key.size());
  if (rc != GDEFSTOR_OK) {
    return rc;
  }
  k->subjects[name].key = key;
  return GDEFSTOR_OK;
}
static GDEFSTOR_Result ks_seal(void * ctx, int seal, const char * t, size_t tl,
    const char * s, size_t sl, const uint8_t * in, size_t n, int * erased,
    uint8_t ** out, size_t * out_len) {
  KScratch * k = static_cast<KScratch *>(ctx);
  auto it = k->subjects.find(KName(t, tl, s, sl));
  *erased = 0;
  if (it == k->subjects.end()) {
    return GDEFSTOR_ERR_INVALID;
  }
  if (it->second.erased) {
    *erased = 1;
    return GDEFSTOR_OK;
  }
  if (it->second.key.empty()) {
    return GDEFSTOR_ERR_INVALID; /* sealed material only */
  }
  const uint8_t * key = reinterpret_cast<const uint8_t *>(it->second.key.data());
  return (seal ? k->cipher.seal : k->cipher.open)(k->cipher.ctx, k->alloc, key,
      in, n, out, out_len);
}
static GDEFSTOR_Result ks_wrap(void * ctx, const char * t, size_t tl,
    const char * s, size_t sl, const uint8_t * in, size_t n, int * erased,
    uint8_t ** out, size_t * out_len) {
  return ks_seal(ctx, 1, t, tl, s, sl, in, n, erased, out, out_len);
}
static GDEFSTOR_Result ks_unwrap(void * ctx, const char * t, size_t tl,
    const char * s, size_t sl, const uint8_t * in, size_t n, int * erased,
    uint8_t ** out, size_t * out_len) {
  return ks_seal(ctx, 0, t, tl, s, sl, in, n, erased, out, out_len);
}
static GDEFSTOR_Result ks_erase(void * ctx, const char * t, size_t tl,
    const char * s, size_t sl, int64_t when) {
  KScratch * k = static_cast<KScratch *>(ctx);
  KSub & sub = k->subjects[KName(t, tl, s, sl)];
  if (sub.erased) {
    return GDEFSTOR_OK;
  }
  sub.key.assign(sub.key.size(), '\0');
  sub.key.clear();
  sub.sealed.assign(sub.sealed.size(), '\0');
  sub.sealed.clear();
  sub.erased = true;
  k->ledger.push_back(std::make_pair(std::string(t, tl),
      std::make_pair(std::string(s, sl), when)));
  return GDEFSTOR_OK;
}
static GDEFSTOR_Result ks_ledger(void * ctx, const char * t, size_t tl,
    GDEFSTOR_Result (*visit)(void *, const char *, size_t, int64_t),
    void * vctx) {
  KScratch * k = static_cast<KScratch *>(ctx);
  for (const auto & row : k->ledger) {
    if (row.first == std::string(t, tl)) {
      GDEFSTOR_Result rc = visit(vctx, row.second.first.data(),
          row.second.first.size(), row.second.second);
      if (rc != GDEFSTOR_OK) {
        return rc;
      }
    }
  }
  return GDEFSTOR_OK;
}
static GDEFSTOR_Result ks_sealed_put(void * ctx, const char * t, size_t tl,
    const char * s, size_t sl, const uint8_t * in, size_t n) {
  KScratch * k = static_cast<KScratch *>(ctx);
  std::string name = KName(t, tl, s, sl);
  if (k->subjects.count(name) != 0) {
    return GDEFSTOR_ERR_INVALID;
  }
  k->subjects[name].sealed.assign(reinterpret_cast<const char *>(in), n);
  return GDEFSTOR_OK;
}
static GDEFSTOR_Result ks_sealed_get(void * ctx, const char * t, size_t tl,
    const char * s, size_t sl, int * erased, uint8_t ** out, size_t * out_len) {
  KScratch * k = static_cast<KScratch *>(ctx);
  auto it = k->subjects.find(KName(t, tl, s, sl));
  *erased = 0;
  if (it != k->subjects.end() && it->second.erased) {
    *erased = 1;
    return GDEFSTOR_OK;
  }
  if (it == k->subjects.end() || it->second.sealed.empty()) {
    return GDEFSTOR_ERR_INVALID;
  }
  *out = KCopy(k->alloc, it->second.sealed);
  *out_len = it->second.sealed.size();
  return *out == nullptr ? GDEFSTOR_ERR_OOM : GDEFSTOR_OK;
}
static GDEFSTOR_Result ks_secret_put(void * ctx, const char * t, size_t tl,
    const char * s, size_t sl, const uint8_t * in, size_t n) {
  KScratch * k = static_cast<KScratch *>(ctx);
  std::string name = KName(t, tl, s, sl);
  std::string v(reinterpret_cast<const char *>(in), n);
  auto it = k->secrets.find(name);
  if (it != k->secrets.end()) {
    return it->second == v ? GDEFSTOR_OK : GDEFSTOR_ERR_INVALID;
  }
  k->secrets[name] = v;
  return GDEFSTOR_OK;
}
static GDEFSTOR_Result ks_secret_get(void * ctx, const char * t, size_t tl,
    const char * s, size_t sl, int * found, uint8_t ** out, size_t * out_len) {
  KScratch * k = static_cast<KScratch *>(ctx);
  auto it = k->secrets.find(KName(t, tl, s, sl));
  *found = 0;
  if (it == k->secrets.end()) {
    return GDEFSTOR_OK;
  }
  *found = 1;
  *out = KCopy(k->alloc, it->second);
  *out_len = it->second.size();
  return *out == nullptr ? GDEFSTOR_ERR_OOM : GDEFSTOR_OK;
}
static GDEFSTOR_Result ks_dump(void * ctx, const char * t, size_t tl,
    GDEFSTOR_Result (*visit)(void *, const GDEFSTOR_KeyRow *), void * vctx) {
  KScratch * k = static_cast<KScratch *>(ctx);
  std::string prefix = std::string(t, tl) + std::string(1, '\0');
  std::vector<GDEFSTOR_KeyRow> rows;
  std::vector<std::string> names;
  names.reserve(k->secrets.size() + 2 * k->subjects.size());
  for (int kind = GDEFSTOR_KEYROW_SECRET; kind <= GDEFSTOR_KEYROW_SEALED; kind++) {
    if (kind == GDEFSTOR_KEYROW_SECRET) {
      for (const auto & e : k->secrets) {
        if (e.first.compare(0, prefix.size(), prefix) != 0) {
          continue;
        }
        names.push_back(e.first.substr(prefix.size()));
        GDEFSTOR_KeyRow r = {};
        r.kind = kind;
        r.name = names.back().data();
        r.name_len = names.back().size();
        r.bytes = reinterpret_cast<const uint8_t *>(e.second.data());
        r.len = e.second.size();
        rows.push_back(r);
      }
      continue;
    }
    for (const auto & e : k->subjects) {
      const std::string & v =
          kind == GDEFSTOR_KEYROW_KEY ? e.second.key : e.second.sealed;
      if (e.first.compare(0, prefix.size(), prefix) != 0 || v.empty()) {
        continue;
      }
      names.push_back(e.first.substr(prefix.size()));
      GDEFSTOR_KeyRow r = {};
      r.kind = kind;
      r.name = names.back().data();
      r.name_len = names.back().size();
      r.bytes = reinterpret_cast<const uint8_t *>(v.data());
      r.len = v.size();
      rows.push_back(r);
    }
  }
  for (const auto & row : k->ledger) {
    if (row.first == std::string(t, tl)) {
      GDEFSTOR_KeyRow r = {};
      r.kind = GDEFSTOR_KEYROW_LEDGER;
      r.name = row.second.first.data();
      r.name_len = row.second.first.size();
      r.when_ms = row.second.second;
      rows.push_back(r);
    }
  }
  for (const auto & r : rows) {
    GDEFSTOR_Result rc = visit(vctx, &r);
    if (rc != GDEFSTOR_OK) {
      return rc;
    }
  }
  return GDEFSTOR_OK;
}
static GDEFSTOR_Result ks_restore(void * ctx, const char * t, size_t tl,
    const GDEFSTOR_KeyRow * rows, size_t n) {
  KScratch * k = static_cast<KScratch *>(ctx);
  KScratch next = *k; /* all or nothing: work on a copy */
  for (size_t i = 0; i < n; i++) {
    const GDEFSTOR_KeyRow & r = rows[i];
    std::string name = KName(t, tl, r.name, r.name_len);
    std::string v(reinterpret_cast<const char *>(r.bytes), r.len);
    if (r.kind == GDEFSTOR_KEYROW_LEDGER) {
      KSub & sub = next.subjects[name];
      if (!sub.erased) {
        sub.key.clear();
        sub.sealed.clear();
        sub.erased = true;
        next.ledger.push_back(std::make_pair(std::string(t, tl),
            std::make_pair(std::string(r.name, r.name_len), r.when_ms)));
      }
    } else if (r.kind == GDEFSTOR_KEYROW_SECRET) {
      auto it = next.secrets.find(name);
      if (it != next.secrets.end() && it->second != v) {
        return GDEFSTOR_ERR_INVALID;
      }
      next.secrets[name] = v;
    } else {
      auto it = next.subjects.find(name);
      if (it != next.subjects.end() && it->second.erased) {
        continue;
      }
      if (it != next.subjects.end()) {
        const std::string & have = r.kind == GDEFSTOR_KEYROW_KEY
                                       ? it->second.key
                                       : it->second.sealed;
        if (have != v) {
          return GDEFSTOR_ERR_INVALID;
        }
        continue;
      }
      if (r.kind == GDEFSTOR_KEYROW_KEY) {
        if (r.len != k->cipher.key_bytes) {
          return GDEFSTOR_ERR_INVALID;
        }
        next.subjects[name].key = v;
      } else {
        next.subjects[name].sealed = v;
      }
    }
  }
  *k = next;
  return GDEFSTOR_OK;
}
}

} /* namespace */

/* A backend without the optional members: the calls it cannot serve are
 * refused as unsupported, and the rest still work. A backend of any size but
 * the struct's is refused. */
TEST(KeyStorePort, ABackendWithoutTheOptionalMembersServesWhatItHas) {
  KScratch * k = new KScratch();
  k->alloc = gdefstor_allocator_default();
  std::memset(&k->cipher, 0, sizeof k->cipher);
  GDEFSTOR_KeyStoreBackend b;
  std::memset(&b, 0, sizeof b);
  b.size = sizeof b;
  b.ctx = k;
  b.destroy = ks_destroy;
  b.create = ks_create;
  b.wrap = ks_wrap;
  b.unwrap = ks_unwrap;
  b.erase = ks_erase;
  b.ledger = ks_ledger;
  GDEFSTOR_KeyStore * ks = nullptr;
  b.size = offsetof(GDEFSTOR_KeyStoreBackend, sealed_put);
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, gdefstor_keystore_create(&b, nullptr, &ks));
  b.size = sizeof b - 1;
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, gdefstor_keystore_create(&b, nullptr, &ks));
  b.size = sizeof b;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_keystore_create(&b, nullptr, &ks));
  const uint8_t m[1] = {1};
  uint8_t * out = nullptr;
  size_t len = 0;
  int flag = 0;
  EXPECT_EQ(GDEFSTOR_ERR_UNSUPPORTED, gdefstor_keystore_subject_put(ks, "t1", 2,
      "p1", 2, m, 1));
  EXPECT_EQ(GDEFSTOR_ERR_UNSUPPORTED, gdefstor_keystore_subject_sealed(ks, "t1",
      2, "p1", 2, &flag, &out, &len));
  EXPECT_EQ(GDEFSTOR_ERR_UNSUPPORTED, gdefstor_keystore_secret_put(ks, "t1", 2,
      "k", 1, m, 1));
  EXPECT_EQ(GDEFSTOR_ERR_UNSUPPORTED, gdefstor_keystore_secret_get(ks, "t1", 2,
      "k", 1, &flag, &out, &len));
  EXPECT_EQ(GDEFSTOR_ERR_UNSUPPORTED, gdefstor_keystore_export(ks, "t1", 2, 1,
      &out, &len));
  EXPECT_EQ(GDEFSTOR_ERR_UNSUPPORTED, gdefstor_keystore_import(ks, "t1", 2,
      reinterpret_cast<const uint8_t *>("defiant-keyset/1\ntaken 1\n"), 25));
  EXPECT_EQ(GDEFSTOR_OK, gdefstor_keystore_erase(ks, "t1", 2, "p1", 2, 1));
  gdefstor_keystore_destroy(ks);
  /* Some of the optional members and not all is refused. */
  KScratch * k2 = new KScratch();
  b.ctx = k2;
  b.size = sizeof b;
  b.sealed_put = ks_sealed_put;
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, gdefstor_keystore_create(&b, nullptr, &ks));
  delete k2;
}

GDEFSTOR_Result KeyStoreOpen(const GDEFSTOR_KeyCipher * cipher,
    GDEFSTOR_KeyStore ** out) {
  if (cipher == nullptr || cipher->size != sizeof *cipher) {
    return GDEFSTOR_ERR_INVALID; /* as a backend that seals with it must */
  }
  KScratch * k = new KScratch();
  k->alloc = gdefstor_allocator_default();
  k->cipher = *cipher;
  GDEFSTOR_KeyStoreBackend b;
  std::memset(&b, 0, sizeof b);
  b.size = sizeof b;
  b.ctx = k;
  b.destroy = ks_destroy;
  b.create = ks_create;
  b.wrap = ks_wrap;
  b.unwrap = ks_unwrap;
  b.erase = ks_erase;
  b.ledger = ks_ledger;
  b.sealed_put = ks_sealed_put;
  b.sealed_get = ks_sealed_get;
  b.secret_put = ks_secret_put;
  b.secret_get = ks_secret_get;
  b.dump = ks_dump;
  b.restore = ks_restore;
  GDEFSTOR_Result rc = gdefstor_keystore_create(&b, nullptr, out);
  if (rc != GDEFSTOR_OK) {
    delete k;
  }
  return rc;
}

#include "keystore.inc"

// An allocator that looks for a key's hex in every block it is given back. A
// realloc counts as giving the old block back, since it may move it.
namespace keyset_watch {

constexpr size_t HEADER = 16;
struct Watch {
  std::string secret;
  size_t found = 0;
};

static size_t size_of(void * p) {
  size_t n;
  std::memcpy(&n, static_cast<char *>(p) - HEADER, sizeof n);
  return n;
}
static void * take(void *, size_t n) {
  char * raw = static_cast<char *>(std::calloc(1, HEADER + n));
  if (raw == nullptr) {
    return nullptr;
  }
  std::memcpy(raw, &n, sizeof n);
  return raw + HEADER;
}
static void give(void * ctx, void * p) {
  if (p == nullptr) {
    return;
  }
  Watch * w = static_cast<Watch *>(ctx);
  if (std::string(static_cast<char *>(p), size_of(p)).find(w->secret) !=
      std::string::npos) {
    w->found++;
  }
  std::free(static_cast<char *>(p) - HEADER);
}
static void * zeroed(void * ctx, size_t count, size_t size) {
  return take(ctx, count * size);
}
static void * move(void * ctx, void * p, size_t n) {
  void * q = take(ctx, n);
  if (q != nullptr && p != nullptr) {
    std::memcpy(q, p, size_of(p) < n ? size_of(p) : n);
    give(ctx, p);
  }
  return q;
}

} // namespace keyset_watch

TEST(KeySetEncode, ABlockLeftByGrowthHoldsNoKey) {
  uint8_t key[32];
  std::memset(key, 0xa7, sizeof key);
  keyset_watch::Watch watch;
  for (size_t i = 0; i < sizeof key; i++) {
    watch.secret += "a7";
  }
  GDEFSTOR_Allocator a{};
  a.ctx = &watch;
  a.malloc_fn = keyset_watch::take;
  a.calloc_fn = keyset_watch::zeroed;
  a.realloc_fn = keyset_watch::move;
  a.free_fn = keyset_watch::give;
  // Enough rows that the buffer grows many times after the first key is in it.
  std::vector<std::string> names;
  for (int i = 0; i < 40; i++) {
    names.push_back("name-" + std::to_string(100 + i));
  }
  std::vector<GDEFSTOR_KeyRow> rows;
  for (const std::string & name : names) {
    GDEFSTOR_KeyRow r{};
    r.kind = GDEFSTOR_KEYROW_SECRET;
    r.name = name.data();
    r.name_len = name.size();
    r.bytes = key;
    r.len = sizeof key;
    rows.push_back(r);
  }
  uint8_t * out = nullptr;
  size_t len = 0;
  ASSERT_EQ(GDEFSTOR_OK,
      gdefstor_keyset_encode(&a, 1, rows.data(), rows.size(), &out, &len));
  EXPECT_NE(std::string(reinterpret_cast<char *>(out), len).find(watch.secret),
      std::string::npos);
  EXPECT_EQ(0u, watch.found);
  watch.secret = "not in any block"; // the caller's copy is the caller's
  keyset_watch::give(&watch, out);
}

/* AD-34: a struct with a size member is accepted at exactly its own size. The
 * two here are the backends a store and a key store are opened over
 * (size_structs.inc lists every struct). */
TEST(StructSizes, TheBackendsHereAreAcceptedAtOnlyTheirOwnSize) {
  const std::map<std::string, size_structs::Probe> probes = {
      {"GDEFSTOR_ModelBackend", [&](size_t size) {
         GDEFSTOR_ModelBackend mb;
         ScratchBackend(nullptr, &mb);
         mb.size = size;
         GDEFSTOR_Store * store = nullptr;
         GDEFSTOR_Result rc = gdefstor_store_open(&mb, nullptr, nullptr, &store);
         if (rc == GDEFSTOR_OK) {
           gdefstor_store_destroy(store); /* destroys the backend, once */
         } else {
           mb.destroy(mb.ctx); /* a refused backend is still the caller's */
         }
         return rc == GDEFSTOR_OK;
       }},
      {"GDEFSTOR_KeyStoreBackend", [&](size_t size) {
         KScratch * k = new KScratch();
         k->alloc = gdefstor_allocator_default();
         GDEFSTOR_KeyStoreBackend b;
         std::memset(&b, 0, sizeof b);
         b.size = size;
         b.ctx = k;
         b.destroy = ks_destroy;
         b.create = ks_create;
         b.wrap = ks_wrap;
         b.unwrap = ks_unwrap;
         b.erase = ks_erase;
         b.ledger = ks_ledger;
         GDEFSTOR_KeyStore * ks = nullptr;
         GDEFSTOR_Result rc = gdefstor_keystore_create(&b, nullptr, &ks);
         if (rc == GDEFSTOR_OK) {
           gdefstor_keystore_destroy(ks); /* destroys the backend, once */
         } else {
           ks_destroy(k);
         }
         return rc == GDEFSTOR_OK;
       }},
  };
  size_structs::Run(size_structs::Storage(), "tests/conformance/test_model.cpp",
      probes);
}

/* The fold the text predicates compare (query.h). */
static std::string Folded(const std::string & in,
    GDEFSTOR_Result want = GDEFSTOR_OK) {
  uint8_t * out = nullptr;
  size_t n = 0;
  EXPECT_EQ(want, gdefstor_text_fold(nullptr,
      reinterpret_cast<const uint8_t *>(in.data()), in.size(), &out, &n));
  std::string r(out == nullptr ? "" : reinterpret_cast<char *>(out), n);
  if (out != nullptr) {
    EXPECT_EQ('\0', out[n]);
    gcu_allocator_free(nullptr, out);
  }
  return r;
}

TEST(TextFold, TheOneSubstringRule) {
  auto holds = [](int op, const char * hay, const char * needle) {
    return gdefstor_text_holds(op, reinterpret_cast<const uint8_t *>(hay),
        std::strlen(hay), reinterpret_cast<const uint8_t *>(needle),
        std::strlen(needle)) != 0;
  };
  EXPECT_TRUE(holds(GDEFSTOR_QUERY_CONTAINS, "abc", "bc"));
  EXPECT_FALSE(holds(GDEFSTOR_QUERY_STARTS_WITH, "abc", "bc"));
  EXPECT_TRUE(holds(GDEFSTOR_QUERY_STARTS_WITH, "abc", "ab"));
  EXPECT_FALSE(holds(GDEFSTOR_QUERY_CONTAINS, "ab", "abc"));
  EXPECT_TRUE(holds(GDEFSTOR_QUERY_CONTAINS, "", ""));
  EXPECT_TRUE(gdefstor_text_holds(
      GDEFSTOR_QUERY_STARTS_WITH, nullptr, 0, nullptr, 0) != 0);
}

TEST(TextFold, CaseAndNormalForm) {
  EXPECT_EQ("", Folded(""));
  EXPECT_EQ("strasse", Folded("STRA\xC3\x9F" "E"));
  /* Composed and decomposed fold alike, and compose. */
  EXPECT_EQ("caf\xC3\xA9", Folded("Cafe\xCC\x81"));
  EXPECT_EQ("caf\xC3\xA9", Folded("CAF\xC3\x89"));
  /* The default (not Turkic) folding of I and of I with a dot. */
  EXPECT_EQ("i", Folded("I"));
  EXPECT_EQ("i\xCC\x87", Folded("\xC4\xB0"));
  /* A stored text holds no NUL, and neither does a folded one. */
  Folded(std::string("A\0B", 3), GDEFSTOR_ERR_INVALID);
  /* A run of combining marks as long as a text may hold. */
  std::string marks = "A";
  for (int i = 0; i < 5000; i++) {
    marks += "\xCC\x81";
  }
  EXPECT_EQ(2u + 4999u * 2u, Folded(marks).size());
  Folded("\xC3", GDEFSTOR_ERR_INVALID);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
