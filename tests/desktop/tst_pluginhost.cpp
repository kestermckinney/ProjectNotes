// Copyright (C) 2026 Paul McKinney
// SPDX-License-Identifier: GPL-3.0-only

// Headless tests for the QJSEngine plugin host: manifest validation, the data
// API over a real (throwaway) database, permissions, menus, settings, timers,
// the watchdog, files/storage rules, change events, installing packages and
// approval. Plugins report results through ui.message, which the fake
// services record.

#include "ProjectNotesPlugins/PluginManifest.h"
#include "ProjectNotesPlugins/PluginRegistry.h"
#include "ProjectNotesPlugins/PluginRuntime.h"
#include "ProjectNotesPlugins/PluginServices.h"
#include "ProjectNotesPlugins/PublishedSchema.h"
#include "ProjectNotesIntegrations/ProjectFolderStore.h"

#include "databaseobjects.h"
#include "version.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QDomDocument>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSettings>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QUrlQuery>
#include <QtTest/QtTest>

#include <private/qzipreader_p.h>
#include <private/qzipwriter_p.h>

#include <functional>

using namespace PN::Plugins;

namespace {

class FakeServices final : public PluginServices {
public:
    struct Call { QString plugin; QString method; QVariantList args; };
    QList<Call> calls;
    QVariant nextConfirm = true;
    QHash<QString, QVariant> replies;       // canned replies by method
    QStringList capabilityList{QStringLiteral("email.compose")};
    // Answers a call itself when it returns true.
    std::function<bool(const QString& method, const QVariantList& args, const Reply& reply)> handler;

    void request(const PluginManifest& plugin, const QString& method, const QVariantList& args, Reply reply) override
    {
        calls.append({plugin.id, method, args});
        if (handler && handler(method, args, reply))
            return;
        if (replies.contains(method))
            reply(replies.value(method), {});
        else if (method == QLatin1String("ui.confirm"))
            reply(nextConfirm, {});
        else if (method == QLatin1String("secrets.get"))
            reply(QStringLiteral("s3cret"), {});
        else
            reply(QVariant::fromValue(nullptr), {});
    }
    QStringList capabilities() const override { return capabilityList; }

    // The JSON payload of the most recent ui.message from `plugin`.
    QJsonObject lastMessage(const QString& plugin) const
    {
        for (auto it = calls.crbegin(); it != calls.crend(); ++it)
            if (it->plugin == plugin && it->method == QLatin1String("ui.message"))
                return QJsonDocument::fromJson(it->args.value(0).toString().toUtf8()).object();
        return {};
    }
    int messageCount(const QString& plugin) const
    {
        int n = 0;
        for (const Call& c : calls)
            if (c.plugin == plugin && c.method == QLatin1String("ui.message"))
                ++n;
        return n;
    }
    // Arguments of the calls to `method` from `plugin`, oldest first.
    QList<QVariantList> argsOf(const QString& plugin, const QString& method) const
    {
        QList<QVariantList> out;
        for (const Call& c : calls)
            if (c.plugin == plugin && c.method == method)
                out.append(c.args);
        return out;
    }
};

// Answers projectFiles.* the way DesktopPluginServices does, with the real
// store over a local folder. `reportedKind` is what projectFiles.location()
// says the folder is, so a test can make a plugin treat it as a Microsoft
// Teams folder (reachable only through projectFiles) while it stays local.
// "teams-read-only" is a Teams folder Project Notes can't save into.
bool answerProjectFiles(PN::Comm::ProjectFolderStore& store, const QString& folderPath, const QString& reportedKind,
                        const QString& method, const QVariantList& args, const Reply& reply)
{
    if (!method.startsWith(QLatin1String("projectFiles.")))
        return false;
    const PN::Comm::ProjectFolder folder{PN::Comm::ProjectFolder::Kind::Local, folderPath};
    auto failed = [](const PN::Comm::ServiceError& error) { return PluginError::make(error.code, error.displayText); };
    auto location = [reply, failed](QString value, PN::Comm::ServiceError error) {
        if (!error.code.isEmpty()) reply({}, failed(error));
        else reply(value, {});
    };
    const QString path = args.value(1).toString();
    if (method == QLatin1String("projectFiles.location")) {
        const bool teams = reportedKind.startsWith(QLatin1String("teams"));
        reply(QVariantMap{{QStringLiteral("kind"), teams ? QStringLiteral("teams") : reportedKind},
                          {QStringLiteral("path"), teams
                               ? QStringLiteral("https://contoso.sharepoint.com/sites/P4000/Shared%20Documents/General")
                               : folderPath},
                          {QStringLiteral("writable"), reportedKind != QLatin1String("teams-read-only")}}, {});
    } else if (method == QLatin1String("projectFiles.list")) {
        store.list(folder, path, [reply, failed](QList<PN::Comm::ProjectFileEntry> entries, PN::Comm::ServiceError error) {
            if (!error.code.isEmpty()) { reply({}, failed(error)); return; }
            QVariantList out;
            for (const auto& entry : entries)
                out.append(QVariantMap{{QStringLiteral("name"), entry.name}, {QStringLiteral("isDir"), entry.isDir},
                                       {QStringLiteral("size"), entry.size}, {QStringLiteral("location"), entry.location}});
            reply(out, {});
        });
    } else if (method == QLatin1String("projectFiles.exists")) {
        store.exists(folder, path, [reply, failed](bool found, PN::Comm::ServiceError error) {
            if (!error.code.isEmpty()) reply({}, failed(error));
            else reply(found, {});
        });
    } else if (method == QLatin1String("projectFiles.mkdir")) {
        store.mkdir(folder, path, location);
    } else if (method == QLatin1String("projectFiles.readText")) {
        store.read(folder, path, [reply, failed](std::optional<QByteArray> bytes, PN::Comm::ServiceError error) {
            if (!error.code.isEmpty()) reply({}, failed(error));
            else reply(bytes ? QVariant(QString::fromUtf8(*bytes)) : QVariant::fromValue(nullptr), {});
        });
    } else if (method == QLatin1String("projectFiles.writeText")) {
        store.write(folder, path, args.value(2).toString().toUtf8(),
                    args.value(3).toMap().value(QStringLiteral("overwrite"), true).toBool(), location);
    } else if (method == QLatin1String("projectFiles.upload")) {
        QFile source(args.value(1).toString());
        if (!source.open(QIODevice::ReadOnly)) {
            reply({}, PluginError::make(QStringLiteral("io-error"), source.errorString()));
            return true;
        }
        store.write(folder, args.value(2).toString(), source.readAll(),
                    args.value(3).toMap().value(QStringLiteral("overwrite"), false).toBool(), location);
    } else if (method == QLatin1String("projectFiles.open")) {
        reply(QVariant(), {});
    } else {
        return false;
    }
    return true;
}

void writeFile(const QString& path, const QByteArray& content)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    file.write(content);
}

QByteArray manifest(const QString& id, const QStringList& permissions, const QString& extra = {})
{
    QStringList quoted;
    for (const QString& p : permissions)
        quoted.append(QLatin1Char('"') + p + QLatin1Char('"'));
    return QStringLiteral(R"({"id": "%1", "name": "%1", "version": "1.0.0", "apiVersion": 1,
        "description": "test", "main": "main.mjs", "permissions": [%2]%3})")
        .arg(id, quoted.join(QLatin1Char(',')), extra).toUtf8();
}

// A tiny HTTP/1.1 server for plugin tests: one request per connection.
class FakeHttpServer final : public QObject {
public:
    struct Request { QByteArray method; QString target; QByteArray body; QByteArray authorization; };
    using Handler = std::function<QPair<int, QByteArray>(const Request&)>;
    QList<Request> requests;

    explicit FakeHttpServer(Handler handler) : m_handler(std::move(handler))
    {
        QObject::connect(&m_server, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket* socket = m_server.nextPendingConnection()) {
                QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                QObject::connect(socket, &QTcpSocket::readyRead, this, [this, socket] { serve(socket); });
            }
        });
        m_server.listen(QHostAddress::LocalHost);
    }
    quint16 port() const { return m_server.serverPort(); }
    QString base() const { return QStringLiteral("http://127.0.0.1:%1").arg(port()); }

private:
    void serve(QTcpSocket* socket)
    {
        const QByteArray data = socket->peek(1 << 20);
        const int headEnd = data.indexOf("\r\n\r\n");
        if (headEnd < 0)
            return;
        const QByteArray head = data.left(headEnd);
        int length = 0;
        QByteArray authorization;
        for (const QByteArray& line : head.split('\n')) {
            const QByteArray l = line.trimmed();
            if (l.toLower().startsWith("content-length:"))
                length = l.mid(15).trimmed().toInt();
            if (l.toLower().startsWith("authorization:"))
                authorization = l.mid(14).trimmed();
        }
        if (data.size() < headEnd + 4 + length)
            return;
        socket->readAll();
        const QList<QByteArray> requestLine = head.left(head.indexOf("\r\n")).split(' ');
        Request request{requestLine.value(0), QUrl::fromPercentEncoding(requestLine.value(1)),
                        data.mid(headEnd + 4, length), authorization};
        requests.append(request);
        const auto [status, body] = m_handler(request);
        socket->write("HTTP/1.1 " + QByteArray::number(status) + " X\r\nContent-Type: application/json\r\nConnection: close\r\n"
                      "Content-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body);
        socket->disconnectFromHost();
    }

    QTcpServer m_server;
    Handler m_handler;
};

QByteArray fixture(const QString& name)
{
    QFile file(QStringLiteral(PN_TEST_FIXTURES) + QStringLiteral("/plugins/") + name);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

} // namespace

class PluginHostTest final : public QObject {
    Q_OBJECT
private slots:
    void initTestCase();
    void cleanupTestCase();

    void manifestValidation();
    void publishedSchemaMapping();
    void listUsesPublishedNames();
    void menuRecordContext();
    void queryWithIncludes();
    void whereOperators();
    void saveInsertsThenUpdates();
    void projectFolderReference();
    void saveRejections_data();
    void saveRejections();
    void transactions();
    void removeRules();
    void schemaDescribesEntity();
    void settingsAndStorage();
    void filesAndHttpPermissions();
    void browserSignIn();
    void timersAndCommonHelpers();
    void appInfoAndSecrets();
    void recordsUseNativeArrays();
    void dynamicMenus();
    void comObjects();
    void comWordConversion();
    void watchdogStopsRunawayCode();
    void exportXml();
    void changeEventsReachOtherPlugins();
    void userPluginNeedsApproval();
    void installPackage();
    void hotReload();
    void bundledPluginsRun();
    void ifsCloudPlugin();
    void ifsCloudSignIn();
    void ifsCloudDefaultShortcuts();
    void ifsCloudMovesShortcuts();
    void concurrentStartup();

private:
    QJsonObject run(const QString& menuId, const QString& entity = {}, const QString& key = {}, int timeoutMs = 10000);
    void startProbe();

    QTemporaryDir m_dir;
    QString m_database;
    QString m_pristine;
    QString m_bundled;
    QString m_user;
    FakeServices m_services;
    std::unique_ptr<PluginRegistry> m_registry;
};

