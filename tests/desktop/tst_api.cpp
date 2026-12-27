// Copyright (C) 2026 Paul McKinney
// SPDX-License-Identifier: GPL-3.0-only

// The local API (ProjectNotesApi) over a throwaway database: every method, the
// rules that keep a create from changing a record and an update from making
// one, delete and restore of every kind of record, and the socket.
//
// Set PN_API_WRITE_CATALOG=1 to (re)write docs/api/projectnotes-api-v1.json
// from the code instead of comparing.

#include "ProjectNotesApi/ApiCatalog.h"
#include "ProjectNotesApi/ApiEndpoint.h"
#include "ProjectNotesApi/ApiRichText.h"
#include "ProjectNotesApi/ApiServer.h"
#include "ProjectNotesApi/ApiService.h"
#include "ProjectNotesPlugins/PublishedSchema.h"

#include "databaseobjects.h"
#include "sqlquerymodel.h"

#include <QFile>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QProcess>
#include <QSignalSpy>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <memory>

using namespace PN::Api;

namespace {

QJsonObject json(const char* text)
{
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(text, &error);
    if (error.error != QJsonParseError::NoError)
        qFatal("Bad test JSON: %s", text);
    return document.object();
}

QString codeOf(const ApiResult& r) { return r.error.code; }

} // namespace

#define OK(result) do { if ((result).error.isError()) QFAIL(qPrintable((result).error.code + QStringLiteral(": ") + (result).error.message)); } while (false)

class ApiTest final : public QObject {
    Q_OBJECT
private slots:
    void initTestCase();
    void init();
    void cleanup();

    void catalogMatchesPublishedFile();
    void everyMethodIsImplemented();
    void argumentsAreValidated();
    void readsProjectsNotesItemsContacts();
    void referencesResolveOrListCandidates();
    void listsPageThroughEverything();
    void searchFindsTextNotMarkup();
    void longNotesContinue();
    void createsNoteWithDefaultsAndAttendees();
    void appendKeepsFormattingAndRejectsStaleRevision();
    void markdownCannotLoadAnything();
    void createsItemsWithDefaults();
    void updatesItemsByTheAppsRules();
    void comments();
    void contactsAreCreatedAndUpdated();
    void createsNeverOverwrite();
    void repeatedCreatesReturnTheFirst();
    void updatesNeverInsertAndQuotesAreSafe();
    void failedWritesLeaveNothing();
    void deletesAskBeforeCascading();
    void deletesAreBlockedByReferences();
    void everyKindOfRecordCanBeDeletedAndRestored_data();
    void everyKindOfRecordCanBeDeletedAndRestored();
    void restoreReturnsExactlyWhatWasDeleted();
    void restoreRenumbersItems();
    void restoreRefusesConflicts();
    void restoreNeedsItsParent();
    void deletionsExpire();
    void changesAreReported();
    void importedKeysAreEscaped();
    void lockedDatabaseIsBusy();

    void serverRequiresHello();
    void serverSpeaksJsonRpc();
    void serverLimits();
    void serverServesSeveralClients();
    void serverStopsMidRequest();
    void serverReportsWrites();
    void outsideClient();

private:
    ApiResult call(const QString& method, const QJsonObject& params = {}) { return m_api->call(method, params, QStringLiteral("test")); }
    ApiResult call(const char* method, const char* params) { return call(QLatin1String(method), json(params)); }
    QJsonObject item(const QString& id) { return call(QStringLiteral("items.get"), {{QStringLiteral("id"), id}}).value.value(QStringLiteral("item")).toObject(); }
    QJsonObject note(const QString& id) { return call(QStringLiteral("notes.get"), {{QStringLiteral("id"), id}}).value.value(QStringLiteral("note")).toObject(); }
    QJsonObject contact(const QString& id) { return call(QStringLiteral("contacts.get"), {{QStringLiteral("contact"), id}}).value.value(QStringLiteral("contact")).toObject(); }
    ApiResult remove(const QString& entity, const QString& id, const QString& revision);
    QString revisionOf(const QString& entity, const QString& id);
    QVariant sql(const QString& statement);
    // Every row's deleted flag and content, apart from the sync columns.
    QString snapshot();
    ApiServer::Config serverConfig();

    QTemporaryDir m_dir;
    QString m_template;
    QString m_path;
    std::unique_ptr<ApiService> m_api;
    QDateTime m_now;
    int m_run = 0;
};

void ApiTest::initTestCase()
{
    QVERIFY(m_dir.isValid());
    m_template = m_dir.filePath(QStringLiteral("template.db"));
    QVERIFY(global_DBObjects.createDatabase(m_template));
    QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("seed"));
    db.setDatabaseName(m_template);
    QVERIFY(db.open());
    const QStringList seed {
        "INSERT INTO clients(id, client_name) VALUES ('c1', 'Acme'), ('c2', 'O''Brien Controls'), ('c3', 'Unused Co')",
        "INSERT INTO people(id, name, email, client_id, role) VALUES ('pm', 'Pat Manager', 'pat@example.com', 'c1', 'PM'),"
        " ('dana', 'Dana Smith', 'dana@example.com', 'c2', 'Engineer'), ('dan', 'Dan Jones', NULL, 'c2', NULL), ('free', 'Free Agent', NULL, NULL, NULL)",
        "INSERT INTO application_settings(id, parameter_name, parameter_value) VALUES ('s1', 'Preferences:ProjectManager', 'pm'), ('s2', 'Preferences:ManagingCompany', 'c1')",
        "INSERT INTO projects(id, project_number, project_name, client_id, primary_contact, project_status, budget, primary_location_id) VALUES"
        " ('p1', 'P-100', 'Plant Upgrade', 'c2', 'dana', 'Active', 1000, 'l1'), ('p2', 'P-200', 'Old Work', 'c1', NULL, 'Closed', NULL, NULL)",
        "INSERT INTO project_people(id, people_id, project_id, role) VALUES ('t1', 'pm', 'p1', 'Project Manager'), ('t2', 'dana', 'p1', 'Engineer'), ('t3', 'free', 'p1', NULL)",
        "INSERT INTO project_locations(id, project_id, location_type, location_description, full_path) VALUES ('l1', 'p1', 'File Folder', 'Project Folder', '/tmp/p1')",
        "INSERT INTO project_notes(id, project_id, note_title, note_date, note, internal_item) VALUES"
        " ('n1', 'p1', 'Kickoff', 1760000000, '<p>We <b>agreed</b> on the <a href=\"https://example.com\">scope</a>.</p>', 0),"
        " ('n2', 'p1', 'Private', 1760100000, '<p>Margin is thin</p>', 1)",
        "INSERT INTO meeting_attendees(id, note_id, person_id) VALUES ('a1', 'n1', 'pm'), ('a2', 'n1', 'dana')",
        "INSERT INTO item_tracker(id, item_number, item_type, item_name, identified_by, date_identified, description, assigned_to, priority, status, date_due, last_update, note_id, project_id, internal_item) VALUES"
        " ('i1', '0001', 'Tracker', 'Order valves', 'pm', 1760000000, 'Two inch', 'dana', 'High', 'Assigned', 1760500000, 1760000000, NULL, 'p1', 0),"
        " ('i2', '0002', 'Action', 'Send drawings', 'pm', 1760000000, NULL, NULL, 'Low', 'New', NULL, 1760000000, 'n1', 'p1', 0),"
        " ('i3', '0003', 'Tracker', 'Old item', 'pm', 1760000000, NULL, NULL, 'Low', 'Resolved', NULL, 1760000000, NULL, 'p1', 1)",
        "INSERT INTO item_tracker_updates(id, item_id, lastupdated_date, update_note, updated_by) VALUES ('u1', 'i1', 1760000000, 'Quoted', 'dana')",
        "INSERT INTO status_report_items(id, project_id, task_category, task_description) VALUES ('r1', 'p1', 'In Progress', 'Design')",
        "INSERT INTO project_email_audiences(id, project_id, workflow, audience_name, people_source, company_filter) VALUES ('e1', 'p1', 'project', 'Everyone', 'team', 'all')",
        // Deleted long before any test, and must stay that way.
        "INSERT INTO item_tracker(id, item_number, item_type, item_name, priority, status, last_update, project_id, deleted) VALUES ('gone', '0009', 'Tracker', 'Gone', 'Low', 'New', 1760000000, 'p1', 1)"};
    for (const QString& statement : seed) {
        QSqlQuery query(db);
        QVERIFY2(query.exec(statement), qPrintable(query.lastError().text() + statement));
    }
    db.close();
    db = {};
    QSqlDatabase::removeDatabase(QStringLiteral("seed"));
}

