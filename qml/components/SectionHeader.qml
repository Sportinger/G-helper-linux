import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../theme"

// Section title with icon on the left and live values on the right
RowLayout {
    property url iconSource
    property string title
    property string info
    Layout.fillWidth: true
    spacing: 7

    Image {
        visible: parent.iconSource.toString() !== ""
        source: parent.iconSource
        sourceSize: Qt.size(20, 20)
        Layout.preferredWidth: 20
        Layout.preferredHeight: 20
    }
    Label {
        text: parent.title
        font.pixelSize: 15
        font.bold: true
        color: Theme.textPrimary
        elide: Text.ElideRight
        Layout.fillWidth: true
    }
    Label {
        text: parent.info
        font.pixelSize: 13
        color: Theme.textSecondary
        visible: text !== ""
    }
}
