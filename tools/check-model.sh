#!/bin/sh
#
# SPDX-License-Identifier: LGPL-3.0-only
#
# Show that each defect planted in the entity port (model.h) turns a named
# entity conformance test red. The port decides what every write means - which
# items changed, their order keys, the base revision, retired fields - and
# holds the reference query engine every backend's answer must equal, so a
# defect here is a defect on every backend. The suite runs here against this
# repository's scratch backend (tests/conformance/test_model.cpp); the
# defects that live in a backend are planted in that backend's repository.
#
# Usage: check-model.sh <make> <build-dir> [make args]

set -u

MAKE="${1:?usage: check-model.sh <make> <build-dir> [make args]}"
BUILD_DIR="${2:?usage: check-model.sh <make> <build-dir> [make args]}"
shift 2

. tools/plant-lib.sh
plant_setup "$MAKE" "$BUILD_DIR" "$@"
plant_control testModel 'Model*'

# A save that changes nothing writes a revision anyway.
plant noop-adds-revision src/model.c testModel \
  'ModelSave.SameTreeWritesNothing ModelSweep.RandomHistoriesMatchAnIndependentModel' \
  '  if (s->nclose == 0 && s->ninsert == 0) {' \
  '  if (0) {'

# An item that did not change gets a new version anyway.
plant unchanged-item-rewritten src/model.c testModel \
  'ModelSave.UnchangedItemIsNotRewritten ModelSweep.RandomHistoriesMatchAnIndependentModel' \
  '          b->srev == x->srev && cols_same(x, b)) {' \
  '          b->srev == x->srev && cols_same(x, b) && 0) {'

# A write built on a revision that is no longer the newest is accepted.
plant stale-base-accepted src/model.c testModel \
  'ModelSave.StaleBaseIsAConflictAndWritesNothing ModelSweep.RandomHistoriesMatchAnIndependentModel' \
  '  if (e->revision != base_revision) {' \
  '  if (e->revision != base_revision && 0) {'

# A draft is applied on whatever the head is now, not on its base.
plant draft-on-moved-head src/model.c testModel \
  'ModelDraft.AppliedOnAMovedHeadIsRefused' \
  '  if (rc == GDEFSTOR_OK && e.revision != c.base) {' \
  '  if (rc == GDEFSTOR_OK && 0) {'