void PluginHostTest::initTestCase()
{
    QStandardPaths::setTestModeEnabled(true);
    QVERIFY(m_dir.isValid());
    const QString empty = m_dir.filePath(QStringLiteral("empty.db"));
    QVERIFY(global_DBObjects.createDatabase(empty));
    m_database = m_dir.filePath(QStringLiteral("plugins.db"));
    QVERIFY(QFile::copy(empty, m_database));

    DatabaseObjects seed(nullptr);
    QVERIFY(seed.openDatabase(m_database, QStringLiteral("plugin-test-seed"), false));
    QFile importFile(QStringLiteral(PN_TEST_FIXTURES) + QStringLiteral("/recordtree/import.xml"));
    QVERIFY(importFile.open(QIODevice::ReadOnly));
    QDomDocument document;
    QVERIFY(document.setContent(importFile.readAll()));
    QVERIFY(seed.importXMLDoc(document));
    seed.closeDatabase();
    m_pristine = m_dir.filePath(QStringLiteral("pristine.db"));
    QVERIFY(QFile::copy(m_database, m_pristine));   // for tests that need the fixture unchanged

    m_bundled = m_dir.filePath(QStringLiteral("bundled"));
    m_user = m_dir.filePath(QStringLiteral("user"));
    QDir().mkpath(m_bundled);
    QDir().mkpath(m_user);

    QSettings(QStringLiteral("ProjectNotesPluginTest"), QStringLiteral("PluginState")).clear();
    QSettings(QStringLiteral("ProjectNotesPluginTest"), QStringLiteral("PluginSettings")).clear();

    writeFile(m_bundled + QStringLiteral("/probe/plugin.json"),
              manifest(QStringLiteral("probe"),
                       {QStringLiteral("data.read:companies,contacts,projects,project_team,item_tracker,item_tracker_updates,project_notes"),
                        QStringLiteral("data.write:companies,contacts,projects,item_tracker"), QStringLiteral("files"),
                        QStringLiteral("auth.browser"), QStringLiteral("com")},
                       QStringLiteral(R"(, "http": ["sso.example.test"], "com": ["Scripting.FileSystemObject", "Word.Application"],
                                       "contributes": {"menus": [{"id": "project", "title": "Probe", "context": "record",
                                       "entity": "projects", "include": ["project_team"]}]})")));
    writeFile(m_bundled + QStringLiteral("/probe/main.mjs"), fixture(QStringLiteral("probe.mjs")));

    m_registry = std::make_unique<PluginRegistry>(&m_services);
    m_registry->setPaths({m_bundled, m_user, m_dir.filePath(QStringLiteral("data")), m_dir.filePath(QStringLiteral("temp"))});
    m_registry->setDatabasePath(m_database);
    m_registry->setSettingsOrganization(QStringLiteral("ProjectNotesPluginTest"));
    m_registry->setAppVersion(QStringLiteral(APP_VERSION_STRING));
    m_registry->setWatchdogBudgetMs(1500);
    startProbe();
}

void PluginHostTest::startProbe()
{
    m_registry->loadAll();
    QTRY_VERIFY2_WITH_TIMEOUT(m_registry->isRunning(QStringLiteral("probe")),
                              qPrintable(m_registry->plugin(QStringLiteral("probe")).loadError + QStringLiteral(" | ")
                                         + m_registry->plugin(QStringLiteral("probe")).lastError), 10000);
}

void PluginHostTest::cleanupTestCase()
{
    m_registry.reset();
}

QJsonObject PluginHostTest::run(const QString& menuId, const QString& entity, const QString& key, int timeoutMs)
{
    const int before = m_services.messageCount(QStringLiteral("probe"));
    m_registry->runMenu(QStringLiteral("probe"), menuId, entity, key);
    QElapsedTimer timer;
    timer.start();
    while (m_services.messageCount(QStringLiteral("probe")) == before && timer.elapsed() < timeoutMs)
        QTest::qWait(10);
    const QJsonObject message = m_services.lastMessage(QStringLiteral("probe"));
    if (m_services.messageCount(QStringLiteral("probe")) == before)
        return {};
    return message;
}

void PluginHostTest::manifestValidation()
{
    auto check = [this](const QByteArray& json, bool expectOk, const QString& expectIn = {}) {
        const QString folder = m_dir.filePath(QStringLiteral("manifest-%1").arg(QRandomGenerator::global()->generate()));
        writeFile(folder + QStringLiteral("/plugin.json"), json);
        writeFile(folder + QStringLiteral("/main.mjs"), "export function onStart() {}");
        PluginManifest m;
        QString error;
        const bool ok = PluginManifest::load(folder, &m, &error);
        QVERIFY2(ok == expectOk, qPrintable(error));
        if (!expectIn.isEmpty())
            QVERIFY2(error.contains(expectIn), qPrintable(error));
    };
    check(manifest(QStringLiteral("good.plugin"), {QStringLiteral("data.read:contacts")}), true);
    check(manifest(QStringLiteral("bad id!"), {}), false, QStringLiteral("id"));
    check(manifest(QStringLiteral("stored"), {QStringLiteral("data.read:people")}), false, QStringLiteral("contacts"));
    check(manifest(QStringLiteral("menu"), {}, QStringLiteral(R"(, "contributes": {"menus": [{"id": "m", "title": "M", "context": "record", "entity": "clients"}]})")),
          false, QStringLiteral("companies"));
    check(QByteArray(R"({"id": "v2", "name": "v2", "apiVersion": 2, "main": "main.mjs"})"), false, QStringLiteral("apiVersion"));

    PluginManifest m;
    QString error;
    const QString folder = m_dir.filePath(QStringLiteral("perm-check"));
    writeFile(folder + QStringLiteral("/plugin.json"),
              manifest(QStringLiteral("perm.check"), {QStringLiteral("data.read:contacts"), QStringLiteral("data.write:companies"), QStringLiteral("com")},
                       QStringLiteral(R"(, "http": ["*.ifs.cloud"], "com": ["Word.Application", "winmgmts:"])")));
    writeFile(folder + QStringLiteral("/main.mjs"), "");
    QVERIFY(PluginManifest::load(folder, &m, &error));
    QVERIFY(m.canRead(QStringLiteral("contacts")));
    QVERIFY(m.canRead(QStringLiteral("companies")));      // write implies read
    QVERIFY(!m.canWrite(QStringLiteral("contacts")));
    QVERIFY(m.allowsHost(QStringLiteral("acme.ifs.cloud")));
    QVERIFY(!m.allowsHost(QStringLiteral("ifs.cloud.evil.example")));
    QVERIFY(m.allowsComObject(QStringLiteral("word.application")));
    QVERIFY(m.allowsComObject(QStringLiteral("winmgmts:{impersonationLevel=impersonate}")));
    QVERIFY(!m.allowsComObject(QStringLiteral("Excel.Application")));
}

void PluginHostTest::publishedSchemaMapping()
{
    const PublishedSchema& s = PublishedSchema::instance();
    QCOMPARE(s.storedTable(QStringLiteral("contacts")), QStringLiteral("people"));
    QCOMPARE(s.storedTable(QStringLiteral("project_team")), QStringLiteral("project_people"));
    QCOMPARE(s.publishedEntity(QStringLiteral("clients")), QStringLiteral("companies"));
    QCOMPARE(s.publishedColumn(QStringLiteral("person_id")), QStringLiteral("contact_id"));
    QCOMPARE(s.publishedColumn(QStringLiteral("client_name")), QStringLiteral("company_name"));
    QCOMPARE(s.publishedValue(QStringLiteral("people_source"), QStringLiteral("chosen-people")), QStringLiteral("chosen-contacts"));
    QVERIFY(s.isRetiredName(QStringLiteral("people")));
    QVERIFY(!s.isEntity(QStringLiteral("people")));
}

void PluginHostTest::listUsesPublishedNames()
{
    const QJsonObject r = run(QStringLiteral("companies"));
    QVERIFY2(r.value(QStringLiteral("ok")).toBool(), qPrintable(QJsonDocument(r).toJson()));
    const QJsonArray companies = r.value(QStringLiteral("result")).toArray();
    QVERIFY(companies.size() >= 2);
    const QJsonObject acme = companies.at(0).toObject();
    QCOMPARE(acme.value(QStringLiteral("$entity")).toString(), QStringLiteral("companies"));
    QCOMPARE(acme.value(QStringLiteral("company_name")).toString(), QStringLiteral("Acme Corp"));
    QCOMPARE(acme.value(QStringLiteral("$key")).toString(), QStringLiteral("client-acme"));
    QVERIFY(!acme.contains(QStringLiteral("client_name")));
}

void PluginHostTest::menuRecordContext()
{
    const QVariantList menus = m_registry->menusForEntity(QStringLiteral("projects"));
    QCOMPARE(menus.size(), 1);
    QCOMPARE(menus.first().toMap().value(QStringLiteral("menuId")).toString(), QStringLiteral("project"));

    const QJsonObject r = run(QStringLiteral("project"), QStringLiteral("projects"), QStringLiteral("project-p4000"));
    QVERIFY2(r.value(QStringLiteral("ok")).toBool(), qPrintable(QJsonDocument(r).toJson()));
    const QJsonObject project = r.value(QStringLiteral("result")).toObject();
    QCOMPARE(project.value(QStringLiteral("project_number")).toString(), QStringLiteral("P4000"));
    QCOMPARE(project.value(QStringLiteral("company_id")).toObject().value(QStringLiteral("lookup")).toString(), QStringLiteral("Acme Corp"));
    QCOMPARE(project.value(QStringLiteral("last_status_date")).toString(), QStringLiteral("2026-09-02"));
    QCOMPARE(project.value(QStringLiteral("budget")).toDouble(), 2090.0);
    const QJsonArray team = project.value(QStringLiteral("project_team")).toArray();
    QCOMPARE(team.size(), 2);
    QStringList names;
    for (const QJsonValue& member : team)
        names.append(member.toObject().value(QStringLiteral("contact_id")).toObject().value(QStringLiteral("lookup")).toString());
    names.sort();
    QCOMPARE(names, (QStringList{QStringLiteral("Jim Smith"), QStringLiteral("Mike Smith")}));
    QVERIFY(!project.contains(QStringLiteral("item_tracker")));    // not in the menu's include
}

void PluginHostTest::queryWithIncludes()
{
    const QJsonObject r = run(QStringLiteral("projectQuery"));
    QVERIFY2(r.value(QStringLiteral("ok")).toBool(), qPrintable(QJsonDocument(r).toJson()));
    const QJsonObject project = r.value(QStringLiteral("result")).toObject();
    const QJsonArray team = project.value(QStringLiteral("project_team")).toArray();
    QCOMPARE(team.size(), 1);   // include where: role = Lead
    QCOMPARE(team.at(0).toObject().value(QStringLiteral("role")).toString(), QStringLiteral("Lead"));
    QVERIFY(project.value(QStringLiteral("item_tracker")).toArray().size() >= 2);
}

void PluginHostTest::whereOperators()
{
    const QJsonObject r = run(QStringLiteral("filtered"));
    QVERIFY2(r.value(QStringLiteral("ok")).toBool(), qPrintable(QJsonDocument(r).toJson()));
    const QJsonObject result = r.value(QStringLiteral("result")).toObject();
    QCOMPARE(result.value(QStringLiteral("open")).toArray(), (QJsonArray{QStringLiteral("2"), QStringLiteral("1")}));
    QCOMPARE(result.value(QStringLiteral("dated")).toInt(), 1);
    QCOMPARE(result.value(QStringLiteral("byLookup")).toInt(), 2);
}

void PluginHostTest::saveInsertsThenUpdates()
{
    const QJsonObject r = run(QStringLiteral("saveContact"));
    QVERIFY2(r.value(QStringLiteral("ok")).toBool(), qPrintable(QJsonDocument(r).toJson()));
    const QJsonObject result = r.value(QStringLiteral("result")).toObject();
    QCOMPARE(result.value(QStringLiteral("first")).toString(), QStringLiteral("insert"));
    QCOMPARE(result.value(QStringLiteral("second")).toString(), QStringLiteral("update"));   // matched by the "name" unique key
    QVERIFY(result.value(QStringLiteral("sameKey")).toBool());
    QCOMPARE(result.value(QStringLiteral("company")).toObject().value(QStringLiteral("lookup")).toString(), QStringLiteral("Globex, Inc."));
    QCOMPARE(result.value(QStringLiteral("email")).toString(), QStringLiteral("zoe2@example.com"));
}

void PluginHostTest::projectFolderReference()
{
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("folder-seed"));
        db.setDatabaseName(m_database);
        QVERIFY(db.open());
        QSqlQuery q(db);
        QVERIFY2(q.exec(QStringLiteral("INSERT INTO project_folders(id, folder_name, icon, color, sort_order, deleted) "
                                       "VALUES('folder-fav', 'Favorites', 'star', '#c98a1a', 0, 0)")), qPrintable(q.lastError().text()));
        q.finish();
        db.close();
    }
    QSqlDatabase::removeDatabase(QStringLiteral("folder-seed"));

    const QJsonObject r = run(QStringLiteral("projectFolder"));
    QVERIFY2(r.value(QStringLiteral("ok")).toBool(), qPrintable(QJsonDocument(r).toJson()));
    const QJsonObject result = r.value(QStringLiteral("result")).toObject();
    QVERIFY(result.value(QStringLiteral("before")).isNull());
    QCOMPARE(result.value(QStringLiteral("inFolder")).toInt(), 1);
    QCOMPARE(result.value(QStringLiteral("moved")).toObject().value(QStringLiteral("id")).toString(), QStringLiteral("folder-fav"));
    QCOMPARE(result.value(QStringLiteral("moved")).toObject().value(QStringLiteral("lookup")).toString(), QStringLiteral("Favorites"));
    QVERIFY(result.value(QStringLiteral("cleared")).isNull());
    QCOMPARE(result.value(QStringLiteral("unknown")).toString(), QStringLiteral("validation-failed"));
}

void PluginHostTest::saveRejections_data()
{
    QTest::addColumn<QString>("scenario");
    QTest::addColumn<QString>("code");
    QTest::addColumn<QString>("permission");
    QTest::newRow("read-only column") << "readOnly" << "validation-failed" << "";
    QTest::newRow("stored entity name") << "storedName" << "validation-failed" << "";
    QTest::newRow("unknown lookup") << "badLookup" << "validation-failed" << "";
    QTest::newRow("undeclared entity") << "notPermitted" << "permission-denied" << "data.read:status_report_items";
    QTest::newRow("value not in list") << "badChoice" << "validation-failed" << "";
}

void PluginHostTest::saveRejections()
{
    QFETCH(QString, scenario);
    QFETCH(QString, code);
    QFETCH(QString, permission);
    const QJsonObject r = run(scenario);
    QVERIFY(!r.isEmpty());
    QVERIFY2(!r.value(QStringLiteral("ok")).toBool(), qPrintable(QJsonDocument(r).toJson()));
    const QJsonObject error = r.value(QStringLiteral("error")).toObject();
    QCOMPARE(error.value(QStringLiteral("code")).toString(), code);
    if (!permission.isEmpty())
        QCOMPARE(error.value(QStringLiteral("permission")).toString(), permission);
}

void PluginHostTest::transactions()
{
    QJsonObject r = run(QStringLiteral("txRollback"));
    QVERIFY2(r.value(QStringLiteral("ok")).toBool(), qPrintable(QJsonDocument(r).toJson()));
    QCOMPARE(r.value(QStringLiteral("result")).toInt(), 0);

    r = run(QStringLiteral("txCommit"));
    QVERIFY2(r.value(QStringLiteral("ok")).toBool(), qPrintable(QJsonDocument(r).toJson()));
    QCOMPARE(r.value(QStringLiteral("result")).toObject().value(QStringLiteral("lookup")).toString(), QStringLiteral("Committed Co"));
    QCOMPARE(r.value(QStringLiteral("result")).toObject().value(QStringLiteral("count")).toInt(), 1);
}

void PluginHostTest::removeRules()
{
    QJsonObject r = run(QStringLiteral("removeBlocked"));
    QVERIFY(!r.value(QStringLiteral("ok")).toBool());
    QCOMPARE(r.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toString(), QStringLiteral("reference-blocked"));

    r = run(QStringLiteral("removeCascade"));
    QVERIFY2(r.value(QStringLiteral("ok")).toBool(), qPrintable(QJsonDocument(r).toJson()));
    const QJsonArray removed = r.value(QStringLiteral("result")).toArray();
    QVERIFY(removed.contains(QStringLiteral("item_tracker")));
}

void PluginHostTest::schemaDescribesEntity()
{
    const QJsonObject r = run(QStringLiteral("schema"));
    QVERIFY2(r.value(QStringLiteral("ok")).toBool(), qPrintable(QJsonDocument(r).toJson()));
    const QJsonObject s = r.value(QStringLiteral("result")).toObject();
    QCOMPARE(s.value(QStringLiteral("key")).toString(), QStringLiteral("id"));
    QVERIFY(s.value(QStringLiteral("columns")).toArray().contains(QStringLiteral("contact_id")));
    QVERIFY(s.value(QStringLiteral("columns")).toArray().contains(QStringLiteral("company_name")));
    QCOMPARE(s.value(QStringLiteral("contact")).toString(), QStringLiteral("ref"));
    QCOMPARE(s.value(QStringLiteral("ref")).toString(), QStringLiteral("contacts"));
}

void PluginHostTest::settingsAndStorage()
{
    QJsonObject r = run(QStringLiteral("settingsRoundTrip"));
    QVERIFY2(r.value(QStringLiteral("ok")).toBool(), qPrintable(QJsonDocument(r).toJson()));
    QJsonObject result = r.value(QStringLiteral("result")).toObject();
    QCOMPARE(result.value(QStringLiteral("color")).toString(), QStringLiteral("blue"));
    QCOMPARE(result.value(QStringLiteral("missing")).toString(), QStringLiteral("dflt"));
    QCOMPARE(result.value(QStringLiteral("nested")).toObject().value(QStringLiteral("a")).toArray().size(), 2);
    QSettings stored(QStringLiteral("ProjectNotesPluginTest"), QStringLiteral("PluginSettings"));
    QCOMPARE(stored.value(QStringLiteral("probe/color")).toString(), QStringLiteral("blue"));

    r = run(QStringLiteral("storageRoundTrip"));
    QVERIFY2(r.value(QStringLiteral("ok")).toBool(), qPrintable(QJsonDocument(r).toJson()));
    result = r.value(QStringLiteral("result")).toObject();
    QCOMPARE(result.value(QStringLiteral("back")).toObject().value(QStringLiteral("n")).toInt(), 3);
    QCOMPARE(result.value(QStringLiteral("escaped")).toString(), QStringLiteral("validation-failed"));
    QCOMPARE(result.value(QStringLiteral("list")).toArray(), (QJsonArray{QStringLiteral("last.json")}));
}

void PluginHostTest::filesAndHttpPermissions()
{
    QJsonObject r = run(QStringLiteral("filesDenied"));
    QVERIFY(!r.value(QStringLiteral("ok")).toBool());
    QCOMPARE(r.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toString(), QStringLiteral("permission-denied"));

    r = run(QStringLiteral("filesPackage"));
    QVERIFY2(r.value(QStringLiteral("ok")).toBool(), qPrintable(QJsonDocument(r).toJson()));
    QCOMPARE(r.value(QStringLiteral("result")).toString(), QStringLiteral("probe"));

    r = run(QStringLiteral("httpDenied"));
    QVERIFY(!r.value(QStringLiteral("ok")).toBool());
    QCOMPARE(r.value(QStringLiteral("error")).toObject().value(QStringLiteral("permission")).toString(), QStringLiteral("http"));

    r = run(QStringLiteral("shortcutsDenied"));
    QVERIFY(!r.value(QStringLiteral("ok")).toBool());
    QCOMPARE(r.value(QStringLiteral("error")).toObject().value(QStringLiteral("permission")).toString(), QStringLiteral("shortcuts"));
}

