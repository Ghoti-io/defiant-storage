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
 * The target types of reference fields (model.h): what a declaration takes,
 * and that no commit leaves a record that is not deleted with a value outside
 * its field's list. Included by model.inc after snapshot.inc.
 */

const char * const kPost = "site.post";
const char * const kPageType = "site.page";
const char * const kTagType = "site.tag";

using TargetList = std::vector<std::string>;

inline Field To(Field f, TargetList targets) {
  f.targets = std::move(targets);
  return f;
}

/* related: a post or a page; every other reference field one type. */
inline std::vector<Field> PostType(
    const TargetList & related = {"site.post", "site.page"}) {
  return {F("title", GDEFSTOR_FIELD_TEXT),
      To(F("related", GDEFSTOR_FIELD_REFERENCE), related),
      To(F("tags", GDEFSTOR_FIELD_REFERENCE, GDEFSTOR_FIELD_MULTIPLE),
          {kTagType}),
      To(F("local", GDEFSTOR_FIELD_REFERENCE, GDEFSTOR_FIELD_TRANSLATABLE),
          {kPageType}),
      To(F("more", GDEFSTOR_FIELD_REFERENCE,
             GDEFSTOR_FIELD_MULTIPLE | GDEFSTOR_FIELD_PER_LANGUAGE),
          {kTagType}),
      G("parts", GDEFSTOR_FIELD_MULTIPLE,
          {To(F("of", GDEFSTOR_FIELD_REFERENCE), {kTagType})})};
}

inline Node Related(const char * id) {
  Node n;
  n.Set("title", Text("t")).Set("related", Ref(id));
  return n;
}

class ModelTargets : public ModelLanguage {
 protected:
  void SetUp() override {
    ModelLanguage::SetUp();
    ASSERT_EQ(GDEFSTOR_OK, Declare(kPageType, {F("title",
        GDEFSTOR_FIELD_TEXT)}));
    ASSERT_EQ(GDEFSTOR_OK, Declare(kTagType, {F("title",
        GDEFSTOR_FIELD_TEXT)}));
    ASSERT_EQ(GDEFSTOR_OK, Declare(kPost, PostType()));
    ASSERT_EQ(GDEFSTOR_OK, Create(kPageType, "g1"));
    ASSERT_EQ(GDEFSTOR_OK, Create(kTagType, "t1a"));
  }

  static GDEFSTOR_Result SaveIn(GDEFSTOR_Write * w, const char * pid,
      uint64_t base, const Node & n) {
    GDEFSTOR_Tree * t = Build(n);
    GDEFSTOR_RevisionMeta m = Meta();
    uint64_t rev = 0;
    GDEFSTOR_Result rc = gdefstor_entity_save(w, pid, std::strlen(pid), base,
        &m, kLang, kLangLen, t, &rev);
    gdefstor_tree_free(t);
    return rc;
  }

  static GDEFSTOR_Result CreateIn(GDEFSTOR_Write * w, const char * type,
      const char * pid) {
    return gdefstor_entity_create(w, type, std::strlen(type), pid,
        std::strlen(pid), "u1", 2, 500, nullptr);
  }

  /* Save @p n over the head of @p pid. */
  GDEFSTOR_Result Put(const char * pid, const Node & n) {
    uint64_t head = Head(pid);
    return InWrite([&](GDEFSTOR_Write * w) {
      return SaveIn(w, pid, head, n);
    });
  }

  /* A post @p pid holding @p n, as revision 1. */
  void Post(const char * pid, const Node & n) {
    ASSERT_EQ(GDEFSTOR_OK, Create(kPost, pid));
    ASSERT_EQ(GDEFSTOR_OK, Put(pid, n)) << pid;
  }

  static GDEFSTOR_Result StateIn(GDEFSTOR_Write * w, const char * pid,
      int published, int deleted) {
    return gdefstor_entity_set_state(w, pid, std::strlen(pid), published,
        deleted, "u1", 2, 9000, nullptr);
  }