# Renumbering spread over revisions: only half the siblings are renumbered in
# the revision that needed it.
plant renumber-partial src/model.c testModel \
  'ModelOrder.RenumberingHappensInOneRevision' \
  '      for (k = 0; k < m; k++) {
        s->t[run[k]].order = (double)(k + 1);' \
  '      for (k = 0; k < m / 2; k++) {
        s->t[run[k]].order = (double)(k + 1);'

# Renumbering put off until keys collide, so revisions hold siblings closer
# than the epsilon and the renumbering lands in a later one.
plant renumber-deferred src/model.c testModel \
  'ModelOrder.RenumberingHappensInOneRevision' \
  '    if (!(gap >= GDEFSTOR_MODEL_ORDER_EPSILON)) {' \
  '    if (!(gap > 0.0)) {'

# A retired field's stored value is not carried into the next revision.
plant retired-data-lost src/model.c testModel \
  'ModelDeclare.RetiredFieldDataStaysReadable ModelSweep.RandomHistoriesMatchAnIndependentModel' \
  '          x->cols[c] = *base_col(b, c);' \
  '          (void)b;'

# A field's type changed in place.
plant type-change-accepted src/type.c testModel \
  'ModelDeclare.ChangingATypeIsRefused' \
  '    if (s->type != o->type || s->scale != o->scale ||' \
  '    if (s->scale != o->scale ||'

# The last clause of an AND ignored.
plant and-drops-last-clause src/model_query.c testModel \
  'ModelQuery.AndUsesEveryClause ModelSweep.RandomHistoriesMatchAnIndependentModel' \
  '      if (!r) {
        size_t j;
        for (j = i + 1; j < n->child_count; j++) {
          e->exists_at += exists_below(n->children[j]);
        }
        *out = 0;' \
  '      if (!r && i + 1 < n->child_count) {
        size_t j;
        for (j = i + 1; j < n->child_count; j++) {
          e->exists_at += exists_below(n->children[j]);
        }
        *out = 0;'

# The total counted before the filter: every entity scanned, not every match.
plant count-before-filter src/model_query.c testModel \
  'ModelQuery.TotalCountsMatchesNotScanned ModelSweep.RandomHistoriesMatchAnIndependentModel' \
  '  if (holds) {
    e->total += 1;' \
  '  e->total += 1;
  if (holds) {'

# The final tiebreak removed: equal keys come out in the backend's order.
plant no-tiebreak src/model_query.c testModel \
  'ModelQuery.TiebreakIsTheRow ModelSweep.RandomHistoriesMatchAnIndependentModel' \
  '  return x->row < y->row ? -1 : (x->row > y->row ? 1 : 0);' \
  '  return 0;'

# A blind row written for an unchanged value: an item the save leaves as it
# is gets a row for a version that is never written (story S5a).
plant blind-row-for-unchanged src/model.c testModel \
  'ModelBlind.AnUnchangedValueWritesNoBlindRow' \
  '        /* Unchanged: no new version, so no blind row either. */
        continue;' \
  '        blinds_of(s, x, 0, NULL);
        continue;'

# Blind equality in the reference engine matching an older version: a row is
# taken for the item, whichever version of it the row indexes.
plant blind-older-version src/model_query.c testModel \
  'ModelBlind.EqualityMatchesOnlyTheCurrentVersion ModelBlind.ARevertBringsBackTheBlindRowsOfTheValuesItRestores' \
  '    if (held->from == b->from &&
        same_lang(held->lang, held->lang_len, b->lang, b->lang_len)) {' \
  '    if (same_lang(held->lang, held->lang_len, b->lang, b->lang_len)) {'

# A blind row put back for a version that does not exist: the item's version
# that holds at that revision is taken, whichever revision it began in, so
# the row indexes a valid_from no version has (story S6c).
plant blind-put-any-version src/model.c testModel \
  'ModelBlindPut.APutForNoSuchVersionIsRefused' \
  '    if (x->item == item && x->from == valid_from && x->group == group &&' \
  '    if (x->item == item && x->group == group &&'

# A query reading another language: the reference engine keeps every
# language's items, so a field predicate or a sort sees them all (story S6a2).
plant language-other-read src/model_query.c testModel \
  'ModelLanguage.AQueryReadsItsOrderAndThenTheSource ModelSharedSweep.SeededHistoriesAgreeWithAModel' \
  '    if (localized ? !list_shown(&r, it) : it->lang_len != 0) {' \
  '    if (localized && !list_shown(&r, it)) {'

# A translatable field with no value in any language of the order reads as
# absent, not as the source's.
plant language-missing-is-no-value src/model_query.c testModel \
  'ModelLanguage.AnEntityWithNoTreeInTheLanguageIsReadFromItsSource' \
  '      return tr;
    }
  }
  return base;' \
  '      return tr;
    }
  }
  if (r->n > 0) {
    static const SItem none;
    return &none;
  }
  return base;'

# The source does not stop the order: a language after it is consulted.
plant source-does-not-stop-the-order src/model_query.c testModel \
  'ModelFallback.EachValueFallsBackOnItsOwnAndTheSourceStopsTheOrder' \
  '  r.n = 0;
  while (r.n < n && !same_lang(order[r.n].tag, order[r.n].len, s->source,
                        s->source_len)) {
    r.n += 1;
  }' \
  '  r.n = n;'

