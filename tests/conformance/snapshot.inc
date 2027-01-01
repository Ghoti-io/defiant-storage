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
 * The logical snapshot of the entity port's truth (story S6a3; snapshot.h,
 * AD-23): export a tenant, import it into an empty tenant of a second store
 * of the same backend, and require the truth back exactly. Included by
 * model.inc inside its namespace; the cross-backend round trips (memory,
 * SQLite, Postgres) use snapshot_fixture.inc from the backends' own tests.
 */

/* model.inc includes the archive headers and snapshot_fixture.inc before
 * its namespace. */

/* A snapshot's members, by name, in the order the archive holds them. */
inline std::vector<std::pair<std::string, std::string>> ZipMembers(
    const std::string & zip) {
  std::vector<std::pair<std::string, std::string>> out;
  GARC_Stream * st = nullptr;
  GARC_Archive * ar = nullptr;
  GARC_Limits lim;
  garc_limits_default(&lim);
  if (garc_stream_create_memory(zip.data(), zip.size(), &st) != GARC_OK) {
    ADD_FAILURE() << "not a zip";
    return out;
  }
  if (garc_open(st, &lim, &ar) != GARC_OK) {
    garc_stream_destroy(st);
    ADD_FAILURE() << "not a zip";
    return out;
  }
  for (;;) {
    const GARC_Member * m = nullptr;
    if (garc_next(ar, &m) != GARC_OK) {
      break;
    }
    std::string body(static_cast<size_t>(m->size), '\0');
    size_t got_total = 0;
    while (got_total < body.size()) {
      size_t got = 0;
      if (garc_read_member(ar, &body[got_total], body.size() - got_total,
              &got) != GARC_OK ||
          got == 0) {
        break;
      }
      got_total += got;
    }
    out.emplace_back(std::string(m->name, m->name_length), body);
  }
  garc_close(ar);
  garc_stream_destroy(st);
  return out;
}

inline std::string ZipOf(
    const std::vector<std::pair<std::string, std::string>> & members,
    bool deflate = false) {
  GARC_Sink * sink = nullptr;
  GARC_Writer * w = nullptr;
  GARC_Writer_Options opt;
  const void * data = nullptr;
  size_t size = 0;
  std::string out;
  if (garc_sink_create_memory(&sink) != GARC_OK) {
    return out;
  }
  garc_writer_options_default(&opt);
  if (deflate) {
    opt.zip_method = GARC_ZIP_METHOD_DEFLATE;
  }
  if (garc_writer_create(sink, GARC_FORMAT_ZIP, &opt, &w) != GARC_OK) {
    garc_sink_destroy(sink);
    return out;
  }
  for (const auto & m : members) {
    GARC_Member gm;
    std::memset(&gm, 0, sizeof gm);
    gm.name = m.first.data();
    gm.name_length = m.first.size();
    gm.type = GARC_MEMBER_FILE;
    gm.size = m.second.size();
    if (garc_writer_add(w, &gm) != GARC_OK ||
        (!m.second.empty() &&
            garc_writer_write(w, m.second.data(), m.second.size()) !=
                GARC_OK)) {
      break;
    }
  }
  if (garc_writer_finish(w) == GARC_OK &&
      garc_sink_data(sink, &data, &size) == GARC_OK) {
    out.assign(static_cast<const char *>(data), size);
  }
  garc_writer_destroy(w);
  garc_sink_destroy(sink);
  return out;
}

inline size_t CountOf(const std::string & hay, const std::string & needle) {
  size_t n = 0;
  for (size_t at = hay.find(needle); at != std::string::npos;
       at = hay.find(needle, at + 1)) {
    n += 1;
  }
  return n;
}

/* A tree as its JSON, for comparing two stores' reads. */
inline std::string TreeText(GDEFSTOR_Store * s, const char * pid,
    const std::string & lang, uint64_t revision) {
  GDEFSTOR_Tree * t = nullptr;
  GDEFSTOR_Result rc = gdefstor_entity_tree(s, kTenant, 2, pid,
      std::strlen(pid), lang.data(), lang.size(), revision, &t);
  if (rc != GDEFSTOR_OK) {
    return std::string("<") + gdefstor_result_string(rc) + ">";
  }
  GDEFSTOR_Entity * e = nullptr;
  GDEFSTOR_EntityInfo info;
  std::memset(&info, 0, sizeof info);
  info.size = sizeof info;
  std::string type;
  if (gdefstor_entity_get(s, kTenant, 2, pid, std::strlen(pid), &e) ==
      GDEFSTOR_OK) {
    gdefstor_entity_info(e, &info);
    type.assign(info.type, info.type_len);
    gdefstor_entity_free(e);
  }
  GDEFSTOR_Type * ty = nullptr;
  std::string out = "<no type>";
  if (gdefstor_type_get(s, kTenant, 2, type.data(), type.size(), &ty) ==
      GDEFSTOR_OK) {
    uint8_t * json = nullptr;
    size_t len = 0;
    if (gdefstor_tree_to_json(ty, t, &json, &len) == GDEFSTOR_OK) {
      out.assign(reinterpret_cast<const char *>(json), len);
      gdefstor_bytes_free(nullptr, json);
    }
    gdefstor_type_free(ty);
  }
  gdefstor_tree_free(t);
  /* Order keys too: a tree's JSON carries ids and order, not keys. */
  return out;
}

inline std::vector<std::string> LanguagesAt(GDEFSTOR_Store * s,
    const char * pid, uint64_t revision) {
  std::vector<std::string> out;
  GDEFSTOR_Languages * l = nullptr;
  if (gdefstor_entity_languages(s, kTenant, 2, pid, std::strlen(pid), revision,
          &l) != GDEFSTOR_OK) {
    out.push_back("<failed>");
    return out;
  }
  for (size_t i = 0; i < gdefstor_languages_count(l); i++) {
    const char * p = nullptr;
    size_t n = 0;
    gdefstor_languages_get(l, i, &p, &n);
    out.emplace_back(p, n);
  }
  gdefstor_languages_free(l);
  return out;
}

inline std::string HistoryText(GDEFSTOR_Store * s, const char * pid) {
  GDEFSTOR_History * h = nullptr;
  if (gdefstor_entity_history(s, kTenant, 2, pid, std::strlen(pid), nullptr, 0,
          &h) != GDEFSTOR_OK) {
    return "<failed>";
  }
  std::ostringstream os;
  for (size_t i = 0; i < gdefstor_history_revision_count(h); i++) {
    GDEFSTOR_RevisionInfo r;
    std::memset(&r, 0, sizeof r);
    r.size = sizeof r;
    gdefstor_history_revision(h, i, &r);
    os << "r" << r.revision << " c" << r.commit_seq << " "
       << std::string(r.who, r.who_len) << " " << r.when_ms << " "
       << std::string(r.why, r.why_len) << " "
       << std::string(r.languages, r.languages_len) << "\n";
  }
  for (size_t i = 0; i < gdefstor_history_state_count(h); i++) {
    GDEFSTOR_StateInfo st;
    std::memset(&st, 0, sizeof st);
    st.size = sizeof st;
    gdefstor_history_state(h, i, &st);
    os << "s" << st.published << st.deleted << " "
       << std::string(st.actor, st.actor_len) << " " << st.when_ms << "\n";
  }
  gdefstor_history_free(h);
  return os.str();
}

inline std::string DiffText(GDEFSTOR_Store * s, const char * pid,
    uint64_t from, uint64_t to) {
  GDEFSTOR_Diff * d = nullptr;
  if (gdefstor_entity_diff(s, kTenant, 2, pid, std::strlen(pid), nullptr, 0,
          from, to, &d) != GDEFSTOR_OK) {
    return "<failed>";
  }
  std::ostringstream os;
  for (size_t i = 0; i < gdefstor_diff_count(d); i++) {
    GDEFSTOR_DiffItem it;
    std::memset(&it, 0, sizeof it);
    it.size = sizeof it;
    gdefstor_diff_item(d, i, &it);
    os << it.kind << "/" << it.what << " " << it.item << " "
       << std::string(it.field, it.field_len) << " "
       << std::string(it.language, it.language_len) << "\n";
  }
  gdefstor_diff_free(d);
  return os.str();
}

class ModelSnapshot : public ModelTest {
 public:
  GDEFSTOR_Store * copy = nullptr;

  void SetUp() override {
    ModelTest::SetUp();
    ASSERT_EQ(GDEFSTOR_OK, ModelOpen(&copy, nullptr));
  }
  void TearDown() override {
    ModelClose(copy);
    ModelTest::TearDown();
  }

  GDEFSTOR_Result InWriteOn(GDEFSTOR_Store * s,
      const std::function<GDEFSTOR_Result(GDEFSTOR_Write *)> & body) {
    return snapshot_fixture::InWrite(s, kTenant, body);
  }

  /* The fixture in `store`, exported, and imported into `copy`. */
  std::string RoundTrip(bool mac = false) {
    EXPECT_EQ(GDEFSTOR_OK, snapshot_fixture::Populate(store, kTenant, mac));
    std::string zip = snapshot_fixture::Export(store, kTenant);
    std::string why;
    EXPECT_EQ(GDEFSTOR_OK, snapshot_fixture::Import(copy, kTenant, zip, &why))
        << why;
    return zip;
  }
};

/* Every truth row comes back as it was, and the current tables a live store
 * holds are rebuilt to the same rows. */
TEST_F(ModelSnapshot, ARoundTripKeepsEveryTruthRow) {
  RoundTrip();
  std::string truth = snapshot_fixture::Dump(store, kTenant, GDEFSTOR_MODEL_TRUTH);
  EXPECT_FALSE(Lines(truth, 'I').empty());
  EXPECT_FALSE(Lines(truth, 'K').empty());
  EXPECT_FALSE(Lines(truth, 'C').empty());
  EXPECT_FALSE(Lines(truth, 'O').empty());
  EXPECT_FALSE(Lines(truth, 'D').empty());
  EXPECT_EQ(truth, snapshot_fixture::Dump(copy, kTenant, GDEFSTOR_MODEL_TRUTH));
  EXPECT_EQ(snapshot_fixture::Dump(store, kTenant, GDEFSTOR_MODEL_CURRENT),
      snapshot_fixture::Dump(copy, kTenant, GDEFSTOR_MODEL_CURRENT));
}

