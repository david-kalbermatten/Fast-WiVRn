import QtQuick

// The initial page underneath already paints the translucent window
// background (see Main.qml); a second translucent layer on top of it
// would darken every tab that paints one, so the tab pages and the
// wizard's inner page row use this transparent background instead.
Rectangle {
    color: "transparent"
}