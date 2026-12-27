// Copyright (C) 2026 Paul McKinney
// SPDX-License-Identifier: GPL-3.0-only

#include "recorddefaults.h"

#include "databaseobjects.h"

#include <QDateTime>

namespace RecordDefaults {

QString nextItemNumber(DatabaseObjects* dbo, const QString& projectId, int atLeast)
{
    const int stored = dbo->execute(QStringLiteral("select max(CAST(item_number as integer)) from item_tracker "
                                                   "where project_id = '%1' and deleted = 0")
                                        .arg(SqlQueryModel::sqlEscapeLiteral(projectId))).toInt();
    return QStringLiteral("%1").arg(qMax(stored, atLeast) + 1, 4, 10, QLatin1Char('0'));
}

QVariantMap trackerItem(DatabaseObjects* dbo, const QString& projectId, const QString& noteId, int highestStagedNumber)
{
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    QVariantMap values {
        {QStringLiteral("project_id"), projectId},
        {QStringLiteral("item_number"), nextItemNumber(dbo, projectId, highestStagedNumber)},
        {QStringLiteral("item_type"), noteId.isEmpty() ? QStringLiteral("Tracker") : QStringLiteral("Action")},
        {QStringLiteral("identified_by"), dbo->getProjectManager()},   // the project manager
        {QStringLiteral("date_identified"), now},
        {QStringLiteral("priority"), QStringLiteral("High")},
        {QStringLiteral("status"), QStringLiteral("New")},
        {QStringLiteral("last_update"), now},
        {QStringLiteral("internal_item"), 0}};
    if (!noteId.isEmpty())
        values.insert(QStringLiteral("note_id"), noteId);
    return values;
}

QVariantMap projectNote(const QString& projectId)
{
    // A meeting starts untitled. The row is written as soon as the meeting is
    // created (addProjectNote), before any title is typed, so the title goes in
    // blank rather than absent; see setBlankInsteadOfNull() in ProjectNotesModel.
    // There is no unique index on note_title, so any number can sit untitled.
    return {{QStringLiteral("project_id"), projectId},
            {QStringLiteral("note_title"), QString::fromLatin1("")},
            {QStringLiteral("note_date"), QDateTime::currentSecsSinceEpoch()},
            {QStringLiteral("internal_item"), 0}};
}

QVariantMap itemComment(DatabaseObjects* dbo, const QString& itemId)
{
    return {{QStringLiteral("item_id"), itemId},
            {QStringLiteral("lastupdated_date"), QDateTime::currentSecsSinceEpoch()},
            {QStringLiteral("updated_by"), dbo->getProjectManager()}};   // the project manager
}

} // namespace RecordDefaults