  GDEFSTOR_Result State(const char * pid, int published, int deleted) {
    return InWrite([&](GDEFSTOR_Write * w) {
      return StateIn(w, pid, published, deleted);
    });
  }

  /* A draft of @p pid whose root holds @p fields (JSON members). */
  static GDEFSTOR_Result DraftIn(GDEFSTOR_Write * w, const char * type,
      const char * pid, uint64_t base, const std::string & fields,
      const char * lang = kLang) {
    std::string json =
        "{\"format\":\"defiant-tree/1\",\"root\":{" + fields + "}}";
    return DraftPut(w, type, type == nullptr ? 0 : std::strlen(type), pid,
        std::strlen(pid), base,
        reinterpret_cast<const uint8_t *>(json.data()), json.size(), lang);
  }

  GDEFSTOR_Result Draft(const char * type, const char * pid, uint64_t base,
      const std::string & fields, const char * lang = kLang) {
    return InWrite([&](GDEFSTOR_Write * w) {
      return DraftIn(w, type, pid, base, fields, lang);
    });
  }

  GDEFSTOR_Result DropDraft(const char * pid) {
    return InWrite([&](GDEFSTOR_Write * w) {
      return gdefstor_draft_delete(w, pid, std::strlen(pid));
    });
  }

  /* Commit @p body's write, or give the check's reason in @p why. */
  GDEFSTOR_Result Checked(
      const std::function<GDEFSTOR_Result(GDEFSTOR_Write *)> & body,
      std::string * why) {
    GDEFSTOR_Write * w = nullptr;
    char reason[256] = "unset";
    EXPECT_EQ(GDEFSTOR_OK,
        gdefstor_write_begin(store, kTenant, 2, nullptr, &w));
    EXPECT_EQ(GDEFSTOR_OK, body(w));
    GDEFSTOR_Result checked = gdefstor_write_check(w, reason, sizeof reason);
    GDEFSTOR_Result rc = gdefstor_write_commit(w);
    EXPECT_EQ(checked, rc);
    *why = reason;
    return rc;
  }

  GDEFSTOR_Result Redeclare(const std::vector<Field> & fields) {
    return Declare(kPost, fields);
  }

  /* The targets of the field at @p path, as last committed. */
  TargetList TargetsOf(const char * path, const char * type = kPost) {
    TargetList out;
    GDEFSTOR_Type * t = nullptr;
    size_t at = 0;
    GDEFSTOR_FieldInfo info;
    std::memset(&info, 0, sizeof info);
    info.size = sizeof info;
    EXPECT_EQ(GDEFSTOR_OK, gdefstor_type_get(store, kTenant, 2, type,
        std::strlen(type), &t));
    EXPECT_EQ(GDEFSTOR_OK, gdefstor_type_find(t, path, std::strlen(path),
        &at));
    EXPECT_EQ(GDEFSTOR_OK, gdefstor_type_field(t, at, &info));
    for (size_t i = 0; i < info.target_count; i++) {
      const char * s = nullptr;
      size_t n = 0;
      EXPECT_EQ(GDEFSTOR_OK, gdefstor_type_field_target(t, at, i, &s, &n));
      out.push_back(std::string(s, n));
    }
    const char * s = nullptr;
    size_t n = 0;
    EXPECT_EQ(GDEFSTOR_ERR_INVALID, gdefstor_type_field_target(t, at,
        info.target_count, &s, &n));
    gdefstor_type_free(t);
    return out;
  }
};

const TargetList kBoth = {"site.page", "site.post"};

TEST_F(ModelTargets, ADeclarationKeepsItsTargetsInByteOrder) {
  EXPECT_EQ(kBoth, TargetsOf("related"));
  EXPECT_EQ(TargetList{kTagType}, TargetsOf("parts.of"));
  EXPECT_EQ(TargetList{}, TargetsOf("title"));
}

