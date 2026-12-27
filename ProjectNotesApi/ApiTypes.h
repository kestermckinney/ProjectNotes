// Copyright (C) 2026 Paul McKinney
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <QJsonObject>
#include <QString>
#include <QVariantList>

namespace PN::Api {

// The contract version clients check. New methods, optional arguments and
// result fields keep it; removing or redefining anything raises it.
inline constexpr int kApiVersion = 1;

// A failed call. `code` is one of the documented codes ("not-found", ...);
// `details` holds the extra fields the client gets next to it.
struct ApiError {
    QString code;
    QString message;
    QJsonObject details;

    bool isError() const { return !code.isEmpty(); }
};

struct ApiResult {
    QJsonObject value;
    ApiError error;
    // Rows this call wrote, as {table, key, operation} maps with stored table
    // names and KeyColumnChange operations. Empty unless the call succeeded.
    QVariantList changes;
};

} // namespace PN::Api

Q_DECLARE_METATYPE(PN::Api::ApiResult)
