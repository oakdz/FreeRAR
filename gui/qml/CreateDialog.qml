import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import "components"

Dialog {
    id: dlg
        title: "Create Archive"
    modal: true
    popupType: Popup.Window
    width: 680
    padding: 0
    closePolicy: Popup.CloseOnEscape

    property var inputList: []          // array of paths (strings)
    property int selectedIndex: -1
    property string archivePath: ""
    property string excludeText: ""
    property string password: ""
    property string confirmPassword: ""
    property string errorText: ""
    property bool singleFileFormat: {
        var f = controller.formats[formatCombo.currentIndex]
        return f ? f.singleFile : false
    }
    property bool encryptAvailable: {
        var f = controller.formats[formatCombo.currentIndex]
        return f ? f.encrypt : false
    }
    property string currentExtension: {
        var f = controller.formats[formatCombo.currentIndex]
        return f ? f.extension : ".7z"
    }

    function urlToPath(u) {
        var s = u.toString()
        if (s.indexOf("file://") === 0) s = decodeURIComponent(s.substring(7))
        if (/^\/[A-Za-z]:/.test(s)) s = s.substring(1)
        return s
    }

    function addInputs(urls) {
        var arr = inputList.slice()
        for (var i = 0; i < urls.length; ++i) {
            var p = urlToPath(urls[i])
            if (p && arr.indexOf(p) < 0) arr.push(p)
        }
        inputList = arr
        selectedIndex = -1
    }

    function removeSelected() {
        if (selectedIndex < 0 || selectedIndex >= inputList.length) return
        var arr = inputList.slice()
        arr.splice(selectedIndex, 1)
        inputList = arr
        selectedIndex = -1
    }

    function clearInputs() {
        inputList = []
        selectedIndex = -1
    }

    function applyFormatChange() {
        if (archivePath.length > 0) {
            archivePath = controller.replaceArchiveExtension(archivePath, currentExtension)
        }
    }

    function levelWord(v) {
        if (v === 0) return "Store only"
        if (v === 1) return "Fastest"
        if (v <= 3) return "Fast"
        if (v <= 5) return "Normal"
        if (v <= 7) return "Better"
        return "Maximum"
    }

    function submit() {
        errorText = ""
        var path = archivePath.trim()
        if (path.length === 0) { errorText = "Choose a file name for the new archive."; return }
        if (inputList.length === 0) { errorText = "Add at least one file or folder to archive."; return }
        if (singleFileFormat) {
            if (inputList.length !== 1) { errorText = "This single-file compression format accepts exactly one file."; return }
        }
        var usePassword = encryptAvailable && password.length > 0
        if (usePassword && password !== confirmPassword) { errorText = "Passwords do not match."; return }
        var file = path.substring(path.lastIndexOf("/") + 1)
        if (file.indexOf(".") < 0) path += currentExtension
        var fmt = controller.formats[formatCombo.currentIndex]
        controller.createArchive(path, fmt.id, levelSlider.value, inputList, excludeText, followCheck.checked,
                                 usePassword ? password : "", cryptoCombo.currentIndex === 1)
        dlg.accept()
    }

    background: Rectangle {
        color: theme.dialogBg
        radius: 0
        border.width: 1
        border.color: theme.panelBorder
    }

    contentItem: Item {
        implicitWidth: 680
        implicitHeight: inner.implicitHeight + 36
        ColumnLayout {
            id: inner
            anchors.fill: parent
            anchors.margins: 18
    
            Text { text: "Create Archive"; color: theme.text; font.pixelSize: 18; font.weight: Font.Bold }
    
            GridLayout {
                columns: 3
                columnSpacing: 10
                rowSpacing: 8
                Layout.fillWidth: true
    
                Text { text: "Archive file"; color: theme.muted; font.pixelSize: 12 }
                InputField {
                    Layout.fillWidth: true
                    text: dlg.archivePath
                    placeholderText: "Where to save the new archive…"
                    onTextEdited: dlg.archivePath = text
                }
                AppButton { text: "Browse…"; onClicked: dlg.openSavePicker() }
    
                Text { text: "Format"; color: theme.muted; font.pixelSize: 12 }
                Combo {
                    id: formatCombo
                    Layout.fillWidth: true
                    model: controller.formats
                    textRole: "description"
                    onCurrentIndexChanged: dlg.applyFormatChange()
                }
                Text { text: dlg.currentExtension; color: theme.muted; font.pixelSize: 12 }
    
                Text { text: "Compression"; color: theme.muted; font.pixelSize: 12 }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 10
                    Slider {
                        id: levelSlider
                        Layout.fillWidth: true
                        from: 0
                        to: 9
                        stepSize: 1
                        value: 5
                    }
                    Text {
                        text: levelSlider.value + " — " + dlg.levelWord(levelSlider.value)
                        color: theme.text
                        font.pixelSize: 12
                        Layout.preferredWidth: 110
                    }
                }
                Item {}
    
                Text { text: "Exclude"; color: theme.muted; font.pixelSize: 12 }
                InputField {
                    Layout.columnSpan: 2
                    Layout.fillWidth: true
                    text: dlg.excludeText
                    placeholderText: "Patterns to skip, comma separated (e.g. *.tmp, .git, node_modules)"
                    onTextEdited: dlg.excludeText = text
                }
    
                Text { text: ""; color: theme.muted; font.pixelSize: 12 }
                RoundCheck {
                    id: followCheck
                    Layout.columnSpan: 2
                    text: "Follow symlinks (archive the files they point to)"
                }
            }
    
            Text {
                visible: dlg.singleFileFormat
                text: "Single-file compression: add exactly one file (use tar.gz / tar.xz / tar.zst / tar.lz4 for archives)."
                color: theme.muted
                font.pixelSize: 11
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
    
            // ---- Encryption ----
            Rectangle {
                Layout.fillWidth: true
                radius: 0
                color: theme.inputBg
                border.width: 1
                border.color: theme.panelBorder
                implicitHeight: encCol.implicitHeight + 20
                ColumnLayout {
                    id: encCol
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: 10
                    spacing: 6
                    RowLayout {
                        spacing: 8
                        Text { text: "Password protection"; color: theme.text; font.pixelSize: 13; font.weight: Font.DemiBold }
                        Text {
                            text: dlg.encryptAvailable ? "AES-256 or ZipCrypto — for ZIP and JAR archives" : "Available for ZIP and JAR archives only"
                            color: theme.muted
                            font.pixelSize: 11
                        }
                    }
                    GridLayout {
                        columns: 2
                        columnSpacing: 10
                        rowSpacing: 6
                        Layout.fillWidth: true
                        enabled: dlg.encryptAvailable
                        Text { text: "Password"; color: theme.muted; font.pixelSize: 12 }
                        InputField {
                            Layout.fillWidth: true
                            enabled: dlg.encryptAvailable
                            echoMode: TextInput.Password
                            text: dlg.password
                            placeholderText: "Leave empty for an unencrypted archive"
                            onTextEdited: dlg.password = text
                        }
                        Text { text: "Confirm"; color: theme.muted; font.pixelSize: 12 }
                        InputField {
                            Layout.fillWidth: true
                            enabled: dlg.encryptAvailable
                            echoMode: TextInput.Password
                            text: dlg.confirmPassword
                            placeholderText: "Repeat the password"
                            onTextEdited: dlg.confirmPassword = text
                        }
                        Text { text: "Method"; color: theme.muted; font.pixelSize: 12 }
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 10
                            Combo {
                                id: cryptoCombo
                                Layout.fillWidth: true
                                enabled: dlg.encryptAvailable
                                model: ["AES-256 (strong, recommended)", "ZipCrypto (legacy, weak)"]
                            }
                            Text {
                                text: dlg.password.length > 0 ? "Strength: " + controller.passwordStrength(dlg.password) : ""
                                color: dlg.password.length > 0 && controller.passwordStrength(dlg.password) === "Weak" ? theme.danger : theme.muted
                                font.pixelSize: 11
                            }
                        }
                    }
                    Text {
                        visible: dlg.encryptAvailable && !dlg.singleFileFormat
                        text: "File names are visible in ZIP headers; entry contents are encrypted."
                        color: theme.muted
                        font.pixelSize: 10
                    }
                }
            }
    
            // ---- Items ----
            Text { text: "Items to archive (" + dlg.inputList.length + ")"; color: theme.muted; font.pixelSize: 12 }
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 132
                radius: 0
                color: theme.inputBg
                border.width: 1
                border.color: theme.panelBorder
                ListView {
                    id: itemsView
                    anchors.fill: parent
                    anchors.margins: 4
                    clip: true
                    model: dlg.inputList
                    delegate: Rectangle {
                        width: itemsView.width
                        height: theme.compact ? 20 : 22
                        radius: 0
                        color: dlg.selectedIndex === index ? theme.selection : "transparent"
                        Text {
                            anchors.fill: parent
                            anchors.leftMargin: 6
                            anchors.rightMargin: 6
                            text: modelData
                            color: dlg.selectedIndex === index ? theme.selectionText : theme.text
                            font.pixelSize: 12
                            verticalAlignment: Text.AlignVCenter
                            elide: Text.ElideMiddle
                        }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: dlg.selectedIndex = index
                            onDoubleClicked: dlg.selectedIndex = index
                        }
                    }
                    Text {
                        anchors.centerIn: parent
                        visible: dlg.inputList.length === 0
                        text: "No files or folders added yet"
                        color: theme.muted
                        font.pixelSize: 12
                    }
                }
            }
            RowLayout {
                spacing: 8
                Layout.fillWidth: true
                AppButton { text: "Add Files…"; onClicked: pickerFiles.pick(dlg.inputList.length > 0 ? dlg.inputList[dlg.inputList.length - 1] : controller.homePath(), "") }
                AppButton { text: "Add Folder…"; onClicked: pickerFolder.pick(dlg.inputList.length > 0 ? dlg.inputList[dlg.inputList.length - 1] : controller.homePath(), "") }
                Item { Layout.fillWidth: true }
                AppButton { text: "Remove"; enabled: dlg.selectedIndex >= 0; onClicked: dlg.removeSelected() }
                AppButton { text: "Clear"; enabled: dlg.inputList.length > 0; onClicked: dlg.clearInputs() }
            }
    
            Text {
                visible: dlg.errorText.length > 0
                text: dlg.errorText
                color: theme.danger
                font.pixelSize: 12
                font.weight: Font.DemiBold
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
    
            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                AppButton { text: "Cancel"; onClicked: dlg.reject() }
                AppButton { text: "Create Archive"; accent: true; onClicked: dlg.submit() }
            }
        }
    }

    function openSavePicker() {
        var suggested = dlg.archivePath.length > 0 ? dlg.fileNameOf(dlg.archivePath)
                                                   : (dlg.inputList.length > 0 ? dlg.fileNameOf(dlg.inputList[0]) + dlg.currentExtension : "archive" + dlg.currentExtension)
        var dir = dlg.archivePath.length > 0 ? controller.parentPath(dlg.archivePath) : controller.homePath()
        pickerSave.pick(dir, suggested)
    }

    function fileNameOf(path) {
        var s = String(path)
        var i = s.lastIndexOf("/")
        return i >= 0 ? s.substring(i + 1) : s
    }

    FileBrowserDialog {
        id: pickerSave
        mode: "saveFile"
        heading: "Save Archive As"
        onPathAccepted: function(path) {
            dlg.archivePath = controller.replaceArchiveExtension(path, dlg.currentExtension)
            if (controller.parentPath(dlg.archivePath).length > 0 && dlg.archivePath.length > 0) dlg.errorText = ""
        }
    }

    FileBrowserDialog {
        id: pickerFiles
        mode: "openFiles"
        heading: "Add Files"
        onPathsAccepted: function(paths) { dlg.addInputs(paths) }
    }

    FileBrowserDialog {
        id: pickerFolder
        mode: "chooseFolder"
        heading: "Add Folder"
        onPathAccepted: function(path) { dlg.addInputs([path]) }
    }

    onOpened: {
        errorText = ""
        if (archivePath.length === 0 && inputList.length > 0) {
            var first = inputList[0]
            var slash = first.lastIndexOf("/")
            var dir = slash >= 0 ? first.substring(0, slash) : ""
            var base = slash >= 0 ? first.substring(slash + 1) : first
            if (base.length > 0) archivePath = dir + "/" + base + dlg.currentExtension
        }
    }
}
