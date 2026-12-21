import QtQuick
import org.kde.kirigami as Kirigami
import io.github.wivrn.wivrn

Kirigami.MenuDialog {
    id: select_usb_device

    property int connected_headset_count: 0
    property string connected_headset_serial: ""
    property bool connected_headset_is_network: false
    property int connected_headset_usb_count: 0

    title: i18n("Select your headset")
    showCloseButton: true

    Connections {
        target: Adb

        function onRowsInserted() {
            select_usb_device.connected_devices_changed();
        }

        function onRowsRemoved() {
            select_usb_device.connected_devices_changed();
        }

        function onDataChanged() {
            select_usb_device.connected_devices_changed();
        }
    }

    Component {
        id: usb_device_component
        Kirigami.Action {
            property string serial
            property string label

            text: label
            onTriggered: Adb.startUsbConnection(serial, WivrnServer.pin)
        }
    }

    Component.onCompleted: select_usb_device.connected_devices_changed()

    actions: []

    function connect() {
        if (select_usb_device.connected_headset_usb_count == 1 && select_usb_device.connected_headset_serial != "") {
            Adb.startUsbConnection(select_usb_device.connected_headset_serial, WivrnServer.pin);
        } else {
            select_usb_device.open();
        }
    }

    function connected_devices_changed() {
        var n = Adb.rowCount();
        var nb_found = 0;
        var nb_usb = 0;
        var is_network = false;
        var usb_serial = "";

        select_usb_device.actions.length = 0;

        for (var i = 0; i < n; i++) {
            var serial = Adb.data(Adb.index(i, 0), Adb.RoleSerial);
            var isWivrnInstalled = Adb.data(Adb.index(i, 0), Adb.RoleIsWivrnInstalled);
            var manufacturer = Adb.data(Adb.index(i, 0), Adb.RoleManufacturer);
            var model = Adb.data(Adb.index(i, 0), Adb.RoleModel);
            var isNetwork = Adb.data(Adb.index(i, 0), Adb.RoleIsNetwork);

            if (!isWivrnInstalled)
                continue;

            nb_found++;

            if (isNetwork) {
                is_network = true;
                continue;
            }

            // Only wired devices belong in the wired connect dialog; more
            // than one leaves the choice to the dialog itself.
            nb_usb++;
            if (nb_usb == 1)
                usb_serial = serial;
            else
                usb_serial = "";

            select_usb_device.actions.push(usb_device_component.createObject(select_usb_device, {
                "label": manufacturer + " " + model,
                "serial": serial
            }));
        }

        select_usb_device.connected_headset_count = nb_found;
        select_usb_device.connected_headset_is_network = is_network;
        select_usb_device.connected_headset_usb_count = nb_usb;
        select_usb_device.connected_headset_serial = usb_serial;

        if (DashboardSettings.auto_connect_usb && nb_usb == 1 && usb_serial != "" && !WivrnServer.headsetConnected) {
            Adb.startUsbConnection(usb_serial, WivrnServer.pin);
        }
    }
}