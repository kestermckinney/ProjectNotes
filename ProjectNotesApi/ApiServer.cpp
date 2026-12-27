// Copyright (C) 2026 Paul McKinney
// SPDX-License-Identifier: GPL-3.0-only

#include "ApiServer.h"
#include "ApiCatalog.h"
#include "ApiEndpoint.h"
#include "ApiService.h"

#include "QLogger.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLocalSocket>

using namespace QLogger;

namespace PN::Api {
namespace {

// JSON-RPC 2.0 error codes. Everything the methods report uses kMethodError,
// with the documented code in "data".
constexpr int kParseError = -32700;
constexpr int kInvalidRequest = -32600;
constexpr int kUnknownMethod = -32601;
constexpr int kMethodError = -32000;

QString hello() { return QStringLiteral("api.hello"); }

// The existing record a method changes, if it names one.
QString targetEntity(const QString& method, const QJsonObject& params)
{
    if (method == QLatin1String("notes.append")) return QStringLiteral("project_notes");
    if (method == QLatin1String("items.update") || method == QLatin1String("items.comment")) return QStringLiteral("item_tracker");
    if (method == QLatin1String("contacts.update")) return QStringLiteral("contacts");
    if (method == QLatin1String("records.delete")) return params.value(QStringLiteral("entity")).toString();
    return {};
}

} // namespace

ApiServer::ApiServer(QObject* parent)
    : QObject(parent)
{
    m_thread.setObjectName(QStringLiteral("LocalApi"));
    connect(&m_server, &QLocalServer::newConnection, this, &ApiServer::accept);
}

ApiServer::~ApiServer() { stop(); }

bool ApiServer::start(const Config& config, QString* error)
{
    stop();
    m_config = config;
    const QString name = config.socketName.isEmpty() ? Endpoint::socketName(config.dataFolder, config.profile) : config.socketName;

    {
        // A socket file left by a crash is replaced; a live one is not.
        QLocalSocket probe;
        probe.connectToServer(name);
        if (probe.waitForConnected(200)) {
            *error = tr("Another copy of Project Notes is already offering the API.");
            return false;
        }
    }
    QLocalServer::removeServer(name);
    if (QDir::isAbsolutePath(name) && !QDir().mkpath(QFileInfo(name).absolutePath())) {
        *error = tr("The folder for the API's socket could not be created.");
        return false;
    }

    m_service = new ApiService({config.databasePath, config.profile, config.appVersion});
    m_service->moveToThread(&m_thread);
    m_thread.start();
    bool opened = false;
    QMetaObject::invokeMethod(m_service, [&] { opened = m_service->open(error); }, Qt::BlockingQueuedConnection);

    m_server.setSocketOptions(QLocalServer::UserAccessOption);
    if (opened && !m_server.listen(name)) {
        *error = m_server.errorString();
        opened = false;
    }
    if (opened && !Endpoint::write(config.dataFolder, config.profile, config.appVersion, m_server.fullServerName(), error))
        opened = false;
    if (!opened) {
        const QString reason = *error;
        stop();
        *error = reason;
        return false;
    }
    QLog_Info(CONSOLELOG, QStringLiteral("[API] Listening."));
    return true;
}

void ApiServer::stop()
{
    ++m_session;
    const bool wasListening = m_server.isListening();
    m_server.close();
    m_queue.clear();
    m_running = false;
    if (m_service) {
        // Runs after the call in progress, on the thread that owns the connection.
        QMetaObject::invokeMethod(m_service, [service = m_service] { service->close(); }, Qt::BlockingQueuedConnection);
        m_thread.quit();
        m_thread.wait();
        delete m_service;
        m_service = nullptr;
    }
    const QList<QLocalSocket*> sockets = m_connections.keys();
    m_connections.clear();
    for (QLocalSocket* socket : sockets) {
        socket->disconnect(this);
        socket->disconnectFromServer();
        socket->deleteLater();
    }
    if (wasListening) {
        Endpoint::remove(m_config.dataFolder);
        QLog_Info(CONSOLELOG, QStringLiteral("[API] Stopped."));
    }
}

void ApiServer::accept()
{
    while (QLocalSocket* socket = m_server.nextPendingConnection()) {
        if (m_connections.size() >= kMaxConnections) {
            sendError(socket, QJsonValue::Null, kMethodError, QStringLiteral("Too many programs are connected."),
                      {{QStringLiteral("code"), QStringLiteral("busy")}});
            connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
            socket->disconnectFromServer();
            continue;
        }
        m_connections.insert(socket, {});
        connect(socket, &QLocalSocket::readyRead, this, [this, socket] { read(socket); });
        connect(socket, &QLocalSocket::disconnected, this, [this, socket] {
            m_connections.remove(socket);
            socket->deleteLater();
        });
        read(socket);
    }
}

void ApiServer::read(QLocalSocket* socket)
{
    auto it = m_connections.find(socket);
    if (it == m_connections.end())
        return;
    it->buffer += socket->readAll();
    for (;;) {
        // Looked up again each time: handling a line can close the connection.
        it = m_connections.find(socket);
        if (it == m_connections.end())
            return;
        const qsizetype end = it->buffer.indexOf('\n');
        if (end > kMaxRequestBytes || (end < 0 && it->buffer.size() > kMaxRequestBytes)) {
            it->buffer.clear();
            sendError(socket, QJsonValue::Null, kInvalidRequest, QStringLiteral("A request can be at most 1 MiB."));
            socket->disconnectFromServer();
            return;
        }
        if (end < 0)
            return;
        const QByteArray line = it->buffer.left(end).trimmed();
        it->buffer.remove(0, end + 1);
        if (!line.isEmpty())
            handleLine(socket, line);
    }
}

void ApiServer::handleLine(QLocalSocket* socket, const QByteArray& line)
{
    QJsonParseError problem;
    const QJsonDocument document = QJsonDocument::fromJson(line, &problem);
    if (problem.error != QJsonParseError::NoError) {
        sendError(socket, QJsonValue::Null, kParseError, QStringLiteral("The message is not valid JSON: %1").arg(problem.errorString()));
        return;
    }
    const QJsonObject message = document.object();
    const QJsonValue id = message.value(QStringLiteral("id"));
    const QJsonValue params = message.value(QStringLiteral("params"));
    if (!document.isObject() || message.value(QStringLiteral("jsonrpc")).toString() != QLatin1String("2.0")
        || !message.value(QStringLiteral("method")).isString() || !(params.isUndefined() || params.isObject())
        || !(id.isUndefined() || id.isString() || id.isDouble())) {
        sendError(socket, id.isString() || id.isDouble() ? id : QJsonValue(QJsonValue::Null), kInvalidRequest,
                  QStringLiteral("Send one JSON-RPC 2.0 request object per line, with \"params\" as an object."));
        return;
    }
    if (id.isUndefined())
        return;   // a notification; the API has none, and they get no reply

    Request request {socket, id, message.value(QStringLiteral("method")).toString(), params.toObject(), {}};
    if (!ApiCatalog::instance().method(request.method)) {
        sendError(socket, id, kUnknownMethod, QStringLiteral("There is no method \"%1\". See api.describe.").arg(request.method));
        return;
    }
    Connection& connection = m_connections[socket];
    if (request.method == hello()) {
        QString field;
        if (const QString invalid = ApiCatalog::validate(ApiCatalog::instance().method(hello())->params, request.params, &field); !invalid.isEmpty()) {
            sendError(socket, id, kMethodError, invalid, {{QStringLiteral("code"), QStringLiteral("validation-failed")}, {QStringLiteral("field"), field}});
            return;
        }
        if (request.params.value(QStringLiteral("apiVersion")).toInt() != kApiVersion) {
            sendError(socket, id, kMethodError, QStringLiteral("This version of Project Notes offers API version %1.").arg(kApiVersion),
                      {{QStringLiteral("code"), QStringLiteral("unsupported-version")}, {QStringLiteral("supported"), QJsonArray{kApiVersion}}});
            return;
        }
        const bool first = connection.client.isEmpty();
        connection.client = request.params.value(QStringLiteral("client")).toString().simplified();
        if (connection.client.isEmpty())
            connection.client = QStringLiteral("unnamed");
        if (first)
            QLog_Info(CONSOLELOG, QStringLiteral("[API] %1 connected.").arg(connection.client));
    } else if (connection.client.isEmpty()) {
        sendError(socket, id, kMethodError, QStringLiteral("Call api.hello first."), {{QStringLiteral("code"), QStringLiteral("hello-required")}});
        return;
    }
    if (connection.queued >= kMaxQueued) {
        sendError(socket, id, kMethodError, QStringLiteral("Too many requests are waiting. Wait for a reply before sending more."),
                  {{QStringLiteral("code"), QStringLiteral("busy")}});
        return;
    }
    request.client = connection.client;
    ++connection.queued;
    m_queue.enqueue(request);
    runNext();
}

void ApiServer::runNext()
{
    if (m_running || m_queue.isEmpty() || !m_service)
        return;
    // Set first: a handler of aboutToWrite can process events.
    m_running = true;
    const int session = m_session;
    const Request request = m_queue.dequeue();
    if (ApiCatalog::instance().method(request.method)->writes()) {
        const QString entity = targetEntity(request.method, request.params);
        const QString id = request.params.value(QStringLiteral("id")).toString();
        if (!entity.isEmpty() && !id.isEmpty())
            emit aboutToWrite(entity, id);
        if (session != m_session)
            return;   // stopped meanwhile
    }
    QMetaObject::invokeMethod(m_service, [this, session, request, service = m_service] {
        const ApiResult result = service->call(request.method, request.params, request.client);
        QMetaObject::invokeMethod(this, [this, session, request, result] {
            // The rows were written whether or not anyone still waits for the answer.
            log(request, result);
            if (!result.changes.isEmpty())
                emit rowsChanged(result.changes);
            if (session != m_session)
                return;
            m_running = false;
            finish(request, result);
            runNext();
        }, Qt::QueuedConnection);
    }, Qt::QueuedConnection);
}

void ApiServer::finish(const Request& request, const ApiResult& result)
{
    const auto it = request.socket ? m_connections.find(request.socket.data()) : m_connections.end();
    if (it == m_connections.end())
        return;
    --it->queued;
    if (!result.error.isError()) {
        send(request.socket, {{QStringLiteral("id"), request.id}, {QStringLiteral("result"), result.value}});
        return;
    }
    QJsonObject data = result.error.details;
    data.insert(QStringLiteral("code"), result.error.code);
    sendError(request.socket, request.id, kMethodError, result.error.message, data);
}

// Changes go to the application log: who, what and which record, never the text.
void ApiServer::log(const Request& request, const ApiResult& result) const
{
    if (!ApiCatalog::instance().method(request.method)->writes())
        return;
    QString record = request.params.value(QStringLiteral("id")).toString();
    if (record.isEmpty())
        record = request.params.value(QStringLiteral("deletion_id")).toString();
    if (record.isEmpty())   // a create: the record it returned
        for (const QJsonValue& value : result.value)
            if (value.isObject() && value.toObject().contains(QStringLiteral("id")))
                record = value.toObject().value(QStringLiteral("id")).toString();
    QString what = request.method;
    if (request.params.contains(QStringLiteral("entity")))
        what += QLatin1Char(' ') + request.params.value(QStringLiteral("entity")).toString();
    QLog_Info(CONSOLELOG, QStringLiteral("[API] %1: %2 %3 %4").arg(request.client, what, record.simplified(),
                                                                   result.error.isError() ? result.error.code : QStringLiteral("ok")));
}

void ApiServer::send(QLocalSocket* socket, QJsonObject message)
{
    message.insert(QStringLiteral("jsonrpc"), QStringLiteral("2.0"));
    socket->write(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n');
    socket->flush();
}

void ApiServer::sendError(QLocalSocket* socket, const QJsonValue& id, int code, const QString& message, const QJsonObject& data)
{
    QJsonObject error {{QStringLiteral("code"), code}, {QStringLiteral("message"), message}};
    if (!data.isEmpty())
        error.insert(QStringLiteral("data"), data);
    send(socket, {{QStringLiteral("id"), id}, {QStringLiteral("error"), error}});
}

} // namespace PN::Api
