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
 * The nested query's conformance suite (nested_query.h). A backend that serves
 * the call includes this after model.inc, inside namespace model_conformance,
 * and first defines `const int kNestedSweepLimited`: how many of the sweep's
 * trees it may refuse with ERR_LIMIT, 0 for one that compiles no statement.
 * The named cases state literal rows; the sweep checks seeded data, trees and
 * predicates against a model that reads one record at a time and takes each
 * `where` verdict from gdefstor_entity_query().
 */

namespace nested {

const char * const kPost = "nq.post";
const char * const kPage = "nq.page";
const char * const kUser = "nq.user";
const char * const kTag = "nq.tag";
const char * const kCo = "nq.coauthor";
const char * const kMember = "nq.member";

const unsigned M = GDEFSTOR_FIELD_MULTIPLE;
const unsigned PL = GDEFSTOR_FIELD_PER_LANGUAGE;
const unsigned TR = GDEFSTOR_FIELD_TRANSLATABLE;

/* A query and everything it points to. */
struct Tree {
  Q q;
  std::deque<std::string> strs;
  std::deque<std::vector<GDEFSTOR_NestedTarget>> targets;
  std::deque<std::vector<GDEFSTOR_NestedCondition>> conditions;
  std::deque<std::vector<GDEFSTOR_NestedSort>> sorts;
  std::deque<std::vector<const GDEFSTOR_QueryNode *>> tests;
  std::vector<GDEFSTOR_NestedNode> nodes;
  std::vector<GDEFSTOR_NestedColumn> cols;
  std::string lang = "en";
  uint64_t offset = 0;
  uint64_t limit = 0;
  uint64_t budget = 0;
  bool skip = false;

  Tree() = default;
  Tree(const Tree &) = delete;

  const char * S(const std::string & s) {
    strs.push_back(s);
    return strs.back().c_str();
  }

  GDEFSTOR_NestedTarget T(const std::string & type,
      const GDEFSTOR_QueryNode * where = nullptr,
      std::vector<std::pair<std::string, const GDEFSTOR_QueryNode *>> when =
          {}) {
    GDEFSTOR_NestedTarget t;
    std::memset(&t, 0, sizeof t);
    t.size = sizeof t;
    t.type = S(type);
    t.type_len = type.size();
    t.where = where;
    if (!when.empty()) {
      conditions.emplace_back();
      for (const auto & w : when) {
        GDEFSTOR_NestedCondition c;
        std::memset(&c, 0, sizeof c);
        c.size = sizeof c;
        c.field = S(w.first);
        c.field_len = w.first.size();
        c.when = w.second;
        conditions.back().push_back(c);
      }
      t.conditions = conditions.back().data();
      t.condition_count = conditions.back().size();
    }
    return t;
  }

  size_t Add(int kind, size_t parent) {
    GDEFSTOR_NestedNode n;
    std::memset(&n, 0, sizeof n);
    n.size = sizeof n;
    n.kind = kind;
    n.parent = parent;
    nodes.push_back(n);
    return nodes.size() - 1;
  }
  void Field(size_t i, const std::string & path) {
    nodes[i].field = path.empty() ? nullptr : S(path);
    nodes[i].field_len = path.size();
  }
  void Targets(size_t i, std::vector<GDEFSTOR_NestedTarget> t) {
    targets.push_back(std::move(t));
    nodes[i].targets = targets.back().data();
    nodes[i].target_count = targets.back().size();
  }

  size_t Base(const std::string & type,
      const GDEFSTOR_QueryNode * where = nullptr) {
    size_t i = Add(GDEFSTOR_NESTED_BASE, 0);
    Targets(i, {T(type, where)});
    return i;
  }
  size_t Items(size_t parent, const std::string & field, bool listed = true) {
    size_t i = Add(GDEFSTOR_NESTED_ITEMS, parent);
    Field(i, field);
    nodes[i].listed = listed;
    return i;
  }
  size_t Single(int kind, size_t parent, const std::string & field,
      std::vector<GDEFSTOR_NestedTarget> t) {
    size_t i = Add(kind, parent);
    Field(i, field);
    Targets(i, std::move(t));
    return i;
  }
  size_t Follow(size_t parent, const std::string & field,
      std::vector<GDEFSTOR_NestedTarget> t) {
    return Single(GDEFSTOR_NESTED_FOLLOW, parent, field, std::move(t));
  }
  size_t Match(size_t parent, const std::string & field,
      std::vector<GDEFSTOR_NestedTarget> t) {
    return Single(GDEFSTOR_NESTED_MATCH, parent, field, std::move(t));
  }
  size_t Reverse(size_t parent, const std::string & field,
      std::vector<GDEFSTOR_NestedTarget> t, bool listed = true) {
    size_t i = Single(GDEFSTOR_NESTED_REVERSE, parent, field, std::move(t));
    nodes[i].listed = listed;
    return i;
  }
  size_t Link(size_t parent, const char * type, const std::string & near,
      const std::string & far, std::vector<GDEFSTOR_NestedTarget> t,
      const GDEFSTOR_QueryNode * where = nullptr, bool listed = true) {
    size_t i = Add(GDEFSTOR_NESTED_LINK, parent);
    if (type != nullptr) {
      nodes[i].link_type = S(type);
      nodes[i].link_type_len = std::strlen(type);
      nodes[i].near_field = S(near);
      nodes[i].near_field_len = near.size();
      nodes[i].far_field = S(far);
      nodes[i].far_field_len = far.size();
      nodes[i].link_where = where;
    }
    Targets(i, std::move(t));
    nodes[i].listed = listed;
    return i;
  }

  GDEFSTOR_QueryOperand At(size_t node, GDEFSTOR_QueryOperand o,
      int flags = 0) {
    o.node = node;
    o.flags |= flags;
    return o;
  }
  GDEFSTOR_QueryOperand F(size_t node, const std::string & path,
      int flags = 0) {
    GDEFSTOR_QueryOperand o = q.Field(path);
    if (path.empty()) {
      o.field = nullptr;
    }
    return At(node, o, flags);
  }
  GDEFSTOR_QueryOperand Ent(size_t node, int flags = 0) {
    return At(node, q.Entity(), flags);
  }
  GDEFSTOR_QueryOperand Meta(size_t node, int meta) {
    return At(node, q.Meta(meta));
  }
  GDEFSTOR_QueryOperand Kind(size_t node) {
    GDEFSTOR_QueryOperand o;
    std::memset(&o, 0, sizeof o);
    o.kind = GDEFSTOR_QUERY_TYPE;
    o.node = node;
    return o;
  }
  const GDEFSTOR_QueryNode * Eq(GDEFSTOR_QueryOperand l, const char * text) {
    return q.Cmp(GDEFSTOR_QUERY_EQ, l, q.Values({Text(text)}));
  }
  const GDEFSTOR_QueryNode * Not(const GDEFSTOR_QueryNode * n) {
    return q.Op(GDEFSTOR_QUERY_NOT, {n});
  }
  const GDEFSTOR_QueryNode * Missing(GDEFSTOR_QueryOperand l) {
    GDEFSTOR_QueryOperand none;
    std::memset(&none, 0, sizeof none);
    return q.Cmp(GDEFSTOR_QUERY_MISSING, l, none);
  }

