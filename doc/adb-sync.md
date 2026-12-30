# Synchronized address books

This note describes the planned replacement of the `.adb` files with a local
SQLite database synchronized with an IMAP server, so that the same address
books can be used on several machines.


## Goals and non-goals

Goals:

- Use the same address books on several machines, with changes done on any of
  them, including autocollected addresses, propagated to the others.
- Work offline: the local copy is complete and usable without the server.
- Use only IMAP for synchronization, as it is the only server that Mahogany
  users are guaranteed to have.
- Keep the data readable and usable by other programs.
- Remember the folders in which the addresses were collected, so that the
  addresses from the current folder, then from its parents, can be proposed
  first when completing addresses (implementing this ordering is not part of
  the initial work, but the data needed for it is).

Non-goals:

- Sharing address books between different users. Using a separate IMAP folder
  for each book makes this possible later, using IMAP ACLs, but conflict
  handling described below is only suitable for a single user.
- Field-level merging of concurrent changes to the same entry.
- Synchronization with CardDAV or other address book servers.


## Overview

There are three parts:

1. **Local store**: a new ADB provider (`ProvSQLite.cpp`) implementing
   `AdbBook`, `AdbEntryGroup` and `AdbEntry` on top of a SQLite database. The
   rest of Mahogany (the ADB editor, address expansion, autocollect) uses it
   through these interfaces, as it uses the `.adb` files now.

2. **Synchronization**: a component which exchanges changes between the local
   store and one IMAP folder per address book. Each entry is stored on the
   server as a separate message containing a vCard 4.0 object.

3. **Import**: a one-time conversion of the existing `.adb` files to the local
   store, available as "Book|Import old address books..." in the ADB editor.

SQLite is built from the amalgamated sources in the `lib/sqlite3` submodule,
with its symbols hidden, so that it doesn't conflict with the system SQLite
used by other libraries in the same process (e.g. WebKit).


## Local store

All address books are stored in a single database file, `addressbook.db`, in
the user's Mahogany directory.

The SQLite provider is the native one, i.e. it is returned by
`AdbDataProvider::GetNativeProvider()` and so is used for the books created
by importing address books in other formats and for the books created by
name without specifying the provider, notably the default autocollect book,
`autocollect`. The `.adb` files are still handled by the provider which used
to be the native one, called the old provider (`OLD_ADB_PROVIDER_NAME`) now.

### Schema

