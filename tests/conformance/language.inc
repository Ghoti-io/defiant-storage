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
 * The language axis of the entity port (model.h, "Languages"; story S6a2):
 * one item tree per language, one revision history for all of them, and a
 * query that reads a fallback order of languages, then the source. Included by
 * model.inc, inside its namespace, so every backend runs it. The sweeps check seeded multilingual
 * histories against a model written apart from the library.
 */

const char * const kArticle = "site.article";

/* Every field is each language's own: a value per language, and lists a
 * language has to itself. */
inline std::vector<Field> ArticleType() {
  return {F("title", GDEFSTOR_FIELD_TEXT,
              GDEFSTOR_FIELD_INDEXED | GDEFSTOR_FIELD_TRANSLATABLE),
      F("rank", GDEFSTOR_FIELD_INTEGER,
          GDEFSTOR_FIELD_INDEXED | GDEFSTOR_FIELD_TRANSLATABLE),
      F("tags", GDEFSTOR_FIELD_TEXT,
          GDEFSTOR_FIELD_MULTIPLE | GDEFSTOR_FIELD_PER_LANGUAGE),
      G("parts", GDEFSTOR_FIELD_MULTIPLE | GDEFSTOR_FIELD_PER_LANGUAGE,
          {F("heading", GDEFSTOR_FIELD_TEXT), F("words", GDEFSTOR_FIELD_INTEGER)})};
}

inline Node Article(const char * title, int64_t rank,
    std::vector<const char *> tags = {}) {
  Node n;
  n.Set("title", Text(title)).Set("rank", Integer(rank));
  for (const char * t : tags) {
    n.Add("tags", One(Text(t)));
  }
  return n;
}

class ModelLanguage : public ModelSave {
 protected:
  void SetUp() override {
    ModelSave::SetUp();
    ASSERT_EQ(GDEFSTOR_OK, Declare(kArticle, ArticleType()));
  }

  /* Save every (language, tree) in one revision: a null tree removes. */
  GDEFSTOR_Result SaveLangs(const std::string & pid, uint64_t base,
      const std::vector<std::pair<std::string, const Node *>> & langs,
      uint64_t * out = nullptr, const char * why = "") {
    std::vector<GDEFSTOR_Tree *> trees;
    std::vector<GDEFSTOR_LanguageTree> lt;
    for (const auto & l : langs) {
      GDEFSTOR_LanguageTree x;
      std::memset(&x, 0, sizeof x);
      x.size = sizeof x;
      x.language = l.first.data();
      x.language_len = l.first.size();
      x.tree = l.second == nullptr ? nullptr : Build(*l.second);
      /* A record's first revision names its source: the first listed. */
      x.is_source = base == 0 && langs.size() > 1 && lt.empty();
      trees.push_back(const_cast<GDEFSTOR_Tree *>(x.tree));
      lt.push_back(x);
    }
    uint64_t got = 0;
    GDEFSTOR_RevisionMeta m = Meta("u1", 5000 + static_cast<int64_t>(base),
        why);
    GDEFSTOR_Result rc = InWrite([&](GDEFSTOR_Write * w) {
      return gdefstor_entity_save_languages(w, pid.data(), pid.size(), base,
          &m, lt.empty() ? nullptr : lt.data(), lt.size(), &got);
    });
    for (GDEFSTOR_Tree * t : trees) {
      gdefstor_tree_free(t);
    }
    if (out != nullptr) {
      *out = got;
    }
    return rc;
  }

  GDEFSTOR_Result Remove(const std::string & pid, uint64_t base,
      const std::string & lang, uint64_t * out = nullptr) {
    uint64_t got = 0;
    GDEFSTOR_RevisionMeta m = Meta("u1", 6000, "remove");
    GDEFSTOR_Result rc = InWrite([&](GDEFSTOR_Write * w) {
      return gdefstor_entity_remove_language(w, pid.data(), pid.size(), base,
          &m, lang.data(), lang.size(), &got);
    });
    if (out != nullptr) {
      *out = got;
    }
    return rc;
  }

  /* The tree of @p lang at @p rev (0: current), or rc on failure. */
  GDEFSTOR_Result TreeIn(const std::string & pid, const std::string & lang,
      uint64_t rev, Node * out) {
    GDEFSTOR_Tree * t = nullptr;
    GDEFSTOR_Result rc = gdefstor_entity_tree(store, kTenant, 2, pid.data(),
        pid.size(), lang.data(), lang.size(), rev, &t);
    if (rc == GDEFSTOR_OK) {
      *out = Read(t);
    }
    gdefstor_tree_free(t);
    return rc;
  }

  Node In(const std::string & pid, const std::string & lang, uint64_t rev = 0) {
    Node n;
    EXPECT_EQ(GDEFSTOR_OK, TreeIn(pid, lang, rev, &n)) << pid << " " << lang;
    return n;
  }

  std::vector<std::string> Langs(const std::string & pid, uint64_t rev = 0) {
    std::vector<std::string> out;
    GDEFSTOR_Languages * l = nullptr;
    EXPECT_EQ(GDEFSTOR_OK, gdefstor_entity_languages(store, kTenant, 2,
        pid.data(), pid.size(), rev, &l));
    for (size_t i = 0; i < gdefstor_languages_count(l); i++) {
      const char * s = nullptr;
      size_t n = 0;
      EXPECT_EQ(GDEFSTOR_OK, gdefstor_languages_get(l, i, &s, &n));
      out.push_back(std::string(s, n));
    }
    gdefstor_languages_free(l);
    return out;
  }

  /* "revision:languages" of each revision, optionally of one language. */
  std::vector<std::string> RevLangs(const std::string & pid,
      const char * lang = nullptr) {
    std::vector<std::string> out;
    GDEFSTOR_History * h = nullptr;
    EXPECT_EQ(GDEFSTOR_OK, gdefstor_entity_history(store, kTenant, 2,
        pid.data(), pid.size(), lang, lang == nullptr ? 0 : std::strlen(lang),
        &h));
    for (size_t i = 0; i < gdefstor_history_revision_count(h); i++) {
      GDEFSTOR_RevisionInfo r;
      std::memset(&r, 0, sizeof r);
      r.size = sizeof r;
      EXPECT_EQ(GDEFSTOR_OK, gdefstor_history_revision(h, i, &r));
      out.push_back(std::to_string(r.revision) + ":" +
          std::string(r.languages, r.languages_len));
    }
    gdefstor_history_free(h);
    return out;
  }

  /* The languages of the items the dump's new "I" rows are in. */
  std::set<std::string> NewRowLangs(const std::string & before,
      const std::string & after) {
    std::set<std::string> was;
    std::set<std::string> out;
    for (const std::string & l : Lines(before, 'I')) {
      was.insert(l);
    }
    for (const std::string & l : Lines(after, 'I')) {
      if (was.count(l) == 0) {
        out.insert(Words(l).back());
      }
    }
    return out;
  }

  Answer AskIn(const char * lang, const GDEFSTOR_QueryNode * where,
      std::vector<GDEFSTOR_QuerySort> sorts = {}) {
    return Ask(store, kArticle, where, sorts, 0, 0, lang);
  }

  /* a1: en "Hello" / fr "Bonjour"; a2: en "Bonjour" / fr "Salut"; a3: en
   * "Hello" only. */
  void ThreeArticles() {
    Node en1 = Article("Hello", 3, {"news"});
    Node fr1 = Article("Bonjour", 1, {"nouvelles"});
    Node en2 = Article("Bonjour", 1);
    Node fr2 = Article("Salut", 2);
    Node en3 = Article("Hello", 2);
    ASSERT_EQ(GDEFSTOR_OK, Create(kArticle, "a1"));
    ASSERT_EQ(GDEFSTOR_OK, SaveLangs("a1", 0, {{"en", &en1}, {"fr", &fr1}}));
    ASSERT_EQ(GDEFSTOR_OK, Create(kArticle, "a2"));
    ASSERT_EQ(GDEFSTOR_OK, SaveLangs("a2", 0, {{"en", &en2}, {"fr", &fr2}}));
    ASSERT_EQ(GDEFSTOR_OK, Create(kArticle, "a3"));
    ASSERT_EQ(GDEFSTOR_OK, SaveLangs("a3", 0, {{"en", &en3}}));
  }
};

TEST_F(ModelLanguage, TwoLanguagesAreOneRevision) {
  ASSERT_EQ(GDEFSTOR_OK, Create(kArticle, "a1"));
  Node en = Article("Hello", 1, {"news", "world"});
  en.Add("parts").Set("heading", Text("Intro")).Set("words", Integer(40));
  Node fr = Article("Bonjour", 1, {"nouvelles"});
  std::string before = Dump(GDEFSTOR_MODEL_TRUTH);
  uint64_t rev = 0;
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("a1", 0, {{"en", &en}, {"fr", &fr}}, &rev));
  EXPECT_EQ(1u, rev);
  std::string after = Dump(GDEFSTOR_MODEL_TRUTH);
  /* One revision row, for both languages. */
  EXPECT_EQ(1u, NewRows(before, after, 'R'));
  EXPECT_EQ((std::vector<std::string>{"1:en,fr"}), RevLangs("a1"));
  EXPECT_EQ(NoIds(en), NoIds(In("a1", "en")));
  EXPECT_EQ(NoIds(fr), NoIds(In("a1", "fr")));
  EXPECT_EQ((std::vector<std::string>{"en", "fr"}), Langs("a1"));
  EXPECT_EQ((std::vector<std::string>{"en", "fr"}), Langs("a1", 1));
  /* The root is one item, shared: each language has its values on it. */
  Node a = In("a1", "en");
  Node b = In("a1", "fr");
  EXPECT_EQ(a.id, b.id);
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, TreeIn("a1", "de", 0, &a));
  /* The rows name their language; the source's shared row names none. */
  EXPECT_EQ((std::set<std::string>{"-", HexOf("en"), HexOf("fr")}),
      NewRowLangs(before, after));
}

TEST_F(ModelLanguage, ChangingOneLanguageWritesOnlyItsItems) {
  ASSERT_EQ(GDEFSTOR_OK, Create(kArticle, "a1"));
  Node en = Article("Hello", 1, {"news", "world"});
  Node fr = Article("Bonjour", 1, {"nouvelles"});
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("a1", 0, {{"en", &en}, {"fr", &fr}}));
  /* Both named, en restated exactly (with its ids), fr changed. */
  Node en_now = In("a1", "en");
  Node fr_now = In("a1", "fr");
  fr_now.Set("title", Text("Salut"));
  std::string before = Dump(GDEFSTOR_MODEL_TRUTH);
  uint64_t rev = 0;
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("a1", 1, {{"en", &en_now}, {"fr", &fr_now}},
      &rev));
  EXPECT_EQ(2u, rev);
  std::string after = Dump(GDEFSTOR_MODEL_TRUTH);
  EXPECT_EQ("", AppendOnly(before, after));
  /* Only fr's root changed: one fr version, no en row at all. */
  EXPECT_EQ(1u, NewRows(before, after, 'I'));
  EXPECT_EQ((std::set<std::string>{HexOf("fr")}), NewRowLangs(before, after));
  EXPECT_EQ((std::vector<std::string>{"1:en,fr", "2:fr"}), RevLangs("a1"));
  for (const std::string & l : Lines(before, 'I')) {
    if (Words(l).back() == HexOf("en")) {
      /* Not closed, not rewritten: the same line, still open. */
      EXPECT_NE(std::string::npos, after.find(l + "\n")) << l;
      EXPECT_EQ("0", Words(l)[5]) << l;
    }
  }
  /* A language left out keeps its tree and gets no row either. */
  Node fr_again = In("a1", "fr");
  fr_again.Set("rank", Integer(9));
  before = after;
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("a1", 2, {{"fr", &fr_again}}, &rev));
  EXPECT_EQ(3u, rev);
  after = Dump(GDEFSTOR_MODEL_TRUTH);
  EXPECT_EQ((std::set<std::string>{HexOf("fr")}), NewRowLangs(before, after));
  EXPECT_EQ(NoIds(en), NoIds(In("a1", "en")));
  /* Every language unchanged: no revision. */
  Node en3 = In("a1", "en");
  Node fr3 = In("a1", "fr");
  before = after;
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("a1", 3, {{"en", &en3}, {"fr", &fr3}},
      &rev));
  EXPECT_EQ(0u, rev);
  EXPECT_EQ(before, Dump(GDEFSTOR_MODEL_TRUTH));
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("a1", 3, {}, &rev));
  EXPECT_EQ(0u, rev);
  EXPECT_EQ(before, Dump(GDEFSTOR_MODEL_TRUTH));
  EXPECT_EQ(3u, Head("a1"));
}

TEST_F(ModelLanguage, AQueryReadsItsOrderAndThenTheSource) {
  ThreeArticles();
  Q q;
  const GDEFSTOR_QueryNode * bonjour = q.Cmp(GDEFSTOR_QUERY_EQ,
      q.Field("title"), q.Values({Text("Bonjour")}));
  EXPECT_EQ(Ids({"a1"}, 1), AskIn("fr", bonjour));
  EXPECT_EQ(Ids({"a2"}, 1), AskIn("en", bonjour));
  /* Two conditions on one entity are about the same language: a1 is
   * "Hello" in en and "Bonjour" in fr, never both in one. */
  const GDEFSTOR_QueryNode * both = q.Op(GDEFSTOR_QUERY_AND, {bonjour,
      q.Cmp(GDEFSTOR_QUERY_EQ, q.Field("title"), q.Values({Text("Hello")}))});
  EXPECT_EQ(Ids({}, 0), AskIn("fr", both));
  EXPECT_EQ(Ids({}, 0), AskIn("en", both));
  /* Multiples and ranges, in the language. */
  EXPECT_EQ(Ids({"a1"}, 1), AskIn("fr", q.Cmp(GDEFSTOR_QUERY_EQ,
      q.Field("tags"), q.Values({Text("nouvelles")}))));
  EXPECT_EQ(Ids({}, 0), AskIn("en", q.Cmp(GDEFSTOR_QUERY_EQ,
      q.Field("tags"), q.Values({Text("nouvelles")}))));
  EXPECT_EQ(Ids({"a2", "a3"}, 2), AskIn("fr", q.Cmp(GDEFSTOR_QUERY_GE,
      q.Field("rank"), q.Values({Integer(2)}))));
  EXPECT_EQ(Ids({"a1", "a3"}, 2), AskIn("en", q.Cmp(GDEFSTOR_QUERY_GE,
      q.Field("rank"), q.Values({Integer(2)}))));
  /* A sort in fr orders by the values shown: Bonjour, then a3's source
   * "Hello", then Salut. */
  EXPECT_EQ(Ids({"a1", "a3", "a2"}, 3), AskIn("fr", nullptr,
      {By(q.Field("title"))}));
  EXPECT_EQ(Ids({"a1", "a3", "a2"}, 3), AskIn("fr", nullptr,
      {By(q.Field("rank")), By(q.Field("title"))}));
  EXPECT_EQ(Ids({"a2", "a3", "a1"}, 3), AskIn("en", nullptr,
      {By(q.Field("rank"))}));
  /* An EXISTS reads the same language, the outer field too: an article
   * whose fr title is another's fr title (none), and en (a1 and a3 share
   * "Hello"). */
  const GDEFSTOR_QueryNode * twin = q.Op(GDEFSTOR_QUERY_EXISTS,
      {q.Op(GDEFSTOR_QUERY_AND, {q.Cmp(GDEFSTOR_QUERY_EQ, q.Field("title"),
           q.Field("title", true)), q.Cmp(GDEFSTOR_QUERY_NE, q.Entity(),
           q.Entity(true))})},
      kArticle);
  EXPECT_EQ(Ids({}, 0), AskIn("fr", twin));
  EXPECT_EQ(Ids({"a1", "a3"}, 2), AskIn("en", twin));
  /* And the count agrees. */
  uint64_t n = 0;
  Chain fr("fr");
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_entity_count(store, kTenant, 2, kArticle,
      std::strlen(kArticle), fr.data(), fr.size(), bonjour, &n));
  EXPECT_EQ(1u, n);
}

TEST_F(ModelLanguage, AnEntityWithNoTreeInTheLanguageIsReadFromItsSource) {
  ThreeArticles();
  Q q;
  /* a3 is "Hello" in en, its source, and has no fr tree. */
  const GDEFSTOR_QueryNode * hello = q.Cmp(GDEFSTOR_QUERY_EQ, q.Field("title"),
      q.Values({Text("Hello")}));
  EXPECT_EQ(Ids({"a1", "a3"}, 2), AskIn("en", hello));
  EXPECT_EQ(Ids({"a3"}, 1), AskIn("fr", hello));
  EXPECT_EQ(Ids({"a1", "a3"}, 2), AskIn("de", hello));
  EXPECT_EQ(Ids({"a1", "a3"}, 2), AskIn("", hello));
  EXPECT_EQ(Ids({"a1", "a2", "a3"}, 3), AskIn("de", q.Cmp(GDEFSTOR_QUERY_GE,
      q.Field("rank"), q.Values({Integer(0)}))));
  EXPECT_EQ(Ids({"a3"}, 1), AskIn("fr", q.Op(GDEFSTOR_QUERY_AND,
      {q.Cmp(GDEFSTOR_QUERY_NE, q.Field("title"), q.Values({Text("Bonjour"),
           Text("Salut")}))})));
  EXPECT_EQ(Ids({"a1", "a2", "a3"}, 3), AskIn("fr", nullptr,
      {By(q.Field("rank"))}));
  EXPECT_EQ(Ids({"a2", "a3", "a1"}, 3), AskIn("fr", nullptr,
      {By(q.Field("rank"), true)}));
}