  void Col(GDEFSTOR_QueryOperand o) {
    GDEFSTOR_NestedColumn c;
    std::memset(&c, 0, sizeof c);
    c.size = sizeof c;
    c.operand = o;
    cols.push_back(c);
  }
  void Test(size_t node, std::vector<const GDEFSTOR_QueryNode *> preds) {
    GDEFSTOR_NestedColumn c;
    std::memset(&c, 0, sizeof c);
    c.size = sizeof c;
    c.operand.node = node;
    tests.push_back(std::move(preds));
    c.tests = tests.back().data();
    c.test_count = tests.back().size();
    cols.push_back(c);
  }
  void Sort(size_t node, std::vector<std::pair<GDEFSTOR_QueryOperand, bool>> k) {
    sorts.emplace_back();
    for (const auto & x : k) {
      GDEFSTOR_NestedSort s;
      std::memset(&s, 0, sizeof s);
      s.size = sizeof s;
      s.key = x.first;
      s.descending = x.second ? 1 : 0;
      sorts.back().push_back(s);
    }
    nodes[node].sorts = sorts.back().data();
    nodes[node].sort_count = sorts.back().size();
  }
};

struct Out {
  GDEFSTOR_Result rc = GDEFSTOR_OK;
  int64_t total = -1;
  std::vector<std::string> rows;
};

using Rows = std::vector<std::string>;

/* A value as the rows below write it. */
inline std::string Show(const GDEFSTOR_Value & v, const char * lang,
    size_t lang_len) {
  std::string s;
  switch (v.type) {
  case 0:
    return "-";
  case GDEFSTOR_FIELD_TEXT:
  case GDEFSTOR_FIELD_REFERENCE:
    s.assign(reinterpret_cast<const char *>(v.bytes), v.len);
    break;
  case GDEFSTOR_FIELD_BOOLEAN:
    s = v.integer ? "T" : "F";
    break;
  default:
    s = std::to_string(v.integer);
  }
  if (lang_len > 0) {
    s += "@" + std::string(lang, lang_len);
  }
  return s;
}

/* The query of @p t, in @p chain's languages. */
inline GDEFSTOR_NestedQuery QueryOf(const Tree & t, Chain & chain) {
  GDEFSTOR_NestedQuery q;
  std::memset(&q, 0, sizeof q);
  q.size = sizeof q;
  q.nodes = t.nodes.data();
  q.node_count = t.nodes.size();
  q.columns = t.cols.empty() ? nullptr : t.cols.data();
  q.column_count = t.cols.size();
  q.languages = chain.data();
  q.language_count = chain.size();
  q.offset = t.offset;
  q.limit = t.limit;
  q.row_budget = t.budget;
  q.skip_total = t.skip;
  return q;
}

inline Out Fetch(GDEFSTOR_Store * store, const Tree & t) {
  Chain chain(t.lang.c_str());
  GDEFSTOR_NestedQuery q = QueryOf(t, chain);
  Out out;
  GDEFSTOR_NestedResult * r = nullptr;
  out.rc = gdefstor_nested_query(store, kTenant, 2, &q, &r);
  if (out.rc != GDEFSTOR_OK) {
    EXPECT_EQ(nullptr, r);
    return out;
  }
  uint64_t total = 0;
  if (gdefstor_nested_result_total(r, &total)) {
    out.total = static_cast<int64_t>(total);
  }
  for (size_t i = 0; i < gdefstor_nested_result_rows(r); i++) {
    GDEFSTOR_NestedRow row;
    std::memset(&row, 0, sizeof row);
    row.size = sizeof row;
    EXPECT_EQ(GDEFSTOR_OK, gdefstor_nested_result_row(r, i, &row));
    std::string s = std::to_string(row.position);
    for (size_t k = 0; k < row.pair_count; k++) {
      s += " " + std::to_string(row.list_node[k]) + "." +
           std::to_string(row.item[k]);
    }
    if (row.pair_count > 0) {
      s += "/" + std::to_string(row.list_total);
    }
    s += ":";
    for (size_t c = 0; c < t.cols.size(); c++) {
      GDEFSTOR_NestedValue v;
      std::memset(&v, 0, sizeof v);
      v.size = sizeof v;
      EXPECT_EQ(GDEFSTOR_OK, gdefstor_nested_result_value(r, i, c, &v));
      /* A row shows its own columns: the others are absent. */
      if (v.value.type != 0) {
        s += " " + std::to_string(c) + "=" +
             Show(v.value, v.language, v.language_len);
      }
    }
    out.rows.push_back(s);
  }
  gdefstor_nested_result_free(r);
  return out;
}

inline std::vector<Field> Ref1(const char * name, const char * type,
    unsigned flags = 0) {
  Field f = F(name, GDEFSTOR_FIELD_REFERENCE, flags);
  f.targets = {type};
  return {f};
}

class ModelNested : public ModelLanguage {
 protected:
  void SetUp() override {
    ModelLanguage::SetUp();
    Schema();
  }

  void Schema() {
    ASSERT_EQ(GDEFSTOR_OK, Declare(kUser,
        {F("name", GDEFSTOR_FIELD_TEXT), F("principal", GDEFSTOR_FIELD_TEXT)}));
    ASSERT_EQ(GDEFSTOR_OK, Declare(kTag,
        {F("label", GDEFSTOR_FIELD_TEXT, TR)}));
    Field about = F("about", GDEFSTOR_FIELD_REFERENCE);
    about.targets = {kPage, kPost};
    ASSERT_EQ(GDEFSTOR_OK, Declare(kPage,
        {F("title", GDEFSTOR_FIELD_TEXT)}));
    ASSERT_EQ(GDEFSTOR_OK, Declare(kPost,
        {F("title", GDEFSTOR_FIELD_TEXT, TR),
            F("date", GDEFSTOR_FIELD_INTEGER),
            F("author", GDEFSTOR_FIELD_REFERENCE),
            F("tags", GDEFSTOR_FIELD_REFERENCE, M),
            G("steps", M | PL, {F("text", GDEFSTOR_FIELD_TEXT)}), about,
            F("teaser", GDEFSTOR_FIELD_TEXT),
            F("group", GDEFSTOR_FIELD_TEXT, M)}));
    ASSERT_EQ(GDEFSTOR_OK, Declare(kCo,
        {F("c0", GDEFSTOR_FIELD_REFERENCE), F("c1", GDEFSTOR_FIELD_REFERENCE)}));
    ASSERT_EQ(GDEFSTOR_OK, Declare(kMember,
        {F("c0", GDEFSTOR_FIELD_TEXT), F("c1", GDEFSTOR_FIELD_TEXT)}));
  }

  void IndexMember() {
    ASSERT_EQ(GDEFSTOR_OK, Declare(kMember,
        {F("c0", GDEFSTOR_FIELD_TEXT), F("c1", GDEFSTOR_FIELD_TEXT)},
        {{"c0", "c1"}}));
  }

  void Make(const char * type, const std::string & id, const Node & n,
      const char * creator = "u1") {
    ASSERT_EQ(GDEFSTOR_OK, Create(type, id, creator));
    GDEFSTOR_Tree * t = Build(n);
    ASSERT_EQ(GDEFSTOR_OK, Save(id, 0, t));
    gdefstor_tree_free(t);
  }
  void State(const std::string & id, int published, int deleted) {
    ASSERT_EQ(GDEFSTOR_OK, InWrite([&](GDEFSTOR_Write * w) {
      return gdefstor_entity_set_state(w, id.data(), id.size(), published,
          deleted, "u1", 2, 9000, nullptr);
    }));
  }
  void User(const char * id, const char * name, const char * principal = "") {
    Node n;
    n.Set("name", Text(name));
    if (*principal != '\0') {
      n.Set("principal", Text(principal));
    }
    Make(kUser, id, n);
  }
  void Tag(const char * id, const char * label, const char * fr = nullptr) {
    Node en;
    en.Set("label", Text(label));
    if (fr == nullptr) {
      Make(kTag, id, en);
      return;
    }
    Node other;
    other.Set("label", Text(fr));
    ASSERT_EQ(GDEFSTOR_OK, Create(kTag, id));
    ASSERT_EQ(GDEFSTOR_OK, SaveLangs(id, 0, {{"en", &en}, {"fr", &other}}));
  }
  static Node Post(const char * title, int64_t date, const char * author,
      std::vector<const char *> tags = {}) {
    Node n;
    n.Set("title", Text(title)).Set("date", Integer(date));
    if (author != nullptr) {
      n.Set("author", Ref(author));
    }
    for (const char * t : tags) {
      n.Add("tags", One(Ref(t)));
    }
    return n;
  }
  void Row(const char * type, const std::string & id, const GDEFSTOR_Value & c0,
      const char * c1 = nullptr) {
    Node n;
    n.Set("c0", c0);
    if (c1 != nullptr) {
      n.Set("c1", std::strcmp(type, kCo) == 0 ? Ref(c1) : Text(c1));
    }
    Make(type, id, n);
  }

  /* The blog every case starts from: p1 (by u1: a, b), p2 (by u2: b), p3 (no
   * author, no tags). */
  void Blog() {
    User("u1", "ann", "pr1");
    User("u2", "bob", "pr2");
    Tag("a", "x");
    Tag("b", "y");
    Make(kPost, "p1", Post("one", 1, "u1", {"a", "b"}));
    Make(kPost, "p2", Post("two", 2, "u2", {"b"}));
    Make(kPost, "p3", Post("three", 2, nullptr));
  }

