# Queries over entities

`gdefstor_entity_query()` and `gdefstor_entity_count()` ask a tree of
predicates (`and`, `or`, `not`, `=`, `!=`, `in`, `<`, `<=`, `>`, `>=`, `true`,
`false`, `EXISTS`, `BLIND`), a sort and a page of the current entities of one
declared type (the entity port, `documentation/model.md`), **in a fallback
order of languages**: the query names up to eight
(`GDEFSTOR_Query::languages`, tags, the most wanted first; the count takes
them as arguments), and each record's source stands after them, so with none
a query reads each record's source (AD-13: the entity layer never speaks
SQL). A query is data: the caller builds a bounded tree in
its own memory and the port reads it during one call. The operands are
typed:

| Operand | Its values on an entity | Type |
|---|---|---|
| `FIELD` `lines.taxes.amount` | the field's value, as the query's order shows it, on every current item that has one | the field's |
| `VALUES` | the listed constants, all of one type | theirs |
| `META` `PUBLISHED`, `DELETED` | the newest state | boolean |
| `META` `CREATOR` | who created it (none for the system) | reference |
| `META` `CREATED` | when | date-time |
| `META` `REVISION` | the newest revision, 0 for none | integer |
| `META` `REVISION_WHO` | who wrote the newest revision (none for no revision or the system's) | reference |
| `ENTITY` | its public id | reference |

What it supports:

- `=`, `!=` and `in` on every type; `<`, `<=`, `>`, `>=` on integers,
  decimals, floats, dates and date-times, compared as numbers and dates.
  Text compares by bytes. Both sides have the same type; a decimal compares
  with a decimal of the same scale (a constant is at the field's scale).
- **Some item matches.** A path through groups and multiples has the values
  of every item it reaches, so `lines.sku = "A-1"` holds when some line has
  that sku, and `!=` holds when none has. Two comparisons are decided on
  their own: `lines.sku = "A-1" and lines.qty = 5` does not say it is the
  same line. An absent value adds nothing; an entity with no revision has no
  field values but still has its facts.
- **Fallback.** Every `FIELD` and `BLIND` operand and field sort key reads
  the value the order shows, inside an `EXISTS` too (an `OUTER` field is the
  outer entity's). **The source stops the order:** where an entity's source
  language is in the order, the languages after it are not read for that
  entity. A shared field is its one value. A translatable value is the first
  language's that has one, else the source's, and each item of a list every
  language shares falls back on its own. A per-language field is one
  language's list, taken whole: the first that has a list, empty or not, else
  the source's (which may have none); a list under an item of a per-language
  group is that group's list's. A source that lacks an optional value leaves
  it to the languages before it, and otherwise the value is absent. On an
  absent value no `=`, `in`, range or `BLIND` holds, `!=` and a `not` around
  a comparison do, and it sorts as no value. A hidden value, one a language
  before it covers, neither matches nor sorts. `META` and `ENTITY` read alike
  in every language. The fallback is resolved inside the query.
- **The source.** A `FIELD` or `BLIND` operand with `GDEFSTOR_QUERY_SOURCE`
  reads each record's source whatever the order, so that one query can filter
  a list in a visitor's language and decide in the source.
- `CONTAINS` and `STARTS_WITH` ask whether some value on the left holds, or
  begins with, some value on the right. Both sides are text fields or text
  constants (not a reference read as text). They ignore case: each side is
  folded by `gdefstor_text_fold()` (NFC of the full default case folding of
  the NFD of the text, not Turkic) and the folded bytes are compared, so
  `strasse` is found in `Straße` and composed and decomposed spellings match,
  while `e` does not match `é`. A needle may match inside an expansion (`s`
  in `ß`). An empty needle holds for any text. A backend that stores a copy of
  a text to search stores the folded one; no backend uses its engine's case
  functions, `LIKE` or collations, which differ between engines and versions.
  `=`, `!=`, `in`, order and sorting compare bytes.
- `and`, `or` and `not` are the usual truth tables; an `and` or `or` with no
  children is true and false.
- `EXISTS` names another declared type and holds when some entity of it
  satisfies the child, whose `OUTER` operands read the entity being decided:
  `EXISTS site.customer (ENTITY = OUTER customer and vip = true)`. One level;
  a relation is one of these.
- `BLIND`, blind-index equality: a personal field (no `OUTER`) and one
  `CONST` text of exactly 32 bytes, a MAC. It holds when some current item of
  the field's group has a value whose current version has a blind row with
  that MAC; a MAC of an older version does not match (`model.md`, "The blind
  index and subjects"). A store whose backend keeps no blind table refuses it
  `GDEFSTOR_ERR_UNSUPPORTED`.
- A sort of up to four keys, each a single scalar field of the root group, a
  `META` fact or the public id, ascending or descending. No value sorts
  before every value. The final tiebreak is the entity's row, ascending even
  under a descending sort, which is creation order.
- An offset, a limit (clamped to 1000; 0 is every match) and the total,
  which counts every match before the offset and the limit.

For a caller whose own values are texts (core's conditions, story S6b),
three flags read the same data the way such a caller does. Each is refused
anywhere else:

- `GDEFSTOR_QUERY_EMPTY_IF_NONE` on a `FIELD` of a text or reference field:
  with no value on any current item of the language, the operand is the
  single empty text, so `= ""` holds and `!= ""` does not. On a sort key of
  such a field, no value sorts as the empty text and ties with it.
- `GDEFSTOR_QUERY_AS_TEXT` on a reference operand (a reference field,
  `META` `CREATOR` or `REVISION_WHO`, `ENTITY`): its type is text, so it
  compares by bytes with a text field or text constants.
- `GDEFSTOR_QUERY_FIRST` on a sort key: a multiple scalar field of the root
  group, sorted by the value of its first item (lowest order key, then lowest
  item id) that has one; none sorts as no value.

What it refuses, with `GDEFSTOR_ERR_INVALID` unless a limit says otherwise:
a count of languages with no list of them, or a tag that is not one; a type
never declared; a path that is not an active scalar field (a group, a
retired field, a field that does not exist); a personal field anywhere but
in `BLIND` (its value is ciphertext: never compared, ranged or sorted), and a
`BLIND` on anything else or with a MAC of another length; sides of different
types; an ordered comparison on text, references or booleans; `in` without a
constant list; a `CONST` outside `BLIND`; flags other than `OUTER` and the
four above, or one of those where it does not apply (a sort key reads the
order, never the source alone); `OUTER` outside an `EXISTS`; an `EXISTS`
inside another; a sort on a nested field or on a multiple field without `FIRST`. The caps
below are `GDEFSTOR_ERR_LIMIT`.

| Limit | Value |
|---|---|
| languages in a query's order | 8 |
| nesting of the tree | 64 |
| nodes, counted as the tree is walked | 8192 |
| constants in one operand | 256 |
| bytes in one text of a constant | 65536 |
| sort keys | 4 |
| page size | 1000; a larger limit is clamped, 0 means every match |

A SQL backend has one cap more: the values one statement may bind, which its
database sets. A value is bound once for each language of the order it is
looked for in, so a query inside every cap above can still be
`GDEFSTOR_ERR_LIMIT` there when many languages meet many constants. The scan
has no such cap.

The query sees the last commit and checks no permission: the caller of the
port is the trusted layer, and a caller that serves a visitor puts the
visitor's access filter into the tree.

A backend answers through `GDEFSTOR_ModelBackend::query`, handed the checked
query and the declaration of every type it names, and must give the answer
`gdefstor_model_scan()` gives: the same entities, in the same order, with
the same total. Nothing in a query reaches a statement but as a bound value,
and every path is a declared field, so a SQL backend can compile each to an
indexed column of a current table (`EXISTS` to a semi-join on the reference
column) without scanning.
