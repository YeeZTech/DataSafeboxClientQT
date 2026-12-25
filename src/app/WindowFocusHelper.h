#ifndef WINDOWFOCUSHELPER_H
#define WINDOWFOCUSHELPER_H

#include <QObject>
#include <QPointer>

class QQuickWindow;

// Restores native Win32 keyboard focus to the main Qt Quick window when a
// child native window (such as QtWebView's WebView2 host) still holds Win32
// focus off-screen or was just destroyed leaving GetFocus() == nullptr.
class WindowFocusHelper : public QObject
{
    Q_OBJECT
  public:
    explicit WindowFocusHelper(QObject *parent = nullptr);

    void attachWindow(QQuickWindow *window);
    Q_INVOKABLE void restoreFocus();

  protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

  private:
    QPointer<QQuickWindow> m_window;
};

#endif // WINDOWFOCUSHELPER_H