  /* p.title, p.author.name, p.tags (FOLLOW).label. */
  void BlogTree(Tree & t, const GDEFSTOR_QueryNode * tag_where = nullptr,
      const GDEFSTOR_QueryNode * user_where = nullptr) {
    t.Base(kPost);                                    /* 0 */
    t.Follow(0, "author", {t.T(kUser, user_where)});  /* 1 */
    t.Items(0, "tags");                               /* 2 */
    t.Follow(2, "", {t.T(kTag, tag_where)});          /* 3 */
    t.nodes[3].required = 1;
    t.Col(t.F(0, "title"));
    t.Col(t.F(1, "name"));
    t.Col(t.F(3, "label"));
  }
};

TEST_F(ModelNested, RowsComeInProvenanceOrderWithTheirLists) {
  Blog();
  Row(kCo, "r1", Ref("p1"), "u2");
  Row(kCo, "r2", Ref("p1"), "u1");
  Tree t;
  BlogTree(t);
  size_t co = t.Link(0, kCo, "c0", "c1", {t.T(kUser)});   /* 4 */
  size_t theirs = t.Reverse(co, "author", {t.T(kPost)});  /* 5 */
  t.Col(t.F(co, "name"));
  t.Col(t.F(theirs, "title"));
  Out out = Fetch(store, t);
  ASSERT_EQ(GDEFSTOR_OK, out.rc);
  EXPECT_EQ(3, out.total);
  EXPECT_EQ((Rows{"1: 0=one@en 1=ann", "1 2.1/2: 2=x@en", "1 2.2/2: 2=y@en",
                "1 4.1/2: 3=ann", "1 4.1 5.1/1: 4=one@en", "1 4.2/2: 3=bob",
                "1 4.2 5.1/1: 4=two@en", "2: 0=two@en 1=bob",
                "2 2.1/1: 2=y@en", "3: 0=three@en"}),
      out.rows);
}

TEST_F(ModelNested, AFilterThroughAListGivesEachRecordOnceWithAllItsItems) {
  Blog();
  Tag("a2", "x");
  Make(kPost, "p4", Post("four", 3, "u1", {"a", "a2"}));
  Tree t;
  BlogTree(t);
  t.nodes[0].require = t.Eq(t.F(3, "label"), "x");
  Out out = Fetch(store, t);
  ASSERT_EQ(GDEFSTOR_OK, out.rc);
  EXPECT_EQ(2, out.total);
  EXPECT_EQ((Rows{"1: 0=one@en 1=ann", "1 2.1/2: 2=x@en", "1 2.2/2: 2=y@en",
                "2: 0=four@en 1=ann", "2 2.1/2: 2=x@en", "2 2.2/2: 2=x@en"}),
      out.rows);
}

TEST_F(ModelNested, ATrimKeepsTheMatchingItemsAndTheirParent) {
  Blog();
  Tree t;
  BlogTree(t);
  t.nodes[2].trim = t.Eq(t.F(3, "label"), "x");
  Out out = Fetch(store, t);
  ASSERT_EQ(GDEFSTOR_OK, out.rc);
  EXPECT_EQ(3, out.total);
  EXPECT_EQ((Rows{"1: 0=one@en 1=ann", "1 2.1/1: 2=x@en", "2: 0=two@en 1=bob",
                "3: 0=three@en"}),
      out.rows);
  /* The trim shapes the list, never what a filter sees. */
  t.nodes[0].require = t.Eq(t.F(3, "label"), "y");
  EXPECT_EQ((Rows{"1: 0=one@en 1=ann", "1 2.1/1: 2=x@en", "2: 0=two@en 1=bob"}),
      Fetch(store, t).rows);
}

TEST_F(ModelNested, ACapKeepsTheFirstItemsAndCountsThemAll) {
  Tag("a", "1");
  Tag("b", "2");
  Tag("c", "3");
  Make(kPost, "p1", Post("one", 1, nullptr, {"a", "b", "c", "a", "b"}));
  Tree t;
  t.Base(kPost);
  t.Items(0, "tags");
  t.Follow(1, "", {t.T(kTag)});
  size_t posts = t.Reverse(2, "tags", {t.T(kPost)});
  t.nodes[1].cap = 2;
  t.Col(t.F(2, "label"));
  t.Col(t.Ent(posts));
  Out out = Fetch(store, t);
  ASSERT_EQ(GDEFSTOR_OK, out.rc);
  EXPECT_EQ((Rows{"1:", "1 1.1/5: 0=1@en", "1 1.1 3.1/1: 1=p1",
                "1 1.2/5: 0=2@en", "1 1.2 3.1/1: 1=p1"}),
      out.rows);
}

TEST_F(ModelNested, AHiddenTargetIsOmittedAndNotCounted) {
  Blog();
  State("a", 0, 1); /* deleted */
  Tree t;
  Q q;
  BlogTree(t, nullptr, t.Eq(t.q.Field("name"), "bob")); /* ann is hidden */
  size_t posts = t.Reverse(1, "author", {t.T(kPost)});
  t.Col(t.F(posts, "title"));
  t.nodes[0].require = nullptr;
  Out out = Fetch(store, t);
  ASSERT_EQ(GDEFSTOR_OK, out.rc);
  EXPECT_EQ(3, out.total);
  EXPECT_EQ((Rows{"1: 0=one@en", "1 2.1/1: 2=y@en", "2: 0=two@en 1=bob",
                "2 2.1/1: 2=y@en", "2 4.1/1: 3=two@en", "3: 0=three@en"}),
      out.rows);
}

TEST_F(ModelNested, ARecordWithNoRevisionIsAbsent) {
  Blog();
  ASSERT_EQ(GDEFSTOR_OK, Create(kTag, "new"));
  ASSERT_EQ(GDEFSTOR_OK, Create(kPost, "draft"));
  Make(kPost, "p4", Post("four", 4, nullptr, {"new"}));
  Tree t;
  BlogTree(t);
  t.offset = 3;
  Out out = Fetch(store, t);
  EXPECT_EQ(4, out.total);
  EXPECT_EQ((Rows{"1: 0=four@en"}), out.rows);
}

TEST_F(ModelNested, APathWithNoValueComparesAsNothingOrTheEmptyText) {
  Blog();
  {
    Tree t;
    t.Base(kPost);
    t.Follow(0, "author", {t.T(kUser)});
    t.Col(t.Ent(0));
    t.nodes[0].require = t.Not(t.Eq(t.F(1, "name"), "ann"));
    EXPECT_EQ((Rows{"1: 0=p2", "2: 0=p3"}), Fetch(store, t).rows);
    t.nodes[0].require = t.Eq(t.F(1, "name"), "");
    EXPECT_EQ(Rows{}, Fetch(store, t).rows);
    t.nodes[0].require =
        t.Eq(t.F(1, "name", GDEFSTOR_QUERY_EMPTY_IF_NONE), "");
    EXPECT_EQ((Rows{"1: 0=p3"}), Fetch(store, t).rows);
    t.nodes[0].require = t.Missing(t.F(1, "name"));
    EXPECT_EQ((Rows{"1: 0=p3"}), Fetch(store, t).rows);
  }
  {
    /* A list with no item is no instance: nothing to be empty or missing. */
    Tree t;
    t.Base(kPost);
    t.Items(0, "tags", false);
    t.Follow(1, "", {t.T(kTag)});
    t.Col(t.Ent(0));
    t.nodes[0].require =
        t.Eq(t.F(2, "label", GDEFSTOR_QUERY_EMPTY_IF_NONE), "");
    EXPECT_EQ(Rows{}, Fetch(store, t).rows);
    t.nodes[0].require = t.Missing(t.F(2, "label"));
    EXPECT_EQ(Rows{}, Fetch(store, t).rows);
    t.nodes[0].require = t.Not(t.Eq(t.F(2, "label"), "y"));
    EXPECT_EQ((Rows{"1: 0=p3"}), Fetch(store, t).rows);
  }
}

TEST_F(ModelNested, APerLanguageListIsChosenWholeAndFiltersSeeOnlyIt) {
  auto post = [&](const char * id, int fr) {
    Node en = Post(id, 1, nullptr);
    en.Add("steps").Set("text", Text("x"));
    Node other;
    other.Set("title", Text(id));
    if (fr == 2) {
      other.Add("steps").Set("text", Text("z"));
    }
    ASSERT_EQ(GDEFSTOR_OK, Create(kPost, id));
    if (fr == 0) {
      ASSERT_EQ(GDEFSTOR_OK, SaveLangs(id, 0, {{"en", &en}}));
      return;
    }
    std::vector<GDEFSTOR_Tree *> trees = {Build(en), Build(other)};
    if (fr == 1) {
      ASSERT_EQ(GDEFSTOR_OK, gdefstor_tree_set_list(trees[1], 0, "steps", 5));
    }
    GDEFSTOR_LanguageTree lt[2];
    std::memset(lt, 0, sizeof lt);
    lt[0].size = lt[1].size = sizeof lt[0];
    lt[0].language = "en";
    lt[1].language = "fr";
    lt[0].language_len = lt[1].language_len = 2;
    lt[0].tree = trees[0];
    lt[1].tree = trees[1];
    lt[0].is_source = 1;
    GDEFSTOR_RevisionMeta m = Meta();
    ASSERT_EQ(GDEFSTOR_OK, InWrite([&](GDEFSTOR_Write * w) {
      return gdefstor_entity_save_languages(w, id, std::strlen(id), 0, &m, lt,
          2, nullptr);
    }));
    for (GDEFSTOR_Tree * tree : trees) {
      gdefstor_tree_free(tree);
    }
  };
  post("other", 2);
  post("empty", 1);
  post("none", 0);
  Tree t;
  t.Base(kPost);
  t.Items(0, "steps");
  t.Col(t.Ent(0));
  t.Col(t.F(1, "steps.text"));
  t.nodes[0].require = t.Eq(t.F(1, "steps.text"), "x");
  t.lang = "fr";
  Out out = Fetch(store, t);
  ASSERT_EQ(GDEFSTOR_OK, out.rc);
  EXPECT_EQ(1, out.total);
  EXPECT_EQ((Rows{"1: 0=none", "1 1.1/1: 1=x@en"}), out.rows);
  t.nodes[0].require = nullptr;
  EXPECT_EQ((Rows{"1: 0=other", "1 1.1/1: 1=z@fr", "2: 0=empty", "3: 0=none",
                "3 1.1/1: 1=x@en"}),
      Fetch(store, t).rows);
}

TEST_F(ModelNested, ASharedListFallsBackValueByValue) {
  Tag("a", "apple", "pomme");
  Tag("b", "banana");
  Make(kPost, "p1", Post("one", 1, nullptr, {"a", "b"}));
  Tree t;
  t.Base(kPost);
  t.Items(0, "tags");
  t.Follow(1, "", {t.T(kTag)});
  t.Col(t.F(2, "label"));
  t.Col(t.F(1, ""));
  t.Sort(1, {{t.F(2, "label"), true}});
  t.lang = "fr";
  EXPECT_EQ((Rows{"1:", "1 1.1/2: 0=pomme@fr 1=a", "1 1.2/2: 0=banana@en 1=b"}),
      Fetch(store, t).rows);
  t.nodes[1].trim = t.Eq(t.F(2, "label"), "apple");
  EXPECT_EQ((Rows{"1:"}), Fetch(store, t).rows);
}

TEST_F(ModelNested, SortsPutNoValueFirstAndTiesInCreationOrder) {
  Blog();
  Tree t;
  t.Base(kPost);
  t.Follow(0, "author", {t.T(kUser)});
  t.Col(t.Ent(0));
  t.Sort(0, {{t.F(1, "name"), false}});
  EXPECT_EQ((Rows{"1: 0=p3", "2: 0=p1", "3: 0=p2"}), Fetch(store, t).rows);
  t.Sort(0, {{t.F(1, "name"), true}});
  EXPECT_EQ((Rows{"1: 0=p2", "2: 0=p1", "3: 0=p3"}), Fetch(store, t).rows);
  t.Sort(0, {{t.F(0, "date"), false}});
  EXPECT_EQ((Rows{"1: 0=p1", "2: 0=p2", "3: 0=p3"}), Fetch(store, t).rows);
  t.Sort(0, {{t.F(0, "date"), true}});
  EXPECT_EQ((Rows{"1: 0=p2", "2: 0=p3", "3: 0=p1"}), Fetch(store, t).rows);
}

TEST_F(ModelNested, ATargetOfSeveralTypesFillsTheFieldsItHas) {
  Node page;
  page.Set("title", Text("a page"));
  Make(kPage, "g1", page);
  Node first = Post("first", 1, nullptr);
  first.Set("teaser", Text("soon"));
  Make(kPost, "p1", first);
  Node a = Post("a", 1, nullptr);
  a.Set("about", Ref("g1"));
  Make(kPost, "p2", a);
  Node b = Post("b", 1, nullptr);
  b.Set("about", Ref("p1"));
  Make(kPost, "p3", b);
  Tree t;
  t.Base(kPost);
  t.Follow(0, "about", {t.T(kPage), t.T(kPost)});
  t.Col(t.F(1, "title"));
  t.Col(t.F(1, "teaser"));
  t.Col(t.Kind(1));
  t.offset = 1;
  EXPECT_EQ((Rows{"1: 0=a page 2=nq.page", "2: 0=first@en 1=soon 2=nq.post"}),
      Fetch(store, t).rows);
  t.nodes[0].require = t.Eq(t.Kind(1), "nq.post");
  t.offset = 0;
  EXPECT_EQ((Rows{"1: 0=first@en 1=soon 2=nq.post"}), Fetch(store, t).rows);
  /* One path, two classes. */
  Tree bad;
  bad.Base(kPost);
  bad.Follow(0, "about", {bad.T(kPage), bad.T(kUser)});
  Field other = F("title", GDEFSTOR_FIELD_INTEGER);
  ASSERT_EQ(GDEFSTOR_OK, Declare("nq.other", {other}));
  bad.Follow(0, "about", {bad.T(kPage), bad.T("nq.other")});
  bad.Col(bad.F(2, "title"));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, Fetch(store, bad).rc);
}

