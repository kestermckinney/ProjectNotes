# Local API design

Branch: `feature/API`. Prepared: 2026-12-27. Status: implemented 2026-12-27 (all phases). See "Implementation status" for what was not verified and where the build differs from the plan.

## Implementation status

The API is in `ProjectNotesApi/`, with the app's side in `DesktopAppControllerApi.cpp`. `tst_api` covers the methods, the socket and a Python client that shares no code with the app; `tst_uismoke` covers the Preferences option and records that change while they are open.

What the build settled or changed:

- **Open records.** The risk was real: the note page keeps unsaved text and a row number. Before a client changes a record that is on screen, the page now saves what has been typed. If that changes the record, the client gets `conflict` and nobody's text is lost. Afterwards every open page finds its row again and reloads, and the page of a deleted record closes.
- **The database lock** is now recursive, and the API holds it for a whole transaction. Otherwise the GUI could take the lock between two statements and then wait on the transaction it was blocking, until the user's own save timed out.
- **IDs must match exactly.** `DataService` ignores case when it compares IDs, but the write path does not, so an ID in the wrong case would have inserted a stray record.
- **Socket location on macOS.** The socket is in the data folder, because macOS removes old files from the temporary folder.
- **Primary project folder.** Deleting a location clears the project's link to it. Restore puts the link back.
- **References that were already broken** before a delete do not block its restore.
- **Team members who attended a meeting** can still be deleted, as in the app. The check meant to prevent it names a column `meeting_attendees` does not have; it used to log an SQL error, and is now skipped.
- **More error codes:** `failed` and `hello-required`.
- **The outside client in the tests is Python**, not Node.

Not verified:

- Windows and Linux builds. The code has been built and run on macOS only.
- Where the endpoint file of a Microsoft Store build ends up.
- Restoring a record on one device and seeing it return on another through cloud sync. The restored rows are queued for sync, which the tests check.

## Goal

Give outside programs a stable, local interface to the running Project Notes desktop app. The first client is an MCP server, developed in its own project, that lets AI assistants answer questions about projects and record notes, items and contact changes.

This plan covers the API only. The MCP protocol, tool wording, and the MCP server's language, packaging and installation belong to that other project.

Not in the first version: remote access, the mobile app, the Mac App Store build, sending email, scheduling meetings, and opening files from project locations.

## Decisions

Confirmed 2026-12-27:

1. **Clients.** Claude and ChatGPT come first, in their terminal and desktop applications.
2. **Separate MCP project.** It shares no code with this repository, so the API needs a published contract.
3. **Every kind of record can be deleted,** and a delete can be restored. Deleting marks records deleted, as the app does.
4. **Contacts can be created and updated.**
5. **Internal items and budget figures are not hidden.**
6. **An option under Preferences enables the API.**
7. **The Mac App Store build waits.**

Proposed:

8. **The app serves the API.** Clients never open the database. Changes refresh open lists the way plugin changes do.
9. **Local socket, no TCP port,** limited to the current OS user.
10. **Task-shaped methods for reading and writing.** `items.create`, not `save(entity, record)`. Delete and restore are the exception: one method each covers every kind of record.
11. **Off by default.**
12. **Strict writes.** A create never changes an existing record, and an update never makes a new one.

## Architecture

```text
AI client: Claude Code, Claude Desktop, Codex, ChatGPT desktop
   |  MCP
MCP server               separate project
   |  JSON-RPC 2.0 over a user-only local socket
- - - - - - - - - - - -  this plan starts here
ApiServer                connections, limits
ApiService               own thread: methods, defaults, strict writes
DataService              existing: queries, import rules, transactions
SQLite
```

A new static library, `ProjectNotesApi/`, holds `ApiServer`, `ApiService` and `ApiCatalog`.

`ApiService` runs on its own thread with its own `DataService`, as each plugin does. Its row changes go to the GUI thread and follow the `pluginDataChanged` path in `DesktopAppControllerPlugins.cpp`: `pushRowChange()`, `updateDisplayData()`, folder reload. That handler also suppresses change events to plugins. API changes should not be suppressed, because a plugin such as the IFS tracker sync needs to hear about them.

