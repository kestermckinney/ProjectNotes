// Copyright (C) 2026 Paul McKinney
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <QString>

// How other programs find the running app: a small file in the data folder
// that names the local socket. See docs/ApiDesign.md, "The contract".
namespace PN::Api::Endpoint {

// The socket this user and developer profile listen on.
QString socketName(const QString& dataFolder, const QString& profile);

QString filePath(const QString& dataFolder);
bool write(const QString& dataFolder, const QString& profile, const QString& appVersion, const QString& socket, QString* error);
void remove(const QString& dataFolder);

} // namespace PN::Api::Endpoint
