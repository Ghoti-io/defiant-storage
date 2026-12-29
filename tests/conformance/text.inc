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
 * The text predicates (query.h, "Text predicates"): CONTAINS and STARTS_WITH
 * over every shape of text field, and after every kind of write that changes
 * what a backend must keep to answer them. Included by model.inc after
 * language.inc, so every backend runs it and every backend gives the same
 * answers.
 */

const char * const kDoc = "site.doc";

inline std::vector<Field> DocType() {
  return {F("title", GDEFSTOR_FIELD_TEXT,
              GDEFSTOR_FIELD_INDEXED | GDEFSTOR_FIELD_TRANSLATABLE),
      F("code", GDEFSTOR_FIELD_TEXT),
      F("words", GDEFSTOR_FIELD_TEXT, GDEFSTOR_FIELD_MULTIPLE),
      F("notes", GDEFSTOR_FIELD_TEXT,
          GDEFSTOR_FIELD_MULTIPLE | GDEFSTOR_FIELD_PER_LANGUAGE),
      G("box", GDEFSTOR_FIELD_MULTIPLE, {F("line", GDEFSTOR_FIELD_TEXT)}),
      F("secret", GDEFSTOR_FIELD_TEXT, GDEFSTOR_FIELD_PERSONAL),
      F("mark", GDEFSTOR_FIELD_REFERENCE), F("n", GDEFSTOR_FIELD_INTEGER)};
}

/* Sharp s, a Greek word ending in a final sigma, a capital I with a dot above,
 * and an e with an acute, composed and decomposed. */
const char * const kStreet = "Stra\xC3\x9F" "e";
const char * const kRoad =
    "\xCE\x9F\xCE\x94\xCE\x9F\xCE\xA3"; /* capital omicron delta omicron sigma */
const char * const kRoadFinal =
    "\xCE\xBF\xCE\xB4\xCE\xBF\xCF\x82"; /* small, final sigma */
const char * const kIstanbul = "\xC4\xB0stanbul";
const char * const kCafe = "Caf\xC3\xA9";
const char * const kCafeApart = "cafe\xCC\x81";

class ModelText : public ModelLanguage {
 protected:
  Q q;

  void SetUp() override {
    ModelLanguage::SetUp();
    ASSERT_EQ(GDEFSTOR_OK, Declare(kDoc, DocType()));
  }

  void Doc(const std::string & pid, const Node & en,
      const Node * fr = nullptr) {
    ASSERT_EQ(GDEFSTOR_OK, Create(kDoc, pid));
    ASSERT_EQ(GDEFSTOR_OK, fr == nullptr ? SaveLangs(pid, 0, {{"en", &en}})
                                         : SaveLangs(pid, 0,
                                               {{"en", &en}, {"fr", fr}}));
  }

  static Node Titled(const char * title) {
    Node n;
    n.Set("title", Text(title));
    return n;
  }

  GDEFSTOR_QueryOperand Const(std::vector<const char *> texts) {
    std::vector<GDEFSTOR_Value> v;
    for (const char * t : texts) {
      v.push_back(Text(t));
    }
    return q.Values(v);
  }

  Answer On(GDEFSTOR_Store * s, int op, const std::string & field,
      const char * needle, const char * lang = "en") {
    return Ask(s, kDoc, q.Cmp(op, q.Field(field), Const({needle})), {}, 0, 0,
        lang);
  }
  Answer Has(const std::string & field, const char * needle,
      const char * lang = "en") {
    return On(store, GDEFSTOR_QUERY_CONTAINS, field, needle, lang);
  }
  Answer Starts(const std::string & field, const char * needle,
      const char * lang = "en") {
    return On(store, GDEFSTOR_QUERY_STARTS_WITH, field, needle, lang);
  }
};

