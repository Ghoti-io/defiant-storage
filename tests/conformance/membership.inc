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
 * The membership predicate's sweep: `EXISTS` over a relation row, in the
 * forms an access rule takes, through gdefstor_entity_query(). A backend
 * includes this after model.inc, inside namespace model_conformance. Each
 * answer is compared with one computed here from the rows as written: some
 * live row of the principal whose column's set and the record's set meet,
 * where a set with no value is empty, or the empty text when the operand is
 * flagged EMPTY_IF_NONE. Each principal has a row of its own, so that one
 * row decides each answer.
 *
 * An index over two fields of the row changes how a backend writes the
 * predicate and never its answer, so the sweeps run again under each set of
 * them, declared over rows that are already there.
 */

namespace membership {

const char * const kDoc = "ms.doc";
const char * const kRel = "ms.rel";

typedef std::set<std::string> Set;

struct Doc {
  std::string id;
  std::string creator; /* "" is the system */
  bool saved = true;
  bool published = false;
  Set group;                  /* shared */
  Set one;                    /* shared, one value at most */
  Set tone_en, tone_fr;       /* translatable */
  Set list_en, list_fr;       /* per language; en is the source */
  Set num;                    /* shared, one integer at most */
};

struct Row {
  std::string id;
  std::string principal;
  std::string name = "r";
  const char * c1 = nullptr;
  int n1 = 0; /* 0: none */
  const char * who = nullptr;
  enum { LIVE, DELETED, UNPUBLISHED, UNSAVED } state = LIVE;
};

/* What an operand of the record is. */
enum Outer { GROUP, ONE, TONE, LIST, NUM, CREATOR, ID, NOTHING };
enum Column { C1, N1, WHO };

struct Tie {
  Column column;
  Outer outer;
  bool inner_empty;
  bool outer_empty;
  int op;
};

typedef std::vector<std::pair<std::string, std::string>> IndexPairs;

class ModelMembership : public ModelLanguage {
 protected:
  std::vector<Doc> docs;
  std::vector<Row> rows;

  void SetUp() override {
    ModelLanguage::SetUp();
    ASSERT_EQ(GDEFSTOR_OK, Declare(kDoc,
        {F("group", GDEFSTOR_FIELD_TEXT, GDEFSTOR_FIELD_MULTIPLE),
            F("one", GDEFSTOR_FIELD_TEXT),
            F("tone", GDEFSTOR_FIELD_TEXT, GDEFSTOR_FIELD_TRANSLATABLE),
            F("list", GDEFSTOR_FIELD_TEXT,
                GDEFSTOR_FIELD_MULTIPLE | GDEFSTOR_FIELD_PER_LANGUAGE),
            F("num", GDEFSTOR_FIELD_INTEGER)}));
    DeclareRel({});
    Fill();
  }

  void DeclareRel(const IndexPairs & indexes) {
    ASSERT_EQ(GDEFSTOR_OK, Declare(kRel,
        {F("name", GDEFSTOR_FIELD_TEXT, GDEFSTOR_FIELD_INDEXED),
            F("c0", GDEFSTOR_FIELD_REFERENCE, GDEFSTOR_FIELD_INDEXED),
            F("c1", GDEFSTOR_FIELD_TEXT, GDEFSTOR_FIELD_INDEXED),
            F("n1", GDEFSTOR_FIELD_INTEGER, GDEFSTOR_FIELD_INDEXED),
            F("who", GDEFSTOR_FIELD_REFERENCE, GDEFSTOR_FIELD_INDEXED)},
        indexes));
  }

  void Add(const char * id, Doc d) {
    d.id = id;
    docs.push_back(d);
    ASSERT_EQ(GDEFSTOR_OK, Create(kDoc, d.id, d.creator.c_str()));
    if (!d.saved) {
      return;
    }
    Node en;
    /* The source writes what every language shares; another language only
     * what it has of its own. */
    Node fr;
    for (const std::string & v : d.group) {
      en.Add("group", One(Text(v.c_str())));
    }
    for (const std::string & v : d.one) {
      en.Set("one", Text(v.c_str()));
    }
    for (const std::string & v : d.num) {
      en.Set("num", Integer(std::stoll(v)));
    }
    for (const std::string & v : d.tone_en) {
      en.Set("tone", Text(v.c_str()));
    }
    for (const std::string & v : d.tone_fr) {
      fr.Set("tone", Text(v.c_str()));
    }
    for (const std::string & v : d.list_en) {
      en.Add("list", One(Text(v.c_str())));
    }
    for (const std::string & v : d.list_fr) {
      fr.Add("list", One(Text(v.c_str())));
    }
    if (d.tone_fr.empty() && d.list_fr.empty()) {
      GDEFSTOR_Tree * t = Build(en);
      ASSERT_EQ(GDEFSTOR_OK, Save(d.id, 0, t));
      gdefstor_tree_free(t);
    }
    else {
      ASSERT_EQ(GDEFSTOR_OK, SaveLangs(d.id, 0, {{"en", &en}, {"fr", &fr}}));
    }
    if (d.published) {
      ASSERT_EQ(GDEFSTOR_OK, Publish(d.id));
    }
  }

