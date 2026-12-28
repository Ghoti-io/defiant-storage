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
 * The backend members the port checks a write with (model_backend.h): the
 * types, a reference field's current values and a type's drafts, each as the
 * open transaction and as the last commit see them. Included by model.inc, so
 * every backend runs it. The including file defines
 *
 *     void (*ModelBackendHook)(GDEFSTOR_ModelBackend *);
 *
 * and its ModelOpen() calls it, when set, on the backend it is about to open
 * a store on.
 */

/* The backend of the store under test, and the transaction of its newest
 * write. */
static GDEFSTOR_ModelBackend g_seen;
static GDEFSTOR_Result (*g_seen_begin)(void *, const char *, size_t, void **);
static void * g_seen_txn = nullptr;

static GDEFSTOR_Result SeenBegin(void * ctx, const char * tenant, size_t len,
    void ** out_txn) {
  GDEFSTOR_Result rc = g_seen_begin(ctx, tenant, len, out_txn);
  if (rc == GDEFSTOR_OK) {
    g_seen_txn = *out_txn;
  }
  return rc;
}

static void SeeBackend(GDEFSTOR_ModelBackend * mb) {
  g_seen_begin = mb->begin;
  mb->begin = SeenBegin;
  g_seen = *mb;
}

const char * const kRefs = "site.refs";
const char * const kRefsOther = "site.refs_other";

inline std::vector<Field> RefsType() {
  return {F("title", GDEFSTOR_FIELD_TEXT),
      F("one", GDEFSTOR_FIELD_REFERENCE),
      F("local", GDEFSTOR_FIELD_REFERENCE, GDEFSTOR_FIELD_TRANSLATABLE),
      F("tags", GDEFSTOR_FIELD_REFERENCE,
          GDEFSTOR_FIELD_MULTIPLE | GDEFSTOR_FIELD_PER_LANGUAGE),
      G("parts", GDEFSTOR_FIELD_MULTIPLE,
          {F("of", GDEFSTOR_FIELD_REFERENCE)})};
}

inline GDEFSTOR_Result SeenTypeName(void * ctx, const char * name, size_t len,
    const uint8_t * text, size_t text_len) {
  EXPECT_NE(nullptr, text);
  EXPECT_LT(0u, text_len);
  static_cast<std::set<std::string> *>(ctx)->insert(std::string(name, len));
  return GDEFSTOR_OK;
}

inline GDEFSTOR_Result SeenDraftId(void * ctx, const GDEFSTOR_ModelDraft * d) {
  static_cast<std::set<std::string> *>(ctx)->insert(
      std::string(d->public_id, d->public_id_len));
  return GDEFSTOR_OK;
}

/* "holder>value", with "!" for a deleted holder. */
inline GDEFSTOR_Result SeenValue(void * ctx, const GDEFSTOR_ModelReference * r) {
  static_cast<std::vector<std::string> *>(ctx)->push_back(
      std::string(r->public_id, r->public_id_len) + ">" +
      std::string(r->value, r->value_len) + (r->deleted ? "!" : ""));
  return GDEFSTOR_OK;
}

class ModelBackendReads : public ModelLanguage {
 protected:
  void SetUp() override {
    g_seen_txn = nullptr;
    ::ModelBackendHook = SeeBackend;
    ModelLanguage::SetUp();
    ::ModelBackendHook = nullptr;
    ASSERT_EQ(GDEFSTOR_OK, Declare(kRefs, RefsType()));
  }

  /* Begin a write and have the port open its transaction, which it does on
   * the first call that needs one: an unchanged declaration writes nothing. */
  GDEFSTOR_Write * Begin() {
    SpecHolder h(kRefs, RefsType());
    GDEFSTOR_Write * w = nullptr;
    g_seen_txn = nullptr;
    EXPECT_EQ(GDEFSTOR_OK,
        gdefstor_write_begin(store, kTenant, 2, nullptr, &w));
    EXPECT_EQ(GDEFSTOR_OK, gdefstor_type_declare(w, &h.spec));
    EXPECT_NE(nullptr, g_seen_txn);
    return w;
  }

