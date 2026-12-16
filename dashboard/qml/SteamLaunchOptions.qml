import QtQuick
import QtQuick.Layouts
import QtQuick.Controls as Controls
import org.kde.kirigami as Kirigami
import io.github.wivrn.wivrn

ColumnLayout {
    id: steamOptions
    spacing: Kirigami.Units.smallSpacing

    property bool showManual: !SteamEnv.enabled

    RowLayout {
        Layout.fillWidth: true
        Controls.Switch {
            id: autoSwitch
            text: "Automatic Steam setup (no per-game launch options)"
            checked: SteamEnv.enabled
            enabled: !SteamEnv.busy
            onToggled: {
                const target = checked;
                checked = Qt.binding(function() { return SteamEnv.enabled; });
                SteamEnv.setEnabled(target);
                steamOptions.showManual = !target;
            }
        }
        Kirigami.ContextualHelpButton {
            toolTipText: "Writes ~/.config/environment.d/90-fast-wivrn.conf and applies it to the live systemd --user and D-Bus activation environment. Most desktops pick this up immediately, but if Steam still does not use Fast WiVRn after enabling it, restart Steam once or reboot. Only exposes whichever OpenXR runtime is currently active, so SteamVR and Steam Link VR continue working normally when Fast WiVRn is not connected."
        }
    }

    Kirigami.InlineMessage {
        Layout.fillWidth: true
        visible: SteamEnv.enabled && SteamEnv.activeInSession && !SteamEnv.steamNeedsRestart && SteamEnv.statusMessage.length === 0
        type: Kirigami.MessageType.Positive
        text: "Active. Launch VR games directly from Steam with no per-game launch options. If a game still does not start through Fast WiVRn, restart Steam once or reboot so the desktop session picks up the new environment."
    }

    Kirigami.InlineMessage {
        Layout.fillWidth: true
        visible: SteamEnv.enabled && SteamEnv.steamNeedsRestart && SteamEnv.statusMessage.length === 0
        type: Kirigami.MessageType.Information
        text: "Enabled! Restart Steam once so it picks up the new environment. If Steam still does not use Fast WiVRn afterwards, reboot once."
        actions: [
            Kirigami.Action {
                text: "Restart Steam"
                icon.name: "view-refresh"
                enabled: !SteamEnv.busy
                onTriggered: SteamEnv.restartSteam()
            }
        ]
    }

    Kirigami.InlineMessage {
        Layout.fillWidth: true
        visible: SteamEnv.statusMessage.length > 0
        type: Kirigami.MessageType.Warning
        text: SteamEnv.statusMessage
        showCloseButton: true
    }

    Kirigami.InlineMessage {
        Layout.fillWidth: true
        visible: SteamEnv.enabled && WivrnServer.steamCommand.indexOf("VR_OVERRIDE=") !== -1
        type: Kirigami.MessageType.Information
        text: "OpenXR games work automatically. Because this install puts OpenVR compatibility under /usr, OpenVR-only games still need the VR_OVERRIDE launch option below (so SteamVR is not hijacked while disconnected)."
    }

    Controls.Button {
        flat: true
        visible: SteamEnv.enabled && WivrnServer.steamCommand != ""
        text: steamOptions.showManual ? "Hide manual launch options" : "Show manual launch options"
        onClicked: steamOptions.showManual = !steamOptions.showManual
    }

    ColumnLayout {
        Layout.fillWidth: true
        visible: (steamOptions.showManual || !SteamEnv.enabled || WivrnServer.steamCommand.indexOf("VR_OVERRIDE=") !== -1) && WivrnServer.steamCommand != ""

        Controls.Label {
            text: i18n("For Steam games, right click on the game in Steam, go in Properties > General and paste this in \"Launch options\":")
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }

        RowLayout {
            Controls.TextField {
                text: WivrnServer.steamCommand
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
                readOnly: true
                Controls.ToolTip.text: i18n("Paste this in the Steam launch options for the app you want to start")
                Controls.ToolTip.visible: hovered
                Controls.ToolTip.delay: 1000
            }

            Controls.Button {
                text: i18nc("copy text to the clipboard", "Copy")
                icon.name: "edit-copy-symbolic"
                onClicked: {
                    WivrnServer.copy_steam_command();
                    showPassiveNotification(i18n("Copied Steam launch command"), 2000);
                }
            }
        }
    }
}