# A blind match on a value that is not the one shown: a blind row of the
# source's value counts beside a translation's.
plant hidden-value-blind-matched src/model_query.c testModel \
  'ModelLanguageBlind.BlindRowsAndSubjectsNameTheirLanguage' \
  '    if (held->from == b->from &&
        same_lang(held->lang, held->lang_len, b->lang, b->lang_len)) {' \
  '    if (held->from == b->from ||
        !same_lang(held->lang, held->lang_len, b->lang, b->lang_len)) {'

# An unchanged row rewritten: a save gets a new version of its first row
# whether or not that row changed.
plant unchanged-language-rewritten src/model.c testModel \
  'ModelLanguage.ChangingOneLanguageWritesOnlyItsItems' \
  '          b->srev == x->srev && cols_same(x, b)) {' \
  '          b->srev == x->srev && cols_same(x, b) && i != 0) {'

# A current-table row exported: the snapshot also takes the current tables'
# items, which are derived, beside the truth's (story S6a3).
plant snapshot-exports-current src/model_snapshot.c testModel \
  'ModelSnapshot.HoldsTheTruthAndNoDerivedRow' \
  '  rc = store->model.dump(store->model.ctx, tenant, tenant_len,
      GDEFSTOR_MODEL_TRUTH, &v);
  if (rc == GDEFSTOR_OK) {
    rc = link_rows(m);
  }' \
  '  rc = store->model.dump(store->model.ctx, tenant, tenant_len,
      GDEFSTOR_MODEL_TRUTH, &v);
  if (rc == GDEFSTOR_OK) {
    size_t ne = m->nents;
    rc = store->model.dump(store->model.ctx, tenant, tenant_len,
        GDEFSTOR_MODEL_CURRENT, &v);
    while (m->nents > ne) {
      m->nents -= 1;
      gcu_allocator_free(m->alloc, m->ents[m->nents].type);
      gcu_allocator_free(m->alloc, m->ents[m->nents].pid);
      gcu_allocator_free(m->alloc, m->ents[m->nents].creator);
    }
  }
  if (rc == GDEFSTOR_OK) {
    rc = link_rows(m);
  }'

# An item version's valid_from changed on import: a version that revision 1
# wrote and nothing closed comes back as written by revision 2.
plant snapshot-import-moves-valid-from src/model_snapshot.c testModel \
  'ModelSnapshot.EveryRevisionReadsBackAsOfAfterImport ModelSnapshot.ARoundTripKeepsEveryTruthRow' \
  '    rc = read_order(it, &x->order);' \
  '    if (x->from == 1 && x->to == 0 && e->revision > 1) {
      x->from = 2;
    }
    rc = read_order(it, &x->order);'

# A language dropped: the export keeps only the versions in the language of
# the first version it met.
plant snapshot-drops-a-language src/model_snapshot.c testModel \
  'ModelSnapshot.EveryLanguageComesBack' \
  '  /* Trailing no-values are not stored differences (model.md). */' \
  '  if (m->nvers > 0 && !same(i->language, i->language_len, m->vers[0].lang,
                         m->vers[0].lang_len)) {
    return GDEFSTOR_OK;
  }
  /* Trailing no-values are not stored differences (model.md). */'

# An import into a tenant that already holds entity truth accepted.
plant snapshot-import-into-non-empty src/snapshot.c testModel \
  'ModelSnapshot.ImportIntoANonEmptyTenantIsRefusedInWords' \
  '  if (rc == GDEFSTOR_OK && !empty) {' \
  '  if (0) {'

# A snapshot member without its format (story S9): an entity's member is
# written without "format":"defiant-revision/1".
plant snapshot-member-without-format src/model_snapshot.c testModel \
  'ModelSnapshot.EveryEntityMemberSaysItsFormat' \
  '    j_lit(&j, "{\"format\":\"" REVISION_FORMAT "\",\"type\":");' \
  '    j_lit(&j, "{\"type\":");'

# An order key that is infinity or NaN is read as a number and accepted.
plant snapshot-accepts-a-non-finite-order src/model_snapshot.c testModel \
  'ModelSnapshot.ANonFiniteOrderKeyIsRefusedAndNothingIsImported' \
  '  return ((bits >> 52) & 0x7ffu) != 0x7ffu ? GDEFSTOR_OK : GDEFSTOR_ERR_CORRUPT;' \
  '  return GDEFSTOR_OK;'

# A reader accepting another version (story S9), twice: an entity's member
# read whatever defiant-revision version it says, and a manifest whatever
# defiant-snapshot version.
plant revision-reader-takes-another-version src/model_snapshot.c testModel \
  'ModelSnapshot.ASnapshotOrMemberAtAnotherVersionIsRefusedInWords' \
  '  if (!same(p, n, REVISION_FORMAT, strlen(REVISION_FORMAT))) {' \
  '  if (!(n > strlen(REVISION_PREFIX) &&
          memcmp(p, REVISION_PREFIX, strlen(REVISION_PREFIX)) == 0)) {'

plant snapshot-reader-takes-another-version src/snapshot.c testModel \
  'ModelSnapshot.ASnapshotOrMemberAtAnotherVersionIsRefusedInWords' \
  '  if (len == name_len + 2 && text[name_len + 1] == '"'"'1'"'"') {' \
  '  if (len >= name_len + 2) {'

# A counter reset on import: a caller's counter comes back at 0.
plant snapshot-import-resets-a-counter src/model_snapshot.c testModel \
  'ModelSnapshot.CountersContinueAndOutboxRowsKeepTheirPlace' \
  '        c->name, c->name_len, c->value);' \
  '        c->name, c->name_len,
        c->kind == GDEFSTOR_MODEL_COUNTER ? 0 : c->value);'