/* The same truth gives the same bytes: twice from one store, and once more
 * from the store it was imported into. */
TEST_F(ModelSnapshot, ExportingTheSameTruthGivesTheSameBytes) {
  std::string zip = RoundTrip();
  ASSERT_FALSE(zip.empty());
  EXPECT_EQ(zip, snapshot_fixture::Export(store, kTenant));
  EXPECT_EQ(zip, snapshot_fixture::Export(copy, kTenant));
  /* And the taken time is the one asked for. */
  int found = 0;
  int64_t taken = 0;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_snapshot_taken(copy,
      reinterpret_cast<const uint8_t *>(zip.data()), zip.size(), nullptr,
      &found, &taken));
  EXPECT_EQ(1, found);
  EXPECT_EQ(1234, taken);
}

/* Every revision of every language reads back as of itself, and the
 * history and every step's difference are unchanged. */
TEST_F(ModelSnapshot, EveryRevisionReadsBackAsOfAfterImport) {
  RoundTrip();
  const char * pids[] = {"o1", "o2", "c1", "c2"};
  size_t reads = 0;
  for (const char * pid : pids) {
    EXPECT_EQ(HistoryText(store, pid), HistoryText(copy, pid)) << pid;
    uint64_t head = 0;
    {
      GDEFSTOR_Entity * e = nullptr;
      GDEFSTOR_EntityInfo info;
      std::memset(&info, 0, sizeof info);
      info.size = sizeof info;
      ASSERT_EQ(GDEFSTOR_OK, gdefstor_entity_get(store, kTenant, 2, pid,
          std::strlen(pid), &e));
      gdefstor_entity_info(e, &info);
      head = info.revision;
      gdefstor_entity_free(e);
    }
    for (uint64_t r = 1; r <= head; r++) {
      EXPECT_EQ(DiffText(store, pid, r - 1, r), DiffText(copy, pid, r - 1, r))
          << pid << " " << r;
      for (const std::string & lang : LanguagesAt(store, pid, r)) {
        EXPECT_EQ(TreeText(store, pid, lang, r), TreeText(copy, pid, lang, r))
            << pid << " " << lang << " as of " << r;
        reads += 1;
      }
    }
  }
  EXPECT_GE(reads, 12u);
}

/* Each language's trees come back, in every revision that had them, and a
 * query bound to a language answers alike. */
TEST_F(ModelSnapshot, EveryLanguageComesBack) {
  RoundTrip();
  std::set<std::string> seen;
  const char * pids[] = {"o1", "o2", "c1"};
  for (const char * pid : pids) {
    for (uint64_t r = 0; r <= 4; r++) {
      std::vector<std::string> a = LanguagesAt(store, pid, r);
      EXPECT_EQ(a, LanguagesAt(copy, pid, r)) << pid << " as of " << r;
      for (const std::string & l : a) {
        seen.insert(l);
      }
    }
  }
  EXPECT_EQ((std::set<std::string>{"<failed>", "de", "en", "fr"}), seen);
  /* Bound to a language, a query reads that language's imported items. */
  for (const char * lang : {"en", "fr", "de"}) {
    Q q;
    const GDEFSTOR_QueryNode * w = q.Cmp(GDEFSTOR_QUERY_EQ, q.Field("number"),
        q.Values({snapshot_fixture::Txt("A-1")}));
    Answer a = Ask(store, "shop.order", w, {By(q.Field("number"))}, 0, 0, lang);
    EXPECT_EQ(GDEFSTOR_OK, a.rc) << lang;
    EXPECT_EQ(a, Ask(copy, "shop.order", w, {By(q.Field("number"))}, 0, 0,
                     lang))
        << lang;
    Answer all = Ask(copy, "shop.cust", nullptr, {By(q.Field("name"))}, 0, 0,
        lang);
    EXPECT_EQ(Ask(store, "shop.cust", nullptr, {By(q.Field("name"))}, 0, 0,
                  lang),
        all)
        << lang;
  }
  /* The French tree of o1 at revision 3, word for word. */
  EXPECT_EQ(TreeText(store, "o1", "fr", 3), TreeText(copy, "o1", "fr", 3));
  EXPECT_NE(std::string::npos, TreeText(copy, "o1", "fr", 3).find("A-1-fr"));
}

/* Records, counters and the outbox come back: the next counter value
 * continues from the exported one, outbox rows keep their sequences, leases,
 * failures and parked flags, and a stream's next append continues. */
TEST_F(ModelSnapshot, CountersContinueAndOutboxRowsKeepTheirPlace) {
  RoundTrip();
  uint64_t v = 0;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_counter_peek(copy, kTenant, 2, "core.epoch",
      10, &v));
  EXPECT_EQ(3u, v);
  ASSERT_EQ(GDEFSTOR_OK, InWriteOn(copy, [&](GDEFSTOR_Write * w) {
    return gdefstor_counter_next(w, "core.epoch", 10, &v);
  }));
  EXPECT_EQ(4u, v);
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_counter_peek(copy, kTenant, 2, "core.next",
      9, &v));
  EXPECT_EQ(1u, v);
  int found = 0;
  uint8_t * bytes = nullptr;
  size_t len = 0;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_record_get(copy, kTenant, 2, "core.name", 9,
      "x:1", 3, &found, &bytes, &len, nullptr, nullptr));
  EXPECT_EQ(1, found);
  EXPECT_EQ(std::string("\x00\xff\x10\x80", 4),
      std::string(reinterpret_cast<const char *>(bytes), len));
  gdefstor_bytes_free(nullptr, bytes);
  uint64_t parked = 0;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_model_outbox_parked(copy, kTenant, 2,
      "core.bus", 8, &parked));
  EXPECT_EQ(1u, parked);
  /* p1's lease (until 150) still holds at 140: nothing is claimed. */
  GDEFSTOR_OutboxClaim * c = nullptr;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_model_outbox_claim(copy, kTenant, 2,
      "core.bus", 8, 50, 140, 10, &c));
  EXPECT_EQ(0u, gdefstor_model_outbox_claim_count(c));
  gdefstor_model_outbox_claim_free(c);
  /* After it, p1 and p2 in sequence, p2 with its failure; never p3. */
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_model_outbox_claim(copy, kTenant, 2,
      "core.bus", 8, 50, 200, 10, &c));
  ASSERT_EQ(2u, gdefstor_model_outbox_claim_count(c));
  for (size_t i = 0; i < 2; i++) {
    GDEFSTOR_OutboxEntry e;
    std::memset(&e, 0, sizeof e);
    e.size = sizeof e;
    ASSERT_EQ(GDEFSTOR_OK, gdefstor_model_outbox_claim_entry(c, i, &e));
    EXPECT_EQ(i + 1, e.seq);
    EXPECT_EQ(i == 0 ? "p1" : "p2", std::string(e.public_id, e.public_id_len));
    EXPECT_EQ(i == 0 ? 0u : 1u, e.failures);
  }
  gdefstor_model_outbox_claim_free(c);
  uint64_t seq = 0;
  ASSERT_EQ(GDEFSTOR_OK, InWriteOn(copy, [&](GDEFSTOR_Write * w) {
    return gdefstor_model_outbox_append(w, "core.bus", 8, "p4", 2, "x/1", 3,
        nullptr, 0, &seq);
  }));
  EXPECT_EQ(4u, seq);
}

/* A snapshot holds the truth and nothing derived: as many item versions and
 * entities as the truth has, no blind row and no MAC; the import holds no
 * blind row either, and the rest of the truth is the source's. */
TEST_F(ModelSnapshot, HoldsTheTruthAndNoDerivedRow) {
  std::string zip = RoundTrip(true);
  std::string truth = snapshot_fixture::Dump(store, kTenant, GDEFSTOR_MODEL_TRUTH);
  ASSERT_FALSE(Lines(truth, 'B').empty());
  size_t items = 0;
  size_t entities = 0;
  std::string mac(reinterpret_cast<const char *>(snapshot_fixture::MacBytes()),
      GDEFSTOR_BLIND_MAC_BYTES);
  std::string mac_hex;
  for (char ch : mac) {
    static const char hex[] = "0123456789abcdef";
    mac_hex += hex[(static_cast<unsigned char>(ch) >> 4) & 0xF];
    mac_hex += hex[static_cast<unsigned char>(ch) & 0xF];
  }
  for (const auto & m : ZipMembers(zip)) {
    items += CountOf(m.second, "{\"lang\":");
    entities += CountOf(m.second, "\"last_item\":");
    EXPECT_EQ(std::string::npos, m.second.find(mac)) << m.first;
    EXPECT_EQ(std::string::npos, m.second.find(mac_hex)) << m.first;
    EXPECT_EQ(std::string::npos, m.second.find("blind")) << m.first;
  }
  EXPECT_EQ(Lines(truth, 'I').size(), items);
  EXPECT_EQ(Lines(truth, 'E').size(), entities);
  std::string back = snapshot_fixture::Dump(copy, kTenant, GDEFSTOR_MODEL_TRUTH);
  EXPECT_TRUE(Lines(back, 'B').empty());
  std::string no_blind;
  {
    std::istringstream in(truth);
    std::string line;
    while (std::getline(in, line)) {
      if (!line.empty() && line[0] != 'B') {
        no_blind += line + "\n";
      }
    }
  }
  EXPECT_EQ(no_blind, back);
  EXPECT_EQ(snapshot_fixture::Dump(store, kTenant, GDEFSTOR_MODEL_CURRENT),
      snapshot_fixture::Dump(copy, kTenant, GDEFSTOR_MODEL_CURRENT));
}

/* Only into an empty tenant: one with any entity truth at all - here, a
 * declaration alone, or the import itself - is refused in words, and keeps
 * what it had. */
