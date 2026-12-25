#include "WindowFocusHelper.h"
#include <QEvent>
#include <QQuickWindow>

#if defined(Q_OS_WIN)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

WindowFocusHelper::WindowFocusHelper(QObject *parent) : QObject(parent)
{
}

void WindowFocusHelper::attachWindow(QQuickWindow *window)
{
    if (m_window == window)
    {
        return;
    }
    if (m_window)
    {
        m_window->removeEventFilter(this);
    }
    m_window = window;
    if (m_window)
    {
        m_window->installEventFilter(this);
    }
}

void WindowFocusHelper::restoreFocus()
{
#if defined(Q_OS_WIN)
    if (!m_window)
    {
        return;
    }
    HWND mainHwnd = reinterpret_cast<HWND>(m_window->winId());
    if (!mainHwnd)
    {
        return;
    }
    HWND activeHwnd = ::GetActiveWindow();
    HWND foregroundHwnd = ::GetForegroundWindow();
    if (activeHwnd != mainHwnd && foregroundHwnd != mainHwnd)
    {
        return;
    }
    HWND focusHwnd = ::GetFocus();
    if (focusHwnd == mainHwnd)
    {
        return;
    }
    // Only reclaim focus when Win32 focus is unset (e.g., after a focused child
    // WebView2 HWND was destroyed) or still held by a native child HWND of this
    // window (e.g., CasdoorWebView moved off-screen after login).
    if (!focusHwnd || ::IsChild(mainHwnd, focusHwnd))
    {
        ::SetFocus(mainHwnd);
    }
#endif
}

bool WindowFocusHelper::eventFilter(QObject *watched, QEvent *event)
{
#if defined(Q_OS_WIN)
    if (watched == m_window && event && event->type() == QEvent::MouseButtonPress)
    {
        // Clicking an on-screen WebView2 sends WM_LBUTTONDOWN directly to its
        // child HWND, never to m_window. Receiving MouseButtonPress here means
        // the user clicked Qt QML UI and expects keyboard focus in Qt.
        restoreFocus();
    }
#else
    Q_UNUSED(watched);
    Q_UNUSED(event);
#endif
    return QObject::eventFilter(watched, event);
}
