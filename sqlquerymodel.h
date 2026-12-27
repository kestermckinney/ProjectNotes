// Copyright (C) 2022, 2023, 2024, 2025, 2026 Paul McKinney
// SPDX-License-Identifier: GPL-3.0-only

#ifndef SQLQUERYMODEL_H
#define SQLQUERYMODEL_H

#include "math.h"

#include <QString>
#include <QList>
#include <QStringList>
#include <QAbstractTableModel>
#include <QHash>
#include <QVector>
#include <QSqlQuery>
#include <QSqlRecord>
#include <QSqlField>
#include <QDomElement>
#include "QLogger.h"
#include "QLoggerWriter.h"

using namespace QLogger;


#include "recordtree.h"

class DatabaseObjects;

class SqlQueryModel : public QAbstractTableModel
{
    Q_OBJECT

public:

    enum DBColumnType {DBBlob, DBReal, DBDate, DBInteger, DBString, DBUSD, DBPercent, DBDateTime, DBBool, DBHtml, DBPhoneNumber};
    enum DBCompareType {Equals, GreaterThan, LessThan, NotEqual, Like, In};
    enum DBColumnRequired {DBRequired, DBNotRequired};
    enum DBColumnSearchable {DBSearchable, DBNotSearchable};
    enum DBColumnUnique {DBUnique, DBNotUnique};
    enum DBColumnEditable {DBEditable, DBReadOnly};
    enum DBRelationExportable {DBExportable, DBNotExportable};

    SqlQueryModel(DatabaseObjects* dbo);
    ~SqlQueryModel();

    DatabaseObjects* getDBOs() { return m_dbo; }

    void refreshImpactedRecordsets(QModelIndex index);

    // Show a native error popup, unless the caller has opted out of native
    // dialogs (see DatabaseObjects::guiDialogsEnabled). The message is always
    // recorded in lastSaveError() by the caller regardless, so a GUI that
    // suppresses native popups can still surface it its own way.
    void showNativeError(const QString& title, const QString& message) const;

    bool setData(const QModelIndex &index, const QVariant &value, int role) override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    void setCacheData(const QModelIndex &index, const QVariant &value) { m_cache[index.row()][index.column()] = value; invalidateValueIndex(); }

    bool importXMLNode(const QDomNode& domnode);
    bool setData(QDomElement* xmlRow, bool ignoreKey);
    // Format-neutral import of one row (see recordtree.h). Returns false only
    // when the row is rejected (an invalid value for a fixed value list); the
    // outcome says what happened to the row either way.
    bool importRecordRow(const RecordRow& row, RecordImportOutcome* outcome = nullptr);

    void refresh();
    void markDirty() { m_dirty = true; }
    void refreshIfDirty() { if (m_dirty) refresh(); }
    // True once refresh() has run at least once — i.e. the model holds query
    // results (which may legitimately be zero rows) rather than never having
    // been loaded. Lets a caller re-query only the models a view already shows
    // and leave the lazily-loaded ones alone.
    bool isLoaded() const { return m_loaded; }

    void setTableName(const QString &table, const QString &displayName);
    const QString& tablename() { return m_tablename; }
    const QString& displayname() { return m_displayName; }
    void setBaseSql(const QString& table);
    const QString& BaseSQL() { return m_baseSql; }
    void setTop(unsigned long top) {m_top=top; }
    void setSkip(unsigned long skip) {m_skip=skip; }

    Qt::ItemFlags flags(const QModelIndex &index) const override;

    void sqlEscape(QVariant& columnValue, DBColumnType columnType, bool noQuote = false) const;
    // sqlEscape() for one column, honouring its blank policy — see
    // setBlankInsteadOfNull(). Every write path uses this rather than calling
    // sqlEscape() directly, so a column's policy holds on insert and update alike.
    void escapeForColumn(QVariant& columnValue, int column) const;
    // Give every blank-instead-of-NULL column of |row| a value if it has none, so
    // the row can be INSERTed whichever column the user filled in first.
    void applyBlankColumnPolicy(int row);
    static QString sqlEscapeLiteral(const QString& value);   // doubles single quotes for safe interpolation into SQL string literals
    static void reformatValue(QVariant& columnValue, DBColumnType columnType);

    void addColumn(const QString& columnName, const QString& displayName, DBColumnType type, DBColumnSearchable searchable,
                   DBColumnRequired required = DBNotRequired, DBColumnEditable editTable = DBEditable, DBColumnUnique unique = DBNotUnique,
                   const QString& lookupTable = QString(), const QString& lookupFkColumnName = QString(), const QString& lookupValueColumnName = QString());
    void addColumn(const QString& columnName, const QString& displayName, DBColumnType type, DBColumnSearchable searchable, DBColumnRequired required,
                                    DBColumnEditable editable, DBColumnUnique unique, QStringList* valuelist);
    void renameColumn(const int columnNumber, const QString& columnName, const QString& displayName);

