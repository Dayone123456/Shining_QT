import QtQuick
import QtQuick.Window

// QQmlApplicationEngine 的根对象: 一个 Window
Window {
    id: win
    width: 800
    height: 600
    visible: true
    title: "QML Memory Test Page"

    MemoryTestContent {
        anchors.fill: parent
    }
}
