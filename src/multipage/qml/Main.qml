import QtQuick
import QtQuick.Window
import QtQuick.Controls

// harness 的根对象: 一个 Window + 一个 StackView。
// 页面切换由 C++ 侧 (MultiPageApp) 驱动, 这样切页时机与内存采样能严格对齐。
Window {
    id: root
    width: 900
    height: 640
    visible: true
    title: "Multi-page Memory Harness"
    color: "#16181c"

    StackView {
        id: stack
        objectName: "pageStack"
        anchors.fill: parent
        initialItem: homePage
    }

    Component {
        id: homePage
        PageHome {}
    }

    Component.onCompleted: navigation.attach(stack, root)
}
