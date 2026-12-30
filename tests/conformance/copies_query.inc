/*
 * SPDX-License-Identifier: LGPL-3.0-only
 *
 * Copyright (C) 2026 Corey Pennycuff
 *
 * This file is part of Ghoti.io Defiant Storage.
 */

/*
 * A saved language copy never changes an answer. The same queries, flat and
 * nested, are asked with no copy, with every copy pending, part way through a
 * build and ready; every answer must be the one given with no copy. Included
 * by nested.inc.
 */

const char * const kCq = "cq.page";
/* A second type with copied fields, translated into other languages than the
 * first, and a relation between the two with a copied field of its own. */
const char * const kCqTopic = "cq.topic";
const char * const kCqRel = "cq.rel";

class ModelCopiesQuery : public ModelCopies {
 protected:
  size_t nonempty = 0;
  size_t related_nonempty[5] = {0, 0, 0, 0, 0};

  void SetUp() override {
    ModelCopies::SetUp();
    const unsigned t = GDEFSTOR_FIELD_TRANSLATABLE;
    const unsigned it = GDEFSTOR_FIELD_INDEXED | GDEFSTOR_FIELD_TRANSLATABLE;
    ASSERT_EQ(GDEFSTOR_OK, Declare(kCq,
        {F("title", GDEFSTOR_FIELD_TEXT, it),
            F("rank", GDEFSTOR_FIELD_INTEGER, it),
            F("labels", GDEFSTOR_FIELD_TEXT, GDEFSTOR_FIELD_MULTIPLE | it),
            F("note", GDEFSTOR_FIELD_TEXT, t),
            F("code", GDEFSTOR_FIELD_TEXT, GDEFSTOR_FIELD_INDEXED),
            F("topic", GDEFSTOR_FIELD_REFERENCE, 0)}));
    ASSERT_EQ(GDEFSTOR_OK, Declare(kCqTopic,
        {F("label", GDEFSTOR_FIELD_TEXT, it),
            F("weight", GDEFSTOR_FIELD_INTEGER, it)}));
    ASSERT_EQ(GDEFSTOR_OK, Declare(kCqRel,
        {F("c0", GDEFSTOR_FIELD_REFERENCE, 0),
            F("c1", GDEFSTOR_FIELD_REFERENCE, 0),
            F("mark", GDEFSTOR_FIELD_TEXT, it)}));
    Topics();
    Data();
    Relations();
  }

  void Save(const char * type, const std::string & id, const std::string & tag,
      const Node & n) {
    ASSERT_EQ(GDEFSTOR_OK, Create(type, id));
    ASSERT_EQ(GDEFSTOR_OK, SaveLangs(id, 0, {{tag, &n}}));
  }

  void Say(const std::string & id, const std::string & tag,
      const char * field, const char * value) {
    Node t;
    t.Set(field, Text(value));
    ASSERT_EQ(GDEFSTOR_OK, SaveLangs(id, Head(id), {{tag, &t}}));
  }

  /* "de" is a language no page is written in, so a chain reduces to one
   * thing for a topic and to another for a page. */
  void Topics() {
    static const char * const kLabel[] = {"apple", "banana", "cherry", "date"};
    for (int i = 0; i < 4; i++) {
      std::string pid = "t" + std::to_string(i);
      Node n;
      n.Set("label", Text(kLabel[i]));
      n.Set("weight", Integer(i));
      Save(kCqTopic, pid, "en", n);
    }
    Say("t0", "fr", "label", "cherry");
    Say("t0", "de", "label", "banana");
    Say("t1", "de", "label", "apple");
    Say("t3", "fr-CA", "label", "apple");
  }

  void Relations() {
    for (int i = 0; i < 12; i++) {
      std::string pid = "r" + std::to_string(i);
      Node n;
      n.Set("c0", Ref(("c" + std::to_string(i)).c_str()));
      n.Set("c1", Ref(("t" + std::to_string((i + 1) % 4)).c_str()));
      n.Set("mark", Text(i % 2 == 0 ? "on" : "off"));
      Save(kCqRel, pid, "en", n);
      if (i % 3 == 0) {
        Say(pid, "fr", "mark", i % 2 == 0 ? "off" : "on");
      }
    }
  }