  void Add(const Row & r) {
    rows.push_back(r);
    ASSERT_EQ(GDEFSTOR_OK, Create(kRel, r.id));
    if (r.state == Row::UNSAVED) {
      return;
    }
    Node n;
    n.Set("name", Text(r.name.c_str()));
    n.Set("c0", Ref(r.principal.c_str()));
    if (r.c1 != nullptr) {
      n.Set("c1", Text(r.c1));
    }
    if (r.n1 != 0) {
      n.Set("n1", Integer(r.n1));
    }
    if (r.who != nullptr) {
      n.Set("who", Ref(r.who));
    }
    GDEFSTOR_Tree * t = Build(n);
    ASSERT_EQ(GDEFSTOR_OK, Save(r.id, 0, t));
    gdefstor_tree_free(t);
    if (r.state == Row::UNPUBLISHED) {
      return;
    }
    ASSERT_EQ(GDEFSTOR_OK, InWrite([&](GDEFSTOR_Write * w) {
      return gdefstor_entity_set_state(w, r.id.data(), r.id.size(), 1,
          r.state == Row::DELETED ? 1 : 0, "u1", 2, 9000, nullptr);
    }));
  }

  void Fill() {
    Doc d;
    d.creator = "u1";
    Add("d_none", d);
    d.group = {""};
    d.one = {""};
    Add("d_blank", d);
    d.group = {"a"};
    d.one = {"a"};
    d.num = {"1"};
    d.tone_en = {"a"};
    d.tone_fr = {"b"};
    d.list_en = {"a"};
    d.list_fr = {"b"};
    d.published = true;
    Add("d_a", d);
    d = Doc();
    d.creator = "u1";
    d.group = {"", "a"};
    d.num = {"2"};
    d.tone_en = {""};
    d.list_en = {""};
    Add("d_blank_a", d);
    d = Doc();
    d.creator = "published";
    d.group = {"a", "b"};
    d.one = {"b"};
    d.num = {"3"};
    d.tone_fr = {"a"};
    d.list_fr = {"a", ""};
    d.published = true;
    Add("d_ab", d);
    d = Doc(); /* the system created it */
    d.one = {"published"};
    Add("d_sys", d);
    d = Doc();
    d.saved = false;
    d.creator = "u1";
    Add("d_unsaved", d);

    Row r;
    auto row = [&](const char * id, const char * principal, const char * c1,
                   int n1 = 0, const char * who = nullptr) {
      r = Row();
      r.id = id;
      r.principal = principal;
      r.c1 = c1;
      r.n1 = n1;
      r.who = who;
      Add(r);
    };
    row("m_null", "p_null", nullptr);
    row("m_empty", "p_empty", "");
    row("m_a", "p_a", "a", 1, "u1");
    row("m_b", "p_b", "b", 2);
    row("m_ab1", "p_ab", "a", 3);
    row("m_ab2", "p_ab", "b");
    row("m_pub", "p_pub", "published", 0, "published");
    row("m_draft", "p_draft", "draft");
    row("m_id", "p_id", "d_a");
    r = Row();
    r.id = "m_other";
    r.principal = "p_other";
    r.name = "x";
    r.c1 = "a";
    Add(r);
    int i = 0;
    for (const auto state : {Row::DELETED, Row::UNPUBLISHED, Row::UNSAVED}) {
      static const char * const ids[] = {"m_del", "m_unpub", "m_unsaved"};
      static const char * const who[] = {"p_del", "p_unpub", "p_unsaved"};
      r = Row();
      r.id = ids[i];
      r.principal = who[i];
      r.c1 = "a";
      r.state = state;
      Add(r);
      i++;
    }
  }

