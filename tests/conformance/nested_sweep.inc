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
 * The seeded sweep of nested.inc: data, languages, trees and predicates made
 * from a seed, each query's rows checked against a model written apart from
 * the library. The model holds what was saved, reads one record at a time,
 * and takes every `where` verdict (targets, link rows, tests, field
 * conditions) from gdefstor_entity_query().
 */

/* What one record holds, as saved. */
struct MRec {
  std::string type, id, creator;
  bool saved = true, published = false, deleted = false;
  std::map<std::string, std::string> text; /* single fields, but `date` */
  std::map<std::string, std::string> fr;   /* their French values */
  int date = -1;                           /* none */
  std::vector<std::string> tags, group, steps, stepsFr;
  bool hasStepsFr = false;
};

/* A value as the model holds it: rows show `s`, numbers compare by `i`. */
struct MVal {
  bool number = false;
  int64_t i = 0;
  std::string s, lang;
};

inline int Compare(const MVal & a, const MVal & b) {
  if (a.number) {
    return a.i < b.i ? -1 : (a.i > b.i ? 1 : 0);
  }
  int c = a.s.compare(b.s);
  return c < 0 ? -1 : (c > 0 ? 1 : 0);
}

inline MVal MText(const std::string & s) {
  MVal v;
  v.s = s;
  return v;
}

/* A predicate the sweep made, kept so that the model can read it. */
struct MPred {
  int op = GDEFSTOR_QUERY_TRUE;
  std::vector<MPred> kids;
  /* A comparison's left operand, and its literal or right operand. */
  size_t node = 0;
  std::string path; /* a field; "@id", "@type", "@published" */
  bool emptyIfNone = false;
  bool pathRight = false;
  size_t rnode = 0;
  std::string rpath, literal;
};

struct MNode {
  int kind = GDEFSTOR_NESTED_BASE;
  size_t parent = 0;
  std::string field, near, far;
  std::vector<std::string> types;
  bool listed = false, required = false;
  std::map<std::string, const GDEFSTOR_QueryNode *> where;
  std::map<std::string,
      std::vector<std::pair<std::string, const GDEFSTOR_QueryNode *>>>
      conditions;
  const GDEFSTOR_QueryNode * linkWhere = nullptr;
  bool hasRequire = false, hasTrim = false;
  MPred require, trim;
  std::vector<std::pair<std::pair<size_t, std::string>, bool>> sorts;
  size_t cap = 0;
  int depth = 0;
};

struct MCol {
  size_t node = 0;
  std::string path; /* empty with no tests: the item's own value */
  std::map<std::string, const GDEFSTOR_QueryNode *> tests;
};

/* What the sweep must be seen to reach. */
struct Reached {
  int hidden = 0, emptyArm = 0, equalArm = 0, emptied = 0, capped = 0, ties = 0;
  int rows = 0, over = 0, limited = 0;
};

struct Inst {
  size_t node = 0;
  const MRec * rec = nullptr; /* null: a missing single node */
  int item = -1;              /* an ITEMS node's index in its list */
};

class Model {
 public:
  GDEFSTOR_Store * store = nullptr;
  std::string lang = "en";
  const std::vector<MRec> * recs = nullptr;
  const std::vector<MNode> * nodes = nullptr;
  const std::vector<MCol> * cols = nullptr;
  Reached * reached = nullptr;

  /* The ids a `where`-form predicate takes of one type. */
  std::map<std::pair<const GDEFSTOR_QueryNode *, std::string>,
      std::set<std::string>>
      verdicts;

  bool Holds(const GDEFSTOR_QueryNode * w, const MRec & r) {
    auto key = std::make_pair(w, r.type);
    auto it = verdicts.find(key);
    if (it == verdicts.end()) {
      Answer a = Ask(store, r.type.c_str(), w, {}, 0, 0, lang.c_str());
      EXPECT_EQ(GDEFSTOR_OK, a.rc);
      it = verdicts
               .emplace(key, std::set<std::string>(a.ids.begin(), a.ids.end()))
               .first;
    }
    return it->second.count(r.id) != 0;
  }

  bool Hidden(size_t node, const MRec & r, const std::string & path) {
    while ((*nodes)[node].kind == GDEFSTOR_NESTED_ITEMS) {
      node = (*nodes)[node].parent;
    }
    auto it = (*nodes)[node].conditions.find(r.type);
    if (it == (*nodes)[node].conditions.end()) {
      return false;
    }
    for (const auto & c : it->second) {
      /* A condition on a group covers what it holds. */
      if ((c.first == path || path.rfind(c.first + ".", 0) == 0) &&
          !Holds(c.second, r)) {
        return true;
      }
    }
    return false;
  }

  /* The list an ITEMS node reads, as this language sees it. */
  const std::vector<std::string> * List(const MRec & r,
      const std::string & field, std::string * tag) {
    if (tag != nullptr) {
      tag->clear();
    }
    if (r.type != kPost) {
      return nullptr;
    }
    if (field == "tags") {
      return &r.tags;
    }
    if (field == "group") {
      return &r.group;
    }
    bool fr = lang == "fr" && r.hasStepsFr;
    if (tag != nullptr) {
      *tag = fr ? "fr" : "en";
    }
    return fr ? &r.stepsFr : &r.steps;
  }

