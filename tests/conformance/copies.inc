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
 * The saved language copies (model.h): what rows each copy holds. Every check
 * compares the GDEFSTOR_MODEL_COPIES dump with a model written apart from the
 * library, which works out each copy's chain from the languages the records
 * were written in and each value from the tree of one language at a time.
 * Included by model.inc after language.inc, so every backend runs it.
 */

const char * const kCopyPage = "site.page";

class ModelCopies : public ModelLanguage {
 protected:
  struct Record {
    std::string source;
    bool deleted = false;
  };
  /* One copy as the dump shows it. */
  struct Shown {
    bool ready = false;
    uint64_t cursor = 0;
    /* (row, group, item) -> column -> value, absent columns left out. */
    std::map<std::tuple<uint64_t, uint64_t, uint64_t>,
        std::map<size_t, std::string>> rows;
  };

  std::map<std::string, Record> pages;
  std::vector<std::string> wanted;
  bool teaser_indexed = false;
  /* For each pending copy, the records saved since it was made. */
  std::map<std::string, std::set<std::string>> saved_since;
  size_t compared = 0; /* rows of ready copies compared */

  std::vector<Field> PageType() {
    const unsigned t = GDEFSTOR_FIELD_TRANSLATABLE;
    const unsigned it = GDEFSTOR_FIELD_INDEXED | GDEFSTOR_FIELD_TRANSLATABLE;
    return {F("title", GDEFSTOR_FIELD_TEXT, it),
        F("teaser", GDEFSTOR_FIELD_TEXT, teaser_indexed ? it : t),
        F("rank", GDEFSTOR_FIELD_INTEGER, it),
        F("labels", GDEFSTOR_FIELD_TEXT, GDEFSTOR_FIELD_MULTIPLE | it),
        F("code", GDEFSTOR_FIELD_TEXT, GDEFSTOR_FIELD_INDEXED)};
  }

  void SetUp() override {
    ModelLanguage::SetUp();
    ASSERT_EQ(GDEFSTOR_OK, Declare(kCopyPage, PageType()));
  }

  static std::vector<std::string> Split(const std::string & s) {
    std::vector<std::string> out;
    std::istringstream in(s);
    std::string part;
    while (std::getline(in, part, ',')) {
      out.push_back(part);
    }
    return out;
  }

  GDEFSTOR_Result WantIn(GDEFSTOR_Write * w,
      const std::vector<std::string> & chains) {
    std::vector<std::vector<std::string>> tags;
    std::vector<std::vector<GDEFSTOR_QueryLanguage>> langs;
    std::vector<GDEFSTOR_CopyChain> list;
    for (const std::string & c : chains) {
      tags.push_back(Split(c));
    }
    for (const auto & t : tags) {
      std::vector<GDEFSTOR_QueryLanguage> l;
      for (const std::string & s : t) {
        l.push_back({s.data(), s.size()});
      }
      langs.push_back(l);
    }
    for (const auto & l : langs) {
      list.push_back({l.data(), l.size()});
    }
    return gdefstor_copies_set(w, list.data(), list.size());
  }

  GDEFSTOR_Result Want(const std::vector<std::string> & chains) {
    GDEFSTOR_Result rc = InWrite([&](GDEFSTOR_Write * w) {
      return WantIn(w, chains);
    });
    if (rc == GDEFSTOR_OK) {
      wanted = chains;
    }
    return rc;
  }

  GDEFSTOR_Result Build1(size_t max, int * remaining) {
    return gdefstor_copies_build(store, kTenant, 2, max, remaining);
  }

  void BuildAll(size_t batch = 3) {
    int remaining = 1;
    for (int i = 0; remaining != 0 && i < 1000; i++) {
      ASSERT_EQ(GDEFSTOR_OK, Build1(batch, &remaining));
    }
    ASSERT_EQ(0, remaining);
  }

  /* The wanted chains, or the copies of kCopyPage with their readiness. */
  std::map<std::string, int> List(bool state) {
    std::map<std::string, int> out;
    GDEFSTOR_CopyList * l = nullptr;
    EXPECT_EQ(GDEFSTOR_OK, state
        ? gdefstor_copies_state(store, kTenant, 2, &l)
        : gdefstor_copies_get(store, kTenant, 2, &l));
    for (size_t i = 0; i < gdefstor_copies_count(l); i++) {
      const char * type = nullptr;
      const char * chain = nullptr;
      size_t type_len = 0;
      size_t chain_len = 0;
      int ready = 0;
      EXPECT_EQ(GDEFSTOR_OK, gdefstor_copies_entry(l, i, &type, &type_len,
          &chain, &chain_len, &ready));
      if (!state || std::string(type, type_len) == kCopyPage) {
        out[std::string(chain, chain_len)] = ready;
      }
    }
    gdefstor_copies_free(l);
    return out;
  }

