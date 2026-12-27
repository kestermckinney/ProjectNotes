// Copyright (C) 2026 Paul McKinney
// SPDX-License-Identifier: GPL-3.0-only

#include "ApiService.h"
#include "ApiCatalog.h"
#include "ApiRichText.h"

#include "ProjectNotesPlugins/DataService.h"
#include "ProjectNotesPlugins/PublishedSchema.h"
#include "databaseobjects.h"
#include "recorddefaults.h"
#include "sqlquerymodel.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSqlError>
#include <QSqlQuery>
#include <QSqlRecord>
#include <QThread>
#include <QTimeZone>
#include <QUuid>

#include <algorithm>

using PN::Plugins::DataService;
using PN::Plugins::PluginError;
using PN::Plugins::PublishedSchema;

namespace PN::Api {
namespace {

constexpr int kDefaultLimit = 25;
constexpr int kProjectItems = 100;
constexpr int kRecentNotes = 10;
constexpr int kNoteCharacters = 50000;
constexpr int kDuplicateSeconds = 10 * 60;
constexpr int kDeletionDays = 90;
constexpr int kWriteAttempts = 3;

// Thrown inside the service, caught in call(). A write rolls back on the way.
struct Failure { ApiError error; };

[[noreturn]] void fail(const QString& code, const QString& message, const QJsonObject& details = {})
{
    throw Failure{{code, message, details}};
}

[[noreturn]] void failField(const QString& field, const QString& message)
{
    fail(QStringLiteral("validation-failed"), message, {{QStringLiteral("field"), field}});
}

// "project_notes" -> "note", for messages.
QString noun(const QString& entity)
{
    static const QHash<QString, QString> names {
        {QStringLiteral("companies"), QStringLiteral("company")}, {QStringLiteral("contacts"), QStringLiteral("contact")},
        {QStringLiteral("projects"), QStringLiteral("project")}, {QStringLiteral("project_team"), QStringLiteral("team member")},
        {QStringLiteral("project_locations"), QStringLiteral("project location")}, {QStringLiteral("project_notes"), QStringLiteral("note")},
        {QStringLiteral("meeting_attendees"), QStringLiteral("attendee")}, {QStringLiteral("item_tracker"), QStringLiteral("item")},
        {QStringLiteral("item_tracker_updates"), QStringLiteral("comment")},
        {QStringLiteral("status_report_items"), QStringLiteral("status report item")},
        {QStringLiteral("project_email_audiences"), QStringLiteral("email audience")}};
    return names.value(entity, entity);
}

QString stored(const QString& entity) { return PublishedSchema::instance().storedTable(entity); }
QString published(const QString& table) { return PublishedSchema::instance().publishedEntity(table); }

QString refId(const QVariant& value) { return value.toMap().value(QStringLiteral("id")).toString(); }

bool isLocked(const QString& message)
{
    return message.contains(QLatin1String("locked"), Qt::CaseInsensitive) || message.contains(QLatin1String("busy"), Qt::CaseInsensitive);
}

int offsetOf(const QJsonObject& p)
{
    const QString cursor = p.value(QStringLiteral("cursor")).toString();
    if (cursor.isEmpty())
        return 0;
    const QByteArray decoded = QByteArray::fromBase64(cursor.toLatin1(), QByteArray::Base64UrlEncoding);
    bool ok = false;
    const int offset = decoded.startsWith("o:") ? decoded.mid(2).toInt(&ok) : 0;
    if (!ok || offset < 0)
        failField(QStringLiteral("cursor"), QStringLiteral("\"cursor\" must be a next_cursor value from an earlier page."));
    return offset;
}

QString cursorFor(int offset)
{
    return QString::fromLatin1(("o:" + QByteArray::number(offset)).toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
}

int limitOf(const QJsonObject& p) { return p.value(QStringLiteral("limit")).toInt(kDefaultLimit); }

QString escapeLike(QString text)
{
    return text.replace(QLatin1Char('\\'), QLatin1String("\\\\")).replace(QLatin1Char('%'), QLatin1String("\\%"))
               .replace(QLatin1Char('_'), QLatin1String("\\_"));
}

// About 200 characters of `text` around the first match.
QString excerpt(QString text, const QString& wanted)
{
    text = text.simplified();
    const qsizetype at = text.indexOf(wanted, 0, Qt::CaseInsensitive);
    const qsizetype from = qMax<qsizetype>(0, at - 80);
    QString out = text.mid(from, 200);
    if (from > 0) out.prepend(QStringLiteral("..."));
    if (from + 200 < text.size()) out.append(QStringLiteral("..."));
    return out;
}

// "Deferred" is stored with the spelling the app has always used.
QJsonValue storedSpelling(const QJsonValue& status)
{
    return status.toString() == QLatin1String("Deferred") ? QJsonValue(QStringLiteral("Defered")) : status;
}

QJsonObject withStoredSpelling(QJsonObject p)
{
    const QString key = QStringLiteral("status");
    if (p.value(key).isArray()) {
        QJsonArray values;
        for (const QJsonValue& v : p.value(key).toArray())
            values.append(storedSpelling(v));
        p.insert(key, values);
    }
    const QString changes = QStringLiteral("changes");
    if (p.value(changes).isObject() && p.value(changes).toObject().contains(key)) {
        QJsonObject c = p.value(changes).toObject();
        c.insert(key, storedSpelling(c.value(key)));
        p.insert(changes, c);
    }
    return p;
}

} // namespace

ApiService::ApiService(Config config, QObject* parent)
    : QObject(parent), m_config(std::move(config)), m_clock([] { return QDateTime::currentDateTime(); })
{
}

ApiService::~ApiService() { close(); }

bool ApiService::open(QString* error)
{
    // DataService takes its access rules from a plugin manifest. The API reads
    // and writes every published kind of record.
    PN::Plugins::PluginManifest access;
    access.id = QStringLiteral("local-api");
    access.permissions = {QStringLiteral("data.read:*"), QStringLiteral("data.write:*")};
    m_data = std::make_unique<DataService>(access);
    PluginError problem;
    if (!m_data->open(m_config.databasePath, &problem)) {
        *error = problem.message;
        m_data.reset();
        return false;
    }
    // Writes hold the application's database lock, so do not wait long for
    // another program that has the file.
    QSqlQuery(m_data->database()->getDb()).exec(QStringLiteral("PRAGMA busy_timeout = 1000"));
    m_data->setRowChangedCallback([this](const QString& table, const QString& key, int operation) {
        m_changes.append(QVariantMap{{QStringLiteral("table"), table}, {QStringLiteral("key"), key},
                                     {QStringLiteral("operation"), operation}});
    });
    return true;
}

void ApiService::close()
{
    m_models.clear();
    if (m_data)
        m_data->close();
    m_data.reset();
}

ApiResult ApiService::call(const QString& method, const QJsonObject& params, const QString& client)
{
    ApiResult result;
    m_changes.clear();
    try {
        const ApiMethod* info = ApiCatalog::instance().method(method);
        if (!info)
            fail(QStringLiteral("unknown-method"), QStringLiteral("There is no method \"%1\".").arg(method));
        const QJsonObject p = withStoredSpelling(params);
        QString field;
        if (const QString problem = ApiCatalog::validate(info->params, p, &field); !problem.isEmpty())
            failField(field, problem);
        if (!m_data)
            fail(QStringLiteral("failed"), QStringLiteral("The database is not open."));
        result.value = dispatch(method, p, client);
        result.changes = std::exchange(m_changes, {});
    } catch (const Failure& failure) {
        result.error = failure.error;
    }
    m_changes.clear();
    return result;
}

QJsonObject ApiService::dispatch(const QString& method, const QJsonObject& p, const QString& client)
{
    using Handler = QJsonObject (ApiService::*)(const QJsonObject&);
    static const QHash<QString, Handler> handlers {
        {QStringLiteral("search"), &ApiService::search},
        {QStringLiteral("projects.list"), &ApiService::projectsList}, {QStringLiteral("projects.get"), &ApiService::projectsGet},
        {QStringLiteral("notes.list"), &ApiService::notesList}, {QStringLiteral("notes.get"), &ApiService::notesGet},
        {QStringLiteral("notes.create"), &ApiService::notesCreate}, {QStringLiteral("notes.append"), &ApiService::notesAppend},
        {QStringLiteral("items.list"), &ApiService::itemsList}, {QStringLiteral("items.get"), &ApiService::itemsGet},
        {QStringLiteral("items.create"), &ApiService::itemsCreate}, {QStringLiteral("items.update"), &ApiService::itemsUpdate},
        {QStringLiteral("items.comment"), &ApiService::itemsComment},
        {QStringLiteral("contacts.list"), &ApiService::contactsList}, {QStringLiteral("contacts.get"), &ApiService::contactsGet},
        {QStringLiteral("contacts.create"), &ApiService::contactsCreate}, {QStringLiteral("contacts.update"), &ApiService::contactsUpdate},
        {QStringLiteral("companies.list"), &ApiService::companiesList},
        {QStringLiteral("records.restore"), &ApiService::recordsRestore}, {QStringLiteral("deletions.list"), &ApiService::deletionsList}};
    if (const Handler handler = handlers.value(method))
        return (this->*handler)(p);
    if (method == QLatin1String("records.delete"))
        return recordsDelete(p, client);
    if (method == QLatin1String("api.describe"))
        return ApiCatalog::instance().toJson();
    if (method == QLatin1String("api.hello"))
        return {{QStringLiteral("apiVersion"), kApiVersion}, {QStringLiteral("appVersion"), m_config.appVersion},
                {QStringLiteral("profile"), m_config.profile}};
    return appInfo();
}

void ApiService::check(const PluginError& error)
{
    if (!error.isError())
        return;
    const QString code = error.code;
    const QString batch = m_data->inTransaction() ? m_data->database()->batchError() : QString();
    if (isLocked(error.message) || isLocked(batch))
        fail(QStringLiteral("busy"), QStringLiteral("The database is in use. Try again."));
    if (error.message.contains(QLatin1String("UNIQUE constraint")) || batch.contains(QLatin1String("UNIQUE constraint")))
        fail(QStringLiteral("already-exists"), QStringLiteral("Another record already has the same unique value."));
    if (code == QLatin1String("deleted") || code == QLatin1String("not-found"))
        fail(QStringLiteral("not-found"), error.message);
    if (code == QLatin1String("validation-failed"))
        fail(code, error.message);
    fail(QStringLiteral("failed"), error.message);
}

// ── Reading ──────────────────────────────────────────────────────────────────

QVariantList ApiService::list(const QString& entity, const QVariantMap& query)
{
    PluginError error;
    const QVariantList records = m_data->list(entity, query, &error).toList();
    check(error);
    return records;
}

QVariantMap ApiService::find(const QString& entity, const QVariantMap& where)
{
    const QVariantList records = list(entity, {{QStringLiteral("where"), where}, {QStringLiteral("limit"), 1}});
    return records.isEmpty() ? QVariantMap() : records.first().toMap();
}

QVariantMap ApiService::byId(const QString& entity, const QString& id)
{
    if (id.isEmpty())
        return {};
    // DataService ignores case when it compares text, IDs included, but the
    // write path does not: an update of "ABC" would insert next to "abc".
    for (const QVariant& r : list(entity, {{QStringLiteral("where"), QVariantMap{{QStringLiteral("$key"), id}}}}))
        if (r.toMap().value(QStringLiteral("$key")).toString() == id)
            return r.toMap();
    return {};
}

QVariantMap ApiService::record(const QString& entity, const QString& id)
{
    const QVariantMap found = byId(entity, id);
    if (found.isEmpty())
        fail(QStringLiteral("not-found"), QStringLiteral("There is no %1 with the ID \"%2\".").arg(noun(entity), id),
             {{QStringLiteral("entity"), entity}});
    return found;
}

QString ApiService::revision(const QString& entity, const QVariantMap& record)
{
    if (!m_editable.contains(entity)) {
        PluginError error;
        const QVariantMap schema = m_data->schema(entity, &error).toMap();
        check(error);
        QStringList columns;
        for (const QVariant& c : schema.value(QStringLiteral("columns")).toList())
            if (!c.toMap().value(QStringLiteral("readOnly")).toBool())
                columns.append(c.toMap().value(QStringLiteral("name")).toString());
        m_editable.insert(entity, columns);
    }
    QJsonArray values;
    for (const QString& column : m_editable.value(entity)) {
        if (!record.contains(column))
            return {};   // a partial record, such as a note without its text
        const QVariant value = record.value(column);
        values.append(value.typeId() == QMetaType::QVariantMap ? QJsonValue(refId(value)) : QJsonValue::fromVariant(value));
    }
    return QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(values).toJson(QJsonDocument::Compact),
                                                        QCryptographicHash::Sha256).toHex().left(16));
}

