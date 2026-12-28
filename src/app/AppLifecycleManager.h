#ifndef APPLIFECYCLEMANAGER_H
#define APPLIFECYCLEMANAGER_H

#include <QObject>
#include <QPointer>

class QAction;
class QMenu;
class QQuickWindow;
class QSystemTrayIcon;

// 管理桌面端窗口关闭与后台驻留生命周期（方案 A）：
// - Windows / Linux：提供系统托盘图标与右键菜单；已登录时点关闭隐藏到托盘，
//   单击/双击托盘图标或再次启动应用可恢复窗口，托盘右键“退出”彻底退出进程（保留登录态）。
// - macOS：遵循原生 HIG，已登录时点红点/Cmd+W 隐藏窗口并保留 Dock 图标，
//   点击 Dock 图标恢复窗口，Cmd+Q / Dock 右键“退出”直接退出进程（不拦截）。
class AppLifecycleManager : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool quitting READ isQuitting NOTIFY quittingChanged)

  public:
    explicit AppLifecycleManager(QObject *parent = nullptr);
    ~AppLifecycleManager() override;

    void attachWindow(QQuickWindow *window);
    void retranslate();

    bool isQuitting() const
    {
        return m_quitting;
    }

    Q_INVOKABLE void hideToBackground();
    Q_INVOKABLE void showMainWindow();
    Q_INVOKABLE void requestQuit();

  signals:
    void quittingChanged();

  protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

  private:
    void markQuitting();
    void setupTrayIcon();
    void applyTrayMenuStyle();
    void hideTrayIcon();

    QPointer<QQuickWindow> m_window;
    bool m_quitting = false;
    bool m_shownTrayHint = false;
    bool m_nativeRoundedMenu = false;
    QSystemTrayIcon *m_trayIcon = nullptr;
    QMenu *m_trayMenu = nullptr;
    QAction *m_openAction = nullptr;
    QAction *m_quitAction = nullptr;
};

#endif // APPLIFECYCLEMANAGER_H
