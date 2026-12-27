// Copyright (C) 2026 Paul McKinney
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <QString>
#include <QVariantMap>

class DatabaseObjects;

// The values a new record starts with, as stored column name -> stored value.
// Shared by the models' newRecord() and the local API, so a record looks the
// same whichever way it was created.
namespace RecordDefaults {

// The next free item number in a project, formatted as the app shows it
// ("0043"). `atLeast` is the highest number already taken elsewhere, for
// example by rows a model has staged but not saved.
QString nextItemNumber(DatabaseObjects* dbo, const QString& projectId, int atLeast = 0);

// A tracker item, or an action item when `noteId` is given.
QVariantMap trackerItem(DatabaseObjects* dbo, const QString& projectId, const QString& noteId = {},
                        int highestStagedNumber = 0);
QVariantMap projectNote(const QString& projectId);
QVariantMap itemComment(DatabaseObjects* dbo, const QString& itemId);

} // namespace RecordDefaults
