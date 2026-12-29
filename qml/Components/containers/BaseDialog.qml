import QtQuick 2.15
import QtQuick.Controls 2.15
import DataSafebox.Theme 1.0 as Theme

Popup {
    id: root

    property string title: ""
    property int dialogWidth: 500
    property bool showCloseButton: true
    default property alias content: contentContainer.data

    signal closeRequested

    width: dialogWidth
    implicitHeight: dialogBg.implicitHeight
    modal: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    x: parent ? (parent.width - width) / 2 : 0
    y: parent ? (parent.height - height) / 2 : 0

    background: null
    padding: 0

    onOpened: {
        if (typeof WindowFocusHelper !== "undefined" && WindowFocusHelper)
            WindowFocusHelper.restoreFocus();
    }

    Rectangle {
        id: dialogBg
        width: root.dialogWidth
        height: root.height
        implicitHeight: dialogLayout.implicitHeight + 48
        radius: 10
        color: Theme.Colors.backgroundWhite
        border.color: Qt.rgba(0, 0, 0, 0.1)
        border.width: 1

        Column {
            id: dialogLayout
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: 24
            spacing: 16

            Item {
                visible: root.title !== ""
                width: parent.width
                height: visible ? 28 : 0

                Text {
                    id: titleText
                    anchors.left: parent.left
                    anchors.right: closeButton.visible ? closeButton.left : parent.right
                    anchors.rightMargin: closeButton.visible ? 8 : 0
                    anchors.verticalCenter: parent.verticalCenter
                    text: root.title
                    font.pixelSize: Theme.Typography.h2
                    font.weight: Font.Bold
                    color: Theme.Colors.textHeading
                    elide: Text.ElideRight
                }

                Rectangle {
                    id: closeButton
                    visible: root.showCloseButton
                    width: 32
                    height: 32
                    // 图标视觉宽 14px，左右各留 9px 热区；向外偏移 9px 使视觉 × 右边缘
                    // 仍与下方内容右对齐，同时扩大右上角可点击与 hover 热区。
                    anchors.right: parent.right
                    anchors.rightMargin: -9
                    anchors.verticalCenter: titleText.verticalCenter
                    radius: 8
                    color: closeBtnHover.pressed ? "#E2E8F0" : (closeBtnHover.containsMouse ? "#EEF2F6" : Qt.rgba(238 / 255, 242 / 255, 246 / 255, 0))

                    Behavior on color {
                        ColorAnimation {
                            duration: 120
                        }
                    }

                    Item {
                        anchors.centerIn: parent
                        width: 14
                        height: 14

                        property color strokeColor: (closeBtnHover.containsMouse || closeBtnHover.pressed) ? Theme.Colors.textHeading : Theme.Colors.textCaption

                        Behavior on strokeColor {
                            ColorAnimation {
                                duration: 120
                            }
                        }

                        Rectangle {
                            anchors.centerIn: parent
                            width: 17
                            height: 1.75
                            radius: 0.875
                            rotation: 45
                            antialiasing: true
                            color: parent.strokeColor
                        }

                        Rectangle {
                            anchors.centerIn: parent
                            width: 17
                            height: 1.75
                            radius: 0.875
                            rotation: -45
                            antialiasing: true
                            color: parent.strokeColor
                        }
                    }

                    MouseArea {
                        id: closeBtnHover
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            root.closeRequested();
                            root.close();
                        }
                    }
                }
            }

            Item {
                id: contentContainer
                width: parent.width
                implicitHeight: childrenRect.height
                height: implicitHeight
            }
        }
    }
}
