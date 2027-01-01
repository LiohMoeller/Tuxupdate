import QtQuick
import QtQuick.Window
import QtTest
import org.kde.kirigami as Kirigami
import "../qml"

TestCase {
    name: "UpdateProgress"
    when: windowShown

    QtObject {
        id: updateBackend
        property bool busy: true
        property bool checking: false
        property bool checkSucceeded: true
        property string checkTitle: "The system is up to date."
        property string errorDetails: ""
        property bool autoRetry: false
        property bool rebootRequired: false
        property bool foregroundStatusVisible: false
        property bool updateAvailable: true
        property bool downloadReady: false
        property int progress: 50
        property bool progressIndeterminate: false
        property string status: "Downloading"
        property string installedVersion: "20261216163538"
        property string availableVersion: "20261217124738"
        property string lastCheck: "17.12.2026 12:45"
        property string errorString: ""
        property string releaseNotes: ""
        property bool autoCheck: true
        property bool autoDownload: true
        property bool downloadOnMobile: false
        property bool notificationsEnabled: true
        function refresh() {}
    }
    Main { id: app; width: 320; height: 480 }

    function test_checkStates() {
        const page = app.pageStack.get(0)
        const headline = findChild(page, "updateHeadline")
        const check = findChild(page, "checkButton")
        const bar = findChild(page, "updateProgress")
        updateBackend.busy = false
        updateBackend.updateAvailable = false
        updateBackend.rebootRequired = false
        updateBackend.checkSucceeded = false
        updateBackend.checkTitle = "Update status unknown"
        compare(headline.text, "Update status unknown")
        updateBackend.checking = true
        updateBackend.checkTitle = "Checking for updates…"
        compare(headline.text, "Checking for updates…")
        verify(!check.visible && !bar.visible)
        updateBackend.checking = false
        updateBackend.checkTitle = "No internet connection"
        compare(headline.text, "No internet connection")
        verify(check.visible && !bar.visible)
        updateBackend.checkTitle = "Update check failed"
        compare(headline.text, "Update check failed")
        updateBackend.checkSucceeded = true
        updateBackend.checkTitle = "The system is up to date."
        compare(headline.text, "The system is up to date.")
        updateBackend.updateAvailable = true
    }

    function test_notificationContext() {
        app.showUpdates()
        app.requestActivate()
        tryVerify(() => updateBackend.foregroundStatusVisible === ((app.active || Qt.application.state === Qt.ApplicationActive) && app.visible && app.visibility !== Window.Minimized))
        app.showSettings()
        tryCompare(updateBackend, "foregroundStatusVisible", false)
        app.showUpdates()
        tryVerify(() => updateBackend.foregroundStatusVisible === ((app.active || Qt.application.state === Qt.ApplicationActive) && app.visible && app.visibility !== Window.Minimized))
        app.hide()
        tryCompare(updateBackend, "foregroundStatusVisible", false)
        app.show()
        app.showUpdates()
        tryVerify(() => updateBackend.foregroundStatusVisible === ((app.active || Qt.application.state === Qt.ApplicationActive) && app.visible && app.visibility !== Window.Minimized))
        app.showMinimized()
        tryCompare(updateBackend, "foregroundStatusVisible", false)
        app.showNormal()
        app.showUpdates()
        tryVerify(() => updateBackend.foregroundStatusVisible === ((app.active || Qt.application.state === Qt.ApplicationActive) && app.visible && app.visibility !== Window.Minimized))
    }

    function test_layout_data() {
        return [
            { tag: "compact", w: 320, h: 480 },
            { tag: "phone", w: 360, h: 800 },
            { tag: "top cutout", w: 412, h: 915, top: 36 },
            { tag: "left cutout", w: 844, h: 480, left: 48 },
            { tag: "right cutout", w: 844, h: 480, right: 48 },
            { tag: "desktop", w: 1280, h: 720 }
        ]
    }

    function test_layout(data) {
        app.width = data.w
        app.height = data.h
        const page = app.pageStack.get(0)
        // Simulate insets supplied by the compositor at the page boundary.
        page.leftPadding = page.padding + (data.left || 0)
        page.rightPadding = page.padding + (data.right || 0)
        page.topPadding = page.padding + (data.top || 0)
        updateBackend.releaseNotes = data.tag === "compact" ? "Release notes ".repeat(120) : ""
        updateBackend.busy = true
        updateBackend.rebootRequired = false
        const bar = findChild(page, "updateProgress")
        const button = findChild(page, "restartButton")
        verify(waitForRendering(bar))
        verify(page.padding > 0)
        tryVerify(() => bar.visible && bar.width > page.width / 2 &&
            bar.mapToItem(page, 0, 0).x >= page.leftPadding &&
            bar.mapToItem(page, bar.width, 0).x <= page.width - page.rightPadding &&
            bar.mapToItem(page, 0, 0).y >= page.topPadding)
        for (const percent of [0, 1, 50, 99, 100]) {
            updateBackend.progress = percent
            compare(bar.position, percent / 100)
            // Some desktop styles draw the entire control in the background.
            if (bar.contentItem) {
                verify(bar.contentItem.x > 0 && bar.contentItem.y > 0)
                verify(bar.contentItem.x + bar.contentItem.width < bar.width)
                verify(bar.contentItem.y + bar.contentItem.height < bar.height)
            }
        }
        // Acquire percentages are measurable; native Install only indicates activity.
        updateBackend.progressIndeterminate = true
        verify(bar.indeterminate)
        updateBackend.progressIndeterminate = false
        updateBackend.busy = false
        updateBackend.updateAvailable = false
        updateBackend.rebootRequired = true
        updateBackend.progress = 100
        verify(!bar.indeterminate)
        compare(bar.position, 1)
        tryVerify(() => button.visible && bar.visible && button.width > 0 &&
            button.mapToItem(page, 0, 0).x === bar.mapToItem(page, 0, 0).x &&
            button.width === bar.width)
        if (updateBackend.releaseNotes.length) {
            const view = page.flickable
            tryVerify(() => view.contentHeight > view.height)
            view.contentY = view.contentHeight - view.height
            verify(button.mapToItem(view, 0, button.height).y <= view.height)
            view.contentY = 0
        }
        updateBackend.rebootRequired = false
        verify(!bar.visible)
        const check = findChild(page, "checkButton")
        tryVerify(() => check.visible && check.width === button.width &&
            check.mapToItem(page, 0, 0).x >= page.leftPadding)
        updateBackend.updateAvailable = true
    }

    function test_settings_data() {
        return test_layout_data()
    }

    function test_settings(data) {
        app.width = data.w
        app.height = data.h
        compare(app.globalDrawer.actions[0].text, qsTranslate("Main", "System update"))
        app.globalDrawer.actions[1].trigger()
        const page = app.pageStack.get(1)
        verify(app.pageStack.globalToolBar.actualStyle !== Kirigami.ApplicationHeaderStyle.Breadcrumb)
        compare(app.pageStack.currentItem.title, qsTranslate("Main", "Settings"))
        page.leftPadding = page.padding + (data.left || 0)
        page.rightPadding = page.padding + (data.right || 0)
        page.topPadding = page.padding + (data.top || 0)
        const column = findChild(page, "settingsContent")
        verify(waitForRendering(column))
        tryVerify(() => column.width > 0 &&
            column.mapToItem(page, 0, 0).x >= page.leftPadding &&
            column.mapToItem(page, column.width, 0).x <= page.width - page.rightPadding &&
            column.mapToItem(page, 0, 0).y >= page.topPadding)
        for (const child of column.visibleChildren) {
            verify(child.x >= 0 && child.x + child.width <= column.width)
        }
        compare(app.pageStack.columnView.columnResizeMode, Kirigami.ColumnView.SingleColumn)
        app.globalDrawer.actions[0].trigger()
        compare(app.pageStack.currentItem.title, qsTranslate("Main", "System update"))
    }
}