QJsonObject ApiService::shape(const QString& entity, const QVariantMap& record)
{
    QJsonObject out {{QStringLiteral("id"), record.value(QStringLiteral("$key")).toString()}};
    if (const QString rev = revision(entity, record); !rev.isEmpty())
        out.insert(QStringLiteral("revision"), rev);
    for (const ApiField& field : ApiCatalog::instance().fields(entity)) {
        if (!record.contains(field.column))
            continue;
        const QVariant value = record.value(field.column);
        switch (field.kind) {
        case ApiField::Reference: {
            const QString id = refId(value);
            if (id.isEmpty()) {
                out.insert(field.name, QJsonValue::Null);
                break;
            }
            QJsonObject ref {{QStringLiteral("id"), id},
                             {field.display, value.toMap().value(QStringLiteral("lookup")).toString()}};
            // Rows that show their project carry its name as well.
            if (field.name == QLatin1String("project") && record.contains(QStringLiteral("project_name")))
                ref.insert(QStringLiteral("name"), record.value(QStringLiteral("project_name")).toString());
            out.insert(field.name, ref);
            break;
        }
        case ApiField::Bool: out.insert(field.name, value.toBool()); break;
        case ApiField::YesNo: out.insert(field.name, value.toString().compare(QLatin1String("Yes"), Qt::CaseInsensitive) == 0
                                                         || value.toString() == QLatin1String("1")); break;
        case ApiField::Markdown: out.insert(field.name, RichText::toMarkdown(value.toString())); break;
        default: out.insert(field.name, QJsonValue::fromVariant(value));
        }
    }
    return out;
}

QJsonArray ApiService::shapeAll(const QString& entity, const QVariantMap& query)
{
    QJsonArray out;
    for (const QVariant& r : list(entity, query))
        out.append(shape(entity, r.toMap()));
    return out;
}

QJsonObject ApiService::page(const QString& key, const QString& entity, QVariantMap query, const QJsonObject& p)
{
    const int limit = limitOf(p);
    const int offset = offsetOf(p);
    query.insert(QStringLiteral("limit"), limit + 1);   // one more, to know whether another page follows
    query.insert(QStringLiteral("offset"), offset);
    QJsonArray records = shapeAll(entity, query);
    QJsonObject out;
    if (records.size() > limit) {
        records.removeLast();
        out.insert(QStringLiteral("next_cursor"), cursorFor(offset + limit));
    }
    out.insert(key, records);
    return out;
}

QList<QVariantList> ApiService::sqlRows(const QString& sql, const QVariantList& bindings)
{
    QWriteLocker locker(&db_rwlock);
    QSqlQuery query(m_data->database()->getDb());
    query.setForwardOnly(true);
    bool ok = query.prepare(sql);
    for (const QVariant& binding : bindings)
        query.addBindValue(binding);
    ok = ok && query.exec();
    QList<QVariantList> rows;
    while (ok && query.next()) {
        QVariantList row;
        for (int c = 0; c < query.record().count(); ++c)
            row.append(query.value(c));
        rows.append(row);
    }
    if (const QString problem = query.lastError().text(); !ok || query.lastError().isValid()) {
        if (isLocked(problem))
            fail(QStringLiteral("busy"), QStringLiteral("The database is in use. Try again."));
        if (problem.contains(QLatin1String("UNIQUE constraint")))
            fail(QStringLiteral("already-exists"), problem);
        fail(QStringLiteral("failed"), problem);
    }
    return rows;
}

QVariantList ApiService::sqlRow(const QString& sql, const QVariantList& bindings)
{
    const QList<QVariantList> rows = sqlRows(sql, bindings);
    return rows.isEmpty() ? QVariantList() : rows.first();
}