```sql
-- One row per address book.
CREATE TABLE books (
    id              INTEGER PRIMARY KEY,
    name            TEXT NOT NULL COLLATE NOCASE UNIQUE,
                                            -- identifies the book, fixed
    title           TEXT NOT NULL DEFAULT '',   -- shown to the user, the
                                                -- name is used if empty
    description     TEXT NOT NULL DEFAULT '',
    -- Synchronization state, NULL/0 if the book is not synchronized yet.
    server_folder   TEXT,                   -- Mahogany folder name
    uid_validity    INTEGER NOT NULL DEFAULT 0,
    last_uid        INTEGER NOT NULL DEFAULT 0, -- highest UID already seen
    -- Summary of the folder after the last synchronization, see "Quick
    -- check" below, NULL count if unknown.
    summary_count   INTEGER,                -- number of messages
    summary_last_uid INTEGER NOT NULL DEFAULT 0 -- UID of the last one
);

CREATE TABLE entries (
    id              INTEGER PRIMARY KEY,
    book_id         INTEGER NOT NULL REFERENCES books ON DELETE CASCADE,
    uuid            TEXT NOT NULL,          -- AdbEntryMetadata::id (UUIDv7)
    path            TEXT NOT NULL,          -- containing group, "A/B/C",
                                            -- "" for the book root
    name            TEXT NOT NULL,          -- AdbField_NickName, the key
    created         INTEGER,                -- NULL if unknown
    modified        INTEGER,                -- NULL if unknown
    autocollected   INTEGER NOT NULL DEFAULT 0,
    hidden          INTEGER NOT NULL DEFAULT 0, -- not used for expansion
    -- All the other AdbField values, one column per field, e.g.:
    full_name       TEXT NOT NULL DEFAULT '',
    first_name      TEXT NOT NULL DEFAULT '',
    family_name     TEXT NOT NULL DEFAULT '',
    email           TEXT NOT NULL DEFAULT '',   -- primary e-mail
    -- ... (one column per remaining AdbField) ...
    -- Synchronization state.
    server_uid      INTEGER,                -- UID of the message with the
                                            -- current version, 0 if not
                                            -- known yet, NULL if never
                                            -- uploaded
    dirty           INTEGER NOT NULL DEFAULT 1, -- changed since last upload
    deleted         INTEGER NOT NULL DEFAULT 0, -- tombstone, see below
    UNIQUE (book_id, uuid)
);

-- Tombstones don't prevent creating new entries with the same name.
CREATE UNIQUE INDEX entries_key ON entries (book_id, path, name)
    WHERE deleted = 0;

-- Additional e-mail addresses, in order.
CREATE TABLE emails (
    entry_id        INTEGER NOT NULL REFERENCES entries ON DELETE CASCADE,
    position        INTEGER NOT NULL,
    email           TEXT NOT NULL,
    PRIMARY KEY (entry_id, position)
);

-- Folders in which the entry address was collected.
CREATE TABLE entry_folders (
    entry_id        INTEGER NOT NULL REFERENCES entries ON DELETE CASCADE,
    folder          TEXT NOT NULL,          -- Mahogany folder name
    PRIMARY KEY (entry_id, folder)
);

-- Full text index of the names, see "Lookup" below, kept up to date by
-- triggers on entries.
CREATE VIRTUAL TABLE entries_names USING fts5 (
    full_name, first_name, family_name,
    content = 'entries', content_rowid = 'id',
    tokenize = 'unicode61 remove_diacritics 2'
);

CREATE INDEX entries_name ON entries (name COLLATE NOCASE)
    WHERE deleted = 0;
CREATE INDEX entries_email ON entries (email COLLATE NOCASE)
    WHERE deleted = 0;
CREATE INDEX emails_email ON emails (email COLLATE NOCASE);
CREATE INDEX folders_folder ON entry_folders (folder);
```

The book name is used to identify it in Mahogany configuration, as the file
name is used for the `.adb` files, and as the name of its folder on the
server, so it can't be changed (and can't contain `/`). The name shown to
the user is its `title`, which can be changed, like the name stored in the
`.adb` file header.

The entry UUID is called `uuid` and not `uid` to avoid confusing it with the
IMAP message UIDs, stored in `server_uid`. The column containing the group
path is called `path` rather than `group`, which is an SQL keyword.

There is no separate table for groups: they exist only as the paths of the
entries in them, both locally and on the server. A group without entries
disappears. The groups created by the user are remembered in memory until
the program exits, so that entries can be added to them.

`AdbField_ExpandPriority` is stored as the `hidden` flag, as -1, meaning
that the entry must not be used for address expansion, is the only value of
this field which is actually used. Its other values are not preserved.

The schema version is stored in `PRAGMA user_version` to allow upgrading it
later.

Using one column per field, rather than storing the vCard text, keeps the
provider simple, as `AdbEntry` is field-based, and allows indexing the fields
used for lookup. The vCard is generated only when uploading the entry.

The database is accessed by `AdbSQLiteStore` class (`adb/AdbSQLiteStore.h`), which
doesn't depend on the rest of the ADB code and can be tested on its own, and
`AdbBook`, `AdbEntryGroup` and `AdbEntry` interfaces are implemented on top
of it in `ProvSQLite.cpp`.

### Lookup

Address expansion becomes SQL queries over `entries` and `emails`, replacing
the in-memory index used for the `.adb` files, which had to be rebuilt after
any change and so would have to be rebuilt whenever an address is
autocollected:

- E-mail addresses and nicknames are matched by prefix, using the normal
  indices above. NOCASE collation only folds the case of ASCII characters,
  but this doesn't matter when the string being looked up is ASCII, as is
  almost always the case for them. Otherwise, the table is scanned as for
  the substring searches below.
- Names are matched by the prefix of any word in them, using the FTS5 index
  (e.g. `entries_names MATCH '"doe"*'`). This allows expanding both "John"
  and "Doe" to "John Doe", even for the autocollected entries which only
  have the full name and not the first and family names. Unlike the current
  code, which matches the beginning of the entire field only, this finds
  entries by any part of their name, and ignores accents, so that "Zelie"
  also finds "Zélie". The FTS index is updated by triggers on `entries`.