TEST_F(ModelTargets, ATargetListIsOnlyForAFieldThatHoldsRecords) {
  auto declare = [&](const std::vector<Field> & fields) {
    return Declare("site.other", fields);
  };
  Field ref = F("r", GDEFSTOR_FIELD_REFERENCE);
  EXPECT_EQ(GDEFSTOR_ERR_INVALID,
      declare({To(ref, {"site.tag", "site.tag"})}));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, declare({To(ref, {"notaname"})}));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID,
      declare({To(F("r", GDEFSTOR_FIELD_TEXT), {kTagType})}));
  TargetList many;
  for (int i = 0; i < GDEFSTOR_FIELD_MAX_TARGETS; i++) {
    many.push_back("site.t" + std::to_string(i));
  }
  /* Eight, none of them declared, are accepted. */
  EXPECT_EQ(GDEFSTOR_OK, Declare("site.eight", {To(ref, many)}));
  many.push_back("site.t8");
  EXPECT_EQ(GDEFSTOR_ERR_LIMIT, declare({To(ref, many)}));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID,
      declare({To(F("r", GDEFSTOR_FIELD_REFERENCE, GDEFSTOR_FIELD_PERSONAL),
          {kTagType})}));
  Field secret = F("secret", GDEFSTOR_FIELD_TEXT, GDEFSTOR_FIELD_PERSONAL);
  secret.subject = "r";
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, declare({To(ref, {kTagType}), secret}));
  /* Retired, the personal field still names its subject. */
  ASSERT_EQ(GDEFSTOR_OK, declare({ref, secret}));
  EXPECT_EQ(GDEFSTOR_OK, declare({ref}));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, declare({To(ref, {kTagType})}));
}

TEST_F(ModelTargets, AValueIsARecordOfAListedType) {
  Node ok;
  ok.Set("title", Text("t")).Set("related", Ref("g1"));
  ok.Add("tags", One(Ref("t1a")));
  Post("p1", ok);
  EXPECT_EQ(GDEFSTOR_OK, Put("p1", Related("p1"))); /* itself */

  GDEFSTOR_Write * w = nullptr;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_write_begin(store, "t2", 2, nullptr, &w));
  SpecHolder h(kTagType, {F("title", GDEFSTOR_FIELD_TEXT)});
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_type_declare(w, &h.spec));
  ASSERT_EQ(GDEFSTOR_OK, CreateIn(w, kTagType, "far"));
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_write_commit(w));

  std::string before = Dump(GDEFSTOR_MODEL_TRUTH);
  std::vector<std::string> texts;
  /* A page where a tag is wanted, an id of nothing, another tenant's tag. */
  for (const char * bad : {"g1", "nothing", "far"}) {
    Node n = Related("g1");
    n.Add("tags", One(Ref(bad)));
    std::string why;
    EXPECT_EQ(GDEFSTOR_ERR_INVALID, Checked([&](GDEFSTOR_Write * wr) {
      GDEFSTOR_Result rc = CreateIn(wr, kPost, "p2");
      return rc != GDEFSTOR_OK ? rc : SaveIn(wr, "p2", 0, n);
    }, &why)) << bad;
    texts.push_back(why);
  }
  EXPECT_EQ(before, Dump(GDEFSTOR_MODEL_TRUTH));
  EXPECT_NE(std::string::npos, texts[0].find("tags")) << texts[0];
  EXPECT_EQ(texts[0], texts[1]);
  EXPECT_EQ(texts[0], texts[2]);
}

TEST_F(ModelTargets, TheOrderInsideAWriteDoesNotMatter) {
  EXPECT_EQ(GDEFSTOR_OK, InWrite([&](GDEFSTOR_Write * w) {
    Node n = Related("p1");
    n.Add("tags", One(Ref("new")));
    GDEFSTOR_Result rc = CreateIn(w, kPost, "p1");
    if (rc == GDEFSTOR_OK) {
      rc = SaveIn(w, "p1", 0, n);
    }
    return rc != GDEFSTOR_OK ? rc : CreateIn(w, kTagType, "new");
  }));
}

