import QtQuick

// 重页面: 800 个图元 + 大量文本, 用来放大"页面对象树"的体积
Item {
    id: root
    width: 900
    height: 640

    Rectangle {
        anchors.fill: parent
        color: "#101418"
    }

    GridView {
        id: grid
        anchors.fill: parent
        cellWidth: 40
        cellHeight: 40
        model: 800
        delegate: Rectangle {
            width: 36
            height: 36
            color: index % 2 ? "#2b3a4d" : "#22303d"
        }
    }

    Column {
        x: 8
        y: 8
        spacing: 2
        Repeater {
            model: 40
            Text {
                text: "heavy payload line " + (index + 1)
                color: "#b8c6d4"
                font.pixelSize: 12
            }
        }
    }
}