TEST_F(ModelSnapshot, ImportIntoANonEmptyTenantIsRefusedInWords) {
  std::string zip = RoundTrip();
  std::string before = snapshot_fixture::Dump(copy, kTenant, GDEFSTOR_MODEL_TRUTH);
  std::string why;
  EXPECT_EQ(GDEFSTOR_ERR_INVALID,
      snapshot_fixture::Import(copy, kTenant, zip, &why));
  EXPECT_NE(std::string::npos, why.find("empty tenant")) << why;
  EXPECT_EQ(before, snapshot_fixture::Dump(copy, kTenant, GDEFSTOR_MODEL_TRUTH));
  GDEFSTOR_Store * third = nullptr;
  ASSERT_EQ(GDEFSTOR_OK, ModelOpen(&third, nullptr));
  ASSERT_EQ(GDEFSTOR_OK, snapshot_fixture::InWrite(third, kTenant,
      [](GDEFSTOR_Write * w) { return snapshot_fixture::DeclareCust(w, true); }));
  std::string one = snapshot_fixture::Dump(third, kTenant, GDEFSTOR_MODEL_TRUTH);
  EXPECT_EQ(GDEFSTOR_ERR_INVALID,
      snapshot_fixture::Import(third, kTenant, zip, &why));
  EXPECT_NE(std::string::npos, why.find("empty tenant")) << why;
  EXPECT_EQ(one, snapshot_fixture::Dump(third, kTenant, GDEFSTOR_MODEL_TRUTH));
  ModelClose(third);
}

/* The manifest and every entity's member say their format, at version 1
 * (AD-34): defiant-snapshot/1, and defiant-revision/1 first in each member
 * of one entity's revisions. A member without it is refused in words. */
TEST_F(ModelSnapshot, EveryEntityMemberSaysItsFormat) {
  ASSERT_EQ(GDEFSTOR_OK, snapshot_fixture::Populate(store, kTenant, false));
  auto members = ZipMembers(snapshot_fixture::Export(store, kTenant));
  ASSERT_FALSE(members.empty());
  ASSERT_EQ("manifest", members[0].first);
  EXPECT_EQ(0u, members[0].second.find("{\"format\":\"defiant-snapshot/1\","))
      << members[0].second;
  size_t entities = 0;
  for (const auto & m : members) {
    /* model/<type>/<id>.json, beside the type's type.json and entities.json */
    size_t a = m.first.find('/');
    size_t b = a == std::string::npos ? a : m.first.find('/', a + 1);
    if (m.first.rfind("model/", 0) != 0 || b == std::string::npos ||
        m.first.compare(b, std::string::npos, "/type.json") == 0 ||
        m.first.compare(b, std::string::npos, "/entities.json") == 0) {
      continue;
    }
    EXPECT_EQ(0u, m.second.find("{\"format\":\"defiant-revision/1\",\"type\":"))
        << m.first << ": " << m.second.substr(0, 80);
    entities += 1;
  }
  EXPECT_GE(entities, 4u);
  /* Without its format, a member is not what the snapshot holds. */
  auto bare = members;
  bool changed = false;
  for (auto & m : bare) {
    size_t f = m.second.find("\"format\":\"defiant-revision/1\",");
    if (f != std::string::npos) {
      m.second.erase(f, 30);
      changed = true;
      break;
    }
  }
  ASSERT_TRUE(changed);
  std::string why;
  EXPECT_EQ(GDEFSTOR_ERR_CORRUPT,
      snapshot_fixture::Import(copy, kTenant, ZipOf(bare), &why));
  EXPECT_NE(std::string::npos, why.find("is not what defiant-snapshot/1 holds"))
      << why;
  EXPECT_EQ("", snapshot_fixture::Dump(copy, kTenant, GDEFSTOR_MODEL_TRUTH));
}

/* A snapshot at another version than 1, or an entity's member at another
 * version than defiant-revision/1, is refused in words naming the version
 * read, and nothing is written; so is a member that is not what the format
 * holds. The untouched archive imports. */
TEST_F(ModelSnapshot, ASnapshotOrMemberAtAnotherVersionIsRefusedInWords) {
  ASSERT_EQ(GDEFSTOR_OK, snapshot_fixture::Populate(store, kTenant, false));
  std::string zip = snapshot_fixture::Export(store, kTenant);
  auto members = ZipMembers(zip);
  ASSERT_FALSE(members.empty());
  ASSERT_EQ("manifest", members[0].first);
  std::string why;
  for (const char * other : {"defiant-snapshot/9", "defiant-snapshot/0",
           "defiant-snapshot/10"}) {
    auto at_other = members;
    size_t at = at_other[0].second.find("defiant-snapshot/1\"");
    ASSERT_NE(std::string::npos, at);
    at_other[0].second.replace(at, 18, other);
    EXPECT_EQ(GDEFSTOR_ERR_UNSUPPORTED,
        snapshot_fixture::Import(copy, kTenant, ZipOf(at_other), &why))
        << other;
    EXPECT_NE(std::string::npos, why.find(std::string(other) + ",")) << why;
    EXPECT_NE(std::string::npos, why.find("reads defiant-snapshot/1")) << why;
    EXPECT_EQ("", snapshot_fixture::Dump(copy, kTenant, GDEFSTOR_MODEL_TRUTH));
  }
  auto member_other = members;
  std::string named;
  for (auto & m : member_other) {
    size_t f = m.second.find("\"format\":\"defiant-revision/1\"");
    if (f != std::string::npos) {
      m.second.replace(f, 29, "\"format\":\"defiant-revision/9\"");
      named = m.first;
      break;
    }
  }
  ASSERT_FALSE(named.empty());
  EXPECT_EQ(GDEFSTOR_ERR_UNSUPPORTED,
      snapshot_fixture::Import(copy, kTenant, ZipOf(member_other), &why));
  EXPECT_NE(std::string::npos, why.find(named)) << why;
  EXPECT_NE(std::string::npos, why.find("defiant-revision/1")) << why;
  EXPECT_EQ("", snapshot_fixture::Dump(copy, kTenant, GDEFSTOR_MODEL_TRUTH));
  /* An item version moved to a revision the entity does not have. */
  auto bad = members;
  bool changed = false;
  for (auto & m : bad) {
    size_t f = m.second.find("\"from\":1,");
    if (m.first.rfind("model/", 0) == 0 && f != std::string::npos) {
      m.second.replace(f, 9, "\"from\":9,");
      changed = true;
      break;
    }
  }
  ASSERT_TRUE(changed);
  EXPECT_EQ(GDEFSTOR_ERR_CORRUPT,
      snapshot_fixture::Import(copy, kTenant, ZipOf(bad), &why));
  EXPECT_FALSE(why.empty());
  EXPECT_EQ("", snapshot_fixture::Dump(copy, kTenant, GDEFSTOR_MODEL_TRUTH));
  /* The untouched archive still imports. */
  EXPECT_EQ(GDEFSTOR_OK,
      snapshot_fixture::Import(copy, kTenant, ZipOf(members), &why))
      << why;
  EXPECT_EQ(snapshot_fixture::Dump(store, kTenant, GDEFSTOR_MODEL_TRUTH),
      snapshot_fixture::Dump(copy, kTenant, GDEFSTOR_MODEL_TRUTH));
}

inline GDEFSTOR_Result ImportWith(GDEFSTOR_Store * s, const std::string & zip,
    const GDEFSTOR_Limits * limits) {
  return gdefstor_snapshot_import(s, kTenant, 2,
      reinterpret_cast<const uint8_t *>(zip.data()), zip.size(), limits);
}

/* The archive is judged before anything is written: a manifest that names
 * another format, one that holds what the format does not, a member the
 * manifest does not list, a name that would climb out of a directory, a
 * member over the member cap, too many members, a compression ratio over the
 * cap and a manifest deeper than the JSON cap are each refused, and the
 * tenant keeps nothing. A ratio at the cap, and a member count at it, pass. */
TEST_F(ModelSnapshot, TheArchiveIsJudgedBeforeAnythingIsWritten) {
  const std::string empty = "{\"format\":\"defiant-snapshot/1\",\"model\":[]}";
  std::string why;
  EXPECT_EQ(GDEFSTOR_OK, ImportWith(copy, ZipOf({{"manifest", empty}}), nullptr));
  EXPECT_EQ(GDEFSTOR_ERR_UNSUPPORTED, snapshot_fixture::Import(copy, kTenant,
      ZipOf({{"manifest", "{\"format\":\"nope/1\",\"model\":[]}"}}), &why));
  EXPECT_NE(std::string::npos, why.find("does not name the defiant-snapshot"))
      << why;
  EXPECT_EQ(GDEFSTOR_ERR_CORRUPT, snapshot_fixture::Import(copy, kTenant,
      ZipOf({{"manifest",
          "{\"format\":\"defiant-snapshot/1\",\"entries\":[],\"model\":[]}"}}),
      &why));
  EXPECT_NE(std::string::npos, why.find("manifest is not what")) << why;
  EXPECT_EQ(GDEFSTOR_ERR_CORRUPT, ImportWith(copy,
      ZipOf({{"manifest", "{\"format\":\"defiant-snapshot/1\"}"}}), nullptr));
  const char * stray = "defiant-storage-stray-member";
  unlink(stray);
  EXPECT_EQ(GDEFSTOR_ERR_CORRUPT, snapshot_fixture::Import(copy, kTenant,
      ZipOf({{"manifest", empty}, {stray, "x"}}), &why));
  EXPECT_NE(std::string::npos, why.find("does not list")) << why;
  EXPECT_NE(0, access(stray, F_OK));
  EXPECT_EQ(GDEFSTOR_ERR_CORRUPT,
      ImportWith(copy, ZipOf({{"manifest", empty}, {"../x", "x"}}), nullptr));
  GDEFSTOR_Limits limits;
  gdefstor_limits_default(&limits);
  limits.max_member_bytes = 8;
  EXPECT_EQ(GDEFSTOR_ERR_LIMIT,
      ImportWith(copy, ZipOf({{"manifest", empty}}), &limits));
  gdefstor_limits_default(&limits);
  limits.max_members = 1;
  EXPECT_EQ(GDEFSTOR_OK, ImportWith(copy, ZipOf({{"manifest", empty}}),
      &limits));
  EXPECT_EQ(GDEFSTOR_ERR_LIMIT, ImportWith(copy,
      ZipOf({{"manifest", empty}, {"ledger", ""}}), &limits));
  gdefstor_limits_default(&limits);
  limits.max_zip_ratio = 1;
  EXPECT_EQ(GDEFSTOR_OK, ImportWith(copy, ZipOf({{"manifest", empty}}),
      &limits));
  limits.max_zip_ratio = 2;
  EXPECT_EQ(GDEFSTOR_ERR_LIMIT, ImportWith(copy,
      ZipOf({{"manifest", empty}, {"ledger", std::string(65536, '\0')}}, true),
      &limits));
  gdefstor_limits_default(&limits);
  limits.max_json_depth = 1;
  EXPECT_EQ(GDEFSTOR_ERR_LIMIT,
      ImportWith(copy, ZipOf({{"manifest", empty}}), &limits));
  limits.max_json_depth = 2;
  EXPECT_EQ(GDEFSTOR_OK, ImportWith(copy, ZipOf({{"manifest", empty}}),
      &limits));
  EXPECT_EQ("", snapshot_fixture::Dump(copy, kTenant, GDEFSTOR_MODEL_TRUTH));
}