    void addRelatedTable(const QString& tableName, const QString& columnName, const QString& fkColumnName, const QString& title, const DBRelationExportable exportable = DBNotExportable);
    void addRelatedTable(const QString& tableName, const QStringList& columnNames, const QStringList& fkColumnNames, const QString& title, const DBRelationExportable exportable = DBNotExportable);

    void addUniqueKeys(const QStringList& uniqueKeys, const QString& name) { m_uniqueKeys[name] = uniqueKeys; }
    void associateLookupValues(int columnNumber, QStringList* lookupValues);
    QVariant headerData(int section, Qt::Orientation orientation,
                        int role = Qt::DisplayRole) const override;
    bool setHeaderData(int section, Qt::Orientation orientation, const QVariant &value,
                       int role = Qt::EditRole) override;

    static QDateTime parseDateTime(const QString& entrydate);
    virtual const QModelIndex addRecord(QVector<QVariant>& newrecord);
    virtual const QModelIndex copyRecord(QModelIndex index);
    bool insertCacheRow(int row);

    // INSERT a row that newRecord() only staged in the cache, writing every
    // column in one statement after the same required / unique checks setData()
    // applies per column. Values are display strings (as they come off a form)
    // and are escaped exactly as setData() escapes them.
    //
    // This is what a record whose NOT NULL columns are filled in by the user
    // needs: writing it a column at a time would try to INSERT on the first
    // write, while the remaining required columns are still null. The failure
    // reason lands in lastSaveError() either way; callers that suppress native
    // dialogs surface it themselves.
    bool insertStagedRow(int row, const QVector<QPair<int, QVariant>>& values);
    virtual void prepareCopiedRecord(QVector<QVariant>& newrecord, const QModelIndex& sourceIndex) { Q_UNUSED(newrecord); Q_UNUSED(sourceIndex); }
    virtual const QModelIndex newRecord(const QVariant* fkValue1 = nullptr, const QVariant* fkValue2 = nullptr);
    virtual bool deleteRecord(QModelIndex index);
    bool copyAndFilterRow(QModelIndex& qmi, SqlQueryModel& pnmodel);
    void deleteRelatedRecords(QVariant& keyval);
    // Soft-delete a record's owned (DBExportable) child records recursively.
    void cascadeDeleteExportableChildren(const QVariant& parentKeyValue);
    // True if the record is referenced by any DBNotExportable related table
    // (an external reference that must block deletion), false otherwise.
    bool hasExternalReferences(const QVariant& keyValue);
    // The records that block deleting this one, as {stored table, count}. A
    // table appears once per relation (a contact can block through several).
    QList<QPair<QString, int>> externalReferenceCounts(const QVariant& keyValue);
    // Sets `record`'s columns from a RecordDefaults map.
    void applyDefaults(QVector<QVariant>& record, const QVariantMap& defaults);
    void removeCacheRecord(QModelIndex index);

    int rowCount(const QModelIndex &parent) const override;

    int columnCount(const QModelIndex &parent = QModelIndex()) const override;

    bool isUniqueValue(const QVariant &newValue, const QModelIndex &index);
    // Unique-key check for a whole row, for use before an INSERT — see the
    // definition. Returns the clashing key set's name in |clashingKey|.
    bool checkRowUniqueKeys(int row, QString* clashingKey = nullptr);
    bool isNewRecord(const QModelIndex &index) { return m_cache[index.row()].value(0).isNull(); } // new records have blank guid in 0
    bool deleteCheck(const QModelIndex &index);
    bool columnChangeCheck(const QModelIndex &index);

    QVector<QVariant> emptyrecord();
    const QVariant findValue(QVariant& lookupValue, int searchColumn, int returnColumn);
    const QModelIndex findIndex(QVariant& lookupValue, int searchColumn);
    const QModelIndex findNextIndex(QVariant& lookupValue, int searchColumn, QModelIndex& startIndex);

    // findValue()/findIndex() are called from delegate paint() on every repaint,
    // so they're backed by a QHash index (built lazily per search column) instead
    // of a linear scan. Any code that mutates m_cache outside of the model's own
    // methods below must call invalidateValueIndex() to keep it in sync.
    void invalidateValueIndex() { m_valueIndex.clear(); }

    void setShowBlank(bool show = true) { m_showBlank = show; }
    bool reloadRecord(const QModelIndex& index);
    bool loadAndFilterRow(const QVariant& id);