  /* What the record shows of @p o in the order @p lang. */
  static Set Shown(const Doc & d, Outer o, const std::string & lang) {
    bool french = lang.compare(0, 2, "fr") == 0;
    if (!d.saved && o != CREATOR && o != ID) {
      return Set();
    }
    switch (o) {
    case GROUP:
      return d.group;
    case ONE:
      return d.one;
    case TONE:
      return french && !d.tone_fr.empty() ? d.tone_fr : d.tone_en;
    case LIST:
      /* A tree saved in two languages marks both lists, an empty one too. */
      return french && !(d.tone_fr.empty() && d.list_fr.empty()) ? d.list_fr
                                                               : d.list_en;
    case NUM:
      return d.num;
    case CREATOR:
      return d.creator.empty() ? Set() : Set{d.creator};
    case ID:
      return Set{d.id};
    default:
      return Set();
    }
  }

  static bool Holds(const Tie & t, const Row & r, const Doc & d,
      const std::string & lang) {
    Set s;
    if (t.column == C1 && r.c1 != nullptr) {
      s = {r.c1};
    }
    else if (t.column == N1 && r.n1 != 0) {
      s = {std::to_string(r.n1)};
    }
    else if (t.column == WHO && r.who != nullptr) {
      s = {r.who};
    }
    if (s.empty() && t.inner_empty) {
      s = {""};
    }
    Set v = Shown(d, t.outer, lang);
    if (v.empty() && t.outer_empty) {
      v = {""};
    }
    for (const std::string & a : s) {
      for (const std::string & b : v) {
        switch (t.op) {
        case GDEFSTOR_QUERY_EQ:
          if (a == b) {
            return true;
          }
          break;
        case GDEFSTOR_QUERY_NE:
          break;
        case GDEFSTOR_QUERY_STARTS_WITH:
          if (a.compare(0, b.size(), b) == 0) {
            return true;
          }
          break;
        case GDEFSTOR_QUERY_LT:
          if (std::stoll(a) < std::stoll(b)) {
            return true;
          }
          break;
        }
      }
    }
    if (t.op == GDEFSTOR_QUERY_NE) {
      /* No pair is equal. */
      for (const std::string & a : s) {
        if (v.count(a) != 0) {
          return false;
        }
      }
      return true;
    }
    return false;
  }

  GDEFSTOR_QueryOperand OuterOperand(Q & q, const Tie & t) {
    GDEFSTOR_QueryOperand o;
    switch (t.outer) {
    case GROUP:
      o = q.Field("group", true);
      break;
    case ONE:
      o = q.Field("one", true);
      break;
    case TONE:
      o = q.Field("tone", true);
      break;
    case LIST:
      o = q.Field("list", true);
      break;
    case NUM:
      o = q.Field("num", true);
      break;
    case CREATOR:
      o = q.Meta(GDEFSTOR_META_CREATOR, true);
      break;
    default:
      o = q.Entity(true);
    }
    if (t.outer_empty) {
      o.flags |= GDEFSTOR_QUERY_EMPTY_IF_NONE;
    }
    if (t.column == C1 && (t.outer == CREATOR || t.outer == ID)) {
      o.flags |= GDEFSTOR_QUERY_AS_TEXT;
    }
    return o;
  }

  /* EXISTS a live row named "r" of @p principal, and @p more of it. */
  const GDEFSTOR_QueryNode * Related(Q & q, const char * principal,
      const GDEFSTOR_QueryNode * more) {
    GDEFSTOR_QueryOperand name = q.Field("name");
    name.flags |= GDEFSTOR_QUERY_SOURCE;
    std::vector<const GDEFSTOR_QueryNode *> all;
    all.push_back(
        q.Cmp(GDEFSTOR_QUERY_EQ, name, q.Values({Text("r")})));
    all.push_back(q.Cmp(GDEFSTOR_QUERY_EQ, q.Field("c0"),
        q.Values({Ref(principal)})));
    if (more != nullptr) {
      all.push_back(more);
    }
    all.push_back(q.Cmp(GDEFSTOR_QUERY_EQ, q.Meta(GDEFSTOR_META_DELETED),
        q.Values({Int(GDEFSTOR_FIELD_BOOLEAN, 0)})));
    all.push_back(q.Cmp(GDEFSTOR_QUERY_GE, q.Meta(GDEFSTOR_META_REVISION),
        q.Values({Integer(1)})));
    all.push_back(q.Cmp(GDEFSTOR_QUERY_EQ, q.Meta(GDEFSTOR_META_PUBLISHED),
        q.Values({Int(GDEFSTOR_FIELD_BOOLEAN, 1)})));
    return q.Op(GDEFSTOR_QUERY_EXISTS, {q.Op(GDEFSTOR_QUERY_AND, all)}, kRel);
  }