  /* Records with every value, with none of the copied ones, in two sources,
   * translated into one language, two or none, one of them deleted. */
  void Data() {
    static const char * const kTitle[] = {
        "apple", "banana", "cherry", "Apple", "", "date"};
    static const char * const kLabel[] = {"x", "y", "z"};
    for (int i = 0; i < 18; i++) {
      std::string pid = "c" + std::to_string(i);
      std::string source = i % 5 == 4 ? "fr-CA" : "en";
      Node n;
      if (i % 7 != 6) {
        n.Set("title", Text(kTitle[i % 6]));
        n.Set("rank", Integer(i % 4));
        n.Add("labels", One(Text(kLabel[i % 3])));
        if (i % 2 == 0) {
          n.Add("labels", One(Text(kLabel[(i + 1) % 3])));
        }
        n.Set("note", Text("note"));
      }
      n.Set("code", Text(i % 3 == 0 ? "hide" : "show"));
      if (i % 6 != 5) {
        n.Set("topic", Ref(("t" + std::to_string(i % 4)).c_str()));
      }
      /* What Translated() reads the labels' item ids from. */
      pages[pid].source = source;
      ASSERT_EQ(GDEFSTOR_OK, Create(kCq, pid));
      ASSERT_EQ(GDEFSTOR_OK, SaveLangs(pid, 0, {{source, &n}}));
      if (i % 3 != 2 && source == "en" && i % 7 != 6) {
        Translate(pid, "fr", kTitle[(i + 1) % 6], kLabel[(i + 2) % 3]);
      }
      if (i % 4 == 1 && source == "en" && i % 7 != 6) {
        Translate(pid, "fr-CA", kTitle[(i + 3) % 6], kLabel[i % 3]);
      }
    }
    ASSERT_EQ(GDEFSTOR_OK, InWrite([&](GDEFSTOR_Write * w) {
      return gdefstor_entity_set_state(w, "c3", 2, 0, 1, "u1", 2, 9000,
          nullptr);
    }));
  }

  void Translate(const std::string & pid, const std::string & tag,
      const char * title, const char * label) {
    uint64_t head = Head(pid);
    Node t = Translated(pid, tag, title);
    if (!t.kids["labels"].empty()) {
      t.kids["labels"].front().Set("", Text(label));
    }
    ASSERT_EQ(GDEFSTOR_OK, SaveLangs(pid, head, {{tag, &t}}));
  }

  /* One predicate of each shape over the record at node 0. */
  std::vector<const GDEFSTOR_QueryNode *> Predicates(
      Q & q, bool nested = false) {
    auto field = [&](const char * p, int flags = 0) {
      GDEFSTOR_QueryOperand o = q.Field(p);
      o.flags |= flags;
      return o;
    };
    auto cmp = [&](int op, const char * p, const char * v) {
      return q.Cmp(op, field(p), q.Values({Text(v)}));
    };
    const GDEFSTOR_QueryNode * apple = cmp(GDEFSTOR_QUERY_EQ, "title", "apple");
    /* A path predicate reads no list the node does not walk. */
    const GDEFSTOR_QueryNode * x = nested
        ? cmp(GDEFSTOR_QUERY_EQ, "code", "show")
        : cmp(GDEFSTOR_QUERY_EQ, "labels", "x");
    const GDEFSTOR_QueryNode * low =
        q.Cmp(GDEFSTOR_QUERY_LT, field("rank"), q.Values({Integer(2)}));
    GDEFSTOR_QueryOperand none;
    std::memset(&none, 0, sizeof none);
    return {apple, x, low,
        cmp(GDEFSTOR_QUERY_NE, "title", "apple"),
        q.Op(GDEFSTOR_QUERY_NOT, {apple}),
        q.Op(GDEFSTOR_QUERY_OR, {apple, x}),
        q.Op(GDEFSTOR_QUERY_AND, {low, x}),
        q.Cmp(GDEFSTOR_QUERY_IN, field("title"),
            q.Values({Text("banana"), Text("cherry")})),
        q.Cmp(GDEFSTOR_QUERY_GE, field("rank"), q.Values({Integer(2)})),
        cmp(GDEFSTOR_QUERY_STARTS_WITH, "title", "a"),
        cmp(GDEFSTOR_QUERY_CONTAINS, "title", "an"),
        q.Cmp(GDEFSTOR_QUERY_EQ,
            field("title", GDEFSTOR_QUERY_EMPTY_IF_NONE),
            q.Values({Text("")})),
        q.Cmp(GDEFSTOR_QUERY_MISSING, field("title"), none)};
  }