  static std::string Hex(const std::string & s) {
    static const char * const hex = "0123456789abcdef";
    std::string out;
    if (s.empty()) {
      return "-";
    }
    for (unsigned char c : s) {
      out += hex[c >> 4];
      out += hex[c & 15];
    }
    return out;
  }

  static std::string Unhex(const std::string & s) {
    std::string out;
    for (size_t i = 0; s != "-" && i + 1 < s.size(); i += 2) {
      out += static_cast<char>(std::stoi(s.substr(i, 2), nullptr, 16));
    }
    return out;
  }

  /* The copies of kCopyPage as the dump shows them, by chain. */
  std::map<std::string, Shown> Copies() {
    std::map<std::string, Shown> out;
    std::string dump = Dump(GDEFSTOR_MODEL_COPIES);
    EXPECT_NE("<dump failed>", dump);
    for (const std::string & line : Lines(dump, 'C')) {
      std::vector<std::string> w = Words(line);
      if (w[1] != Hex(kCopyPage)) {
        continue;
      }
      Shown & s = out[Unhex(w[2])];
      if (w[0] == "CP") {
        s.ready = w[3] == "1";
        s.cursor = std::stoull(w[4]);
        continue;
      }
      std::map<size_t, std::string> cols;
      size_t n = std::stoul(w[6]);
      size_t at = 7;
      for (size_t c = 0; c < n; c++) {
        if (w[at] == "v0") {
          at += 1;
          continue;
        }
        if (w[at] == "v" + std::to_string(GDEFSTOR_FIELD_INTEGER)) {
          cols[c] = "i:" + w[at + 1];
        } else {
          cols[c] = "t:" + Unhex(w[at + 3]);
        }
        at += 5;
      }
      auto key = std::make_tuple(std::stoull(w[3]), std::stoull(w[4]),
          std::stoull(w[5]));
      EXPECT_EQ(0u, s.rows.count(key)) << "a row twice: " << line;
      s.rows[key] = cols;
    }
    return out;
  }

  /* The entity row of each public id. */
  std::map<std::string, uint64_t> RowsByPid() {
    std::map<std::string, uint64_t> out;
    for (const std::string & line : Lines(Dump(GDEFSTOR_MODEL_CURRENT), 'E')) {
      std::vector<std::string> w = Words(line);
      out[Unhex(w[3])] = std::stoull(w[1]);
    }
    return out;
  }

  /* The languages a record of kCopyPage has a translation in, and the sources:
   * from the revisions, as the history tells them. */
  void Tags(std::set<std::string> * translated,
      std::set<std::string> * source) {
    for (const auto & kv : pages) {
      std::vector<std::string> revs = RevLangs(kv.first);
      if (revs.empty()) {
        continue;
      }
      source->insert(kv.second.source);
      for (const std::string & r : revs) {
        for (const std::string & tag : Split(r.substr(r.find(':') + 1))) {
          if (tag != kv.second.source) {
            translated->insert(tag);
          }
        }
      }
    }
  }

  std::set<std::string> WantedCopies() {
    std::set<std::string> translated;
    std::set<std::string> source;
    std::set<std::string> out;
    Tags(&translated, &source);
    for (const std::string & chain : wanted) {
      std::vector<std::string> kept;
      for (const std::string & tag : Split(chain)) {
        if ((translated.count(tag) != 0 || source.count(tag) != 0) &&
            std::find(kept.begin(), kept.end(), tag) == kept.end()) {
          kept.push_back(tag);
        }
      }
      while (!kept.empty() && translated.count(kept.back()) == 0) {
        kept.pop_back();
      }
      std::string text;
      for (const std::string & tag : kept) {
        text += (text.empty() ? "" : ",") + tag;
      }
      if (!text.empty()) {
        out.insert(text);
      }
    }
    return out;
  }

  static std::string Spell(const Node & n, const std::string & field) {
    auto it = n.vals.find(field);
    if (it == n.vals.end()) {
      return "";
    }
    return it->second.type == GDEFSTOR_FIELD_INTEGER
               ? "i:" + std::to_string(it->second.i)
               : "t:" + it->second.b;
  }

