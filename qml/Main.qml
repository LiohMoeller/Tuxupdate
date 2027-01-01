import QtQuick
import QtQuick.Window
import QtQuick.Controls
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
Kirigami.ApplicationWindow {
    id: root
    visible: true
    title: qsTr("Tuxupdate")
    minimumWidth: 320; minimumHeight: 480
    pageStack.initialPage: mainPage
    pageStack.globalToolBar.style: Kirigami.ApplicationHeaderStyle.Titles
    pageStack.columnView.columnResizeMode: Kirigami.ColumnView.SingleColumn

    // Plasma Mobile may briefly move focus between the application window
    // and one of its own surfaces. ApplicationActive is also a positive
    // foreground signal; never use visibility alone for an inactive app.
    Binding {
        target: updateBackend
        property: "foregroundStatusVisible"
        value: root.visible && root.visibility !== Window.Minimized &&
               (root.active || Qt.application.state === Qt.ApplicationActive) &&
               root.pageStack.currentItem?.objectName === "updatesPage" &&
               (!root.globalDrawer.modal || !root.globalDrawer.drawerOpen) &&
               !confirmDialog.visible && !rebootDialog.visible
    }

    // PageRow.pop() expects a page instance, not the Component factory.
    function showUpdates() {
        if (pageStack.depth === 0)
            pageStack.push(mainPage)
        else if (pageStack.depth > 1)
            pageStack.pop(pageStack.get(0))
        pageStack.currentIndex = 0
        if (globalDrawer.modal)
            globalDrawer.close()
    }

    function showSettings() {
        if (pageStack.depth === 0)
            pageStack.push(mainPage)
        if (pageStack.depth === 1)
            pageStack.push(settingsPage)
        pageStack.currentIndex = 1
        if (globalDrawer.modal)
            globalDrawer.close()
    }

    // Exercise the actual menu actions, also from the current page.
    function navigationSmokeTest() {
        for (let i = 0; i < 3; ++i) {
            globalDrawer.actions[0].trigger()
            if (pageStack.depth !== 1 || pageStack.currentIndex !== 0 ||
                    pageStack.get(0).objectName !== "updatesPage")
                return false
            globalDrawer.actions[1].trigger()
            globalDrawer.actions[1].trigger()
            if (pageStack.depth !== 2 || pageStack.currentIndex !== 1 ||
                    pageStack.get(1).objectName !== "settingsPage")
                return false
        }
        globalDrawer.actions[0].trigger()
        return pageStack.depth === 1 && pageStack.currentIndex === 0 &&
            pageStack.get(0).objectName === "updatesPage"
    }
    globalDrawer: Kirigami.GlobalDrawer {
        title: qsTr("Tuxupdate")
        actions: [
            Kirigami.Action { text: qsTr("System update"); icon.name: "system-software-update"; onTriggered: root.showUpdates() },
            Kirigami.Action { text: qsTr("Settings"); icon.name: "settings-configure"; onTriggered: root.showSettings() }
        ]
    }
    Component {
        id: mainPage
        Kirigami.ScrollablePage {
            objectName: "updatesPage"
            title: qsTr("System update")
            horizontalScrollBarPolicy: ScrollBar.AlwaysOff

            ColumnLayout {
                spacing: Kirigami.Units.largeSpacing
                Item { Layout.fillHeight: true; Layout.minimumHeight: 12 }
                Kirigami.Icon { source: updateBackend.rebootRequired ? "system-reboot" : (!updateBackend.busy && !updateBackend.checking && !updateBackend.checkSucceeded) ? "dialog-information" : "system-software-update"; Layout.alignment: Qt.AlignHCenter; Layout.preferredWidth: 84; Layout.preferredHeight: 84 }
                Label {
                    objectName: "updateHeadline"
                    text: updateBackend.rebootRequired ? qsTr("Update installed") : updateBackend.busy ? updateBackend.status : updateBackend.checkTitle
                    font.pixelSize: Kirigami.Theme.defaultFont.pixelSize*1.3; font.weight: Font.DemiBold
                    wrapMode: Text.Wrap; horizontalAlignment: Text.AlignHCenter; Layout.fillWidth: true
                }
                Label { text: qsTr("Installed version: %1").arg(updateBackend.installedVersion); color: Kirigami.Theme.disabledTextColor; wrapMode: Text.Wrap; horizontalAlignment: Text.AlignHCenter; Layout.fillWidth: true }
                Label { visible: updateBackend.updateAvailable; text: qsTr("Available version: %1").arg(updateBackend.availableVersion); wrapMode: Text.Wrap; horizontalAlignment: Text.AlignHCenter; Layout.fillWidth: true }
                Label { visible: updateBackend.downloadReady; text: qsTranslate("UpdateBackend", "Update downloaded and verified — ready to install"); color: Kirigami.Theme.positiveTextColor; wrapMode: Text.Wrap; horizontalAlignment: Text.AlignHCenter; Layout.fillWidth: true }
                ProgressBar {
                    objectName: "updateProgress"
                    visible: updateBackend.busy || updateBackend.rebootRequired
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    // Keep the style's fill inside the rounded track border.
                    padding: 1
                    clip: true
                    from: 0
                    to: 100
                    // The native Install phase has no numeric progress signal.
                    indeterminate: updateBackend.progressIndeterminate
                    value: updateBackend.progress
                }
                Label { visible: updateBackend.busy; text: updateBackend.status; wrapMode: Text.Wrap; Layout.fillWidth: true; horizontalAlignment: Text.AlignHCenter }
                Label { visible: !!updateBackend.errorString; text: updateBackend.errorString; color: Kirigami.Theme.negativeTextColor; wrapMode: Text.Wrap; Layout.fillWidth: true }
                Label { visible: !!updateBackend.errorDetails; text: qsTranslate("UpdateBackend", "Technical details: %1").arg(updateBackend.errorDetails); color: Kirigami.Theme.disabledTextColor; font.pixelSize: Kirigami.Theme.defaultFont.pixelSize * 0.85; wrapMode: Text.Wrap; Layout.fillWidth: true }
                Label { visible: !!updateBackend.releaseNotes; text: updateBackend.releaseNotes; wrapMode: Text.Wrap; Layout.fillWidth: true }
                Button { visible: updateBackend.updateAvailable&&updateBackend.checkSucceeded&&!updateBackend.busy&&!updateBackend.checking&&!updateBackend.rebootRequired; text: updateBackend.downloadReady ? qsTranslate("UpdateBackend", "Install update") : qsTr("Download and install"); icon.name: updateBackend.downloadReady ? "system-software-update" : "download"; Layout.fillWidth: true; onClicked: confirmDialog.open() }
                Button { objectName: "restartButton"; visible: updateBackend.rebootRequired; text: qsTr("Restart now"); icon.name: "system-reboot"; Layout.fillWidth: true; onClicked: rebootDialog.open() }
                Button { objectName: "checkButton"; visible: !updateBackend.busy&&!updateBackend.checking&&!updateBackend.rebootRequired; text: qsTr("Check for updates"); icon.name: "view-refresh"; Layout.fillWidth: true; onClicked: updateBackend.refresh() }
                Label { text: updateBackend.lastCheck.length?qsTr("Last checked: %1").arg(updateBackend.lastCheck):""; color: Kirigami.Theme.disabledTextColor; wrapMode: Text.Wrap; horizontalAlignment: Text.AlignHCenter; Layout.fillWidth: true }
                Item { Layout.fillHeight: true; Layout.minimumHeight: 12 }
            }
        }
    }
    // Keep the native switch and let long translations wrap beside its indicator.
    component SettingsSwitch: Switch {
        id: toggle
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        contentItem: Label {
            text: toggle.text
            font: toggle.font
            leftPadding: toggle.mirrored ? 0 : toggle.implicitIndicatorWidth + toggle.spacing
            rightPadding: toggle.mirrored ? toggle.implicitIndicatorWidth + toggle.spacing : 0
            verticalAlignment: Text.AlignVCenter
            wrapMode: Text.Wrap
        }
    }
    Component {
        id: settingsPage
        Kirigami.ScrollablePage {
            objectName: "settingsPage"
            title: qsTr("Settings")
            horizontalScrollBarPolicy: ScrollBar.AlwaysOff

            ColumnLayout {
                objectName: "settingsContent"
                spacing: Kirigami.Units.largeSpacing
                SettingsSwitch {
                    text: qsTr("Check for updates automatically")
                    checked: updateBackend.autoCheck
                    onToggled: updateBackend.setAutoCheck(checked)
                }
                SettingsSwitch {
                    text: qsTranslate("UpdateBackend", "Download updates automatically")
                    checked: updateBackend.autoDownload
                    enabled: updateBackend.autoCheck
                    onToggled: updateBackend.setAutoDownload(checked)
                }
                SettingsSwitch {
                    text: qsTranslate("UpdateBackend", "Automatically retry failed downloads")
                    checked: updateBackend.autoRetry
                    enabled: updateBackend.autoCheck && updateBackend.autoDownload
                    onToggled: updateBackend.setAutoRetry(checked)
                }
                Label {
                    text: qsTranslate("UpdateBackend", "Download network")
                    visible: updateBackend.autoCheck && updateBackend.autoDownload
                    font.weight: Font.DemiBold
                    wrapMode: Text.Wrap
                    Layout.fillWidth: true
                }
                ColumnLayout {
                    visible: updateBackend.autoCheck && updateBackend.autoDownload
                    Layout.fillWidth: true
                    spacing: Kirigami.Units.smallSpacing
                    RadioButton {
                        Layout.fillWidth: true
                        text: qsTranslate("UpdateBackend", "Wi-Fi only")
                        checked: !updateBackend.downloadOnMobile
                        onToggled: if (checked) updateBackend.setDownloadOnMobile(false)
                    }
                    RadioButton {
                        Layout.fillWidth: true
                        text: qsTranslate("UpdateBackend", "Wi-Fi and mobile data")
                        checked: updateBackend.downloadOnMobile
                        onToggled: if (checked) updateBackend.setDownloadOnMobile(true)
                    }
                }
                Label {
                    text: qsTranslate("UpdateBackend", "The download runs in the background. Installation and restart always require your confirmation.")
                    wrapMode: Text.Wrap
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    color: Kirigami.Theme.disabledTextColor
                }
                Kirigami.Separator { Layout.fillWidth: true }
                SettingsSwitch {
                    text: qsTr("Update notifications")
                    checked: updateBackend.notificationsEnabled
                    onToggled: updateBackend.setNotificationsEnabled(checked)
                }
            }
        }
    }
    Kirigami.PromptDialog {
        id: confirmDialog; title: qsTr("Install system update?")
        subtitle: qsTr("Download and install version %1? Your personal files are kept.").arg(updateBackend.availableVersion)
        standardButtons: Dialog.Ok|Dialog.Cancel; onAccepted: updateBackend.installUpdate()
    }
    Kirigami.PromptDialog {
        id: rebootDialog; title: qsTr("Restart the system?")
        subtitle: qsTr("The update is installed. Restart to start the new version.")
        standardButtons: Dialog.Ok|Dialog.Cancel; onAccepted: updateBackend.reboot()
    }
}

