#include "Controller.h"
#include "CharacterWidget.h"
#include "ControlServer.h"
#include "DialogueStore.h"
#include "HyprEvents.h"
#include "Hyprland.h"
#include "OverlayWindow.h"
#include "Paths.h"
#include "Scheduler.h"
#include "TrayIcon.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLoggingCategory>
#include <QRandomGenerator>
#include <QSaveFile>

Q_LOGGING_CATEGORY(lcCtl, "sakshi.controller")

namespace sakshi {

namespace {
constexpr int kMaxQueue = 8;
constexpr int kFullscreenRetryMs = 30 * 1000;
constexpr int kGapBetweenAppearancesMs = 600;

QString statePath() { return paths::stateDir() + QStringLiteral("/state.json"); }

QString historyPath()
{
    const QString env = qEnvironmentVariable("SAKSHI_HISTORY"); // for tests
    return env.isEmpty() ? paths::stateDir() + QStringLiteral("/history.json") : env;
}
} // namespace

Controller::Controller(const Config &cfg, bool wantLayerShell, QObject *parent)
    : QObject(parent)
    , m_cfg(cfg)
{
    m_store = new DialogueStore(m_cfg.resolvedPacksDir(), historyPath(), m_cfg.historySize, this);
    m_overlay = new OverlayWindow(m_cfg, wantLayerShell);
    m_scheduler = new Scheduler(m_cfg, paths::stateDir() + QStringLiteral("/schedule.json"), this);

    connect(m_overlay, &OverlayWindow::finished, this, [this] { QTimer::singleShot(kGapBetweenAppearancesMs, this, &Controller::pump); });
    connect(m_scheduler, &Scheduler::fire, this, [this](const QString &trigger, const QString &reason) {
        // Low-key moments (random check-ins) peek first unless she's docked anyway.
        if (!m_docked && m_cfg.peekFor.contains(reason))
            enqueue({trigger, QString(), QString(), Source::Schedule, QDateTime::currentDateTime(), true});
        else
            summon(trigger, Source::Schedule);
    });
    connect(m_overlay, &OverlayWindow::peekAccepted, this, [this] {
        const auto line = m_store->pick(m_peekTrigger);
        if (!line) {
            m_overlay->dismiss();
            return;
        }
        qCInfo(lcCtl).noquote() << "peek accepted:" << m_peekTrigger;
        m_overlay->continuePeek({*line, m_store->moodFor(m_peekTrigger)});
    });
    connect(m_overlay, &OverlayWindow::restingClicked, this, [this] { // docked click = a line (like SUPER+Y)
        if (m_queue.isEmpty())
            summon(m_scheduler->suggestTrigger(), Source::Manual);
    });
    m_events = new HyprEvents(this);
    connect(m_events, &HyprEvents::received, this, [this](const QString &name, const QString &) {
        static const QStringList relevant{"fullscreen", "activewindowv2", "workspacev2", "focusedmonv2", "closewindow", "openwindow"};
        if (m_docked && relevant.contains(name))
            m_fsCheck.start();
    });
    connect(m_events, &HyprEvents::connected, this, [this] { if (m_docked) m_fsCheck.start(); });
    m_fsCheck.setSingleShot(true);
    m_fsCheck.setInterval(150);
    connect(&m_fsCheck, &QTimer::timeout, this, &Controller::checkFullscreen);
    connect(m_store, &DialogueStore::changed, this, [this] {
        applyPackToOverlay();
        emit stateChanged();
    });
    m_retry.setSingleShot(true);
    connect(&m_retry, &QTimer::timeout, this, &Controller::pump);
    loadState();
}

Controller::~Controller()
{
    saveState();
    delete m_overlay; // top-level widget, not parented to us
}

bool Controller::start(QString *error, bool greetFirst)
{
    m_server = new ControlServer([this](const QJsonObject &r) { return handle(r); }, this);
    if (!m_server->listen(paths::socketPath(), error))
        return false;

    QString msg;
    if (!m_store->reload(&msg)) {
        qCWarning(lcCtl).noquote() << "dialogue packs failed to load:" << msg;
    } else {
        qCInfo(lcCtl).noquote() << "dialogue packs from" << m_store->packsDir() << "-" << msg;
        QString err;
        if (!m_store->setActivePack(m_cfg.activePack, &err))
            qCWarning(lcCtl).noquote() << "config active_pack:" << err << "- using" << m_store->defaultPack();
        qCInfo(lcCtl).noquote() << "active pack:" << m_store->activePack();
    }
    applyPackToOverlay();

    m_tray = new TrayIcon(this, this);
    m_tray->start();
    m_events->start();
    if (m_docked) { // remembered from last time
        m_overlay->setDocked(true);
        m_fsCheck.start();
    }
    if (!greetFirst)
        m_scheduler->start();
    return true;
}

void Controller::greet()
{
    const QString t = m_scheduler->startupTrigger(); // marks an open slot as shown for today
    qCInfo(lcCtl).noquote() << "startup greeting:" << t;
    summon(t, Source::Schedule);
    m_scheduler->start();
}

void Controller::applyPackToOverlay()
{
    m_overlay->setAssets(m_store->assets(), m_store->emojiFont());
}

// ---- requests -------------------------------------------------------------------------------

void Controller::summon(const QString &trigger, Source src)
{
    enqueue({trigger, QString(), QString(), src, QDateTime::currentDateTime()});
}

void Controller::say(const QString &text, const QString &mood, Source src)
{
    enqueue({QString(), text, mood.isEmpty() ? QStringLiteral("happy") : mood, src, QDateTime::currentDateTime()});
}

void Controller::enqueue(Pending p)
{
    if (m_cfg.overlapPolicy == QLatin1String("replace"))
        m_queue.clear(); // only the newest request survives until the current one finishes
    m_queue << p;
    while (m_queue.size() > kMaxQueue)
        m_queue.removeFirst();
    pump();
}

void Controller::pump()
{
    // Nothing shows while the session is locked: it would play behind the lock screen.
    if (m_overlay->busy() || m_checkingFullscreen || m_locked)
        return;
    const QDateTime now = QDateTime::currentDateTime();
    m_queue.removeIf([&](const Pending &p) {
        return p.src == Source::Schedule && p.queuedAt.secsTo(now) > qint64(m_cfg.queueMaxAgeMin) * 60;
    });
    if (m_queue.isEmpty())
        return;

    // Explicit requests jump the queue and ignore DND / snooze / fullscreen.
    for (qsizetype i = 0; i < m_queue.size(); ++i) {
        if (m_queue[i].src == Source::Manual) {
            present(m_queue.takeAt(i));
            return;
        }
    }

    if (snoozed()) {
        qCInfo(lcCtl) << "snoozed: skipping" << m_queue.size() << "scheduled appearance(s)";
        m_queue.clear();
        return;
    }
    if (m_dnd) {
        if (m_cfg.dndPolicy == QLatin1String("skip")) {
            qCInfo(lcCtl) << "do-not-disturb: skipping scheduled appearance";
            m_queue.clear();
        }
        return; // "queue": wait until DND is switched off (setDnd calls pump)
    }
    if (m_cfg.dndSkipFullscreen && hypr::available()) {
        m_checkingFullscreen = true;
        hypr::queryActiveFullscreen(this, [this](hypr::FullscreenState state) {
            m_checkingFullscreen = false;
            // Only real fullscreen (games, videos) holds scheduled lines; maximized doesn't.
            const bool fullscreen = state == hypr::FullscreenState::Fullscreen;
            if (m_queue.isEmpty() || m_overlay->busy()) {
                pump();
                return;
            }
            if (!fullscreen) {
                present(m_queue.takeFirst());
            } else if (m_cfg.dndPolicy == QLatin1String("skip")) {
                qCInfo(lcCtl) << "fullscreen window: skipping scheduled appearance";
                m_queue.removeFirst();
                pump();
            } else {
                qCInfo(lcCtl) << "fullscreen window: retrying in" << kFullscreenRetryMs / 1000 << "s";
                m_retry.start(kFullscreenRetryMs);
            }
        });
        return;
    }
    present(m_queue.takeFirst());
}

void Controller::present(const Pending &p)
{
    if (p.peek && !m_docked) {
        m_peekTrigger = p.trigger;
        qCInfo(lcCtl).noquote() << "peeking for" << p.trigger << "(scheduled)";
        m_scheduler->noteAppearance();
        m_overlay->peek(QStringLiteral("neutral"));
        return;
    }
    QString text = p.text;
    if (text.isEmpty()) {
        const auto line = m_store->pick(p.trigger);
        if (!line) {
            qCWarning(lcCtl).noquote() << "no lines for trigger" << p.trigger << "in pack" << m_store->activePack();
            QTimer::singleShot(0, this, &Controller::pump);
            return;
        }
        text = *line;
    }
    const QString mood = p.mood.isEmpty() ? m_store->moodFor(p.trigger) : p.mood;
    // Log what/why, never the dialogue text itself.
    qCInfo(lcCtl).noquote() << "showing" << (p.trigger.isEmpty() ? QStringLiteral("custom text") : p.trigger)
                            << "mood" << mood << (p.src == Source::Manual ? "(manual)" : "(scheduled)");
    m_scheduler->noteAppearance();
    m_overlay->present({text, mood});
}

// ---- state ----------------------------------------------------------------------------------

void Controller::setDnd(bool on)
{
    if (m_dnd == on)
        return;
    m_dnd = on;
    saveState();
    emit stateChanged();
    if (!on)
        pump();
}

bool Controller::snoozed() const
{
    return m_snoozeUntil.isValid() && QDateTime::currentDateTime() < m_snoozeUntil;
}

void Controller::snooze(int minutes)
{
    m_snoozeUntil = minutes > 0 ? QDateTime::currentDateTime().addSecs(qint64(minutes) * 60) : QDateTime();
    saveState();
    emit stateChanged();
}

bool Controller::reload(QString *message)
{
    QString warning;
    const Config c = Config::load(m_cfg.sourcePath, &warning);
    if (!warning.isEmpty())
        qCWarning(lcCtl).noquote() << warning;
    const bool packChanged = c.activePack != m_cfg.activePack;
    m_cfg = c;
    m_overlay->setConfig(m_cfg);
    m_scheduler->setConfig(m_cfg);
    m_store->setHistorySize(m_cfg.historySize);
    m_store->setPacksDir(m_cfg.resolvedPacksDir());
    QString msg;
    const bool ok = m_store->reload(&msg);
    if (ok && packChanged) {
        QString err;
        if (!m_store->setActivePack(m_cfg.activePack, &err))
            msg += QStringLiteral("; ") + err;
    }
    if (message)
        *message = (ok ? QStringLiteral("reloaded config + packs (active: %1): %2").arg(m_store->activePack(), msg)
                       : QStringLiteral("config reloaded, packs failed: %1").arg(msg))
                   + (warning.isEmpty() ? QString() : QStringLiteral("\nconfig warnings: ") + warning);
    emit stateChanged();
    return ok;
}

bool Controller::setPack(const QString &id, QString *message)
{
    QString err;
    if (!m_store->setActivePack(id, &err)) {
        if (message) *message = err;
        return false;
    }
    m_cfg.activePack = m_store->activePack();
    // Persist the choice in config.json (only the "active_pack" value is rewritten).
    if (!Config::writeActivePack(m_cfg.sourcePath, m_cfg.activePack, &err))
        qCWarning(lcCtl).noquote() << "could not save active_pack to config:" << err;
    if (message)
        *message = QStringLiteral("dialogue pack: %1 (%2)").arg(m_cfg.activePack, m_store->packLabel(m_cfg.activePack));
    emit stateChanged();
    return true;
}

void Controller::setDocked(bool on)
{
    if (m_docked == on)
        return;
    m_docked = on;
    saveState();
    qCInfo(lcCtl) << "docked:" << on;
    if (on) {
        m_overlay->setDocked(true);
        if (m_store->hasTrigger(QStringLiteral("dock_hello")))
            summon(QStringLiteral("dock_hello"), Source::Manual); // shown once she's resting
        m_fsCheck.start();
    } else {
        // A goodbye line first (if you wrote one), then she leaves after it.
        if (m_store->hasTrigger(QStringLiteral("dock_bye")) && m_overlay->resting())
            if (const auto line = m_store->pick(QStringLiteral("dock_bye")))
                m_overlay->present({*line, m_store->moodFor(QStringLiteral("dock_bye"))});
        m_overlay->setDocked(false);
    }
    emit stateChanged();
}

void Controller::setDozing(bool on)
{
    m_overlay->setDozing(on); // only shows while she rests docked
}

void Controller::checkFullscreen()
{
    if (!m_docked || !hypr::available())
        return;
    // Docked she sits over the window's corner, so maximized (SUPER+F) hides her too.
    hypr::queryActiveFullscreen(this, [this](hypr::FullscreenState state) {
        if (m_docked)
            m_overlay->setSuppressed(state != hypr::FullscreenState::None);
    });
}

void Controller::loadState()
{
    QFile f(statePath());
    if (!f.open(QIODevice::ReadOnly))
        return;
    const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
    m_dnd = o.value("dnd").toBool(false);
    m_docked = o.value("docked").toBool(false);
    m_snoozeUntil = QDateTime::fromString(o.value("snooze_until").toString(), Qt::ISODate);
}

void Controller::saveState() const
{
    QDir().mkpath(QFileInfo(statePath()).absolutePath());
    QSaveFile f(statePath());
    if (!f.open(QIODevice::WriteOnly))
        return;
    f.write(QJsonDocument(QJsonObject{{"dnd", m_dnd},
                                      {"docked", m_docked},
                                      {"snooze_until", snoozed() ? m_snoozeUntil.toString(Qt::ISODate) : QString()}})
                .toJson());
    f.commit();
}

// ---- control socket -------------------------------------------------------------------------

QJsonObject Controller::handle(const QJsonObject &req)
{
    const QString cmd = req.value("cmd").toString();
    auto ok = [](const QString &msg) { return QJsonObject{{"ok", true}, {"msg", msg}}; };
    auto err = [](const QString &msg) { return QJsonObject{{"ok", false}, {"msg", msg}}; };

    if (cmd == "summon") {
        // --if-idle (hot corner, hotkey spam): don't stack visits while she's showing or queued,
        // and don't queue one behind the lock screen (it would pop out right after unlock).
        if (req.value("if_idle").toBool()
            && (m_locked || m_overlay->busy() || !m_queue.isEmpty() || m_checkingFullscreen))
            return ok(m_locked ? QStringLiteral("session locked; not now") : QStringLiteral("already here"));
        QString t = req.value("trigger").toString();
        if (t.isEmpty())
            t = m_scheduler->suggestTrigger();
        if (!m_store->hasTrigger(t))
            return err(QStringLiteral("unknown trigger '%1' (pack %2 has: %3)").arg(t, m_store->activePack(), m_store->triggers().join(", ")));
        summon(t, Source::Manual);
        return ok(QStringLiteral("summoning %1").arg(t));
    }
    if (cmd == "say") {
        const QString text = req.value("text").toString();
        const QString mood = req.value("mood").toString(QStringLiteral("happy"));
        if (text.isEmpty())
            return err(QStringLiteral("nothing to say"));
        if (!CharacterWidget::knownMoods().contains(mood))
            return err(QStringLiteral("unknown mood '%1' (moods: %2)").arg(mood, CharacterWidget::knownMoods().join(", ")));
        say(text, mood, Source::Manual);
        return ok(QStringLiteral("saying it with mood %1").arg(mood));
    }
    if (cmd == "dnd") {
        const QString s = req.value("state").toString(QStringLiteral("toggle"));
        if (s == "on") setDnd(true);
        else if (s == "off") setDnd(false);
        else if (s == "toggle") setDnd(!m_dnd);
        else return err(QStringLiteral("dnd expects on|off|toggle"));
        return ok(QStringLiteral("do not disturb: %1").arg(m_dnd ? "on" : "off"));
    }
    if (cmd == "snooze") {
        const int m = req.value("minutes").toInt(-1);
        if (m < 0)
            return err(QStringLiteral("snooze expects minutes >= 0"));
        snooze(m);
        return ok(m == 0 ? QStringLiteral("snooze cancelled")
                         : QStringLiteral("snoozed until %1").arg(m_snoozeUntil.toString(QStringLiteral("HH:mm"))));
    }
    if (cmd == "idle") {
        m_scheduler->onIdle();
        setDozing(true);
        return ok(QStringLiteral("noted: idle"));
    }
    if (cmd == "resume") {
        // hypridle's on-resume fires on the first keypress, often while the lock screen is
        // still up; in that case the real "welcome back" happens at unlock.
        if (m_locked)
            return ok(QStringLiteral("noted, but the session is locked; waiting for unlock"));
        m_scheduler->onResume();
        setDozing(false);
        return ok(QStringLiteral("noted: back"));
    }
    if (cmd == "lock") {
        m_locked = true;
        m_scheduler->onIdle();
        setDozing(true);
        return ok(QStringLiteral("noted: locked"));
    }
    if (cmd == "unlock") {
        m_locked = false;
        m_scheduler->onResume();
        setDozing(false);
        pump();
        return ok(QStringLiteral("noted: unlocked"));
    }
    if (cmd == "peek") { // try a peek now (normally only random check-ins peek)
        QString t = req.value("trigger").toString();
        if (t.isEmpty())
            t = m_scheduler->suggestTrigger();
        if (!m_store->hasTrigger(t))
            return err(QStringLiteral("unknown trigger '%1'").arg(t));
        if (m_docked)
            return err(QStringLiteral("she's docked; peeks only happen in visit mode"));
        enqueue({t, QString(), QString(), Source::Manual, QDateTime::currentDateTime(), true});
        return ok(QStringLiteral("peeking (hover her to bring her out)"));
    }
    if (cmd == "dock") {
        const QString st = req.value("state").toString(QStringLiteral("toggle"));
        if (st == "on") setDocked(true);
        else if (st == "off") setDocked(false);
        else if (st == "toggle") setDocked(!m_docked);
        else return err(QStringLiteral("dock expects on|off|toggle"));
        return ok(QStringLiteral("docked: %1").arg(m_docked ? "on" : "off"));
    }
    if (cmd == "reload") {
        QString msg;
        const bool good = reload(&msg);
        return good ? ok(msg) : err(msg);
    }
    if (cmd == "pack") {
        const QString id = req.value("id").toString();
        if (id.isEmpty()) {
            QStringList lines;
            for (const QString &p : m_store->packIds())
                lines << QStringLiteral("%1 %2  (%3)").arg(p == m_store->activePack() ? "*" : " ", p, m_store->packLabel(p));
            return ok(lines.join('\n'));
        }
        QString msg;
        return setPack(id, &msg) ? ok(msg) : err(msg);
    }
    if (cmd == "list") {
        QStringList lines{QStringLiteral("pack: %1").arg(m_store->activePack())};
        for (const QString &t : m_store->triggers())
            lines << QStringLiteral("  %1 (%2)").arg(t, m_store->moodFor(t));
        lines << QStringLiteral("moods: %1").arg(CharacterWidget::knownMoods().join(' '));
        return ok(lines.join('\n'));
    }
    if (cmd == "status") {
        QJsonObject data = m_scheduler->status();
        data.insert("pack", m_store->activePack());
        data.insert("dnd", m_dnd);
        data.insert("locked", m_locked);
        data.insert("snoozed_until", snoozed() ? m_snoozeUntil.toString(Qt::ISODate) : QString());
        data.insert("showing", m_overlay->busy());
        data.insert("docked", m_docked);
        data.insert("hidden_for_fullscreen", m_overlay->suppressed());
        data.insert("queued", int(m_queue.size()));
        data.insert("layer_shell", m_overlay->usingLayerShell());
        return {{"ok", true}, {"data", data}};
    }
    if (cmd == "quit") {
        QTimer::singleShot(0, qApp, &QCoreApplication::quit);
        return ok(QStringLiteral("bye"));
    }
    return err(QStringLiteral("unknown command '%1'").arg(cmd));
}

} // namespace sakshi