TEST_F(ModelNested, AReverseOrLinkListHoldsEachRecordOnce) {
  Blog();
  Make(kPost, "p4", Post("four", 1, "u1", {"b", "b"}));
  Row(kCo, "r1", Ref("p4"), "u2");
  Row(kCo, "r2", Ref("p4"), "u2");
  Tree t;
  t.Base(kTag);
  t.Reverse(0, "tags", {t.T(kPost)});
  t.Link(1, kCo, "c0", "c1", {t.T(kUser)});
  t.Col(t.Ent(1));
  t.Col(t.Ent(2));
  t.offset = 1;
  EXPECT_EQ((Rows{"1:", "1 1.1/3: 0=p1", "1 1.2/3: 0=p2", "1 1.3/3: 0=p4",
                "1 1.3 2.1/1: 1=u2"}),
      Fetch(store, t).rows);
}

/* The membership rule as core writes it: a row of the member relation for the
 * principal whose second column is the record's group, or both empty. */
inline const GDEFSTOR_QueryNode * Membership(Tree & t, const char * principal) {
  Q & q = t.q;
  GDEFSTOR_QueryOperand c1 = q.Field("c1");
  c1.flags |= GDEFSTOR_QUERY_EMPTY_IF_NONE;
  GDEFSTOR_QueryOperand group = q.Field("group", true);
  group.flags |= GDEFSTOR_QUERY_EMPTY_IF_NONE;
  return q.Op(GDEFSTOR_QUERY_EXISTS,
      {q.Op(GDEFSTOR_QUERY_AND,
          {q.Cmp(GDEFSTOR_QUERY_EQ, q.Field("c0"),
               q.Values({Text(principal)})),
              q.Cmp(GDEFSTOR_QUERY_EQ, c1, group)})},
      kMember);
}

TEST_F(ModelNested, MembershipHoldsAlikeAtEveryDepth) {
  User("u1", "ann");
  auto post = [&](const char * id, std::vector<const char *> groups,
                  const char * about = nullptr) {
    Node n = Post(id, 1, "u1");
    for (const char * g : groups) {
      n.Add("group", One(Text(g)));
    }
    if (about != nullptr) {
      n.Set("about", Ref(about));
    }
    Make(kPost, id, n);
  };
  post("none", {});
  post("both", {"a", "b"});
  post("x", {"x"});
  post("ref", {}, "x");
  Row(kMember, "m1", Text("pr1"));        /* no c1 */
  Row(kMember, "m2", Text("pr2"), "b");
  Row(kMember, "m3", Text("pr3"), "a");
  /* Twice: an index over the row's two columns, declared over the rows that
   * are there, changes how a backend asks and not what it answers. */
  for (const bool indexed : {false, true}) {
    if (indexed) {
      IndexMember();
    }
    auto visible = [&](const char * principal) {
      Tree t;
      t.Base(kPost, Membership(t, principal));
      t.Col(t.Ent(0));
      return Fetch(store, t).rows;
    };
    EXPECT_EQ((Rows{"1: 0=none", "2: 0=ref"}), visible("pr1"));
    EXPECT_EQ((Rows{"1: 0=both"}), visible("pr2"));
    EXPECT_EQ((Rows{"1: 0=both"}), visible("pr3"));
    EXPECT_EQ(Rows{}, visible("pr9"));
    /* The same rule on a list target and on a target a filter path reaches. */
    Tree t;
    t.Base(kUser);
    t.Reverse(0, "author", {t.T(kPost, Membership(t, "pr1"))});
    t.Follow(1, "about", {t.T(kPost, Membership(t, "pr1"))});
    t.Col(t.Ent(1));
    t.Col(t.Ent(2));
    EXPECT_EQ((Rows{"1:", "1 1.1/2: 0=none", "1 1.2/2: 0=ref"}),
        Fetch(store, t).rows);
    Tree f;
    f.Base(kPost);
    f.Follow(0, "about", {f.T(kPost, Membership(f, "pr2"))});
    f.Col(f.Ent(0));
    f.nodes[0].require = f.Eq(f.Ent(1), "x");
    EXPECT_EQ(Rows{}, Fetch(store, f).rows);
  }
}

/* An index over both columns, and an entity of the row type that was never
 * saved, so has no root row: both columns read the empty text. */
TEST_F(ModelNested, MembershipSeesARowNeverSavedThroughAPairedIndex) {
  Make(kPost, "none", Post("n", 1, nullptr));
  Node a = Post("a", 2, nullptr);
  a.Set("teaser", Text("a"));
  Make(kPost, "some", a);
  ASSERT_EQ(GDEFSTOR_OK, Create(kMember, "bare"));
  for (const bool indexed : {false, true}) {
    if (indexed) {
      IndexMember();
    }
    Tree t;
    Q & q = t.q;
    GDEFSTOR_QueryOperand c0 = q.Field("c0");
    GDEFSTOR_QueryOperand c1 = q.Field("c1");
    GDEFSTOR_QueryOperand teaser = q.Field("teaser", true);
    GDEFSTOR_QueryOperand group = q.Field("group", true);
    for (GDEFSTOR_QueryOperand * o : {&c0, &c1, &teaser, &group}) {
      o->flags |= GDEFSTOR_QUERY_EMPTY_IF_NONE;
    }
    t.Base(kPost, q.Op(GDEFSTOR_QUERY_EXISTS,
        {q.Op(GDEFSTOR_QUERY_AND,
            {q.Cmp(GDEFSTOR_QUERY_EQ, c0, teaser),
                q.Cmp(GDEFSTOR_QUERY_EQ, c1, group)})},
        kMember));
    t.Col(t.Ent(0));
    EXPECT_EQ((Rows{"1: 0=none"}), Fetch(store, t).rows) << indexed;
  }
}

/* A path predicate at a list node that no target of the record in hand has:
 * the list is empty, whatever the operand. */
TEST_F(ModelNested, APathThroughAListTheTargetLacksHasNoValue) {
  Make(kPage, "pg", Node().Set("title", Text("g")));
  Node a = Post("a", 1, nullptr);
  a.Set("about", Ref("pg"));
  Make(kPost, "a", a);
  Node b = Post("b", 2, nullptr);
  b.Set("about", Ref("a"));
  Make(kPost, "b", b);
  Tree t;
  Q & q = t.q;
  t.Base(kPost);                                              /* 0 */
  t.Follow(0, "about", {t.T(kPost), t.T(kPage)});             /* 1 */
  t.Items(1, "tags", false);                                  /* 2 */
  t.nodes[1].require = q.Op(GDEFSTOR_QUERY_OR,
      {t.Eq(t.Ent(2, GDEFSTOR_QUERY_AS_TEXT), "zz"), t.Eq(t.Kind(2), "zz"),
          q.Cmp(GDEFSTOR_QUERY_EQ, t.Meta(2, GDEFSTOR_META_PUBLISHED),
              q.Values({Int(GDEFSTOR_FIELD_BOOLEAN, 1)})),
          t.Eq(t.Kind(1), kPage)});
  t.Col(t.Ent(0));
  t.Col(t.Ent(1));
  Out out = Fetch(store, t);
  EXPECT_EQ(GDEFSTOR_OK, out.rc);
  EXPECT_EQ((Rows{"1: 0=a 1=pg", "2: 0=b"}), out.rows);
}