TEST_F(ModelLanguage, EveryPastRevisionReadsBackInEveryLanguage) {
  ASSERT_EQ(GDEFSTOR_OK, Create(kArticle, "a1"));
  /* rev -> lang -> tree, as written. */
  std::map<uint64_t, std::map<std::string, Node>> want;
  Node en = Article("One", 1, {"x"});
  Node fr = Article("Un", 1);
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("a1", 0, {{"en", &en}, {"fr", &fr}}));
  want[1] = {{"en", NoIds(en)}, {"fr", NoIds(fr)}};
  Node de = Article("Eins", 1, {"y", "z"});
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("a1", 1, {{"de", &de}}));
  want[2] = want[1];
  want[2]["de"] = NoIds(de);
  Node fr2 = In("a1", "fr");
  fr2.Set("title", Text("Une"));
  fr2.Add("tags", One(Text("t")));
  Node en2 = In("a1", "en");
  en2.kids["tags"].clear();
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("a1", 2, {{"fr", &fr2}, {"en", &en2}}));
  want[3] = want[2];
  want[3]["fr"] = NoIds(fr2);
  want[3]["en"] = NoIds(en2);
  ASSERT_EQ(GDEFSTOR_OK, Remove("a1", 3, "de"));
  want[4] = want[3];
  want[4].erase("de");
  for (const auto & r : want) {
    std::vector<std::string> langs;
    for (const auto & kv : r.second) {
      langs.push_back(kv.first);
      EXPECT_EQ(kv.second, NoIds(In("a1", kv.first, r.first)))
          << "rev " << r.first << " " << kv.first;
    }
    EXPECT_EQ(langs, Langs("a1", r.first)) << "rev " << r.first;
  }
  EXPECT_EQ((std::vector<std::string>{"1:en,fr", "2:de", "3:en,fr", "4:de"}),
      RevLangs("a1"));
}

TEST_F(ModelLanguage, RemovingALanguageWritesARevisionAndHistoryKeepsIt) {
  ThreeArticles();
  Q q;
  const GDEFSTOR_QueryNode * bonjour = q.Cmp(GDEFSTOR_QUERY_EQ,
      q.Field("title"), q.Values({Text("Bonjour")}));
  ASSERT_EQ(Ids({"a1"}, 1), AskIn("fr", bonjour));
  Node fr_before = In("a1", "fr");
  std::string before = Dump(GDEFSTOR_MODEL_TRUTH);
  uint64_t rev = 0;
  ASSERT_EQ(GDEFSTOR_OK, Remove("a1", 1, "fr", &rev));
  EXPECT_EQ(2u, rev);
  std::string after = Dump(GDEFSTOR_MODEL_TRUTH);
  EXPECT_EQ("", AppendOnly(before, after));
  EXPECT_EQ(1u, NewRows(before, after, 'R'));
  /* Closed, not deleted, and nothing inserted. */
  EXPECT_EQ(0u, NewRows(before, after, 'I'));
  EXPECT_EQ(Ids({}, 0), AskIn("fr", bonjour));
  EXPECT_EQ((std::vector<std::string>{"en"}), Langs("a1"));
  Node n;
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, TreeIn("a1", "fr", 0, &n));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, TreeIn("a1", "fr", 2, &n));
  EXPECT_EQ(fr_before, In("a1", "fr", 1));
  EXPECT_EQ((std::vector<std::string>{"1:en,fr", "2:fr"}), RevLangs("a1"));
  EXPECT_EQ((std::vector<std::string>{"1:en,fr", "2:fr"}),
      RevLangs("a1", "fr"));
  EXPECT_EQ((std::vector<std::string>{"1:en,fr"}), RevLangs("a1", "en"));
  /* Removing one it does not have writes nothing. */
  ASSERT_EQ(GDEFSTOR_OK, Remove("a1", 2, "fr", &rev));
  EXPECT_EQ(0u, rev);
  ASSERT_EQ(GDEFSTOR_OK, Remove("a1", 2, "de", &rev));
  EXPECT_EQ(0u, rev);
  EXPECT_EQ(after, Dump(GDEFSTOR_MODEL_TRUTH));
  /* A later save starts a new translation, on the same root. */
  Node fr2 = Article("Coucou", 5);
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("a1", 2, {{"fr", &fr2}}, &rev));
  EXPECT_EQ(3u, rev);
  EXPECT_EQ(fr_before.id, In("a1", "fr").id);
  EXPECT_EQ(NoIds(fr2), NoIds(In("a1", "fr")));
  /* The derived state of every language rebuilds to what is live. */
  std::string current = Dump(GDEFSTOR_MODEL_CURRENT);
  ASSERT_EQ(GDEFSTOR_OK, InWrite([&](GDEFSTOR_Write * w) {
    return gdefstor_model_rebuild(w);
  }));
  EXPECT_EQ(current, Dump(GDEFSTOR_MODEL_CURRENT));
}

TEST_F(ModelLanguage, ARevertRestoresEveryLanguage) {
  ASSERT_EQ(GDEFSTOR_OK, Create(kArticle, "a1"));
  Node en = Article("One", 1, {"x"});
  Node fr = Article("Un", 1);
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("a1", 0, {{"en", &en}, {"fr", &fr}}));
  Node en1 = In("a1", "en", 1);
  Node fr1 = In("a1", "fr", 1);
  /* r2: fr removed; r3: de added and en changed; r4: fr back, new root. */
  ASSERT_EQ(GDEFSTOR_OK, Remove("a1", 1, "fr"));
  Node de = Article("Eins", 7);
  Node en3 = In("a1", "en");
  en3.Set("title", Text("Uno"));
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("a1", 2, {{"de", &de}, {"en", &en3}}));
  Node fr4 = Article("Deux", 2);
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("a1", 3, {{"fr", &fr4}}));
  std::string before = Dump(GDEFSTOR_MODEL_TRUTH);
  uint64_t rev = 0;
  GDEFSTOR_RevisionMeta m = Meta("u2", 9000, "revert");
  ASSERT_EQ(GDEFSTOR_OK, InWrite([&](GDEFSTOR_Write * w) {
    return gdefstor_entity_revert(w, "a1", 2, 4, 1, &m, &rev);
  }));
  EXPECT_EQ(5u, rev);
  std::string after = Dump(GDEFSTOR_MODEL_TRUTH);
  EXPECT_EQ("", AppendOnly(before, after));
  /* Exactly revision 1's trees, under their old ids; de is gone. */
  EXPECT_EQ(en1, In("a1", "en"));
  EXPECT_EQ(fr1, In("a1", "fr"));
  EXPECT_EQ((std::vector<std::string>{"en", "fr"}), Langs("a1"));
  EXPECT_EQ("5:de,en,fr", RevLangs("a1").back());
  /* Every revision in between reads as it did. */
  EXPECT_EQ((std::vector<std::string>{"de", "en", "fr"}), Langs("a1", 4));
  EXPECT_EQ(NoIds(fr4), NoIds(In("a1", "fr", 4)));
  /* Reverting to what is current writes nothing. */
  ASSERT_EQ(GDEFSTOR_OK, InWrite([&](GDEFSTOR_Write * w) {
    return gdefstor_entity_revert(w, "a1", 2, 5, 1, &m, &rev);
  }));
  EXPECT_EQ(0u, rev);
}

TEST_F(ModelLanguage, DiffAndHistoryNameTheLanguagesARevisionTouched) {
  ASSERT_EQ(GDEFSTOR_OK, Create(kArticle, "a1"));
  Node en = Article("One", 1);
  Node fr = Article("Un", 1);
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("a1", 0, {{"en", &en}, {"fr", &fr}}));
  Node fr2 = In("a1", "fr");
  fr2.Add("tags", One(Text("t")));
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("a1", 1, {{"fr", &fr2}}));
  auto diff = [&](const char * lang, uint64_t from, uint64_t to) {
    std::vector<std::string> out;
    GDEFSTOR_Diff * d = nullptr;
    EXPECT_EQ(GDEFSTOR_OK, gdefstor_entity_diff(store, kTenant, 2, "a1", 2,
        lang, lang == nullptr ? 0 : std::strlen(lang), from, to, &d));
    for (size_t i = 0; i < gdefstor_diff_count(d); i++) {
      GDEFSTOR_DiffItem x;
      std::memset(&x, 0, sizeof x);
      x.size = sizeof x;
      EXPECT_EQ(GDEFSTOR_OK, gdefstor_diff_item(d, i, &x));
      out.push_back(std::string(x.language, x.language_len) + ":" +
          std::to_string(x.kind) + ":" + std::string(x.field, x.field_len));
    }
    gdefstor_diff_free(d);
    return out;
  };
  const std::string added = std::to_string(GDEFSTOR_DIFF_ADDED);
  EXPECT_EQ((std::vector<std::string>{"fr:" + added + ":tags"}),
      diff(nullptr, 1, 2));
  EXPECT_EQ((std::vector<std::string>{"fr:" + added + ":tags"}),
      diff("fr", 1, 2));
  EXPECT_EQ((std::vector<std::string>{}), diff("en", 1, 2));
  EXPECT_EQ((std::vector<std::string>{"en:" + added + ":"}), diff("en", 0, 1));
  EXPECT_EQ(3u, diff(nullptr, 0, 2).size());
  EXPECT_EQ((std::vector<std::string>{"1:en,fr", "2:fr"}), RevLangs("a1"));
  EXPECT_EQ((std::vector<std::string>{"1:en,fr"}), RevLangs("a1", "en"));
  EXPECT_EQ((std::vector<std::string>{}), RevLangs("a1", "de"));
}

TEST_F(ModelLanguage, ADraftHoldsEveryLanguageItChanges) {
  ASSERT_EQ(GDEFSTOR_OK, Create(kArticle, "a1"));
  Node en = Article("One", 1);
  Node fr = Article("Un", 1);
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("a1", 0, {{"en", &en}, {"fr", &fr}}));
  ASSERT_EQ(GDEFSTOR_OK, Publish("a1"));
  GDEFSTOR_Type * type = nullptr;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_type_get(store, kTenant, 2, kArticle,
      std::strlen(kArticle), &type));
  auto json = [&](const Node & n) {
    GDEFSTOR_Tree * t = Build(n);
    uint8_t * j = nullptr;
    size_t len = 0;
    EXPECT_EQ(GDEFSTOR_OK, gdefstor_tree_to_json(type, t, &j, &len));
    std::string s(reinterpret_cast<const char *>(j), len);
    gdefstor_bytes_free(nullptr, j);
    gdefstor_tree_free(t);
    return s;
  };
  Node fr2 = In("a1", "fr");
  fr2.Set("title", Text("Deux"));
  Node de = Article("Zwei", 2);
  /* Spaces around a tree are kept as put. */
  std::string fr_json = " " + json(fr2) + "\n";
  std::string de_json = json(de);
  GDEFSTOR_DraftTree t[2];
  std::memset(t, 0, sizeof t);
  t[0].size = sizeof t[0];
  t[0].language = "fr";
  t[0].language_len = 2;
  t[0].json = reinterpret_cast<const uint8_t *>(fr_json.data());
  t[0].json_len = fr_json.size();
  t[1] = t[0];
  t[1].language = "de";
  t[1].json = reinterpret_cast<const uint8_t *>(de_json.data());
  t[1].json_len = de_json.size();
  std::string truth = Dump(GDEFSTOR_MODEL_TRUTH);
  ASSERT_EQ(GDEFSTOR_OK, InWrite([&](GDEFSTOR_Write * w) {
    return gdefstor_draft_put(w, nullptr, 0, "a1", 2, 1, kStamp, kStampLen, t, 2);
  }));
  /* One draft for the entity, holding both, in language order, as put. */
  EXPECT_EQ(1u, NewRows(truth, Dump(GDEFSTOR_MODEL_TRUTH), 'D'));
  GDEFSTOR_Draft * d = nullptr;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_draft_get(store, kTenant, 2, "a1", 2, &d));
  GDEFSTOR_DraftInfo info;
  std::memset(&info, 0, sizeof info);
  info.size = sizeof info;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_draft_info(d, &info));
  ASSERT_EQ(2u, info.language_count);
  GDEFSTOR_DraftTree got;
  std::memset(&got, 0, sizeof got);
  got.size = sizeof got;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_draft_tree(d, 0, &got));
  EXPECT_EQ("de", std::string(got.language, got.language_len));
  EXPECT_EQ(de_json, std::string(reinterpret_cast<const char *>(got.json),
      got.json_len));
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_draft_tree(d, 1, &got));
  EXPECT_EQ("fr", std::string(got.language, got.language_len));
  EXPECT_EQ(fr_json, std::string(reinterpret_cast<const char *>(got.json),
      got.json_len));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, gdefstor_draft_tree(d, 2, &got));
  gdefstor_draft_free(d);
  /* Applied: one revision with both; en, left out, keeps its tree. */
  GDEFSTOR_RevisionMeta m = Meta("ed", 7000, "apply");
  uint64_t rev = 0;
  ASSERT_EQ(GDEFSTOR_OK, InWrite([&](GDEFSTOR_Write * w) {
    return gdefstor_draft_apply(w, "a1", 2, &m, &rev);
  }));
  EXPECT_EQ(2u, rev);
  EXPECT_EQ("2:de,fr", RevLangs("a1").back());
  EXPECT_EQ(NoIds(en), NoIds(In("a1", "en")));
  EXPECT_EQ(NoIds(fr2), NoIds(In("a1", "fr")));
  EXPECT_EQ(NoIds(de), NoIds(In("a1", "de")));
  /* A language twice, or a tag that is not one, is refused at put. */
  t[1].language = "fr";
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, InWrite([&](GDEFSTOR_Write * w) {
    return gdefstor_draft_put(w, nullptr, 0, "a1", 2, 2, kStamp, kStampLen, t, 2);
  }));
  t[1].language = "f_r";
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, InWrite([&](GDEFSTOR_Write * w) {
    return gdefstor_draft_put(w, nullptr, 0, "a1", 2, 2, kStamp, kStampLen, t, 2);
  }));
  /* A published record with no revision: the two trees are its first, one
   * of them marked as the source. */
  t[1].language = "de";
  ASSERT_EQ(GDEFSTOR_OK, Create(kArticle, "a9"));
  ASSERT_EQ(GDEFSTOR_OK, Publish("a9"));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, InWrite([&](GDEFSTOR_Write * w) {
    return gdefstor_draft_put(w, nullptr, 0, "a9", 2, 0, kStamp, kStampLen, t,
        2);
  }));
  t[0].is_source = 1;
  ASSERT_EQ(GDEFSTOR_OK, InWrite([&](GDEFSTOR_Write * w) {
    return gdefstor_draft_put(w, nullptr, 0, "a9", 2, 0, kStamp, kStampLen, t,
        2);
  }));
  ASSERT_EQ(GDEFSTOR_OK, InWrite([&](GDEFSTOR_Write * w) {
    return gdefstor_draft_apply(w, "a9", 2, &m, &rev);
  }));
  EXPECT_EQ(1u, rev);
  EXPECT_EQ((std::vector<std::string>{"de", "fr"}), Langs("a9"));
  gdefstor_type_free(type);
}

/* The source language is recorded with the first revision and only there. */
TEST_F(ModelLanguage, TheFirstRevisionRecordsTheSourceLanguage) {
  auto source = [&](const std::string & pid) {
    GDEFSTOR_Entity * e = nullptr;
    EXPECT_EQ(GDEFSTOR_OK, gdefstor_entity_get(store, kTenant, 2, pid.data(),
        pid.size(), &e));
    GDEFSTOR_EntityInfo info;
    std::memset(&info, 0, sizeof info);
    info.size = sizeof info;
    EXPECT_EQ(GDEFSTOR_OK, gdefstor_entity_info(e, &info));
    std::string out(info.source_language == nullptr ? ""
        : info.source_language, info.source_language_len);
    gdefstor_entity_free(e);
    return out;
  };
  /* Two trees of a first revision, @p marks saying which are marked. */
  auto first = [&](const std::string & pid, unsigned marks) {
    Node en = Article("Hello", 1);
    Node fr = Article("Bonjour", 1);
    std::vector<GDEFSTOR_Tree *> trees = {Build(en), Build(fr)};
    GDEFSTOR_LanguageTree lt[2];
    std::memset(lt, 0, sizeof lt);
    lt[0].size = sizeof lt[0];
    lt[0].language = "en";
    lt[0].language_len = 2;
    lt[0].tree = trees[0];
    lt[1] = lt[0];
    lt[1].language = "fr";
    lt[1].tree = trees[1];
    lt[0].is_source = (marks & 1u) != 0;
    lt[1].is_source = (marks & 2u) != 0;
    GDEFSTOR_RevisionMeta m = Meta();
    GDEFSTOR_Result rc = InWrite([&](GDEFSTOR_Write * w) {
      return gdefstor_entity_save_languages(w, pid.data(), pid.size(), 0, &m,
          lt, 2, nullptr);
    });
    for (GDEFSTOR_Tree * t : trees) {
      gdefstor_tree_free(t);
    }
    return rc;
  };
  ASSERT_EQ(GDEFSTOR_OK, Create(kArticle, "a1"));
  EXPECT_EQ("", source("a1"));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, first("a1", 0));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, first("a1", 3));
  ASSERT_EQ(GDEFSTOR_OK, first("a1", 2));
  EXPECT_EQ("fr", source("a1"));
  /* A later save marks the stored source, or nothing. */
  Node en = Article("Hello again", 1);
  GDEFSTOR_Tree * t = Build(en);
  GDEFSTOR_LanguageTree lt;
  std::memset(&lt, 0, sizeof lt);
  lt.size = sizeof lt;
  lt.language = "en";
  lt.language_len = 2;
  lt.tree = t;
  lt.is_source = 1;
  GDEFSTOR_RevisionMeta m = Meta("u1", 2000);
  auto save = [&]() {
    return InWrite([&](GDEFSTOR_Write * w) {
      return gdefstor_entity_save_languages(w, "a1", 2, 1, &m, &lt, 1,
          nullptr);
    });
  };
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, save());
  lt.is_source = 0;
  EXPECT_EQ(GDEFSTOR_OK, save());
  gdefstor_tree_free(t);
  EXPECT_EQ("fr", source("a1"));
  /* The only tree of a first revision is the source without a mark. */
  ASSERT_EQ(GDEFSTOR_OK, Create(kArticle, "a2"));
  Node de = Article("Hallo", 1);
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("a2", 0, {{"de", &de}}));
  EXPECT_EQ("de", source("a2"));
}

