import QtQuick

// 首页: 规模中等的静态内容
Item {
    id: root
    width: 900
    height: 640

    Rectangle {
        anchors.fill: parent
        color: "#1b2026"
    }

    Repeater {
        model: 60
        Rectangle {
            x: (index % 10) * 86 + 10
            y: Math.floor(index / 10) * 86 + 10
            width: 76
            height: 76
            radius: 8
            color: index % 2 ? "#3a6ea5" : "#2f9e6f"
            border.color: "#30ffffff"
            border.width: 1
        }
    }

    Column {
        x: 12
        y: 540
        spacing: 3
        Repeater {
            model: 12
            Text {
                text: "home page row " + (index + 1)
                color: "#c8d2dc"
                font.pixelSize: 13
            }
        }
    }
}