- Substring and wildcard searches (`MP_ADB_SUBSTRINGEXPANSION`), as well as
  searches in the other fields (e.g. organization) or for the exact full
  name (used when autocollecting addresses), can't use the indices and scan
  the table, which takes about 15ms for 10000 entries.
  They use `adb_lower()` SQL function, which converts the string to lower
  case in the same way as `wxString::Lower()`. This function depends on the
  current locale and so can be used only in the queries, but not in the
  schema.

The results are returned in the same order as when searching the book
recursively, i.e. the entries of the subgroups come before the entries of
their parent group.

FTS5 must be enabled when compiling SQLite (`SQLITE_ENABLE_FTS5`).

### Metadata

`AdbEntryMetadata` maps directly to the `uuid`, `created`, `modified` and
`autocollected` columns:

- New entries get a new UUIDv7 as their `uuid`, and `created` and `modified`
  set to the current time.
- `modified` is updated whenever any field changes, unless `SetMetadata()` was
  called (this is used by the import and synchronization code to preserve the
  original times).
- Autocollect sets `autocollected` instead of adding a comment to the entry.

### Deletions

Deleting an entry which was already uploaded (i.e. has a non-NULL
`server_uid`) doesn't remove its row, but sets `deleted` to 1, sets
`modified` to the deletion time and clears all its other data. The row is
removed after the deletion is propagated to the server. Entries with
`deleted` set are invisible through the `AdbEntryGroup` interface.

Deleting an entry which was never uploaded removes its row immediately.

`server_uid` is 0 for the entries which were uploaded, but whose message UID
is not known yet: the push doesn't learn the UIDs of the messages it appends,
only the following pull does (see below). Using 0, which is never a valid
UID, rather than NULL for them ensures that such entries still become
tombstones when they are deleted, even if the pull fails, as otherwise the
next pull would find their message and restore them.


## Server format

Each address book corresponds to an IMAP folder. As for the configuration
synchronization, which uses `MP_SYNC_FOLDER`, the server location is
configured by a new option, `MP_ADB_SYNC_FOLDER`, containing the name of a
folder in Mahogany folder tree. The folders for the books are created as its
subfolders, named after the books, e.g. `Contacts/Personal`, and are opened
using `MailFolder::OpenFolder()`, which reuses the existing server settings,
login and TLS handling. The parent folder must be an IMAP folder, and the
subfolders are added to the folder tree and created on the server when they
don't exist yet.

The name of the folder used for the book is stored in `server_folder`. If
it changes, e.g. because `MP_ADB_SYNC_FOLDER` was changed, the
synchronization state of the book is reset: all its entries become dirty
and never uploaded, and its tombstones are removed. Otherwise the entries
not found in the new folder would be considered as deleted on the server.

Each entry is stored as a message:

```
From: Mahogany <mahogany@localhost>
Subject: Jean-Luc Picard
Date: Wed, 09 Dec 2026 19:27:26 +0000
Message-ID: <01a25cdc-29d1-70ef-95fd-2dd52580ffdb.20261209T192726Z@mahogany>
MIME-Version: 1.0
Content-Type: text/vcard; charset=utf-8
Content-Transfer-Encoding: quoted-printable

BEGIN:VCARD
VERSION:4.0
UID:urn:uuid:01a25cdc-29d1-70ef-95fd-2dd52580ffdb
...
END:VCARD
```

The `Subject` makes the folder readable in any mail client. The
`Message-ID` contains the entry ID and its revision, i.e. the vCard `UID`
and `REV` properties, so that synchronization can decide what to do with a
message by fetching just its envelope, which `MailFolder` already does in
batches, without fetching the message itself. Servers and other clients
don't change the `Message-ID`, unlike custom headers, which may not be
preserved when the messages are copied. Quoted-printable encoding keeps the
message 7-bit while leaving it mostly readable.

The revision is the `modified` time of the entry, so all clients agree on
which version of the entry is the newest. If it is unknown, as for the
entries imported from `.adb` files, the `created` time is used instead and,
if this one is unknown too, the Unix epoch (`19700101T000000Z`), so that any
change done on any machine is newer than it. The same revision, returned by
`AdbGetEntryRevision()`, is used for the local entries when comparing them
with the messages.