  std::set<std::string> Types(void * txn) {
    std::set<std::string> out;
    GDEFSTOR_ModelVisitor v;
    std::memset(&v, 0, sizeof v);
    v.ctx = &out;
    v.type = SeenTypeName;
    EXPECT_EQ(GDEFSTOR_OK,
        g_seen.type_list(g_seen.ctx, txn, kTenant, 2, &v));
    return out;
  }

  std::set<std::string> Drafts(void * txn, const char * type) {
    std::set<std::string> out;
    GDEFSTOR_ModelVisitor v;
    std::memset(&v, 0, sizeof v);
    v.ctx = &out;
    v.draft = SeenDraftId;
    EXPECT_EQ(GDEFSTOR_OK, g_seen.draft_list(g_seen.ctx, txn, kTenant, 2, type,
        std::strlen(type), &v));
    return out;
  }

  GDEFSTOR_Result ReadValues(void * txn, const char * path,
      std::vector<std::string> * out) {
    GDEFSTOR_Type * t = nullptr;
    size_t field = 0;
    GDEFSTOR_Result rc = gdefstor_type_get(store, kTenant, 2, kRefs,
        std::strlen(kRefs), &t);
    if (rc == GDEFSTOR_OK) {
      rc = gdefstor_type_find(t, path, std::strlen(path), &field);
    }
    if (rc == GDEFSTOR_OK) {
      rc = g_seen.reference_values(g_seen.ctx, txn, kTenant, 2, t, field,
          SeenValue, out);
    }
    gdefstor_type_free(t);
    std::sort(out->begin(), out->end());
    return rc;
  }

  std::vector<std::string> Values(void * txn, const char * path) {
    std::vector<std::string> out;
    EXPECT_EQ(GDEFSTOR_OK, ReadValues(txn, path, &out)) << path;
    return out;
  }
};

using Strings = std::vector<std::string>;
using Names = std::set<std::string>;

TEST_F(ModelBackendReads, TypesAreListedAsTheTransactionSeesThem) {
  Names committed = {kArticle, kRefs};
  EXPECT_EQ(committed, Types(nullptr));
  SpecHolder h(kRefsOther, RefsType());
  GDEFSTOR_Write * w = nullptr;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_write_begin(store, kTenant, 2, nullptr, &w));
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_type_declare(w, &h.spec));
  EXPECT_EQ((Names{kArticle, kRefs, kRefsOther}), Types(g_seen_txn));
  EXPECT_EQ(committed, Types(nullptr));
  gdefstor_write_abort(w);
  EXPECT_EQ(committed, Types(nullptr));
}

TEST_F(ModelBackendReads, DraftsOfOneTypeAreListed) {
  auto put = [](const char * pid, const char * type) {
    static const uint8_t body[] = {'{', '}'};
    GDEFSTOR_ModelDraft d;
    std::memset(&d, 0, sizeof d);
    d.public_id = pid;
    d.public_id_len = std::strlen(pid);
    d.type = type;
    d.type_len = std::strlen(type);
    d.json = body;
    d.json_len = sizeof body;
    d.schema = kStamp;
    d.schema_len = kStampLen;
    return g_seen.draft_put(g_seen.ctx, g_seen_txn, &d);
  };
  GDEFSTOR_Write * w = Begin();
  ASSERT_EQ(GDEFSTOR_OK, put("d1", kRefs));
  ASSERT_EQ(GDEFSTOR_OK, put("d2", kRefs));
  ASSERT_EQ(GDEFSTOR_OK, put("d3", kArticle));
  EXPECT_EQ((Names{"d1", "d2"}), Drafts(g_seen_txn, kRefs));
  EXPECT_EQ(Names{}, Drafts(nullptr, kRefs));
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_write_commit(w));
  EXPECT_EQ((Names{"d1", "d2"}), Drafts(nullptr, kRefs));
  EXPECT_EQ(Names{"d3"}, Drafts(nullptr, kArticle));
  EXPECT_EQ(Names{}, Drafts(nullptr, "site.never"));

  w = Begin();
  ASSERT_EQ(GDEFSTOR_OK, g_seen.draft_delete(g_seen.ctx, g_seen_txn, "d1", 2));
  EXPECT_EQ(Names{"d2"}, Drafts(g_seen_txn, kRefs));
  EXPECT_EQ((Names{"d1", "d2"}), Drafts(nullptr, kRefs));
  gdefstor_write_abort(w);
}

