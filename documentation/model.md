# The entity port

**Status:** describes what is built: the entity port of `model.h`, its
query form, its backend interface and the key store port. It is the port's
one storage model: the key/bytes API that stood beside it (projections,
revision documents, blobs and the old outbox) was removed in story S9.

The port speaks entities, revisions, fields and queries, never keys and
encoded bytes, and no SQL. Each backend chooses its physical schema; the rows
the port hands it map one to one onto ordinary tables:

| Rows | Table, per type `T` | Written |
|---|---|---|
| entity | `T`: row, public id, creator, creation time; highest revision, last item id | inserted once; the two counters move forward |
| state | `T_state`: published, deleted, actor, time | appended |
| revision | `T_revision`: number, who, when, why, commit sequence, the languages it changed | appended |
| item version | one table per group: item id, language, parent item, order key, the group's columns, `valid_from`, `valid_to` | appended; `valid_to` set once |
| current item | one current table per group: the open versions | derived, same transaction |
| newest state | columns of `T` or a current table | derived, same transaction |
| declaration | a catalog row per type, `defiant-type/1` text | replaced |
| draft | one per entity, `defiant-draft/1` JSON (a `defiant-tree/1` tree per language) and a base revision | replaced, deleted |
| blind row | the blind table, per type: entity, item, `valid_from`, field, subject, MAC, key id, normalization version, language | inserted with the version it indexes; deleted per subject |

Everything that decides what a write means lives in the port, once, so every
backend stores the same rows: which items changed, item ids, order keys, the
base-revision check, retired fields, as-of trees and differences, and the
reference query engine. A backend keeps what it is handed and answers
queries (`model_backend.h`).

## Types

A type is a machine name (`<module>.<name>`, 3 to 128 bytes: letters, digits,
underscore, one dot, a hyphen inside the local part) and a tree of fields.
A field has a name (`[A-Za-z0-9_]{1,64}`, unique among its siblings ignoring
ASCII case, because some engines fold the case of column names), a logical
type and flags:

| Type | Value | Range |
|---|---|---|
| `text` | UTF-8, no NUL | up to 1 MiB |
| `integer` | int64 | |
| `decimal` | exact: the unscaled integer at the field's scale (0 to 18) | magnitude below 10^18 |
| `float` | double | finite (no NaN, no infinity); -0 is stored as 0 |
| `boolean` | 0 or 1 | |
| `date` | days since 1970-01-01 | years 1 to 9999 |
| `datetime` | milliseconds since 1970-01-01T00:00Z | years 1 to 9999 |
| `reference` | another entity's public id | `[0-9A-Za-z_-]`, the public-id rule; see Target types |
| `group` | items holding the group's own fields | at least one field |

Money is a decimal, never a float.

- `MULTIPLE`: any number of items, kept in order. Any field may be multiple,
  groups included. A multiple scalar field is a one-column group: each item
  holds one value.
- `REQUIRED`: a save must supply it; for a group or a multiple, at least one
  item. Checked on every save against the declaration as it is then.
- `INDEXED`: a hint for the backend. It never changes an answer. A backend
  may build the index after the declaring write commits, outside its
  transaction (AD-15); until it is built, `gdefstor_type_index_state()` reads
  the field `GDEFSTOR_INDEX_INDEXING`, then `GDEFSTOR_INDEX_READY`, and
  queries on it answer the same throughout.
- `TRANSLATABLE`: a scalar field whose value is written per language. It may
  not be a group, sit inside a per-language field, or be the subject field of
  a personal one. It may be turned on later, never off.
- `PER_LANGUAGE`: a `MULTIPLE` field, scalar or group, for which a language
  may keep a list of its own; a boolean column of the enclosing group, the
  field's marker, records that it does. It may not be nested in another
  per-language field or also be `TRANSLATABLE`, and it never changes.
- `PERSONAL` (AD-19): the value is ciphertext the caller made, stored with
  the subject's public id. The port never sees a key or a plaintext and
  compares the stored bytes, so a caller that re-encrypts an unchanged
  plaintext passes the stored ciphertext through to keep the save a no-op.
  The subject comes from the entity (the caller names it on each value) or
  from a named sibling reference field (single, not personal), in which case
  each value's subject must equal that field's value on the same item, or,
  for an item of a multiple personal field, on its parent. A personal field
  cannot be indexed, sorted or range-filtered; it is matched only by
  blind-index equality (below).

A type may also declare indexes over two root fields
(`GDEFSTOR_TypeSpec::indexes`, at most `GDEFSTOR_TYPE_MAX_INDEXES`): a hint
for queries that equate both at once, which never changes an answer. Each
field must be neither a group, multiple, personal nor retired. The set is
what the latest declaration names; a backend need not remove one that an
earlier declaration named.

Declaring is additive. `gdefstor_type_declare()` takes the whole desired tree:

- a new field is added; rows written before it read it as absent;
- a stored field the spec leaves out is **retired**: its data stays readable,
  in history and in the current tree, but no save can change it (a tree may
  restate it unchanged, or leave it out, which keeps it);
- a retired field named again, unchanged, comes back with its data;
- a different type, scale, `MULTIPLE`, `PERSONAL`, `PER_LANGUAGE` or subject,
  or `TRANSLATABLE` turned off, is
  `GDEFSTOR_ERR_UNSUPPORTED`: that is a new field and a conversion. A retired
  field keeps its name, so it cannot come back as another type either;
- `REQUIRED`, `INDEXED` and a reference field's targets may change (see
  Target types);
- a spec equal to what is stored writes nothing.

Every field gets an id, every group and multiple field a group number, every
single scalar a column in its group. None is ever reused or renumbered, so a
backend can name tables and columns from them; `gdefstor_type_field()`
reports them.

## Target types

A `reference` field may declare up to `GDEFSTOR_FIELD_MAX_TARGETS` (8) target
types, by name. With none, its value is an opaque id: any id is stored, and
nothing can follow it. Targets are not allowed on a personal field, or on a
field that a personal field names as its subject (a retired personal field
still names it), since that holds a key store's subject id. The named types
need not be declared. They are stored in byte order.

