import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "components"

Dialog {
    id: dlg
        title: "Password Required"
    modal: true
    popupType: Popup.Window
    width: 430
    padding: 0
    closePolicy: Popup.CloseOnEscape
    property string purpose: ""
    property string detail: ""
    property bool wrong: false
    signal acceptedPassword(string password)

    background: Rectangle {
        color: theme.dialogBg
        radius: 0
        border.width: 1
        border.color: theme.panelBorder
    }

    contentItem: Item {
        implicitWidth: 430
        implicitHeight: inner.implicitHeight + 36
        ColumnLayout {
            id: inner
            anchors.fill: parent
            anchors.margins: 18
            Text {
                text: dlg.purpose === "preview" ? "Preview password" : "Archive password"
                color: theme.text
                font.pixelSize: 17
                font.weight: Font.Bold
            }
            Text {
                visible: dlg.purpose === "preview" && dlg.detail.length > 0
                text: dlg.detail
                color: theme.muted
                font.pixelSize: 12
                elide: Text.ElideMiddle
                Layout.fillWidth: true
            }
            Text {
                text: "This ZIP/JAR archive contains encrypted entries. Enter its password (AES or ZipCrypto are supported)."
                color: theme.muted
                font.pixelSize: 12
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
            Text {
                visible: dlg.wrong
                text: "Wrong password — please try again."
                color: theme.danger
                font.pixelSize: 12
                font.weight: Font.DemiBold
            }
            InputField {
                id: pw
                Layout.fillWidth: true
                echoMode: TextInput.Password
                placeholderText: "Password"
                onAccepted: okBtn.clicked()
            }
            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                AppButton { text: "Cancel"; onClicked: dlg.reject() }
                AppButton {
                    id: okBtn
                    text: "Unlock"
                    accent: true
                    onClicked: {
                        var p = pw.text
                        dlg.accept()
                        dlg.acceptedPassword(p)
                    }
                }
            }
        }
    }

    function openFor(purpose, detail, wrong) {
        dlg.purpose = purpose
        dlg.detail = detail
        dlg.wrong = wrong
        pw.text = ""
        dlg.open()
        pw.forceActiveFocus()
    }
}
