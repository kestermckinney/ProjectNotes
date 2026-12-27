// Copyright (C) 2026 Paul McKinney
// SPDX-License-Identifier: GPL-3.0-only

// DesktopAppController's side of the local API (ProjectNotesApi): the
// Preferences option, the server's lifetime, and keeping what is on screen in
// step with what other programs write. See docs/ApiDesign.md.

#include "DesktopAppController.h"

#include "FolderManager.h"
#include "ProjectNotesApi/ApiServer.h"
#include "databaseobjects.h"
#include "version.h"

#include "QLogger.h"

#include <QCoreApplication>
#include <QSettings>

using namespace QLogger;

bool DesktopAppController::apiSupported()
{
#ifdef PN_APP_STORE
    return false;
#else
    return true;
#endif
}

bool DesktopAppController::apiEnabled() const
{
    if (!apiSupported())
        return false;
    QSettings settings(localSettingsOrganization(), QStringLiteral("AppSettings"));
    settings.setFallbacksEnabled(false);
    return settings.value(QStringLiteral("Api/Enabled"), false).toBool();
}

void DesktopAppController::setApiEnabled(bool enabled)
{
    if (!apiSupported() || apiEnabled() == enabled)
        return;
    {
        QSettings settings(localSettingsOrganization(), QStringLiteral("AppSettings"));
        settings.setFallbacksEnabled(false);
        settings.setValue(QStringLiteral("Api/Enabled"), enabled);
    }
    applyApiSetting();
    emit apiStateChanged();
}

void DesktopAppController::applyApiSetting()
{
    m_apiError.clear();
    if (!apiEnabled() || !m_databaseOpen) {
        if (m_apiServer)
            m_apiServer->stop();
        return;
    }
    if (!m_apiServer) {
        m_apiServer = new PN::Api::ApiServer(this);
        connect(qApp, &QCoreApplication::aboutToQuit, m_apiServer, &PN::Api::ApiServer::stop);
        connect(m_apiServer, &PN::Api::ApiServer::aboutToWrite, this, &DesktopAppController::apiWriteStarting);
        connect(m_apiServer, &PN::Api::ApiServer::rowsChanged, this, [this](const QVariantList& changes) {
            QVariantMap records;
            for (const QVariant& c : changes) {
                const QVariantMap change = c.toMap();
                const auto operation = static_cast<KeyColumnChange::OperationType>(change.value(QStringLiteral("operation")).toInt());
                global_DBObjects.pushRowChange(change.value(QStringLiteral("table")).toString(), change.value(QStringLiteral("key")), operation);
                records.insert(change.value(QStringLiteral("key")).toString(),
                               operation == KeyColumnChange::Delete ? QStringLiteral("deleted") : QStringLiteral("changed"));
            }
            // Plugins hear about these like any change made in the app.
            global_DBObjects.updateDisplayData();
            if (FolderManager* fm = FolderManager::instance())
                fm->reload();
            emit apiRecordsChanged(records);
        });
    }
    if (m_apiServer->isListening())
        return;
    QString error;
    if (!m_apiServer->start({global_DBObjects.getDatabaseFile(), dataLocation(), s_developerProfile,
                             QStringLiteral(APP_VERSION_STRING), {}}, &error)) {
        m_apiError = tr("The API could not start: %1").arg(error);
        QLog_Error(ERRORLOG, m_apiError);
    }
}

int DesktopAppController::projectNoteRowForId(const QString& noteId) const
{
    auto* proxy = global_DBObjects.projectnotesmodelproxy();
    auto* source = global_DBObjects.projectnotesmodel();
    if (!proxy || !source || noteId.isEmpty())
        return -1;
    QVariant key(noteId);
    const QModelIndex index = source->findIndex(key, 0);
    const QModelIndex row = index.isValid() ? proxy->mapFromSource(index) : QModelIndex();
    return row.isValid() ? row.row() : -1;
}
