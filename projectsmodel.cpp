// Copyright (C) 2022, 2023, 2024, 2025, 2026 Paul McKinney
// SPDX-License-Identifier: GPL-3.0-only

#include "databaseobjects.h"
#include "projectsmodel.h"

#include <QRegularExpression>
#include <QUuid>
#include "QLogger.h"
#include "QLoggerWriter.h"

using namespace QLogger;

ProjectsModel::ProjectsModel(DatabaseObjects* dbo) : SqlQueryModel(dbo)
{
    setObjectName("ProjectsModel");

    // note you can't use aliases for column names it will mess up query builer when it adds fundamental colums
    //setBaseSql("select * from projects_view");
    //setDeletedFilterInView(true);  // view filters deleted rows internally

    setBaseSql(R"(SELECT
        id,
        project_number,
        project_name,
        last_status_date,
        last_invoice_date,
        primary_contact,
        budget,
        actual,
        bcwp,
        bcws,
        bac,
        invoicing_period,
        status_report_period,
        client_id,
        project_status,
        (case when budget > 0 then round((actual / budget) * 100.0, 2) else NULL end) pct_consumed,
        (case when actual > 0 and bcws > 0 then round(actual + (bac - bcwp) / (bcwp/actual*bcwp/bcws), 2) else NULL end) eac,
        (case when bcwp > 0 then round((bcwp - actual) / bcwp * 100.0, 2) else NULL end) cv,
        (case when bcws > 0 then round((bcwp -  bcws) / bcws * 100.0, 2) else NULL end) sv,
        (case when bac > 0 then round(bcwp / bac * 100.0, 2) else NULL end) pct_complete,
        (case when actual > 0 then round(bcwp / actual, 2) else NULL end) cpi,
        (case
            when last_status_date is null or last_status_date = '' then 'No'
            when status_report_period = 'Weekly' and
                 cast(julianday('now','localtime','start of day')
                      - julianday(last_status_date,'unixepoch','localtime','start of day') as integer) > 7
                 then 'Yes'
            when status_report_period = 'Bi-Weekly' and
                 cast(julianday('now','localtime','start of day')
                      - julianday(last_status_date,'unixepoch','localtime','start of day') as integer) > 14
                 then 'Yes'
            when status_report_period = 'Monthly' and
                 cast(julianday('now','localtime','start of day')
                      - julianday(last_status_date,'unixepoch','localtime','start of day') as integer) >= 31
                 then 'Yes'
            else 'No'
        end) status_overdue,
        (case
            when invoicing_period = 'Monthly' and
                 (last_invoice_date is null or last_invoice_date = '' or
                  date('now','localtime') > date(last_invoice_date,'unixepoch','localtime','start of month','+1 month'))
                 then 'Yes'
            else 'No'
        end) invoicing_overdue,
        folder_id,
        primary_location_id,
        primary_location_manual
        FROM projects
        )");


    setTableName("projects", "Project");

    addColumn("id", tr("Project ID"), DBString, DBNotSearchable, DBRequired, DBReadOnly);
    addColumn("project_number", tr("Number"), DBString, DBSearchable, DBRequired, DBEditable, DBUnique);
    addColumn("project_name", tr("Project Name"), DBString, DBSearchable, DBRequired, DBEditable, DBUnique);
    addColumn("last_status_date", tr("Status Date"), DBDate, DBSearchable, DBNotRequired, DBEditable);
    addColumn("last_invoice_date", tr("Invoice Date"), DBDate, DBSearchable, DBNotRequired, DBEditable);
    addColumn("primary_contact", tr("Primary Contact"), DBString, DBSearchable, DBNotRequired, DBEditable, DBNotUnique,
              "people", "id", "name");
    addColumn("budget", tr("Budget"), DBUSD, DBSearchable, DBNotRequired, DBEditable);
    addColumn("actual", tr("Actual"), DBUSD, DBSearchable, DBNotRequired, DBEditable);
    addColumn("bcwp", tr("BCWP"), DBUSD, DBSearchable, DBNotRequired, DBEditable);
    addColumn("bcws", tr("BCWS"), DBUSD, DBSearchable, DBNotRequired, DBEditable);
    addColumn("bac", tr("BAC"), DBUSD, DBSearchable, DBNotRequired, DBEditable);
    addColumn("invoicing_period", tr("Invoice Period"), DBString, DBSearchable, DBNotRequired, DBEditable);
    addColumn("status_report_period", tr("Report Period"), DBString, DBSearchable, DBNotRequired, DBEditable);
    addColumn("client_id", tr("Company"), DBString, DBSearchable, DBNotRequired, DBEditable, DBNotUnique,
              "clients", "id", "client_name");
    addColumn("project_status", tr("Status"), DBString, DBSearchable, DBNotRequired, DBEditable, DBNotUnique, &DatabaseObjects::project_status);
    addColumn("pct_consumed", tr("Consumed"), DBPercent, DBSearchable, DBNotRequired, DBReadOnly);
    addColumn("eac", tr("EAC"), DBUSD, DBSearchable, DBNotRequired, DBReadOnly);
    addColumn("cv", tr("CV"), DBPercent, DBSearchable, DBNotRequired, DBReadOnly);
    addColumn("sv", tr("SV"), DBPercent, DBSearchable, DBNotRequired, DBReadOnly);
    addColumn("pct_complete", tr("Completed"), DBPercent, DBSearchable, DBNotRequired, DBReadOnly);
    addColumn("cpi", tr("CPI"), DBReal, DBSearchable, DBNotRequired, DBReadOnly);
    // Computed "Yes"/"No" columns mirroring the red (overdue) branch of
    // data()'s ForegroundRole logic below, so they're filterable through the
    // same column-filter pipeline as every other field — see the QML desktop
    // Quick Filter feature. Milestone/Complete invoicing periods never turn
    // red today either, so invoicing_overdue can never be "Yes" for those —
    // intentional, matches the existing color semantics exactly.
    addColumn("status_overdue", tr("Status Overdue"), DBString, DBSearchable, DBNotRequired, DBReadOnly);
    addColumn("invoicing_overdue", tr("Invoicing Overdue"), DBString, DBSearchable, DBNotRequired, DBReadOnly);
    // Last so the numbered columns above keep their positions. NULL or '' (or
    // a folder deleted elsewhere) means the project is in no folder.
    addColumn("folder_id", tr("Folder"), DBString, DBSearchable, DBNotRequired, DBEditable, DBNotUnique,
              "project_folders", "id", "folder_name");
    // The primary project folder (a File Folder location). Manual = 1 once the
    // user has set or cleared it; File Finder only fills it in while it is 0.
    // A plain location id rather than a lookup: XML import keeps location ids,
    // and the project row is read before its locations exist.
    addColumn("primary_location_id", tr("Project Folder"), DBString, DBNotSearchable, DBNotRequired, DBEditable);
    addColumn("primary_location_manual", tr("Project Folder Chosen"), DBBool, DBNotSearchable, DBNotRequired, DBEditable);

    addRelatedTable("project_notes", "project_id", "id", "Meeting", DBExportable);
    addRelatedTable("item_tracker", "project_id", "id", "Action/Tracker Item", DBExportable);
    addRelatedTable("project_locations", "project_id", "id", "Project Location", DBExportable);
    addRelatedTable("project_people", "project_id", "id", "Project People", DBExportable);
    addRelatedTable("status_report_items", "project_id", "id", "Status Report Item", DBExportable);
    addRelatedTable("project_email_audiences", "project_id", "id", "Project Email Audience", DBExportable);

    QStringList key1 = {"project_number"};

    addUniqueKeys(key1, "Number");

    setOrderBy("project_number");
}