**The rule.** Each current value and each draft value of a field with targets,
in every language and group item, of a record that is not deleted, is the
public id of a record or reservation of a listed type, in the same tenant.
Whether the target is published, saved or deleted does not matter: deleting a
target neither fails nor edits what points to it. Retired fields and history
are not checked.

**When.** `gdefstor_write_commit()` checks the rule against the declarations
and records as the write leaves them, so a write may save a reference before
it creates the target. A write that breaks the rule commits nothing and
returns `GDEFSTOR_ERR_INVALID`; `gdefstor_write_check()` runs the same check
and says which field. It reads, inside the write's transaction:

- every record the write saved, reverted, drafted, undeleted or otherwise
  changed the state of: its current values and its draft, both;
- for a field whose targets take less than before (a type dropped, a list given
  to a field that had none, a retired field restored, a new field), every
  current value and every draft of the field. Widening a list reads nothing;
- when a reserved id is removed (`gdefstor_draft_delete()` of a record never
  saved) or reserved for another type, every value and draft that holds it.

So a type cannot be dropped from a list while a value still points to a record
of it, unless the same write changes that value, and a deleted record that
holds one has to be changed to be restored. A snapshot import holds the
snapshot to the same rule and refuses it as `GDEFSTOR_ERR_CORRUPT`.

A draft is read by the names of the declaration. What does not have the
declaration's shape is left for `gdefstor_draft_apply()` to refuse.

## Trees