QVariantList ApiService::idsMatching(const QString& entity, const QStringList& columns, const QString& text)
{
    QStringList clauses;
    QVariantList bindings;
    for (const QString& column : columns) {
        clauses.append(column + QStringLiteral(" LIKE ? ESCAPE '\\'"));
        bindings.append(QLatin1Char('%') + escapeLike(text) + QLatin1Char('%'));
    }
    QVariantList ids;   // not a QStringList: DataService takes only this as a list of values
    for (const QVariantList& row : sqlRows(QStringLiteral("SELECT id FROM %1 WHERE deleted = 0 AND (%2)")
                                               .arg(stored(entity), clauses.join(QStringLiteral(" OR "))), bindings))
        ids.append(row.first().toString());
    return ids;
}

QString ApiService::resolve(const QString& entity, const QString& reference, const QString& param)
{
    const QString wanted = reference.trimmed();
    if (wanted.isEmpty())
        failField(param, QStringLiteral("\"%1\" must not be empty.").arg(param));
    if (!byId(entity, wanted).isEmpty())
        return wanted;

    const QString column = entity == QLatin1String("projects") ? QStringLiteral("project_number")
                         : entity == QLatin1String("companies") ? QStringLiteral("company_name") : QStringLiteral("name");
    const QString storedColumn = PublishedSchema::instance().storedColumn(column);
    const auto candidate = [&](const QVariantMap& r) {
        QJsonObject c {{QStringLiteral("id"), r.value(QStringLiteral("$key")).toString()},
                       {QStringLiteral("name"), r.value(column).toString()}};
        if (entity == QLatin1String("projects"))
            c = {{QStringLiteral("id"), r.value(QStringLiteral("$key")).toString()}, {QStringLiteral("number"), r.value(column).toString()},
                 {QStringLiteral("name"), r.value(QStringLiteral("project_name")).toString()}};
        return c;
    };
    const auto ambiguous = [&](const QVariantList& records, const QString& message) {
        QJsonArray candidates;
        for (const QVariant& r : records)
            candidates.append(candidate(r.toMap()));
        fail(QStringLiteral("ambiguous"), message, {{QStringLiteral("field"), param}, {QStringLiteral("candidates"), candidates}});
    };

    const QVariantList exact = list(entity, {{QStringLiteral("where"), QVariantMap{{column, wanted}}}, {QStringLiteral("limit"), 10}});
    if (exact.size() == 1)
        return exact.first().toMap().value(QStringLiteral("$key")).toString();
    if (exact.size() > 1) {
        for (const QVariant& r : exact)   // same letters, different capitals
            if (r.toMap().value(column).toString() == wanted)
                return r.toMap().value(QStringLiteral("$key")).toString();
        ambiguous(exact, QStringLiteral("Several %1 records match \"%2\". Use the ID of one.").arg(noun(entity), wanted));
    }
    QStringList columns {storedColumn};
    if (entity == QLatin1String("projects"))
        columns.append(QStringLiteral("project_name"));
    const QVariantList near = idsMatching(entity, columns, wanted).mid(0, 10);
    if (!near.isEmpty())
        ambiguous(list(entity, {{QStringLiteral("where"), QVariantMap{{QStringLiteral("$key"), near}}}}),
                  QStringLiteral("No %1 matches \"%2\" exactly. Use the ID of one of the candidates.").arg(noun(entity), wanted));
    fail(QStringLiteral("not-found"), QStringLiteral("There is no %1 \"%2\".").arg(noun(entity), wanted), {{QStringLiteral("field"), param}});
}

QString ApiService::liveContact(const QString& id)
{
    return byId(QStringLiteral("contacts"), id).isEmpty() ? QString() : id;
}

QJsonObject ApiService::appInfo()
{
    const auto named = [this](const QString& entity, const QString& column, const QString& id) -> QJsonValue {
        const QVariantMap r = byId(entity, id);
        if (r.isEmpty())
            return QJsonValue::Null;
        return QJsonObject{{QStringLiteral("id"), id}, {QStringLiteral("name"), r.value(column).toString()}};
    };
    DatabaseObjects* dbo = m_data->database();
    return {{QStringLiteral("app_version"), m_config.appVersion}, {QStringLiteral("platform"), PN::Plugins::currentPlatform()},
            {QStringLiteral("profile"), m_config.profile}, {QStringLiteral("today"), QDate::currentDate().toString(Qt::ISODate)},
            {QStringLiteral("time_zone"), QString::fromLatin1(QTimeZone::systemTimeZoneId())},
            {QStringLiteral("project_manager"), named(QStringLiteral("contacts"), QStringLiteral("name"), dbo->getProjectManager())},
            {QStringLiteral("managing_company"), named(QStringLiteral("companies"), QStringLiteral("company_name"), dbo->getManagingCompany())}};
}

QJsonObject ApiService::search(const QJsonObject& p)
{
    static const QHash<QString, QString> kinds {
        {QStringLiteral("Company"), QStringLiteral("companies")}, {QStringLiteral("Contact"), QStringLiteral("contacts")},
        {QStringLiteral("Project"), QStringLiteral("projects")}, {QStringLiteral("Project Team"), QStringLiteral("project_team")},
        {QStringLiteral("Project Locations"), QStringLiteral("project_locations")},
        {QStringLiteral("Project Notes"), QStringLiteral("project_notes")},
        {QStringLiteral("Meeting Attendees"), QStringLiteral("meeting_attendees")},
        {QStringLiteral("Item Tracker"), QStringLiteral("item_tracker")},
        {QStringLiteral("Tracker Update"), QStringLiteral("item_tracker_updates")},
        {QStringLiteral("Status Report Item"), QStringLiteral("status_report_items")}};
    const QString text = p.value(QStringLiteral("text")).toString().trimmed();
    if (text.isEmpty())
        failField(QStringLiteral("text"), QStringLiteral("\"text\" must not be empty."));
    const QStringList wanted = p.value(QStringLiteral("entities")).toVariant().toStringList();
    const int limit = limitOf(p);
    int position = offsetOf(p);

    QStringList types;
    for (auto it = kinds.constBegin(); it != kinds.constEnd(); ++it)
        if (wanted.isEmpty() || wanted.contains(it.value()))
            types.append(it.key());
    types.sort();
    QJsonObject out;
    QJsonArray results;
    if (!types.isEmpty()) {
        QVariantList bindings {QLatin1Char('%') + escapeLike(text) + QLatin1Char('%')};
        for (const QString& type : std::as_const(types))
            bindings.append(type);
        bindings.append(-1);
        bindings.append(position);
        QWriteLocker locker(&db_rwlock);
        QSqlQuery query(m_data->database()->getDb());
        query.setForwardOnly(true);
        query.prepare(QStringLiteral("SELECT datatype, dataname, datadescription, dataid, internal_item, project_number, project_name, "
                                     "item_name, note_title FROM database_search WHERE datadescription LIKE ? ESCAPE '\\' "
                                     "AND datatype IN (%1) LIMIT ? OFFSET ?")
                          .arg(QStringList(types.size(), QStringLiteral("?")).join(QLatin1Char(','))));
        for (const QVariant& binding : std::as_const(bindings))
            query.addBindValue(binding);
        if (!query.exec())
            fail(isLocked(query.lastError().text()) ? QStringLiteral("busy") : QStringLiteral("failed"), query.lastError().text());
        while (query.next()) {
            const QString entity = kinds.value(query.value(0).toString());
            QString found = query.value(2).toString();
            // Notes are stored as HTML; a match inside a tag is not a match.
            if (entity == QLatin1String("project_notes") && found.contains(QLatin1Char('<')))
                found = RichText::toPlainText(found);
            if (!found.contains(text, Qt::CaseInsensitive)) {
                ++position;
                continue;
            }
            if (results.size() == limit) {
                out.insert(QStringLiteral("next_cursor"), cursorFor(position));
                break;
            }
            ++position;
            QJsonObject hit {{QStringLiteral("entity"), entity}, {QStringLiteral("id"), query.value(3).toString()},
                             {QStringLiteral("field"), query.value(1).toString()}, {QStringLiteral("snippet"), excerpt(found, text)},
                             {QStringLiteral("internal"), query.value(4).toInt() != 0}};
            const char* const context[] = {"project_number", "project_name", "item_name", "note_title"};
            for (int i = 0; i < 4; ++i)
                if (const QString value = query.value(5 + i).toString(); !value.isEmpty())
                    hit.insert(QLatin1String(context[i]), value);
            results.append(hit);
        }
    }
    out.insert(QStringLiteral("results"), results);
    return out;
}

