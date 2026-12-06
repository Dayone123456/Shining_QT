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

    // 供 C++ 侧驱动的页面切换入口。
    // 注意: StackView 的 QML 接口只暴露 JS 可调用的 push(url) / replace(url) 重载,
    // C++ 侧 invokeMethod("push", Q_ARG(QObject*, item)) 匹配不到任何重载,
    // QML 引擎会报 "No such method StackView::push(QObject *)"。
    // 所以统一走这个 QML 函数, 用 replace() 让旧页真正被销毁 (正常路径)。
    function navigate(pageUrl) {
        stack.replace(pageUrl)
    }

    Component.onCompleted: navigation.attach(stack, root)
}