    QString constructWhereClause(bool includeUserFilter = true);
    void setFilter(int columnNumber, const QString& filterValue, DBCompareType compare = DBCompareType::Equals);
    bool setFilter(QDomNode& xmlfilter);

    QVariant getFilter(int columnNumber);
    bool hasFilter(int columnNumber) const { return m_columnIsFiltered[columnNumber];}
    void clearAllFilters();
    void clearFilter(int columnNumber);

    void setUserFilter(int columnNumber, const QVariantList& filterValues);
    const QVariantList& getUserFilter(int columnNumber) { return m_userFilterValues[columnNumber]; }
    void setUserSearchString(int columnNumber, const QVariant& searchValue);
    QVariant& getUserSearchString(int columnNumber) { return m_userSearchString[columnNumber]; }

    void setUserSearchRange(int columnNumber, const QVariant& searchBeginValue, const QVariant& m_Search_end_value );
    void getUserSearchRange(int columnNumber, QVariant& searchBeginValue, QVariant& searchEndValue );
    void clearAllUserSearches();
    void clearUserFilter(int columnNumber);
    void clearUserSearchString(int columnNumber);
    void clearUserSearchRange(int columnNumber);
    bool hasUserFilters(int columnNumber) const;
    bool hasUserFilters() const;
    void activateUserFilter();
    void deactivateUserFilter();

    bool getUserFilterState() { return m_userFilterActive; }

    void setOrderBy(const QString& orderBy) { m_orderBy = orderBy; }
    void clearOrderBy() { m_orderBy.clear(); }
    void setForeignKeyValueColumn(const QString& fkValue) { m_foreignKeyValue = fkValue; }
    const QString& getForeignKeyValueColumn() { return m_foreignKeyValue; }

    void setEditable( int column, DBColumnEditable editable ) { m_columnIsEditable[column] = editable; }
    bool isEditable( int column ) { return (m_columnIsEditable[column] == DBEditable); }
    void setSearchable( int column, DBColumnSearchable searchable ) { m_columnIsSearchable[column] = searchable; }
    bool isSearchable( int column ) { return (m_columnIsSearchable[column] == DBSearchable); }
    void setRequired( int column, DBColumnRequired required ) { m_columnIsRequired[column] = required; }
    bool isRequired( int column ) { return (m_columnIsRequired[column] == DBRequired); }

    /** Store an empty value in this column as a blank string instead of NULL.
     *  For columns the database declares NOT NULL while the app treats them as
     *  optional — an untitled meeting, a status item with no description yet.
     *  Without it, every write of an empty value (including a plain "the user
     *  cleared the field", and any save that carries the still-empty field
     *  along) is refused by the constraint. */
    void setBlankInsteadOfNull( int column ) { m_columnBlankInsteadOfNull[column] = true; }
    bool blankInsteadOfNull( int column ) const { return m_columnBlankInsteadOfNull.value(column, false); }
    DBColumnType getType( const int column ) const { return m_columnType[column]; }
    void setType( const int column, const DBColumnType columnType ) { m_columnType[column] = columnType; }
    QString getColumnName( int column ) { return m_columnName[column]; }
    QString getColumnName( QString& displayName );
    int getColumnNumber(const QString& fieldName );
    QString getLookupTable(int column) { return m_lookupTable[column]; }
    QString getLookupFkColumnName(int column) { return m_lookupFkColumnName[column]; }
    QString getLookupValueColumnName(int column) { return m_lookupValueColumnName[column]; }

    bool isReadOnly() { return m_readOnly; }
    bool isUniqueColumn(int column) { return (m_columnIsUnique[column] == DBUnique); }
    bool checkUniqueKeys(const QModelIndex &index, const QVariant &value);
    void setReadOnly() { m_readOnly = true; }
    bool isExportable() { return m_canExport; }
    void setNoExport() { m_canExport = false; }
    void setOrderKey(int key) { m_orderKey = key; }
    int getOrderKey() { return m_orderKey; }

    /** Call this in the constructor of models that query views which already
     *  filter deleted rows internally (e.g. item_tracker_view, projects_view,
     *  database_search).  Suppresses the automatic deleted-filter that
     *  constructWhereClause() would otherwise add. */
    void setDeletedFilterInView(bool v) { m_deletedFilterInView = v; }
    bool getDeletedFilterInView() { return m_deletedFilterInView; }

    static QString removeInvalidXmlCharacters(const QString &input);
    QDomElement toQDomElement( QDomDocument* xmlDocument, const QString& filter = QString());