TEST_F(ModelText, CaseAndCompositionAreIgnored) {
  Doc("d1", Titled(kStreet));
  Doc("d2", Titled(kRoad));
  Doc("d3", Titled(kIstanbul));
  Doc("d4", Titled(kCafe));
  Doc("d5", Titled(kCafeApart));
  Doc("d6", Titled("100%_done"));
  EXPECT_EQ(Ids({"d1"}, 1), Has("title", "STRASSE"));
  EXPECT_EQ(Ids({"d1"}, 1), Starts("title", "strass"));
  /* Inside the expansion of the sharp s. */
  EXPECT_EQ(Ids({"d1"}, 1), Has("title", "asse"));
  EXPECT_EQ(Ids({"d2"}, 1), Has("title", kRoadFinal));
  EXPECT_EQ(Ids({"d2"}, 1), Has("title", "\xCE\xBF\xCE\xB4\xCE\xBF\xCF\x83"));
  /* The default folding keeps the dot: it is no plain i. */
  EXPECT_EQ(Ids({}, 0), Has("title", "istanbul"));
  EXPECT_EQ(Ids({"d3"}, 1), Has("title", "i\xCC\x87STAN"));
  EXPECT_EQ(Ids({"d4", "d5"}, 2), Has("title", kCafeApart));
  EXPECT_EQ(Ids({"d4", "d5"}, 2), Has("title", "CAF\xC3\x89"));
  /* An e is no accented e. */
  EXPECT_EQ(Ids({}, 0), Has("title", "cafe"));
  EXPECT_EQ(Ids({"d4", "d5"}, 2), Starts("title", "caf"));
  /* Nothing is a wildcard. */
  EXPECT_EQ(Ids({"d6"}, 1), Has("title", "%_d"));
  EXPECT_EQ(Ids({}, 0), Has("title", "1_0"));
  EXPECT_EQ(Ids({}, 0), Has("title", "100%done"));
  EXPECT_EQ(Ids({}, 0), Starts("title", "%"));
  EXPECT_EQ(Ids({}, 0), Starts("title", "done"));
  EXPECT_EQ(Ids({"d6"}, 1), Has("title", "done"));
  /* Equality is by bytes. */
  EXPECT_EQ(Ids({}, 0), Ask(store, kDoc, q.Cmp(GDEFSTOR_QUERY_EQ,
      q.Field("title"), Const({"caf\xC3\xA9"}))));
  /* Not, and a list of needles. */
  EXPECT_EQ(Ids({"d2", "d3", "d4", "d5", "d6"}, 5), Ask(store, kDoc,
      q.Op(GDEFSTOR_QUERY_NOT, {q.Cmp(GDEFSTOR_QUERY_CONTAINS,
          q.Field("title"), Const({"STRASSE"}))})));
  EXPECT_EQ(Ids({"d1", "d6"}, 2), Ask(store, kDoc, q.Cmp(
      GDEFSTOR_QUERY_CONTAINS, q.Field("title"), Const({"DONE", "rasse"}))));
  EXPECT_EQ(Ids({}, 0), Ask(store, kDoc, q.Cmp(GDEFSTOR_QUERY_CONTAINS,
      q.Field("title"), Const({}))));
}

