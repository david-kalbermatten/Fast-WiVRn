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

    ConnectUsbDialog {
        id: select_usb_device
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

            // Only set the switch value if it has changed, to avoid loops
            if (switch_running.checked != started)
                switch_running.checked = started;

            // Set the visible property here because dismissing the message removes the binding
            if (value == WivrnServer.FailedToStart)
                message_failed_to_start.visible = true;

            if (DashboardSettings.first_run && started) {
                console.log("First run");
                root.pageStack.push(Qt.createComponent("WizardPage.qml").createObject());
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

    pageStack.initialPage: Kirigami.ScrollablePage {
        ColumnLayout {
            anchors.fill: parent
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
                                onTriggered: root.pageStack.push(Qt.createComponent("ApkInstallPage.qml").createObject())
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

                                checked: true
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
                visible: WivrnServer.pairingEnabled && WivrnServer.knownKeys.count > 0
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
                    visible: WivrnServer.knownKeys.count == 0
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
            Item {
                // spacer item
                Layout.fillHeight: true
            }
        }

        actions: [
            Kirigami.Action {
                text: i18n("Wizard")
                icon.name: "tools-wizard-symbolic"
                onTriggered: root.pageStack.push(Qt.createComponent("WizardPage.qml").createObject())
                enabled: root.server_started
            },
            Kirigami.Action {
                text: i18n("Install the app")
                icon.name: "install-symbolic"
                onTriggered: root.pageStack.push(Qt.createComponent("ApkInstallPage.qml").createObject())
                enabled: root.server_started && Adb.adbInstalled
                tooltip: {
                    if (!root.server_started)
                        return "";
                    if (!Adb.adbInstalled)
                        return i18n("ADB is not installed");
                    return "";
                }
            },
            Kirigami.Action {
                text: i18n("Settings")
                icon.name: "settings-configure-symbolic"
                onTriggered: root.pageStack.push(Qt.createComponent("SettingsPage.qml").createObject())
                enabled: root.server_started
            },
            Kirigami.Action {
                text: i18n("About")
                icon.name: "help-about"
                onTriggered: root.pageStack.push(Qt.createComponent("About.qml").createObject())
            },
            Kirigami.Action {
                text: i18n("Troubleshoot")
                icon.name: "help-contents-symbolic"
                onTriggered: root.pageStack.push(Qt.createComponent("TroubleshootPage.qml").createObject())
            }
        ]

        footer: Controls.Label {
            text: i18n("Version %1", ApkInstaller.currentVersion)
            horizontalAlignment: Text.AlignHCenter
            opacity: 0.6
            padding: Kirigami.Units.smallSpacing
        }
    }
}
