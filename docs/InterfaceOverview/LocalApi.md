# Local API

The local API lets other programs on your computer read and change your Project Notes data while the app is open. It is made for AI assistants, which connect to it through a small companion program called an MCP server. Scripts can use it too.

It is off until you turn it on. The Mac App Store version does not have it.

## Turning It On

- Open **Settings** and go to the **Preferences** tab.
- Check **Enable the API**.
- Read the message and click **Enable**.

It starts right away and stays on for this computer until you uncheck it. Unchecking it disconnects every program at once. Cloud sync and **Export Settings** never carry the setting to another computer.

## What a Connected Program Can Do

- Read everything in your database: projects with their budget figures, notes, tracker items, contacts and companies. Items and notes marked **Internal** are included, with the mark, so an assistant knows to leave them out of something written for a customer.
- Add notes, tracker items, comments and contacts.
- Add text to the end of a note. It cannot rewrite what is already there.
- Change tracker items and contacts.
- Delete any record, and restore what it deleted.

It cannot send email, schedule meetings, open files or start programs.

**An AI assistant sends what it reads to the company that provides it.** Check that this is acceptable for your projects and your customers before you turn the API on.

Notes often contain text pasted from other people. An assistant that reads such text might follow instructions hidden in it. Keep your AI application's confirmation prompts on for changes and deletes, and read them.

## Changes You Will See

New and changed records appear in open lists immediately. If a program changes the record you have open, Project Notes first saves what you were typing, then shows the new version. If it deletes that record, the page closes.

Rules you know from the app still apply. Assigning a **New** item makes it **Assigned**, resolving an item sets **Date Resolved**, and new items get the next number. New notes list your project manager as an attendee.

Contact changes have two limits worth knowing. [Contact synchronization](<Preferences.md#contact-synchronization>) can replace them with the values from your address book, and they reach your address book only when you run **Full Contact Export**.

## Deleting and Restoring

Deleting a project also deletes its notes, items, team and other details, and deleting a note deletes its action items and attendees. The connected program is told how many records will go and has to confirm that number first. A contact or company that is still in use cannot be deleted.

A delete made through the API can be undone for 90 days, on the same computer. Ask your assistant to list recent deletes and restore the one you want. If an item's number has been used again since, the restored item gets the next free number.

Records you delete in Project Notes itself are not covered.

## Seeing What Was Done

Every change is written to `console.log` with the time, the program's name, what it did and the record's ID. The text of notes and contact details are never logged. The file is in the same folder as the [Error Log](<ErrorLog.md>), and the lines start with `[API]`.

## For Developers

The app listens on a local socket that only your user account can open: a Unix domain socket on macOS and Linux, and a named pipe on Windows. Messages are JSON-RPC 2.0, one per line. There is no network port.

While the API is on, `api-endpoint.json` in the Project Notes data folder names the socket:

| System | Data folder |
| :--- | :--- |
| **Windows** | `%APPDATA%\Project Notes` |
| **macOS** | `~/Library/Application Support/Project Notes` |
| **Linux (Flatpak)** | `~/.var/app/com.projectnotespro.ProjectNotes/data/projectnotes` |

Connect, then call `api.hello` with your program's name and the API version you support:

```json
{"jsonrpc":"2.0","id":1,"method":"api.hello","params":{"client":"my-script","apiVersion":1}}
```

If the file is missing or the connection is refused, Project Notes is closed or the API is off.

Records carry a `revision`. Pass it back when you change or delete one. If someone changed the record in the meantime, the call fails with `conflict` and returns the current version.

A failed call has a `code` in its error data:

| Code | Meaning |
| :--- | :--- |
| `not-found` | No such record, or it was deleted |
| `ambiguous` | No single exact match; candidates are included |
| `already-exists` | A name or number that must be unique is taken |
| `validation-failed` | A bad value; `field` names it |
| `conflict` | The record changed since it was read |
| `confirmation-required` | The delete removes more than one record; repeat it with `expected_count` |
| `reference-blocked` | Other records still use this one |
| `cannot-restore` | Something the record depends on is deleted |
| `busy` | The database or the API is occupied; try again |
| `hello-required` | Call `api.hello` first |
| `unsupported-version` | The app offers a different API version |
| `failed` | The database refused; see the message |

[Local API Reference](<LocalApiReference.md>) lists every method. The same catalog, with full JSON Schemas, is in `docs/api/projectnotes-api-v1.json` in the source code. `tests/desktop/test_api_client.py` is a short working client.