  /* The value of @p path at @p in, false for none. */
  bool Value(const Inst & in, const std::string & path, MVal * out) {
    if (in.rec == nullptr) {
      return false;
    }
    const MRec & r = *in.rec;
    *out = MVal();
    if (path == "@id") {
      out->s = r.id;
      return true;
    }
    if (path == "@type") {
      out->s = r.type;
      return true;
    }
    if (path == "@published") {
      out->number = true;
      out->i = r.published;
      out->s = r.published ? "T" : "F";
      return true;
    }
    if (in.item >= 0) {
      const std::string & field = (*nodes)[in.node].field;
      std::string at = field == "steps" ? "steps.text" : field;
      if (Hidden(in.node, r, at)) {
        return false;
      }
      std::string tag;
      out->s = (*List(r, field, &tag))[in.item];
      out->lang = tag;
      return true;
    }
    if (Hidden(in.node, r, path)) {
      return false;
    }
    if (path == "date") {
      if (r.type != kPost || r.date < 0) {
        return false;
      }
      out->number = true;
      out->i = r.date;
      out->s = std::to_string(r.date);
      return true;
    }
    auto it = r.text.find(path);
    if (it == r.text.end()) {
      return false;
    }
    bool translatable = (path == "title" && r.type == kPost) || path == "label";
    out->s = it->second;
    if (translatable) {
      out->lang = "en";
      auto fr = r.fr.find(path);
      if (lang == "fr" && fr != r.fr.end()) {
        out->s = fr->second;
        out->lang = "fr";
      }
    }
    return true;
  }

  const MRec * Find(const std::string & id) {
    for (const MRec & r : *recs) {
      if (r.id == id) {
        return &r;
      }
    }
    return nullptr;
  }

  bool Allowed(size_t node, const MRec & r) {
    const std::vector<std::string> & t = (*nodes)[node].types;
    return std::find(t.begin(), t.end(), r.type) != t.end();
  }

  bool Present(size_t node, const MRec & r) {
    const MNode & n = (*nodes)[node];
    if (!Allowed(node, r) || !r.saved || r.deleted) {
      return false;
    }
    auto w = n.where.find(r.type);
    if (w != n.where.end() && !Holds(w->second, r)) {
      return false;
    }
    Inst in;
    in.node = node;
    in.rec = &r;
    return Complete(in);
  }

  bool Complete(const Inst & in) {
    const MNode & n = (*nodes)[in.node];
    if (n.hasRequire && !Path(n.require, in, nullptr)) {
      return false;
    }
    for (size_t i = in.node + 1; i < nodes->size(); i++) {
      if ((*nodes)[i].parent != in.node || !(*nodes)[i].required) {
        continue;
      }
      std::vector<Inst> one = Children(in, i);
      if (one.empty() || one[0].rec == nullptr) {
        return false;
      }
    }
    return true;
  }

  std::vector<Inst> Children(const Inst & from, size_t node) {
    const MNode & n = (*nodes)[node];
    std::vector<Inst> out;
    Inst c;
    c.node = node;
    if (n.kind == GDEFSTOR_NESTED_ITEMS) {
      if (from.rec == nullptr ||
          Hidden(from.node, *from.rec,
              n.field == "steps" ? "steps" : n.field)) {
        return out;
      }
      const std::vector<std::string> * list = List(*from.rec, n.field, nullptr);
      for (size_t i = 0; list != nullptr && i < list->size(); i++) {
        c.rec = from.rec;
        c.item = static_cast<int>(i);
        if (Complete(c)) {
          out.push_back(c);
        }
      }
      return out;
    }
    if (n.kind == GDEFSTOR_NESTED_FOLLOW) {
      MVal v;
      std::string path = (*nodes)[from.node].kind == GDEFSTOR_NESTED_ITEMS
                             ? ""
                             : n.field;
      if (Value(from, path, &v)) {
        const MRec * to = Find(v.s);
        if (to != nullptr && Present(node, *to)) {
          c.rec = to;
        } else if (to != nullptr && Allowed(node, *to)) {
          reached->hidden++;
        }
      }
      out.push_back(c);
      return out;
    }
    if (n.kind == GDEFSTOR_NESTED_MATCH) {
      if (from.rec != nullptr && !from.rec->creator.empty()) {
        for (const MRec & r : *recs) { /* in creation order */
          MVal v;
          Inst at;
          at.node = node;
          at.rec = &r;
          if (Allowed(node, r) && Value(at, n.field, &v) &&
              v.s == from.rec->creator && Present(node, r)) {
            c.rec = &r;
            break;
          }
        }
      }
      out.push_back(c);
      return out;
    }
    if (from.rec == nullptr) {
      return out;
    }
    for (const MRec & r : *recs) {
      if (!Allowed(node, r)) {
        continue;
      }
      bool linked = false;
      if (n.kind == GDEFSTOR_NESTED_REVERSE) {
        if (n.field == "tags") {
          linked = !Hidden(node, r, "tags") &&
                   std::count(r.tags.begin(), r.tags.end(), from.rec->id) > 0;
        } else {
          auto it = r.text.find(n.field);
          linked = !Hidden(node, r, n.field) && it != r.text.end() &&
                   it->second == from.rec->id;
        }
      } else {
        for (const MRec & row : *recs) {
          if (row.type != kCo || !row.saved || row.deleted ||
              (n.linkWhere != nullptr && !Holds(n.linkWhere, row))) {
            continue;
          }
          auto a = row.text.find(n.near);
          auto b = row.text.find(n.far);
          linked = linked || (a != row.text.end() && b != row.text.end() &&
                                 a->second == from.rec->id && b->second == r.id);
        }
      }
      if (!linked) {
        continue;
      }
      if (Present(node, r)) {
        c.rec = &r;
        out.push_back(c);
      } else {
        reached->hidden++;
      }
    }
    return out;
  }

  std::vector<Inst> Reach(const Inst & scope, size_t node) {
    if (node == scope.node) {
      return {scope};
    }
    std::vector<Inst> out;
    for (const Inst & up : Reach(scope, (*nodes)[node].parent)) {
      std::vector<Inst> c = Children(up, node);
      out.insert(out.end(), c.begin(), c.end());
    }
    return out;
  }