TEST_F(ModelText, ListsGroupsAbsentValuesAndTwoFields) {
  Node one = Titled("Alpha");
  one.Set("code", Text("LPH"));
  one.Add("words", ::model_conformance::One(Text("Gamma")));
  one.Add("words", ::model_conformance::One(Text("Delta")));
  one.Add("box").Set("line", Text("first LINE"));
  Doc("d1", one);
  Node two = Titled("Beta");
  two.Set("code", Text("zzz"));
  two.Add("box").Set("line", Text("second"));
  two.Add("box").Set("line", Text("third Line"));
  Doc("d2", two);
  Node three; /* no title, no code */
  three.Set("n", Integer(1));
  Doc("d3", three);
  ASSERT_EQ(GDEFSTOR_OK, Create(kDoc, "d4")); /* no revision */
  EXPECT_EQ(Ids({"d1"}, 1), Has("words", "amm"));
  EXPECT_EQ(Ids({"d1"}, 1), Starts("words", "DEL"));
  EXPECT_EQ(Ids({"d1", "d2"}, 2), Has("box.line", "line"));
  EXPECT_EQ(Ids({"d1"}, 1), Starts("box.line", "FIRST"));
  /* An empty needle holds for any text there is. */
  EXPECT_EQ(Ids({"d1", "d2"}, 2), Has("title", ""));
  EXPECT_EQ(Ids({"d1", "d2"}, 2), Starts("title", ""));
  EXPECT_EQ(Ids({"d1"}, 1), Has("words", ""));
  /* Two fields: the second found in the first. */
  EXPECT_EQ(Ids({"d1"}, 1), Ask(store, kDoc, q.Cmp(GDEFSTOR_QUERY_CONTAINS,
      q.Field("title"), q.Field("code"))));
  EXPECT_EQ(Ids({}, 0), Ask(store, kDoc, q.Cmp(GDEFSTOR_QUERY_STARTS_WITH,
      q.Field("title"), q.Field("code"))));
  /* A field as the needle of a constant. */
  EXPECT_EQ(Ids({"d1"}, 1), Ask(store, kDoc, q.Cmp(GDEFSTOR_QUERY_CONTAINS,
      Const({"ALPHABET"}), q.Field("title"))));
  /* With no value read as the empty text. */
  auto empty = [&](const char * field) {
    GDEFSTOR_QueryOperand o = q.Field(field);
    o.flags = GDEFSTOR_QUERY_EMPTY_IF_NONE;
    return o;
  };
  auto ask = [&](int op, GDEFSTOR_QueryOperand l, GDEFSTOR_QueryOperand r) {
    return Ask(store, kDoc, q.Cmp(op, l, r));
  };
  const Answer all = Ids({"d1", "d2", "d3", "d4"}, 4);
  const int has = GDEFSTOR_QUERY_CONTAINS;
  const int starts = GDEFSTOR_QUERY_STARTS_WITH;
  EXPECT_EQ(all, ask(has, empty("title"), Const({""})));
  EXPECT_EQ(all, ask(starts, empty("words"), Const({""})));
  EXPECT_EQ(Ids({"d1"}, 1), ask(has, empty("title"), Const({"alp"})));
  /* A title with no value is the empty needle, contained in any text; the
   * others' titles are not in "x". */
  EXPECT_EQ(Ids({"d3", "d4"}, 2), ask(has, Const({"x"}), empty("title")));
  /* The needle has no value: every haystack that has one, or reads as one. */
  EXPECT_EQ(Ids({"d3", "d4"}, 2), ask(has, Const({""}), empty("title")));
  /* Both may be none: d1 holds its code, d3 and d4 read "" in "". */
  EXPECT_EQ(Ids({"d1", "d3", "d4"}, 3),
      ask(has, empty("title"), empty("code")));
  EXPECT_EQ(Ids({"d1"}, 1), ask(has, q.Field("title"), empty("code")));
  EXPECT_EQ(Ids({"d1"}, 1), ask(has, empty("title"), q.Field("code")));
}

TEST_F(ModelText, TwoConstantsAreDecidedTheSameWay) {
  Doc("d1", Titled("x"));
  auto holds = [&](int op, std::vector<const char *> l,
      std::vector<const char *> r) {
    return Ask(store, kDoc, q.Cmp(op, Const(l), Const(r))).total == 1;
  };
  const int has = GDEFSTOR_QUERY_CONTAINS;
  const int starts = GDEFSTOR_QUERY_STARTS_WITH;
  EXPECT_TRUE(holds(has, {kStreet}, {"STRASSE"}));
  EXPECT_TRUE(holds(has, {"a", kCafe}, {"zz", kCafeApart}));
  EXPECT_FALSE(holds(has, {kCafe}, {"cafe"}));
  EXPECT_TRUE(holds(starts, {"Hello"}, {"HE"}));
  EXPECT_FALSE(holds(starts, {"Hello"}, {"llo"}));
  EXPECT_TRUE(holds(has, {""}, {""}));
  EXPECT_FALSE(holds(has, {""}, {"a"}));
  EXPECT_FALSE(holds(has, {}, {""}));
  EXPECT_FALSE(holds(has, {"a"}, {}));
}

