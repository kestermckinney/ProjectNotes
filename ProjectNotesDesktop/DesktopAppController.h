// Copyright (C) 2026 Paul McKinney
// SPDX-License-Identifier: GPL-3.0-only

#ifndef DESKTOPAPPCONTROLLER_H
#define DESKTOPAPPCONTROLLER_H

#include "appidentity.h"

#include <QHash>
#include <QObject>
#include <QPointer>

#include <functional>
#include <QAbstractItemModel>
#include <QStringList>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>
#include <QVector>
#include <QUuid>

#include "ProjectNotesEmail/EmailContentBuilder.h"
#include "ProjectNotesEmail/RecipientAudienceResolver.h"
#include "ProjectNotesEmail/SnapshotTypes.h"
#include "ProjectNotesMeetings/MeetingPreparationFactory.h"
#include "ProjectNotesIntegrations/CommunicationTemplateStore.h"
#include "ProjectNotesIntegrations/ProjectFolderStore.h"

#include <initializer_list>
#include <memory>
#include <optional>
#include <utility>

class QQmlEngine;
class QJSEngine;
class QThread;
class UpdateManager;
class ProjectsModel;
class SortFilterProxyModel;
class SqliteSyncPro;
class SyncIdleMonitor;
struct SyncResult;
class DesktopPluginServices;
namespace PN::Api { class ApiServer; }
namespace PN::Plugins { class PluginRegistry; struct PluginManifest; struct PluginError; }
class FileFinderService;
class Office365SettingsModel;
namespace PN::Contacts { class ContactSyncSettingsModel; }
namespace PN::Comm {
class AsyncSqliteCommunicationRepository;
class ReportRenderer;
class CommunicationsController;
class EmailService;
class LocationAttachmentDownloader;
class RecipientSelectionModel;
class TemplateEditorModel;
class MeetingTemplateEditorModel;
class Office365Service;
class QtNetworkHttpTransport;
class GraphEmailBackend;
class ICloudEmailBackend;
class EmlFileEmailBackend;
class ThunderbirdEmailBackend;
class MeetingService;
class IcsFileMeetingBackend;
class ThunderbirdMeetingBackend;
class GraphMeetingBackend;
class ICloudMeetingBackend;
#if defined(Q_OS_DARWIN)
class MacMailBackend;
class MacCalendarBackend;
#endif
class OutlookClassicEmailBackend;
class OutlookClassicMeetingBackend;
}

// DesktopAppController — the QML bridge for the desktop app.
//
// Mirrors the ProjectNotesMobile AppController pattern (Q_PROPERTY models +
// Q_INVOKABLE CRUD forwarding to global_DBObjects). Grown per phase as screens
// port. Phase 1: shell, projects list, folders. Phase 2: project detail,
// project notes, meeting/note detail (attendees + action items).
//
// It deliberately does NOT own sync yet — the Widgets app keeps its own sync
// lifecycle while the two run side by side. Sync folds in at the parity phase.
class DesktopAppController : public QObject
{
    Q_OBJECT

    Q_PROPERTY(bool viewReportAfterSave READ viewReportAfterSave WRITE setViewReportAfterSave NOTIFY viewReportAfterSaveChanged)
    Q_PROPERTY(bool automaticUpdateChecks READ automaticUpdateChecks WRITE setAutomaticUpdateChecks NOTIFY automaticUpdateChecksChanged)
    Q_PROPERTY(bool apiSupported READ apiSupported CONSTANT)
    Q_PROPERTY(bool apiEnabled READ apiEnabled WRITE setApiEnabled NOTIFY apiStateChanged)
    Q_PROPERTY(QString apiError READ apiError NOTIFY apiStateChanged)

    Q_PROPERTY(QAbstractItemModel* projectsListModel     READ projectsListModel     NOTIFY databaseReady)
    Q_PROPERTY(QAbstractItemModel* projectNotesModel     READ projectNotesModel     NOTIFY databaseReady)
    Q_PROPERTY(QAbstractItemModel* meetingAttendeesModel READ meetingAttendeesModel NOTIFY databaseReady)
    Q_PROPERTY(QAbstractItemModel* notesActionItemsModel READ notesActionItemsModel NOTIFY databaseReady)
    Q_PROPERTY(QAbstractItemModel* contactsModel         READ contactsModel         NOTIFY databaseReady)
    Q_PROPERTY(QAbstractItemModel* companiesModel        READ companiesModel        NOTIFY databaseReady)
    Q_PROPERTY(QAbstractItemModel* allItemsModel         READ allItemsModel         NOTIFY databaseReady)
    Q_PROPERTY(QAbstractItemModel* trackerItemDetailModel READ trackerItemDetailModel NOTIFY databaseReady)
    Q_PROPERTY(QAbstractItemModel* trackerItemCommentsModel READ trackerItemCommentsModel NOTIFY databaseReady)
    Q_PROPERTY(QAbstractItemModel* projectTrackerItemsModel READ projectTrackerItemsModel NOTIFY databaseReady)
    Q_PROPERTY(QAbstractItemModel* projectTeamMembersModel READ projectTeamMembersModel NOTIFY databaseReady)
    Q_PROPERTY(QAbstractItemModel* projectLocationsModel READ projectLocationsModel NOTIFY databaseReady)
    Q_PROPERTY(QAbstractItemModel* statusReportItemsModel READ statusReportItemsModel NOTIFY databaseReady)
    Q_PROPERTY(QAbstractItemModel* searchResultsModel    READ searchResultsModel    NOTIFY databaseReady)
    Q_PROPERTY(QObject* fileFinder READ fileFinder CONSTANT)
    // Application-lifetime communication handoff coordinator. Registered
    // adapters are never invoked by merely exposing this object; a reviewed
    // handoff remains an explicit controller action.
    Q_PROPERTY(QObject* communicationsController READ communicationsController CONSTANT)
    Q_PROPERTY(QObject* recipientSelectionModel READ recipientSelectionModel CONSTANT)
    Q_PROPERTY(QObject* templateEditorModel READ templateEditorModel CONSTANT)
    Q_PROPERTY(QObject* meetingTemplateEditorModel READ meetingTemplateEditorModel CONSTANT)
    Q_PROPERTY(QObject* office365SettingsModel READ office365SettingsModel CONSTANT)
    Q_PROPERTY(QObject* contactSyncSettingsModel READ contactSyncSettingsModel CONSTANT)
    Q_PROPERTY(QString preferredEmailBackend READ preferredEmailBackend WRITE setPreferredEmailBackend NOTIFY emailSettingsChanged)
    Q_PROPERTY(QString thunderbirdExecutable READ thunderbirdExecutable WRITE setThunderbirdExecutable NOTIFY emailSettingsChanged)
    Q_PROPERTY(QString emailSenderAddress READ emailSenderAddress WRITE setEmailSenderAddress NOTIFY emailSettingsChanged)
    Q_PROPERTY(bool databaseOpen READ databaseOpen NOTIFY databaseReady)
    // True while a reviewed meeting is being handed to its calendar backend.
    Q_PROPERTY(bool meetingHandoffBusy READ meetingHandoffBusy NOTIFY meetingReviewChanged)

    // View options (two-way bindable from the Settings screen).
    Q_PROPERTY(bool showClosedProjects READ showClosedProjects WRITE setShowClosedProjects NOTIFY viewOptionsChanged)
    Q_PROPERTY(bool showInternalItems  READ showInternalItems  WRITE setShowInternalItems  NOTIFY viewOptionsChanged)
    Q_PROPERTY(bool newAndAssignedOnly READ newAndAssignedOnly WRITE setNewAndAssignedOnly NOTIFY viewOptionsChanged)
    // Whether the project folder panel is shown beside the icon rail. Persisted
    // per-user like the panel's width; toggled from the View menu and the rail.
    Q_PROPERTY(bool showProjectSidebar READ showProjectSidebar WRITE setShowProjectSidebar NOTIFY viewOptionsChanged)
    // False in builds the App Store updates (Help > Check for Updates is hidden).
    Q_PROPERTY(bool updatesSupported READ updatesSupported CONSTANT)

    // Bumped (coalesced per event-loop turn) whenever the sidebar's per-folder
    // project snapshots go stale — projects proxy reset/filter/data change or a
    // folder membership change. FolderGroup references it so its rows/count
    // bindings re-fetch folderProjects().
    Q_PROPERTY(int sidebarRev READ sidebarRev NOTIFY sidebarRevChanged)
    // Bumped whenever a project's primary project folder may have changed, so
    // bindings re-read primaryProjectLocationId().
    Q_PROPERTY(int projectFolderRev READ projectFolderRev NOTIFY projectFolderRevChanged)