/* A draft of a record with no revision says which of its trees is the
 * source. */
TEST_F(ModelLanguage, ADraftCarriesTheSourceLanguage) {
  std::string json;
  {
    GDEFSTOR_Type * type = nullptr;
    ASSERT_EQ(GDEFSTOR_OK, gdefstor_type_get(store, kTenant, 2, kArticle,
        std::strlen(kArticle), &type));
    GDEFSTOR_Tree * t = Build(Article("x", 1));
    uint8_t * j = nullptr;
    size_t len = 0;
    ASSERT_EQ(GDEFSTOR_OK, gdefstor_tree_to_json(type, t, &j, &len));
    json.assign(reinterpret_cast<const char *>(j), len);
    gdefstor_bytes_free(nullptr, j);
    gdefstor_tree_free(t);
    gdefstor_type_free(type);
  }
  GDEFSTOR_DraftTree t[2];
  std::memset(t, 0, sizeof t);
  t[0].size = sizeof t[0];
  t[0].language = "de";
  t[0].language_len = 2;
  t[0].json = reinterpret_cast<const uint8_t *>(json.data());
  t[0].json_len = json.size();
  t[1] = t[0];
  t[1].language = "fr";
  t[1].is_source = 1;
  ASSERT_EQ(GDEFSTOR_OK, Create(kArticle, "a9"));
  ASSERT_EQ(GDEFSTOR_OK, Publish("a9"));
  ASSERT_EQ(GDEFSTOR_OK, InWrite([&](GDEFSTOR_Write * w) {
    return gdefstor_draft_put(w, kArticle, std::strlen(kArticle), "a9", 2, 0,
        kStamp, kStampLen, t, 2);
  }));
  GDEFSTOR_Draft * d = nullptr;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_draft_get(store, kTenant, 2, "a9", 2, &d));
  GDEFSTOR_DraftInfo info;
  std::memset(&info, 0, sizeof info);
  info.size = sizeof info;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_draft_info(d, &info));
  EXPECT_EQ("fr", std::string(info.source_language, info.source_language_len));
  for (size_t i = 0; i < 2; i++) {
    GDEFSTOR_DraftTree got;
    std::memset(&got, 0, sizeof got);
    got.size = sizeof got;
    ASSERT_EQ(GDEFSTOR_OK, gdefstor_draft_tree(d, i, &got));
    EXPECT_EQ(std::string(got.language, got.language_len) == "fr",
        got.is_source != 0);
  }
  gdefstor_draft_free(d);
  GDEFSTOR_RevisionMeta m = Meta();
  ASSERT_EQ(GDEFSTOR_OK, InWrite([&](GDEFSTOR_Write * w) {
    return gdefstor_draft_apply(w, "a9", 2, &m, nullptr);
  }));
  GDEFSTOR_Entity * e = nullptr;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_entity_get(store, kTenant, 2, "a9", 2, &e));
  GDEFSTOR_EntityInfo einfo;
  std::memset(&einfo, 0, sizeof einfo);
  einfo.size = sizeof einfo;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_entity_info(e, &einfo));
  EXPECT_EQ("fr",
      std::string(einfo.source_language, einfo.source_language_len));
  gdefstor_entity_free(e);
}

/* TRANSLATABLE and PER_LANGUAGE: what a declaration may say, what may change,
 * and that a stored type holding them loads. */
TEST_F(ModelLanguage, TheTranslationFlagsAreCheckedAndStored) {
  const unsigned tr = GDEFSTOR_FIELD_TRANSLATABLE;
  const unsigned per = GDEFSTOR_FIELD_PER_LANGUAGE;
  const unsigned many = GDEFSTOR_FIELD_MULTIPLE;
  const int text = GDEFSTOR_FIELD_TEXT;
  auto refused = [&](std::vector<Field> fields) {
    return Declare("site.bad", fields);
  };
  EXPECT_EQ(GDEFSTOR_ERR_INVALID,
      refused({G("g", tr, {F("a", text)})}));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, refused({F("a", text, per)}));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, refused({F("a", text, per | tr | many)}));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID,
      refused({G("g", many | per, {F("a", text, tr)})}));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID,
      refused({G("g", many | per, {F("a", text, per | many)})}));
  Field secret = F("secret", text, GDEFSTOR_FIELD_PERSONAL);
  secret.subject = "who";
  EXPECT_EQ(GDEFSTOR_ERR_INVALID,
      refused({F("who", GDEFSTOR_FIELD_REFERENCE, tr), secret}));

  std::vector<Field> fields = {F("title", text, tr), F("note", text),
      F("tags", text, many | per),
      G("parts", many | per, {F("heading", text)})};
  ASSERT_EQ(GDEFSTOR_OK, Declare("site.page", fields));
  GDEFSTOR_Type * type = nullptr;
  ASSERT_EQ(GDEFSTOR_OK,
      gdefstor_type_get(store, kTenant, 2, "site.page", 9, &type));
  size_t markers = 0;
  for (size_t i = 0; i < gdefstor_type_field_count(type); i++) {
    GDEFSTOR_FieldInfo f;
    std::memset(&f, 0, sizeof f);
    f.size = sizeof f;
    ASSERT_EQ(GDEFSTOR_OK, gdefstor_type_field(type, i, &f));
    std::string path(f.path, f.path_len);
    bool per_field = path == "tags" || path == "parts";
    EXPECT_EQ(per_field, f.marker != UINT32_MAX) << path;
    EXPECT_EQ(per_field, (f.flags & per) != 0) << path;
    EXPECT_EQ(path == "title", (f.flags & tr) != 0) << path;
    markers += f.marker != UINT32_MAX;
  }
  gdefstor_type_free(type);
  EXPECT_EQ(2u, markers);
  /* The same declaration again reads the stored one and writes nothing. */
  std::string before = Dump(GDEFSTOR_MODEL_TRUTH);
  EXPECT_EQ(GDEFSTOR_OK, Declare("site.page", fields));
  EXPECT_EQ(before, Dump(GDEFSTOR_MODEL_TRUTH));
  /* A record of the type saves and reads. */
  ASSERT_EQ(GDEFSTOR_OK, Create("site.page", "p1"));
  Node n;
  n.Set("title", Text("t")).Add("tags", One(Text("a")));
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("p1", 0, {{"en", &n}}));
  EXPECT_EQ(NoIds(n), NoIds(In("p1", "en")));
  /* translatable may turn on, never off; per language never changes. */
  auto with = [&](unsigned note, unsigned title, unsigned tags) {
    return Declare("site.page", {F("title", text, title),
        F("note", text, note), F("tags", text, tags),
        G("parts", many | per, {F("heading", text)})});
  };
  EXPECT_EQ(GDEFSTOR_ERR_UNSUPPORTED, with(0, 0, many | per));
  EXPECT_EQ(GDEFSTOR_ERR_UNSUPPORTED, with(0, tr, many));
  EXPECT_EQ(GDEFSTOR_OK, with(tr, tr, many | per));
  EXPECT_EQ(GDEFSTOR_ERR_UNSUPPORTED, with(0, tr, many | per));
}

TEST_F(ModelLanguage, TagsAreCheckedAndComparedByBytes) {
  ASSERT_EQ(GDEFSTOR_OK, Create(kArticle, "a1"));
  Node en = Article("lower", 1);
  Node EN = Article("upper", 2);
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("a1", 0, {{"en", &en}, {"EN", &EN}}));
  EXPECT_EQ((std::vector<std::string>{"EN", "en"}), Langs("a1"));
  EXPECT_EQ(NoIds(EN), NoIds(In("a1", "EN")));
  EXPECT_EQ(NoIds(en), NoIds(In("a1", "en")));
  std::string truth = Dump(GDEFSTOR_MODEL_TRUTH);
  const std::string longest(GDEFSTOR_MODEL_MAX_LANGUAGE_BYTES, 'x');
  Node any = Article("t", 1);
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("a1", 1, {{longest, &any}, {"pt-BR", &any}}));
  truth = Dump(GDEFSTOR_MODEL_TRUTH);
  for (const std::string & bad : {std::string(""), longest + "x",
           std::string("en_US"), std::string("en US"), std::string("\xc3\xa9"),
           std::string("e\0n", 3)}) {
    EXPECT_EQ(GDEFSTOR_ERR_INVALID, SaveLangs("a1", 2, {{bad, &any}}));
    Node n;
    EXPECT_EQ(GDEFSTOR_ERR_INVALID, TreeIn("a1", bad, 0, &n));
    const GDEFSTOR_QueryLanguage one = {bad.data(), bad.size()};
    uint64_t counted = 0;
    EXPECT_EQ(GDEFSTOR_ERR_INVALID, gdefstor_entity_count(store, kTenant, 2,
        kArticle, std::strlen(kArticle), &one, 1, nullptr, &counted));
  }
  /* A language named twice in one save. */
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, SaveLangs("a1", 2, {{"de", &any},
      {"de", &any}}));
  EXPECT_EQ(truth, Dump(GDEFSTOR_MODEL_TRUTH));
  /* A query of no language reads each source; a count with no list of its
   * languages, and one of too many, are refused. */
  EXPECT_EQ(Ids({"a1"}, 1), Ask(store, kArticle, nullptr, {}, 0, 0, ""));
  uint64_t n = 0;
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, gdefstor_entity_count(store, kTenant, 2,
      kArticle, std::strlen(kArticle), nullptr, 1, nullptr, &n));
  EXPECT_EQ(GDEFSTOR_OK, Ask(store, kArticle, nullptr, {}, 0, 0,
      "a b c d e f g h").rc);
  EXPECT_EQ(GDEFSTOR_ERR_LIMIT, Ask(store, kArticle, nullptr, {}, 0, 0,
      "a b c d e f g h i").rc);
  /* History and diff take a tag or none. */
  GDEFSTOR_History * h = nullptr;
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, gdefstor_entity_history(store, kTenant, 2,
      "a1", 2, "en_US", 5, &h));
  GDEFSTOR_Diff * d = nullptr;
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, gdefstor_entity_diff(store, kTenant, 2,
      "a1", 2, "", 1, 0, 1, &d));
}

TEST_F(ModelLanguage, TheLanguagesOfOneEntityAreCappedWithAnError) {
  ASSERT_EQ(GDEFSTOR_OK, Create(kArticle, "a1"));
  Node any = Article("t", 1);
  std::vector<std::string> tags;
  for (int i = 0; i <= GDEFSTOR_MODEL_MAX_LANGUAGES; i++) {
    char b[16];
    std::snprintf(b, sizeof b, "l%03d", i);
    tags.push_back(b);
  }
  /* One past the cap in one save: refused, nothing written. */
  std::vector<std::pair<std::string, const Node *>> all;
  for (const std::string & t : tags) {
    all.push_back({t, &any});
  }
  std::string truth = Dump(GDEFSTOR_MODEL_TRUTH);
  EXPECT_EQ(GDEFSTOR_ERR_LIMIT, SaveLangs("a1", 0, all));
  EXPECT_EQ(truth, Dump(GDEFSTOR_MODEL_TRUTH));
  /* The cap itself is fine, in one save. */
  all.pop_back();
  uint64_t rev = 0;
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("a1", 0, all, &rev));
  EXPECT_EQ(1u, rev);
  EXPECT_EQ(static_cast<size_t>(GDEFSTOR_MODEL_MAX_LANGUAGES),
      Langs("a1").size());
  /* One more, in a save of its own, is past it. */
  truth = Dump(GDEFSTOR_MODEL_TRUTH);
  EXPECT_EQ(GDEFSTOR_ERR_LIMIT, SaveLangs("a1", 1, {{tags.back(), &any}}));
  EXPECT_EQ(truth, Dump(GDEFSTOR_MODEL_TRUTH));
  /* Removing one and adding another in the same revision stays at it. */
  /* The first listed is the source, which stays: the second goes. */
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("a1", 1, {{tags[1], nullptr},
      {tags.back(), &any}}, &rev));
  EXPECT_EQ(2u, rev);
  EXPECT_EQ(static_cast<size_t>(GDEFSTOR_MODEL_MAX_LANGUAGES),
      Langs("a1").size());
}

class ModelLanguageBlind : public ModelBlind {};

TEST_F(ModelLanguageBlind, BlindRowsAndSubjectsNameTheirLanguage) {
  /* A member whose name each language writes. */
  const char * const kNamed = "site.named";
  std::vector<Field> fields = MemberType();
  fields[0].flags |= GDEFSTOR_FIELD_TRANSLATABLE;
  ASSERT_EQ(GDEFSTOR_OK, Declare(kNamed, fields));
  ASSERT_EQ(GDEFSTOR_OK, Create(kNamed, "m1"));
  Node en = MemberTree("ann", "s1", "x");
  Node fr = MemberTree("anne", "s1", "x");
  std::vector<GDEFSTOR_Tree *> trees = {Build(en), Build(fr)};
  GDEFSTOR_LanguageTree lt[2];
  std::memset(lt, 0, sizeof lt);
  lt[0].size = sizeof lt[0];
  lt[0].language = "en";
  lt[0].language_len = 2;
  lt[0].tree = trees[0];
  lt[1] = lt[0];
  lt[0].is_source = 1;
  lt[1].language = "fr";
  lt[1].tree = trees[1];
  GDEFSTOR_RevisionMeta m = Meta();
  ASSERT_EQ(GDEFSTOR_OK, InWrite([&](GDEFSTOR_Write * w) {
    return gdefstor_entity_save_languages(w, "m1", 2, 0, &m, lt, 2, nullptr);
  }));
  for (GDEFSTOR_Tree * t : trees) {
    gdefstor_tree_free(t);
  }
  /* Blind equality reads the value the order shows. */
  Q q;
  auto blind = [&](const char * lang, const std::string & plain) {
    return Ask(store, kNamed, q.Cmp(GDEFSTOR_QUERY_BLIND, q.Field("name"),
        q.Mac(MacOf(plain))), {}, 0, 0, lang);
  };
  EXPECT_EQ(Ids({"m1"}, 1), blind("en", "ann"));
  EXPECT_EQ(Ids({}, 0), blind("fr", "ann"));
  EXPECT_EQ(Ids({"m1"}, 1), blind("fr", "anne"));
  EXPECT_EQ(Ids({}, 0), blind("de", "anne"));
  EXPECT_EQ(Ids({"m1"}, 1), blind("de", "ann"));
  EXPECT_EQ(Ids({"m1"}, 1), blind("de fr", "anne"));
  EXPECT_EQ(Ids({}, 0), blind("de fr", "ann"));
  /* The history lookup finds every language, each hit naming its own. */
  std::string mac = MacOf("anne");
  GDEFSTOR_BlindHits * h = nullptr;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_blind_history(store, kTenant, 2, kNamed,
      std::strlen(kNamed), "name", 4,
      reinterpret_cast<const uint8_t *>(mac.data()), mac.size(), &h));
  ASSERT_EQ(1u, gdefstor_blind_hits_count(h));
  GDEFSTOR_BlindHit x;
  std::memset(&x, 0, sizeof x);
  x.size = sizeof x;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_blind_hit(h, 0, &x));
  EXPECT_EQ("fr", std::string(x.language, x.language_len));
  gdefstor_blind_hits_free(h);
  /* The subject lookup: both versions, each naming its language. */
  GDEFSTOR_SubjectHits * s = nullptr;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_subject_lookup(store, kTenant, 2, "s1", 2,
      &s));
  std::set<std::string> langs;
  for (size_t i = 0; i < gdefstor_subject_hits_count(s); i++) {
    GDEFSTOR_SubjectHit y;
    std::memset(&y, 0, sizeof y);
    y.size = sizeof y;
    ASSERT_EQ(GDEFSTOR_OK, gdefstor_subject_hit(s, i, &y));
    langs.insert(std::string(y.language, y.language_len));
  }
  gdefstor_subject_hits_free(s);
  EXPECT_EQ((std::set<std::string>{"en", "fr"}), langs);
  /* The dump's blind rows carry the language too; the source's value is in
   * the shared row, which names none. */
  std::set<std::string> blangs;
  for (const std::string & l : Lines(Dump(GDEFSTOR_MODEL_TRUTH), 'B')) {
    blangs.insert(Words(l).back());
  }
  EXPECT_EQ((std::set<std::string>{"-", HexOf("fr")}), blangs);
}

/* ---- shared, translatable and per-language fields ------------------------ */

