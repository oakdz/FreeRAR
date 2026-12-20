import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "components"

ApplicationWindow {
    id: win
    visible: true
    width: 1120
    height: 720
    minimumWidth: 820
    minimumHeight: 520
    title: controller.title
    color: theme.bg

    palette.window: theme.bg
    palette.windowText: theme.text
    palette.base: theme.inputBg
    palette.text: theme.text
    palette.button: theme.buttonBg
    palette.buttonText: theme.text
    palette.highlight: theme.accent
    palette.highlightedText: "#ffffff"
    palette.placeholderText: theme.muted
    palette.mid: theme.panelBorder
    palette.midlight: theme.panelBorder
    palette.dark: theme.panelBorder
    palette.light: "#ffffff"

    property string sessionPassword: ""
    property string pendingAuthAction: ""
    property var pendingAddPaths: []
    property var pendingDeletePatterns: []

    function urlToPath(u) {
        var s = u.toString()
        if (s.indexOf("file://") === 0) s = decodeURIComponent(s.substring(7))
        if (/^\/[A-Za-z]:/.test(s)) s = s.substring(1)
        return s
    }

    function openCreateDialog() {
        createDialog.archivePath = ""
        createDialog.inputList = []
        createDialog.excludeText = ""
        createDialog.password = ""
        createDialog.confirmPassword = ""
        createDialog.errorText = ""
        createDialog.selectedIndex = -1
        centerDialog(createDialog)
        createDialog.open()
    }

    function openExtractDialog() {
        if (!controller.hasArchive) return
        extractDialog.destination = controller.defaultDestination("")
        extractDialog.selectedName = controller.hasSelection ? controller.selectedPath : ""
        extractDialog.sessionPassword = win.sessionPassword
        centerDialog(extractDialog)
        extractDialog.open()
    }

    function openArchivePicker() {
        openFileDialog.pick("", "")
    }

    function closeArchivePicker() {
        openFileDialog.close()
    }

    function centerDialog(d) {
        if (!d) return
        d.x = Math.max(0, Math.round((win.width - d.width) / 2))
        d.y = Math.max(0, Math.round((win.height - d.height) / 2))
    }

    function openSettingsDialog() {
        centerDialog(settingsDialog)
        settingsDialog.open()
    }

    function openMenuForTest() {
        rowMenu.popup(120, 130)
    }

    function closeMenuForTest() {
        rowMenu.close()
    }

    function openInfoDialog() {
        if (!controller.hasArchive) return
        var info = controller.archiveInfo
        var body = "Archive: " + (info.name || "") + "\n"
            + "Format: " + (info.format || "") + "\n"
            + "Entries: " + String(info.entries !== undefined ? info.entries : 0)
            + " (" + String(info.files || 0) + " files, " + String(info.folders || 0) + " folders, "
            + String(info.symlinks || 0) + " symlinks)\n"
            + "Uncompressed: " + (info.uncompressed || "-") + "\n"
            + "Compressed: " + (info.compressed || "-") + "\n"
            + "Ratio: " + (info.ratio || "-") + "\n"
            + "Encrypted entries: " + String(info.encrypted || 0)
        if (controller.selectedPath.length > 0) body += "\n\nSelected: " + controller.selectedPath
        messageDialog.showMessage("info", "Archive Information", body)
    }

    function openAboutDialog() {
        messageDialog.showMessage("info", "About FreeRAR",
            "FreeRAR 0.1.0\n\nOpen-source archive manager.\n"
            + "Rust engine (libarchive + native ZIP AES/ZipCrypto), frar CLI and Qt 6 / QML desktop.\n\n"
            + "Licensed under the GNU GPL v3.0 or later.")
    }

    function runTest() {
        if (!controller.hasArchive) return
        if (controller.encryptedCount > 0 && win.sessionPassword.length === 0) {
            centerDialog(passwordDialog)
            passwordDialog.openFor("test", "", false)
        } else {
            controller.testArchive(win.sessionPassword)
        }
    }

    function closeCurrentArchive() {
        controller.closeArchive()
        win.sessionPassword = ""
        win.pendingAuthAction = ""
        win.pendingAddPaths = []
        win.pendingDeletePatterns = []
    }

    function baseNameOf(path) {
        var s = String(path)
        while (s.endsWith("/")) s = s.substring(0, s.length - 1)
        var i = s.lastIndexOf("/")
        return i >= 0 ? s.substring(i + 1) : s
    }

    function sortArrow(col) {
        if (controller.sortColumn !== col) return ""
        return controller.sortAscending ? " \u25B2" : " \u25BC"
    }

    function extractFolderName() {
        var p = controller.defaultDestination("")
        var parts = String(p).split("/")
        return parts[parts.length - 1] || controller.archiveName
    }

    function executePending(action) {
        if (action === "add") {
            if (win.pendingAddPaths.length > 0) controller.addToArchive(win.pendingAddPaths, win.sessionPassword)
            else addPicker.pick(controller.parentPath(controller.archivePath), "")
        } else if (action === "delete") {
            if (win.pendingDeletePatterns.length > 0) controller.deleteFromArchive(win.pendingDeletePatterns, win.sessionPassword)
            else askDeleteSelected()
        } else if (action === "extractHere") {
            controller.extractHere(win.sessionPassword)
        } else if (action === "extractToFolder") {
            controller.extractToFolder(win.sessionPassword)
        } else if (action === "preview") {
            if (controller.selectedPath.length > 0) controller.requestPreview(controller.selectedPath, win.sessionPassword)
        }
    }

    function runWithPassword(action) {
        if (!controller.hasArchive || controller.busy) return
        win.pendingAuthAction = action
        if (controller.encryptedCount > 0 && win.sessionPassword.length === 0) {
            centerDialog(passwordDialog)
            passwordDialog.openFor("unlock", "", false)
            return
        }
        executePending(action)
    }

    function askDeleteSelected() {
        if (controller.selectedPath.length === 0) return
        confirmDelete.body = "Delete \"" + controller.selectedPath + "\" from " + controller.archiveName + "?\n\nThe archive will be rewritten. This cannot be undone."
        centerDialog(confirmDelete)
        confirmDelete.open()
    }

    function extractSelectedAs() {
        if (controller.selectedPath.length === 0) return
        extractAsPicker.pick("", baseNameOf(controller.selectedPath))
    }

    // Keyboard shortcuts
    Shortcut { sequence: "Ctrl+N"; onActivated: openCreateDialog() }
    Shortcut { sequence: "Ctrl+O"; onActivated: openArchivePicker() }
    Shortcut { sequence: "Ctrl+E"; onActivated: openExtractDialog() }
    Shortcut { sequence: "Ctrl+T"; onActivated: runTest() }
    Shortcut { sequence: "Ctrl+W"; onActivated: closeCurrentArchive() }
    Shortcut { sequence: "Ctrl+Q"; onActivated: Qt.quit() }
    Shortcut { sequence: "Ctrl+,"; onActivated: openSettingsDialog() }
    Shortcut { sequence: "Ctrl+P"; onActivated: openSettingsDialog() }
    Shortcut { sequence: "Ctrl+F"; onActivated: searchField.forceActiveFocus() }

    // ---- Menu bar ----------------------------------------------------------
    MenuBar {
        id: menuBar
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        height: 26
        background: Rectangle { color: theme.toolbarBg }
        palette.mid: theme.dark ? "#3D5A80" : "#B8D4F0"
        palette.dark: theme.panelBorder
        palette.button: theme.toolbarBg
        palette.buttonText: theme.text
        font.pixelSize: 12

        AppMenu {
            id: fileMenu
            title: "File"
            MenuItem { text: "New Archive…"; onTriggered: openCreateDialog() }
            MenuItem { text: "Open Archive…"; onTriggered: openArchivePicker() }
            MenuItem {
                text: "Open Recent"
                enabled: controller.recent.length > 0
                AppMenu {
                    Repeater {
                        model: controller.recent
                        MenuItem {
                            text: modelData.name + "   —   " + modelData.dir
                            onTriggered: { win.sessionPassword = ""; controller.openArchive(modelData.path) }
                        }
                    }
                }
            }
            MenuSeparator {}
            MenuItem { text: "Close Archive"; enabled: controller.hasArchive && !controller.busy; onTriggered: closeCurrentArchive() }
            MenuSeparator {}
            MenuItem { text: "Quit"; onTriggered: Qt.quit() }
        }
        AppMenu {
            title: "Archive"
            MenuItem { text: "Extract…"; enabled: controller.hasArchive && !controller.busy; onTriggered: openExtractDialog() }
            MenuItem { text: "Extract Here"; enabled: controller.hasArchive && !controller.busy; onTriggered: runWithPassword("extractHere") }
            MenuItem { text: "Extract to \"" + extractFolderName() + "\\\""; enabled: controller.hasArchive && !controller.busy; onTriggered: runWithPassword("extractToFolder") }
            MenuItem { text: "Test"; enabled: controller.hasArchive && !controller.busy; onTriggered: runTest() }
            MenuSeparator {}
            MenuItem { text: "Add Files…"; enabled: controller.hasArchive && !controller.busy; onTriggered: runWithPassword("add") }
            MenuItem { text: "Delete Selected"; enabled: controller.hasArchive && controller.hasSelection && !controller.busy; onTriggered: runWithPassword("delete") }
            MenuSeparator {}
            MenuItem { text: "Archive Information…"; enabled: controller.hasArchive; onTriggered: openInfoDialog() }
            MenuItem { text: "Checksum (SHA-256)…"; enabled: controller.hasArchive && !controller.busy; onTriggered: controller.checksumArchive() }
        }
        AppMenu {
            title: "View"
            MenuItem { text: "Refresh"; enabled: controller.hasArchive && !controller.busy; onTriggered: controller.navigate(controller.currentDir) }
            MenuItem { text: "Clear Search"; enabled: controller.searchText.length > 0; onTriggered: controller.setSearchText("") }
            MenuSeparator {}
            MenuItem { text: "Light Theme"; checkable: true; checked: !theme.dark && controller.themeMode === "light"; onTriggered: controller.saveSettings({"theme": "light"}) }
            MenuItem { text: "Dark Theme"; checkable: true; checked: theme.dark && controller.themeMode === "dark"; onTriggered: controller.saveSettings({"theme": "dark"}) }
            MenuItem { text: "System Theme"; checkable: true; checked: controller.themeMode === "system"; onTriggered: controller.saveSettings({"theme": "system"}) }
            MenuSeparator {}
            MenuItem { text: "Compact Rows"; checkable: true; checked: controller.compactMode; onTriggered: controller.saveSettings({"compact": !controller.compactMode}) }
        }
        AppMenu {
            title: "Tools"
            MenuItem { text: "Settings…"; onTriggered: openSettingsDialog() }
        }
        AppMenu {
            title: "Help"
            MenuItem { text: "About FreeRAR"; onTriggered: openAboutDialog() }
        }
    }

    // ---- Main layout -------------------------------------------------------
    ColumnLayout {
        anchors.fill: parent
        anchors.topMargin: menuBar.height
        spacing: 0

        // Toolbar
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 32
            color: theme.toolbarBg
            Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: theme.panelBorder }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 6
                anchors.rightMargin: 6
                spacing: 3

                AppButton { text: "New"; enabled: !controller.busy; onClicked: openCreateDialog() }
                AppButton { text: "Open"; enabled: !controller.busy; onClicked: openArchivePicker() }
                AppButton { text: "Add"; enabled: controller.hasArchive && !controller.busy; onClicked: runWithPassword("add") }
                AppButton { text: "Extract"; enabled: controller.hasArchive && !controller.busy; onClicked: openExtractDialog() }
                AppButton { text: "Test"; enabled: controller.hasArchive && !controller.busy; onClicked: runTest() }
                AppButton { text: "Delete"; enabled: controller.hasArchive && controller.hasSelection && !controller.busy; onClicked: runWithPassword("delete") }
                AppButton { text: "Info"; enabled: controller.hasArchive && !controller.busy; onClicked: openInfoDialog() }
                Rectangle { width: 1; height: 18; color: theme.panelBorder; Layout.leftMargin: 3; Layout.rightMargin: 3 }
                AppButton { text: "Settings"; enabled: !controller.busy; onClicked: openSettingsDialog() }
                Item { Layout.fillWidth: true }
                AppButton { text: theme.dark ? "Light" : "Dark"; onClicked: controller.saveSettings({"theme": theme.dark ? "light" : "dark"}) }
            }
        }

        // Address / navigation bar
        Rectangle {
            visible: controller.hasArchive
            Layout.fillWidth: true
            Layout.preferredHeight: 32
            color: theme.bg
            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 8
                anchors.rightMargin: 8
                anchors.topMargin: 3
                anchors.bottomMargin: 3
                spacing: 4
                AppButton {
                    text: "\u2191 Up"
                    enabled: controller.hasArchive && controller.currentDir.length > 0 && !controller.busy
                    onClicked: controller.goUp()
                }
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 24
                    radius: 0
                    color: theme.inputBg
                    border.width: 1
                    border.color: theme.panelBorder
                    clip: true
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 4
                        anchors.rightMargin: 4
                        spacing: 2
                        Repeater {
                            model: controller.hasArchive ? controller.breadcrumb : []
                            RowLayout {
                                spacing: 0
                                AppButton {
                                    text: modelData.name
                                    accent: index === controller.breadcrumb.length - 1 && controller.searchText.length === 0
                                    implicitHeight: 20
                                    padding: 2
                                    font.pixelSize: 11
                                    onClicked: controller.navigate(modelData.path)
                                }
                                Text {
                                    visible: index < controller.breadcrumb.length - 1
                                    text: "\u203A"
                                    color: theme.muted
                                    font.pixelSize: 13
                                    Layout.leftMargin: 1
                                    Layout.rightMargin: 1
                                }
                            }
                        }
                        Item { Layout.fillWidth: true }
                    }
                }
                InputField {
                    id: searchField
                    Layout.preferredWidth: 200
                    Layout.preferredHeight: 24
                    placeholderText: "Search archive…"
                    text: controller.searchText
                    onTextEdited: controller.setSearchText(text)
                    Keys.onEscapePressed: controller.setSearchText("")
                }
            }
        }

        // Content area
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            // Welcome state
            Rectangle {
                visible: !controller.hasArchive
                anchors.fill: parent
                anchors.margins: 10
                radius: 0
                color: theme.panel
                border.width: 1
                border.color: theme.panelBorder

                ColumnLayout {
                    anchors.centerIn: parent
                    spacing: 10
                    width: Math.min(parent.width - 60, 540)
                    Text {
                        Layout.alignment: Qt.AlignHCenter
                        text: "FreeRAR"
                        color: theme.text
                        font.pixelSize: 30
                        font.weight: Font.Black
                    }
                    Text {
                        Layout.alignment: Qt.AlignHCenter
                        text: "No archive is open"
                        color: theme.text
                        font.pixelSize: 15
                        font.weight: Font.DemiBold
                    }
                    Text {
                        Layout.alignment: Qt.AlignHCenter
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.WordWrap
                        text: "Open an archive to browse its contents, preview files and extract them. Drop an archive on the window or create a new one."
                        color: theme.muted
                        font.pixelSize: 12
                    }
                    RowLayout {
                        Layout.alignment: Qt.AlignHCenter
                        spacing: 8
                        AppButton { text: "Open Archive…"; accent: true; implicitHeight: 34; onClicked: openArchivePicker() }
                        AppButton { text: "New Archive…"; implicitHeight: 34; onClicked: openCreateDialog() }
                    }
                    Text {
                        Layout.alignment: Qt.AlignHCenter
                        Layout.topMargin: 6
                        text: "ZIP · JAR · 7z · TAR / tar.gz / xz / bz2 / zst / lz4 · CPIO · AR · ISO · XAR · RAR (read)"
                        color: theme.muted
                        font.pixelSize: 11
                        wrapMode: Text.WordWrap
                        horizontalAlignment: Text.AlignHCenter
                        Layout.fillWidth: true
                    }
                    Rectangle {
                        visible: controller.recent.length > 0
                        Layout.alignment: Qt.AlignHCenter
                        Layout.topMargin: 10
                        width: 380
                        height: recentList.contentHeight + 42
                        radius: 0
                        color: theme.filePaneBg
                        border.width: 1
                        border.color: theme.panelBorder
                        Text {
                            x: 12; y: 8
                            text: "RECENT ARCHIVES"
                            color: theme.muted
                            font.pixelSize: 10
                            font.letterSpacing: 1.1
                            font.weight: Font.Bold
                        }
                        ListView {
                            id: recentList
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.bottom: parent.bottom
                            anchors.leftMargin: 6
                            anchors.rightMargin: 6
                            anchors.topMargin: 30
                            anchors.bottomMargin: 6
                            clip: true
                            spacing: 1
                            model: controller.recent.slice(0, 4)
                            delegate: Rectangle {
                                width: recentList.width
                                height: 28
                                radius: 0
                                color: "transparent"
                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: 8
                                    anchors.rightMargin: 8
                                    spacing: 6
                                    Text { text: modelData.name; color: theme.text; font.pixelSize: 12; font.weight: Font.DemiBold; elide: Text.ElideMiddle; Layout.fillWidth: true }
                                    Text { text: modelData.dir; color: theme.muted; font.pixelSize: 11; elide: Text.ElideLeft; Layout.preferredWidth: 170; horizontalAlignment: Text.AlignRight }
                                }
                                MouseArea {
                                    id: recentMouse
                                    anchors.fill: parent
                                    onClicked: { win.sessionPassword = ""; controller.openArchive(modelData.path) }
                                }
                            }
                        }
                    }
                }
            }

            // Archive table (classic file manager layout)
            Rectangle {
                visible: controller.hasArchive
                anchors.fill: parent
                anchors.margins: 8
                radius: 0
                color: theme.filePaneBg
                border.width: 1
                border.color: theme.panelBorder
                clip: true

                ColumnLayout {
                    anchors.fill: parent
                    spacing: 0

                    // Table header
                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 24
                        color: theme.headerBg
                        Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: theme.panelBorder }
                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 8
                            anchors.rightMargin: 14
                            spacing: 8
                            MouseArea {
                                Layout.fillWidth: true
                                Layout.fillHeight: true
                                onClicked: controller.sortEntries(0)
                                Text { anchors.verticalCenter: parent.verticalCenter; text: "Name" + win.sortArrow(0); color: theme.text; font.pixelSize: 11 }
                            }
                            MouseArea {
                                Layout.preferredWidth: 90
                                Layout.fillHeight: true
                                onClicked: controller.sortEntries(1)
                                Text { anchors.fill: parent; horizontalAlignment: Text.AlignRight; verticalAlignment: Text.AlignVCenter; text: "Size" + win.sortArrow(1); color: theme.text; font.pixelSize: 11 }
                            }
                            MouseArea {
                                Layout.preferredWidth: 130
                                Layout.fillHeight: true
                                onClicked: controller.sortEntries(2)
                                Text { anchors.fill: parent; verticalAlignment: Text.AlignVCenter; text: "Type" + win.sortArrow(2); color: theme.text; font.pixelSize: 11 }
                            }
                            MouseArea {
                                Layout.preferredWidth: 140
                                Layout.fillHeight: true
                                onClicked: controller.sortEntries(3)
                                Text { anchors.fill: parent; verticalAlignment: Text.AlignVCenter; text: "Modified" + win.sortArrow(3); color: theme.text; font.pixelSize: 11 }
                            }
                            MouseArea {
                                Layout.preferredWidth: 100
                                Layout.fillHeight: true
                                onClicked: controller.sortEntries(4)
                                Text { anchors.fill: parent; verticalAlignment: Text.AlignVCenter; text: "Mode" + win.sortArrow(4); color: theme.text; font.pixelSize: 11 }
                            }
                        }
                    }

                    // Rows
                    ListView {
                        id: entriesView
                        visible: count > 0
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        model: controller.entriesModel
                        boundsBehavior: Flickable.StopAtBounds
                        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
                        delegate: Rectangle {
                            id: row
                            readonly property bool sel: controller.selectedPath === model.path
                            width: entriesView.width
                            height: theme.rowHeight
                            radius: 0
                            color: sel ? theme.selection : (index % 2 === 1 ? theme.altRow : theme.filePaneBg)
                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 8
                                anchors.rightMargin: 14
                                spacing: 8
                                Text {
                                    Layout.fillWidth: true
                                    text: model.name
                                    color: row.sel ? theme.selectionText : theme.text
                                    font.pixelSize: theme.compact ? 11 : 12
                                    elide: Text.ElideMiddle
                                }
                                Text {
                                    Layout.preferredWidth: 90
                                    text: model.sizeText
                                    color: row.sel ? theme.selectionText : theme.text
                                    font.pixelSize: theme.compact ? 11 : 12
                                    horizontalAlignment: Text.AlignRight
                                }
                                Text {
                                    Layout.preferredWidth: 130
                                    text: model.typeText
                                    color: row.sel ? theme.selectionText : theme.text
                                    font.pixelSize: theme.compact ? 11 : 12
                                    elide: Text.ElideRight
                                }
                                Text {
                                    Layout.preferredWidth: 140
                                    text: model.modified
                                    color: row.sel ? theme.selectionText : theme.text
                                    font.pixelSize: theme.compact ? 11 : 12
                                }
                                Text {
                                    Layout.preferredWidth: 100
                                    text: model.modeText
                                    color: row.sel ? theme.selectionText : theme.text
                                    font.pixelSize: 11
                                    font.family: "monospace"
                                }
                            }
                            MouseArea {
                                id: rowMouse
                                anchors.fill: parent
                                acceptedButtons: Qt.LeftButton | Qt.RightButton
                                onClicked: function(mouse) {
                                    controller.selectEntry(model.path)
                                    if (mouse.button === Qt.RightButton) rowMenu.popup()
                                }
                                onDoubleClicked: {
                                    if (model.isDir) controller.navigate(model.path)
                                    else controller.requestPreview(model.path, win.sessionPassword)
                                }
                            }
                        }
                    }

                    // Empty folder / no results
                    Item {
                        visible: entriesView.count === 0
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        Text {
                            anchors.centerIn: parent
                            text: controller.searchText.length > 0 ? "No entries match your search" : "This folder is empty"
                            color: theme.muted
                            font.pixelSize: 13
                        }
                    }
                }
            }
        }

        // Status bar
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 24
            color: theme.toolbarBg
            Rectangle { anchors.top: parent.top; width: parent.width; height: 1; color: theme.panelBorder }
            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 10
                anchors.rightMargin: 10
                spacing: 10
                Text {
                    Layout.fillWidth: true
                    text: controller.hasArchive ? (controller.selectedPath.length > 0 ? controller.selectedPath : controller.summary)
                                                : "Ready — no archive open"
                    color: theme.muted
                    font.pixelSize: 12
                    elide: Text.ElideMiddle
                }
                Text {
                    visible: controller.busy
                    text: controller.busyTitle
                    color: theme.text
                    font.pixelSize: 12
                    font.weight: Font.DemiBold
                }
                ProgressBar {
                    id: busyBar
                    visible: controller.busy
                    Layout.preferredWidth: 150
                    implicitHeight: 12
                    from: 0
                    to: 1
                    value: controller.progress
                    background: Rectangle { radius: 0; color: theme.panelBorder }
                    contentItem: Item {
                        Rectangle {
                            width: busyBar.visualPosition * parent.width
                            height: parent.height
                            radius: 0
                            color: theme.accent
                        }
                    }
                }
                Text {
                    visible: controller.busy
                    Layout.maximumWidth: 240
                    text: Math.round(controller.progress * 100) + "%  " + controller.progressText
                    color: theme.muted
                    font.pixelSize: 11
                    elide: Text.ElideMiddle
                }
                AppButton {
                    visible: controller.busy
                    text: "Cancel"
                    implicitHeight: 22
                    padding: 3
                    font.pixelSize: 11
                    onClicked: controller.cancel()
                }
                Text {
                    visible: !controller.busy && controller.hasArchive
                    text: "Compressed: " + String(controller.archiveInfo.compressed || "-")
                    color: theme.muted
                    font.pixelSize: 12
                }
            }
        }
    }

    // ---- Drag & drop -------------------------------------------------------
    DropArea {
        anchors.fill: parent
        onDropped: function(drop) {
            if (!drop.hasUrls) return
            drop.acceptProposedAction()
            if (controller.busy) return
            var urls = drop.urls
            if (urls.length === 1) {
                var p = urlToPath(urls[0])
                if (controller.isArchiveName(p)) {
                    win.sessionPassword = ""
                    controller.openArchive(p)
                    return
                }
            }
            openCreateDialog()
            createDialog.addInputs(urls)
            createDialog.open()
        }
    }

    // ---- Dialogs -----------------------------------------------------------
    FileBrowserDialog {
        id: openFileDialog
        objectName: "openFileDialog"
        mode: "openFile"
        heading: "Open Archive"
        archiveFilter: true
        archiveOnlyDefault: true
        onPathAccepted: function(path) {
            win.sessionPassword = ""
            controller.openArchive(path)
        }
    }

    ExtractDialog {
        id: extractDialog
        objectName: "extractDialog"
        onAccepted: {
            var pw = extractDialog.passwordText
            if (pw.length > 0) win.sessionPassword = pw
            controller.extract(extractDialog.destination, extractDialog.overwriteIndex,
                               extractDialog.selectedOnlyChecked, extractDialog.preserveChecked,
                               extractDialog.noSymlinkChecked, pw.length > 0 ? pw : win.sessionPassword)
        }
    }

    CreateDialog { id: createDialog; objectName: "createDialog" }
    SettingsDialog { id: settingsDialog; objectName: "settingsDialog" }
    PreviewDialog { id: previewDialog; objectName: "previewDialog" }
    PasswordDialog {
        id: passwordDialog
        objectName: "passwordDialog"
        onAcceptedPassword: function(password) {
            win.sessionPassword = password
            if (passwordDialog.purpose === "preview") {
                controller.requestPreview(passwordDialog.detail, password)
            } else if (passwordDialog.purpose === "test") {
                controller.testArchive(password)
            } else if (passwordDialog.purpose === "unlock") {
                win.executePending(win.pendingAuthAction)
            }
        }
    }

    FileBrowserDialog {
        id: addPicker
        objectName: "addPicker"
        mode: "openFiles"
        heading: "Add to Archive"
        onPathsAccepted: function(paths) {
            win.pendingAuthAction = "add"
            win.pendingAddPaths = paths
            controller.addToArchive(paths, win.sessionPassword)
        }
    }

    FileBrowserDialog {
        id: extractAsPicker
        objectName: "extractAsPicker"
        mode: "saveFile"
        heading: "Extract Entry As"
        onPathAccepted: function(path) {
            controller.extractEntryAs(controller.selectedPath, path, win.sessionPassword)
        }
    }

    AppMenu {
        id: rowMenu
        objectName: "rowMenu"
        MenuItem { text: "View / Preview"; onTriggered: runWithPassword("preview") }
        MenuItem { text: "Extract…"; onTriggered: openExtractDialog() }
        MenuItem { text: "Extract This File As…"; onTriggered: extractSelectedAs() }
        MenuSeparator {}
        MenuItem { text: "Delete from Archive…"; enabled: controller.selectedPath.length > 0 && !controller.busy; onTriggered: runWithPassword("delete") }
    }

    Dialog {
        id: confirmDelete
        objectName: "confirmDelete"
        title: "Delete from Archive"
        modal: true
        popupType: Popup.Window
        width: 430
        padding: 0
        closePolicy: Popup.CloseOnEscape
        property string body: ""
        background: Rectangle {
            color: theme.dialogBg
            radius: theme.dialogRadius
            border.width: 1
            border.color: theme.danger
        }
        contentItem: Item {
            implicitWidth: 430
            implicitHeight: delCol.implicitHeight + 32
            ColumnLayout {
                id: delCol
                anchors.fill: parent
                anchors.margins: 16
                spacing: 12
                Text { text: "Delete from Archive"; color: theme.text; font.pixelSize: 15; font.weight: Font.Bold }
                Text { text: confirmDelete.body; color: theme.text; font.pixelSize: 13; wrapMode: Text.WordWrap; Layout.fillWidth: true }
                RowLayout {
                    Layout.fillWidth: true
                    Item { Layout.fillWidth: true }
                    AppButton { text: "Cancel"; onClicked: confirmDelete.close() }
                    AppButton {
                        text: "Delete"
                        onClicked: {
                            confirmDelete.close()
                            win.pendingDeletePatterns = ["=" + controller.selectedPath]
                            controller.deleteFromArchive(win.pendingDeletePatterns, win.sessionPassword)
                        }
                    }
                }
            }
        }
    }

    // Message / information dialog
    Dialog {
        id: messageDialog
        objectName: "messageDialog"
        title: messageDialog.heading.length > 0 ? messageDialog.heading : "FreeRAR"
        modal: true
        popupType: Popup.Window
        width: 460
        padding: 0
        closePolicy: Popup.CloseOnEscape
        property string kind: "info"
        property string body: ""
        property string heading: ""
        background: Rectangle {
            color: theme.dialogBg
            radius: 0
            border.width: 1
            border.color: messageDialog.kind === "error" ? theme.danger : theme.panelBorder
        }
        contentItem: Item {
            implicitWidth: 460
            implicitHeight: msgCol.implicitHeight + 36
            ColumnLayout {
                id: msgCol
                anchors.fill: parent
                anchors.margins: 18
                spacing: 12
                Text { text: messageDialog.heading; color: theme.text; font.pixelSize: 16; font.weight: Font.Bold }
                Text {
                    text: messageDialog.body
                    color: theme.text
                    font.pixelSize: 13
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
                RowLayout {
                    Layout.fillWidth: true
                    Item { Layout.fillWidth: true }
                    AppButton { text: "OK"; accent: true; onClicked: messageDialog.close() }
                }
            }
        }
        function showMessage(kind, title, text) {
            messageDialog.kind = kind
            messageDialog.heading = title
            messageDialog.body = text
            win.centerDialog(messageDialog)
            open()
        }
    }

    Connections {
        target: controller
        function onMessage(kind, title, text) { messageDialog.showMessage(kind, title, text) }
        function onPreviewReady(preview) { previewDialog.show(preview, win.sessionPassword) }
        function onPreviewFailed(error) { messageDialog.showMessage("error", "Preview failed", error) }
        function onPasswordRequested(purpose, detail, wrong) { passwordDialog.openFor(purpose, detail, wrong) }
        function onArchiveChanged() {
            win.pendingAddPaths = []
            win.pendingDeletePatterns = []
        }
    }
}