/* When a data set was taken is in its manifest and read back without an
 * import; a plain export records none; the ledger member is copied out, and
 * a data set has none. */
TEST_F(ModelSnapshot, TheTimeTakenAndTheLedgerAreReadBack) {
  ASSERT_EQ(GDEFSTOR_OK, snapshot_fixture::Populate(store, kTenant, false));
  uint8_t * zip = nullptr;
  size_t zip_len = 0;
  int found = -1;
  int64_t taken = -1;
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, gdefstor_snapshot_export_at(store, kTenant,
      2, nullptr, -1, &zip, &zip_len));
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_snapshot_export_at(store, kTenant, 2,
      nullptr, 1760000000123LL, &zip, &zip_len));
  ASSERT_EQ(GDEFSTOR_OK,
      gdefstor_snapshot_taken(store, zip, zip_len, nullptr, &found, &taken));
  EXPECT_EQ(1, found);
  EXPECT_EQ(1760000000123LL, taken);
  uint8_t * ledger = nullptr;
  size_t ledger_len = 9;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_snapshot_ledger(store, zip, zip_len, nullptr,
      &ledger, &ledger_len));
  EXPECT_EQ(0u, ledger_len);
  gdefstor_bytes_free(nullptr, ledger);
  gdefstor_bytes_free(nullptr, zip);
  const uint8_t copy_of[] = {'l', '1', '\n'};
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_snapshot_export_ledger(store, kTenant, 2,
      nullptr, copy_of, sizeof copy_of, &zip, &zip_len));
  ASSERT_EQ(GDEFSTOR_OK,
      gdefstor_snapshot_taken(store, zip, zip_len, nullptr, &found, &taken));
  EXPECT_EQ(0, found);
  EXPECT_EQ(0, taken);
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_snapshot_ledger(store, zip, zip_len, nullptr,
      &ledger, &ledger_len));
  EXPECT_EQ(std::string("l1\n"),
      std::string(reinterpret_cast<const char *>(ledger), ledger_len));
  gdefstor_bytes_free(nullptr, ledger);
  EXPECT_EQ(GDEFSTOR_OK, gdefstor_snapshot_import(copy, kTenant, 2, zip,
      zip_len, nullptr));
  gdefstor_bytes_free(nullptr, zip);
  EXPECT_NE(GDEFSTOR_OK, gdefstor_snapshot_taken(store,
      reinterpret_cast<const uint8_t *>("not a zip"), 9, nullptr, &found,
      &taken));
}

/* A tenant with no entity truth exports no entity member, and a snapshot of
 * one imports into an empty tenant as nothing. */
/* A record of the caller's is written with the import: it replaces the
 * snapshot's own of that name, it is there for a snapshot with no entity
 * part too, and a refused import leaves none. */
TEST_F(ModelSnapshot, AnImportCarriesTheCallersRecord) {
  GDEFSTOR_Store * src = nullptr;
  ASSERT_EQ(GDEFSTOR_OK, ModelOpen(&src, nullptr));
  auto exported = [&](GDEFSTOR_Store * from) {
    return snapshot_fixture::Export(from, kTenant);
  };
  const std::string empty = exported(src);
  ASSERT_EQ(GDEFSTOR_OK, snapshot_fixture::Populate(src, kTenant, true));
  const std::string full = exported(src);
  GDEFSTOR_SnapshotRecord record = {sizeof record, "core.mark", 9, "k", 1,
      "core/1", 6, reinterpret_cast<const uint8_t *>("new"), 3};
  auto import = [&](GDEFSTOR_Store * into, const std::string & zip,
                    const GDEFSTOR_SnapshotRecord * r) {
    char * why = nullptr;
    size_t why_len = 0;
    GDEFSTOR_Result rc = gdefstor_snapshot_import_with_record(into, kTenant, 2,
        reinterpret_cast<const uint8_t *>(zip.data()), zip.size(), nullptr, r,
        &why, &why_len);
    gdefstor_bytes_free(nullptr, why);
    return rc;
  };
  auto read = [&](GDEFSTOR_Store * from) {
    int found = 0;
    uint8_t * bytes = nullptr;
    size_t len = 0;
    EXPECT_EQ(GDEFSTOR_OK, gdefstor_record_get(from, kTenant, 2, "core.mark",
        9, "k", 1, &found, &bytes, &len, nullptr, nullptr));
    std::string out = found
        ? std::string(reinterpret_cast<const char *>(bytes), len)
        : std::string("-");
    gdefstor_bytes_free(nullptr, bytes);
    return out;
  };
  for (const std::string * zip : {&empty, &full}) {
    GDEFSTOR_Store * dst = nullptr;
    ASSERT_EQ(GDEFSTOR_OK, ModelOpen(&dst, nullptr));
    ASSERT_EQ(GDEFSTOR_OK, import(dst, *zip, &record));
    EXPECT_EQ("new", read(dst));
    ModelClose(dst);
  }
  /* The snapshot's own record of that name is replaced. */
  GDEFSTOR_Write * w = nullptr;
  ASSERT_EQ(GDEFSTOR_OK,
      gdefstor_write_begin(src, kTenant, 2, nullptr, &w));
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_record_put(w, "core.mark", 9, "k", 1,
      "core/1", 6, reinterpret_cast<const uint8_t *>("old"), 3));
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_write_commit(w));
  const std::string held = exported(src);
  GDEFSTOR_Store * dst = nullptr;
  ASSERT_EQ(GDEFSTOR_OK, ModelOpen(&dst, nullptr));
  ASSERT_EQ(GDEFSTOR_OK, import(dst, held, &record));
  EXPECT_EQ("new", read(dst));
  /* Refused, as the tenant is not empty now: the record is left as it was. */
  record.bytes = reinterpret_cast<const uint8_t *>("two");
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, import(dst, full, &record));
  EXPECT_EQ("new", read(dst));
  /* A record the store refuses takes the whole import with it. */
  GDEFSTOR_Store * other = nullptr;
  ASSERT_EQ(GDEFSTOR_OK, ModelOpen(&other, nullptr));
  record.schema_len = 0;
  EXPECT_NE(GDEFSTOR_OK, import(other, full, &record));
  record.schema_len = 6;
  record.size = 1;
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, import(other, full, &record));
  record.size = sizeof record;
  EXPECT_EQ(GDEFSTOR_OK, import(other, full, &record))
      << "nothing was left behind";
  ModelClose(other);
  ModelClose(dst);
  ModelClose(src);
}

TEST_F(ModelSnapshot, AnEmptyTenantHasNoEntityPart) {
  std::string zip = snapshot_fixture::Export(store, kTenant);
  auto members = ZipMembers(zip);
  ASSERT_EQ(1u, members.size());
  EXPECT_NE(std::string::npos, members[0].second.find("\"model\":[]"));
  EXPECT_EQ(GDEFSTOR_OK, snapshot_fixture::Import(copy, kTenant, zip));
  EXPECT_EQ("", snapshot_fixture::Dump(copy, kTenant, GDEFSTOR_MODEL_TRUTH));
}

/* The data set of a backup pair says what the tenant needs to come back up
 * (AD-23): its edition and its enabled modules with their stored-data schema
 * versions, read back without an import; an import takes it; the same input
 * gives the same bytes; an export refuses what it would not read back; and a
 * plain export says nothing of either. */
