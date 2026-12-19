import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import "components"

Dialog {
    id: dlg
        title: "Preview — " + (dlg.preview.name || "")
    modal: true
    popupType: Popup.Window
    width: 860
    height: 640
    padding: 0
    closePolicy: Popup.CloseOnEscape
    property var preview: ({})
    property string sessionPassword: ""

    function urlToPath(u) {
        var s = u.toString()
        if (s.indexOf("file://") === 0) s = decodeURIComponent(s.substring(7))
        if (/^\/[A-Za-z]:/.test(s)) s = s.substring(1)
        return s
    }

    function baseName(p) {
        var s = String(p)
        var i = s.lastIndexOf("/")
        return i >= 0 ? s.substring(i + 1) : s
    }

    function show(p, password) {
        preview = p
        sessionPassword = password
        dlg.open()
    }

    background: Rectangle {
        color: theme.dialogBg
        radius: 0
        border.width: 1
        border.color: theme.panelBorder
    }

    contentItem: Item {
        implicitWidth: 860
        implicitHeight: inner.implicitHeight + 0
        ColumnLayout {
            id: inner
            anchors.fill: parent
            anchors.margins: 16
            spacing: 0
    
            // Header
            RowLayout {
                Layout.fillWidth: true
                Layout.margins: 16
                Layout.bottomMargin: 10
                spacing: 12
                Rectangle {
                    width: 38
                    height: 38
                    radius: 0
                    color: theme.accent
                    Text {
                        anchors.centerIn: parent
                        text: dlg.preview.kind === "image" ? "IMG" : dlg.preview.kind === "hex" ? "HEX" : "TXT"
                        color: "#FFFFFF"
                        font.pixelSize: 10
                        font.weight: Font.Bold
                    }
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 2
                    Text {
                        text: dlg.preview.name || ""
                        color: theme.text
                        font.pixelSize: 16
                        font.weight: Font.Bold
                        elide: Text.ElideMiddle
                        Layout.fillWidth: true
                    }
                    Text {
                        text: dlg.preview.meta || ""
                        color: theme.muted
                        font.pixelSize: 12
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }
                }
            }
    
            Rectangle {
                visible: dlg.preview.truncated === true
                Layout.fillWidth: true
                Layout.leftMargin: 16
                Layout.rightMargin: 16
                Layout.bottomMargin: 8
                height: 30
                radius: 0
                color: theme.dark ? "#33F59E0B" : "#22F59E0B"
                Text {
                    anchors.fill: parent
                    anchors.leftMargin: 10
                    verticalAlignment: Text.AlignVCenter
                    text: "Preview truncated for speed — use Extract As… to save the full content."
                    color: theme.text
                    font.pixelSize: 11
                }
            }
    
            // Content
            Rectangle {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.leftMargin: 16
                Layout.rightMargin: 16
                Layout.bottomMargin: 12
                radius: 0
                color: theme.inputBg
                border.width: 1
                border.color: theme.panelBorder
                clip: true
    
                // Image view
                Image {
                    visible: dlg.preview.kind === "image"
                    anchors.fill: parent
                    anchors.margins: 12
                    source: dlg.preview.kind === "image" ? (dlg.preview.imageUrl || "") : ""
                    fillMode: Image.PreserveAspectFit
                    asynchronous: true
                    cache: false
                    smooth: true
                }
    
                // Text / hex view
                ScrollView {
                    visible: dlg.preview.kind !== "image"
                    anchors.fill: parent
                    anchors.margins: 8
                    clip: true
                    ScrollBar.horizontal.policy: ScrollBar.AsNeeded
                    TextArea {
                        id: textArea
                        readOnly: true
                        selectByMouse: true
                        text: dlg.preview.kind === "image" ? "" : (dlg.preview.text || "")
                        color: theme.text
                        font.family: dlg.preview.kind === "hex" ? "monospace" : Qt.application.font.family
                        font.pixelSize: 13
                        wrapMode: dlg.preview.kind === "hex" ? TextEdit.NoWrap : TextEdit.Wrap
                        background: null
                    }
                }
            }
    
            // Footer
            RowLayout {
                Layout.fillWidth: true
                Layout.leftMargin: 16
                Layout.rightMargin: 16
                Layout.bottomMargin: 16
                spacing: 8
                AppButton {
                    text: "Extract As…"
                    accent: true
                    onClicked: savePicker.pick("", dlg.baseName(dlg.preview.path))
                }
                AppButton {
                    text: "Open with Default App"
                    onClicked: controller.openExtracted(dlg.preview.path, dlg.sessionPassword)
                }
                Item { Layout.fillWidth: true }
                AppButton { text: "Close"; onClicked: dlg.reject() }
            }
        }
    }

    FileBrowserDialog {
        id: savePicker
        mode: "saveFile"
        heading: "Extract Entry As"
        onPathAccepted: function(path) {
            controller.extractEntryAs(dlg.preview.path, path, dlg.sessionPassword)
        }
    }
}
