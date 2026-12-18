var APP_DISPLAY_NAME = "\u6570\u636e\u5b89\u5168\u67dc\u63a7\u5236\u53f0";
var MAINTENANCE_FILES = ["components.xml", "maintenancetool.exe", "maintenancetool.dat", "maintenancetool.ini"];

function log(msg) {
    try {
        console.log("[DataSafeboxInstaller] " + msg);
    } catch (e) {}
}

function Controller() {
    log("installer started");
}

function psLiteral(value) {
    if (!value) {
        return "''";
    }
    return "'" + String(value).replace(/'/g, "''") + "'";
}

function encodeUtf16LeBase64(text) {
    var alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    var bytes = [];
    for (var i = 0; i < text.length; ++i) {
        var code = text.charCodeAt(i);
        bytes.push(code & 0xff);
        bytes.push((code >> 8) & 0xff);
    }

    var out = "";
    for (var j = 0; j < bytes.length; j += 3) {
        var b0 = bytes[j];
        var hasB1 = (j + 1) < bytes.length;
        var hasB2 = (j + 2) < bytes.length;
        var b1 = hasB1 ? bytes[j + 1] : 0;
        var b2 = hasB2 ? bytes[j + 2] : 0;

        var triple = (b0 << 16) | (b1 << 8) | b2;
        out += alphabet.charAt((triple >> 18) & 0x3f);
        out += alphabet.charAt((triple >> 12) & 0x3f);
        out += hasB1 ? alphabet.charAt((triple >> 6) & 0x3f) : "=";
        out += hasB2 ? alphabet.charAt(triple & 0x3f) : "=";
    }
    return out;
}

function isSafeDirPath(targetDir) {
    if (!targetDir) {
        return false;
    }
    var str = String(targetDir).trim();
    if (str.length === 0) {
        return false;
    }
    if (/[\r\n\x00]/.test(str)) {
        return false;
    }
    return true;
}

function runElevatedPowerShell(scriptText) {
    var encoded = encodeUtf16LeBase64(scriptText);
    var launchCmd =
        "Start-Process -FilePath 'powershell.exe' -ArgumentList " +
        "@('-NoProfile','-NonInteractive','-ExecutionPolicy','Bypass','-EncodedCommand','" + encoded + "') " +
        "-Verb RunAs -Wait -WindowStyle Hidden";
    installer.execute("powershell.exe", ["-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-Command", launchCmd]);
}

// 对指定目录执行重命名（仅在确认是旧安装目录时才操作）
// 返回实际被重命名的目录路径（空字符串表示未操作）
function renameIfOverwrite(targetDir) {
    if (!isSafeDirPath(targetDir)) return "";

    var markerExe = targetDir + "/DataSafebox.exe";
    var hasMarker = installer.fileExists(markerExe);
    log("renameIfOverwrite markerExists=" + hasMarker);
    if (!hasMarker) return "";

    var anyExists = false;
    for (var i = 0; i < MAINTENANCE_FILES.length; ++i) {
        if (installer.fileExists(targetDir + "/" + MAINTENANCE_FILES[i])) {
            anyExists = true;
            break;
        }
    }

    if (!anyExists) {
        log("nothing to rename");
        return "";
    }

    var winDir = String(targetDir).replace(/\//g, "\\");
    var script =
        "$dir = " + psLiteral(winDir) + "; " +
        "$files = @('components.xml','maintenancetool.exe','maintenancetool.dat','maintenancetool.ini'); " +
        "foreach ($name in $files) { " +
        "  $src = Join-Path -Path $dir -ChildPath $name; " +
        "  if (Test-Path -LiteralPath $src -PathType Leaf) { " +
        "    $dst = $src + '.bak'; " +
        "    Move-Item -LiteralPath $src -Destination $dst -Force -ErrorAction SilentlyContinue; " +
        "  } " +
        "}";
    runElevatedPowerShell(script);
    log("rename done");
    return targetDir;
}

// 还原指定目录下被重命名为 .bak 的安装文件
function restoreRenamedFiles(targetDir) {
    if (!isSafeDirPath(targetDir)) return;

    var anyBak = false;
    for (var i = 0; i < MAINTENANCE_FILES.length; ++i) {
        if (installer.fileExists(targetDir + "/" + MAINTENANCE_FILES[i] + ".bak")) {
            anyBak = true;
            break;
        }
    }

    if (!anyBak) return;

    var winDir = String(targetDir).replace(/\//g, "\\");
    var script =
        "$dir = " + psLiteral(winDir) + "; " +
        "$files = @('components.xml','maintenancetool.exe','maintenancetool.dat','maintenancetool.ini'); " +
        "foreach ($name in $files) { " +
        "  $dst = Join-Path -Path $dir -ChildPath $name; " +
        "  $src = $dst + '.bak'; " +
        "  if (Test-Path -LiteralPath $src -PathType Leaf) { " +
        "    Move-Item -LiteralPath $src -Destination $dst -Force -ErrorAction SilentlyContinue; " +
        "  } " +
        "}";
    runElevatedPowerShell(script);
    log("restoreRenamedFiles done");
}

// 仅扫描系统级 HKLM 卸载表查找本产品已安装目录，避免低权限 HKCU 卸载项伪造劫持升级路径。
// 同时要求 DisplayName 精确匹配，且目录下存在 DataSafebox.exe 与 maintenancetool.exe。
function detectExistingInstallDir() {
    try {
        var ps =
            "$displayName = " + psLiteral(APP_DISPLAY_NAME) + "; " +
            "$regPaths = @(" +
            "'HKLM:\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall'," +
            "'HKLM:\\SOFTWARE\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Uninstall'); " +
            "foreach ($path in $regPaths) { " +
            "  if (Test-Path -LiteralPath $path) { " +
            "    Get-ChildItem -LiteralPath $path -ErrorAction SilentlyContinue | ForEach-Object { " +
            "      try { " +
            "        $p = Get-ItemProperty -LiteralPath $_.PSPath -ErrorAction Stop; " +
            "        $dn = if ($p.DisplayName) { $p.DisplayName.Trim() } else { '' }; " +
            "        $loc = if ($p.InstallLocation) { $p.InstallLocation.Trim() } else { '' }; " +
            "        if ($dn -eq $displayName -and $loc) { " +
            "          $exe = Join-Path -Path $loc -ChildPath 'DataSafebox.exe'; " +
            "          $mt  = Join-Path -Path $loc -ChildPath 'maintenancetool.exe'; " +
            "          if ((Test-Path -LiteralPath $exe -PathType Leaf) -and (Test-Path -LiteralPath $mt -PathType Leaf)) { " +
            "            Write-Output $loc; " +
            "          } " +
            "        } " +
            "      } catch {} " +
            "    } " +
            "  } " +
            "}";
        var encoded = encodeUtf16LeBase64(ps);
        var result = installer.execute(
            "powershell.exe",
            ["-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-EncodedCommand", encoded]
        );
        if (result && result.length > 0 && result[0]) {
            var out = ("" + result[0]).replace(/\r/g, "").trim();
            if (out !== "") {
                var first = out.split("\n")[0].trim();
                if (isSafeDirPath(first)) {
                    var normalized = first.replace(/\\/g, "/").replace(/\/+$/, "");
                    log("detectExistingInstallDir found existing installation");
                    return normalized;
                }
            }
        }
    } catch (e) {
        log("detectExistingInstallDir failed: " + e);
    }
    return "";
}

// TargetDirectoryPageCallback：
// 1. 页面显示时对当前路径做重命名（记录哪个目录被操作过）
// 2. 用户修改路径时：先还原上一次操作的目录，再对新路径做重命名
// 3. 这样始终只有用户最终选定的路径被重命名，切换路径不会留下残留
Controller.prototype.TargetDirectoryPageCallback = function() {
    try {
        log("TargetDirectoryPageCallback entered");

        if (!(installer.isInstaller() && installer.value("os") === "win")) {
            log("skip: not installer or not win");
            return;
        }

        var page = gui.pageWidgetByObjectName("TargetDirectoryPage");
        log("page found: " + (page ? "yes" : "no"));
        if (!page) return;

        var dirEdit = gui.findChild(page, "TargetDirectoryLineEdit");
        log("dirEdit found: " + (dirEdit ? "yes" : "no"));
        if (!dirEdit) return;

        // 先检测机器上是否已有已安装版本（不限安装目录）。
        // 已安装时强制锁定到已有目录升级，禁止安装第二份。
        var existingDir = detectExistingInstallDir();
        log("existingDir: " + existingDir);

        if (existingDir !== "") {
            var winExistingDir = existingDir.replace(/\//g, "\\");
            installer.setValue("TargetDir", existingDir);
            dirEdit.text = winExistingDir;
            dirEdit.setEnabled(false);

            // 禁用“浏览”按钮，防止经由文件对话框改写已禁用的输入框
            var browseButton = gui.findChild(page, "BrowseDirectoryButton");
            if (browseButton) {
                browseButton.setEnabled(false);
                log("browse button disabled");
            }

            // 兜底：任何使路径偏离已有目录的改动都强制改回
            dirEdit.textChanged.connect(function(newText) {
                var n = newText.replace(/\\/g, "/").trim().replace(/\/+$/, "");
                if (n !== existingDir) {
                    dirEdit.text = winExistingDir;
                    installer.setValue("TargetDir", existingDir);
                }
            });

            // 对已有目录执行覆盖前的重命名，保证可原地升级
            renameIfOverwrite(existingDir);
            return;
        }

        // 未安装：保持原有逻辑（默认路径，允许用户修改）
        // 记录当前已被重命名的目录，用于用户切换路径时还原
        var lastRenamedDir = "";

        // 页面显示时，对默认路径执行一次
        var initialDir = dirEdit.text.replace(/\\/g, "/").trim();
        log("initialDir: " + initialDir);
        lastRenamedDir = renameIfOverwrite(initialDir);

        // 用户修改路径时触发：先还原上一次操作的目录，再处理新路径
        dirEdit.textChanged.connect(function(newText) {
            var newDir = newText.replace(/\\/g, "/").trim();
            log("textChanged newDir=" + newDir + " lastRenamedDir=" + lastRenamedDir);

            // 路径没有变化，不需要做任何事
            if (newDir === lastRenamedDir) return;

            // 还原上一次重命名的目录（如果有的话）
            if (lastRenamedDir !== "") {
                restoreRenamedFiles(lastRenamedDir);
                lastRenamedDir = "";
            }

            // 对新路径判断是否需要重命名
            lastRenamedDir = renameIfOverwrite(newDir);
        });

    } catch (e) {
        log("TargetDirectoryPageCallback failed: " + e);
    }
};