# An operand flagged to read the source read in the query's order instead: a
# relation kept in one language, or a grant beside a list in another.
plant source-flag-ignored src/model_query.c testModel \
  'ModelQuery.AnOperandFlaggedSourceReadsTheSourceWhateverTheOrder' \
  '  view = &s->view[(o->flags & GDEFSTOR_QUERY_SOURCE) != 0 ? VIEW_SOURCE
                                                          : VIEW_ORDER];' \
  '  view = &s->view[VIEW_ORDER];'

# A flagged field with no value read as no value, not as the empty text.
plant empty-if-none-ignored src/model_query.c testModel \
  'ModelQuery.EmptyIfNoneReadsNoValueAsTheEmptyText' \
  '    if (out->n == 0 && (o->flags & GDEFSTOR_QUERY_EMPTY_IF_NONE) != 0) {' \
  '    if (out->n == 0 && (o->flags & GDEFSTOR_QUERY_EMPTY_IF_NONE) != 0 && 0) {'

# FIRST sorts by whichever item the scan meets first, not the first in order.
plant first-is-any-item src/model_query.c testModel \
  'ModelQuery.FirstSortsAMultipleByItsFirstItem' \
  '    if (best == NULL || it->order < best->order ||
        (it->order == best->order && it->item < best->item)) {' \
  '    if (best == NULL) {'

# REVISION_WHO reads the entity'"'"'s creator instead of the newest author.
plant revision-who-is-the-creator src/model_query.c testModel \
  'ModelQuery.RevisionWhoIsTheNewestRevisionsAuthor' \
  '      out->own.bytes = (const uint8_t *)s->rwho;
      out->own.len = s->rwho_len;' \
  '      out->own.bytes = (const uint8_t *)s->creator;
      out->own.len = s->creator_len;'

# AS_TEXT leaves a reference a reference, so it never meets text.
plant as-text-ignored src/model_query.c testModel \
  'ModelQuery.AsTextComparesAReferenceWithText' \
  '    out->type = GDEFSTOR_FIELD_TEXT;
  }
  return GDEFSTOR_OK;' \
  '  }
  return GDEFSTOR_OK;'

# An import that writes every revision back at one stamp, the entity's
# newest, so history loses the versions it was written at (AD-15).
plant snapshot-import-restamps-history src/model_snapshot.c testModel \
  'ModelSnapshot.EveryRowKeepsItsSchemaStampThroughAnExportAndAnImport' \
  '    rev.schema = sr->schema;
    rev.schema_len = sr->schema_len;' \
  '    rev.schema = m->revs[e->rev0 + e->nrev - 1].schema;
    rev.schema_len = m->revs[e->rev0 + e->nrev - 1].schema_len;'

# A draft applied as data of the apply's stamp, not of the shape the draft
# was written in.
plant draft-applied-at-the-callers-stamp src/model.c testModel \
  'ModelSnapshot.EveryRowKeepsItsSchemaStampThroughAnExportAndAnImport' \
  '  stamped.schema = c.schema;
  stamped.schema_len = c.schema_len;' \
  '  stamped.schema = meta->schema;
  stamped.schema_len = meta->schema_len;'

# The writer queue admitting a second writer of a tenant while the first is
# open (store.h): writes to one tenant stop being serializable.
plant second-writer-admitted src/store.c testModel \
  'ModelWriters.ASecondWriterOnAFiberParksUntilTheFirstCommits' \
  '    if (!gate->held) {
      break;
    }' \
  '    if (1) {
      break;
    }'

