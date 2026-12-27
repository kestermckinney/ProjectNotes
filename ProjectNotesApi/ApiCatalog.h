// Copyright (C) 2026 Paul McKinney
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

namespace PN::Api {

// One field of a record as clients see it.
struct ApiField {
    enum Kind { Text, Markdown, Date, Bool, YesNo, Number, Reference };
    QString column;         // published column name (see PublishedSchema)
    QString name;           // name in the API
    Kind kind = Text;
    QString description;
    // For Reference: the entity it points to, and what its display value is
    // called ("name", or "number" for projects and items).
    QString entity;
    QString display = QStringLiteral("name");
    QStringList choices;
};

struct ApiMethod {
    QString name;
    QString description;
    QString effect;         // "read", "add", "change", "delete", "restore"
    QJsonObject params;     // JSON Schema of the params object
    QJsonObject result;     // JSON Schema of the result object

    bool writes() const { return effect != QLatin1String("read"); }
};

// Every method the API offers. The service, api.describe and the published
// docs/api/projectnotes-api-v1.json all come from here.
class ApiCatalog final {
public:
    static const ApiCatalog& instance();

    const QList<ApiMethod>& methods() const { return m_methods; }
    const ApiMethod* method(const QString& name) const;
    // Fields of a published entity, in display order. Empty for an unknown one.
    const QList<ApiField>& fields(const QString& entity) const;
    const ApiField* field(const QString& entity, const QString& name) const;

    QJsonObject toJson() const;
    QByteArray toFile() const;

    // Checks `value` against the subset of JSON Schema the catalog uses.
    // Returns an empty string, or a message; `path` receives the field name.
    static QString validate(const QJsonObject& schema, const QJsonValue& value, QString* path);

private:
    ApiCatalog();
    QHash<QString, QList<ApiField>> m_fields;
    QList<ApiMethod> m_methods;
};

} // namespace PN::Api
