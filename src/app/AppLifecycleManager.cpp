#include "AppLifecycleManager.h"

#include <QAction>
#include <QApplication>
#include <QCoreApplication>
#include <QEvent>
#include <QFont>
#include <QIcon>
#include <QMenu>
#include <QQuickWindow>
#include <QSessionManager>
#include <QSystemTrayIcon>

#ifdef Q_OS_WIN
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace
{
bool applyWin11RoundedMenuFrame(QWidget *widget)
{
    if (!widget)
    {
        return false;
    }
    HWND hwnd = reinterpret_cast<HWND>(widget->winId());
    if (!hwnd)
    {
        return false;
    }
    HMODULE dwm = ::LoadLibraryW(L"dwmapi.dll");
    if (!dwm)
    {
        return false;
    }
    using DwmSetWindowAttributeFn = HRESULT(WINAPI *)(HWND, DWORD, LPCVOID, DWORD);
    auto setAttr = reinterpret_cast<DwmSetWindowAttributeFn>(::GetProcAddress(dwm, "DwmSetWindowAttribute"));
    bool rounded = false;
    if (setAttr)
    {
        // DWMWA_WINDOW_CORNER_PREFERENCE = 33, DWMWCP_ROUND = 2
        constexpr DWORD kDwmwaWindowCornerPreference = 33;
        constexpr DWORD kDwmwcpRound = 2;
        rounded = SUCCEEDED(setAttr(hwnd, kDwmwaWindowCornerPreference, &kDwmwcpRound, sizeof(kDwmwcpRound)));
        if (rounded)
        {
            // DWMWA_BORDER_COLOR = 34, DWMWA_COLOR_NONE = 0xFFFFFFFE：
            // 让 DWM 只负责 8px 圆角裁切与 Windows 11 原生柔和阴影，边框由 QSS 统一绘制，避免双层描边。
            constexpr DWORD kDwmwaBorderColor = 34;
            constexpr COLORREF kDwmwaColorNone = 0xFFFFFFFE;
            setAttr(hwnd, kDwmwaBorderColor, &kDwmwaColorNone, sizeof(kDwmwaColorNone));
        }
    }
    ::FreeLibrary(dwm);
    return rounded;
}
} // namespace
#endif

AppLifecycleManager::AppLifecycleManager(QObject *parent) : QObject(parent)
{
    if (auto *app = QCoreApplication::instance())
    {
        app->installEventFilter(this);
        connect(app, &QCoreApplication::aboutToQuit, this, [this]() {
            markQuitting();
            hideTrayIcon();
        });
    }

    if (auto *guiApp = qobject_cast<QGuiApplication *>(QCoreApplication::instance()))
    {
        // 系统关机/注销时放行窗口关闭，避免阻止操作系统关机。
        connect(guiApp, &QGuiApplication::commitDataRequest, this, [this](QSessionManager &) {
            markQuitting();
            hideTrayIcon();
        });
    }

#ifndef Q_OS_MACOS
    setupTrayIcon();
#endif
}

AppLifecycleManager::~AppLifecycleManager()
{
    hideTrayIcon();
    delete m_trayMenu;
    m_trayMenu = nullptr;
}

void AppLifecycleManager::attachWindow(QQuickWindow *window)
{
    m_window = window;
}

void AppLifecycleManager::retranslate()
{
    if (m_trayIcon)
    {
        m_trayIcon->setToolTip(tr("DataSafeBox Console"));
    }
    if (m_openAction)
    {
        m_openAction->setText(tr("Open DataSafeBox Console"));
    }
    if (m_quitAction)
    {
        m_quitAction->setText(tr("Quit"));
    }
}

void AppLifecycleManager::hideToBackground()
{
    if (!m_window)
    {
        return;
    }

#ifdef Q_OS_MACOS
    m_window->hide();
#else
    if (!m_trayIcon && QSystemTrayIcon::isSystemTrayAvailable())
    {
        setupTrayIcon();
    }

    if (m_trayIcon && QSystemTrayIcon::isSystemTrayAvailable())
    {
        if (!m_trayIcon->isVisible())
        {
            m_trayIcon->show();
        }
        m_window->hide();
        if (!m_shownTrayHint)
        {
            m_shownTrayHint = true;
            m_trayIcon->showMessage(tr("DataSafeBox Console"),
                                    tr("Minimized to system tray. Click the tray icon to reopen."),
                                    QSystemTrayIcon::Information, 3000);
        }
    }
    else
    {
        // 无系统托盘环境（如极简 Linux 桌面）回退到最小化，避免窗口无法找回。
        m_window->showMinimized();
    }
#endif
}

void AppLifecycleManager::showMainWindow()
{
    if (!m_window)
    {
        return;
    }

    if (m_window->windowStates() & Qt::WindowMinimized)
    {
        m_window->setWindowStates(m_window->windowStates() & ~Qt::WindowMinimized);
    }
    m_window->show();
    m_window->raise();
    m_window->requestActivate();
}

void AppLifecycleManager::requestQuit()
{
    markQuitting();
    hideTrayIcon();
    QCoreApplication::quit();
}