void ApiTest::init()
{
    m_path = m_dir.filePath(QStringLiteral("run%1.db").arg(++m_run));
    QVERIFY(QFile::copy(m_template, m_path));
    m_api = std::make_unique<ApiService>(ApiService::Config{m_path, {}, QStringLiteral("9.9.9")});
    m_now = QDateTime::currentDateTime();
    m_api->setClock([this] { return m_now; });
    QString error;
    QVERIFY2(m_api->open(&error), qPrintable(error));
}

void ApiTest::cleanup() { m_api.reset(); }

QVariant ApiTest::sql(const QString& statement)
{
    QVariant value;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("look"));
        db.setDatabaseName(m_path);
        db.open();
        QSqlQuery query(db);
        if (!query.exec(statement))
            qWarning() << query.lastError().text() << statement;
        else if (query.next())
            value = query.value(0);
    }
    QSqlDatabase::removeDatabase(QStringLiteral("look"));
    return value;
}

QString ApiTest::snapshot()
{
    QStringList out;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("snapshot"));
        db.setDatabaseName(m_path);
        db.open();
        for (const QString& entity : PN::Plugins::PublishedSchema::instance().entities()) {
            const QString table = PN::Plugins::PublishedSchema::instance().storedTable(entity);
            QSqlQuery query(db);
            query.exec(QStringLiteral("SELECT * FROM %1 ORDER BY id").arg(table));
            while (query.next()) {
                QStringList row {table};
                for (int c = 0; c < query.record().count(); ++c)
                    if (!QStringList{"updateddate", "syncdate"}.contains(query.record().fieldName(c)))
                        row.append(query.record().fieldName(c) + QLatin1Char('=') + query.value(c).toString());
                out.append(row.join(QLatin1Char('|')));
            }
        }
    }
    QSqlDatabase::removeDatabase(QStringLiteral("snapshot"));
    return out.join(QLatin1Char('\n'));
}

QString ApiTest::revisionOf(const QString& entity, const QString& id)
{
    const auto pick = [&](const QJsonArray& records) {
        for (const QJsonValue& r : records)
            if (r.toObject().value("id").toString() == id)
                return r.toObject().value("revision").toString();
        return QString();
    };
    if (entity == "item_tracker") return item(id).value("revision").toString();
    if (entity == "project_notes") return note(id).value("revision").toString();
    if (entity == "contacts") return contact(id).value("revision").toString();
    if (entity == "companies") return pick(call("companies.list", {{"limit", 100}}).value.value("companies").toArray());
    if (entity == "projects") return call("projects.get", {{"project", id}}).value.value("project").toObject().value("revision").toString();
    if (entity == "item_tracker_updates") return pick(call("items.get", R"({"id":"i1"})").value.value("comments").toArray());
    if (entity == "meeting_attendees") return pick(call("notes.get", R"({"id":"n1"})").value.value("attendees").toArray());
    const QJsonObject project = call("projects.get", R"({"project":"p1"})").value;
    const QHash<QString, QString> lists {{"project_team", "team"}, {"project_locations", "locations"},
                                         {"status_report_items", "status_report_items"}, {"project_email_audiences", "email_audiences"}};
    return pick(project.value(lists.value(entity)).toArray());
}

ApiResult ApiTest::remove(const QString& entity, const QString& id, const QString& revision)
{
    QJsonObject params {{"entity", entity}, {"id", id}, {"revision", revision}};
    ApiResult result = call("records.delete", params);
    if (codeOf(result) == "confirmation-required") {
        params.insert("expected_count", result.error.details.value("expected_count"));
        result = call("records.delete", params);
    }
    return result;
}

// ── Contract ─────────────────────────────────────────────────────────────────

void ApiTest::catalogMatchesPublishedFile()
{
    const QString path = QStringLiteral(PN_REPO_ROOT "/docs/api/projectnotes-api-v1.json");
    QFile file(path);
    if (qEnvironmentVariableIsSet("PN_API_WRITE_CATALOG")) {
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(ApiCatalog::instance().toFile());
        return;
    }
    QVERIFY(file.open(QIODevice::ReadOnly | QIODevice::Text));
    QVERIFY2(file.readAll() == ApiCatalog::instance().toFile(),
             "docs/api/projectnotes-api-v1.json is out of date. Run tst_api with PN_API_WRITE_CATALOG=1.");
}

void ApiTest::everyMethodIsImplemented()
{
    const QSet<QString> effects {"read", "add", "change", "delete", "restore"};
    for (const ApiMethod& method : ApiCatalog::instance().methods()) {
        QVERIFY2(effects.contains(method.effect), qPrintable(method.name));
        QVERIFY(!method.description.isEmpty());
        // Every method answers in its own way; none falls through to app.info.
        if (method.name != "app.info")
            QVERIFY2(!call(method.name).value.contains("time_zone"), qPrintable(method.name));
    }
    QCOMPARE(codeOf(call("projects.drop", "{}")), "unknown-method");
}

void ApiTest::argumentsAreValidated()
{
    const auto field = [](const ApiResult& r) { return r.error.details.value("field").toString(); };
    ApiResult r = call("items.create", R"({"project":"p1"})");
    QCOMPARE(codeOf(r), "validation-failed"); QCOMPARE(field(r), "name");
    r = call("items.create", R"({"project":"p1","name":"x","due":"2027-01-01"})");
    QCOMPARE(codeOf(r), "validation-failed"); QCOMPARE(field(r), "due");
    r = call("items.create", R"({"project":"p1","name":"x","date_due":"2027-02-30"})");
    QCOMPARE(codeOf(r), "validation-failed"); QCOMPARE(field(r), "date_due");
    r = call("items.create", R"({"project":"p1","name":"x","priority":"Urgent"})");
    QCOMPARE(codeOf(r), "validation-failed"); QCOMPARE(field(r), "priority");
    r = call("items.create", R"({"project":"p1","name":5})");
    QCOMPARE(codeOf(r), "validation-failed");
    r = call("items.create", R"({"project":"p1","name":"   "})");
    QCOMPARE(codeOf(r), "validation-failed");
    r = call("projects.list", R"({"limit":101})");
    QCOMPARE(codeOf(r), "validation-failed"); QCOMPARE(field(r), "limit");
    r = call("projects.list", R"({"cursor":"junk"})");
    QCOMPARE(codeOf(r), "validation-failed"); QCOMPARE(field(r), "cursor");
    r = call("items.get", R"({"project":"p1"})");
    QCOMPARE(codeOf(r), "validation-failed"); QCOMPARE(field(r), "number");
    r = call("items.update", R"({"id":"i1","revision":"x","changes":{}})");
    QCOMPARE(codeOf(r), "validation-failed");
}