    // Cloud sync — settings are read/written to the same QSettings the Widgets
    // app uses, so both share one configuration.
    Q_PROPERTY(bool    syncEnabled          READ syncEnabled          WRITE setSyncEnabled          NOTIFY syncSettingsChanged)
    Q_PROPERTY(QString syncEmail            READ syncEmail            WRITE setSyncEmail            NOTIFY syncSettingsChanged)
    Q_PROPERTY(QString syncPassword         READ syncPassword         WRITE setSyncPassword         NOTIFY syncSettingsChanged)
    Q_PROPERTY(QString syncEncryptionPhrase READ syncEncryptionPhrase WRITE setSyncEncryptionPhrase NOTIFY syncSettingsChanged)
    Q_PROPERTY(qreal   syncProgress          READ syncProgress NOTIFY syncProgressChanged)  // -1 = idle/hidden, else 0..1
    Q_PROPERTY(int     syncPercent           READ syncPercent  NOTIFY syncProgressChanged)  // 0..100
    Q_PROPERTY(bool    syncHasError          READ syncHasError NOTIFY syncProgressChanged)
    Q_PROPERTY(bool    syncNetworkError      READ syncNetworkError NOTIFY syncProgressChanged)
    Q_PROPERTY(bool    syncActive            READ syncActive   NOTIFY syncProgressChanged)
    Q_PROPERTY(QString syncDetail            READ syncDetail   NOTIFY syncProgressChanged)
    Q_PROPERTY(QString subscriptionStatusText READ subscriptionStatusText NOTIFY subscriptionStatusChanged)
    Q_PROPERTY(QString projectManagerInitials READ projectManagerInitials NOTIFY projectManagerChanged)
    Q_PROPERTY(QString supabaseConnectionInfo READ supabaseConnectionInfo CONSTANT)
    // True once a cloud-sync credential/phrase field has been edited and not yet
    // checked against the host — the Settings screen gates navigation on it (see
    // verifySyncSettings). Cleared by a completed check.
    Q_PROPERTY(bool syncSettingsUnverified READ syncSettingsUnverified NOTIFY syncSettingsUnverifiedChanged)
    Q_PROPERTY(bool syncVerifyInProgress   READ syncVerifyInProgress   NOTIFY syncVerifyInProgressChanged)

    // The size, in logical pixels, of the font the OS draws menus with.
    // Theme.qml's menu type ramp is built on it, so the hand-rolled popup menus
    // (AppMenu, RecordContextMenu, SortMenu, MenuFlyout, the spell-check and
    // zoom menus) match native menus instead of a hardcoded guess. CONSTANT: it
    // is sampled once at startup, so a system font change takes effect on the
    // next launch.
    Q_PROPERTY(int menuFontPixelSize READ menuFontPixelSize CONSTANT)

public:
    explicit DesktopAppController(QObject* parent = nullptr);
    ~DesktopAppController() override;

    static DesktopAppController* create(QQmlEngine* engine, QJSEngine* scriptEngine);

    // Matches the Widgets app's --developer-profile: appends a subdirectory to
    // the data location so a separate dev database is used. Set before the QML
    // engine loads (from main.cpp).
    static void setDeveloperProfile(const QString& profile) { s_developerProfile = profile; }
    // Organization name of the local, per-user QSettings store.
    static QString localSettingsOrganization() { return PN::Identity::settingsOrganization(s_developerProfile); }

    // --test-supabase: route cloud sync at the TEST Supabase instance instead of
    // production. Set from main.cpp before the engine loads.
    static void setTestSupabase(bool test) { s_testSupabase = test; }

    // Disable the GitHub update check (used by the test runner so the suite makes
    // no network calls). Enabled by default.
    static void setUpdateChecksEnabled(bool enabled) { s_updateChecksEnabled = enabled; }

    // Where the cloud sync password and encryption phrase are kept, by account
    // ("Password", "EncryptionPhrase"). Defaults to the platform credential
    // store; tests substitute an in-memory one so they never touch the keyring.
    struct SyncSecretStore
    {
        std::function<QString(const QString& account, QString* error)> read;
        std::function<bool(const QString& account, const QString& secret, QString* error)> write;
        std::function<bool(const QString& account, QString* error)> remove;
    };
    // Also forgets the values the running controller has already read.
    static void setSyncSecretStore(SyncSecretStore store);

    // Absolute app data directory (AppDataLocation + optional developer profile).
    // Matches AppSettings::dataLocation() so both frontends share one location.
    static QString dataLocation();

    // ── Database ─────────────────────────────────────────────────────────────
    Q_INVOKABLE bool openOrCreateDatabase();
    bool databaseOpen() const { return m_databaseOpen; }
    QObject* fileFinder() const;
    QObject* communicationsController() const;
    QObject* recipientSelectionModel() const;
    QObject* templateEditorModel() const;
    QObject* meetingTemplateEditorModel() const;
    QObject* office365SettingsModel() const;
    QObject* contactSyncSettingsModel() const;
    QString preferredEmailBackend() const;
    void setPreferredEmailBackend(const QString &backend);
    QString thunderbirdExecutable() const;
    void setThunderbirdExecutable(const QString &path);
    QString emailSenderAddress() const;
    void setEmailSenderAddress(const QString &address);
    // Starts the native Send Meeting Notes review from persisted IDs. It only
    // loads/builds review state; callers must use the later handoff flow to
    // interact with a backend.
    Q_INVOKABLE bool prepareMeetingNotesReview(const QString& projectId, const QString& noteId);
    // Send Notes: prepares the meeting notes and creates the draft straight
    // away in the configured email client, with no review dialog. Attendees
    // are the To recipients; with none, the user addresses it in the client.
    // Failures are reported through errorOccurred().
    Q_INVOKABLE bool sendMeetingNotes(const QString& projectId, const QString& noteId);
    Q_INVOKABLE bool prepareProjectEmailReview(const QString &projectId, const QString &contactId = {});
    Q_INVOKABLE bool prepareContactEmailReview(const QString &contactId);
    // Creates a draft with the contact's vCard attached and no recipients in
    // the configured email client, without a review dialog; the user
    // addresses it there. Failures are reported through errorOccurred().
    Q_INVOKABLE bool emailContactCard(const QString &contactId);
    Q_INVOKABLE bool prepareLocationEmailReview(const QString &projectId, const QString &locationId, bool attachment);
    Q_INVOKABLE void cancelProjectEmailReview();
    // Starts a read-only review of the project's meeting-notes report.  The
    // reporting date is supplied in the desktop's MM/dd/yyyy display format.
    // Like the one-note route, this never activates an email backend.
    Q_INVOKABLE bool prepareMeetingNotesReportReviewWithOptions(const QString& projectId,
                                                                 const QString& reportingDate,
                                                                 bool internalReport,
                                                                 const QString& emailMode,
                                                                 bool retainHtml,
                                                                 bool displayPdf);
    Q_INVOKABLE bool prepareStatusReportReviewWithOptions(const QString& projectId,
                                                           const QString& reportingDate,
                                                           bool internalReport,
                                                           const QString& emailMode,
                                                           bool retainHtml,
                                                           bool displayPdf);
    Q_INVOKABLE bool prepareTrackerReportReviewWithOptions(const QString& projectId,
                                                            const QString& reportingDate,
                                                            bool internalReport,
                                                            const QString& emailMode,
                                                            const QStringList& itemTypes,
                                                            const QStringList& statuses,
                                                            bool retainHtml,
                                                            bool displayPdf);
    // Restores the fixed project-team report audience and its workflow default
    // selections (status-report recipients are selected by default).
    Q_INVOKABLE bool restoreProjectReportDefaultAudience();
    Q_INVOKABLE QVariantList reviewAudiencePresets() const;
    Q_INVOKABLE bool saveReviewAudiencePreset(const QString& name);
    Q_INVOKABLE bool applyReviewAudiencePreset(const QString& presetId);
    Q_INVOKABLE bool setReviewAudiencePresetDefault(const QString& presetId);
    Q_INVOKABLE bool handoffPreparedReview();
    // Copies a manifest-owned generated report only after the user has chosen
    // an explicit destination. It never launches a client or exports a user
    // supplied attachment.
    Q_INVOKABLE bool saveReviewGeneratedAttachment(const QString& displayName,
                                                   const QString& destination);
    // Called after the native Save As picker confirms an overwrite and before
    // report preparation begins, so publication never races an old file.
    Q_INVOKABLE bool removeExistingReportSaveFile(const QString& destination);
    // Saves a generated report into the project's primary project folder
    // (local or Microsoft Teams), under `subfolder`. Finishes with
    // reportSavedToProjectFolder(); returns false when it cannot start.
    // The last subfolder and format used to save a report to the project folder.
    Q_INVOKABLE QVariantMap reportProjectFolderOptions() const;
    Q_INVOKABLE void setReportProjectFolderOptions(const QString& subfolder, const QString& format);
    // Opens a location path (see openLocationPath()).
    Q_INVOKABLE void openLocation(const QString& path);
    Q_INVOKABLE bool saveReviewGeneratedAttachmentToProjectFolder(const QString& displayName,
                                                                  const QString& projectId,
                                                                  const QString& subfolder,
                                                                  bool overwrite);

    // ── Schedule Meeting ─────────────────────────────────────────────────────
    // Meeting types from Settings > Meeting Templates: [{id, name, durationMinutes}].
    Q_INVOKABLE QVariantList meetingTemplateChoices() const;
    // Loads the project snapshot and renders the meeting type into a review.
    // The result arrives through meetingReviewChanged(); nothing is scheduled.
    // The review shares RecipientSelectionModel and the project's saved
    // audiences with the report reviews.
    Q_INVOKABLE bool prepareMeetingReview(const QString& projectId, const QString& templateId);
    // The prepared review as {ready, templateName, subject, agendaHtml,
    // location, date (MM/dd/yyyy), time (HH:mm), durationMinutes, timeZone,
    // backend, backendLabel, organizer}.
    Q_INVOKABLE QVariantMap meetingReview() const;
    // Applies the dialog's edits, revalidates the project data and hands the
    // meeting to the selected Email and Scheduling backend.  The outcome is
    // reported through meetingHandoffFinished().
    Q_INVOKABLE bool handoffPreparedMeeting(const QString& subject, const QString& agendaHtml,
                                            const QString& location, const QString& date,
                                            const QString& time, int durationMinutes);
    Q_INVOKABLE void closeMeetingReview();
    // Copies the selected meeting attendees (required and optional, organizer
    // excluded) to the clipboard as "Name <address>, …", ready to paste into
    // Calendar's invitees field. Returns how many were copied.
    Q_INVOKABLE int copyMeetingAttendees() const;
    bool meetingHandoffBusy() const { return m_meetingHandoffBusy; }

