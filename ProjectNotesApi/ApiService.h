// Copyright (C) 2026 Paul McKinney
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "ApiTypes.h"

#include <QDateTime>
#include <QHash>
#include <QObject>
#include <QSet>

#include <functional>
#include <memory>

class QSqlQuery;
class SqlQueryModel;

namespace PN::Plugins {
class DataService;
struct PluginError;
}

namespace PN::Api {

struct ApiField;

// The API's methods, over the plugin DataService. It owns its own database
// connection and must live on one thread (ApiServer gives it a worker thread).
//
// DataService's write rules come from XML import: a create updates a row that
// matches a unique key, and an update inserts a row that does not exist. Here a
// create never changes an existing record and an update never makes a new one.
class ApiService final : public QObject {
    Q_OBJECT
public:
    struct Config {
        QString databasePath;
        QString profile;
        QString appVersion;
    };

    explicit ApiService(Config config, QObject* parent = nullptr);
    ~ApiService() override;

    bool open(QString* error);
    void close();

    // Runs one method from the catalog. Never throws.
    ApiResult call(const QString& method, const QJsonObject& params, const QString& client);

    // For tests: the clock used for duplicate detection and deletion records.
    void setClock(std::function<QDateTime()> clock) { m_clock = std::move(clock); }

private:
    struct Row { QString table; QString id; };   // stored table name

    QJsonObject dispatch(const QString& method, const QJsonObject& params, const QString& client);

    // Methods
    QJsonObject appInfo();
    QJsonObject search(const QJsonObject& p);
    QJsonObject projectsList(const QJsonObject& p);
    QJsonObject projectsGet(const QJsonObject& p);
    QJsonObject notesList(const QJsonObject& p);
    QJsonObject notesGet(const QJsonObject& p);
    QJsonObject notesCreate(const QJsonObject& p);
    QJsonObject notesAppend(const QJsonObject& p);
    QJsonObject itemsList(const QJsonObject& p);
    QJsonObject itemsGet(const QJsonObject& p);
    QJsonObject itemsCreate(const QJsonObject& p);
    QJsonObject itemsUpdate(const QJsonObject& p);
    QJsonObject itemsComment(const QJsonObject& p);
    QJsonObject contactsList(const QJsonObject& p);
    QJsonObject contactsGet(const QJsonObject& p);
    QJsonObject contactsCreate(const QJsonObject& p);
    QJsonObject contactsUpdate(const QJsonObject& p);
    QJsonObject companiesList(const QJsonObject& p);
    QJsonObject recordsDelete(const QJsonObject& p, const QString& client);
    QJsonObject recordsRestore(const QJsonObject& p);
    QJsonObject deletionsList(const QJsonObject& p);

    // Reading
    QVariantList list(const QString& entity, const QVariantMap& query);
    QVariantMap find(const QString& entity, const QVariantMap& where);
    // The record with exactly this ID, or an empty map.
    QVariantMap byId(const QString& entity, const QString& id);
    QVariantMap record(const QString& entity, const QString& id);
    QJsonObject page(const QString& key, const QString& entity, QVariantMap query, const QJsonObject& p);
    QJsonArray shapeAll(const QString& entity, const QVariantMap& query);
    QJsonObject shape(const QString& entity, const QVariantMap& record);
    QString revision(const QString& entity, const QVariantMap& record);
    QVariantList idsMatching(const QString& entity, const QStringList& columns, const QString& text);
    // Resolves an ID, or an exact display value, to a record's ID.
    QString resolve(const QString& entity, const QString& reference, const QString& param);
    QString liveContact(const QString& id);

    // Writing
    QJsonObject write(const std::function<QJsonObject()>& work);
    QJsonObject create(const QString& method, const QString& key, const QString& entity, const QJsonObject& p,
                       const std::function<QString()>& work);
    QVariantMap checked(const QString& entity, const QString& id, const QString& revision);
    QString save(const QString& entity, QVariantMap record);
    QJsonObject saved(const QString& key, const QString& entity, const QString& id);
    void requireFree(const QString& entity, const QVariantMap& where, const QString& exceptId, const QString& param,
                     const QString& message);
    QVariantMap publishDefaults(const QString& entity, const QVariantMap& stored);
    QJsonObject countByEntity(const QList<Row>& rows) const;
    // Editable references of deleted rows to records that are neither live nor
    // in `rows`: row index -> {column, target}.
    QHash<int, QList<QPair<QString, Row>>> brokenReferences(const QList<Row>& rows);
    QString labelOf(const Row& row);
    bool isLive(const Row& row);
    std::shared_ptr<SqlQueryModel> model(const QString& table);
    QVariantList sqlRow(const QString& sql, const QVariantList& bindings);
    QList<QVariantList> sqlRows(const QString& sql, const QVariantList& bindings);
    void check(const PN::Plugins::PluginError& error);

    Config m_config;
    std::unique_ptr<PN::Plugins::DataService> m_data;
    QHash<QString, QStringList> m_editable;             // entity -> columns a revision covers
    QHash<QString, std::shared_ptr<SqlQueryModel>> m_models;
    QVariantList m_changes;
    struct Recent { QDateTime at; QString id; };
    QHash<QByteArray, Recent> m_recent;                 // creates, for repeated calls
    std::function<QDateTime()> m_clock;
};

} // namespace PN::Api