TEST_F(ModelText, TextPredicatesReadOnlyTexts) {
  Doc("d1", Titled("x"));
  const GDEFSTOR_Result no = GDEFSTOR_ERR_INVALID;
  auto rc = [&](GDEFSTOR_QueryOperand l, GDEFSTOR_QueryOperand r) {
    return Ask(store, kDoc, q.Cmp(GDEFSTOR_QUERY_CONTAINS, l, r)).rc;
  };
  GDEFSTOR_QueryOperand mark = q.Field("mark");
  EXPECT_EQ(no, rc(mark, Const({"x"})));
  EXPECT_EQ(no, rc(mark, q.Values({Ref("x")})));
  EXPECT_EQ(no, rc(q.Field("n"), q.Values({Integer(1)})));
  EXPECT_EQ(no, rc(q.Field("title"), q.Values({Integer(1)})));
  EXPECT_EQ(no, rc(q.Field("secret"), Const({"x"})));
  EXPECT_EQ(no, rc(q.Meta(GDEFSTOR_META_CREATOR), q.Values({Ref("u")})));
  EXPECT_EQ(no, rc(q.Entity(), q.Values({Ref("u")})));
  /* A reference read as a text is still no text field. */
  mark.flags = GDEFSTOR_QUERY_AS_TEXT;
  EXPECT_EQ(no, rc(mark, Const({"x"})));
  GDEFSTOR_QueryOperand who = q.Meta(GDEFSTOR_META_CREATOR);
  who.flags = GDEFSTOR_QUERY_AS_TEXT;
  EXPECT_EQ(no, rc(who, Const({"u"})));
}

TEST_F(ModelText, TranslatedAndPerLanguageTexts) {
  Node en = Titled(kStreet);
  en.Add("notes", ::model_conformance::One(Text("English NOTE")));
  Node fr = Titled("Rue Haute");
  fr.Add("notes", ::model_conformance::One(Text("Note fran\xC3\xA7" "aise")));
  Doc("d1", en, &fr);
  Doc("d2", Titled("Elm Street"));
  EXPECT_EQ(Ids({"d1"}, 1), Has("title", "RUE H", "fr"));
  EXPECT_EQ(Ids({}, 0), Has("title", "strasse", "fr"));
  EXPECT_EQ(Ids({"d1"}, 1), Has("title", "strasse", "de"));
  EXPECT_EQ(Ids({"d2"}, 1), Has("title", "street", "fr"));
  EXPECT_EQ(Ids({"d1"}, 1), Starts("title", "rue", "fr"));
  EXPECT_EQ(Ids({"d1"}, 1), Has("notes", "FRAN\xC3\x87", "fr"));
  EXPECT_EQ(Ids({}, 0), Has("notes", "english", "fr"));
  EXPECT_EQ(Ids({"d1"}, 1), Has("notes", "english", "de"));
  /* The source alone, under any order. */
  GDEFSTOR_QueryOperand source = q.Field("title");
  source.flags = GDEFSTOR_QUERY_SOURCE;
  EXPECT_EQ(Ids({"d1"}, 1), Ask(store, kDoc, q.Cmp(GDEFSTOR_QUERY_CONTAINS,
      source, Const({"strasse"})), {}, 0, 0, "fr"));
}