An entity's content is one tree. Item 0 is the root item, which holds the
root group's fields; every other item sits under one field of its parent: a
group field (the item holds that group's fields) or a multiple scalar field
(the item holds one value). Every item has an id, stable for the life of the
item, unique within the entity and never reused; the root item is 1.

A tree built for a save (`gdefstor_tree_create()`, `_add()`, `_set()`) names
an existing item by its id and a new one with id 0, and states order by the
order items are added. The root's id is not looked at. A tree read back lists
a parent before its children and siblings in order, with each item's id and
stored order key.

## Languages

An entity holds **one tree per language**, and **one revision history covers
all of them**: a revision's number, who, when and why are the entity's, never
a language's. Translations with a history of their own (access spec D5) are
not this; they stay deferred.

- **Tags.** A language is 1 to 35 bytes of `[A-Za-z0-9-]` (the rule core
  holds its languages to), compared byte for byte: `en`, `EN` and `en-GB` are
  three languages, and the port never folds case or matches a prefix.
- **One record, several languages.** An entity's items are shared: one id,
  one place, one set of shared values. A field marked translatable (a scalar)
  has a value per language; a field marked per-language (a multiple field or
  group) is a list each language owns. Everything else is shared, and saying
  so once is enough: a change to it is a change in every language.
- **The source language** is named by revision 1 and never changes. Its tree
  is the whole record and alone adds, moves, removes or changes shared items.
  Another language's tree names shared items by id, holds its own translatable
  values and per-language lists, and may restate or omit shared values;
  changing one is `GDEFSTOR_ERR_INVALID`, and sibling order is ignored there.
  What it leaves out of the translatable values it had is removed. Removing a
  shared item removes its translations in the same revision.
- **A translation's tree** is the language's view without fallback: every
  shared item with its shared values, the language's translatable values only,
  and its own lists. A list that is present but empty is kept, and differs
  from no list (`gdefstor_tree_set_list()`).
- **Source revisions.** Each translation row records the source revision it
  was made from (`GDEFSTOR_LanguageTree::source_revision`), so a translation
  older than the latest source change can be found.
- **Rows.** Each revision table row carries a language. The empty text marks
  the shared item itself (with the source language's translatable values); a
  tag marks that language's translation of the item, holding the translatable
  values and list markers only; an item of a per-language list carries its
  list's language, the source's included.
- **Saves.** `gdefstor_entity_save_languages()` names the languages it writes
  and gives each a whole tree; `gdefstor_entity_save()` is the same with one.
  A language the save leaves out keeps what it has. A language whose tree
  changes nothing gets no row, and a save in which nothing changed writes no
  revision. The rows of every language a save changes are one revision, and
  that revision records which languages' rows it changed (sorted, joined by
  `,`: `GDEFSTOR_RevisionInfo::languages`; the empty-language rows count as
  the source's).
- **Required fields** are required of published records, when a write commits
  (Required values, below), and of the source language only. A translation may
  leave anything out; inside a per-language list, each list's items are held
  to their own requirements. A save refuses nothing for a missing value.
- **Removal** is explicit: `gdefstor_entity_remove_language()`, or a
  `GDEFSTOR_LanguageTree` whose tree is NULL in a save, removes a
  translation's values and lists in a revision. The source language cannot be
  removed. History keeps what was closed. Removing a language the entity has
  no tree in writes nothing.
- **A revert** brings every language back to what it was at the revision,
  source revisions included: a removed item returns under its old id with its
  translations, and a language that did not exist then is removed.
- **Reads** name a language: `gdefstor_entity_tree()`, now or as of a
  revision (no tree in that language then is `GDEFSTOR_ERR_INVALID`).
  `gdefstor_entity_languages()` says which languages have a tree, now or as
  of a revision. `gdefstor_entity_history()` takes a language (only the
  revisions that changed it) or none; `gdefstor_entity_diff()` takes a
  language or none, and each item it lists names its language, so the diff
  from one revision to the next says which languages that revision touched.
- **Queries** name a fallback order (`GDEFSTOR_Query::languages`, up to
  eight; the count takes it too), after which each record's source stands,
  and read each value from the first language of the order that has it: each
  item of a shared list on its own, a per-language list whole from the first
  language that has one, and nothing after the source. An operand may read the
  source alone (`GDEFSTOR_QUERY_SOURCE`). So an entity with no tree in any of
  the order's languages reads as its source does. `documentation/query.md`
  says it in full. The list markers are what say a language has a list, so
  every item of a per-language list stands under a holder that marks it; a
  snapshot import holding an item with no marker is
  `GDEFSTOR_ERR_CORRUPT`.
- **Reporting.** The history lookup, the subject lookup and a diff report
  the language a value is in, a shared row's being the source's. A draft holds
  a tree per language it changes (below).
- **A translation's tree may be stale.** One save may carry the source's
  tree and translations read before it: a translation's sibling order is
  never read, and a shared value it restates may be the stored one or the new
  one. An entry for an item the same save removes is ignored; an id the
  record never had, or one removed in an earlier revision, is
  `GDEFSTOR_ERR_INVALID`.
- **A changed subject** (a translatable personal value's subject field now
  names someone else) closes each translation of that value in the same
  revision, unless the save gives one sealed for the new subject. History
  keeps the old ones. Where that closes the last item of a per-language
  personal list, the language no longer has a list there.
- **Limits.** An entity holds trees in at most
  `GDEFSTOR_MODEL_MAX_LANGUAGES` (64) languages at once; a save that would
  leave more is `GDEFSTOR_ERR_LIMIT` and writes nothing. That is a cap per
  entity, documented here, and the only one: a language is a column of every
  row, never a table or a column per language, so nothing in the tables'
  shape limits how many languages a tenant uses. Each language's tree is held
  to the tree limits below on its own (the shared items and that language's own
  lists together).

### Why it is laid out this way

- **Layers in the group tables, not translation tables.** A group's rows are
  wholly shared or per language, so the language column alone says what a row
  is, the keys and field indexes stay, and a fallback is one join per step.
- **The source's values are in the shared item's row**, so reading a shared
  value never needs to know the source language, and turning `TRANSLATABLE`
  on converts nothing: the values already there are the source's.
- **A list marker is a column**, not a row: "never written" against "emptied"
  is one bit for each language, parent and field, and a column is read with
  the translation row that is already there.
- **The source language is set by revision 1**, not when the entity is made,
  since an id may be reserved before any language is known. It never changes
  and cannot be removed: changing it would rewrite every layer.
- **A translation cannot make shared items.** The save assigns item ids, so
  creating an item and translating it takes two saves.
- **Only the source must fill a required field**, because it is the one
  language every other can be read against.
- **`TRANSLATABLE` is off unless declared.**
- **Only a query falls back.** A tree read is one language's layer exactly: a
  translatable field is absent in a language that has not translated it, so
  that a tree can be saved back as it was read.

## Saved language copies

A query that filters or sorts by a translatable field resolves the fallback
order for every record it looks at, which no index serves. A **saved language
copy** is that resolution kept: for one fallback chain, the value the chain
shows, one row for each shared item of each record, indexed like a current
table. It is derived data. A query gives the same answer with it and without,
so it only changes how fast the answer comes, and everything about it can be
dropped and made again.

- **What is copied.** A field that is translatable and indexed, not personal
  and not retired. A personal value is never in a copy, so erasing a subject
  changes none.
- **Which chains.** The caller says which chains the tenant wants,
  `gdefstor_copies_set()`, at most 64; none turns copies off. For each type
  with a copied field, each wanted chain is reduced to its **effective
  chain**: the tags some record of the type has a translation or its source
  in, without repeats, with the trailing tags that no record has a
  translation in cut off. A chain that reduces to nothing shows every
  record's source, which the current tables already hold, so no copy is made.
  A chain such as `fr-CA,fr` needs no `fr-CA` in its copy until something is
  written in `fr-CA`. `gdefstor_model_copy_chain()` is the reduction.
- **A copy's name** is its type and effective chain. Each also has a number,
  never given out twice, which its rows are keyed by: a copy made again is a
  new number, so no row of the old one can be read for it.
- **Saves keep them.** A write that changes a value replaces the record's
  rows of every copy of its type, ready or pending, in the same transaction:
  a save, a revert, an applied draft, the removal of a language. A change of
  state writes none. A language saved for the first time adds the copies it
  makes wanted, pending, in that commit.
- **Building.** A copy wanted over records already saved starts **pending**.
  `gdefstor_copies_build()` does one batch in a write of its own: it purges
  rows of copies no longer wanted, or else composes the next records of one
  pending copy, deleted records included, and marks it ready when none
  remain. No library runs a loop: the host calls it until nothing remains. A
  save during a build is right whichever side of the build's position the
  record is on, since the save writes the pending copy too.
- **Declarations.** A field newly indexed or translatable, or retired,
  changes the columns a copy holds, so the type's copies are made again under
  new numbers, pending. `gdefstor_model_rebuild()` does the same for every
  type. A snapshot holds no copy and no wanted chain: an import records the
  languages its records are written in and wants nothing until the caller
  says so.
- **Reading.** A backend's query may use a ready copy whose chain is exactly
  the effective chain of the query's order, in the same snapshot as the rows
  it reads. A pending copy is never read. The reference scan reads none.

`gdefstor_copies_state()` lists the copies and whether each is ready, and
`gdefstor_model_dump()` with `GDEFSTOR_MODEL_COPIES` writes their rows.

## Required values

A field declared required (`GDEFSTOR_FIELD_REQUIRED`) is a rule of published
content, not of saving. A record that is not published, or is deleted, may
lack any required value, so unfinished work can be saved.

**The rule.** A record that is published and not deleted has, in its source
language, a value or at least one item for every required field, at every
depth of the items it holds, and each item of a per-language list has its own.
Retired fields are not required. A record with no revision has no values.

**When.** As the target rule (below): `gdefstor_write_commit()` checks it,
and `gdefstor_write_check()` says which field. It reads the records whose
values or published or deleted state the write changed: by a save, a revert, a
draft applied, a language removed or a state set. Putting or deleting a draft
changes neither.

So declaring a field required reads no record and never fails for one that
lacks it. That record stays published; it is refused at its next change of
values or state that leaves it published, until the change gives the value.
Unpublishing or deleting it is not refused. A snapshot import does not apply
the rule, since a store may validly hold such records.

## Drafts and published content

**The rule.** A draft that holds any tree is of a record that exists, is
published and is not deleted: it is unfinished edits to published content.
Saving an unpublished record writes a revision instead. A draft with no tree,
which is how an id is reserved, may be of any record or of none.

**When.** As the target rule (below), for every record the write touched: a
draft put, a state set. So a record with a pending draft is not unpublished or
deleted unless the same write applies or deletes the draft. A snapshot import
holds the snapshot to the rule and refuses it as `GDEFSTOR_ERR_CORRUPT`.

## Entities and states

`gdefstor_entity_create()` makes the entity row: the public id (unused by any
entity of any type and by a draft's reservation), the creator (a principal's
public id, or empty for the system) and the creation time. It has no revision
and no tree until the first save. Rows increase in creation order and are
never reused; they never leave the server.

`gdefstor_entity_set_state()` appends a state row (published, soft-deleted,
actor, time). A state equal to the newest appends nothing. The newest state
is what queries and `gdefstor_entity_get()` see.

## Revisions

`gdefstor_entity_save()` writes revision N+1 from the full new tree:

- **Linear history.** The base revision must be the newest (0 before the
  first). Otherwise `GDEFSTOR_ERR_CONFLICT`, and nothing is written.
- **Only changed rows.** An item whose parent, order key and values are
  unchanged is not touched. A changed item's open version is closed (its
  `valid_to` set to N+1, once, never again) and a new version inserted. An
  item missing from the tree is closed; its descendants go with it. A new
  item gets the next id. Moving an item to another parent of the same group
  is a change of that item.
- **A save that changes nothing writes no revision** and reports 0.
- Who, when and why (free text, UTF-8, up to 4096 bytes) are recorded, and
  every revision a write makes carries the tenant's commit sequence of that
  write.
- **Schema stamps.** Every revision, draft and record carries the stamp it
  was written with, `<component>/<version>` (`core/1`, `blog/3`;
  `gdefstor_schema_parse()`): which component's data it is and the version
  of that component's stored-data schema its content is in (AD-15). The
  caller gives it (`GDEFSTOR_RevisionMeta::schema`, and an argument of
  `gdefstor_draft_put()` and `gdefstor_record_put()`); a write without a
  valid one is `GDEFSTOR_ERR_INVALID`. Storage keeps it exactly, through
  every export and import, and never reads it: history keeps each revision's
  stamp, so a reader knows the shape of what it reads. A draft applied is
  data of the draft's stamp, not the apply's. A backend that visits a
  revision, draft or record with an empty or malformed stamp is corrupt
  (`GDEFSTOR_ERR_CORRUPT`), and so is a snapshot row that has none.

**Order keys** are doubles, per parent and field. The items that stay under
the same parent keep their keys when they lie on the longest run of keys
already in order; every other item takes a key between its neighbours (the
midpoint for one; evenly spaced for several; below the first and above the
last by whole steps). So moving one item changes only that item's key. When
two neighbours would be closer than `GDEFSTOR_MODEL_ORDER_EPSILON` (2^-20),
the whole run is renumbered 1, 2, 3 ... in that same revision; the items
whose key changed get new versions.

**A revert** (`gdefstor_entity_revert()`) is an ordinary save whose trees are
a past revision's, in every language: items keep their ids, an item removed since comes back under
its old id, keys are the old keys, and old rows are never touched, so every
revision in between reads as it did. Retired fields keep their current data;
an item brought back gets none. Reverting to the current tree writes nothing.

**Reads.** `gdefstor_entity_tree()` reads one language's tree: with revision
0 from the current tables; with a number, the versions valid at that
revision. `gdefstor_entity_history()` lists revisions (each with the
languages it changed) and state changes. `gdefstor_entity_diff()` lists the
items added, changed (values, parent, order) and removed between two
revisions, revision 0 being the empty tree, each naming its language.

## The source language

Revision 1 records the record's source language: the language of the one tree
marked `is_source`, or of the only tree. A later save or draft may mark only
that language. It reads back on the entity, on a draft and on search hits.

## Drafts

One per entity, outside the revision tables, for all its languages: a
`defiant-tree/1` JSON tree for each language the draft changes, and the
revision it was made from. `gdefstor_draft_put()` checks only that each is
well formed, and stores them as one `defiant-draft/1` document (Formats);
`gdefstor_draft_tree()` reads each language's tree back exactly as it was put.
`gdefstor_draft_apply()` validates every tree against the type as it is then,
writes them as one save of those languages on its base revision (a language
the draft leaves out keeps its tree; a draft cannot remove a language) (`GDEFSTOR_ERR_CONFLICT` when
the head has moved: nothing is written and the draft stays) and deletes it,
including when the tree equals the current one. A draft with no tree for a
public id with no entity reserves the id, and cannot be applied: the entity is
made by deleting the draft and creating it in the same write. A draft that
holds trees is of a published record (Drafts and published content). Deleting
a draft touches nothing else. Scheduled publish is a caller applying
a draft at a time. `gdefstor_draft_list()` names every draft of a tenant, by
public id, reserving or not; it reads the backend's dump of the truth, so it
costs what the tenant holds and is for exports ("everything about this
person"), not requests.

## Queries

`gdefstor_entity_query()` and `gdefstor_entity_count()` take the query form
of `query.h` over the current entities of one type, in a fallback order of
languages: field
paths into groups,
typed constants, facts of the entity record (published, deleted, creator,
creation time, newest revision) and the public id; equality, `in`, numeric
and date comparison, `and`/`or`/`not`, the `EXISTS` semi-join that relations
are, a sort, an offset and a limit, a total, and the row as the final
tiebreak. `documentation/query.md` says what each means and what is refused.

`gdefstor_nested_query()` (`nested_query.h`) takes a tree of such queries in
one call, with the lists under each record; `documentation/query.md`, "Nested
queries".

## The blind index and subjects

AD-14 and AD-19, as `ENTITY-STORAGE-DESIGN.md` ("Personal data", items 2 to
5) decides them. Storage never sees a key or a plaintext: the caller (core)
computes each MAC, an HMAC-SHA-256 under the tenant's per-field blind-index
key over the normalized plaintext, and hands it over as
`GDEFSTOR_BLIND_MAC_BYTES` (32) opaque bytes with the key's id and the
normalization version, which are recorded beside it.

**Writing.** `gdefstor_tree_set_blind()` gives a personal value of a tree its
MAC. A save writes one *blind row* per personal value version that carries a
MAC: the entity, the item and the `valid_from` of the version, the field's
id, the value's subject, the MAC, the key id and the version, in the same
transaction as the version. A value version is the item version that holds
it, so:

- an unchanged value whose item is unchanged writes no version and no row;
- a value carried unchanged into a new version of its item (another column
  of the item changed) keeps its row: the port copies the current version's
  MAC into a row for the new version, unless the tree gives one (same
  ciphertext, same plaintext, same MAC);
- a revert brings old values back with the rows they had, unless their
  subject's rows were deleted since;
- a MAC on a field that is not personal is `GDEFSTOR_ERR_INVALID`, and a MAC
  on a retired field writes nothing (a retired value gets no version of its
  own);
- a tree read back carries no MAC, a draft's JSON holds none, and so a draft
  applied writes none for the values it changes.

The MAC is never a column of a group, revision or current row, and a rebuild
(`gdefstor_model_rebuild()`) leaves the blind table alone: its rows are truth
while their subject exists.

**Blind equality** is the query node `GDEFSTOR_QUERY_BLIND` (`query.h`): a
personal field equals a MAC. It matches an entity when some current item of
the field's group has a value whose current version has a blind row with that
MAC, so an older version's MAC does not match, and it composes with every
other clause. Personal fields stay refused for sorting and ranges.

**The history lookup**, `gdefstor_blind_history()`: every entity of a type
with any version of a personal field that had a given MAC, with the revisions
each version held (`valid_from` up to `valid_to`, 0 while current).

**The subject lookup**, `gdefstor_subject_lookup()`: "everything about this
person", every personal value version of every type that names a subject,
across history, from the subject recorded beside each ciphertext, through the
subject columns' index. It never reads the blind table, and does not see
drafts.

**Deletion**, `gdefstor_blind_delete_subject()`: erasure's data-store step,
after the key store has destroyed the key and appended the ledger. It deletes
every blind row of the subject in every type, is idempotent, and leaves the
ciphertext rows, so the subject lookup still finds every value afterwards and
blind equality and the history lookup find none.

**Putting a row back**, `gdefstor_blind_put()`: the blind index rebuilt from
decryptable values (CAP-S1), which needs keys and so is the caller's to
drive. Blind rows are not in a snapshot, so a restored tenant has none. The
caller names a version as the subject lookup reports it (type, entity,
field, item, `valid_from`, language) and hands its MAC; the port checks that
the version exists and holds a value of that personal field, and writes the
row with the version's own subject, replacing the row that version already
has. Which subjects are indexed is the caller's decision: one whose key is
destroyed is never put back.

A backend serves this through three optional members (`model_backend.h`),
and the put through a fourth, `blind_put`; one that does not refuses every
call here `GDEFSTOR_ERR_UNSUPPORTED`.

## Records, counters and the outbox

Core writes more than entities in one transaction: system records (installed
and enabled modules, machine-name maps), the config epoch (AD-31) and outbox
rows (AD-33). These three families live in the entity write, so one
`GDEFSTOR_Write` commits an entity save, a record put, a counter's next value
and an outbox append together, or none of them.

Names are machine-name-like text that compares by bytes: a record's
namespace, a counter's name and an outbox stream are 1 to 128 bytes of
`[A-Za-z0-9_.:-]`, a record's key 1 to 256 bytes of the same, an outbox
format 1 to 128 bytes of the same or `/` (`<name>/<version>`, AD-34).

**Records** are `(namespace, key) -> bytes`, at most 1 MiB, with no history:
`gdefstor_record_put()` inserts or replaces, `gdefstor_record_delete()`
deletes (a missing record deletes nothing and says so), `gdefstor_record_get()`
reads, and a missing record is `GDEFSTOR_OK` with `found` 0, never an error,
and distinct from an empty value. `gdefstor_record_list()` lists one
namespace's records whose key starts with a prefix (empty for all), ordered
by key bytes, with an offset and a limit of 1 to 1000. A record holds no
personal value: it has no subject column, so erasure could not find one;
personal data is a personal field of an entity.

**Counters** are named, per tenant, and monotonic. `gdefstor_counter_next()`
takes the counter's value plus one and stores it in the write; the first
value is 1; `gdefstor_counter_peek()` reads the last committed value (0 for
none), and `gdefstor_counter_peek_many()` reads many in one call, from one
state and in a number of reads that does not grow with their number where the
backend has `counter_get_many`. A value is never handed out twice: a write that took a value and then
aborted (an abort, a broken write, a failed commit) leaves the value taken,
so the next write takes the one after it and committed values may have gaps.
A backend keeps a floor apart from the committed value for this.

**The outbox** follows AD-33. `gdefstor_model_outbox_append()` adds a row to a
stream in the write: a public id unique in the tenant, a format name and an
opaque payload of at most 1 MiB, which the port never reads. The row takes
the stream's next sequence (1, 2, 3 ... per tenant and stream) in the write;
it appears when the write commits and never when it aborts, and an aborted
write's sequence numbers are given back with it. A public id already used is
refused, and since the sequence was taken by then the write is broken.

The calls that deliver run each in a write of their own, so they wait for the
tenant's open write as a write does:

- `gdefstor_model_outbox_claim(stream, lease, now, max)` takes rows for
  delivery under a lease ending at `now + lease` (the caller's clock). A
  stream has at most one live claim: while any of its rows that is not
  parked holds a lease that has not ended, a claim takes nothing. Otherwise
  it takes the lowest-sequence rows that are not parked, in order, at most
  `max` (1 to 1000): rows never claimed and rows whose lease ended without a
  delivery. So delivery is at least once and in order within a stream, and
  sinks deduplicate by public id.
- `gdefstor_model_outbox_delivered(ids)` deletes delivered rows; one that is
  gone already is skipped.
- `gdefstor_model_outbox_failed(id, now)` counts a failed delivery and ends the
  row's lease at `now`. The fifth failure (`GDEFSTOR_OUTBOX_PARK_FAILURES`)
  parks the row: it is never claimed again and never deleted, by a delivery or
  anything else, and `gdefstor_model_outbox_parked()` counts parked rows of a
  stream or of every stream, for the admin.

All three families are truth: `gdefstor_model_rebuild()` never touches them,
`gdefstor_model_dump()` lists them, and a snapshot carries them (below).

## Snapshots

A snapshot (`snapshot.h`, AD-23) is a logical export of a tenant's truth:
`gdefstor_snapshot_export()` and its variants write the **entity part**, in
`defiant-snapshot/1` (`formats.md`), each entity's revisions a
`defiant-revision/1` member. It is the truth `dump` visits, read through the
backend:
declarations, entities with their state history, revisions with who, when,
why, commit sequence and languages, every item version of every language,
drafts, records, counters and outbox rows. Derived data stays out: no current
table, no blind row, no index. Personal values are there as stored,
ciphertext and subject, and no key is.

`gdefstor_snapshot_import()` writes it into an empty tenant of any backend
that has the restore members (below): item ids, revision numbers, commit
sequences, `valid_from` and `valid_to`, order keys, creators, times and
languages come back exactly, and so the truth `dump` of the import equals the
source's (less its blind rows, which core rebuilds from decryptable values,
AD-23). The current tables are rebuilt as each revision is written back.
Counters come back at their committed values, so the next one continues
from there; a value an aborted write took above the committed one is not
truth and does not travel. Outbox rows keep their sequences, leases,
failures and parked flags. Entity rows are given out afresh in the order the
source's had. The same truth always exports to the same bytes, whichever
backend held it.

An import refuses, in words through `gdefstor_snapshot_import_explain()`, a
tenant that holds anything (`GDEFSTOR_ERR_INVALID`), a snapshot or member at
another version than 1 (`GDEFSTOR_ERR_UNSUPPORTED`), a store that cannot hold
an entity part (`GDEFSTOR_ERR_UNSUPPORTED`) and any member that is not what an
export writes (`GDEFSTOR_ERR_CORRUPT`), and writes nothing when it refuses.
`gdefstor_snapshot_import_with_record()` also puts one record of the caller's
in the same write, so that a mark about the import (core's rewrite mark) is
there exactly when the imported data is.

## Derived data

The current tables, the newest state and the public-id lookup are derived. A
backend may also keep, beside each current text that is not personal, a copy
folded by `gdefstor_text_fold()`, which is what `CONTAINS` and `STARTS_WITH`
compare (query.h); it is derived like the rest and never exported. They are
written in the same transaction as the truth and rebuildable from it.
`gdefstor_model_rebuild()` drops and rebuilds them in a write. The
conformance suite checks that a rebuild changes nothing and that queries
answer alike before and after.

`gdefstor_model_dump()` is a canonical text of a tenant's stored rows, for
tests and tools (snapshots are a separate, logical export). One line per row,
sorted bytewise, strings in lower-case hex (`-` when empty), doubles as their
64 bits in hex:

```
T <type> <declaration>
E <row> <type> <public id> <creator> <created> <revision> <last item> <published> <deleted>
S <row> <seq> <published> <deleted> <actor> <when>
R <row> <revision> <commit seq> <who> <when> <why> <languages> [<schema>]
I <row> <group> <item> <valid_from> <valid_to> <parent> <order> <n> <value>... <source revision> <language>
D <public id> <type> <base> <json> [<schema>]
B <row> <item> <valid_from> <field id> <subject> <mac> <key id> <version> <language>
K <namespace> <key> <value> [<schema>]
C <kind> <name> <value>
O <stream> <seq> <public id> <format> <payload> <lease until> <failures> <parked>
```

A value is `v<type>`, then for a set value its integer, its double, its bytes
and its subject. The language is the last word of an `I` and a `B` row, so
the words before it keep their places. The schema stamp is the last word of
an `R`, a `D` and a `K` row, and only when the row has one. Trailing absent columns are left out, so a row written
before a column existed and one written after with it empty read alike.
`GDEFSTOR_MODEL_TRUTH` dumps `T`, `E`, `S`, `R`, every `I` version, `D`,
every blind row `B`, every record `K`, every counter `C` with a committed
value above 0 (kind 1 a counter, kind 2 an outbox stream's last sequence; a
counter's floor is not listed, so an aborted write leaves the dump as it was)
and every outbox row `O`, parked or not;
`GDEFSTOR_MODEL_CURRENT` dumps `E` and the current `I` rows.
`GDEFSTOR_MODEL_COPIES` dumps the saved language copies, each named by its
chain and never by its number:

```
CP <type> <chain> <ready> <last record row built, 0 once ready>
CR <type> <chain> <row> <group> <item> <n> <value>...
```

## Formats

**`defiant-type/1`**, the stored declaration, written canonically by the
port:

```json
{"format":"defiant-type/1","name":"site.note","next_id":3,"next_group":2,"columns":1,
 "fields":[{"name":"title","id":1,"type":"text","scale":0,"flags":6,"retired":0,"subject":null,"group":-1,"column":0},
           {"name":"tags","id":2,"type":"text","scale":0,"flags":1,"retired":0,"subject":null,"group":1,"column":0}]}
```

A field with targets adds `"targets":["site.page","site.post"]` after
`"subject"`. A group field adds `"columns"` and `"fields"`. A stored declaration that does
not parse, or whose ids, groups and columns do not fit together, is
`GDEFSTOR_ERR_CORRUPT`.

**`defiant-tree/1`**, a tree in JSON, which a draft holds one of per
language:

```json
{"format":"defiant-tree/1","root":{"@id":1,"title":"Hello","total":"34.99","placed":"2025-10-17",
 "tags":[{"@id":4,"@v":"a"},"b"],
 "lines":[{"@id":5,"sku":"A-1","qty":2}],
 "note":{"@c":"0a1b...","@s":"<subject>"}}}
```

An item is an object: `"@id"` (absent or 0 for a new item), then its fields
by name. A single scalar is its value; a multiple scalar an array of
`{"@id":n,"@v":value}` or bare values (new items); a single group an item;
a multiple group an array of items. A per-language field that has a list is
written even when the list is empty (`[]`), and left out when the language has
none. Text and references are strings,
integers and floats JSON numbers, booleans `true`/`false`, decimals strings
with at most the field's scale of digits after the point, dates
`YYYY-MM-DD`, date-times `YYYY-MM-DDTHH:MM:SS.mmmZ` (UTC, the milliseconds
optional on input), personal values `{"@c":"<ciphertext in hex>","@s":"<subject>"}`.
A field the type does not have, or a value of the wrong shape, is
`GDEFSTOR_ERR_INVALID`; a newer `defiant-tree` version is
`GDEFSTOR_ERR_UNSUPPORTED`. Parsing needs the declaration
(`gdefstor_tree_from_json()`), which says what each name is.

**`defiant-draft/1`**, a stored draft, written by the port:

```json
{"format":"defiant-draft/1","languages":{"de":{"format":"defiant-tree/1","root":{...}},"fr":{...}},"source":"fr"}
```

`source` names the language among them that the caller marked as the record's
source, and is left out when none is marked.

The languages in ascending byte order, each once, each value the
`defiant-tree/1` document the caller put, byte for byte (spaces around it
included). A draft document this port did not write is `GDEFSTOR_ERR_CORRUPT`;
a newer `defiant-draft` version is `GDEFSTOR_ERR_UNSUPPORTED`.

## Limits

Fixed and documented here, so that no default becomes a capacity ceiling:

| Limit | Value |
|---|---|
| groups nested below the root group | 8 |
| fields of one type, every depth, retired ones included | 512 |
| fields directly in one group, retired ones included | 64 |
| items in one tree, the root included | 65,536 |
| one text, reference or personal value | 1 MiB |
| all values of one tree | 16 MiB |
| the reason of a revision | 4096 bytes |
| one draft, every language together | 32 MiB |
| a decimal's scale | 18 |
| languages one entity holds trees in at once | 64 |
| a language tag | 35 bytes |

Over a limit is `GDEFSTOR_ERR_LIMIT`, never a truncation. Public ids,
creators, actors and subjects are held to `GDEFSTOR_Limits::max_public_id_bytes`.

## Writes and isolation

Entity operations take a `GDEFSTOR_Write`: the tenant's writer queue and one
backend transaction, opened by the first operation. Reads take the store and
see the last commit, also while a write of the same tenant is open; inside a
write, each operation sees the write's own earlier ones. An operation
refused before it reached the backend leaves the
write usable; one that failed after (an I/O error, a full allocator) marks it
broken, and its commit aborts and returns that error. A commit also checks
what the write changed: the target types (Target types) and the required
values of published records (Required values). Records, counters and
outbox appends are entity operations; the outbox's claim, delivery and
failure calls each open a write of their own.

## For the authors of a backend

`model_backend.h` is the interface: transactions, the catalog, entity rows,
states, one `apply` per revision (closes, inserts, the revision row and the
counters, all or nothing), reads of history and of items as of a revision or
current, drafts, `query`, `rebuild` and `dump`, and the three reads a write is
checked with (`type_list`, `reference_values` and `draft_list`), which take the
writing transaction so that they see its writes and, on an engine that detects
conflicts, take part in the detection. Saved language copies are an optional
family of nine members, set all together or not at all: a backend only stores
them, and the port decides which copies there are and what each row holds. A
store whose backend has none answers `GDEFSTOR_ERR_UNSUPPORTED` to the copy
functions. The rules a backend keeps are
in that header: truth is append-only and `valid_to` is set once; current
tables are derived and rebuild to the same; a read with no transaction sees
the last commit. `query` must answer exactly as `gdefstor_model_scan()`, the
reference engine, which a backend with no engine of its own calls from its
`query` (the memory backend does). `nested_query` is required too and called
with `nested_ctx`; it must answer exactly as `gdefstor_model_nested_scan()`, which
a backend without an engine of its own calls from it. `nested_check`,
optional and called with `nested_ctx`, answers whether a run of a checked plan
would be refused, reading types as the write's transaction sees them and no
data; `counter_get_many`, optional and called with `sys_ctx`, reads many
counters of one committed state. The struct has one size,
`sizeof(GDEFSTOR_ModelBackend)`, which `size` says; a backend that says
another is refused at open (AD-34: no size steps before the suite's first
release). The members past the required ones are optional, each family
whole or not at all:

- `index_state`, called with `index_ctx` (so that a wrapper replacing `ctx`
  still reaches the backend), says whether an indexed field's index is built;
  a backend that leaves it NULL reads every indexed field as ready.
- The blind index: `blind_ctx`, `blind_history`, `subject_lookup` and
  `blind_delete`, all three functions or none. A backend that sets them also
  writes `GDEFSTOR_ModelApply::blinds` in `apply` and visits blind rows
  through `GDEFSTOR_ModelVisitor::blind` from `items`, `dump` and the
  reference engine's scan. `blind_put`, called with `blind_ctx`, writes one
  blind row for a version that exists, replacing the row of the same entity,
  item, `valid_from` and field; set only by a backend that serves the blind
  index, and without it `gdefstor_blind_put()` is `GDEFSTOR_ERR_UNSUPPORTED`.
- Records, counters and the outbox: `sys_ctx` and eleven functions, all or
  none. They keep those rows in the same transactions as the entities, leave
  them alone in `rebuild`, list them in `dump` through the visitor's `record`,
  `counter` and `outbox`, and keep each counter's floor so that an aborted
  transaction's value is never returned again (`model_backend.h` says each
  member's contract; the port checks names, values and what each answer
  holds).
- `languages`, with `lang_ctx`, lists the languages an entity has a tree in
  from its root items; a backend without it is read through `items` instead,
  which reads every language's whole tree. Every item version, close and
  blind row carries its language and every revision row the languages it
  changed, and `items` takes a language (or none, every language). A backend
  keeps the language as a column, never as a table or a column per language,
  and reads one language's items without the others' where it is asked for
  one.
- Restoring a snapshot: `restore_ctx` and three functions, all or none.
  `restore_revision` is an `apply` that keeps the commit sequence it is given
  and raises the tenant's to at least it, `restore_counter` sets a counter's
  committed value, and `restore_outbox` inserts an outbox row with its lease,
  failures and parked flag. A backend without them cannot be imported into.

Every backend runs the conformance suite, installed beside the port:
`model.inc` (named cases for every rule above, the purchase-order fixture,
and a seeded random sweep of declarations, saves, drafts, reverts, reorders,
conflicts, state changes and queries checked against a model written apart
from the library), `system.inc` (records, counters and the outbox, which
`model.inc` includes, with a seeded sweep of their own), `nested.inc` (the
nested query, which a backend that serves it includes after `model.inc`, with
the seeded sweep `nested_sweep.inc`), `language.inc` (the
language axis, which `model.inc` includes, with a seeded multilingual sweep),
`snapshot.inc` (export and import, which `model.inc` includes),
`snapshot_fixture.inc` (the tenant those cases and the cross-backend round
trips build, through the public calls only) and `keystore.inc`. `make check-model` here plants a defect
in each rule the port decides and requires the named test to fail; a
backend's own repository plants the defects a backend can make (a `valid_to`
written twice, a revert that reopens old rows, a current table that drifts
from the truth). The helpers that plant them (`tools/plant-lib.sh`) are
installed beside the suites, so that a backend's gate and this one are the same
code. A plant's scratch copy starts from the finished build and recompiles what
its edit reaches, several plants run at once (`GHOTI_CHECK_JOBS`, at most four
by default) and print in the order they were written, and each must show that
its edit was compiled in: an object left standing from before the edit is
refused as a stale object, and a plant of its own (`stale-object`) shows that
refusal working.

## The key store port

`keystore.h` is a port of its own, never part of the data store: subject keys
and the erasure ledger. A subject's key is made inside the key store and
never leaves it; callers wrap and unwrap bytes under it. Erasure destroys the
key and appends the ledger row in one step; afterwards every wrap and unwrap
for the subject reports it erased and no new key can be made for it. A
ledger row learned from elsewhere (a snapshot's copy, replayed on restore) is
appended with the same effect. A key store that seals in process is given a
cipher (`GDEFSTOR_KeyCipher`) by the caller, so this library holds no
cryptography. The port itself never calls the key store: core holds both
ports, and its erasure destroys the key and appends the ledger row here,
then deletes the subject's blind rows through the entity port
(`gdefstor_blind_delete_subject()`).

Besides the keys it makes, a key store keeps two things a caller seals itself:

- **Sealed material** (`gdefstor_keystore_subject_put()`,
  `gdefstor_keystore_subject_sealed()`): a subject key the caller wrapped under
  its own keyring, kept as that subject's key. The store never opens it. It
  goes in the same step as the ledger row when the subject is erased, and an
  erased subject can never be given it again. A subject has a key the store
  made or sealed material, never both, and a key the store made is never read
  back.
- **Tenant secrets** (`gdefstor_keystore_secret_put()`,
  `gdefstor_keystore_secret_get()`): written once, such as the wrap of a
  tenant's keyring. The same bytes again change nothing; other bytes are
  refused.

**The key set.** `gdefstor_keystore_export()` writes a tenant's secrets, keys,
sealed material and ledger, with the time it was taken, as
`defiant-keyset/1` (text: a header line, `taken <ms>`, then one line per row,
`secret`, `key`, `sealed` and `ledger` in that order, bytes in lower-case
hex). `gdefstor_keystore_import()` merges one back in one step: the set's
ledger rows are replayed as erasures, a key or sealed material for a subject
either ledger names is dropped, an equal row is kept, and a secret or key the
tenant holds with other bytes refuses the whole import. Importing a set twice
changes nothing. A key set holds keys: it is the key half of a backup pair,
never inside a snapshot. The data half is a snapshot taken with
`gdefstor_snapshot_export_tenant()`, whose manifest records `"taken_ms"`
(`gdefstor_snapshot_taken()` reads it) and the tenant's edition and enabled
modules with their stored-data schema versions (`gdefstor_snapshot_about()`
reads them); the restore that pairs the two, refuses a key set older than its
data set and a module schema newer than the destination's, is core's.

A backend may leave these members NULL, all of them; every call that needs
them is `GDEFSTOR_ERR_UNSUPPORTED` on it. The struct has one size,
`sizeof(GDEFSTOR_KeyStoreBackend)`, and a backend that says another is
refused.

## Not built here

- **Translations with their own revision history** (access spec D5): every
  language shares the entity's one history. Designed with the first type
  that needs it.
- **Large values by content hash.** Values are stored inline, up to 1 MiB.
- **Every use of the key store by the entity port**: computing MACs,
  encrypting and erasing are core's (S5b, S6).
- **Reading a record or a counter inside a write.** Reads see the last
  commit; the backend members take a transaction already, so the port call
  can be added.
- **Select columns** in a query: a caller reads each entity's tree.
- **Correlated conditions on nested fields** ("the same line has sku A and
  quantity 5"): each comparison on a path is decided on its own.
- **Public ids for revisions**: a revision is named by its entity and number.
