import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Effects
import DataSafebox.Theme 1.0 as Theme

Item {
    id: root
    width: parent.width
    height: 56

    property var currentUser: null
    property string currentUserAvatar: ""
    property bool hasUpdateNotification: false
    property int unreadMessageCount: 0
    property bool menuExpanded: false

    signal pageRequested(string page)
    signal feedbackRequested
    signal logoutRequested
    signal checkUpdateClicked
    signal minimizeWindowRequested

    function collapseMenu() {
        menuExpanded = false;
    }

    // 底部用户栏：始终固定在最下方，点击展开/收回上方抽屉菜单，避免双击误触退出登录。
    // 收起未悬停时使用同色相全透明而非 "transparent" (#00000000)，避免 ColorAnimation 插值经过暗灰色导致闪烁。
    Rectangle {
        id: userProfileBar
        anchors.fill: parent
        z: 2
        color: userProfileToggleArea.containsMouse ? Theme.Colors.secondary : (root.menuExpanded ? "white" : Qt.rgba(Theme.Colors.secondary.r, Theme.Colors.secondary.g, Theme.Colors.secondary.b, 0))

        Behavior on color {
            ColorAnimation {
                duration: 120
            }
        }

        Rectangle {
            anchors.top: parent.top
            anchors.left: parent.left
            anchors.right: parent.right
            height: 1
            color: Qt.rgba(0, 0, 0, 0.1)
            visible: !userMenuClip.visible
        }

        Row {
            id: userProfileRow
            anchors.left: parent.left
            anchors.leftMargin: 12
            anchors.verticalCenter: parent.verticalCenter
            spacing: 12

            Item {
                width: 32
                height: 32

                Rectangle {
                    anchors.fill: parent
                    radius: 16
                    color: Theme.Colors.accent
                }

                Image {
                    anchors.centerIn: parent
                    width: 16
                    height: 16
                    source: "qrc:/icons/icon-user-avatar.svg"
                    fillMode: Image.PreserveAspectFit
                    visible: !sidebarAvatarEffect.visible
                }

                // AnimatedImage 支持动态 GIF 以及 PNG/JPG/SVG 等静态头像，
                // 配合 MultiEffect 圆形遮罩替代原只能截取首帧的 Canvas。
                AnimatedImage {
                    id: sidebarAvatarImage
                    anchors.fill: parent
                    source: root.currentUserAvatar
                    fillMode: Image.PreserveAspectFit
                    clip: true
                    smooth: true
                    playing: root.visible && root.currentUserAvatar !== ""
                    visible: false
                }

                Rectangle {
                    id: sidebarAvatarMask
                    anchors.fill: parent
                    radius: width / 2
                    visible: false
                    layer.enabled: true
                    layer.smooth: true
                }

                MultiEffect {
                    id: sidebarAvatarEffect
                    anchors.fill: parent
                    source: sidebarAvatarImage
                    maskEnabled: true
                    maskSource: sidebarAvatarMask
                    visible: root.currentUserAvatar !== "" && sidebarAvatarImage.status === AnimatedImage.Ready
                }
            }

            Text {
                id: sidebarUserNameText
                width: 111
                anchors.verticalCenter: parent.verticalCenter
                text: {
                    if (!root.currentUser)
                        return "";
                    return root.currentUser.displayName || root.currentUser.userName || "";
                }
                font.pixelSize: Theme.Typography.body
                font.weight: Font.Normal
                color: Theme.Colors.textLabel
                lineHeight: 20
                lineHeightMode: Text.FixedHeight
                maximumLineCount: 1
                elide: Text.ElideMiddle
                readonly property bool isOverflow: implicitWidth > width
                property bool showTooltip: userProfileToggleArea.containsMouse && sidebarUserNameText.isOverflow && userProfileToggleArea.mouseX >= (userProfileRow.x + sidebarUserNameText.x) && userProfileToggleArea.mouseX <= (userProfileRow.x + sidebarUserNameText.x + sidebarUserNameText.width)

                Rectangle {
                    visible: parent.showTooltip
                    width: Math.min(sidebarUserNameTooltipText.implicitWidth + 16, 400)
                    height: 28
                    color: Theme.Colors.tooltipBackground
                    radius: 4
                    z: 1000
                    y: -height - 8
                    x: -8

                    Text {
                        id: sidebarUserNameTooltipText
                        anchors.centerIn: parent
                        text: parent.parent.text
                        font.pixelSize: Theme.Typography.caption
                        color: "white"
                        maximumLineCount: 1
                        elide: Text.ElideRight
                    }

                    Canvas {
                        width: 10
                        height: 5
                        anchors.top: parent.bottom
                        anchors.left: parent.left
                        anchors.leftMargin: 10
                        onPaint: {
                            var ctx = getContext("2d");
                            ctx.reset();
                            ctx.fillStyle = Theme.Colors.tooltipBackground;
                            ctx.beginPath();
                            ctx.moveTo(0, 0);
                            ctx.lineTo(5, 5);
                            ctx.lineTo(10, 0);
                            ctx.closePath();
                            ctx.fill();
                        }
                    }
                }
            }

            Image {
                width: 16
                height: 16
                anchors.verticalCenter: parent.verticalCenter
                source: "qrc:/icons/icon-dropdown-arrow.svg"
                fillMode: Image.PreserveAspectFit
                rotation: root.menuExpanded ? 0 : 180

                Behavior on rotation {
                    NumberAnimation {
                        duration: 200
                        easing.type: Easing.OutCubic
                    }
                }
            }
        }

        BadgeIndicator {
            opacity: !root.menuExpanded && count > 0 ? 1 : 0
            visible: opacity > 0
            // 右对齐固定右边缘, 角标随位数向左增长, 避免多位数时遮挡右侧下拉箭头
            x: 177 - width
            anchors.verticalCenter: parent.verticalCenter
            count: root.unreadMessageCount

            Behavior on opacity {
                NumberAnimation {
                    duration: 150
                    easing.type: Easing.OutQuad
                }
            }
        }

        MouseArea {
            id: userProfileToggleArea
            anchors.fill: parent
            cursorShape: Qt.PointingHandCursor
            hoverEnabled: true
            onClicked: root.menuExpanded = !root.menuExpanded
        }
    }

    // 上拉菜单抽屉：位于底部用户栏正上方，展开时平滑向上抽出，收回时平滑向下收起。
    Item {
        id: userMenuClip
        z: 1
        width: parent.width
        height: root.menuExpanded ? userMenu.height : 0
        anchors.bottom: userProfileBar.top
        anchors.left: parent.left
        clip: true
        visible: height > 0

        Behavior on height {
            NumberAnimation {
                duration: root.menuExpanded ? 220 : 170
                easing.type: root.menuExpanded ? Easing.OutCubic : Easing.InOutQuad
            }
        }

        Rectangle {
            id: userMenu
            width: parent.width
            height: userMenuContent.height
            anchors.top: parent.top
            anchors.left: parent.left
            color: "white"
            border.color: Theme.Colors.borderSeparator
            border.width: 1
            opacity: root.menuExpanded ? 1 : 0
            enabled: root.menuExpanded

            Behavior on opacity {
                NumberAnimation {
                    duration: root.menuExpanded ? 180 : 140
                    easing.type: Easing.OutQuad
                }
            }

            Column {
                id: userMenuContent
                width: parent.width

                Rectangle {
                    width: parent.width
                    height: 40
                    color: userInfoMouseArea.containsMouse ? Theme.Colors.secondary : "transparent"

                    Row {
                        anchors.left: parent.left
                        anchors.leftMargin: 16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 12

                        Image {
                            width: 16
                            height: 16
                            anchors.verticalCenter: parent.verticalCenter
                            source: "qrc:/icons/icon-user-avatar.svg"
                            fillMode: Image.PreserveAspectFit
                        }

                        Text {
                            text: qsTr("User Info")
                            font.pixelSize: Theme.Typography.body
                            color: Theme.Colors.textMenu
                            anchors.verticalCenter: parent.verticalCenter
                        }
                    }

                    MouseArea {
                        id: userInfoMouseArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            Qt.openUrlExternally(AppConfig.userCenterUrl());
                            root.minimizeWindowRequested();
                        }
                    }
                }

                Rectangle {
                    width: parent.width
                    height: 40
                    color: billMenuArea.containsMouse ? Theme.Colors.secondary : "transparent"

                    Row {
                        anchors.left: parent.left
                        anchors.leftMargin: 16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 12

                        Image {
                            width: 16
                            height: 16
                            anchors.verticalCenter: parent.verticalCenter
                            source: "qrc:/icons/icon-bill.svg"
                            fillMode: Image.PreserveAspectFit
                        }

                        Text {
                            text: qsTr("My Bills")
                            font.pixelSize: Theme.Typography.body
                            color: Theme.Colors.textMenu
                            anchors.verticalCenter: parent.verticalCenter
                        }
                    }

                    MouseArea {
                        id: billMenuArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: Qt.openUrlExternally(AppConfig.walletUrl())
                    }
                }

                Rectangle {
                    width: parent.width
                    height: 40
                    color: messagesMouseArea.containsMouse ? Theme.Colors.secondary : "transparent"

                    Row {
                        anchors.left: parent.left
                        anchors.leftMargin: 16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 12

                        Image {
                            width: 16
                            height: 16
                            anchors.verticalCenter: parent.verticalCenter
                            source: "qrc:/icons/icon-message.svg"
                            fillMode: Image.PreserveAspectFit
                        }

                        Row {
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: 4

                            Text {
                                text: qsTr("Message")
                                font.pixelSize: Theme.Typography.body
                                color: Theme.Colors.textMenu
                                anchors.verticalCenter: parent.verticalCenter
                            }
                        }
                    }

                    BadgeIndicator {
                        x: 166
                        anchors.verticalCenter: parent.verticalCenter
                        count: root.unreadMessageCount
                    }

                    MouseArea {
                        id: messagesMouseArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: root.pageRequested("messageCenter")
                    }
                }

                Rectangle {
                    width: parent.width
                    height: 40
                    color: settingsMouseArea.containsMouse ? Theme.Colors.secondary : "transparent"

                    Row {
                        anchors.left: parent.left
                        anchors.leftMargin: 16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 12

                        Image {
                            width: 16
                            height: 16
                            anchors.verticalCenter: parent.verticalCenter
                            source: "qrc:/icons/icon-settings.svg"
                            fillMode: Image.PreserveAspectFit
                        }

                        Text {
                            text: qsTr("Settings")
                            font.pixelSize: Theme.Typography.body
                            color: Theme.Colors.textMenu
                            anchors.verticalCenter: parent.verticalCenter
                        }
                    }

                    MouseArea {
                        id: settingsMouseArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: root.pageRequested("settings")
                    }
                }

                Rectangle {
                    width: parent.width
                    height: 40
                    color: customerServiceMenuArea.containsMouse ? Theme.Colors.secondary : "transparent"

                    Row {
                        anchors.left: parent.left
                        anchors.leftMargin: 16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 12

                        Image {
                            width: 16
                            height: 16
                            anchors.verticalCenter: parent.verticalCenter
                            source: "qrc:/icons/icon-help.svg"
                            fillMode: Image.PreserveAspectFit
                        }

                        Text {
                            text: qsTr("View Documentation")
                            font.pixelSize: Theme.Typography.body
                            color: Theme.Colors.textMenu
                            anchors.verticalCenter: parent.verticalCenter
                        }
                    }

                    MouseArea {
                        id: customerServiceMenuArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: Qt.openUrlExternally(AppConfig.helpDocsUrl())
                    }
                }

                Rectangle {
                    id: feedbackMenuItem
                    width: parent.width
                    height: 40
                    color: feedbackMouseArea.containsMouse ? Theme.Colors.secondary : "transparent"

                    Row {
                        anchors.left: parent.left
                        anchors.leftMargin: 16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 12

                        Image {
                            width: 16
                            height: 16
                            anchors.verticalCenter: parent.verticalCenter
                            source: "qrc:/icons/icon-feedback.svg"
                            sourceSize: Qt.size(16, 16)
                            fillMode: Image.PreserveAspectFit
                        }

                        Text {
                            text: qsTr("Feedback")
                            font.pixelSize: Theme.Typography.body
                            color: Theme.Colors.textMenu
                            anchors.verticalCenter: parent.verticalCenter
                        }
                    }

                    MouseArea {
                        id: feedbackMouseArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: root.feedbackRequested()
                    }
                }

                Rectangle {
                    id: updateMenuItem
                    width: parent.width
                    height: 40
                    color: updateMouseArea.containsMouse ? Theme.Colors.secondary : "transparent"
                    opacity: 1.0

                    Row {
                        anchors.left: parent.left
                        anchors.leftMargin: 16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 12

                        Image {
                            width: 16
                            height: 16
                            anchors.verticalCenter: parent.verticalCenter
                            source: "qrc:/icons/icon-about.svg"
                            fillMode: Image.PreserveAspectFit
                        }

                        Text {
                            text: qsTr("About")
                            font.pixelSize: Theme.Typography.body
                            color: Theme.Colors.textMenu
                            anchors.verticalCenter: parent.verticalCenter
                        }
                    }

                    MouseArea {
                        id: updateMouseArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: root.pageRequested("about")
                    }
                }

                Rectangle {
                    width: parent.width
                    height: 1
                    color: Theme.Colors.borderSeparator
                }

                Rectangle {
                    width: parent.width
                    height: 40
                    color: logoutMouseArea.containsMouse ? Theme.Colors.secondary : "transparent"

                    Row {
                        anchors.left: parent.left
                        anchors.leftMargin: 16
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 12

                        Image {
                            width: 16
                            height: 16
                            anchors.verticalCenter: parent.verticalCenter
                            source: "qrc:/icons/icon-logout.svg"
                            fillMode: Image.PreserveAspectFit
                        }

                        Text {
                            text: qsTr("Logout")
                            font.pixelSize: Theme.Typography.body
                            color: Theme.Colors.textMenu
                            anchors.verticalCenter: parent.verticalCenter
                        }
                    }

                    MouseArea {
                        id: logoutMouseArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: root.logoutRequested()
                    }
                }
            }
        }
    }
}