  /* The values of an operand over every instance it reaches. */
  std::vector<MVal> Values(const Inst & scope, size_t node,
      const std::string & path, bool emptyIfNone) {
    std::vector<MVal> out;
    bool none = false;
    for (const Inst & in : Reach(scope, node)) {
      MVal v;
      if (Value(in, path, &v)) {
        out.push_back(v);
      } else {
        none = true;
      }
    }
    if (none && emptyIfNone) {
      out.push_back(MText(""));
    }
    return out;
  }

  /* A path predicate at @p scope; @p member the row an EXISTS looks at. */
  bool Path(const MPred & p, const Inst & scope, const MRec * member) {
    switch (p.op) {
    case GDEFSTOR_QUERY_TRUE:
      return true;
    case GDEFSTOR_QUERY_AND:
      for (const MPred & k : p.kids) {
        if (!Path(k, scope, member)) {
          return false;
        }
      }
      return true;
    case GDEFSTOR_QUERY_OR:
      for (const MPred & k : p.kids) {
        if (Path(k, scope, member)) {
          return true;
        }
      }
      return false;
    case GDEFSTOR_QUERY_NOT:
      return !Path(p.kids[0], scope, member);
    case GDEFSTOR_QUERY_MISSING:
      for (const Inst & in : Reach(scope, p.node)) {
        MVal v;
        if (!Value(in, p.path, &v)) {
          return true;
        }
      }
      return false;
    case GDEFSTOR_QUERY_EXISTS: {
      /* A member row of the principal whose group is the record's, or both
       * empty. */
      std::vector<MVal> mine = Values(scope, p.node, p.path, true);
      for (const MRec & row : *recs) {
        if (row.type != kMember || !row.saved) {
          continue;
        }
        auto c0 = row.text.find("c0");
        if (c0 == row.text.end() || c0->second != p.literal) {
          continue;
        }
        auto c1 = row.text.find("c1");
        std::string group = c1 == row.text.end() ? "" : c1->second;
        for (const MVal & v : mine) {
          if (v.s == group) {
            (group.empty() ? reached->emptyArm : reached->equalArm)++;
            return true;
          }
        }
      }
      return false;
    }
    default:
      break;
    }
    std::vector<MVal> l = Values(scope, p.node, p.path, p.emptyIfNone);
    std::vector<MVal> r;
    if (p.pathRight) {
      r = Values(scope, p.rnode, p.rpath, false);
    } else {
      MVal v = MText(p.literal);
      if (p.path == "date") {
        v.number = true;
        v.i = std::stoll(p.literal);
      } else if (p.path == "@published") {
        v.number = true;
        v.i = p.literal == "T";
      }
      r.push_back(v);
    }
    bool found = false;
    for (const MVal & a : l) {
      for (const MVal & b : r) {
        int c = Compare(a, b);
        found = found || (p.op == GDEFSTOR_QUERY_LT ? c < 0 : c == 0);
      }
    }
    return p.op == GDEFSTOR_QUERY_NE ? !found : found;
  }

  /* -1, 0 or 1 by node @p list's sort keys. */
  void Sort(size_t list, std::vector<Inst> & v) {
    const MNode & n = (*nodes)[list];
    if (n.sorts.empty()) {
      return;
    }
    typedef std::vector<std::pair<bool, MVal>> Keys;
    std::vector<std::pair<Keys, Inst>> keyed;
    for (const Inst & in : v) {
      Keys keys;
      for (const auto & s : n.sorts) {
        std::vector<Inst> at = Reach(in, s.first.first);
        MVal value;
        bool has = !at.empty() && Value(at[0], s.first.second, &value);
        keys.push_back({has, value});
      }
      keyed.push_back({keys, in});
    }
    auto less = [&](const std::pair<Keys, Inst> & a,
                    const std::pair<Keys, Inst> & b) {
      for (size_t k = 0; k < n.sorts.size(); k++) {
        const std::pair<bool, MVal> & x = a.first[k];
        const std::pair<bool, MVal> & y = b.first[k];
        int c = !x.first || !y.first ? int(x.first) - int(y.first)
                                     : Compare(x.second, y.second);
        if (c != 0) {
          return n.sorts[k].second ? c > 0 : c < 0;
        }
      }
      return false;
    };
    std::stable_sort(keyed.begin(), keyed.end(), less);
    for (size_t i = 0; i < v.size(); i++) {
      v[i] = keyed[i].second;
      if (i > 0 && !less(keyed[i - 1], keyed[i])) {
        reached->ties++;
      }
    }
  }

  size_t Home(size_t n) {
    while (n != 0 && ((*nodes)[n].kind == GDEFSTOR_NESTED_FOLLOW ||
                         (*nodes)[n].kind == GDEFSTOR_NESTED_MATCH)) {
      n = (*nodes)[n].parent;
    }
    return n == 0 || (*nodes)[n].listed ? n : SIZE_MAX;
  }