const QModelIndex ProjectsModel::newRecord(const QVariant* fkValue1, const QVariant* fkValue2)
{
    Q_UNUSED(fkValue1);
    Q_UNUSED(fkValue2);

    QVector<QVariant> qr = emptyrecord();
    qr[11] = tr("Monthly");
    qr[12] = tr("Bi-Weekly");
    qr[14] = tr("Active");

    return addRecord(qr);
}

QString ProjectsModel::nextAvailableProjectNumber()
{
    // First unused 5-digit zero-padded number, starting at 00001. Checked
    // against both the database and this model's cache, so a staged (not yet
    // INSERTed) new project's number isn't handed out twice.
    QSqlQuery query(getDBOs()->getDb());
    query.prepare("SELECT COUNT(*) FROM projects WHERE project_number = ? AND deleted = 0");

    int candidate = 1;
    QString projectNumber;
    bool inUse;
    do {
        projectNumber = QString("%1").arg(candidate++, 5, 10, QChar('0'));

        query.bindValue(0, projectNumber);
        inUse = query.exec() && query.next() && query.value(0).toInt() > 0;

        if (!inUse) {
            for (int row = 0; row < rowCount(QModelIndex()); ++row) {
                if (data(index(row, 1)).toString() == projectNumber) {
                    inUse = true;
                    break;
                }
            }
        }
    } while (inUse);

    return projectNumber;
}

