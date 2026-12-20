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

    // Mirror the translucent window background declared by the user's
    // Kvantum theme: main.cpp exposes it as KvWindowBackground (+ a
    // validity bool) when the active kvconfig sets translucent_windows.
    // Qt Quick windows do not go through the Kvantum widget style, so the
    // theme background is assigned in Component.onCompleted (pages created
    // afterwards bind it at creation) and bound directly on the initial
    // page's background, which is created before that assignment runs.
    // When no translucent Kvantum theme is active everything stays on the
    // plain theme default.

    ConnectUsbDialog {
        id: select_usb_device
    }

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

    Component{
        id: error_template
        Kirigami.InlineMessage{
            visible: true
            property string where
            property string message

            Layout.fillWidth: true
            text: where + (where ? "\n" : "") + message
            type: Kirigami.MessageType.Error
            showCloseButton: true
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

    Kirigami.PromptDialog {
        id: rename_headset
        title: i18n("Rename headset")

        property string publicKey
        property alias headset_name: text_field.text

        standardButtons: Kirigami.Dialog.NoButton
        customFooterActions: [
            Kirigami.Action {
                text: i18n("Rename")
                icon.name: "dialog-ok"
                onTriggered: rename_headset.accept()

                enabled: rename_headset.headset_name != ""
            },
            Kirigami.Action {
                text: i18n("Cancel")
                icon.name: "dialog-cancel"
                onTriggered: rename_headset.close()
            }
        ]
        ColumnLayout {
            Controls.TextField {
                id: text_field
                Layout.fillWidth: true
                placeholderText: i18n("Headset name…")
            }
        }

        onAccepted: {
            WivrnServer.rename_key(rename_headset.publicKey, rename_headset.headset_name);
            rename_headset.close();
        }

        Shortcut {
            sequences: ["Enter", "Return"]
            onActivated: rename_headset.accept()
        }

        onAboutToShow: text_field.selectAll()
    }


    width: 900
    height: 800

    // Plain property updated from onServerStatusChanged and Component.onCompleted:
    // a bound property without a NOTIFY signal does not reliably wake up its
    // dependents, which left things like the steam column stuck invisible
    property bool server_started: false

    // Visibility gate for the steam column. Driven imperatively from
    // update_steam_gate() because bindings on items inside a subtree that
    // starts out invisible never re-evaluate again afterwards
    function update_steam_gate() {
        const show = server_started && (WivrnServer.steamCommand != "" || SteamEnv.enabled);
        steam_info.visible = show;
        steam_column.visible = show;
    }
    property bool json_loaded: false
    property bool prev_headset_connected: false
    property date now: new Date()

    Timer {
        interval: 1000
        running: true
        repeat: true
        onTriggered: root.now = new Date();
    }

    Connections {
        target: WivrnServer
        function onSteamCommandChanged() {
            root.update_steam_gate()
        }
    }

    Connections {
        target: SteamEnv
        function onStateChanged() {
            root.update_steam_gate()
        }
    }

    function fuzzy_relative_date(then) {
        var time_difference = (root.now.getTime() - then.getTime()) / 1000;

        if (time_difference < 60)
            return i18np("Last connection: %1 second ago", "Last connection: %1 seconds ago", Math.round(time_difference));
        if (time_difference < 3600)
            return i18np("Last connection: %1 minute ago", "Last connection: %1 minutes ago", Math.round(time_difference / 60));
        if (time_difference < 86400)
            return i18np("Last connection: %1 hour ago", "Last connection: %1 hours ago", Math.round(time_difference / 86400));

        return i18np("Last connection: %1 day ago", "Last connection: %1 days ago", Math.round(time_difference / 86400));
    }

    Connections {
        target: WivrnServer
        function onServerStatusChanged(value) {
            var started = value == WivrnServer.Started;
            root.server_started = started;
            root.update_steam_gate();

            // Set the visible property here because dismissing the message removes the binding
            if (value == WivrnServer.FailedToStart)
                message_failed_to_start.visible = true;

            if (DashboardSettings.first_run && started) {
                console.log("First run");
                root.go_to_tab(1);
                DashboardSettings.first_run = false;
            }
        }

        function onPairingEnabledChanged(value) {
            if (switch_pairing.checked != WivrnServer.pairingEnabled)
                switch_pairing.checked = WivrnServer.pairingEnabled;
        }

        function onServerError(info) {
            console.log(info.where);
            console.log(info.message);
            messages.insert(0, error_template.createObject(
                null,
                {
                    where: info.where,
                    message: info.message
                }
            ));
        }

        function onJsonConfigurationChanged(value) {
            Settings.load(WivrnServer);
        }
    }

    Connections {
        target: Avahi
        function onRunningChanged(value) {
            if (value) {
                if (WivrnServer.serverStatus != WivrnServer.Started) {
                    WivrnServer.start_server();
                    message_failed_to_start.visible = false;
                }
            }
        }
    }

    Component.onCompleted: {
        if (KvWindowBackgroundValid)
            Kirigami.Theme.backgroundColor = KvWindowBackground;
        root.server_started = (WivrnServer.serverStatus == WivrnServer.Started);
        root.update_steam_gate();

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

    pageStack.initialPage: Kirigami.Page {
        // Bind the page background straight to the Kvantum-derived context
        // property: the Kirigami theme singleton's backgroundColor binding
        // proved unreliable for reaching the first paint, while a context
        // property is fixed at load time and needs no notify signal.
        background: Rectangle {
            color: KvWindowBackgroundValid ? KvWindowBackground
                                           : Kirigami.Theme.backgroundColor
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
            function onServerStartedChanged() {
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

                Flickable {
                    id: home_flick
                    contentWidth: width
                    contentHeight: home_column.implicitHeight
                                   + 2 * Kirigami.Units.gridUnit
                    boundsBehavior: Flickable.StopAtBounds
                    // Without clipping, scrolled children paint outside the
                    // viewport and over the TabBar (a later sibling paints on
                    // top); translucent theme backgrounds make that visible.
                    clip: true

                    ColumnLayout {
                        id: home_column
                        // Match the padding Kirigami pages give their
                        // content (see org.kde.kirigami Page.qml) so the
                        // home tab breathes like the other tabs.
                        x: Kirigami.Units.gridUnit
                        y: Kirigami.Units.gridUnit
                        width: home_flick.width - 2 * Kirigami.Units.gridUnit
            Repeater{
                model: ObjectModel {
                    id: messages

                    Kirigami.InlineMessage {
                        Layout.fillWidth: true
                        text: i18n("Fast WiVRn %1 is available (installed %2)", ApkInstaller.updateLatestVersion, ApkInstaller.currentVersion)
                        type: Kirigami.MessageType.Information
                        visible: ApkInstaller.updateAvailable
                        actions: [
                            Kirigami.Action {
                                text: i18n("Release page")
                                onTriggered: Qt.openUrlExternally("https://github.com/david-kalbermatten/Fast-WiVRn/releases/tag/v" + ApkInstaller.updateLatestVersion)
                            },
                            Kirigami.Action {
                                text: i18n("Install the app")
                                onTriggered: root.go_to_tab(2)
                            },
                            Kirigami.Action {
                                text: i18n("Dismiss")
                                onTriggered: ApkInstaller.dismissUpdate()
                            }
                        ]
                    }

                    Kirigami.InlineMessage {
                        Layout.fillWidth: true
                        text: i18n("Avahi daemon is not installed")
                        type: Kirigami.MessageType.Warning
                        showCloseButton: true
                        visible: DashboardSettings.show_system_checks && !Avahi.installed && !Avahi.running
                    }

                    Kirigami.InlineMessage {
                        Layout.fillWidth: true
                        text: i18n("Avahi daemon is not started")
                        type: Kirigami.MessageType.Warning
                        showCloseButton: true
                        visible: DashboardSettings.show_system_checks && Avahi.installed && !Avahi.running
                        actions: [
                            Kirigami.Action {
                                visible: Avahi.canStart
                                text: i18n("Fix it")
                                onTriggered: Avahi.start()
                            }
                        ]
                    }

                    Kirigami.InlineMessage {
                        Layout.fillWidth: true
                        text: i18n("Firewall may not allow port 9757")
                        type: Kirigami.MessageType.Warning
                        showCloseButton: true
                        visible: DashboardSettings.show_system_checks && Firewall.needSetup && Settings.port == Settings.default_port
                        actions: [
                            Kirigami.Action {
                                text: i18n("Fix it")
                                onTriggered: Firewall.doSetup()
                            }
                        ]
                    }

                    Kirigami.InlineMessage {
                        Layout.fillWidth: true
                        text: i18n("NVIDIA GPUs require at least driver version 565.77, current version is %1", VulkanInfo.driverVersion)
                        type: Kirigami.MessageType.Error
                        showCloseButton: true
                        visible: VulkanInfo.driverId == "NvidiaProprietary" && VulkanInfo.driverVersionCode < 2371043328 /* Version 565.77 */
                        actions: [
                            Kirigami.Action {
                                text: i18n("More info")
                                onTriggered: Qt.openUrlExternally("https://github.com/WiVRn/WiVRn/issues/180")
                            }
                        ]
                    }

                    Kirigami.InlineMessage {
                        Layout.fillWidth: true
                        text: Settings.flatpak ? i18n("Vulkan drivers cannot be found, you may need to run \"flatpak update\"") : i18n("Vulkan drivers cannot be found")
                        type: Kirigami.MessageType.Warning
                        showCloseButton: true
                        visible: DashboardSettings.show_system_checks && (VulkanInfo.type == VulkanInfo.SoftGPU || VulkanInfo.type == VulkanInfo.NoGPU)
                    }

                    Kirigami.InlineMessage {
                        Layout.fillWidth: true
                        text: i18n("Use the Mesa (radv) driver for AMD GPUs\nHardware encoding with vaapi does not work with AMDVLK and AMDGPU-PRO")
                        type: Kirigami.MessageType.Warning
                        showCloseButton: true
                        visible: VulkanInfo.driverId == "AmdProprietary" || VulkanInfo.driverId == "AmdOpenSource"
                    }

                    Kirigami.InlineMessage {
                        Layout.fillWidth: true
                        text: i18n("No OpenVR compatibility detected, Steam games won't be able to load VR.\nInstall xrizer or OpenComposite.")
                        type: Kirigami.MessageType.Warning
                        showCloseButton: true
                        visible: WivrnServer.openVRCompat.length == 0 && Settings.openvr == ""
                    }

                    Kirigami.InlineMessage {
                        Layout.fillWidth: true
                        text: i18n("Steam is installed as a snap. Snaps are not compatible with WiVRn.")
                        type: Kirigami.MessageType.Warning
                        showCloseButton: true
                        visible: DashboardSettings.show_system_checks && Steam.snap
                    }

                    Kirigami.InlineMessage {
                        Layout.fillWidth: true
                        text: i18n("Steam is installed as a flatpak but does not have sufficient permissions.")
                        type: Kirigami.MessageType.Warning
                        showCloseButton: true
                        visible: DashboardSettings.show_system_checks && Steam.flatpakNeedPerm
                        actions: [
                            Kirigami.Action {
                                text: i18n("Fix it")
                                onTriggered: Steam.fixFlatpakPerm()
                            }
                        ]
                    }

                    Kirigami.InlineMessage {
                        id: config_restart
                        Layout.fillWidth: true
                        text: i18n("Restart the server for configuration changes to take effect")
                        type: Kirigami.MessageType.Information
                        showCloseButton: true
                        visible: false
                        actions: [
                            Kirigami.Action {
                                text: i18nc("restart the server", "Restart now")
                                onTriggered: {
                                    WivrnServer.restart_server();
                                    config_restart.visible = false;
                                }
                            }
                        ]
                        Connections {
                            target: Settings
                            function onSettingsChanged() {
                                if (WivrnServer.sessionRunning)
                                    config_restart.visible = true;
                            }
                        }
                        Connections {
                            target: WivrnServer
                            function onServerStatusChanged(value) {
                                config_restart.visible = false;
                            }
                        }
                    }

                    Kirigami.InlineMessage {
                        id: message_failed_to_start
                        Layout.fillWidth: true
                        text: i18n("Server failed to start")
                        type: Kirigami.MessageType.Error
                        showCloseButton: true
                        // visible: WivrnServer.serverStatus == WivrnServer.FailedToStart
                        actions: [
                            Kirigami.Action {
                                text: i18n("Open server logs")
                                onTriggered: WivrnServer.open_server_logs()
                            }
                        ]
                    }
                }
            }

            GridLayout {
                // The status and the steam blocks stack vertically at every
                // width; the layout skips invisible children, so hiding the
                // steam column also drops its cell
                columns: 1

                Layout.leftMargin: Kirigami.Units.largeSpacing
                Layout.rightMargin: Kirigami.Units.largeSpacing
                columnSpacing: 0

                ColumnLayout {
                    id: status_column
                    Layout.alignment: Qt.AlignTop
                    Layout.horizontalStretchFactor: 0
                    spacing: 0
                    RowLayout {
                        spacing: 0

                        Image {
                            source: Qt.resolvedUrl("wivrn.svg")
                            Layout.alignment: Qt.AlignTop
                        }

                        GridLayout {
                            // Plain two-column layout: Kirigami.FormLayout
                            // centers its content inside a stretched form and
                            // stacks every label above its control once the
                            // form gets narrower than the widest unwrapped
                            // message hint, which is not what a status table
                            // next to the logo should do
                            Layout.alignment: Qt.AlignTop
                            Layout.fillWidth: true
                            Layout.horizontalStretchFactor: 1
                            columns: 2
                            columnSpacing: Kirigami.Units.largeSpacing
                            rowSpacing: Kirigami.Units.smallSpacing

                            Kirigami.Heading {
                                text: i18n("Server status")
                                level: 1
                                type: Kirigami.Heading.Type.Primary
                                Layout.columnSpan: 2
                            }

                            Controls.Label {
                                text: i18nc("whether the server is running, displayed in front of a checkbox", "Running")
                                enabled: root.server_started
                            }

                            Controls.Switch {
                                id: switch_running

                                // Track the real server state instead of
                                // defaulting to checked: a hard-coded checked
                                // switch shows the accent color even when the
                                // server never reached the started state.
                                checked: root.server_started
                                onCheckedChanged: {
                                    if (checked && !root.server_started)
                                        WivrnServer.start_server();
                                    else if (!checked && root.server_started)
                                        WivrnServer.stop_server();
                                }
                            }

                            Controls.Label {
                                text: i18nc("whether pairing is enabled, displayed in front of a checkbox", "Pairing")
                                enabled: root.server_started
                            }

                            RowLayout {
                                enabled: root.server_started
                                spacing: Kirigami.Units.largeSpacing

                                Controls.Switch {
                                    id: switch_pairing
                                    onCheckedChanged: {
                                        if (checked && !WivrnServer.pairingEnabled)
                                            WivrnServer.enable_pairing();
                                        else if (!checked && WivrnServer.pairingEnabled)
                                            WivrnServer.disable_pairing();
                                    }
                                }

                                Controls.Label {
                                    visible: WivrnServer.pairingEnabled
                                    text: WivrnServer.pin
                                    font.pointSize: Kirigami.Theme.defaultFont.pointSize * 1.1
                                }
                            }

                            Kirigami.Heading {
                                text: i18n("Headset status")
                                level: 1
                                type: Kirigami.Heading.Type.Primary
                                enabled: root.server_started
                                Layout.columnSpan: 2
                            }

                            Controls.Label {
                                text: i18nc("label for headset name/status under server running switch", "Headset")
                                enabled: root.server_started
                            }

                            RowLayout {
                                enabled: root.server_started
                                spacing: Kirigami.Units.largeSpacing

                                Controls.Label {
                                    text: WivrnServer.headsetConnected ? WivrnServer.systemName : i18n("Not connected")
                                }

                                Controls.Button {
                                    flat: true
                                    text: i18n("Disconnect")
                                    icon.name: "network-disconnect-symbolic"
                                    onClicked: WivrnServer.disconnect_headset()
                                    visible: root.server_started && WivrnServer.headsetConnected
                                }
                            }

                            // ADB status, including network adb
                            Controls.Label {
                                text: i18n("ADB")
                                enabled: root.server_started
                                visible: Adb.adbInstalled
                            }

                            Controls.Label {
                                enabled: root.server_started
                                visible: Adb.adbInstalled
                                Layout.fillWidth: true
                                text: {
                                    if (select_usb_device.connected_headset_count == 0)
                                        return i18n("Not connected");
                                    return select_usb_device.connected_headset_is_network
                                        ? i18n("Connected (wireless)")
                                        : i18n("Connected (USB)");
                                }
                            }

                            // USB mode
                            Controls.Label {
                                text: i18nc("label for USB status or connect button", "USB")
                                enabled: root.server_started
                                visible: Adb.adbInstalled && select_usb_device.connected_headset_usb_count > 0
                            }

                            Controls.Button {
                                flat: true
                                text: i18nc("usb connect button", "Connect (wired)")
                                onClicked: select_usb_device.connect()
                                enabled: root.server_started && !WivrnServer.headsetConnected
                                visible: Adb.adbInstalled && select_usb_device.connected_headset_usb_count > 0
                            }

                            Controls.Label {
                                text: i18nc("label for USB status or connect button", "USB")
                                enabled: root.server_started
                                visible: !Adb.adbInstalled && !WivrnServer.headsetConnected
                            }

                            Controls.Label {
                                text: i18n("ADB is not installed")
                                enabled: root.server_started
                                visible: !Adb.adbInstalled && !WivrnServer.headsetConnected
                                Layout.fillWidth: true
                            }

                            Controls.Label {
                                text: i18nc("label for USB status or connect button", "USB")
                                enabled: root.server_started
                                visible: Adb.adbInstalled && select_usb_device.connected_headset_count == 0 && !WivrnServer.headsetConnected
                            }

                            Controls.Label {
                                text: i18n("No headset is connected or your headset is not in developer mode");
                                enabled: root.server_started
                                visible: Adb.adbInstalled && select_usb_device.connected_headset_count == 0 && !WivrnServer.headsetConnected
                                Layout.fillWidth: true
                                wrapMode: Text.Wrap
                            }
                        }
                    }
                }
                Rectangle {
                    // Subtle separator between the status and the steam block
                    Layout.fillWidth: true
                    implicitHeight: 1
                    color: Kirigami.Theme.disabledTextColor
                    opacity: 0.5
                    Layout.topMargin: Kirigami.Units.largeSpacing
                    Layout.bottomMargin: Kirigami.Units.largeSpacing
                    visible: steam_column.visible
                }
                ColumnLayout {
                    id: steam_column
                    Layout.alignment: Qt.AlignTop
                    spacing: Kirigami.Units.largeSpacing

                    Kirigami.Heading {
                        level: 1
                        type: Kirigami.Heading.Type.Primary
                        wrapMode: Text.WordWrap
                        text: i18n("Steam information")
                    }

                    SteamLaunchOptions {
                        id: steam_info
                        Layout.fillWidth: true
                    }
                }
            }

            Rectangle {
                // Subtle separator before the headset list
                Layout.fillWidth: true
                implicitHeight: 1
                color: Kirigami.Theme.disabledTextColor
                opacity: 0.5
                Layout.leftMargin: Kirigami.Units.largeSpacing
                Layout.rightMargin: Kirigami.Units.largeSpacing
                Layout.topMargin: Kirigami.Units.largeSpacing
            }

            RowLayout {
                Layout.fillWidth: true
                Layout.leftMargin: Kirigami.Units.largeSpacing
                Layout.rightMargin: Kirigami.Units.largeSpacing
                Layout.topMargin: Kirigami.Units.largeSpacing

                Kirigami.Heading {
                    text: i18n("Headsets")
                    level: 1
                    type: Kirigami.Heading.Type.Primary
                }

                Item {
                    Layout.fillWidth: true
                }

                Controls.Button {
                    flat: true
                    text: i18n("Pair a new headset")
                    icon.name: "list-add-symbolic"
                    onClicked: WivrnServer.enable_pairing()
                    enabled: !WivrnServer.pairingEnabled
                }
            }

            Kirigami.InlineMessage {
                Layout.fillWidth: true
                Layout.leftMargin: Kirigami.Units.largeSpacing
                Layout.rightMargin: Kirigami.Units.largeSpacing
                text: i18n("Pairing enabled, PIN: %1", WivrnServer.pin)
                type: Kirigami.MessageType.Information
                visible: WivrnServer.pairingEnabled && WivrnServer.knownKeys.length > 0
                actions: [
                    Kirigami.Action {
                        text: i18n("Disable pairing")
                        onTriggered: WivrnServer.disable_pairing()
                    }
                ]
            }

            ColumnLayout {
                id: headset_list
                Layout.fillWidth: true
                Layout.leftMargin: Kirigami.Units.largeSpacing
                Layout.rightMargin: Kirigami.Units.largeSpacing
                spacing: Kirigami.Units.largeSpacing

                Repeater {
                    model: WivrnServer.knownKeys
                    delegate: headset_delegate
                }

                Kirigami.PlaceholderMessage {
                    Layout.fillWidth: true
                    visible: WivrnServer.knownKeys.length == 0
                    text: WivrnServer.pairingEnabled ? i18n("Start the WiVRn app on your headset and use the PIN: %1", WivrnServer.pin) : i18n("Enable pairing to allow your headset to connect to this computer")
                    helpfulAction: Kirigami.Action {
                        text: i18n("Enable pairing")
                        onTriggered: WivrnServer.enable_pairing()
                        enabled: !WivrnServer.pairingEnabled
                    }
                }
            }

            Component {
                id: headset_delegate
                Kirigami.Card {
                    id: headset
                    Layout.fillWidth: true
                    required property string name
                    required property string publicKey
                    required property bool hasLastConnection
                    required property date lastConnection

                    function open_rename() {
                        rename_headset.publicKey = headset.publicKey;
                        rename_headset.headset_name = headset.name;
                        rename_headset.open();
                    }

                    // Hovering anywhere on the card reveals the rename
                    // button; a handler on the card root covers the whole
                    // delegate, which a MouseArea confined to the name
                    // label would miss
                    HoverHandler {
                        id: card_hover
                    }

                    contentItem: ColumnLayout {
                        Layout.margins: Kirigami.Units.largeSpacing
                        spacing: Kirigami.Units.smallSpacing

                        RowLayout {
                            id: name_row
                            Layout.fillWidth: true
                            spacing: Kirigami.Units.smallSpacing

                            Image {
                                source: Qt.resolvedUrl("Headset.svg")
                                Layout.alignment: Qt.AlignVCenter
                                Layout.preferredWidth: 24
                                Layout.preferredHeight: 24
                            }

                            Controls.Label {
                                id: label_headset_name
                                wrapMode: Text.WordWrap
                                font.pixelSize: 20
                                text: headset.name
                                Layout.alignment: Qt.AlignVCenter

                                MouseArea {
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: headset.open_rename()
                                }
                            }

                            Controls.ToolButton {
                                id: rename_button
                                icon.name: "edit-symbolic"
                                Controls.ToolTip.text: i18n("Rename")
                                visible: card_hover.hovered || rename_button.hovered
                                onClicked: headset.open_rename()
                                Layout.alignment: Qt.AlignVCenter
                            }

                            Item {
                                Layout.fillWidth: true
                            }

                            Controls.ToolButton {
                                icon.name: "network-wired-symbolic"
                                Controls.ToolTip.text: i18nc("adb connect button", "Connect (ADB)")
                                visible: Adb.adbInstalled && WivrnServer.headsetAddress != ""
                                onClicked: Adb.connectNetwork()
                                Layout.alignment: Qt.AlignVCenter
                            }

                            Controls.ToolButton {
                                id: remove_button
                                icon.name: "delete-symbolic"
                                icon.color: remove_button.hovered ? Kirigami.Theme.negativeTextColor : Kirigami.Theme.textColor
                                Controls.ToolTip.text: i18n("Remove")
                                onClicked: WivrnServer.revoke_key(headset.publicKey)
                                Layout.alignment: Qt.AlignVCenter
                            }
                        }

                        Controls.Label {
                            Layout.leftMargin: 24 + Kirigami.Units.smallSpacing
                            wrapMode: Text.Wrap
                            visible: headset.hasLastConnection
                            text: headset.hasLastConnection ? root.fuzzy_relative_date(headset.lastConnection) : ""
                        }

                        Controls.Label {
                            Layout.leftMargin: 24 + Kirigami.Units.smallSpacing
                            wrapMode: Text.Wrap
                            visible: WivrnServer.headsetAddress != ""
                            text: i18n("Last known address: %1", WivrnServer.headsetAddress)
                        }
                    }
                }
            }
                        }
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
