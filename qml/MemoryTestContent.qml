import QtQuick

// 测试页面内容: 规模固定, 可重复, 用来衡量"一个 QML 页面"的对象树与场景图开销。
Item {
    id: content
    width: 800
    height: 600

    Rectangle {
        anchors.fill: parent
        color: "#101820"
    }

    // 50 个图元
    Repeater {
        model: 50
        Rectangle {
            x: (index % 10) * 74 + 8
            y: Math.floor(index / 10) * 74 + 8
            width: 64
            height: 64
            radius: 6
            color: index % 2 ? "#3a6ea5" : "#2f9e6f"
            border.color: "#40ffffff"
            border.width: 1
        }
    }

    // 20 段文本
    Column {
        x: 8
        y: 400
        spacing: 3
        Repeater {
            model: 20
            Text {
                text: "memory probe line " + (index + 1) + " / sample text for layout"
                color: "#e0e0e0"
                font.pixelSize: 13
            }
        }
    }

    // 200 个委托项, 全部实例化
    GridView {
        id: grid
        x: 8
        y: 120
        width: 780
        height: 270
        cellWidth: 78
        cellHeight: 27
        model: 200
        delegate: Item {
            width: grid.cellWidth
            height: grid.cellHeight
            Rectangle {
                anchors.fill: parent
                anchors.margins: 1
                color: index % 3 === 0 ? "#243447" : "#1b2836"
                Text {
                    anchors.centerIn: parent
                    text: index
                    color: "#9fb3c8"
                    font.pixelSize: 12
                }
            }
        }
    }
}