  void Emit(const Inst & in, const std::string & head,
      const std::string & pairs, size_t total, std::vector<std::string> & out) {
    std::string s = head + pairs;
    if (!pairs.empty()) {
      s += "/" + std::to_string(total);
    }
    s += ":";
    for (size_t c = 0; c < cols->size(); c++) {
      const MCol & col = (*cols)[c];
      if (Home(col.node) != in.node) {
        continue;
      }
      std::vector<Inst> at = Reach(in, col.node);
      if (at.empty() || at[0].rec == nullptr) {
        continue;
      }
      if (!col.tests.empty()) {
        s += " " + std::to_string(c) + "=" +
             (Holds(col.tests.at(at[0].rec->type), *at[0].rec) ? "T" : "F");
        continue;
      }
      MVal v;
      if (Value(at[0], col.path, &v)) {
        s += " " + std::to_string(c) + "=" + v.s;
        bool field = col.path.empty() || col.path[0] != '@';
        if (field && !v.lang.empty()) {
          s += "@" + v.lang;
        }
      }
    }
    out.push_back(s);
    for (size_t list = in.node + 1; list < nodes->size(); list++) {
      const MNode & n = (*nodes)[list];
      if (!n.listed || Home(n.parent) != in.node) {
        continue;
      }
      std::vector<Inst> up = Reach(in, n.parent);
      std::vector<Inst> all;
      if (!up.empty()) {
        all = Children(up[0], list);
        std::string tag;
        if (n.field == "steps" && up[0].rec != nullptr && lang == "fr" &&
            up[0].rec->hasStepsFr && up[0].rec->stepsFr.empty()) {
          reached->emptied++;
        }
      }
      std::vector<Inst> members;
      for (const Inst & m : all) {
        if (!n.hasTrim || Path(n.trim, m, nullptr)) {
          members.push_back(m);
        }
      }
      Sort(list, members);
      size_t keep = n.cap != 0 && n.cap < members.size() ? n.cap
                                                         : members.size();
      if (keep < members.size()) {
        reached->capped++;
      }
      for (size_t i = 0; i < keep; i++) {
        Emit(members[i], head,
            pairs + " " + std::to_string(list) + "." + std::to_string(i + 1),
            members.size(), out);
      }
    }
  }

  std::vector<std::string> Rows(uint64_t offset, uint64_t limit,
      int64_t * total) {
    std::vector<Inst> base;
    for (const MRec & r : *recs) {
      if (Present(0, r)) {
        Inst in;
        in.rec = &r;
        base.push_back(in);
      }
    }
    Sort(0, base);
    *total = static_cast<int64_t>(base.size());
    std::vector<std::string> out;
    for (size_t i = offset; i < base.size(); i++) {
      if (limit != 0 && i >= offset + limit) {
        break;
      }
      Emit(base[i], std::to_string(i - offset + 1), "", 0, out);
    }
    return out;
  }
};

/* One seed's trees, built for the library and for the model side by side. */
class Maker {
 public:
  std::mt19937 rng;
  Tree t;
  std::vector<MNode> nodes;
  std::vector<MCol> cols;

  explicit Maker(uint32_t seed) : rng(seed) {}

  int N(int n) {
    return static_cast<int>(rng() % static_cast<uint32_t>(n));
  }
  bool One(int in) {
    return N(in) == 0;
  }
  template <typename V> const V & Pick(const std::vector<V> & v) {
    return v[N(static_cast<int>(v.size()))];
  }

  /* A `where`-form predicate over @p type. */
  const GDEFSTOR_QueryNode * Where(const std::string & type, int depth = 0) {
    Q & q = t.q;
    if (depth == 0 && One(4)) {
      return t.Not(Where(type, 1));
    }
    if (type == kPost) {
      switch (N(5)) {
      case 0:
        return t.Eq(q.Field("title"), Pick<const char *>({"a", "b", "c"}));
      case 1:
        return q.Cmp(GDEFSTOR_QUERY_EQ, q.Field("date"),
            q.Values({Integer(N(3))}));
      case 2:
        return t.Eq(q.Field("steps.text"),
            Pick<const char *>({"x", "y", "z"}));
      case 3:
        return Membership(t, Pick<const char *>({"pr1", "pr2"}));
      default:
        return Published(q);
      }
    }
    if (type == kUser && One(2)) {
      return t.Eq(q.Field("name"), Pick<const char *>({"ann", "bob"}));
    }
    if (type == kTag && One(2)) {
      return t.Eq(q.Field("label"), Pick<const char *>({"a", "b", "c"}));
    }
    return Published(q);
  }

  /* The fields of node @p n that a predicate, a column or a sort may name. */
  std::vector<std::string> Paths(size_t n) {
    const MNode & m = nodes[n];
    if (m.kind == GDEFSTOR_NESTED_ITEMS) {
      return {m.field == "steps" ? "steps.text" : ""};
    }
    std::vector<std::string> out;
    for (const std::string & type : m.types) {
      if (type == kPost) {
        out.insert(out.end(), {"title", "date", "teaser"});
      } else if (type == kPage) {
        out.push_back("title");
      } else if (type == kUser) {
        out.insert(out.end(), {"name", "principal"});
      } else if (type == kTag) {
        out.push_back("label");
      }
    }
    out.insert(out.end(), {"@id", "@type", "@published"});
    return out;
  }

  GDEFSTOR_QueryOperand Operand(size_t node, const std::string & path,
      bool emptyIfNone = false) {
    int flags = emptyIfNone ? GDEFSTOR_QUERY_EMPTY_IF_NONE : 0;
    if (path == "@id") {
      return t.Ent(node, flags);
    }
    if (path == "@type") {
      return t.Kind(node);
    }
    if (path == "@published") {
      return t.Meta(node, GDEFSTOR_META_PUBLISHED);
    }
    GDEFSTOR_QueryOperand o = t.F(node, path, flags);
    return o;
  }

  std::vector<size_t> Under(size_t scope) {
    std::vector<size_t> out = {scope};
    for (size_t i = scope + 1; i < nodes.size(); i++) {
      if (std::find(out.begin(), out.end(), nodes[i].parent) != out.end()) {
        out.push_back(i);
      }
    }
    return out;
  }