void PluginHostTest::browserSignIn()
{
    QTcpServer probePort;
    QVERIFY(probePort.listen(QHostAddress::LocalHost));
    const quint16 port = probePort.serverPort();
    probePort.close();
    QSettings(QStringLiteral("ProjectNotesPluginTest"), QStringLiteral("PluginSettings"))
        .setValue(QStringLiteral("probe/signInPort"), port);

    const int before = m_services.messageCount(QStringLiteral("probe"));
    const int opened = m_services.argsOf(QStringLiteral("probe"), QStringLiteral("ui.openUrl")).size();
    m_registry->runMenu(QStringLiteral("probe"), QStringLiteral("browserSignIn"), {}, {});
    QTRY_COMPARE(m_services.argsOf(QStringLiteral("probe"), QStringLiteral("ui.openUrl")).size(), opened + 1);
    QCOMPARE(m_services.argsOf(QStringLiteral("probe"), QStringLiteral("ui.openUrl")).last().value(0).toString(),
             QStringLiteral("https://sso.example.test/auth?client_id=probe"));

    // The browser asks for other paths first; those get an empty answer.
    auto request = [port](const QByteArray& path) {
        QTcpSocket socket;
        socket.connectToHost(QHostAddress::LocalHost, port);
        if (!socket.waitForConnected(3000))
            return QByteArray("no connection");
        socket.write("GET " + path + " HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
        QByteArray response;
        QElapsedTimer timer;
        timer.start();
        while (socket.state() == QAbstractSocket::ConnectedState && timer.elapsed() < 3000) {
            QCoreApplication::processEvents();
            if (socket.waitForReadyRead(50))
                response += socket.readAll();
        }
        return response + socket.readAll();
    };
    QVERIFY(request("/favicon.ico").startsWith("HTTP/1.1 204"));
    const QByteArray page = request("/callback?code=abc%2B1&state=s1");
    QVERIFY(page.startsWith("HTTP/1.1 200"));
    // The plugin's service name is shown, HTML-escaped.
    QVERIFY(page.contains("You are now authenticated with Probe &lt;SSO&gt;."));
    QTRY_VERIFY(m_services.messageCount(QStringLiteral("probe")) > before);
    QJsonObject r = m_services.lastMessage(QStringLiteral("probe"));
    QVERIFY2(r.value(QStringLiteral("ok")).toBool(), qPrintable(QJsonDocument(r).toJson()));
    QCOMPARE(r.value(QStringLiteral("result")).toString(),
             QStringLiteral("http://127.0.0.1:%1/callback?code=abc%2B1&state=s1").arg(port));

    // A redirect URI without a port: the system picks a free one, even with
    // port 8080 taken, and the sign-in URL gets the full redirect URI and an
    // S256 PKCE challenge whose verifier comes back to the plugin.
    QTcpServer taken;
    const bool holds8080 = taken.listen(QHostAddress::LocalHost, 8080);
    const int beforeAnyPort = m_services.messageCount(QStringLiteral("probe"));
    m_registry->runMenu(QStringLiteral("probe"), QStringLiteral("browserSignInAnyPort"), {}, {});
    QTRY_COMPARE(m_services.argsOf(QStringLiteral("probe"), QStringLiteral("ui.openUrl")).size(), opened + 2);
    const QUrl signInUrl(m_services.argsOf(QStringLiteral("probe"), QStringLiteral("ui.openUrl")).last().value(0).toString());
    const QUrlQuery signInQuery(signInUrl);
    QCOMPARE(signInQuery.queryItemValue(QStringLiteral("client_id")), QStringLiteral("probe"));
    QCOMPARE(signInQuery.queryItemValue(QStringLiteral("scope")), QStringLiteral("openid"));
    QCOMPARE(signInQuery.queryItemValue(QStringLiteral("code_challenge_method")), QStringLiteral("S256"));
    const QUrl actual(signInQuery.queryItemValue(QStringLiteral("redirect_uri"), QUrl::FullyDecoded));
    QCOMPARE(actual.host(), QStringLiteral("127.0.0.1"));
    QCOMPARE(actual.path(), QStringLiteral("/callback"));
    QVERIFY(actual.port() > 0);
    if (holds8080)
        QVERIFY(actual.port() != 8080);
    const quint16 anyPort = quint16(actual.port());
    auto requestOn = [](quint16 onPort, const QByteArray& path) {
        QTcpSocket socket;
        socket.connectToHost(QHostAddress::LocalHost, onPort);
        if (!socket.waitForConnected(3000))
            return QByteArray("no connection");
        socket.write("GET " + path + " HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
        QByteArray response;
        QElapsedTimer timer;
        timer.start();
        while (socket.state() == QAbstractSocket::ConnectedState && timer.elapsed() < 3000) {
            QCoreApplication::processEvents();
            if (socket.waitForReadyRead(50))
                response += socket.readAll();
        }
        return response + socket.readAll();
    };
    // The server refused: the browser says so, and the plugin still gets the callback.
    const QByteArray failedPage = requestOn(anyPort, "/callback?error=access_denied&error_description=User+%3Cdenied%3E&state=s2");
    QVERIFY(failedPage.startsWith("HTTP/1.1 200"));
    QVERIFY(failedPage.contains("Login Failed"));
    QVERIFY(failedPage.contains("User &lt;denied&gt;"));
    QTRY_VERIFY(m_services.messageCount(QStringLiteral("probe")) > beforeAnyPort);
    r = m_services.lastMessage(QStringLiteral("probe"));
    QVERIFY2(r.value(QStringLiteral("ok")).toBool(), qPrintable(QJsonDocument(r).toJson()));
    const QJsonObject anyPortResult = r.value(QStringLiteral("result")).toObject();
    QCOMPARE(anyPortResult.value(QStringLiteral("redirectUri")).toString(), QStringLiteral("http://127.0.0.1:%1/callback").arg(anyPort));
    QVERIFY(anyPortResult.value(QStringLiteral("url")).toString().contains(QStringLiteral("error=access_denied")));
    const QByteArray verifier = anyPortResult.value(QStringLiteral("codeVerifier")).toString().toLatin1();
    QCOMPARE(verifier.size(), 43);
    QCOMPARE(signInQuery.queryItemValue(QStringLiteral("code_challenge")).toLatin1(),
             QCryptographicHash::hash(verifier, QCryptographicHash::Sha256)
                 .toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
    taken.close();

    r = run(QStringLiteral("browserSignInLocalhostAnyPort"));
    QCOMPARE(r.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toString(), QStringLiteral("validation-failed"));
    r = run(QStringLiteral("browserSignInBadHost"));
    QCOMPARE(r.value(QStringLiteral("error")).toObject().value(QStringLiteral("permission")).toString(), QStringLiteral("http"));
    r = run(QStringLiteral("browserSignInBadRedirect"));
    QCOMPARE(r.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toString(), QStringLiteral("validation-failed"));
}

void PluginHostTest::timersAndCommonHelpers()
{
    QJsonObject r = run(QStringLiteral("timer"));
    QCOMPARE(r.value(QStringLiteral("result")).toString(), QStringLiteral("fired"));

    r = run(QStringLiteral("heldAcrossYields"), {}, {}, 60000);
    QVERIFY2(r.value(QStringLiteral("ok")).toBool(), qPrintable(QJsonDocument(r).toJson()));
    QVERIFY(r.value(QStringLiteral("result")).toInt() > 0);

    r = run(QStringLiteral("common"));
    QVERIFY2(r.value(QStringLiteral("ok")).toBool(), qPrintable(QJsonDocument(r).toJson()));
    const QJsonObject result = r.value(QStringLiteral("result")).toObject();
    QCOMPARE(result.value(QStringLiteral("vars")).toString(), QStringLiteral("x P4000 Acme Corp Lead "));
    QCOMPARE(result.value(QStringLiteral("tokens")).toString(), QStringLiteral("x P4000 Acme Corp Lead  09/02/2026 a@x.test, b@x.test|Lead|"));
    // The same cases tst_communicationcontracts.cpp runs against the C++ renderer.
    const QJsonArray grammar = result.value(QStringLiteral("grammar")).toArray();
    QCOMPARE(grammar.at(0).toString(), QStringLiteral("A<B|09/02/2026"));
    QCOMPARE(grammar.at(1).toString(), QStringLiteral("A&lt;B"));
    QCOMPARE(grammar.at(2).toString(), QStringLiteral("{{ project.name }}"));
    QCOMPARE(grammar.at(3).toString(), QString());
    QCOMPARE(grammar.at(4).toString(), QStringLiteral("a {{ project.name"));
    QCOMPARE(result.value(QStringLiteral("date")).toString(), QStringLiteral("09/02/2026"));
    QCOMPARE(result.value(QStringLiteral("parsed")).toString(), QStringLiteral("2026-09-02"));
    QCOMPARE(result.value(QStringLiteral("html")).toString(), QStringLiteral("&lt;a&amp;b&gt;"));
}

void PluginHostTest::appInfoAndSecrets()
{
    const QJsonObject r = run(QStringLiteral("info"));
    QVERIFY2(r.value(QStringLiteral("ok")).toBool(), qPrintable(QJsonDocument(r).toJson()));
    const QJsonObject result = r.value(QStringLiteral("result")).toObject();
    QCOMPARE(result.value(QStringLiteral("id")).toString(), QStringLiteral("probe"));
    QVERIFY(result.value(QStringLiteral("email")).toBool());
#ifndef Q_OS_WIN
    QVERIFY(!result.value(QStringLiteral("com")).toBool());
#endif
    QCOMPARE(result.value(QStringLiteral("secret")).toString(), QStringLiteral("s3cret"));
}

void PluginHostTest::recordsUseNativeArrays()
{
    const QJsonObject r = run(QStringLiteral("arrays"));
    QVERIFY2(r.value(QStringLiteral("ok")).toBool(), qPrintable(QJsonDocument(r).toJson()));
    const QJsonObject result = r.value(QStringLiteral("result")).toObject();
    QVERIFY(result.value(QStringLiteral("isArray")).toBool());
    QCOMPARE(result.value(QStringLiteral("apply")).toInt(), 2);
    QVERIFY(result.value(QStringLiteral("vars")).toBool());
}

void PluginHostTest::dynamicMenus()
{
    QSignalSpy changed(m_registry.get(), &PluginRegistry::menusChanged);
    QJsonObject r = run(QStringLiteral("dynamicMenu"));
    QVERIFY2(r.value(QStringLiteral("ok")).toBool(), qPrintable(QJsonDocument(r).toJson()));
    QVERIFY(r.value(QStringLiteral("result")).toArray().contains(QStringLiteral("dyn")));
    QTRY_VERIFY(changed.count() > 0);
    QTRY_COMPARE(m_registry->menusForEntity(QStringLiteral("contacts")).size(), 1);

    r = run(QStringLiteral("dyn"), QStringLiteral("contacts"), QStringLiteral("person-mike"));
    QVERIFY2(r.value(QStringLiteral("menuId")).toString() == QLatin1String("dyn"),
             qPrintable(m_registry->plugin(QStringLiteral("probe")).lastError));
    QCOMPARE(r.value(QStringLiteral("result")).toString(), QStringLiteral("Mike Smith"));
}

void PluginHostTest::comObjects()
{
#ifndef Q_OS_WIN
    QSKIP("COM automation is Windows only.");
#endif
    const QJsonObject r = run(QStringLiteral("comObjects"));
    QVERIFY2(r.value(QStringLiteral("ok")).toBool(), qPrintable(QJsonDocument(r).toJson()));
    const QJsonObject result = r.value(QStringLiteral("result")).toObject();
    QVERIFY2(QDir(result.value(QStringLiteral("tempPath")).toString()).exists(), qPrintable(QJsonDocument(r).toJson()));
    QVERIFY(result.value(QStringLiteral("drives")).toInt() > 0);
    QVERIFY(result.value(QStringLiteral("tempName")).toString().endsWith(QLatin1String(".tmp")));
}

void PluginHostTest::comWordConversion()
{
#ifndef Q_OS_WIN
    QSKIP("COM automation is Windows only.");
#endif
    const QJsonObject r = run(QStringLiteral("comWord"), {}, {}, 60000);
    QVERIFY2(r.value(QStringLiteral("ok")).toBool(), qPrintable(QJsonDocument(r).toJson()));
    const QJsonObject result = r.value(QStringLiteral("result")).toObject();
    if (!result.value(QStringLiteral("word")).toBool())
        QSKIP("Microsoft Word is not installed.");
    QVERIFY(result.value(QStringLiteral("converted")).toBool());
}

// Every plugin starts on its own thread. Creating the engines at the same
// time once corrupted the heap (QQmlTypeLoader reads shared Qt state) and
// crashed the released app at launch, so start many plugins at once, repeatedly.
void PluginHostTest::concurrentStartup()
{
    constexpr int pluginCount = 32;
    constexpr int rounds = 3;
    const QString bundled = m_dir.filePath(QStringLiteral("concurrent-bundled"));
    PluginRuntime::resetStartupStats();
    QStringList ids;
    for (int i = 0; i < pluginCount; ++i) {
        const QString id = QStringLiteral("concurrent%1").arg(i);
        ids << id;
        writeFile(bundled + QStringLiteral("/") + id + QStringLiteral("/plugin.json"), manifest(id, {}));
        writeFile(bundled + QStringLiteral("/") + id + QStringLiteral("/main.mjs"),
                  QByteArrayLiteral("import * as pn from 'projectnotes';\n"
                                    "const until = Date.now() + 25; while (Date.now() < until) {}\n"
                                    "import * as common from 'projectnotes/common';\n"
                                    "export function onStart() { const items = []; "
                                    "for (let i = 0; i < 50; i++) items.push({ n: i, s: String(i) }); "
                                    "return items.length; }\n"
                                    "export function a1(x) { return x.map(v => v * 2).filter(v => v > 3); }\n"
                                    "export function a2(x) { let t = 0; for (const v of x) t += v; return { t, x }; }\n"
                                    "export function a3(o) { return Object.keys(o).sort().join(','); }\n"
                                    "export function* g(n) { for (let i = 0; i < n; i++) yield i; }\n"));
    }

    for (int round = 0; round < rounds; ++round) {
        FakeServices services;
        PluginRegistry registry(&services);
        registry.setPaths({bundled, m_dir.filePath(QStringLiteral("concurrent-user")),
                           m_dir.filePath(QStringLiteral("concurrent-data")), m_dir.filePath(QStringLiteral("concurrent-temp"))});
        registry.setSettingsOrganization(QStringLiteral("ProjectNotesPluginTest"));
        registry.setAppVersion(QStringLiteral(APP_VERSION_STRING));
        registry.loadAll();
        for (const QString& id : ids)
            QTRY_VERIFY2_WITH_TIMEOUT(registry.isRunning(id),
                                      qPrintable(QStringLiteral("round %1, %2: %3").arg(round).arg(id, registry.plugin(id).loadError)),
                                      20000);
        registry.stopAll();
    }
    // The module's top-level code spins for 25 ms, so without the start-up
    // lock many plugins would be inside the section together.
    QCOMPARE(PluginRuntime::peakConcurrentStartups(), 1);
}

void PluginHostTest::watchdogStopsRunawayCode()
{
    QSignalSpy errors(m_registry.get(), &PluginRegistry::pluginError);
    m_registry->runMenu(QStringLiteral("probe"), QStringLiteral("runaway"), {}, {});
    QTRY_VERIFY_WITH_TIMEOUT(errors.count() > 0, 8000);
    QVERIFY(errors.last().at(1).toString().contains(QStringLiteral("stopped")));
    // The plugin keeps working afterwards.
    const QJsonObject r = run(QStringLiteral("companies"));
    QVERIFY(r.value(QStringLiteral("ok")).toBool());
}

void PluginHostTest::exportXml()
{
    const QJsonObject r = run(QStringLiteral("xml"));
    QVERIFY2(r.value(QStringLiteral("ok")).toBool(), qPrintable(QJsonDocument(r).toJson()));
    QVERIFY(r.value(QStringLiteral("result")).toObject().value(QStringLiteral("hasClients")).toBool());
    QVERIFY(r.value(QStringLiteral("result")).toObject().value(QStringLiteral("hasName")).toBool());
}

void PluginHostTest::changeEventsReachOtherPlugins()
{
    // A second bundled plugin listens for contact changes and reports them.
    writeFile(m_bundled + QStringLiteral("/listener/plugin.json"),
              manifest(QStringLiteral("listener"), {QStringLiteral("data.read:contacts")}));
    writeFile(m_bundled + QStringLiteral("/listener/main.mjs"), fixture(QStringLiteral("listener.mjs")));
    QSignalSpy pluginData(m_registry.get(), &PluginRegistry::pluginDataChanged);
    startProbe();
    QTRY_VERIFY_WITH_TIMEOUT(m_registry->isRunning(QStringLiteral("listener")), 10000);

    const QJsonObject r = run(QStringLiteral("saveContact"));
    QVERIFY2(r.value(QStringLiteral("ok")).toBool(), qPrintable(QJsonDocument(r).toJson() + m_registry->plugin(QStringLiteral("probe")).lastError));
    QTRY_VERIFY(pluginData.count() > 0);
    QTRY_VERIFY_WITH_TIMEOUT(m_services.messageCount(QStringLiteral("listener")) > 0, 5000);
    const QJsonObject change = m_services.lastMessage(QStringLiteral("listener"));
    QCOMPARE(change.value(QStringLiteral("entity")).toString(), QStringLiteral("contacts"));
    QCOMPARE(change.value(QStringLiteral("source")).toString(), QStringLiteral("plugin"));
    QCOMPARE(change.value(QStringLiteral("pluginId")).toString(), QStringLiteral("probe"));

    // Changes the application reports reach plugins as source "app".
    m_registry->notifyDataChanged({QVariantMap{{QStringLiteral("table"), QStringLiteral("people")},
                                               {QStringLiteral("key"), QStringLiteral("person-ann")},
                                               {QStringLiteral("operation"), 1}}});
    QTRY_COMPARE(m_services.lastMessage(QStringLiteral("listener")).value(QStringLiteral("source")).toString(), QStringLiteral("app"));
    QCOMPARE(m_services.lastMessage(QStringLiteral("listener")).value(QStringLiteral("operation")).toString(), QStringLiteral("update"));
}

void PluginHostTest::userPluginNeedsApproval()
{
    writeFile(m_user + QStringLiteral("/user.tool/plugin.json"),
              manifest(QStringLiteral("user.tool"), {QStringLiteral("data.read:contacts")}));
    writeFile(m_user + QStringLiteral("/user.tool/main.mjs"), "import { ui } from 'projectnotes'; export function onStart() { ui.message('{\"up\":true}'); }");
    startProbe();
    PluginInfo info = m_registry->plugin(QStringLiteral("user.tool"));
    QVERIFY(info.valid);
    QVERIFY(info.needsApproval);
    QVERIFY(!info.enabled);
    QVERIFY(!m_registry->isRunning(QStringLiteral("user.tool")));
    QString error;
    QVERIFY(!m_registry->setEnabled(QStringLiteral("user.tool"), true, &error));

    QVERIFY(m_registry->approve(QStringLiteral("user.tool"), &error));
    QTRY_VERIFY_WITH_TIMEOUT(m_registry->isRunning(QStringLiteral("user.tool")), 10000);
    QTRY_VERIFY(m_services.messageCount(QStringLiteral("user.tool")) > 0);

    // Changing the declared permissions requires approval again.
    writeFile(m_user + QStringLiteral("/user.tool/plugin.json"),
              manifest(QStringLiteral("user.tool"), {QStringLiteral("data.read:contacts"), QStringLiteral("data.write:contacts")}));
    m_registry->reload(QStringLiteral("user.tool"));
    info = m_registry->plugin(QStringLiteral("user.tool"));
    QVERIFY(info.needsApproval);
    QVERIFY(!m_registry->isRunning(QStringLiteral("user.tool")));
}

void PluginHostTest::installPackage()
{
    const QString zipPath = m_dir.filePath(QStringLiteral("packaged.pnplugin"));
    {
        QZipWriter zip(zipPath);
        zip.addFile(QStringLiteral("packaged/plugin.json"), manifest(QStringLiteral("packaged.tool"), {}));
        zip.addFile(QStringLiteral("packaged/main.mjs"), "export function onStart() {}");
        zip.close();
    }
    PluginManifest inspected;
    QString error;
    QVERIFY2(m_registry->inspectPackage(zipPath, &inspected, &error), qPrintable(error));
    QCOMPARE(inspected.id, QStringLiteral("packaged.tool"));

    QString id;
    QVERIFY2(m_registry->install(zipPath, &id, &error), qPrintable(error));
    QCOMPARE(id, QStringLiteral("packaged.tool"));
    QVERIFY(QFileInfo::exists(m_user + QStringLiteral("/packaged.tool/plugin.json")));
    QVERIFY(m_registry->plugin(id).needsApproval);

    // Packages with paths that escape the folder are refused.
    const QString evilPath = m_dir.filePath(QStringLiteral("evil.pnplugin"));
    {
        QZipWriter zip(evilPath);
        zip.addFile(QStringLiteral("../escape/plugin.json"), manifest(QStringLiteral("evil"), {}));
        zip.close();
    }
    // Depending on how the archive reader normalizes the name, the install is
    // refused as unsafe or as an invalid package; either way nothing escapes.
    QVERIFY(!m_registry->install(evilPath, &id, &error));
    QVERIFY(!QFileInfo::exists(m_dir.filePath(QStringLiteral("escape"))));
    QVERIFY(!QFileInfo::exists(QDir(m_user).filePath(QStringLiteral("../escape"))));

    QVERIFY2(m_registry->uninstall(QStringLiteral("packaged.tool"), &error), qPrintable(error));
    QVERIFY(!QFileInfo::exists(m_user + QStringLiteral("/packaged.tool")));

    // A plugin that needs a newer Project Notes is refused, with the reason.
    const QString newerPath = m_dir.filePath(QStringLiteral("newer.pnplugin"));
    {
        QZipWriter zip(newerPath);
        zip.addFile(QStringLiteral("newer/plugin.json"),
                    manifest(QStringLiteral("newer.tool"), {}, QStringLiteral(R"(, "minAppVersion": "99.0")")));
        zip.addFile(QStringLiteral("newer/main.mjs"), "export function onStart() {}");
        zip.close();
    }
    QVERIFY(!m_registry->inspectPackage(newerPath, &inspected, &error));
    QVERIFY2(error.contains(QStringLiteral("needs Project Notes 99.0 or later")), qPrintable(error));
    QVERIFY(!m_registry->install(newerPath, &id, &error));
    QVERIFY(!QFileInfo::exists(m_user + QStringLiteral("/newer.tool")));

    // One already in the plugins folder is listed but not started.
    writeFile(m_user + QStringLiteral("/newer.tool/plugin.json"),
              manifest(QStringLiteral("newer.tool"), {}, QStringLiteral(R"(, "minAppVersion": "99.0")")));
    writeFile(m_user + QStringLiteral("/newer.tool/main.mjs"), "export function onStart() {}");
    // The current version itself is enough; so is an older one.
    writeFile(m_user + QStringLiteral("/current.tool/plugin.json"),
              manifest(QStringLiteral("current.tool"), {}, QStringLiteral(R"(, "minAppVersion": ")" APP_VERSION_STRING R"(")")));
    writeFile(m_user + QStringLiteral("/current.tool/main.mjs"), "export function onStart() {}");
    writeFile(m_user + QStringLiteral("/bad.tool/plugin.json"),
              manifest(QStringLiteral("bad.tool"), {}, QStringLiteral(R"(, "minAppVersion": "soon")")));
    writeFile(m_user + QStringLiteral("/bad.tool/main.mjs"), "export function onStart() {}");
    startProbe();
    QVERIFY(!m_registry->plugin(QStringLiteral("newer.tool")).valid);
    QVERIFY2(m_registry->plugin(QStringLiteral("newer.tool")).loadError.contains(QStringLiteral(APP_VERSION_STRING)),
             qPrintable(m_registry->plugin(QStringLiteral("newer.tool")).loadError));
    QVERIFY2(m_registry->plugin(QStringLiteral("current.tool")).valid, qPrintable(m_registry->plugin(QStringLiteral("current.tool")).loadError));
    QVERIFY(!m_registry->plugin(QStringLiteral("bad.tool")).valid);
    QVERIFY(m_registry->plugin(QStringLiteral("bad.tool")).loadError.contains(QStringLiteral("minAppVersion")));
    for (const QString& folder : {QStringLiteral("newer.tool"), QStringLiteral("current.tool"), QStringLiteral("bad.tool")})
        QVERIFY(QDir(m_user + QLatin1Char('/') + folder).removeRecursively());
    startProbe();
}

void PluginHostTest::hotReload()
{
    writeFile(m_bundled + QStringLiteral("/reloader/plugin.json"), manifest(QStringLiteral("reloader"), {}));
    writeFile(m_bundled + QStringLiteral("/reloader/main.mjs"),
              "import { ui } from 'projectnotes'; export function onStart() { ui.message('{\"v\":1}'); }");
    startProbe();
    QTRY_COMPARE_WITH_TIMEOUT(m_services.lastMessage(QStringLiteral("reloader")).value(QStringLiteral("v")).toInt(), 1, 10000);

    writeFile(m_bundled + QStringLiteral("/reloader/main.mjs"),
              "import { ui } from 'projectnotes'; export function onStart() { ui.message('{\"v\":2}'); }");
    QTRY_COMPARE_WITH_TIMEOUT(m_services.lastMessage(QStringLiteral("reloader")).value(QStringLiteral("v")).toInt(), 2, 10000);

    // Other files coming and going in the plugin's folders, such as the lock
    // file Word leaves next to a template it opens, don't restart a run.
    QTest::qWait(500);
    const int starts = m_services.messageCount(QStringLiteral("reloader"));
    writeFile(m_bundled + QStringLiteral("/reloader/templates/Report.docx"), "template");
    QTest::qWait(1000);
    writeFile(m_bundled + QStringLiteral("/reloader/templates/~$Report.docx"), "lock");
    writeFile(m_bundled + QStringLiteral("/reloader/notes.txt"), "notes");
    QTest::qWait(1000);
    QVERIFY(QFile::remove(m_bundled + QStringLiteral("/reloader/templates/~$Report.docx")));
    QTest::qWait(1000);
    QCOMPARE(m_services.messageCount(QStringLiteral("reloader")), starts);
}

// The plugins that ship in the repository's plugins/ folder start cleanly and
// their menus work against the fixture database.
void PluginHostTest::bundledPluginsRun()
{
    const QString database = m_dir.filePath(QStringLiteral("bundled.db"));
    QVERIFY(QFile::copy(m_pristine, database));
    const QString organization = QStringLiteral("ProjectNotesBundledTest");
    QSettings(organization, QStringLiteral("PluginState")).clear();
    QSettings legacy(organization, QStringLiteral("PluginSettings"));
    legacy.clear();
    // A shortcut saved by the Python My Shortcuts plugin, with stored names.
    legacy.setValue(QStringLiteral("My Shortcuts/MyShortcuts"),
                    QString::fromUtf8(QJsonDocument(QJsonArray{QJsonObject{
                        {QStringLiteral("Menu"), QStringLiteral("Look Up")}, {QStringLiteral("Submenu"), QString()},
                        {QStringLiteral("URL"), QStringLiteral("https://example.test/?q=[$people.name.1]")},
                        {QStringLiteral("Data Type"), QStringLiteral("people")}}}).toJson(QJsonDocument::Compact)));
    legacy.setValue(QStringLiteral("New Risk Register/ExportSubFolder"), QStringLiteral("Risks"));
    legacy.setValue(QStringLiteral("Outlook Integration/IntegrationType"), QStringLiteral("Office 365 Application"));
    legacy.setValue(QStringLiteral("Outlook Integration/BackupInBoxFolder"), QStringLiteral("Mail/Received"));
    legacy.setValue(QStringLiteral("Outlook Integration/BackupSentFolder"), QStringLiteral("Mail/Sent"));
    legacy.sync();

    FakeServices services;
    services.capabilityList.append(QStringLiteral("process.launch"));
    services.replies.insert(QStringLiteral("ui.openUrl"), true);
    services.replies.insert(QStringLiteral("app.defaults"),
                            QVariantMap{{QStringLiteral("managingCompanyName"), QStringLiteral("Acme Corp")},
                                        {QStringLiteral("projectManagerId"), QStringLiteral("person-jim")},
                                        {QStringLiteral("projectManagerName"), QStringLiteral("Jim Smith")}});
    services.replies.insert(QStringLiteral("ui.showDialog"),
                            QVariantMap{{QStringLiteral("name"), QStringLiteral("Quinn Quick")},
                                        {QStringLiteral("email"), QStringLiteral("quinn@initech.example")},
                                        {QStringLiteral("newCompany"), QStringLiteral("Initech")},
                                        {QStringLiteral("role"), QStringLiteral("Controls")}});

    // Microsoft Graph: one To Do list, no tasks yet, one inbox message about P4000.
    const QString projectFolder = m_dir.filePath(QStringLiteral("P4000 folder"));
    QDir().mkpath(projectFolder);
    QVariantList graphCalls;
    PN::Comm::ProjectFolderStore projectFolderStore(nullptr);
    QString projectFolderKind = QStringLiteral("local");
    services.handler = [&](const QString& method, const QVariantList& args, const Reply& reply) {
        auto ok = [&](int status, const QVariantMap& body) {
            reply(QVariantMap{{QStringLiteral("status"), status}, {QStringLiteral("body"), body}}, {});
        };
        if (answerProjectFiles(projectFolderStore, projectFolder, projectFolderKind, method, args, reply))
            return true;
        if (method == QLatin1String("app.projectFolder")) {
            reply(projectFolder, {});
            return true;
        }
        if (method == QLatin1String("office365.status")) {
            reply(QVariantMap{{QStringLiteral("signedIn"), true}}, {});
            return true;
        }
        if (method != QLatin1String("office365.graph"))
            return false;
        const QString verb = args.value(0).toString();
        const QString path = args.value(1).toString();
        graphCalls.append(QVariant(QVariantList{verb, path, args.value(2)}));
        if (verb == QLatin1String("GET") && path == QLatin1String("me/mailFolders/inbox/messages"))
            ok(200, {{QStringLiteral("value"), QVariantList{QVariantMap{
                {QStringLiteral("id"), QStringLiteral("M1")}, {QStringLiteral("subject"), QStringLiteral("P4000 rack update")},
                {QStringLiteral("sentDateTime"), QStringLiteral("2026-09-12T14:05:00Z")}}}}});
        else if (verb == QLatin1String("GET") && path == QLatin1String("me/messages/M1"))
            ok(200, {{QStringLiteral("id"), QStringLiteral("M1")}, {QStringLiteral("subject"), QStringLiteral("P4000 rack update")},
                     {QStringLiteral("sentDateTime"), QStringLiteral("2026-09-12T14:05:00Z")},
                     {QStringLiteral("body"), QVariantMap{{QStringLiteral("content"), QStringLiteral("<p>Shipped.</p>")}}}});
        else
            ok(200, {{QStringLiteral("value"), QVariantList{}}});
        return true;
    };

    PluginRegistry registry(&services);
    registry.setPaths({QStringLiteral(PN_REPO_PLUGINS), m_dir.filePath(QStringLiteral("bundled-user")),
                       m_dir.filePath(QStringLiteral("bundled-data")), m_dir.filePath(QStringLiteral("bundled-temp"))});
    registry.setDatabasePath(database);
    registry.setSettingsOrganization(organization);
    registry.setAppVersion(QStringLiteral(APP_VERSION_STRING));
    registry.setHotReload(false);
    QSignalSpy errors(&registry, &PluginRegistry::pluginError);
    registry.loadAll();

    const QStringList expected{QStringLiteral("com.projectnotespro.base"), QStringLiteral("com.projectnotespro.myshortcuts"),
                               QStringLiteral("com.projectnotespro.team-member-quick-add"),
                               QStringLiteral("com.projectnotespro.archive-mail"),
                               QStringLiteral("com.projectnotespro.office-tools")};
    for (const QString& id : expected) {
        const PluginInfo info = registry.plugin(id);
        QVERIFY2(info.valid, qPrintable(id + QStringLiteral(": ") + info.loadError));
        QVERIFY2(info.enabled, qPrintable(id));
        if (!info.platformSupported)
            continue;
        QTRY_VERIFY2_WITH_TIMEOUT(registry.isRunning(id), qPrintable(id + QStringLiteral(": ") + registry.plugin(id).lastError), 10000);
    }
    QTest::qWait(200);   // let onStart work finish
    QVERIFY2(errors.isEmpty(), qPrintable(errors.isEmpty() ? QString() : errors.first().at(0).toString() + QStringLiteral(": ")
                                                                          + errors.first().at(1).toString()));

    // Base: copy an email address to the clipboard.
    const QString base = QStringLiteral("com.projectnotespro.base");
    registry.runMenu(base, QStringLiteral("copy-contact-email"), QStringLiteral("contacts"), QStringLiteral("person-mike"));
    QTRY_COMPARE(services.argsOf(base, QStringLiteral("ui.clipboardSetText")).size(), 1);
    QCOMPARE(services.argsOf(base, QStringLiteral("ui.clipboardSetText")).first().value(0).toString(),
             QStringLiteral("mike@globex.example"));
    registry.runMenu(base, QStringLiteral("copy-team-email"), QStringLiteral("project_team"), QStringLiteral("team-jim"));
    QTRY_COMPARE(services.argsOf(base, QStringLiteral("ui.clipboardSetText")).size(), 2);
    QCOMPARE(services.argsOf(base, QStringLiteral("ui.clipboardSetText")).last().value(0).toString(),
             QStringLiteral("jim@acme.example"));
    registry.runMenu(base, QStringLiteral("copy-attendee-email"), QStringLiteral("meeting_attendees"), QStringLiteral("att-ann"));
    QTRY_COMPARE(services.argsOf(base, QStringLiteral("ui.clipboardSetText")).size(), 3);
    QCOMPARE(services.argsOf(base, QStringLiteral("ui.clipboardSetText")).last().value(0).toString(),
             QStringLiteral("ann@acme.example"));
    bool editorMenu = false;
    for (const QVariant& menu : registry.globalMenus())
        editorMenu |= menu.toMap().value(QStringLiteral("pluginId")).toString() == base;
    QVERIFY(editorMenu);
    registry.runMenu(base, QStringLiteral("script-editor"), {}, {});
    QTRY_COMPARE(services.argsOf(base, QStringLiteral("process.launch")).size(), 1);
    QVERIFY2(registry.plugin(base).lastError.isEmpty(), qPrintable(registry.plugin(base).lastError));

    // My Shortcuts: the legacy shortcut was migrated to contacts and opens
    // with the record's values.
    const QString shortcuts = QStringLiteral("com.projectnotespro.myshortcuts");
    QString shortcutId;
    for (const QVariant& menu : registry.menusForEntity(QStringLiteral("contacts")))
        if (menu.toMap().value(QStringLiteral("pluginId")).toString() == shortcuts)
            shortcutId = menu.toMap().value(QStringLiteral("menuId")).toString();
    QVERIFY2(!shortcutId.isEmpty(), qPrintable(QJsonDocument::fromVariant(registry.menusForEntity(QStringLiteral("contacts"))).toJson()));
    registry.runMenu(shortcuts, shortcutId, QStringLiteral("contacts"), QStringLiteral("person-mike"));
    QTRY_COMPARE(services.argsOf(shortcuts, QStringLiteral("ui.openUrl")).size(), 1);
    QCOMPARE(services.argsOf(shortcuts, QStringLiteral("ui.openUrl")).first().value(0).toString(),
             QStringLiteral("https://example.test/?q=Mike Smith"));

    // Team Member Quick Add: the dialog's answers become a company, a contact
    // and a team row.
    const QString quickAdd = QStringLiteral("com.projectnotespro.team-member-quick-add");
    registry.runMenu(quickAdd, QStringLiteral("quick-add"), QStringLiteral("project_team"), QStringLiteral("team-jim"));
    QTRY_COMPARE_WITH_TIMEOUT(services.argsOf(quickAdd, QStringLiteral("ui.notify")).size(), 1, 10000);
    QVERIFY2(registry.plugin(quickAdd).lastError.isEmpty(), qPrintable(registry.plugin(quickAdd).lastError));
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("bundled-check"));
        db.setDatabaseName(database);
        QVERIFY(db.open());
        QSqlQuery q(db);
        QVERIFY2(q.exec(QStringLiteral("SELECT c.client_name, pp.role FROM project_people pp JOIN people p ON p.id = pp.people_id "
                                      "JOIN clients c ON c.id = p.client_id WHERE p.name = 'Quinn Quick'")), qPrintable(q.lastError().text()));
        QVERIFY(q.next());
        QCOMPARE(q.value(0).toString(), QStringLiteral("Initech"));
        QCOMPARE(q.value(1).toString(), QStringLiteral("Controls"));
        q.finish();
        db.close();
    }
    QSqlDatabase::removeDatabase(QStringLiteral("bundled-check"));

    // Archive Mail over Graph: the project's email lands in its folder as .eml.
    const QString outlook = QStringLiteral("com.projectnotespro.archive-mail");
    registry.runMenu(outlook, QStringLiteral("download-graph"), QStringLiteral("projects"), QStringLiteral("project-p4000"));
    QTRY_COMPARE_WITH_TIMEOUT(services.argsOf(outlook, QStringLiteral("ui.notify")).size(), 1, 10000);
    QVERIFY2(registry.plugin(outlook).lastError.isEmpty(), qPrintable(registry.plugin(outlook).lastError));
    const QString eml = projectFolder + QStringLiteral("/Mail/Received/20260912T140500Z-P4000 rack update.eml");
    QVERIFY2(QFileInfo::exists(eml), qPrintable(QDir(projectFolder + QStringLiteral("/Mail/Received")).entryList().join(QLatin1Char(','))));
    QFile emlFile(eml);
    QVERIFY(emlFile.open(QIODevice::ReadOnly));
    QVERIFY(emlFile.readAll().contains("<p>Shipped.</p>"));
    emlFile.close();
    QVERIFY(QFileInfo::exists(projectFolder + QStringLiteral("/Mail/Received/download_state.json")));

    // Archive Mail requests a local synced folder and pins all writes to it.
    const auto archiveLocations = services.argsOf(outlook, QStringLiteral("projectFiles.location"));
    QVERIFY(!archiveLocations.isEmpty());
    QVERIFY(archiveLocations.last().value(1).toMap().value(QStringLiteral("preferLocal")).toBool());
    QVERIFY(services.argsOf(outlook, QStringLiteral("projectFiles.writeText")).isEmpty());

    // A second run finds the message already archived and saves nothing.
    registry.runMenu(outlook, QStringLiteral("download-graph"), QStringLiteral("projects"), QStringLiteral("project-p4000"));
    QTRY_COMPARE_WITH_TIMEOUT(services.argsOf(outlook, QStringLiteral("ui.notify")).size(), 2, 10000);
    QCOMPARE(services.argsOf(outlook, QStringLiteral("ui.notify")).last().value(0).toString(), QStringLiteral("Saved 0 email(s)."));

    // A Microsoft Teams project folder: the plugin reaches it only through
    // projectFiles, never files.* on the folder's URL.
    QVERIFY(QDir(projectFolder + QStringLiteral("/Mail")).removeRecursively());
    projectFolderKind = QStringLiteral("teams");
    registry.runMenu(outlook, QStringLiteral("download-graph"), QStringLiteral("projects"), QStringLiteral("project-p4000"));
    QTRY_COMPARE_WITH_TIMEOUT(services.argsOf(outlook, QStringLiteral("ui.notify")).size(), 3, 10000);
    QVERIFY2(registry.plugin(outlook).lastError.isEmpty(), qPrintable(registry.plugin(outlook).lastError));
    QCOMPARE(services.argsOf(outlook, QStringLiteral("ui.notify")).last().value(0).toString(), QStringLiteral("Saved 1 email(s)."));
    QVERIFY(QFileInfo::exists(eml));

    // A Teams folder Project Notes can't save into (saving turned off, or
    // read access only) is skipped instead of failing on the first write.
    QVERIFY(QDir(projectFolder + QStringLiteral("/Mail")).removeRecursively());
    projectFolderKind = QStringLiteral("teams-read-only");
    const int writesBefore = services.argsOf(outlook, QStringLiteral("projectFiles.mkdir")).size()
        + services.argsOf(outlook, QStringLiteral("projectFiles.upload")).size()
        + services.argsOf(outlook, QStringLiteral("projectFiles.writeText")).size();
    registry.runMenu(outlook, QStringLiteral("download-graph"), QStringLiteral("projects"), QStringLiteral("project-p4000"));
    QTRY_COMPARE_WITH_TIMEOUT(services.argsOf(outlook, QStringLiteral("ui.notify")).size(), 4, 10000);
    QVERIFY2(registry.plugin(outlook).lastError.isEmpty(), qPrintable(registry.plugin(outlook).lastError));
    QCOMPARE(services.argsOf(outlook, QStringLiteral("ui.notify")).last().value(0).toString(), QStringLiteral("Saved 0 email(s)."));
    QCOMPARE(services.argsOf(outlook, QStringLiteral("projectFiles.mkdir")).size()
                 + services.argsOf(outlook, QStringLiteral("projectFiles.upload")).size()
                 + services.argsOf(outlook, QStringLiteral("projectFiles.writeText")).size(),
             writesBefore);
    QVERIFY(!QFileInfo::exists(eml));
    projectFolderKind = QStringLiteral("local");

    // MS Office Templates is Windows-only. A copy without the platform limit checks
    // the parts that do not need Office: the four example templates configured
    // on first start, their menus on the right tables, and a clear error when
    // Office can't be reached. Set PN_TEST_OFFICE=1 on a Windows machine with
    // Office to also create the Word, Excel and PowerPoint documents.
#ifdef Q_OS_WIN
    const bool realOffice = qEnvironmentVariableIntValue("PN_TEST_OFFICE") == 1;
#else
    const bool realOffice = false;
#endif
    const QString officeRoot = m_dir.filePath(QStringLiteral("office-root"));
    const QString officeCopy = officeRoot + QStringLiteral("/office-tools");
    QDir().mkpath(officeCopy + QStringLiteral("/templates"));
    QFile manifestFile(QStringLiteral(PN_REPO_PLUGINS) + QStringLiteral("/office-tools/plugin.json"));
    QVERIFY(manifestFile.open(QIODevice::ReadOnly));
    QJsonObject officeManifest = QJsonDocument::fromJson(manifestFile.readAll()).object();
    officeManifest.remove(QStringLiteral("platforms"));
    if (!realOffice) {
        // COM is always there on Windows; without the permission the copy
        // can't start Word or Excel.
        QJsonArray permissions = officeManifest.value(QStringLiteral("permissions")).toArray();
        for (qsizetype i = permissions.size() - 1; i >= 0; --i)
            if (permissions.at(i).toString() == QLatin1String("com"))
                permissions.removeAt(i);
        officeManifest.insert(QStringLiteral("permissions"), permissions);
    }
    writeFile(officeCopy + QStringLiteral("/plugin.json"), QJsonDocument(officeManifest).toJson());
    for (const QString& name : {QStringLiteral("main.mjs"), QStringLiteral("settings.schema.json"),
                                QStringLiteral("templates/Change Request Template.docx"),
                                QStringLiteral("templates/Tracker Items Status Template.xlsx"),
                                QStringLiteral("templates/Project Kickoff Template.pptx"),
                                QStringLiteral("templates/Software Development Lifecycle Template.xml")})
        QVERIFY(QFile::copy(QStringLiteral(PN_REPO_PLUGINS) + QStringLiteral("/office-tools/") + name, officeCopy + QLatin1Char('/') + name));
    services.replies.insert(QStringLiteral("ui.choose"), QVariant::fromValue(nullptr));
    services.replies.insert(QStringLiteral("ui.showForm"), QVariantMap{{QStringLiteral("change_number"), QStringLiteral("03")}});

    PluginRegistry officeRegistry(&services);
    officeRegistry.setPaths({officeRoot, m_dir.filePath(QStringLiteral("office-user")),
                             m_dir.filePath(QStringLiteral("office-data")), m_dir.filePath(QStringLiteral("office-temp"))});
    officeRegistry.setDatabasePath(database);
    officeRegistry.setSettingsOrganization(organization);
    officeRegistry.setAppVersion(QStringLiteral(APP_VERSION_STRING));
    officeRegistry.setHotReload(false);
    QSignalSpy officeErrors(&officeRegistry, &PluginRegistry::pluginError);
    officeRegistry.loadAll();
    const QString office = QStringLiteral("com.projectnotespro.office-tools");
    QTRY_VERIFY2_WITH_TIMEOUT(officeRegistry.isRunning(office), qPrintable(officeRegistry.plugin(office).lastError), 10000);

    // The default templates: Change Request, Tracker Items Status, Project
    // Kickoff and Project Schedule, all on projects under Templates.
    auto templateMenu = [&](const QString& entity, const QString& title) {
        for (const QVariant& m : officeRegistry.menusForEntity(entity)) {
            const QVariantMap menu = m.toMap();
            if (menu.value(QStringLiteral("pluginId")).toString() == office && menu.value(QStringLiteral("title")).toString() == title
                && menu.value(QStringLiteral("submenu")).toString() == QLatin1String("Templates"))
                return menu.value(QStringLiteral("menuId")).toString();
        }
        return QString();
    };
    QString changeRequest;
    QTRY_VERIFY_WITH_TIMEOUT(!(changeRequest = templateMenu(QStringLiteral("projects"), QStringLiteral("Change Request"))).isEmpty(), 10000);
    const QString trackerList = templateMenu(QStringLiteral("projects"), QStringLiteral("Tracker Items Status"));
    QVERIFY2(!trackerList.isEmpty(), qPrintable(QJsonDocument::fromVariant(officeRegistry.menusForEntity(QStringLiteral("projects"))).toJson()));
    QVERIFY(templateMenu(QStringLiteral("item_tracker"), QStringLiteral("Tracker Items Status")).isEmpty());
    const QString kickoff = templateMenu(QStringLiteral("projects"), QStringLiteral("Project Kickoff"));
    QVERIFY(!kickoff.isEmpty());
    const QString schedule = templateMenu(QStringLiteral("projects"), QStringLiteral("Project Schedule"));
    QVERIFY(!schedule.isEmpty());
    auto officeMessage = [&] {
        const QList<QVariantList> messages = services.argsOf(office, QStringLiteral("ui.message"));
        return messages.isEmpty() ? QString() : messages.last().value(0).toString();
    };

    if (!realOffice) {
        // Without Office the templates report the problem instead of failing silently.
        const int before = services.messageCount(office);
        officeRegistry.runMenu(office, changeRequest, QStringLiteral("projects"), QStringLiteral("project-p4000"));
        QTRY_VERIFY_WITH_TIMEOUT(services.messageCount(office) > before, 10000);
        QVERIFY(services.argsOf(office, QStringLiteral("ui.openUrl")).isEmpty());
        QVERIFY(!QFileInfo::exists(projectFolder + QStringLiteral("/Project Management/PCR's")));

        const int officeMessages = services.messageCount(office);
        officeRegistry.runMenu(office, QStringLiteral("kill-excel"), {}, {});
        QTRY_VERIFY_WITH_TIMEOUT(services.messageCount(office) > officeMessages, 10000);
    } else {
        // The text of a part, without markup: Word splits a line into runs.
        auto zipText = [](const QString& path, const QString& member) {
            QZipReader zip(path);
            return QString::fromUtf8(zip.fileData(member)).remove(QRegularExpression(QStringLiteral("<[^>]*>")));
        };
        const QString changeFile = projectFolder + QStringLiteral("/Project Management/PCR's/P4000 Change Request 03.docx");
        officeRegistry.runMenu(office, changeRequest, QStringLiteral("projects"), QStringLiteral("project-p4000"));
        QTRY_COMPARE_WITH_TIMEOUT(services.argsOf(office, QStringLiteral("ui.openUrl")).size(), 1, 60000);
        QVERIFY2(QFileInfo::exists(changeFile), qPrintable(officeRegistry.plugin(office).lastError + QLatin1Char(' ')
                                                          + officeMessage()));
        const QString body = zipText(changeFile, QStringLiteral("word/document.xml"));
        QVERIFY2(body.contains(QStringLiteral("P4000-03")) && body.contains(QStringLiteral("IT New Server Install"))
                 && body.contains(QStringLiteral("$2,090.00")) && !body.contains(QStringLiteral("{{")), qPrintable(body.left(4000)));
        QVERIFY(zipText(changeFile, QStringLiteral("word/footer1.xml")).contains(QStringLiteral("P4000-03")));

        // From the project: every tracker item, one row each.
        const QString trackerFile = projectFolder + QStringLiteral("/Project Management/Issues/P4000 Tracker Items %1.xlsx")
                                        .arg(QDate::currentDate().toString(Qt::ISODate));
        officeRegistry.runMenu(office, trackerList, QStringLiteral("projects"), QStringLiteral("project-p4000"));
        QTRY_COMPARE_WITH_TIMEOUT(services.argsOf(office, QStringLiteral("ui.openUrl")).size(), 2, 60000);
        QVERIFY2(QFileInfo::exists(trackerFile), qPrintable(officeRegistry.plugin(office).lastError + QLatin1Char(' ')
                                                           + officeMessage()));
        const QString strings = zipText(trackerFile, QStringLiteral("xl/sharedStrings.xml"));
        QVERIFY2(strings.contains(QStringLiteral("Rack delivery")) && strings.contains(QStringLiteral("Order cables"))
                 && strings.contains(QStringLiteral("Acme Corp")) && !strings.contains(QStringLiteral("{{")), qPrintable(strings));
        QZipReader workbook(trackerFile);
        const QString sheet = QString::fromUtf8(workbook.fileData(QStringLiteral("xl/worksheets/sheet1.xml")));
        QVERIFY2(sheet.contains(QStringLiteral("<row r=\"11\"")) && !sheet.contains(QStringLiteral("<row r=\"12\"")), qPrintable(sheet.left(4000)));

        {
            QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("office-check"));
            db.setDatabaseName(database);
            QVERIFY(db.open());
            QSqlQuery q(db);
            QVERIFY(q.exec(QStringLiteral("SELECT location_type, full_path FROM project_locations "
                                          "WHERE location_description = 'P4000 Change Request 03.docx'")) && q.next());
            QCOMPARE(q.value(0).toString(), QStringLiteral("Word Document"));
            QCOMPARE(q.value(1).toString(), QString(changeFile).replace(QLatin1Char('/'), QLatin1Char('\\')));
            q.finish();
            db.close();
        }
        QSqlDatabase::removeDatabase(QStringLiteral("office-check"));

        // A second run finds the file and offers to open it.
        const int confirms = services.argsOf(office, QStringLiteral("ui.confirm")).size();
        services.nextConfirm = false;
        officeRegistry.runMenu(office, changeRequest, QStringLiteral("projects"), QStringLiteral("project-p4000"));
        QTRY_COMPARE_WITH_TIMEOUT(services.argsOf(office, QStringLiteral("ui.confirm")).size(), confirms + 1, 60000);
        services.nextConfirm = true;

        // The kickoff deck: the team table gets one row per team member.
        const QString kickoffFile = projectFolder + QStringLiteral("/Project Management/Meeting Minutes/P4000 Project Kickoff.pptx");
        officeRegistry.runMenu(office, kickoff, QStringLiteral("projects"), QStringLiteral("project-p4000"));
        QTRY_COMPARE_WITH_TIMEOUT(services.argsOf(office, QStringLiteral("ui.openUrl")).size(), 3, 60000);
        QVERIFY2(QFileInfo::exists(kickoffFile), qPrintable(officeRegistry.plugin(office).lastError + QLatin1Char(' ')
                                                           + officeMessage()));
        QString slides;
        {
            QZipReader deck(kickoffFile);
            for (const QZipReader::FileInfo& member : deck.fileInfoList())
                if (member.filePath.startsWith(QLatin1String("ppt/slides/slide")))
                    slides += QString::fromUtf8(deck.fileData(member.filePath)).remove(QRegularExpression(QStringLiteral("<[^>]*>")));
        }
        QVERIFY2(slides.contains(QStringLiteral("IT New Server Install")) && slides.contains(QStringLiteral("Jim Smith"))
                 && slides.contains(QStringLiteral("Mike Smith")) && slides.contains(QStringLiteral("Rack delivery"))
                 && !slides.contains(QStringLiteral("{{")), qPrintable(slides.left(4000)));

        // The schedule needs Microsoft Project as well: set PN_TEST_MSPROJECT=1.
        if (qEnvironmentVariableIntValue("PN_TEST_MSPROJECT") == 1) {
            const QString scheduleFile = projectFolder + QStringLiteral("/Project Management/Schedule/P4000 Schedule.mpp");
            officeRegistry.runMenu(office, schedule, QStringLiteral("projects"), QStringLiteral("project-p4000"));
            QTRY_COMPARE_WITH_TIMEOUT(services.argsOf(office, QStringLiteral("ui.openUrl")).size(), 4, 60000);
            QVERIFY2(QFileInfo::exists(scheduleFile), qPrintable(officeRegistry.plugin(office).lastError + QLatin1Char(' ')
                                                                + officeMessage()));
        }
    }
    QTRY_VERIFY2(officeRegistry.plugin(office).lastError.isEmpty() && officeErrors.isEmpty(),
                 qPrintable(officeRegistry.plugin(office).lastError));

    QVERIFY2(errors.isEmpty(), qPrintable(errors.isEmpty() ? QString() : errors.first().at(1).toString()));
}