  /* The columns of kCopyPage's copied root fields and the labels group. */
  void Columns(std::map<std::string, size_t> * root, uint64_t * labels) {
    GDEFSTOR_Type * type = nullptr;
    ASSERT_EQ(GDEFSTOR_OK, gdefstor_type_get(store, kTenant, 2, kCopyPage,
        std::strlen(kCopyPage), &type));
    for (size_t i = 0; i < gdefstor_type_field_count(type); i++) {
      GDEFSTOR_FieldInfo info;
      std::memset(&info, 0, sizeof info);
      info.size = sizeof info;
      EXPECT_EQ(GDEFSTOR_OK, gdefstor_type_field(type, i, &info));
      std::string name(info.name, info.name_len);
      if (name == "labels") {
        *labels = info.group;
      } else if (name == "title" || name == "rank" ||
                 (name == "teaser" && teaser_indexed)) {
        (*root)[name] = info.column;
      }
    }
    gdefstor_type_free(type);
  }

  /* The rows the copy of @p chain holds of record @p pid. */
  void Expect(const std::string & pid, uint64_t row, const std::string & chain,
      const std::map<std::string, size_t> & columns, uint64_t labels,
      Shown * out) {
    const std::string & source = pages[pid].source;
    std::vector<std::string> have = Langs(pid);
    std::vector<Node> trees;
    for (const std::string & tag : Split(chain)) {
      if (tag == source) {
        break;
      }
      if (std::find(have.begin(), have.end(), tag) != have.end()) {
        trees.push_back(In(pid, tag));
      }
    }
    Node from = In(pid, source);
    std::map<size_t, std::string> root;
    for (const auto & c : columns) {
      std::string v = Spell(from, c.first);
      for (const Node & t : trees) {
        if (!Spell(t, c.first).empty()) {
          v = Spell(t, c.first);
          break;
        }
      }
      if (!v.empty()) {
        root[c.second] = v;
      }
    }
    out->rows[std::make_tuple(row, 0, 1)] = root;
    for (const Node & item : from.kids["labels"]) {
      std::string v = Spell(item, "");
      bool found = false;
      for (Node & t : trees) {
        for (const Node & other : t.kids["labels"]) {
          if (!found && other.id == item.id && !Spell(other, "").empty()) {
            v = Spell(other, "");
            found = true;
          }
        }
      }
      std::map<size_t, std::string> cols;
      if (!v.empty()) {
        cols[0] = v;
      }
      out->rows[std::make_tuple(row, labels, item.id)] = cols;
    }
  }

  /* The dump against the model. */
  void Check(const std::string & when) {
    std::map<std::string, Shown> shown = Copies();
    std::set<std::string> keys;
    for (const auto & kv : shown) {
      keys.insert(kv.first);
    }
    ASSERT_EQ(WantedCopies(), keys) << when;
    std::map<std::string, int> state = List(true);
    ASSERT_EQ(shown.size(), state.size()) << when;
    std::map<std::string, uint64_t> rows = RowsByPid();
    std::map<std::string, size_t> columns;
    uint64_t labels = 0;
    Columns(&columns, &labels);
    for (const auto & kv : shown) {
      const Shown & got = kv.second;
      ASSERT_EQ(got.ready ? 1 : 0, state[kv.first]) << when;
      std::set<uint64_t> present;
      for (const auto & r : got.rows) {
        present.insert(std::get<0>(r.first));
      }
      Shown want;
      for (const auto & p : pages) {
        uint64_t row = rows[p.first];
        if (RevLangs(p.first).empty()) {
          continue;
        }
        bool must = got.ready || row <= got.cursor ||
                    saved_since[kv.first].count(p.first) != 0;
        if (must) {
          Expect(p.first, row, kv.first, columns, labels, &want);
        }
      }
      EXPECT_EQ(want.rows, got.rows)
          << when << ": the copy of " << kv.first
          << (got.ready ? " (ready)" : " (pending)");
      if (got.ready) {
        compared += want.rows.size();
      }
    }
  }

  /* Every copy now listed that was not there before an operation is new, and
   * has had no save but those from that operation on. */
  void Track(const std::set<std::string> & before, const std::string & saved) {
    for (const auto & kv : Copies()) {
      if (before.count(kv.first) == 0) {
        saved_since[kv.first].clear();
      }
      if (!saved.empty()) {
        saved_since[kv.first].insert(saved);
      }
    }
  }

  std::set<std::string> Keys() {
    std::set<std::string> out;
    for (const auto & kv : Copies()) {
      out.insert(kv.first);
    }
    return out;
  }