  /* A path predicate scoped at @p scope. */
  const GDEFSTOR_QueryNode * Pred(size_t scope, MPred * m, int depth = 0) {
    if (depth < 2 && One(4)) {
      m->op = Pick<int>(
          {GDEFSTOR_QUERY_AND, GDEFSTOR_QUERY_OR, GDEFSTOR_QUERY_NOT});
      m->kids.resize(m->op == GDEFSTOR_QUERY_NOT ? 1 : 2);
      std::vector<const GDEFSTOR_QueryNode *> kids;
      for (MPred & k : m->kids) {
        kids.push_back(Pred(scope, &k, depth + 1));
      }
      return t.q.Op(m->op, kids);
    }
    m->node = Pick(Under(scope));
    bool items = nodes[m->node].kind == GDEFSTOR_NESTED_ITEMS;
    bool post = !items && std::count(nodes[m->node].types.begin(),
                              nodes[m->node].types.end(), kPost) > 0;
    if ((post || (items && nodes[m->node].field == "group")) && One(5)) {
      /* Membership by a path: some group of the principal's is this one, or
       * both are empty. */
      m->op = GDEFSTOR_QUERY_EXISTS;
      m->literal = Pick<const char *>({"pr1", "pr2"});
      m->path = items ? "" : "teaser";
      Q & q = t.q;
      GDEFSTOR_QueryOperand c1 = q.Field("c1");
      c1.flags |= GDEFSTOR_QUERY_EMPTY_IF_NONE;
      GDEFSTOR_QueryOperand outer = Operand(m->node, m->path, true);
      outer.flags |= GDEFSTOR_QUERY_OUTER;
      return q.Op(GDEFSTOR_QUERY_EXISTS,
          {q.Op(GDEFSTOR_QUERY_AND,
              {q.Cmp(GDEFSTOR_QUERY_EQ, q.Field("c0"),
                   q.Values({Text(m->literal.c_str())})),
                  q.Cmp(GDEFSTOR_QUERY_EQ, c1, outer)})},
          kMember);
    }
    m->path = Pick(Paths(m->node));
    if (One(5) && m->path != "@type") {
      m->op = GDEFSTOR_QUERY_MISSING;
      return t.Missing(Operand(m->node, m->path));
    }
    if (m->path == "date") {
      m->op = One(2) ? GDEFSTOR_QUERY_LT : GDEFSTOR_QUERY_EQ;
      m->literal = std::to_string(N(3));
      return t.q.Cmp(m->op, Operand(m->node, m->path),
          t.q.Values({Integer(std::stoll(m->literal))}));
    }
    m->op = One(3) ? GDEFSTOR_QUERY_NE : GDEFSTOR_QUERY_EQ;
    if (m->path == "@published") {
      m->literal = One(2) ? "T" : "F";
      return t.q.Cmp(m->op, Operand(m->node, m->path),
          t.q.Values({Int(GDEFSTOR_FIELD_BOOLEAN, m->literal == "T")}));
    }
    m->emptyIfNone = m->path != "@type" && One(3);
    GDEFSTOR_QueryOperand left = Operand(m->node, m->path, m->emptyIfNone);
    if (One(6)) {
      /* Two paths, each side gathered on its own. */
      std::vector<std::pair<size_t, std::string>> texts;
      for (size_t n : Under(scope)) {
        for (const std::string & p : Paths(n)) {
          /* A tag item is a reference, not a text. */
          if (p == "title" || p == "name" || p == "label" ||
              (p == "" && nodes[n].field != "tags")) {
            texts.push_back({n, p});
          }
        }
      }
      if (!texts.empty() &&
          (m->path == "title" || m->path == "name" || m->path == "label")) {
        auto pick = Pick(texts);
        m->pathRight = true;
        m->rnode = pick.first;
        m->rpath = pick.second;
        return t.q.Cmp(m->op, left, Operand(m->rnode, m->rpath));
      }
    }
    if (m->path == "@type") {
      m->literal = Pick(nodes[m->node].kind == GDEFSTOR_NESTED_ITEMS
                            ? nodes[nodes[m->node].parent].types
                            : nodes[m->node].types);
    } else if (m->path == "@id") {
      m->literal = Pick<const char *>({"nq-post0", "nq-post1", "nq-user0",
          "nq-tag0", "nq-tag1"});
    } else if (m->path == "name") {
      m->literal = Pick<const char *>({"ann", "bob", ""});
    } else if (m->path == "principal") {
      m->literal = Pick<const char *>({"pr1", "pr2", ""});
    } else if (m->path == "" && nodes[m->node].field == "tags") {
      m->literal = Pick<const char *>({"nq-tag0", "nq-tag1", "nq-tag2"});
    } else if (m->path == "" && nodes[m->node].field == "group") {
      m->literal = Pick<const char *>({"a", "b", ""});
    } else if (m->path == "steps.text") {
      m->literal = Pick<const char *>({"x", "y", "z", ""});
    } else {
      m->literal = Pick<const char *>({"a", "b", "c", ""});
    }
    bool ref = m->path == "@id" ||
               (m->path == "" && nodes[m->node].field == "tags");
    return t.q.Cmp(m->op, left,
        t.q.Values(
            {ref ? Ref(m->literal.c_str()) : Text(m->literal.c_str())}));
  }