# A backend that gives up a revision, a draft or a record with an empty
# schema stamp is corrupt. Every row is written with a stamp, so none can lack
# one; a port that let the empty one through would hand a reader a row whose
# shape it cannot know. One plant for each place a backend's row is taken: the
# read, and the export that copies it into a snapshot.
plant empty-revision-stamp-accepted src/model.c testModel \
  'ModelBackendStamp.AnEmptyRevisionStampIsCorrupt' \
  '  if (!langs_text_ok(r->languages, r->languages_len) ||
      !gdefstor_schema_ok(r->schema, r->schema_len)) {' \
  '  if (!langs_text_ok(r->languages, r->languages_len) ||
      (r->schema_len != 0 && !gdefstor_schema_ok(r->schema, r->schema_len))) {'

plant empty-draft-stamp-accepted src/model.c testModel \
  'ModelBackendStamp.AnEmptyDraftStampIsCorrupt' \
  '  if (!gdefstor_schema_ok(d->schema, d->schema_len)) {
    return GDEFSTOR_ERR_CORRUPT;
  }
  c->type = ' \
  '  if (d->schema_len != 0 && !gdefstor_schema_ok(d->schema, d->schema_len)) {
    return GDEFSTOR_ERR_CORRUPT;
  }
  c->type = '

plant empty-record-stamp-accepted src/system.c testModel \
  'ModelBackendStamp.AnEmptyRecordStampIsCorrupt' \
  '      !gdefstor_schema_ok(r->schema, r->schema_len)) {
    return GDEFSTOR_ERR_CORRUPT;
  }
  memcpy(c->schema' \
  '      (r->schema_len != 0 && !gdefstor_schema_ok(r->schema, r->schema_len))) {
    return GDEFSTOR_ERR_CORRUPT;
  }
  memcpy(c->schema'

plant empty-record-stamp-listed src/system.c testModel \
  'ModelBackendStamp.AnEmptyRecordStampIsCorrupt' \
  '                       r->key_len) >= 0) ||
      !gdefstor_schema_ok(r->schema, r->schema_len)) {' \
  '                       r->key_len) >= 0) ||
      (r->schema_len != 0 && !gdefstor_schema_ok(r->schema, r->schema_len))) {'

plant empty-revision-stamp-exported src/model_snapshot.c testModel \
  'ModelBackendStamp.AnEmptyRevisionStampIsCorrupt' \
  '  if (!gdefstor_schema_ok(r->schema, r->schema_len)) {
    return GDEFSTOR_ERR_CORRUPT;
  }
  rc = GROW(m, revs);' \
  '  rc = GROW(m, revs);'

plant empty-draft-stamp-exported src/model_snapshot.c testModel \
  'ModelBackendStamp.AnEmptyDraftStampIsCorrupt' \
  '  if (!gdefstor_schema_ok(d->schema, d->schema_len)) {
    return GDEFSTOR_ERR_CORRUPT;
  }
  rc = GROW(m, drafts);' \
  '  rc = GROW(m, drafts);'

plant empty-record-stamp-exported src/model_snapshot.c testModel \
  'ModelBackendStamp.AnEmptyRecordStampIsCorrupt' \
  '  if (r == NULL || (r->bytes == NULL && r->len != 0) ||
      !gdefstor_schema_ok(r->schema, r->schema_len)) {
    return GDEFSTOR_ERR_CORRUPT;
  }
  rc = GROW(m, recs);' \
  '  if (r == NULL || (r->bytes == NULL && r->len != 0)) {
    return GDEFSTOR_ERR_CORRUPT;
  }
  rc = GROW(m, recs);'

# A snapshot row with an empty stamp read as though it were a stamp.
plant empty-stamp-imported src/model_snapshot.c testModel \
  'ModelSnapshot.AStampIsRequiredAndOnlyAStampIsTaken' \
  '         gdefstor_schema_ok(*out, *out_len);' \
  '         (*out_len == 0 || gdefstor_schema_ok(*out, *out_len));'