### Alternatives considered

| Option | Why not |
| --- | --- |
| Clients open SQLite directly | Works with the app closed, but ties every client to the schema, leaves open lists stale, and skips the import rules. |
| HTTP on localhost | Any local process, and potentially a web page, can reach a port. It needs tokens and `Origin` checks. It may suit the App Store build later. |
| Build MCP into the app | Ties app releases to a protocol that changes on its own schedule. |
| Write it as a plugin | Plugins cannot listen for connections. |

## The contract

Because the client lives elsewhere, three things are published and kept stable.

**Catalog.** `ApiCatalog` defines every method: name, description, argument and result JSON Schemas, and an `effect` of `read`, `add`, `change`, `delete` or `restore`. An MCP server can map `effect` to its tool annotations. `api.describe` returns the catalog at run time. The same content is exported to `docs/api/projectnotes-api-v1.json`, so a client can be built and can list its tools while Project Notes is closed. A test fails if the file and the code disagree.

**Endpoint file.** The app writes `api-endpoint.json` to its data folder when it starts listening and removes it on exit:

```json
{"apiVersion":1,"appVersion":"6.6.0","profile":"","pid":4182,
 "socket":"/run/user/1000/app/com.projectnotespro.ProjectNotes/api/3f9a..."}
```

`socket` is the complete name from `QLocalServer::fullServerName()`: a Unix domain socket path, or a `\\.\pipe\` name on Windows. Common languages can open both without Qt. The file holds no secret. After a crash it may be stale, so a client treats a refused connection as "not running".

| Build | Data folder |
| --- | --- |
| Windows installer | `%APPDATA%\Project Notes` |
| Microsoft Store | To verify: Windows may redirect this folder to a private copy |
| macOS direct download | `~/Library/Application Support/Project Notes` |
| Linux Flatpak | `~/.var/app/com.projectnotespro.ProjectNotes/data/projectnotes` |

A developer profile uses its own subfolder, and so has its own endpoint file.

**Versioning.** `apiVersion` is a whole number. New methods, optional arguments and result fields do not change it, and clients must ignore fields they do not know. Removing or redefining anything does.

## What the existing data layer does not cover

`DataService` supplies published names, type conversion, lookups and transactions. Its write rules come from XML import, though, and some are wrong for this caller.

| Existing behavior | Risk here | Required handling |
| --- | --- | --- |
| `save()` without a key updates any row matching a unique key | A create can overwrite an existing record | Look for a match first; return `already-exists` with its ID |
| `save()` with an unknown key inserts it | A mistyped ID creates a stray record | Require the row to exist; return `not-found` |
| Item names must be unique within a project, but only the database enforces it | A create fails with a raw SQL error | Check the name first; return `already-exists` |
| A reference given as an ID is not checked | An item can point to a project that does not exist | Resolve every reference before writing |
| `importRecordRow()` puts the key into SQL without escaping | A quote in an ID can break or alter the statement | Fix in `sqlquerymodel.cpp`, and only pass on IDs already found with a bound query |
| New-record defaults live in each model's `newRecord()` | Item numbers, dates, identified-by and the default attendee would be missing | Move the defaults into shared functions that both paths call |
| `updateddate` is not among the published columns | No way to notice that the user changed a record in the meantime | Compute a `revision` hash (see Writes) |
| A blocked delete does not say what is blocking it | The assistant cannot explain or fix the problem | Count the blocking records by kind |
| Nothing records which rows a delete cascaded to | A restore could bring back too much or too little | Keep a deletion record (see Deleting and restoring) |
| `count()` loads every matching row | Slow on large databases | Do not expose it; page with `limit + 1` |

The unescaped key also affects plugins and XML import, so it deserves its own fix whatever happens to this design.

## Interface

### Transport

- One JSON-RPC 2.0 message per line, UTF-8, no batches.
- `QLocalServer::UserAccessOption` restricts the socket to the current user. The name is derived the way `thunderbirdBridgeSocket()` does it, plus the developer profile. On Linux it sits under `$XDG_RUNTIME_DIR/app/<app id>/`, which is reachable from inside and outside Flatpak. On macOS it sits in the data folder.
- The first call is `api.hello` with the client's name and the `apiVersion` it expects. The name appears in the application log. It is self-reported, so it never decides access.
- Each AI application usually starts its own MCP server, so several connections at once are normal. Limits: 16 connections, 8 queued requests on each, 1 MiB per request. Requests run one at a time.
- `DataService` holds the process-wide database lock while a query runs, so a slow query can stall the UI. Page limits keep queries short.

### Methods

| Method | Purpose | Main arguments |
| --- | --- | --- |
| `api.hello` | Open the conversation | `client`, `apiVersion` |
| `api.describe` | The catalog | none |
| `app.info` | Version, project manager, managing company, today's date | none |
| `search` | Find text across records | `text`, `entities`, `limit` |
| `projects.list` | Projects, active ones by default | `status`, `company`, `text` |
| `projects.get` | One project with budget, team, locations, status report items, email audiences, open items and recent notes | `project` |
| `notes.list` | Note titles and dates, without bodies | `project`, `from`, `to` |
| `notes.get` | One note as Markdown, with attendees and action items | `id` |
| `items.list` | Tracker and action items | `project`, `status`, `assigned_to`, `due_before`, `type` |
| `items.get` | One item with its comments | `id`, or `project` and `number` |
| `contacts.list` | Contacts | `text`, `company`, `project` |
| `contacts.get` | One contact with their projects | `contact` |
| `companies.list` | Companies | `text` |

These change data:

| Method | Effect | Main arguments |
| --- | --- | --- |
| `notes.create` | add | `project`, `title`, `date`, `body`, `attendees`, `internal` |
| `notes.append` | add | `id`, `body`, `revision` |
| `items.create` | add | `project`, `name`, `description`, `assigned_to`, `date_due`, `priority`, `note`, `internal` |
| `items.update` | change | `id`, `changes`, `revision` |
| `items.comment` | add | `id`, `comment` |
| `contacts.create` | add | `name`, `email`, `office_phone`, `cell_phone`, `company`, `role` |
| `contacts.update` | change | `id`, `changes`, `revision` |
| `records.delete` | delete | `entity`, `id`, `revision`, `expected_count` |
| `records.restore` | restore | `deletion_id` |
| `deletions.list` | read | `entity`, `from` |

`items.create` makes a tracker item, or an action item when `note` is given.

### Conventions

- **Names.** Published vocabulary only: contacts and companies, never `people` or `clients`.
- **References.** `project` takes an ID or a project number. Contacts and companies take an ID or an exact name. Several matches return `ambiguous` with the candidates; the service never guesses.
- **Dates.** `YYYY-MM-DD` in the user's local time zone. `app.info` returns today's date so "next Friday" resolves correctly.
- **Choices.** Schemas list the stored values exactly, including the existing spelling `Defered`. The service also accepts `Deferred` and stores the existing value.
- **Internal flag.** Notes and items always carry `internal`. Nothing is filtered, but an assistant drafting something for a customer can tell what to leave out.
- **Paging.** Lists return 25 rows by default and 100 at most, with an opaque `next_cursor`.
- **Long notes.** `notes.get` returns up to 50,000 characters, then `truncated: true` and the offset to continue from.

### Rich text

Notes are stored as HTML. Reads convert them to Markdown, with embedded images replaced by `[image]`.

That conversion loses formatting, so a note must never be read as Markdown and saved back whole. This is why version 1 has `notes.append` and no `notes.update`. Appending converts only the new text and inserts it at the end of the stored document.

Incoming Markdown is parsed with raw HTML disabled, and image references are removed. An image URL in a note could otherwise make the app contact a server the user did not choose.

### Writes

Each write runs in one transaction: resolve references, check the revision, apply defaults, write, read back. The response holds the saved record and its new `revision`.

`revision` is a hash of the record's editable stored values. Reads return it with every full record, including the records nested in a project, note or item. Changes, appends and deletes require it. A client therefore has to read a record before altering it. If the record has changed since, the write fails with `conflict` and returns the current version. A busy database is retried briefly, then reported as `busy`.

A client may repeat a call whose reply was lost. A create or comment identical to one made in the past 10 minutes returns the first record with `duplicate: true`. This memory is lost when the app restarts.

### Deleting and restoring

`records.delete` works on every published kind of record: projects, notes, items, item comments, meeting attendees, team members, project locations, status report items, email audiences, contacts and companies. Project folders are not published, so they are not included.

It uses the same import path as plugins, which gives two existing rules:

- **Owned records go too.** Deleting a project also deletes its notes, items, comments, attendees, team, locations, status report items and email audiences. Deleting a note deletes its action items and attendees.
- **Records in use are protected.** A company with contacts or projects, or a contact who is on a team, attended a meeting or has items, cannot be deleted. The call returns `reference-blocked` with counts of what is in the way.

One call deletes one record and whatever it owns. If it owns anything, the first call deletes nothing and returns `confirmation-required` with the counts:

```json
{"code":"confirmation-required","expected_count":148,
 "affected":{"projects":1,"project_notes":22,"item_tracker":61,"item_tracker_updates":40,
             "meeting_attendees":18,"project_team":6}}