  /* Every answer of every query, as text. */
  std::vector<std::string> Answers() {
    static const char * const kOrders[] = {
        "fr-CA fr", "fr", "fr-CA", "fr fr-CA en", "de fr", "en"};
    std::vector<std::string> out;
    Q q;
    std::vector<const GDEFSTOR_QueryNode *> preds = Predicates(q);
    preds.push_back(nullptr);
    auto sort = [&](const char * p, bool desc) {
      return By(q.Field(p), desc);
    };
    const std::vector<std::vector<GDEFSTOR_QuerySort>> sorts = {{},
        {sort("title", false)}, {sort("title", true)},
        {sort("rank", true), sort("title", false)}};
    for (const char * order : kOrders) {
      for (size_t p = 0; p < preds.size(); p++) {
        /* A test for no value is a path predicate's alone. */
        if (preds[p] != nullptr && preds[p]->op == GDEFSTOR_QUERY_MISSING) {
          continue;
        }
        for (size_t s = 0; s < sorts.size(); s++) {
          Answer a = Ask(store, kCq, preds[p], sorts[s], s % 2 == 1 ? 2 : 0,
              p % 2 == 1 ? 5 : 0, order);
          std::ostringstream os;
          os << order << " p" << p << " s" << s << ": " << a;
          out.push_back(os.str());
          nonempty += !a.ids.empty();
        }
      }
      Nested(order, &out);
      Related(order, &out);
    }
    return out;
  }

  /* Every shape that reads the second type beside the first: a forward link
   * with a `where` on the far record, optional and required; a link through
   * the relation with `link_where`; a reverse link; and an EXISTS. */
  void Related(const char * order, std::vector<std::string> * out) {
    for (const char * label : {"apple", "banana", "cherry"}) {
      for (int form = 0; form < 5; form++) {
        for (int paged = 0; paged < 4; paged++) {
          Tree t;
          const bool desc = (paged & 1) != 0;
          const GDEFSTOR_QueryNode * on_topic =
              t.Eq(t.q.Field("label"), label);
          if (form == 3) {
            t.Base(kCqTopic, on_topic);
            size_t pages_of = t.Reverse(0, "topic", {t.T(kCq,
                t.Eq(t.q.Field("title"), "apple"))});
            t.Col(t.Ent(0));
            t.Col(t.F(0, "label"));
            t.Col(t.Ent(pages_of));
            t.Col(t.F(pages_of, "title"));
            t.Sort(0, {{t.F(0, "label"), desc}});
          } else if (form == 4) {
            /* Some topic is this page's and has the label. */
            GDEFSTOR_QueryOperand topic = t.q.Field("topic", true);
            const GDEFSTOR_QueryNode * exists = t.q.Op(GDEFSTOR_QUERY_EXISTS,
                {t.q.Op(GDEFSTOR_QUERY_AND,
                    {on_topic,
                        t.q.Cmp(GDEFSTOR_QUERY_EQ, t.q.Entity(), topic)})},
                kCqTopic);
            t.Base(kCq, exists);
            t.Col(t.Ent(0));
            t.Col(t.F(0, "title"));
            t.Sort(0, {{t.F(0, "title"), desc}});
          } else {
            t.Base(kCq);
            size_t far;
            if (form == 2) {
              far = t.Link(0, kCqRel, "c0", "c1", {t.T(kCqTopic, on_topic)},
                  t.Eq(t.q.Field("mark"), "on"));
            } else {
              far = t.Follow(0, "topic", {t.T(kCqTopic, on_topic)});
              t.nodes[far].required = form == 1;
            }
            t.Col(t.Ent(0));
            t.Col(t.F(0, "title"));
            t.Col(t.Ent(far));
            t.Col(t.F(far, "label"));
            t.Sort(0, {{t.F(0, "title"), desc}});
          }
          t.skip = (paged & 2) != 0;
          t.offset = paged == 3 ? 2 : 0;
          t.limit = 6;
          t.lang = order;
          Out o = Fetch(store, t);
          std::string s = std::string(order) + " related " + label + " f" +
              std::to_string(form) + " g" + std::to_string(paged) + ": rc=" +
              std::to_string(o.rc) + " total=" + std::to_string(o.total);
          for (const std::string & r : o.rows) {
            s += " | " + r;
          }
          out->push_back(s);
          nonempty += !o.rows.empty();
          related_nonempty[form] += !o.rows.empty();
          EXPECT_EQ(GDEFSTOR_OK, o.rc) << s;
        }
      }
    }
  }