TEST_F(ModelBackendReads, ReferenceValuesCoverEveryLanguageAndItem) {
  Node en;
  en.Set("title", Text("t")).Set("one", Ref("a")).Set("local", Ref("b"));
  en.Add("tags", One(Ref("c")));
  en.Add("parts").Set("of", Ref("d1"));
  en.Add("parts").Set("of", Ref("d2"));
  Node fr;
  fr.Set("local", Ref("e"));
  fr.Add("tags", One(Ref("f")));
  ASSERT_EQ(GDEFSTOR_OK, Create(kRefs, "r1"));
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("r1", 0, {{"en", &en}, {"fr", &fr}}));
  Node gone;
  gone.Set("one", Ref("g"));
  ASSERT_EQ(GDEFSTOR_OK, Create(kRefs, "r2"));
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("r2", 0, {{"en", &gone}}));
  ASSERT_EQ(GDEFSTOR_OK, InWrite([](GDEFSTOR_Write * w) {
    return gdefstor_entity_set_state(w, "r2", 2, 0, 1, "u1", 2, 9000, nullptr);
  }));

  EXPECT_EQ((Strings{"r1>a", "r2>g!"}), Values(nullptr, "one"));
  EXPECT_EQ((Strings{"r1>b", "r1>e"}), Values(nullptr, "local"));
  EXPECT_EQ((Strings{"r1>c", "r1>f"}), Values(nullptr, "tags"));
  EXPECT_EQ((Strings{"r1>d1", "r1>d2"}), Values(nullptr, "parts.of"));
  Strings none;
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, ReadValues(nullptr, "title", &none));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, ReadValues(nullptr, "parts", &none));

  /* The transaction's own writes, and only to it: a changed value, a new
   * entity and a new state. */
  Node now = In("r1", "en");
  now.Set("one", Ref("h"));
  GDEFSTOR_Tree * changed = Build(now);
  Node made;
  made.Set("one", Ref("i"));
  GDEFSTOR_Tree * fresh = Build(made);
  GDEFSTOR_RevisionMeta m = Meta();
  uint64_t rev = 0;
  GDEFSTOR_Write * w = nullptr;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_write_begin(store, kTenant, 2, nullptr, &w));
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_entity_save(w, "r1", 2, 1, &m, "en", 2,
      changed, &rev));
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_entity_create(w, kRefs, std::strlen(kRefs),
      "r3", 2, "u1", 2, 500, nullptr));
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_entity_save(w, "r3", 2, 0, &m, "en", 2,
      fresh, &rev));
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_entity_set_state(w, "r2", 2, 0, 0, "u1", 2,
      9100, nullptr));
  EXPECT_EQ((Strings{"r1>h", "r2>g", "r3>i"}), Values(g_seen_txn, "one"));
  EXPECT_EQ((Strings{"r1>a", "r2>g!"}), Values(nullptr, "one"));
  gdefstor_write_abort(w);
  gdefstor_tree_free(changed);
  gdefstor_tree_free(fresh);
  EXPECT_EQ((Strings{"r1>a", "r2>g!"}), Values(nullptr, "one"));
}
