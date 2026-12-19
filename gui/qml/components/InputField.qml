import QtQuick
import QtQuick.Controls

TextField {
    id: root
    color: theme.text
    placeholderTextColor: theme.muted
    selectByMouse: true
    font.pixelSize: 12
    leftPadding: 5
    rightPadding: 5
    topPadding: 3
    bottomPadding: 3
    implicitWidth: 140
    implicitHeight: 24
    background: Rectangle {
        radius: 0
        color: theme.inputBg
        border.width: 1
        border.color: root.activeFocus ? theme.accent : theme.panelBorder
    }
}
