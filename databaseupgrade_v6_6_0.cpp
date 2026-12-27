// SPDX-License-Identifier: GPL-3.0-only
#include "databaseupgrade_v6_6_0.h"
#include "databaseobjects.h"

#include <QSqlError>
#include <QSqlQuery>

bool db_UpgradeStep_v6_6_0()
{
    QWriteLocker lock(&db_rwlock);
    QSqlQuery query(global_DBObjects.getDb());
    // restore_data is JSON: links the delete cleared, and references that were
    // already broken before it.
    const QStringList schema {
        QStringLiteral(R"(
            CREATE TABLE IF NOT EXISTS api_deletions (
                deletion_id  TEXT NOT NULL,
                table_name   TEXT NOT NULL,
                record_id    TEXT NOT NULL,
                is_root      INTEGER NOT NULL DEFAULT 0,
                label        TEXT,
                client       TEXT,
                deleted_at   INTEGER NOT NULL,
                restore_data TEXT,
                PRIMARY KEY (deletion_id, table_name, record_id)
            ))"),
        QStringLiteral("CREATE INDEX IF NOT EXISTS idx_api_deletions_date ON api_deletions(is_root, deleted_at)"),
    };
    for (const QString& sql : schema) {
        if (!query.exec(sql)) {
            global_DBObjects.setLastSaveError(query.lastError().text());
            return false;
        }
    }
    return true;
}
