import QtQuick
import QtQuick.Controls

// Classic plain button (WinRAR / 7-Zip / Ark look): square, flat grey, no icons.
Button {
    id: root
    property bool accent: false
    flat: true
    hoverEnabled: true
    padding: 4
    font.pixelSize: 12
    font.weight: Font.Normal
    implicitHeight: 24

    contentItem: Text {
        text: root.text
        color: root.accent ? "#FFFFFF" : theme.text
        font: root.font
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
        opacity: root.enabled ? 1.0 : 0.45
    }

    background: Rectangle {
        radius: 0
        color: root.accent ? theme.accent : (root.down || root.hovered ? theme.hover : theme.buttonBg)
        border.width: 1
        border.color: root.accent ? theme.accent : (root.hovered ? theme.accent : theme.buttonBorder)
        opacity: root.enabled ? 1.0 : 0.6
    }
}