/* REVERSE through a repeating group, shared or per language. */
class ModelNestedReverse : public ModelNested {
 protected:
  void SetUp() override {
    ModelNested::SetUp();
    for (const char * type : {"nq.deck", "nq.sheet"}) {
      ASSERT_EQ(GDEFSTOR_OK, Declare(type,
          {G("slides", M, {F("by", GDEFSTOR_FIELD_REFERENCE)}),
              G("notes", M | PL, {F("by", GDEFSTOR_FIELD_REFERENCE)})}));
    }
    User("u1", "ann");
    User("u2", "bob");
  }
  static Node Of(const char * list, std::vector<const char *> users) {
    Node n;
    for (const char * u : users) {
      Node item;
      item.Set("by", Ref(u));
      n.Add(list, item);
    }
    return n;
  }
  Rows Under(const std::string & field, std::vector<const char *> types,
      const char * lang = "en") {
    Tree t;
    t.lang = lang;
    t.Base(kUser);
    std::vector<GDEFSTOR_NestedTarget> targets;
    for (const char * type : types) {
      targets.push_back(t.T(type));
    }
    t.Reverse(0, field, targets);
    t.Col(t.Ent(1));
    return Fetch(store, t).rows;
  }
};

TEST_F(ModelNestedReverse, EveryItemOfARepeatingGroupIsRead) {
  Make("nq.deck", "d1", Of("slides", {"u2", "u1"}));
  /* Both orders, so no one value an engine picks of an item's answers. */
  Make("nq.sheet", "s1", Of("slides", {"u1", "u2", "u2"}));
  Make("nq.deck", "d2", Of("slides", {"u2"}));
  EXPECT_EQ((Rows{"1:", "1 1.1/2: 0=d1", "1 1.2/2: 0=s1", "2:",
                "2 1.1/3: 0=d1", "2 1.2/3: 0=s1", "2 1.3/3: 0=d2"}),
      Under("slides.by", {"nq.deck", "nq.sheet"}));
  EXPECT_EQ((Rows{"1:", "1 1.1/1: 0=d1", "2:", "2 1.1/2: 0=d1",
                "2 1.2/2: 0=d2"}),
      Under("slides.by", {"nq.deck"}));
}

/* A predicate reads the records of several types at once: every item of each
 * counts there too. */
TEST_F(ModelNestedReverse, APredicateReadsEveryItemOfEveryType) {
  User("u3", "cat");
  Make("nq.sheet", "s1", Of("slides", {"u1", "u2"}));
  Tree t;
  t.Base(kUser);                                                /* 0 */
  t.Reverse(0, "slides.by", {t.T("nq.deck"), t.T("nq.sheet")}); /* 1 */
  t.nodes[0].require = t.Eq(t.Kind(1), "nq.sheet");
  t.Col(t.Ent(0));
  /* The one sheet is listed under both; no third user. */
  EXPECT_EQ((Rows{"1: 0=u1", "1 1.1/1:", "2: 0=u2", "2 1.1/1:"}),
      Fetch(store, t).rows);
}

TEST_F(ModelNestedReverse, APerLanguageListIsTheOneChosen) {
  Node en = Of("notes", {"u2"});
  Node fr = Of("notes", {"u1"});
  ASSERT_EQ(GDEFSTOR_OK, Create("nq.deck", "d3"));
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("d3", 0, {{"en", &en}, {"fr", &fr}}));
  Make("nq.sheet", "s3", Of("notes", {"u1"}));
  EXPECT_EQ((Rows{"1:", "1 1.1/1: 0=s3", "2:", "2 1.1/1: 0=d3"}),
      Under("notes.by", {"nq.deck", "nq.sheet"}));
  EXPECT_EQ((Rows{"1:", "1 1.1/2: 0=d3", "1 1.2/2: 0=s3", "2:"}),
      Under("notes.by", {"nq.deck", "nq.sheet"}, "fr"));
  EXPECT_EQ((Rows{"1:", "2:", "2 1.1/1: 0=d3"}),
      Under("notes.by", {"nq.deck"}));
  EXPECT_EQ((Rows{"1:", "1 1.1/1: 0=d3", "2:"}),
      Under("notes.by", {"nq.deck"}, "fr"));
}

/* The record is published. */
inline const GDEFSTOR_QueryNode * Published(Q & q) {
  return q.Cmp(GDEFSTOR_QUERY_EQ, q.Meta(GDEFSTOR_META_PUBLISHED),
      q.Values({Int(GDEFSTOR_FIELD_BOOLEAN, 1)}));
}

TEST_F(ModelNested, AFieldWhoseConditionIsFalseHasNoValueAnywhere) {
  Blog();
  State("p2", 1, 0);
  Tree t;
  t.Base(kPost);
  const GDEFSTOR_QueryNode * pub = Published(t.q);
  t.Targets(0, {t.T(kPost, nullptr,
      {{"title", pub}, {"tags", pub}, {"author", pub}})});
  t.Follow(0, "author", {t.T(kUser)});
  t.Items(0, "tags");
  t.Col(t.F(0, "title"));
  t.Col(t.F(1, "name"));
  t.Col(t.F(2, ""));
  t.Col(t.Ent(0));
  EXPECT_EQ((Rows{"1: 3=p1", "2: 0=two@en 1=bob 3=p2", "2 2.1/1: 2=b",
                "3: 3=p3"}),
      Fetch(store, t).rows);
  /* Sort: the hidden title is no value. */
  t.Sort(0, {{t.F(0, "title"), false}});
  EXPECT_EQ((Rows{"1: 3=p1", "2: 3=p3", "3: 0=two@en 1=bob 3=p2",
                "3 2.1/1: 2=b"}),
      Fetch(store, t).rows);
  /* Filter, and the reference that is not followed. */
  t.nodes[0].require = t.Eq(t.F(1, "name"), "ann");
  EXPECT_EQ(Rows{}, Fetch(store, t).rows);
  t.nodes[0].require = t.Eq(t.F(0, "title"), "one");
  EXPECT_EQ(0, Fetch(store, t).total);
  /* A hidden list is not filtered on: p1 holds a, out of sight. */
  t.nodes[0].require = t.Eq(t.F(2, ""), "a");
  EXPECT_EQ(Rows{}, Fetch(store, t).rows);
  t.nodes[0].require = nullptr;
  t.Sort(0, {{t.F(0, "title"), true}});
  EXPECT_EQ((Rows{"1: 0=two@en 1=bob 3=p2", "1 2.1/1: 2=b", "2: 3=p1",
                "3: 3=p3"}),
      Fetch(store, t).rows);
  /* REVERSE does not see it either. */
  Tree r;
  r.Base(kUser);
  r.Targets(0, {r.T(kUser)});
  r.Reverse(0, "author", {r.T(kPost, nullptr, {{"author", Published(r.q)}})});
  r.Col(r.Ent(1));
  EXPECT_EQ((Rows{"1:", "2:", "2 1.1/1: 0=p2"}), Fetch(store, r).rows);
}

TEST_F(ModelNested, ALinkRowCountsWhileItIsSavedAndNotDeleted) {
  Blog();
  Row(kCo, "gone", Ref("p1"), "u1");
  State("gone", 0, 1);
  ASSERT_EQ(GDEFSTOR_OK, Create(kCo, "unsaved"));
  Row(kCo, "kept", Ref("p1"), "u2");
  Tree t;
  t.Base(kPost);
  t.limit = 1;
  t.Link(0, kCo, "c0", "c1", {t.T(kUser)});
  t.Col(t.Ent(1));
  EXPECT_EQ((Rows{"1:", "1 1.1/1: 0=u2"}), Fetch(store, t).rows);
  t.nodes[1].link_where = Published(t.q);
  EXPECT_EQ((Rows{"1:"}), Fetch(store, t).rows);
  Tree none;
  none.Base(kPost);
  none.limit = 1;
  none.Link(0, nullptr, "", "", {none.T(kUser)});
  EXPECT_EQ((Rows{"1:"}), Fetch(store, none).rows);
}

TEST_F(ModelNested, MatchTakesTheOldestPresentRecord) {
  User("old", "o", "pr1");
  User("mid", "m", "pr1");
  User("new", "n", "pr1");
  State("old", 0, 1);
  Make(kPost, "p1", Post("one", 1, nullptr), "pr1");
  Make(kPost, "p2", Post("two", 1, nullptr), "");
  Tree t;
  t.Base(kPost);
  t.Match(0, "principal", {t.T(kUser)});
  t.Col(t.Ent(1));
  EXPECT_EQ((Rows{"1: 0=mid", "2:"}), Fetch(store, t).rows);
}

