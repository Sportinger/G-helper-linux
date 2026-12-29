import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../theme"

// Slider with G-Helper's blue track
Slider {
    id: slider
    Layout.fillWidth: true
    Layout.preferredHeight: 24

    background: Rectangle {
        x: slider.leftPadding
        y: slider.topPadding + slider.availableHeight / 2 - height / 2
        width: slider.availableWidth
        height: 4
        radius: 2
        color: "#5a5a5a"

        Rectangle {
            width: slider.visualPosition * parent.width
            height: parent.height
            radius: 2
            color: Theme.accent
        }
    }
    handle: Rectangle {
        x: slider.leftPadding + slider.visualPosition * (slider.availableWidth - width)
        y: slider.topPadding + slider.availableHeight / 2 - height / 2
        width: 18
        height: 18
        radius: 9
        color: slider.pressed ? Theme.accentLight : Theme.accent
        border.color: Theme.background
        border.width: 2
    }
}