bool AppLifecycleManager::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_trayMenu && event)
    {
#ifdef Q_OS_WIN
        if (m_nativeRoundedMenu && (event->type() == QEvent::Show || event->type() == QEvent::WinIdChange))
        {
            applyWin11RoundedMenuFrame(m_trayMenu);
        }
#endif
    }
    else if (watched == QCoreApplication::instance() && event)
    {
        if (event->type() == QEvent::Close || event->type() == QEvent::Quit)
        {
            // macOS 上 Cmd+Q / Dock 退出会先向 QGuiApplication 发送 QEvent::Close，
            // 再向各顶层窗口转发 QCloseEvent；此处标记退出状态，确保窗口关闭不被拦截。
            markQuitting();
            hideTrayIcon();
        }
#ifdef Q_OS_MACOS
        else if (event->type() == QEvent::ApplicationActivate)
        {
            // macOS 上窗口隐藏后点击 Dock 图标会通过 applicationShouldHandleReopen
            // 触发 ApplicationActivate，此处恢复主窗口。
            if (m_window && !m_quitting && !m_window->isVisible())
            {
                showMainWindow();
            }
        }
#endif
    }

    return QObject::eventFilter(watched, event);
}

void AppLifecycleManager::markQuitting()
{
    if (!m_quitting)
    {
        m_quitting = true;
        emit quittingChanged();
    }
}

void AppLifecycleManager::setupTrayIcon()
{
#ifndef Q_OS_MACOS
    if (m_trayIcon || !QSystemTrayIcon::isSystemTrayAvailable())
    {
        return;
    }

    m_trayMenu = new QMenu();
    m_openAction = m_trayMenu->addAction(QIcon(QStringLiteral(":/icons/SafeLogo.svg")), QString());
    m_trayMenu->addSeparator();
    m_quitAction = m_trayMenu->addAction(QIcon(QStringLiteral(":/icons/icon-logout.svg")), QString());

#ifdef Q_OS_WIN
    m_nativeRoundedMenu = applyWin11RoundedMenuFrame(m_trayMenu);
    if (m_nativeRoundedMenu)
    {
        m_trayMenu->installEventFilter(this);
    }
    else
    {
        m_trayMenu->setWindowFlags(m_trayMenu->windowFlags() | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
        m_trayMenu->setAttribute(Qt::WA_TranslucentBackground);
    }
#else
    m_trayMenu->setWindowFlags(m_trayMenu->windowFlags() | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
    m_trayMenu->setAttribute(Qt::WA_TranslucentBackground);
#endif
    applyTrayMenuStyle();

    connect(m_openAction, &QAction::triggered, this, &AppLifecycleManager::showMainWindow);
    connect(m_quitAction, &QAction::triggered, this, &AppLifecycleManager::requestQuit);

    m_trayIcon = new QSystemTrayIcon(QIcon(QStringLiteral(":/icons/SafeLogo.svg")), this);
    m_trayIcon->setContextMenu(m_trayMenu);
    connect(m_trayIcon, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason reason) {
        if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick)
        {
            showMainWindow();
        }
    });
    connect(m_trayIcon, &QSystemTrayIcon::messageClicked, this, &AppLifecycleManager::showMainWindow);

    retranslate();
    m_trayIcon->show();
#endif
}

void AppLifecycleManager::applyTrayMenuStyle()
{
    if (!m_trayMenu)
    {
        return;
    }

    QFont menuFont = m_trayMenu->font();
#ifdef Q_OS_WIN
    menuFont.setFamily(QStringLiteral("Microsoft YaHei UI"));
#endif
    menuFont.setPixelSize(13);
    m_trayMenu->setFont(menuFont);

    // 8px 圆角与 Windows 11 DWM DWMWCP_ROUND 保持一致；Windows 10 / Linux 通过半透明背景渲染同款圆角。
    m_trayMenu->setStyleSheet(QStringLiteral("QMenu {"
                                             "    background-color: #FFFFFF;"
                                             "    border: 1px solid #E2E8F0;"
                                             "    border-radius: 8px;"
                                             "    padding: 6px;"
                                             "    icon-size: 16px;"
                                             "}"
                                             "QMenu::item {"
                                             "    background-color: transparent;"
                                             "    color: #1F1F1F;"
                                             "    font-family: \"Microsoft YaHei UI\", \"Segoe UI\", sans-serif;"
                                             "    font-size: 13px;"
                                             "    padding: 8px 16px 8px 12px;"
                                             "    margin: 1px 0px;"
                                             "    border-radius: 6px;"
                                             "    min-width: 176px;"
                                             "}"
                                             "QMenu::item:selected {"
                                             "    background-color: #EEF3F9;"
                                             "    color: #0F4C81;"
                                             "}"
                                             "QMenu::item:pressed {"
                                             "    background-color: #DCE7F5;"
                                             "    color: #0F4C81;"
                                             "}"
                                             "QMenu::icon {"
                                             "    padding-left: 12px;"
                                             "}"
                                             "QMenu::separator {"
                                             "    height: 1px;"
                                             "    background-color: #E8EDF3;"
                                             "    margin: 5px 8px;"
                                             "}"));
}

void AppLifecycleManager::hideTrayIcon()
{
    if (m_trayIcon && m_trayIcon->isVisible())
    {
        m_trayIcon->hide();
    }
}
