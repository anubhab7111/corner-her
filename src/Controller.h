// Wires everything together and owns the policies:
//   * overlap: a request while one is showing is queued (or replaces the pending one)
//   * Do-not-disturb / snooze / fullscreen apply to *scheduled* appearances only;
//     anything you ask for explicitly (tray, sakshictl, hotkey) always shows
//   * the control-socket command set (also used by the tray)
#pragma once

#include "Config.h"

#include <QDateTime>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QTimer>

namespace sakshi {

class ControlServer;
class DialogueStore;
class OverlayWindow;
class Scheduler;
class TrayIcon;

class Controller : public QObject
{
    Q_OBJECT
public:
    enum class Source { Schedule, Manual };

    Controller(const Config &cfg, bool wantLayerShell, QObject *parent = nullptr);
    ~Controller() override;

    // Control socket, packs, tray. With `greetFirst` the scheduler only starts in greet(), so a
    // time slot that is open right now becomes the greeting instead of firing a second time.
    bool start(QString *error, bool greetFirst);
    void greet(); // startup greeting, then starts the scheduler

    QJsonObject handle(const QJsonObject &request);

    void summon(const QString &trigger, Source src);
    void say(const QString &text, const QString &mood, Source src);
    void setDnd(bool on);
    bool dnd() const { return m_dnd; }
    void snooze(int minutes);
    QDateTime snoozedUntil() const { return m_snoozeUntil; }
    bool snoozed() const;
    void setDocked(bool on); // stay in the corner (remembered across logins)
    bool docked() const { return m_docked; }
    bool reload(QString *message);
    bool setPack(const QString &id, QString *message);

    DialogueStore *store() const { return m_store; }
    Scheduler *scheduler() const { return m_scheduler; }

signals:
    void stateChanged(); // DND, snooze, pack or dialogue set changed (tray refreshes)

private:
    struct Pending
    {
        QString trigger, text, mood;
        Source src = Source::Manual;
        QDateTime queuedAt;
        bool peek = false; // peek first; the line is only picked once she's hovered
    };
    void enqueue(Pending p);
    void pump();
    void present(const Pending &p);
    void applyPackToOverlay();
    void loadState();
    void saveState() const;
    void setDozing(bool on);
    void checkFullscreen();

    Config m_cfg;
    DialogueStore *m_store = nullptr;
    OverlayWindow *m_overlay = nullptr;
    Scheduler *m_scheduler = nullptr;
    ControlServer *m_server = nullptr;
    TrayIcon *m_tray = nullptr;
    class HyprEvents *m_events = nullptr;
    QTimer m_fsCheck; // debounces fullscreen re-checks after focus/fullscreen events (docked only)
    QString m_peekTrigger;
    bool m_docked = false;
    QList<Pending> m_queue;
    bool m_checkingFullscreen = false;
    QTimer m_retry; // only runs while a scheduled appearance waits for fullscreen to end
    bool m_dnd = false;
    bool m_locked = false; // session locked (hypridle on_lock_cmd -> sakshictl lock)
    QDateTime m_snoozeUntil;
};

} // namespace sakshi