TEST_F(ModelNested, WhereReadsOneRecordAndRequireReadsInstances) {
  Make(kPost, "p1", Post("one", 1, nullptr));
  Tree t;
  GDEFSTOR_QueryOperand g = t.q.Field("group");
  g.flags |= GDEFSTOR_QUERY_EMPTY_IF_NONE;
  t.Base(kPost, t.Eq(g, ""));
  t.Col(t.Ent(0));
  EXPECT_EQ((Rows{"1: 0=p1"}), Fetch(store, t).rows);
  t.Items(0, "group", false);
  t.nodes[0].require = t.Eq(t.F(1, "", GDEFSTOR_QUERY_EMPTY_IF_NONE), "");
  EXPECT_EQ(Rows{}, Fetch(store, t).rows);
}

TEST_F(ModelNested, ATestColumnAnswersForEachRow) {
  Blog();
  Tree t;
  BlogTree(t);
  t.Test(0, {t.Eq(t.q.Field("title"), "two")});
  t.Test(3, {t.Eq(t.q.Field("label"), "x")});
  t.limit = 2;
  EXPECT_EQ((Rows{"1: 0=one@en 1=ann 3=F", "1 2.1/2: 2=x@en 4=T",
                "1 2.2/2: 2=y@en 4=F", "2: 0=two@en 1=bob 3=T",
                "2 2.1/1: 2=y@en 4=F"}),
      Fetch(store, t).rows);
}

/* What gdefstor_write_nested_check() says of @p t in @p w. */
inline GDEFSTOR_Result CheckNested(GDEFSTOR_Write * w, const Tree & t) {
  Chain chain(t.lang.c_str());
  GDEFSTOR_NestedQuery q = QueryOf(t, chain);
  return gdefstor_write_nested_check(w, &q);
}

/* Thirty-three row nodes, the base and thirty-two lists, each with eight test
 * columns and a column of its own: more than 256 columns, and in a backend that
 * shares result columns between nodes, of several types at once. */
inline void WideTree(Tree & t, size_t lists) {
  t.Base(kPost);
  for (size_t i = 0; i < lists; i++) {
    t.Items(0, "tags");
  }
  for (size_t n = 0; n <= lists; n++) {
    for (int k = 0; k < 8; k++) {
      t.Test(n, {t.Eq(t.q.Field("title"), k % 2 == 0 ? "one" : "two")});
    }
    if (n == 0) {
      t.Col(t.F(0, "title"));
      t.Col(t.F(0, "date"));
    } else if (n % 2 == 0) {
      t.Col(t.F(n, ""));
    }
  }
}

TEST_F(ModelNested, ThirtyThreeRowNodesWithEightTestsEach) {
  Blog();
  Tree t;
  WideTree(t, 32);
  ASSERT_EQ(282u, t.cols.size());
  t.limit = 1;
  Out out = Fetch(store, t);
  ASSERT_EQ(GDEFSTOR_OK, out.rc);
  /* One base row, then p1's two tags under each list. */
  ASSERT_EQ(1u + 32u * 2u, out.rows.size());
  for (const std::string & row : out.rows) {
    EXPECT_EQ(4u, static_cast<size_t>(std::count(row.begin(), row.end(), 'T')))
        << row;
    EXPECT_EQ(4u, static_cast<size_t>(std::count(row.begin(), row.end(), 'F')))
        << row;
  }
  ASSERT_EQ(GDEFSTOR_OK, InWrite([&](GDEFSTOR_Write * w) {
    return CheckNested(w, t);
  }));
}

TEST_F(ModelNested, TheMostColumnsAreAnsweredAndOneMoreIsOverTheLimit) {
  Blog();
  Tree t;
  t.Base(kPost);
  for (size_t i = 0; i < GDEFSTOR_NESTED_MAX_COLUMNS; i++) {
    t.Col(t.F(0, "title"));
  }
  Out out = Fetch(store, t);
  ASSERT_EQ(GDEFSTOR_OK, out.rc);
  EXPECT_EQ(3u, out.rows.size());
  t.Col(t.F(0, "title"));
  EXPECT_EQ(GDEFSTOR_ERR_LIMIT, Fetch(store, t).rc);
}

TEST_F(ModelNested, ACheckAnswersAsARunWouldAndLeavesTheWriteUsable) {
  Blog();
  GDEFSTOR_Write * w = nullptr;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_write_begin(store, kTenant, 2, nullptr, &w));
  Tree good;
  BlogTree(good);
  EXPECT_EQ(GDEFSTOR_OK, CheckNested(w, good));
  Tree bad;
  BlogTree(bad);
  bad.Sort(0, {{bad.F(3, "label"), false}});
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, CheckNested(w, bad));
  Tree wide;
  WideTree(wide, GDEFSTOR_NESTED_MAX_LISTS + 1);
  EXPECT_EQ(GDEFSTOR_ERR_LIMIT, CheckNested(w, wide));
  /* A type this write declares is there for its own check. */
  SpecHolder late("nq.late", {F("name", GDEFSTOR_FIELD_TEXT)});
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_type_declare(w, &late.spec));
  Tree fresh;
  fresh.Base("nq.late");
  fresh.Col(fresh.F(0, "name"));
  EXPECT_EQ(GDEFSTOR_OK, CheckNested(w, fresh));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, Fetch(store, fresh).rc);
  EXPECT_EQ(GDEFSTOR_OK, CheckNested(w, good));
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_write_commit(w));
  EXPECT_EQ(GDEFSTOR_OK, Fetch(store, fresh).rc);
}

TEST_F(ModelNested, APageSaysItsTotalUnlessAskedNotTo) {
  Blog();
  Tree t;
  t.Base(kPost);
  t.Col(t.Ent(0));
  t.offset = 7;
  Out out = Fetch(store, t);
  EXPECT_EQ(3, out.total);
  EXPECT_EQ(Rows{}, out.rows);
  t.offset = 1;
  t.limit = 1;
  t.skip = true;
  out = Fetch(store, t);
  EXPECT_EQ(-1, out.total);
  EXPECT_EQ((Rows{"1: 0=p2"}), out.rows);
}

TEST_F(ModelNested, MoreRowsThanTheBudgetAreNoResult) {
  Blog();
  Tree t;
  BlogTree(t);
  t.budget = 6;
  Out out = Fetch(store, t);
  ASSERT_EQ(GDEFSTOR_OK, out.rc);
  EXPECT_EQ(6u, out.rows.size());
  t.budget = 5;
  EXPECT_EQ(GDEFSTOR_ERR_BUDGET, Fetch(store, t).rc);
  EXPECT_STREQ("Row budget exceeded",
      gdefstor_result_string(GDEFSTOR_ERR_BUDGET));
}

TEST_F(ModelNested, ABadTreeIsRefusedBeforeItIsRead) {
  Blog();
  auto refused = [&](const std::function<void(Tree &)> & change,
                     GDEFSTOR_Result want = GDEFSTOR_ERR_INVALID) {
    Tree t;
    BlogTree(t);
    change(t);
    EXPECT_EQ(want, Fetch(store, t).rc);
  };
  {
    Tree t;
    BlogTree(t);
    EXPECT_EQ(GDEFSTOR_OK, Fetch(store, t).rc);
  }
  refused([](Tree & t) { t.nodes[1].parent = 1; });
  refused([](Tree & t) { t.nodes[1].parent = 2; });
  refused([](Tree & t) { t.nodes[1].size = 1; });
  /* An operand above its scope. */
  refused([](Tree & t) { t.nodes[2].trim = t.Eq(t.F(0, "title"), "a"); });
  /* A sort through a list, a trim on an unlisted list, a column on one. */
  refused([](Tree & t) { t.Sort(0, {{t.F(3, "label"), false}}); });
  refused([](Tree & t) {
    t.nodes[2].listed = 0;
    t.nodes[2].trim = t.Eq(t.F(3, "label"), "x");
  });
  refused([](Tree & t) { t.nodes[2].listed = 0; });
  refused([](Tree & t) { t.nodes[1].targets = nullptr; });
  refused([](Tree & t) { t.Targets(1, {t.T("nq.nosuch")}); });
  refused([](Tree & t) { t.Col(t.F(1, "nosuch")); });
  /* A path through a list without its ITEMS node. */
  refused([](Tree & t) { t.Col(t.F(0, "steps.text")); });
  refused([](Tree & t) { t.Col(t.F(0, "tags")); });
  /* FOLLOW of a many, or of a field that is no reference. */
  refused([](Tree & t) { t.Follow(0, "tags", {t.T(kTag)}); });
  refused([](Tree & t) { t.Follow(0, "title", {t.T(kTag)}); });
  refused([](Tree & t) { t.Items(0, "title"); });
  refused([](Tree & t) {
    t.nodes[0].require =
        t.Eq(t.F(0, "title", GDEFSTOR_QUERY_SOURCE), "one");
  });
  refused([](Tree & t) { t.Col(t.F(0, "title", GDEFSTOR_QUERY_SOURCE)); });
  refused([](Tree & t) { t.Targets(1, {t.T(kUser, t.Eq(t.F(1, "name"), "a"))}); });
  refused([](Tree & t) {
    t.Targets(1, {t.T(kUser, t.Eq(t.Kind(0), "a"))});
  });
  refused([](Tree & t) {
    t.Targets(1, {t.T(kUser, t.Missing(t.q.Field("name")))});
  });
  refused([](Tree & t) {
    for (int i = 0; i < 520; i++) {
      t.Items(0, "tags", false);
    }
  }, GDEFSTOR_ERR_LIMIT);
  refused([](Tree & t) {
    for (int i = 0; i < 32; i++) {
      t.Items(0, "tags");
    }
  }, GDEFSTOR_ERR_LIMIT);
  refused([](Tree & t) {
    size_t at = 3;
    for (int i = 0; i < 4; i++) {
      at = t.Reverse(at, "tags", {t.T(kPost)});
      t.Items(at, "tags");
      at = t.Follow(t.nodes.size() - 1, "", {t.T(kTag)});
    }
  }, GDEFSTOR_ERR_LIMIT);
  /* The entity query takes neither the new kinds nor a node. */
  Q q;
  GDEFSTOR_QueryOperand o = q.Field("title");
  o.node = 1;
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, Ask(store, kPost,
      q.Cmp(GDEFSTOR_QUERY_EQ, o, q.Values({Text("a")}))).rc);
  GDEFSTOR_QueryOperand none;
  std::memset(&none, 0, sizeof none);
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, Ask(store, kPost,
      q.Cmp(GDEFSTOR_QUERY_MISSING, q.Field("title"), none)).rc);
  GDEFSTOR_QueryOperand type;
  std::memset(&type, 0, sizeof type);
  type.kind = GDEFSTOR_QUERY_TYPE;
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, Ask(store, kPost,
      q.Cmp(GDEFSTOR_QUERY_EQ, type, q.Values({Text("a")}))).rc);
}