  /* Create a page in @p source with @p title, and save its first revision. */
  void Page(const std::string & pid, const std::string & source,
      const char * title, int64_t rank = 1,
      std::vector<const char *> labels = {"one", "two"}) {
    Node n;
    if (title != nullptr) {
      n.Set("title", Text(title)).Set("rank", Integer(rank));
    }
    for (const char * l : labels) {
      n.Add("labels", One(Text(l)));
    }
    n.Set("code", Text("c"));
    std::set<std::string> before = Keys();
    ASSERT_EQ(GDEFSTOR_OK, Create(kCopyPage, pid));
    ASSERT_EQ(GDEFSTOR_OK, SaveLangs(pid, 0, {{source, &n}}));
    pages[pid].source = source;
    Track(before, pid);
  }

  /* A translation of @p pid's title and of each label, in @p tag. */
  Node Translated(const std::string & pid, const std::string & tag,
      const char * title) {
    Node from = In(pid, pages[pid].source);
    Node t;
    if (title != nullptr) {
      t.Set("title", Text(title));
    }
    for (const Node & item : from.kids["labels"]) {
      Node l;
      l.id = item.id;
      l.Set("", Text((tag + "-label").c_str()));
      t.Add("labels", l);
    }
    return t;
  }

  void Translate(const std::string & pid, const std::string & tag,
      const char * title) {
    Node t = Translated(pid, tag, title);
    std::set<std::string> before = Keys();
    ASSERT_EQ(GDEFSTOR_OK, SaveLangs(pid, Head(pid), {{tag, &t}}));
    Track(before, pid);
  }

  GDEFSTOR_Result SetPageState(const std::string & pid, int published,
      int deleted) {
    GDEFSTOR_Result rc = InWrite([&](GDEFSTOR_Write * w) {
      return gdefstor_entity_set_state(w, pid.data(), pid.size(), published,
          deleted, "u1", 2, 9000, nullptr);
    });
    if (rc == GDEFSTOR_OK) {
      pages[pid].deleted = deleted != 0;
    }
    return rc;
  }
};

TEST_F(ModelCopies, ALanguageNoRecordIsWrittenInBuildsNothing) {
  Page("p1", "en", "One");
  ASSERT_EQ(GDEFSTOR_OK, Want({"fr", "en", "fr,de"}));
  EXPECT_EQ((std::map<std::string, int>{{"en", 1}, {"fr", 1}, {"fr,de", 1}}),
      List(false));
  EXPECT_EQ((std::map<std::string, int>{}), List(true));
  EXPECT_EQ("", Dump(GDEFSTOR_MODEL_COPIES));
  /* Saved after copies were asked for: still nothing. */
  Page("p2", "en", "Two");
  EXPECT_EQ("", Dump(GDEFSTOR_MODEL_COPIES));
  Check("all in the source");
}

TEST_F(ModelCopies, TheFirstTranslationAddsAPendingCopyInItsCommit) {
  ASSERT_EQ(GDEFSTOR_OK, Want({"fr"}));
  Page("p1", "en", "One");
  Page("p2", "en", "Two");
  EXPECT_EQ((std::map<std::string, int>{}), List(true));
  Translate("p2", "fr", "Deux");
  EXPECT_EQ((std::map<std::string, int>{{"fr", 0}}), List(true));
  EXPECT_EQ(3u, Copies()["fr"].rows.size()) << "p2's rows, and only them";
  Check("pending");
  BuildAll(1);
  EXPECT_EQ((std::map<std::string, int>{{"fr", 1}}), List(true));
  Check("built");
  EXPECT_EQ(6u, compared);
}

TEST_F(ModelCopies, ASourceLaterInTheChainStopsTheOrder) {
  ASSERT_EQ(GDEFSTOR_OK, Want({"fr-CA,fr"}));
  Page("p1", "fr-CA", "Char");
  Translate("p1", "fr", "Voiture");
  Page("p2", "en", "Car");
  Translate("p2", "fr", "Auto");
  EXPECT_EQ((std::map<std::string, int>{{"fr-CA,fr", 0}}), List(true));
  BuildAll();
  Check("built");
  EXPECT_LT(0u, compared);
}

TEST_F(ModelCopies, AParentAddedIsANewCopyAndTheOldIsPurged) {
  ASSERT_EQ(GDEFSTOR_OK, Want({"fr-CA"}));
  Page("p1", "en", "Car");
  Translate("p1", "fr-CA", "Char");
  Translate("p1", "fr", "Voiture");
  BuildAll();
  Check("one tag");
  std::set<std::string> before = Keys();
  ASSERT_EQ(GDEFSTOR_OK, Want({"fr-CA,fr"}));
  Track(before, "");
  EXPECT_EQ((std::map<std::string, int>{{"fr-CA,fr", 0}}), List(true));
  Check("the parent declared");
  BuildAll();
  Check("rebuilt");
}

