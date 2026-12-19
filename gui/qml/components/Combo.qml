import QtQuick
import QtQuick.Controls

ComboBox {
    id: root
    implicitHeight: 24
    implicitWidth: 170
    font.pixelSize: 12
    contentItem: Text {
        leftPadding: 5
        rightPadding: 20
        text: root.displayText
        color: theme.text
        font: root.font
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }
    indicator: Text {
        x: root.width - width - 6
        y: (root.height - height) / 2
        text: "\u25BE"
        color: theme.text
        font.pixelSize: 10
    }
    background: Rectangle {
        radius: 0
        color: theme.inputBg
        border.width: 1
        border.color: root.activeFocus ? theme.accent : theme.panelBorder
        opacity: root.enabled ? 1.0 : 0.5
    }
    delegate: ItemDelegate {
        id: item
        width: root.width
        height: 22
        text: root.textAt(index)
        highlighted: root.highlightedIndex === index
        padding: 0
        font.pixelSize: 12
        contentItem: Text {
            leftPadding: 6
            rightPadding: 6
            text: item.text
            color: item.highlighted ? theme.selectionText : theme.text
            font: item.font
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }
        background: Rectangle {
            radius: 0
            color: item.highlighted ? theme.selection : "transparent"
        }
    }
    popup: Popup {
        y: root.height
        width: root.width
        implicitHeight: Math.min(contentItem.implicitHeight + 2, 280)
        padding: 1
        contentItem: ListView {
            clip: true
            implicitHeight: contentHeight
            model: root.popup.visible ? root.delegateModel : null
            currentIndex: root.highlightedIndex
            ScrollIndicator.vertical: ScrollIndicator {}
        }
        background: Rectangle {
            radius: 0
            color: theme.panel
            border.width: 1
            border.color: theme.panelBorder
        }
    }
}