const char * const kCatalogue = "site.catalogue";

/* A title each language writes; a code, lines and their sku that every
 * language shares; a line's label and a colour that each language writes; and
 * keywords and a line's notes, lists a language has to itself. */
inline std::vector<Field> CatalogueType() {
  return {F("title", GDEFSTOR_FIELD_TEXT, GDEFSTOR_FIELD_TRANSLATABLE),
      F("code", GDEFSTOR_FIELD_TEXT),
      F("colours", GDEFSTOR_FIELD_TEXT,
          GDEFSTOR_FIELD_MULTIPLE | GDEFSTOR_FIELD_TRANSLATABLE),
      F("keywords", GDEFSTOR_FIELD_TEXT,
          GDEFSTOR_FIELD_MULTIPLE | GDEFSTOR_FIELD_PER_LANGUAGE),
      G("lines", GDEFSTOR_FIELD_MULTIPLE,
          {F("sku", GDEFSTOR_FIELD_TEXT),
              F("label", GDEFSTOR_FIELD_TEXT, GDEFSTOR_FIELD_TRANSLATABLE),
              F("notes", GDEFSTOR_FIELD_TEXT, GDEFSTOR_FIELD_MULTIPLE |
                  GDEFSTOR_FIELD_PER_LANGUAGE)})};
}

class ModelShared : public ModelLanguage {
 protected:
  void SetUp() override {
    ModelLanguage::SetUp();
    ASSERT_EQ(GDEFSTOR_OK, Declare(kCatalogue, CatalogueType()));
    ASSERT_EQ(GDEFSTOR_OK, Create(kCatalogue, "c1"));
    Node en;
    en.Set("title", Text("Chair")).Set("code", Text("X1"));
    en.Add("colours", One(Text("red")));
    en.Add("keywords", One(Text("seat")));
    for (const char * sku : {"a", "b", "c"}) {
      Node & l = en.Add("lines");
      l.Set("sku", Text(sku)).Set("label", Text(sku));
    }
    ASSERT_EQ(GDEFSTOR_OK, SaveLangs("c1", 0, {{"en", &en}}));
  }

  /* The source tree as a translation: the shared items by id, with no shared
   * value restated, the translated values marked with @p mark, and no list. */
  Node Translation(const char * mark) {
    Node en = In("c1", "en");
    Node t;
    t.Set("title", Text((std::string("title ") + mark).c_str()));
    for (const Node & c : en.kids["colours"]) {
      Node x = One(Text(mark));
      x.id = c.id;
      t.Add("colours", x);
    }
    for (const Node & l : en.kids["lines"]) {
      Node x;
      x.id = l.id;
      x.Set("label", Text(mark));
      t.Add("lines", x);
    }
    return t;
  }

  uint64_t HeadOf() { return Head("c1"); }
};

TEST_F(ModelShared, ATranslationReadsTheSharedStructure) {
  Node fr = Translation("fr");
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("c1", 1, {{"fr", &fr}}));
  Node got = In("c1", "fr");
  ASSERT_EQ(3u, got.kids["lines"].size());
  EXPECT_EQ("X1", got.vals["code"].b);
  EXPECT_EQ("b", got.kids["lines"][1].vals["sku"].b);
  EXPECT_EQ("fr", got.kids["lines"][1].vals["label"].b);
  EXPECT_EQ(0u, got.kids.count("keywords"));
  /* What was read, saved back, is no revision. */
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("c1", 2, {{"fr", &got}}));
  EXPECT_EQ(2u, HeadOf());
  /* Reordered and removed in the source: so in every language. */
  Node en = In("c1", "en");
  std::vector<Node> & lines = en.kids["lines"];
  std::swap(lines[0], lines[2]);
  lines.pop_back();
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("c1", 2, {{"en", &en}}));
  got = In("c1", "fr");
  ASSERT_EQ(2u, got.kids["lines"].size());
  EXPECT_EQ("c", got.kids["lines"][0].vals["sku"].b);
  EXPECT_EQ("fr", got.kids["lines"][0].vals["label"].b);
  /* An id removed earlier is not there to translate. */
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, SaveLangs("c1", 3, {{"fr", &fr}}));
}

TEST_F(ModelShared, ATranslationMayNotChangeWhatIsShared) {
  Node other = Translation("fr");
  other.Set("code", Text("Y"));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, SaveLangs("c1", 1, {{"fr", &other}}));
  Node added = Translation("fr");
  added.Add("lines").Set("label", Text("new"));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, SaveLangs("c1", 1, {{"fr", &added}}));
  Node sku = Translation("fr");
  sku.kids["lines"][0].Set("sku", Text("z"));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, SaveLangs("c1", 1, {{"fr", &sku}}));
  EXPECT_EQ(1u, HeadOf());
  /* Restated, a shared value is no change to it. */
  Node same = Translation("fr");
  same.Set("code", Text("X1"));
  EXPECT_EQ(GDEFSTOR_OK, SaveLangs("c1", 1, {{"fr", &same}}));
}

TEST_F(ModelShared, AnItemLeftOutOfATranslationClosesItThere) {
  Node fr = Translation("fr");
  fr.kids["lines"][0].Add("notes", One(Text("note")));
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("c1", 1, {{"fr", &fr}}));
  Node less = In("c1", "fr");
  less.kids["lines"].erase(less.kids["lines"].begin());
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("c1", 2, {{"fr", &less}}));
  Node got = In("c1", "fr");
  /* The shared item stays; the translation of it and its list are gone. */
  ASSERT_EQ(3u, got.kids["lines"].size());
  EXPECT_EQ("a", got.kids["lines"][0].vals["sku"].b);
  EXPECT_EQ(0u, got.kids["lines"][0].vals.count("label"));
  EXPECT_EQ(0u, got.kids["lines"][0].kids.count("notes"));
}

TEST_F(ModelShared, ANewLanguageNeedNotTranslateAnything) {
  Node none;
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("c1", 1, {{"de", &none}}));
  EXPECT_EQ((std::vector<std::string>{"de", "en"}), Langs("c1"));
  Node got = In("c1", "de");
  EXPECT_EQ(0u, got.vals.count("title"));
  EXPECT_EQ("X1", got.vals["code"].b);
  EXPECT_EQ(3u, got.kids["lines"].size());
  /* The source cannot be removed; a translation can. */
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, Remove("c1", 2, "en"));
  EXPECT_EQ(GDEFSTOR_OK, Remove("c1", 2, "de"));
  EXPECT_EQ((std::vector<std::string>{"en"}), Langs("c1"));
}

TEST_F(ModelShared, OneSaveOfSourceAndTranslationAgreesWithItself) {
  Node fr = Translation("fr");
  fr.Set("code", Text("X1"));
  fr.kids["lines"][1].Set("sku", Text("b"));
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("c1", 1, {{"fr", &fr}}));
  /* The source reorders, edits a shared value and removes an item; the
   * translation still states what it read. The source's order and values
   * stand, and what names the removed item is left out. */
  Node old = In("c1", "fr");
  Node en = In("c1", "en");
  std::vector<Node> & lines = en.kids["lines"];
  en.Set("code", Text("X2"));
  std::swap(lines[0], lines[1]);
  lines.pop_back();
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("c1", 2, {{"en", &en}, {"fr", &old}}));
  Node got = In("c1", "fr");
  EXPECT_EQ("X2", got.vals["code"].b);
  ASSERT_EQ(2u, got.kids["lines"].size());
  EXPECT_EQ("b", got.kids["lines"][0].vals["sku"].b);
  EXPECT_EQ("a", got.kids["lines"][1].vals["sku"].b);
  EXPECT_EQ("fr", got.kids["lines"][0].vals["label"].b);
}

TEST_F(ModelShared, ALanguageEmptiedIsStillALanguage) {
  Node fr = Translation("fr");
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("c1", 1, {{"fr", &fr}}));
  Node none;
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("c1", 2, {{"fr", &none}}));
  EXPECT_EQ((std::vector<std::string>{"en", "fr"}), Langs("c1"));
  Node got = In("c1", "fr");
  EXPECT_EQ(0u, got.vals.count("title"));
  EXPECT_EQ("X1", got.vals["code"].b);
  ASSERT_EQ(3u, got.kids["lines"].size());
  EXPECT_EQ(0u, got.kids["lines"][0].vals.count("label"));
}

/* The current "I" rows of @p dump in language @p lang ("" for the shared
 * rows). */
inline size_t ItemRows(const std::string & dump, const std::string & lang) {
  size_t n = 0;
  for (const std::string & l : Lines(dump, 'I')) {
    n += Words(l).back() == (lang.empty() ? std::string("-") : HexOf(lang));
  }
  return n;
}

/* The source revision each item of @p lang's tree records, by item id. */
inline std::map<uint64_t, uint64_t> SourceRevisions(GDEFSTOR_Store * store,
    const std::string & pid, const std::string & lang, uint64_t rev = 0) {
  std::map<uint64_t, uint64_t> out;
  GDEFSTOR_Tree * t = nullptr;
  EXPECT_EQ(GDEFSTOR_OK, gdefstor_entity_tree(store, kTenant, 2, pid.data(),
      pid.size(), lang.data(), lang.size(), rev, &t));
  for (size_t i = 0; t != nullptr && i < gdefstor_tree_item_count(t); i++) {
    GDEFSTOR_TreeItem it;
    std::memset(&it, 0, sizeof it);
    it.size = sizeof it;
    EXPECT_EQ(GDEFSTOR_OK, gdefstor_tree_item(t, i, &it));
    out[it.id] = it.source_revision;
  }
  gdefstor_tree_free(t);
  return out;
}

/* One row for an item, whatever the languages; a translation is a row of its
 * own only where it says something; and it closes with its item, in the same
 * revision, for a revert to bring back with it. */
TEST_F(ModelShared, AnItemIsStoredOnceAndItsTranslationClosesWithIt) {
  ASSERT_EQ(GDEFSTOR_OK, Declare("site.recipe", {
      G("steps", GDEFSTOR_FIELD_MULTIPLE,
          {F("minutes", GDEFSTOR_FIELD_INTEGER),
              F("text", GDEFSTOR_FIELD_TEXT, GDEFSTOR_FIELD_TRANSLATABLE)})}));
  ASSERT_EQ(GDEFSTOR_OK, Create("site.recipe", "r1"));
  Node en;
  for (const char * step : {"chop", "boil", "serve"}) {
    en.Add("steps").Set("minutes", Integer(1)).Set("text", Text(step));
  }
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("r1", 0, {{"en", &en}}));
  Node source = In("r1", "en");
  Node fr;
  for (size_t i = 0; i < 3; i++) {
    Node x;
    x.id = source.kids["steps"][i].id;
    if (i == 1) {
      x.Set("text", Text("bouillir"));
    }
    fr.Add("steps", x);
  }
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("r1", 1, {{"fr", &fr}}));
  std::string dump = Dump(GDEFSTOR_MODEL_CURRENT);
  /* The root and three steps; the French root and one step. */
  const size_t shared = ItemRows(dump, "");
  EXPECT_EQ(2u, ItemRows(dump, "fr"));
  Node got = In("r1", "fr");
  ASSERT_EQ(3u, got.kids["steps"].size());
  for (size_t i = 0; i < 3; i++) {
    EXPECT_EQ(source.kids["steps"][i].id, got.kids["steps"][i].id);
    EXPECT_EQ(i == 1 ? 1u : 0u, got.kids["steps"][i].vals.count("text")) << i;
  }
  Node less = source;
  less.kids["steps"].erase(less.kids["steps"].begin() + 1);
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("r1", 2, {{"en", &less}}));
  dump = Dump(GDEFSTOR_MODEL_CURRENT);
  EXPECT_EQ(shared - 1, ItemRows(dump, ""));
  EXPECT_EQ(1u, ItemRows(dump, "fr")) << "the French root row alone";
  /* The revert restores the item with its translation. */
  GDEFSTOR_RevisionMeta m = Meta("u1", 4000, "revert");
  ASSERT_EQ(GDEFSTOR_OK, InWrite([&](GDEFSTOR_Write * w) {
    return gdefstor_entity_revert(w, "r1", 2, 3, 2, &m, nullptr);
  }));
  EXPECT_EQ(got, In("r1", "fr"));
  /* An id the record never had is refused, unlike one this save removes. */
  Node never;
  Node x;
  x.id = 999999;
  never.Add("steps", x);
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, SaveLangs("r1", 4, {{"fr", &never}}));
}

TEST_F(ModelShared, ATranslationMayNotMoveASharedItem) {
  ASSERT_EQ(GDEFSTOR_OK, Declare("site.book", {
      G("sections", GDEFSTOR_FIELD_MULTIPLE,
          {G("rows", GDEFSTOR_FIELD_MULTIPLE,
              {F("text", GDEFSTOR_FIELD_TEXT,
                  GDEFSTOR_FIELD_TRANSLATABLE)})})}));
  ASSERT_EQ(GDEFSTOR_OK, Create("site.book", "b1"));
  Node en;
  en.Add("sections").Add("rows").Set("text", Text("one"));
  en.Add("sections").Add("rows").Set("text", Text("two"));
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("b1", 0, {{"en", &en}}));
  Node fr = In("b1", "en");
  Node moved = fr.kids["sections"][0].kids["rows"][0];
  fr.kids["sections"][0].kids["rows"].clear();
  fr.kids["sections"][1].kids["rows"].push_back(moved);
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, SaveLangs("b1", 1, {{"fr", &fr}}));
  EXPECT_EQ((std::vector<std::string>{"en"}), Langs("b1"));
}

/* A translation leaving an item out drops what it can write of it; a retired
 * field's translation is not the save's to drop. */
TEST_F(ModelShared, AnOmittedItemKeepsItsRetiredTranslation) {
  auto declare = [&](bool old) {
    std::vector<Field> line = {
        F("text", GDEFSTOR_FIELD_TEXT, GDEFSTOR_FIELD_TRANSLATABLE)};
    if (old) {
      line.push_back(F("old", GDEFSTOR_FIELD_TEXT,
          GDEFSTOR_FIELD_TRANSLATABLE));
    }
    return Declare("site.form", {G("lines", GDEFSTOR_FIELD_MULTIPLE, line)});
  };
  ASSERT_EQ(GDEFSTOR_OK, declare(true));
  ASSERT_EQ(GDEFSTOR_OK, Create("site.form", "f1"));
  Node en;
  en.Add("lines").Set("text", Text("t")).Set("old", Text("o"));
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("f1", 0, {{"en", &en}}));
  Node fr = In("f1", "en");
  fr.kids["lines"][0].Set("text", Text("tf")).Set("old", Text("of"));
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("f1", 1, {{"fr", &fr}}));
  ASSERT_EQ(GDEFSTOR_OK, declare(false));
  Node none;
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("f1", 2, {{"fr", &none}}));
  Node got = In("f1", "fr");
  ASSERT_EQ(1u, got.kids["lines"].size());
  EXPECT_EQ(0u, got.kids["lines"][0].vals.count("text"));
  EXPECT_EQ("of", got.kids["lines"][0].vals["old"].b);
}

/* A translation made from an older text says which: its source revision does
 * not follow the source's edits, and a revert restores it with the rows. */
TEST_F(ModelShared, AStaleTranslationKeepsItsSourceRevision) {
  Node fr = Translation("fr");
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("c1", 1, {{"fr", &fr}}));
  std::map<uint64_t, uint64_t> at2 = SourceRevisions(store, "c1", "fr");
  ASSERT_FALSE(at2.empty());
  for (const auto & kv : at2) {
    EXPECT_EQ(2u, kv.second) << "item " << kv.first;
  }
  Node en = In("c1", "en");
  en.Set("title", Text("Seat"));
  en.kids["lines"][0].Set("label", Text("z"));
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("c1", 2, {{"en", &en}}));
  EXPECT_EQ(3u, HeadOf());
  EXPECT_EQ(at2, SourceRevisions(store, "c1", "fr"));
  for (const auto & kv : SourceRevisions(store, "c1", "en")) {
    EXPECT_EQ(0u, kv.second) << "the source translates nothing";
  }
  /* One row translated again records the revision that says it, alone. */
  Node again = In("c1", "fr");
  again.kids["lines"][1].Set("label", Text("fr2"));
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("c1", 3, {{"fr", &again}}));
  std::map<uint64_t, uint64_t> at4 = SourceRevisions(store, "c1", "fr");
  for (const auto & kv : at4) {
    EXPECT_EQ(kv.first == again.kids["lines"][1].id ? 4u : 2u, kv.second)
        << "item " << kv.first;
  }
  EXPECT_EQ(at2, SourceRevisions(store, "c1", "fr", 3));
  GDEFSTOR_RevisionMeta m = Meta("u1", 5000, "revert");
  ASSERT_EQ(GDEFSTOR_OK, InWrite([&](GDEFSTOR_Write * w) {
    return gdefstor_entity_revert(w, "c1", 2, 4, 2, &m, nullptr);
  }));
  EXPECT_EQ(at2, SourceRevisions(store, "c1", "fr"));
  EXPECT_EQ(In("c1", "fr", 2), In("c1", "fr"));
  EXPECT_EQ(In("c1", "en", 2), In("c1", "en"));
  /* A revert to before the language closes its root row too. */
  ASSERT_EQ(GDEFSTOR_OK, InWrite([&](GDEFSTOR_Write * w) {
    return gdefstor_entity_revert(w, "c1", 2, 5, 1, &m, nullptr);
  }));
  EXPECT_EQ((std::vector<std::string>{"en"}), Langs("c1"));
  EXPECT_EQ(0u, ItemRows(Dump(GDEFSTOR_MODEL_CURRENT), "fr"));
}

