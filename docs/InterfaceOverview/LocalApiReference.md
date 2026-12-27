# Local API Reference

Every method of API version 1. [Local API](<LocalApi.md>) explains how to turn the API on and connect to it. The full JSON Schemas, including results, are what `api.describe` returns.

## api.hello

Opens the conversation. Must be the first call on a connection.

**Effect:** Reads

| Argument | Type | Required | Description |
| --- | --- | --- | --- |
| `apiVersion` | integer | yes | The API version the client was written for |
| `client` | string | yes | Name of the calling program, shown in the application log |

**Returns:** `apiVersion`, `appVersion`, `profile`

## api.describe

Returns this catalog.

**Effect:** Reads

**Returns:** `apiVersion`, `methods`

## app.info

Describes this copy of Project Notes: today's date, the user (the project manager) and the user's own company.

**Effect:** Reads

**Returns:** `app_version`, `managing_company`, `platform`, `profile`, `project_manager`, `time_zone`, `today`

## search

Finds text anywhere in projects, notes, items, comments, contacts and companies.

**Effect:** Reads

| Argument | Type | Required | Description |
| --- | --- | --- | --- |
| `cursor` | string |  | next_cursor from the previous page |
| `entities` | list of string |  | Only search these kinds of record. One of: `companies`, `contacts`, `projects`, `project_team`, `project_locations`, `project_notes`, `meeting_attendees`, `item_tracker`, `item_tracker_updates`, `status_report_items`, `project_email_audiences` |
| `limit` | integer |  | Rows to return (default 25) |
| `text` | string | yes | Text to look for |

**Returns:** `next_cursor`, `results`

## projects.list

Lists projects, active ones unless a status is given.

**Effect:** Reads

| Argument | Type | Required | Description |
| --- | --- | --- | --- |
| `company` | string |  | Company ID or exact name |
| `cursor` | string |  | next_cursor from the previous page |
| `limit` | integer |  | Rows to return (default 25) |
| `status` | string |  | Project status (default Active). One of: `Active`, `Closed`, `all` |
| `text` | string |  | Text in the project number or name |

**Returns:** `next_cursor`, `projects`

## projects.get

Returns one project with its budget, team, locations, status report items, email audiences, open items and most recent notes.

**Effect:** Reads

| Argument | Type | Required | Description |
| --- | --- | --- | --- |
| `project` | string | yes | Project ID or project number |

**Returns:** `email_audiences`, `locations`, `more_open_items`, `open_items`, `project`, `recent_notes`, `status_report_items`, `team`

## notes.list

Lists notes and meetings, newest first, without their text.

**Effect:** Reads

| Argument | Type | Required | Description |
| --- | --- | --- | --- |
| `cursor` | string |  | next_cursor from the previous page |
| `from` | date |  | On or after this date |
| `limit` | integer |  | Rows to return (default 25) |
| `project` | string |  | Project ID or project number |
| `to` | date |  | On or before this date |

**Returns:** `next_cursor`, `notes`

## notes.get

Returns one note as Markdown with its attendees and action items.

**Effect:** Reads

| Argument | Type | Required | Description |
| --- | --- | --- | --- |
| `id` | string | yes | Record ID |
| `offset` | integer |  | Where to continue a long note, from next_offset |

**Returns:** `action_items`, `attendees`, `next_offset`, `note`, `truncated`

## notes.create

Adds a note or meeting to a project. The project manager is added as an attendee, as in the app.

**Effect:** Adds a record

| Argument | Type | Required | Description |
| --- | --- | --- | --- |
| `attendees` | list of string |  | Who attended |
| `body` | string |  | The note as Markdown. Raw HTML and images are not supported |
| `date` | date |  | Date (default today) |
| `internal` | boolean |  | Mark the note internal |
| `project` | string | yes | Project ID or project number |
| `title` | string | yes | Title |

**Returns:** `duplicate`, `note`, `revision`

## notes.append

Adds Markdown to the end of a note. The existing text is not changed.

**Effect:** Adds a record

| Argument | Type | Required | Description |
| --- | --- | --- | --- |
| `body` | string | yes | The Markdown to add |
| `id` | string | yes | Record ID |
| `revision` | string | yes | The revision from when the record was last read |

**Returns:** `note`, `revision`

## items.list

Lists tracker and action items.

**Effect:** Reads

| Argument | Type | Required | Description |
| --- | --- | --- | --- |
| `assigned_to` | string |  | Contact ID or exact name |
| `cursor` | string |  | next_cursor from the previous page |
| `due_before` | date |  | Due before this date |
| `limit` | integer |  | Rows to return (default 25) |
| `project` | string |  | Project ID or project number |
| `status` | list of string |  | Only these statuses. Open items are New and Assigned. One of: `Assigned`, `Defered`, `New`, `Resolved`, `Cancelled` |
| `text` | string |  | Text in the item's name or description |
| `type` | string |  | Kind of item. One of: `Tracker`, `Action` |

**Returns:** `items`, `next_cursor`

## items.get

Returns one item with its comments, newest first. Give its ID, or its project and number.

**Effect:** Reads

| Argument | Type | Required | Description |
| --- | --- | --- | --- |
| `id` | string |  | Record ID |
| `number` | string |  | Item number |
| `project` | string |  | Project ID or project number |

**Returns:** `comments`, `item`

## items.create

Adds a tracker item to a project, or an action item to a meeting when a note is given. The number is assigned automatically.

**Effect:** Adds a record

| Argument | Type | Required | Description |
| --- | --- | --- | --- |
| `assigned_to` | string |  | Contact ID or exact name |
| `date_due` | date |  | Due date |
| `description` | string |  | Description |
| `internal` | boolean |  | Mark the item internal |
| `name` | string | yes | Short name, unique within the project |
| `note` | string |  | Note ID of the meeting an action item came from |
| `priority` | string |  | Priority (default High). One of: `Low`, `Medium`, `High` |
| `project` | string |  | Project ID or project number |