  void Expect(const GDEFSTOR_QueryNode * where, const char * lang,
      const std::function<bool(const Doc &)> & visible,
      const std::string & what) {
    Set want;
    for (const Doc & d : docs) {
      if (visible(d)) {
        want.insert(d.id);
      }
    }
    Answer a = Ask(store, kDoc, where, {}, 0, 0, lang);
    ASSERT_EQ(GDEFSTOR_OK, a.rc) << what;
    EXPECT_EQ(want, Set(a.ids.begin(), a.ids.end())) << what << " " << lang;
    EXPECT_EQ(want.size(), a.total) << what << " " << lang;
  }

  std::set<std::string> Principals() {
    std::set<std::string> p = {"p_none"};
    for (const Row & r : rows) {
      p.insert(r.principal);
    }
    return p;
  }

  bool Some(const std::string & principal,
      const std::function<bool(const Row &)> & test) {
    for (const Row & r : rows) {
      if (r.state == Row::LIVE && r.name == "r" && r.principal == principal &&
          test(r)) {
        return true;
      }
    }
    return false;
  }

  void Sweep(const Tie & t, const std::string & what) {
    Sweep(std::vector<Tie>{t}, what);
  }

  /* The ties, all of one row, for every principal and order: the predicate,
   * its complement, and it beside another grant. */
  void Sweep(const std::vector<Tie> & ties, const std::string & what) {
    bool languages = false;
    for (const Tie & t : ties) {
      languages = languages || t.outer == TONE || t.outer == LIST;
    }
    for (const std::string & p : Principals()) {
      for (const char * lang : {"en", "fr", "fr en", ""}) {
        if (!languages && std::strcmp(lang, "en") != 0) {
          continue;
        }
        Q q;
        std::vector<const GDEFSTOR_QueryNode *> more;
        for (const Tie & t : ties) {
          GDEFSTOR_QueryOperand column = q.Field(
              t.column == C1 ? "c1" : (t.column == N1 ? "n1" : "who"));
          if (t.inner_empty) {
            column.flags |= GDEFSTOR_QUERY_EMPTY_IF_NONE;
          }
          if (t.column == WHO && (t.outer == GROUP || t.outer == ONE)) {
            column.flags |= GDEFSTOR_QUERY_AS_TEXT;
          }
          more.push_back(q.Cmp(t.op, column, OuterOperand(q, t)));
        }
        const GDEFSTOR_QueryNode * related = Related(q, p.c_str(),
            more.size() == 1 ? more[0] : q.Op(GDEFSTOR_QUERY_AND, more));
        const std::string l = lang;
        auto in = [&](const Doc & d) {
          return Some(p, [&](const Row & r) {
            for (const Tie & t : ties) {
              if (!Holds(t, r, d, l)) {
                return false;
              }
            }
            return true;
          });
        };
        const std::string label = what + " " + p;
        Expect(related, lang, in, label);
        Expect(q.Op(GDEFSTOR_QUERY_NOT, {related}), lang,
            [&](const Doc & d) { return !in(d); }, "not " + label);
        const GDEFSTOR_QueryNode * other = q.Cmp(GDEFSTOR_QUERY_EQ,
            q.Field("one"), q.Values({Text("b")}));
        Expect(q.Op(GDEFSTOR_QUERY_OR, {other, related}), lang,
            [&](const Doc & d) { return d.one.count("b") != 0 || in(d); },
            "or " + label);
      }
    }
  }

  void AColumnAgainstEveryKindOfOperandOfTheRecord() {
    const Outer fields[] = {GROUP, ONE, TONE, LIST};
    const char * const names[] = {"group", "one", "tone", "list"};
    for (int f = 0; f < 4; f++) {
      for (int flags = 0; flags < 4; flags++) {
        Sweep({C1, fields[f], (flags & 1) != 0, (flags & 2) != 0,
                  GDEFSTOR_QUERY_EQ},
            std::string("c1=") + names[f] + " flags " + std::to_string(flags));
      }
    }
  }

