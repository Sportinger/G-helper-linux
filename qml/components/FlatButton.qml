import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../theme"

// Flat dark button like G-Helper's "Color" / "Extra" / "Quit"
Rectangle {
    id: flat
    property string text
    property url iconSource: ""
    property color swatch: "transparent"
    property bool showSwatch: false
    signal clicked()

    Layout.preferredHeight: 32
    radius: 5
    color: flatMouse.containsMouse && enabled ? Theme.buttonHover : Theme.buttonBackground
    opacity: enabled ? 1.0 : 0.4

    RowLayout {
        anchors.centerIn: parent
        spacing: 8
        Image {
            visible: flat.iconSource.toString() !== ""
            source: flat.iconSource
            sourceSize: Qt.size(16, 16)
        }
        Label {
            text: flat.text
            font.pixelSize: 13
            color: Theme.textPrimary
        }
        Rectangle {
            visible: flat.showSwatch
            width: 16
            height: 16
            color: flat.swatch
            border.color: "#808080"
        }
    }

    MouseArea {
        id: flatMouse
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onClicked: flat.clicked()
    }
}
