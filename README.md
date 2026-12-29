# Ghoti.io Defiant Storage

Stores content and never forgets a version. You describe a type of content and
its fields, save entries, and get back the current version or any earlier one.
The same code works whether the data is in memory, in SQLite or in PostgreSQL.

This library is the common interface. It needs one of the three storage libraries
below to hold the data. It is written in C17, works from C++, and is part of the
[Ghoti.io suite](https://github.com/Ghoti-io/suite). It was made for Defiant, a framework
for websites and applications you run on your own server.

> **Early development.** Do not use Defiant for anything real yet. Its API and
> the way it stores data can still change.

**Contents:** [A first look](#a-first-look) · [How it fits together](#how-the-defiant-libraries-fit-together) · [Get it](#get-it) · [What's in the box](#whats-in-the-box) · [Good to know](#good-to-know) · [Learn more](#learn-more) · [Platforms](#platforms-and-status) · [Working on Defiant Storage](#working-on-defiant-storage)

## A first look

This program, `note.c`, saves a note, changes it, and reads both versions:

```c
#include <ghoti.io/defiant-storage-memory/defiant-storage-memory.h>
#include <ghoti.io/defiant-storage/defiant-storage.h>
#include <stdio.h>
#include <string.h>

#define TEXT(s) (s), strlen(s)

// Save the note's text as its next revision.
static int save(GDEFSTOR_Write * write, uint64_t base, const char * text) {
  GDEFSTOR_RevisionMeta meta = {.size = sizeof meta, .who = "ada", .who_len = 3,
      .why = "", .schema = "example/1", .schema_len = 9};
  GDEFSTOR_Value value = {.type = GDEFSTOR_FIELD_TEXT,
      .bytes = (const uint8_t *)text, .len = strlen(text)};
  GDEFSTOR_Tree * tree = NULL;
  int ok = gdefstor_tree_create(NULL, &tree) == GDEFSTOR_OK
      && gdefstor_tree_set(tree, 0, TEXT("text"), &value) == GDEFSTOR_OK
      && gdefstor_entity_save(write, TEXT("note-1"), base, &meta, TEXT("en"),
             tree, NULL) == GDEFSTOR_OK;
  gdefstor_tree_free(tree);
  return ok;
}

static void show(GDEFSTOR_Store * store, uint64_t revision) {
  GDEFSTOR_Tree * tree = NULL;
  GDEFSTOR_Value value;
  if (gdefstor_entity_tree(store, TEXT("site-a"), TEXT("note-1"), TEXT("en"),
          revision, &tree) == GDEFSTOR_OK
      && gdefstor_tree_get(tree, 0, TEXT("text"), &value) == GDEFSTOR_OK) {
    printf("%.*s\n", (int)value.len, (const char *)value.bytes);
  }
  gdefstor_tree_free(tree);
}

int main(void) {
  GDEFSTOR_Store * store = NULL;
  if (gdefsmemory_store_create(NULL, NULL, &store) != GDEFSMEMORY_OK) {
    return 1;
  }

  // A note has one field, a piece of text.
  GDEFSTOR_FieldSpec field = {.size = sizeof field, .name = "text",
      .name_len = 4, .type = GDEFSTOR_FIELD_TEXT};
  GDEFSTOR_TypeSpec note = {.size = sizeof note, .name = "site.note",
      .name_len = 9, .fields = &field, .field_count = 1};

  // Everything in one write is stored together, or not at all.
  GDEFSTOR_Write * write = NULL;
  int ok = gdefstor_write_begin(store, TEXT("site-a"), NULL, &write)
      == GDEFSTOR_OK;
  if (ok) {
    ok = gdefstor_type_declare(write, &note) == GDEFSTOR_OK
        && gdefstor_entity_create(write, TEXT("site.note"), TEXT("note-1"),
               TEXT("ada"), 0, NULL) == GDEFSTOR_OK
        && save(write, 0, "Buy milk") && save(write, 1, "Buy oat milk");
    if (ok) {
      ok = gdefstor_write_commit(write) == GDEFSTOR_OK;
    }
    else {
      gdefstor_write_abort(write);
    }
  }

  if (ok) {
    show(store, 0);  // 0 means the current revision.
    show(store, 1);  // The first one is still there.
  }
  gdefstor_store_destroy(store);
  return ok ? 0 : 1;
}
```

It prints:

```
Buy oat milk
Buy milk
```

To keep the note on disk, open the store with
[Defiant Storage SQLite](https://github.com/Ghoti-io/defiant-storage-sqlite)
instead. Nothing else changes.

## How the Defiant libraries fit together

Defiant is a self-hosted framework: software for building websites and
applications that you run on your own server. It looks after accounts,
permissions, content with its full history, page templates and add-on modules.
One installation can hold several separate sites, and keeps their data apart. The
web is its first front end.

It is split into libraries, each building on the ones below it:

| If you want to... | Start with |
| --- | --- |
| Run a Defiant site, or see what it does | [Defiant Web](https://github.com/Ghoti-io/defiant-web) |
| Work with accounts, permissions, content and templates from C | [Defiant Core](https://github.com/Ghoti-io/defiant-core) |
| Store content with its history, without the rest of the framework | [Defiant Storage](https://github.com/Ghoti-io/defiant-storage), plus one of the next three |
| ...in memory, for tests | [Defiant Storage Memory](https://github.com/Ghoti-io/defiant-storage-memory) |
| ...in SQLite files | [Defiant Storage SQLite](https://github.com/Ghoti-io/defiant-storage-sqlite) |
| ...in PostgreSQL | [Defiant Storage Postgres](https://github.com/Ghoti-io/defiant-storage-postgres) |
| Add support for another SQL database | [Defiant Storage SQL](https://github.com/Ghoti-io/defiant-storage-sql) |
| Check that a page does not reveal internal ids | [Defiant Test](https://github.com/Ghoti-io/defiant-test) |

[Vendor SQLite](https://github.com/Ghoti-io/vendor-sqlite) is SQLite itself, packaged to build with the
rest. If you are new here, start with Defiant Web.

## Get it

Defiant Storage comes with the Ghoti.io suite. Follow the
[suite's instructions](https://github.com/Ghoti-io/suite) to build and install
the libraries, then compile your program with:

```bash
cc -o note note.c $(pkg-config --cflags --libs ghoti.io-defiant-storage-0 ghoti.io-defiant-storage-memory-0)
```

The suite's "Use a library in your program" section covers the setup this
command needs.

## What's in the box

| I want to... | Header |
| --- | --- |
| Begin, commit or abort a write | [`store.h`](include/ghoti.io/defiant-storage/store.h) |
| Define types, save entries, read history, compare or go back to versions, keep drafts | [`model.h`](include/ghoti.io/defiant-storage/model.h) |
| Store plain records, counters, or work to do after a commit | [`model.h`](include/ghoti.io/defiant-storage/model.h) |
| Find entries by their fields, sorted and in pages | [`query.h`](include/ghoti.io/defiant-storage/query.h) |
| See which kinds of value a field can hold | [`value.h`](include/ghoti.io/defiant-storage/value.h) |
| Export a site to a zip file, or import one | [`snapshot.h`](include/ghoti.io/defiant-storage/snapshot.h) |
| Keep encryption keys apart from the data, and destroy one for good | [`keystore.h`](include/ghoti.io/defiant-storage/keystore.h) |
| Write a storage library for another database | [`model_backend.h`](include/ghoti.io/defiant-storage/model_backend.h) |

## Good to know

- **Every call names a tenant.** A tenant is one site's separate set of data. In
  the example it is `site-a`. Nothing is shared between two of them.
- **Save the whole entry, not just the change.** You also say which revision you
  started from. If someone saved a newer one, you get `GDEFSTOR_ERR_CONFLICT` and
  nothing is written.
- **Reads see the last commit.** They do not see a write that is still open.
- **One write at a time for each tenant.** While one is open, starting another
  gives `GDEFSTOR_ERR_BUSY`. Inside a CUtil fiber, it waits for its turn instead.
- **Committing or aborting frees the write**, even when the commit fails.
- **Use a store from one thread at a time.**
- **It checks no permissions and encrypts nothing.** A field marked personal holds
  what you give it, so encrypt it first.
  [Defiant Core](https://github.com/Ghoti-io/defiant-core) does both.

## Learn more

- [The storage model](documentation/model.md): types, revisions, languages, drafts,
  limits, and advice for writing a storage library
- [Queries](documentation/query.md): what you can ask for
- [Formats](documentation/formats.md): what is inside an exported zip file

For the full reference, run `make docs` and open `docs/html/index.html`.

## Platforms and status

Defiant Storage has not had its first release, so its API and its file formats can
still change. Everything in the table above is implemented.

| Platform | State |
| --- | --- |
| Linux | The main platform |
| Windows | Cross-built with MinGW and tested under Wine, not on Windows itself |
| macOS | Not tested |

## Working on Defiant Storage

Defiant Storage needs [CUtil](https://github.com/Ghoti-io/cutil) (fibers and
memory), [Text](https://github.com/Ghoti-io/text) (JSON), [Archive](https://github.com/Ghoti-io/archive) (zip
files) and [Unicode](https://github.com/Ghoti-io/unicode) (the case fold of text searches). The suite installs them for you. The
tests also need [GoogleTest](https://github.com/google/googletest).

From the directory that holds `suite/` and `libs/`, after a local install:

```bash
export PKG_CONFIG_PATH="$PWD/.local/share/pkgconfig"
make -C libs/defiant-storage test PREFIX="$PWD/.local"
```

| Command | What it does |
| --- | --- |
| `make test` | Runs the tests and the other checks |
| `make check-model` | Plants mistakes in the code and checks that the tests catch them |
| `make test-asan` | Runs the tests with memory and undefined-behavior checks |
| `make test-valgrind` | Runs the tests under Valgrind (Linux only) |
| `make fuzz` | Builds and runs the fuzzers (needs Clang) |
| `make docs` | Builds the reference manual |

The tests a storage library has to pass are in
[`tests/conformance/`](tests/conformance). They are installed with this library, so
a new one can run them.

## License

LGPL-3.0-only. See [COPYING.LESSER](COPYING.LESSER), and [COPYING](COPYING) for
the GPL text it builds on.

Contributions are not being accepted at this time.
[CONTRIBUTING.md](CONTRIBUTING.md) says what helps instead.