TEST_F(ModelNested, EveryStructIsAcceptedAtOnlyItsOwnSize) {
  Blog();
  auto run = [&](const std::function<void(Tree &, GDEFSTOR_NestedQuery &)> &
                     change) {
    Tree t;
    t.Base(kPost);
    t.Targets(0, {t.T(kPost, nullptr, {{"title", Published(t.q)}})});
    t.Col(t.Ent(0));
    t.Sort(0, {{t.F(0, "title"), false}});
    GDEFSTOR_NestedQuery q;
    std::memset(&q, 0, sizeof q);
    q.size = sizeof q;
    change(t, q);
    q.nodes = t.nodes.data();
    q.node_count = t.nodes.size();
    q.columns = t.cols.data();
    q.column_count = t.cols.size();
    GDEFSTOR_NestedResult * r = nullptr;
    GDEFSTOR_Result rc = gdefstor_nested_query(store, kTenant, 2, &q, &r);
    gdefstor_nested_result_free(r);
    return rc == GDEFSTOR_OK;
  };
  GDEFSTOR_NestedResult * r = nullptr;
  Tree t;
  t.Base(kPost);
  t.Col(t.Ent(0));
  GDEFSTOR_NestedQuery q;
  std::memset(&q, 0, sizeof q);
  q.size = sizeof q;
  q.nodes = t.nodes.data();
  q.node_count = 1;
  q.columns = t.cols.data();
  q.column_count = 1;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_nested_query(store, kTenant, 2, &q, &r));
  std::map<std::string, size_structs::Probe> probes;
  probes["GDEFSTOR_NestedQuery"] = [&](size_t size) {
    return run([&](Tree &, GDEFSTOR_NestedQuery & x) { x.size = size; });
  };
  probes["GDEFSTOR_NestedNode"] = [&](size_t size) {
    return run([&](Tree & x, GDEFSTOR_NestedQuery &) {
      x.nodes[0].size = size;
    });
  };
  probes["GDEFSTOR_NestedTarget"] = [&](size_t size) {
    return run([&](Tree & x, GDEFSTOR_NestedQuery &) {
      x.targets.back()[0].size = size;
    });
  };
  probes["GDEFSTOR_NestedCondition"] = [&](size_t size) {
    return run([&](Tree & x, GDEFSTOR_NestedQuery &) {
      x.conditions.back()[0].size = size;
    });
  };
  probes["GDEFSTOR_NestedSort"] = [&](size_t size) {
    return run([&](Tree & x, GDEFSTOR_NestedQuery &) {
      x.sorts.back()[0].size = size;
    });
  };
  probes["GDEFSTOR_NestedColumn"] = [&](size_t size) {
    return run([&](Tree & x, GDEFSTOR_NestedQuery &) {
      x.cols[0].size = size;
    });
  };
  probes["GDEFSTOR_NestedRow"] = [&](size_t size) {
    GDEFSTOR_NestedRow row;
    std::memset(&row, 0, sizeof row);
    row.size = size;
    return gdefstor_nested_result_row(r, 0, &row) == GDEFSTOR_OK;
  };
  probes["GDEFSTOR_NestedValue"] = [&](size_t size) {
    GDEFSTOR_NestedValue v;
    std::memset(&v, 0, sizeof v);
    v.size = size;
    return gdefstor_nested_result_value(r, 0, 0, &v) == GDEFSTOR_OK;
  };
  size_structs::Run(size_structs::Storage(), "tests/conformance/nested.inc",
      probes);
  gdefstor_nested_result_free(r);
}

TEST_F(ModelNested, WhoWroteTheNewestRevisionIsAColumnAndASortKey) {
  Blog();
  GDEFSTOR_Tree * t2 = Build(Post("two", 3, "u2", {"b"}));
  ASSERT_EQ(GDEFSTOR_OK, Save("p2", 1, t2, nullptr, "u2"));
  gdefstor_tree_free(t2);
  /* Read by the column alone, then by the sort key alone. */
  Tree column;
  column.Base(kPost);
  column.Col(column.Meta(0, GDEFSTOR_META_REVISION_WHO));
  EXPECT_EQ((Rows{"1: 0=u1", "2: 0=u2", "3: 0=u1"}),
      Fetch(store, column).rows);
  Tree sorted;
  sorted.Base(kPost);
  sorted.Col(sorted.Ent(0));
  sorted.Sort(0, {{sorted.Meta(0, GDEFSTOR_META_REVISION_WHO), true},
                     {sorted.F(0, "title"), false}});
  EXPECT_EQ((Rows{"1: 0=p2", "2: 0=p1", "3: 0=p3"}),
      Fetch(store, sorted).rows);
}

TEST_F(ModelNested, APersonalFieldIsMatchedByItsBlindValueAndComesBackSealed) {
  const char * const kPerson = "nq.person";
  const char * const kDoc = "nq.doc";
  ASSERT_EQ(GDEFSTOR_OK, Declare(kPerson,
      {F("name", GDEFSTOR_FIELD_TEXT, GDEFSTOR_FIELD_PERSONAL)}));
  ASSERT_EQ(GDEFSTOR_OK, Declare(kDoc,
      {F("title", GDEFSTOR_FIELD_TEXT), F("by", GDEFSTOR_FIELD_REFERENCE),
          F("crew", GDEFSTOR_FIELD_REFERENCE, M)}));
  auto person = [](const std::string & sealed, const char * plain,
                    const char * subject) {
    Node p;
    p.Set("name",
        Personal(GDEFSTOR_FIELD_TEXT, sealed.c_str(), subject));
    p.Mac("name", MacOf(plain));
    return p;
  };
  Make(kPerson, "s1", person("sealed:1", "ann", "s1"));
  Make(kPerson, "s2", person("sealed:2", "bob", "s2"));
  auto doc = [&](const char * id, const char * title, const char * by,
                 std::vector<const char *> crew) {
    Node d;
    d.Set("title", Text(title)).Set("by", Ref(by));
    for (const char * c : crew) {
      d.Add("crew", One(Ref(c)));
    }
    Make(kDoc, id, d);
  };
  doc("d1", "one", "s1", {"s2", "s1"});
  doc("d2", "two", "s2", {"s2"});

  Tree t;
  t.Base(kDoc);
  t.Follow(0, "by", {t.T(kPerson)});   /* 1 */
  t.Items(0, "crew");                  /* 2 */
  t.Follow(2, "", {t.T(kPerson)});     /* 3 */
  t.Col(t.F(0, "title"));
  t.Col(t.F(1, "name"));
  auto blind = [&](size_t node, const char * plain) {
    return t.q.Cmp(GDEFSTOR_QUERY_BLIND, t.F(node, "name"),
        t.q.Mac(MacOf(plain)));
  };
  const Rows one = {"1: 0=one 1=sealed:1", "1 2.1/2:", "1 2.2/2:"};
  /* Below node 0, through a reference and through a list. */
  t.nodes[0].require = blind(1, "ann");
  EXPECT_EQ(one, Fetch(store, t).rows);
  t.nodes[0].require = blind(3, "ann");
  EXPECT_EQ(one, Fetch(store, t).rows);
  t.nodes[0].require = blind(3, "bob");
  EXPECT_EQ(2, Fetch(store, t).total);
  t.nodes[0].require = blind(3, "cy");
  EXPECT_EQ(Rows{}, Fetch(store, t).rows);

  /* The column is the ciphertext with its subject. */
  t.nodes[0].require = blind(1, "ann");
  GDEFSTOR_NestedQuery q;
  std::memset(&q, 0, sizeof q);
  q.size = sizeof q;
  q.nodes = t.nodes.data();
  q.node_count = t.nodes.size();
  q.columns = t.cols.data();
  q.column_count = t.cols.size();
  GDEFSTOR_NestedResult * r = nullptr;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_nested_query(store, kTenant, 2, &q, &r));
  GDEFSTOR_NestedValue v;
  std::memset(&v, 0, sizeof v);
  v.size = sizeof v;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_nested_result_value(r, 0, 1, &v));
  EXPECT_EQ("s1", std::string(
      reinterpret_cast<const char *>(v.value.subject), v.value.subject_len));
  gdefstor_nested_result_free(r);

  /* A renamed person's older blind row matches nothing. */
  GDEFSTOR_Tree * now = Build(person("sealed:3", "cy", "s2"));
  ASSERT_EQ(GDEFSTOR_OK, Save("s2", 1, now));
  gdefstor_tree_free(now);
  t.nodes[0].require = blind(3, "bob");
  EXPECT_EQ(Rows{}, Fetch(store, t).rows);
  t.nodes[0].require = blind(3, "cy");
  EXPECT_EQ(2, Fetch(store, t).total);

  /* What is never done with a personal field, and BLIND on any other. */
  t.nodes[0].require = t.Eq(t.F(1, "name"), "ann");
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, Fetch(store, t).rc);
  t.nodes[0].require = t.q.Cmp(GDEFSTOR_QUERY_BLIND, t.F(0, "title"),
      t.q.Mac(MacOf("one")));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, Fetch(store, t).rc);
  t.nodes[0].require = t.q.Cmp(GDEFSTOR_QUERY_BLIND, t.F(1, "name"),
      t.q.Mac("short"));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, Fetch(store, t).rc);
  t.nodes[0].require = nullptr;
  t.Sort(0, {{t.F(1, "name"), false}});
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, Fetch(store, t).rc);
}

