import QtQuick

// QQuickView / QQmlComponent 的根对象: 一个 Item
Rectangle {
    id: root
    width: 800
    height: 600
    color: "#0b1015"

    MemoryTestContent {
        anchors.fill: parent
    }
}
