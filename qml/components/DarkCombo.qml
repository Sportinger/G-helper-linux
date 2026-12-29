import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../theme"

// G-Helper style dropdown. Bind selectedIndex instead of currentIndex: it
// stays correct when the list changes or when a choice is refused.
ComboBox {
    id: combo
    property int selectedIndex: -1

    function sync() { currentIndex = selectedIndex }
    onSelectedIndexChanged: sync()
    onModelChanged: Qt.callLater(sync)
    onActivated: Qt.callLater(sync)
    Component.onCompleted: sync()

    Layout.preferredHeight: 32
    font.pixelSize: 13

    background: Rectangle {
        radius: 5
        color: combo.hovered ? Theme.buttonHover : Theme.buttonBackground
    }
    contentItem: Label {
        text: combo.displayText
        color: Theme.textPrimary
        font: combo.font
        verticalAlignment: Text.AlignVCenter
        leftPadding: 8
        rightPadding: 18
        elide: Text.ElideRight
    }
    indicator: Label {
        x: combo.width - width - 8
        anchors.verticalCenter: parent.verticalCenter
        text: "▾"
        color: Theme.textSecondary
        font.pixelSize: 12
    }
    delegate: ItemDelegate {
        id: entry
        required property int index
        width: ListView.view ? ListView.view.width : 0
        height: 30
        highlighted: combo.highlightedIndex === index
        contentItem: Label {
            text: combo.textAt(entry.index)
            color: entry.index === combo.currentIndex ? Theme.accentLight : Theme.textPrimary
            font: combo.font
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }
        background: Rectangle {
            radius: 4
            color: entry.highlighted ? Theme.buttonHover : "transparent"
        }
    }
    popup: Popup {
        y: combo.height + 2
        width: Math.max(combo.width, 130)
        height: Math.min(contentItem.implicitHeight + 8, 300)
        padding: 4
        contentItem: ListView {
            clip: true
            implicitHeight: contentHeight
            model: combo.popup.visible ? combo.delegateModel : null
            currentIndex: combo.highlightedIndex
            boundsBehavior: Flickable.StopAtBounds
        }
        background: Rectangle {
            radius: 6
            color: Theme.controlBackground
            border.color: Theme.borderHover
        }
    }
}
