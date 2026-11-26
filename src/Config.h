// User configuration: ~/.config/sakshi/config.json (written with defaults on first run).
// JSON rather than TOML because Qt ships a JSON parser and we want zero extra deps.
#pragma once

#include <QColor>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>
#include <QTime>

namespace sakshi {

struct ScheduleSlot
{
    QString id;        // unique key used for "already fired in this window" bookkeeping
    QString trigger;   // dialogue trigger name
    QTime from, to;    // active window; may wrap past midnight (from > to)
    int repeatMin = 0; // 0 = once per window (i.e. once per day); otherwise repeat while inside the window
};

struct Config
{
    // --- master switch ---
    bool enabled = true; // false: the daemon exits at start (sakshictl power / notification-center button)

    // --- dialogue packs ---
    QString packsDir;   // "" = auto-detect (see resolvedPacksDir)
    QString activePack; // verbatim | composed | mixed | "" (= packs.json default_pack)
    int historySize = 15;

    // --- window / look ---
    QString backend;   // auto | layershell | x11
    QString corner;    // bottom-right | bottom-left | top-right | top-left
    QString monitor;   // "focused" or an output name like "eDP-1"
    QString slideAxis; // horizontal | vertical
    int edgeMarginX = 24, edgeMarginY = 0;
    bool mirrorOnLeft = false; // flip the art in left corners (off: the art is front-facing)
    int slideInMs = 450, slideOutMs = 350;
    double overshoot = 1.4;
    int typeMs = 35, holdBaseMs = 2500, holdPerCharMs = 60;
    int bubbleMaxWidth = 300;
    QString fontFamily;
    int fontSize = 13;
    QColor bubbleColor, bubbleBorder, textColor;
    QString bubbleStyle; // pixel | rounded

    // --- behaviour ---
    bool greetOnStartup = true;

    // --- presence: peeks (docked mode itself is runtime state, not config) ---
    QStringList peekFor;      // scheduled reasons that peek first, e.g. "random" check-ins
    double peekVisible = 0.45; // share of her box that shows while peeking
    int peekWaitS = 8;        // no hover within this long: she slips back
    QString overlapPolicy; // queue | replace
    bool dndSkipFullscreen = true;
    QString dndPolicy;     // queue | skip
    int queueMaxAgeMin = 30;

    // --- schedule ---
    int minGapMin = 3;
    QString startupFallback;
    QList<ScheduleSlot> scheduleSlots;
    QStringList randomTriggers;
    int randomMinMin = 60, randomMaxMin = 150;
    int randomQuietMin = 20; // after any other appearance, no random check-in for this long
    QString breakTrigger;
    int breakActiveMin = 90, breakResetIdleMin = 5;
    int resumeIdleMin = 20;
    QStringList resumeTriggers;

    QString sourcePath; // file this config was loaded from

    static QJsonObject defaultsJson();
    static QString defaultPath();
    // Loads `path` (creating it with defaults if missing). User values are deep-merged over
    // the defaults, so a config file only needs the keys you want to change.
    static Config load(const QString &path, QString *warning = nullptr);
    // Rewrites one top-level scalar (string, bool, number) in the file, inserting the key if it is
    // missing; everything else keeps its formatting byte for byte. Nested keys are never touched.
    static bool writeValue(const QString &path, const QString &key, const QJsonValue &value,
                           QString *error = nullptr);
    static bool writeActivePack(const QString &path, const QString &pack, QString *error = nullptr);

    QString resolvedPacksDir() const;
};

} // namespace sakshi
