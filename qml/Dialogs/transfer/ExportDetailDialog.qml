import QtQuick 2.15
import QtQuick.Controls 2.15
import DataSafebox.Theme 1.0 as Theme
import DataSafebox.Components 1.0

BaseDialog {
    id: root
    dialogWidth: 500
    title: qsTr("File Export Details")

    // Properties for export detail data
    property string exportId: ""
    property string fileCode: ""   // fileCode of the single file in this export apply
    property string fileHash: ""   // file hash used by approveApply for export approve
    property string applicant: ""
    readonly property int fileCount: (files && files.length) ? files.length : 0
    property var fileSize: 0  // raw bytes value
    property string status: "待审核"  // "待审核", "已授权", "已拒绝"
    property string applyTime: ""
    property string instanceName: ""
    property var files: []  // Array of file names
    property string reason: ""
    property string rejectReason: ""
    property string rejectInputText: ""
    property bool isCreator: false
    property bool allowApproveReject: true  // If true, show approve/reject buttons for pending status (from SecurityDomainDetail)
    // If false, always show close button (from SecurityInstanceDetail)
    readonly property int fileListRowHeight: 20
    readonly property int fileListRowSpacing: 8
    readonly property int fileListVerticalPadding: 26  // 13px top/bottom margins inside ScrollView
    readonly property int fileListMaxHeight: 158
    readonly property int reasonSectionTopSpacing: 20
    readonly property int reasonMaxVisibleLines: 3
    readonly property int reasonTextFontPixelSize: 16
    readonly property int baseDialogHeight: 380  // Optimized to reduce bottom padding

    FontMetrics {
        id: reasonFontMetrics
        font.pixelSize: reasonTextFontPixelSize
    }

    readonly property real reasonMaxContentHeight: reasonFontMetrics.height * reasonMaxVisibleLines

    // Signals
    signal approveClicked
    signal rejectClicked(string rejectReason)
    signal cancelClicked

    onOpened: {
        rejectInputText = "";
    }
    onClosed: {
        rejectInputText = "";
    }

    // Hidden TextEdit used as clipboard helper for copying fileHash
    TextEdit {
        id: clipboardHelper
        visible: false
        readOnly: false
    }

    readonly property var statusStyle: Theme.Colors.getStatusColor(status)

    function formatApplyTimeToMinute(raw) {
        var s = (raw || "").toString().trim();
        if (!s)
            return "";

        // Match: yyyy-MM-dd HH:mm[:ss]
        var m = s.match(/^(\d{4}-\d{2}-\d{2})\s+(\d{2}:\d{2})(?::\d{2})?$/);
        if (m)
            return m[1] + " " + m[2];

        // Match ISO: yyyy-MM-ddTHH:mm[:ss][.sss][Z|+08:00]
        var iso = s.match(/^(\d{4}-\d{2}-\d{2})[T\s](\d{2}:\d{2})(?::\d{2})?/);
        if (iso)
            return iso[1] + " " + iso[2];
        return s;
    }

    function formatFileSizeLowercase(bytesValue) {
        var s = (Theme.Utils.formatSize(bytesValue) || "").toString().trim();
        // Normalize units to lowercase, including single-byte unit "B" -> "b"
        return s.replace(/\b([KMGT]?B)\b/g, function (unit) {
            return unit.toLowerCase();
        });
    }

    function calculateFileListHeight() {
        var count = root.files ? root.files.length : 0;
        if (count < 1)
            count = 1;  // keep a minimal footprint even when there are no files

        var contentHeight = (count * fileListRowHeight) + ((count - 1) * fileListRowSpacing);
        var totalHeight = contentHeight + fileListVerticalPadding;
        return Math.min(fileListMaxHeight, totalHeight);
    }

    function calculateReasonSectionHeight() {
        // If no reason, return 0 to hide the entire section
        if (!root.reason || root.reason.length === 0) {
            return 0;
        }
        if (!reasonColumn || !reasonBox || !reasonLabel) {
            return 0;
        }
        var labelHeight = reasonLabel.implicitHeight || 0;
        var boxHeight = Math.max(48, Math.min(reasonMaxContentHeight + 24, reasonText.implicitHeight + 24));
        var spacing = reasonColumn.spacing || 0;
        return reasonSectionTopSpacing + labelHeight + spacing + boxHeight;
    }

    Column {
        id: mainColumn
        width: parent.width
        spacing: 0

        Column {
            width: parent.width
            spacing: 16
            Row {
                width: parent.width
                spacing: 16

                // Application Number column
                Column {
                    width: (parent.width - 16) / 2  // 2 columns with 16px gap
                    spacing: 4

                    SelectableText {
                        text: qsTr("Application No.")
                        font.pixelSize: Theme.Typography.body
                        color: Theme.Colors.textCaption
                        font.letterSpacing: -0.15
                    }

                    Text {
                        width: parent.width
                        text: root.exportId
                        font.pixelSize: Theme.Typography.h3
                        color: "#000000"
                        font.letterSpacing: -0.31
                        elide: Text.ElideMiddle
                        wrapMode: Text.NoWrap
                    }
                }

                // Status column
                Column {
                    width: (parent.width - 16) / 2
                    spacing: 4

                    SelectableText {
                        text: qsTr("Status")
                        font.pixelSize: Theme.Typography.body
                        color: Theme.Colors.textCaption
                        font.letterSpacing: -0.15
                    }
                    Rectangle {
                        width: exportStatusText.implicitWidth + 18
                        height: 26
                        radius: 8
                        color: statusStyle.bg
                        border.color: statusStyle.border
                        border.width: 1

                        SelectableText {
                            id: exportStatusText
                            anchors.centerIn: parent
                            text: Theme.Colors.translateStatus(root.status)
                            font.pixelSize: Theme.Typography.body
                            font.weight: Font.Medium
                            color: statusStyle.text
                        }
                    }
                }
            }
            Row {
                width: parent.width
                spacing: 16

                // Applicant column
                Column {
                    width: (parent.width - 16) / 2
                    spacing: 4

                    SelectableText {
                        text: qsTr("Applicant")
                        font.pixelSize: Theme.Typography.body
                        color: Theme.Colors.textCaption
                        font.letterSpacing: -0.15
                    }

                    Text {
                        width: parent.width
                        text: root.applicant
                        font.pixelSize: Theme.Typography.h3
                        color: "#000000"
                        font.letterSpacing: -0.31
                        elide: Text.ElideMiddle
                        wrapMode: Text.NoWrap
                    }
                }

                // Application Time column
                Column {
                    width: (parent.width - 16) / 2
                    spacing: 4

                    SelectableText {
                        text: qsTr("Application Time")
                        font.pixelSize: Theme.Typography.body
                        color: Theme.Colors.textCaption
                        font.letterSpacing: -0.15
                    }

                    SelectableText {
                        text: root.formatApplyTimeToMinute(root.applyTime)
                        font.pixelSize: Theme.Typography.h3
                        color: "#000000"
                        font.letterSpacing: -0.31
                    }
                }
            }
            Row {
                width: parent.width
                spacing: 16

                // File Count column
                Column {
                    width: (parent.width - 16) / 2
                    spacing: 4

                    SelectableText {
                        text: qsTr("File Count")
                        font.pixelSize: Theme.Typography.body
                        color: Theme.Colors.textCaption
                        font.letterSpacing: -0.15
                    }

                    SelectableText {
                        text: root.fileCount.toString()
                        font.pixelSize: Theme.Typography.h3
                        color: "#000000"
                        font.letterSpacing: -0.31
                    }
                }

                // File Size column
                Column {
                    width: (parent.width - 16) / 2
                    spacing: 4

                    SelectableText {
                        text: qsTr("File Size")
                        font.pixelSize: Theme.Typography.body
                        color: Theme.Colors.textCaption
                        font.letterSpacing: -0.15
                    }

                    SelectableText {
                        text: root.formatFileSizeLowercase(root.fileSize)
                        font.pixelSize: Theme.Typography.h3
                        color: "#000000"
                        font.letterSpacing: -0.31
                    }
                }
            }
            Column {
                width: parent.width
                spacing: 4
                visible: root.instanceName && root.instanceName.length > 0

                SelectableText {
                    text: qsTr("Domain Instance Name")
                    font.pixelSize: Theme.Typography.body
                    color: Theme.Colors.textCaption
                    font.letterSpacing: -0.15
                }

                Text {
                    width: parent.width
                    text: root.instanceName || "-"
                    font.pixelSize: Theme.Typography.h3
                    color: "#000000"
                    font.letterSpacing: -0.31
                    elide: Text.ElideMiddle
                    wrapMode: Text.NoWrap
                }
            }
            Column {
                width: parent.width
                spacing: 8

                SelectableText {
                    text: qsTr("Files Requested for Export")
                    font.pixelSize: Theme.Typography.body
                    color: Theme.Colors.textCaption
                    font.letterSpacing: -0.15
                }

                // File list container - dynamic height up to 158px based on file count
                Rectangle {
                    width: parent.width
                    height: calculateFileListHeight()
                    radius: 8
                    color: "transparent"
                    border.color: Theme.Colors.borderField
                    border.width: 1

                    // Scrollable file list
                    ScrollView {
                        anchors.fill: parent
                        anchors.margins: 13
                        clip: true

                        ScrollBar.vertical.policy: ScrollBar.AsNeeded
                        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

                        Column {
                            width: parent.parent.width - 26  // Account for margins (13px * 2)
                            spacing: 8

                            Repeater {
                                model: root.files

                                delegate: Row {
                                    width: parent.width
                                    height: 20
                                    spacing: 8  // gap between icon and text
                                    Image {
                                        width: 16
                                        height: 16
                                        anchors.verticalCenter: parent.verticalCenter
                                        source: "qrc:/icons/icon-file-generic.svg"
                                        sourceSize.width: 16
                                        sourceSize.height: 16
                                    }

                                    Text {
                                        width: parent.width - 16 - 8  // subtract icon width and spacing
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: (typeof modelData === "string") ? modelData : (modelData.fileName || modelData.filePath || modelData.name || "")
                                        font.pixelSize: Theme.Typography.body
                                        color: "#000000"
                                        font.letterSpacing: -0.15
                                        elide: Text.ElideMiddle
                                        wrapMode: Text.NoWrap
                                    }
                                }
                            }
                        }
                    }
                }
            }
            // Display the full cryptographic fileHash being signed upon approval so the domain
            // creator can verify the exact file digest rather than blind-signing a fileName.
            Column {
                width: parent.width
                spacing: 6
                visible: root.fileHash && root.fileHash.length > 0

                Item {
                    width: parent.width
                    height: hashLabel.implicitHeight

                    SelectableText {
                        id: hashLabel
                        anchors.left: parent.left
                        anchors.verticalCenter: parent.verticalCenter
                        text: qsTr("Hash Value")
                        font.pixelSize: Theme.Typography.body
                        color: Theme.Colors.textCaption
                        font.letterSpacing: -0.15
                    }

                    Text {
                        id: copyHashText
                        property bool copied: false
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        text: copied ? qsTr("Copied") : qsTr("Copy")
                        font.pixelSize: Theme.Typography.small
                        font.weight: Font.Medium
                        color: copied ? "#2e7d32" : Theme.Colors.primary

                        Timer {
                            id: copyHashResetTimer
                            interval: 1500
                            onTriggered: copyHashText.copied = false
                        }

                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            onClicked: {
                                if (root.fileHash) {
                                    clipboardHelper.text = root.fileHash;
                                    clipboardHelper.selectAll();
                                    clipboardHelper.copy();
                                    copyHashText.copied = true;
                                    copyHashResetTimer.restart();
                                }
                            }
                        }
                    }
                }

                Rectangle {
                    width: parent.width
                    height: exportFileHashText.implicitHeight + 16
                    radius: 6
                    color: "#F5F7FA"
                    border.width: 1
                    border.color: "#E3E8EF"

                    SelectableText {
                        id: exportFileHashText
                        x: 10
                        y: 8
                        width: parent.width - 20
                        text: root.fileHash || "-"
                        font.pixelSize: Theme.Typography.caption
                        font.family: "monospace"
                        color: "#000000"
                        wrapMode: TextEdit.WrapAnywhere
                    }
                }
            }
        }

        Item {
            width: parent.width
            height: reasonSectionTopSpacing
            visible: root.reason && root.reason.length > 0
        }

        // Export reason section
        Column {
            id: reasonColumn
            width: parent.width
            spacing: 8
            visible: root.reason && root.reason.length > 0

            SelectableText {
                id: reasonLabel
                text: qsTr("Export Reason")
                font.pixelSize: Theme.Typography.body
                color: Theme.Colors.textCaption
                font.letterSpacing: -0.15
            }

            Rectangle {
                id: reasonBox
                width: parent.width
                radius: 8
                color: "transparent"
                border.color: Theme.Colors.borderField
                border.width: 1
                height: Math.max(48, Math.min(reasonMaxContentHeight + 24, reasonText.implicitHeight + 24))

                Flickable {
                    id: reasonFlickable
                    anchors.fill: parent
                    anchors.margins: 13
                    clip: true
                    contentWidth: reasonText.width
                    contentHeight: reasonText.contentHeight
                    interactive: reasonText.contentHeight > height
                    boundsBehavior: Flickable.StopAtBounds
                    ScrollBar.vertical: ScrollBar {
                        id: reasonScrollBar
                        policy: ScrollBar.AsNeeded
                        implicitWidth: 6
                    }
                    ScrollBar.horizontal: ScrollBar {
                        policy: ScrollBar.AlwaysOff
                    }

                    SelectableText {
                        id: reasonText
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.rightMargin: reasonScrollBar.visible ? reasonScrollBar.width : 0
                        text: root.reason && root.reason.length > 0 ? root.reason : ""
                        font.pixelSize: reasonTextFontPixelSize
                        color: "#000000"
                        wrapMode: TextEdit.Wrap
                    }
                }
            }
        }

        // Rejection reason display section (shown after rejection when recorded)
        Item {
            width: parent.width
            height: 12
            visible: root.rejectReason && root.rejectReason.length > 0
        }

        Column {
            id: rejectReasonColumn
            width: parent.width
            spacing: 8
            visible: root.rejectReason && root.rejectReason.length > 0

            SelectableText {
                text: qsTr("Rejection Reason")
                font.pixelSize: Theme.Typography.body
                color: Theme.Colors.textCaption
                font.letterSpacing: -0.15
            }

            Rectangle {
                width: parent.width
                radius: 8
                color: "transparent"
                border.color: Theme.Colors.borderField
                border.width: 1
                height: Math.max(48, Math.min(reasonMaxContentHeight + 24, rejectReasonText.implicitHeight + 24))

                Flickable {
                    anchors.fill: parent
                    anchors.margins: 13
                    clip: true
                    contentWidth: rejectReasonText.width
                    contentHeight: rejectReasonText.contentHeight
                    interactive: rejectReasonText.contentHeight > height
                    boundsBehavior: Flickable.StopAtBounds
                    ScrollBar.vertical: ScrollBar {
                        id: rejectReasonScrollBar
                        policy: ScrollBar.AsNeeded
                        implicitWidth: 6
                    }
                    ScrollBar.horizontal: ScrollBar {
                        policy: ScrollBar.AlwaysOff
                    }

                    SelectableText {
                        id: rejectReasonText
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.rightMargin: rejectReasonScrollBar.visible ? rejectReasonScrollBar.width : 0
                        text: root.rejectReason || ""
                        font.pixelSize: reasonTextFontPixelSize
                        color: "#000000"
                        wrapMode: TextEdit.Wrap
                    }
                }
            }
        }

        // Optional rejection reason input when pending review
        Item {
            width: parent.width
            height: 16
            visible: root.allowApproveReject && root.isCreator && root.status === "待审核"
        }

        Column {
            width: parent.width
            spacing: 6
            visible: root.allowApproveReject && root.isCreator && root.status === "待审核"

            Item {
                width: parent.width
                height: rejectInputLabel.implicitHeight

                SelectableText {
                    id: rejectInputLabel
                    anchors.left: parent.left
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("Rejection Reason (Optional)")
                    font.pixelSize: Theme.Typography.body
                    color: Theme.Colors.textCaption
                    font.letterSpacing: -0.15
                }

                Text {
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    text: rejectReasonInputArea.text.length + "/500"
                    font.pixelSize: Theme.Typography.small
                    color: Theme.Colors.textCaption
                }
            }

            Rectangle {
                width: parent.width
                height: 72
                radius: 8
                color: rejectReasonInputArea.activeFocus ? Theme.Colors.backgroundWhite : (rejectReasonHoverArea.containsMouse ? "#e9eef6" : Theme.Colors.backgroundWhite)
                border.color: Theme.Colors.borderField
                border.width: 1

                MouseArea {
                    id: rejectReasonHoverArea
                    anchors.fill: parent
                    hoverEnabled: true
                    acceptedButtons: Qt.NoButton
                }

                ScrollView {
                    anchors.fill: parent
                    clip: true
                    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

                    TextArea {
                        id: rejectReasonInputArea
                        width: parent.width
                        wrapMode: TextEdit.Wrap
                        placeholderText: qsTr("Optional: enter rejection reason (max 500 characters)")
                        text: root.rejectInputText
                        font.pixelSize: Theme.Typography.body
                        color: Theme.Colors.textHeading
                        selectByMouse: true
                        selectionColor: Theme.Colors.accent
                        selectedTextColor: Theme.Colors.textHeading
                        padding: 0
                        topPadding: 8
                        bottomPadding: 8
                        leftPadding: 12
                        rightPadding: 12
                        background: null
                        onTextChanged: {
                            if (text.length > 500) {
                                var pos = cursorPosition;
                                text = text.substring(0, 500);
                                cursorPosition = Math.min(pos, 500);
                            }
                            if (root.rejectInputText !== text) {
                                root.rejectInputText = text;
                            }
                        }
                    }
                }

                InputContextMenu {
                    anchors.fill: parent
                    target: rejectReasonInputArea
                }
            }
        }

        // Spacer between reason section and buttons
        Item {
            width: parent.width
            height: 16
            visible: root.allowApproveReject && root.isCreator && root.status === "待审核"
        }
        Item {
            width: parent.width
            height: 36
            visible: root.allowApproveReject && root.isCreator && root.status === "待审核"

            Row {
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                spacing: 8

                // Reject button - 拒绝 left, 同意 right (Figma order)
                SecondaryButton {
                    text: qsTr("Reject")
                    accent: true
                    onClicked: {
                        root.rejectClicked(root.rejectInputText.trim());
                        root.close();
                    }
                }

                PrimaryButton {
                    text: qsTr("Approve")
                    onClicked: {
                        root.approveClicked();
                        root.close();
                    }
                }
            }
        }
    }
}
