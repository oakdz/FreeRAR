import QtQuick
import QtQuick.Controls

// Classic flat Menu that follows the app's Light/Dark theme (the Qt Basic
// style's default Menu/MenuItem use the platform palette, which is white in
// dark mode). Used for the menu bar dropdowns and the file-row context menu.
Menu {
    id: root
    implicitWidth: 240
    palette.window: theme.dialogBg
    palette.windowText: theme.text
    palette.buttonText: theme.text
    palette.dark: theme.panelBorder
    palette.mid: theme.panelBorder
    palette.light: theme.hover
    palette.midlight: theme.hover
    palette.shadow: "#000000"

    delegate: MenuItem {
        id: item
        implicitWidth: 240
        implicitHeight: 24
        padding: 0
        font.pixelSize: 12
        contentItem: Text {
            leftPadding: item.checkable ? 24 : 8
            rightPadding: 22
            text: item.text
            color: !item.enabled ? theme.muted
                                 : (item.highlighted ? theme.selectionText : theme.text)
            font: item.font
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }
        indicator: Text {
            x: 8
            anchors.verticalCenter: parent.verticalCenter
            text: (item.checkable && item.checked) ? "\u2713" : ""
            color: item.highlighted ? theme.selectionText : theme.text
            font.pixelSize: 11
        }
        arrow: Text {
            x: item.width - width - 8
            anchors.verticalCenter: parent.verticalCenter
            text: item.subMenu ? "\u203A" : ""
            color: item.highlighted ? theme.selectionText : theme.text
            font.pixelSize: 13
        }
        background: Rectangle {
            radius: 0
            color: item.highlighted ? theme.selection
                                     : (item.down ? theme.hover : "transparent")
        }
    }

    contentItem: ListView {
        implicitHeight: contentHeight
        model: root.contentModel
        interactive: contentHeight + root.topPadding + root.bottomPadding > root.height
        clip: true
        currentIndex: root.currentIndex
        boundsBehavior: Flickable.StopAtBounds
        ScrollIndicator.vertical: ScrollIndicator {}
    }

    background: Rectangle {
        implicitWidth: 240
        implicitHeight: 4
        radius: 0
        color: theme.dialogBg
        border.width: 1
        border.color: theme.panelBorder
    }
}