  size_t Add(MNode m) {
    size_t i = nodes.size();
    const MNode * up = i == 0 ? nullptr : &nodes[m.parent];
    m.depth = i == 0 ? 0 : up->depth + (m.listed ? 1 : 0);
    nodes.push_back(m);
    std::vector<GDEFSTOR_NestedTarget> targets;
    for (const std::string & type : nodes[i].types) {
      const GDEFSTOR_QueryNode * where = nullptr;
      std::vector<std::pair<std::string, const GDEFSTOR_QueryNode *>> when;
      if (One(4)) {
        where = Where(type);
        nodes[i].where[type] = where;
      }
      std::vector<std::string> fields;
      if (type == kPost) {
        fields = {"title", "date", "author", "tags", "steps", "about",
            "teaser", "group"};
      } else if (type == kUser) {
        fields = {"name", "principal"};
      } else if (type == kTag) {
        fields = {"label"};
      } else {
        fields = {"title"};
      }
      for (int k = 0; k < 2; k++) {
        if (One(8)) {
          when.push_back({Pick(fields), Where(type)});
        }
      }
      if (!when.empty()) {
        nodes[i].conditions[type] = when;
      }
      targets.push_back(t.T(type, where, when));
    }
    const MNode & n = nodes[i];
    size_t at = 0;
    switch (n.kind) {
    case GDEFSTOR_NESTED_BASE:
      at = t.Add(GDEFSTOR_NESTED_BASE, 0);
      t.Targets(at, targets);
      break;
    case GDEFSTOR_NESTED_ITEMS:
      at = t.Items(n.parent, n.field, n.listed);
      break;
    case GDEFSTOR_NESTED_FOLLOW:
      at = t.Follow(n.parent,
          nodes[n.parent].kind == GDEFSTOR_NESTED_ITEMS ? "" : n.field,
          targets);
      break;
    case GDEFSTOR_NESTED_MATCH:
      at = t.Match(n.parent, n.field, targets);
      break;
    case GDEFSTOR_NESTED_REVERSE:
      at = t.Reverse(n.parent, n.field, targets, n.listed);
      break;
    default: {
      const GDEFSTOR_QueryNode * linkWhere = nullptr;
      if (One(3)) {
        linkWhere = Published(t.q);
        nodes[i].linkWhere = linkWhere;
      }
      at = t.Link(n.parent, kCo, n.near, n.far, targets, linkWhere, n.listed);
    }
    }
    EXPECT_EQ(i, at);
    t.nodes[i].required = nodes[i].required;
    return i;
  }

  /* Children for node @p at, and theirs. */
  void Grow(size_t at, bool listable) {
    const MNode up = nodes[at];
    if (nodes.size() >= 9) {
      return;
    }
    auto has = [&](const char * type) {
      return std::count(up.types.begin(), up.types.end(), type) > 0;
    };
    bool many = up.kind == GDEFSTOR_NESTED_ITEMS ||
                up.kind == GDEFSTOR_NESTED_REVERSE ||
                up.kind == GDEFSTOR_NESTED_LINK || at == 0;
    bool listed = listable && up.depth < 3;
    auto make = [&](int kind, const std::string & field,
                    std::vector<std::string> types) {
      MNode m;
      m.kind = kind;
      m.parent = at;
      m.field = field;
      m.types = std::move(types);
      bool list = kind == GDEFSTOR_NESTED_ITEMS ||
                  kind == GDEFSTOR_NESTED_REVERSE ||
                  kind == GDEFSTOR_NESTED_LINK;
      m.listed = list && listed && !One(3);
      m.required = !list && many && One(5);
      return m;
    };
    if (up.kind == GDEFSTOR_NESTED_ITEMS) {
      if (up.field == "tags") {
        MNode m = make(GDEFSTOR_NESTED_FOLLOW, "tags", {kTag});
        size_t i = Add(m);
        Grow(i, up.listed);
      }
      return;
    }
    /* A record under a single node lists what it lists under that one. */
    for (int k = 0; k < 3 && nodes.size() < 9; k++) {
      size_t i = 0;
      bool made = false;
      if (has(kPost)) {
        switch (N(8)) {
        case 0:
          i = Add(make(GDEFSTOR_NESTED_FOLLOW, "author", {kUser}));
          made = true;
          break;
        case 1:
          i = Add(make(GDEFSTOR_NESTED_ITEMS, "tags", {}));
          made = true;
          break;
        case 2:
          i = Add(make(GDEFSTOR_NESTED_ITEMS, "steps", {}));
          made = true;
          break;
        case 3:
          i = Add(make(GDEFSTOR_NESTED_ITEMS, "group", {}));
          made = true;
          break;
        case 4:
          i = Add(make(GDEFSTOR_NESTED_FOLLOW, "about", {kPage, kPost}));
          made = true;
          break;
        case 5: {
          MNode m = make(GDEFSTOR_NESTED_LINK, "", {kUser});
          m.near = "c0";
          m.far = "c1";
          i = Add(m);
          made = true;
          break;
        }
        case 6:
          i = Add(make(GDEFSTOR_NESTED_REVERSE, "about", {kPost}));
          made = true;
          break;
        default:
          break;
        }
      } else if (has(kUser)) {
        if (One(2)) {
          i = Add(make(GDEFSTOR_NESTED_REVERSE, "author", {kPost}));
          made = true;
        } else if (One(2)) {
          MNode m = make(GDEFSTOR_NESTED_LINK, "", {kPost});
          m.near = "c1";
          m.far = "c0";
          i = Add(m);
          made = true;
        }
      } else if (has(kTag) && One(2)) {
        i = Add(make(GDEFSTOR_NESTED_REVERSE, "tags", {kPost}));
        made = true;
      }
      if (!made && !has(kTag) && One(6)) {
        i = Add(make(GDEFSTOR_NESTED_MATCH, "principal", {kUser}));
        made = true;
      }
      if (made) {
        const MNode & m = nodes[i];
        bool list = m.kind == GDEFSTOR_NESTED_ITEMS ||
                    m.kind == GDEFSTOR_NESTED_REVERSE ||
                    m.kind == GDEFSTOR_NESTED_LINK;
        Grow(i, list ? m.listed : listable);
      }
    }
  }

