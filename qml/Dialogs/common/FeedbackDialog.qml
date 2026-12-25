import QtQuick 2.15
import QtQuick.Controls 2.15
import DataSafebox.Theme 1.0 as Theme
import DataSafebox.Components 1.0

BaseDialog {
    id: root
    dialogWidth: 500
    title: qsTr("Feedback")
    modal: false
    dim: false
    focus: true
    showCloseButton: !root.submitting
    // Outside-click dismissal within the main content area is handled by the
    // scoped backdrop in main.qml so the left sidebar stays directly interactive.
    closePolicy: root.submitting ? Popup.NoAutoClose : Popup.CloseOnEscape

    property bool submitting: false
    property string errorMessage: ""
    readonly property int maxLength: 500

    signal submitted

    onOpened: {
        feedbackInput.text = "";
        root.errorMessage = "";
        root.submitting = false;
        feedbackInput.forceActiveFocus();
    }

    Connections {
        target: SentryBridge

        function onFeedbackSubmitted(success, errMsg) {
            if (!root.submitting)
                return;
            root.submitting = false;
            if (success) {
                feedbackInput.text = "";
                root.errorMessage = "";
                root.close();
                root.submitted();
            } else {
                root.errorMessage = errMsg || qsTr("Failed to submit feedback, please try again later");
            }
        }
    }

    Column {
        width: parent.width
        spacing: 16

        // Log authorization notice (mirrors dianshu client's UploadLog banner)
        Rectangle {
            width: parent.width
            radius: 8
            color: "#eff6ff"
            border.color: "#bfdbfe"
            border.width: 1
            implicitHeight: noticeRow.implicitHeight + 24
            height: implicitHeight

            Row {
                id: noticeRow
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.leftMargin: 14
                anchors.rightMargin: 14
                spacing: 10

                Image {
                    id: noticeIcon
                    width: 18
                    height: 18
                    anchors.verticalCenter: parent.verticalCenter
                    source: "qrc:/icons/icon-info.svg"
                    sourceSize: Qt.size(18, 18)
                    fillMode: Image.PreserveAspectFit
                }

                Text {
                    width: noticeRow.width - noticeIcon.width - noticeRow.spacing
                    anchors.verticalCenter: parent.verticalCenter
                    textFormat: Text.RichText
                    text: qsTr("<b>Clicking Submit</b> authorizes uploading your operation logs")
                    font.pixelSize: Theme.Typography.caption
                    color: Theme.Colors.textLabel
                    wrapMode: Text.WordWrap
                    lineHeight: 1.5
                }
            }
        }

        // Problem description input
        Column {
            width: parent.width
            spacing: 8

            Text {
                text: qsTr("Description:")
                font.pixelSize: Theme.Typography.body
                font.weight: Font.Medium
                color: Theme.Colors.textLabel
            }

            Rectangle {
                width: parent.width
                height: 168
                radius: 8
                color: feedbackInput.activeFocus ? Theme.Colors.backgroundWhite : (inputHoverArea.containsMouse ? "#e9eef6" : Theme.Colors.backgroundWhite)
                border.color: root.errorMessage !== "" ? Theme.Colors.requiredMarker : (feedbackInput.activeFocus ? Theme.Colors.primary : Theme.Colors.borderField)
                border.width: 1
                clip: true

                Behavior on border.color {
                    ColorAnimation {
                        duration: 180
                    }
                }
                Behavior on color {
                    ColorAnimation {
                        duration: 150
                    }
                }

                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.IBeamCursor
                    onPressed: feedbackInput.forceActiveFocus()
                }

                ScrollView {
                    id: feedbackScrollView
                    anchors.fill: parent
                    anchors.leftMargin: 12
                    anchors.rightMargin: 12
                    anchors.topMargin: 10
                    anchors.bottomMargin: 28
                    contentWidth: availableWidth
                    clip: true
                    ScrollBar.vertical.policy: ScrollBar.AsNeeded
                    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

                    TextArea {
                        id: feedbackInput
                        width: feedbackScrollView.availableWidth
                        enabled: !root.submitting
                        font.pixelSize: Theme.Typography.body
                        color: Theme.Colors.textPrimary
                        background: null
                        wrapMode: TextArea.Wrap
                        selectByMouse: true
                        selectionColor: Theme.Colors.accent
                        selectedTextColor: Theme.Colors.textHeading
                        leftPadding: 0
                        rightPadding: 0
                        topPadding: 0
                        bottomPadding: 0

                        onTextChanged: {
                            if (text.length > root.maxLength) {
                                var pos = Math.min(cursorPosition, root.maxLength);
                                text = text.substring(0, root.maxLength);
                                cursorPosition = pos;
                            }
                            if (root.errorMessage !== "")
                                root.errorMessage = "";
                        }

                        Text {
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            text: qsTr("Please describe the issue you encountered")
                            font.pixelSize: Theme.Typography.body
                            color: Theme.Colors.textSecondary
                            wrapMode: Text.WordWrap
                            visible: !feedbackInput.text && !feedbackInput.preeditText
                        }
                    }
                }

                InputContextMenu {
                    anchors.fill: parent
                    anchors.leftMargin: 12
                    anchors.rightMargin: 12
                    anchors.topMargin: 10
                    anchors.bottomMargin: 28
                    target: feedbackInput
                    z: 1
                }

                MouseArea {
                    id: inputHoverArea
                    anchors.fill: parent
                    hoverEnabled: true
                    acceptedButtons: Qt.NoButton
                }

                Text {
                    anchors.right: parent.right
                    anchors.rightMargin: 12
                    anchors.bottom: parent.bottom
                    anchors.bottomMargin: 8
                    text: feedbackInput.text.length + "/" + root.maxLength
                    font.pixelSize: Theme.Typography.small
                    color: Theme.Colors.textCounter
                }
            }

            Row {
                width: parent.width
                spacing: 6
                visible: root.errorMessage !== ""

                Image {
                    id: errorIcon
                    width: 16
                    height: 16
                    anchors.verticalCenter: parent.verticalCenter
                    source: "qrc:/icons/icon-error.svg"
                    sourceSize: Qt.size(16, 16)
                    fillMode: Image.PreserveAspectFit
                }

                Text {
                    width: parent.width - errorIcon.width - parent.spacing
                    anchors.verticalCenter: parent.verticalCenter
                    text: root.errorMessage
                    font.pixelSize: Theme.Typography.caption
                    color: Theme.Colors.textError
                    wrapMode: Text.WordWrap
                }
            }
        }

        // Footer buttons
        Row {
            anchors.right: parent.right
            spacing: 12

            SecondaryButton {
                text: qsTr("Cancel")
                accent: true
                enabled: !root.submitting
                onClicked: root.close()
            }

            PrimaryButton {
                text: root.submitting ? qsTr("Submitting...") : qsTr("Submit")
                fontWeight: Font.Medium
                enabled: !root.submitting
                onClicked: {
                    var content = feedbackInput.text.trim();
                    if (content === "") {
                        root.errorMessage = qsTr("Please enter a problem description");
                        feedbackInput.forceActiveFocus();
                        return;
                    }
                    root.errorMessage = "";
                    root.submitting = true;
                    SentryBridge.submitFeedback(content);
                }
            }
        }
    }
}