    // Schema description used by the plugin data API.
    const QString& orderBy() const { return m_orderBy; }
    const QHash<QString, QStringList>& uniqueKeys() const { return m_uniqueKeys; }
    QStringList* lookupValues(int column) const { return m_lookupValues.value(column, nullptr); }
    int relatedTableCount() const { return int(m_relatedTable.size()); }
    QString relatedTable(int i) const { return m_relatedTable.at(i); }
    QStringList relatedColumns(int i) const { return m_relatedColumns.at(i); }
    QStringList relatedFkColumns(int i) const { return m_relatedFkColumns.at(i); }
    QString relationTitle(int i) const { return m_relationTitle.at(i); }
    bool isRelationExportable(int i) const { return m_relationExportable.at(i) == DBExportable; }
    const QVector<QVector<QVariant>>& rows() const { return m_cache; }

private:
    friend class RecordTreeExporter;
    // Emits no model-change signal of its own - only call inside refresh()'s
    // beginResetModel()/endResetModel() block.
    void clear();

    QString m_tablename;  // the table to write data too, also the table to sync with other models when changed
    QString m_displayName;
    QString m_baseSql;
    bool m_gui; // gui based recordset
    bool m_deletedFilterInView = false; // true when the base SQL queries a view that already filters deleted rows
    int m_orderKey = 0; // the order key is used to identify record heirarchy - base data is first
    int m_columnCount = 0;

    QHash<int, QString> m_columnName;
    QHash<int, DBColumnType> m_columnType;
    QHash<int, DBColumnRequired> m_columnIsRequired;
    QHash<int, DBColumnSearchable> m_columnIsSearchable;
    QHash<int, DBColumnEditable> m_columnIsEditable;
    QHash<int, DBColumnUnique> m_columnIsUnique;
    QHash<int, bool> m_columnBlankInsteadOfNull;   // see setBlankInsteadOfNull()

    QHash<int, bool> m_columnIsFiltered;
    QHash<int, QVariant> m_filterValue;
    QHash<int, DBCompareType> m_filterCompareType;
    unsigned long m_skip = 0;
    unsigned long m_top = 0;

    QHash<int, bool> m_isUserFiltered;
    QHash<int, QVariantList> m_userFilterValues;
    QHash<int, QVariant> m_userSearchString;

    QHash<int, bool> m_isUserRangeFiltered;
    QHash<int, QVariant> m_rangeSearchStart;
    QHash<int, QVariant> m_rangeSearchEnd;

    QHash<QString, int> m_columnNameLookup;

    // setup unique keys to be used
    QHash<QString, QStringList> m_uniqueKeys;

    // track related columns for xml import/export
    QHash<int, QString> m_lookupTable;
    QHash<int, QString> m_lookupValueColumnName;
    QHash<int, QString> m_lookupFkColumnName;
    QHash<int, QStringList*> m_lookupValues;

    // track for deletion checking and exporting
    QVector<QString> m_relatedTable;
    QVector<QStringList> m_relatedColumns;
    QVector<QStringList> m_relatedFkColumns;
    QVector<QString> m_relationTitle;
    QVector<DBRelationExportable> m_relationExportable;
    QHash<QString, int> m_relatedTableIndex; // maps table name → index in m_relatedTable for O(1) lookup

    QVector<QVector<QVariant>> m_cache;
    QVector<QHash<int, QVariant> > m_headers;

    // Lazily-built index for findValue()/findIndex(): searchColumn -> (value -> first matching row).
    // Cleared by invalidateValueIndex() whenever m_cache changes, rebuilt on next lookup.
    QHash<int, QHash<QString, int>> m_valueIndex;
    const QHash<QString, int>& valueIndexForColumn(int searchColumn);

    bool m_showBlank = false;
    bool m_dirty = false;
    bool m_loaded = false;

    QString m_orderBy;
    QString m_foreignKeyValue;
    bool m_userFilterActive = false;
    bool m_readOnly = false;
    bool m_canExport = true;

    DatabaseObjects* m_dbo;

    static void stripFormatting(QVariant& value);
    bool matchesFilter(int column, const QVariant& value);

protected:
    // Raw cache value (what the DB stores — epoch seconds for dates, plain
    // numbers for USD/percent), bypassing reformatValue(). For subclass
    // ForegroundRole logic: reading data() there formats the value and forces
    // a parse back, per cell per repaint.
    QVariant rawValue(int row, int column) const
    {
        if (row < 0 || row >= m_cache.size())
            return QVariant();
        const QVector<QVariant>& record = m_cache.at(row);
        return column >= 0 && column < record.size() ? record.at(column) : QVariant();
    }

    // After a key search, if fewer results are visible than expected (due to the closed
    // project filter), prompt the user to enable Show Closed Projects and re-run the search.
    void promptShowClosedProjects(const QStringList &keyColumns, const QStringList &keyValues, int expectedCount);

signals:
    void callKeySearch();
};

#endif // SQLQUERYMODEL_H