// ── Reading ──────────────────────────────────────────────────────────────────

void ApiTest::readsProjectsNotesItemsContacts()
{
    const QJsonObject info = call("app.info", "{}").value;
    QCOMPARE(info.value("project_manager").toObject().value("name").toString(), "Pat Manager");
    QCOMPARE(info.value("managing_company").toObject().value("name").toString(), "Acme");
    QCOMPARE(info.value("today").toString(), QDate::currentDate().toString(Qt::ISODate));

    QCOMPARE(call("projects.list", "{}").value.value("projects").toArray().size(), 1);
    QCOMPARE(call("projects.list", R"({"status":"all"})").value.value("projects").toArray().size(), 2);
    QCOMPARE(call("projects.list", R"({"status":"all","text":"upgrade"})").value.value("projects").toArray().size(), 1);
    QCOMPARE(call("projects.list", R"({"status":"all","company":"Acme"})").value.value("projects").toArray().size(), 1);

    const ApiResult r = call("projects.get", R"({"project":"P-100"})");
    OK(r);
    const QJsonObject project = r.value.value("project").toObject();
    QCOMPARE(project.value("number").toString(), "P-100");
    QCOMPARE(project.value("budget").toDouble(), 1000.0);
    QCOMPARE(project.value("company").toObject().value("name").toString(), "O'Brien Controls");
    QVERIFY(!project.value("revision").toString().isEmpty());
    QCOMPARE(r.value.value("team").toArray().size(), 3);
    QCOMPARE(r.value.value("locations").toArray().size(), 1);
    QCOMPARE(r.value.value("status_report_items").toArray().size(), 1);
    QCOMPARE(r.value.value("email_audiences").toArray().size(), 1);
    QCOMPARE(r.value.value("open_items").toArray().size(), 2);
    const QJsonArray recent = r.value.value("recent_notes").toArray();
    QCOMPARE(recent.size(), 2);
    QCOMPARE(recent.at(0).toObject().value("title").toString(), "Private");   // newest first
    QVERIFY(recent.at(0).toObject().value("internal").toBool());             // shown, and marked
    QVERIFY(!recent.at(0).toObject().contains("body"));
    QVERIFY(!recent.at(0).toObject().contains("revision"));

    const QJsonObject n = call("notes.get", R"({"id":"n1"})").value;
    QCOMPARE(n.value("note").toObject().value("body").toString(), "We **agreed** on the [scope](https://example.com).");
    QCOMPARE(n.value("note").toObject().value("project").toObject().value("name").toString(), "Plant Upgrade");
    QCOMPARE(n.value("attendees").toArray().size(), 2);
    QCOMPARE(n.value("action_items").toArray().size(), 1);

    const QString day = QDateTime::fromSecsSinceEpoch(1760000000).date().toString(Qt::ISODate);
    QCOMPARE(call("notes.list", {{"project", "p1"}, {"from", day}, {"to", day}}).value.value("notes").toArray().size(), 1);

    QCOMPARE(call("items.list", R"({"status":["New","Assigned"]})").value.value("items").toArray().size(), 2);
    QCOMPARE(call("items.list", R"({"assigned_to":"Dana Smith"})").value.value("items").toArray().size(), 1);
    QCOMPARE(call("items.list", R"({"due_before":"2030-01-01"})").value.value("items").toArray().size(), 1);
    QCOMPARE(call("items.list", R"({"type":"Action"})").value.value("items").toArray().size(), 1);
    QCOMPARE(call("items.list", R"({"text":"two inch"})").value.value("items").toArray().size(), 1);
    const QJsonObject valves = call("items.get", R"({"project":"P-100","number":"1"})").value;
    QCOMPARE(valves.value("item").toObject().value("id").toString(), "i1");
    QVERIFY(valves.value("item").toObject().value("overdue").toBool());
    QCOMPARE(valves.value("comments").toArray().at(0).toObject().value("comment").toString(), "Quoted");
    QCOMPARE(codeOf(call("items.get", R"({"id":"gone"})")), "not-found");

    QCOMPARE(call("contacts.list", R"({"text":"example.com"})").value.value("contacts").toArray().size(), 2);
    QCOMPARE(call("contacts.list", R"({"project":"P-100"})").value.value("contacts").toArray().size(), 3);
    QCOMPARE(call("contacts.list", R"({"project":"P-200"})").value.value("contacts").toArray().size(), 0);
    QCOMPARE(call("contacts.list", R"({"company":"O'Brien Controls"})").value.value("contacts").toArray().size(), 2);
    const QJsonObject dana = call("contacts.get", R"({"contact":"dana smith"})").value;
    QCOMPARE(dana.value("projects").toArray().at(0).toObject().value("role").toString(), "Engineer");
    QCOMPARE(call("companies.list", R"({"text":"o'b"})").value.value("companies").toArray().size(), 1);
}

void ApiTest::referencesResolveOrListCandidates()
{
    const ApiResult several = call("contacts.get", R"({"contact":"Dan"})");
    QCOMPARE(codeOf(several), "ambiguous");
    QCOMPARE(several.error.details.value("candidates").toArray().size(), 2);
    const ApiResult one = call("contacts.get", R"({"contact":"Dana"})");   // close, but never guessed
    QCOMPARE(codeOf(one), "ambiguous");
    QCOMPARE(one.error.details.value("candidates").toArray().size(), 1);
    QCOMPARE(codeOf(call("contacts.get", R"({"contact":"Nobody"})")), "not-found");
    QCOMPARE(codeOf(call("contacts.get", R"({"contact":"100%"})")), "not-found");
    const ApiResult item = call("items.create", R"({"project":"p1","name":"x","assigned_to":"Dan"})");
    QCOMPARE(codeOf(item), "ambiguous");
    QCOMPARE(item.error.details.value("field").toString(), "assigned_to");
}

void ApiTest::listsPageThroughEverything()
{
    for (int i = 0; i < 12; ++i)
        OK(call("items.create", {{"project", "p1"}, {"name", QStringLiteral("Item %1").arg(i)}}));
    QStringList seen;
    QJsonObject params {{"limit", 4}};
    int pages = 0;
    for (;;) {
        const ApiResult r = call("items.list", params);
        OK(r);
        ++pages;
        for (const QJsonValue& v : r.value.value("items").toArray())
            seen.append(v.toObject().value("id").toString());
        if (!r.value.contains("next_cursor"))
            break;
        params.insert("cursor", r.value.value("next_cursor"));
    }
    QCOMPARE(pages, 4);
    QCOMPARE(seen.size(), 15);
    QCOMPARE(QSet<QString>(seen.cbegin(), seen.cend()).size(), 15);
}

void ApiTest::searchFindsTextNotMarkup()
{
    const QJsonArray scope = call("search", R"({"text":"scope"})").value.value("results").toArray();
    QCOMPARE(scope.size(), 1);
    QCOMPARE(scope.at(0).toObject().value("id").toString(), "n1");
    QCOMPARE(scope.at(0).toObject().value("snippet").toString(), "We agreed on the scope.");
    QCOMPARE(call("search", R"({"text":"href"})").value.value("results").toArray().size(), 0);
    QCOMPARE(call("search", R"({"text":"%"})").value.value("results").toArray().size(), 0);
    const QJsonArray margin = call("search", R"({"text":"margin"})").value.value("results").toArray();
    QVERIFY(margin.at(0).toObject().value("internal").toBool());
    // Every hit has a usable ID, also where the view leaves its key column empty.
    const QJsonArray mail = call("search", R"({"text":"dana@","entities":["contacts"]})").value.value("results").toArray();
    QCOMPARE(mail.at(0).toObject().value("id").toString(), "dana");

    QStringList seen;
    QJsonObject params {{"text", "a"}, {"limit", 3}};
    for (;;) {
        const ApiResult r = call("search", params);
        OK(r);
        for (const QJsonValue& v : r.value.value("results").toArray())
            seen.append(QString::fromUtf8(QJsonDocument(v.toObject()).toJson()));
        if (!r.value.contains("next_cursor"))
            break;
        params.insert("cursor", r.value.value("next_cursor"));
    }
    params = {{"text", "a"}, {"limit", 100}};
    QCOMPARE(seen.size(), call("search", params).value.value("results").toArray().size());
}

void ApiTest::longNotesContinue()
{
    QString body;
    for (int i = 0; body.size() < 120000; ++i)
        body += QStringLiteral("Paragraph %1 of a long note.\n\n").arg(i);
    const ApiResult created = call("notes.create", {{"project", "p1"}, {"title", "Long"}, {"body", body}});
    OK(created);
    const QString id = created.value.value("note").toObject().value("id").toString();
    QString read;
    QJsonObject params {{"id", id}};
    int parts = 0;
    for (;;) {
        const ApiResult r = call("notes.get", params);
        OK(r);
        ++parts;
        read += r.value.value("note").toObject().value("body").toString();
        if (!r.value.value("truncated").toBool())
            break;
        params.insert("offset", r.value.value("next_offset"));
    }
    QCOMPARE(parts, 3);
    QCOMPARE(read.count(QStringLiteral("Paragraph")), body.count(QStringLiteral("Paragraph")));
}

// ── Adding and changing ──────────────────────────────────────────────────────

void ApiTest::createsNoteWithDefaultsAndAttendees()
{
    const ApiResult r = call("notes.create", R"({"project":"P-200","title":"Review","body":"# Agenda\n\n- one\n- two","attendees":["Dana Smith","Pat Manager","dana"]})");
    OK(r);
    QCOMPARE(r.value.value("duplicate").toBool(), false);
    const QJsonObject n = r.value.value("note").toObject();
    QCOMPARE(n.value("date").toString(), QDate::currentDate().toString(Qt::ISODate));
    QCOMPARE(n.value("internal").toBool(), false);
    QCOMPARE(n.value("revision"), r.value.value("revision"));
    QVERIFY(n.value("body").toString().startsWith("# Agenda"));
    const QString id = n.value("id").toString();
    // Two named (one twice); the project manager is not listed a second time,
    // and joins the project team as when the app creates a note.
    QCOMPARE(call("notes.get", {{"id", id}}).value.value("attendees").toArray().size(), 2);
    QCOMPARE(sql("SELECT count(*) FROM project_people WHERE project_id = 'p2' AND people_id = 'pm' AND deleted = 0").toInt(), 1);
}

void ApiTest::appendKeepsFormattingAndRejectsStaleRevision()
{
    const QString before = note("n1").value("revision").toString();
    const ApiResult r = call("notes.append", {{"id", "n1"}, {"revision", before}, {"body", "Follow **up**\n\n- call Dana"}});
    OK(r);
    const QString stored = sql("SELECT note FROM project_notes WHERE id = 'n1'").toString();
    QVERIFY(stored.contains("href=\"https://example.com\""));
    QVERIFY(stored.indexOf("agreed") < stored.indexOf("Follow"));
    const QString body = r.value.value("note").toObject().value("body").toString();
    QVERIFY2(body.contains("We **agreed** on the [scope](https://example.com)."), qPrintable(body));
    QVERIFY2(body.contains("Follow **up**") && body.contains("- call Dana"), qPrintable(body));

    const ApiResult stale = call("notes.append", {{"id", "n1"}, {"revision", before}, {"body", "again"}});
    QCOMPARE(codeOf(stale), "conflict");
    QCOMPARE(stale.error.details.value("current").toObject().value("revision"), r.value.value("revision"));
    QCOMPARE(sql("SELECT note FROM project_notes WHERE id = 'n1'").toString(), stored);

    // A note that ends in a list, and one that is empty.
    OK(call("notes.append", {{"id", "n1"}, {"revision", r.value.value("revision")}, {"body", "Plain ending"}}));
    QVERIFY(note("n1").value("body").toString().endsWith("Plain ending"));
    QVERIFY(!note("n1").value("body").toString().contains("- Plain ending"));
    sql("UPDATE project_notes SET note = NULL WHERE id = 'n2'");
    OK(call("notes.append", {{"id", "n2"}, {"revision", note("n2").value("revision")}, {"body", "First"}}));
    QCOMPARE(note("n2").value("body").toString(), "First");
}

void ApiTest::markdownCannotLoadAnything()
{
    const QString html = RichText::fromMarkdown(QStringLiteral(
        "Hi ![x](http://evil.example/?q=secret) <img src=\"http://evil.example/2\">\n\n[file](file:///etc/passwd) [js](javascript:alert) [ok](https://good.example)\n\n![r][ref]\n\n[ref]: http://evil.example/3"));
    QVERIFY2(!html.contains("<img"), qPrintable(html));
    QVERIFY(!html.contains("href=\"file:"));
    QVERIFY(!html.contains("href=\"javascript:"));
    QVERIFY(html.contains("href=\"https://good.example\""));
    QCOMPARE(RichText::toMarkdown("<p>A <img src=\"x.png\"/> B</p>"), "A [image] B");
    const QString nested = RichText::toMarkdown(RichText::fromMarkdown("1. one\n   - inner\n2. two"));
    QVERIFY2(nested.contains("one") && nested.contains("- inner") && nested.contains("two"), qPrintable(nested));
    QVERIFY(nested.indexOf("- inner") > nested.lastIndexOf('\n', nested.indexOf("- inner")) + 1);   // still indented
    const QString table = RichText::toMarkdown("<table><tr><td>a</td><td>b</td></tr><tr><td>1</td><td>2</td></tr></table>");
    QVERIFY2(table.contains("|a") && table.contains("|1"), qPrintable(table));
}

void ApiTest::createsItemsWithDefaults()
{
    const ApiResult r = call("items.create", R"({"project":"P-100","name":"New valve","assigned_to":"Dana Smith","date_due":"2027-01-08"})");
    OK(r);
    const QJsonObject i = r.value.value("item").toObject();
    const QString today = QDate::currentDate().toString(Qt::ISODate);
    QCOMPARE(i.value("number").toString(), "0004");
    QCOMPARE(i.value("type").toString(), "Tracker");
    QCOMPARE(i.value("status").toString(), "Assigned");
    QCOMPARE(i.value("priority").toString(), "High");
    QCOMPARE(i.value("date_due").toString(), "2027-01-08");
    QCOMPARE(i.value("date_identified").toString(), today);
    QCOMPARE(i.value("last_update").toString(), today);
    QCOMPARE(i.value("identified_by").toObject().value("id").toString(), "pm");

    const QJsonObject action = call("items.create", R"({"note":"n1","name":"From meeting","internal":true})").value.value("item").toObject();
    QCOMPARE(action.value("type").toString(), "Action");
    QCOMPARE(action.value("number").toString(), "0005");
    QCOMPARE(action.value("status").toString(), "New");
    QCOMPARE(action.value("note").toObject().value("id").toString(), "n1");
    QCOMPARE(action.value("project").toObject().value("id").toString(), "p1");
    QVERIFY(action.value("internal").toBool());
    QCOMPARE(codeOf(call("items.create", R"({"note":"n1","project":"P-200","name":"x"})")), "validation-failed");
    QCOMPARE(codeOf(call("items.create", R"({"name":"x"})")), "validation-failed");

    // No project manager chosen, or one that was deleted.
    sql("UPDATE application_settings SET parameter_value = 'missing' WHERE id = 's1'");
    const ApiResult none = call("items.create", R"({"project":"p1","name":"No manager"})");
    OK(none);
    QVERIFY(none.value.value("item").toObject().value("identified_by").isNull());
    QCOMPARE(codeOf(call("items.comment", R"({"id":"i1","comment":"x"})")), "validation-failed");
}

void ApiTest::updatesItemsByTheAppsRules()
{
    const QString today = QDate::currentDate().toString(Qt::ISODate);
    ApiResult r = call("items.update", {{"id", "i2"}, {"revision", item("i2").value("revision")}, {"changes", QJsonObject{{"assigned_to", "Dana Smith"}}}});
    OK(r);
    QCOMPARE(r.value.value("item").toObject().value("status").toString(), "Assigned");
    QCOMPARE(r.value.value("item").toObject().value("last_update").toString(), today);
    r = call("items.update", {{"id", "i2"}, {"revision", r.value.value("revision")}, {"changes", QJsonObject{{"status", "Resolved"}}}});
    OK(r);
    QCOMPARE(r.value.value("item").toObject().value("date_resolved").toString(), today);
    r = call("items.update", {{"id", "i2"}, {"revision", r.value.value("revision")},
                              {"changes", QJsonObject{{"status", "Deferred"}, {"assigned_to", QJsonValue::Null}, {"description", "it's \"odd\""}}}});
    OK(r);
    const QJsonObject i = r.value.value("item").toObject();
    QCOMPARE(i.value("status").toString(), "Defered");   // the stored spelling
    QVERIFY(i.value("date_resolved").isNull());
    QVERIFY(i.value("assigned_to").isNull());
    QCOMPARE(i.value("description").toString(), "it's \"odd\"");
    QCOMPARE(i.value("name").toString(), "Send drawings");
    QCOMPARE(call("items.list", R"({"status":["Deferred"]})").value.value("items").toArray().size(), 1);

    const ApiResult taken = call("items.update", {{"id", "i2"}, {"revision", r.value.value("revision")}, {"changes", QJsonObject{{"name", "Order valves"}}}});
    QCOMPARE(codeOf(taken), "already-exists");
    QCOMPARE(taken.error.details.value("existing_id").toString(), "i1");
    // Its own name is not a clash.
    OK(call("items.update", {{"id", "i2"}, {"revision", r.value.value("revision")}, {"changes", QJsonObject{{"name", "Send drawings"}}}}));
}

void ApiTest::comments()
{
    const ApiResult r = call("items.comment", R"({"id":"i2","comment":"Sent today"})");
    OK(r);
    const QJsonObject c = r.value.value("comment").toObject();
    QCOMPARE(c.value("comment").toString(), "Sent today");
    QCOMPARE(c.value("updated_by").toObject().value("name").toString(), "Pat Manager");
    QCOMPARE(c.value("date").toString(), QDate::currentDate().toString(Qt::ISODate));
    QCOMPARE(codeOf(call("items.comment", R"({"id":"nope","comment":"x"})")), "not-found");
}

void ApiTest::contactsAreCreatedAndUpdated()
{
    const ApiResult r = call("contacts.create", R"({"name":" New Person ","email":"n@example.com","company":"O'Brien Controls"})");
    OK(r);
    const QJsonObject c = r.value.value("contact").toObject();
    QCOMPARE(c.value("name").toString(), "New Person");
    QCOMPARE(c.value("company").toObject().value("id").toString(), "c2");
    const ApiResult u = call("contacts.update", {{"id", c.value("id")}, {"revision", r.value.value("revision")},
                                                 {"changes", QJsonObject{{"role", "Buyer"}, {"company", QJsonValue::Null}}}});
    OK(u);
    QCOMPARE(u.value.value("contact").toObject().value("role").toString(), "Buyer");
    QVERIFY(u.value.value("contact").toObject().value("company").isNull());
    QCOMPARE(u.value.value("contact").toObject().value("email").toString(), "n@example.com");
    QCOMPARE(codeOf(call("contacts.update", {{"id", c.value("id")}, {"revision", r.value.value("revision")}, {"changes", QJsonObject{{"role", "x"}}}})), "conflict");
    QCOMPARE(codeOf(call("contacts.create", R"({"name":"Other","company":"Nowhere Inc"})")), "not-found");
}

void ApiTest::createsNeverOverwrite()
{
    const QString before = snapshot();
    ApiResult r = call("contacts.create", R"({"name":"dana SMITH","email":"new@example.com"})");
    QCOMPARE(codeOf(r), "already-exists");
    QCOMPARE(r.error.details.value("existing_id").toString(), "dana");
    r = call("items.create", R"({"project":"p1","name":"Order valves","description":"changed"})");
    QCOMPARE(codeOf(r), "already-exists");
    QCOMPARE(r.error.details.value("existing_id").toString(), "i1");
    QCOMPARE(snapshot(), before);
}

void ApiTest::repeatedCreatesReturnTheFirst()
{
    const QJsonObject params {{"project", "p1"}, {"title", "Same"}};
    const ApiResult first = call("notes.create", params);
    OK(first);
    m_now = m_now.addSecs(9 * 60);
    const ApiResult again = call("notes.create", params);
    OK(again);
    QVERIFY(again.value.value("duplicate").toBool());
    QVERIFY(again.changes.isEmpty());
    QCOMPARE(again.value.value("note").toObject().value("id"), first.value.value("note").toObject().value("id"));
    m_now = m_now.addSecs(2 * 60);
    const ApiResult later = call("notes.create", params);
    OK(later);
    QVERIFY(!later.value.value("duplicate").toBool());
    // A deleted one is not handed out again.
    const QString id = later.value.value("note").toObject().value("id").toString();
    OK(remove("project_notes", id, revisionOf("project_notes", id)));
    QVERIFY(!call("notes.create", params).value.value("duplicate").toBool());
}

void ApiTest::updatesNeverInsertAndQuotesAreSafe()
{
    const QString before = snapshot();
    for (const QString id : {QStringLiteral("missing"), QStringLiteral("I1"), QStringLiteral("P1"), QStringLiteral("FREE"), QStringLiteral("N1"), QStringLiteral("x' OR '1'='1"), QStringLiteral("i1'; DELETE FROM item_tracker; --")}) {
        const QJsonObject change {{"id", id}, {"revision", "r"}, {"changes", QJsonObject{{"name", "n"}}}};
        QCOMPARE(codeOf(call("items.update", change)), "not-found");
        QCOMPARE(codeOf(call("contacts.update", change)), "not-found");
        QCOMPARE(codeOf(call("notes.append", {{"id", id}, {"revision", "r"}, {"body", "b"}})), "not-found");
        QCOMPARE(codeOf(call("records.delete", {{"entity", "projects"}, {"id", id}, {"revision", "r"}})), "not-found");
        QCOMPARE(codeOf(call("records.restore", {{"deletion_id", id}})), "not-found");
        QCOMPARE(codeOf(call("projects.get", {{"project", id}})), "not-found");
        QCOMPARE(codeOf(call("items.create", {{"note", id}, {"name", "n"}})), "not-found");
    }
    QCOMPARE(snapshot(), before);
    // A record whose own ID has a quote can be read, changed, deleted and restored.
    sql("INSERT INTO people(id, name) VALUES ('q''1', 'Quote Id')");
    OK(call("contacts.update", {{"id", "q'1"}, {"revision", contact("q'1").value("revision")}, {"changes", QJsonObject{{"role", "it's"}}}}));
    QCOMPARE(contact("q'1").value("role").toString(), "it's");
    const ApiResult r = remove("contacts", "q'1", contact("q'1").value("revision").toString());
    OK(r);
    OK(call("records.restore", {{"deletion_id", r.value.value("deletion_id")}}));
    QCOMPARE(contact("q'1").value("role").toString(), "it's");
}

void ApiTest::failedWritesLeaveNothing()
{
    const QString before = snapshot();
    // The note would be written before the bad attendee was noticed, if the
    // whole call were not one transaction.
    QCOMPARE(codeOf(call("notes.create", R"({"project":"p1","title":"T","attendees":["Dana Smith","Nobody Here"]})")), "not-found");
    sql("CREATE TRIGGER refuse BEFORE INSERT ON meeting_attendees BEGIN SELECT RAISE(ABORT, 'refused'); END");
    QCOMPARE(codeOf(call("notes.create", R"({"project":"p1","title":"T","attendees":["Dana Smith"]})")), "failed");
    QCOMPARE(snapshot(), before);
    QVERIFY(call("notes.create", R"({"project":"p1","title":"T","attendees":["Dana Smith"]})").changes.isEmpty());
}

// ── Deleting and restoring ───────────────────────────────────────────────────

void ApiTest::deletesAskBeforeCascading()
{
    const QString before = snapshot();
    const QString revision = revisionOf("projects", "p1");
    const ApiResult ask = call("records.delete", {{"entity", "projects"}, {"id", "p1"}, {"revision", revision}});
    QCOMPARE(codeOf(ask), "confirmation-required");
    QCOMPARE(snapshot(), before);
    QVERIFY(ask.changes.isEmpty());
    const int count = ask.error.details.value("expected_count").toInt();
    const QJsonObject affected = ask.error.details.value("affected").toObject();
    QCOMPARE(affected.value("project_notes").toInt(), 2);
    QCOMPARE(affected.value("item_tracker").toInt(), 3);
    QCOMPARE(affected.value("item_tracker_updates").toInt(), 1);
    QCOMPARE(affected.value("project_team").toInt(), 3);
    int total = 0;
    for (const QJsonValue& v : affected) total += v.toInt();
    QCOMPARE(total, count);
    // Something was added since: ask again.
    OK(call("items.create", R"({"project":"p1","name":"One more"})"));
    const ApiResult changed = call("records.delete", {{"entity", "projects"}, {"id", "p1"}, {"revision", revision}, {"expected_count", count}});
    QCOMPARE(codeOf(changed), "confirmation-required");
    QCOMPARE(changed.error.details.value("expected_count").toInt(), count + 1);
    QCOMPARE(codeOf(call("records.delete", {{"entity", "projects"}, {"id", "p1"}, {"revision", "stale"}, {"expected_count", count + 1}})), "conflict");
}

void ApiTest::deletesAreBlockedByReferences()
{
    const QString before = snapshot();
    const ApiResult company = remove("companies", "c2", revisionOf("companies", "c2"));
    QCOMPARE(codeOf(company), "reference-blocked");
    QCOMPARE(company.error.details.value("blocking").toObject().value("contacts").toInt(), 2);
    QCOMPARE(company.error.details.value("blocking").toObject().value("projects").toInt(), 1);
    QCOMPARE(codeOf(remove("contacts", "dana", revisionOf("contacts", "dana"))), "reference-blocked");
    QCOMPARE(snapshot(), before);
}

void ApiTest::everyKindOfRecordCanBeDeletedAndRestored_data()
{
    QTest::addColumn<QString>("id");
    const QHash<QString, QString> ids {
        {"companies", "c3"}, {"contacts", "dan"}, {"projects", "p1"}, {"project_team", "t3"}, {"project_locations", "l1"},
        {"project_notes", "n1"}, {"meeting_attendees", "a2"}, {"item_tracker", "i1"}, {"item_tracker_updates", "u1"},
        {"status_report_items", "r1"}, {"project_email_audiences", "e1"}};
    for (const QString& entity : PN::Plugins::PublishedSchema::instance().entities())
        QTest::newRow(qPrintable(entity)) << ids.value(entity);
}

void ApiTest::everyKindOfRecordCanBeDeletedAndRestored()
{
    QFETCH(QString, id);
    const QString entity = QString::fromLatin1(QTest::currentDataTag());
    const QString table = PN::Plugins::PublishedSchema::instance().storedTable(entity);
    const QString before = snapshot();
    const QString revision = revisionOf(entity, id);
    QVERIFY(!revision.isEmpty());
    const ApiResult r = remove(entity, id, revision);
    OK(r);
    QCOMPARE(sql(QStringLiteral("SELECT deleted FROM %1 WHERE id = '%2'").arg(table, id)).toInt(), 1);
    const QJsonObject listed = call("deletions.list", {{"entity", entity}}).value.value("deletions").toArray().at(0).toObject();
    QCOMPARE(listed.value("deletion_id"), r.value.value("deletion_id"));
    QCOMPARE(listed.value("client").toString(), "test");
    QVERIFY(!listed.value("name").toString().isEmpty());

    const ApiResult restored = call("records.restore", {{"deletion_id", r.value.value("deletion_id")}});
    OK(restored);
    QCOMPARE(restored.value.value("entity").toString(), entity);
    QCOMPARE(restored.value.value("id").toString(), id);
    QCOMPARE(restored.value.value("restored"), r.value.value("affected"));
    QCOMPARE(snapshot(), before);   // including the project's primary folder
    QCOMPARE(revisionOf(entity, id), revision);
    QCOMPARE(codeOf(call("records.restore", {{"deletion_id", r.value.value("deletion_id")}})), "not-found");
    QCOMPARE(call("deletions.list", "{}").value.value("deletions").toArray().size(), 0);
    // Cloud sync sees restored rows as changed.
    sql(QStringLiteral("UPDATE %1 SET syncdate = 5 WHERE id = '%2'").arg(table, id));
}

void ApiTest::restoreReturnsExactlyWhatWasDeleted()
{
    // An item deleted on its own stays deleted when its project comes back.
    OK(remove("item_tracker", "i3", revisionOf("item_tracker", "i3")));
    const QString before = snapshot();
    const ApiResult project = remove("projects", "p1", revisionOf("projects", "p1"));
    OK(project);
    sql("UPDATE projects SET syncdate = 5 WHERE id = 'p1'");
    OK(call("records.restore", {{"deletion_id", project.value.value("deletion_id")}}));
    QCOMPARE(snapshot(), before);
    QVERIFY(sql("SELECT syncdate FROM projects WHERE id = 'p1'").isNull());   // queued for sync again
    QCOMPARE(codeOf(call("items.get", R"({"id":"i3"})")), "not-found");
    QCOMPARE(codeOf(call("items.get", R"({"id":"gone"})")), "not-found");
}

void ApiTest::restoreRenumbersItems()
{
    const ApiResult r = remove("item_tracker", "i3", revisionOf("item_tracker", "i3"));
    OK(r);
    QCOMPARE(call("items.create", R"({"project":"p1","name":"Takes the number"})").value.value("item").toObject().value("number").toString(), "0003");
    const ApiResult restored = call("records.restore", {{"deletion_id", r.value.value("deletion_id")}});
    OK(restored);
    const QJsonObject change = restored.value.value("renumbered_items").toArray().at(0).toObject();
    QCOMPARE(change.value("old_number").toString(), "0003");
    QCOMPARE(change.value("new_number").toString(), "0004");
    QCOMPARE(item("i3").value("number").toString(), "0004");
}

void ApiTest::restoreRefusesConflicts()
{
    const ApiResult r = remove("contacts", "dan", revisionOf("contacts", "dan"));
    OK(r);
    OK(call("contacts.create", R"({"name":"Dan Jones"})"));
    const QString before = snapshot();
    QCOMPARE(codeOf(call("records.restore", {{"deletion_id", r.value.value("deletion_id")}})), "already-exists");
    QCOMPARE(snapshot(), before);
    QCOMPARE(call("deletions.list", "{}").value.value("deletions").toArray().size(), 1);   // still there to try later
}

void ApiTest::restoreNeedsItsParent()
{
    const ApiResult comment = remove("item_tracker_updates", "u1", revisionOf("item_tracker_updates", "u1"));
    OK(comment);
    const ApiResult item = remove("item_tracker", "i1", revisionOf("item_tracker", "i1"));
    OK(item);
    const QJsonObject restoreComment {{"deletion_id", comment.value.value("deletion_id")}};
    const ApiResult early = call("records.restore", restoreComment);
    QCOMPARE(codeOf(early), "cannot-restore");
    QCOMPARE(early.error.details.value("needs").toObject().value("id").toString(), "i1");
    OK(call("records.restore", {{"deletion_id", item.value.value("deletion_id")}}));
    OK(call("records.restore", restoreComment));

    // A reference that was broken before the delete does not block the restore.
    sql("UPDATE item_tracker SET identified_by = 'nobody' WHERE id = 'i2'");
    const ApiResult odd = remove("item_tracker", "i2", revisionOf("item_tracker", "i2"));
    OK(odd);
    OK(call("records.restore", {{"deletion_id", odd.value.value("deletion_id")}}));
}

void ApiTest::deletionsExpire()
{
    const ApiResult r = remove("contacts", "dan", revisionOf("contacts", "dan"));
    OK(r);
    m_now = m_now.addDays(91);
    QCOMPARE(call("deletions.list", "{}").value.value("deletions").toArray().size(), 0);
    QCOMPARE(codeOf(call("records.restore", {{"deletion_id", r.value.value("deletion_id")}})), "not-found");
    OK(remove("companies", "c3", revisionOf("companies", "c3")));
    QCOMPARE(sql("SELECT count(*) FROM api_deletions").toInt(), 1);
}

void ApiTest::changesAreReported()
{
    const ApiResult r = remove("project_notes", "n1", revisionOf("project_notes", "n1"));
    OK(r);
    QSet<QString> rows;
    for (const QVariant& c : r.changes) {
        QCOMPARE(c.toMap().value("operation").toInt(), int(KeyColumnChange::Delete));
        rows.insert(c.toMap().value("table").toString() + '/' + c.toMap().value("key").toString());
    }
    QCOMPARE(rows, (QSet<QString>{"project_notes/n1", "item_tracker/i2", "meeting_attendees/a1", "meeting_attendees/a2"}));
    const ApiResult back = call("records.restore", {{"deletion_id", r.value.value("deletion_id")}});
    QCOMPARE(back.changes.size(), 4);
    QVERIFY(call("projects.list", "{}").changes.isEmpty());
}

void ApiTest::importedKeysAreEscaped()
{
    // The shared import path, which plugins and XML import use too.
    DatabaseObjects dbo(nullptr);
    QVERIFY(dbo.openDatabase(m_path, QStringLiteral("import"), false));
    QDomDocument xml;
    QVERIFY(xml.setContent(QStringLiteral("<projectnotes><table name=\"people\"><row id=\"x' OR id='dana\">"
                                          "<column name=\"name\">Injected</column></row></table></projectnotes>")));
    dbo.importXMLDoc(xml);
    dbo.closeDatabase();
    QCOMPARE(contact("dana").value("name").toString(), "Dana Smith");
}

void ApiTest::lockedDatabaseIsBusy()
{
    {
        QSqlDatabase other = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("other"));
        other.setDatabaseName(m_path);
        QVERIFY(other.open());
        QVERIFY(QSqlQuery(other).exec("BEGIN IMMEDIATE"));
        const QString rev = contact("dan").value("revision").toString();
        QCOMPARE(codeOf(call("contacts.update", {{"id", "dan"}, {"revision", rev}, {"changes", QJsonObject{{"role", "x"}}}})), "busy");
        QVERIFY(db_rwlock.tryLockForWrite());   // released again
        db_rwlock.unlock();
        QVERIFY(QSqlQuery(other).exec("ROLLBACK"));
        OK(call("contacts.update", {{"id", "dan"}, {"revision", rev}, {"changes", QJsonObject{{"role", "x"}}}}));
    }
    QSqlDatabase::removeDatabase(QStringLiteral("other"));
}

// ── The socket ───────────────────────────────────────────────────────────────

namespace {

class Client {
public:
    explicit Client(const QString& name) { socket.connectToServer(name); connected = socket.waitForConnected(2000); }
    void sendRaw(const QByteArray& line) { socket.write(line + '\n'); socket.flush(); }
    QJsonObject read(int timeout = 5000)
    {
        QTRY_LOOP(timeout);
        const qsizetype end = buffer.indexOf('\n');
        if (end < 0) return {};
        const QByteArray line = buffer.left(end);
        buffer.remove(0, end + 1);
        return QJsonDocument::fromJson(line).object();
    }
    QJsonObject call(const QString& method, const QJsonObject& params = {}, int id = 1)
    {
        sendRaw(QJsonDocument(QJsonObject{{"jsonrpc", "2.0"}, {"id", id}, {"method", method}, {"params", params}}).toJson(QJsonDocument::Compact));
        return read();
    }
    bool hello() { return call("api.hello", {{"client", "tests"}, {"apiVersion", 1}}).contains("result"); }

    QLocalSocket socket;
    QByteArray buffer;
    bool connected = false;

private:
    // The server shares this thread, so waiting has to run the event loop.
    void QTRY_LOOP(int timeout)
    {
        QElapsedTimer timer;
        timer.start();
        while (!buffer.contains('\n') && timer.elapsed() < timeout) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            buffer += socket.readAll();
        }
    }
};

QString dataCode(const QJsonObject& reply) { return reply.value("error").toObject().value("data").toObject().value("code").toString(); }

} // namespace

ApiServer::Config ApiTest::serverConfig()
{
    return {m_path, m_dir.path(), {}, QStringLiteral("9.9.9"),
            QStringLiteral("pn-api-test-%1-%2").arg(QCoreApplication::applicationPid()).arg(m_run)};
}

void ApiTest::serverRequiresHello()
{
    ApiServer server;
    QString error;
    QVERIFY2(server.start(serverConfig(), &error), qPrintable(error));
    Client client(serverConfig().socketName);
    QVERIFY(client.connected);
    QCOMPARE(dataCode(client.call("app.info")), "hello-required");
    const QJsonObject newer = client.call("api.hello", {{"client", "tests"}, {"apiVersion", 2}});
    QCOMPARE(dataCode(newer), "unsupported-version");
    QCOMPARE(dataCode(client.call("api.hello", {{"client", "tests"}})), "validation-failed");
    QVERIFY(client.hello());
    QCOMPARE(client.call("app.info").value("result").toObject().value("app_version").toString(), "9.9.9");

    // A second server does not take over a live socket.
    ApiServer second;
    QVERIFY(!second.start(serverConfig(), &error));
    QVERIFY(client.call("app.info").contains("result"));
}

void ApiTest::serverSpeaksJsonRpc()
{
    ApiServer server;
    QString error;
    QVERIFY(server.start(serverConfig(), &error));
    Client client(serverConfig().socketName);
    const auto code = [&](const QByteArray& line) { client.sendRaw(line); return client.read().value("error").toObject().value("code").toInt(); };
    QCOMPARE(code("not json"), -32700);
    QCOMPARE(code("[]"), -32600);
    QCOMPARE(code(R"({"id":1,"method":"app.info"})"), -32600);
    QCOMPARE(code(R"({"jsonrpc":"2.0","id":1,"method":"app.info","params":[1]})"), -32600);
    QCOMPARE(code(R"({"jsonrpc":"2.0","id":1,"method":"nope"})"), -32601);
    QVERIFY(client.hello());
    client.sendRaw(R"({"jsonrpc":"2.0","method":"app.info"})");   // a notification gets no reply
    client.sendRaw(R"({"jsonrpc":"2.0","id":"text-id","method":"app.info"})");
    QCOMPARE(client.read().value("id").toString(), "text-id");
    // Several requests in one write, answered in order, and one in pieces.
    client.sendRaw(R"({"jsonrpc":"2.0","id":1,"method":"app.info"})" "\n" R"({"jsonrpc":"2.0","id":2,"method":"projects.list"})");
    QCOMPARE(client.read().value("id").toInt(), 1);
    QCOMPARE(client.read().value("id").toInt(), 2);
    client.socket.write(R"({"jsonrpc":"2.0","id":3,)");
    client.socket.flush();
    QTest::qWait(30);
    client.sendRaw(R"("method":"app.info"})");
    QCOMPARE(client.read().value("id").toInt(), 3);
    const QJsonObject failure = client.call("items.get", {{"id", "nope"}});
    QCOMPARE(failure.value("error").toObject().value("code").toInt(), -32000);
    QCOMPARE(dataCode(failure), "not-found");
}

void ApiTest::serverLimits()
{
    ApiServer server;
    QString error;
    QVERIFY(server.start(serverConfig(), &error));
    {
        Client client(serverConfig().socketName);
        QVERIFY(client.hello());
        QByteArray burst;
        for (int i = 0; i < 12; ++i)
            burst += QStringLiteral(R"({"jsonrpc":"2.0","id":%1,"method":"projects.list"})").arg(i).toUtf8() + '\n';
        client.socket.write(burst);
        client.socket.flush();
        int busy = 0, answered = 0;
        for (int i = 0; i < 12; ++i) {
            const QJsonObject reply = client.read();
            if (dataCode(reply) == "busy") ++busy;
            else if (reply.contains("result")) ++answered;
        }
        QCOMPARE(busy + answered, 12);
        QVERIFY(answered >= ApiServer::kMaxQueued);
        QVERIFY(busy > 0);
        QVERIFY(client.call("app.info").contains("result"));

        client.socket.write(QByteArray(ApiServer::kMaxRequestBytes + 10, 'x'));
        client.socket.flush();
        QCOMPARE(client.read().value("error").toObject().value("code").toInt(), -32600);
        QTRY_COMPARE(client.socket.state(), QLocalSocket::UnconnectedState);
    }
    QTest::qWait(50);
    std::vector<std::unique_ptr<Client>> clients;
    for (int i = 0; i < ApiServer::kMaxConnections; ++i) {
        clients.push_back(std::make_unique<Client>(serverConfig().socketName));
        QVERIFY(clients.back()->hello());
    }
    Client extra(serverConfig().socketName);
    QCOMPARE(dataCode(extra.read()), "busy");
    clients.pop_back();
    QTest::qWait(50);
    Client next(serverConfig().socketName);
    QVERIFY(next.hello());
}

void ApiTest::serverServesSeveralClients()
{
    ApiServer server;
    QString error;
    QVERIFY(server.start(serverConfig(), &error));
    Client a(serverConfig().socketName), b(serverConfig().socketName);
    QVERIFY(a.hello() && b.hello());
    const QJsonObject read = a.call("items.get", {{"id", "i1"}}).value("result").toObject().value("item").toObject();
    const QJsonObject change {{"id", "i1"}, {"revision", read.value("revision")}, {"changes", QJsonObject{{"priority", "Low"}}}};
    QVERIFY(b.call("items.update", change).contains("result"));
    QJsonObject second = change;
    second.insert("changes", QJsonObject{{"priority", "Medium"}});
    QCOMPARE(dataCode(a.call("items.update", second)), "conflict");
}

void ApiTest::serverStopsMidRequest()
{
    ApiServer server;
    QString error;
    QVERIFY(server.start(serverConfig(), &error));
    const QString endpoint = Endpoint::filePath(m_dir.path());
    QVERIFY(QFile::exists(endpoint));
    QCOMPARE(QFile::permissions(endpoint) & (QFile::ReadGroup | QFile::ReadOther), QFile::Permissions());
    QSignalSpy changes(&server, &ApiServer::rowsChanged);
    Client client(serverConfig().socketName);
    QVERIFY(client.hello());
    connect(&server, &ApiServer::aboutToWrite, this, [&] { QTimer::singleShot(0, &server, [&] { server.stop(); }); });
    const QJsonObject contactRecord = client.call("contacts.get", {{"contact", "dan"}}).value("result").toObject().value("contact").toObject();
    client.sendRaw(QJsonDocument(QJsonObject{{"jsonrpc", "2.0"}, {"id", 9}, {"method", "contacts.update"},
        {"params", QJsonObject{{"id", "dan"}, {"revision", contactRecord.value("revision")}, {"changes", QJsonObject{{"role", "Finished"}}}}}}).toJson(QJsonDocument::Compact));
    QTRY_VERIFY(!server.isListening());
    QTRY_COMPARE(client.socket.state(), QLocalSocket::UnconnectedState);
    QVERIFY(!QFile::exists(endpoint));
    // The write that had started finished, and the app still hears about it.
    QCOMPARE(sql("SELECT role FROM people WHERE id = 'dan'").toString(), "Finished");
    QTRY_COMPARE(changes.size(), 1);
    // It can start again, and on the standard socket too.
    ApiServer::Config standard = serverConfig();
    standard.socketName.clear();
    QVERIFY2(server.start(standard, &error), qPrintable(error));
    Client usual(server.fullServerName());
    QVERIFY(usual.hello());
    server.disconnect(this);
    QVERIFY2(server.start(serverConfig(), &error), qPrintable(error));
    Client again(serverConfig().socketName);
    QVERIFY(again.hello());
}

void ApiTest::serverReportsWrites()
{
    ApiServer server;
    QString error;
    QVERIFY(server.start(serverConfig(), &error));
    QSignalSpy about(&server, &ApiServer::aboutToWrite);
    QSignalSpy changes(&server, &ApiServer::rowsChanged);
    Client client(serverConfig().socketName);
    QVERIFY(client.hello());
    QVERIFY(client.call("projects.list").contains("result"));
    QCOMPARE(about.size(), 0);
    QVERIFY(client.call("items.comment", {{"id", "i1"}, {"comment", "Hi"}}).contains("result"));
    QCOMPARE(about.size(), 1);
    QCOMPARE(about.at(0).at(0).toString(), "item_tracker");
    QCOMPARE(about.at(0).at(1).toString(), "i1");
    QCOMPARE(changes.size(), 1);
    QCOMPARE(changes.at(0).at(0).toList().at(0).toMap().value("table").toString(), "item_tracker_updates");
}

void ApiTest::outsideClient()
{
    if (QStringLiteral(PN_PYTHON).isEmpty())
        QSKIP("Python 3 was not found.");
    ApiServer server;
    QString error;
    QVERIFY(server.start(serverConfig(), &error));
    QProcess process;
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(QStringLiteral(PN_PYTHON), {QStringLiteral(PN_API_CLIENT), m_dir.path()});
    QTRY_COMPARE_WITH_TIMEOUT(process.state(), QProcess::NotRunning, 20000);
    const QByteArray output = process.readAll();
    QVERIFY2(process.exitCode() == 0, output.constData());
}

int main(int argc, char* argv[])
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
    ApiTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_api.moc"
