#include "Scheduler.h"
#include "Clock.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLoggingCategory>
#include <QRandomGenerator>
#include <QSaveFile>

Q_LOGGING_CATEGORY(lcSched, "sakshi.scheduler")

namespace sakshi {

namespace {
constexpr qint64 kMaxArmMs = 10 * 60 * 1000; // re-check the wall clock at least this often (real ms)
constexpr qint64 kMinArmMs = 250;
constexpr qint64 kLateMs = 30;
constexpr qint64 kSuspendThresholdMs = 2 * 60 * 1000; // ignore small clock adjustments (NTP)

QString pickOne(const QStringList &l)
{
    return l.isEmpty() ? QString() : l.at(QRandomGenerator::global()->bounded(l.size()));
}
} // namespace

Scheduler::Scheduler(const Config &cfg, const QString &statePath, QObject *parent)
    : QObject(parent)
    , m_cfg(cfg)
    , m_statePath(statePath)
{
    m_timer.setSingleShot(true);
    // CoarseTimer (5% slack) lets the kernel batch wakeups. Not VeryCoarseTimer: that rounds to
    // whole seconds, so a sub-second remainder can round to 0 and spin until the due time.
    m_timer.setTimerType(Qt::CoarseTimer);
    connect(&m_timer, &QTimer::timeout, this, &Scheduler::evaluate);
    loadState();
}

void Scheduler::setConfig(const Config &cfg)
{
    m_cfg = cfg;
    if (m_nextRandom.isValid())
        m_nextRandom = std::min(m_nextRandom, randomNext(Clock::now()));
    arm();
}

void Scheduler::start()
{
    consumeSuspendGap(); // take the first sample
    const QDateTime now = Clock::now();
    m_activeSince = now;
    if (!m_nextRandom.isValid())
        m_nextRandom = randomNext(now);
    arm();
}

// ---- time windows ---------------------------------------------------------------------------

bool Scheduler::inWindow(const ScheduleSlot &s, const QDateTime &t) const
{
    const QTime tt = t.time();
    if (s.from < s.to)
        return tt >= s.from && tt < s.to;
    return tt >= s.from || tt < s.to; // wraps past midnight
}

QDateTime Scheduler::windowStart(const ScheduleSlot &s, const QDateTime &t) const
{
    if (s.from < s.to || t.time() >= s.from)
        return QDateTime(t.date(), s.from);
    return QDateTime(t.date().addDays(-1), s.from);
}

QDateTime Scheduler::windowEnd(const QDateTime &start, const ScheduleSlot &s) const
{
    qint64 secs = s.from.secsTo(s.to);
    if (secs <= 0)
        secs += 24 * 3600;
    return start.addSecs(secs);
}

// When does this slot next want to fire? (<= now means "due now")
std::optional<QDateTime> Scheduler::slotDue(const ScheduleSlot &s, const QDateTime &now) const
{
    if (inWindow(s, now)) {
        const QDateTime start = windowStart(s, now);
        const QDateTime last = m_lastFire.value(s.id);
        if (!last.isValid() || last < start)
            return now; // not shown yet in this window (= today)
        if (s.repeatMin > 0) {
            const QDateTime again = last.addSecs(qint64(s.repeatMin) * 60);
            if (again < windowEnd(start, s))
                return again;
        }
    }
    QDateTime next(now.date(), s.from); // next opening of the window
    if (next <= now)
        next = next.addDays(1);
    return next;
}

QDateTime Scheduler::randomNext(const QDateTime &from) const
{
    const int lo = m_cfg.randomMinMin * 60, hi = std::max(m_cfg.randomMaxMin * 60, lo + 1);
    return from.addSecs(QRandomGenerator::global()->bounded(lo, hi)); // uniform in [min, max) = jitter
}

QDateTime Scheduler::nextDue(const QDateTime &now, QString *what) const
{
    QDateTime best = now.addDays(2);
    QString label = QStringLiteral("nothing");
    auto consider = [&](const QDateTime &t, const QString &name) {
        if (t.isValid() && t < best) {
            best = t;
            label = name;
        }
    };
    for (const ScheduleSlot &s : m_cfg.scheduleSlots)
        if (const auto d = slotDue(s, now))
            consider(*d, QStringLiteral("slot ") + s.id);
    if (m_cfg.breakActiveMin > 0 && !m_cfg.breakTrigger.isEmpty())
        consider(m_activeSince.addSecs(qint64(m_cfg.breakActiveMin) * 60), m_cfg.breakTrigger);
    if (!m_cfg.randomTriggers.isEmpty())
        consider(m_nextRandom, QStringLiteral("random"));
    if (m_lastEmit.isValid()) { // keep a minimum gap between appearances
        const QDateTime gapEnd = m_lastEmit.addSecs(qint64(m_cfg.minGapMin) * 60);
        if (gapEnd > best)
            best = gapEnd;
    }
    if (what)
        *what = label;
    return best;
}

// ---- main loop ------------------------------------------------------------------------------

void Scheduler::arm()
{
    m_timer.stop();
    if (m_idle || !m_activeSince.isValid())
        return; // nothing fires while away; onResume() re-arms
    const QDateTime now = Clock::now();
    QString what;
    const QDateTime due = nextDue(now, &what);
    // +kLateMs: aim slightly past the due time so a timer that fires a bit early (coarse
    // timers may) doesn't need another round trip.
    const qint64 realMs = std::clamp(Clock::toRealMs(std::max<qint64>(0, now.msecsTo(due))) + kLateMs, kMinArmMs, kMaxArmMs);
    m_timer.start(int(realMs));
    qCDebug(lcSched).noquote() << "next:" << what << "at" << due.toString(QStringLiteral("ddd HH:mm:ss"))
                               << "(timer" << realMs / 1000.0 << "s)";
}

// Random check-ins run on their own 60-150 min clock. Other appearances don't restart it (or a
// 90-min break reminder would starve them); they only keep it from landing right after them.
void Scheduler::pushRandomPast(const QDateTime &now)
{
    const QDateTime quiet = now.addSecs(qint64(m_cfg.randomQuietMin) * 60);
    if (!m_nextRandom.isValid() || m_nextRandom < quiet)
        m_nextRandom = quiet.addSecs(QRandomGenerator::global()->bounded(0, 10 * 60)); // + jitter
}

void Scheduler::emitFire(const QString &trigger, const QString &reason, const QDateTime &now, bool random)
{
    m_lastEmit = now;
    if (random)
        m_nextRandom = randomNext(now);
    else
        pushRandomPast(now);
    qCInfo(lcSched).noquote() << now.toString(QStringLiteral("HH:mm")) << "->" << trigger << "(" + reason + ")";
    emit fire(trigger, reason);
}

// How long the machine was suspended since the previous call (0 if it wasn't, or can't tell).
qint64 Scheduler::consumeSuspendGap()
{
    if (Clock::simulated())
        return 0;
    const QDateTime wall = QDateTime::currentDateTime();
    qint64 gap = 0;
    if (m_mono.isValid() && m_lastWall.isValid())
        gap = m_lastWall.msecsTo(wall) - m_mono.elapsed();
    m_mono.start();
    m_lastWall = wall;
    return gap > kSuspendThresholdMs ? gap : 0;
}

void Scheduler::evaluate()
{
    if (m_idle)
        return;
    const QDateTime now = Clock::now();
    // Lid closed before hypridle's idle timeout: we never got "idle", but the suspend still
    // was a break, so don't count it as continuous activity.
    if (const qint64 slept = consumeSuspendGap()) {
        qCInfo(lcSched) << "machine was suspended for" << slept / 60000 << "min";
        if (slept >= qint64(m_cfg.breakResetIdleMin) * 60000)
            m_activeSince = now;
    }
    if (m_lastEmit.isValid() && m_lastEmit.addSecs(qint64(m_cfg.minGapMin) * 60) > now) {
        arm();
        return;
    }
    // Priority: time slots, then the break reminder, then random check-ins. One per evaluation;
    // anything else that is due waits for the next round (after the minimum gap).
    for (const ScheduleSlot &s : m_cfg.scheduleSlots) {
        const auto d = slotDue(s, now);
        if (d && *d <= now) {
            m_lastFire[s.id] = now;
            saveState();
            emitFire(s.trigger, QStringLiteral("slot ") + s.id, now);
            arm();
            return;
        }
    }
    if (m_cfg.breakActiveMin > 0 && !m_cfg.breakTrigger.isEmpty()
        && m_activeSince.addSecs(qint64(m_cfg.breakActiveMin) * 60) <= now) {
        const qint64 mins = m_activeSince.secsTo(now) / 60;
        m_activeSince = now; // next reminder after another full stretch
        emitFire(m_cfg.breakTrigger, QStringLiteral("active for %1 min").arg(mins), now);
        arm();
        return;
    }
    if (!m_cfg.randomTriggers.isEmpty() && m_nextRandom.isValid() && m_nextRandom <= now) {
        emitFire(pickOne(m_cfg.randomTriggers), QStringLiteral("random"), now, true);
        arm();
        return;
    }
    arm();
}

// ---- idle tracking --------------------------------------------------------------------------

void Scheduler::onIdle()
{
    if (m_idle)
        return;
    m_idle = true;
    m_idleSince = Clock::now();
    m_timer.stop();
    qCInfo(lcSched) << "user idle";
}

void Scheduler::onResume()
{
    const QDateTime now = Clock::now();
    if (const qint64 slept = consumeSuspendGap(); slept > 0 && !m_idle) {
        m_idle = true; // resumed from a suspend we never heard about: that time was idle too
        m_idleSince = now.addMSecs(-slept);
    }
    if (!m_idle) {
        arm();
        return;
    }
    m_idle = false;
    const qint64 idleMin = m_idleSince.secsTo(now) / 60;
    qCInfo(lcSched) << "user back after" << idleMin << "min";
    if (idleMin >= m_cfg.breakResetIdleMin)
        m_activeSince = now; // that was a break; restart the "active for N minutes" count
    if (m_nextRandom <= now) // don't fire a stale random check-in the second you're back
        m_nextRandom = now.addSecs(QRandomGenerator::global()->bounded(5 * 60, 15 * 60));

    // A due time slot (say, morning) beats the generic welcome-back line.
    bool slotDueNow = false;
    for (const ScheduleSlot &s : m_cfg.scheduleSlots) {
        const auto d = slotDue(s, now);
        slotDueNow = slotDueNow || (d && *d <= now);
    }
    if (!slotDueNow && idleMin >= m_cfg.resumeIdleMin && !m_cfg.resumeTriggers.isEmpty()) {
        emitFire(pickOne(m_cfg.resumeTriggers), QStringLiteral("back after %1 min idle").arg(idleMin), now);
        arm();
        return;
    }
    evaluate();
}

void Scheduler::noteAppearance()
{
    const QDateTime now = Clock::now();
    m_lastEmit = now;
    pushRandomPast(now);
    arm();
}

// ---- startup / summon -----------------------------------------------------------------------

QString Scheduler::startupTrigger()
{
    const QDateTime now = Clock::now();
    QString trigger = m_cfg.startupFallback;
    for (const ScheduleSlot &s : m_cfg.scheduleSlots) {
        if (inWindow(s, now)) {
            trigger = s.trigger;
            m_lastFire[s.id] = now; // the greeting counts as this window's appearance
            saveState();
            break;
        }
    }
    m_lastEmit = now;
    m_nextRandom = randomNext(now);
    arm();
    return trigger;
}

QString Scheduler::suggestTrigger() const
{
    const QDateTime now = Clock::now();
    for (const ScheduleSlot &s : m_cfg.scheduleSlots)
        if (inWindow(s, now))
            return s.trigger;
    const QString r = pickOne(m_cfg.randomTriggers);
    return r.isEmpty() ? m_cfg.startupFallback : r;
}

QJsonObject Scheduler::status() const
{
    const QDateTime now = Clock::now();
    QString what;
    const QDateTime due = nextDue(now, &what);
    QJsonObject fired;
    for (auto it = m_lastFire.cbegin(); it != m_lastFire.cend(); ++it)
        fired.insert(it.key(), it.value().toString(Qt::ISODate));
    return {
        {"now", now.toString(Qt::ISODate)},
        {"simulated_clock", Clock::simulated()},
        {"idle", m_idle},
        {"active_since", m_activeSince.toString(Qt::ISODate)},
        {"next", m_idle ? QStringLiteral("(idle)") : what},
        {"next_at", m_idle ? QString() : due.toString(Qt::ISODate)},
        {"next_random_at", m_nextRandom.toString(Qt::ISODate)},
        {"slots_last_fired", fired},
    };
}

// ---- persistence ----------------------------------------------------------------------------
// schedule.json only stores when each slot last fired, so a restart doesn't repeat "morning".
// With a simulated clock (--fast / --fake-time) nothing is read or written.

void Scheduler::loadState()
{
    if (Clock::simulated())
        return;
    QFile f(m_statePath);
    if (!f.open(QIODevice::ReadOnly))
        return;
    const QJsonObject fired = QJsonDocument::fromJson(f.readAll()).object().value("slots_last_fired").toObject();
    for (auto it = fired.begin(); it != fired.end(); ++it)
        m_lastFire.insert(it.key(), QDateTime::fromString(it.value().toString(), Qt::ISODate));
}

void Scheduler::saveState() const
{
    if (Clock::simulated())
        return;
    QJsonObject fired;
    for (auto it = m_lastFire.cbegin(); it != m_lastFire.cend(); ++it)
        fired.insert(it.key(), it.value().toString(Qt::ISODate));
    QDir().mkpath(QFileInfo(m_statePath).absolutePath());
    QSaveFile f(m_statePath);
    if (f.open(QIODevice::WriteOnly)) {
        f.write(QJsonDocument(QJsonObject{{"slots_last_fired", fired}}).toJson());
        f.commit();
    }
}

} // namespace sakshi