TEST_F(ModelTargets, AReservedUnpublishedOrDeletedTargetIsAccepted) {
  ASSERT_EQ(GDEFSTOR_OK, Draft(kPageType, "reserved", 0, "\"title\":\"x\""));
  ASSERT_EQ(GDEFSTOR_OK, Create(kPageType, "gone"));
  ASSERT_EQ(GDEFSTOR_OK, State("gone", 0, 1));
  Post("p1", Related("reserved"));
  Post("p2", Related("g1")); /* never published */
  Post("p3", Related("gone"));
  /* Deleting a target neither fails nor stops the referrer's next save. */
  ASSERT_EQ(GDEFSTOR_OK, State("g1", 0, 1));
  Node n = Related("g1");
  n.Set("title", Text("again"));
  EXPECT_EQ(GDEFSTOR_OK, Put("p2", n));
}

TEST_F(ModelTargets, EveryLanguageAndItemIsHeld) {
  Post("p1", Related("g1"));
  std::string before = Dump(GDEFSTOR_MODEL_TRUTH);
  Node en = Related("g1");
  Node local;
  local.Set("local", Ref("t1a"));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID,
      SaveLangs("p1", 1, {{"en", &en}, {"fr", &local}}));
  Node more;
  more.Add("more", One(Ref("g1")));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID,
      SaveLangs("p1", 1, {{"en", &en}, {"fr", &more}}));
  Node part = Related("g1");
  part.Add("parts").Set("of", Ref("g1"));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, Put("p1", part));
  EXPECT_EQ(before, Dump(GDEFSTOR_MODEL_TRUTH));
}

TEST_F(ModelTargets, ADraftIsHeldWhenItIsPut) {
  Post("p1", Related("g1"));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID,
      Draft(nullptr, "p1", 1, "\"tags\":[\"g1\"]"));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID,
      Draft(nullptr, "p1", 1, "\"tags\":[{\"@id\":0,\"@v\":\"g1\"}]"));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID,
      Draft(nullptr, "p1", 1, "\"parts\":[{\"of\":\"g1\"}]"));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID,
      Draft(nullptr, "p1", 1, "\"local\":\"nothing\"", "fr"));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID,
      Draft(kPost, "never", 0, "\"related\":\"t1a\""));
  /* A field that is not a reference holds what it likes. */
  EXPECT_EQ(GDEFSTOR_OK, Draft(nullptr, "p1", 1, "\"title\":\"nothing\""));
  EXPECT_EQ(GDEFSTOR_OK,
      Draft(nullptr, "p1", 1, "\"tags\":[\"t1a\"],\"related\":\"p1\""));
}

TEST_F(ModelTargets, ARevertOrARestoreCannotBringBackADroppedType) {
  Post("p1", Related("g1")); /* revision 1: a page */
  ASSERT_EQ(GDEFSTOR_OK, Put("p1", Related("p1")));
  Post("p2", Related("g1"));
  ASSERT_EQ(GDEFSTOR_OK, State("p2", 0, 1));
  /* Only history and a deleted record hold a page: the list narrows. */
  ASSERT_EQ(GDEFSTOR_OK, Redeclare(PostType({kPost})));
  EXPECT_EQ(TargetList{kPost}, TargetsOf("related"));

  EXPECT_EQ(GDEFSTOR_ERR_INVALID, Revert("p1", 2, 1));
  EXPECT_EQ(2u, Head("p1"));

  std::string before = Dump(GDEFSTOR_MODEL_TRUTH);
  Node same = Related("g1");
  same.Set("title", Text("renamed"));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, InWrite([&](GDEFSTOR_Write * w) {
    GDEFSTOR_Result rc = StateIn(w, "p2", 0, 0);
    return rc != GDEFSTOR_OK ? rc : SaveIn(w, "p2", 1, same);
  }));
  /* Publishing it is restoring it. */
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, State("p2", 1, 0));
  EXPECT_EQ(before, Dump(GDEFSTOR_MODEL_TRUTH));
  EXPECT_EQ(GDEFSTOR_OK, InWrite([&](GDEFSTOR_Write * w) {
    GDEFSTOR_Result rc = StateIn(w, "p2", 0, 0);
    return rc != GDEFSTOR_OK ? rc : SaveIn(w, "p2", 1, Related("p2"));
  }));
}