TEST_F(ModelSnapshot, ADataSetSaysTheEditionAndTheModulesItNeeds) {
  ASSERT_EQ(GDEFSTOR_OK, snapshot_fixture::Populate(store, kTenant, false));
  const GDEFSTOR_SnapshotModule mods[2] = {{"blog", 4, 3}, {"blog-x", 6, 1}};
  const char * ed = "defiant-edition/2";
  auto exported = [&](const char * e, const GDEFSTOR_SnapshotModule * m,
                      size_t n, GDEFSTOR_Result * rc) {
    uint8_t * zip = nullptr;
    size_t len = 0;
    *rc = gdefstor_snapshot_export_tenant(store, kTenant, 2, nullptr, 77, e,
        e == nullptr ? 0 : std::strlen(e), m, n, &zip, &len);
    std::string out(reinterpret_cast<const char *>(zip), zip == nullptr ? 0 : len);
    gdefstor_bytes_free(nullptr, zip);
    return out;
  };
  GDEFSTOR_Result rc;
  std::string zip = exported(ed, mods, 2, &rc);
  ASSERT_EQ(GDEFSTOR_OK, rc);
  EXPECT_EQ(zip, exported(ed, mods, 2, &rc));
  auto members = ZipMembers(zip);
  ASSERT_FALSE(members.empty());
  EXPECT_EQ("manifest", members[0].first);
  EXPECT_NE(std::string::npos,
      members[0].second.find("\"edition\":\"defiant-edition/2\",\"modules\":["
                             "{\"name\":\"blog\",\"schema\":3},{\"name\":"
                             "\"blog-x\",\"schema\":1}]"))
      << members[0].second;
  GDEFSTOR_SnapshotAbout * about = nullptr;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_snapshot_about(store,
      reinterpret_cast<const uint8_t *>(zip.data()), zip.size(), nullptr,
      &about));
  EXPECT_EQ(1, gdefstor_snapshot_about_found(about));
  const char * e = nullptr;
  size_t elen = 0;
  gdefstor_snapshot_about_edition(about, &e, &elen);
  EXPECT_EQ(std::string(ed), std::string(e, elen));
  ASSERT_EQ(2u, gdefstor_snapshot_about_module_count(about));
  GDEFSTOR_SnapshotModule m;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_snapshot_about_module(about, 1, &m));
  EXPECT_EQ("blog-x", std::string(m.name, m.name_len));
  EXPECT_EQ(1u, m.schema);
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_snapshot_about_module(about, 0, &m));
  EXPECT_EQ("blog", std::string(m.name, m.name_len));
  EXPECT_EQ(3u, m.schema);
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, gdefstor_snapshot_about_module(about, 2, &m));
  gdefstor_snapshot_about_free(about);
  int found = 0;
  int64_t taken = 0;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_snapshot_taken(store,
      reinterpret_cast<const uint8_t *>(zip.data()), zip.size(), nullptr,
      &found, &taken));
  EXPECT_EQ(77, taken);
  std::string why;
  EXPECT_EQ(GDEFSTOR_OK, snapshot_fixture::Import(copy, kTenant, zip, &why))
      << why;
  /* No edition is null, and no module an empty list. */
  std::string bare = exported(nullptr, nullptr, 0, &rc);
  ASSERT_EQ(GDEFSTOR_OK, rc);
  EXPECT_NE(std::string::npos,
      ZipMembers(bare)[0].second.find("\"edition\":null,\"modules\":[]"));
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_snapshot_about(store,
      reinterpret_cast<const uint8_t *>(bare.data()), bare.size(), nullptr,
      &about));
  EXPECT_EQ(1, gdefstor_snapshot_about_found(about));
  gdefstor_snapshot_about_edition(about, &e, &elen);
  EXPECT_EQ(0u, elen);
  EXPECT_EQ(0u, gdefstor_snapshot_about_module_count(about));
  gdefstor_snapshot_about_free(about);
  /* What an export refuses. */
  const GDEFSTOR_SnapshotModule unsorted[2] = {{"b", 1, 1}, {"a", 1, 1}};
  const GDEFSTOR_SnapshotModule twice[2] = {{"a", 1, 1}, {"a", 1, 2}};
  const GDEFSTOR_SnapshotModule zero[1] = {{"a", 1, 0}};
  const GDEFSTOR_SnapshotModule upper[1] = {{"A", 1, 1}};
  for (const char * bad : {"defiant-edition/0", "defiant-edition/01",
           "defiant-edition/", "edition/1", "defiant-edition/4294967296"}) {
    exported(bad, nullptr, 0, &rc);
    EXPECT_EQ(GDEFSTOR_ERR_INVALID, rc) << bad;
  }
  for (const GDEFSTOR_SnapshotModule * bad : {unsorted, twice}) {
    exported(nullptr, bad, 2, &rc);
    EXPECT_EQ(GDEFSTOR_ERR_INVALID, rc);
  }
  for (const GDEFSTOR_SnapshotModule * bad : {zero, upper}) {
    exported(nullptr, bad, 1, &rc);
    EXPECT_EQ(GDEFSTOR_ERR_INVALID, rc);
  }
  /* A plain data set says neither. */
  std::string plain = snapshot_fixture::Export(store, kTenant);
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_snapshot_about(store,
      reinterpret_cast<const uint8_t *>(plain.data()), plain.size(), nullptr,
      &about));
  EXPECT_EQ(0, gdefstor_snapshot_about_found(about));
  EXPECT_EQ(0u, gdefstor_snapshot_about_module_count(about));
  gdefstor_snapshot_about_free(about);
}

/* A manifest's edition and modules are judged with the rest of the archive,
 * before anything is written: one without the other, an edition that is not
 * defiant-edition/<n>, a module out of order, twice, at schema 0, with a
 * leading zero, with a member the format does not hold or with a name that
 * is not a machine name, is refused, and so is reading it back. */
TEST_F(ModelSnapshot, AManifestsEditionAndModulesAreJudgedBeforeAnythingIsWritten) {
  auto manifest = [](const std::string & about) {
    return ZipOf({{"manifest",
        "{\"format\":\"defiant-snapshot/1\"," + about + "\"model\":[]}"}});
  };
  std::string why;
  EXPECT_EQ(GDEFSTOR_OK, snapshot_fixture::Import(copy, kTenant,
      manifest("\"edition\":\"defiant-edition/1\",\"modules\":[{\"name\":"
               "\"a\",\"schema\":1},{\"name\":\"b\",\"schema\":7}],"),
      &why))
      << why;
  for (const char * bad :
      {"\"edition\":null,", "\"modules\":[],",
          "\"edition\":\"defiant-edition/0\",\"modules\":[],",
          "\"edition\":7,\"modules\":[],",
          "\"edition\":null,\"modules\":{},",
          "\"edition\":null,\"modules\":[{\"name\":\"b\",\"schema\":1},"
          "{\"name\":\"a\",\"schema\":1}],",
          "\"edition\":null,\"modules\":[{\"name\":\"a\",\"schema\":1},"
          "{\"name\":\"a\",\"schema\":2}],",
          "\"edition\":null,\"modules\":[{\"name\":\"a\",\"schema\":0}],",
          "\"edition\":null,\"modules\":[{\"name\":\"a\",\"schema\":1.5}],",
          "\"edition\":null,\"modules\":[{\"name\":\"a\",\"schema\":\"1\"}],",
          "\"edition\":null,\"modules\":[{\"name\":\"a\",\"schema\":1,"
          "\"x\":1}],",
          "\"edition\":null,\"modules\":[{\"name\":\"A\",\"schema\":1}],",
          "\"edition\":null,\"modules\":[{\"name\":\"../a\",\"schema\":1}],"}) {
    std::string zip = manifest(bad);
    EXPECT_EQ(GDEFSTOR_ERR_CORRUPT,
        snapshot_fixture::Import(copy, kTenant, zip, &why))
        << bad;
    EXPECT_FALSE(why.empty()) << bad;
    GDEFSTOR_SnapshotAbout * about = nullptr;
    EXPECT_EQ(GDEFSTOR_ERR_CORRUPT, gdefstor_snapshot_about(copy,
        reinterpret_cast<const uint8_t *>(zip.data()), zip.size(), nullptr,
        &about))
        << bad;
    EXPECT_EQ(nullptr, about);
  }
  EXPECT_EQ("", snapshot_fixture::Dump(copy, kTenant, GDEFSTOR_MODEL_TRUTH));
}

/* Every draft of a tenant is listed, by public id, the draft of an entity
 * and the draft that reserves an id with no entity alike, each with its
 * type; an empty tenant lists none; and a round trip lists the same. */
TEST_F(ModelSnapshot, EveryDraftOfATenantIsListed) {
  auto listed = [](GDEFSTOR_Store * s) {
    GDEFSTOR_DraftList * l = nullptr;
    std::string out;
    EXPECT_EQ(GDEFSTOR_OK, gdefstor_draft_list(s, kTenant, 2, &l));
    for (size_t i = 0; i < gdefstor_draft_list_count(l); i++) {
      const char * pid = nullptr;
      size_t pid_len = 0;
      const char * type = nullptr;
      size_t type_len = 0;
      EXPECT_EQ(GDEFSTOR_OK, gdefstor_draft_list_item(l, i, &pid, &pid_len,
          &type, &type_len));
      out += std::string(pid, pid_len) + " " + std::string(type, type_len) +
             "\n";
    }
    const char * p = nullptr;
    size_t n = 0;
    EXPECT_EQ(GDEFSTOR_ERR_INVALID, gdefstor_draft_list_item(l,
        gdefstor_draft_list_count(l), &p, &n, &p, &n));
    gdefstor_draft_list_free(l);
    return out;
  };
  EXPECT_EQ("", listed(copy));
  RoundTrip();
  EXPECT_EQ("o1 shop.order\no9 shop.order\n", listed(store));
  EXPECT_EQ(listed(store), listed(copy));
  GDEFSTOR_DraftList * l = nullptr;
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, gdefstor_draft_list(store, kTenant, 2,
      nullptr));
  EXPECT_EQ(nullptr, l);
}

/* ---- schema stamps (model.h; AD-15) ------------------------------------- */

/* The stamps of an entity's revisions, oldest first, joined by spaces. */
inline std::string RevisionStamps(GDEFSTOR_Store * s, const char * pid) {
  GDEFSTOR_History * h = nullptr;
  if (gdefstor_entity_history(s, kTenant, 2, pid, std::strlen(pid), nullptr, 0,
          &h) != GDEFSTOR_OK) {
    return "<failed>";
  }
  std::string out;
  for (size_t i = 0; i < gdefstor_history_revision_count(h); i++) {
    GDEFSTOR_RevisionInfo r;
    std::memset(&r, 0, sizeof r);
    r.size = sizeof r;
    gdefstor_history_revision(h, i, &r);
    out += (i == 0 ? "" : " ") + std::string(r.schema, r.schema_len);
  }
  gdefstor_history_free(h);
  return out;
}

