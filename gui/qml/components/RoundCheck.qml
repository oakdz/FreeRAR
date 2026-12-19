import QtQuick
import QtQuick.Controls

// Plain square checkbox (7-Zip / classic Windows look), no animations.
CheckBox {
    id: root
    hoverEnabled: false
    spacing: 6
    font.pixelSize: 12
    indicator: Rectangle {
        x: root.leftPadding
        y: root.topPadding + (root.availableHeight - height) / 2
        width: 13
        height: 13
        radius: 0
        color: root.checked ? theme.accent : theme.inputBg
        border.width: 1
        border.color: theme.panelBorder
        Text {
            anchors.centerIn: parent
            visible: root.checked
            text: "\u2713"
            color: "#FFFFFF"
            font.pixelSize: 10
            font.weight: Font.Bold
        }
    }
    contentItem: Text {
        text: root.text
        color: theme.text
        font.pixelSize: 12
        leftPadding: root.indicator.width + root.spacing
        verticalAlignment: Text.AlignVCenter
        wrapMode: Text.WordWrap
        elide: Text.ElideRight
        opacity: root.enabled ? 1.0 : 0.5
    }
}
