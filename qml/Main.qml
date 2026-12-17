import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
Kirigami.ApplicationWindow {
    id: root
    visible: true
    title: qsTr("Tuxupdate")
    minimumWidth: 320; minimumHeight: 480
    pageStack.initialPage: mainPage
    globalDrawer: Kirigami.GlobalDrawer {
        title: qsTr("Tuxupdate")
        actions: [
            Kirigami.Action { text: qsTr("Updates"); icon.name: "system-software-update"; onTriggered: pageStack.pop(mainPage) },
            Kirigami.Action { text: qsTr("Settings"); icon.name: "settings-configure"; onTriggered: pageStack.push(settingsPage) }
        ]
    }
    Component {
        id: mainPage
        Kirigami.ScrollablePage {
            title: qsTr("System update")
            horizontalScrollBarPolicy: ScrollBar.AlwaysOff

            Flickable {
                id: updateScroll
                contentWidth: width
                contentHeight: updateScrollContent.implicitHeight + Kirigami.Units.largeSpacing

                ColumnLayout {
                    id: updateScrollContent
                    width: updateScroll.width
                    spacing: Kirigami.Units.largeSpacing
                    Item { Layout.fillHeight: true; Layout.minimumHeight: 12 }
                    Kirigami.Icon { source: updateBackend.rebootRequired ? "system-reboot" : "system-software-update"; Layout.alignment: Qt.AlignHCenter; Layout.preferredWidth: 84; Layout.preferredHeight: 84 }
                    Label {
                        text: updateBackend.rebootRequired ? qsTr("Update installed") : updateBackend.busy ? updateBackend.status : updateBackend.updateAvailable ? qsTr("An update is available") : qsTr("Your system is up to date")
                        font.pixelSize: Kirigami.Theme.defaultFont.pixelSize*1.3; font.weight: Font.DemiBold
                        wrapMode: Text.Wrap; horizontalAlignment: Text.AlignHCenter; Layout.fillWidth: true
                    }
                    Label { text: qsTr("Installed version: %1").arg(updateBackend.installedVersion); color: Kirigami.Theme.disabledTextColor; Layout.alignment: Qt.AlignHCenter }
                    Label { visible: updateBackend.downloadReady; text: qsTranslate("UpdateBackend", "Update downloaded and verified — ready to install"); color: Kirigami.Theme.positiveTextColor; wrapMode: Text.Wrap; horizontalAlignment: Text.AlignHCenter; Layout.fillWidth: true }
                    ProgressBar { visible: updateBackend.busy||updateBackend.rebootRequired; Layout.fillWidth: true; from: 0; to: 100; value: updateBackend.rebootRequired ? 100 : updateBackend.progress; indeterminate: updateBackend.busy && !updateBackend.progressKnown }
                    Label { visible: updateBackend.busy && updateBackend.progressKnown; text: qsTr("%1%").arg(updateBackend.progress); Layout.alignment: Qt.AlignHCenter }
                    Label { visible: !!updateBackend.errorString; text: updateBackend.errorString; color: Kirigami.Theme.negativeTextColor; wrapMode: Text.Wrap; Layout.fillWidth: true }
                    Label { visible: !!updateBackend.releaseNotes; text: updateBackend.releaseNotes; wrapMode: Text.Wrap; Layout.fillWidth: true }
                    Button { visible: updateBackend.rebootRequired; text: qsTr("Restart now"); icon.name: "system-reboot"; Layout.fillWidth: true; onClicked: rebootDialog.open() }
                    Button { visible: !updateBackend.busy&&!updateBackend.rebootRequired; text: qsTr("Check for updates"); icon.name: "view-refresh"; Layout.fillWidth: true; onClicked: updateBackend.refresh() }
                    Label { visible: updateBackend.updateAvailable && !updateBackend.rebootRequired; text: qsTr("Version %1 is available.").arg(updateBackend.availableVersion); wrapMode: Text.Wrap; Layout.fillWidth: true; horizontalAlignment: Text.AlignHCenter }
                    Button { visible: updateBackend.updateAvailable&&!updateBackend.busy&&!updateBackend.rebootRequired; text: updateBackend.downloadReady ? qsTranslate("UpdateBackend", "Install update") : qsTr("Download and install"); icon.name: updateBackend.downloadReady ? "system-software-update" : "download"; Layout.fillWidth: true; onClicked: confirmDialog.open() }
                    Label { text: updateBackend.lastCheck.length?qsTr("Last checked: %1").arg(updateBackend.lastCheck):""; color: Kirigami.Theme.disabledTextColor; Layout.alignment: Qt.AlignHCenter }
                    Item { Layout.fillHeight: true; Layout.minimumHeight: 12 }
                }
            }
        }
    }
    Kirigami.ScrollablePage {
        id: settingsPage
        title: qsTr("Settings")

        horizontalScrollBarPolicy: ScrollBar.AlwaysOff

        Flickable {
            id: settingsScroll
            contentWidth: width
            contentHeight: settingsScrollContent.implicitHeight + Kirigami.Units.largeSpacing

            ColumnLayout {
                id: settingsScrollContent
                width: settingsScroll.width
                spacing: Kirigami.Units.largeSpacing
                Switch { text: qsTr("Check for updates automatically"); checked: updateBackend.autoCheck; onToggled: updateBackend.setAutoCheck(checked) }
                Switch { text: qsTranslate("UpdateBackend", "Download updates automatically"); checked: updateBackend.autoDownload; enabled: updateBackend.autoCheck; onToggled: updateBackend.setAutoDownload(checked) }
                Label { text: qsTranslate("UpdateBackend", "Download network"); visible: updateBackend.autoCheck && updateBackend.autoDownload; color: Kirigami.Theme.textColor; font.weight: Font.DemiBold }
                ColumnLayout { visible: updateBackend.autoCheck && updateBackend.autoDownload
                spacing: Kirigami.Units.smallSpacing
                    RadioButton { text: qsTranslate("UpdateBackend", "Wi-Fi only"); checked: !updateBackend.downloadOnMobile; onToggled: if (checked) updateBackend.setDownloadOnMobile(false) }
                    RadioButton { text: qsTranslate("UpdateBackend", "Wi-Fi and mobile data"); checked: updateBackend.downloadOnMobile; onToggled: if (checked) updateBackend.setDownloadOnMobile(true) }
                }
                Label {
                    text: qsTranslate("UpdateBackend", "The download runs in the background. Installation and restart always require your confirmation.")
                    wrapMode: Text.Wrap
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.preferredWidth: 0
                    color: Kirigami.Theme.disabledTextColor
                }
                Kirigami.Separator { Layout.fillWidth: true }
                Switch { text: qsTr("Update notifications"); checked: updateBackend.notificationsEnabled; onToggled: updateBackend.setNotificationsEnabled(checked) }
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
    Component.onCompleted: updateBackend.refresh()
}
