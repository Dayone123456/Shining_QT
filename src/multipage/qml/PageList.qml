import QtQuick

// 列表页: 300 个委托项
Item {
    id: root
    width: 900
    height: 640

    Rectangle {
        anchors.fill: parent
        color: "#171b21"
    }

    ListView {
        id: list
        anchors.fill: parent
        model: 300
        delegate: Item {
            width: list.width
            height: 32
            Rectangle {
                anchors.fill: parent
                anchors.margins: 2
                color: index % 2 ? "#222a34" : "#1d242c"
                Text {
                    anchors.centerIn: parent
                    text: "list item " + index
                    color: "#9fb3c8"
                    font.pixelSize: 12
                }
            }
        }
    }
}
