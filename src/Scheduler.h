// Decides which trigger to show and when. Sources:
//   * time slots from config (morning, lunch, dinner, late_night with repeats)
//   * long continuous activity -> break_water
//   * random check-ins at random intervals
//   * coming back after a long idle (hypridle -> `sakshictl resume`)
//
// No polling: a single-shot QTimer is armed for the next due moment, recomputed from the wall
// clock every time it fires. The timer is capped at 10 minutes because QTimer runs on a
// monotonic clock that stops while the laptop is suspended; re-checking the wall clock
// regularly keeps a 07:30 slot from firing hours late after an overnight suspend.
// While the user is idle nothing is armed at all.
#pragma once

#include "Config.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QTimer>
#include <optional>

namespace sakshi {

class Scheduler : public QObject
{
    Q_OBJECT
public:
    Scheduler(const Config &cfg, const QString &statePath, QObject *parent = nullptr);

    void setConfig(const Config &cfg);
    void start();

    QString startupTrigger();       // greeting for app start; marks the matching slot as done
    QString suggestTrigger() const; // what "summon now" should say right now (no side effects)

    void onIdle();
    void onResume();
    void noteAppearance(); // any appearance (manual too): restarts the min gap, delays random check-ins
    bool isIdle() const { return m_idle; }
    QJsonObject status() const;

signals:
    void fire(const QString &trigger, const QString &reason);

private:
    bool inWindow(const ScheduleSlot &s, const QDateTime &t) const;
    QDateTime windowStart(const ScheduleSlot &s, const QDateTime &t) const; // start of the window containing t
    QDateTime windowEnd(const QDateTime &start, const ScheduleSlot &s) const;
    std::optional<QDateTime> slotDue(const ScheduleSlot &s, const QDateTime &now) const;
    QDateTime randomNext(const QDateTime &from) const;
    QDateTime nextDue(const QDateTime &now, QString *what = nullptr) const;
    void evaluate();
    void arm();
    void emitFire(const QString &trigger, const QString &reason, const QDateTime &now, bool random = false);
    void pushRandomPast(const QDateTime &now);
    qint64 consumeSuspendGap();
    void loadState();
    void saveState() const;

    Config m_cfg;
    QString m_statePath;
    QTimer m_timer;
    QHash<QString, QDateTime> m_lastFire; // slot id -> last time it fired
    bool m_idle = false;
    QDateTime m_idleSince, m_activeSince, m_nextRandom, m_lastEmit;
    // Suspend detection: the wall clock keeps running during suspend, the monotonic clock doesn't.
    QElapsedTimer m_mono;
    QDateTime m_lastWall;
};

} // namespace sakshi