inline std::string DraftStamp(GDEFSTOR_Store * s, const char * pid) {
  GDEFSTOR_Draft * d = nullptr;
  if (gdefstor_draft_get(s, kTenant, 2, pid, std::strlen(pid), &d) !=
      GDEFSTOR_OK) {
    return "<none>";
  }
  GDEFSTOR_DraftInfo info;
  std::memset(&info, 0, sizeof info);
  info.size = sizeof info;
  gdefstor_draft_info(d, &info);
  std::string out(info.schema, info.schema_len);
  gdefstor_draft_free(d);
  return out;
}

/* A record's stamp, read once by itself and once from a page of its
 * namespace; "<none>" when there is no record, "<differ>" when the two
 * reads disagree. */
inline std::string RecordStamp(GDEFSTOR_Store * s, const char * ns,
    const char * key) {
  int found = 0;
  uint8_t * bytes = nullptr;
  size_t len = 0;
  char stamp[GDEFSTOR_SCHEMA_MAX_BYTES + 1];
  size_t stamp_len = 99;
  if (gdefstor_record_get(s, kTenant, 2, ns, std::strlen(ns), key,
          std::strlen(key), &found, &bytes, &len, stamp, &stamp_len) !=
          GDEFSTOR_OK ||
      !found) {
    gdefstor_bytes_free(nullptr, bytes);
    return "<none>";
  }
  gdefstor_bytes_free(nullptr, bytes);
  std::string got(stamp, stamp_len);
  EXPECT_EQ(std::strlen(stamp), stamp_len);
  GDEFSTOR_RecordList * l = nullptr;
  std::string listed = "<missing>";
  EXPECT_EQ(GDEFSTOR_OK, gdefstor_record_list(s, kTenant, 2, ns,
      std::strlen(ns), key, std::strlen(key), 0, 10, &l));
  for (size_t i = 0; i < gdefstor_record_list_count(l); i++) {
    const char * k = nullptr;
    size_t kn = 0;
    const uint8_t * b = nullptr;
    size_t bn = 0;
    const char * st = nullptr;
    size_t stn = 0;
    EXPECT_EQ(GDEFSTOR_OK, gdefstor_record_list_item(l, i, &k, &kn, &b, &bn,
        &st, &stn));
    if (std::string(k, kn) == key) {
      listed.assign(st, stn);
    }
  }
  gdefstor_record_list_free(l);
  return listed == got ? got : "<differ>";
}

/* A tenant whose rows were written at different versions of two components:
 * p1 with revisions at blog/1, blog/2 and blog/12 and a draft at blog/2, p9
 * with a revision and a draft at blog/1, and records at core/1 and blog/3.
 * Both records are published, as one with a draft of values is. */
inline GDEFSTOR_Result PopulateStamped(GDEFSTOR_Store * s) {
  GDEFSTOR_Result rc = snapshot_fixture::InWrite(s, kTenant,
      [](GDEFSTOR_Write * w) {
    SpecHolder h("blog.post", {F("title", GDEFSTOR_FIELD_TEXT)});
    GDEFSTOR_Result r = gdefstor_type_declare(w, &h.spec);
    if (r == GDEFSTOR_OK) {
      r = gdefstor_entity_create(w, "blog.post", 9, "p1", 2, "u1", 2, 10,
          nullptr);
    }
    return r;
  });
  const char * stamps[] = {"blog/1", "blog/2", "blog/12"};
  for (uint64_t k = 0; rc == GDEFSTOR_OK && k < 3; k++) {
    rc = snapshot_fixture::InWrite(s, kTenant, [&](GDEFSTOR_Write * w) {
      GDEFSTOR_Type * type = nullptr;
      GDEFSTOR_Tree * tree = nullptr;
      std::string json = "{\"format\":\"defiant-tree/1\",\"root\":{\"title\":"
                         "\"t" + std::to_string(k) + "\"}}";
      GDEFSTOR_Result r = gdefstor_type_get(s, kTenant, 2, "blog.post", 9,
          &type);
      if (r == GDEFSTOR_OK) {
        r = gdefstor_tree_from_json(type,
            reinterpret_cast<const uint8_t *>(json.data()), json.size(),
            nullptr, &tree);
      }
      if (r == GDEFSTOR_OK) {
        GDEFSTOR_RevisionMeta m = snapshot_fixture::Meta("u1",
            100 + static_cast<int64_t>(k));
        m.schema = stamps[k];
        m.schema_len = std::strlen(stamps[k]);
        r = gdefstor_entity_save(w, "p1", 2, k, &m, "en", 2, tree, nullptr);
      }
      gdefstor_tree_free(tree);
      gdefstor_type_free(type);
      return r;
    });
  }
  if (rc == GDEFSTOR_OK) {
    rc = snapshot_fixture::InWrite(s, kTenant, [&](GDEFSTOR_Write * w) {
      static const char first[] =
          "{\"format\":\"defiant-tree/1\",\"root\":{\"title\":\"nine\"}}";
      GDEFSTOR_Type * type = nullptr;
      GDEFSTOR_Tree * tree = nullptr;
      GDEFSTOR_Result r = gdefstor_type_get(s, kTenant, 2, "blog.post", 9,
          &type);
      if (r == GDEFSTOR_OK) {
        r = gdefstor_tree_from_json(type,
            reinterpret_cast<const uint8_t *>(first), sizeof first - 1,
            nullptr, &tree);
      }
      if (r == GDEFSTOR_OK) {
        r = gdefstor_entity_create(w, "blog.post", 9, "p9", 2, "u1", 2, 20,
            nullptr);
      }
      if (r == GDEFSTOR_OK) {
        GDEFSTOR_RevisionMeta m = snapshot_fixture::Meta("u1", 200);
        m.schema = "blog/1";
        m.schema_len = 6;
        r = gdefstor_entity_save(w, "p9", 2, 0, &m, "en", 2, tree, nullptr);
      }
      if (r == GDEFSTOR_OK) {
        r = gdefstor_entity_set_state(w, "p1", 2, 1, 0, "u1", 2, 300,
            nullptr);
      }
      if (r == GDEFSTOR_OK) {
        r = gdefstor_entity_set_state(w, "p9", 2, 1, 0, "u1", 2, 300,
            nullptr);
      }
      gdefstor_tree_free(tree);
      gdefstor_type_free(type);
      return r;
    });
  }
  if (rc == GDEFSTOR_OK) {
    rc = snapshot_fixture::InWrite(s, kTenant, [](GDEFSTOR_Write * w) {
      static const char tree[] =
          "{\"format\":\"defiant-tree/1\",\"root\":{\"title\":\"draft\"}}";
      GDEFSTOR_DraftTree t;
      std::memset(&t, 0, sizeof t);
      t.size = sizeof t;
      t.language = "en";
      t.language_len = 2;
      t.json = reinterpret_cast<const uint8_t *>(tree);
      t.json_len = sizeof tree - 1;
      GDEFSTOR_Result r = gdefstor_draft_put(w, nullptr, 0, "p1", 2, 3,
          "blog/2", 6, &t, 1);
      if (r == GDEFSTOR_OK) {
        r = gdefstor_draft_put(w, nullptr, 0, "p9", 2, 1, "blog/1", 6, &t,
            1);
      }
      if (r == GDEFSTOR_OK) {
        r = gdefstor_record_put(w, "core.x", 6, "k", 1, "core/1", 6,
            reinterpret_cast<const uint8_t *>("v"), 1);
      }
      if (r == GDEFSTOR_OK) {
        r = gdefstor_record_put(w, "core.x", 6, "e", 1, "blog/3", 6, nullptr,
            0);
      }
      return r;
    });
  }
  return rc;
}

/* Every revision, draft and record carries the stamp it was written with,
 * and a snapshot carries each one exactly: the export spells it, the import
 * writes it back, and a draft applied afterwards is data of its own stamp. */
TEST_F(ModelSnapshot, EveryRowKeepsItsSchemaStampThroughAnExportAndAnImport) {
  ASSERT_EQ(GDEFSTOR_OK, PopulateStamped(store));
  EXPECT_EQ("blog/1 blog/2 blog/12", RevisionStamps(store, "p1"));
  EXPECT_EQ("blog/2", DraftStamp(store, "p1"));
  EXPECT_EQ("blog/1", DraftStamp(store, "p9"));
  EXPECT_EQ("core/1", RecordStamp(store, "core.x", "k"));
  EXPECT_EQ("blog/3", RecordStamp(store, "core.x", "e"));
  EXPECT_EQ("<none>", RecordStamp(store, "core.x", "zz"));
  std::string zip = snapshot_fixture::Export(store, kTenant);
  size_t spelled = 0;
  for (const auto & m : ZipMembers(zip)) {
    for (const char * s : {"\"schema\":\"blog/1\"", "\"schema\":\"blog/2\"",
             "\"schema\":\"blog/12\"", "\"schema\":\"blog/3\"",
             "\"schema\":\"core/1\""}) {
      for (size_t at = m.second.find(s); at != std::string::npos;
           at = m.second.find(s, at + 1)) {
        spelled += 1;
      }
    }
  }
  EXPECT_EQ(8u, spelled);
  std::string why;
  ASSERT_EQ(GDEFSTOR_OK, snapshot_fixture::Import(copy, kTenant, zip, &why))
      << why;
  EXPECT_EQ(snapshot_fixture::Dump(store, kTenant, GDEFSTOR_MODEL_TRUTH),
      snapshot_fixture::Dump(copy, kTenant, GDEFSTOR_MODEL_TRUTH));
  EXPECT_EQ("blog/1 blog/2 blog/12", RevisionStamps(copy, "p1"));
  EXPECT_EQ("blog/2", DraftStamp(copy, "p1"));
  EXPECT_EQ("blog/1", DraftStamp(copy, "p9"));
  EXPECT_EQ("core/1", RecordStamp(copy, "core.x", "k"));
  EXPECT_EQ("blog/3", RecordStamp(copy, "core.x", "e"));
  EXPECT_EQ(zip, snapshot_fixture::Export(copy, kTenant));
  /* p9's draft becomes revision 2, at its own stamp, though the apply's meta
   * says another. */
  ASSERT_EQ(GDEFSTOR_OK, snapshot_fixture::InWrite(copy, kTenant,
      [](GDEFSTOR_Write * w) {
    GDEFSTOR_RevisionMeta m = snapshot_fixture::Meta("u2", 900);
    m.schema = "blog/7";
    m.schema_len = 6;
    uint64_t rev = 0;
    GDEFSTOR_Result r = gdefstor_draft_apply(w, "p9", 2, &m, &rev);
    EXPECT_EQ(2u, rev);
    return r;
  }));
  EXPECT_EQ("blog/1 blog/1", RevisionStamps(copy, "p9"));
}