  void Make() {
    MNode base;
    base.types = {Pick<std::string>({kPost, kPost, kPost, kUser, kTag})};
    Add(base);
    Grow(0, true);
    for (size_t i = 0; i < nodes.size(); i++) {
      bool record = nodes[i].kind != GDEFSTOR_NESTED_ITEMS;
      bool list = i == 0 || nodes[i].listed;
      if (One(i == 0 ? 3 : 6)) {
        nodes[i].hasRequire = true;
        t.nodes[i].require = Pred(i, &nodes[i].require);
      }
      if (i != 0 && list && One(4)) {
        nodes[i].hasTrim = true;
        t.nodes[i].trim = Pred(i, &nodes[i].trim);
      }
      if (list) {
        std::vector<std::pair<GDEFSTOR_QueryOperand, bool>> keys;
        for (int k = 0; k < 2; k++) {
          /* Keys read the node itself or single nodes under it. */
          std::vector<size_t> at = {i};
          for (size_t j = i + 1; j < nodes.size(); j++) {
            bool single = nodes[j].kind == GDEFSTOR_NESTED_FOLLOW ||
                          nodes[j].kind == GDEFSTOR_NESTED_MATCH;
            if (single &&
                std::find(at.begin(), at.end(), nodes[j].parent) != at.end()) {
              at.push_back(j);
            }
          }
          if (One(3)) {
            size_t node = Pick(at);
            std::string path = Pick(Paths(node));
            bool desc = One(2);
            nodes[i].sorts.push_back({{node, path}, desc});
            keys.push_back({Operand(node, path), desc});
          }
        }
        if (!keys.empty()) {
          t.Sort(i, keys);
        }
        if (i != 0 && One(3)) {
          nodes[i].cap = 1 + N(2);
          t.nodes[i].cap = nodes[i].cap;
        }
      }
      /* Columns: on this node, when its rows can show it. */
      size_t home = i;
      while (home != 0 && (nodes[home].kind == GDEFSTOR_NESTED_FOLLOW ||
                              nodes[home].kind == GDEFSTOR_NESTED_MATCH)) {
        home = nodes[home].parent;
      }
      if (home != 0 && !nodes[home].listed) {
        continue;
      }
      int count = 1 + N(3);
      for (int k = 0; k < count; k++) {
        MCol c;
        c.node = i;
        if (record && One(5)) {
          std::vector<const GDEFSTOR_QueryNode *> preds;
          for (const std::string & type : nodes[i].types) {
            const GDEFSTOR_QueryNode * p = Where(type);
            c.tests[type] = p;
            preds.push_back(p);
          }
          t.Test(i, preds);
        } else {
          c.path = Pick(Paths(i));
          t.Col(Operand(i, c.path));
        }
        cols.push_back(c);
      }
    }
  }
};

class ModelNestedSweep : public ModelNested {
 protected:
  std::vector<MRec> recs;

  void Data(std::mt19937 & rng) {
    auto n = [&](int k) {
      return static_cast<int>(rng() % static_cast<uint32_t>(k));
    };
    auto word = [&](std::vector<const char *> v) {
      return std::string(v[n(static_cast<int>(v.size()))]);
    };
    recs.clear();
    std::vector<std::string> users, tags, pages, posts;
    auto ids = [&](std::vector<std::string> & v, const char * type, int count) {
      for (int i = 0; i < count; i++) {
        std::string id = type + std::to_string(i);
        std::replace(id.begin(), id.end(), '.', '-'); /* no dot in an id */
        v.push_back(id);
        MRec r;
        r.type = type;
        r.id = v.back();
        r.creator = word({"pr1", "pr2", "pr1", ""});
        r.saved = n(10) != 0;
        r.published = r.saved && n(2) == 0;
        r.deleted = r.saved && n(8) == 0;
        recs.push_back(r);
      }
    };
    std::vector<std::string> cos, members;
    ids(users, kUser, 1 + n(3));
    ids(tags, kTag, 1 + n(4));
    ids(pages, kPage, n(2));
    ids(posts, kPost, 2 + n(5));
    ids(cos, kCo, n(7));
    ids(members, kMember, n(4));
    /* Creation order, which is the tiebreak, is not id order. */
    std::shuffle(recs.begin(), recs.end(), rng);
    auto any = [&](const std::vector<std::string> & v) {
      return v.empty() ? std::string() : v[n(static_cast<int>(v.size()))];
    };
    for (MRec & r : recs) {
      if (!r.saved) {
        continue;
      }
      if (r.type == kUser) {
        r.text["name"] = word({"ann", "bob", "ann"});
        if (n(2) == 0) {
          r.text["principal"] = word({"pr1", "pr2"});
        }
      } else if (r.type == kTag) {
        r.text["label"] = word({"a", "b", "c"});
        if (n(2) == 0) {
          r.fr["label"] = word({"a", "b", "c"});
        }
      } else if (r.type == kPage) {
        r.text["title"] = word({"a", "b"});
      } else if (r.type == kPost) {
        if (n(6) != 0) {
          r.text["title"] = word({"a", "b", "c"});
          if (n(3) == 0) {
            r.fr["title"] = word({"a", "b", "c"});
          }
        }
        if (n(4) != 0) {
          r.date = n(3);
        }
        if (n(4) != 0) {
          r.text["author"] = any(users);
        }
        if (n(2) == 0) {
          std::string to = n(3) == 0 ? any(pages) : any(posts);
          if (!to.empty()) {
            r.text["about"] = to;
          }
        }
        if (n(3) == 0) {
          r.text["teaser"] = word({"a", "b"});
        }
        for (int i = n(4); i > 0; i--) {
          r.tags.push_back(any(tags));
        }
        for (int i = n(3); i > 0; i--) {
          r.group.push_back(word({"a", "b"}));
        }
        for (int i = n(3); i > 0; i--) {
          r.steps.push_back(word({"x", "y", "z"}));
        }
        r.hasStepsFr = n(3) == 0;
        if (r.hasStepsFr) {
          for (int i = n(3); i > 0; i--) {
            r.stepsFr.push_back(word({"x", "y", "z"}));
          }
        }
      } else if (r.type == kCo) {
        std::string c0 = any(posts), c1 = any(users);
        r.text["c0"] = c0;
        r.text["c1"] = c1;
      } else {
        r.text["c0"] = word({"pr1", "pr2"});
        if (n(2) == 0) {
          r.text["c1"] = word({"a", "b"});
        }
      }
    }
  }

