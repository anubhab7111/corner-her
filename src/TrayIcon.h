// System tray icon. On Wayland, QSystemTrayIcon talks StatusNotifierItem over D-Bus, which is
// what waybar's "tray" module hosts; the menu is exported over D-Bus too (rendered by waybar).
#pragma once

#include <QObject>
#include <QTimer>

class QSystemTrayIcon;
class QMenu;
class QDBusServiceWatcher;

namespace sakshi {

class Controller;

class TrayIcon : public QObject
{
    Q_OBJECT
public:
    TrayIcon(Controller *controller, QObject *parent = nullptr);
    ~TrayIcon() override;
    // Shows the icon now if a tray host (e.g. waybar's "tray" module) exists; otherwise waits
    // for one to appear on D-Bus. Event-driven: no polling while there is no tray.
    void start();

private:
    void create();
    void rebuildMenu();

    Controller *m_c;
    QSystemTrayIcon *m_icon = nullptr;
    QMenu *m_menu = nullptr;
    QDBusServiceWatcher *m_watcher = nullptr;
    QTimer m_settle; // short retry after the watcher appears, until a host has registered
    int m_tries = 0;
};

} // namespace sakshi