TEST_F(ModelCopies, CopiesTurnedOffAreNotListedAndTheirRowsArePurged) {
  Page("p1", "en", "One");
  Page("p2", "en", "Two");
  Translate("p1", "fr", "Un");
  ASSERT_EQ(GDEFSTOR_OK, Want({"fr"}));
  BuildAll();
  Check("on");
  ASSERT_EQ(GDEFSTOR_OK, Want({}));
  EXPECT_EQ((std::map<std::string, int>{}), List(true));
  EXPECT_EQ("", Dump(GDEFSTOR_MODEL_COPIES));
  /* The purge is in batches of records: two have rows. */
  int remaining = 0;
  ASSERT_EQ(GDEFSTOR_OK, Build1(1, &remaining));
  EXPECT_NE(0, remaining);
  ASSERT_EQ(GDEFSTOR_OK, Build1(1, &remaining));
  EXPECT_EQ(0, remaining);
  Check("off");
}

/* A record has several rows in a copy (a multiple field's items), and a batch
 * counts records, not rows. */
TEST_F(ModelCopies, APurgeInSmallBatchesFinishes) {
  for (int i = 0; i < 7; i++) {
    std::string pid = "p" + std::to_string(i);
    Page(pid, "en", "One", i, {"a", "b", "c"});
    Translate(pid, "fr", "Un");
  }
  ASSERT_EQ(GDEFSTOR_OK, Want({"fr"}));
  BuildAll();
  ASSERT_EQ(GDEFSTOR_OK, Want({}));
  int remaining = 1;
  int calls = 0;
  while (remaining != 0 && calls < 100) {
    ASSERT_EQ(GDEFSTOR_OK, Build1(2, &remaining));
    calls++;
  }
  EXPECT_EQ(4, calls);
  Check("purged");
}

TEST_F(ModelCopies, OffAndOnAgainBeforeThePurgeReadsNoOldRow) {
  Page("p1", "en", "One");
  Translate("p1", "fr", "Un");
  ASSERT_EQ(GDEFSTOR_OK, Want({"fr"}));
  BuildAll();
  ASSERT_EQ(GDEFSTOR_OK, Want({}));
  Track(Keys(), "");
  std::set<std::string> before = Keys();
  ASSERT_EQ(GDEFSTOR_OK, Want({"fr"}));
  Track(before, "");
  EXPECT_EQ((std::map<std::string, int>{{"fr", 0}}), List(true));
  EXPECT_EQ(0u, Copies()["fr"].rows.size());
  Check("on again");
  BuildAll(1);
  Check("built again");
}

TEST_F(ModelCopies, TheSameListAgainWritesNothing) {
  Page("p1", "en", "One");
  Translate("p1", "fr", "Un");
  ASSERT_EQ(GDEFSTOR_OK, Want({"fr", "de"}));
  BuildAll();
  std::string dump = Dump(GDEFSTOR_MODEL_COPIES);
  ASSERT_EQ(GDEFSTOR_OK, Want({"de", "fr", "fr"}));
  EXPECT_EQ(dump, Dump(GDEFSTOR_MODEL_COPIES));
  EXPECT_EQ((std::map<std::string, int>{{"fr", 1}}), List(true));
}

TEST_F(ModelCopies, ADeletedRecordIsBuiltAndUndeleteFindsIt) {
  Page("p1", "en", "One");
  Page("p2", "en", "Two");
  Translate("p1", "fr", "Un");
  ASSERT_EQ(GDEFSTOR_OK, SetPageState("p2", 0, 1));
  ASSERT_EQ(GDEFSTOR_OK, Want({"fr"}));
  BuildAll(1);
  Check("built with a deleted record");
  std::string dump = Dump(GDEFSTOR_MODEL_COPIES);
  /* A change of state writes no copy. */
  ASSERT_EQ(GDEFSTOR_OK, SetPageState("p2", 0, 0));
  ASSERT_EQ(GDEFSTOR_OK, SetPageState("p2", 1, 0));
  ASSERT_EQ(GDEFSTOR_OK, SetPageState("p2", 0, 0));
  ASSERT_EQ(GDEFSTOR_OK, SetPageState("p2", 0, 1));
  ASSERT_EQ(GDEFSTOR_OK, SetPageState("p2", 0, 0));
  EXPECT_EQ(dump, Dump(GDEFSTOR_MODEL_COPIES));
  Check("undeleted");
}

TEST_F(ModelCopies, ARecordWithNoCopiedValueHasItsRows) {
  Page("p1", "en", nullptr, 0, {});
  Page("p2", "en", "Two");
  Translate("p2", "fr", "Deux");
  ASSERT_EQ(GDEFSTOR_OK, Want({"fr"}));
  BuildAll();
  EXPECT_EQ(4u, Copies()["fr"].rows.size());
  Check("an empty record");
}

