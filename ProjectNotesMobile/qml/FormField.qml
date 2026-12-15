// Copyright (C) 2026 Paul McKinney
// SPDX-License-Identifier: GPL-3.0-Only

import QtQuick
import QtQuick.Controls
import QtQuick.Controls.impl

// A password field (any echoMode other than Normal) gets an eye button at its
// right edge that shows the typed text and hides it again. Set
// `baseRightPadding` rather than `rightPadding` so the text stays clear of it.
TextField {
    id: control
    property real baseRightPadding: 18
    // The masked echo mode the field was given; Normal when it is not a
    // password field.
    property int _hiddenEchoMode: TextInput.Normal
    property bool passwordRevealed: false
    readonly property bool _hasReveal: _hiddenEchoMode !== TextInput.Normal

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

    horizontalAlignment: TextInput.AlignLeft
    anchors { left: parent.left; right: parent.right; verticalCenter: parent.verticalCenter; leftMargin: 16; rightMargin: 16 }
    height: 50
    leftPadding: 18
    rightPadding: baseRightPadding + (_hasReveal ? revealButton.width + 8 : 0)
    font.pixelSize: Theme.body; font.letterSpacing: Theme.tracking(Theme.body)
    background: GlassField { focused: control.activeFocus }

    onEchoModeChanged: _trackEchoMode()
    Component.onCompleted: {
        _trackEchoMode()
        cursorPosition = 0
    }
    onActiveFocusChanged: {
        if (!activeFocus) {
            // Small delay helps in some cases where text is being updated
            Qt.callLater(function() {
                cursorPosition = 0
            })
        }
    }

    IconImage {
        id: revealButton
        visible: control._hasReveal
        anchors { right: parent.right; verticalCenter: parent.verticalCenter; rightMargin: control.baseRightPadding }
        width: 22; height: 22
        sourceSize: Qt.size(22, 22)
        fillMode: Image.PreserveAspectFit
        name: control.passwordRevealed ? "eye.slash" : "eye"
        color: revealTap.pressed ? Theme.iconColorPressed : Theme.secondaryText

        Accessible.role: Accessible.Button
        Accessible.name: control.passwordRevealed ? qsTr("Hide password") : qsTr("Show password")
        Accessible.onPressAction: control.togglePasswordRevealed()

        MouseArea {
            id: revealTap
            anchors.fill: parent
            anchors.margins: -10   // a comfortable touch target around a small glyph
            onClicked: control.togglePasswordRevealed()
        }
    }
}