  /* The nested forms: a `where`, a `require`, a field condition, a test
   * column, and a sort with and without a total. */
  void Nested(const char * order, std::vector<std::string> * out) {
    Q shapes;
    const size_t count = Predicates(shapes, true).size();
    for (size_t p = 0; p <= count; p++) {
      for (int form = 0; form < 4; form++) {
        for (int paged = 0; paged < 4; paged++) {
          Tree t;
          std::vector<const GDEFSTOR_QueryNode *> preds =
              Predicates(t.q, true);
          const GDEFSTOR_QueryNode * pred = p < count ? preds[p] : nullptr;
          /* A test for no value is a path predicate's: a `require` here, nothing else. */
          if (form != 1 && pred != nullptr &&
              pred->op == GDEFSTOR_QUERY_MISSING) {
            continue;
          }
          const GDEFSTOR_QueryNode * shown = t.Eq(t.q.Field("code"), "show");
          if (form == 2) {
            /* The copied field itself is hidden where a condition says. */
            t.Add(GDEFSTOR_NESTED_BASE, 0);
            t.Targets(0, {t.T(kCq, pred, {{"title", shown}})});
          } else {
            t.Base(kCq, form == 0 ? pred : nullptr);
          }
          if (form == 1 || form == 2) {
            t.nodes[0].require = pred;
          }
          size_t labels = t.Items(0, "labels");
          t.Col(t.Ent(0));
          t.Col(t.F(0, "title"));
          t.Col(t.F(0, "rank"));
          t.Col(t.F(labels, ""));
          if (form == 3 && pred != nullptr) {
            t.Test(0, {pred});
          }
          t.Sort(0, {{t.F(0, "title"), (paged & 1) != 0}});
          t.skip = (paged & 2) != 0;
          t.offset = paged == 3 ? 2 : 0;
          t.limit = 6;
          t.lang = order;
          Out o = Fetch(store, t);
          std::string s = std::string(order) + " nested p" +
              std::to_string(p) + " f" + std::to_string(form) + " g" +
              std::to_string(paged) + ": rc=" + std::to_string(o.rc) +
              " total=" + std::to_string(o.total);
          for (const std::string & r : o.rows) {
            s += " | " + r;
          }
          out->push_back(s);
          nonempty += !o.rows.empty();
        }
      }
    }
  }

  void Same(const std::vector<std::string> & want, const char * when) {
    std::vector<std::string> got = Answers();
    ASSERT_EQ(want.size(), got.size());
    int shown = 0;
    for (size_t i = 0; i < want.size() && shown < 5; i++) {
      if (want[i] != got[i]) {
        ADD_FAILURE() << when << ":\n  " << want[i] << "\n  " << got[i];
        shown++;
      }
    }
  }
};

TEST_F(ModelCopiesQuery, EveryCopyStateAnswersAlike) {
  const std::vector<std::string> off = Answers();
  for (const std::string & a : off) {
    ASSERT_EQ(std::string::npos, a.find("rc=" + std::to_string(
        static_cast<int>(GDEFSTOR_ERR_INVALID)) + " ")) << a;
  }
  ASSERT_LT(off.size() / 2, nonempty);
  for (size_t form = 0; form < 5; form++) {
    ASSERT_LT(0u, related_nonempty[form]) << form;
  }
  ASSERT_EQ(GDEFSTOR_OK,
      Want({"fr-CA,fr", "fr", "fr-CA", "fr,fr-CA", "de,fr", "de"}));
  Same(off, "pending");
  int remaining = 0;
  ASSERT_EQ(GDEFSTOR_OK, Build1(5, &remaining));
  ASSERT_NE(0, remaining);
  Same(off, "part built");
  BuildAll(7);
  Same(off, "ready");
}