QVariant ProjectsModel::data(const QModelIndex &index, int role) const
{
    if (role == Qt::ForegroundRole)
    {
        if (index.column() == 3) // status date
        {
            // Read the raw epoch directly instead of formatting data() to
            // "MM/dd/yyyy" and regex-parsing it back — this branch runs per
            // row per repaint. An empty value stays an invalid QDateTime,
            // matching what parseDateTime("") produced.
            const QVariant raw = rawValue(index.row(), index.column());
            QDateTime datecol;
            if (!raw.isNull() && !raw.toString().isEmpty())
                datecol.setSecsSinceEpoch(raw.toLongLong());
            qint64 dif = datecol.daysTo(QDateTime::currentDateTime());

            QString period = rawValue(index.row(), 12).toString();
            if (period == "Weekly")
            {
                if (dif > 7)
                {
                    return QVariant(QCOLOR_RED);
                }
                else if (dif == 7)
                {
                    return QVariant(QCOLOR_YELLOW);
                }
            }
            else if (period == "Bi-Weekly")
            {
                if (dif > 14)
                {
                    return QVariant(QCOLOR_RED);
                }
                else if (dif > 12)
                {
                    return QVariant(QCOLOR_YELLOW);
                }
            }
            else if (period == "Monthly")
            {
                if (dif >= 31)
                {
                    return QVariant(QCOLOR_RED);
                }
                else if (dif > 25)
                {
                    return QVariant(QCOLOR_YELLOW);
                }
            }
        }
        else if (index.column() == 4) // invoice date
        {
            // Raw epoch read — see the status date branch above.
            const QVariant raw = rawValue(index.row(), index.column());
            QDateTime datecol;
            if (!raw.isNull() && !raw.toString().isEmpty())
                datecol.setSecsSinceEpoch(raw.toLongLong());
            QDate nextdate = datecol.date();
            nextdate = nextdate.addMonths(1);
            nextdate.setDate(nextdate.year(), nextdate.month(), 1); // set to the first of the next month

            qint64 dif = datecol.daysTo(QDateTime::currentDateTime());

            QString period = rawValue(index.row(), 11).toString();

            if (period == "Milestone")
            {
                if (dif > 30)
                {
                    return QVariant(QCOLOR_YELLOW);
                }
            }
            else if (period == "Monthly")
            {
                if (QDate::currentDate() > nextdate)
                {
                    return QVariant(QCOLOR_RED);
                }
                else if (dif > 25)
                {
                    return QVariant(QCOLOR_YELLOW);
                }
            }

        }
        // The threshold columns below must read the RAW number: data() returns
        // the display string, and for the DBPercent columns ("95.00%") its
        // toDouble() is 0, so those colors never fired. CPI (DBReal) parsed
        // fine but reads the raw value too — it's cheaper than formatting.
        else if (index.column() == 15)  // percent consumed
        {
            double value = rawValue(index.row(), index.column()).toDouble();

            if (value >= 95.0)
                return QVariant(QCOLOR_RED);
            else if (value >= 90.0)
                return QVariant(QCOLOR_YELLOW);
        }
        else if (index.column() == 17) // cost variance: negative is over budget
        {
            double value = rawValue(index.row(), index.column()).toDouble();

            if (value <= -10.0)
                return QVariant(QCOLOR_RED);
            else if (value <= -5.0)
                return QVariant(QCOLOR_YELLOW);
        }
        else if (index.column() == 18)  // schedule variance: negative is behind schedule
        {
            double value = rawValue(index.row(), index.column()).toDouble();

            if (value <= -10.0)
                return QVariant(QCOLOR_RED);
            else if (value <= -5.0)
                return QVariant(QCOLOR_YELLOW);
        }
        else if (index.column() == 19)  // percent complete
        {
            double value = rawValue(index.row(), index.column()).toDouble();

            if (value >= 95.0)
                return QVariant(QCOLOR_RED);
            else if (value >= 90.0)
                return QVariant(QCOLOR_YELLOW);
        }
        else if (index.column() == 20)  // CPI
        {
            double value = rawValue(index.row(), index.column()).toDouble();

            if (value <= 0.8)
                return QVariant(QCOLOR_RED);
            else if (value < 1.0)
                return QVariant(QCOLOR_YELLOW);
        }
    }

    return SqlQueryModel::data(index, role);
}

