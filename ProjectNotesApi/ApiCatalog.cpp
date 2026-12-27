// Copyright (C) 2026 Paul McKinney
// SPDX-License-Identifier: GPL-3.0-only

#include "ApiCatalog.h"
#include "ApiTypes.h"

#include "ProjectNotesPlugins/PublishedSchema.h"
#include "databaseobjects.h"

#include <QDate>
#include <QJsonDocument>

namespace PN::Api {
namespace {

using Props = QList<QPair<QString, QJsonObject>>;

QJsonObject typed(const char* type, const QString& description)
{
    QJsonObject schema {{QStringLiteral("type"), QLatin1String(type)}};
    if (!description.isEmpty())
        schema.insert(QStringLiteral("description"), description);
    return schema;
}

QJsonObject with(QJsonObject schema, const QString& key, const QJsonValue& value)
{
    schema.insert(key, value);
    return schema;
}

QJsonObject text(const QString& description, int maxLength = 0)
{
    const QJsonObject schema = typed("string", description);
    return maxLength > 0 ? with(schema, QStringLiteral("maxLength"), maxLength) : schema;
}

QJsonObject date(const QString& description)
{
    return with(text(description), QStringLiteral("format"), QStringLiteral("date"));
}

QJsonObject boolean(const QString& description) { return typed("boolean", description); }

QJsonObject integer(const QString& description, int minimum, int maximum = 0)
{
    const QJsonObject schema = with(typed("integer", description), QStringLiteral("minimum"), minimum);
    return maximum > 0 ? with(schema, QStringLiteral("maximum"), maximum) : schema;
}

QJsonObject choice(const QString& description, const QStringList& values)
{
    return with(text(description), QStringLiteral("enum"), QJsonArray::fromStringList(values));
}

QJsonObject arrayOf(const QJsonObject& items, const QString& description, int maxItems = 0)
{
    const QJsonObject schema = with(typed("array", description), QStringLiteral("items"), items);
    return maxItems > 0 ? with(schema, QStringLiteral("maxItems"), maxItems) : schema;
}

QJsonObject orNull(QJsonObject schema)
{
    schema.insert(QStringLiteral("type"), QJsonArray{schema.value(QStringLiteral("type")), QStringLiteral("null")});
    if (schema.contains(QStringLiteral("enum"))) {
        QJsonArray values = schema.value(QStringLiteral("enum")).toArray();
        values.append(QJsonValue::Null);
        schema.insert(QStringLiteral("enum"), values);
    }
    return schema;
}

// Arguments are closed, so a misspelled one is reported instead of ignored.
// Results are open: clients must ignore fields they do not know.
QJsonObject object(const Props& properties, const QStringList& required, bool closed, const QString& description = {})
{
    QJsonObject props;
    for (const auto& [name, schema] : properties)
        props.insert(name, schema);
    QJsonObject schema = typed("object", description);
    schema.insert(QStringLiteral("properties"), props);
    if (!required.isEmpty())
        schema.insert(QStringLiteral("required"), QJsonArray::fromStringList(required));
    if (closed)
        schema.insert(QStringLiteral("additionalProperties"), false);
    return schema;
}

QJsonObject params(const Props& properties, const QStringList& required = {}) { return object(properties, required, true); }
QJsonObject result(const Props& properties, const QStringList& required = {}) { return object(properties, required, false); }

} // namespace

const ApiCatalog& ApiCatalog::instance()
{
    static const ApiCatalog catalog;
    return catalog;
}

ApiCatalog::ApiCatalog()
{
    const auto s = [](const char* value) { return QString::fromLatin1(value); };
    const auto ref = [s](const char* column, const char* name, const char* entity, const char* display, const char* about) {
        return ApiField{s(column), s(name), ApiField::Reference, s(about), s(entity), s(display), {}};
    };
    const auto f = [s](const char* column, const char* name, ApiField::Kind kind, const char* about, const QStringList& choices = {}) {
        return ApiField{s(column), s(name), kind, s(about), {}, QStringLiteral("name"), choices};
    };
    using K = ApiField;

    // ── Records ──────────────────────────────────────────────────────────────
    m_fields.insert(s("companies"), {f("company_name", "name", K::Text, "Company name")});
    m_fields.insert(s("contacts"), {
        f("name", "name", K::Text, "Full name, unique among contacts"),
        f("email", "email", K::Text, "Email address"),
        f("office_phone", "office_phone", K::Text, "Office phone"),
        f("cell_phone", "cell_phone", K::Text, "Cell phone"),
        ref("company_id", "company", "companies", "name", "The company the contact works for"),
        f("role", "role", K::Text, "Role or job title")});
    m_fields.insert(s("projects"), {
        f("project_number", "number", K::Text, "Project number, unique"),
        f("project_name", "name", K::Text, "Project name"),
        f("project_status", "status", K::Text, "Project status", DatabaseObjects::project_status),
        ref("company_id", "company", "companies", "name", "The company the project is for"),
        ref("primary_contact", "primary_contact", "contacts", "name", "Primary contact"),
        f("last_status_date", "last_status_date", K::Date, "Date of the last status report"),
        f("last_invoice_date", "last_invoice_date", K::Date, "Date of the last invoice"),
        f("status_report_period", "status_report_period", K::Text, "How often status is reported"),
        f("invoicing_period", "invoicing_period", K::Text, "How often the project is invoiced"),
        f("status_overdue", "status_overdue", K::YesNo, "A status report is overdue"),
        f("invoicing_overdue", "invoicing_overdue", K::YesNo, "An invoice is overdue"),
        f("budget", "budget", K::Number, "Budget"),
        f("actual", "actual", K::Number, "Actual cost"),
        f("bcwp", "bcwp", K::Number, "Budgeted cost of work performed"),
        f("bcws", "bcws", K::Number, "Budgeted cost of work scheduled"),
        f("bac", "bac", K::Number, "Budget at completion"),
        f("eac", "eac", K::Number, "Estimate at completion"),
        f("cv", "cv", K::Number, "Cost variance, percent"),
        f("sv", "sv", K::Number, "Schedule variance, percent"),
        f("cpi", "cpi", K::Number, "Cost performance index"),
        f("pct_consumed", "percent_consumed", K::Number, "Percent of the budget consumed"),
        f("pct_complete", "percent_complete", K::Number, "Percent complete")});
    m_fields.insert(s("project_notes"), {
        ref("project_id", "project", "projects", "number", "The project the note belongs to"),
        f("note_title", "title", K::Text, "Title"),
        f("note_date", "date", K::Date, "Date of the meeting or note"),
        f("internal_item", "internal", K::Bool, "Marked internal: leave it out of anything written for a customer"),
        f("note", "body", K::Markdown, "The note as Markdown")});
    m_fields.insert(s("item_tracker"), {
        ref("project_id", "project", "projects", "number", "The project the item belongs to"),
        f("item_number", "number", K::Text, "Item number, unique within the project"),
        f("item_type", "type", K::Text, "Tracker item, or action item from a meeting", DatabaseObjects::item_type),
        f("item_name", "name", K::Text, "Short name, unique within the project"),
        f("description", "description", K::Text, "Description"),
        f("status", "status", K::Text, "Status", DatabaseObjects::item_status),
        f("priority", "priority", K::Text, "Priority", DatabaseObjects::item_priority),
        ref("assigned_to", "assigned_to", "contacts", "name", "Who the item is assigned to"),
        ref("identified_by", "identified_by", "contacts", "name", "Who raised the item"),
        f("date_identified", "date_identified", K::Date, "When the item was raised"),
        f("date_due", "date_due", K::Date, "Due date"),
        f("last_update", "last_update", K::Date, "When the item last changed"),
        f("date_resolved", "date_resolved", K::Date, "When the item was resolved"),
        f("item_overdue", "overdue", K::YesNo, "Past its due date and still open"),
        ref("note_id", "note", "project_notes", "title", "The meeting an action item came from"),
        f("internal_item", "internal", K::Bool, "Marked internal: leave it out of anything written for a customer")});
    m_fields.insert(s("item_tracker_updates"), {
        ref("item_id", "item", "item_tracker", "number", "The item the comment is on"),
        f("lastupdated_date", "date", K::Date, "Date of the comment"),
        ref("updated_by", "updated_by", "contacts", "name", "Who made the comment"),
        f("update_note", "comment", K::Text, "The comment")});
    m_fields.insert(s("project_team"), {
        ref("contact_id", "contact", "contacts", "name", "The team member"),
        f("role", "role", K::Text, "Role on this project"),
        f("receive_status_report", "receives_status_report", K::Bool, "Gets the status report"),
        f("email", "email", K::Text, "Email address"),
        f("company_name", "company", K::Text, "The member's company")});
    m_fields.insert(s("meeting_attendees"), {
        ref("contact_id", "contact", "contacts", "name", "The attendee"),
        f("email", "email", K::Text, "Email address"),
        f("company_name", "company", K::Text, "The attendee's company")});
    m_fields.insert(s("project_locations"), {
        f("location_type", "type", K::Text, "Kind of location"),
        f("location_description", "description", K::Text, "Description"),
        f("full_path", "path", K::Text, "Path or web address")});
    m_fields.insert(s("status_report_items"), {
        f("task_category", "category", K::Text, "Category", DatabaseObjects::status_item_status),
        f("task_description", "description", K::Text, "Description")});
    m_fields.insert(s("project_email_audiences"), {f("audience_name", "name", K::Text, "Name of the email audience")});

    // ── Schemas built from them ──────────────────────────────────────────────
    const auto recordProps = [this, s](const QString& entity) {
        Props props {{s("id"), text(s("Record ID"))},
                     {s("revision"), text(s("Pass this back when changing or deleting the record"))}};
        for (const ApiField& field : fields(entity)) {
            QJsonObject schema;
            switch (field.kind) {
            case ApiField::Date: schema = date(field.description); break;
            case ApiField::Bool:
            case ApiField::YesNo: schema = boolean(field.description); break;
            case ApiField::Number: schema = orNull(typed("number", field.description)); break;
            case ApiField::Reference:
                schema = orNull(object({{s("id"), text(s("Record ID"))}, {field.display, text({})}}, {s("id")}, false, field.description));
                break;
            default: schema = field.choices.isEmpty() ? text(field.description) : choice(field.description, field.choices);
            }
            if (field.kind == ApiField::Date || field.kind == ApiField::Text || field.kind == ApiField::Markdown)
                schema = orNull(schema);
            props.append({field.name, schema});
        }
        return props;
    };
    const auto record = [recordProps, s](const QString& entity, const Props& extra = {}) {
        return object(recordProps(entity) + extra, {s("id")}, false);
    };
    const auto page = [s, record](const QString& name, const QString& entity) {
        return result({{name, arrayOf(record(entity), {})},
                       {s("next_cursor"), text(s("Pass as cursor to get the next page. Absent on the last page"))}}, {name});
    };
    const auto saved = [s, record](const QString& name, const QString& entity, const Props& extra = {}) {
        return result(Props{{name, record(entity)}, {s("revision"), text(s("The record's new revision"))}} + extra,
                      {name, s("revision")});
    };
    const Props paging {{s("limit"), integer(s("Rows to return (default 25)"), 1, 100)},
                        {s("cursor"), text(s("next_cursor from the previous page"))}};
    const QPair<QString, QJsonObject> project {s("project"), text(s("Project ID or project number"))};
    const QPair<QString, QJsonObject> id {s("id"), text(s("Record ID"))};
    const QPair<QString, QJsonObject> revision {s("revision"), text(s("The revision from when the record was last read"))};
    const Props duplicate {{s("duplicate"), boolean(s("The same call was already made in the last 10 minutes; this is that record"))}};
    const QJsonObject status = choice(s("Item status"), DatabaseObjects::item_status);
    const QStringList entities = PN::Plugins::PublishedSchema::instance().entities();
    const QJsonObject counts = with(typed("object", s("Number of records by kind")), s("additionalProperties"), typed("integer", {}));
    const QJsonObject contactRef = text(s("Contact ID or exact name"));
    const QJsonObject companyRef = text(s("Company ID or exact name"));

    const auto add = [this, s](const char* name, const char* effect, const QString& description, const QJsonObject& in, const QJsonObject& out) {
        m_methods.append({s(name), description, s(effect), in, out});
    };

    // ── Methods ──────────────────────────────────────────────────────────────
    add("api.hello", "read", s("Opens the conversation. Must be the first call on a connection."),
        params({{s("client"), text(s("Name of the calling program, shown in the application log"), 100)},
                {s("apiVersion"), integer(s("The API version the client was written for"), 1)}}, {s("client"), s("apiVersion")}),
        result({{s("apiVersion"), typed("integer", s("The API version the app offers"))},
                {s("appVersion"), text(s("Project Notes version"))},
                {s("profile"), text(s("Developer profile, empty for the normal one"))}}, {s("apiVersion"), s("appVersion")}));
    add("api.describe", "read", s("Returns this catalog."), params({}),
        result({{s("apiVersion"), typed("integer", {})}, {s("methods"), arrayOf(typed("object", {}), {})}}, {s("apiVersion"), s("methods")}));
    add("app.info", "read",
        s("Describes this copy of Project Notes: today's date, the user (the project manager) and the user's own company."), params({}),
        result({{s("app_version"), text({})}, {s("platform"), text({})}, {s("profile"), text({})},
                {s("today"), date(s("Today in the user's time zone"))}, {s("time_zone"), text({})},
                {s("project_manager"), orNull(object({{s("id"), text({})}, {s("name"), text({})}}, {}, false, s("The person using Project Notes")))},
                {s("managing_company"), orNull(object({{s("id"), text({})}, {s("name"), text({})}}, {}, false, s("The user's own company")))}},
               {s("today")}));
    add("search", "read", s("Finds text anywhere in projects, notes, items, comments, contacts and companies."),
        params(Props{{s("text"), text(s("Text to look for"), 200)},
                     {s("entities"), arrayOf(choice({}, entities), s("Only search these kinds of record"), 20)}} + paging, {s("text")}),
        result({{s("results"), arrayOf(result({
                    {s("entity"), choice(s("Kind of record"), entities)}, {s("id"), text(s("Record ID"))},
                    {s("field"), text(s("Where the text was found"))}, {s("snippet"), text({})},
                    {s("internal"), boolean(s("From an internal note or item"))},
                    {s("project_number"), text({})}, {s("project_name"), text({})}, {s("item_name"), text({})}, {s("note_title"), text({})}}), {})},
                {s("next_cursor"), text({})}}, {s("results")}));

    add("projects.list", "read", s("Lists projects, active ones unless a status is given."),
        params(Props{{s("status"), choice(s("Project status (default Active)"), DatabaseObjects::project_status + QStringList{s("all")})},
                     {s("company"), companyRef}, {s("text"), text(s("Text in the project number or name"), 200)}} + paging),
        page(s("projects"), s("projects")));
    add("projects.get", "read",
        s("Returns one project with its budget, team, locations, status report items, email audiences, open items and most recent notes."),
        params({project}, {s("project")}),
        result({{s("project"), record(s("projects"))}, {s("team"), arrayOf(record(s("project_team")), {})},
                {s("locations"), arrayOf(record(s("project_locations")), {})},
                {s("status_report_items"), arrayOf(record(s("status_report_items")), {})},
                {s("email_audiences"), arrayOf(record(s("project_email_audiences")), {})},
                {s("open_items"), arrayOf(record(s("item_tracker")), s("New and assigned items, at most 100"))},
                {s("more_open_items"), boolean(s("There are more; use items.list"))},
                {s("recent_notes"), arrayOf(record(s("project_notes")), s("The 10 latest, without their text"))}}, {s("project")}));

    add("notes.list", "read", s("Lists notes and meetings, newest first, without their text."),
        params(Props{project, {s("from"), date(s("On or after this date"))}, {s("to"), date(s("On or before this date"))}} + paging),
        page(s("notes"), s("project_notes")));
    add("notes.get", "read", s("Returns one note as Markdown with its attendees and action items."),
        params({id, {s("offset"), integer(s("Where to continue a long note, from next_offset"), 0)}}, {s("id")}),
        result({{s("note"), record(s("project_notes"))},
                {s("truncated"), boolean(s("The text continues; call again with next_offset"))}, {s("next_offset"), typed("integer", {})},
                {s("attendees"), arrayOf(record(s("meeting_attendees")), {})},
                {s("action_items"), arrayOf(record(s("item_tracker")), {})}}, {s("note"), s("truncated")}));
    add("notes.create", "add", s("Adds a note or meeting to a project. The project manager is added as an attendee, as in the app."),
        params({project, {s("title"), text(s("Title"), 500)}, {s("date"), date(s("Date (default today)"))},
                {s("body"), text(s("The note as Markdown. Raw HTML and images are not supported"), 500000)},
                {s("attendees"), arrayOf(contactRef, s("Who attended"), 200)},
                {s("internal"), boolean(s("Mark the note internal"))}}, {s("project"), s("title")}),
        saved(s("note"), s("project_notes"), duplicate));
    add("notes.append", "add", s("Adds Markdown to the end of a note. The existing text is not changed."),
        params({id, {s("body"), text(s("The Markdown to add"), 500000)}, revision}, {s("id"), s("body"), s("revision")}),
        saved(s("note"), s("project_notes")));

    add("items.list", "read", s("Lists tracker and action items."),
        params(Props{project,
                     {s("status"), arrayOf(status, s("Only these statuses. Open items are New and Assigned"), 10)},
                     {s("assigned_to"), contactRef}, {s("due_before"), date(s("Due before this date"))},
                     {s("type"), choice(s("Kind of item"), DatabaseObjects::item_type)},
                     {s("text"), text(s("Text in the item's name or description"), 200)}} + paging),
        page(s("items"), s("item_tracker")));
    add("items.get", "read", s("Returns one item with its comments, newest first. Give its ID, or its project and number."),
        params({id, project, {s("number"), text(s("Item number"))}}),
        result({{s("item"), record(s("item_tracker"))}, {s("comments"), arrayOf(record(s("item_tracker_updates")), {})}}, {s("item")}));

    const Props itemFields {
        {s("description"), text(s("Description"), 100000)}, {s("assigned_to"), contactRef},
        {s("date_due"), date(s("Due date"))}, {s("priority"), choice(s("Priority (default High)"), DatabaseObjects::item_priority)}};
    add("items.create", "add",
        s("Adds a tracker item to a project, or an action item to a meeting when a note is given. The number is assigned automatically."),
        params(Props{project, {s("name"), text(s("Short name, unique within the project"), 500)},
                     {s("note"), text(s("Note ID of the meeting an action item came from"))},
                     {s("internal"), boolean(s("Mark the item internal"))}} + itemFields, {s("name")}),
        saved(s("item"), s("item_tracker"), duplicate));
    Props itemChanges {{s("name"), text(s("Short name"), 500)}, {s("status"), status}, {s("internal"), boolean(s("Internal"))}};
    for (const auto& [name, schema] : itemFields)
        itemChanges.append({name, name == s("priority") ? choice(s("Priority"), DatabaseObjects::item_priority) : orNull(schema)});
    itemChanges.append({s("identified_by"), orNull(contactRef)});
    itemChanges.append({s("date_identified"), orNull(date(s("When the item was raised")))});
    itemChanges.append({s("date_resolved"), orNull(date(s("When it was resolved. Set automatically with the status")))});
    add("items.update", "change",
        s("Changes the given fields of an item. Resolving it sets the resolved date, and assigning a New item makes it Assigned, as in the app."),
        params({id, {s("changes"), object(itemChanges, {}, true, s("Only the fields to change. null clears a field"))}, revision},
               {s("id"), s("changes"), s("revision")}),
        saved(s("item"), s("item_tracker")));
    add("items.comment", "add", s("Adds a comment to an item, dated today and made by the project manager."),
        params({id, {s("comment"), text(s("The comment, as plain text"), 100000)}}, {s("id"), s("comment")}),
        saved(s("comment"), s("item_tracker_updates"), duplicate));

    add("contacts.list", "read", s("Lists contacts."),
        params(Props{{s("text"), text(s("Text in the name or email address"), 200)}, {s("company"), companyRef},
                     {s("project"), text(s("Only this project's team. Project ID or project number"))}} + paging),
        page(s("contacts"), s("contacts")));
    add("contacts.get", "read", s("Returns one contact and the projects they are on."),
        params({{s("contact"), contactRef}}, {s("contact")}),
        result({{s("contact"), record(s("contacts"))},
                {s("projects"), arrayOf(result({{s("id"), text(s("Project ID"))}, {s("number"), text({})}, {s("name"), text({})},
                                                {s("role"), orNull(text(s("Role on the project")))}}), {})}}, {s("contact")}));
    const Props contactFields {
        {s("email"), text(s("Email address"), 500)}, {s("office_phone"), text(s("Office phone"), 100)},
        {s("cell_phone"), text(s("Cell phone"), 100)}, {s("company"), text(s("ID or exact name of a company that already exists"))},
        {s("role"), text(s("Role or job title"), 500)}};
    add("contacts.create", "add", s("Adds a contact. Names are unique."),
        params(Props{{s("name"), text(s("Full name"), 500)}} + contactFields, {s("name")}),
        saved(s("contact"), s("contacts"), duplicate));
    Props contactChanges {{s("name"), text(s("Full name"), 500)}};
    for (const auto& [name, schema] : contactFields)
        contactChanges.append({name, orNull(schema)});
    add("contacts.update", "change", s("Changes the given fields of a contact."),
        params({id, {s("changes"), object(contactChanges, {}, true, s("Only the fields to change. null clears a field"))}, revision},
               {s("id"), s("changes"), s("revision")}),
        saved(s("contact"), s("contacts")));

    add("companies.list", "read", s("Lists companies."),
        params(Props{{s("text"), text(s("Text in the name"), 200)}} + paging), page(s("companies"), s("companies")));

    add("records.delete", "delete",
        s("Deletes one record and everything it owns: a project's notes, items and team, or a note's action items. When it owns "
          "anything, the first call fails with confirmation-required and the number of records; tell the user, then call again with "
          "expected_count. The result's deletion_id can undo it."),
        params({{s("entity"), choice(s("Kind of record"), entities)}, id, revision,
                {s("expected_count"), integer(s("The count from confirmation-required"), 1)}}, {s("entity"), s("id"), s("revision")}),
        result({{s("deletion_id"), text(s("Pass to records.restore to undo this"))}, {s("affected"), counts}}, {s("deletion_id"), s("affected")}));
    add("records.restore", "restore", s("Undoes one records.delete from the last 90 days, bringing back exactly what it removed."),
        params({{s("deletion_id"), text(s("From records.delete or deletions.list"))}}, {s("deletion_id")}),
        result({{s("entity"), choice({}, entities)}, {s("id"), text({})}, {s("restored"), counts},
                {s("renumbered_items"), arrayOf(result({{s("id"), text({})}, {s("old_number"), text({})}, {s("new_number"), text({})}}),
                                                s("Items whose number had been reused"))}}, {s("entity"), s("id"), s("restored")}));
    add("deletions.list", "read", s("Lists deletes made through the API that can still be restored, newest first."),
        params(Props{{s("entity"), choice(s("Kind of record"), entities)}, {s("from"), date(s("Deleted on or after this date"))}} + paging),
        result({{s("deletions"), arrayOf(result({
                    {s("deletion_id"), text({})}, {s("entity"), choice({}, entities)}, {s("id"), text({})}, {s("name"), text({})},
                    {s("deleted_at"), with(text({}), s("format"), s("date-time"))}, {s("client"), text({})},
                    {s("count"), typed("integer", s("Records removed"))}}), {})},
                {s("next_cursor"), text({})}}, {s("deletions")}));
}

const ApiMethod* ApiCatalog::method(const QString& name) const
{
    for (const ApiMethod& m : m_methods)
        if (m.name == name)
            return &m;
    return nullptr;
}

const QList<ApiField>& ApiCatalog::fields(const QString& entity) const
{
    static const QList<ApiField> none;
    const auto it = m_fields.constFind(entity);
    return it == m_fields.constEnd() ? none : *it;
}

const ApiField* ApiCatalog::field(const QString& entity, const QString& name) const
{
    for (const ApiField& f : fields(entity))
        if (f.name == name)
            return &f;
    return nullptr;
}

QJsonObject ApiCatalog::toJson() const
{
    QJsonArray methods;
    for (const ApiMethod& m : m_methods)
        methods.append(QJsonObject{{QStringLiteral("name"), m.name}, {QStringLiteral("description"), m.description},
                                   {QStringLiteral("effect"), m.effect}, {QStringLiteral("params"), m.params},
                                   {QStringLiteral("result"), m.result}});
    return {{QStringLiteral("apiVersion"), kApiVersion}, {QStringLiteral("methods"), methods}};
}

QByteArray ApiCatalog::toFile() const
{
    return QJsonDocument(toJson()).toJson(QJsonDocument::Indented);
}

QString ApiCatalog::validate(const QJsonObject& schema, const QJsonValue& value, QString* path)
{
    const auto typeOf = [](const QJsonValue& v) -> QString {
        switch (v.type()) {
        case QJsonValue::Null: return QStringLiteral("null");
        case QJsonValue::Bool: return QStringLiteral("boolean");
        case QJsonValue::Double: return QStringLiteral("number");
        case QJsonValue::String: return QStringLiteral("string");
        case QJsonValue::Array: return QStringLiteral("array");
        case QJsonValue::Object: return QStringLiteral("object");
        default: return QStringLiteral("undefined");
        }
    };
    const QString label = path->isEmpty() ? QStringLiteral("The parameters") : QLatin1Char('"') + *path + QLatin1Char('"');

    const QJsonValue type = schema.value(QStringLiteral("type"));
    const QStringList types = type.isArray() ? type.toVariant().toStringList() : QStringList{type.toString()};
    const QString actual = typeOf(value);
    const bool whole = value.isDouble() && value.toDouble() == double(value.toInteger());
    if (!types.contains(actual) && !(types.contains(QStringLiteral("integer")) && whole))
        return QStringLiteral("%1 must be of type %2.").arg(label, types.join(QStringLiteral(" or ")));
    if (value.isNull())
        return {};

    if (schema.contains(QStringLiteral("enum")) && !schema.value(QStringLiteral("enum")).toArray().contains(value))
        return QStringLiteral("%1 must be one of: %2.")
            .arg(label, schema.value(QStringLiteral("enum")).toVariant().toStringList().join(QStringLiteral(", ")));
    if (value.isString()) {
        const int longest = schema.value(QStringLiteral("maxLength")).toInt();
        if (longest > 0 && value.toString().size() > longest)
            return QStringLiteral("%1 is longer than %2 characters.").arg(label).arg(longest);
        if (schema.value(QStringLiteral("format")).toString() == QLatin1String("date")
            && !QDate::fromString(value.toString(), QStringLiteral("yyyy-MM-dd")).isValid())
            return QStringLiteral("%1 must be a date as YYYY-MM-DD.").arg(label);
    } else if (value.isDouble()) {
        if (schema.contains(QStringLiteral("minimum")) && value.toDouble() < schema.value(QStringLiteral("minimum")).toDouble())
            return QStringLiteral("%1 must be at least %2.").arg(label).arg(schema.value(QStringLiteral("minimum")).toInt());
        if (schema.contains(QStringLiteral("maximum")) && value.toDouble() > schema.value(QStringLiteral("maximum")).toDouble())
            return QStringLiteral("%1 must be at most %2.").arg(label).arg(schema.value(QStringLiteral("maximum")).toInt());
    } else if (value.isArray()) {
        const QJsonArray items = value.toArray();
        const int most = schema.value(QStringLiteral("maxItems")).toInt();
        if (most > 0 && items.size() > most)
            return QStringLiteral("%1 has more than %2 entries.").arg(label).arg(most);
        for (const QJsonValue& item : items)
            if (const QString problem = validate(schema.value(QStringLiteral("items")).toObject(), item, path); !problem.isEmpty())
                return problem;
    } else if (value.isObject()) {
        const QJsonObject object = value.toObject();
        const QJsonObject properties = schema.value(QStringLiteral("properties")).toObject();
        for (const QJsonValue& name : schema.value(QStringLiteral("required")).toArray()) {
            if (!object.contains(name.toString())) {
                *path = name.toString();
                return QStringLiteral("\"%1\" is required.").arg(*path);
            }
        }
        const QString parent = *path;
        for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
            if (!properties.contains(it.key())) {
                *path = it.key();
                return QStringLiteral("There is no parameter \"%1\". Known parameters: %2.")
                    .arg(it.key(), properties.keys().join(QStringLiteral(", ")));
            }
            *path = it.key();
            if (const QString problem = validate(properties.value(it.key()).toObject(), it.value(), path); !problem.isEmpty())
                return problem;
        }
        *path = parent;
    }
    return {};
}

} // namespace PN::Api
