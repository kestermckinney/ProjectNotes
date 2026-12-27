// Copyright (C) 2026 Paul McKinney
// SPDX-License-Identifier: GPL-3.0-only

import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtQuick.Dialogs
import ProjectNotesDesktop

// Settings screen: category tabs on the left, selected settings on the right.
Item {
    id: page
    objectName: "settingsPage"

    property var _companies: []
    property var _contacts: []
    readonly property var _contactSync: DesktopAppController.contactSyncSettingsModel
    readonly property bool contactsNeedReview: _contactSync && _contactSync.reviews.length > 0
    readonly property var _finder: DesktopAppController.fileFinder
    readonly property var _office365: DesktopAppController.office365SettingsModel
    property int currentTab: 0
    property int highlightedTab: currentTab
    onCurrentTabChanged: highlightedTab = currentTab
    function keyboardNavigationTarget() { return tabList }
    readonly property int emailTemplatesTabIndex: 8
    readonly property int meetingTemplatesTabIndex: 9
    Component.onCompleted: {
        refreshContactOptions()
    }
    function refreshContactOptions() {
        _companies = DesktopAppController.companyList()
        _contacts  = DesktopAppController.contactList()
        mgmtCombo.value = _nameForId(_companies, DesktopAppController.managingCompanyId())
        pmCombo.value   = _nameForId(_contacts,  DesktopAppController.projectManagerId())
    }
    Connections {
        target: page._contactSync
        function onRecordsChanged() { page.refreshContactOptions() }
    }
    // Called by the shell before it navigates away from this page (the same
    // _saveNow() contract the detail pages implement). Flushes the cloud-sync
    // fields so the credential check that follows sees what the user last typed.
    function _saveNow() {
        syncEmailField.commit()
        syncPasswordField.commit()
        syncPhraseField.commit()
        officeTenantField.commit()
        officeClientField.commit()
        // Closing the application must be held at this same commit point too.
        // saveAndValidate() records incomplete drafts, then returns false so
        // the shell can abort navigation/close and let the user correct them.
        return emailTemplates.saveAndValidate() && meetingTemplates.saveAndValidate()
    }

    function _companyNames() { return _companies.map(function(c){ return c.name }) }
    function _contactNames() { return _contacts.map(function(p){ return p.name }) }
    function _idForName(list, n) { for (var i=0;i<list.length;i++) if (list[i].name===n) return list[i].id; return "" }
    function _nameForId(list, id){ for (var i=0;i<list.length;i++) if (list[i].id===id) return list[i].name; return "" }
    function selectTab(index) {
        if (index === page.currentTab)
            return true
        if (page.currentTab === page.emailTemplatesTabIndex
                && !emailTemplates.saveAndValidate())
            return false
        if (page.currentTab === page.meetingTemplatesTabIndex
                && !meetingTemplates.saveAndValidate())
            return false
        page.currentTab = index
        return true
    }

    RowLayout {
        anchors.fill: parent
        anchors.margins: 14
        spacing: 14

        Rectangle {
            Layout.preferredWidth: 194
            Layout.fillHeight: true
            radius: Theme.radius
            color: Theme.surface
            border.color: Theme.border

            KeyboardListView {
                id: tabList
                objectName: "settingsTabList"
                anchors.fill: parent
                anchors.margins: 5
                clip: true
                interactive: false
                currentIndex: page.highlightedTab
                selectIndex: (row) => { page.highlightedTab = row }
                focusOnTap: false
                model: [
                    { key: "preferences", label: qsTr("Preferences") },
                    { key: "cloudSync", label: qsTr("Cloud Sync") },
                    { key: "data", label: qsTr("Data") },
                    { key: "viewOptions", label: qsTr("View Options") },
                    { key: "projectFolders", label: qsTr("Project Folders") },
                    { key: "office365", label: qsTr("Office 365 Integration") },
                    { key: "emailContactsCalendar", label: qsTr("Email, Contacts, and Calendar") },
                    { key: "fileFinder", label: qsTr("File Finder") },
                    { key: "emailTemplates", label: qsTr("Email Templates") },
                    { key: "meetingTemplates", label: qsTr("Meeting Templates") },
                    { key: "plugins", label: qsTr("Plugins") }
                ].concat(PluginUiController.settingsSections.map(function (s) {
                    // Sections plugins contribute (plugin.json contributes.settings).
                    return { key: "plugin_" + s.pluginId + "_" + s.id, label: s.title }
                }))

                delegate: Rectangle {
                    id: tabDelegate
                    required property var modelData
                    required property int index
                    objectName: "settingsTab_" + modelData.key
                    function openRecord() {
                        if (page.selectTab(index)) tabList.forceActiveFocus(Qt.OtherFocusReason)
                    }
                    width: tabList.width
                    height: 36
                    radius: Theme.radiusSm
                    color: index === page.currentTab
                           ? Theme.accentSoft
                           : (tabHover.hovered ? Theme.surface2 : "transparent")

                    Text {
                        anchors.fill: parent
                        anchors.leftMargin: 10
                        anchors.rightMargin: 8
                        verticalAlignment: Text.AlignVCenter
                        elide: Text.ElideRight
                        text: parent.modelData.label
                        color: parent.index === page.currentTab ? Theme.accent : Theme.text2
                        font.pixelSize: Theme.menuFont
                        font.weight: parent.index === page.currentTab ? Font.DemiBold : Font.Normal
                    }
                    Rectangle {
                        objectName: "contactsCalendarReviewDot"
                        width: 8; height: 8; radius: 4
                        color: Theme.red
                        anchors.top: parent.top
                        anchors.right: parent.right
                        anchors.margins: 4
                        visible: tabDelegate.modelData.key === "emailContactsCalendar" && page.contactsNeedReview
                    }
                    HoverHandler { id: tabHover }
                    TapHandler {
                        gesturePolicy: TapHandler.ReleaseWithinBounds
                        onTapped: tabDelegate.openRecord()
                    }
                }
            }
        }

        StackLayout {
            id: settingsPages
            objectName: "settingsPages"
            Layout.fillWidth: true
            Layout.fillHeight: true
            currentIndex: page.currentTab

            SettingsTab {
                // Preferences
                SettingsSection {
                title: "Preferences"
                subtitle: "Defaults applied to new projects and reports."
                SettingsCheck {
                    label: qsTr("View report after save")
                    checked: DesktopAppController.viewReportAfterSave
                    onToggledValue: (v) => DesktopAppController.viewReportAfterSave = v
                }
                SettingsCheck {
                    // Store builds update through the store, so there is
                    // nothing to turn off there.
                    objectName: "automaticUpdateChecks"
                    visible: DesktopAppController.updatesSupported
                    label: qsTr("Check for updates automatically at startup")
                    checked: DesktopAppController.automaticUpdateChecks
                    onToggledValue: (v) => DesktopAppController.automaticUpdateChecks = v
                }
                SettingsCheck {
                    objectName: "apiEnabled"
                    visible: DesktopAppController.apiSupported
                    label: qsTr("Enable the API")
                    checked: DesktopAppController.apiEnabled
                    // Turning it on waits for the dialog; until then the row
                    // goes back to showing it off.
                    onToggledValue: (v) => v ? apiConfirm.open() : DesktopAppController.apiEnabled = false
                }
                Text {
                    objectName: "apiHint"
                    visible: DesktopAppController.apiSupported
                    Layout.fillWidth: true
                    Layout.leftMargin: 24
                    text: DesktopAppController.apiError !== "" ? DesktopAppController.apiError
                          : qsTr("Lets programs on this computer, such as AI assistants, read and change your Project Notes data.")
                    color: DesktopAppController.apiError !== "" ? Theme.red : Theme.text2
                    font.pixelSize: Theme.fontSm
                    wrapMode: Text.WordWrap
                }
                GridLayout {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    columns: width < 760 ? 1 : 2
                    columnSpacing: 10
                    rowSpacing: 9
                    ComboField {
                        id: mgmtCombo
                        label: qsTr("Managing Company")
                        options: page._companyNames()
                        searchable: true
                        onActivated: (v) => DesktopAppController.setManagingCompanyId(page._idForName(page._companies, v))
                    }
                    ComboField {
                        id: pmCombo
                        label: qsTr("Project Manager")
                        options: page._contactNames()
                        searchable: true
                        onActivated: (v) => DesktopAppController.setProjectManagerId(page._idForName(page._contacts, v))
                    }
                }
            }

                SettingsSection {
                title: "Appearance"
                subtitle: "Theme used across the application."
                // Icon tiles with the name underneath, as on the mobile app's
                // Appearance page: the chosen tile is filled, the others are
                // outlined and dimmed.
                RowLayout {
                    spacing: 10
                    Repeater {
                        model: [
                            { key: "system", label: qsTr("System"), icon: "contrast" },
                            { key: "light",  label: qsTr("Light"),  icon: "light_mode" },
                            { key: "dark",   label: qsTr("Dark"),   icon: "dark_mode" }
                        ]
                        delegate: ColumnLayout {
                            id: modeTile
                            required property var modelData
                            readonly property bool selected: Theme.mode === modelData.key
                            function choose() { Theme.mode = modelData.key }
                            spacing: 6

                            Rectangle {
                                objectName: "appearanceTile_" + modeTile.modelData.key
                                Layout.preferredWidth: 104
                                Layout.preferredHeight: 68
                                radius: 14
                                color: modeTile.selected ? Theme.accentSoft
                                       : (tileHover.hovered ? Theme.surface2 : "transparent")
                                border.width: modeTile.selected || activeFocus ? 1.5 : 1
                                border.color: modeTile.selected || activeFocus ? Theme.accent : Theme.border
                                scale: tileTap.pressed ? 0.96 : 1
                                activeFocusOnTab: true
                                Accessible.role: Accessible.RadioButton
                                Accessible.name: modeTile.modelData.label
                                Accessible.checked: modeTile.selected
                                Keys.onSpacePressed: modeTile.choose()
                                Keys.onReturnPressed: modeTile.choose()
                                Keys.onEnterPressed: modeTile.choose()
                                Behavior on scale { NumberAnimation { duration: 120 } }
                                Behavior on color { ColorAnimation { duration: 150 } }

                                MaterialIcon {
                                    anchors.centerIn: parent
                                    name: modeTile.modelData.icon
                                    size: 26
                                    color: modeTile.selected ? Theme.accent : Theme.text3
                                }
                                HoverHandler { id: tileHover; cursorShape: Qt.PointingHandCursor }
                                TapHandler {
                                    id: tileTap
                                    gesturePolicy: TapHandler.ReleaseWithinBounds
                                    onTapped: modeTile.choose()
                                }
                            }

                            Text {
                                Layout.alignment: Qt.AlignHCenter
                                text: modeTile.modelData.label
                                color: modeTile.selected ? Theme.text : Theme.text3
                                font.pixelSize: Theme.fontBody
                                font.weight: modeTile.selected ? Font.DemiBold : Font.Normal
                            }
                        }
                    }
                }
            }

            }

            SettingsTab {
                // Cloud Sync
                SettingsSection {
                title: "Cloud Sync"
                subtitle: DesktopAppController.supabaseConnectionInfo

                // Status + Sync now
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    MaterialIcon {
                        name: DesktopAppController.syncNetworkError ? "cloud_off"
                              : (DesktopAppController.syncActive ? "sync" : "cloud_done")
                        size: 17
                        color: DesktopAppController.syncNetworkError ? Theme.red
                               : (DesktopAppController.syncActive ? Theme.accent : Theme.green)
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 1
                        // Progress detail — same wording as the Widgets tooltip.
                        Text {
                            Layout.fillWidth: true
                            color: DesktopAppController.syncNetworkError ? Theme.red : Theme.text
                            font.pixelSize: Theme.fontBody
                            font.weight: Font.DemiBold
                            elide: Text.ElideRight
                            text: DesktopAppController.syncDetail
                        }
                        Text {
                            Layout.fillWidth: true
                            visible: DesktopAppController.subscriptionStatusText !== ""
                            color: Theme.text3
                            font.pixelSize: Theme.fontSm
                            elide: Text.ElideRight
                            textFormat: Text.RichText
                            text: DesktopAppController.subscriptionStatusText
                        }
                    }
                    Button {
                        implicitHeight: 28
                        leftPadding: 10; rightPadding: 10; topPadding: 0; bottomPadding: 0
                        enabled: DesktopAppController.syncEnabled
                        contentItem: RowLayout {
                            spacing: 4
                            MaterialIcon { name: "monitoring"; size: 14; color: Theme.text2; Layout.alignment: Qt.AlignVCenter }
                            Text { text: qsTr("Sync Stats"); color: Theme.text; font.pixelSize: Theme.fontSm; font.weight: Font.DemiBold
                                   verticalAlignment: Text.AlignVCenter; Layout.alignment: Qt.AlignVCenter }
                        }
                        onClicked: DesktopAppController.showSyncStats()
                    }
                    Button {
                        primary: true
                        implicitHeight: 28
                        leftPadding: 10; rightPadding: 10; topPadding: 0; bottomPadding: 0
                        enabled: DesktopAppController.syncEnabled
                        contentItem: RowLayout {
                            spacing: 4
                            MaterialIcon { name: "sync"; size: 14; color: "#ffffff"; Layout.alignment: Qt.AlignVCenter }
                            Text { text: qsTr("Sync Now"); color: "#ffffff"; font.pixelSize: Theme.fontSm; font.weight: Font.DemiBold
                                   verticalAlignment: Text.AlignVCenter; Layout.alignment: Qt.AlignVCenter }
                        }
                        onClicked: DesktopAppController.syncNow()
                    }
                    Button {
                        implicitHeight: 28
                        leftPadding: 10; rightPadding: 10; topPadding: 0; bottomPadding: 0
                        enabled: DesktopAppController.syncEnabled
                        contentItem: RowLayout {
                            spacing: 4
                            MaterialIcon { name: "sync_alt"; size: 14; color: Theme.text2; Layout.alignment: Qt.AlignVCenter }
                            Text { text: qsTr("Sync All"); color: Theme.text; font.pixelSize: Theme.fontSm; font.weight: Font.DemiBold
                                   verticalAlignment: Text.AlignVCenter; Layout.alignment: Qt.AlignVCenter }
                        }
                        onClicked: DesktopAppController.syncAll()
                    }
                }
                // thin progress line
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 3
                    radius: 2
                    visible: DesktopAppController.syncActive
                    color: Theme.surface2
                    Rectangle {
                        height: parent.height; radius: 2
                        width: parent.width * Math.max(0.03, DesktopAppController.syncProgress)
                        color: DesktopAppController.syncHasError ? Theme.red : Theme.accent
                    }
                }

                SettingsCheck {
                    label: qsTr("Enable cloud sync")
                    checked: DesktopAppController.syncEnabled
                    onToggledValue: (v) => DesktopAppController.syncEnabled = v
                }
                SyncField {
                    id: syncEmailField
                    label: qsTr("Sync Email")
                    value: DesktopAppController.syncEmail
                    onCommitted: (v) => DesktopAppController.syncEmail = v
                }
                SyncField {
                    id: syncPasswordField
                    label: qsTr("Sync Password")
                    value: DesktopAppController.syncPassword
                    password: true
                    onCommitted: (v) => DesktopAppController.syncPassword = v
                }
                SyncField {
                    id: syncPhraseField
                    label: qsTr("Encryption Phrase")
                    value: DesktopAppController.syncEncryptionPhrase
                    password: true
                    onCommitted: (v) => DesktopAppController.syncEncryptionPhrase = v
                }
            }

            }

            SettingsTab {
                // Data
                SettingsSection {
                title: "Data"
                subtitle: "Import records from a Project Notes XML file. Export is available from any record's detail page."
                Button {
                    implicitHeight: 30
                    leftPadding: 12; rightPadding: 12; topPadding: 0; bottomPadding: 0
                    contentItem: RowLayout {
                        spacing: 5
                        MaterialIcon { name: "upload"; size: 16; color: Theme.text2; Layout.alignment: Qt.AlignVCenter }
                        Text { text: qsTr("Import from XML…"); color: Theme.text; font.pixelSize: Theme.fontBody; font.weight: Font.DemiBold
                               verticalAlignment: Text.AlignVCenter; Layout.alignment: Qt.AlignVCenter }
                    }
                    onClicked: importDialog.open()
                }
            }

            }

            SettingsTab {
                // View Options
                SettingsSection {
                title: "View Options"
                subtitle: "Control what the lists show. Changes apply immediately."
                SettingsCheck {
                    objectName: "viewOptionShowClosed"
                    label: qsTr("Show closed projects")
                    checked: DesktopAppController.showClosedProjects
                    onToggledValue: (v) => DesktopAppController.showClosedProjects = v
                }
                SettingsCheck {
                    objectName: "viewOptionShowInternal"
                    label: qsTr("Show internal items")
                    checked: DesktopAppController.showInternalItems
                    onToggledValue: (v) => DesktopAppController.showInternalItems = v
                }
                SettingsCheck {
                    // Same name and same sense as the View menu's own row —
                    // the controller property is the inverse of both, so this
                    // is the one view option that binds through a negation.
                    objectName: "viewOptionShowResolved"
                    label: qsTr("Show resolved items")
                    checked: !DesktopAppController.newAndAssignedOnly
                    onToggledValue: (v) => DesktopAppController.newAndAssignedOnly = !v
                }
            }

            }

            SettingsTab {
                // Project Folder
                SettingsSection {
                title: "Project Folders"
                subtitle: "Group projects into folders (e.g. Favorites). A project is in one folder at a time. Drag a project onto a folder in the sidebar to move it there, and click a folder's name to show only its projects. Click a folder name below to rename it."

                // New-folder row
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8

                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: 30
                        radius: Theme.radiusSm
                        color: Theme.surface
                        border.color: Theme.border
                        TextField {
                            id: newFolderField
                            anchors.fill: parent
                            anchors.leftMargin: 9
                            anchors.rightMargin: 9
                            placeholderText: "New folder name…"
                            color: Theme.text
                            placeholderTextColor: Theme.text3
                            background: null
                            font.pixelSize: Theme.fontBody
                            verticalAlignment: Text.AlignVCenter
                            onAccepted: page._createFolder()
                            SpellCheckField { spellCheckEnabled: false }
                        }
                    }

                    Button {
                        primary: true
                        implicitHeight: 30
                        leftPadding: 12; rightPadding: 12; topPadding: 0; bottomPadding: 0
                        enabled: newFolderField.text.trim().length > 0
                        contentItem: RowLayout {
                            spacing: 5
                            MaterialIcon { name: "add"; size: 16; color: "#ffffff"; Layout.alignment: Qt.AlignVCenter }
                            Text { text: "Add Folder"; color: "#ffffff"; font.pixelSize: Theme.fontBody; font.weight: Font.DemiBold
                                   verticalAlignment: Text.AlignVCenter; Layout.alignment: Qt.AlignVCenter }
                        }
                        onClicked: page._createFolder()
                    }
                }

                Text {
                    objectName: "folderNameError"
                    visible: page._folderError !== ""
                    text: page._folderError
                    color: Theme.red
                    font.pixelSize: Theme.fontSm
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                }

                // Existing folders
                Repeater {
                    model: FolderManager.folders
                    delegate: Rectangle {
                        id: folderRow
                        required property var modelData
                        readonly property var folder: modelData
                        Layout.fillWidth: true
                        implicitHeight: 40
                        radius: Theme.radiusSm
                        color: Theme.surface
                        border.color: Theme.border

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 9
                            anchors.rightMargin: 7
                            spacing: 8

                            // Icon picker: click to open a grid of all available icons,
                            // highlighting the one currently selected.
                            Rectangle {
                                id: iconSwatch
                                width: 26; height: 26; radius: Theme.radiusSm
                                color: "transparent"
                                border.color: Theme.border
                                MaterialIcon {
                                    anchors.centerIn: parent
                                    name: folderRow.folder.icon
                                    size: 15
                                    color: folderRow.folder.color
                                }
                                TapHandler {
                                    onTapped: {
                                        var p = iconSwatch.mapToItem(null, 0, iconSwatch.height)
                                        iconPickerMenu.openFor(folderRow.folder, p.x, p.y)
                                    }
                                }
                            }

                            // Rename in place: Enter or leaving the field saves,
                            // Escape puts the old name back.
                            TextField {
                                id: folderNameField
                                objectName: "folderNameField_" + folderRow.folder.id
                                text: folderRow.folder.name
                                color: Theme.text
                                font.pixelSize: Theme.fontLg
                                font.weight: Font.DemiBold
                                Layout.fillWidth: true
                                leftPadding: 4; rightPadding: 4; topPadding: 2; bottomPadding: 2
                                background: Rectangle {
                                    radius: Theme.radiusSm
                                    color: folderNameField.activeFocus ? Theme.bg : "transparent"
                                    border.color: folderNameField.activeFocus ? Theme.accent : "transparent"
                                }
                                onEditingFinished: page._renameFolder(folderRow.folder, folderNameField)
                                Keys.onEscapePressed: {
                                    folderNameField.text = folderRow.folder.name
                                    page._folderError = ""
                                    folderNameField.focus = false
                                }
                                SpellCheckField { spellCheckEnabled: false }
                            }

                            Text {
                                text: folderRow.folder.count
                                      + (folderRow.folder.count === 1 ? " project" : " projects")
                                color: Theme.text3
                                font.pixelSize: Theme.fontXs
                            }

                            // Color swatches
                            Row {
                                spacing: 3
                                Repeater {
                                    model: Theme.folderColors
                                    delegate: Rectangle {
                                        required property var modelData
                                        width: 14; height: 14; radius: 7
                                        color: modelData
                                        border.width: 2
                                        border.color: folderRow.folder.color === modelData
                                                      ? Theme.text : "transparent"
                                        TapHandler {
                                            onTapped: FolderManager.setFolderColor(
                                                          folderRow.folder.id, modelData)
                                        }
                                    }
                                }
                            }

                            // Delete
                            Rectangle {
                                width: 26; height: 26; radius: Theme.radiusSm
                                color: delHover.hovered ? Theme.redSoft : "transparent"
                                MaterialIcon { anchors.centerIn: parent; name: "delete"; size: 15; color: Theme.red }
                                HoverHandler { id: delHover }
                                TapHandler { onTapped: FolderManager.removeFolder(folderRow.folder.id) }
                            }
                        }
                    }
                }

                Text {
                    visible: FolderManager.folders.length === 0
                    text: "No folders yet. Add one above — it will appear in the project sidebar."
                    color: Theme.text3
                    font.pixelSize: Theme.fontSm
                }
            }

            }

            SettingsTab {
                // Office 365 Integration
                SettingsSection {
                    title: qsTr("Office 365 Integration")
                    subtitle: qsTr("Connect Project Notes to Microsoft 365. File Finder currently uses this connection for Teams and SharePoint discovery, and other features can use it in the future. The refresh token is stored in the operating system credential vault.")

                    SyncField {
                        id: officeTenantField
                        label: qsTr("Microsoft Entra tenant ID")
                        value: page._office365 ? page._office365.tenantId : "organizations"
                        onCommitted: (v) => { if (page._office365) page._office365.tenantId = v }
                    }
                    SyncField {
                        id: officeClientField
                        label: qsTr("Application (client) ID")
                        value: page._office365 ? page._office365.clientId : ""
                        onCommitted: (v) => { if (page._office365) page._office365.clientId = v }
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: officeStatusColumn.implicitHeight + 20
                        radius: Theme.radiusSm
                        color: Theme.surface
                        border.color: Theme.border
                        ColumnLayout {
                            id: officeStatusColumn
                            anchors.fill: parent
                            anchors.margins: 10
                            spacing: 5
                            Text {
                                Layout.fillWidth: true
                                text: page._office365 ? page._office365.authenticationStatus : qsTr("Not initialized")
                                color: page._office365 && page._office365.authenticated ? Theme.green : Theme.text2
                                font.pixelSize: Theme.fontBody
                                wrapMode: Text.WordWrap
                            }
                            RowLayout {
                                visible: page._office365 && page._office365.userCode !== ""
                                spacing: 8
                                Text {
                                    text: qsTr("Code: %1").arg(page._office365 ? page._office365.userCode : "")
                                    color: Theme.text
                                    font.pixelSize: Theme.fontXl
                                    font.weight: Font.Bold
                                }
                                Button {
                                    implicitHeight: 28
                                    text: qsTr("Copy code")
                                    onClicked: DesktopAppController.copyTextToClipboard(page._office365.userCode)
                                }
                            }
                            Button {
                                visible: page._office365 && page._office365.verificationUrl.toString() !== ""
                                implicitHeight: 28
                                text: qsTr("Open Microsoft sign-in page")
                                onClicked: Qt.openUrlExternally(page._office365.verificationUrl)
                            }
                        }
                    }

                    RowLayout {
                        spacing: 8
                        Button {
                            primary: true
                            implicitHeight: 30
                            text: page._office365 && page._office365.authenticationInProgress
                                  ? qsTr("Waiting for sign-in…") : qsTr("Sign in to Microsoft 365")
                            enabled: page._office365 && !page._office365.authenticationInProgress
                            onClicked: {
                                officeTenantField.commit()
                                officeClientField.commit()
                                page._office365.startSignIn()
                            }
                        }
                        Button {
                            implicitHeight: 30
                            text: qsTr("Sign out")
                            enabled: page._office365 && page._office365.authenticated
                            onClicked: page._office365.signOut()
                        }
                    }

                    // An organization that has not approved Files.ReadWrite.All
                    // for its app registration fails the whole sign-in.
                    Rectangle {
                        objectName: "teamsFileWriteSignInFailed"
                        visible: page._office365 && page._office365.fileWriteSignInFailed
                        Layout.fillWidth: true
                        implicitHeight: fileWriteFailedColumn.implicitHeight + 20
                        radius: Theme.radiusSm
                        color: Theme.surface
                        border.color: Theme.amber
                        ColumnLayout {
                            id: fileWriteFailedColumn
                            anchors.fill: parent
                            anchors.margins: 10
                            spacing: 6
                            Text {
                                Layout.fillWidth: true
                                text: qsTr("The sign-in asked for permission to save files into Microsoft Teams folders (Files.ReadWrite.All). If your organization has not approved that permission for this application, sign in without it. Teams folders stay readable, and files are saved to local folders instead.")
                                color: Theme.text
                                font.pixelSize: Theme.fontBody
                                wrapMode: Text.WordWrap
                            }
                            Button {
                                implicitHeight: 28
                                text: qsTr("Sign in without saving to Teams")
                                enabled: page._office365 && !page._office365.authenticationInProgress
                                onClicked: {
                                    officeTenantField.commit()
                                    officeClientField.commit()
                                    page._office365.signInWithoutTeamsFileWrite()
                                }
                            }
                        }
                    }

                    SettingsCheck {
                        objectName: "teamsFileWrite"
                        label: qsTr("Save files into Microsoft Teams folders")
                        checked: page._office365 ? page._office365.teamsFileWrite : true
                        onToggledValue: (v) => { if (page._office365) page._office365.teamsFileWrite = v }
                    }
                    Text {
                        Layout.fillWidth: true
                        text: page._office365 && page._office365.teamsFileWriteNotGranted
                              ? qsTr("Microsoft granted read access only, so Teams folders are read-only. Ask an administrator to grant Files.ReadWrite.All and sign in again, or turn this off.")
                              : qsTr("Needs Files.ReadWrite.All on the app registration. Turn this off if your organization does not allow it; Teams folders stay readable and files are saved to local folders instead. Sign in again after changing it.")
                        color: page._office365 && page._office365.teamsFileWriteNotGranted ? Theme.amber : Theme.text3
                        font.pixelSize: Theme.fontSm
                        wrapMode: Text.WordWrap
                    }

                    SettingsCheck {
                        label: qsTr("Open links in desktop apps when available")
                        checked: page._finder ? page._finder.office365OpenLinksInDesktop : true
                        onToggledValue: (v) => { if (page._finder) page._finder.office365OpenLinksInDesktop = v }
                    }
                    Text {
                        Layout.fillWidth: true
                        text: qsTr("Signing in requests permission to create Outlook email drafts and draft calendar events, and, when File Finder searches Teams, to read Microsoft Teams project folders and save files into them. It never requests permission to send mail.")
                        color: Theme.text3
                        font.pixelSize: Theme.fontSm
                        wrapMode: Text.WordWrap
                    }
                }
            }

            SettingsTab {
                // Email, Contacts, and Calendar
                SettingsSection {
                    id: integrationSection
                    title: qsTr("Email, Contacts, and Calendar")
                    subtitle: qsTr("Choose the service or application for email, contact synchronization, and calendar invitations. Emails and invitations are prepared for your review before you send them.")
                    readonly property var backends: {
                        var list = [
                            { value: "default-app", label: qsTr("Default Application") },
                            { value: "icloud", label: qsTr("iCloud") },
                            { value: "thunderbird", label: qsTr("Thunderbird") },
                            { value: "graph", label: qsTr("Microsoft Office 365") }
                        ]
                        if (Qt.platform.os === "osx")
                            list.splice(1, 0, { value: "mac-mail", label: qsTr("MacOS Email and Calendar") })
                        if (Qt.platform.os === "windows")
                            list.splice(1, 0, { value: "outlook", label: qsTr("Outlook") },
                                              { value: "outlook-classic", label: qsTr("Outlook (Classic)") })
                        return list
                    }
                    function labelFor(value) {
                        for (var i = 0; i < backends.length; ++i)
                            if (backends[i].value === value) return backends[i].label
                        return backends[0].label
                    }
                    function valueFor(label) {
                        for (var i = 0; i < backends.length; ++i)
                            if (backends[i].label === label) return backends[i].value
                        return backends[0].value
                    }
                    ComboField {
                        Layout.minimumWidth: 0
                        Layout.fillWidth: true
                        label: qsTr("Integration")
                        options: integrationSection.backends.map(function(backend) { return backend.label })
                        value: integrationSection.labelFor(DesktopAppController.preferredEmailBackend)
                        onActivated: (v) => DesktopAppController.preferredEmailBackend = integrationSection.valueFor(v)
                    }
                    FormField {
                        visible: DesktopAppController.preferredEmailBackend === "thunderbird"
                        Layout.fillWidth: true
                        label: qsTr("Thunderbird executable")
                        placeholder: qsTr("Path or command, such as flatpak run org.mozilla.Thunderbird")
                        text: DesktopAppController.thunderbirdExecutable
                        onEditingFinished: DesktopAppController.thunderbirdExecutable = text
                    }
                    Text {
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        color: Theme.text3
                        font.pixelSize: Theme.fontSm
                        text: {
                            switch (DesktopAppController.preferredEmailBackend) {
                            case "graph":
                                return qsTr("Emails become drafts in your Microsoft 365 mailbox, and meetings become draft events in your Microsoft 365 calendar. Both open in Outlook for review. Sign in under Office 365 Integration first.")
                            case "icloud":
                                return qsTr("Emails become drafts in iCloud Mail, and meetings become events in iCloud Calendar without attendees. Copy the meeting attendees and paste them into the event before sending invitations. iCloud does not provide a link to a newly created draft or event, so open iCloud Mail or iCloud Calendar to review it. Enter your Apple Account and app-specific password below.")
                            case "outlook":
                                return qsTr("Emails and meetings open in the new Outlook, even when another app handles .eml and .ics files. The new Outlook drops the attendees when it opens a meeting, so use Copy Attendees in the Schedule meeting window and paste them into the event before you send it.")
                            case "outlook-classic":
                                return qsTr("Emails and meetings open in Outlook (classic), even when another app handles .eml and .ics files. Meetings open as an unsent meeting window with the attendees filled in, ready to review and send.")
                            case "thunderbird":
                                return qsTr("Emails open in a Thunderbird compose window with any attachments. Meetings are passed to Thunderbird as a calendar file to import, then you send the invitations from the event.")
                            case "mac-mail":
                                return qsTr("Emails open a native Mail compose window with your message rendered as real HTML, ready to review and send. Meetings create an event directly in your default calendar; for your safety, invitees are never added automatically, since Calendar would send the invitations the moment you did that. Use Copy Attendees in the Schedule meeting window, then paste them into the event and send it yourself. Bcc recipients and attachments are not supported in this mode; choose Default Application if you need either. Contact synchronization reads and writes your Contacts app address books directly; macOS asks for access the first time.")
                            default:
                                return qsTr("Emails open in your default mail application as a draft message (.eml) with any attachments. Meetings open in your default calendar application as a calendar (.ics) file.")
                            }
                        }
                    }
                    Text {
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        color: Theme.text3
                        font.pixelSize: Theme.fontSm
                        text: qsTr("Temporary email messages, attachments and calendar files are kept in the application cache and removed when Project Notes closes.")
                    }
                    Text {
                        text: qsTr("Contact Synchronization")
                        visible: DesktopAppController.preferredEmailBackend !== "default-app"
                        color: Theme.text
                        font.bold: true
                        Layout.fillWidth: true
                    }
                    ContactSyncSettingsPane {
                        visible: DesktopAppController.preferredEmailBackend !== "default-app"
                        Layout.fillWidth: true
                        syncModel: DesktopAppController.contactSyncSettingsModel
                    }
                }

            }

            SettingsTab {
                // File Finder
                SettingsSection {
                    title: qsTr("File Finder")
                    subtitle: qsTr("Scan active projects for local and Microsoft Teams locations. Files with the same classification and filename update the same row. A reconciliation runs every five minutes while enabled.")

                    SettingsCheck {
                        label: qsTr("Enable File Finder")
                        checked: page._finder ? page._finder.enabled : false
                        onToggledValue: (v) => { if (page._finder) page._finder.enabled = v }
                    }
                    SettingsCheck {
                        label: qsTr("Include Office 365 locations")
                        checked: page._finder ? page._finder.office365Enabled : false
                        onToggledValue: (v) => { if (page._finder) page._finder.office365Enabled = v }
                    }
                    SettingsCheck {
                        objectName: "preferTeamsProjectFolder"
                        label: qsTr("Use the Microsoft Teams folder as the project folder when both are found")
                        enabled: page._finder ? page._finder.office365Enabled : false
                        checked: page._finder ? page._finder.preferTeamsProjectFolder : false
                        onToggledValue: (v) => { if (page._finder) page._finder.preferTeamsProjectFolder = v }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8
                        ColumnLayout {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            spacing: 2
                            Text {
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                text: page._finder ? page._finder.status : qsTr("Not initialized")
                                color: Theme.text
                                font.pixelSize: Theme.fontBody
                                font.weight: Font.DemiBold
                                elide: Text.ElideMiddle
                                maximumLineCount: 1
                                clip: true
                            }
                            Text {
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                visible: page._finder && page._finder.scanning
                                         && page._finder.scanningLocation !== ""
                                text: page._finder ? page._finder.scanningLocation : ""
                                color: Theme.text3
                                font.pixelSize: Theme.fontSm
                                elide: Text.ElideMiddle
                                maximumLineCount: 1
                                clip: true
                            }
                            Text {
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                visible: page._finder && !page._finder.scanning
                                         && page._finder.lastScanSummary !== ""
                                text: page._finder ? page._finder.lastScanSummary : ""
                                color: Theme.text3
                                font.pixelSize: Theme.fontSm
                                wrapMode: Text.WordWrap
                            }
                        }
                        Button {
                            primary: true
                            implicitHeight: 30
                            text: page._finder && page._finder.scanning ? qsTr("Scanning…") : qsTr("Scan Now")
                            enabled: page._finder && page._finder.enabled && !page._finder.scanning
                            onClicked: page._finder.scanNow()
                        }
                        Button {
                            implicitHeight: 30
                            text: qsTr("Reconsider All Files")
                            enabled: page._finder && page._finder.enabled
                            onClicked: page._finder.reconsiderAllFiles()
                        }
                    }
                }

                SettingsSection {
                    title: qsTr("Search Locations")
                    subtitle: qsTr("Each root is traversed once per scan, then active project numbers are matched to folder names.")
                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: searchLocationsGrid.implicitHeight
                        radius: Theme.radiusSm
                        color: Theme.surface
                        border.color: Theme.border
                        clip: true

                        ColumnLayout {
                            id: searchLocationsGrid
                            width: parent.width
                            spacing: 0

                            Rectangle {
                                Layout.fillWidth: true
                                implicitHeight: 30
                                color: Theme.surface2
                                RowLayout {
                                    anchors.fill: parent
                                    spacing: 0
                                    Text {
                                        Layout.fillWidth: true
                                        Layout.fillHeight: true
                                        leftPadding: 9
                                        verticalAlignment: Text.AlignVCenter
                                        text: qsTr("Folder path")
                                        color: Theme.text2
                                        font.pixelSize: Theme.fontXs
                                        font.weight: Font.DemiBold
                                    }
                                    Rectangle { Layout.preferredWidth: 1; Layout.fillHeight: true; color: Theme.border }
                                    Text {
                                        Layout.preferredWidth: 68
                                        Layout.fillHeight: true
                                        horizontalAlignment: Text.AlignHCenter
                                        verticalAlignment: Text.AlignVCenter
                                        text: qsTr("Actions")
                                        color: Theme.text2
                                        font.pixelSize: Theme.fontXs
                                        font.weight: Font.DemiBold
                                    }
                                }
                            }

                            Repeater {
                                model: page._finder ? page._finder.searchRoots : []
                                delegate: Rectangle {
                                    required property string modelData
                                    required property int index
                                    Layout.fillWidth: true
                                    implicitHeight: 34
                                    color: index % 2 === 0 ? Theme.surface : Theme.raise

                                    RowLayout {
                                        anchors.fill: parent
                                        spacing: 0
                                        Text {
                                            Layout.fillWidth: true
                                            Layout.fillHeight: true
                                            leftPadding: 9
                                            rightPadding: 9
                                            verticalAlignment: Text.AlignVCenter
                                            text: modelData
                                            color: Theme.text
                                            font.pixelSize: Theme.fontBody
                                            elide: Text.ElideMiddle
                                        }
                                        Rectangle { Layout.preferredWidth: 1; Layout.fillHeight: true; color: Theme.border }
                                        Item { Layout.preferredWidth: 34; Layout.fillHeight: true }
                                        Rectangle {
                                            Layout.preferredWidth: 34
                                            Layout.fillHeight: true
                                            color: removeRootHover.hovered ? Theme.redSoft : "transparent"
                                            MaterialIcon {
                                                anchors.centerIn: parent
                                                name: "delete"
                                                size: 15
                                                color: Theme.red
                                            }
                                            HoverHandler { id: removeRootHover }
                                            TapHandler {
                                                onTapped: page._finder.removeSearchRoot(index)
                                            }
                                        }
                                    }
                                    Rectangle {
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        anchors.bottom: parent.bottom
                                        height: 1
                                        color: Theme.border
                                    }
                                }
                            }

                            Rectangle {
                                Layout.fillWidth: true
                                implicitHeight: 36
                                color: Theme.accentSoft
                                RowLayout {
                                    anchors.fill: parent
                                    spacing: 0
                                    GridCellEditor {
                                        id: newRootField
                                        Layout.fillWidth: true
                                        Layout.fillHeight: true
                                        placeholderText: qsTr("Add a folder path")
                                        onAccepted: page._addSearchRoot()
                                    }
                                    Rectangle { Layout.preferredWidth: 1; Layout.fillHeight: true; color: Theme.border }
                                    Rectangle {
                                        Layout.preferredWidth: 34
                                        Layout.fillHeight: true
                                        color: browseRootHover.hovered ? Theme.surface2 : "transparent"
                                        MaterialIcon {
                                            anchors.centerIn: parent
                                            name: "folder_open"
                                            size: 16
                                            color: Theme.text2
                                        }
                                        HoverHandler { id: browseRootHover }
                                        TapHandler { onTapped: fileFinderRootDialog.open() }
                                    }
                                    Rectangle {
                                        Layout.preferredWidth: 34
                                        Layout.fillHeight: true
                                        color: addRootHover.hovered && newRootField.text.trim() !== ""
                                               ? Theme.accent : "transparent"
                                        opacity: newRootField.text.trim() !== "" ? 1 : 0.4
                                        MaterialIcon {
                                            anchors.centerIn: parent
                                            name: "add"
                                            size: 17
                                            color: addRootHover.hovered && newRootField.text.trim() !== ""
                                                   ? "#ffffff" : Theme.accent
                                        }
                                        HoverHandler { id: addRootHover }
                                        TapHandler {
                                            enabled: newRootField.text.trim() !== ""
                                            onTapped: page._addSearchRoot()
                                        }
                                    }
                                }
                            }
                        }
                    }
                }

                SettingsSection {
                    title: qsTr("Excluded Folders")
                    subtitle: qsTr("Case-insensitive regular expressions are matched against each folder name and full path (with and without a trailing slash). A matching folder and its entire subtree are skipped.")

                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: folderExclusionGrid.implicitHeight
                        radius: Theme.radiusSm
                        color: Theme.surface
                        border.color: Theme.border
                        clip: true

                        ColumnLayout {
                            id: folderExclusionGrid
                            width: parent.width
                            spacing: 0

                            Rectangle {
                                Layout.fillWidth: true
                                implicitHeight: 30
                                color: Theme.surface2
                                RowLayout {
                                    anchors.fill: parent
                                    spacing: 0
                                    Text {
                                        Layout.fillWidth: true
                                        Layout.fillHeight: true
                                        leftPadding: 9
                                        verticalAlignment: Text.AlignVCenter
                                        text: qsTr("Folder exclusion regular expression")
                                        color: Theme.text2
                                        font.pixelSize: Theme.fontXs
                                        font.weight: Font.DemiBold
                                    }
                                    Rectangle { Layout.preferredWidth: 1; Layout.fillHeight: true; color: Theme.border }
                                    Item { Layout.preferredWidth: 34; Layout.fillHeight: true }
                                }
                            }

                            Repeater {
                                model: page._finder ? page._finder.folderExclusions : []
                                delegate: Rectangle {
                                    required property string modelData
                                    required property int index
                                    Layout.fillWidth: true
                                    implicitHeight: 34
                                    color: index % 2 === 0 ? Theme.surface : Theme.raise

                                    RowLayout {
                                        anchors.fill: parent
                                        spacing: 0
                                        GridCellEditor {
                                            Layout.fillWidth: true
                                            Layout.fillHeight: true
                                            value: modelData
                                            font.family: "monospace"
                                            onCommittedValue: (v) => page._finder.updateFolderExclusion(index, v)
                                        }
                                        Rectangle { Layout.preferredWidth: 1; Layout.fillHeight: true; color: Theme.border }
                                        Rectangle {
                                            Layout.preferredWidth: 34
                                            Layout.fillHeight: true
                                            color: removeExclusionHover.hovered ? Theme.redSoft : "transparent"
                                            MaterialIcon {
                                                anchors.centerIn: parent
                                                name: "delete"
                                                size: 15
                                                color: Theme.red
                                            }
                                            HoverHandler { id: removeExclusionHover }
                                            TapHandler { onTapped: page._finder.removeFolderExclusion(index) }
                                        }
                                    }
                                    Rectangle {
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        anchors.bottom: parent.bottom
                                        height: 1
                                        color: Theme.border
                                    }
                                }
                            }

                            Rectangle {
                                Layout.fillWidth: true
                                implicitHeight: 36
                                color: Theme.accentSoft
                                RowLayout {
                                    anchors.fill: parent
                                    spacing: 0
                                    GridCellEditor {
                                        id: newFolderExclusionField
                                        Layout.fillWidth: true
                                        Layout.fillHeight: true
                                        placeholderText: qsTr("Add a regex, for example (^|/)(node_modules|[.]git)(/|$)")
                                        font.family: "monospace"
                                        onAccepted: {
                                            if (text.trim() !== "") {
                                                page._finder.addFolderExclusion(text)
                                                text = ""
                                            }
                                        }
                                    }
                                    Rectangle { Layout.preferredWidth: 1; Layout.fillHeight: true; color: Theme.border }
                                    Rectangle {
                                        Layout.preferredWidth: 34
                                        Layout.fillHeight: true
                                        opacity: newFolderExclusionField.text.trim() !== "" ? 1 : 0.4
                                        color: addExclusionHover.hovered && newFolderExclusionField.text.trim() !== ""
                                               ? Theme.accent : "transparent"
                                        MaterialIcon {
                                            anchors.centerIn: parent
                                            name: "add"
                                            size: 17
                                            color: addExclusionHover.hovered && newFolderExclusionField.text.trim() !== ""
                                                   ? "#ffffff" : Theme.accent
                                        }
                                        HoverHandler { id: addExclusionHover }
                                        TapHandler {
                                            enabled: newFolderExclusionField.text.trim() !== ""
                                            onTapped: {
                                                page._finder.addFolderExclusion(newFolderExclusionField.text)
                                                newFolderExclusionField.text = ""
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }

                SettingsSection {
                    title: qsTr("File Classifications")
                    subtitle: qsTr("Regular expressions are evaluated once per file; the first matching rule supplies the classification.")

                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: classificationGrid.implicitHeight
                        radius: Theme.radiusSm
                        color: Theme.surface
                        border.color: Theme.border
                        clip: true

                        ColumnLayout {
                            id: classificationGrid
                            width: parent.width
                            spacing: 0

                            // Header row: fixed first/action columns keep every
                            // editor aligned like a small spreadsheet.
                            Rectangle {
                                Layout.fillWidth: true
                                implicitHeight: 30
                                color: Theme.surface2
                                RowLayout {
                                    anchors.fill: parent
                                    spacing: 0
                                    Text {
                                        Layout.preferredWidth: 190
                                        Layout.fillHeight: true
                                        leftPadding: 9
                                        verticalAlignment: Text.AlignVCenter
                                        text: qsTr("Classification")
                                        color: Theme.text2
                                        font.pixelSize: Theme.fontXs
                                        font.weight: Font.DemiBold
                                    }
                                    Rectangle { Layout.preferredWidth: 1; Layout.fillHeight: true; color: Theme.border }
                                    Text {
                                        Layout.fillWidth: true
                                        Layout.fillHeight: true
                                        leftPadding: 9
                                        verticalAlignment: Text.AlignVCenter
                                        text: qsTr("Regular expression")
                                        color: Theme.text2
                                        font.pixelSize: Theme.fontXs
                                        font.weight: Font.DemiBold
                                    }
                                    Rectangle { Layout.preferredWidth: 1; Layout.fillHeight: true; color: Theme.border }
                                    Item { Layout.preferredWidth: 34; Layout.fillHeight: true }
                                }
                            }

                            Repeater {
                                model: page._finder ? page._finder.fileRules : []
                                delegate: Rectangle {
                                    required property var modelData
                                    required property int index
                                    Layout.fillWidth: true
                                    implicitHeight: 34
                                    color: index % 2 === 0 ? Theme.surface : Theme.raise

                                    RowLayout {
                                        anchors.fill: parent
                                        spacing: 0
                                        GridCellEditor {
                                            id: classificationEditor
                                            Layout.preferredWidth: 190
                                            Layout.fillHeight: true
                                            value: modelData.classification
                                            onCommittedValue: (v) => page._finder.updateFileRule(
                                                index, v, patternEditor.text)
                                        }
                                        Rectangle { Layout.preferredWidth: 1; Layout.fillHeight: true; color: Theme.border }
                                        GridCellEditor {
                                            id: patternEditor
                                            Layout.fillWidth: true
                                            Layout.fillHeight: true
                                            value: modelData.pattern
                                            font.family: "monospace"
                                            onCommittedValue: (v) => page._finder.updateFileRule(
                                                index, classificationEditor.text, v)
                                        }
                                        Rectangle { Layout.preferredWidth: 1; Layout.fillHeight: true; color: Theme.border }
                                        Rectangle {
                                            Layout.preferredWidth: 34
                                            Layout.fillHeight: true
                                            color: removeHover.hovered ? Theme.redSoft : "transparent"
                                            MaterialIcon {
                                                anchors.centerIn: parent
                                                name: "delete"
                                                size: 15
                                                color: Theme.red
                                            }
                                            HoverHandler { id: removeHover }
                                            TapHandler {
                                                onTapped: page._finder.removeFileRule(index)
                                            }
                                        }
                                    }
                                    Rectangle {
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        anchors.bottom: parent.bottom
                                        height: 1
                                        color: Theme.border
                                    }
                                }
                            }

                            // The last grid row doubles as the new-rule editor.
                            Rectangle {
                                Layout.fillWidth: true
                                implicitHeight: 36
                                color: Theme.accentSoft
                                RowLayout {
                                    anchors.fill: parent
                                    spacing: 0
                                    GridCellEditor {
                                        id: newClassificationField
                                        Layout.preferredWidth: 190
                                        Layout.fillHeight: true
                                        placeholderText: qsTr("New classification")
                                        onAccepted: newPatternField.forceActiveFocus()
                                    }
                                    Rectangle { Layout.preferredWidth: 1; Layout.fillHeight: true; color: Theme.border }
                                    GridCellEditor {
                                        id: newPatternField
                                        Layout.fillWidth: true
                                        Layout.fillHeight: true
                                        placeholderText: qsTr("New regular expression")
                                        font.family: "monospace"
                                        onAccepted: page._addFileRule()
                                    }
                                    Rectangle { Layout.preferredWidth: 1; Layout.fillHeight: true; color: Theme.border }
                                    Rectangle {
                                        Layout.preferredWidth: 34
                                        Layout.fillHeight: true
                                        color: addHover.hovered && newPatternField.text.trim() !== ""
                                               ? Theme.accent : "transparent"
                                        opacity: newPatternField.text.trim() !== "" ? 1 : 0.4
                                        MaterialIcon {
                                            anchors.centerIn: parent
                                            name: "add"
                                            size: 17
                                            color: addHover.hovered && newPatternField.text.trim() !== ""
                                                   ? "#ffffff" : Theme.accent
                                        }
                                        HoverHandler { id: addHover }
                                        TapHandler {
                                            enabled: newPatternField.text.trim() !== ""
                                            onTapped: page._addFileRule()
                                        }
                                    }
                                }
                            }
                        }
                    }

                    Button {
                        Layout.alignment: Qt.AlignRight
                        implicitHeight: 28
                        text: qsTr("Reset Defaults")
                        onClicked: resetFileRulesDialog.open()
                    }
                }
            }

            SettingsTab {
                // Email Templates
                TemplateSettingsPane {
                    id: emailTemplates
                    Layout.fillWidth: true
                    templateModel: DesktopAppController.templateEditorModel
                }
            }

            SettingsTab {
                // Meeting Templates
                MeetingTemplateSettingsPane {
                    id: meetingTemplates
                    Layout.fillWidth: true
                    templateModel: DesktopAppController.meetingTemplateEditorModel
                }
            }

            SettingsTab {
                // Plugins
                PluginsSettingsPane { Layout.fillWidth: true }
            }

            // One tab per plugin-contributed Settings section, in the same
            // order as the tab list above.
            Repeater {
                model: PluginUiController.settingsSections
                SettingsTab {
                    required property var modelData
                    PluginSettingsSection { Layout.fillWidth: true; info: modelData }
                }
            }
        }
    }

    // One independently scrollable settings category used by the StackLayout.
    component SettingsTab: ScrollView {
        id: settingsTab
        default property alias content: settingsContent.data
        Layout.fillWidth: true
        Layout.fillHeight: true
        clip: true
        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
        // Keep the flickable's horizontal extent tied to its viewport. Some
        // controls have wide implicit sizes even when their layouts can shrink.
        contentWidth: availableWidth

        ColumnLayout {
            id: settingsContent
            width: settingsTab.availableWidth
            Layout.minimumWidth: 0
            spacing: 16
        }
    }

    // Inline labeled checkbox row for settings
    ThemedMessageDialog {
        id: apiConfirm
        objectName: "apiConfirm"
        title: qsTr("Enable the API?")
        iconName: "api"
        iconColor: Theme.accent
        confirmText: qsTr("Enable")
        preferredWidth: 460
        message: qsTr("Programs you connect can read all your projects, notes, contacts, internal items and budget figures. "
                      + "They can also add, change and delete records.\n\n"
                      + "An AI assistant sends what it reads to the company that provides it.")
        onConfirmed: DesktopAppController.apiEnabled = true
    }

    component SettingsCheck: RowLayout {
        id: chk
        property string label: ""
        property bool checked: false
        signal toggledValue(bool value)
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        spacing: 8
        CheckBox {
            id: cb
            // Named after the row so tests can drive the actual control.
            objectName: chk.objectName !== "" ? chk.objectName + "Box" : ""
            checked: chk.checked
            padding: 0
            implicitWidth: 16; implicitHeight: 16
            Layout.alignment: Qt.AlignVCenter
            onToggled: {
                chk.toggledValue(checked)
                // A click writes `checked` on the control itself, so until the
                // source property next changes the row shows a value nothing
                // has accepted yet — and it stays that way for good if the
                // setter declines the change. Re-assert the binding so the row
                // always ends up showing whatever the controller really holds.
                checked = Qt.binding(function() { return chk.checked })
            }
            indicator: Rectangle {
                implicitWidth: 16; implicitHeight: 16; radius: 4
                x: 0; y: cb.height/2 - height/2
                color: cb.checked ? Theme.accent : Theme.surface
                border.color: cb.checked ? Theme.accent : Theme.border
                MaterialIcon { anchors.centerIn: parent; visible: cb.checked; name: "check"; size: 12; color: "#ffffff" }
            }
            contentItem: Item {}
        }
        Text {
            text: chk.label
            color: Theme.text; font.pixelSize: Theme.fontBody
            verticalAlignment: Text.AlignVCenter
            Layout.fillWidth: true
        }
    }

    // Labeled text input for sync settings (init once, write back on commit).
    component SyncField: ColumnLayout {
        id: sf
        property string label: ""
        property string value: ""
        property bool password: false
        signal committed(string v)
        // Commit whatever is typed without waiting for focus to move — used by
        // _saveNow() so a value the user typed and then navigated away from is
        // saved (and checked) rather than lost. Committing an unchanged value is
        // harmless: the controller's setters ignore it.
        function commit() { sf.committed(sfInput.text) }
        function currentText() { return sfInput.text }
        function setText(v) { sfInput.text = v }
        onValueChanged: {
            if (!sfInput.activeFocus && sfInput.text !== value)
                sfInput.text = value
        }
        Layout.fillWidth: true
        spacing: 3
        Text { text: sf.label; color: Theme.text3; font.pixelSize: Theme.fontXs; font.weight: Font.DemiBold }
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: 30
            radius: Theme.radiusSm
            color: Theme.surface
            border.color: sfInput.activeFocus ? Theme.accent : Theme.border
            TextField {
                id: sfInput
                anchors.fill: parent
                anchors.leftMargin: 9; anchors.rightMargin: 9
                verticalAlignment: Text.AlignVCenter
                color: Theme.text
                background: null
                font.pixelSize: Theme.fontBody
                selectByMouse: true
                echoMode: sf.password ? TextInput.PasswordEchoOnEdit : TextInput.Normal
                Component.onCompleted: text = sf.value
                onEditingFinished: sf.committed(text)
                SpellCheckField { spellCheckEnabled: false }
            }
        }
    }

    // Borderless editor used inside the File Finder classification grid. The
    // surrounding grid supplies structure; focus is shown with a subtle cell
    // tint instead of another rounded text box.
    component GridCellEditor: TextField {
        id: gridEditor
        property string value: ""
        signal committedValue(string value)
        selectByMouse: true
        verticalAlignment: TextInput.AlignVCenter
        leftPadding: 9
        rightPadding: 9
        color: Theme.text
        placeholderTextColor: Theme.text3
        font.pixelSize: Theme.fontBody
        background: Rectangle {
            color: gridEditor.activeFocus ? Theme.accentSoft : "transparent"
        }
        Component.onCompleted: text = value
        onValueChanged: {
            if (!activeFocus && text !== value)
                text = value
        }
        onEditingFinished: committedValue(text)
        SpellCheckField { spellCheckEnabled: false }
    }

    FileDialog {
        id: importDialog
        title: qsTr("Import XML from file")
        fileMode: FileDialog.OpenFile
        nameFilters: [ qsTr("XML files (*.xml)") ]
        onAccepted: DesktopAppController.importXmlFile(selectedFile)
    }

    FolderDialog {
        id: fileFinderRootDialog
        title: qsTr("Choose a File Finder search location")
        onAccepted: {
            DesktopAppController.rememberLocation(selectedFolder)
            if (page._finder)
                page._finder.addSearchRoot(selectedFolder)
        }
    }

    // Confirms File Finder's "Reset Defaults" — it discards every custom
    // classification rule, so a stray click shouldn't be able to do that
    // silently. Styled like Main.qml's confirmDeleteDialog.
    Dialog {
        id: resetFileRulesDialog
        anchors.centerIn: parent
        width: 380
        scale: Theme.uiScale
        modal: true
        padding: 0
        closePolicy: Popup.CloseOnEscape
        title: qsTr("Reset Defaults")

        background: Rectangle { radius: Theme.radius; color: Theme.raise; border.color: Theme.border }
        header: null
        footer: null

        contentItem: ColumnLayout {
            spacing: 0

            RowLayout {
                Layout.fillWidth: true
                Layout.margins: 14
                spacing: 8
                MaterialIcon { name: "restart_alt"; size: 20; color: Theme.red }
                Text {
                    text: resetFileRulesDialog.title
                    color: Theme.text; font.pixelSize: Theme.font2xl; font.weight: Font.Bold
                    Layout.fillWidth: true
                }
                DialogCloseButton { popup: resetFileRulesDialog }
            }
            Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.border }

            ColumnLayout {
                Layout.fillWidth: true
                Layout.margins: 18
                spacing: 16
                Text {
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    color: Theme.text
                    font.pixelSize: Theme.fontLg
                    text: qsTr("Reset File Finder's classification rules to their defaults? This replaces all of your custom rules and cannot be undone.")
                }

                RowLayout {
                    Layout.fillWidth: true
                    Layout.alignment: Qt.AlignRight
                    spacing: 10
                    Item { Layout.fillWidth: true }
                    Rectangle {
                        implicitHeight: 30
                        implicitWidth: resetCancelText.implicitWidth + 26
                        radius: Theme.radiusSm
                        color: resetCancelHover.hovered ? Theme.surface2 : Theme.surface
                        border.color: Theme.border
                        Text {
                            id: resetCancelText
                            anchors.centerIn: parent
                            text: qsTr("Cancel")
                            color: Theme.text; font.pixelSize: Theme.fontBody; font.weight: Font.DemiBold
                        }
                        HoverHandler { id: resetCancelHover }
                        TapHandler { gesturePolicy: TapHandler.ReleaseWithinBounds; onTapped: resetFileRulesDialog.close() }
                    }
                    Rectangle {
                        implicitHeight: 30
                        implicitWidth: resetConfirmText.implicitWidth + 26
                        radius: Theme.radiusSm
                        color: resetConfirmHover.hovered ? Theme.red : Theme.redSoft
                        border.color: Theme.red
                        Text {
                            id: resetConfirmText
                            anchors.centerIn: parent
                            text: qsTr("Reset Defaults")
                            color: resetConfirmHover.hovered ? "#ffffff" : Theme.red
                            font.pixelSize: Theme.fontBody; font.weight: Font.DemiBold
                        }
                        HoverHandler { id: resetConfirmHover }
                        TapHandler {
                            gesturePolicy: TapHandler.ReleaseWithinBounds
                            onTapped: { resetFileRulesDialog.close(); page._finder.resetDefaultRules() }
                        }
                    }
                }
            }
        }
    }

    // Folder icon picker — a grid of Theme.folderIcons, highlighting the icon
    // currently assigned to the folder being edited. Mirrors the themed in-scene
    // Popup pattern used by SpellCheckField's context menu.
    Popup {
        id: iconPickerMenu
        modal: true
        dim: false
        padding: 8
        width: 160
        parent: Overlay.overlay
        scale: Theme.uiScale
        transformOrigin: Item.TopLeft

        property var _folder: null

        background: Rectangle {
            radius: Theme.radius
            color: Theme.surface
            border.color: Theme.border
        }

        // Clicking away dismisses the picker and nothing else — see ClickShield.qml.
        ClickShield { host: iconPickerMenu }

        function openFor(folder, sx, sy) {
            iconPickerMenu._folder = folder
            var maxX = (parent ? parent.width : sx + width) - width - 6
            var maxY = (parent ? parent.height : sy + 200) - 6
            x = Math.max(6, Math.min(sx, maxX))
            y = Math.max(6, Math.min(sy, maxY))
            open()
        }

        contentItem: GridLayout {
            columns: 5
            rowSpacing: 5
            columnSpacing: 5
            Repeater {
                model: Theme.folderIcons
                delegate: Rectangle {
                    id: iconCell
                    required property var modelData
                    width: 24; height: 24; radius: Theme.radiusSm
                    color: iconCellHover.hovered ? Theme.surface2 : "transparent"
                    border.width: 2
                    border.color: iconPickerMenu._folder
                                  && iconPickerMenu._folder.icon === modelData
                                  ? Theme.accent : "transparent"
                    MaterialIcon {
                        anchors.centerIn: parent
                        name: iconCell.modelData
                        size: 15
                        color: iconPickerMenu._folder ? iconPickerMenu._folder.color : Theme.text2
                    }
                    HoverHandler { id: iconCellHover }
                    TapHandler {
                        onTapped: {
                            FolderManager.setFolderIcon(iconPickerMenu._folder.id, iconCell.modelData)
                            iconPickerMenu.close()
                        }
                    }
                }
            }
        }
    }

    property string _folderError: ""

    function _createFolder() {
        var name = newFolderField.text.trim()
        if (name.length === 0)
            return
        page._folderError = FolderManager.folderNameError(name, "")
        if (page._folderError !== "")
            return
        FolderManager.addFolder(name, "star", Theme.folderColors[0])
        newFolderField.clear()
    }

    function _renameFolder(folder, field) {
        var name = field.text.trim()
        if (name === folder.name) {
            page._folderError = ""
            return
        }
        page._folderError = FolderManager.folderNameError(name, folder.id)
        if (page._folderError !== "") {
            field.text = folder.name
            return
        }
        FolderManager.renameFolder(folder.id, name)
    }

    function _addSearchRoot() {
        if (!page._finder || newRootField.text.trim() === "")
            return
        page._finder.addSearchRoot(newRootField.text)
        newRootField.clear()
        newRootField.forceActiveFocus()
    }

    function _addFileRule() {
        if (!page._finder || newPatternField.text.trim() === "")
            return
        page._finder.addFileRule(newClassificationField.text,
                                 newPatternField.text)
        newClassificationField.clear()
        newPatternField.clear()
        newClassificationField.forceActiveFocus()
    }

    // Inline section container
    component SettingsSection: ColumnLayout {
        property string title: ""
        property string subtitle: ""
        default property alias content: inner.data
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        spacing: 8

        Text { text: title; color: Theme.text; font.pixelSize: Theme.fontXl; font.weight: Font.Bold }
        Text {
            text: subtitle
            visible: subtitle !== ""
            color: Theme.text2
            font.pixelSize: Theme.fontBody
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }
        ColumnLayout {
            id: inner
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            Layout.topMargin: 3
            spacing: 6
        }
    }
}