  void AColumnAgainstTheCreatorTheIdAndANumber() {
    for (int inner = 0; inner < 2; inner++) {
      Sweep({C1, CREATOR, inner != 0, false, GDEFSTOR_QUERY_EQ},
          "c1=creator " + std::to_string(inner));
      Sweep({WHO, CREATOR, inner != 0, false, GDEFSTOR_QUERY_EQ},
          "who=creator " + std::to_string(inner));
      Sweep({C1, ID, inner != 0, false, GDEFSTOR_QUERY_EQ},
          "c1=id " + std::to_string(inner));
    }
    Sweep({N1, NUM, false, false, GDEFSTOR_QUERY_EQ}, "n1=num");
  }

  void AColumnInOtherRelations() {
    for (int flags = 0; flags < 4; flags++) {
      Sweep({C1, GROUP, (flags & 1) != 0, (flags & 2) != 0, GDEFSTOR_QUERY_NE},
          "c1!=group " + std::to_string(flags));
      Sweep({C1, ONE, (flags & 1) != 0, (flags & 2) != 0,
                GDEFSTOR_QUERY_STARTS_WITH},
          "c1 starts " + std::to_string(flags));
    }
    Sweep({N1, NUM, false, false, GDEFSTOR_QUERY_LT}, "n1<num");
  }

  /* Rows that hold every pair of a few values in c1 and who, and a number or
   * none, each under a principal of its own. */
  void FillPairs() {
    const char * const c1[] = {nullptr, "", "a", "b"};
    const char * const who[] = {nullptr, "u2", "u1", "published"};
    for (int i = 0; i < 4; i++) {
      for (int k = 0; k < 4; k++) {
        const std::string n = std::to_string(i) + std::to_string(k);
        Row r;
        r.id = "m_t" + n;
        r.principal = "p_t" + n;
        r.c1 = c1[i];
        r.who = who[k];
        r.n1 = (i + k) % 4; /* 0: none */
        Add(r);
      }
    }
  }

  /* Both columns tied to the record: a list and the creator, the id and the
   * creator, and two fields of the record. */
  void TwoColumnsAgainstTheRecord() {
    const Outer fields[] = {GROUP, ONE, TONE, LIST};
    const char * const names[] = {"group", "one", "tone", "list"};
    FillPairs();
    for (int f = 0; f < 4; f++) {
      for (int flags = 0; flags < 4; flags++) {
        for (int inner = 0; inner < 2; inner++) {
          Sweep({{C1, fields[f], (flags & 1) != 0, (flags & 2) != 0,
                     GDEFSTOR_QUERY_EQ},
                    {WHO, CREATOR, inner != 0, false, GDEFSTOR_QUERY_EQ}},
              std::string("c1=") + names[f] + " flags " +
                  std::to_string(flags) + ", who=creator " +
                  std::to_string(inner));
        }
      }
    }
    for (int inner = 0; inner < 4; inner++) {
      Sweep({{C1, ID, (inner & 1) != 0, false, GDEFSTOR_QUERY_EQ},
                {WHO, CREATOR, (inner & 2) != 0, false, GDEFSTOR_QUERY_EQ}},
          "c1=id, who=creator " + std::to_string(inner));
    }
    for (int flags = 0; flags < 4; flags++) {
      Sweep({{C1, GROUP, (flags & 1) != 0, (flags & 2) != 0,
                 GDEFSTOR_QUERY_EQ},
                {N1, NUM, false, false, GDEFSTOR_QUERY_EQ}},
          "c1=group, n1=num " + std::to_string(flags));
      Sweep({{C1, ONE, (flags & 1) != 0, (flags & 2) != 0,
                 GDEFSTOR_QUERY_EQ},
                {N1, NUM, false, false, GDEFSTOR_QUERY_EQ}},
          "c1=one, n1=num " + std::to_string(flags));
      /* Both ties with an empty-value case of their own. */
      Sweep({{C1, GROUP, (flags & 1) != 0, (flags & 2) != 0,
                 GDEFSTOR_QUERY_EQ},
                {WHO, ONE, (flags & 2) != 0, (flags & 1) != 0,
                    GDEFSTOR_QUERY_EQ}},
          "c1=group, who=one " + std::to_string(flags));
    }
  }