TEST_F(ModelCopies, RevertRemovalAndDraftReplaceTheRowsAndAnAbortNone) {
  ASSERT_EQ(GDEFSTOR_OK, Want({"fr", "fr-CA,fr"}));
  Page("p1", "en", "One");
  Translate("p1", "fr", "Un");
  Translate("p1", "fr-CA", "Ung");
  BuildAll();
  Check("built");
  uint64_t head = Head("p1");
  ASSERT_EQ(GDEFSTOR_OK, Revert("p1", head, 1));
  Check("reverted to before the translations");
  Translate("p1", "fr", "Une");
  ASSERT_EQ(GDEFSTOR_OK, Remove("p1", Head("p1"), "fr"));
  Check("the language removed");
  /* A draft published. */
  ASSERT_EQ(GDEFSTOR_OK, SetPageState("p1", 1, 0));
  GDEFSTOR_Type * type = nullptr;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_type_get(store, kTenant, 2, kCopyPage,
      std::strlen(kCopyPage), &type));
  Node fr = Translated("p1", "fr", "Brouillon");
  GDEFSTOR_Tree * t = Build(fr);
  uint8_t * json = nullptr;
  size_t len = 0;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_tree_to_json(type, t, &json, &len));
  GDEFSTOR_DraftTree d;
  std::memset(&d, 0, sizeof d);
  d.size = sizeof d;
  d.language = "fr";
  d.language_len = 2;
  d.json = json;
  d.json_len = len;
  std::string dump = Dump(GDEFSTOR_MODEL_COPIES);
  ASSERT_EQ(GDEFSTOR_OK, InWrite([&](GDEFSTOR_Write * w) {
    return gdefstor_draft_put(w, nullptr, 0, "p1", 2, Head("p1"), kStamp,
        kStampLen, &d, 1);
  }));
  EXPECT_EQ(dump, Dump(GDEFSTOR_MODEL_COPIES)) << "a draft is in no copy";
  GDEFSTOR_RevisionMeta m = Meta("ed", 7000, "apply");
  uint64_t rev = 0;
  ASSERT_EQ(GDEFSTOR_OK, InWrite([&](GDEFSTOR_Write * w) {
    return gdefstor_draft_apply(w, "p1", 2, &m, &rev);
  }));
  EXPECT_NE(dump, Dump(GDEFSTOR_MODEL_COPIES));
  Check("the draft published");
  gdefstor_bytes_free(nullptr, json);
  gdefstor_tree_free(t);
  gdefstor_type_free(type);
  /* Aborted, a save leaves the copies as they were. */
  dump = Dump(GDEFSTOR_MODEL_COPIES);
  Node other = Translated("p1", "fr", "Jamais");
  GDEFSTOR_Tree * o = Build(other);
  GDEFSTOR_Write * w = nullptr;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_write_begin(store, kTenant, 2, nullptr, &w));
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_entity_save(w, "p1", 2, Head("p1"), &m, "fr",
      2, o, &rev));
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_write_abort(w));
  EXPECT_EQ(dump, Dump(GDEFSTOR_MODEL_COPIES));
  gdefstor_tree_free(o);
}

TEST_F(ModelCopies, ASaveDuringABuildIsRightBeforeAndPastTheCursor) {
  Page("p1", "en", "One");
  Page("p2", "en", "Two");
  Page("p3", "en", "Three");
  Translate("p3", "fr", "Trois");
  ASSERT_EQ(GDEFSTOR_OK, Want({"fr"}));
  Track({}, "");
  int remaining = 0;
  ASSERT_EQ(GDEFSTOR_OK, Build1(1, &remaining));
  EXPECT_NE(0, remaining);
  Check("one built");
  Translate("p1", "fr", "Un");
  Translate("p2", "fr", "Deux");
  Check("saved on both sides of the cursor");
  Page("p4", "en", "Four");
  Check("made during the build");
  BuildAll(1);
  Check("built");
}

TEST_F(ModelCopies, AFieldNewlyIndexedMakesNewPendingCopies) {
  Page("p1", "en", "One");
  Translate("p1", "fr", "Un");
  Node en = In("p1", "en");
  en.Set("teaser", Text("tease"));
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("p1", Head("p1"), {{"en", &en}}));
  ASSERT_EQ(GDEFSTOR_OK, Want({"fr"}));
  BuildAll();
  Check("teaser not indexed");
  teaser_indexed = true;
  ASSERT_EQ(GDEFSTOR_OK, Declare(kCopyPage, PageType()));
  saved_since.clear();
  EXPECT_EQ((std::map<std::string, int>{{"fr", 0}}), List(true));
  EXPECT_EQ(0u, Copies()["fr"].rows.size());
  Check("teaser indexed");
  BuildAll();
  Check("teaser built");
}