    // ── Models ───────────────────────────────────────────────────────────────
    QAbstractItemModel* projectsListModel() const;
    QAbstractItemModel* projectNotesModel() const;
    QAbstractItemModel* meetingAttendeesModel() const;
    QAbstractItemModel* notesActionItemsModel() const;
    QAbstractItemModel* contactsModel() const;
    QAbstractItemModel* companiesModel() const;
    QAbstractItemModel* allItemsModel() const;
    QAbstractItemModel* trackerItemDetailModel() const;
    QAbstractItemModel* trackerItemCommentsModel() const;
    QAbstractItemModel* projectTrackerItemsModel() const;
    QAbstractItemModel* projectTeamMembersModel() const;
    QAbstractItemModel* projectLocationsModel() const;
    QAbstractItemModel* statusReportItemsModel() const;
    QAbstractItemModel* searchResultsModel() const;

    // ── Global search ────────────────────────────────────────────────────────
    Q_INVOKABLE void performSearch(const QString& text);

    // ── XML import / export ──────────────────────────────────────────────────
    // Paths may be plain filesystem paths or file:// URLs (as QML FileDialog gives).
    Q_INVOKABLE bool importXmlFile(const QString& fileUrlOrPath);
    Q_INVOKABLE bool exportRecordXml(const QString& tableName, const QString& recordId,
                                     const QString& fileUrlOrPath);

    // ── vCard export ─────────────────────────────────────────────────────────
    // Suggested save name for a contact's card ("<name>.vcf"), or "" when the
    // contact doesn't exist.
    Q_INVOKABLE QString contactVCardFileName(const QString& contactId) const;
    Q_INVOKABLE bool exportContactVCard(const QString& contactId, const QString& fileUrlOrPath);
    // Drag.mimeData for dragging a contact out to another application: the
    // card written to "<name>.vcf" in the transient cache (as text/uri-list,
    // for file managers) plus the card itself (text/vcard, text/x-vcard, for
    // mail and contacts apps). Empty when the contact doesn't exist or the
    // file can't be written. The files are removed with the rest of the cache.
    Q_INVOKABLE QVariantMap contactVCardDragData(const QString& contactId);

    // ── Preferences (managing company / project manager, by id) ──────────────
    bool viewReportAfterSave() const;
    void setViewReportAfterSave(bool enabled);
    // Whether the quiet launch-time update check runs. Help > Check for
    // Updates works either way. Stored per machine; defaults to on.
    bool automaticUpdateChecks() const;
    void setAutomaticUpdateChecks(bool enabled);
    // The local API other programs on this computer can use. Off by default and
    // stored per machine. The Mac App Store build does not offer it.
    static bool apiSupported();
    bool apiEnabled() const;
    void setApiEnabled(bool enabled);
    // Why the API is not running although it is enabled, or empty.
    QString apiError() const { return m_apiError; }
    Q_INVOKABLE QString managingCompanyId() const;
    Q_INVOKABLE void    setManagingCompanyId(const QString& companyId);
    Q_INVOKABLE QString projectManagerId() const;
    Q_INVOKABLE void    setProjectManagerId(const QString& contactId);
    // Initials derived from the configured project manager's name (e.g. "Paul
    // McKinney" -> "PM"); empty when no project manager has been set.
    QString projectManagerInitials() const;

    // Index of the last-selected tab on the project detail page, remembered per
    // project (Status Report = 0, Tracker = 1, Team = 2, Locations = 3, Notes =
    // 4). Defaults to the Tracker tab when no setting has been saved yet for
    // that project.
    Q_INVOKABLE int     lastProjectDetailTab(const QString& projectId) const;
    Q_INVOKABLE void    setLastProjectDetailTab(const QString& projectId, int index);

    // Draggable header height on the project detail page, persisted per-user
    // (local QSettings, not the synced application_settings table). Returns 0
    // when no preference has been saved yet.
    Q_INVOKABLE int     projectDetailHeaderHeight() const;
    Q_INVOKABLE void    setProjectDetailHeaderHeight(int height);

    // Draggable width on the project sidebar (folder list panel), persisted
    // per-user (same local QSettings store as above). Returns 0 when no
    // preference has been saved yet, so QML falls back to Theme.sidebarWidth.
    Q_INVOKABLE int     projectSidebarWidth() const;
    Q_INVOKABLE void    setProjectSidebarWidth(int width);

    // UI zoom level (Theme.uiScale), persisted per-user (same local QSettings
    // store as above). Stored/returned as a whole percentage (e.g. 130 for
    // 1.30x) to avoid floating-point round-tripping through QSettings; returns
    // 0 when no preference has been saved yet, so QML falls back to 1.0.
    Q_INVOKABLE int     uiZoomPercent() const;
    Q_INVOKABLE void    setUiZoomPercent(int percent);

    // Main window geometry, persisted per-user (same shared QSettings store, but
    // under its own key namespace — this is a separate top-level window from the
    // Widgets app's, which persists its own geometry independently). Returns an
    // empty map (no "valid" key) the first time the app runs, before anything has
    // been saved; Main.qml keeps its built-in defaults in that case. Restored in
    // Component.onCompleted, saved from the window's onClosing handler.
    Q_INVOKABLE QVariantMap windowGeometry() const;
    Q_INVOKABLE void        saveWindowGeometry(int x, int y, int width, int height, bool maximized);

    // ── View options ─────────────────────────────────────────────────────────
    bool showClosedProjects() const;
    void setShowClosedProjects(bool v);
    bool showInternalItems() const;
    void setShowInternalItems(bool v);
    bool newAndAssignedOnly() const;
    void setNewAndAssignedOnly(bool v);
    bool showProjectSidebar() const;
    void setShowProjectSidebar(bool v);

    // ── Quick search ─────────────────────────────────────────────────────────
    Q_INVOKABLE void setQuickSearch(QAbstractItemModel* model, const QString& text);
    // Current quick-search text for a model — lets the top bar's search field
    // resync itself to whichever section it's showing when the rail switches.
    Q_INVOKABLE QString getQuickSearch(QAbstractItemModel* model) const;

    // ── Clipboard ────────────────────────────────────────────────────────────
    // Plain text off the system clipboard, for the note editor's "Paste
    // Unformatted" — mirrors TextEdit::slotPasteUnformated() in the Widgets
    // app, which inserts clipboard->text() directly instead of going through
    // the normal rich-text paste() path.
    Q_INVOKABLE QString clipboardPlainText() const;
    Q_INVOKABLE void copyTextToClipboard(const QString& text) const;

    // ── Platform font metrics ────────────────────────────────────────────────
    // Backing reader for the property above: the platform's own menu font
    // (macOS: [NSFont menuFontOfSize:0], 13pt; Windows: the lfMenuFont out of
    // NONCLIENTMETRICS, usually Segoe UI 9pt = 12px at 96dpi), falling back to
    // the general UI font on a platform that doesn't publish a separate one.
    int menuFontPixelSize() const;

    // ── Keyboard shortcuts ───────────────────────────────────────────────────
    // Render a portable Qt key sequence ("Ctrl+N", "Ctrl+,") as the current
    // platform's native display text ("Ctrl+N" on Windows/Linux, "⌘N" on
    // macOS). AppShortcuts.qml holds the one canonical portable sequence per
    // action; this is just the display side — the actual Shortcut items in
    // Main.qml bind the same portable strings directly, and Qt's own platform
    // integration remaps Ctrl<->Cmd for them, so the key shown here always
    // matches the key that actually fires.
    Q_INVOKABLE QString nativeShortcutText(const QString& portableSequence) const;

    // ── Column filter editor (mirrors the Widgets Filter Data dialog) ────────
    // Searchable columns of a list model: [{ field, label, isDate }].
    Q_INVOKABLE QVariantList filterColumns(QAbstractItemModel* model) const;
    // Distinct display values present in a column (for the value checkboxes).
    // Distinct values for a filterable column, as [{value, label}, ...]. `value`
    // is the raw stored value (what filtering matches against); `label` is what
    // to display — for foreign-key columns (e.g. client_id) that resolves the
    // id to its lookup table's display column (e.g. client_name), matching the
    // Widgets filter dialog's delegate-rendered value list.
    Q_INVOKABLE QVariantList columnDistinctValues(QAbstractItemModel* model, const QString& field) const;
    // Apply the editor's per-column selections. Each spec:
    //   { field, values:[...], search:"", rangeStart:"", rangeEnd:"" }.
    Q_INVOKABLE void applyColumnFilters(QAbstractItemModel* model, const QVariantList& specs);
    // Clear all user column filters on a model.
    Q_INVOKABLE void clearColumnFilters(QAbstractItemModel* model);
    // The model's currently-active filter specs, in the same shape
    // applyColumnFilters() consumes — lets a caller preload/merge with
    // whatever's already active instead of blindly overwriting it (used by
    // FilterDialog's preload and by applyQuickFilter's merge below).
    Q_INVOKABLE QVariantList activeColumnFilters(QAbstractItemModel* model);
    // Apply one Quick Filter entry: merges `field`/`values` into whatever
    // column filters are already active (read via activeColumnFilters()) and
    // applies the combined set — so clicking a second Quick Filter stacks
    // with the first instead of replacing it. Re-clicking the same field with
    // the same values removes it instead (toggle), so a checkmarked Quick
    // Filter menu item is idempotent to click again.
    Q_INVOKABLE void applyQuickFilter(QAbstractItemModel* model, const QString& field, const QVariantList& values);
    // True if the model has any active column filter (quick or manual) —
    // drives the Filter button's highlighted state. Read filterRev first in
    // the same QML binding to pick up changes (a plain bool return has no
    // change notification of its own).
    Q_INVOKABLE bool hasActiveColumnFilters(QAbstractItemModel* model) const;
    // Bumped whenever a model's active column filters change (apply/clear/
    // quick filter) — see hasActiveColumnFilters().
    Q_PROPERTY(int filterRev READ filterRev NOTIFY filterRevChanged)
    int filterRev() const { return m_filterRev; }
    // Re-run a list model's query (context-menu "Refresh").
    Q_INVOKABLE void refreshModel(QAbstractItemModel* model);
    // The Q_PROPERTY model behind a rail section — the one canonical mapping
    // FilterDialog, the quick-search resync, and Quick Filter/Sort all share
    // (previously duplicated per-caller). Covers all 9 filterable sections:
    // projects/items/contacts/companies plus the 5 project sub-tab sections
    // (statusreport/trackeritems/team/locations/notes). Returns nullptr for
    // an unrecognized section.
    Q_INVOKABLE QAbstractItemModel* modelForSection(const QString& section) const;

