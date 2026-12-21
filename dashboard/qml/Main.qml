import QtCore as Core
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls as Controls
import Qt.labs.platform
import org.kde.kirigami as Kirigami

import io.github.wivrn.wivrn

Kirigami.ApplicationWindow {
    id: root
    title: "Fast WiVRn"
    visible: !Autostart.startMinimized
    // Clear the window surface to transparent so a translucent theme
    // background composites over the desktop (as Kvantum-styled widgets
    // apps do) instead of over an opaque clear color.
    color: "transparent"

    // Window transparency is an explicit setting (DashboardSettings.
    // translucent_window, toggled in the settings page): when on, the
    // window background is the palette color at 80 percent opacity (see
    // window_background) and the theme background is kept in step for the
    // pages that paint it; the compositor blur hint follows in
    // WindowEffects. When off everything stays on the plain theme default.

    // Kate-style navigation tabs: no chip background, plain icon+text
    // content (icon at the text's line height), a highlight underline on
    // the checked tab, a gray underline on hover and a thin vertical
    // separator between tabs. The desktop style paints label and icon
    // into its background item, so both are provided here once the
    // background is gone.
    component NavTab: Controls.TabButton {
        id: navTab

        // The last tab must not paint a trailing separator.
        property bool lastTab: false

        background: null

        // Size the tab tightly around its content so the separator lands
        // in the middle of the gap between two tabs, with an equal
        // margin on either side. The margin is what gives the tabs room
        // to breathe.
        implicitWidth: navContent.implicitWidth
                       + 2 * Kirigami.Units.gridUnit

        contentItem: Item {
            implicitWidth: navContent.implicitWidth
            implicitHeight: navContent.implicitHeight

            RowLayout {
                id: navContent
                anchors.centerIn: parent
                spacing: Kirigami.Units.smallSpacing

                Kirigami.Icon {
                    visible: navTab.icon.name != ""
                    source: navTab.icon.name
                    implicitWidth: navLabel.implicitHeight
                    implicitHeight: navLabel.implicitHeight
                }

                Controls.Label {
                    id: navLabel
                    text: navTab.text
                    color: navTab.enabled ? Kirigami.Theme.textColor
                                          : Kirigami.Theme.disabledTextColor
                }
            }
        }

        // Underline: highlight color on the checked tab, gray on hover.
        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: 2
            visible: navTab.checked || navTab.hovered
            color: navTab.checked ? Kirigami.Theme.highlightColor
                                  : Kirigami.Theme.disabledTextColor
        }

        // Thin separator towards the next tab. Symbolic icons carry a
        // couple of pixels of transparent padding on their left, which
        // would make the separator look closer to the preceding text
        // than to the following icon; nudge it right to compensate.
        Rectangle {
            anchors.right: parent.right
            anchors.rightMargin: -3
            anchors.verticalCenter: parent.verticalCenter
            width: 1
            height: parent.height / 2
            visible: !navTab.lastTab
            color: Kirigami.Theme.textColor
            opacity: 0.2
        }
    }

    SystemTrayIcon {
        id: systray
        visible: true
        icon.source: Qt.resolvedUrl("wivrn.svg")
        tooltip: "Fast WiVRn"
        onActivated: (reason) => {
            if (reason === SystemTrayIcon.Context)
                return;
            if (root.visible) {
                root.hide();
            } else {
                root.show();
                root.raise();
                root.requestActivate();
            }
        }
        menu: Menu {
            MenuItem {
                text: root.visible ? "Hide Dashboard" : "Show Dashboard"
                onTriggered: {
                    if (root.visible) {
                        root.hide();
                    } else {
                        root.show();
                        root.raise();
                        root.requestActivate();
                    }
                }
            }
            MenuSeparator {}
            MenuItem {
                text: "Quit"
                onTriggered: {
                    if (WivrnServer.ownServer && WivrnServer.sessionRunning) {
                        root.show();
                        root.raise();
                        root.requestActivate();
                        confirm_close.open();
                    } else {
                        Qt.quit();
                    }
                }
            }
        }
    }

    Connections {
        target: Autostart
        function onActivateRequested() {
            root.show();
            root.raise();
            root.requestActivate();
        }
    }

    onClosing: (close) => {
        if (DashboardSettings.minimize_to_tray && systray.available) {
            close.accepted = false;
            root.hide();
        } else if (WivrnServer.ownServer && WivrnServer.sessionRunning) {
            close.accepted = false;
            confirm_close.open();
        } else {
            Qt.quit();
        }
    }

    Kirigami.PromptDialog {
        id: confirm_close
        title: i18n("Quit WiVRn")
        subtitle: i18n("The WiVRn server is active.\nClosing the window will terminate it.")
        iconName: "dialog-warning"
        popupType: Controls.Popup.Native
        standardButtons: Kirigami.Dialog.Ok | Kirigami.Dialog.Cancel
        onAccepted: Qt.quit()
    }

    width: 900
    height: 800

    // Plain property updated from onServerStatusChanged and Component.onCompleted:
    // a bound property without a NOTIFY signal does not reliably wake up its
    // dependents, which left things like the steam column stuck invisible
    property bool server_started: false

    Connections {
        target: WivrnServer
        function onServerStatusChanged(value) {
            var started = value == WivrnServer.Started;
            root.server_started = started;

            if (DashboardSettings.first_run && started) {
                console.log("First run");
                root.go_to_tab(1);
                DashboardSettings.first_run = false;
            }
        }

        function onJsonConfigurationChanged(value) {
            Settings.load(WivrnServer);
        }
    }

    Component.onCompleted: {
        // Freeze the true palette color before the theme background is
        // overwritten for the first time (see opaque_background above).
        opaque_background = Kirigami.Theme.backgroundColor;
        background_frozen = true;
        sync_window_background();

        root.server_started = (WivrnServer.serverStatus == WivrnServer.Started);

        if (WivrnServer.serverStatus == WivrnServer.Stopped)
            WivrnServer.start_server();

        if (DashboardSettings.last_run_version != ApkInstaller.currentVersion) {
            DashboardSettings.last_run_version = ApkInstaller.currentVersion;
        }

        ApkInstaller.checkForUpdate();
    }

    pageStack.globalToolBar.showNavigationButtons: Kirigami.ApplicationHeaderStyle.NoNavigationButtons
    pageStack.defaultColumnWidth: width // Force non-wide mode
    pageStack.interactive: false // Don't let the back/forward mouse button handle the pagestack

    // The global header is only used for pushed secondary pages; the
    // tab shell below is the primary navigation
    pageStack.globalToolBar.style: pageStack.depth > 1 ? Kirigami.ApplicationHeaderStyle.Auto : Kirigami.ApplicationHeaderStyle.None

    function go_to_tab(index) {
        // The tab bar belongs to the initial page, which does not exist
        // yet if a server status change arrives during startup
        if (main_nav != undefined && main_nav != null)
            main_nav.currentIndex = index;
    }

    property int hook_tab: -1

    function try_hook_tab() {
        // Mirror the enabled bindings of the tab buttons: tabs 1-3 are
        // gated on the server (and tab 2 additionally on adb), the rest
        // are always interactive. Assigning currentIndex while the target
        // tab is disabled moves the property, but the TabBar visual only
        // follows a change made while the tab is enabled, so wait.
        if (hook_tab < 0)
            return;
        var interactive = true;
        if (hook_tab >= 1 && hook_tab <= 3)
            interactive = root.server_started;
        if (hook_tab == 2)
            interactive = interactive && Adb.adbInstalled;
        if (!interactive)
            return;
        main_nav.currentIndex = hook_tab;
        hook_tab = -1;
    }

    // Frozen in onCompleted, before anything overwrites the theme
    // background, so switching transparency off restores the true
    // palette color instead of the last translucent one.
    property color opaque_background: Kirigami.Theme.backgroundColor
    property bool background_frozen: false

    property color window_background: DashboardSettings.translucent_window
        ? Qt.rgba(opaque_background.r, opaque_background.g, opaque_background.b, 0.8)
        : opaque_background;

    function sync_window_background() {
        // Keep every page that paints the theme background in step with
        // the shell background, and follow the setting with the blur
        // hint (a no-op until the window exists; see WindowEffects).
        Kirigami.Theme.backgroundColor = window_background;
        WindowEffects.apply_transparency(DashboardSettings.translucent_window);
    }

    onWindow_backgroundChanged: {
        if (background_frozen)
            sync_window_background();
    }

    Connections {
        target: WindowEffects
        function onWindowReady() {
            WindowEffects.apply_transparency(DashboardSettings.translucent_window);
        }
    }

    pageStack.initialPage: Kirigami.Page {
        // The shell background carries the window transparency (see
        // window_background above); the tab pages paint transparent on
        // top of it instead of stacking another translucent layer.
        background: Rectangle {
            color: root.window_background
        }

        // Debug hook to open a specific tab directly, e.g. for screenshots
        // or kiosk setups: --dashboard-tab=N
        Component.onCompleted: {
            const prefix = "--dashboard-tab=";
            const arg = Qt.application.arguments.find(item => item.startsWith(prefix));
            if (arg != undefined) {
                const tab = parseInt(arg.substring(prefix.length));
                // The tab shell has exactly six tabs; TabBar has no count
                // property. Assigning during onCompleted races the TabBar
                // content initialization, so defer by one event loop cycle.
                if (tab >= 0 && tab < 6) {
                    root.hook_tab = tab;
                    tab_hook_timer.start();
                    tab_hook_retry_timer.start();
                }
            }
        }

        Timer {
            id: tab_hook_timer
            interval: 0
            repeat: false
            onTriggered: root.try_hook_tab()
        }

        // The server-started change signal can fire before the gated tab
        // buttons are enabled, which loses the race for a one-shot
        // assignment; poll until the tab switch actually took effect.
        Timer {
            id: tab_hook_retry_timer
            interval: 250
            repeat: true
            onTriggered: {
                if (root.hook_tab < 0) {
                    stop();
                    return;
                }
                root.try_hook_tab();
                if (main_nav.currentIndex == root.hook_tab
                    && main_tabs.currentIndex == root.hook_tab)
                {
                    stop();
                }
            }
        }

        // Server-gated tabs stay disabled until the server reports started;
        // retry the hook then so those tabs can be opened from the command
        // line as well.
        Connections {
            target: root
            function onServer_startedChanged() {
                root.try_hook_tab();
            }
        }

        ColumnLayout {
            anchors.fill: parent
            spacing: 0

            Controls.TabBar {
                id: main_nav
                Layout.fillWidth: true

                NavTab {
                    text: i18n("Home")
                    icon.name: "user-home-symbolic"
                }

                NavTab {
                    text: i18n("Wizard")
                    icon.name: "tools-wizard-symbolic"
                    enabled: root.server_started
                }

                NavTab {
                    text: i18n("Install the app")
                    icon.name: "install-symbolic"
                    enabled: root.server_started && Adb.adbInstalled
                }

                NavTab {
                    text: i18n("Settings")
                    icon.name: "settings-configure-symbolic"
                    enabled: root.server_started
                }

                NavTab {
                    text: i18n("About")
                    icon.name: "help-about-symbolic"
                }

                NavTab {
                    text: i18n("Troubleshoot")
                    icon.name: "help-contents-symbolic"
                    lastTab: true
                }
            }

            StackLayout {
                id: main_tabs
                Layout.fillWidth: true
                Layout.fillHeight: true
                currentIndex: main_nav.currentIndex

                HomePage {
                    server_started: root.server_started
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                }

                // Loaders stay inactive until their tab is opened, so the
                // pages keep the old push semantics (fresh instance and
                // fresh settings on open) and no page work runs at startup.
                // The source is bound to active as well: a static source
                // would instantiate every page at startup, before the
                // Kvantum-derived theme assignment in onCompleted runs,
                // and the pages would freeze the pre-assignment color.
                Loader {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    active: main_tabs.currentIndex == 1
                    source: active ? "WizardPage.qml" : ""
                }

                Loader {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    active: main_tabs.currentIndex == 2
                    source: active ? "ApkInstallPage.qml" : ""
                }

                Loader {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    active: main_tabs.currentIndex == 3
                    source: active ? "SettingsPage.qml" : ""
                }

                Loader {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    active: main_tabs.currentIndex == 4
                    source: active ? "About.qml" : ""
                }

                Loader {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    active: main_tabs.currentIndex == 5
                    source: active ? "TroubleshootPage.qml" : ""
                }
            }

            Kirigami.Separator {
                Layout.fillWidth: true
            }

            // Thin status bar: live server/headset state on the left, the
            // version on the right.
            RowLayout {
                Layout.fillWidth: true
                Layout.leftMargin: Kirigami.Units.largeSpacing
                Layout.rightMargin: Kirigami.Units.largeSpacing
                spacing: Kirigami.Units.largeSpacing

                Controls.Label {
                    text: WivrnServer.serverStatus == WivrnServer.Started
                        ? (WivrnServer.headsetConnected
                            ? i18n("Server running, headset connected")
                            : i18n("Server running, waiting for headset"))
                        : i18n("Server stopped")
                    opacity: 0.6
                }

                Item {
                    Layout.fillWidth: true
                }

                Controls.Label {
                    text: i18n("Version %1", ApkInstaller.currentVersion)
                    opacity: 0.6
                }
            }
        }
    }
}
