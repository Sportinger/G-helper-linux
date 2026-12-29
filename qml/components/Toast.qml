import QtQuick
import QtQuick.Controls
import "../theme"

// Short message at the bottom of a window
Rectangle {
    id: toast
    property string message: ""

    anchors.horizontalCenter: parent.horizontalCenter
    width: Math.min(parent.width - 32, label.implicitWidth + 32)
    height: label.implicitHeight + 20
    radius: 6
    color: Theme.error
    visible: opacity > 0
    opacity: 0
    z: 100

    function show(text, background) {
        message = text
        color = background
        opacity = 1
        timer.restart()
    }

    Behavior on opacity { NumberAnimation { duration: 200 } }

    Label {
        id: label
        anchors.centerIn: parent
        width: Math.min(implicitWidth, toast.parent.width - 64)
        text: toast.message
        wrapMode: Text.WordWrap
        color: "white"
    }
    Timer {
        id: timer
        interval: 5000
        onTriggered: toast.opacity = 0
    }
    MouseArea {
        anchors.fill: parent
        onClicked: toast.opacity = 0
    }
}