/* A list a language never wrote differs from one it emptied. */
TEST_F(ModelShared, AnEmptyListIsNotAnAbsentOne) {
  ASSERT_EQ(GDEFSTOR_OK, Declare("site.words", {F("words",
      GDEFSTOR_FIELD_TEXT,
      GDEFSTOR_FIELD_MULTIPLE | GDEFSTOR_FIELD_PER_LANGUAGE)}));
  ASSERT_EQ(GDEFSTOR_OK, Create("site.words", "w1"));
  Node en;
  en.Add("words", One(Text("a")));
  en.Add("words", One(Text("b")));
  Node none;
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("w1", 0, {{"en", &en}}));
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("w1", 1, {{"fr", &none}}));
  GDEFSTOR_Tree * t = Build(none);
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_tree_set_list(t, 0, "words", 5));
  GDEFSTOR_LanguageTree lt;
  std::memset(&lt, 0, sizeof lt);
  lt.size = sizeof lt;
  lt.language = "de";
  lt.language_len = 2;
  lt.tree = t;
  GDEFSTOR_RevisionMeta m = Meta("u1", 2000);
  ASSERT_EQ(GDEFSTOR_OK, InWrite([&](GDEFSTOR_Write * w) {
    return gdefstor_entity_save_languages(w, "w1", 2, 2, &m, &lt, 1, nullptr);
  }));
  gdefstor_tree_free(t);
  auto has = [&](const char * lang) {
    GDEFSTOR_Tree * got = nullptr;
    EXPECT_EQ(GDEFSTOR_OK, gdefstor_entity_tree(store, kTenant, 2, "w1", 2,
        lang, std::strlen(lang), 0, &got));
    int out = -1;
    EXPECT_EQ(GDEFSTOR_OK,
        gdefstor_tree_has_list(got, 0, "words", 5, &out));
    gdefstor_tree_free(got);
    return out;
  };
  EXPECT_NE(0, has("en"));
  EXPECT_EQ(0, has("fr"));
  EXPECT_NE(0, has("de"));
  EXPECT_EQ(0u, In("w1", "de").kids["words"].size());
}

TEST_F(ModelShared, OnlyTheSourceMustHaveARequiredTranslatableField) {
  ASSERT_EQ(GDEFSTOR_OK, Declare("site.needs", {F("title",
      GDEFSTOR_FIELD_TEXT,
      GDEFSTOR_FIELD_REQUIRED | GDEFSTOR_FIELD_TRANSLATABLE)}));
  ASSERT_EQ(GDEFSTOR_OK, Create("site.needs", "n1"));
  Node none;
  Node en;
  en.Set("title", Text("t"));
  auto publish = [&] {
    return InWrite([&](GDEFSTOR_Write * w) {
      return gdefstor_entity_set_state(w, "n1", 2, 1, 0, "u1", 2, 1, nullptr);
    });
  };
  /* The source alone must have it, and only once the record is published. */
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("n1", 0, {{"en", &none}}));
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("n1", 1, {{"fr", &en}}));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, publish());
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("n1", 2, {{"en", &en}}));
  ASSERT_EQ(GDEFSTOR_OK, publish());
  EXPECT_EQ(GDEFSTOR_OK, SaveLangs("n1", 3, {{"fr", &none}}));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, SaveLangs("n1", 4, {{"en", &none}}));
}

/* A per-language list's items are held to their own requirements, in every
 * language; the list itself is required of the source's alone. */
TEST_F(ModelShared, APerLanguageListHoldsItsOwnItems) {
  const unsigned M = GDEFSTOR_FIELD_MULTIPLE;
  const unsigned P = GDEFSTOR_FIELD_PER_LANGUAGE;
  const unsigned R = GDEFSTOR_FIELD_REQUIRED;
  ASSERT_EQ(GDEFSTOR_OK, Declare("site.pl",
      {F("tags", GDEFSTOR_FIELD_TEXT, M | P | R),
          G("words", M | P, {F("w", GDEFSTOR_FIELD_TEXT, R),
              F("x", GDEFSTOR_FIELD_TEXT)})}));
  ASSERT_EQ(GDEFSTOR_OK, Create("site.pl", "p1"));
  auto publish = [&](int on) {
    return InWrite([&](GDEFSTOR_Write * w) {
      return gdefstor_entity_set_state(w, "p1", 2, on, 0, "u1", 2, 1, nullptr);
    });
  };
  Node bare;
  Node tagged;
  tagged.Add("tags", One(Text("a")));
  Node holed = tagged;
  holed.Add("words").Set("x", Text("x"));
  /* The source's list is missing; another language has one. */
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("p1", 0, {{"en", &bare}, {"fr", &tagged}}));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, publish(1));
  /* An item of another language's list is held. */
  ASSERT_EQ(GDEFSTOR_OK,
      SaveLangs("p1", 1, {{"en", &tagged}, {"fr", &holed}}));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, publish(1));
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("p1", 2, {{"fr", &bare}}));
  EXPECT_EQ(GDEFSTOR_OK, publish(1));
}

/* Turning translatable on converts nothing: what was there is the source's. */
TEST_F(ModelShared, AFieldMadeTranslatableKeepsItsValuesAsTheSources) {
  ASSERT_EQ(GDEFSTOR_OK,
      Declare("site.later", {F("note", GDEFSTOR_FIELD_TEXT)}));
  ASSERT_EQ(GDEFSTOR_OK, Create("site.later", "l1"));
  Node en;
  en.Set("note", Text("n"));
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("l1", 0, {{"en", &en}}));
  Node none;
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("l1", 1, {{"fr", &none}}));
  EXPECT_EQ("n", In("l1", "fr").vals["note"].b);
  ASSERT_EQ(GDEFSTOR_OK, Declare("site.later",
      {F("note", GDEFSTOR_FIELD_TEXT, GDEFSTOR_FIELD_TRANSLATABLE)}));
  EXPECT_EQ("n", In("l1", "en").vals["note"].b);
  EXPECT_EQ(0u, In("l1", "fr").vals.count("note"));
}

/* A shared field is the shared value in every language, a translatable one and
 * a per-language list the first language's that has one, and the source's
 * after them. The source here is not "en". */
TEST_F(ModelShared, AQueryNeverReadsPastTheSource) {
  const char * const kMenu = "site.menu";
  ASSERT_EQ(GDEFSTOR_OK, Declare(kMenu, {
      F("title", GDEFSTOR_FIELD_TEXT, GDEFSTOR_FIELD_TRANSLATABLE),
      F("code", GDEFSTOR_FIELD_TEXT),
      F("words", GDEFSTOR_FIELD_TEXT,
          GDEFSTOR_FIELD_MULTIPLE | GDEFSTOR_FIELD_PER_LANGUAGE)}));
  ASSERT_EQ(GDEFSTOR_OK, Create(kMenu, "m1"));
  Node fr;
  fr.Set("title", Text("soupe")).Set("code", Text("k"));
  fr.Add("words", One(Text("chaud")));
  Node de;
  de.Set("title", Text("Suppe"));
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("m1", 0, {{"fr", &fr}, {"de", &de}}));
  Q q;
  auto found = [&](const char * lang, const char * field, const char * v) {
    return Ask(store, kMenu, q.Cmp(GDEFSTOR_QUERY_EQ, q.Field(field),
        q.Values({Text(v)})), {}, 0, 0, lang);
  };
  const Answer one = Ids({"m1"}, 1);
  const Answer none = Ids({}, 0);
  EXPECT_EQ(one, found("fr", "title", "soupe"));
  EXPECT_EQ(one, found("de", "title", "Suppe"));
  EXPECT_EQ(none, found("de", "title", "soupe"));
  EXPECT_EQ(one, found("en", "title", "soupe"));
  /* The source stops the order: nothing after it is read. */
  EXPECT_EQ(one, found("en fr de", "title", "soupe"));
  EXPECT_EQ(one, found("en de fr", "title", "Suppe"));
  for (const char * lang : {"fr", "de", "en"}) {
    EXPECT_EQ(one, found(lang, "code", "k")) << lang;
  }
  EXPECT_EQ(one, found("fr", "words", "chaud"));
  EXPECT_EQ(one, found("de", "words", "chaud"));
  EXPECT_EQ(one, found("en", "words", "chaud"));
}

/* A translation of a personal value is about the person the record names: it
 * closes when the record names another, unless the save seals one for them,
 * and history keeps what it said. */
TEST_F(ModelLanguageBlind, AChangedSubjectClosesTheTranslation) {
  Field note = F("note", GDEFSTOR_FIELD_TEXT,
      GDEFSTOR_FIELD_PERSONAL | GDEFSTOR_FIELD_TRANSLATABLE);
  note.subject = "donor";
  ASSERT_EQ(GDEFSTOR_OK, Declare("site.thanks",
      {F("donor", GDEFSTOR_FIELD_REFERENCE), note}));
  ASSERT_EQ(GDEFSTOR_OK, Create("site.thanks", "t1"));
  auto source = [&](const char * donor, const char * sealed_for) {
    Node n;
    n.Set("donor", Ref(donor));
    Seal(n, "note", "thanks", sealed_for);
    return n;
  };
  auto translated = [&](const char * sealed_for) {
    Node n;
    Seal(n, "note", "merci", sealed_for);
    return n;
  };
  auto save = [&](uint64_t base, const Node * en, const Node * fr) {
    std::vector<GDEFSTOR_Tree *> trees;
    std::vector<GDEFSTOR_LanguageTree> lt;
    const std::pair<const char *, const Node *> each[] = {{"en", en},
        {"fr", fr}};
    for (const auto & l : each) {
      if (l.second == nullptr) {
        continue;
      }
      GDEFSTOR_LanguageTree x;
      std::memset(&x, 0, sizeof x);
      x.size = sizeof x;
      x.language = l.first;
      x.language_len = 2;
      trees.push_back(Build(*l.second));
      x.tree = trees.back();
      x.is_source = base == 0 && lt.empty();
      lt.push_back(x);
    }
    GDEFSTOR_RevisionMeta m = Meta("u1", 1000 + static_cast<int>(base));
    GDEFSTOR_Result rc = InWrite([&](GDEFSTOR_Write * w) {
      return gdefstor_entity_save_languages(w, "t1", 2, base, &m, lt.data(),
          lt.size(), nullptr);
    });
    for (GDEFSTOR_Tree * t : trees) {
      gdefstor_tree_free(t);
    }
    return rc;
  };
  auto french = [&](uint64_t rev) {
    GDEFSTOR_Tree * t = nullptr;
    EXPECT_EQ(GDEFSTOR_OK, gdefstor_entity_tree(store, kTenant, 2, "t1", 2,
        "fr", 2, rev, &t));
    size_t n = t == nullptr ? 0 : Read(t).vals.count("note");
    gdefstor_tree_free(t);
    return n;
  };
  Node en = source("s1", "s1");
  Node fr = translated("s1");
  ASSERT_EQ(GDEFSTOR_OK, save(0, &en, &fr));
  EXPECT_EQ(1u, french(0));
  en = source("s2", "s2");
  ASSERT_EQ(GDEFSTOR_OK, save(1, &en, nullptr));
  EXPECT_EQ(0u, french(0));
  EXPECT_EQ(1u, french(1));
  en = source("s3", "s3");
  fr = translated("s3");
  ASSERT_EQ(GDEFSTOR_OK, save(2, &en, &fr));
  EXPECT_EQ(1u, french(0));
  /* The source's own value must be sealed for the new subject. */
  en = source("s4", "s3");
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, save(3, &en, nullptr));
}

/* Save one built tree as @p lang, recording @p source_revision (0: this
 * save's); the tree is freed. */
inline GDEFSTOR_Result SaveTreeAs(GDEFSTOR_Store * store,
    const std::string & pid, uint64_t base, const std::string & lang,
    GDEFSTOR_Tree * t, uint64_t source_revision = 0) {
  GDEFSTOR_LanguageTree lt;
  std::memset(&lt, 0, sizeof lt);
  lt.size = sizeof lt;
  lt.language = lang.data();
  lt.language_len = lang.size();
  lt.tree = t;
  lt.source_revision = source_revision;
  GDEFSTOR_RevisionMeta m = Meta("u1", 7000 + static_cast<int64_t>(base));
  GDEFSTOR_Result rc = snapshot_fixture::InWrite(store, kTenant,
      [&](GDEFSTOR_Write * w) {
    return gdefstor_entity_save_languages(w, pid.data(), pid.size(), base, &m,
        &lt, 1, nullptr);
  });
  gdefstor_tree_free(t);
  return rc;
}

/* Whether @p pid's tree in @p lang has the list "words". */
inline int HasWords(GDEFSTOR_Store * store, const std::string & pid,
    const std::string & lang, uint64_t rev = 0) {
  GDEFSTOR_Tree * t = nullptr;
  EXPECT_EQ(GDEFSTOR_OK, gdefstor_entity_tree(store, kTenant, 2, pid.data(),
      pid.size(), lang.data(), lang.size(), rev, &t));
  int out = -1;
  EXPECT_EQ(GDEFSTOR_OK, gdefstor_tree_has_list(t, 0, "words", 5, &out));
  gdefstor_tree_free(t);
  return out;
}

/* "what/field" of each item of the diff of @p lang from @p from to @p to. */
inline std::vector<std::string> DiffOf(GDEFSTOR_Store * store,
    const std::string & pid, const std::string & lang, uint64_t from,
    uint64_t to) {
  std::vector<std::string> out;
  GDEFSTOR_Diff * d = nullptr;
  EXPECT_EQ(GDEFSTOR_OK, gdefstor_entity_diff(store, kTenant, 2, pid.data(),
      pid.size(), lang.data(), lang.size(), from, to, &d));
  for (size_t i = 0; i < gdefstor_diff_count(d); i++) {
    GDEFSTOR_DiffItem x;
    std::memset(&x, 0, sizeof x);
    x.size = sizeof x;
    EXPECT_EQ(GDEFSTOR_OK, gdefstor_diff_item(d, i, &x));
    out.push_back(std::to_string(x.kind) + ":" + std::to_string(x.what) + ":" +
        std::string(x.field, x.field_len));
  }
  gdefstor_diff_free(d);
  return out;
}

/* An item of a translatable multiple a translation says nothing of is written
 * {"@id":n}, and both a tree's JSON and a draft read it back. */
TEST_F(ModelShared, AnUntranslatedItemRoundTripsThroughJsonAndADraft) {
  ASSERT_EQ(GDEFSTOR_OK, Declare("site.tones", {F("tones", GDEFSTOR_FIELD_TEXT,
      GDEFSTOR_FIELD_MULTIPLE | GDEFSTOR_FIELD_TRANSLATABLE)}));
  ASSERT_EQ(GDEFSTOR_OK, Create("site.tones", "n1"));
  Node en;
  en.Add("tones", One(Text("red")));
  en.Add("tones", One(Text("blue")));
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("n1", 0, {{"en", &en}}));
  Node none;
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("n1", 1, {{"fr", &none}}));
  Node fr = In("n1", "fr");
  ASSERT_EQ(2u, fr.kids["tones"].size());
  fr.kids["tones"][1].Set("", Text("bleu"));
  GDEFSTOR_Type * type = nullptr;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_type_get(store, kTenant, 2, "site.tones", 10,
      &type));
  GDEFSTOR_Tree * t = Build(fr);
  uint8_t * j = nullptr;
  size_t len = 0;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_tree_to_json(type, t, &j, &len));
  gdefstor_tree_free(t);
  GDEFSTOR_Tree * back = nullptr;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_tree_from_json(type, j, len, nullptr, &back))
      << std::string(reinterpret_cast<const char *>(j), len);
  Node got = Read(back);
  gdefstor_tree_free(back);
  ASSERT_EQ(2u, got.kids["tones"].size());
  EXPECT_EQ(fr.kids["tones"][0], got.kids["tones"][0]);
  EXPECT_EQ(fr.kids["tones"][1], got.kids["tones"][1]);
  GDEFSTOR_DraftTree d;
  std::memset(&d, 0, sizeof d);
  d.size = sizeof d;
  d.language = "fr";
  d.language_len = 2;
  d.json = j;
  d.json_len = len;
  ASSERT_EQ(GDEFSTOR_OK, Publish("n1"));
  ASSERT_EQ(GDEFSTOR_OK, InWrite([&](GDEFSTOR_Write * w) {
    return gdefstor_draft_put(w, nullptr, 0, "n1", 2, 2, kStamp, kStampLen, &d,
        1);
  }));
  GDEFSTOR_RevisionMeta m = Meta("u1", 8000);
  ASSERT_EQ(GDEFSTOR_OK, InWrite([&](GDEFSTOR_Write * w) {
    return gdefstor_draft_apply(w, "n1", 2, &m, nullptr);
  }));
  got = In("n1", "fr");
  EXPECT_EQ(0u, got.kids["tones"][0].vals.count(""));
  EXPECT_EQ("bleu", got.kids["tones"][1].vals[""].b);
  gdefstor_bytes_free(nullptr, j);
  gdefstor_type_free(type);
}