// The separately shipped IFS Cloud plugin against a fake IFS server: project
// import, tracker item sync in both directions, and the SSRS status report.
void PluginHostTest::ifsCloudPlugin()
{
    const QString database = m_dir.filePath(QStringLiteral("ifs.db"));
    QVERIFY(QFile::copy(m_pristine, database));
    const QString organization = QStringLiteral("ProjectNotesIfsTest");
    QSettings(organization, QStringLiteral("PluginState")).clear();

    auto json = [](const QVariant& v) { return QJsonDocument::fromVariant(v).toJson(QJsonDocument::Compact); };
    auto values = [&json](const QVariantList& list) { return json(QVariantMap{{QStringLiteral("value"), list}}); };
    FakeHttpServer ifs([&](const FakeHttpServer::Request& r) -> QPair<int, QByteArray> {
        const QString t = r.target;
        if (t.contains(QLatin1String("/.well-known/openid-configuration")))
            return {200, json(QVariantMap{{QStringLiteral("authorization_endpoint"), QStringLiteral("http://127.0.0.1/auth")},
                                          {QStringLiteral("token_endpoint"), QStringLiteral("http://127.0.0.1/token")}})};
        if (t.contains(QLatin1String("Reference_FndUser")))
            return {200, values({QVariantMap{{QStringLiteral("Identity"), QStringLiteral("PMUSER")}}})};
        if (t.contains(QLatin1String("ResourceSet")))
            return {200, values({QVariantMap{{QStringLiteral("ResourceId"), QStringLiteral("ENG")}, {QStringLiteral("Description"), QStringLiteral("Engineer")}}})};
        if (t.contains(QLatin1String("ProjectsHandling.svc/Projects")) && t.contains(QLatin1String("Manager eq 'PMUSER'")))
            return {200, values({
                QVariantMap{{QStringLiteral("ProjectId"), QStringLiteral("P4000")}, {QStringLiteral("Objstate"), QStringLiteral("Started")},
                            {QStringLiteral("Description"), QStringLiteral("IT New Server Install")}, {QStringLiteral("CompanyName"), QStringLiteral("Acme Corp")},
                            {QStringLiteral("CustomerIdRef"), QVariantMap{{QStringLiteral("Name"), QStringLiteral("Acme Corp")}}}},
                QVariantMap{{QStringLiteral("ProjectId"), QStringLiteral("P5000")}, {QStringLiteral("Objstate"), QStringLiteral("Approved")},
                            {QStringLiteral("Description"), QStringLiteral("Packaging Line")}, {QStringLiteral("CompanyName"), QStringLiteral("Acme Corp")},
                            {QStringLiteral("CustomerIdRef"), QVariantMap{{QStringLiteral("Name"), QStringLiteral("Initech")}}}}})};
        if (t.contains(QLatin1String("ProjectsHandling.svc/Projects")))
            return {200, values({QVariantMap{{QStringLiteral("ProjectId"), QStringLiteral("x")}, {QStringLiteral("Objstate"), QStringLiteral("Started")}}})};
        if (t.contains(QLatin1String("ProjectAnalysisArray")))
            return {200, values({QVariantMap{{QStringLiteral("Bac_aggr_"), 5000}}})};
        if (t.contains(QLatin1String("ProjectCostArray")))
            return {200, values({QVariantMap{{QStringLiteral("Baseline_aggr_"), 4000}, {QStringLiteral("Used_aggr_"), 1000},
                                             {QStringLiteral("EarnedValue_aggr_"), 900}, {QStringLiteral("ScheduledWork_aggr_"), 1200}}})};
        if (t.contains(QLatin1String("ProjResourceAllocations")))
            return {200, values({QVariantMap{{QStringLiteral("ResourceParentId"), QStringLiteral("ENG")},
                                             {QStringLiteral("EmployeeIdRef"), QVariantMap{{QStringLiteral("EmployeeName"), QStringLiteral("Pat Engineer")}}}}})};
        if (t.contains(QLatin1String("ActivityListHandling.svc/Activities")))
            return {200, t.contains(QLatin1String("'P4000'")) ? values({QVariantMap{{QStringLiteral("ActivitySeq"), 77}}}) : values({})};
        if (r.method == "GET" && t.contains(QLatin1String("Activities(ActivitySeq=77)/ActivityTasks")))
            return {200, values({QVariantMap{{QStringLiteral("TaskId"), QStringLiteral("T100")}, {QStringLiteral("Name"), QStringLiteral("Fix panel")},
                                             {QStringLiteral("Info"), QStringLiteral("Reported in IFS")}, {QStringLiteral("Cf_Status"), QStringLiteral("CfEnum_NEW")},
                                             {QStringLiteral("Cf_Priority"), QStringLiteral("CfEnum_HIGH")},
                                             {QStringLiteral("Cf_Date_Updated"), QStringLiteral("2026-09-12T10:00:00Z")},
                                             {QStringLiteral("Cf_Assigned_To"), QStringLiteral("Jim Smith")}}})};
        if (r.method == "POST" && t.endsWith(QLatin1String("ActivityTasks")))
            return {201, r.body};
        if (t.startsWith(QLatin1String("/ReportServer/")))
            return {200, t.contains(QLatin1String("Format=PDF")) ? QByteArray("%PDF-1.4 fake") : QByteArray("PK fake docx")};
        return {404, "{}"};
    });

    // A copy whose manifest allows the fake server, with the settings the
    // Python plugin left behind.
    const QString root = m_dir.filePath(QStringLiteral("ifs-root"));
    const QString copy = root + QStringLiteral("/ifs-cloud");
    QDir().mkpath(copy);
    for (const QString& name : QDir(QStringLiteral(PN_REPO_ROOT) + QStringLiteral("/extras/ifs-cloud")).entryList(QDir::Files))
        QVERIFY(QFile::copy(QStringLiteral(PN_REPO_ROOT) + QStringLiteral("/extras/ifs-cloud/") + name, copy + QLatin1Char('/') + name));
    QFile manifestFile(copy + QStringLiteral("/plugin.json"));
    QVERIFY(manifestFile.open(QIODevice::ReadOnly));
    QJsonObject ifsManifest = QJsonDocument::fromJson(manifestFile.readAll()).object();
    manifestFile.close();
    QVERIFY(!ifsManifest.isEmpty());
    ifsManifest.insert(QStringLiteral("http"), QJsonArray{QStringLiteral("127.0.0.1")});
    QFile::remove(copy + QStringLiteral("/plugin.json"));
    writeFile(copy + QStringLiteral("/plugin.json"), QJsonDocument(ifsManifest).toJson());

    QSettings legacy(organization, QStringLiteral("PluginSettings"));
    legacy.clear();
    legacy.setValue(QStringLiteral("IFS Cloud/URL"), ifs.base());
    legacy.setValue(QStringLiteral("IFS Cloud/SyncTrackerItems"), QStringLiteral("true"));
    legacy.setValue(QStringLiteral("IFS Cloud/ReportServer"), QStringLiteral("127.0.0.1:%1").arg(ifs.port()));
    legacy.setValue(QStringLiteral("IFS Cloud/DomainUser"), QStringLiteral("CORP\\pm"));
    legacy.setValue(QStringLiteral("IFS Cloud/DomainPassword"), QStringLiteral("hunter2"));
    legacy.sync();

    // A signed-in token, so no browser is needed.
    const QByteArray claims = QByteArray(R"({"preferred_username":"pm@example.test"})").toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
    const QString token = QString::fromUtf8(json(QVariantMap{{QStringLiteral("format"), 2},
                                                             {QStringLiteral("client_id"), QStringLiteral("CCI_ProjectNotes")},
                                                             {QStringLiteral("server"), ifs.base() + QStringLiteral("|cciprod")},
                                                             {QStringLiteral("access_token"), QStringLiteral("h.") + QString::fromLatin1(claims) + QStringLiteral(".s")},
                                                             {QStringLiteral("expires_at"), QDateTime::currentSecsSinceEpoch() + 3600}}));
    FakeServices services;
    QHash<QString, QString> secretStore{{QStringLiteral("sso-token"), token}};
    const QString projectFolder = m_dir.filePath(QStringLiteral("ifs-project"));
    QDir().mkpath(projectFolder);
    // The status report is filed in this subfolder of a Teams project folder
    // (reached only through projectFiles); the tracker report folder is missing.
    QDir().mkpath(projectFolder + QStringLiteral("/Project Management/Status Reports"));
    PN::Comm::ProjectFolderStore projectFolderStore(nullptr);
    // What the report form and the recipient panel answer.
    QString delivery = QStringLiteral("Email the PDF");
    const QVariantMap jim {{QStringLiteral("name"), QStringLiteral("Jim Smith")}, {QStringLiteral("email"), QStringLiteral("jim@acme.example")}};
    const QVariantMap pat {{QStringLiteral("name"), QStringLiteral("Pat Engineer")}, {QStringLiteral("email"), QStringLiteral("pat@acme.example")}};
    QVariant chosenRecipients = QVariantMap{{QStringLiteral("to"), QVariantList{jim}}, {QStringLiteral("cc"), QVariantList{pat}},
                                            {QStringLiteral("bcc"), QVariantList{}}, {QStringLiteral("audienceId"), QStringLiteral("aud-1")}};
    services.handler = [&](const QString& method, const QVariantList& args, const Reply& reply) {
        if (method == QLatin1String("secrets.get")) { reply(secretStore.value(args.value(0).toString()), {}); return true; }
        if (method == QLatin1String("secrets.set")) { secretStore.insert(args.value(0).toString(), args.value(1).toString()); reply({}, {}); return true; }
        if (answerProjectFiles(projectFolderStore, projectFolder, QStringLiteral("teams"), method, args, reply)) return true;
        if (method == QLatin1String("app.projectFolder")) { reply(projectFolder, {}); return true; }
        if (method == QLatin1String("ui.showForm")) {
            reply(QVariantMap{{QStringLiteral("reportDate"), QStringLiteral("2026-10-01")}, {QStringLiteral("delivery"), delivery},
                              {QStringLiteral("keepWord"), false}, {QStringLiteral("display"), false}}, {});
            return true;
        }
        if (method == QLatin1String("email.chooseRecipients")) { reply(chosenRecipients, {}); return true; }
        if (method == QLatin1String("email.audiences")) { reply(QVariantList{}, {}); return true; }
        if (method == QLatin1String("email.compose")) { reply(QVariantMap{{QStringLiteral("status"), QStringLiteral("handed-off")}}, {}); return true; }
        if (method == QLatin1String("app.defaults")) { reply(QVariantMap{{QStringLiteral("projectManagerId"), QStringLiteral("person-mike")}}, {}); return true; }
        return false;
    };

    PluginRegistry registry(&services);
    registry.setPaths({root, m_dir.filePath(QStringLiteral("ifs-user")), m_dir.filePath(QStringLiteral("ifs-data")), m_dir.filePath(QStringLiteral("ifs-temp"))});
    registry.setDatabasePath(database);
    registry.setSettingsOrganization(organization);
    registry.setAppVersion(QStringLiteral(APP_VERSION_STRING));
    registry.setHotReload(false);
    QSignalSpy errors(&registry, &PluginRegistry::pluginError);
    registry.loadAll();
    const QString id = QStringLiteral("com.projectnotespro.ifs-cloud");
    QTRY_VERIFY2_WITH_TIMEOUT(registry.isRunning(id), qPrintable(registry.plugin(id).loadError + registry.plugin(id).lastError), 10000);

    // The password moved to the credential store; the shortcuts went to My
    // Shortcuts with the report server written in.
    QTRY_COMPARE(secretStore.value(QStringLiteral("DomainPassword")), QStringLiteral("hunter2"));
    QVERIFY(!QSettings(organization, QStringLiteral("PluginSettings")).contains(id + QStringLiteral("/DomainPassword")));
    // The Python plugin's group, with its clear-text copy, is gone too.
    QVERIFY(!QSettings(organization, QStringLiteral("PluginSettings")).childGroups().contains(QStringLiteral("IFS Cloud")));
    QTRY_COMPARE(QSettings(organization, QStringLiteral("PluginSettings"))
                     .value(QStringLiteral("com.projectnotespro.myshortcuts/shortcuts")).toList().size(), 14);
    const QString reportUrl = QSettings(organization, QStringLiteral("PluginSettings"))
                                  .value(QStringLiteral("com.projectnotespro.myshortcuts/shortcuts")).toList().last().toMap()
                                  .value(QStringLiteral("url")).toString();
    QVERIFY2(reportUrl.startsWith(QStringLiteral("http://127.0.0.1:%1/ReportServer/").arg(ifs.port())), qPrintable(reportUrl));
    int ifsMenus = 0;
    for (const QVariant& menu : registry.menusForEntity(QStringLiteral("projects")))
        ifsMenus += menu.toMap().value(QStringLiteral("pluginId")).toString() == id;
    QCOMPARE(ifsMenus, 2);   // Generate Status/Tracker Report

    registry.runMenu(id, QStringLiteral("import"), {}, {});
    QTRY_COMPARE_WITH_TIMEOUT(services.argsOf(id, QStringLiteral("ui.notify")).size(), 1, 15000);
    QVERIFY2(errors.isEmpty(), qPrintable(errors.isEmpty() ? QString() : errors.first().at(1).toString()));
    QVERIFY2(services.argsOf(id, QStringLiteral("ui.notify")).first().value(0).toString().contains(QStringLiteral("Imported 2")),
             qPrintable(services.argsOf(id, QStringLiteral("ui.notify")).first().value(0).toString()));

    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("ifs-check"));
        db.setDatabaseName(database);
        QVERIFY(db.open());
        QSqlQuery q(db);
        QVERIFY(q.exec(QStringLiteral("SELECT c.client_name, p.budget FROM projects p JOIN clients c ON c.id = p.client_id WHERE p.project_number = 'P5000'")));
        QVERIFY(q.next());
        QCOMPARE(q.value(0).toString(), QStringLiteral("Initech"));
        QCOMPARE(q.value(1).toDouble(), 4000.0);
        QVERIFY(q.exec(QStringLiteral("SELECT pp.role FROM project_people pp JOIN people p ON p.id = pp.people_id "
                                      "JOIN projects pr ON pr.id = pp.project_id WHERE p.name = 'Pat Engineer' AND pr.project_number = 'P5000'")));
        QVERIFY(q.next());
        QCOMPARE(q.value(0).toString(), QStringLiteral("Engineer"));
        QVERIFY(q.exec(QStringLiteral("SELECT i.item_name, i.priority, pe.name FROM item_tracker i JOIN people pe ON pe.id = i.assigned_to "
                                      "WHERE i.item_number = 'IFST100'")));
        QVERIFY2(q.next(), "the IFS task did not become a tracker item");
        QCOMPARE(q.value(0).toString(), QStringLiteral("Fix panel"));
        QCOMPARE(q.value(1).toString(), QStringLiteral("High"));
        QCOMPARE(q.value(2).toString(), QStringLiteral("Jim Smith"));
        q.finish();
        db.close();
    }
    QSqlDatabase::removeDatabase(QStringLiteral("ifs-check"));

    // Item 1 exists only in Project Notes, so it was created in IFS; item 2
    // is internal and stays out.
    QStringList created;
    for (const FakeHttpServer::Request& r : std::as_const(ifs.requests))
        if (r.method == "POST")
            created << QJsonDocument::fromJson(r.body).object().value(QStringLiteral("TaskId")).toString();
    QCOMPARE(created, QStringList{QStringLiteral("P40001")});
    for (const FakeHttpServer::Request& r : std::as_const(ifs.requests))
        if (!r.target.contains(QLatin1String("openid-configuration")))
            QVERIFY2(r.authorization.startsWith("Bearer "), qPrintable(r.target));

    // SSRS status report: downloaded with the domain account and emailed as PDF.
    const int requestsBefore = ifs.requests.size();
    const int callsBefore = services.calls.size();
    registry.runMenu(id, QStringLiteral("status-report"), QStringLiteral("projects"), QStringLiteral("project-p4000"));
    QElapsedTimer waited;
    waited.start();
    while (services.argsOf(id, QStringLiteral("ui.notify")).size() < 2 && waited.elapsed() < 15000)
        QTest::qWait(20);
    if (services.argsOf(id, QStringLiteral("ui.notify")).size() < 2) {
        for (int i = requestsBefore; i < ifs.requests.size(); ++i)
            qWarning() << "request" << ifs.requests.at(i).method << ifs.requests.at(i).target;
        for (int i = callsBefore; i < services.calls.size(); ++i)
            qWarning() << "call" << services.calls.at(i).method;
    }
    QCOMPARE(services.argsOf(id, QStringLiteral("ui.notify")).size(), 2);
    QVERIFY2(registry.plugin(id).lastError.isEmpty(), qPrintable(registry.plugin(id).lastError));
    const QList<QVariantList> composed = services.argsOf(id, QStringLiteral("email.compose"));
    QCOMPARE(composed.size(), 1);
    const QVariantMap message = composed.first().value(0).toMap();
    QCOMPARE(message.value(QStringLiteral("subject")).toString(), QStringLiteral("P4000 IT New Server Install Status Report 10/01/2026"));
    const QString pdf = message.value(QStringLiteral("attachments")).toList().value(0).toString();
    QFile pdfFile(pdf);
    QVERIFY2(pdfFile.open(QIODevice::ReadOnly), qPrintable(pdf));
    QCOMPARE(pdfFile.readAll(), QByteArray("%PDF-1.4 fake"));
    QFile filed(projectFolder + QStringLiteral("/Project Management/Status Reports/20261001 P4000 Status Report.pdf"));
    QVERIFY2(filed.open(QIODevice::ReadOnly), qPrintable(QDir(projectFolder + QStringLiteral("/Project Management/Status Reports")).entryList().join(QLatin1Char(','))));
    QCOMPARE(filed.readAll(), QByteArray("%PDF-1.4 fake"));
    // The recipient panel opened for the status report's audiences, and its
    // choice addressed the email.
    const QList<QVariantList> picked = services.argsOf(id, QStringLiteral("email.chooseRecipients"));
    QCOMPARE(picked.size(), 1);
    QCOMPARE(picked.first().value(0).toString(), QStringLiteral("project-p4000"));
    QCOMPARE(picked.first().value(1).toMap().value(QStringLiteral("workflow")).toString(), QStringLiteral("status-report"));
    QCOMPARE(message.value(QStringLiteral("to")).toList(), QVariantList{jim});
    QCOMPARE(message.value(QStringLiteral("cc")).toList(), QVariantList{pat});
    QVERIFY(message.value(QStringLiteral("bcc")).toList().isEmpty());
    QVERIFY(!message.contains(QStringLiteral("audienceId")));
    bool basicAuth = false;
    for (const FakeHttpServer::Request& r : std::as_const(ifs.requests))
        if (r.target.startsWith(QLatin1String("/ReportServer/")))
            basicAuth = r.authorization == "Basic " + QByteArray("CORP\\pm:hunter2").toBase64();
    QVERIFY(basicAuth);

    // SSRS tracker report: the Issues List report, filed and emailed the same way.
    const int trackerRequestsBefore = ifs.requests.size();
    registry.runMenu(id, QStringLiteral("tracker-report"), QStringLiteral("projects"), QStringLiteral("project-p4000"));
    QTRY_COMPARE_WITH_TIMEOUT(services.argsOf(id, QStringLiteral("ui.notify")).size(), 3, 15000);
    QVERIFY2(registry.plugin(id).lastError.isEmpty(), qPrintable(registry.plugin(id).lastError));
    const QList<QVariantList> trackerComposed = services.argsOf(id, QStringLiteral("email.compose"));
    QCOMPARE(trackerComposed.size(), 2);
    const QVariantMap trackerMessage = trackerComposed.last().value(0).toMap();
    QCOMPARE(trackerMessage.value(QStringLiteral("subject")).toString(), QStringLiteral("P4000 IT New Server Install Tracker Report 10/01/2026"));
    QVERIFY(trackerMessage.value(QStringLiteral("attachments")).toList().value(0).toString().endsWith(QLatin1String("20261001 P4000 Tracker Report.pdf")));
    bool issuesList = false;
    for (int i = trackerRequestsBefore; i < ifs.requests.size(); ++i)
        issuesList |= ifs.requests.at(i).target.contains(QLatin1String("Issues+List&ProjectId=P4000"));
    QVERIFY(issuesList);
    QCOMPARE(services.argsOf(id, QStringLiteral("email.chooseRecipients")).last().value(1).toMap().value(QStringLiteral("workflow")).toString(),
             QStringLiteral("tracker-items-report"));

    // Cancelling the recipient panel stops before the download.
    chosenRecipients = QVariant::fromValue(nullptr);
    const int cancelRequestsBefore = ifs.requests.size();
    registry.runMenu(id, QStringLiteral("status-report"), QStringLiteral("projects"), QStringLiteral("project-p4000"));
    QTRY_COMPARE_WITH_TIMEOUT(services.argsOf(id, QStringLiteral("email.chooseRecipients")).size(), 3, 15000);
    QTest::qWait(300);
    QCOMPARE(ifs.requests.size(), cancelRequestsBefore);
    QCOMPARE(services.argsOf(id, QStringLiteral("email.compose")).size(), 2);
    QCOMPARE(services.argsOf(id, QStringLiteral("ui.notify")).size(), 3);

    // A report that is not emailed never asks for recipients.
    delivery = QStringLiteral("Do not email");
    registry.runMenu(id, QStringLiteral("status-report"), QStringLiteral("projects"), QStringLiteral("project-p4000"));
    QTRY_COMPARE_WITH_TIMEOUT(services.argsOf(id, QStringLiteral("ui.notify")).size(), 4, 15000);
    QCOMPARE(services.argsOf(id, QStringLiteral("email.chooseRecipients")).size(), 3);
    QCOMPARE(services.argsOf(id, QStringLiteral("email.compose")).size(), 2);
    QVERIFY(errors.isEmpty());
}