```

The client repeats the call with that `expected_count`. If the number has changed in the meantime, it is asked again. This gives the assistant something concrete to tell the user before a whole project disappears.

A successful delete returns a `deletion_id` and the affected counts.

#### Deletion record

Restoring a project must bring back exactly what that delete removed, not items the user had deleted months earlier. The `deleted` flag alone cannot tell them apart, so each API delete writes the affected IDs to a new table, `api_deletions`, in the same transaction. Entries are kept for 90 days.

The table needs a database upgrade step. It has no `syncdate` column, so cloud sync leaves it alone, and a delete can be restored only on the computer that made it.

#### Restore

`records.restore` takes a `deletion_id` and clears the flag on those rows in one transaction. `deletions.list` finds the ID later, with record names and dates. The import path refuses to touch deleted rows, so this needs its own database function that escapes values, reports row changes and refreshes open lists.

Things may have moved on since the delete:

| Situation | Result |
| --- | --- |
| An item's number was reused, which happens whenever the newest item is deleted and another is added | Restored with the next free number; the result says so |
| Another record now has the same unique name or project number | `already-exists`; nothing is restored |
| The parent, or a contact or company it refers to, is now deleted | `cannot-restore`, naming the record to restore first |
| Already restored | `not-found` |

Restore covers deletes made through the API. Records the user deletes in the app are not recorded and cannot be restored this way.

### Creating and updating contacts

Both methods set name, email, office phone, cell phone, company and role. Only the name is required. Contact names are unique, so using an existing name returns `already-exists` with that contact's ID, and the client can update it instead. The company must already exist, because version 1 does not create companies.

Contact synchronization affects these edits in two ways:

- **Incoming.** Values from the linked address book replace the Project Notes values, so a later sync can undo an edit.
- **Outgoing.** New contacts and edits reach the outside address book only when the user runs Full Contact Export.

The user guide should explain both.

### Example

```json
{"jsonrpc":"2.0","id":7,"method":"items.create","params":{
  "project":"P-1042","name":"Confirm FAT date with vendor",
  "assigned_to":"Dana Smith","date_due":"2027-01-08"}}