/* A list dropped with its items is not the same difference as one emptied. */
TEST_F(ModelShared, ADroppedListDiffersFromAnEmptiedOne) {
  ASSERT_EQ(GDEFSTOR_OK, Declare("site.words", {F("words",
      GDEFSTOR_FIELD_TEXT,
      GDEFSTOR_FIELD_MULTIPLE | GDEFSTOR_FIELD_PER_LANGUAGE)}));
  Node en;
  en.Add("words", One(Text("a")));
  auto diff = [&](const std::string & pid, bool keep) {
    EXPECT_EQ(GDEFSTOR_OK, Create("site.words", pid.c_str()));
    EXPECT_EQ(GDEFSTOR_OK, SaveLangs(pid, 0, {{"en", &en}}));
    GDEFSTOR_Tree * t = Build(Node());
    if (keep) {
      EXPECT_EQ(GDEFSTOR_OK, gdefstor_tree_set_list(t, 0, "words", 5));
    }
    EXPECT_EQ(GDEFSTOR_OK, SaveTreeAs(store, pid, 1, "en", t));
    EXPECT_EQ(keep ? 1 : 0, HasWords(store, pid, "en") != 0 ? 1 : 0);
    return DiffOf(store, pid, "en", 1, 2);
  };
  std::vector<std::string> emptied = diff("w1", true);
  std::vector<std::string> dropped = diff("w2", false);
  EXPECT_EQ(1u, emptied.size());
  EXPECT_EQ(2u, dropped.size());
}

/* No list, an empty one and one with items are three states, each a revision
 * with a difference from the one before. */
TEST_F(ModelShared, AListGoesFromAbsentToEmptyToItemsAndBack) {
  ASSERT_EQ(GDEFSTOR_OK, Declare("site.words", {F("words",
      GDEFSTOR_FIELD_TEXT,
      GDEFSTOR_FIELD_MULTIPLE | GDEFSTOR_FIELD_PER_LANGUAGE)}));
  ASSERT_EQ(GDEFSTOR_OK, Create("site.words", "w1"));
  Node none;
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("w1", 0, {{"en", &none}}));
  auto empty = [&](uint64_t base) {
    GDEFSTOR_Tree * t = Build(none);
    EXPECT_EQ(GDEFSTOR_OK, gdefstor_tree_set_list(t, 0, "words", 5));
    return SaveTreeAs(store, "w1", base, "en", t);
  };
  Node some;
  some.Add("words", One(Text("a")));
  ASSERT_EQ(GDEFSTOR_OK, empty(1));
  ASSERT_EQ(GDEFSTOR_OK, SaveTreeAs(store, "w1", 2, "en", Build(some)));
  ASSERT_EQ(GDEFSTOR_OK, empty(3));
  ASSERT_EQ(GDEFSTOR_OK, SaveTreeAs(store, "w1", 4, "en", Build(none)));
  EXPECT_EQ(5u, Head("w1"));
  const bool has[] = {false, true, true, true, false};
  for (uint64_t r = 1; r <= 5; r++) {
    EXPECT_EQ(has[r - 1], HasWords(store, "w1", "en", r) != 0) << r;
    if (r > 1) {
      EXPECT_FALSE(DiffOf(store, "w1", "en", r - 1, r).empty()) << r;
    }
  }
}

/* A draft's empty list is applied, for a new language and for one that had no
 * list. */
TEST_F(ModelShared, ADraftsEmptyListIsApplied) {
  ASSERT_EQ(GDEFSTOR_OK, Declare("site.words", {F("words",
      GDEFSTOR_FIELD_TEXT,
      GDEFSTOR_FIELD_MULTIPLE | GDEFSTOR_FIELD_PER_LANGUAGE)}));
  ASSERT_EQ(GDEFSTOR_OK, Create("site.words", "w1"));
  Node none;
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("w1", 0, {{"en", &none}}));
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("w1", 1, {{"fr", &none}}));
  GDEFSTOR_Type * type = nullptr;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_type_get(store, kTenant, 2, "site.words", 10,
      &type));
  GDEFSTOR_Tree * t = Build(none);
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_tree_set_list(t, 0, "words", 5));
  uint8_t * j = nullptr;
  size_t len = 0;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_tree_to_json(type, t, &j, &len));
  gdefstor_tree_free(t);
  GDEFSTOR_DraftTree d[2];
  std::memset(d, 0, sizeof d);
  d[0].size = sizeof d[0];
  d[0].language = "de";
  d[0].language_len = 2;
  d[0].json = j;
  d[0].json_len = len;
  d[1] = d[0];
  d[1].language = "fr";
  ASSERT_EQ(GDEFSTOR_OK, Publish("w1"));
  ASSERT_EQ(GDEFSTOR_OK, InWrite([&](GDEFSTOR_Write * w) {
    return gdefstor_draft_put(w, nullptr, 0, "w1", 2, 2, kStamp, kStampLen, d,
        2);
  }));
  GDEFSTOR_RevisionMeta m = Meta("u1", 8000);
  ASSERT_EQ(GDEFSTOR_OK, InWrite([&](GDEFSTOR_Write * w) {
    return gdefstor_draft_apply(w, "w1", 2, &m, nullptr);
  }));
  EXPECT_NE(0, HasWords(store, "w1", "de"));
  EXPECT_NE(0, HasWords(store, "w1", "fr"));
  EXPECT_EQ(0, HasWords(store, "w1", "en"));
  gdefstor_bytes_free(nullptr, j);
  gdefstor_type_free(type);
}

/* A source revision a caller states is recorded; one past the save's own is
 * refused; recording another is a difference of its own. */
TEST_F(ModelShared, AStatedSourceRevisionIsRecorded) {
  Node fr = Translation("fr");
  EXPECT_EQ(GDEFSTOR_ERR_INVALID,
      SaveTreeAs(store, "c1", 1, "fr", Build(fr), 3));
  EXPECT_EQ(1u, HeadOf());
  ASSERT_EQ(GDEFSTOR_OK, SaveTreeAs(store, "c1", 1, "fr", Build(fr), 1));
  for (const auto & kv : SourceRevisions(store, "c1", "fr")) {
    EXPECT_EQ(1u, kv.second) << "item " << kv.first;
  }
  Node same = In("c1", "fr");
  ASSERT_EQ(GDEFSTOR_OK, SaveTreeAs(store, "c1", 2, "fr", Build(same), 3));
  EXPECT_EQ(3u, HeadOf());
  for (const auto & kv : SourceRevisions(store, "c1", "fr")) {
    EXPECT_EQ(3u, kv.second) << "item " << kv.first;
  }
  std::vector<std::string> d = DiffOf(store, "c1", "fr", 2, 3);
  ASSERT_FALSE(d.empty());
  const std::string only = std::to_string(GDEFSTOR_DIFF_CHANGED) + ":" +
      std::to_string(GDEFSTOR_DIFF_SOURCE_REVISION) + ":";
  for (const std::string & x : d) {
    EXPECT_EQ(0u, x.find(only)) << x;
  }
}

/* An item restated under a retired group names only lists the type has. */
TEST_F(ModelShared, ARestatedItemsListNamesAreChecked) {
  ASSERT_EQ(GDEFSTOR_OK, Declare("site.old", {
      F("title", GDEFSTOR_FIELD_TEXT),
      G("lines", GDEFSTOR_FIELD_MULTIPLE, {F("p", GDEFSTOR_FIELD_TEXT)})}));
  ASSERT_EQ(GDEFSTOR_OK, Create("site.old", "o1"));
  Node en;
  en.Set("title", Text("t"));
  en.Add("lines").Set("p", Text("x"));
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("o1", 0, {{"en", &en}}));
  ASSERT_EQ(GDEFSTOR_OK,
      Declare("site.old", {F("title", GDEFSTOR_FIELD_TEXT)}));
  Node now = In("o1", "en");
  now.Set("title", Text("u"));
  GDEFSTOR_Tree * t = Build(now);
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_tree_set_list(t, 1, "nope", 4));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, SaveTreeAs(store, "o1", 1, "en", t));
  EXPECT_EQ(GDEFSTOR_OK, SaveTreeAs(store, "o1", 1, "en", Build(now)));
}

/* Another subject closes another language's personal values: its own
 * per-language list, and its translations of a translatable multiple. */
TEST_F(ModelLanguageBlind, AChangedSubjectClosesListsInOtherLanguages) {
  Field notes = F("notes", GDEFSTOR_FIELD_TEXT, GDEFSTOR_FIELD_PERSONAL |
      GDEFSTOR_FIELD_MULTIPLE | GDEFSTOR_FIELD_PER_LANGUAGE);
  notes.subject = "donor";
  Field tags = F("tags", GDEFSTOR_FIELD_TEXT, GDEFSTOR_FIELD_PERSONAL |
      GDEFSTOR_FIELD_MULTIPLE | GDEFSTOR_FIELD_TRANSLATABLE);
  tags.subject = "donor";
  ASSERT_EQ(GDEFSTOR_OK, Declare("site.gift",
      {F("donor", GDEFSTOR_FIELD_REFERENCE), notes, tags}));
  ASSERT_EQ(GDEFSTOR_OK, Create("site.gift", "g1"));
  auto sealed = [&](const char * plain, const char * subject) {
    Node x;
    Seal(x, "", plain, subject);
    return x;
  };
  Node en;
  en.Set("donor", Ref("s1"));
  en.Add("notes", sealed("a", "s1"));
  en.Add("tags", sealed("b", "s1"));
  ASSERT_EQ(GDEFSTOR_OK, SaveTreeAs(store, "g1", 0, "en", Build(en)));
  auto in = [&](const char * lang, uint64_t rev = 0) {
    GDEFSTOR_Tree * t = nullptr;
    EXPECT_EQ(GDEFSTOR_OK, gdefstor_entity_tree(store, kTenant, 2, "g1", 2,
        lang, 2, rev, &t));
    Node n = t == nullptr ? Node() : Read(t);
    gdefstor_tree_free(t);
    return n;
  };
  Node source = in("en");
  Node fr;
  fr.Add("notes", sealed("c", "s1"));
  Node tag = sealed("d", "s1");
  tag.id = source.kids["tags"][0].id;
  fr.Add("tags", tag);
  ASSERT_EQ(GDEFSTOR_OK, SaveTreeAs(store, "g1", 1, "fr", Build(fr)));
  Node before = in("fr");
  ASSERT_EQ(1u, before.kids["notes"].size());
  ASSERT_EQ(1u, before.kids["tags"][0].vals.count(""));
  Node next = in("en");
  next.Set("donor", Ref("s2"));
  Seal(next.kids["notes"][0], "", "a", "s2");
  Seal(next.kids["tags"][0], "", "b", "s2");
  ASSERT_EQ(GDEFSTOR_OK, SaveTreeAs(store, "g1", 2, "en", Build(next)));
  Node after = in("fr");
  EXPECT_EQ(0u, after.kids["notes"].size());
  ASSERT_EQ(1u, after.kids["tags"].size());
  EXPECT_EQ(0u, after.kids["tags"][0].vals.count(""));
  GDEFSTOR_Tree * t = nullptr;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_entity_tree(store, kTenant, 2, "g1", 2, "fr",
      2, 0, &t));
  int has = -1;
  EXPECT_EQ(GDEFSTOR_OK, gdefstor_tree_has_list(t, 0, "notes", 5, &has));
  EXPECT_EQ(0, has);
  gdefstor_tree_free(t);
  EXPECT_EQ(before, in("fr", 2));
}

/* ---- the sweep ------------------------------------------------------------ */

class ModelLanguageSweep : public ModelLanguage {};

TEST_F(ModelLanguageSweep, SeededHistoriesAgreeWithAModel) {
  const std::vector<std::string> kLangs = {"de", "en", "fr"};
  const std::vector<std::string> kTitles = {"a", "b", "c"};
  const int kEntities = 4;
  const int kSteps = 30;
  for (uint32_t seed = 1; seed <= 3; seed++) {
    SCOPED_TRACE("seed " + std::to_string(seed));
    const std::string run = "s" + std::to_string(seed);
    /* A type per seed, so each run's queries see only its own entities. */
    const std::string type = "site.sweep" + std::to_string(seed);
    ASSERT_EQ(GDEFSTOR_OK, Declare(type, ArticleType()));
    std::mt19937 rng(seed);
    auto pick = [&](size_t n) {
      return static_cast<size_t>(rng() % n);
    };
    /* entity -> revision -> language -> (title, rank). */
    typedef std::map<std::string, std::pair<std::string, int64_t>> State;
    std::vector<std::vector<State>> hist(kEntities);
    std::vector<std::vector<std::string>> touched(kEntities);
    /* Each entity's source language: the first tree of its first revision. */
    std::vector<std::string> source(kEntities);
    for (int e = 0; e < kEntities; e++) {
      std::string pid = run + "e" + std::to_string(e);
      ASSERT_EQ(GDEFSTOR_OK, Create(type, pid));
      hist[e].push_back(State());
    }
    for (int step = 0; step < kSteps; step++) {
      int e = static_cast<int>(pick(kEntities));
      std::string pid = run + "e" + std::to_string(e);
      uint64_t head = hist[e].size() - 1;
      State now = hist[e].back();
      State next = now;
      int what = static_cast<int>(pick(10));
      uint64_t rev = 0;
      if (what < 7 || now.empty()) {
        /* A save of one to three languages, some perhaps unchanged. */
        std::vector<std::pair<std::string, const Node *>> langs;
        std::deque<Node> nodes;
        std::vector<std::string> order = kLangs;
        std::shuffle(order.begin(), order.end(), rng);
        size_t n = 1 + pick(3);
        for (size_t k = 0; k < n; k++) {
          const std::string & l = order[k];
          std::pair<std::string, int64_t> v = now.count(l) != 0
              ? now[l] : std::make_pair(kTitles[pick(3)],
                             static_cast<int64_t>(pick(3)));
          if (pick(3) != 0) {
            v.first = kTitles[pick(3)];
            v.second = static_cast<int64_t>(pick(3));
          }
          next[l] = v;
          nodes.push_back(Article(v.first.c_str(), v.second));
          langs.push_back({l, &nodes.back()});
        }
        ASSERT_EQ(GDEFSTOR_OK, SaveLangs(pid, head, langs, &rev));
        if (head == 0) {
          source[e] = order[0];
        }
      } else if (what < 9) {
        const std::string & l = kLangs[pick(3)];
        if (l == source[e]) {
          continue;
        }
        next.erase(l);
        ASSERT_EQ(GDEFSTOR_OK, Remove(pid, head, l, &rev));
      } else {
        uint64_t to = 1 + pick(static_cast<size_t>(head == 0 ? 1 : head));
        if (head == 0) {
          continue;
        }
        next = hist[e][to];
        GDEFSTOR_RevisionMeta m = Meta("u2", 3000, "revert");
        ASSERT_EQ(GDEFSTOR_OK, InWrite([&](GDEFSTOR_Write * w) {
          return gdefstor_entity_revert(w, pid.data(), pid.size(), head, to,
              &m, &rev);
        }));
      }
      std::string langs;
      for (const std::string & l : kLangs) {
        if (now.count(l) != next.count(l) ||
            (now.count(l) != 0 && now[l] != next[l])) {
          langs += (langs.empty() ? "" : ",") + l;
        }
      }
      if (langs.empty()) {
        ASSERT_EQ(0u, rev) << "step " << step;
        continue;
      }
      ASSERT_EQ(head + 1, rev) << "step " << step;
      hist[e].push_back(next);
      touched[e].push_back(std::to_string(rev) + ":" + langs);
    }
    for (int e = 0; e < kEntities; e++) {
      std::string pid = run + "e" + std::to_string(e);
      EXPECT_EQ(touched[e], RevLangs(pid)) << pid;
      for (uint64_t r = 1; r < hist[e].size(); r++) {
        std::vector<std::string> want;
        for (const auto & kv : hist[e][r]) {
          want.push_back(kv.first);
          Node n = NoIds(In(pid, kv.first, r));
          EXPECT_EQ(NoIds(Article(kv.second.first.c_str(), kv.second.second)),
              n) << pid << " r" << r << " " << kv.first;
        }
        EXPECT_EQ(want, Langs(pid, r)) << pid << " r" << r;
      }
    }
    /* Queries in each language: title = t, sorted by rank, then title. */
    for (const std::string & l : kLangs) {
      for (const std::string & t : kTitles) {
        std::vector<std::pair<std::pair<int64_t, std::string>, int>> rows;
        for (int e = 0; e < kEntities; e++) {
          const State & s = hist[e].back();
          auto it = s.find(l);
          if (it == s.end()) {
            it = s.find(source[e]);
          }
          if (it != s.end() && it->second.first == t) {
            rows.push_back({{it->second.second, it->second.first}, e});
          }
        }
        std::sort(rows.begin(), rows.end());
        std::vector<std::string> ids;
        for (const auto & r : rows) {
          ids.push_back(run + "e" + std::to_string(r.second));
        }
        Q q;
        EXPECT_EQ(Ids(ids, ids.size()), Ask(store, type.c_str(), q.Cmp(
            GDEFSTOR_QUERY_EQ, q.Field("title"), q.Values({Text(t.c_str())})),
            {By(q.Field("rank")), By(q.Field("title"))}, 0, 0, l.c_str()))
            << l << " " << t;
      }
      /* A sort over every entity: no tree in the language sorts as its
       * source. */
      std::vector<std::pair<std::pair<int, int64_t>, int>> rows;
      for (int e = 0; e < kEntities; e++) {
        const State & s = hist[e].back();
        auto it = s.find(l);
        if (it == s.end()) {
          it = s.find(source[e]);
        }
        rows.push_back({{it == s.end() ? 0 : 1,
            it == s.end() ? 0 : it->second.second}, e});
      }
      std::sort(rows.begin(), rows.end());
      std::vector<std::string> ids;
      for (const auto & r : rows) {
        ids.push_back(run + "e" + std::to_string(r.second));
      }
      Q q;
      EXPECT_EQ(Ids(ids, ids.size()), Ask(store, type.c_str(), nullptr,
          {By(q.Field("rank"))}, 0, 0, l.c_str())) << l;
    }
  }
}