    // ── Sort ─────────────────────────────────────────────────────────────────
    // Columns a list can be sorted by: [{ field, label }]. Deliberately not
    // filterColumns() — that skips DBNotSearchable columns, which on
    // TrackerItemsModel excludes project_name/project_number, exactly what
    // you'd most want to sort the master Items list by. Skips only the hidden
    // id column and long free-text (DBHtml) columns.
    Q_INVOKABLE QVariantList sortColumns(QAbstractItemModel* model) const;
    // Sort `model` by `field`, persisted the same way column filters are
    // (application_settings, not QSettings) so it follows the user across
    // synced machines. Sorts at the proxy (SortFilterProxyModel::sort()) so
    // foreign-key columns sort by their resolved display text, not the raw id.
    Q_INVOKABLE void applySort(QAbstractItemModel* model, const QString& field, bool descending);
    // Restore natural (the model's base ORDER BY) order.
    Q_INVOKABLE void clearSort(QAbstractItemModel* model);
    // The model's current sort, as {field, descending} ({} if unsorted) — for
    // the Sort menu's checkmarks.
    Q_INVOKABLE QVariantMap activeSort(QAbstractItemModel* model) const;
    // Bumped whenever a model's sort changes (applySort/clearSort) — read
    // first in a QML binding the same way filterRev is, for reactivity.
    Q_PROPERTY(int sortRev READ sortRev NOTIFY sortRevChanged)
    int sortRev() const { return m_sortRev; }

    // The projects in `folderId` that are currently *visible* in the projects
    // list proxy (i.e. that survive the active quick-search / column filter),
    // as [{id, project_number, project_name, project_status}]. "" = every
    // visible project (the "All Projects" group). Served from a snapshot built
    // in one pass over the proxy and cached until sidebarRev bumps — replaces
    // the old per-folder full-model Repeater + O(rows) folderVisibleCount().
    // A Folder filter on the projects list is ignored here, so every group
    // keeps its projects while the list shows one folder.
    Q_INVOKABLE QVariantList folderProjects(const QString& folderId);
    int sidebarRev() const { return m_sidebarRev; }

    // Folder filter on the projects list, driven by clicking a sidebar folder.
    // folderId "" filters to Not Categorized; filtering to the folder that is
    // already the only one shown clears the folder filter instead.
    Q_INVOKABLE void filterProjectsByFolder(const QString& folderId);
    Q_INVOKABLE void clearProjectFolderFilter();
    // Values of the active Folder filter: [] when there is none, [""] for Not
    // Categorized. Re-read on filterRev.
    Q_INVOKABLE QStringList projectFolderFilter() const;

    // ── Plugin menus ─────────────────────────────────────────────────────────
    // Record menus that JavaScript plugins contribute to this model's entity,
    // as [{ title, submenu, index }]. `index` is an opaque handle into a
    // per-call cache; pass it back to runPluginMenu. Rebuilt on each call, so
    // query it right before showing the menu.
    Q_INVOKABLE QVariantList pluginMenusForModel(QAbstractItemModel* model);
    // As above, but keyed directly by table name — for heterogeneous lists (the
    // global search results) where each row's table isn't the model's own table.
    Q_INVOKABLE QVariantList pluginMenusForTable(const QString& table);
    // Run a plugin menu against a record (its key, in the menu's entity).
    Q_INVOKABLE void runPluginMenu(QAbstractItemModel* model,
                                   const QString& recordId, int index);
    Q_INVOKABLE void runPluginMenuForTable(const QString& table,
                                           const QString& recordId, int index);
    // The source SQL table backing a (possibly proxied) model — used by the QML
    // record menus to route Export XML for a sub-table row. Empty if unknown.
    Q_INVOKABLE QString tableNameForModel(QAbstractItemModel* model);

    // Global (dataless) plugin menus — Plugins > Settings/Utilities/etc. in the
    // Widgets menu bar (dataexport is empty, so they never appear on a record's
    // right-click menu). Surfaced from the app menu's Plugins group. Same
    // { title, submenu, index }-cache pattern as pluginMenusForTable() above.
    Q_INVOKABLE QVariantList globalPluginMenus();
    // Run one: calls the plugin function directly with its configured
    // parameter, no record/XML involved (mirrors MainWindow::slotPluginMenu).
    Q_INVOKABLE void runGlobalPluginMenu(int index);
    // The page the user is looking at, reported by Main.qml whenever it
    // changes; JavaScript plugins read it through app.currentView().
    Q_INVOKABLE void setCurrentView(const QString& section, const QString& entity,
                                    const QString& key, const QString& tab);

    // ── Filters (scope child models to a project / note) ─────────────────────
    Q_INVOKABLE void setProjectFilter(const QString& projectId);
    Q_INVOKABLE void setNoteFilter(const QString& noteId);
    Q_INVOKABLE void refreshProjectNotes();
    Q_INVOKABLE void refreshMeetingAttendees();
    Q_INVOKABLE void refreshNoteActionItems();
    Q_INVOKABLE void refreshAllItems();
    // Activation-time variant: first visit loads, later visits re-query only
    // if the model was marked dirty by a write since the last refresh.
    Q_INVOKABLE void ensureAllItemsLoaded();
    Q_INVOKABLE void refreshTeamMembers();
    Q_INVOKABLE void refreshProjectLocations();
    Q_INVOKABLE void refreshStatusItems();
    Q_INVOKABLE void refreshTrackerComments();

    // ── Row / id lookup helpers ──────────────────────────────────────────────
    Q_INVOKABLE QString projectIdAtRow(int row) const;
    // Row of a note in the notes list of the project on screen, or -1.
    Q_INVOKABLE int     projectNoteRowForId(const QString& noteId) const;
    Q_INVOKABLE int     projectRowForId(const QString& projectId) const;
    Q_INVOKABLE QString projectNumberForId(const QString& projectId) const;
    Q_INVOKABLE QString projectNameForId(const QString& projectId) const;
    Q_INVOKABLE QString companyNameForId(const QString& companyId) const;
    Q_INVOKABLE int     companyRowForId(const QString& companyId) const;
    Q_INVOKABLE QString companyIdAtRow(int row) const;
    Q_INVOKABLE int     contactsRowForId(const QString& contactId) const;
    Q_INVOKABLE QString contactNameForId(const QString& contactId) const;

    // Locate a project note for the global-search "open" action. Scopes the
    // notes model to the note's project (so ProjectNoteDetailPage can read it
    // by row) and returns { row, projectId }; row is -1 if the note is gone.
    // projectId may be passed in from the search row, or left empty to resolve
    // it from the note id (the Meeting Attendees hit only carries the note id).
    Q_INVOKABLE QVariantMap noteLocationForId(const QString& noteId,
                                              const QString& projectId = QString());

    // ── Picker lists ([{id,name}]) for company / contact combos ──────────────
    Q_INVOKABLE QVariantList companyList() const;
    Q_INVOKABLE QVariantList contactList() const;
    // All projects ([{id,name}], name = "number  project name") — backs the
    // "Move To…" project combo.
    Q_INVOKABLE QVariantList projectList() const;
    // Team members of a project ([{id,name}]) for the Assigned To / Identified By
    // / Primary Contact combos on project-scoped screens (mirrors the Widgets
    // team combos). Any id in `includeIds` that is not a current team member is
    // still appended, so an existing assignment to someone since removed from the
    // team continues to display.
    Q_INVOKABLE QVariantList teamMemberList(const QString& projectId,
                                            const QStringList& includeIds = {}) const;
    // Meeting notes for a project ([{id,title,date}]), newest first — backs the
    // "Move To…" meeting picker for action items.
    Q_INVOKABLE QVariantList notesForProject(const QString& projectId) const;
    // Most recent comments/updates on a tracker item ([{date,by,note}]), newest
    // first — backs the compact preview on each card of the master Items list
    // (ItemsPage).
    Q_INVOKABLE QVariantList recentCommentsForItem(const QString& itemId, int limit) const;

    // ── Static option lists (ComboBox models) ────────────────────────────────
    Q_INVOKABLE QStringList projectStatusOptions() const;
    Q_INVOKABLE QStringList invoicingPeriodOptions() const;
    Q_INVOKABLE QStringList statusReportPeriodOptions() const;
    Q_INVOKABLE QStringList itemTypeOptions() const;
    Q_INVOKABLE QStringList itemPriorityOptions() const;
    Q_INVOKABLE QStringList itemStatusOptions() const;
    Q_INVOKABLE QStringList fileTypeOptions() const;
    Q_INVOKABLE QStringList statusItemCategoryOptions() const;

