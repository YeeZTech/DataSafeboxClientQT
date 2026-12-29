import QtQuick 2.15
import QtQuick.Controls 2.15
import QtWebView
import DataSafebox.Components 1.0
import DataSafebox.Theme 1.0 as Theme

// 客服聊天弹窗：可拖动、可缩放、无右边框、仅底部阴影
Popup {
    id: root

    // ── 尺寸约束 ──────────────────────────────────────────────
    readonly property int minW: 320
    readonly property int maxW: 580
    readonly property int minH: 400
    readonly property int maxH: 780

    width: 376
    height: 600
    padding: 0
    modal: false
    focus: false
    closePolicy: Popup.CloseOnEscape

    // 保活与加载态控制：首次打开时才创建 WebView（确保原生子窗口在 Popup 可见时初始化），
    // 关闭时仅移出可视区而非销毁，二次打开可直接复用已加载的会话与 WebSocket。
    property bool everOpened: false
    property bool isShowing: false
    property bool chatReady: false
    property bool hasLoadError: false
    readonly property bool webContentOnScreen: isShowing && chatReady && !hasLoadError

    onAboutToShow: {
        everOpened = true;
        isShowing = true;
        if (hasLoadError)
            reloadChat();
    }
    onAboutToHide: {
        isShowing = false;
    }

    function reloadChat() {
        domReadyPoll.stop();
        fallbackReadyTimer.stop();
        hasLoadError = false;
        chatReady = false;
        if (webViewLoader.item) {
            webViewLoader.item.url = buildWidgetUrl();
        }
    }

    // 淡入 + 向上滑入
    enter: Transition {
        NumberAnimation {
            property: "opacity"
            from: 0
            to: 1
            duration: 200
            easing.type: Easing.OutQuad
        }
        NumberAnimation {
            property: "y"
            from: root.y + 14
            to: root.y
            duration: 220
            easing.type: Easing.OutCubic
        }
    }
    exit: Transition {
        NumberAnimation {
            property: "opacity"
            from: 1
            to: 0
            duration: 150
            easing.type: Easing.InQuad
        }
    }

    function buildWidgetUrl() {
        var baseUrl = AppConfig.customerServiceUrl();
        var token = AppConfig.customerServiceToken();
        var conversation = AppConfig.customerServiceConversation();
        var url = baseUrl + "/widget?website_token=" + encodeURIComponent(token);
        if (conversation.length > 0)
            url += "&cw_conversation=" + encodeURIComponent(conversation);
        return url;
    }

    // Loading is driven by webViewLoader.onLoaded on first open, then kept alive
    // off-screen while closed (matching CasdoorWebView's native-window pattern).
    // We load Chatwoot's /widget URL directly instead of loadHtml() + sdk.js
    // because QtWebView's WebView2 backend ignores baseUrl (running under
    // data:/about:blank where document.cookie throws SecurityError inside
    // Chatwoot's sdk.js).

    // 轮询 Chatwoot Vue 应用是否已渲染出可见文本，避免在 LoadSucceededStatus 后
    // SPA 挂载与首屏 XHR 返回前的短暂白屏直接露出。
    Timer {
        id: domReadyPoll
        interval: 40
        repeat: true
        onTriggered: {
            if (!webViewLoader.item)
                return;
            webViewLoader.item.runJavaScript("(function(){ var a = document.getElementById('app'); return !!(a && (a.innerText || '').trim().length > 0); })()", function (ready) {
                if (ready === true && !root.chatReady && !root.hasLoadError) {
                    domReadyPoll.stop();
                    fallbackReadyTimer.stop();
                    root.chatReady = true;
                }
            });
        }
    }

    // 兜底定时器：防止未来 Chatwoot DOM 结构调整导致一直停留在加载态。
    Timer {
        id: fallbackReadyTimer
        interval: 2000
        repeat: false
        onTriggered: {
            domReadyPoll.stop();
            if (!root.chatReady && !root.hasLoadError)
                root.chatReady = true;
        }
    }

    // ── 背景：极轻轮廓阴影 + 清晰边框 ──────────────────────
    background: Item {
        Rectangle {
            z: -2
            x: -2
            y: -2
            width: parent.width + 4
            height: parent.height + 4
            radius: 14
            color: "#0a000000"
        }
        Rectangle {
            z: -1
            x: -1
            y: -1
            width: parent.width + 2
            height: parent.height + 2
            radius: 13
            color: "#0d000000"
        }

        // 主圆角白框 + 清晰边框
        Rectangle {
            anchors.fill: parent
            radius: 12
            color: "white"
            border.color: "#a8b8c8"
            border.width: 1
        }
    }

    // ── 内容层 ────────────────────────────────────────────────
    Item {
        anchors.fill: parent

        // ── 标题栏（可拖动）──────────────────────────────────
        Rectangle {
            id: titleBar
            anchors.top: parent.top
            anchors.left: parent.left
            anchors.right: parent.right
            height: 42
            color: Theme.Colors.primary
            radius: 12

            // 遮住下半圆角，与 WebView 无缝衔接
            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 12
                color: Theme.Colors.primary
            }

            // 拖动手柄（z=0，在关闭按钮之下）
            MouseArea {
                id: dragArea
                anchors.fill: parent
                z: 0
                cursorShape: pressed ? Qt.ClosedHandCursor : Qt.SizeAllCursor

                property real pressGX: 0
                property real pressGY: 0
                property real popupX0: 0
                property real popupY0: 0

                onPressed: {
                    var gp = mapToGlobal(mouseX, mouseY);
                    pressGX = gp.x;
                    pressGY = gp.y;
                    popupX0 = root.x;
                    popupY0 = root.y;
                }
                onPositionChanged: {
                    if (!pressed)
                        return;
                    var gp = mapToGlobal(mouseX, mouseY);
                    root.x = popupX0 + (gp.x - pressGX);
                    root.y = popupY0 + (gp.y - pressGY);
                }
            }

            // 左：图标 + 标题
            Row {
                anchors.left: parent.left
                anchors.leftMargin: 14
                anchors.verticalCenter: parent.verticalCenter
                spacing: 8
                z: 1

                Image {
                    width: 16
                    height: 16
                    anchors.verticalCenter: parent.verticalCenter
                    source: "qrc:/icons/icon-customer-service-white.svg"
                    fillMode: Image.PreserveAspectFit
                }
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("Contact Customer Service")
                    color: Theme.Colors.primaryText
                    font.pixelSize: Theme.Typography.body
                    font.weight: Font.Medium
                    font.letterSpacing: 0.3
                }
            }

            // 右：关闭按钮（z=1，覆盖拖动层）
            Rectangle {
                z: 1
                anchors.right: parent.right
                anchors.rightMargin: 6
                anchors.verticalCenter: parent.verticalCenter
                width: 32
                height: 32
                radius: 8
                color: closeBtnArea.pressed ? Qt.rgba(1, 1, 1, 0.30) : (closeBtnArea.containsMouse ? Qt.rgba(1, 1, 1, 0.18) : Qt.rgba(1, 1, 1, 0))
                Behavior on color {
                    ColorAnimation {
                        duration: 120
                    }
                }

                Item {
                    anchors.centerIn: parent
                    width: 14
                    height: 14

                    Rectangle {
                        anchors.centerIn: parent
                        width: 17
                        height: 1.75
                        radius: 0.875
                        rotation: 45
                        antialiasing: true
                        color: "white"
                    }

                    Rectangle {
                        anchors.centerIn: parent
                        width: 17
                        height: 1.75
                        radius: 0.875
                        rotation: -45
                        antialiasing: true
                        color: "white"
                    }
                }

                MouseArea {
                    id: closeBtnArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.close()
                }
            }
        }

        // ── Chatwoot 聊天内容 ─────────────────────────────────
        // WebView 必须挂在始终 visible: true 的 Overlay.overlay 下（不能作为 Popup 子项）：
        // Popup 关闭时 visible 变为 false，Qt 6.10 的 QQuickWindowContainer 会销毁原生子
        // HWND 及其内部 WebView2 Chrome_WidgetWin_0，导致二次打开时只剩空白宿主窗口。
        // 挂在 Overlay.overlay 下后，关闭/加载/失败时仅把 x 移出窗口左侧，原生句柄与渲染
        // 进程全程保活，再次打开可 ~0ms 恢复且不白屏。
        Item {
            id: webViewHost
            anchors.top: titleBar.bottom
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 13  // 必须 >= radius(12)，让底边圆角区域完整露出

            // 首次加载占位态（WebView 在屏外完成加载与首屏渲染前显示，消除白屏感）
            Column {
                anchors.centerIn: parent
                spacing: 14
                visible: !root.chatReady && !root.hasLoadError

                BusyIndicator {
                    anchors.horizontalCenter: parent.horizontalCenter
                    width: 32
                    height: 32
                    running: visible && root.isShowing
                }

                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: qsTr("Connecting to customer service...")
                    font.pixelSize: Theme.Typography.body
                    color: Theme.Colors.textLabel
                }
            }

            // 加载失败回退态（允许一键重试）
            Column {
                anchors.centerIn: parent
                width: Math.min(parent.width - 48, 280)
                spacing: 14
                visible: root.hasLoadError

                Text {
                    width: parent.width
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                    text: qsTr("Unable to connect to customer service, please check your network")
                    font.pixelSize: Theme.Typography.body
                    color: Theme.Colors.textLabel
                    lineHeight: 1.4
                }

                SecondaryButton {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: qsTr("Retry")
                    onClicked: root.reloadChat()
                }
            }
        }

        Loader {
            id: webViewLoader
            parent: root.Overlay.overlay
            active: root.everOpened
            x: root.webContentOnScreen ? root.x : -(root.width + 200)
            y: root.y + titleBar.height
            width: root.width
            height: Math.max(0, root.height - titleBar.height - 13)
            visible: true
            onLoaded: item.url = root.buildWidgetUrl()

            sourceComponent: WebView {
                anchors.fill: parent
                visible: true
                httpUserAgent: "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36"

                onLoadingChanged: function (loadRequest) {
                    if (loadRequest.status === WebView.LoadSucceededStatus) {
                        root.hasLoadError = false;
                        var currentUrl = url ? url.toString() : "";
                        if (currentUrl.indexOf(AppConfig.customerServiceUrl()) === 0) {
                            runJavaScript("window.authToken || ''", function (token) {
                                if (typeof token === "string" && token.length > 0)
                                    AppConfig.setCustomerServiceConversation(token);
                            });
                        }
                        if (!root.chatReady) {
                            domReadyPoll.restart();
                            fallbackReadyTimer.restart();
                        }
                    } else if (loadRequest.status === WebView.LoadFailedStatus) {
                        var failedUrl = url ? url.toString() : "";
                        if (failedUrl.length > 0 && failedUrl !== "about:blank") {
                            domReadyPoll.stop();
                            fallbackReadyTimer.stop();
                            root.chatReady = false;
                            root.hasLoadError = true;
                        }
                    }
                }
            }
        }

        // ── 底边缩放（上下拉伸高度）────────────────────────────
        MouseArea {
            x: 0
            y: parent.height - 8
            width: parent.width - 18
            height: 8
            cursorShape: Qt.SizeVerCursor
            z: 20

            property real pressGY: 0
            property real h0: 0
            onPressed: {
                pressGY = mapToGlobal(0, mouseY).y;
                h0 = root.height;
            }
            onPositionChanged: {
                if (!pressed)
                    return;
                var gy = mapToGlobal(0, mouseY).y;
                root.height = Math.max(root.minH, Math.min(root.maxH, h0 + (gy - pressGY)));
            }
        }

        // ── 右边缩放（左右拉伸宽度）────────────────────────────
        MouseArea {
            x: parent.width - 6
            y: titleBar.height
            width: 6
            height: parent.height - titleBar.height - 18
            cursorShape: Qt.SizeHorCursor
            z: 20

            property real pressGX: 0
            property real w0: 0
            onPressed: {
                pressGX = mapToGlobal(mouseX, 0).x;
                w0 = root.width;
            }
            onPositionChanged: {
                if (!pressed)
                    return;
                var gx = mapToGlobal(mouseX, 0).x;
                root.width = Math.max(root.minW, Math.min(root.maxW, w0 + (gx - pressGX)));
            }
        }

        // ── 右下角缩放手柄（同时调整宽高）──────────────────────
        Item {
            x: parent.width - 18
            y: parent.height - 18
            width: 18
            height: 18
            z: 30

            // 网格点装饰（右下角 L 形排列）
            Repeater {
                model: [
                    {
                        px: 14,
                        py: 4
                    },
                    {
                        px: 14,
                        py: 9
                    },
                    {
                        px: 9,
                        py: 9
                    },
                    {
                        px: 14,
                        py: 14
                    },
                    {
                        px: 9,
                        py: 14
                    },
                    {
                        px: 4,
                        py: 14
                    }
                ]
                Rectangle {
                    x: modelData.px - 1
                    y: modelData.py - 1
                    width: 2
                    height: 2
                    radius: 1
                    color: "#b0bec5"
                }
            }

            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.SizeFDiagCursor

                property real pGX: 0
                property real pGY: 0
                property real w0: 0
                property real h0: 0

                onPressed: {
                    var gp = mapToGlobal(mouseX, mouseY);
                    pGX = gp.x;
                    pGY = gp.y;
                    w0 = root.width;
                    h0 = root.height;
                }
                onPositionChanged: {
                    if (!pressed)
                        return;
                    var gp = mapToGlobal(mouseX, mouseY);
                    root.width = Math.max(root.minW, Math.min(root.maxW, w0 + (gp.x - pGX)));
                    root.height = Math.max(root.minH, Math.min(root.maxH, h0 + (gp.y - pGY)));
                }
            }
        }
    }
}