QJsonObject ApiService::projectsList(const QJsonObject& p)
{
    QVariantMap where;
    const QString status = p.value(QStringLiteral("status")).toString(QStringLiteral("Active"));
    if (status != QLatin1String("all"))
        where.insert(QStringLiteral("project_status"), status);
    if (p.contains(QStringLiteral("company")))
        where.insert(QStringLiteral("company_id"), resolve(QStringLiteral("companies"), p.value(QStringLiteral("company")).toString(), QStringLiteral("company")));
    if (const QString text = p.value(QStringLiteral("text")).toString().trimmed(); !text.isEmpty())
        where.insert(QStringLiteral("$key"), idsMatching(QStringLiteral("projects"), {QStringLiteral("project_number"), QStringLiteral("project_name")}, text));
    return page(QStringLiteral("projects"), QStringLiteral("projects"), {{QStringLiteral("where"), where}}, p);
}

namespace {
// A note without its text, for lists.
const QStringList& noteSummary()
{
    static const QStringList columns {QStringLiteral("id"), QStringLiteral("project_id"), QStringLiteral("note_title"),
                                      QStringLiteral("note_date"), QStringLiteral("internal_item"), QStringLiteral("project_name")};
    return columns;
}
const QVariantList& newestNotesFirst()
{
    static const QVariantList order {QVariantMap{{QStringLiteral("column"), QStringLiteral("note_date")}, {QStringLiteral("descending"), true}},
                                     QStringLiteral("id")};
    return order;
}
} // namespace

QJsonObject ApiService::projectsGet(const QJsonObject& p)
{
    const QString id = resolve(QStringLiteral("projects"), p.value(QStringLiteral("project")).toString(), QStringLiteral("project"));
    const QVariantMap where {{QStringLiteral("project_id"), id}};
    const QVariantMap children {{QStringLiteral("where"), where}};
    QVariantMap openItems {{QStringLiteral("limit"), kProjectItems + 1}};
    openItems.insert(QStringLiteral("where"), QVariantMap{{QStringLiteral("project_id"), id},
                                                          {QStringLiteral("status"), QVariantList{QStringLiteral("New"), QStringLiteral("Assigned")}}});
    QJsonArray items = shapeAll(QStringLiteral("item_tracker"), openItems);
    const bool more = items.size() > kProjectItems;
    if (more)
        items.removeLast();
    return {{QStringLiteral("project"), shape(QStringLiteral("projects"), record(QStringLiteral("projects"), id))},
            {QStringLiteral("team"), shapeAll(QStringLiteral("project_team"), children)},
            {QStringLiteral("locations"), shapeAll(QStringLiteral("project_locations"), children)},
            {QStringLiteral("status_report_items"), shapeAll(QStringLiteral("status_report_items"), children)},
            {QStringLiteral("email_audiences"), shapeAll(QStringLiteral("project_email_audiences"), children)},
            {QStringLiteral("open_items"), items}, {QStringLiteral("more_open_items"), more},
            {QStringLiteral("recent_notes"), shapeAll(QStringLiteral("project_notes"),
                                                      {{QStringLiteral("where"), where}, {QStringLiteral("fields"), noteSummary()},
                                                       {QStringLiteral("orderBy"), newestNotesFirst()}, {QStringLiteral("limit"), kRecentNotes}})}};
}

QJsonObject ApiService::notesList(const QJsonObject& p)
{
    QVariantMap where;
    if (p.contains(QStringLiteral("project")))
        where.insert(QStringLiteral("project_id"), resolve(QStringLiteral("projects"), p.value(QStringLiteral("project")).toString(), QStringLiteral("project")));
    QVariantMap dates;
    if (p.contains(QStringLiteral("from")))
        dates.insert(QStringLiteral("$gte"), p.value(QStringLiteral("from")).toString());
    // Stored dates can carry a time, so "to" means before the next day.
    if (p.contains(QStringLiteral("to")))
        dates.insert(QStringLiteral("$lt"), QDate::fromString(p.value(QStringLiteral("to")).toString(), Qt::ISODate).addDays(1).toString(Qt::ISODate));
    if (!dates.isEmpty())
        where.insert(QStringLiteral("note_date"), dates);
    return page(QStringLiteral("notes"), QStringLiteral("project_notes"),
                {{QStringLiteral("where"), where}, {QStringLiteral("fields"), noteSummary()}, {QStringLiteral("orderBy"), newestNotesFirst()}}, p);
}

QJsonObject ApiService::notesGet(const QJsonObject& p)
{
    const QString id = p.value(QStringLiteral("id")).toString();
    QJsonObject note = shape(QStringLiteral("project_notes"), record(QStringLiteral("project_notes"), id));
    const QString body = note.value(QStringLiteral("body")).toString();
    const int offset = p.value(QStringLiteral("offset")).toInt();
    qsizetype end = qMin<qsizetype>(body.size(), qsizetype(offset) + kNoteCharacters);
    if (end > 0 && end < body.size() && body.at(end - 1).isHighSurrogate())
        --end;   // keep a character outside the BMP in one piece
    note.insert(QStringLiteral("body"), body.mid(offset, qMax<qsizetype>(0, end - offset)));
    const bool truncated = end < body.size();
    const QVariantMap children {{QStringLiteral("where"), QVariantMap{{QStringLiteral("note_id"), id}}}};
    QJsonObject out {{QStringLiteral("note"), note}, {QStringLiteral("truncated"), truncated},
                     {QStringLiteral("attendees"), shapeAll(QStringLiteral("meeting_attendees"), children)},
                     {QStringLiteral("action_items"), shapeAll(QStringLiteral("item_tracker"), children)}};
    if (truncated)
        out.insert(QStringLiteral("next_offset"), qint64(end));
    return out;
}

QJsonObject ApiService::itemsList(const QJsonObject& p)
{
    QVariantMap where;
    if (p.contains(QStringLiteral("project")))
        where.insert(QStringLiteral("project_id"), resolve(QStringLiteral("projects"), p.value(QStringLiteral("project")).toString(), QStringLiteral("project")));
    if (p.contains(QStringLiteral("status")))
        where.insert(QStringLiteral("status"), p.value(QStringLiteral("status")).toVariant());
    if (p.contains(QStringLiteral("assigned_to")))
        where.insert(QStringLiteral("assigned_to"), resolve(QStringLiteral("contacts"), p.value(QStringLiteral("assigned_to")).toString(), QStringLiteral("assigned_to")));
    if (p.contains(QStringLiteral("due_before")))
        where.insert(QStringLiteral("date_due"), QVariantMap{{QStringLiteral("$lt"), p.value(QStringLiteral("due_before")).toString()},
                                                             {QStringLiteral("$null"), false}});
    if (p.contains(QStringLiteral("type")))
        where.insert(QStringLiteral("item_type"), p.value(QStringLiteral("type")).toString());
    if (const QString text = p.value(QStringLiteral("text")).toString().trimmed(); !text.isEmpty())
        where.insert(QStringLiteral("$key"), idsMatching(QStringLiteral("item_tracker"), {QStringLiteral("item_name"), QStringLiteral("description")}, text));
    return page(QStringLiteral("items"), QStringLiteral("item_tracker"),
                {{QStringLiteral("where"), where},
                 {QStringLiteral("orderBy"), QVariantList{QStringLiteral("project_number"), QStringLiteral("item_number"), QStringLiteral("id")}}}, p);
}

QJsonObject ApiService::itemsGet(const QJsonObject& p)
{
    QVariantMap item;
    if (p.contains(QStringLiteral("id"))) {
        item = record(QStringLiteral("item_tracker"), p.value(QStringLiteral("id")).toString());
    } else {
        for (const QString name : {QStringLiteral("project"), QStringLiteral("number")})
            if (!p.contains(name))
                failField(name, QStringLiteral("Give the item's \"id\", or its \"project\" and \"number\"."));
        const QString project = resolve(QStringLiteral("projects"), p.value(QStringLiteral("project")).toString(), QStringLiteral("project"));
        const QString number = p.value(QStringLiteral("number")).toString().trimmed();
        item = find(QStringLiteral("item_tracker"), {{QStringLiteral("project_id"), project}, {QStringLiteral("item_number"), number}});
        bool numeric = false;   // "43" finds item 0043
        number.toInt(&numeric);
        if (item.isEmpty() && numeric)
            item = find(QStringLiteral("item_tracker"), {{QStringLiteral("project_id"), project},
                                                         {QStringLiteral("item_number"), number.rightJustified(4, QLatin1Char('0'))}});
        if (item.isEmpty())
            fail(QStringLiteral("not-found"), QStringLiteral("The project has no item number %1.").arg(number), {{QStringLiteral("field"), QStringLiteral("number")}});
    }
    return {{QStringLiteral("item"), shape(QStringLiteral("item_tracker"), item)},
            {QStringLiteral("comments"), shapeAll(QStringLiteral("item_tracker_updates"),
                {{QStringLiteral("where"), QVariantMap{{QStringLiteral("item_id"), item.value(QStringLiteral("$key"))}}}})}};
}