  static Node Trees(const MRec & r, bool fr) {
    Node node;
    const std::map<std::string, std::string> & text = fr ? r.fr : r.text;
    for (const auto & f : text) {
      bool ref = f.first == "author" || f.first == "about" ||
                 (r.type == kCo && (f.first == "c0" || f.first == "c1"));
      node.Set(f.first.c_str(), ref ? Ref(f.second.c_str())
                                    : Text(f.second.c_str()));
    }
    for (const std::string & s : fr ? r.stepsFr : r.steps) {
      node.Add("steps").Set("text", Text(s.c_str()));
    }
    if (!fr) {
      if (r.date >= 0) {
        node.Set("date", Integer(r.date));
      }
      for (const std::string & s : r.tags) {
        node.Add("tags", One(Ref(s.c_str())));
      }
      for (const std::string & s : r.group) {
        node.Add("group", One(Text(s.c_str())));
      }
    }
    return node;
  }

  void Write() {
    for (const MRec & r : recs) {
      ASSERT_EQ(GDEFSTOR_OK,
          Create(r.type.c_str(), r.id, r.creator.c_str()));
    }
    for (const MRec & r : recs) {
      if (!r.saved) {
        continue;
      }
      Node en = Trees(r, false);
      if (r.fr.empty() && !r.hasStepsFr) {
        GDEFSTOR_Tree * tree = Build(en);
        ASSERT_EQ(GDEFSTOR_OK, Save(r.id, 0, tree)) << r.id;
        gdefstor_tree_free(tree);
      } else {
        Node other = Trees(r, true);
        std::vector<GDEFSTOR_Tree *> trees = {Build(en), Build(other)};
        if (r.hasStepsFr) {
          ASSERT_EQ(GDEFSTOR_OK,
              gdefstor_tree_set_list(trees[1], 0, "steps", 5));
        }
        GDEFSTOR_LanguageTree lt[2];
        std::memset(lt, 0, sizeof lt);
        for (int i = 0; i < 2; i++) {
          lt[i].size = sizeof lt[i];
          lt[i].language = i == 0 ? "en" : "fr";
          lt[i].language_len = 2;
          lt[i].tree = trees[i];
        }
        lt[0].is_source = 1;
        GDEFSTOR_RevisionMeta m = Meta();
        ASSERT_EQ(GDEFSTOR_OK, InWrite([&](GDEFSTOR_Write * w) {
          return gdefstor_entity_save_languages(w, r.id.data(), r.id.size(),
              0, &m, lt, 2, nullptr);
        })) << r.id;
        for (GDEFSTOR_Tree * tree : trees) {
          gdefstor_tree_free(tree);
        }
      }
    }
    for (const MRec & r : recs) {
      if (r.published || r.deleted) {
        State(r.id, r.published, r.deleted);
      }
    }
  }

  /* A method, so that a backend can run the sweep again in another state. */
  void RunSweep() {
  Reached reached;
  int failures = 0;
  for (uint32_t seed = 1; seed <= 120 && failures == 0; seed++) {
    if (seed > 1) {
      ModelNested::TearDown();
      ModelNested::SetUp();
    }
    std::mt19937 rng(seed);
    Data(rng);
    Write();
    ASSERT_FALSE(HasFatalFailure()) << "seed " << seed;
    for (uint32_t k = 0; k < 10; k++) {
      SCOPED_TRACE("seed " + std::to_string(seed) + " tree " +
                   std::to_string(k));
      Maker make(seed * 100 + k);
      make.t.lang = make.One(2) ? "fr" : "en";
      make.Make();
      Model model;
      model.store = store;
      model.lang = make.t.lang;
      model.recs = &recs;
      model.nodes = &make.nodes;
      model.cols = &make.cols;
      model.reached = &reached;
      make.t.offset = make.One(4) ? make.N(3) : 0;
      make.t.limit = make.One(4) ? 1 + make.N(3) : 0;
      int64_t total = 0;
      std::vector<std::string> want =
          model.Rows(make.t.offset, make.t.limit, &total);
      Out got = Fetch(store, make.t);
      /* A backend that compiles a statement bounds its length, which a few of
       * the widest trees pass. Only as many as it says: the sweep compares
       * the rest. */
      if (got.rc == GDEFSTOR_ERR_LIMIT) {
        reached.limited++;
        ASSERT_LE(reached.limited, kNestedSweepLimited);
        continue;
      }
      ASSERT_EQ(GDEFSTOR_OK, got.rc);
      EXPECT_EQ(total, got.total);
      EXPECT_EQ(want, got.rows);
      reached.rows += static_cast<int>(want.size());
      if (want.size() > 1 && make.One(5)) {
        make.t.budget = want.size() - 1;
        EXPECT_EQ(GDEFSTOR_ERR_BUDGET, Fetch(store, make.t).rc);
        make.t.budget = want.size();
        EXPECT_EQ(want, Fetch(store, make.t).rows);
        reached.over++;
      }
      if (::testing::Test::HasFailure()) {
        failures++;
        break;
      }
    }
  }
  EXPECT_GT(reached.hidden, 0);
  EXPECT_GT(reached.emptyArm, 0);
  EXPECT_GT(reached.equalArm, 0);
  EXPECT_GT(reached.emptied, 0);
  EXPECT_GT(reached.capped, 0);
  EXPECT_GT(reached.ties, 0);
  EXPECT_GT(reached.over, 0);
  EXPECT_GT(reached.rows, 1000);
  }
};

TEST_F(ModelNestedSweep, SeededQueriesAgreeWithAModel) {
  RunSweep();
}
