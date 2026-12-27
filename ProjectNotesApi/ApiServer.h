// Copyright (C) 2026 Paul McKinney
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "ApiTypes.h"

#include <QHash>
#include <QLocalServer>
#include <QObject>
#include <QPointer>
#include <QQueue>
#include <QThread>

class QLocalSocket;

namespace PN::Api {

class ApiService;

// Listens on a local socket only the current user can open, and speaks
// JSON-RPC 2.0, one message per line. Lives on the GUI thread; the methods run
// one at a time on a worker thread that owns the ApiService.
class ApiServer final : public QObject {
    Q_OBJECT
public:
    struct Config {
        QString databasePath;
        QString dataFolder;     // where api-endpoint.json goes
        QString profile;
        QString appVersion;
        QString socketName;     // empty = the standard name
    };

    static constexpr int kMaxConnections = 16;
    static constexpr int kMaxQueued = 8;            // waiting requests per connection
    static constexpr int kMaxRequestBytes = 1024 * 1024;

    explicit ApiServer(QObject* parent = nullptr);
    ~ApiServer() override;

    bool start(const Config& config, QString* error);
    // Lets a call in progress finish, closes every connection and removes the
    // endpoint file.
    void stop();
    bool isListening() const { return m_server.isListening(); }
    QString fullServerName() const { return m_server.fullServerName(); }

signals:
    // About to change an existing record (published entity name). Whatever the
    // user has typed into that record should be saved before this returns.
    void aboutToWrite(const QString& entity, const QString& id);
    // Rows a call wrote: {table, key, operation} maps with stored table names.
    void rowsChanged(const QVariantList& changes);

private:
    struct Connection {
        QByteArray buffer;
        QString client;         // empty until api.hello
        int queued = 0;
    };
    struct Request {
        QPointer<QLocalSocket> socket;
        QJsonValue id;
        QString method;
        QJsonObject params;
        QString client;
    };

    void accept();
    void read(QLocalSocket* socket);
    void handleLine(QLocalSocket* socket, const QByteArray& line);
    void runNext();
    void finish(const Request& request, const ApiResult& result);
    void log(const Request& request, const ApiResult& result) const;
    static void send(QLocalSocket* socket, QJsonObject message);
    static void sendError(QLocalSocket* socket, const QJsonValue& id, int code, const QString& message, const QJsonObject& data = {});

    Config m_config;
    QLocalServer m_server;
    QHash<QLocalSocket*, Connection> m_connections;
    QQueue<Request> m_queue;
    bool m_running = false;     // a method is on the worker thread
    int m_session = 0;          // tells a late result from before a restart
    QThread m_thread;
    ApiService* m_service = nullptr;
};

} // namespace PN::Api