QJsonObject ApiService::contactsList(const QJsonObject& p)
{
    QVariantMap where;
    QVariantList ids;
    bool limited = false;
    if (const QString text = p.value(QStringLiteral("text")).toString().trimmed(); !text.isEmpty()) {
        ids = idsMatching(QStringLiteral("contacts"), {QStringLiteral("name"), QStringLiteral("email")}, text);
        limited = true;
    }
    if (p.contains(QStringLiteral("project"))) {
        const QString project = resolve(QStringLiteral("projects"), p.value(QStringLiteral("project")).toString(), QStringLiteral("project"));
        QVariantList team;
        for (const QVariantList& row : sqlRows(QStringLiteral("SELECT people_id FROM project_people WHERE deleted = 0 AND project_id = ?"), {project}))
            if (!limited || ids.contains(row.first().toString()))
                team.append(row.first().toString());
        ids = team;
        limited = true;
    }
    if (limited)
        where.insert(QStringLiteral("$key"), ids);
    if (p.contains(QStringLiteral("company")))
        where.insert(QStringLiteral("company_id"), resolve(QStringLiteral("companies"), p.value(QStringLiteral("company")).toString(), QStringLiteral("company")));
    return page(QStringLiteral("contacts"), QStringLiteral("contacts"), {{QStringLiteral("where"), where}}, p);
}

QJsonObject ApiService::contactsGet(const QJsonObject& p)
{
    const QString id = resolve(QStringLiteral("contacts"), p.value(QStringLiteral("contact")).toString(), QStringLiteral("contact"));
    QJsonArray projects;
    for (const QVariantList& row : sqlRows(QStringLiteral("SELECT p.id, p.project_number, p.project_name, t.role FROM project_people t "
                                                          "JOIN projects p ON p.id = t.project_id WHERE t.deleted = 0 AND p.deleted = 0 "
                                                          "AND t.people_id = ? ORDER BY p.project_number"), {id}))
        projects.append(QJsonObject{{QStringLiteral("id"), row.at(0).toString()}, {QStringLiteral("number"), row.at(1).toString()},
                                    {QStringLiteral("name"), row.at(2).toString()},
                                    {QStringLiteral("role"), row.at(3).isNull() ? QJsonValue() : QJsonValue(row.at(3).toString())}});
    return {{QStringLiteral("contact"), shape(QStringLiteral("contacts"), record(QStringLiteral("contacts"), id))},
            {QStringLiteral("projects"), projects}};
}

QJsonObject ApiService::companiesList(const QJsonObject& p)
{
    QVariantMap where;
    if (const QString text = p.value(QStringLiteral("text")).toString().trimmed(); !text.isEmpty())
        where.insert(QStringLiteral("$key"), idsMatching(QStringLiteral("companies"), {QStringLiteral("client_name")}, text));
    return page(QStringLiteral("companies"), QStringLiteral("companies"), {{QStringLiteral("where"), where}}, p);
}

// ── Writing ──────────────────────────────────────────────────────────────────

QJsonObject ApiService::write(const std::function<QJsonObject()>& work)
{
    for (int attempt = 1;; ++attempt) {
        try {
            // Held for the whole transaction. Between statements another thread
            // could otherwise take the lock and then wait for SQLite on this
            // very transaction, until its own write timed out and was lost.
            QWriteLocker locker(&db_rwlock);
            PluginError error;
            if (!m_data->begin(&error))
                check(error);
            try {
                const QJsonObject result = work();
                if (!m_data->commit(&error))
                    check(error);
                return result;
            } catch (...) {
                m_data->rollback();
                m_changes.clear();
                throw;
            }
        } catch (const Failure& failure) {
            if (failure.error.code != QLatin1String("busy") || attempt == kWriteAttempts)
                throw;
        }
        QThread::msleep(100);   // with the lock released
    }
}

QString ApiService::save(const QString& entity, QVariantMap record)
{
    // A new record gets its ID here. Without one, the import rules would look
    // for an existing row with the same unique key and update that.
    if (!record.contains(QStringLiteral("$key")))
        record.insert(QStringLiteral("$key"), QUuid::createUuid().toString());
    PluginError error;
    const QVariantMap result = m_data->save(entity, record, &error).toMap();
    check(error);
    return result.value(QStringLiteral("record")).toMap().value(QStringLiteral("$key")).toString();
}

QJsonObject ApiService::saved(const QString& key, const QString& entity, const QString& id)
{
    const QJsonObject shaped = shape(entity, record(entity, id));
    return {{key, shaped}, {QStringLiteral("revision"), shaped.value(QStringLiteral("revision"))}};
}

QJsonObject ApiService::create(const QString& method, const QString& key, const QString& entity, const QJsonObject& p,
                               const std::function<QString()>& work)
{
    // A client that lost the reply repeats the call; give it the first record.
    const QDateTime now = m_clock();
    m_recent.removeIf([&](const auto& it) { return it.value().at.secsTo(now) > kDuplicateSeconds; });
    const QByteArray call = QCryptographicHash::hash(method.toUtf8() + '\n' + QJsonDocument(p).toJson(QJsonDocument::Compact),
                                                     QCryptographicHash::Sha256);
    if (const auto it = m_recent.constFind(call); it != m_recent.constEnd()
        && !byId(entity, it->id).isEmpty()) {
        QJsonObject result = saved(key, entity, it->id);
        result.insert(QStringLiteral("duplicate"), true);
        return result;
    }
    QString id;
    QJsonObject result = write([&] {
        id = work();
        return saved(key, entity, id);
    });
    m_recent.insert(call, {now, id});
    result.insert(QStringLiteral("duplicate"), false);
    return result;
}

QVariantMap ApiService::checked(const QString& entity, const QString& id, const QString& expected)
{
    const QVariantMap current = record(entity, id);
    if (revision(entity, current) != expected)
        fail(QStringLiteral("conflict"), QStringLiteral("The %1 changed since it was read. Check the current version and try again.").arg(noun(entity)),
             {{QStringLiteral("current"), shape(entity, current)}});
    return current;
}

void ApiService::requireFree(const QString& entity, const QVariantMap& where, const QString& exceptId, const QString& param, const QString& message)
{
    for (const QVariant& r : list(entity, {{QStringLiteral("where"), where}, {QStringLiteral("limit"), 2}})) {
        const QString id = r.toMap().value(QStringLiteral("$key")).toString();
        if (id != exceptId)
            fail(QStringLiteral("already-exists"), message, {{QStringLiteral("field"), param}, {QStringLiteral("existing_id"), id}});
    }
}

QVariantMap ApiService::publishDefaults(const QString& entity, const QVariantMap& values)
{
    QVariantMap out;
    const std::shared_ptr<SqlQueryModel> m = model(stored(entity));
    for (auto it = values.constBegin(); it != values.constEnd(); ++it) {
        QVariant value = it.value();
        switch (m->getType(m->getColumnNumber(it.key()))) {
        case SqlQueryModel::DBDate: value = QDateTime::fromSecsSinceEpoch(value.toLongLong()).date().toString(Qt::ISODate); break;
        case SqlQueryModel::DBBool: value = value.toBool(); break;
        default: break;
        }
        out.insert(PublishedSchema::instance().publishedColumn(it.key()), value);
    }
    return out;
}