  /* Two columns by constants, no tie to the record. */
  void TwoColumnsByConstants() {
    for (const std::string & p : Principals()) {
      for (const char * word : {"a", "b"}) {
        Q q;
        const GDEFSTOR_QueryNode * related = Related(q, p.c_str(),
            q.Cmp(GDEFSTOR_QUERY_EQ, q.Field("c1"),
                q.Values({Text(word)})));
        auto in = [&](const Doc &) {
          return Some(p, [&](const Row & r) {
            return r.c1 != nullptr && std::string(r.c1) == word;
          });
        };
        Expect(related, "en", in, "c1 is " + p);
        Expect(q.Op(GDEFSTOR_QUERY_NOT, {related}), "en",
            [&](const Doc & d) { return !in(d); }, "not c1 is " + p);
      }
    }
  }

  void ARowNotTiedToAColumnOfTheRecord() {
    for (const std::string & p : Principals()) {
      Q q;
      auto pub = [&](int value) {
        return q.Cmp(GDEFSTOR_QUERY_EQ,
            q.Meta(GDEFSTOR_META_PUBLISHED, true),
            q.Values({Int(GDEFSTOR_FIELD_BOOLEAN, value)}));
      };
      auto says = [&](const char * word) {
        return q.Cmp(GDEFSTOR_QUERY_EQ, q.Field("c1"),
            q.Values({Text(word)}));
      };
      const GDEFSTOR_QueryNode * state = q.Op(GDEFSTOR_QUERY_OR,
          {q.Op(GDEFSTOR_QUERY_AND, {pub(1), says("published")}),
              q.Op(GDEFSTOR_QUERY_AND, {pub(0), says("draft")})});
      auto in_state = [&](const Doc & d) {
        return Some(p, [&](const Row & r) {
          return r.c1 != nullptr &&
                 std::string(r.c1) == (d.published ? "published" : "draft");
        });
      };
      const GDEFSTOR_QueryNode * related = Related(q, p.c_str(), state);
      Expect(related, "en", in_state, "state " + p);
      Expect(q.Op(GDEFSTOR_QUERY_NOT, {related}), "en",
          [&](const Doc & d) { return !in_state(d); }, "not state " + p);
      Expect(Related(q, p.c_str(), nullptr), "en",
          [&](const Doc &) {
            return Some(p, [](const Row &) { return true; });
          },
          "principal " + p);
      /* A column that is empty or has no value, by a constant. */
      GDEFSTOR_QueryOperand c1 = q.Field("c1");
      c1.flags |= GDEFSTOR_QUERY_EMPTY_IF_NONE;
      Expect(Related(q, p.c_str(),
                 q.Cmp(GDEFSTOR_QUERY_EQ, c1, q.Values({Text("")}))),
          "en",
          [&](const Doc &) {
            return Some(p, [](const Row & r) {
              return r.c1 == nullptr || r.c1[0] == '\0';
            });
          },
          "c1='' " + p);
    }
  }
};

TEST_F(ModelMembership, AColumnAgainstEveryKindOfOperandOfTheRecord) {
  AColumnAgainstEveryKindOfOperandOfTheRecord();
}

TEST_F(ModelMembership, AColumnAgainstTheCreatorTheIdAndANumber) {
  AColumnAgainstTheCreatorTheIdAndANumber();
}

TEST_F(ModelMembership, AColumnInOtherRelations) {
  AColumnInOtherRelations();
}

/* Nothing ties the row to the record: the principal alone drives, and the
 * record's state is read inside the row's predicate. */
TEST_F(ModelMembership, ARowNotTiedToAColumnOfTheRecord) {
  ARowNotTiedToAColumnOfTheRecord();
}

/* Each column indexed with the principal: the principal is sought with the
 * tie. */
TEST_F(ModelMembership, ColumnsIndexedWithThePrincipal) {
  DeclareRel({{"c0", "c1"}, {"who", "c0"}, {"c0", "n1"}});
  AColumnAgainstEveryKindOfOperandOfTheRecord();
  AColumnAgainstTheCreatorTheIdAndANumber();
  AColumnInOtherRelations();
  ARowNotTiedToAColumnOfTheRecord();
  TwoColumnsByConstants();
}

/* Two columns indexed together and neither with the principal: the two ties
 * are sought at once, with the empty-value cases of each. */
TEST_F(ModelMembership, TwoTiesIndexedTogether) {
  DeclareRel({{"c1", "who"}, {"c1", "n1"}});
  TwoColumnsAgainstTheRecord();
}

TEST_F(ModelMembership, TwoTiesWithNoIndexOverThem) {
  TwoColumnsAgainstTheRecord();
}

} /* namespace membership */
