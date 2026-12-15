// Copyright (C) 2026 Paul McKinney
// SPDX-License-Identifier: GPL-3.0-only

import QtQuick
import QtQuick.Controls.Basic as Controls

// Like Button.qml, this file lives in the app's QML module, so a plain
// `TextField { ... }` resolves to it instead of the Basic style's, in any
// file that imports ProjectNotesDesktop (or, in plugin QML,
// ProjectNotes.PluginUI) after QtQuick.Controls. The later import wins.
//
// TextInput scrolls to keep the cursor in view, and setting `text` puts the
// cursor at the end. A value loaded into a field too narrow for it, such as a
// path or a long name, therefore showed its end with the start cut off, and
// looked right-aligned. When the text changes while nobody is editing the
// field, the cursor goes back to the start so the beginning shows.
//
// Losing focus leaves the cursor alone: Insert Field, Paste Unformatted and
// the spell checker open a menu or dialog that takes focus, and still need
// the cursor and selection where the user left them.
//
// A password field (any echoMode other than Normal) gets an eye button at its
// right edge that shows the typed text and hides it again. The field keeps
// the echo mode it was given, so a field whose echoMode is later set back to
// Normal by its owner loses the button.
Controls.TextField {
    id: control

    // The masked echo mode the field was given; Normal when it is not a
    // password field.
    property int _hiddenEchoMode: TextInput.Normal
    property bool passwordRevealed: false
    readonly property bool _hasReveal: _hiddenEchoMode !== TextInput.Normal

    function _showStart() {
        if (!activeFocus && cursorPosition !== 0)
            cursorPosition = 0
    }

    function togglePasswordRevealed() {
        if (!_hasReveal)
            return
        passwordRevealed = !passwordRevealed
        echoMode = passwordRevealed ? TextInput.Normal : _hiddenEchoMode
    }

    function _trackEchoMode() {
        if (echoMode !== TextInput.Normal) {
            _hiddenEchoMode = echoMode
            passwordRevealed = false
        } else if (!passwordRevealed) {
            _hiddenEchoMode = TextInput.Normal
        }
    }

    rightPadding: _hasReveal ? padding + revealButton.width + 2 : padding

    onTextChanged: _showStart()
    onEchoModeChanged: _trackEchoMode()
    Component.onCompleted: {
        _trackEchoMode()
        _showStart()
    }

    MaterialIcon {
        id: revealButton
        objectName: "passwordRevealButton"
        visible: control._hasReveal
        name: control.passwordRevealed ? "visibility_off" : "visibility"
        size: 16
        width: 22
        height: 22
        anchors.right: parent.right
        anchors.rightMargin: 2
        anchors.verticalCenter: parent.verticalCenter
        color: revealMouse.containsMouse ? Theme.text : Theme.text3

        Accessible.role: Accessible.Button
        Accessible.name: control.passwordRevealed ? qsTr("Hide password") : qsTr("Show password")
        Accessible.onPressAction: control.togglePasswordRevealed()

        Controls.ToolTip.visible: revealMouse.containsMouse
        Controls.ToolTip.delay: 600
        Controls.ToolTip.text: Accessible.name

        MouseArea {
            id: revealMouse
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            // A MouseArea takes no focus, so clicking the eye leaves the field
            // focused and does not fire editingFinished on a half-typed
            // password.
            onClicked: control.togglePasswordRevealed()
        }
    }
}