/* A stamp is `<component>/<version>`: a write without one, or with anything
 * else, is refused and writes nothing; and a snapshot member whose row says
 * no stamp, or an empty one, is not what the format holds. */
TEST_F(ModelSnapshot, AStampIsRequiredAndOnlyAStampIsTaken) {
  const char * component = nullptr;
  size_t component_len = 0;
  uint32_t version = 0;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_schema_parse("blog-x2/4294967295", 18,
      &component, &component_len, &version));
  EXPECT_EQ("blog-x2", std::string(component, component_len));
  EXPECT_EQ(4294967295u, version);
  for (const char * bad : {"", "blog", "blog/", "/1", "Blog/1", "1blog/1",
           "blog/0", "blog/01", "blog/1x", "blog/4294967296", "blog_x/1",
           "b/l/1"}) {
    EXPECT_EQ(GDEFSTOR_ERR_INVALID, gdefstor_schema_parse(bad,
        std::strlen(bad), nullptr, nullptr, nullptr)) << bad;
  }
  std::string long_name(GDEFSTOR_SCHEMA_COMPONENT_MAX, 'a');
  EXPECT_EQ(GDEFSTOR_OK, gdefstor_schema_parse((long_name + "/1").c_str(),
      long_name.size() + 2, nullptr, nullptr, nullptr));
  EXPECT_EQ(GDEFSTOR_ERR_INVALID, gdefstor_schema_parse(
      (long_name + "a/1").c_str(), long_name.size() + 3, nullptr, nullptr,
      nullptr));
  ASSERT_EQ(GDEFSTOR_OK, PopulateStamped(store));
  std::string before = snapshot_fixture::Dump(store, kTenant,
      GDEFSTOR_MODEL_TRUTH);
  for (const char * bad : {"", "blog", "blog/0"}) {
    EXPECT_EQ(GDEFSTOR_ERR_INVALID, snapshot_fixture::InWrite(store, kTenant,
        [&](GDEFSTOR_Write * w) {
      GDEFSTOR_RevisionMeta m = snapshot_fixture::Meta("u1", 2000);
      m.schema = bad;
      m.schema_len = std::strlen(bad);
      return gdefstor_entity_remove_language(w, "p1", 2, 3, &m, "en", 2,
          nullptr);
    })) << bad;
    EXPECT_EQ(GDEFSTOR_ERR_INVALID, snapshot_fixture::InWrite(store, kTenant,
        [&](GDEFSTOR_Write * w) {
      return gdefstor_record_put(w, "core.x", 6, "k", 1, bad,
          std::strlen(bad), nullptr, 0);
    })) << bad;
    EXPECT_EQ(GDEFSTOR_ERR_INVALID, snapshot_fixture::InWrite(store, kTenant,
        [&](GDEFSTOR_Write * w) {
      return gdefstor_draft_put(w, nullptr, 0, "p1", 2, 3, bad,
          std::strlen(bad), nullptr, 0);
    })) << bad;
  }
  EXPECT_EQ(before, snapshot_fixture::Dump(store, kTenant,
      GDEFSTOR_MODEL_TRUTH));
  /* Each kind of row in a member without its "schema" is refused, and
   * nothing is imported. */
  auto members = ZipMembers(snapshot_fixture::Export(store, kTenant));
  const std::pair<const char *, const char *> cuts[] = {
      {"model/drafts.json", ",\"schema\":\"blog/2\""},
      {"model/records.json", ",\"schema\":\"core/1\""},
      {"/", ",\"schema\":\"blog/12\""}};
  for (const auto & c : cuts) {
    const char * stamp = c.second;
    auto cut = members;
    bool changed = false;
    for (auto & m : cut) {
      size_t at = m.second.find(stamp);
      if (m.first.find(c.first) != std::string::npos &&
          at != std::string::npos) {
        m.second.erase(at, std::strlen(stamp));
        changed = true;
        break;
      }
    }
    ASSERT_TRUE(changed) << stamp;
    std::string why;
    EXPECT_EQ(GDEFSTOR_ERR_CORRUPT,
        snapshot_fixture::Import(copy, kTenant, ZipOf(cut), &why)) << stamp;
    EXPECT_EQ("", snapshot_fixture::Dump(copy, kTenant, GDEFSTOR_MODEL_TRUTH));
    /* And one that says an empty stamp is refused as well: a snapshot is the
     * rows of a store that has no such row to give. */
    auto blank = members;
    for (auto & m : blank) {
      size_t at = m.second.find(stamp);
      if (m.first.find(c.first) != std::string::npos &&
          at != std::string::npos) {
        m.second.replace(at, std::strlen(stamp), ",\"schema\":\"\"");
        break;
      }
    }
    EXPECT_EQ(GDEFSTOR_ERR_CORRUPT,
        snapshot_fixture::Import(copy, kTenant, ZipOf(blank), &why)) << stamp;
    EXPECT_EQ("", snapshot_fixture::Dump(copy, kTenant, GDEFSTOR_MODEL_TRUTH));
  }
}

/* A version's order key is a finite number. A snapshot whose "order" says
 * infinity or NaN (every exponent bit set, either sign, any payload) is
 * refused as corrupt and nothing is imported; the same member with a finite
 * key in its place imports, which shows the edit reached the key. */
TEST_F(ModelSnapshot, ANonFiniteOrderKeyIsRefusedAndNothingIsImported) {
  ASSERT_EQ(GDEFSTOR_OK, PopulateStamped(store));
  auto members = ZipMembers(snapshot_fixture::Export(store, kTenant));
  const std::string key = "\"order\":\"";
  auto with_order = [&](const std::string & hex) {
    auto edited = members;
    bool changed = false;
    for (auto & m : edited) {
      size_t at = m.second.find(key);
      if (at != std::string::npos && at + key.size() + 16 <= m.second.size()) {
        m.second.replace(at + key.size(), 16, hex);
        changed = true;
        break;
      }
    }
    EXPECT_TRUE(changed);
    return ZipOf(edited);
  };
  for (const char * bad : {"7ff0000000000000", "fff0000000000000",
           "7ff8000000000000", "fff8000000000001", "7fffffffffffffff"}) {
    std::string why;
    EXPECT_EQ(GDEFSTOR_ERR_CORRUPT, snapshot_fixture::Import(copy, kTenant,
        with_order(bad), &why)) << bad;
    EXPECT_EQ("", snapshot_fixture::Dump(copy, kTenant, GDEFSTOR_MODEL_TRUTH))
        << bad;
  }
  std::string why;
  EXPECT_EQ(GDEFSTOR_OK, snapshot_fixture::Import(copy, kTenant,
      with_order("3ff0000000000000"), &why)) << why;
}

/* Every allocation an export or an import makes may fail: each failure is
 * reported (::GDEFSTOR_ERR_OOM), an export that failed returns nothing, and
 * an import that failed writes nothing - the next attempt would be refused
 * as an import into a tenant that is not empty if it had - so the attempt
 * after the last failure imports the whole snapshot. Leaks are the
 * sanitizer arm's to find. (A tenant whose first write failed may not be
 * readable until a write succeeds on some backends, so the tenant is not
 * dumped between attempts.) */