QJsonObject ApiService::notesCreate(const QJsonObject& p)
{
    const QString entity = QStringLiteral("project_notes");
    return create(QStringLiteral("notes.create"), QStringLiteral("note"), entity, p, [&] {
        const QString project = resolve(QStringLiteral("projects"), p.value(QStringLiteral("project")).toString(), QStringLiteral("project"));
        QStringList attendees;
        for (const QJsonValue& a : p.value(QStringLiteral("attendees")).toArray())
            attendees.append(resolve(QStringLiteral("contacts"), a.toString(), QStringLiteral("attendees")));
        attendees.removeDuplicates();

        QVariantMap note = publishDefaults(entity, RecordDefaults::projectNote(project));
        note.insert(QStringLiteral("note_title"), p.value(QStringLiteral("title")).toString().trimmed());
        if (p.contains(QStringLiteral("date")))
            note.insert(QStringLiteral("note_date"), p.value(QStringLiteral("date")).toString());
        note.insert(QStringLiteral("internal_item"), p.value(QStringLiteral("internal")).toBool());
        if (const QString body = RichText::fromMarkdown(p.value(QStringLiteral("body")).toString()); !body.isEmpty())
            note.insert(QStringLiteral("note"), body);
        const QString id = save(entity, note);
        for (const QString& contact : std::as_const(attendees))
            save(QStringLiteral("meeting_attendees"), {{QStringLiteral("note_id"), id}, {QStringLiteral("contact_id"), contact}});
        // As when the note is created in the app. Skips one already listed.
        if (!liveContact(m_data->database()->getProjectManager()).isEmpty())
            m_data->database()->addDefaultPMToMeeting(id);
        return id;
    });
}

QJsonObject ApiService::notesAppend(const QJsonObject& p)
{
    const QString entity = QStringLiteral("project_notes");
    const QString body = p.value(QStringLiteral("body")).toString();
    if (body.trimmed().isEmpty())
        failField(QStringLiteral("body"), QStringLiteral("\"body\" must not be empty."));
    return write([&] {
        const QString id = p.value(QStringLiteral("id")).toString();
        const QVariantMap note = checked(entity, id, p.value(QStringLiteral("revision")).toString());
        save(entity, {{QStringLiteral("$key"), id},
                      {QStringLiteral("note"), RichText::appendMarkdown(note.value(QStringLiteral("note")).toString(), body)}});
        return saved(QStringLiteral("note"), entity, id);
    });
}

QJsonObject ApiService::itemsCreate(const QJsonObject& p)
{
    const QString entity = QStringLiteral("item_tracker");
    return create(QStringLiteral("items.create"), QStringLiteral("item"), entity, p, [&] {
        const QString name = p.value(QStringLiteral("name")).toString().trimmed();
        if (name.isEmpty())
            failField(QStringLiteral("name"), QStringLiteral("\"name\" must not be empty."));
        const QString note = p.value(QStringLiteral("note")).toString();
        QString project;
        if (p.contains(QStringLiteral("project")))
            project = resolve(QStringLiteral("projects"), p.value(QStringLiteral("project")).toString(), QStringLiteral("project"));
        if (!note.isEmpty()) {
            const QString noteProject = refId(record(QStringLiteral("project_notes"), note).value(QStringLiteral("project_id")));
            if (!project.isEmpty() && project != noteProject)
                failField(QStringLiteral("note"), QStringLiteral("The note belongs to a different project."));
            project = noteProject;
        }
        if (project.isEmpty())
            failField(QStringLiteral("project"), QStringLiteral("Give a \"project\", or the \"note\" of the meeting the item came from."));
        requireFree(entity, {{QStringLiteral("project_id"), project}, {QStringLiteral("item_name"), name}}, {}, QStringLiteral("name"),
                    QStringLiteral("The project already has an item named \"%1\".").arg(name));

        QVariantMap item = publishDefaults(entity, RecordDefaults::trackerItem(m_data->database(), project, note));
        item.insert(QStringLiteral("identified_by"), liveContact(item.value(QStringLiteral("identified_by")).toString()));
        item.insert(QStringLiteral("item_name"), name);
        item.insert(QStringLiteral("internal_item"), p.value(QStringLiteral("internal")).toBool());
        for (const char* field : {"description", "date_due", "priority"})
            if (p.contains(QLatin1String(field)))
                item.insert(QLatin1String(field), p.value(QLatin1String(field)).toString());
        if (p.contains(QStringLiteral("assigned_to"))) {
            item.insert(QStringLiteral("assigned_to"), resolve(QStringLiteral("contacts"), p.value(QStringLiteral("assigned_to")).toString(), QStringLiteral("assigned_to")));
            item.insert(QStringLiteral("status"), QStringLiteral("Assigned"));   // see TrackerItemsModel::setData
        }
        return save(entity, item);
    });
}

QJsonObject ApiService::itemsUpdate(const QJsonObject& p)
{
    const QString entity = QStringLiteral("item_tracker");
    const QJsonObject changes = p.value(QStringLiteral("changes")).toObject();
    if (changes.isEmpty())
        failField(QStringLiteral("changes"), QStringLiteral("\"changes\" must name at least one field."));
    return write([&] {
        const QString id = p.value(QStringLiteral("id")).toString();
        const QVariantMap item = checked(entity, id, p.value(QStringLiteral("revision")).toString());
        QVariantMap update {{QStringLiteral("$key"), id}};
        for (auto it = changes.constBegin(); it != changes.constEnd(); ++it) {
            const ApiField* field = ApiCatalog::instance().field(entity, it.key());
            QVariant value = it.value().isNull() ? QVariant() : it.value().toVariant();
            if (field->kind == ApiField::Reference && !value.isNull())
                value = resolve(field->entity, value.toString(), it.key());
            update.insert(field->column, value);
        }
        if (update.contains(QStringLiteral("item_name"))) {
            const QString name = update.value(QStringLiteral("item_name")).toString().trimmed();
            if (name.isEmpty())
                failField(QStringLiteral("name"), QStringLiteral("\"name\" must not be empty."));
            requireFree(entity, {{QStringLiteral("project_id"), refId(item.value(QStringLiteral("project_id")))}, {QStringLiteral("item_name"), name}},
                        id, QStringLiteral("name"), QStringLiteral("The project already has an item named \"%1\".").arg(name));
            update.insert(QStringLiteral("item_name"), name);
        }
        // The rules the app applies as fields are edited (TrackerItemsModel::setData).
        const QString before = item.value(QStringLiteral("status")).toString();
        if (!update.value(QStringLiteral("assigned_to")).toString().isEmpty() && !changes.contains(QStringLiteral("status"))
            && before == QLatin1String("New"))
            update.insert(QStringLiteral("status"), QStringLiteral("Assigned"));
        const QString today = QDate::currentDate().toString(Qt::ISODate);
        if (changes.contains(QStringLiteral("status")) && !changes.contains(QStringLiteral("date_resolved"))) {
            const QString after = update.value(QStringLiteral("status")).toString();
            if (after == QLatin1String("Resolved") && before != after)
                update.insert(QStringLiteral("date_resolved"), today);
            else if (before == QLatin1String("Resolved") && after != before)
                update.insert(QStringLiteral("date_resolved"), QVariant());
        }
        update.insert(QStringLiteral("last_update"), today);
        save(entity, update);
        return saved(QStringLiteral("item"), entity, id);
    });
}

QJsonObject ApiService::itemsComment(const QJsonObject& p)
{
    const QString entity = QStringLiteral("item_tracker_updates");
    return create(QStringLiteral("items.comment"), QStringLiteral("comment"), entity, p, [&] {
        const QString text = p.value(QStringLiteral("comment")).toString().trimmed();
        if (text.isEmpty())
            failField(QStringLiteral("comment"), QStringLiteral("\"comment\" must not be empty."));
        const QString item = p.value(QStringLiteral("id")).toString();
        record(QStringLiteral("item_tracker"), item);
        QVariantMap comment = publishDefaults(entity, RecordDefaults::itemComment(m_data->database(), item));
        if (liveContact(comment.value(QStringLiteral("updated_by")).toString()).isEmpty())
            fail(QStringLiteral("validation-failed"),
                 QStringLiteral("A comment needs an author. Choose a Project Manager in Project Notes under Settings > Preferences."));
        comment.insert(QStringLiteral("update_note"), text);
        return save(entity, comment);
    });
}

QJsonObject ApiService::contactsCreate(const QJsonObject& p)
{
    const QString entity = QStringLiteral("contacts");
    return create(QStringLiteral("contacts.create"), QStringLiteral("contact"), entity, p, [&] {
        const QString name = p.value(QStringLiteral("name")).toString().trimmed();
        if (name.isEmpty())
            failField(QStringLiteral("name"), QStringLiteral("\"name\" must not be empty."));
        requireFree(entity, {{QStringLiteral("name"), name}}, {}, QStringLiteral("name"),
                    QStringLiteral("There is already a contact named \"%1\".").arg(name));
        QVariantMap contact {{QStringLiteral("name"), name}};
        for (const char* field : {"email", "office_phone", "cell_phone", "role"})
            if (p.contains(QLatin1String(field)))
                contact.insert(QLatin1String(field), p.value(QLatin1String(field)).toString().trimmed());
        if (p.contains(QStringLiteral("company")))
            contact.insert(QStringLiteral("company_id"), resolve(QStringLiteral("companies"), p.value(QStringLiteral("company")).toString(), QStringLiteral("company")));
        return save(entity, contact);
    });
}