TEST_F(ModelTargets, ANarrowingIsRefusedWhileAValueStillPointsOutside) {
  SpecHolder narrow(kPost, PostType({kPost}));
  auto declare = [&](GDEFSTOR_Write * w) {
    return gdefstor_type_declare(w, &narrow.spec);
  };
  auto refused = [&](const char * what) {
    std::string before = Dump(GDEFSTOR_MODEL_TRUTH);
    std::string why;
    EXPECT_EQ(GDEFSTOR_ERR_INVALID, Checked(declare, &why)) << what;
    EXPECT_NE(std::string::npos, why.find("related")) << why;
    EXPECT_NE(std::string::npos, why.find(kPageType)) << why;
    EXPECT_EQ(before, Dump(GDEFSTOR_MODEL_TRUTH)) << what;
    EXPECT_EQ(kBoth, TargetsOf("related")) << what;
  };
  Post("p1", Related("g1"));
  refused("a current value");
  /* Unpublishing the holder in the same write does not fix it. */
  ASSERT_EQ(GDEFSTOR_OK, State("p1", 1, 0));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, InWrite([&](GDEFSTOR_Write * w) {
    GDEFSTOR_Result rc = declare(w);
    return rc != GDEFSTOR_OK ? rc : StateIn(w, "p1", 0, 0);
  }));
  ASSERT_EQ(GDEFSTOR_OK, Put("p1", Related("p1")));
  ASSERT_EQ(GDEFSTOR_OK, Draft(nullptr, "p1", 2, "\"related\":\"g1\""));
  refused("only a draft");
  ASSERT_EQ(GDEFSTOR_OK, DropDraft("p1"));
  ASSERT_EQ(GDEFSTOR_OK, Draft(kPost, "fresh", 0, "\"related\":\"g1\""));
  refused("a draft of a reservation");
  ASSERT_EQ(GDEFSTOR_OK, DropDraft("fresh"));

  /* The same write repoints the holder, the call after the declaration. */
  ASSERT_EQ(GDEFSTOR_OK, Put("p1", Related("g1")));
  EXPECT_EQ(GDEFSTOR_OK, InWrite([&](GDEFSTOR_Write * w) {
    GDEFSTOR_Result rc = declare(w);
    return rc != GDEFSTOR_OK ? rc : SaveIn(w, "p1", 3, Related("p1"));
  }));
  EXPECT_EQ(TargetList{kPost}, TargetsOf("related"));
  /* Widening is always allowed. */
  EXPECT_EQ(GDEFSTOR_OK, Redeclare(PostType({kPost, kPageType, kTagType})));
}

TEST_F(ModelTargets, ATranslationBlocksANarrowing) {
  Post("p1", Related("g1"));
  Node en = Related("g1");
  Node fr;
  fr.Set("local", Ref("g1"));
  ASSERT_EQ(GDEFSTOR_OK, SaveLangs("p1", 1, {{"en", &en}, {"fr", &fr}}));
  std::vector<Field> fields = PostType();
  fields[3].targets = {kTagType};
  std::string why;
  SpecHolder h(kPost, fields);
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, Checked([&](GDEFSTOR_Write * w) {
    return gdefstor_type_declare(w, &h.spec);
  }, &why));
  EXPECT_NE(std::string::npos, why.find("local")) << why;
}

