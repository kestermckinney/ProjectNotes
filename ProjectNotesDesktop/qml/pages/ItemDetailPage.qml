// Copyright (C) 2026 Paul McKinney
// SPDX-License-Identifier: GPL-3.0-only

import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import ProjectNotesDesktop

// Tracker item detail (risk / issue / action item): full field editing plus a
// comments/updates list. The item is opened via openTrackerItem(itemId), which
// filters the detail model so the record is always at row 0.
Item {
    id: page
    property string itemId: ""
    property string projectId: ""
    property bool   _changed: false
    property var    _contacts: []
    readonly property string exportTable: "item_tracker"
    readonly property string exportId: itemId

    // Consumed by the TopBar's Delete action (Main.deleteCurrent()).
    readonly property bool canDelete: true

    // Routed to Main's confirm-delete flow (root.confirmDelete()) — fired by
    // the page-level kebab/right-click menu below. The TopBar's own Delete
    // button instead calls _deleteRecord() directly via canDelete/
    // Main.deleteCurrent() — same split as ProjectDetailPage/ProjectNoteDetailPage.
    signal deleteRequested()

    // Delete this tracker item. The detail model always holds the item at row 0.
    // The project Tracker tab and the master Items list query item_tracker through
    // separate models, so refresh them explicitly once the record is gone.
    function _deleteRecord() {
        if (!DesktopAppController.deleteTrackerItemDetail(0)) return false
        DesktopAppController.refreshModel(DesktopAppController.projectTrackerItemsModel)
        DesktopAppController.refreshAllItems()
        return true
    }

    function _contactNames() { return _contacts.map(function(p){ return p.name }) }
    function _idForName(n){ for (var i=0;i<_contacts.length;i++) if (_contacts[i].name===n) return _contacts[i].id; return "" }
    function _nameForId(id){ for (var i=0;i<_contacts.length;i++) if (_contacts[i].id===id) return _contacts[i].name; return "" }

    property string _identifiedBy: ""
    property string _assignedTo: ""

    // Date Updated / Date Resolved are shown and hand-editable, but the data
    // layer also maintains them (every edit stamps last_update; resolving stamps
    // date_resolved). These track whether the user actually touched the fields
    // so _saveNow() only forces the typed value when they did — otherwise the
    // model's own bookkeeping stands.
    property bool _lastUpdateEdited: false
    property bool _resolvedEdited: false

    // Last committed status, so a status change can tell it moved into or out of
    // "Resolved". Kept in sync by _reload() and _applyStatusDates().
    property string _prevStatus: ""
    // True while _reload() repopulates the fields — suppresses the live date
    // preview so refilling a field doesn't stamp today's date.
    property bool _loading: false

    Component.onCompleted: {
        if (page.itemId !== "")
            DesktopAppController.openTrackerItem(page.itemId)
        _reload()
    }

    function _today() { return Qt.formatDate(new Date(), "MM/dd/yyyy") }

    // Preview TrackerItemsModel::setData's date bookkeeping before the save
    // round-trip: any field edit restamps Date Updated to today. A value the
    // user has hand-typed into that field is left alone (and still wins at save
    // via _lastUpdateEdited).
    function _markChanged() {
        if (page._loading) return
        page._changed = true
        if (!page._lastUpdateEdited)
            lastUpdateDate.setText(_today())
    }

    // Mirror the resolved-date half of that bookkeeping: moving Status to
    // "Resolved" stamps Date Resolved, moving away clears it. A hand-typed Date
    // Resolved is left alone (and still wins at save via _resolvedEdited).
    function _applyStatusDates(newStatus) {
        if (page._loading) return
        if (!page._resolvedEdited) {
            if (newStatus === "Resolved" && page._prevStatus !== "Resolved")
                resolvedDate.setText(_today())
            else if (newStatus !== "Resolved" && page._prevStatus === "Resolved")
                resolvedDate.setText("")
        }
        page._prevStatus = newStatus
    }

    function _reload() {
        page._loading = true
        var d = DesktopAppController.getTrackerItemDetailData(0)
        page.itemId  = (d.id || page.itemId).toString()
        page.projectId = (d.project_id || "").toString()
        numberField.text = (d.item_number || "").toString()
        typeCombo.value  = (d.item_type || "").toString()
        nameField.text   = (d.item_name || "").toString()
        descArea.text   = (d.description || "").toString()
        priorityCombo.value = (d.priority || "").toString()
        statusCombo.value   = (d.status || "").toString()
        page._prevStatus    = statusCombo.value
        idDate.text  = (d.date_identified || "").toString()
        dueDate.text = (d.date_due || "").toString()
        lastUpdateDate.text = (d.last_update || "").toString()
        resolvedDate.text   = (d.date_resolved || "").toString()
        page._lastUpdateEdited = false
        page._resolvedEdited   = false
        internalCheck.checked = (d.internal_item || "0") !== "0"
        page._identifiedBy = (d.identified_by || "").toString()
        page._assignedTo   = (d.assigned_to || "").toString()
        // Assigned To / Identified By list only this project's team members (plus
        // whoever is already assigned, so an existing value keeps displaying).
        page._contacts = DesktopAppController.teamMemberList(page.projectId,
                            [page._identifiedBy, page._assignedTo])
        identifiedCombo.value = _nameForId(page._identifiedBy)
        assignedCombo.value   = _nameForId(page._assignedTo)
        page._changed = false
        page._loading = false
    }

    // Records another program changed through the API ({id: "changed"/"deleted"}).
    function _recordsChanged(records) {
        if (records[page.itemId] === "changed" && !page._changed)
            _reload()
    }

    function _saveNow() {
        if (!page._changed) return true
        var ok = DesktopAppController.saveTrackerItemDetail(0, page.itemId,
            numberField.text, typeCombo.value, nameField.text, descArea.text,
            page._identifiedBy, page._assignedTo, priorityCombo.value, statusCombo.value,
            idDate.text, dueDate.text, internalCheck.checked,
            page._lastUpdateEdited ? lastUpdateDate.text : "",
            page._resolvedEdited   ? resolvedDate.text   : "")
        // Reload either way: on success to reflect data-layer side effects
        // (assigning a person auto-advances a "New" item to "Assigned", resolving
        // one sets the resolved date — see TrackerItemsModel::setData); on failure
        // to snap the fields back to the last valid values (a rejected edit).
        _reload()
        return ok
    }

    // Open the item's own record/plugin menu (kebab or right-click) at scene
    // coords — parity with ProjectDetailPage/ProjectNoteDetailPage's
    // _openSelfMenu().
    function _openSelfMenu(sx, sy) {
        selfMenu.recordLabel = ((numberField.text || "") + " " + (nameField.text || "")).trim()
        selfMenu.openAt(sx, sy)
    }

    // Right-click anywhere on the page background opens the item menu.
    // Declared beneath the page content so field/button clicks still reach
    // their own handlers first — see ProjectDetailPage's identical pattern.
    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.RightButton
        onClicked: (mouse) => page._openSelfMenu(mouse.x, mouse.y)
    }

    ScrollView {
        id: pageScroll
        anchors.fill: parent
        anchors.margins: 13
        clip: true
        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

        ColumnLayout {
            width: pageScroll.availableWidth
            spacing: 10

            RowLayout {
                Layout.fillWidth: true
                // Names the project this item belongs to — the breadcrumb only
                // says "Item", and an item opened from the master Items list or
                // from search carries no other on-screen clue. Doubles as a jump
                // back to the project.
                ProjectChip {
                    objectName: "projectChip"
                    Layout.alignment: Qt.AlignVCenter
                    projectId: page.projectId
                    onActivated: page.projectActivated(page.projectId)
                }
                Item { Layout.fillWidth: true }
                Rectangle {
                    implicitHeight: 28; implicitWidth: moveRow.implicitWidth + 18
                    radius: Theme.radiusSm
                    color: moveHover.hovered ? Theme.surface2 : Theme.surface
                    border.color: Theme.border
                    RowLayout {
                        id: moveRow; anchors.centerIn: parent; spacing: 5
                        MaterialIcon { name: "drive_file_move"; size: 15; color: Theme.text2 }
                        Text { text: qsTr("Move To…"); color: Theme.text2; font.pixelSize: Theme.fontBody; font.weight: Font.DemiBold }
                    }
                    HoverHandler { id: moveHover }
                    TapHandler { onTapped: page.moveToRequested(page.itemId) }
                }
                // Page-level record menu — exposes plugins whose dataexport is
                // "item_tracker", plus Delete/Export/Refresh. Parity with
                // ProjectDetailPage's kebab.
                KebabButton {
                    Layout.alignment: Qt.AlignVCenter
                    onClicked: (sx, sy) => page._openSelfMenu(sx, sy)
                }
            }

            GridLayout {
                Layout.fillWidth: true; columns: 2; columnSpacing: 10; rowSpacing: 9
                FormField { label: qsTr("Item Number"); id: numberField; onEdited: page._markChanged() }
                ComboField {
                    label: qsTr("Type"); id: typeCombo
                    options: DesktopAppController.itemTypeOptions()
                    onActivated: page._markChanged()
                }
                FormField {
                    label: qsTr("Item Name"); id: nameField
                    Layout.columnSpan: 2
                    spellCheck: true
                    spellDialog: spellDialog
                    onEdited: page._markChanged()
                }
            }

            Text { text: qsTr("Description"); color: Theme.text3; font.pixelSize: Theme.fontXs; font.weight: Font.DemiBold }
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: Math.max(76, descArea.contentHeight + descArea.topPadding
                                                 + descArea.bottomPadding + 14)
                radius: Theme.radiusSm
                color: Theme.surface
                border.color: descArea.activeFocus ? Theme.accent : Theme.border
                TextArea {
                    id: descArea
                    objectName: "ItemDescriptionInput"
                    Keys.onTabPressed: nextItemInFocusChain().forceActiveFocus(Qt.TabFocusReason)
                    Keys.onBacktabPressed: nextItemInFocusChain(false).forceActiveFocus(Qt.BacktabFocusReason)
                    anchors.fill: parent
                    anchors.margins: 7
                    color: Theme.text
                    wrapMode: TextEdit.WordWrap
                    selectByMouse: true
                    background: null
                    font.pixelSize: Theme.fontBody
                    onTextChanged: page._markChanged()
                    SpellCheckField { dialog: spellDialog }
                    CaretFollow {}
                }
            }

            GridLayout {
                Layout.fillWidth: true; columns: 2; columnSpacing: 10; rowSpacing: 9
                ComboField {
                    label: qsTr("Identified By"); id: identifiedCombo
                    options: page._contactNames()
                    includeNone: true
                    searchable: true
                    onActivated: (v) => { page._identifiedBy = page._idForName(v); page._markChanged() }
                }
                ComboField {
                    label: qsTr("Assigned To"); id: assignedCombo
                    options: page._contactNames()
                    includeNone: true
                    searchable: true
                    onActivated: (v) => {
                        page._assignedTo = page._idForName(v)
                        // Assigning a still-New item moves it on to Assigned;
                        // clearing the assignment leaves the status alone.
                        if (v !== "" && statusCombo.value === "New") {
                            statusCombo.value = "Assigned"
                            page._applyStatusDates("Assigned")
                        }
                        page._markChanged()
                    }
                }
                ComboField {
                    label: qsTr("Priority"); id: priorityCombo
                    options: DesktopAppController.itemPriorityOptions()
                    onActivated: page._markChanged()
                }
                ComboField {
                    label: qsTr("Status"); id: statusCombo
                    options: DesktopAppController.itemStatusOptions()
                    onActivated: (v) => { page._applyStatusDates(v); page._markChanged() }
                }
                DateField { label: qsTr("Date Identified"); id: idDate; onEdited: page._markChanged() }
                DateField { label: qsTr("Date Due"); id: dueDate; onEdited: page._markChanged() }
                DateField {
                    label: qsTr("Date Updated"); id: lastUpdateDate
                    onEdited: { page._lastUpdateEdited = true; page._changed = true }
                }
                DateField {
                    label: qsTr("Date Resolved"); id: resolvedDate
                    onEdited: { page._resolvedEdited = true; page._markChanged() }
                }
            }

            CheckBox {
                id: internalCheck
                onToggled: page._markChanged()
                indicator: Rectangle {
                    implicitWidth: 16; implicitHeight: 16; radius: 4
                    x: internalCheck.leftPadding; y: parent.height/2 - height/2
                    color: internalCheck.checked ? Theme.accent : Theme.surface
                    border.color: internalCheck.checked ? Theme.accent : Theme.border
                    MaterialIcon { anchors.centerIn: parent; visible: internalCheck.checked; name: "check"; size: 12; color: "#ffffff" }
                }
                contentItem: Text {
                    text: qsTr("Internal item"); color: Theme.text; font.pixelSize: Theme.fontBody
                    leftPadding: internalCheck.indicator.width + 7; verticalAlignment: Text.AlignVCenter
                }
            }

            // Comments / updates
            RowLayout {
                Layout.fillWidth: true
                Layout.topMargin: 5
                MaterialIcon { name: "forum"; size: 16; color: Theme.text2 }
                Text {
                    text: qsTr("Comments"); color: Theme.text
                    font.pixelSize: Theme.fontXl; font.weight: Font.Bold; Layout.fillWidth: true
                }
                Rectangle {
                    implicitHeight: 26; implicitWidth: cRow.implicitWidth + 14
                    radius: Theme.radiusSm
                    color: cHover.hovered ? Theme.accentStrong : Theme.accent
                    RowLayout {
                        id: cRow; anchors.centerIn: parent; spacing: 4
                        MaterialIcon { name: "add"; size: 13; color: "#ffffff" }
                        Text { text: qsTr("Add Comment"); color: "#ffffff"; font.pixelSize: Theme.fontSm; font.weight: Font.DemiBold }
                    }
                    HoverHandler { id: cHover }
                    TapHandler {
                        onTapped: {
                            page._saveNow()
                            // The tap doesn't steal keyboard focus on its own, so a
                            // comment note still mid-edit would never fire its
                            // onEditingFinished and its text would be lost when the
                            // refresh below reloads the list from the database.
                            // Force focus off it first so it commits via _saveComment().
                            page.forceActiveFocus()
                            DesktopAppController.addComment(page.itemId)
                            DesktopAppController.refreshTrackerComments()
                        }
                    }
                }
            }

            Repeater {
                model: DesktopAppController.trackerItemCommentsModel
                delegate: Card {
                    id: cCard
                    required property int index
                    required property var model
                    Layout.fillWidth: true
                    implicitHeight: cCol.implicitHeight + 16

                    // Persist the row from whatever the three editors currently hold.
                    // On failure (a rule violation) reload the list so the editors
                    // snap back to the last valid values from the model.
                    function _saveComment() {
                        var ok = DesktopAppController.saveComment(cCard.index,
                            dateFld.text, noteArea.text, page._idForName(byCombo.value))
                        if (!ok)
                            DesktopAppController.refreshTrackerComments()
                    }
                    function _menu(sx, sy) {
                        rowMenu.openFor(DesktopAppController.trackerItemCommentsModel,
                            (cCard.model.id || "").toString(), qsTr("Comment"),
                            (cCard.model.update_note || "").toString(), sx, sy)
                    }

                    ColumnLayout {
                        id: cCol
                        anchors.fill: parent
                        anchors.margins: 8
                        spacing: 5
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8
                            DateField {
                                id: dateFld
                                label: qsTr("Date Updated")
                                text: (cCard.model.lastupdated_date || "").toString()
                                Layout.preferredWidth: 130
                                onEdited: cCard._saveComment()
                            }
                            ComboField {
                                id: byCombo
                                label: qsTr("Updated By")
                                Layout.fillWidth: true
                                options: page._contactNames()
                                includeNone: true
                                searchable: true
                                value: page._nameForId((cCard.model.updated_by || "").toString())
                                onActivated: cCard._saveComment()
                            }
                            KebabButton {
                                implicitWidth: 20; implicitHeight: 20
                                Layout.alignment: Qt.AlignBottom
                                Layout.bottomMargin: 5
                                onClicked: (sx, sy) => cCard._menu(sx, sy)
                            }
                            Rectangle {
                                Layout.alignment: Qt.AlignBottom
                                Layout.bottomMargin: 5
                                width: 20; height: 20; radius: Theme.radiusSm
                                color: dHover.hovered ? Theme.redSoft : "transparent"
                                MaterialIcon { anchors.centerIn: parent; name: "close"; size: 12; color: Theme.red }
                                HoverHandler { id: dHover }
                                TapHandler {
                                    onTapped: {
                                        // Same unsaved-edit race as Add Comment above: flush
                                        // any other comment still mid-edit before the reload.
                                        page.forceActiveFocus()
                                        DesktopAppController.deleteComment(cCard.index)
                                        DesktopAppController.refreshTrackerComments()
                                    }
                                }
                            }
                        }
                        // Editable comment text
                        TextArea {
                            id: noteArea
                            Keys.onTabPressed: nextItemInFocusChain().forceActiveFocus(Qt.TabFocusReason)
                            Keys.onBacktabPressed: nextItemInFocusChain(false).forceActiveFocus(Qt.BacktabFocusReason)
                            Layout.fillWidth: true
                            text: (cCard.model.update_note || "").toString()
                            color: Theme.text
                            wrapMode: TextEdit.WordWrap
                            selectByMouse: true
                            background: null
                            font.pixelSize: Theme.fontBody
                            SpellCheckField { dialog: spellDialog }
                            CaretFollow {}
                            onEditingFinished: cCard._saveComment()
                        }
                    }
                    TapHandler {
                        acceptedButtons: Qt.RightButton
                        onTapped: (ev) => cCard._menu(ev.scenePosition.x, ev.scenePosition.y)
                    }
                }
            }

            Item { Layout.preferredHeight: 8 }
        }
    }

    // Routed to Main.exportRecord — fired by a comment row's menu exporting
    // XML, and by the item's own selfMenu below.
    signal exportRequested(string table, string id)
    // Routed to Main → MoveToDialog when "Move To…" is chosen — fired by the
    // explicit button above and by selfMenu's Move To… entry.
    signal moveToRequested(string itemId)
    // Duplicate on selfMenu opens the copy — routed through Main so it gets a
    // breadcrumb and a history entry like any other item.
    signal itemActivated(string itemId)
    // The project badge at the top of the page was clicked — routed through
    // Main.openProject so the project opens with its own breadcrumb.
    signal projectActivated(string projectId)

    // Shared record/plugin menu for the comments list.
    RecordRowMenu {
        id: rowMenu
        onExportRecord: (table, id) => page.exportRequested(table, id)
        // A copied comment stays on this item; it just appears in the list.
        onDuplicateRecord: (table, id) => DesktopAppController.duplicateRecordInTable(table, id)
    }

    // The item's own record/plugin menu — opened by the title row's kebab and
    // by right-clicking the page background. Lists plugins whose dataexport is
    // "item_tracker" below the built-in actions. Parity with
    // ProjectDetailPage/ProjectNoteDetailPage's selfMenu; New/Filter aren't
    // offered — there's no page-level equivalent action for a single open item.
    RecordContextMenu {
        id: selfMenu
        recordType: qsTr("Item")
        model: DesktopAppController.trackerItemDetailModel
        recordId: page.itemId
        canOpen: false
        canNew: false
        canMoveTo: true
        canFilter: false
        onDeleteRequested: page.deleteRequested()
        onDuplicateRequested: {
            // Copy what's on screen, not what was last written.
            page._saveNow()
            var newId = DesktopAppController.copyTrackerItem(page.itemId)
            if (newId !== "") page.itemActivated(newId)
        }
        onExportRequested: page.exportRequested(page.exportTable, page.exportId)
        onRefreshRequested: page._reload()
        onMoveToRequested: (id) => page.moveToRequested(id)
    }

    // Shared full-field spell-check dialog (opened by fields / right-click).
    SpellCheckDialog { id: spellDialog }
}