QJsonObject ApiService::contactsUpdate(const QJsonObject& p)
{
    const QString entity = QStringLiteral("contacts");
    const QJsonObject changes = p.value(QStringLiteral("changes")).toObject();
    if (changes.isEmpty())
        failField(QStringLiteral("changes"), QStringLiteral("\"changes\" must name at least one field."));
    return write([&] {
        const QString id = p.value(QStringLiteral("id")).toString();
        checked(entity, id, p.value(QStringLiteral("revision")).toString());
        QVariantMap update {{QStringLiteral("$key"), id}};
        for (auto it = changes.constBegin(); it != changes.constEnd(); ++it) {
            const ApiField* field = ApiCatalog::instance().field(entity, it.key());
            QVariant value = it.value().isNull() ? QVariant() : QVariant(it.value().toString().trimmed());
            if (field->kind == ApiField::Reference && !value.isNull())
                value = resolve(field->entity, value.toString(), it.key());
            update.insert(field->column, value);
        }
        if (update.contains(QStringLiteral("name"))) {
            const QString name = update.value(QStringLiteral("name")).toString();
            if (name.isEmpty())
                failField(QStringLiteral("name"), QStringLiteral("\"name\" must not be empty."));
            requireFree(entity, {{QStringLiteral("name"), name}}, id, QStringLiteral("name"),
                        QStringLiteral("There is already a contact named \"%1\".").arg(name));
        }
        save(entity, update);
        return saved(QStringLiteral("contact"), entity, id);
    });
}

// ── Deleting and restoring ───────────────────────────────────────────────────

std::shared_ptr<SqlQueryModel> ApiService::model(const QString& table)
{
    std::shared_ptr<SqlQueryModel>& m = m_models[table];
    if (!m)
        m.reset(m_data->database()->createExportObject(table));
    return m;
}

QJsonObject ApiService::countByEntity(const QList<Row>& rows) const
{
    QJsonObject counts;
    for (const Row& row : rows)
        counts.insert(published(row.table), counts.value(published(row.table)).toInt() + 1);
    return counts;
}

QString ApiService::labelOf(const Row& row)
{
    static const QHash<QString, QString> labels {
        {QStringLiteral("clients"), QStringLiteral("SELECT client_name FROM clients WHERE id = ?")},
        {QStringLiteral("people"), QStringLiteral("SELECT name FROM people WHERE id = ?")},
        {QStringLiteral("projects"), QStringLiteral("SELECT project_number || ' ' || project_name FROM projects WHERE id = ?")},
        {QStringLiteral("project_notes"), QStringLiteral("SELECT note_title FROM project_notes WHERE id = ?")},
        {QStringLiteral("item_tracker"), QStringLiteral("SELECT item_number || ' ' || COALESCE(item_name, '') FROM item_tracker WHERE id = ?")},
        {QStringLiteral("item_tracker_updates"), QStringLiteral("SELECT substr(update_note, 1, 80) FROM item_tracker_updates WHERE id = ?")},
        {QStringLiteral("status_report_items"), QStringLiteral("SELECT substr(task_description, 1, 80) FROM status_report_items WHERE id = ?")},
        {QStringLiteral("project_locations"), QStringLiteral("SELECT location_description FROM project_locations WHERE id = ?")},
        {QStringLiteral("project_email_audiences"), QStringLiteral("SELECT audience_name FROM project_email_audiences WHERE id = ?")},
        {QStringLiteral("project_people"), QStringLiteral("SELECT p.name FROM project_people t JOIN people p ON p.id = t.people_id WHERE t.id = ?")},
        {QStringLiteral("meeting_attendees"), QStringLiteral("SELECT p.name FROM meeting_attendees a JOIN people p ON p.id = a.person_id WHERE a.id = ?")}};
    return labels.contains(row.table) ? sqlRow(labels.value(row.table), {row.id}).value(0).toString().trimmed() : QString();
}

bool ApiService::isLive(const Row& row)
{
    return !sqlRow(QStringLiteral("SELECT 1 FROM %1 WHERE id = ? AND deleted = 0").arg(row.table), {row.id}).isEmpty();
}

QHash<int, QList<QPair<QString, ApiService::Row>>> ApiService::brokenReferences(const QList<Row>& rows)
{
    QSet<QPair<QString, QString>> together;
    for (const Row& row : rows)
        together.insert({row.table, row.id});
    QHash<QString, bool> live;   // targets already looked up
    QHash<int, QList<QPair<QString, Row>>> broken;
    for (int i = 0; i < rows.size(); ++i) {
        const std::shared_ptr<SqlQueryModel> m = model(rows.at(i).table);
        QStringList columns, targets;
        for (int c = 1; c < m->columnCount(); ++c) {
            // A project whose folder is gone is simply shown outside any folder.
            if (m->isEditable(c) && !m->getLookupTable(c).isEmpty() && PublishedSchema::instance().isEntity(published(m->getLookupTable(c)))) {
                columns.append(m->getColumnName(c));
                targets.append(m->getLookupTable(c));
            }
        }
        if (columns.isEmpty())
            continue;
        const QVariantList values = sqlRow(QStringLiteral("SELECT %1 FROM %2 WHERE id = ?").arg(columns.join(QLatin1Char(',')), rows.at(i).table), {rows.at(i).id});
        for (int c = 0; c < values.size(); ++c) {
            const Row target {targets.at(c), values.at(c).toString()};
            if (target.id.isEmpty() || together.contains({target.table, target.id}))
                continue;
            const QString key = target.table + QLatin1Char('/') + target.id;
            if (!live.contains(key))
                live.insert(key, isLive(target));
            if (!live.value(key))
                broken[i].append({columns.at(c), target});
        }
    }
    return broken;
}

QJsonObject ApiService::recordsDelete(const QJsonObject& p, const QString& client)
{
    const QString entity = p.value(QStringLiteral("entity")).toString();
    const QString id = p.value(QStringLiteral("id")).toString();
    const Row root {stored(entity), id};
    return write([&]() -> QJsonObject {
        checked(entity, id, p.value(QStringLiteral("revision")).toString());

        QJsonObject blocking;
        for (const auto& [table, count] : model(root.table)->externalReferenceCounts(id))
            blocking.insert(published(table), blocking.value(published(table)).toInt() + count);
        if (!blocking.isEmpty())
            fail(QStringLiteral("reference-blocked"), QStringLiteral("Other records still use this %1, so it cannot be deleted.").arg(noun(entity)),
                 {{QStringLiteral("blocking"), blocking}});

        // Deleting a location clears the project's link to it (a trigger), so
        // note which project had it as its primary folder.
        const QList<QVariantList> primaries = sqlRows(
            QStringLiteral("SELECT primary_location_id, id FROM projects WHERE primary_location_id IS NOT NULL AND (id = ? OR primary_location_id = ?)"), {id, id});
        const QString label = labelOf(root);

        PluginError error;
        const QVariantMap outcome = m_data->remove(entity, id, &error).toMap();
        check(error);
        QList<Row> rows;
        for (const QVariant& r : outcome.value(QStringLiteral("removed")).toList())
            rows.append({stored(r.toMap().value(QStringLiteral("entity")).toString()), r.toMap().value(QStringLiteral("key")).toString()});

        // The transaction now knows exactly what goes. Undo it unless that is
        // what the caller expects.
        const int expected = p.value(QStringLiteral("expected_count")).toInt(1);
        if (rows.size() != expected)
            fail(QStringLiteral("confirmation-required"),
                 QStringLiteral("This deletes %1 records. Nothing was deleted; call again with expected_count to go ahead.").arg(rows.size()),
                 {{QStringLiteral("expected_count"), int(rows.size())}, {QStringLiteral("affected"), countByEntity(rows)}});

        const QDateTime now = m_clock();
        const QString deletion = QUuid::createUuid().toString(QUuid::WithoutBraces);
        const auto broken = brokenReferences(rows);
        for (int i = 0; i < rows.size(); ++i) {
            QJsonObject extra;
            if (broken.contains(i)) {
                QJsonArray columns;
                for (const auto& [column, target] : broken.value(i))
                    columns.append(column);
                extra.insert(QStringLiteral("broken"), columns);
            }
            for (const QVariantList& primary : primaries)
                if (rows.at(i).table == QLatin1String("project_locations") && rows.at(i).id == primary.at(0).toString())
                    extra.insert(QStringLiteral("primary_of"), primary.at(1).toString());
            const bool isRoot = rows.at(i).table == root.table && rows.at(i).id == root.id;
            sqlRows(QStringLiteral("INSERT INTO api_deletions (deletion_id, table_name, record_id, is_root, label, client, deleted_at, restore_data) "
                                   "VALUES (?, ?, ?, ?, ?, ?, ?, ?)"),
                    {deletion, rows.at(i).table, rows.at(i).id, isRoot ? 1 : 0, isRoot ? QVariant(label) : QVariant(), client, now.toSecsSinceEpoch(),
                     extra.isEmpty() ? QVariant() : QVariant(QString::fromUtf8(QJsonDocument(extra).toJson(QJsonDocument::Compact)))});
        }
        sqlRows(QStringLiteral("DELETE FROM api_deletions WHERE deleted_at < ?"), {now.addDays(-kDeletionDays).toSecsSinceEpoch()});
        return {{QStringLiteral("deletion_id"), deletion}, {QStringLiteral("affected"), countByEntity(rows)}};
    });
}