TEST(ModelSnapshotOom, EveryAllocationFailureIsReportedAndWritesNothing) {
  OomCount count;
  GCU_Allocator alloc;
  count.base = gcu_allocator_default();
  alloc.ctx = &count;
  alloc.malloc_fn = oom_malloc;
  alloc.calloc_fn = oom_calloc;
  alloc.realloc_fn = oom_realloc;
  alloc.free_fn = oom_free;
  const GDEFSTOR_Allocator * a =
      reinterpret_cast<const GDEFSTOR_Allocator *>(&alloc);
  GDEFSTOR_Store * src = nullptr;
  GDEFSTOR_Store * dst = nullptr;
  ASSERT_EQ(GDEFSTOR_OK, ModelOpen(&src, a));
  ASSERT_EQ(GDEFSTOR_OK, snapshot_fixture::Populate(src, kTenant, true));
  std::string want = snapshot_fixture::Export(src, kTenant);
  ASSERT_FALSE(want.empty());
  auto import = [&](GDEFSTOR_Store * into) {
    char * why = nullptr;
    size_t why_len = 0;
    GDEFSTOR_Result rc = gdefstor_snapshot_import_explain(into, kTenant, 2,
        reinterpret_cast<const uint8_t *>(want.data()), want.size(), nullptr,
        &why, &why_len);
    gdefstor_bytes_free(a, why);
    return rc;
  };
  /* How many allocations each makes when none fails. A backend may get
   * past a failed allocation it can do without (a cache entry), so the
   * whole budget is walked, not only up to the first success. */
  long base = count.calls;
  {
    uint8_t * zip = nullptr;
    size_t len = 0;
    ASSERT_EQ(GDEFSTOR_OK, gdefstor_snapshot_export_at(src, kTenant, 2,
        nullptr, 1234, &zip, &len));
    gdefstor_bytes_free(a, zip);
  }
  long export_budget = count.calls - base;
  ASSERT_EQ(GDEFSTOR_OK, ModelOpen(&dst, a));
  base = count.calls;
  ASSERT_EQ(GDEFSTOR_OK, import(dst));
  long import_budget = count.calls - base;
  ModelClose(dst);
  long exports = 0;
  for (long i = 1; i <= export_budget; i++) {
    uint8_t * zip = nullptr;
    size_t len = 0;
    count.fail_at = count.calls + i;
    GDEFSTOR_Result rc = gdefstor_snapshot_export_at(src, kTenant, 2, nullptr,
        1234, &zip, &len);
    count.fail_at = 0;
    if (rc == GDEFSTOR_OK) {
      EXPECT_EQ(want, std::string(reinterpret_cast<const char *>(zip), len))
          << "export, allocation " << i;
      gdefstor_bytes_free(a, zip);
      continue;
    }
    exports += 1;
    ASSERT_EQ(GDEFSTOR_ERR_OOM, rc) << "export, allocation " << i << ": "
                                    << gdefstor_result_string(rc);
    ASSERT_EQ(nullptr, zip);
  }
  /* An import that failed wrote nothing: the next attempt into the same
   * tenant would be refused as one into a tenant that is not empty if it
   * had. One that got past its failure is a whole import; the walk goes on
   * in a new store. (A tenant whose first write failed may not be readable
   * until a write succeeds on some backends, so it is not dumped between
   * attempts.) */
  long imports = 0;
  ASSERT_EQ(GDEFSTOR_OK, ModelOpen(&dst, a));
  for (long i = 1; i <= import_budget; i++) {
    count.fail_at = count.calls + i;
    GDEFSTOR_Result rc = import(dst);
    count.fail_at = 0;
    if (rc == GDEFSTOR_OK) {
      ModelClose(dst);
      dst = nullptr;
      ASSERT_EQ(GDEFSTOR_OK, ModelOpen(&dst, a));
      continue;
    }
    imports += 1;
    ASSERT_EQ(GDEFSTOR_ERR_OOM, rc) << "import, allocation " << i << ": "
                                    << gdefstor_result_string(rc);
  }
  ASSERT_EQ(GDEFSTOR_OK, import(dst));
  std::printf("snapshot allocation failures: %ld of %ld in export, %ld of "
              "%ld in import\n",
      exports, export_budget, imports, import_budget);
  EXPECT_GT(exports, 100);
  EXPECT_GT(imports, 100);
  std::string truth = snapshot_fixture::Dump(src, kTenant, GDEFSTOR_MODEL_TRUTH);
  EXPECT_FALSE(Lines(truth, 'B').empty());
  std::string want_back;
  {
    std::istringstream in(truth);
    std::string line;
    while (std::getline(in, line)) {
      if (!line.empty() && line[0] != 'B') {
        want_back += line + "\n";
      }
    }
  }
  EXPECT_EQ(want_back,
      snapshot_fixture::Dump(dst, kTenant, GDEFSTOR_MODEL_TRUTH));
  ModelClose(dst);
  ModelClose(src);
}

/* The item object of @p body beginning at or after @p start: its end. */
inline size_t ObjectEnd(const std::string & body, size_t start) {
  int depth = 0;
  for (size_t i = start; i < body.size(); i++) {
    depth += body[i] == '{' ? 1 : (body[i] == '}' ? -1 : 0);
    if (depth == 0) {
      return i + 1;
    }
  }
  return std::string::npos;
}

/* Translation rows must stand on their language's root row and on the shared
 * item, be of another language than the source, say a source revision no
 * later than their own, and hold translatable values only; an entity's source
 * language comes with its first revision. Each edit of an archive that
 * imports is refused and writes nothing. */
TEST_F(ModelSnapshot, ATranslationRowWithoutItsBaseIsRefused) {
  ASSERT_EQ(GDEFSTOR_OK, Declare("site.menu", {
      F("code", GDEFSTOR_FIELD_TEXT),
      G("dishes", GDEFSTOR_FIELD_MULTIPLE,
          {F("name", GDEFSTOR_FIELD_TEXT, GDEFSTOR_FIELD_TRANSLATABLE)})}));
  ASSERT_EQ(GDEFSTOR_OK, Create("site.menu", "m1"));
  Node en;
  en.Set("code", Text("k"));
  en.Add("dishes").Set("name", Text("soup"));
  ASSERT_EQ(GDEFSTOR_OK, SaveTreeAs(store, "m1", 0, "en", Build(en)));
  Node fr;
  GDEFSTOR_Tree * t = nullptr;
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_entity_tree(store, kTenant, 2, "m1", 2, "en",
      2, 0, &t));
  Node x;
  x.id = Read(t).kids["dishes"][0].id;
  gdefstor_tree_free(t);
  x.Set("name", Text("soupe"));
  fr.Add("dishes", x);
  ASSERT_EQ(GDEFSTOR_OK, SaveTreeAs(store, "m1", 1, "fr", Build(fr)));
  const auto members = ZipMembers(snapshot_fixture::Export(store, kTenant));
  std::string why;
  /* The row of @p lang and @p item (0: the root) removed, or one text of it
   * replaced. */
  auto edited = [&](const std::string & lang, bool root,
      const std::string & from, const std::string & to) {
    auto out = members;
    bool changed = false;
    for (auto & m : out) {
      const std::string key = "{\"lang\":\"" + lang + "\",\"group\":" +
          (root ? "0," : "");
      size_t at = m.second.find(key);
      while (at != std::string::npos && !root &&
             m.second.compare(at + key.size(), 2, "0,") == 0) {
        at = m.second.find(key, at + 1);
      }
      if (at == std::string::npos) {
        continue;
      }
      size_t end = ObjectEnd(m.second, at);
      std::string row = m.second.substr(at, end - at);
      if (from.empty()) {
        if (m.second[end] == ',') {
          end += 1;
        }
        else if (m.second[at - 1] == ',') {
          at -= 1;
        }
        m.second.erase(at, end - at);
      }
      else {
        size_t in = row.find(from);
        EXPECT_NE(std::string::npos, in) << from << " in " << row;
        if (in == std::string::npos) {
          return out;
        }
        m.second.replace(at + in, from.size(), to);
      }
      changed = true;
      break;
    }
    EXPECT_TRUE(changed) << lang << " " << from;
    return out;
  };
  const struct {
    const char * what;
    std::vector<std::pair<std::string, std::string>> zip;
  } cases[] = {
      {"no root row of the language", edited("fr", true, "", "")},
      {"no shared item", edited("", false, "", "")},
      {"the source language", edited("fr", false, "\"lang\":\"fr\"",
          "\"lang\":\"en\"")},
      {"no source revision", edited("fr", false, "\"srev\":2", "\"srev\":0")},
      {"a later source revision",
          edited("fr", false, "\"srev\":2", "\"srev\":3")},
  };
  for (const auto & c : cases) {
    EXPECT_EQ(GDEFSTOR_ERR_CORRUPT,
        snapshot_fixture::Import(copy, kTenant, ZipOf(c.zip), &why)) << c.what;
    EXPECT_EQ("", snapshot_fixture::Dump(copy, kTenant, GDEFSTOR_MODEL_TRUTH))
        << c.what;
  }
  auto replaced = [&](const std::string & from, const std::string & to) {
    auto out = members;
    bool changed = false;
    for (auto & m : out) {
      size_t at = m.second.find(from);
      if (at != std::string::npos) {
        m.second.replace(at, from.size(), to);
        changed = true;
        break;
      }
    }
    EXPECT_TRUE(changed) << from;
    return out;
  };
  /* A shared value on a translation row, and a source with no revision or a
   * revision with no source. */
  auto shared = edited("fr", false, "\"values\":{",
      "\"values\":{\"code\":\"k\",");
  EXPECT_EQ(GDEFSTOR_ERR_CORRUPT,
      snapshot_fixture::Import(copy, kTenant, ZipOf(shared), &why));
  EXPECT_EQ(GDEFSTOR_ERR_CORRUPT, snapshot_fixture::Import(copy, kTenant,
      ZipOf(replaced("\"source\":\"en\"", "\"source\":\"\"")), &why));
  EXPECT_EQ("", snapshot_fixture::Dump(copy, kTenant, GDEFSTOR_MODEL_TRUTH));
  EXPECT_EQ(GDEFSTOR_OK,
      snapshot_fixture::Import(copy, kTenant, ZipOf(members), &why))
      << why;
}

/* A query that falls back takes a list's marker for the list, so an archive
 * with an item of a per-language list and no marker for it, the source's or a
 * translation's, is refused. */
TEST_F(ModelSnapshot, AListItemWithoutItsMarkerIsRefused) {
  ASSERT_EQ(GDEFSTOR_OK, Declare("site.words", {F("words",
      GDEFSTOR_FIELD_TEXT,
      GDEFSTOR_FIELD_MULTIPLE | GDEFSTOR_FIELD_PER_LANGUAGE)}));
  ASSERT_EQ(GDEFSTOR_OK, Create("site.words", "w1"));
  Node en;
  en.Add("words", One(Text("a")));
  ASSERT_EQ(GDEFSTOR_OK, SaveTreeAs(store, "w1", 0, "en", Build(en)));
  Node fr;
  fr.Add("words", One(Text("b")));
  ASSERT_EQ(GDEFSTOR_OK, SaveTreeAs(store, "w1", 1, "fr", Build(fr)));
  const auto members = ZipMembers(snapshot_fixture::Export(store, kTenant));
  const std::string marker = "\"words\":true";
  std::string why;
  int cases = 0;
  for (int skip = 0; skip < 2; skip++) {
    auto out = members;
    int seen = 0;
    for (auto & m : out) {
      for (size_t at = m.second.find(marker); at != std::string::npos;
           at = m.second.find(marker, at + 1)) {
        if (seen++ == skip) {
          m.second.erase(at, marker.size());
          cases++;
          break;
        }
      }
      if (seen > skip) {
        break;
      }
    }
    EXPECT_EQ(GDEFSTOR_ERR_CORRUPT,
        snapshot_fixture::Import(copy, kTenant, ZipOf(out), &why)) << skip;
  }
  EXPECT_EQ(2, cases);
  EXPECT_EQ(GDEFSTOR_OK,
      snapshot_fixture::Import(copy, kTenant, ZipOf(members), &why)) << why;
}
