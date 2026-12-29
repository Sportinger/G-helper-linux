import QtQuick
import QtQuick.Layouts
import "../theme"

// Rounded panel that groups the controls of one topic
Rectangle {
    default property alias content: column.data
    property alias spacing: column.spacing
    property int padding: 14

    Layout.fillWidth: true
    implicitHeight: column.implicitHeight + padding * 2
    radius: 10
    color: Theme.surface

    ColumnLayout {
        id: column
        anchors.fill: parent
        anchors.margins: parent.padding
        spacing: 9
    }
}