    // ── Projects CRUD ────────────────────────────────────────────────────────
    // Stages a new project in the model cache and returns its proxy row; the row
    // is only written once saveProject() has a project number and name for it
    // (both are NOT NULL and unique in the schema). Use discardNewProject() to
    // drop it again if the user leaves without filling those in.
    Q_INVOKABLE int         addProject();
    Q_INVOKABLE bool        discardNewProject(int row);
    // Id of the project the last save created from a staged row. The page that
    // typed the fields adopts it from here rather than by row index, which the
    // insert can move when the list re-sorts.
    Q_INVOKABLE QString     lastCreatedProjectId() const { return m_lastCreatedProjectId; }
    // Next free 5-digit project number, offered as the starting value for a new
    // project. Nothing is written by asking.
    Q_INVOKABLE QString     nextProjectNumber() const;
    Q_INVOKABLE bool        deleteProject(int row);
    Q_INVOKABLE QVariantMap getProjectData(int row) const;
    Q_INVOKABLE bool        saveProject(int row,
                                        const QString& projectNumber, const QString& projectName,
                                        const QString& projectStatus, const QString& primaryContactId,
                                        const QString& companyId, const QString& lastStatusDate,
                                        const QString& lastInvoiceDate, const QString& invoicingPeriod,
                                        const QString& statusReportPeriod,
                                        const QString& budget, const QString& actual,
                                        const QString& bcwp, const QString& bcws,
                                        const QString& bac);

    // ── Project notes CRUD ───────────────────────────────────────────────────
    Q_INVOKABLE int         addProjectNote(const QString& projectId);
    Q_INVOKABLE bool        deleteProjectNote(int row);
    Q_INVOKABLE QVariantMap getProjectNoteData(int row) const;
    Q_INVOKABLE QString     projectNoteIdAtRow(int row) const;
    Q_INVOKABLE bool        saveProjectNote(int row, const QString& title, const QString& date,
                                            const QString& note, bool internalItem);
    // Duplicate a note (Widgets parity): copies project + title, resets the date
    // to now, leaves the note body blank, copies attendees, and does not copy
    // action items. Returns the new note's proxy row, or -1 on failure.
    Q_INVOKABLE int         copyProjectNote(const QString& noteId);

    // ── Meeting attendees CRUD ───────────────────────────────────────────────
    Q_INVOKABLE int         addAttendee(const QString& noteId);
    Q_INVOKABLE bool        deleteAttendee(int row);
    Q_INVOKABLE QVariantMap getAttendeeData(int row) const;
    Q_INVOKABLE bool        saveAttendee(int row, const QString& contactId);

    // ── Note action items ────────────────────────────────────────────────────
    Q_INVOKABLE int         addNoteActionItem(const QString& noteId, const QString& projectId);
    Q_INVOKABLE bool        deleteNoteActionItem(int row);
    // Full field values for the action item at proxy |row| (for inline editing).
    Q_INVOKABLE QVariantMap getNoteActionItemData(int row) const;
    // Save the editable action-item fields inline on the notes page.
    Q_INVOKABLE bool        saveNoteActionItem(int row, const QString& itemName,
                                const QString& itemType, const QString& priority,
                                const QString& status, const QString& assignedTo,
                                const QString& identifiedBy, const QString& dateIdentified,
                                const QString& dateDue, const QString& description,
                                const QString& lastUpdate, const QString& dateResolved);

    // ── Contacts CRUD ─────────────────────────────────────────────────────────
    Q_INVOKABLE int         addContact();
    Q_INVOKABLE bool        deleteContact(int row);
    Q_INVOKABLE QVariantMap getContactData(int row) const;
    Q_INVOKABLE QString     contactIdAtRow(int row) const;
    Q_INVOKABLE bool        saveContact(int row, const QString& name, const QString& email,
                                       const QString& officePhone, const QString& cellPhone,
                                       const QString& companyId, const QString& role);
    // Parses vCard(s) dropped onto the Contacts list (see vcardparser.h). Each
    // contact's company is resolved to a company (associated if it already
    // exists, created otherwise) and the contact is added/looked up against
    // it. fileUrls are local file:// URLs to read and scan for vCard blocks
    // (e.g. a dropped .vcf); text is raw vCard data already carried by the
    // drop itself (a direct MIME vCard drag, or plain text starting with
    // BEGIN:VCARD) — pass an empty string when there is none. Returns the
    // number of contacts found (0 if none, which also reports errorOccurred).
    Q_INVOKABLE int         addContactsFromVCardDrop(const QStringList& fileUrls, const QString& text);

    // ── Companies CRUD ───────────────────────────────────────────────────────
    Q_INVOKABLE int         addCompany();
    Q_INVOKABLE bool        deleteCompany(int row);
    Q_INVOKABLE QVariantMap getCompanyData(int row) const;
    Q_INVOKABLE QString     companyIdAtProxyRow(int row) const;
    Q_INVOKABLE bool        saveCompany(int row, const QString& companyName);

    // ── Tracker items (risks/issues/action items) ────────────────────────────
    Q_INVOKABLE void        openTrackerItem(const QString& itemId);
    Q_INVOKABLE int         addTrackerItem(const QString& projectId);
    Q_INVOKABLE bool        deleteTrackerItemDetail(int row);
    Q_INVOKABLE QVariantMap getTrackerItemDetailData(int row) const;
    Q_INVOKABLE QString     allItemIdAtRow(int row) const;
    Q_INVOKABLE bool        saveTrackerItemDetail(int row, const QString& itemId,
                                const QString& itemNumber, const QString& itemType,
                                const QString& itemName, const QString& description,
                                const QString& identifiedBy, const QString& assignedTo,
                                const QString& priority, const QString& status,
                                const QString& dateIdentified, const QString& dateDue,
                                bool internalItem,
                                const QString& lastUpdate, const QString& dateResolved);
    Q_INVOKABLE bool        isItemNameUnique(const QString& projectId, const QString& itemId, const QString& itemName) const;
    Q_INVOKABLE bool        isItemNumberUnique(const QString& projectId, const QString& itemId, const QString& itemNumber) const;

    // ── Move a tracker item to a different project and/or meeting ────────────
    // Read-only preview of what moving `itemId` to `newProjectId` would do:
    // { valid, projectName, oldNumber, newNumber, willRenumber, willClearMeeting,
    //   meetingTitle, membersToAdd:[{id,name}] }. `valid` is false when
    // newProjectId is empty/unknown or equals the item's current project. Used
    // for the drag-and-drop move path's confirmation prompt; the Move To…
    // dialog uses willRenumber/membersToAdd for its own inline hints and picks
    // the meeting explicitly rather than relying on willClearMeeting.
    Q_INVOKABLE QVariantMap checkTrackerItemMove(const QString& itemId, const QString& newProjectId) const;
    // Perform the move: reassigns project_id (renumbering if the current
    // item_number collides in the destination, and auto-adding assigned_to/
    // identified_by to the destination project's team) when newProjectId
    // differs from the item's current project, and always sets note_id to
    // newNoteId (empty for "no meeting"). Passing the item's current
    // project/note is a no-op. Used by both the "Move To…" dialog (explicit
    // project + meeting) and the sidebar drag/drop path (explicit project,
    // empty note — meetings are project-scoped and can't follow a cross-
    // project move).
    Q_INVOKABLE bool        moveTrackerItem(const QString& itemId, const QString& newProjectId,
                                            const QString& newNoteId);

    // ── Tracker item comments ────────────────────────────────────────────────
    Q_INVOKABLE int         addComment(const QString& itemId);
    Q_INVOKABLE bool        deleteComment(int row);
    Q_INVOKABLE QVariantMap getCommentData(int row) const;
    Q_INVOKABLE bool        saveComment(int row, const QString& date,
                                        const QString& note, const QString& updatedBy);

    // ── Project team members ─────────────────────────────────────────────────
    Q_INVOKABLE int         addTeamMember(const QString& projectId);
    Q_INVOKABLE bool        deleteTeamMember(int row);
    Q_INVOKABLE QVariantMap getTeamMemberData(int row) const;
    Q_INVOKABLE bool        saveTeamMember(int row, const QString& contactId,
                                           const QString& role, bool receiveStatusReport);
    // Add contactId to projectId's team in one step (the Team picker). Writes the
    // source model directly, so a filter on the team list can't redirect the
    // write to another row. Reports a duplicate or a failed save through
    // errorOccurred() and returns false.
    Q_INVOKABLE bool        addTeamMemberContact(const QString& projectId,
                                                 const QString& contactId);
    // Same vCard parsing as addContactsFromVCardDrop() (company resolved/created,
    // contact added/looked up), plus each contact is added to projectId's team
    // via addContactToProjectTeam() (silently skipping anyone already on it).
    Q_INVOKABLE int         addTeamMembersFromVCardDrop(const QString& projectId,
                                const QStringList& fileUrls, const QString& text);