**Returns:** `duplicate`, `item`, `revision`

## items.update

Changes the given fields of an item. Resolving it sets the resolved date, and assigning a New item makes it Assigned, as in the app.

**Effect:** Changes a record

| Argument | Type | Required | Description |
| --- | --- | --- | --- |
| `changes` | object | yes | Only the fields to change. null clears a field |
| `changes.assigned_to` | string or null |  | Contact ID or exact name |
| `changes.date_due` | date or null |  | Due date |
| `changes.date_identified` | date or null |  | When the item was raised |
| `changes.date_resolved` | date or null |  | When it was resolved. Set automatically with the status |
| `changes.description` | string or null |  | Description |
| `changes.identified_by` | string or null |  | Contact ID or exact name |
| `changes.internal` | boolean |  | Internal |
| `changes.name` | string |  | Short name |
| `changes.priority` | string |  | Priority. One of: `Low`, `Medium`, `High` |
| `changes.status` | string |  | Item status. One of: `Assigned`, `Defered`, `New`, `Resolved`, `Cancelled` |
| `id` | string | yes | Record ID |
| `revision` | string | yes | The revision from when the record was last read |

**Returns:** `item`, `revision`

## items.comment

Adds a comment to an item, dated today and made by the project manager.

**Effect:** Adds a record

| Argument | Type | Required | Description |
| --- | --- | --- | --- |
| `comment` | string | yes | The comment, as plain text |
| `id` | string | yes | Record ID |

**Returns:** `comment`, `duplicate`, `revision`

## contacts.list

Lists contacts.

**Effect:** Reads

| Argument | Type | Required | Description |
| --- | --- | --- | --- |
| `company` | string |  | Company ID or exact name |
| `cursor` | string |  | next_cursor from the previous page |
| `limit` | integer |  | Rows to return (default 25) |
| `project` | string |  | Only this project's team. Project ID or project number |
| `text` | string |  | Text in the name or email address |

**Returns:** `contacts`, `next_cursor`

## contacts.get

Returns one contact and the projects they are on.

**Effect:** Reads

| Argument | Type | Required | Description |
| --- | --- | --- | --- |
| `contact` | string | yes | Contact ID or exact name |

**Returns:** `contact`, `projects`

## contacts.create

Adds a contact. Names are unique.

**Effect:** Adds a record

| Argument | Type | Required | Description |
| --- | --- | --- | --- |
| `cell_phone` | string |  | Cell phone |
| `company` | string |  | ID or exact name of a company that already exists |
| `email` | string |  | Email address |
| `name` | string | yes | Full name |
| `office_phone` | string |  | Office phone |
| `role` | string |  | Role or job title |

**Returns:** `contact`, `duplicate`, `revision`

## contacts.update

Changes the given fields of a contact.

**Effect:** Changes a record

| Argument | Type | Required | Description |
| --- | --- | --- | --- |
| `changes` | object | yes | Only the fields to change. null clears a field |
| `changes.cell_phone` | string or null |  | Cell phone |
| `changes.company` | string or null |  | ID or exact name of a company that already exists |
| `changes.email` | string or null |  | Email address |
| `changes.name` | string |  | Full name |
| `changes.office_phone` | string or null |  | Office phone |
| `changes.role` | string or null |  | Role or job title |
| `id` | string | yes | Record ID |
| `revision` | string | yes | The revision from when the record was last read |

**Returns:** `contact`, `revision`

## companies.list

Lists companies.

**Effect:** Reads

| Argument | Type | Required | Description |
| --- | --- | --- | --- |
| `cursor` | string |  | next_cursor from the previous page |
| `limit` | integer |  | Rows to return (default 25) |
| `text` | string |  | Text in the name |

**Returns:** `companies`, `next_cursor`

## records.delete

Deletes one record and everything it owns: a project's notes, items and team, or a note's action items. When it owns anything, the first call fails with confirmation-required and the number of records; tell the user, then call again with expected_count. The result's deletion_id can undo it.

**Effect:** Deletes records

| Argument | Type | Required | Description |
| --- | --- | --- | --- |
| `entity` | string | yes | Kind of record. One of: `companies`, `contacts`, `projects`, `project_team`, `project_locations`, `project_notes`, `meeting_attendees`, `item_tracker`, `item_tracker_updates`, `status_report_items`, `project_email_audiences` |
| `expected_count` | integer |  | The count from confirmation-required |
| `id` | string | yes | Record ID |
| `revision` | string | yes | The revision from when the record was last read |

**Returns:** `affected`, `deletion_id`

## records.restore

Undoes one records.delete from the last 90 days, bringing back exactly what it removed.

**Effect:** Restores records

| Argument | Type | Required | Description |
| --- | --- | --- | --- |
| `deletion_id` | string | yes | From records.delete or deletions.list |

**Returns:** `entity`, `id`, `renumbered_items`, `restored`

## deletions.list

Lists deletes made through the API that can still be restored, newest first.

**Effect:** Reads

| Argument | Type | Required | Description |
| --- | --- | --- | --- |
| `cursor` | string |  | next_cursor from the previous page |
| `entity` | string |  | Kind of record. One of: `companies`, `contacts`, `projects`, `project_team`, `project_locations`, `project_notes`, `meeting_attendees`, `item_tracker`, `item_tracker_updates`, `status_report_items`, `project_email_audiences` |
| `from` | date |  | Deleted on or after this date |
| `limit` | integer |  | Rows to return (default 25) |

**Returns:** `deletions`, `next_cursor`