QJsonObject ApiService::recordsRestore(const QJsonObject& p)
{
    const QString deletion = p.value(QStringLiteral("deletion_id")).toString();
    return write([&]() -> QJsonObject {
        const QList<QVariantList> journal = sqlRows(
            QStringLiteral("SELECT table_name, record_id, is_root, restore_data FROM api_deletions WHERE deletion_id = ? AND deleted_at >= ? "
                           "ORDER BY is_root DESC, rowid"), {deletion, m_clock().addDays(-kDeletionDays).toSecsSinceEpoch()});
        if (journal.isEmpty())
            fail(QStringLiteral("not-found"), QStringLiteral("There is no such delete to restore. It may have been restored already, or be older than %1 days.").arg(kDeletionDays));

        Row root;
        QList<Row> rows;
        QList<QJsonObject> extras;
        for (const QVariantList& entry : journal) {
            const Row row {entry.at(0).toString(), entry.at(1).toString()};
            if (entry.at(2).toInt() != 0)
                root = row;
            if (isLive(row))
                continue;   // already back, for example through cloud sync
            rows.append(row);
            extras.append(QJsonDocument::fromJson(entry.at(3).toString().toUtf8()).object());
        }

        const auto broken = brokenReferences(rows);
        for (auto it = broken.constBegin(); it != broken.constEnd(); ++it) {
            const QJsonArray before = extras.at(it.key()).value(QStringLiteral("broken")).toArray();
            for (const auto& [column, target] : it.value())
                if (!before.contains(column))
                    fail(QStringLiteral("cannot-restore"),
                         QStringLiteral("The %1 \"%2\" that this needs has been deleted. Restore it first.").arg(noun(published(target.table)), labelOf(target)),
                         {{QStringLiteral("needs"), QJsonObject{{QStringLiteral("entity"), published(target.table)}, {QStringLiteral("id"), target.id},
                                                                {QStringLiteral("name"), labelOf(target)}}}});
        }

        // Item numbers are reused after a delete. Items whose number is taken
        // go last and get the next free one.
        QJsonArray renumbered;
        QList<int> collisions;
        const auto undelete = [&](const Row& row) {
            try {
                sqlRows(QStringLiteral("UPDATE %1 SET deleted = 0 WHERE id = ?").arg(row.table), {row.id});
            } catch (const Failure& failure) {
                if (failure.error.code != QLatin1String("already-exists"))
                    throw;
                fail(QStringLiteral("already-exists"),
                     QStringLiteral("Another %1 now has the same name or number as \"%2\". Nothing was restored.").arg(noun(published(row.table)), labelOf(row)),
                     {{QStringLiteral("entity"), published(row.table)}, {QStringLiteral("id"), row.id}});
            }
            m_data->database()->pushRowChange(row.table, row.id, KeyColumnChange::Insert);
        };
        for (int i = 0; i < rows.size(); ++i) {
            if (rows.at(i).table == QLatin1String("item_tracker")
                && !sqlRow(QStringLiteral("SELECT 1 FROM item_tracker a JOIN item_tracker b ON b.project_id = a.project_id AND b.item_number = a.item_number "
                                          "WHERE a.id = ? AND b.id <> a.id AND b.deleted = 0"), {rows.at(i).id}).isEmpty())
                collisions.append(i);
            else
                undelete(rows.at(i));
        }
        for (int i : std::as_const(collisions)) {
            const QVariantList item = sqlRow(QStringLiteral("SELECT project_id, item_number FROM item_tracker WHERE id = ?"), {rows.at(i).id});
            const QString number = RecordDefaults::nextItemNumber(m_data->database(), item.at(0).toString());
            sqlRows(QStringLiteral("UPDATE item_tracker SET item_number = ? WHERE id = ?"), {number, rows.at(i).id});
            undelete(rows.at(i));
            renumbered.append(QJsonObject{{QStringLiteral("id"), rows.at(i).id}, {QStringLiteral("old_number"), item.at(1).toString()},
                                          {QStringLiteral("new_number"), number}});
        }
        for (int i = 0; i < rows.size(); ++i) {
            const QString project = extras.at(i).value(QStringLiteral("primary_of")).toString();
            if (project.isEmpty())
                continue;
            sqlRows(QStringLiteral("UPDATE projects SET primary_location_id = ? WHERE id = ? AND primary_location_id IS NULL"), {rows.at(i).id, project});
            m_data->database()->pushRowChange(QStringLiteral("projects"), project, KeyColumnChange::Update);
        }
        sqlRows(QStringLiteral("DELETE FROM api_deletions WHERE deletion_id = ?"), {deletion});
        return {{QStringLiteral("entity"), published(root.table)}, {QStringLiteral("id"), root.id},
                {QStringLiteral("restored"), countByEntity(rows)}, {QStringLiteral("renumbered_items"), renumbered}};
    });
}

QJsonObject ApiService::deletionsList(const QJsonObject& p)
{
    qint64 from = m_clock().addDays(-kDeletionDays).toSecsSinceEpoch();
    if (p.contains(QStringLiteral("from")))
        from = qMax(from, QDate::fromString(p.value(QStringLiteral("from")).toString(), Qt::ISODate).startOfDay().toSecsSinceEpoch());
    const QString table = p.contains(QStringLiteral("entity")) ? stored(p.value(QStringLiteral("entity")).toString()) : QString();
    const int limit = limitOf(p);
    const int offset = offsetOf(p);
    QList<QVariantList> rows = sqlRows(
        QStringLiteral("SELECT deletion_id, table_name, record_id, label, client, deleted_at, "
                       "(SELECT count(*) FROM api_deletions c WHERE c.deletion_id = d.deletion_id) FROM api_deletions d "
                       "WHERE is_root = 1 AND deleted_at >= ? AND (? = '' OR table_name = ?) ORDER BY deleted_at DESC, rowid DESC LIMIT ? OFFSET ?"),
        {from, table.isNull() ? QString::fromLatin1("") : table, table, limit + 1, offset});
    QJsonObject out;
    if (rows.size() > limit) {
        rows.removeLast();
        out.insert(QStringLiteral("next_cursor"), cursorFor(offset + limit));
    }
    QJsonArray deletions;
    for (const QVariantList& row : std::as_const(rows))
        deletions.append(QJsonObject{{QStringLiteral("deletion_id"), row.at(0).toString()}, {QStringLiteral("entity"), published(row.at(1).toString())},
                                     {QStringLiteral("id"), row.at(2).toString()}, {QStringLiteral("name"), row.at(3).toString()},
                                     {QStringLiteral("client"), row.at(4).toString()},
                                     {QStringLiteral("deleted_at"), QDateTime::fromSecsSinceEpoch(row.at(5).toLongLong()).toString(Qt::ISODate)},
                                     {QStringLiteral("count"), row.at(6).toInt()}});
    out.insert(QStringLiteral("deletions"), deletions);
    return out;
}

} // namespace PN::Api