    // ── Project locations ────────────────────────────────────────────────────
    Q_INVOKABLE int         addProjectLocation(const QString& projectId);
    Q_INVOKABLE bool        deleteProjectLocation(int row);
    Q_INVOKABLE QVariantMap getProjectLocationData(int row) const;
    Q_INVOKABLE bool        saveProjectLocation(int row, const QString& locationType,
                                                const QString& description, const QString& path);
    // Add a location for a browsed file or a dropped file / web link. The path
    // is set on the model, which auto-detects the file type and description.
    Q_INVOKABLE bool        addProjectLocationFromUrl(const QString& projectId,
                                                      const QString& fileUrlOrPath);
    // Set just the path on an existing location row (used by the per-row browse
    // button); the model re-derives the file type + description.
    Q_INVOKABLE bool        setProjectLocationPath(int row, const QString& fileUrlOrPath);
    // Keeps access to a file or folder the user picked, across restarts, in
    // the sandboxed App Store build (a no-op elsewhere). Call it from pickers
    // whose result the app reads again later.
    Q_INVOKABLE void        rememberLocation(const QString& fileUrlOrPath);
    bool updatesSupported() const { return s_updateChecksEnabled; }
    // Open a location with the OS default handler (browser, Office deep link, or
    // local file), using desktop services like the Widgets app.
    Q_INVOKABLE void        openProjectLocation(int row);
    // Opens a stored location path the same way: a local file or folder, a
    // URL, or a SharePoint Office document in its desktop app.
    void                    openLocationPath(const QString& path);

    // ── Primary project folder ───────────────────────────────────────────────
    // The project's primary project folder: a live File Folder location or a
    // Microsoft Teams folder (a SharePoint Web Link), or "" when it has none.
    // Re-read on projectFolderRev.
    Q_INVOKABLE QString     primaryProjectLocationId(const QString& projectId) const;
    // {kind: "local"|"teams", path, writable} for the folder project files
    // go to (see projectFolderForFiles()), or {}.
    Q_INVOKABLE QVariantMap projectFolderInfo(const QString& projectId) const;
    // Whether a location row may be made the primary project folder.
    Q_INVOKABLE bool        canBeProjectFolder(const QString& locationType, const QString& fullPath) const;
    PN::Comm::ProjectFolder primaryProjectFolder(const QString& projectId) const;
    // The folder saves and plugins' projectFiles use: the primary project
    // folder, unless it is a Teams folder the Office 365 account cannot save
    // into and the project also has a local folder, which is used instead.
    // preferLocal selects an existing local project folder before the primary.
    PN::Comm::ProjectFolder projectFolderForFiles(const QString& projectId, bool preferLocal = false) const;
    PN::Comm::ProjectFolderStore* projectFolderStore() const { return m_projectFolderStore; }
    // True once the user has set or cleared the primary project folder, which
    // stops File Finder from choosing one.
    Q_INVOKABLE bool        projectFolderChosenByUser(const QString& projectId) const;
    // locationId "" leaves the project without a project folder. Either way
    // the choice is the user's from then on.
    Q_INVOKABLE bool        setPrimaryProjectLocation(const QString& projectId, const QString& locationId);
    // Hand the choice back to File Finder, which fills in a primary project
    // folder on its next scan if the project has none.
    Q_INVOKABLE bool        letFileFinderChooseProjectFolder(const QString& projectId);
    int projectFolderRev() const { return m_projectFolderRev; }

    // ── Status report items ──────────────────────────────────────────────────
    Q_INVOKABLE int         addStatusItem(const QString& projectId);
    Q_INVOKABLE bool        deleteStatusItem(int row);
    Q_INVOKABLE QVariantMap getStatusItemData(int row) const;
    Q_INVOKABLE bool        saveStatusItem(int row, const QString& category, const QString& description);

    Q_INVOKABLE QString     lastSaveError() const;

    // ── Duplicate a tracker item ─────────────────────────────────────────────
    // Copies the item (new id, "Copy of …" name, next item number in its
    // project) — the Widgets "Copy Item" action. Returns the new item's id, or
    // an empty string on failure.
    Q_INVOKABLE QString copyTrackerItem(const QString& itemId);

    // ── Duplicate any record ─────────────────────────────────────────────────
    // The generic Widgets "Copy" action, for every record menu in the QML shell.
    // Each record type keeps its own copy rules because the work is done by the
    // model's SqlQueryModel::copyRecord() override: a project copies its team, a
    // note copies its attendees and resets the date, a tracker item takes the
    // next item number in its project, and unique text columns come across
    // prefixed "Copy of ".
    //
    // canDuplicate*() answers whether a record menu should offer Duplicate at
    // all. False for read-only models, for tables with no model to copy with,
    // and for the two join tables — project_people and meeting_attendees —
    // whose composite unique key (parent + person) makes a copy a guaranteed
    // clash; the Widgets TableView context menu leaves out those same two.
    Q_INVOKABLE bool    canDuplicateModel(QAbstractItemModel* model);
    Q_INVOKABLE bool    canDuplicateTable(const QString& table);
    // Duplicate |recordId| from the table |model| displays. Returns the new
    // record's id, or an empty string on failure (errorOccurred() carries the
    // reason, typically a unique-value clash from copying the same row twice).
    Q_INVOKABLE QString duplicateRecord(QAbstractItemModel* model, const QString& recordId);
    // Same, addressed by table name — for menus that know only the table their
    // row came from (search hits, detail-page sub-lists).
    Q_INVOKABLE QString duplicateRecordInTable(const QString& table, const QString& recordId);

    // ── Help ▸ maintenance actions (mirror the Widgets Help menu) ────────────
    Q_INVOKABLE QString appVersion() const;   // APP_VERSION_STRING
    // Compile-time build timestamp ("Aug  7 2026 14:32:10"), same __DATE__/
    // __TIME__ source as the Widgets AboutDialog's BUILDV.
    Q_INVOKABLE QString buildTimestamp() const;
    // Qt version the running app is actually linked against (qVersion()), not
    // just the header version it was compiled with — matches the Widgets
    // AboutDialog's Qt Version line.
    Q_INVOKABLE QString qtRuntimeVersion() const;
    // Active --developer-profile name, or "" when running under the default
    // profile — matches the Widgets app's window-title "((profile))" prefix.
    Q_INVOKABLE QString developerProfile() const { return s_developerProfile; }
    // Query GitHub for a newer release; answers via updateAvailable() /
    // upToDate() / updateCheckFailed(). The silent variant is for the automatic
    // launch-time check: it stays quiet unless an update is actually available.
    Q_INVOKABLE void checkForUpdates();
    Q_INVOKABLE void checkForUpdatesSilent();
    // Download the platform installer for the last-offered update and run it
    // unattended (silent install + relaunch on Windows/macOS). Progress is
    // reported via updateDownloadStarted()/updateDownloadProgress() so the QML
    // shell can show a themed dialog; on success the app must quit
    // (quitForUpdate() → Qt.quit()).
    Q_INVOKABLE void installUpdate();
    // Abort an in-flight update download (themed Cancel button).
    Q_INVOKABLE void cancelUpdateDownload();
    // Zip every *.log into a timestamped archive on the Desktop and open a
    // pre-addressed support email; reports the outcome via infoOccurred().
    Q_INVOKABLE void sendLogsToSupport();

    // ── Cloud sync ───────────────────────────────────────────────────────────
    Q_INVOKABLE void syncNow();    // configure + trigger an immediate sync cycle
    // Full re-sync: marks every row dirty (re-push) and clears pull watermarks
    // (re-pull everything) — mirrors the Widgets "Sync All" menu action and the
    // Mobile app's "Sync All…" action.
    Q_INVOKABLE void syncAll();
    Q_INVOKABLE void stopSync();   // stop the background sync loop
    // Show the SqliteSyncPro stats window (upload/download chart + per-table
    // byte/row counts) — mirrors the Widgets app's File > Cloud Sync Settings >
    // Sync Stats action. m_syncApi lives on its own worker thread, but this is a
    // plain (non-queued) call, so it runs synchronously on the calling — GUI —
    // thread, which is required since it creates/shows a QWidget window.
    Q_INVOKABLE void showSyncStats();

    // Check the saved sync email/password against the sync host, and confirm the
    // saved encryption phrase can decrypt the account's existing rows. Runs off
    // the GUI thread; the verdict arrives as syncSettingsVerified(). The Settings
    // screen calls this when the user navigates away after editing any cloud-sync
    // field, so a typo is reported while they can still fix it rather than
    // showing up later as a sync that never completes.
    Q_INVOKABLE void verifySyncSettings();

    bool    syncSettingsUnverified() const { return m_syncSettingsUnverified; }
    bool    syncVerifyInProgress()   const { return m_syncVerifyInProgress; }

    bool    syncEnabled() const;
    void    setSyncEnabled(bool v);
    QString syncEmail() const;
    void    setSyncEmail(const QString& v);
    QString syncPassword() const;
    void    setSyncPassword(const QString& v);
    QString syncEncryptionPhrase() const;
    void    setSyncEncryptionPhrase(const QString& v);

    qreal   syncProgress() const { return m_syncProgress; }
    int     syncPercent()  const { return m_syncPercent; }
    bool    syncHasError() const { return m_syncHasError; }
    bool    syncNetworkError() const { return m_syncNetworkError; }
    bool    syncActive()   const { return m_syncSessionActive; }
    QString syncDetail()   const;
    QString subscriptionStatusText() const { return m_subscriptionStatusText; }
    QString supabaseConnectionInfo() const;

