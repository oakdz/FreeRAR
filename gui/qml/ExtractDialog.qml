import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import "components"

Dialog {
    id: dlg
        title: "Extract Archive"
    modal: true
    popupType: Popup.Window
    width: 560
    padding: 0
    closePolicy: Popup.CloseOnEscape
    property string destination: ""
    property string selectedName: ""
    property string sessionPassword: ""
    property alias overwriteIndex: owCombo.currentIndex
    property alias preserveChecked: preserveCheck.checked
    property alias noSymlinkChecked: noSymCheck.checked
    property alias selectedOnlyChecked: selCheck.checked
    property alias passwordText: pwField.text

    function urlToPath(u) {
        var s = u.toString()
        if (s.indexOf("file://") === 0) s = decodeURIComponent(s.substring(7))
        if (/^\/[A-Za-z]:/.test(s)) s = s.substring(1)
        return s
    }

    background: Rectangle {
        color: theme.dialogBg
        radius: 0
        border.width: 1
        border.color: theme.panelBorder
    }

    contentItem: Item {
        implicitWidth: 560
        implicitHeight: inner.implicitHeight + 36
        ColumnLayout {
            id: inner
            anchors.fill: parent
            anchors.margins: 18
    
            Text { text: "Extract Archive"; color: theme.text; font.pixelSize: 18; font.weight: Font.Bold }
            Text {
                text: controller.archiveName
                color: theme.muted
                font.pixelSize: 12
                elide: Text.ElideMiddle
                Layout.fillWidth: true
            }
    
            Text { text: "Destination folder"; color: theme.muted; font.pixelSize: 12 }
            RowLayout {
                spacing: 8
                Layout.fillWidth: true
                InputField {
                    id: destField
                    Layout.fillWidth: true
                    text: dlg.destination
                    placeholderText: "Folder to extract into"
                    onTextEdited: dlg.destination = text
                }
                AppButton { text: "Browse…"; onClicked: destPicker.pick(dlg.destination, "") }
            }
    
            Text { text: "If a file already exists"; color: theme.muted; font.pixelSize: 12 }
            Combo {
                id: owCombo
                Layout.fillWidth: true
                model: ["Ask me for each file", "Overwrite existing files", "Skip existing files", "Rename extracted files"]
                currentIndex: controller.defaultOverwrite
            }
    
            RoundCheck {
                id: selCheck
                visible: controller.hasSelection
                enabled: controller.hasSelection
                checked: controller.hasSelection
                text: "Extract only the selected item (" + dlg.selectedName + ")"
            }
            RoundCheck {
                id: preserveCheck
                checked: controller.defaultPreserve
                text: "Preserve permissions and modification times"
            }
            RoundCheck {
                id: noSymCheck
                checked: controller.defaultNoSymlinks
                text: "Do not create symlinks"
            }
    
            Text {
                visible: controller.encryptedCount > 0
                text: "This archive contains " + controller.encryptedCount + " encrypted entries (ZIP/JAR AES or ZipCrypto)."
                color: theme.muted
                font.pixelSize: 12
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
            RowLayout {
                visible: controller.encryptedCount > 0
                spacing: 8
                Layout.fillWidth: true
                Text { text: "Password:"; color: theme.muted; font.pixelSize: 12 }
                InputField {
                    id: pwField
                    Layout.fillWidth: true
                    echoMode: TextInput.Password
                    text: dlg.sessionPassword
                    placeholderText: "Archive password"
                }
            }
            Text {
                visible: controller.maxEntries > 0 || controller.maxTotalMb > 0 || controller.maxFileMb > 0
                text: "Safe extraction limits from Settings are active."
                color: theme.muted
                font.pixelSize: 11
            }
    
            RowLayout {
                Layout.topMargin: 6
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                AppButton { text: "Cancel"; onClicked: dlg.reject() }
                AppButton {
                    text: "Extract"
                    accent: true
                    onClicked: dlg.accept()
                }
            }
        }
    }

    FileBrowserDialog {
        id: destPicker
        mode: "chooseFolder"
        heading: "Choose Destination Folder"
        onPathAccepted: function(path) { dlg.destination = path }
    }

    onOpened: {
        if (destination === "" || destination.length === 0) destination = controller.defaultDestination("")
        pwField.text = sessionPassword
        selCheck.checked = controller.hasSelection
    }
}
