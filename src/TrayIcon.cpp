#include "TrayIcon.h"
#include "CharacterWidget.h"
#include "Controller.h"
#include "DialogueStore.h"
#include "Placeholder.h"

#include <QActionGroup>
#include <QApplication>
#include <QDBusConnection>
#include <QDBusServiceWatcher>
#include <QLoggingCategory>
#include <QMenu>
#include <QSystemTrayIcon>

Q_LOGGING_CATEGORY(lcTray, "sakshi.tray")

namespace sakshi {

namespace {
constexpr int kSettleIntervalMs = 1000;
constexpr int kSettleTries = 10;
} // namespace

TrayIcon::TrayIcon(Controller *controller, QObject *parent)
    : QObject(parent)
    , m_c(controller)
{
    m_settle.setInterval(kSettleIntervalMs);
    connect(&m_settle, &QTimer::timeout, this, [this] {
        if (m_icon) {
            m_settle.stop();
        } else if (QSystemTrayIcon::isSystemTrayAvailable()) {
            m_settle.stop();
            create();
        } else if (++m_tries >= kSettleTries) {
            m_settle.stop(); // watcher without a host; wait for the next registration
        }
    });
}

TrayIcon::~TrayIcon()
{
    delete m_menu;
}

void TrayIcon::start()
{
    if (QSystemTrayIcon::isSystemTrayAvailable()) {
        create();
        return;
    }
    qCInfo(lcTray) << "no tray host yet (waybar needs the \"tray\" module); waiting for one on D-Bus";
    // The StatusNotifierWatcher service appears when a tray host starts. Its host registers a
    // moment later, so re-check for a few seconds after the service shows up.
    m_watcher = new QDBusServiceWatcher(QStringLiteral("org.kde.StatusNotifierWatcher"), QDBusConnection::sessionBus(),
                                        QDBusServiceWatcher::WatchForRegistration, this);
    connect(m_watcher, &QDBusServiceWatcher::serviceRegistered, this, [this] {
        if (m_icon)
            return;
        m_tries = 0;
        m_settle.start();
    });
}

void TrayIcon::create()
{
    m_menu = new QMenu;
    m_icon = new QSystemTrayIcon(QIcon(placeholderIcon(64)), this);
    m_icon->setContextMenu(m_menu);
    connect(m_icon, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason r) {
        if (r == QSystemTrayIcon::Trigger) // left click
            m_c->handle({{"cmd", "summon"}});
    });
    // Queued: a menu action can cause stateChanged, and rebuilding (QMenu::clear deletes the
    // actions) while that action's triggered() is still being delivered would be a use-after-free.
    connect(m_c, &Controller::stateChanged, this, &TrayIcon::rebuildMenu, Qt::QueuedConnection);
    rebuildMenu();
    m_icon->show();
    qCInfo(lcTray) << "tray icon registered";
    if (m_watcher) { // Qt re-registers by itself if the tray host restarts later
        m_watcher->deleteLater();
        m_watcher = nullptr;
    }
}

void TrayIcon::rebuildMenu()
{
    if (!m_menu)
        return;
    m_menu->clear();
    DialogueStore *store = m_c->store();

    m_menu->addAction(QStringLiteral("Summon now"), this, [this] { m_c->handle({{"cmd", "summon"}}); });

    QMenu *triggers = m_menu->addMenu(QStringLiteral("Pick a trigger"));
    for (const QString &t : store->triggers())
        triggers->addAction(QStringLiteral("%1  (%2)").arg(t, store->moodFor(t)), this,
                            [this, t] { m_c->summon(t, Controller::Source::Manual); });

    QMenu *moods = m_menu->addMenu(QStringLiteral("Pick a mood"));
    for (const QString &m : CharacterWidget::knownMoods()) {
        moods->addAction(m, this, [this, m] {
            // A real line from a trigger with this mood if there is one, otherwise a preview.
            const QStringList ts = m_c->store()->triggersWithMood(m);
            if (!ts.isEmpty()) {
                const QString t = ts.at(int(QDateTime::currentMSecsSinceEpoch() % ts.size()));
                if (const auto line = m_c->store()->pick(t)) {
                    m_c->say(*line, m, Controller::Source::Manual);
                    return;
                }
            }
            m_c->say(QStringLiteral("(%1)").arg(m), m, Controller::Source::Manual);
        });
    }

    QMenu *packs = m_menu->addMenu(QStringLiteral("Dialogue pack"));
    auto *group = new QActionGroup(packs);
    group->setExclusive(true);
    for (const QString &id : store->packIds()) {
        QAction *a = packs->addAction(store->packLabel(id), this, [this, id] {
            QString msg;
            m_c->setPack(id, &msg);
        });
        a->setCheckable(true);
        a->setChecked(id == store->activePack());
        group->addAction(a);
    }

    m_menu->addSeparator();
    if (m_c->snoozed())
        m_menu->addAction(QStringLiteral("Snoozed until %1 - cancel").arg(m_c->snoozedUntil().toString("HH:mm")), this,
                          [this] { m_c->snooze(0); });
    else
        m_menu->addAction(QStringLiteral("Snooze 1 h"), this, [this] { m_c->snooze(60); });
    QAction *dock = m_menu->addAction(QStringLiteral("Stay with me (docked)"), this, [this](bool on) { m_c->setDocked(on); });
    dock->setCheckable(true);
    dock->setChecked(m_c->docked());
    QAction *dnd = m_menu->addAction(QStringLiteral("Do not disturb"), this, [this](bool on) { m_c->setDnd(on); });
    dnd->setCheckable(true);
    dnd->setChecked(m_c->dnd());

    m_menu->addSeparator();
    m_menu->addAction(QStringLiteral("Reload dialogues"), this, [this] {
        QString msg;
        m_c->reload(&msg);
    });
    m_menu->addAction(QStringLiteral("Quit"), qApp, &QApplication::quit);

    QString tip = QStringLiteral("Sakshi - %1").arg(store->packLabel(store->activePack()));
    if (m_c->dnd())
        tip += QStringLiteral(" - do not disturb");
    else if (m_c->snoozed())
        tip += QStringLiteral(" - snoozed");
    m_icon->setToolTip(tip);
}

} // namespace sakshi