/* The membership rule read along a path: the record's side is a list's values
 * at all its instances, with the empty text when some instance has no value;
 * no instance is no value at all. */
inline const GDEFSTOR_QueryNode * StepMembership(Tree & t,
    const char * principal) {
  Q & q = t.q;
  GDEFSTOR_QueryOperand c1 = q.Field("c1");
  c1.flags |= GDEFSTOR_QUERY_EMPTY_IF_NONE;
  return q.Op(GDEFSTOR_QUERY_EXISTS,
      {q.Op(GDEFSTOR_QUERY_AND,
          {q.Cmp(GDEFSTOR_QUERY_EQ, q.Field("c0"),
               q.Values({Text(principal)})),
              q.Cmp(GDEFSTOR_QUERY_EQ, c1,
                  t.F(1, "steps.text", GDEFSTOR_QUERY_OUTER |
                      GDEFSTOR_QUERY_EMPTY_IF_NONE))})},
      kMember);
}

TEST_F(ModelNested, MembershipAlongAPathReadsEveryInstance) {
  auto post = [&](const char * id, std::vector<const char *> steps) {
    Node n = Post(id, 1, nullptr);
    for (const char * s : steps) {
      Node & item = n.Add("steps");
      if (s != nullptr) {
        item.Set("text", Text(s));
      }
    }
    Make(kPost, id, n);
  };
  post("bare", {});
  post("mixed", {"a", nullptr});
  post("x", {"x"});
  post("a", {"a"});
  Row(kMember, "m1", Text("pr1")); /* no c1 */
  Row(kMember, "m3", Text("pr3"), "a");
  for (const bool indexed : {false, true}) {
    if (indexed) {
      IndexMember();
    }
    auto required = [&](const char * principal, bool negated) {
      Tree t;
      t.Base(kPost);
      t.Items(0, "steps", false);
      t.Col(t.Ent(0));
      const GDEFSTOR_QueryNode * m = StepMembership(t, principal);
      t.nodes[0].require = negated ? t.Not(m) : m;
      return Fetch(store, t).rows;
    };
    EXPECT_EQ((Rows{"1: 0=mixed"}), required("pr1", false));
    EXPECT_EQ((Rows{"1: 0=bare", "2: 0=x", "3: 0=a"}), required("pr1", true));
    EXPECT_EQ((Rows{"1: 0=mixed", "2: 0=a"}), required("pr3", false));
    EXPECT_EQ((Rows{"1: 0=bare", "2: 0=x"}), required("pr3", true));
    auto trimmed = [&](const char * principal, bool negated) {
      Tree t;
      t.Base(kPost);
      t.Items(0, "steps");
      t.Col(t.Ent(0));
      t.Col(t.F(1, "steps.text"));
      const GDEFSTOR_QueryNode * m = StepMembership(t, principal);
      t.nodes[1].trim = negated ? t.Not(m) : m;
      return Fetch(store, t).rows;
    };
    /* A trimmed list numbers what it keeps: the valueless item of "mixed",
     * its second, is its first here. */
    EXPECT_EQ((Rows{"1: 0=bare", "2: 0=mixed", "2 1.1/1:", "3: 0=x", "4: 0=a"}),
        trimmed("pr1", false));
    EXPECT_EQ((Rows{"1: 0=bare", "2: 0=mixed", "2 1.1/1: 1=a@en", "3: 0=x",
                  "3 1.1/1: 1=x@en", "4: 0=a", "4 1.1/1: 1=a@en"}),
        trimmed("pr1", true));
    EXPECT_EQ((Rows{"1: 0=bare", "2: 0=mixed", "2 1.1/1: 1=a@en", "3: 0=x",
                  "4: 0=a", "4 1.1/1: 1=a@en"}),
        trimmed("pr3", false));
    EXPECT_EQ((Rows{"1: 0=bare", "2: 0=mixed", "2 1.1/1:", "3: 0=x",
                  "3 1.1/1: 1=x@en", "4: 0=a"}),
        trimmed("pr3", true));
  }
}

TEST_F(ModelNested, AMatchDoesNotSeeARecordWhoseKeyIsHidden) {
  User("old", "o", "pr1");
  User("new", "n", "pr1");
  State("new", 1, 0);
  Make(kPost, "p1", Post("one", 1, nullptr), "pr1");
  Tree t;
  t.Base(kPost);
  t.Match(0, "principal", {t.T(kUser)});
  t.Col(t.Ent(1));
  EXPECT_EQ((Rows{"1: 0=old"}), Fetch(store, t).rows);
  Tree hidden;
  hidden.Base(kPost);
  hidden.Match(0, "principal", {hidden.T(kUser, nullptr,
      {{"principal", Published(hidden.q)}})});
  hidden.Col(hidden.Ent(1));
  EXPECT_EQ((Rows{"1: 0=new"}), Fetch(store, hidden).rows);
}

TEST_F(ModelNested, ARequiredReferenceAtTheBaseLeavesTheTotal) {
  Blog();
  Tree t;
  t.Base(kPost);
  t.Follow(0, "author", {t.T(kUser)});
  t.nodes[1].required = 1;
  t.Col(t.Ent(0));
  t.limit = 1;
  Out out = Fetch(store, t);
  EXPECT_EQ(2, out.total);
  EXPECT_EQ((Rows{"1: 0=p1"}), out.rows);
}

TEST_F(ModelNested, TextSortsByItsBytesAndNoValueIsBelowEveryValue) {
  int n = 0;
  for (const char * v : {"a", "", "B", (const char *)nullptr, "\xc3\xa9", "a"}) {
    Node p = Post("t", 1, nullptr);
    if (v != nullptr) {
      p.Set("teaser", Text(v));
    }
    Make(kPost, "p" + std::to_string(n++), p);
  }
  Tree t;
  t.Base(kPost);
  t.Col(t.Ent(0));
  t.Sort(0, {{t.F(0, "teaser"), false}});
  EXPECT_EQ((Rows{"1: 0=p3", "2: 0=p1", "3: 0=p2", "4: 0=p0", "5: 0=p5",
                "6: 0=p4"}),
      Fetch(store, t).rows);
  t.Sort(0, {{t.F(0, "teaser"), true}});
  EXPECT_EQ((Rows{"1: 0=p4", "2: 0=p0", "3: 0=p5", "4: 0=p2", "5: 0=p1",
                "6: 0=p3"}),
      Fetch(store, t).rows);
}

TEST_F(ModelNested, APathIsReadInTheTargetTypeThatHasIt) {
  Node page;
  page.Set("title", Text("a page"));
  Make(kPage, "g1", page);
  Node first = Post("first", 1, nullptr);
  first.Set("teaser", Text("soon"));
  Make(kPost, "p1", first);
  Node a = Post("a", 1, nullptr);
  a.Set("about", Ref("g1"));
  Make(kPost, "p2", a);
  Node b = Post("b", 1, nullptr);
  b.Set("about", Ref("p1"));
  Make(kPost, "p3", b);
  Tree t;
  t.Base(kPost);
  t.Follow(0, "about", {t.T(kPage), t.T(kPost)});
  t.Col(t.Ent(0));
  t.nodes[0].require = t.Eq(t.F(1, "teaser"), "soon");
  EXPECT_EQ((Rows{"1: 0=p3"}), Fetch(store, t).rows);
  t.nodes[0].require = t.Not(t.Eq(t.F(1, "teaser"), "soon"));
  EXPECT_EQ((Rows{"1: 0=p1", "2: 0=p2"}), Fetch(store, t).rows);
  t.nodes[0].require = nullptr;
  t.Sort(0, {{t.Kind(1), false}});
  EXPECT_EQ((Rows{"1: 0=p1", "2: 0=p2", "3: 0=p3"}), Fetch(store, t).rows);
  t.Sort(0, {{t.Kind(1), true}});
  EXPECT_EQ((Rows{"1: 0=p3", "2: 0=p2", "3: 0=p1"}), Fetch(store, t).rows);
}

#include "nested_sweep.inc"
#include "copies_query.inc"

} /* namespace nested */