/* One record of the shared sweep's model: the source's content, and what
 * each translation has of its own. */
struct SharedModel {
  struct Line {
    uint64_t id;
    std::string sku;
    std::string label; /* the source's */
    std::vector<std::string> notes; /* the source's own list */
  };
  struct Own {
    std::string title; /* empty: none */
    std::map<uint64_t, std::string> labels;
    std::vector<std::string> keywords;
    std::map<uint64_t, std::vector<std::string>> notes; /* by line */
    bool operator==(const Own & o) const {
      return title == o.title && labels == o.labels &&
          keywords == o.keywords && notes == o.notes;
    }
  };
  std::string title;
  std::string code;
  std::vector<Line> lines;
  std::vector<std::string> keywords; /* the source's own list */
  std::map<std::string, Own> langs; /* the translations */

  bool operator==(const SharedModel & o) const {
    if (title != o.title || code != o.code || keywords != o.keywords ||
        langs != o.langs || lines.size() != o.lines.size()) {
      return false;
    }
    for (size_t i = 0; i < lines.size(); i++) {
      if (lines[i].id != o.lines[i].id || lines[i].sku != o.lines[i].sku ||
          lines[i].label != o.lines[i].label ||
          lines[i].notes != o.lines[i].notes) {
        return false;
      }
    }
    return true;
  }

  /* The tree a save of the source writes; a line of id 0 is new. */
  Node Source() const {
    Node n;
    n.Set("title", Text(title.c_str())).Set("code", Text(code.c_str()));
    for (const std::string & k : keywords) {
      n.Add("keywords", One(Text(k.c_str())));
    }
    for (const Line & l : lines) {
      Node x;
      x.id = l.id;
      x.Set("sku", Text(l.sku.c_str())).Set("label", Text(l.label.c_str()));
      for (const std::string & k : l.notes) {
        x.Add("notes", One(Text(k.c_str())));
      }
      n.Add("lines", x);
    }
    return n;
  }

  /* The tree of translation @p o: written, or as read back (@p shared). */
  Node Translation(const Own & o, bool shared) const {
    Node n;
    if (!o.title.empty()) {
      n.Set("title", Text(o.title.c_str()));
    }
    if (shared) {
      n.Set("code", Text(code.c_str()));
    }
    for (const std::string & k : o.keywords) {
      n.Add("keywords", One(Text(k.c_str())));
    }
    for (const Line & l : lines) {
      Node x;
      x.id = l.id;
      if (shared) {
        x.Set("sku", Text(l.sku.c_str()));
      }
      auto it = o.labels.find(l.id);
      if (it != o.labels.end()) {
        x.Set("label", Text(it->second.c_str()));
      }
      auto own = o.notes.find(l.id);
      if (own != o.notes.end()) {
        for (const std::string & k : own->second) {
          x.Add("notes", One(Text(k.c_str())));
        }
      }
      n.Add("lines", x);
    }
    return n;
  }
};

/* A read tree without the ids the model does not follow. */
inline Node Followed(Node n) {
  n.id = 0;
  for (Node & k : n.kids["keywords"]) {
    k.id = 0;
  }
  for (Node & line : n.kids["lines"]) {
    for (Node & k : line.kids["notes"]) {
      k.id = 0;
    }
  }
  return n;
}

/* Seeded multilingual histories (saves of some languages, removals, reverts)
 * checked against a model written here, apart from the library: every
 * language's tree at every revision, the languages each revision touched,
 * and queries in each language on a translatable, a shared and a
 * per-language field. */
class ModelSharedSweep : public ModelShared {};

TEST_F(ModelSharedSweep, SeededHistoriesAgreeWithAModel) {
  const std::vector<std::string> kLangs = {"de", "fr"};
  const std::vector<std::string> kWords = {"a", "b", "c"};
  const int kEntities = 3;
  const int kSteps = 40;
  for (uint32_t seed = 1; seed <= 3; seed++) {
    SCOPED_TRACE("seed " + std::to_string(seed));
    const std::string run = "s" + std::to_string(seed);
    const std::string type = "site.shared" + std::to_string(seed);
    ASSERT_EQ(GDEFSTOR_OK, Declare(type, CatalogueType()));
    std::mt19937 rng(seed);
    auto pick = [&](size_t n) {
      return static_cast<size_t>(rng() % n);
    };
    auto word = [&]() { return kWords[pick(kWords.size())]; };
    /* entity -> revision -> state; revision 0 is unused. */
    std::vector<std::vector<SharedModel>> hist(kEntities);
    for (int e = 0; e < kEntities; e++) {
      std::string pid = run + "e" + std::to_string(e);
      ASSERT_EQ(GDEFSTOR_OK, Create(type, pid));
      SharedModel first;
      first.title = word();
      first.code = word();
      Node t = first.Source();
      ASSERT_EQ(GDEFSTOR_OK, SaveLangs(pid, 0, {{"en", &t}}));
      hist[e] = {SharedModel(), first};
    }
    for (int step = 0; step < kSteps; step++) {
      SCOPED_TRACE("step " + std::to_string(step));
      int e = static_cast<int>(pick(kEntities));
      std::string pid = run + "e" + std::to_string(e);
      uint64_t head = hist[e].size() - 1;
      SharedModel next = hist[e].back();
      uint64_t rev = 0;
      size_t what = pick(10);
      if (what < 4) {
        /* The source: a value, or the list's members and their order. */
        if (pick(2) == 0) {
          next.title = word();
        }
        if (pick(3) == 0) {
          next.code = word();
        }
        if (pick(3) == 0) {
          next.keywords.assign(pick(3), word());
        }
        if (!next.lines.empty() && pick(3) == 0) {
          next.lines.erase(next.lines.begin() +
              static_cast<long>(pick(next.lines.size())));
        }
        if (next.lines.size() > 1 && pick(3) == 0) {
          std::swap(next.lines.front(), next.lines.back());
        }
        if (!next.lines.empty() && pick(3) == 0) {
          next.lines[pick(next.lines.size())].label = word();
        }
        if (!next.lines.empty() && pick(3) == 0) {
          next.lines[pick(next.lines.size())].notes.assign(pick(3), word());
        }
        if (next.lines.size() < 4 && pick(2) == 0) {
          next.lines.push_back({0, word(), word(),
              std::vector<std::string>(pick(2), word())});
        }
        /* An item gone takes its translations with it. */
        for (auto & kv : next.langs) {
          for (auto it = kv.second.notes.begin();
               it != kv.second.notes.end();) {
            bool kept = false;
            for (const SharedModel::Line & l : next.lines) {
              kept |= l.id == it->first;
            }
            it = kept ? std::next(it) : kv.second.notes.erase(it);
          }
          for (auto it = kv.second.labels.begin();
               it != kv.second.labels.end();) {
            bool kept = false;
            for (const SharedModel::Line & l : next.lines) {
              kept |= l.id == it->first;
            }
            it = kept ? std::next(it) : kv.second.labels.erase(it);
          }
        }
        Node t = next.Source();
        ASSERT_EQ(GDEFSTOR_OK, SaveLangs(pid, head, {{"en", &t}}, &rev));
        /* The ids the store gave the new lines. */
        Node got = In(pid, "en");
        ASSERT_EQ(next.lines.size(), got.kids["lines"].size());
        for (size_t i = 0; i < next.lines.size(); i++) {
          next.lines[i].id = got.kids["lines"][i].id;
        }
      } else if (what < 7) {
        const std::string & l = kLangs[pick(kLangs.size())];
        SharedModel::Own o = next.langs.count(l) != 0 ? next.langs[l]
                                                      : SharedModel::Own();
        if (pick(2) == 0) {
          o.title = pick(3) == 0 ? std::string() : word();
        }
        if (pick(3) == 0) {
          o.keywords.assign(pick(3), word());
        }
        for (const SharedModel::Line & line : next.lines) {
          if (pick(3) == 0) {
            o.labels[line.id] = word();
          } else if (pick(4) == 0) {
            o.labels.erase(line.id);
          }
          if (pick(4) == 0) {
            std::vector<std::string> notes(pick(3), word());
            if (notes.empty()) {
              o.notes.erase(line.id);
            } else {
              o.notes[line.id] = notes;
            }
          }
        }
        next.langs[l] = o;
        Node t = next.Translation(o, false);
        ASSERT_EQ(GDEFSTOR_OK, SaveLangs(pid, head, {{l, &t}}, &rev));
      } else if (what < 8) {
        const std::string & l = kLangs[pick(kLangs.size())];
        if (next.langs.erase(l) == 0) {
          continue;
        }
        ASSERT_EQ(GDEFSTOR_OK, Remove(pid, head, l, &rev));
      } else {
        uint64_t to = 1 + pick(static_cast<size_t>(head));
        next = hist[e][to];
        GDEFSTOR_RevisionMeta m = Meta("u2", 3000, "revert");
        ASSERT_EQ(GDEFSTOR_OK, InWrite([&](GDEFSTOR_Write * w) {
          return gdefstor_entity_revert(w, pid.data(), pid.size(), head, to,
              &m, &rev);
        }));
      }
      if (rev == 0) {
        ASSERT_TRUE(next == hist[e].back());
        continue;
      }
      ASSERT_EQ(head + 1, rev);
      hist[e].push_back(next);
    }
    for (int e = 0; e < kEntities; e++) {
      std::string pid = run + "e" + std::to_string(e);
      for (uint64_t r = 1; r < hist[e].size(); r++) {
        const SharedModel & m = hist[e][r];
        std::vector<std::string> want = {"en"};
        for (const auto & kv : m.langs) {
          want.push_back(kv.first);
          EXPECT_EQ(m.Translation(kv.second, true),
              Followed(In(pid, kv.first, r)))
              << pid << " r" << r << " " << kv.first;
        }
        std::sort(want.begin(), want.end());
        EXPECT_EQ(want, Langs(pid, r)) << pid << " r" << r;
        EXPECT_EQ(m.Source(), Followed(In(pid, "en", r))) << pid << " r" << r;
      }
    }
    /* Orders of none to three languages against the model: the source ("en")
     * stops an order; a translatable value is the first language's that has
     * one; a per-language list is the first language's that has one; a shared
     * field is one value; and a SOURCE operand reads no order. */
    for (const char * order : {"", "en", "fr", "de", "fr de", "de fr",
             "en fr", "es fr de", "fr en de"}) {
      Chain chain(order);
      std::vector<std::string> read;
      for (const std::string & l : chain.tags) {
        if (l == "en") {
          break;
        }
        read.push_back(l);
      }
      for (const std::string & v : kWords) {
        std::vector<std::string> titled;
        std::vector<std::string> coded;
        std::vector<std::string> listed;
        std::vector<std::string> labelled;
        std::vector<std::string> source_titled;
        std::vector<std::string> source_listed;
        std::vector<std::string> noted;
        for (int e = 0; e < kEntities; e++) {
          std::string pid = run + "e" + std::to_string(e);
          const SharedModel & m = hist[e].back();
          std::string title;
          const std::vector<std::string> * words = nullptr;
          for (const std::string & l : read) {
            auto it = m.langs.find(l);
            if (it == m.langs.end()) {
              continue;
            }
            if (title.empty()) {
              title = it->second.title;
            }
            if (words == nullptr && !it->second.keywords.empty()) {
              words = &it->second.keywords;
            }
          }
          if ((title.empty() ? m.title : title) == v) {
            titled.push_back(pid);
          }
          if (m.title == v) {
            source_titled.push_back(pid);
          }
          if (m.code == v) {
            coded.push_back(pid);
          }
          const std::vector<std::string> & shown =
              words == nullptr ? m.keywords : *words;
          if (std::find(shown.begin(), shown.end(), v) != shown.end()) {
            listed.push_back(pid);
          }
          if (std::find(m.keywords.begin(), m.keywords.end(), v) !=
              m.keywords.end()) {
            source_listed.push_back(pid);
          }
          bool some = false;
          bool note = false;
          for (const SharedModel::Line & line : m.lines) {
            const std::vector<std::string> * notes = &line.notes;
            for (const std::string & l : read) {
              auto it = m.langs.find(l);
              if (it != m.langs.end() &&
                  it->second.notes.count(line.id) != 0) {
                notes = &it->second.notes.at(line.id);
                break;
              }
            }
            note |= std::find(notes->begin(), notes->end(), v) != notes->end();
            std::string label = line.label;
            for (const std::string & l : read) {
              auto it = m.langs.find(l);
              if (it != m.langs.end() &&
                  it->second.labels.count(line.id) != 0) {
                label = it->second.labels.at(line.id);
                break;
              }
            }
            some |= label == v;
          }
          if (some) {
            labelled.push_back(pid);
          }
          if (note) {
            noted.push_back(pid);
          }
        }
        Q q;
        auto ask = [&](GDEFSTOR_QueryOperand field) {
          return Ask(store, type.c_str(), q.Cmp(GDEFSTOR_QUERY_EQ, field,
              q.Values({Text(v.c_str())})), {}, 0, 0, order);
        };
        auto source = [&](const char * path) {
          GDEFSTOR_QueryOperand o = q.Field(path);
          o.flags = GDEFSTOR_QUERY_SOURCE;
          return o;
        };
        EXPECT_EQ(Ids(titled, titled.size()), ask(q.Field("title")))
            << order << " title " << v;
        EXPECT_EQ(Ids(coded, coded.size()), ask(q.Field("code")))
            << order << " code " << v;
        EXPECT_EQ(Ids(listed, listed.size()), ask(q.Field("keywords")))
            << order << " keywords " << v;
        EXPECT_EQ(Ids(labelled, labelled.size()), ask(q.Field("lines.label")))
            << order << " label " << v;
        EXPECT_EQ(Ids(noted, noted.size()), ask(q.Field("lines.notes")))
            << order << " notes " << v;
        EXPECT_EQ(Ids(source_titled, source_titled.size()),
            ask(source("title"))) << order << " source title " << v;
        EXPECT_EQ(Ids(source_listed, source_listed.size()),
            ask(source("keywords"))) << order << " source keywords " << v;
      }
    }
  }
}

/* ---- fallback ------------------------------------------------------------ */

const char * const kPage = "site.page";

/* Translatable values (single, multiple, in a shared group), a per-language
 * list at the root, one under a shared group, and a per-language group with a
 * list of its own under it. */
inline std::vector<Field> PageType() {
  const uint32_t tr = GDEFSTOR_FIELD_TRANSLATABLE;
  const uint32_t many = GDEFSTOR_FIELD_MULTIPLE;
  const uint32_t per = GDEFSTOR_FIELD_MULTIPLE | GDEFSTOR_FIELD_PER_LANGUAGE;
  return {F("title", GDEFSTOR_FIELD_TEXT, tr),
      F("summary", GDEFSTOR_FIELD_TEXT, tr),
      F("body", GDEFSTOR_FIELD_TEXT, tr),
      F("alts", GDEFSTOR_FIELD_TEXT, many | tr),
      F("words", GDEFSTOR_FIELD_TEXT, per),
      G("steps", many, {F("label", GDEFSTOR_FIELD_TEXT, tr),
          F("notes", GDEFSTOR_FIELD_TEXT, per)}),
      G("blocks", per, {F("head", GDEFSTOR_FIELD_TEXT),
          G("parts", many, {F("t", GDEFSTOR_FIELD_TEXT)})})};
}

class ModelFallback : public ModelLanguage {
 protected:
  void SetUp() override {
    ModelLanguage::SetUp();
    ASSERT_EQ(GDEFSTOR_OK, Declare(kPage, PageType()));
  }

  /* The pages whose @p field equals @p v, by @p order. */
  Answer Has(const char * order, const char * field, const char * v,
      int flags = 0) {
    Q q;
    GDEFSTOR_QueryOperand o = q.Field(field);
    o.flags = flags;
    return Ask(store, kPage, q.Cmp(GDEFSTOR_QUERY_EQ, o,
        q.Values({Text(v)})), {}, 0, 0, order);
  }

  /* Save the current tree of @p lang, or a new one, after @p edit, marking
   * an empty list of @p empty on the root. */
  void Change(const std::string & pid, const char * lang,
      const std::function<void(Node &)> & edit, const char * empty = nullptr) {
    Node n;
    if (TreeIn(pid, lang, 0, &n) != GDEFSTOR_OK) {
      n = Node();
    }
    edit(n);
    GDEFSTOR_Tree * t = Build(n);
    if (empty != nullptr) {
      ASSERT_EQ(GDEFSTOR_OK,
          gdefstor_tree_set_list(t, 0, empty, std::strlen(empty)));
    }
    ASSERT_EQ(GDEFSTOR_OK, SaveTreeAs(store, pid, Head(pid), lang, t));
  }

  /* A tree of @p lang that translates the shared steps and alts by id, from
   * the source's: each given text, or none for "". */
  Node Translating(const std::string & pid, const char * source,
      std::vector<const char *> steps, std::vector<const char *> alts) {
    Node from = In(pid, source);
    Node n;
    for (size_t i = 0; i < from.kids["steps"].size(); i++) {
      Node x;
      x.id = from.kids["steps"][i].id;
      if (i < steps.size() && steps[i][0] != '\0') {
        x.Set("label", Text(steps[i]));
      }
      n.Add("steps", x);
    }
    for (size_t i = 0; i < from.kids["alts"].size(); i++) {
      if (i < alts.size() && alts[i][0] != '\0') {
        Node x = One(Text(alts[i]));
        x.id = from.kids["alts"][i].id;
        n.Add("alts", x);
      }
    }
    return n;
  }
};