```

```json
{"jsonrpc":"2.0","id":7,"result":{
  "item":{"id":"5e1c...","number":"0043","type":"Tracker","status":"New","priority":"High",
          "name":"Confirm FAT date with vendor","internal":false,
          "assigned_to":{"id":"a90b...","name":"Dana Smith"},"date_due":"2027-01-08"},
  "revision":"9f31c2","duplicate":false}}
```

The app sends one line; these are wrapped for reading.

### Errors

Malformed requests and unknown methods use the standard JSON-RPC codes. Everything else uses `-32000`, with the details in `data`, following `PluginError`:

```json
{"jsonrpc":"2.0","id":8,"error":{"code":-32000,"message":"Two contacts match \"Dana\".",
  "data":{"code":"ambiguous","field":"assigned_to","candidates":[...]}}}
```

| `data.code` | Meaning |
| --- | --- |
| `unsupported-version` | The app does not offer the requested `apiVersion` |
| `not-found` | No such record, or it was deleted |
| `ambiguous` | Several records match; candidates included |
| `already-exists` | A unique key is taken; existing ID included |
| `validation-failed` | A bad value; the field is named |
| `conflict` | The record changed since it was read |
| `confirmation-required` | The delete would remove more than one record; counts included |
| `reference-blocked` | Other records still use this one; counts included |
| `cannot-restore` | Something the record depends on is deleted |
| `busy` | The database was locked, or too many requests are queued |
| `hello-required` | `api.hello` has not been called on this connection |
| `failed` | The database refused the operation |

Messages are written so an assistant can correct itself, and a client can pass them on unchanged.

## Preferences option

**Settings > Preferences** gets a checkbox in its first section, beside "Check for updates automatically at startup":

> **Enable the API**
> Lets programs on this computer, such as AI assistants, read and change your Project Notes data.

- **Off by default.** While it is off there is no socket and no endpoint file.
- **It applies immediately.** Turning it on starts the listener. Turning it off closes open connections, after any write in progress finishes, and removes the endpoint file.
- **Turning it on asks for confirmation.** The message says that connected programs can read all notes, contacts, internal items and budget figures, can change and delete records, and that an AI assistant sends what it reads to its provider.
- **It belongs to this computer.** It is stored with the local application settings under the current profile, not in the database, so cloud sync cannot turn it on elsewhere. Export Settings leaves it out for the same reason.
- **Failure is visible.** If the listener cannot start, the reason appears under the checkbox.

`DesktopAppController` gains an `apiEnabled` property, following `automaticUpdateChecks`. The option is hidden in the Mac App Store build.

There is one switch for reading and writing together. A read-only mode can be added later without changing the contract.

## Safety

- **Instructions hidden in notes.** Notes hold text pasted from email and other people, and an assistant may act on it. That could include deleting a project or changing contacts. The AI client's own confirmation prompts are the main defense. The required revision, the count check on larger deletes, and restore limit the damage. The count check is not a security barrier, because the assistant itself supplies the number. The catalog's `effect` value lets the MCP server mark those tools properly.
- **Other programs run by the same user.** They can already read the database file, so the socket adds little exposure. The Preferences option is a choice about convenience and privacy, not a defense against malware.
- **Log.** Every change is written to the existing application log with the time, client name, method and record ID, never note text or contact details. The log viewer already displays it.

## Phases

1. **Groundwork.** Escape the key in `importRecordRow()`. Extract new-record defaults into shared functions.
2. **Read-only API.** The library, catalog, socket, endpoint file, read methods and the Preferences option. The MCP project can start against this. Until phase 3 the confirmation message mentions reading only.
3. **Adding and changing.** Notes, items, comments and contacts, with conflict and duplicate handling.
4. **Delete and restore.** The `api_deletions` table and upgrade step, count confirmation, and the restore function. These ship together, so no release can delete without restore.
5. **Documentation.** A user guide page, the Preferences page, and an API reference generated from the catalog.

Tests join `tests/desktop/`, calling the service directly and through the socket. They must cover creates that collide with a unique key, IDs containing quotes, stale revisions, deleting and restoring every kind of record, each restore situation above, turning the option off mid-request, and several clients at once. One test uses a plain Python client with no Qt, to prove the contract works from outside.

## To verify

- **A note open in the editor.** If the user has unsaved edits while `notes.append` runs, the editor may overwrite the addition. Check what happens when sync changes an open note, and settle this before phase 3.
- **An open record being deleted or changed.** The same check for the item and contact detail pages, before phase 4.
- **Restore and cloud sync.** Clearing the deleted flag marks the row for sync like any other edit. Confirm that other devices, including the mobile app, bring the record back.
- **Microsoft Store data folder.** Find where a packaged app's endpoint file ends up and whether other programs can read it.
- **Markdown conversion.** Try Qt's converter on real notes with tables and nested lists.

## Open questions

None. See "Implementation status" for what is still to be verified.