TEST_F(ModelTargets, AnOpaqueOrRetiredFieldIsCheckedWhenItGetsTargets) {
  std::vector<Field> opaque = PostType(TargetList{});
  ASSERT_EQ(GDEFSTOR_OK, Redeclare(opaque));
  Post("p1", Related("anything"));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, Redeclare(PostType()));
  ASSERT_EQ(GDEFSTOR_OK, Put("p1", Related("g1")));
  ASSERT_EQ(GDEFSTOR_OK, Redeclare(PostType()));

  /* Retired, the field is not checked: the reservation it holds may go. */
  ASSERT_EQ(GDEFSTOR_OK, Draft(kPageType, "res", 0, "\"title\":\"x\""));
  ASSERT_EQ(GDEFSTOR_OK, Put("p1", Related("res")));
  std::vector<Field> without = PostType();
  without.erase(without.begin() + 1);
  ASSERT_EQ(GDEFSTOR_OK, Redeclare(without));
  ASSERT_EQ(GDEFSTOR_OK, DropDraft("res"));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, Redeclare(PostType()));
}

TEST_F(ModelTargets, AReservationHeldElsewhereStaysWhileItFits) {
  ASSERT_EQ(GDEFSTOR_OK, Draft(kPageType, "res", 0, "\"title\":\"x\""));
  Post("p1", Related("res"));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, DropDraft("res"));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID,
      Draft(kTagType, "res", 0, "\"title\":\"x\""));
  EXPECT_EQ(GDEFSTOR_OK, Draft(kPost, "res", 0, "\"title\":\"x\""));
  /* Held by the draft of a reservation alone, too. */
  ASSERT_EQ(GDEFSTOR_OK, Put("p1", Related("g1")));
  ASSERT_EQ(GDEFSTOR_OK, Draft(kPost, "other", 0, "\"related\":\"res\""));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, DropDraft("res"));
  /* Gone together with what held it. */
  EXPECT_EQ(GDEFSTOR_OK, InWrite([&](GDEFSTOR_Write * w) {
    GDEFSTOR_Result rc = gdefstor_draft_delete(w, "res", 3);
    return rc != GDEFSTOR_OK ? rc : gdefstor_draft_delete(w, "other", 5);
  }));
}

TEST_F(ModelTargets, AWriteReadsItsOwnDeclaration) {
  SpecHolder h("site.fresh", {F("title", GDEFSTOR_FIELD_TEXT)});
  GDEFSTOR_Write * w = nullptr;
  GDEFSTOR_Type * t = nullptr;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_write_begin(store, kTenant, 2, nullptr, &w));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID,
      gdefstor_write_type_get(w, "site.fresh", 10, &t));
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_type_declare(w, &h.spec));
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_write_type_get(w, "site.fresh", 10, &t));
  EXPECT_EQ(1u, gdefstor_type_field_count(t));
  gdefstor_type_free(t);
  gdefstor_write_abort(w);
}

/* A snapshot is held to the same rule: one whose values do not fit its own
 * declaration is refused, with the field named. */
TEST_F(ModelTargets, ASnapshotWithAValueOutsideItsListIsNotImported) {
  GDEFSTOR_Store * copy = nullptr;
  ASSERT_EQ(GDEFSTOR_OK, ModelOpen(&copy, nullptr));
  Post("p1", Related("g1"));
  ASSERT_EQ(GDEFSTOR_OK, Draft(nullptr, "p1", 1, "\"related\":\"g1\""));
  auto members = ZipMembers(snapshot_fixture::Export(store, kTenant));
  const std::string from = "\"targets\":[\"site.page\",\"site.post\"]";
  auto bad = members;
  bool changed = false;
  for (auto & m : bad) {
    size_t at = m.second.find(from);
    if (at != std::string::npos) {
      m.second.replace(at, from.size(), "\"targets\":[\"site.post\"]");
      changed = true;
    }
  }
  ASSERT_TRUE(changed);
  std::string why;
  EXPECT_EQ(GDEFSTOR_ERR_CORRUPT,
      snapshot_fixture::Import(copy, kTenant, ZipOf(bad), &why));
  EXPECT_NE(std::string::npos, why.find("related")) << why;
  EXPECT_EQ("", snapshot_fixture::Dump(copy, kTenant, GDEFSTOR_MODEL_TRUTH));
  EXPECT_EQ(GDEFSTOR_OK,
      snapshot_fixture::Import(copy, kTenant, ZipOf(members), &why))
      << why;
  ModelClose(copy);
}