/* The languages are kept whether or not anything is copied. */
TEST_F(ModelCopies, TranslationsSavedBeforeAnyCopyAreNotForgotten) {
  const char * const kNote = "site.note";
  std::vector<Field> plain = {F("title", GDEFSTOR_FIELD_TEXT,
      GDEFSTOR_FIELD_TRANSLATABLE)};
  ASSERT_EQ(GDEFSTOR_OK, Declare(kNote, plain));
  ASSERT_EQ(GDEFSTOR_OK, Want({"fr"}));
  Node en;
  en.Set("title", Text("One"));
  Node fr;
  fr.Set("title", Text("Un"));
  ASSERT_EQ(GDEFSTOR_OK, Create(kNote, "n1"));
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("n1", 0, {{"en", &en}, {"fr", &fr}}));
  EXPECT_EQ("", Dump(GDEFSTOR_MODEL_COPIES));
  plain[0].flags |= GDEFSTOR_FIELD_INDEXED;
  ASSERT_EQ(GDEFSTOR_OK, Declare(kNote, plain));
  EXPECT_EQ(1u, Lines(Dump(GDEFSTOR_MODEL_COPIES), 'C').size());
  BuildAll();
  EXPECT_EQ(2u, Lines(Dump(GDEFSTOR_MODEL_COPIES), 'C').size());
  /* A type with no saved record is ready at once. */
  const char * const kEmpty = "site.empty";
  ASSERT_EQ(GDEFSTOR_OK, Declare(kEmpty, plain));
  EXPECT_EQ(2u, Lines(Dump(GDEFSTOR_MODEL_COPIES), 'C').size())
      << "no record of the new type is written in any language";
}

TEST_F(ModelCopies, ARebuildMakesEveryCopyAgain) {
  Page("p1", "en", "One");
  Translate("p1", "fr", "Un");
  ASSERT_EQ(GDEFSTOR_OK, Want({"fr"}));
  BuildAll();
  ASSERT_EQ(GDEFSTOR_OK, InWrite([](GDEFSTOR_Write * w) {
    return gdefstor_model_rebuild(w);
  }));
  saved_since.clear();
  EXPECT_EQ((std::map<std::string, int>{{"fr", 0}}), List(true));
  EXPECT_EQ(0u, Copies()["fr"].rows.size());
  Check("rebuilt");
  BuildAll();
  Check("built again");
}

TEST_F(ModelCopies, AnImportWantsNothingAndKnowsItsLanguages) {
  Page("p1", "en", "One");
  Page("p2", "fr-CA", "Deux");
  Translate("p1", "fr", "Un");
  ASSERT_EQ(GDEFSTOR_OK, Want({"fr-CA,fr"}));
  BuildAll();
  uint8_t * zip = nullptr;
  size_t len = 0;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_snapshot_export_at(store, kTenant, 2,
      nullptr, 1234, &zip, &len));
  GDEFSTOR_Store * other = nullptr;
  ASSERT_EQ(GDEFSTOR_OK, ModelOpen(&other, nullptr));
  std::swap(store, other);
  ASSERT_EQ(GDEFSTOR_OK, Want({"de"}));
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_snapshot_import(store, kTenant, 2, zip, len,
      nullptr));
  EXPECT_EQ((std::map<std::string, int>{}), List(false));
  EXPECT_EQ("", Dump(GDEFSTOR_MODEL_COPIES));
  saved_since.clear();
  ASSERT_EQ(GDEFSTOR_OK, Want({"fr-CA,fr"}));
  EXPECT_EQ((std::map<std::string, int>{{"fr-CA,fr", 0}}), List(true));
  BuildAll();
  Check("imported");
  EXPECT_LT(0u, compared);
  std::swap(store, other);
  ModelClose(other);
  gdefstor_bytes_free(nullptr, zip);
}

TEST_F(ModelCopies, WhatIsRefused) {
  int remaining = 0;
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, Build1(0, &remaining));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, Want({""}));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, Want({"f_r"}));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, Want({"a,b,c,d,e,f,g,h,i"}));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, Want(std::vector<std::string>(65, "fr")));
  EXPECT_EQ(GDEFSTOR_OK, Want({"a,b,c,d,e,f,g,h"}));
}

