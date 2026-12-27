// Copyright (C) 2026 Paul McKinney
// SPDX-License-Identifier: GPL-3.0-only

#include "ApiEndpoint.h"
#include "ApiTypes.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QJsonDocument>
#include <QSaveFile>
#include <QStandardPaths>

namespace PN::Api::Endpoint {

QString socketName(const QString& dataFolder, const QString& profile)
{
    const QString user = QString::fromLatin1(QCryptographicHash::hash((QDir::homePath() + QLatin1Char('\n') + profile).toUtf8(),
                                                                      QCryptographicHash::Sha256).toHex().left(20));
#ifdef Q_OS_LINUX
    // This folder is the same inside and outside Flatpak; a plain name would
    // use the temporary folder, which is not (see thunderbirdBridgeSocket()).
    const QString runtime = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (!runtime.isEmpty())
        return runtime + QStringLiteral("/app/com.projectnotespro.ProjectNotes/api/") + user;
#elif defined(Q_OS_MACOS)
    // A plain name would go to the temporary folder, where macOS removes old
    // files even while the app is running. Socket paths are limited to 103
    // bytes, and Qt needs a few of them while it creates the socket.
    const QString inData = dataFolder + QStringLiteral("/api.socket");
    if (QFile::encodeName(inData).size() <= 90)
        return inData;
#endif
    Q_UNUSED(dataFolder);
    return QStringLiteral("projectnotes-api-") + user;
}

QString filePath(const QString& dataFolder)
{
    return dataFolder + QStringLiteral("/api-endpoint.json");
}

bool write(const QString& dataFolder, const QString& profile, const QString& appVersion, const QString& socket, QString* error)
{
    QSaveFile file(filePath(dataFolder));
    const QByteArray content = QJsonDocument(QJsonObject{
        {QStringLiteral("apiVersion"), kApiVersion}, {QStringLiteral("appVersion"), appVersion}, {QStringLiteral("profile"), profile},
        {QStringLiteral("pid"), QCoreApplication::applicationPid()}, {QStringLiteral("socket"), socket}}).toJson(QJsonDocument::Compact);
    if (!file.open(QIODevice::WriteOnly) || file.write(content) != content.size()
        || !file.setPermissions(QFile::ReadOwner | QFile::WriteOwner) || !file.commit()) {
        *error = file.errorString();
        return false;
    }
    return true;
}

void remove(const QString& dataFolder)
{
    QFile::remove(filePath(dataFolder));
}

} // namespace PN::Api::Endpoint