TEST_F(ModelFallback, EachValueFallsBackOnItsOwnAndTheSourceStopsTheOrder) {
  ASSERT_EQ(GDEFSTOR_OK, Create(kPage, "p1"));
  Node en;
  en.Set("title", Text("T-en")).Set("summary", Text("S-en"))
      .Set("body", Text("B-en"));
  for (const char * s : {"s1", "s2", "s3"}) {
    en.Add("steps").Set("label", Text(s));
    en.Add("alts", One(Text((std::string("a") + s).c_str())));
  }
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("p1", 0, {{"en", &en}}));
  Node fr = Translating("p1", "en", {"", "s2-fr"}, {"", "as2-fr"});
  fr.Set("title", Text("T-fr")).Set("summary", Text("S-fr"));
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("p1", 1, {{"fr", &fr}}));
  Node ca = Translating("p1", "en", {}, {});
  ca.Set("summary", Text("S-ca"));
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("p1", 2, {{"fr-CA", &ca}}));
  const char * const order = "fr-CA fr";
  const Answer one = Ids({"p1"}, 1);
  const Answer none = Ids({}, 0);
  EXPECT_EQ(one, Has(order, "title", "T-fr"));
  EXPECT_EQ(none, Has(order, "title", "T-en"));
  EXPECT_EQ(one, Has(order, "summary", "S-ca"));
  EXPECT_EQ(none, Has(order, "summary", "S-fr"));
  EXPECT_EQ(one, Has(order, "body", "B-en"));
  /* Item by item: en, fr, en. */
  for (const char * field : {"steps.label", "alts"}) {
    const std::string p = field[0] == 'a' ? "a" : "";
    EXPECT_EQ(one, Has(order, field, (p + "s1").c_str())) << field;
    EXPECT_EQ(none, Has(order, field, (p + "s2").c_str())) << field;
    EXPECT_EQ(one, Has(order, field, (p + "s2-fr").c_str())) << field;
    EXPECT_EQ(one, Has(order, field, (p + "s3").c_str())) << field;
  }
  /* The source in the order: nothing after it. */
  EXPECT_EQ(one, Has("en fr", "title", "T-en"));
  EXPECT_EQ(one, Has("fr-CA en fr", "title", "T-en"));
  EXPECT_EQ(one, Has("fr-CA en fr", "summary", "S-ca"));
  EXPECT_EQ(one, Has("fr-CA en fr", "steps.label", "s2"));
  /* A SOURCE operand, whatever the order. */
  EXPECT_EQ(one, Has(order, "title", "T-en", GDEFSTOR_QUERY_SOURCE));
  EXPECT_EQ(one, Has(order, "steps.label", "s2", GDEFSTOR_QUERY_SOURCE));
  EXPECT_EQ(none, Has(order, "summary", "S-ca", GDEFSTOR_QUERY_SOURCE));
  /* Field against field, each side as shown. */
  Q q;
  GDEFSTOR_QueryOperand src = q.Field("title");
  src.flags = GDEFSTOR_QUERY_SOURCE;
  EXPECT_EQ(one, Ask(store, kPage, q.Cmp(GDEFSTOR_QUERY_NE, q.Field("title"),
      src), {}, 0, 0, order));
  EXPECT_EQ(one, Ask(store, kPage, q.Cmp(GDEFSTOR_QUERY_EQ, q.Field("body"),
      q.Field("body")), {}, 0, 0, order));
}

TEST_F(ModelFallback, ASortAndAPageFollowTheValuesShown) {
  const char * const rows[][3] = {{"p1", "b", "z"}, {"p2", "c", ""},
      {"p3", "d", "a"}};
  for (const auto & r : rows) {
    ASSERT_EQ(GDEFSTOR_OK, Create(kPage, r[0]));
    Node en;
    en.Set("title", Text(r[1]));
    en.Add("alts", One(Text(r[1])));
    en.Add("words", One(Text(r[1])));
    ASSERT_EQ(GDEFSTOR_OK, SaveLangs(r[0], 0, {{"en", &en}}));
    if (r[2][0] != '\0') {
      Node fr = Translating(r[0], "en", {}, {r[2]});
      fr.Set("title", Text(r[2]));
      fr.Add("words", One(Text(r[2])));
      ASSERT_EQ(GDEFSTOR_OK, SaveLangs(r[0], 1, {{"fr", &fr}}));
    }
  }
  /* Shown in fr: p1 z, p2 c, p3 a. */
  Q q;
  for (const char * field : {"title", "alts", "words"}) {
    GDEFSTOR_QuerySort s = By(q.Field(field));
    if (field[0] != 't') {
      s.key.flags = GDEFSTOR_QUERY_FIRST;
    }
    EXPECT_EQ(Ids({"p3", "p2", "p1"}, 3), Ask(store, kPage, nullptr, {s}, 0,
        0, "fr")) << field;
    EXPECT_EQ(Ids({"p2"}, 3), Ask(store, kPage, nullptr, {s}, 1, 1, "de fr"))
        << field;
    EXPECT_EQ(Ids({"p1", "p2", "p3"}, 3), Ask(store, kPage, nullptr, {s}, 0,
        0, "de")) << field;
  }
}

TEST_F(ModelFallback, APerLanguageListIsTakenWhole) {
  ASSERT_EQ(GDEFSTOR_OK, Create(kPage, "p1"));
  Node en;
  en.Add("words", One(Text("w-en")));
  for (const char * h : {"b1", "b2"}) {
    Node & s = en.Add("steps");
    s.Set("label", Text(h));
    s.Add("notes", One(Text((std::string(h) + "-en").c_str())));
  }
  Node & block = en.Add("blocks");
  block.Set("head", Text("h-en"));
  block.Add("parts").Set("t", Text("t-en"));
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("p1", 0, {{"en", &en}}));
  Node fr = Translating("p1", "en", {}, {});
  fr.Add("words", One(Text("w-fr")));
  fr.kids["steps"][0].Add("notes", One(Text("b1-fr")));
  Node & fb = fr.Add("blocks");
  fb.Set("head", Text("h-fr"));
  fb.Add("parts").Set("t", Text("t-fr"));
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("p1", 1, {{"fr", &fr}}));
  const char * const order = "fr-CA fr";
  const Answer one = Ids({"p1"}, 1);
  const Answer none = Ids({}, 0);
  /* fr-CA never written: fr's lists, each holder choosing for itself. */
  EXPECT_EQ(one, Has(order, "words", "w-fr"));
  EXPECT_EQ(none, Has(order, "words", "w-en"));
  EXPECT_EQ(one, Has(order, "steps.notes", "b1-fr"));
  EXPECT_EQ(none, Has(order, "steps.notes", "b1-en"));
  EXPECT_EQ(one, Has(order, "steps.notes", "b2-en"));
  EXPECT_EQ(one, Has(order, "blocks.head", "h-fr"));
  EXPECT_EQ(one, Has(order, "blocks.parts.t", "t-fr"));
  EXPECT_EQ(none, Has(order, "blocks.parts.t", "t-en"));
  EXPECT_EQ(one, Has(order, "blocks.parts.t", "t-en", GDEFSTOR_QUERY_SOURCE));
  EXPECT_EQ(one, Has("de", "blocks.parts.t", "t-en"));
  EXPECT_EQ(one, Has("en fr", "words", "w-en"));
  /* fr-CA emptied: an empty list, not fr's. */
  Change("p1", "fr-CA", [](Node &) {}, "words");
  EXPECT_EQ(none, Has(order, "words", "w-fr"));
  EXPECT_EQ(none, Has(order, "words", "w-en"));
  EXPECT_EQ(one, Has(order, "words", "w-en", GDEFSTOR_QUERY_SOURCE));
  Q q;
  GDEFSTOR_QueryOperand words = q.Field("words");
  words.flags = GDEFSTOR_QUERY_EMPTY_IF_NONE;
  EXPECT_EQ(one, Ask(store, kPage, q.Cmp(GDEFSTOR_QUERY_EQ, words,
      q.Values({Text("")})), {}, 0, 0, order));
  EXPECT_EQ(one, Has(order, "blocks.head", "h-fr"));
}

TEST_F(ModelFallback, ASourceWithNoListHidesEveryOtherLanguagesList) {
  ASSERT_EQ(GDEFSTOR_OK, Create(kPage, "p1"));
  Node ca;
  ca.Set("title", Text("ca"));
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("p1", 0, {{"fr-CA", &ca}}));
  Node fr;
  fr.Set("title", Text("fr")).Set("summary", Text("only-fr"));
  fr.Add("words", One(Text("a")));
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("p1", 1, {{"fr", &fr}}));
  const Answer one = Ids({"p1"}, 1);
  const Answer none = Ids({}, 0);
  EXPECT_EQ(none, Has("fr-CA fr", "words", "a"));
  EXPECT_EQ(one, Has("fr-CA fr", "title", "ca"));
  EXPECT_EQ(none, Has("fr-CA fr", "summary", "only-fr"));
  /* A value the source lacks comes from a language before it. */
  EXPECT_EQ(one, Has("fr fr-CA", "summary", "only-fr"));
  EXPECT_EQ(one, Has("fr fr-CA", "words", "a"));
  EXPECT_EQ(none, Has("de", "summary", "only-fr"));
}

/* A query takes a marker for the list, so every list with items has one: a
 * tree of an unmarked list is refused as corrupt, and none is after a save, a
 * translation, a draft applied, a revert or a change of subject. */
TEST_F(ModelFallback, EveryListStaysMarked) {
  ASSERT_EQ(GDEFSTOR_OK, Create(kPage, "p1"));
  Node en;
  en.Add("words", One(Text("w")));
  Node & s = en.Add("steps");
  s.Add("notes", One(Text("n")));
  en.Add("blocks").Add("parts").Set("t", Text("t"));
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("p1", 0, {{"en", &en}}));
  Node fr = Translating("p1", "en", {}, {});
  fr.Add("words", One(Text("w2")));
  fr.kids["steps"][0].Add("notes", One(Text("n2")));
  GDEFSTOR_Type * type = nullptr;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_type_get(store, kTenant, 2, kPage,
      std::strlen(kPage), &type));
  GDEFSTOR_Tree * t = Build(fr);
  uint8_t * j = nullptr;
  size_t len = 0;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_tree_to_json(type, t, &j, &len));
  gdefstor_tree_free(t);
  gdefstor_type_free(type);
  GDEFSTOR_DraftTree d;
  std::memset(&d, 0, sizeof d);
  d.size = sizeof d;
  d.language = "fr";
  d.language_len = 2;
  d.json = j;
  d.json_len = len;
  ASSERT_EQ(GDEFSTOR_OK, Publish("p1"));
  ASSERT_EQ(GDEFSTOR_OK, InWrite([&](GDEFSTOR_Write * w) {
    return gdefstor_draft_put(w, nullptr, 0, "p1", 2, 1, kStamp, kStampLen,
        &d, 1);
  }));
  gcu_allocator_free(nullptr, j);
  GDEFSTOR_RevisionMeta m = Meta("u1", 8000);
  ASSERT_EQ(GDEFSTOR_OK, InWrite([&](GDEFSTOR_Write * w) {
    return gdefstor_draft_apply(w, "p1", 2, &m, nullptr);
  }));
  auto listed = [&](const char * order) {
    EXPECT_EQ(Ids({"p1"}, 1), Has(order, "words",
        order[0] == 'f' ? "w2" : "w")) << order;
    EXPECT_EQ(Ids({"p1"}, 1), Has(order, "steps.notes",
        order[0] == 'f' ? "n2" : "n")) << order;
  };
  listed("en");
  listed("fr");
  /* Revision 2 is the draft's; 3 removes fr and 4 brings it back. */
  ASSERT_EQ(GDEFSTOR_OK, Remove("p1", 2, "fr"));
  ASSERT_EQ(GDEFSTOR_OK, InWrite([&](GDEFSTOR_Write * w) {
    return gdefstor_entity_revert(w, "p1", 2, 3, 2, &m, nullptr);
  }));
  listed("en");
  listed("fr");
  for (uint64_t r = 1; r <= Head("p1"); r++) {
    Node n;
    EXPECT_EQ(GDEFSTOR_OK, TreeIn("p1", "en", r, &n)) << r;
  }
  /* A change of subject writes a new version of the item and no other. */
  ASSERT_EQ(GDEFSTOR_OK, Declare("site.owned", {F("names",
      GDEFSTOR_FIELD_TEXT, GDEFSTOR_FIELD_MULTIPLE |
          GDEFSTOR_FIELD_PER_LANGUAGE | GDEFSTOR_FIELD_PERSONAL)}));
  ASSERT_EQ(GDEFSTOR_OK, Create("site.owned", "o1"));
  Node own;
  own.Add("names", One(Personal(GDEFSTOR_FIELD_TEXT, "sealed", "s1")));
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("o1", 0, {{"en", &own}}));
  Node held = In("o1", "en");
  held.kids["names"][0].Set("", Personal(GDEFSTOR_FIELD_TEXT, "sealed", "s2"));
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("o1", 1, {{"en", &held}}));
  Node n;
  EXPECT_EQ(GDEFSTOR_OK, TreeIn("o1", "en", 0, &n));
}

/* ---- blind equality over fallback ---------------------------------------- */

/* Personal values of each language's own: a list at the root, one under a
 * shared group, and a translatable multiple. A blind equality matches the
 * values the order shows and no other. */
TEST_F(ModelLanguageBlind, ABlindEqualityMatchesTheLanguageShown) {
  const char * const kSecret = "site.secret";
  const uint32_t per = GDEFSTOR_FIELD_PERSONAL | GDEFSTOR_FIELD_MULTIPLE |
      GDEFSTOR_FIELD_PER_LANGUAGE;
  const uint32_t tr = GDEFSTOR_FIELD_PERSONAL | GDEFSTOR_FIELD_MULTIPLE |
      GDEFSTOR_FIELD_TRANSLATABLE;
  ASSERT_EQ(GDEFSTOR_OK, Declare(kSecret,
      {F("nick", GDEFSTOR_FIELD_TEXT, per),
          F("aliases", GDEFSTOR_FIELD_TEXT, tr),
          G("lines", GDEFSTOR_FIELD_MULTIPLE,
              {F("tag", GDEFSTOR_FIELD_TEXT),
                  F("pins", GDEFSTOR_FIELD_TEXT, per)})}));
  Node en;
  en.Add("nick", Email("nick-en", "s1"));
  en.Add("aliases", Email("one-en", "s1"));
  en.Add("aliases", Email("two-en", "s1"));
  Node & line = en.Add("lines");
  line.Set("tag", Text("x"));
  line.Add("pins", Email("pin-en", "s1"));
  Put(kSecret, "k1", en);
  GDEFSTOR_Tree * t = nullptr;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_entity_tree(store, kTenant, 2, "k1", 2,
      "en", 2, 0, &t));
  Node got = Read(t);
  gdefstor_tree_free(t);
  Node fr;
  fr.Add("nick", Email("nick-fr", "s1"));
  Node alias = Email("one-fr", "s1");
  alias.id = got.kids["aliases"][0].id;
  fr.Add("aliases", alias);
  Node & fl = fr.Add("lines");
  fl.id = got.kids["lines"][0].id;
  fl.Add("pins", Email("pin-fr", "s1"));
  ASSERT_EQ(GDEFSTOR_OK, SaveTreeAs(store, "k1", 1, "fr", Build(fr)));
  const Answer one = Ids({"k1"}, 1);
  const Answer none = Ids({}, 0);
  auto blind = [&](const char * order, const char * field,
                   const std::string & plain, int flags = 0) {
    Q q;
    GDEFSTOR_QueryOperand o = q.Field(field);
    o.flags = flags;
    return Ask(store, kSecret, q.Cmp(GDEFSTOR_QUERY_BLIND, o,
        q.Mac(MacOf(plain))), {}, 0, 0, order);
  };
  for (const char * field : {"nick", "lines.pins"}) {
    const std::string p = field[0] == 'n' ? "nick" : "pin";
    EXPECT_EQ(one, blind("fr", field, p + "-fr")) << field;
    EXPECT_EQ(none, blind("fr", field, p + "-en")) << field;
    EXPECT_EQ(one, blind("de", field, p + "-en")) << field;
    EXPECT_EQ(none, blind("de", field, p + "-fr")) << field;
    EXPECT_EQ(one, blind("", field, p + "-en")) << field;
    EXPECT_EQ(none, blind("", field, p + "-fr")) << field;
    EXPECT_EQ(one, blind("fr", field, p + "-en", GDEFSTOR_QUERY_SOURCE))
        << field;
    EXPECT_EQ(none, blind("fr", field, p + "-fr", GDEFSTOR_QUERY_SOURCE))
        << field;
  }
  /* The first item translated, the second not. */
  EXPECT_EQ(one, blind("fr", "aliases", "one-fr"));
  EXPECT_EQ(none, blind("fr", "aliases", "one-en"));
  EXPECT_EQ(one, blind("fr", "aliases", "two-en"));
  EXPECT_EQ(one, blind("de", "aliases", "one-en"));
  EXPECT_EQ(none, blind("de", "aliases", "one-fr"));
  EXPECT_EQ(one, blind("fr", "aliases", "one-en", GDEFSTOR_QUERY_SOURCE));
}