More details about the message format (`adb/AdbMessage.h`):

- The `Subject` is the full name of the entry or, if it is empty, its nick
  name. It is encoded as described in RFC 2047 if it contains non-ASCII
  characters.
- The `Date` is the revision of the entry, or the time of the upload if it
  is unknown.
- The `Message-ID` syntax (RFC 5322) doesn't allow spaces, `@`, angle
  brackets, quotes or non-ASCII characters in it. The UUIDs generated by
  Mahogany don't contain any of them, but the entries created from vCards
  made by other programs may have arbitrary IDs, so all characters other
  than ASCII letters, digits, `-` and `_` are escaped as `=XX`, using the
  hexadecimal values of their UTF-8 bytes. This includes any `.` in the ID,
  so that the revision is always after the only `.` in the `Message-ID`.
- When reading the message, the entry ID and the revision are taken from
  the `Message-ID` even if the vCard `UID` or `REV` differ from them, as
  synchronization relies on the entry being the same as described by the
  `Message-ID`. This shouldn't happen unless the vCard was edited in another
  program, so a warning is given if it does.
- Messages using `base64` or no transfer encoding at all can be read too.

### vCard mapping

The vCard 4.0 (RFC 6350) reader and writer are implemented in Mahogany itself:
the versit library used before only supported vCard 2.1, and the existing
third-party C++ libraries are either part of large frameworks or not
reliable enough. Only the text format is needed: content lines, folding at
75 octets, escaping of `\`, `,`, `;` and newlines, parameters (including
quoted values) and structured values.

| AdbField / metadata  | vCard property                                    |
|----------------------|---------------------------------------------------|
| NickName (key)       | `NICKNAME`                                        |
| FullName             | `FN`                                              |
| FamilyName, FirstName, Prefix | `N` (components 1, 2 and 4)              |
| Title                | `TITLE`                                           |
| Organization         | `ORG`                                             |
| Birthday             | `BDAY`                                            |
| Comments             | `NOTE`                                            |
| EMail                | `EMAIL;PREF=1`                                    |
| OtherEMails          | `EMAIL`, one per address, in order                |
| HomePage             | `URL`                                             |
| ICQ                  | `IMPP:icq:...`                                    |
| PrefersHTML          | `X-MAHOGANY-PREFERS-HTML`                         |
| ExpandPriority       | `X-MAHOGANY-EXPAND-PRIORITY`                      |
| H_* address fields   | `ADR;TYPE=home`                                   |
| H_Phone, H_Fax       | `TEL;TYPE=home,voice`, `TEL;TYPE=home,fax`        |
| O_* address fields   | `ADR;TYPE=work`                                   |
| O_Phone, O_Fax       | `TEL;TYPE=work,voice`, `TEL;TYPE=work,fax`        |
| group path           | `X-MAHOGANY-GROUP`                                |
| id                   | `UID:urn:uuid:...`                                |
| created              | `CREATED` (RFC 9554)                              |
| modified             | `REV`                                             |
| autocollected        | `X-MAHOGANY-AUTOCOLLECTED:1`                      |
| collected in folders | `X-MAHOGANY-FOLDER`, one per folder               |

The `ADR` components defined by RFC 6350 are: PO box, extended address,
street, locality, region, postal code and country. The `.adb` fields map to
them as `POBox`, (unused), `StreetNo` and `Street` joined by a space, `City`,
`Locality`, `Postcode` and `Country`: "Locality" is used for the state or
region by the existing vCard export and text import code. RFC 9554 adds
separate street number and street name components to `ADR`, which are also
written, so that these fields can be read back exactly; as recommended by
this RFC, the combined street component is still written for compatibility,
but ignored when reading if the new components are present.

A few more details:

- `FN` is required by RFC 6350, so it is always written, even if it is empty.
- `BDAY` is written with `VALUE=text` unless it is in one of the vCard date
  formats, as the default value type of this property is a date.
- When reading, the primary e-mail address is the one with the smallest
  `PREF` value (or `TYPE=pref` in vCard 3.0), or the first one if none has
  it.
- As the nick name is the entry key, it must be always set: if a card
  doesn't have `NICKNAME`, the full name or, if there is none, the primary
  e-mail address is used instead.

When reading cards written by other programs, unknown properties are
ignored and missing ones are left empty. Cards written by Mahogany must be
read back without any loss.

The generic vCard reader and writer are in `adb/VCard.h` and the mapping
between them and the entry data in `adb/AdbVCard.h`.


## Synchronization

Synchronization of a book consists of a pull, followed by a push, followed by
another pull. It runs automatically (see below) and can also be run manually
using "Book|Synchronize" command in the ADB editor, which synchronizes all
books. It uses `MailFolderCC` functions working efficiently with big folders,
without retrieving the headers of all messages.

When synchronization completes, it logs a message with the number of entries
uploaded to and downloaded from the server, and deleted locally or on the
server, if any of them is non-zero. When all books are synchronized, another
message with the totals for all of them is logged after the messages for the
individual books, so that it's shown as the main message when the log is
shown in a dialog, while the messages for each book are in its details.

While synchronization runs, a progress dialog shows the book being
synchronized and the current step: checking the messages on the server, or
downloading, uploading or deleting entries, with the number of entries done.
It is updated after each batch of entries (see "Push" below), as
`AdbSyncBook()` reports its progress using an optional callback.

Unusual situations described below don't prevent synchronization from
continuing, but are logged, so that it's possible to understand what happened
later. Like the summary message, they are logged as normal messages, shown in
the log window and the info bar, and not as errors.

### Automatic synchronization

Synchronization runs in the main thread, as c-client is not thread-safe, but
this is acceptable as it is cheap when nothing changed (see "Quick check"
below), similarly to checking for new mail. A timer calls
`AdbSyncOnTimer()` once a minute, which synchronizes:

- All books, a minute after startup and then every `MP_ADB_SYNC_INTERVAL`
  minutes (5 by default). The first time, the books existing on the server
  but not locally are also offered to be added (see "Groups and books").
- Only the books with local changes, i.e. for which
  `AdbSQLiteStore::HasChangesToPush()` returns true, the rest of the time.
  This sends local changes, e.g. the addresses added by autocollect, to the
  server within a minute, grouping the changes done during it together, and
  doesn't access the server at all if there are none.

When exiting, the books with local changes are synchronized one last time by
`AdbSyncOnExit()`. Setting `MP_ADB_SYNC_INTERVAL` to 0 disables automatic
synchronization, including this one.

Automatic synchronization is skipped:

- While the entry being edited in the ADB editor has unsaved changes, as
  saving it would overwrite the changes done to it by synchronization. The
  editor doesn't keep the other entries in memory, but it does keep the
  tree of the books, so if synchronization changes any entries, or fails
  after possibly changing some of them, it reloads the books in the editor,
  restoring the selection and the expanded branches, as its "Synchronize"
  command does.
- While a modal dialog is shown, which could be using the address books,
  e.g. when importing them.
- While background processing is not allowed, e.g. while another
  synchronization is running.
- After a failure, until the interval expires, to avoid giving the same
  error every minute when the server is unavailable.

Unlike manual synchronization, it shows the progress dialog only if it takes
more than 2 seconds and logs the normal messages, including the summary
ones, as status messages, shown only in the log window, as there is no need
to draw the user attention to the changes done by it. Errors are still shown
as usual.

### Pull

1. Open the folder. If its `UIDVALIDITY` differs from the stored
   `uid_validity`, forget `last_uid` and set all non-NULL `server_uid` values
   to 0, as the UIDs are not known any more: this is handled like the first
   synchronization, and the entries are matched by the ID in the
   `Message-ID` of their messages.

2. Fetch the envelopes of all messages with UIDs greater than `last_uid` and
   get the entry ID and revision from their `Message-ID`. Messages with a
   `Message-ID` not in this format are ignored.

   If several messages have the same entry ID, the one with the newest `REV`
   is used and the others are marked as deleted. If the `REV` values are the
   same, the message with the highest UID is used. All clients apply the
   same rule, so they agree on the result. This is logged too.

   The used message is compared with the local entry with the same ID, if
   any, using the revision of the local entry as defined in "Server format"
   above:

   - If there is no local entry with this ID, fetch the message and add the
     entry.
   - If the local entry has the same `REV`, this is its current version,
     typically the message we uploaded ourselves (see "Push" below): just
     record its UID in `server_uid`. If the entry is still dirty, e.g.
     because the program crashed before marking it as uploaded, it is just
     uploaded again.
   - If the message `REV` is newer than the local one, fetch the message and
     replace the local entry, clearing `dirty`. If the local entry was dirty,
     i.e. its local changes are lost, log it. If the local entry is a
     tombstone, whose `modified` time is the time of its deletion, it is
     restored, which is logged too.
   - Otherwise the local version wins. If the local entry is a tombstone,
     record the message UID in `server_uid`, so that the push deletes it, as
     for any tombstone. If not, mark the message as deleted and log that the
     server version was ignored if the local entry is dirty.

   Whenever the UID of the message containing an entry changes, the message
   with the old UID, if known, is marked as deleted. Normally it was already
   deleted by the client which uploaded the new version, but it could have
   crashed before doing it.

   Fetched messages which can't be parsed are skipped, after logging an
   error.

   If a fetched entry has the same name and group as a different local
   entry, which happens when the same entry is created on several machines,
   e.g. by autocollecting the same address, both of them are merged
   together, as there can be only one entry with the given name in a group.
   The entry with the smaller ID is kept and the other one is merged into it
   using the same rules as for the import of `.adb` files (see below). The
   other entry is deleted, both locally and on the server. If merging
   changed the kept entry, its revision is set to the current time, but at
   least one second after the revisions of both entries, so that it is
   uploaded during the push and the other clients see it as a newer
   version. All clients apply the same rules, so they end up with the same
   merged entry.

3. Get the list of all UIDs in the folder (`UID SEARCH ALL`, or `VANISHED`
   with QRESYNC if the server supports it). Local entries whose `server_uid`
   is known (i.e. not 0) and no longer present were deleted on another
   machine: delete them locally, unless they are dirty, in which case they
   are kept, and uploaded again by the push, so that the local changes are
   not lost, which is logged. Tombstones whose messages are not present any
   more are removed.

   If `last_uid` was 0, i.e. this is the first synchronization or the
   `UIDVALIDITY` changed, all messages in the folder were checked during the
   previous step, so the entries with `server_uid` 0 whose ID was not seen
   are not present on the server any more either and are handled in the
   same way. This is needed to detect the deletions done on other machines
   after a `UIDVALIDITY` change.

4. Expunge the messages marked as deleted and update `last_uid` and the
   folder summary (see "Quick check" below).

The deletion check in step 3 must be done after step 2, as an entry
updated on another machine has a new message with a new UID, while the
message with its old UID was deleted.

### Quick check

Getting the UIDs of all messages in the folder, as done by step 3 of the
pull, is relatively expensive for big folders, so it is avoided when the
folder didn't change since the last synchronization. To check for this, the
number of messages in the folder and the UID of the last one, called the
folder summary, are stored after each pull. As new messages always get UIDs
greater than the UIDs of all messages which were ever in the folder, if the
`UIDVALIDITY` and the summary are the same, the folder contains exactly the
same messages: a new message would have changed the last UID, and deleting
messages without adding new ones would have changed their number. Getting
the summary only requires retrieving the UID of the last message, if it is
not known yet.

So synchronization starts by comparing the current summary with the stored
one: if they're the same and there are no local changes to push, i.e. no
dirty entries nor tombstones with known message UID, nothing else is done.
If there are local changes, the first pull is skipped, as there is nothing
to download, but the pull after the push is done in any case, to update the
summary. This makes synchronization cheap in the common case, allowing to
do it often.

The stored summary must only be set when the book is known to reflect
exactly the messages in the folder having it, otherwise changes done on
other machines could be missed. So it is reset before starting a pull or
changing the folder in the push, and is set at the end of the pull to the
summary of the UIDs retrieved in step 3, without the messages deleted in
step 4, but only if none of these UIDs is greater than the last UID
retrieved in step 2: otherwise a message was added in between and wasn't
processed. Messages deleted by other machines while the pull runs can only
make the stored summary differ from the real one, which results in an
unnecessary full synchronization, but never in missing changes.

### Push

1. For each dirty entry, append a new message with its current contents to
   the folder. Its UID is not needed: the following pull finds this message
   and records its UID, as described above. This avoids depending on the
   UIDPLUS extension, which `MailFolder::AppendMessage()` doesn't support.
   Then mark the message with the previous `server_uid`, if known, as
   deleted and, only after this, clear `dirty` and set `server_uid` to 0.

2. For each tombstone whose `server_uid` is known, mark its message as
   deleted and remove the row. The tombstones with `server_uid` 0 are kept
   until a pull finds their message and records its UID.

3. Expunge the messages marked as deleted.

The entries are uploaded and the messages are deleted in batches of 100, to
avoid doing a server round trip for each of them.

If the program crashes between appending the new message and marking the
entry as uploaded, the entry remains dirty, and the next pull finds the
message with the same revision and records its UID, deleting the old
message, if it still exists. The entry is then uploaded again, as it is
still dirty, and the duplicate message is deleted by this push.

### Conflicts

The only conflict resolution is "the newest change wins", for the whole
entry, based on the `REV` values, which come from the clocks of the
machines making the changes. This is enough for one person using several
machines, but changes done to the same entry on two machines between two
synchronizations lose the older one.

The exception is a modification done on one machine to an entry deleted on
another one: if the deletion is synchronized first, the tombstone doesn't
exist any more when the modification is synchronized, so the modified entry
is kept, and restored on the other machine, even if the deletion was more
recent. This is preferable to losing the changes.

Entries with the same name created in the same group on several machines
are merged, as described in "Pull" above, instead of keeping just one of
them.

### Groups and books

Groups are not synchronized on their own: an entry carries its group path,
and groups appear as soon as there are entries in them.

Each book is synchronized with its own folder. Books are created on the
server when they are synchronized for the first time, and folders found on
the server under the configured parent are offered to be added as local
books.

The folders on the server are listed using `MailFolderCC::ListSubfolders()`,
which uses `mail_list()` with `%` wildcard, i.e. only lists the direct
subfolders, ignoring the ones which can't contain messages. This is done
when synchronizing all books using "Book|Synchronize" command and during the
first automatic synchronization of all books in each session, as it requires
a new connection to the server. If there are any folders without the
corresponding local books, a dialog listing them, all checked by default,
is shown and the chosen books are created, added to the list of books used
by the ADB editor and address expansion, and synchronized immediately. The
names of the books not chosen are stored in `MP_ADB_SYNC_IGNORED_BOOKS` and
not offered again, while cancelling the dialog offers all of them again the
next time.

This allows using the synchronized books on another machine by just choosing
the folder for them, without having to import anything there.


## Autocollect and folder affinity

Autocollect currently creates groups named after the folder in which the
address was collected. With the new store, it puts all entries in the book
root and records the folder in `entry_folders` instead. When an address which
is already known is seen again in a different folder, the folder is added to
the existing entry. Adding a folder modifies the entry, so it is uploaded
again: this happens only the first time an address is seen in each folder.

This is done for the books for which `AdbBook::SupportsFolders()` returns
true, using `AdbEntry::AddFolder()`, i.e. only for the SQLite books: the
other ones still use the groups. As all entries are in the book root, the
existing entry is searched for in the entire book and not only in the
group corresponding to the folder, which is fast thanks to the indices.

This allows ordering completions by proximity of the folder in which they were
collected to the current one: the current folder first, then its parent, and
so on, then all the rest. This ordering is not implemented as part of this
work.


## Import

"Book|Import old address books..." in the ADB editor imports all `.adb`
books into the local store: those in the list of books used by the ADB
editor and for address expansion, and the books used for autocollection,
which can be set globally or for individual folders. Each book is imported
into the SQLite book named after its file, without the `.adb` extension,
which is created if it doesn't exist yet. The editor saves all changes to
the books before the import and reloads the updated list of books after it.

A book imported into the SQLite book currently used for autocollection is
handled as an autocollect book too: after an import, the settings refer to
the new books, but importing the old ones again, e.g. after reopening them
in the editor, must still filter their addresses.

If synchronization is configured, the target books are created if necessary
and synchronized before the import, so that the entries already uploaded
from another machine are downloaded and the imported entries are merged into
them using the rules below, i.e. by e-mail address first, instead of being
added as new entries and merged by name only during the next
synchronization. Merging only changes an entry, and sets its `modified` time
to the current time, if it really adds something to it, so only the entries
which differ from the ones on the server are uploaded when the books are
synchronized again after the import. If the first synchronization fails,
nothing is imported, while a failure of the second one only results in a
warning, as the changes are uploaded during the next synchronization. This
allows switching another machine to the synchronized books by just choosing
the folder for them and importing its `.adb` books.

Mahogany will also offer to run this command once, at startup, if the local
store is empty and `.adb` files exist. This is done by calling
`AdbMigrateBooks()` with `AdbMigrateCaller::Startup` before showing the ADB
editor, if it was shown when the program exited, as the import can't be
done while it is shown. The question explains why the books need to be
imported and that this can be done later using the editor command too, and
`MP_ADB_IMPORT_OFFERED` is set when it is asked, whatever the answer, so that
it is never asked again. Nothing is shown if there is nothing to import, so
that new users don't see anything.

For each entry:

- All fields are copied as they are stored, using `GetFieldInternal()`.
- If the comment consists only of "This entry was automatically added on
  ...", the comment is removed, `autocollected` is set and `created` is set
  to the date in it. The comment is matched both in English and in the
  current language, as it was translated when it was written; the date
  format is fixed (`%d/%b/%Y %H:%M:%S`) but the month names may be
  translated too.
- For the autocollect book (`MP_AUTOCOLLECT_ADB`), the group path is the
  folder in which the address was collected: it is added to `entry_folders`
  and the entry is put in the book root.
- An entry whose full name contains `/` was stored by the old code in a
  subgroup named after the part of the name before the slash. If the group
  path ends with the components of the full name before the last slash, they
  are removed from it. The nick name, which was the part after the last
  slash, is kept, as the names of the entries can't contain slashes.
- For the autocollect book, the addresses which match `MP_AUTOCOLLECT_IGNORE`
  (`*noreply*@*` by default) or look automatically generated, if
  `MP_AUTOCOLLECT_IGNORE_GENERATED` is on, are removed from the entry, as they
  would not have been collected with the current options. If no addresses
  remain, the entry is skipped. The number of removed addresses and skipped
  entries is logged at the end of the import.
- If an entry having the primary e-mail address of the imported entry (as
  either its primary or additional address), or, failing that, an entry
  with the same name in the same group, already exists in the target book,
  the entry is merged into it: empty fields are filled, other e-mail
  addresses and folders are added, and the earliest `created` is kept. This
  makes running the import on several machines safe: entries already
  uploaded from another machine are not duplicated. It also merges the
  entries for the same address collected in different folders, which were
  in different groups of the autocollect book. Entries with the same
  address are only merged if both or neither of them have expand priority
  of -1, as otherwise merging them would hide the addresses of the entry
  used for expansion, or make the addresses the user excluded from it used
  again.
- The imported entries get new UUIDs. Their `created` time is only known for
  the autocollected entries, as described above, and their `modified` time
  is unknown, so it remains NULL.

The `.adb` files are not modified, and the options referring to them, i.e.
the list of books and `MP_AUTOCOLLECT_ADB`, are changed to refer to the new
books only after the import of all books succeeds. Each book is imported in a
single transaction, so a failure leaves the books imported before it in the
store, but this is harmless as importing them again merges the entries.

Uploading the existing books creates a message per entry. Appending each one
separately takes a server round trip each, so the initial upload should use
`MULTIAPPEND` if the server supports it.


## Tests

Mahogany doesn't have unit tests yet. A test program using Catch2, added as a
submodule in `lib/catch2`, is built only if the new `BUILD_TESTS` CMake option
is on. It is used for the vCard code and the SQLite provider, which can be
tested without the GUI, using a temporary database.

The synchronization algorithm is implemented in `adb/AdbSync.h` using an
abstract interface for the server folder, which is implemented using
`MailFolder` in the program and in memory in the tests, which simulate
synchronizing two machines with the same folder.


## Implementation steps

Each step is usable and testable on its own:

0. Remove the ADB providers other than the native one: BBDB, PalmOS (and the
   PalmOS module, which uses it), passwd, line-based and dummy. Nobody uses
   them and this reduces the amount of code to update when changing the ADB
   interfaces.
1. vCard 4.0 reader and writer, with tests covering escaping, folding and
   round-tripping all fields.
2. SQLite provider, usable locally, without synchronization, with tests.
3. Import from `.adb` files into the local store, still without
   synchronization, and switching autocollect and expansion to the new books.
4. Synchronization.
5. Ordering completions by folder affinity.