# A removed item's translations stay open: only the root's translation and the
# rows of the source close.
plant translation-left-open src/model.c testModel \
  'ModelShared.AnItemIsStoredOnceAndItsTranslationClosesWithIt' \
  '    if (!s->used[i]) {
      close_row(s, &s->base.v[i]);' \
  '    if (!s->used[i] &&
        (s->base.v[i].lang_len == 0 || s->base.v[i].group == 0)) {
      close_row(s, &s->base.v[i]);'

# A translation's tree writes a shared value instead of being refused.
plant translation-changes-shared src/model.c testModel \
  'ModelShared.ATranslationMayNotChangeWhatIsShared' \
  '    if (!translatable) {
      if (!(b != GDEFSTOR_NONE &&' \
  '    if (!translatable) {
      if (t != GDEFSTOR_NONE) {
        s->t[t].cols[col] = v;
      }
      continue;
      if (!(b != GDEFSTOR_NONE &&'

# The marker of a list that exists is not stored, so an empty list reads as an
# absent one.
plant marker-ignored src/model.c testModel \
  'ModelShared.AnEmptyListIsNotAnAbsentOne' \
  '    s->t[ti].cols[d->marker].type = GDEFSTOR_FIELD_BOOLEAN;
    s->t[ti].cols[d->marker].integer = 1;' \
  '    s->t[ti].cols[d->marker].integer = 1;'

# A revert records its own revision as what a translation was made from.
plant source-revision-lost-on-revert src/model.c testModel \
  'ModelShared.AStaleTranslationKeepsItsSourceRevision' \
  '  s->t[ti].srev = x->srev;' \
  '  s->t[ti].srev = x->srev != 0 ? s->revision : 0;'

# The stale-object plant. A plant's copy starts from the finished build, so the
# edit has to be compiled into it; this one is made not to be (the object that
# depends on the edit is left looking up to date), and the gate has to refuse it
# as a STALE OBJECT. If it ever passes instead, a warm copy could pass with the
# defect never built in.
plant_stale stale-object src/model.c testModel \
  'ModelBackendStamp.AnEmptyRevisionStampIsCorrupt' \
  '  if (!langs_text_ok(r->languages, r->languages_len) ||
      !gdefstor_schema_ok(r->schema, r->schema_len)) {' \
  '  if (!langs_text_ok(r->languages, r->languages_len) ||
      (r->schema_len != 0 && !gdefstor_schema_ok(r->schema, r->schema_len))) {'

# The commit does not ask the target rule.
plant commit-check-skipped src/model.c testModel \
  'ModelTargets.AValueIsARecordOfAListedType' \
  '    refused = gdefstor_write_check(write, NULL, 0);' \
  '    refused = GDEFSTOR_OK;'

# A draft's references are not read.
plant draft-targets-not-checked src/model.c testModel \
  'ModelTargets.ADraftIsHeldWhenItIsPut' \
  '  if (rc == GDEFSTOR_OK && type_targeted(type)) {
    dc.c = c;' \
  '  if (rc == GDEFSTOR_OK && type_targeted(type) && 0) {
    dc.c = c;'

# The scan of a narrowed field leaves out what the write touched, and what it
# touched is not checked on its own.
plant touched-id-not-checked src/model.c testModel \
  'ModelTargets.ANarrowingIsRefusedWhileAValueStillPointsOutside' \
  '    rc = check_record(c, write->touched.v[i].p, write->touched.v[i].len);' \
  '    rc = GDEFSTOR_OK;'

# A snapshot is imported whatever its references name.
plant snapshot-targets-not-checked src/model_snapshot.c testModel \
  'ModelTargets.ASnapshotWithAValueOutsideItsListIsNotImported' \
  '    rc = check_targets(m, by_pid, reason, cap);' \
  '    rc = ((void)reason, (void)cap, GDEFSTOR_OK);'

# A published record's required values are not read when a write commits.
plant commit-required-skipped src/model.c testModel \
  'ModelRequired.PublishingNeedsThemAtEveryDepth' \
  '    rc = check_present(c, type, &items, e.source, e.source_len);' \
  '    rc = GDEFSTOR_OK;'

# A draft of values left on a record that is not published.
plant unheld-draft-accepted src/model.c testModel \
  'ModelDraft.OnlyAPublishedRecordHoldsADraftOfValues' \
  '  if (d.nparts > 0) {' \
  '  if (0) {'

# A snapshot with such a draft imported.
plant snapshot-unheld-draft-accepted src/model_snapshot.c testModel \
  'ModelTargets.ASnapshotWithADraftOfAnUnpublishedRecordIsNotImported' \
  '  if (rc == GDEFSTOR_OK && n > 0) {' \
  '  if (rc == GDEFSTOR_OK && n > 0 && 0) {'

# The nested query's reference engine: a deleted link row still links.
plant nested-deleted-link-row src/model_nested.c testModel \
  'ModelNested.ALinkRowCountsWhileItIsSavedAndNotDeleted' \
  '    int holds = s->revision > 0 && !s->deleted;' \
  '    int holds = s->revision > 0;'

# A reference to a record that is not present is followed.
plant nested-hidden-reference-followed src/model_nested.c testModel \
  'ModelNested.AHiddenTargetIsOmittedAndNotCounted' \
  '      if (holds) {
        to = rec;
      }' \
  '      if (holds || rec != NONE) {
        to = rec;
      }'

# A list item whose required record is missing is kept.
plant nested-hidden-item-kept src/model_nested.c testModel \
  'ModelNested.AHiddenTargetIsOmittedAndNotCounted' \
  '    if (rc == GDEFSTOR_OK && holds) {
      rc = insts_add(x, out, node, in.rec, in.item);' \
  '    if (rc == GDEFSTOR_OK) {
      rc = insts_add(x, out, node, in.rec, in.item);'

# A list's trim reaches into the filter.
plant nested-trim-filters src/model_nested.c testModel \
  'ModelNested.ATrimKeepsTheMatchingItemsAndTheirParent' \
  '    rc = children(x, &above.v[i], node, out);' \
  '    rc = x->q->nodes[node].trim != NULL
             ? list_of_row(x, &above.v[i], node, out)
             : children(x, &above.v[i], node, out);'

# A list's total counted after its cap.
plant nested-total-after-cap src/model_nested.c testModel \
  'ModelNested.ACapKeepsTheFirstItemsAndCountsThemAll' \
  '      under.list_total = members.n;' \
  '      under.list_total = keep;'

# A list a field condition hides is still read and filtered on.
plant nested-hidden-list-filtered src/model_nested.c testModel \
  'ModelNested.AFieldWhoseConditionIsFalseHasNoValueAnywhere' \
  '  if (rc != GDEFSTOR_OK || (hidden != NULL && hidden[fi])) {
    return rc;
  }' \
  '  if (rc != GDEFSTOR_OK) {
    return rc;
  }'

# No instance at all adds the empty text, as an instance with no value does.
plant nested-empty-for-no-instance src/model_nested.c testModel \
  'ModelNested.APathWithNoValueComparesAsNothingOrTheEmptyText' \
  '  if (rc == GDEFSTOR_OK && none &&' \
  '  if (rc == GDEFSTOR_OK && (none || at.n == 0) &&'

# A sort key read past its field condition.
plant nested-sort-ignores-condition src/model_nested.c testModel \
  'ModelNested.AFieldWhoseConditionIsFalseHasNoValueAnywhere' \
  '        rc = value_at(x, &at.v[0], key, &s.keys[i * count + k], NULL);' \
  '        if (at.v[0].rec != NONE && key->kind == GDEFSTOR_QUERY_FIELD) {
          const GDEFSTOR_Type * pt = rec_type(x, at.v[0].rec);
          const SItem * pi = root_item(x->recs[at.v[0].rec].s);
          size_t pf;
          if (gdefstor_type_find(pt, key->field, key->field_len, &pf) ==
                  GDEFSTOR_OK &&
              pt->f[pf].column < pi->nvals &&
              pi->vals[pt->f[pf].column].type != 0) {
            s.keys[i * count + k] = &pi->vals[pt->f[pf].column];
          }
        } else {
          rc = value_at(x, &at.v[0], key, &s.keys[i * count + k], NULL);
        }'

# The row budget is not checked while the rows are made.
plant nested-budget-unchecked src/model_nested.c testModel \
  'ModelNested.MoreRowsThanTheBudgetAreNoResult' \
  '  if (x->q->row_budget != 0 && out->count >= x->q->row_budget) {' \
  '  if (0) {'

# A revert changes values and leaves the saved language copies as they were.
plant copy-not-kept-on-revert src/model.c testModel \
  'ModelCopies.RevertRemovalAndDraftReplaceTheRowsAndAnAbortNone' \
  '  if (rc == GDEFSTOR_OK && gdefstor_model_has_copies(write->store)) {
    /* The copies, in the value'\''s own transaction. */' \
  '  if (rc == GDEFSTOR_OK && gdefstor_model_has_copies(write->store) &&
      !s->revert) {
    /* The copies, in the value'\''s own transaction. */'

# A save keeps only the ready copies, so one being built misses it.
plant copy-kept-only-when-ready src/copies.c testModel \
  'ModelCopies.ASaveDuringABuildIsRightBeforeAndPastTheCursor' \
  '    if (!c->dropped) {
      wants[n].number = c->number;' \
  '    if (!c->dropped && c->ready) {
      wants[n].number = c->number;'

# A copy takes a number another had.
plant copy-number-reused src/copies.c testModel \
  'ModelCopies.AParentAddedIsANewCopyAndTheOldIsPurged' \
  '    rc = store->model.copy_number(store->model.copy_ctx, txn, &c.number);' \
  '    rc = store->model.copy_number(store->model.copy_ctx, txn, &c.number);
    c.number = 1;'

# A language records are only written in falls out of the effective chain,
# so the fallback to it no longer stops there.
plant copy-chain-drops-source src/copies.c testModel \
  'ModelCopies.ASourceLaterInTheChainStopsTheOrder' \
  '        used = used || tags[k].translated || tags[k].source;' \
  '        used = used || tags[k].translated;'

# A source language counted as translated, so a copy is kept for it alone.
plant copy-chain-source-is-translated src/copies.c testModel \
  'ModelCopies.ALanguageNoRecordIsWrittenInBuildsNothing ModelCopies.AfterEveryStepEveryCopyHoldsWhatTheTreesShow' \
  '        translated = translated || tags[k].translated;' \
  '        translated = translated || tags[k].translated || tags[k].source;'

# A type with no copied field records no language, so a field indexed later
# finds none.
plant copy-tags-only-when-copied src/copies.c testModel \
  'ModelCopies.TranslationsSavedBeforeAnyCopyAreNotForgotten' \
  '  rc = note_tag(store, txn, type, &cat, source, source_len, 0, 1);' \
  '  {
    size_t f;
    int any = 0;
    for (f = 0; f < type->n; f++) {
      any |= gdefstor_model_copied(&type->f[f]);
    }
    if (!any) {
      cat_release(&cat);
      return GDEFSTOR_OK;
    }
  }
  rc = note_tag(store, txn, type, &cat, source, source_len, 0, 1);'

# An import records no language.
plant copy-tags-lost-on-import src/model_snapshot.c testModel \
  'ModelCopies.AnImportWantsNothingAndKnowsItsLanguages' \
  '    rc = import_copy_languages(store, txn, m);' \
  '    rc = 0 ? import_copy_languages(store, txn, m) : GDEFSTOR_OK;'

# A build passes over deleted records, which undeleting brings back.
plant copy-build-skips-deleted src/copies.c testModel \
  'ModelCopies.ADeletedRecordIsBuiltAndUndeleteFindsIt' \
  '  r = &l->v[l->n];
  if (e->source_language_len > sizeof r->source ||' \
  '  if (e->deleted) {
    return GDEFSTOR_OK;
  }
  r = &l->v[l->n];
  if (e->source_language_len > sizeof r->source ||'

# An item with no copied value has no row.
plant copy-row-left-out src/model_query.c testModel \
  'ModelCopies.ARecordWithNoCopiedValueHasItsRows' \
  '    r = &out->v[out->n++];
    r->number = number;' \
  '    {
      int any = 0;
      for (c = 0; c < it->nvals; c++) {
        any |= it->vals[c].type != 0;
      }
      if (!any) {
        continue;
      }
    }
    r = &out->v[out->n++];
    r->number = number;'

# A copy whose columns are no longer the type's copied fields is kept.
plant copy-kept-over-new-columns src/copies.c testModel \
  'ModelCopies.AFieldNewlyIndexedMakesNewPendingCopies' \
  '          tag_is(fields == NULL ? "" : fields, fields_len, c->fields.p,
              c->fields.len)) {' \
  '          1) {'

# A copy wanted as it is, made again under a new number.
plant copy-renumbered-unchanged src/copies.c testModel \
  'ModelCopies.AfterEveryStepEveryCopyHoldsWhatTheTreesShow' \
  '    if (k < want.n) {
      /* There already: not to be added. */' \
  '    if (k < want.n && 0) {
      /* There already: not to be added. */'

# A copy is ready with a record still to build.
plant copy-ready-early src/copies.c testModel \
  'ModelCopies.ASaveDuringABuildIsRightBeforeAndPastTheCursor' \
  '    c->ready = records.n <= max;' \
  '    c->ready = records.n <= max + 1;'

plant_finish
