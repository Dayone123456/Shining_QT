import QtQuick

// 图库页: 120 个图元
Item {
    id: root
    width: 900
    height: 640

    Rectangle {
        anchors.fill: parent
        color: "#14181e"
    }

    GridView {
        id: grid
        anchors.fill: parent
        cellWidth: 90
        cellHeight: 90
        model: 120
        delegate: Rectangle {
            width: 84
            height: 84
            radius: 6
            color: Qt.hsla((index * 37) % 360 / 360.0, 0.45, 0.42, 1)
            Text {
                anchors.centerIn: parent
                text: index
                color: "#ffffff"
                font.pixelSize: 14
            }
        }
    }
}