TEST_F(ModelText, EveryWriteKeepsWhatIsSearched) {
  Node one = Titled("First Draft");
  one.Add("words", ::model_conformance::One(Text("Apple")));
  Doc("d1", one);
  EXPECT_EQ(Ids({"d1"}, 1), Has("title", "DRAFT"));
  /* A save. */
  Node two = Titled("Second Version");
  two.Add("words", ::model_conformance::One(Text("Pear")));
  uint64_t rev = 0;
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("d1", 1, {{"en", &two}}, &rev));
  EXPECT_EQ(Ids({}, 0), Has("title", "draft"));
  EXPECT_EQ(Ids({"d1"}, 1), Has("title", "version"));
  EXPECT_EQ(Ids({"d1"}, 1), Has("words", "PEAR"));
  EXPECT_EQ(Ids({}, 0), Has("words", "apple"));
  /* Publish, then revert. */
  ASSERT_EQ(GDEFSTOR_OK, InWrite([&](GDEFSTOR_Write * w) {
    return gdefstor_entity_set_state(w, "d1", 2, 1, 0, "u1", 2, 9000, nullptr);
  }));
  EXPECT_EQ(Ids({"d1"}, 1), Has("title", "version"));
  ASSERT_EQ(GDEFSTOR_OK, Revert("d1", 2, 1));
  EXPECT_EQ(Ids({"d1"}, 1), Has("title", "draft"));
  EXPECT_EQ(Ids({}, 0), Has("title", "version"));
  EXPECT_EQ(Ids({"d1"}, 1), Has("words", "apple"));
  /* A translation, and its removal. */
  Node fr = Titled("Brouillon");
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("d1", 3, {{"fr", &fr}}));
  EXPECT_EQ(Ids({"d1"}, 1), Has("title", "BROUIL", "fr"));
  ASSERT_EQ(GDEFSTOR_OK, Remove("d1", 4, "fr"));
  EXPECT_EQ(Ids({}, 0), Has("title", "brouil", "fr"));
  EXPECT_EQ(Ids({"d1"}, 1), Has("title", "draft", "fr"));
  /* A field added to a type with data. */
  std::vector<Field> more = DocType();
  more.push_back(F("extra", GDEFSTOR_FIELD_TEXT, GDEFSTOR_FIELD_TRANSLATABLE));
  ASSERT_EQ(GDEFSTOR_OK, Declare(kDoc, more));
  EXPECT_EQ(Ids({}, 0), Has("extra", ""));
  Node three = In("d1", "en");
  three.Set("extra", Text("Added LATER"));
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("d1", 5, {{"en", &three}}));
  EXPECT_EQ(Ids({"d1"}, 1), Has("extra", "later"));
  Node fr2 = Titled("Encore");
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("d1", 6, {{"fr", &fr2}}));
  auto asks = [&](GDEFSTOR_Store * s) {
    return std::vector<Answer>{
        On(s, GDEFSTOR_QUERY_CONTAINS, "title", "DRAFT"),
        On(s, GDEFSTOR_QUERY_CONTAINS, "title", "ENCORE", "fr"),
        On(s, GDEFSTOR_QUERY_CONTAINS, "words", "APPLE"),
        On(s, GDEFSTOR_QUERY_STARTS_WITH, "extra", "added")};
  };
  const std::vector<Answer> want(4, Ids({"d1"}, 1));
  EXPECT_EQ(want, asks(store));
  /* A rebuild of what is derived. */
  ASSERT_EQ(GDEFSTOR_OK, InWrite([&](GDEFSTOR_Write * w) {
    return gdefstor_model_rebuild(w);
  }));
  EXPECT_EQ(want, asks(store));
  /* An import. */
  GDEFSTOR_Store * copy = nullptr;
  ASSERT_EQ(GDEFSTOR_OK, ModelOpen(&copy, nullptr));
  std::string why;
  EXPECT_EQ(GDEFSTOR_OK, snapshot_fixture::Import(copy, kTenant,
      snapshot_fixture::Export(store, kTenant), &why)) << why;
  EXPECT_EQ(want, asks(copy));
  ModelClose(copy);
}