    // ── JavaScript plugin services (DesktopPluginServices) ─────────────────
    PN::Plugins::PluginRegistry* pluginRegistry() const { return m_jsPlugins; }
    void composePluginEmail(const PN::Plugins::PluginManifest& plugin, const QVariantMap& message,
                            std::function<void(const QVariant&, const PN::Plugins::PluginError&)> reply);
    QVariantList pluginEmailBackends() const;
    QVariantList pluginEmailAudiences(const QString& projectId, const QString& workflow) const;
    void resolvePluginAudience(const QString& projectId, const QString& audienceId,
                               std::function<void(const QVariant&, const PN::Plugins::PluginError&)> reply);
    // email.chooseRecipients(): the report recipient panel in a plugin dialog.
    void choosePluginRecipients(const PN::Plugins::PluginManifest& plugin, const QString& projectId,
                                const QVariantMap& options,
                                std::function<void(const QVariant&, const PN::Plugins::PluginError&)> reply);
    QVariantList pluginEmailTemplates();
    void renderPluginEmailTemplate(const QString& templateId, const QVariantMap& context,
                                   std::function<void(const QVariant&, const PN::Plugins::PluginError&)> reply);
    void draftPluginMeeting(const PN::Plugins::PluginManifest& plugin, const QVariantMap& meeting,
                            std::function<void(const QVariant&, const PN::Plugins::PluginError&)> reply);
    QString writePluginIcs(const QVariantMap& meeting, const QString& path, PN::Plugins::PluginError* error);
    void navigateForPlugin(const QString& entity, const QString& key, const QString& tab, PN::Plugins::PluginError* error);
    void refreshViewsForPlugin();
    // The managing company and project manager from Settings (app.defaults()).
    QVariantMap pluginDefaults() const;
    PN::Contacts::ContactSyncSettingsModel* contactSyncModel() const { return m_contactSyncSettingsModel.get(); }
    PN::Comm::Office365Service* office365ServiceForPlugins() const { return m_office365Service; }

signals:
    // A JavaScript plugin asked to open a record (app.navigate). The arguments
    // match Main.qml's openSearchResult().
    void pluginNavigateRequested(const QString& dataType, const QString& dataId,
                                 const QString& fkId, const QString& dataKey);
    void viewReportAfterSaveChanged();
    void automaticUpdateChecksChanged();
    void apiStateChanged();
    // An API client is about to change this record (published entity name). The
    // page showing it saves what the user has typed.
    void apiWriteStarting(const QString& entity, const QString& id);
    // An API client wrote these records: {id: "changed" or "deleted"}.
    void apiRecordsChanged(const QVariantMap& records);
    void reviewAudiencePresetChanged();
    void emailSettingsChanged();
    void meetingReviewChanged();
    void meetingHandoffFinished(bool succeeded, const QString& message);
    void databaseReady();
    void errorOccurred(const QString& title, const QString& message);
    // A non-error informational result (e.g. Send Logs to Support outcome).
    void infoOccurred(const QString& title, const QString& message);
    // Update-check results (see checkForUpdates). releaseNotes is the chosen
    // release description; installUpdate() acts on the last-offered release.
    void updateAvailable(const QString& version, const QString& releaseNotes);
    void upToDate(const QString& version);
    void updateCheckFailed(const QString& error);
    // Linux: a newer release is on GitHub; the user should point their Flatpak
    // remote at the GitHub repository. A silent check emits it once per
    // version; a manual check every time.
    void linuxRepositoryChangeNeeded(const QString& version, const QString& instructionsUrl);
    // Download failed (unattended install could not proceed).
    void updateInstallFailed(const QString& error);
    // The download has begun — the shell should show its themed progress dialog.
    void updateDownloadStarted();
    // Download progress; percent is 0..100, or -1 when the size is unknown.
    void updateDownloadProgress(int percent);
    // The installer/relaunch helper is running; the shell must now quit.
    void quitForUpdate();
    void viewOptionsChanged();
    void sidebarRevChanged();
    void projectFolderRevChanged();
    // A saveReviewGeneratedAttachmentToProjectFolder() call finished. `code`
    // is "exists" when the file is there and overwrite was false.
    void reportSavedToProjectFolder(bool ok, const QString& location, const QString& code,
                                    const QString& message);
    void filterRevChanged();
    void sortRevChanged();
    void projectManagerChanged();
    void syncSettingsChanged();
    void syncProgressChanged();
    void subscriptionStatusChanged();
    void subscriptionExpired();
    // Verdict from verifySyncSettings(). status is one of:
    //   "ok"          — the host accepted the credentials and the phrase decrypts
    //   "credentials" — the host rejected the email/password
    //   "encryption"  — signed in, but no server row decrypts with this phrase
    //   "offline"     — the host was unreachable, so nothing could be checked
    //   "skipped"     — sync is off or unconfigured; there was nothing to check
    // message is empty for "ok"/"skipped" and user-facing text otherwise.
    void syncSettingsVerified(const QString& status, const QString& message);
    void syncSettingsUnverifiedChanged();
    void syncVerifyInProgressChanged();

private slots:
    void onSyncRowChanged(const QString& tableName, const QString& id);
    void onSyncComplete(const SyncResult& result);
    void onSyncProgress(const QString& tableName, int processed, int total);
    void onSyncStatusUpdated(int percentComplete, qint64 pendingPush, qint64 pendingPull);

private:
    // Loads a project's communication snapshot for a plugin request; the
    // callback gets nothing when the project cannot be read.
    void loadPluginSnapshot(const QString& projectId, PN::Comm::Workflow workflow,
                            std::function<void(std::optional<PN::Comm::CommunicationSnapshot>, const PN::Plugins::PluginError&)> done);
    bool applyDefaultReviewAudiencePreset();
    // The project and workflow whose saved audiences the review pane shows:
    // the open meeting review, or else the email/report review.
    PN::Comm::SourceContext activeReviewSource() const;
    void registerThunderbirdBackends(const QString& command);
    void finishMeetingHandoff(const PN::Comm::MeetingHandoffResult& result);
    QString meetingErrorText(const QString& code, const QString& fallback = {}) const;
    void setAppliedReviewAudiencePreset(const QString& presetId);
    void updateRecipientInternalReportContext();
    // Resolves the template a workflow's review should start from. Report and
    // Send Notes preparation both apply the configured template up front, so
    // there is no per-email template choice to make at delivery time.
    std::optional<PN::Comm::CommunicationTemplate>
        resolveWorkflowTemplate(PN::Comm::Workflow workflow);
    // Apply an ordered set of column writes to `row`, stopping at the first
    // failure and surfacing it through the themed error dialog. Writing in order
    // and bailing early prevents partial inserts — a failed write on a NOT NULL
    // column followed by a later successful write would otherwise insert a row
    // with that column still null and raise a raw SQL constraint error — and it
    // preserves the first, most specific error rather than a downstream cascade.
    bool applyRowFields(QAbstractItemModel* model, int row,
                        std::initializer_list<std::pair<int, QVariant>> fields);

    // INSERT a project row that addProject() only staged (via
    // SqlQueryModel::insertStagedRow) and add its default project manager.
    bool insertStagedProject(int srcRow, const QVector<QPair<int, QVariant>>& fields);
    QString m_lastCreatedProjectId;   // see lastCreatedProjectId()

    // Helpers for moveTrackerItem / checkTrackerItemMove.
    bool isProjectTeamMember(const QString& projectId, const QString& contactId) const;
    bool addContactToProjectTeam(const QString& projectId, const QString& contactId);

