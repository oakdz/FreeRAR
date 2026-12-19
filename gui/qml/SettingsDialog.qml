import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "components"

Dialog {
    id: dlg
        title: "Settings"
    modal: true
    popupType: Popup.Window
    width: 560
    padding: 0
    closePolicy: Popup.CloseOnEscape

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
            spacing: 10

            Text { text: "Settings"; color: theme.text; font.pixelSize: 18; font.weight: Font.Bold }

            ScrollView {
                Layout.fillWidth: true
                Layout.preferredHeight: 400
                clip: true
                ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

                ColumnLayout {
                    width: 524
                    spacing: 10

                    Text { text: "Appearance"; color: theme.text; font.pixelSize: 12; font.weight: Font.Bold }
                    RowLayout {
                        spacing: 10
                        Text { text: "Theme"; color: theme.text; font.pixelSize: 13; Layout.preferredWidth: 170 }
                        Combo {
                            id: themeCombo
                            Layout.fillWidth: true
                            model: ["System theme", "Light", "Dark"]
                        }
                    }
                    RoundCheck {
                        id: compactCheck
                        text: "Compact mode — denser rows and tighter spacing"
                    }

                    Rectangle { height: 1; color: theme.panelBorder; Layout.fillWidth: true }

                    Text { text: "Extraction defaults"; color: theme.text; font.pixelSize: 12; font.weight: Font.Bold }
                    RowLayout {
                        spacing: 10
                        Text { text: "Existing files"; color: theme.text; font.pixelSize: 13; Layout.preferredWidth: 170 }
                        Combo {
                            id: owCombo
                            Layout.fillWidth: true
                            model: ["Ask me for each file", "Overwrite existing files", "Skip existing files", "Rename extracted files"]
                        }
                    }
                    RoundCheck {
                        id: preserveCheck
                        text: "Preserve permissions and modification times"
                    }
                    RoundCheck {
                        id: noSymCheck
                        text: "Do not create symlinks by default"
                    }

                    Rectangle { height: 1; color: theme.panelBorder; Layout.fillWidth: true }

                    Text { text: "Safe extraction limits"; color: theme.text; font.pixelSize: 12; font.weight: Font.Bold }
                    Text {
                        text: "0 means unlimited. Limits apply to extraction; blocked extractions report exit code 6."
                        color: theme.muted
                        font.pixelSize: 11
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }
                    GridLayout {
                        columns: 2
                        columnSpacing: 10
                        rowSpacing: 8
                        Layout.fillWidth: true
                        Text { text: "Max entries"; color: theme.text; font.pixelSize: 13 }
                        InputField {
                            id: maxEntriesField
                            Layout.fillWidth: true
                            validator: IntValidator { bottom: 0; top: 100000000 }
                            placeholderText: "0 = unlimited"
                        }
                        Text { text: "Max total size (MiB)"; color: theme.text; font.pixelSize: 13 }
                        InputField {
                            id: maxTotalField
                            Layout.fillWidth: true
                            validator: IntValidator { bottom: 0; top: 100000000 }
                            placeholderText: "0 = unlimited"
                        }
                        Text { text: "Max single file size (MiB)"; color: theme.text; font.pixelSize: 13 }
                        InputField {
                            id: maxFileField
                            Layout.fillWidth: true
                            validator: IntValidator { bottom: 0; top: 100000000 }
                            placeholderText: "0 = unlimited"
                        }
                    }
                    Item { height: 6 }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                AppButton { text: "Cancel"; onClicked: dlg.reject() }
                AppButton { id: saveBtn; text: "Save"; accent: true; onClicked: { apply(); dlg.accept() } }
            }
        }
    }

    function apply() {
        var modes = ["system", "light", "dark"]
        controller.saveSettings({
            "theme": modes[themeCombo.currentIndex],
            "compact": compactCheck.checked,
            "defaultOverwrite": owCombo.currentIndex,
            "preserveAttrs": preserveCheck.checked,
            "noSymlinks": noSymCheck.checked,
            "maxEntries": Number(maxEntriesField.text) || 0,
            "maxTotalMb": Number(maxTotalField.text) || 0,
            "maxFileMb": Number(maxFileField.text) || 0
        })
    }

    onOpened: {
        var idx = themeCombo.model.indexOf(controller.themeMode)
        if (idx >= 0) themeCombo.currentIndex = idx
        compactCheck.checked = controller.compactMode
        owCombo.currentIndex = controller.defaultOverwrite
        preserveCheck.checked = controller.defaultPreserve
        noSymCheck.checked = controller.defaultNoSymlinks
        maxEntriesField.text = controller.maxEntries > 0 ? String(controller.maxEntries) : ""
        maxTotalField.text = controller.maxTotalMb > 0 ? String(controller.maxTotalMb) : ""
        maxFileField.text = controller.maxFileMb > 0 ? String(controller.maxFileMb) : ""
    }
}
