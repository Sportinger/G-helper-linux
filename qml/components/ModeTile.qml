import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../theme"

// Big G-Helper style button: icon above label, coloured border when selected
Rectangle {
    id: tile
    property string label
    property url iconSource
    property bool selected: false
    property bool pending: false      // queued for the next restart
    property color selectedColor: Theme.accent
    property bool tileEnabled: true
    property string tooltip: ""
    signal clicked()

    Layout.fillWidth: true
    Layout.preferredWidth: 1
    Layout.preferredHeight: 64
    radius: 7
    color: selected ? Qt.tint(Theme.buttonBackground, Theme.colorWithAlpha(selectedColor, 0.18))
         : tileMouse.containsMouse && tileEnabled ? Theme.buttonHover : Theme.buttonBackground
    border.width: selected || pending ? 2 : 0
    Behavior on color { ColorAnimation { duration: Theme.animationFast } }
    border.color: selected ? selectedColor : Theme.colorCustom
    opacity: tileEnabled ? 1.0 : 0.4

    Column {
        anchors.centerIn: parent
        spacing: 5

        Image {
            anchors.horizontalCenter: parent.horizontalCenter
            visible: tile.iconSource.toString() !== ""
            source: tile.iconSource
            sourceSize: Qt.size(22, 22)
        }
        Label {
            anchors.horizontalCenter: parent.horizontalCenter
            text: tile.label
            font.pixelSize: 13
            font.bold: tile.selected
            color: Theme.textPrimary
        }
    }

    MouseArea {
        id: tileMouse
        anchors.fill: parent
        hoverEnabled: true
        enabled: tile.tileEnabled
        cursorShape: Qt.PointingHandCursor
        onClicked: tile.clicked()
        ToolTip.visible: containsMouse && tile.tooltip !== ""
        ToolTip.delay: 700
        ToolTip.text: tile.tooltip
    }
}