    bool m_databaseOpen = false;
    FileFinderService* m_fileFinder = nullptr;
    // Keep the controller alive for every QML consumer, and destroy it before its
    // non-QObject EmailService dependency during desktop shutdown.
    std::unique_ptr<PN::Comm::EmailService> m_emailService;
    // The facade is the only desktop consumer of File Finder's OAuth manager;
    // its token stays private to the integration layer.
    PN::Comm::Office365Service *m_office365Service = nullptr;
    PN::Comm::QtNetworkHttpTransport *m_office365Transport = nullptr;
    // Reads and writes project folders, local or Microsoft Teams.
    PN::Comm::ProjectFolderStore *m_projectFolderStore = nullptr;
    std::unique_ptr<PN::Comm::GraphEmailBackend> m_graphEmailBackend;
    std::unique_ptr<PN::Comm::ICloudEmailBackend> m_iCloudEmailBackend;
    std::unique_ptr<PN::Comm::EmlFileEmailBackend> m_emlFileEmailBackend;
    std::unique_ptr<PN::Comm::ThunderbirdEmailBackend> m_thunderbirdEmailBackend;
    std::unique_ptr<PN::Comm::MeetingService> m_meetingService;
    std::unique_ptr<PN::Comm::IcsFileMeetingBackend> m_icsMeetingBackend;
    std::unique_ptr<PN::Comm::ThunderbirdMeetingBackend> m_thunderbirdMeetingBackend;
    std::unique_ptr<PN::Comm::GraphMeetingBackend> m_graphMeetingBackend;
    std::unique_ptr<PN::Comm::ICloudMeetingBackend> m_iCloudMeetingBackend;
#if defined(Q_OS_DARWIN)
    std::unique_ptr<PN::Comm::MacMailBackend> m_macMailBackend;
    std::unique_ptr<PN::Comm::MacCalendarBackend> m_macCalendarBackend;
#endif
#if defined(Q_OS_WIN)
    // "Outlook" is the new Outlook for Windows, "Outlook (Classic)" is
    // OUTLOOK.EXE; each opens that app whatever the file associations say.
    std::unique_ptr<PN::Comm::EmlFileEmailBackend> m_outlookEmailBackend;
    std::unique_ptr<PN::Comm::OutlookClassicEmailBackend> m_outlookClassicEmailBackend;
    std::unique_ptr<PN::Comm::IcsFileMeetingBackend> m_outlookMeetingBackend;
    std::unique_ptr<PN::Comm::OutlookClassicMeetingBackend> m_outlookClassicMeetingBackend;
#endif
    std::unique_ptr<PN::Comm::CommunicationsController> m_communicationsController;
    std::unique_ptr<PN::Comm::RecipientSelectionModel> m_recipientSelectionModel;
    std::unique_ptr<PN::Comm::TemplateEditorModel> m_templateEditorModel;
    std::unique_ptr<PN::Comm::MeetingTemplateEditorModel> m_meetingTemplateEditorModel;
    std::unique_ptr<Office365SettingsModel> m_office365SettingsModel;
    std::unique_ptr<PN::Contacts::ContactSyncSettingsModel> m_contactSyncSettingsModel;
    // QObject-parented to the controller; see the constructor.
    PN::Comm::ReportRenderer *m_reportRenderer = nullptr;
    // Bound to the currently open database only. It owns worker threads, so it
    // must be destroyed before global_DBObjects closes that database.
    std::unique_ptr<PN::Comm::AsyncSqliteCommunicationRepository> m_communicationRepository;
    quint64 m_communicationDatabaseGeneration = 0;
    QUuid m_pendingMeetingNotesReview;
    QUuid m_pendingMeetingNotesReportReview;
    QUuid m_pendingProjectReportReview;
    QUuid m_pendingProjectEmailReview;
    // Set while emailContactCard() or sendMeetingNotes() runs: the prepared
    // review is handed off as soon as it is ready, with no review dialog.
    // Holds the title for error messages; empty when no auto-draft runs.
    QString m_autoDraftTitle;
    std::optional<PN::Comm::EmailPreparation> m_projectEmailReview;
    std::unique_ptr<PN::Comm::LocationAttachmentDownloader> m_locationAttachmentDownloader;
    QUuid m_pendingHandoffRevalidation;
    QUuid m_pendingPdfRender;
    std::optional<PN::Comm::EmailPreparation> m_meetingNotesReview;
    std::optional<PN::Comm::EmailPreparation> m_meetingNotesReportReview;
    std::optional<PN::Comm::CommunicationSnapshot> m_meetingNotesSnapshot;
    std::optional<PN::Comm::SourceContext> m_meetingNotesSource;
    std::optional<PN::Comm::CommunicationSnapshot> m_meetingNotesReportSnapshot;
    std::optional<PN::Comm::SourceContext> m_meetingNotesReportSource;
    bool m_meetingNotesReportInternal = false;
    std::optional<PN::Comm::EmailPreparation> m_projectReportReview;
    std::optional<PN::Comm::CommunicationSnapshot> m_reviewAudienceSnapshot;
    std::optional<PN::Comm::AudienceRule> m_reviewAudienceRule;
    // Saved audience currently loaded into the review, so the picker can show it.
    QString m_reviewAudiencePresetId;
    std::optional<PN::Comm::CommunicationSnapshot> m_projectReportSnapshot;
    std::optional<PN::Comm::SourceContext> m_projectReportSource;
    std::optional<PN::Comm::ReportOptions> m_projectReportOptions;
    // The open Schedule Meeting review. While it is set, the review pane's
    // saved-audience actions apply to the meeting rather than a report.
    std::optional<PN::Comm::MeetingPreparation> m_meetingReview;
    QUuid m_pendingMeetingReview;
    QUuid m_pendingMeetingRevalidation;
    bool m_meetingHandoffBusy = false;
    bool prepareProjectReportReview(const QString &projectId, const QString &reportingDate,
                                    bool internalReport, PN::Comm::Workflow workflow,
                                    PN::Comm::EmailMode emailMode,
                                    bool retainHtml = false,
                                    bool displayPdf = false,
                                    std::optional<PN::Comm::TrackerFilters> trackerFilters = std::nullopt);
    bool prepareProjectEmail(const QString &projectId, const QString &contactId,
                             const QString &locationId, bool attachment, bool contactCard = false);
    bool stageRequestedGeneratedAttachment(PN::Comm::EmailPreparation *preparation,
                                           PN::Comm::ValidationResult *validation);
    void stageRequestedGeneratedAttachmentAsync(PN::Comm::EmailPreparation preparation,
                                                std::function<void(std::optional<PN::Comm::EmailPreparation>,
                                                                   PN::Comm::ValidationResult)> completion);
    // Removes the temporary files kept in the cache folder (staged email and
    // meeting files, rendered reports, plug-in report output).  Runs at startup
    // to clear a crash's leftovers and again when the application quits.
    void cleanupTransientCache();

    // ── Sidebar folder snapshots (see folderProjects/sidebarRev) ─────────────
    QHash<QString, QVariantList> m_folderSnapshot;   // folderId ("" = all) -> rows
    bool m_folderSnapshotValid   = false;
    bool m_sidebarRevPending     = false;   // a coalesced rev bump is queued
    bool m_folderMgrConnected    = false;   // FolderManager signal hooked up
    int  m_sidebarRev            = 0;
    int  m_projectFolderRev      = 0;
    void bumpProjectFolderRev();
    void rebuildFolderSnapshot();
    void invalidateFolderSnapshot();
    // While the projects list has a Folder filter, the snapshot reads a mirror
    // of it that carries every other filter, the quick search and the sort.
    QAbstractItemModel* syncSidebarMirror();
    void dropSidebarMirror();
    // QPointer: the model is parented to global_DBObjects, which can close.
    QPointer<ProjectsModel>        m_sidebarMirrorModel;
    QPointer<SortFilterProxyModel> m_sidebarMirrorProxy;
    QString m_sidebarMirrorKey;              // filters last applied to the mirror
    bool    m_syncingSidebarMirror = false;  // ignore the mirror's own signals

    // Bumped by applyColumnFilters/clearColumnFilters/applyQuickFilter — see
    // filterRev/hasActiveColumnFilters(). Filter changes are discrete user
    // actions (unlike sidebarRev's coalesced bursts), so no debounce needed.
    int m_filterRev = 0;
    // Bumped by applySort/clearSort — see sortRev/activeSort().
    int m_sortRev = 0;

    // Sync engine (lives on m_syncApiThread; created lazily by configureSyncApi).
    QThread*       m_syncApiThread = nullptr;
    SqliteSyncPro* m_syncApi       = nullptr;
    SyncIdleMonitor* m_syncIdleMonitor = nullptr;   // pauses sync while the user is away
    qreal          m_syncProgress  = -1.0;   // -1 = hidden/idle; else 0..1 (bar fill)
    // True from when a sync becomes active until the database reports 100% synced
    // (or the network drops). Drives bar visibility so it stays up and climbs to
    // 100% instead of only showing during the active transfer of each cycle.
    bool           m_syncSessionActive = false;
    int            m_syncPercent   = 0;      // 0..100 (from syncStatusUpdated)
    qint64         m_syncPendingPush = 0;
    qint64         m_syncPendingPull = 0;
    bool           m_syncHasError  = false;
    bool           m_syncNetworkError = false;
    QString        m_subscriptionStatusText;
    // Set by the sync credential/phrase setters, cleared by a completed
    // verifySyncSettings() — see syncSettingsUnverified.
    bool           m_syncSettingsUnverified = false;
    bool           m_syncVerifyInProgress   = false;

    void    configureSyncApi();
    void    setSyncProgress(qreal progress, bool hasError = false);
    void    setSubscriptionStatusText(const QString& text);
    void    setSyncSettingsUnverified(bool unverified);
    // Turns a verifySyncSettings() status into the user-facing message, clears
    // the pending flag and emits syncSettingsVerified(). GUI thread only.
    void    finishSyncVerification(const QString& status, const QString& detail);
    QString syncSetting(const QString& key) const;
    void    setSyncSetting(const QString& key, const QVariant& value);
    // The password and encryption phrase, read from s_syncSecretStore once per
    // session (moving any clear-text copy out of AppSettings on the way).
    QString syncSecret(const QString& account) const;
    void    setSyncSecret(const QString& account, const QString& value);
    mutable QHash<QString, QString> m_syncSecrets;
    // Sync host for the active environment (--test-supabase picks the TEST
    // instance). Shared by configureSyncApi() and verifySyncSettings() so the
    // engine and the settings check can't drift onto different servers.
    static QString supabaseUrl();
    static QString supabaseAnonKey();

    // ── Software update (delegates to the shared UpdateManager) ───────────────
    UpdateManager* m_updater      = nullptr;
    QString        m_pendingAssetUrl;   // installer asset from the last check
    bool           m_silentCheck  = false;
    void ensureUpdater();

    static DesktopAppController* s_instance;
    static QString s_developerProfile;
    static bool    s_testSupabase;
    static bool    s_updateChecksEnabled;
    static SyncSecretStore s_syncSecretStore;

    // ── Local API ────────────────────────────────────────────────────────────
    PN::Api::ApiServer* m_apiServer = nullptr;
    QString m_apiError;
    void applyApiSetting();

    // ── Plugins ──────────────────────────────────────────────────────────────
    // JavaScript (QJSEngine) plugins; see docs/QJSEnginePluginsPlan.md.
    PN::Plugins::PluginRegistry* m_jsPlugins = nullptr;
    DesktopPluginServices* m_pluginServices = nullptr;
    bool m_forwardingPluginRows = false;
    void ensureJsPlugins();
    void appendJsRecordMenus(const QString& table, QVariantList* out);
    PN::Comm::EmailAddress pluginRecipient(const QVariant& value, PN::Comm::RecipientRole role) const;

    // Per-call handle table for pluginMenusForModel → runPluginMenu.
    struct PluginMenuRef {
        QString jsPluginId;
        QString jsMenuId;
    };
    QVector<PluginMenuRef> m_pluginMenuCache;
    QVector<PluginMenuRef> m_globalPluginMenuCache;
};

#endif // DESKTOPAPPCONTROLLER_H