bool ProjectsModel::setData(const QModelIndex &index, const QVariant &value, int role)
{
    bool wasnew = isNewRecord(index);
    bool result = SqlQueryModel::setData(index, value, role);

    if (wasnew && result)
    {
        QString project_id = data(this->index(index.row(), 0)).toString();
        getDBOs()->addDefaultPMToProject(project_id);
    }

    return result;
}

void ProjectsModel::prepareCopiedRecord(QVector<QVariant>& newrecord, const QModelIndex& sourceIndex)
{
    // Copy columns 5-14; let base class handle making columns 1-2 unique
    for (int col = 5; col <= 14; ++col)
        newrecord[col] = data(this->index(sourceIndex.row(), col));
    // A duplicate lands in the same folder as its source.
    const int folderCol = getColumnNumber(QStringLiteral("folder_id"));
    newrecord[folderCol] = data(this->index(sourceIndex.row(), folderCol));
}

const QModelIndex ProjectsModel::copyRecord(QModelIndex index)
{
    const int row = index.row();
    const QString oldid = data(this->index(row, 0)).toString();

    QModelIndex qi = SqlQueryModel::copyRecord(index);

    if (qi.isValid())
    {
        const QString newid = data(this->index(qi.row(), 0)).toString();

        // Copy project_people records with new GUIDs
        DB_LOCK;
        QSqlQuery query(getDBOs()->getDb());
        query.prepare("SELECT people_id, role, receive_status_report FROM project_people WHERE project_id = ? and deleted = 0 "
                      "AND people_id NOT IN (SELECT people_id FROM project_people WHERE project_id = ? and deleted = 0)");
        query.addBindValue(oldid);
        query.addBindValue(newid);

        if (query.exec())
        {
            QSqlQuery insert(getDBOs()->getDb());
            insert.prepare("INSERT INTO project_people (id, project_id, people_id, role, receive_status_report) VALUES (?, ?, ?, ?, ?)");

            while (query.next())
            {
                QString pid = QUuid::createUuid().toString();

                insert.addBindValue(pid);
                insert.addBindValue(newid);
                insert.addBindValue(query.value(0));
                insert.addBindValue(query.value(1));
                insert.addBindValue(query.value(2));
                insert.exec();

                getDBOs()->pushRowChange("project_people", pid, KeyColumnChange::Insert);
            }
        }
        DB_UNLOCK;

        // Copy project-scoped saved audiences with fresh row IDs.
        DB_LOCK;
        QSqlQuery audienceQuery(getDBOs()->getDb());
        audienceQuery.prepare("SELECT workflow,audience_name,people_source,company_filter,selected_company_ids_json,selected_person_ids_json,recipient_distribution_json,is_default,default_workflows_json,settings_version FROM project_email_audiences WHERE project_id=? AND deleted=0");
        audienceQuery.addBindValue(oldid);
        if (audienceQuery.exec()) {
            QSqlQuery insert(getDBOs()->getDb());
            insert.prepare("INSERT INTO project_email_audiences(id,project_id,workflow,audience_name,people_source,company_filter,selected_company_ids_json,selected_person_ids_json,recipient_distribution_json,is_default,default_workflows_json,settings_version,updateddate) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,CAST(strftime('%s','now') AS INTEGER))");
            while (audienceQuery.next()) {
                const QString id = QUuid::createUuid().toString();
                insert.bindValue(0, id); insert.bindValue(1, newid);
                for (int column = 0; column < 10; ++column) insert.bindValue(column + 2, audienceQuery.value(column));
                if (insert.exec()) getDBOs()->pushRowChange("project_email_audiences", id, KeyColumnChange::Insert);
            }
        }
        DB_UNLOCK;

        getDBOs()->updateDisplayData();
    }

    return qi;
}
