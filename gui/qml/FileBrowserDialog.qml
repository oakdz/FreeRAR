import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "components"

// Built-in themed file manager dialog (replaces the native/Qt fallback file
// dialogs so Open Archive, Browse, Add Files/Folder and Save look native to
// FreeRAR in Light and Dark themes).
Dialog {
    id: dlg
        title: dlg.heading
    modal: true
    popupType: Popup.Window
    x: 0
    y: 0
    width: 920
    height: 640
    padding: 0
    closePolicy: Popup.CloseOnEscape

    property string mode: "openFile" // openFile | openFiles | saveFile | chooseFolder
    property string heading: "Open"
    property bool archiveFilter: false
    property bool archiveOnlyDefault: false
    property string suggestedName: ""
    property string currentDir: ""
    property string filterText: ""
    property var allEntries: []
    property var visibleModel: []
    property var selectedPaths: []
    property var breadcrumb: []
    property var places: []
    property bool showHidden: false
    property bool archivesOnly: archiveOnlyDefault
    property string filenameInput: ""
    property string errorText: ""
    readonly property string acceptLabel: mode === "saveFile" ? "Save"
                                              : mode === "chooseFolder" ? "Select Folder"
                                              : mode === "openFiles" ? "Add Selected" : "Open"

    signal pathAccepted(string path)
    signal pathsAccepted(var paths)


    background: Rectangle {
        color: theme.dialogBg
        radius: 0
        border.width: 1
        border.color: theme.panelBorder
    }

    function fileBaseName(path) {
        var s = String(path)
        var i = s.lastIndexOf("/")
        return i >= 0 ? s.substring(i + 1) : s
    }

    function recompute() {
        var needle = filterText.trim().toLowerCase()
        var out = []
        for (var i = 0; i < allEntries.length; ++i) {
            var e = allEntries[i]
            if (dlg.archivesOnly && !e.isDir && !controller.isArchiveName(e.name)) continue
            if (needle.length > 0 && String(e.name).toLowerCase().indexOf(needle) < 0) continue
            out.push(e)
        }
        visibleModel = out
    }

    function loadDir(dir) {
        var d = controller.cleanPath(dir)
        var entries = controller.listDirectory(d, showHidden)
        if (entries.length === 0 && !controller.parentPath(d).length && d !== "/" && d.length > 0) {
            // Keep going if truly empty folder; message handled by the view.
        }
        currentDir = d
        allEntries = entries
        breadcrumb = controller.pathBreadcrumb(d)
        selectedPaths = []
        recompute()
    }

    function pick(startPath, name) {
        errorText = ""
        filterText = ""
        filenameInput = name !== undefined ? name : suggestedName
        showHidden = false
        archivesOnly = archiveOnlyDefault
        places = controller.locationPlaces()
        var start = startPath ? controller.cleanPath(String(startPath)) : controller.homePath()
        var target = start
        if (start.length > 0 && !controller.listDirectory(start, false).length && controller.parentPath(start).length > 0) {
            // A file path was supplied: browse its containing folder.
            target = controller.parentPath(start)
        } else if (start.length === 0) {
            target = controller.homePath()
        }
        loadDir(target)
        if (Overlay.overlay) {
            dlg.x = Math.max(0, Math.round((Overlay.overlay.width - dlg.width) / 2))
            dlg.y = Math.max(0, Math.round((Overlay.overlay.height - dlg.height) / 2))
        }
        dlg.open()
    }

    function goUp() {
        var p = controller.parentPath(currentDir)
        if (p.length > 0) loadDir(p)
    }

    function toggleSelect(path) {
        if (mode === "openFiles") {
            var arr = selectedPaths.slice()
            var i = arr.indexOf(path)
            if (i >= 0) arr.splice(i, 1)
            else arr.push(path)
            selectedPaths = arr
        } else {
            selectedPaths = [path]
        }
    }

    function rowClicked(e) {
        // Single click selects (and highlights blue) both files and folders;
        // double click opens a folder or accepts a file.
        toggleSelect(e.path)
    }

    function rowPressed(e) {
        // Pressing a folder/file highlights it immediately (classic selection
        // feedback) while double click still opens folders.
        if (dlg.selectedPaths.indexOf(e.path) < 0) toggleSelect(e.path)
    }

    function rowDoubleClicked(e) {
        if (e.isDir) {
            loadDir(e.path)
            return
        }
        if (mode === "openFile") {
            selectedPaths = [e.path]
            accept()
        } else if (mode === "openFiles") {
            if (selectedPaths.indexOf(e.path) < 0) toggleSelect(e.path)
            accept()
        }
    }

    function selectedEntry() {
        if (selectedPaths.length === 0) return null
        for (var k = 0; k < allEntries.length; ++k) {
            if (allEntries[k].path === selectedPaths[0]) return allEntries[k]
        }
        return null
    }

    function accept() {
        errorText = ""
        if (mode === "chooseFolder") {
            // A blue-selected folder is used directly; otherwise the folder
            // currently being browsed is chosen.
            var folder = currentDir
            var sel = selectedEntry()
            if (sel && sel.isDir) folder = sel.path
            dlg.close()
            dlg.pathAccepted(folder)
            return
        }
        if ((mode === "openFile" || mode === "saveFile") && selectedPaths.length === 1) {
            var only = selectedEntry()
            if (only && only.isDir) {
                loadDir(only.path)
                return
            }
        }
        if (mode === "saveFile") {
            var name = filenameInput.trim()
            if (name.length === 0) {
                errorText = "Enter a file name."
                return
            }
            var path = name
            var isAbs = name.startsWith("/") || /^[A-Za-z]:[\\/]/.test(name)
            if (!isAbs) path = controller.joinPath(currentDir, name)
            path = controller.cleanPath(path)
            dlg.close()
            dlg.pathAccepted(path)
            return
        }
        var files = []
        for (var i = 0; i < selectedPaths.length; ++i) {
            var p = selectedPaths[i]
            var isDir = false
            for (var j = 0; j < allEntries.length; ++j) {
                if (allEntries[j].path === p) { isDir = allEntries[j].isDir; break }
            }
            if (!isDir) files.push(p)
        }
        if (files.length === 0) {
            errorText = mode === "openFiles" ? "Select at least one file." : "Select a file to open."
            return
        }
        if (mode === "openFiles") {
            dlg.close()
            dlg.pathsAccepted(files)
        } else {
            dlg.close()
            dlg.pathAccepted(files[0])
        }
    }

    contentItem: Item {
        implicitWidth: 920
        implicitHeight: 640
        ColumnLayout {
            id: inner
            anchors.fill: parent
            anchors.margins: 18
            spacing: 10

            // Heading row (drag here to move the dialog)
            Item {
                Layout.fillWidth: true
                implicitHeight: 28
                MouseArea {
                    anchors.fill: parent
                    acceptedButtons: Qt.LeftButton
                    cursorShape: Qt.SizeAllCursor
                    property point lastPos
                    onPressed: function(mouse) { lastPos = mapToItem(null, mouse.x, mouse.y) }
                    onPositionChanged: function(mouse) {
                        if (pressed) {
                            var g = mapToItem(null, mouse.x, mouse.y)
                            dlg.x += g.x - lastPos.x
                            dlg.y += g.y - lastPos.y
                            lastPos = g
                        }
                    }
                }
                RowLayout {
                    anchors.fill: parent
                    spacing: 10
                    Text { text: dlg.heading; color: theme.text; font.pixelSize: 19; font.weight: Font.Bold }
                    Item { Layout.fillWidth: true }
                    InputField {
                        Layout.preferredWidth: 220
                        placeholderText: "Filter this folder…"
                        text: dlg.filterText
                        onTextEdited: { dlg.filterText = text; dlg.recompute() }
                        Keys.onEscapePressed: { dlg.filterText = ""; dlg.recompute() }
                    }
                }
            }

            // Breadcrumb bar
            RowLayout {
                Layout.fillWidth: true
                spacing: 4
                AppButton {
                    text: "\u2191 Up"
                    enabled: controller.parentPath(dlg.currentDir).length > 0
                    onClicked: dlg.goUp()
                }
                Repeater {
                    model: dlg.breadcrumb
                    RowLayout {
                        spacing: 0
                        AppButton {
                            text: modelData.name
                            accent: index === dlg.breadcrumb.length - 1
                            onClicked: dlg.loadDir(modelData.path)
                        }
                        Text {
                            visible: index < dlg.breadcrumb.length - 1
                            text: "\u203A"
                            color: theme.muted
                            font.pixelSize: 14
                            Layout.leftMargin: 2
                            Layout.rightMargin: 2
                        }
                    }
                }
                Item { Layout.fillWidth: true }
                RoundCheck {
                    visible: dlg.archiveFilter
                    text: "Archives only"
                    checked: dlg.archivesOnly
                    onToggled: { dlg.archivesOnly = checked; dlg.recompute() }
                }
                RoundCheck {
                    text: "Hidden"
                    checked: dlg.showHidden
                    onToggled: {
                        dlg.showHidden = checked
                        dlg.loadDir(dlg.currentDir)
                    }
                }
            }

            // Main area: places + entries
            RowLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: 10

                // Places sidebar
                Rectangle {
                    Layout.preferredWidth: 192
                    Layout.fillHeight: true
                    radius: 0
                    color: theme.panel
                    border.width: 1
                    border.color: theme.panelBorder
                    ListView {
                        id: placesView
                        anchors.fill: parent
                        anchors.margins: 8
                        spacing: 3
                        clip: true
                        model: dlg.places
                        delegate: Rectangle {
                            readonly property bool sel: dlg.currentDir === modelData.path
                            width: placesView.width
                            height: 22
                            radius: 0
                            color: sel ? theme.selection : "transparent"
                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 4
                                anchors.rightMargin: 4
                                spacing: 6
                                Text {
                                    Layout.fillWidth: true
                                    text: modelData.name
                                    color: sel ? theme.selectionText : theme.text
                                    font.pixelSize: 12
                                    elide: Text.ElideRight
                                }
                            }
                            MouseArea {
                                id: placeMouse
                                anchors.fill: parent
                                onClicked: dlg.loadDir(modelData.path)
                            }
                        }
                    }
                }

                // Entries pane ("file manager" well)
                Rectangle {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    radius: 0
                    color: theme.filePaneBg
                    border.width: 1
                    border.color: theme.filePaneBorder

                    ListView {
                        id: entriesView
                        visible: dlg.visibleModel.length > 0
                        anchors.fill: parent
                        anchors.margins: 8
                        spacing: 2
                        clip: true
                        boundsBehavior: Flickable.StopAtBounds
                        model: dlg.visibleModel
                        delegate: Rectangle {
                            id: row
                            readonly property bool selected: dlg.selectedPaths.indexOf(modelData.path) >= 0
                            width: entriesView.width
                            height: theme.rowHeight
                            radius: 0
                            color: selected ? theme.selection : (index % 2 === 1 ? theme.altRow : theme.filePaneBg)
                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 6
                                anchors.rightMargin: 8
                                spacing: 6
                                Text {
                                    Layout.fillWidth: true
                                    text: modelData.name
                                    color: row.selected ? theme.selectionText : theme.text
                                    font.pixelSize: 12
                                    font.weight: modelData.isDir ? Font.Bold : Font.Normal
                                    elide: Text.ElideMiddle
                                }
                                Text {
                                    Layout.preferredWidth: 88
                                    horizontalAlignment: Text.AlignRight
                                    text: modelData.sizeText
                                    color: row.selected ? theme.selectionText : theme.text
                                    font.pixelSize: 12
                                }
                                Text {
                                    Layout.preferredWidth: 132
                                    horizontalAlignment: Text.AlignRight
                                    text: modelData.modified
                                    color: row.selected ? theme.selectionText : theme.text
                                    font.pixelSize: 12
                                }
                            }
                            MouseArea {
                                id: rowMouse
                                anchors.fill: parent
                                acceptedButtons: Qt.LeftButton
                                onPressed: dlg.rowPressed(modelData)
                                onClicked: dlg.rowClicked(modelData)
                                onDoubleClicked: dlg.rowDoubleClicked(modelData)
                            }
                        }
                    }

                    ColumnLayout {
                        visible: dlg.visibleModel.length === 0
                        anchors.centerIn: parent
                        spacing: 6
                        Text {
                            Layout.alignment: Qt.AlignHCenter
                            text: dlg.filterText.length > 0 || dlg.archivesOnly ? "Nothing matches the current filter"
                                                                               : "This folder is empty"
                            color: theme.muted
                            font.pixelSize: 14
                        }
                        Text {
                            visible: dlg.archivesOnly && dlg.filterText.length === 0
                            Layout.alignment: Qt.AlignHCenter
                            text: "Untick \u201CArchives only\u201D to see all files."
                            color: theme.muted
                            font.pixelSize: 11
                        }
                    }
                }
            }

            // Save filename row
            RowLayout {
                visible: dlg.mode === "saveFile"
                Layout.fillWidth: true
                spacing: 8
                Text { text: "File name:"; color: theme.muted; font.pixelSize: 12 }
                InputField {
                    Layout.fillWidth: true
                    text: dlg.filenameInput
                    placeholderText: "Archive file name"
                    onTextEdited: dlg.filenameInput = text
                    onAccepted: dlg.accept()
                }
            }

            // Selection summary + errors
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                Text {
                    Layout.fillWidth: true
                    color: dlg.errorText.length > 0 ? theme.danger : theme.muted
                    font.pixelSize: 12
                    font.weight: dlg.errorText.length > 0 ? Font.DemiBold : Font.Normal
                    elide: Text.ElideMiddle
                    text: {
                        if (dlg.errorText.length > 0) return dlg.errorText
                        if (dlg.mode === "openFiles") return dlg.selectedPaths.length + " selected"
                        if ((dlg.mode === "openFile") && dlg.selectedPaths.length > 0) return dlg.selectedPaths[0]
                        if (dlg.mode === "chooseFolder") return dlg.currentDir
                        return ""
                    }
                }
            }

            // Footer
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                Item { Layout.fillWidth: true }
                AppButton { text: "Cancel"; onClicked: dlg.close() }
                AppButton { text: dlg.acceptLabel; accent: true; onClicked: dlg.accept() }
            }
        }

        // Resize grip (bottom-right corner)
        Item {
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            width: 22
            height: 22
            z: 100
            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.SizeFDiagCursor
                property point lastPos
                property real startW: 0
                property real startH: 0
                onPressed: function(mouse) {
                    lastPos = mapToItem(null, mouse.x, mouse.y)
                    startW = dlg.width
                    startH = dlg.height
                }
                onPositionChanged: function(mouse) {
                    if (pressed) {
                        var g = mapToItem(null, mouse.x, mouse.y)
                        dlg.width = Math.max(640, startW + (g.x - lastPos.x))
                        dlg.height = Math.max(440, startH + (g.y - lastPos.y))
                    }
                }
            }
        }
    }
}