// The IFS Cloud plugin's sign-in (sso.mjs) against a fake Keycloak: browser
// sign-in on a free port with PKCE and the identity provider hint, refresh
// token rotation, the keep-alive, the lock that keeps refreshes apart, an
// error callback, and sign-out with revocation.
void PluginHostTest::ifsCloudSignIn()
{
    const QString organization = QStringLiteral("ProjectNotesIfsSsoTest");
    QSettings(organization, QStringLiteral("PluginState")).clear();
    QSettings stored(organization, QStringLiteral("PluginSettings"));
    stored.clear();
    const QString id = QStringLiteral("ifs-sso-driver");

    auto json = [](const QVariant& v) { return QJsonDocument::fromVariant(v).toJson(QJsonDocument::Compact); };
    const QByteArray claims = QByteArray(R"({"preferred_username":"pm@example.test"})").toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
    const QString access = QStringLiteral("h.") + QString::fromLatin1(claims) + QStringLiteral(".s");
    const QByteArray invalidGrant = R"({"error":"invalid_grant","error_description":"Session not active"})";

    // The fake Keycloak. Access tokens expire on arrival, so every token()
    // call refreshes. A refresh token that was rotated away and is used again
    // means two refreshes overlapped.
    QString base;
    QString challenge, expectedRedirect;
    QStringList valid, retired, revoked, refreshesUsed;
    QByteArray codeExchange;
    QList<QByteArray> revocations;
    bool rotate = true, sessionDead = false, reused = false;
    int issued = 0;
    FakeHttpServer ifs([&](const FakeHttpServer::Request& r) -> QPair<int, QByteArray> {
        const QString t = r.target;
        if (t.contains(QLatin1String("/.well-known/openid-configuration")))
            return {200, json(QVariantMap{{QStringLiteral("authorization_endpoint"), base + QStringLiteral("/auth")},
                                          {QStringLiteral("token_endpoint"), base + QStringLiteral("/token")},
                                          {QStringLiteral("revocation_endpoint"), base + QStringLiteral("/revoke")}})};
        const QUrlQuery form(QString::fromUtf8(r.body));
        auto value = [&form](const char* key) { return form.queryItemValue(QString::fromLatin1(key), QUrl::FullyDecoded); };
        if (t == QLatin1String("/token")) {
            if (value("client_id") != QLatin1String("CCI_Test"))
                return {401, R"({"error":"invalid_client"})"};
            const QString grant = value("grant_type");
            if (grant == QLatin1String("authorization_code")) {
                codeExchange = r.body;
                const QByteArray verifier = value("code_verifier").toLatin1();
                const QString made = QString::fromLatin1(QCryptographicHash::hash(verifier, QCryptographicHash::Sha256)
                                                             .toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
                if (value("code") != QLatin1String("good") || value("redirect_uri") != expectedRedirect || made != challenge)
                    return {400, R"({"error":"invalid_grant"})"};
            } else if (grant == QLatin1String("refresh_token")) {
                const QString presented = value("refresh_token");
                refreshesUsed << presented;
                if (sessionDead)
                    revoked << presented;
                if (revoked.contains(presented))
                    return {400, invalidGrant};
                if (!valid.contains(presented)) {
                    reused |= retired.contains(presented);
                    return {400, invalidGrant};
                }
                if (rotate) {
                    valid.removeAll(presented);
                    retired << presented;
                }
            } else {
                return {400, R"({"error":"unsupported_grant_type"})"};
            }
            QVariantMap answer{{QStringLiteral("access_token"), access}, {QStringLiteral("token_type"), QStringLiteral("Bearer")},
                               {QStringLiteral("expires_in"), 5}, {QStringLiteral("refresh_expires_in"), 7200},
                               {QStringLiteral("scope"), QStringLiteral("openid")}};
            if (grant == QLatin1String("authorization_code") || rotate) {
                const QString next = QStringLiteral("rt%1").arg(++issued);
                valid << next;
                answer.insert(QStringLiteral("refresh_token"), next);
            }
            return {200, json(answer)};
        }
        if (t == QLatin1String("/revoke")) {
            revocations << r.body;
            revoked << value("token");
            valid.removeAll(value("token"));
            return {200, ""};
        }
        if (t.contains(QLatin1String("Reference_FndUser")))
            return {200, json(QVariantMap{{QStringLiteral("value"), QVariantList{QVariantMap{{QStringLiteral("Identity"), QStringLiteral("PMUSER")}}}}})};
        return {404, "{}"};
    });
    base = ifs.base();

    const QString root = m_dir.filePath(QStringLiteral("ifs-sso-root"));
    const QString folder = root + QStringLiteral("/ifs-sso-driver");
    writeFile(folder + QStringLiteral("/plugin.json"),
              manifest(id, {QStringLiteral("http"), QStringLiteral("auth.browser")}, QStringLiteral(R"(, "http": ["127.0.0.1"])")));
    writeFile(folder + QStringLiteral("/main.mjs"), fixture(QStringLiteral("ifs-sso-driver.mjs")));
    QFile sso(QStringLiteral(PN_REPO_ROOT) + QStringLiteral("/extras/ifs-cloud/sso.mjs"));
    QVERIFY(sso.open(QIODevice::ReadOnly));
    writeFile(folder + QStringLiteral("/sso.mjs"), sso.readAll());

    stored.setValue(id + QStringLiteral("/URL"), base + QStringLiteral("/"));
    stored.setValue(id + QStringLiteral("/ClientId"), QStringLiteral("CCI_Test"));
    stored.setValue(id + QStringLiteral("/IdpHint"), QStringLiteral("AzureIDP"));
    stored.sync();

    // A sign-in saved by plugin 2.3 (CCI_public, no format) counts as none.
    FakeServices services;
    QHash<QString, QString> secretStore{{QStringLiteral("sso-token"), QString::fromUtf8(json(QVariantMap{
        {QStringLiteral("access_token"), access}, {QStringLiteral("expires_at"), QDateTime::currentSecsSinceEpoch() + 3600},
        {QStringLiteral("refresh_token"), QStringLiteral("old")}}))}};
    QStringList opened;
    services.handler = [&](const QString& method, const QVariantList& args, const Reply& reply) {
        if (method == QLatin1String("secrets.get")) {
            const QString key = args.value(0).toString();
            reply(secretStore.contains(key) ? QVariant(secretStore.value(key)) : QVariant::fromValue(nullptr), {});
            return true;
        }
        if (method == QLatin1String("secrets.set")) { secretStore.insert(args.value(0).toString(), args.value(1).toString()); reply({}, {}); return true; }
        if (method == QLatin1String("secrets.remove")) { secretStore.remove(args.value(0).toString()); reply({}, {}); return true; }
        if (method == QLatin1String("ui.openUrl")) { opened << args.value(0).toString(); reply({}, {}); return true; }
        return false;
    };

    PluginRegistry registry(&services);
    registry.setPaths({root, m_dir.filePath(QStringLiteral("ifs-sso-user")), m_dir.filePath(QStringLiteral("ifs-sso-data")),
                       m_dir.filePath(QStringLiteral("ifs-sso-temp"))});
    registry.setDatabasePath(m_database);
    registry.setSettingsOrganization(organization);
    registry.setAppVersion(QStringLiteral(APP_VERSION_STRING));
    registry.setHotReload(false);
    registry.loadAll();
    QTRY_VERIFY2_WITH_TIMEOUT(registry.isRunning(id), qPrintable(registry.plugin(id).loadError + registry.plugin(id).lastError), 10000);

    auto runDriver = [&](const QString& menuId) {
        const int before = services.messageCount(id);
        registry.runMenu(id, menuId, {}, {});
        QElapsedTimer timer;
        timer.start();
        while (services.messageCount(id) == before && timer.elapsed() < 15000)
            QTest::qWait(10);
        return services.messageCount(id) == before ? QJsonObject() : services.lastMessage(id);
    };
    auto result = [](const QJsonObject& message) { return message.value(QStringLiteral("result")); };
    auto callback = [](quint16 port, const QByteArray& path) {
        QTcpSocket socket;
        socket.connectToHost(QHostAddress::LocalHost, port);
        if (!socket.waitForConnected(3000))
            return QByteArray("no connection");
        socket.write("GET " + path + " HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
        QByteArray response;
        QElapsedTimer timer;
        timer.start();
        while (socket.state() == QAbstractSocket::ConnectedState && timer.elapsed() < 3000) {
            QCoreApplication::processEvents();
            if (socket.waitForReadyRead(50))
                response += socket.readAll();
        }
        return response + socket.readAll();
    };
    // Waits for the next browser sign-in and answers it with `query`
    // (state is added). Returns the sign-in URL's query.
    auto answerSignIn = [&](const QByteArray& query) {
        const int before = opened.size();
        QElapsedTimer timer;
        timer.start();
        while (opened.size() == before && timer.elapsed() < 10000)
            QTest::qWait(10);
        if (opened.size() == before)
            return QUrlQuery();
        const QUrlQuery signIn(QUrl(opened.last()));
        challenge = signIn.queryItemValue(QStringLiteral("code_challenge"));
        expectedRedirect = signIn.queryItemValue(QStringLiteral("redirect_uri"), QUrl::FullyDecoded);
        const QUrl redirect(expectedRedirect);
        callback(quint16(redirect.port()), redirect.path().toLatin1() + "?" + query + "&state="
                     + QUrl::toPercentEncoding(signIn.queryItemValue(QStringLiteral("state"), QUrl::FullyDecoded)));
        return signIn;
    };

    // 1. Browser sign-in while another program holds port 8080.
    QTcpServer taken;
    const bool holds8080 = taken.listen(QHostAddress::LocalHost, 8080);
    const int beforeFirst = services.messageCount(id);
    registry.runMenu(id, QStringLiteral("token"), {}, {});
    const QUrlQuery signIn = answerSignIn("code=good");
    QVERIFY2(!signIn.isEmpty(), "the browser sign-in did not open");
    QVERIFY(QUrl(opened.last()).toString().startsWith(base + QStringLiteral("/auth?")));
    QCOMPARE(signIn.queryItemValue(QStringLiteral("client_id")), QStringLiteral("CCI_Test"));
    QCOMPARE(signIn.queryItemValue(QStringLiteral("response_type")), QStringLiteral("code"));
    QCOMPARE(signIn.queryItemValue(QStringLiteral("scope")), QStringLiteral("openid"));
    QCOMPARE(signIn.queryItemValue(QStringLiteral("kc_idp_hint")), QStringLiteral("AzureIDP"));
    QCOMPARE(signIn.queryItemValue(QStringLiteral("code_challenge_method")), QStringLiteral("S256"));
    QVERIFY(!challenge.isEmpty());
    const QUrl redirect(expectedRedirect);
    QCOMPARE(redirect.host(), QStringLiteral("127.0.0.1"));
    QCOMPARE(redirect.path(), QStringLiteral("/callback"));
    if (holds8080)
        QVERIFY(redirect.port() != 8080);
    QTRY_VERIFY_WITH_TIMEOUT(services.messageCount(id) > beforeFirst, 15000);
    QJsonObject r = services.lastMessage(id);
    QVERIFY2(r.value(QStringLiteral("ok")).toBool(), qPrintable(QJsonDocument(r).toJson()));
    QCOMPARE(result(r).toObject().value(QStringLiteral("token")).toString(), access);
    QCOMPARE(result(r).toObject().value(QStringLiteral("user")).toString(), QStringLiteral("PMUSER"));
    QVERIFY(result(r).toObject().value(QStringLiteral("keepAlive")).toBool());
    taken.close();
    // The old sign-in was never tried; the code went back with its verifier.
    QVERIFY(!refreshesUsed.contains(QStringLiteral("old")));
    QVERIFY(QUrlQuery(QString::fromUtf8(codeExchange)).hasQueryItem(QStringLiteral("code_verifier")));
    auto saved = [&secretStore] { return QJsonDocument::fromJson(secretStore.value(QStringLiteral("sso-token")).toUtf8()).object(); };
    QCOMPARE(saved().value(QStringLiteral("format")).toInt(), 2);
    QCOMPARE(saved().value(QStringLiteral("client_id")).toString(), QStringLiteral("CCI_Test"));
    QCOMPARE(saved().value(QStringLiteral("server")).toString(), base + QStringLiteral("|cciprod"));
    QCOMPARE(saved().value(QStringLiteral("refresh_token")).toString(), QStringLiteral("rt1"));

    // 2. The keep-alive refreshes and saves the rotated refresh token.
    r = runDriver(QStringLiteral("keepAlive"));
    QVERIFY2(result(r).toBool(), qPrintable(QJsonDocument(r).toJson()));
    QCOMPARE(saved().value(QStringLiteral("refresh_token")).toString(), QStringLiteral("rt2"));

    // 3. A refresh that sends no new refresh token keeps the old one.
    rotate = false;
    r = runDriver(QStringLiteral("keepAlive"));
    QVERIFY(result(r).toBool());
    QCOMPARE(saved().value(QStringLiteral("refresh_token")).toString(), QStringLiteral("rt2"));
    rotate = true;

    // 4. Refreshes that start together run one after another.
    r = runDriver(QStringLiteral("concurrent"));
    QVERIFY2(r.value(QStringLiteral("ok")).toBool(), qPrintable(QJsonDocument(r).toJson()));
    QCOMPARE(result(r).toObject().value(QStringLiteral("first")).toString(), access);
    QVERIFY(result(r).toObject().value(QStringLiteral("alive")).toBool());
    QCOMPARE(result(r).toObject().value(QStringLiteral("third")).toString(), access);
    QVERIFY2(!reused, qPrintable(refreshesUsed.join(QLatin1Char(','))));

    // 5. The session ends: the keep-alive says so once and opens no browser.
    sessionDead = true;
    const int openedBefore = opened.size();
    r = runDriver(QStringLiteral("keepAlive"));
    QVERIFY(r.value(QStringLiteral("ok")).toBool());
    QVERIFY(!result(r).toBool());
    r = runDriver(QStringLiteral("keepAlive"));
    QVERIFY(!result(r).toBool());
    QCOMPARE(services.argsOf(id, QStringLiteral("ui.notify")).size(), 1);
    QCOMPARE(opened.size(), openedBefore);

    // 6. The next token() opens the browser; the server refuses the sign-in.
    sessionDead = false;
    const int beforeRefused = services.messageCount(id);
    registry.runMenu(id, QStringLiteral("token"), {}, {});
    QVERIFY(!answerSignIn("error=access_denied&error_description=Denied").isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(services.messageCount(id) > beforeRefused, 15000);
    r = services.lastMessage(id);
    QVERIFY2(r.value(QStringLiteral("ok")).toBool(), qPrintable(QJsonDocument(r).toJson()));
    QVERIFY(result(r).toObject().value(QStringLiteral("token")).isNull());
    // After a failed sign-in the browser waits an hour.
    r = runDriver(QStringLiteral("token"));
    QVERIFY(result(r).toObject().value(QStringLiteral("token")).isNull());
    QCOMPARE(opened.size(), openedBefore + 1);

    // 7. Signed in again, then signed out: the saved sign-in is gone, the
    // keep-alive stops, and IFS is asked to revoke the refresh token.
    runDriver(QStringLiteral("reset"));
    const int beforeAgain = services.messageCount(id);
    registry.runMenu(id, QStringLiteral("token"), {}, {});
    QVERIFY(!answerSignIn("code=good").isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(services.messageCount(id) > beforeAgain, 15000);
    QCOMPARE(result(services.lastMessage(id)).toObject().value(QStringLiteral("token")).toString(), access);
    const QString lastRefresh = saved().value(QStringLiteral("refresh_token")).toString();
    QVERIFY(!lastRefresh.isEmpty());
    r = runDriver(QStringLiteral("signOut"));
    QVERIFY(result(r).toObject().value(QStringLiteral("signedOut")).toBool());
    QVERIFY(!result(r).toObject().value(QStringLiteral("keepAlive")).toBool());
    QVERIFY(!secretStore.contains(QStringLiteral("sso-token")));
    QTRY_COMPARE_WITH_TIMEOUT(revocations.size(), 1, 10000);
    const QUrlQuery revocation(QString::fromUtf8(revocations.first()));
    QCOMPARE(revocation.queryItemValue(QStringLiteral("token")), lastRefresh);
    QCOMPARE(revocation.queryItemValue(QStringLiteral("token_type_hint")), QStringLiteral("refresh_token"));
    QCOMPARE(revocation.queryItemValue(QStringLiteral("client_id")), QStringLiteral("CCI_Test"));
    // Nothing is left to keep alive.
    r = runDriver(QStringLiteral("keepAlive"));
    QVERIFY(r.value(QStringLiteral("ok")).toBool());
    QVERIFY(!result(r).toBool());
    QVERIFY2(registry.plugin(id).lastError.isEmpty(), qPrintable(registry.plugin(id).lastError));
}

// Copies the IFS Cloud and My Shortcuts plugins into a fresh plugin folder.
static bool copyIfsAndMyShortcuts(const QString& root)
{
    const QList<QPair<QString, QString>> plugins {{QStringLiteral("/extras/ifs-cloud"), QStringLiteral("/ifs-cloud")},
                                                  {QStringLiteral("/plugins/myshortcuts"), QStringLiteral("/myshortcuts")}};
    for (const auto& [from, to] : plugins) {
        const QString source = QStringLiteral(PN_REPO_ROOT) + from;
        QDir().mkpath(root + to);
        for (const QString& name : QDir(source).entryList(QDir::Files))
            if (!QFile::copy(source + QLatin1Char('/') + name, root + to + QLatin1Char('/') + name))
                return false;
    }
    return true;
}

// A fresh install, with no settings from the Python plugin, gets every IFS
// shortcut in My Shortcuts, with the default address and report server
// written in. Each is added once: one the user deletes stays deleted.
void PluginHostTest::ifsCloudDefaultShortcuts()
{
    const QString database = m_dir.filePath(QStringLiteral("ifs-defaults.db"));
    QVERIFY(QFile::copy(m_pristine, database));
    const QString organization = QStringLiteral("ProjectNotesIfsDefaultsTest");
    QSettings(organization, QStringLiteral("PluginState")).clear();
    QSettings(organization, QStringLiteral("PluginSettings")).clear();

    const QString root = m_dir.filePath(QStringLiteral("ifs-defaults-root"));
    QVERIFY(copyIfsAndMyShortcuts(root));

    FakeServices services;
    PluginRegistry registry(&services);
    registry.setPaths({root, m_dir.filePath(QStringLiteral("ifs-defaults-user")), m_dir.filePath(QStringLiteral("ifs-defaults-data")),
                       m_dir.filePath(QStringLiteral("ifs-defaults-temp"))});
    registry.setDatabasePath(database);
    registry.setSettingsOrganization(organization);
    registry.setAppVersion(QStringLiteral(APP_VERSION_STRING));
    registry.setHotReload(false);
    registry.loadAll();
    const QString id = QStringLiteral("com.projectnotespro.ifs-cloud");
    const QString shortcutsId = QStringLiteral("com.projectnotespro.myshortcuts");
    QTRY_VERIFY2_WITH_TIMEOUT(registry.isRunning(id), qPrintable(registry.plugin(id).loadError + registry.plugin(id).lastError), 10000);
    QTRY_VERIFY2_WITH_TIMEOUT(registry.isRunning(shortcutsId), qPrintable(registry.plugin(shortcutsId).loadError), 10000);

    auto menusOf = [&registry](const QString& pluginId, const QString& entity) {
        int n = 0;
        for (const QVariant& menu : registry.menusForEntity(entity))
            n += menu.toMap().value(QStringLiteral("pluginId")).toString() == pluginId;
        return n;
    };
    QTRY_COMPARE(menusOf(shortcutsId, QStringLiteral("projects")), 6 + 7);   // IFS pages, reports
    QCOMPARE(menusOf(shortcutsId, QStringLiteral("contacts")), 1);            // Open Time Entry
    QCOMPARE(menusOf(id, QStringLiteral("projects")), 2);                     // Generate Status/Tracker Report
    QCOMPARE(menusOf(id, QStringLiteral("contacts")), 0);

    QSettings stored(organization, QStringLiteral("PluginSettings"));
    QCOMPARE(stored.value(id + QStringLiteral("/URL")).toString(), QStringLiteral("https://ifs.cornerstonecontrols.com"));
    QCOMPARE(stored.value(id + QStringLiteral("/ReportServer")).toString(), QStringLiteral("indvifsbi05"));
    QVERIFY(!stored.contains(id + QStringLiteral("/Shortcuts")));
    QVariantList rows = stored.value(shortcutsId + QStringLiteral("/shortcuts")).toList();
    QCOMPARE(rows.size(), 14);
    const QVariantMap first = rows.first().toMap();
    QCOMPARE(first.value(QStringLiteral("menu")).toString(), QStringLiteral("Open Time Entry"));
    QCOMPARE(first.value(QStringLiteral("addedBy")).toString(), id);
    QVERIFY2(first.value(QStringLiteral("url")).toString().startsWith(QStringLiteral("https://ifs.cornerstonecontrols.com/main/")),
             qPrintable(first.value(QStringLiteral("url")).toString()));
    QVERIFY(first.value(QStringLiteral("url")).toString().contains(QStringLiteral("{{ contacts.name }}")));
    QVERIFY(rows.last().toMap().value(QStringLiteral("url")).toString().startsWith(QStringLiteral("http://indvifsbi05/ReportServer/")));

    // The user deletes one in My Shortcuts; IFS starting over does not add it back.
    rows.removeFirst();
    stored.setValue(shortcutsId + QStringLiteral("/shortcuts"), rows);
    stored.sync();
    registry.notifySettingsChanged(shortcutsId, {QStringLiteral("shortcuts")});
    QTRY_COMPARE(menusOf(shortcutsId, QStringLiteral("contacts")), 0);
    registry.notifySettingsChanged(id, {QStringLiteral("ReportServer")});
    QTest::qWait(300);
    QCOMPARE(stored.value(shortcutsId + QStringLiteral("/shortcuts")).toList().size(), 13);
    QCOMPARE(menusOf(shortcutsId, QStringLiteral("contacts")), 0);
}

// IFS Cloud 2.1 kept its shortcuts in its own settings. They move to My
// Shortcuts once: the user's list replaces the defaults, a row My Shortcuts
// already has is not repeated, and a row that needs the empty report server
// waits until it is filled in.
void PluginHostTest::ifsCloudMovesShortcuts()
{
    const QString database = m_dir.filePath(QStringLiteral("ifs-moves.db"));
    QVERIFY(QFile::copy(m_pristine, database));
    const QString organization = QStringLiteral("ProjectNotesIfsMovesTest");
    QSettings(organization, QStringLiteral("PluginState")).clear();
    const QString id = QStringLiteral("com.projectnotespro.ifs-cloud");
    const QString shortcutsId = QStringLiteral("com.projectnotespro.myshortcuts");
    auto row = [](const QString& menu, const QString& submenu, const QString& url) {
        return QVariantMap{{QStringLiteral("menu"), menu}, {QStringLiteral("submenu"), submenu},
                           {QStringLiteral("entity"), QStringLiteral("projects")}, {QStringLiteral("url"), url}};
    };
    {
        QSettings stored(organization, QStringLiteral("PluginSettings"));
        stored.clear();
        stored.setValue(id + QStringLiteral("/URL"), QStringLiteral("https://ifs.example.test/"));
        stored.setValue(id + QStringLiteral("/ReportServer"), QString());
        stored.setValue(id + QStringLiteral("/Shortcuts"), QVariantList{
            row(QStringLiteral("Open Project"), QStringLiteral("IFS Cloud"), QStringLiteral("{{ ifs.address }}/project?{{ projects.project_number }}")),
            row(QStringLiteral("Custom Page"), QStringLiteral("IFS Cloud"), QStringLiteral("{{ ifs.address }}/custom")),
            row(QStringLiteral("Project Report"), QStringLiteral("Reports"), QStringLiteral("http://{{ ifs.reportServer }}/report"))});
        // The same menu, from the Python My Shortcuts defaults.
        stored.setValue(shortcutsId + QStringLiteral("/shortcuts"), QVariantList{
            row(QStringLiteral("open project"), QStringLiteral("IFS Cloud"), QStringLiteral("https://old.example.test/project"))});
        stored.sync();
    }

    const QString root = m_dir.filePath(QStringLiteral("ifs-moves-root"));
    QVERIFY(copyIfsAndMyShortcuts(root));
    FakeServices services;
    PluginRegistry registry(&services);
    registry.setPaths({root, m_dir.filePath(QStringLiteral("ifs-moves-user")), m_dir.filePath(QStringLiteral("ifs-moves-data")),
                       m_dir.filePath(QStringLiteral("ifs-moves-temp"))});
    registry.setDatabasePath(database);
    registry.setSettingsOrganization(organization);
    registry.setAppVersion(QStringLiteral(APP_VERSION_STRING));
    registry.setHotReload(false);
    registry.loadAll();
    QTRY_VERIFY2_WITH_TIMEOUT(registry.isRunning(id), qPrintable(registry.plugin(id).loadError + registry.plugin(id).lastError), 10000);

    QSettings stored(organization, QStringLiteral("PluginSettings"));
    auto urls = [&stored, &shortcutsId] {
        QStringList out;
        for (const QVariant& r : stored.value(shortcutsId + QStringLiteral("/shortcuts")).toList())
            out << r.toMap().value(QStringLiteral("url")).toString();
        return out;
    };
    QTRY_COMPARE(urls(), (QStringList{QStringLiteral("https://old.example.test/project"), QStringLiteral("https://ifs.example.test/custom")}));
    QTRY_COMPARE(stored.value(id + QStringLiteral("/Shortcuts")).toList().size(), 1);   // Project Report waits

    stored.setValue(id + QStringLiteral("/ReportServer"), QStringLiteral("reports.example.test"));
    stored.sync();
    registry.notifySettingsChanged(id, {QStringLiteral("ReportServer")});
    QTRY_COMPARE(urls().size(), 3);
    QCOMPARE(urls().last(), QStringLiteral("http://reports.example.test/report"));
    QTRY_VERIFY(!stored.contains(id + QStringLiteral("/Shortcuts")));
}

int main(int argc, char** argv)
{
    QCoreApplication application(argc, argv);
    PluginHostTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_pluginhost.moc"