/* Seeded histories of everything that writes, with build steps among them. */
TEST_F(ModelCopies, AfterEveryStepEveryCopyHoldsWhatTheTreesShow) {
  const std::vector<std::vector<std::string>> lists = {
      {"fr"}, {"fr-CA,fr", "fr", "de"}, {"en", "fr-CA,fr"}, {},
      {"de,fr", "fr-CA,fr"}};
  const std::vector<std::string> tags = {"en", "fr", "fr-CA", "de"};
  std::mt19937 rnd(9);
  size_t builds = 0;
  for (int step = 0; step < 260; step++) {
    std::set<std::string> before = Keys();
    std::string saved;
    int op = static_cast<int>(rnd() % 12);
    std::string pid;
    if (!pages.empty()) {
      auto it = pages.begin();
      std::advance(it, rnd() % pages.size());
      pid = it->first;
    }
    std::string tag = tags[rnd() % tags.size()];
    std::string at = "step " + std::to_string(step) + " op " +
        std::to_string(op);
    if (op == 0 || pid.empty()) {
      if (pages.size() < 12) {
        std::string made = "q" + std::to_string(step);
        std::string source = rnd() % 4 == 0 ? "fr-CA" : "en";
        if (rnd() % 3 == 0) {
          Page(made, source, nullptr, 0, {});
        } else {
          Page(made, source, "title", static_cast<int64_t>(rnd() % 9),
              {"a", "b", "c"});
        }
      }
    } else if (op == 1) {
      Node n = In(pid, pages[pid].source);
      uint64_t head = Head(pid);
      uint64_t now = head;
      if (rnd() % 3 == 0) {
        n.vals.erase("title");
      } else {
        n.Set("title", Text(("s" + std::to_string(step)).c_str()));
      }
      if (rnd() % 3 == 0 && !n.kids["labels"].empty()) {
        n.kids["labels"].erase(n.kids["labels"].begin());
      } else if (rnd() % 2 == 0) {
        n.Add("labels", One(Text("new")));
      }
      ASSERT_EQ(GDEFSTOR_OK, SaveLangs(pid, head, {{pages[pid].source, &n}},
          &now)) << at;
      saved = now != 0 && now != head ? pid : "";
    } else if (op == 2 || op == 3) {
      if (tag != pages[pid].source) {
        uint64_t head = Head(pid);
        uint64_t now = head;
        Node t = Translated(pid, tag,
            rnd() % 3 == 0 ? nullptr : ("t" + std::to_string(step)).c_str());
        if (rnd() % 2 == 0 && !t.kids["labels"].empty()) {
          t.kids["labels"].pop_back();
        }
        ASSERT_EQ(GDEFSTOR_OK, SaveLangs(pid, head, {{tag, &t}}, &now)) << at;
        saved = now != 0 && now != head ? pid : "";
      }
    } else if (op == 4) {
      uint64_t head = Head(pid);
      std::vector<std::string> have = Langs(pid);
      if (tag != pages[pid].source &&
          std::find(have.begin(), have.end(), tag) != have.end()) {
        ASSERT_EQ(GDEFSTOR_OK, Remove(pid, head, tag)) << at;
        saved = pid;
      } else if (head > 1) {
        uint64_t now = head;
        ASSERT_EQ(GDEFSTOR_OK, Revert(pid, head, 1 + rnd() % (head - 1), &now))
            << at;
        saved = now != 0 && now != head ? pid : "";
      }
    } else if (op == 5) {
      ASSERT_EQ(GDEFSTOR_OK, SetPageState(pid, static_cast<int>(rnd() % 2),
          rnd() % 3 == 0 ? 1 : 0)) << at;
    } else if (op == 6) {
      ASSERT_EQ(GDEFSTOR_OK, Want(lists[rnd() % lists.size()])) << at;
    } else if (op == 7 && rnd() % 4 == 0) {
      teaser_indexed = !teaser_indexed;
      ASSERT_EQ(GDEFSTOR_OK, Declare(kCopyPage, PageType())) << at;
      before.clear();
    } else if (op == 8 && rnd() % 4 == 0) {
      ASSERT_EQ(GDEFSTOR_OK, InWrite([](GDEFSTOR_Write * w) {
        return gdefstor_model_rebuild(w);
      })) << at;
      before.clear();
    } else {
      int remaining = 0;
      ASSERT_EQ(GDEFSTOR_OK, Build1(1 + rnd() % 7, &remaining)) << at;
      builds += 1;
    }
    Track(before, saved);
    Check(at);
    if (HasFailure()) {
      return;
    }
  }
  BuildAll();
  Check("the end");
  EXPECT_LT(500u, compared) << "too few rows of ready copies were compared";
  EXPECT_LT(40u, builds);
}
