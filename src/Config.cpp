#include "Config.h"
#include "JsonEdit.h"
#include "Paths.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>

#ifndef SAKSHI_SOURCE_DIR
#define SAKSHI_SOURCE_DIR ""
#endif
#ifndef SAKSHI_INSTALL_DATADIR
#define SAKSHI_INSTALL_DATADIR "/usr/share/sakshi"
#endif

namespace sakshi {

namespace {

// Written verbatim to ~/.config/sakshi/config.json on first run (keeps this key order).
const char kDefaultConfig[] = R"JSON({
  "_comment": "Sakshi config. Remove a key to get its default back. Times are 24h HH:MM. Apply edits with: sakshictl reload",

  "enabled": true,
  "active_pack": "",
  "packs_dir": "",
  "history_size": 15,

  "backend": "auto",
  "corner": "bottom-right",
  "monitor": "focused",
  "slide_axis": "horizontal",
  "edge_margin_x": 24,
  "edge_margin_y": 0,
  "mirror_on_left": false,
  "slide_in_ms": 450,
  "slide_out_ms": 350,
  "overshoot": 1.4,

  "typewriter_ms": 35,
  "hold_base_ms": 2500,
  "hold_per_char_ms": 60,
  "bubble_max_width": 300,
  "font_family": "",
  "font_size": 13,
  "bubble_color": "#fffaf5",
  "bubble_style": "pixel",
  "bubble_border": "#1c1418",
  "text_color": "#3d2b33",

  "greet_on_startup": true,
  "presence": { "peek_for": ["random"], "peek_visible": 0.45, "peek_wait_s": 8 },
  "overlap_policy": "queue",
  "dnd": { "skip_when_fullscreen": true, "policy": "queue", "queue_max_age_min": 30 },

  "schedule": {
    "min_gap_min": 3,
    "startup_fallback": "checkin",
    "slots": [
      { "id": "morning",    "trigger": "morning",      "from": "07:30", "to": "10:00" },
      { "id": "lunch",      "trigger": "lunch_dinner", "from": "13:30", "to": "14:30" },
      { "id": "dinner",     "trigger": "lunch_dinner", "from": "20:30", "to": "21:30" },
      { "id": "late_night", "trigger": "late_night",   "from": "01:00", "to": "05:00", "repeat_min": 30 }
    ],
    "random": { "triggers": ["checkin", "affection", "scold_tease"], "min_interval_min": 60, "max_interval_min": 150, "quiet_after_any_min": 20 },
    "break":  { "trigger": "break_water", "active_min": 90, "reset_after_idle_min": 5 },
    "resume": { "idle_threshold_min": 20, "triggers": ["checkin", "affection"] }
  }
}
)JSON";

QJsonObject deepMerge(QJsonObject base, const QJsonObject &over)
{
    for (auto it = over.begin(); it != over.end(); ++it) {
        if (it.value().isObject() && base.value(it.key()).isObject())
            base.insert(it.key(), deepMerge(base.value(it.key()).toObject(), it.value().toObject()));
        else
            base.insert(it.key(), it.value());
    }
    return base;
}

QTime parseTime(const QJsonValue &v, QTime fallback)
{
    const QString s = v.toString().trimmed();
    for (const char *fmt : {"HH:mm", "H:mm"}) {
        const QTime t = QTime::fromString(s, QLatin1String(fmt));
        if (t.isValid())
            return t;
    }
    return fallback;
}

QStringList toStringList(const QJsonValue &v)
{
    QStringList out;
    for (const QJsonValue &e : v.toArray())
        if (!e.toString().isEmpty())
            out << e.toString();
    return out;
}

QString oneOf(const QString &value, const QStringList &allowed, QStringList &problems, const char *key)
{
    if (allowed.contains(value))
        return value;
    problems << QStringLiteral("%1: '%2' is not one of %3").arg(QLatin1String(key), value, allowed.join(QLatin1Char('|')));
    return allowed.first();
}

} // namespace

QJsonObject Config::defaultsJson()
{
    return QJsonDocument::fromJson(QByteArray(kDefaultConfig)).object();
}

QString Config::defaultPath()
{
    return paths::configFile();
}

Config Config::load(const QString &pathIn, QString *warning)
{
    const QString path = pathIn.isEmpty() ? defaultPath() : paths::expandHome(pathIn);
    QStringList problems;
    QJsonObject j = defaultsJson();

    QFile f(path);
    if (!f.exists()) {
        QDir().mkpath(QFileInfo(path).absolutePath());
        if (f.open(QIODevice::WriteOnly))
            f.write(kDefaultConfig);
    } else if (f.open(QIODevice::ReadOnly)) {
        QJsonParseError err{};
        const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
        if (doc.isObject())
            j = deepMerge(j, doc.object());
        else
            problems << QStringLiteral("%1: %2 at offset %3 (using defaults)").arg(path, err.errorString()).arg(err.offset);
    }

    Config c;
    c.sourcePath = path;
    c.enabled = j.value("enabled").toBool(true);
    c.packsDir = paths::expandHome(j.value("packs_dir").toString());
    c.activePack = j.value("active_pack").toString();
    c.historySize = std::max(1, j.value("history_size").toInt(15));

    c.backend = oneOf(j.value("backend").toString(), {"auto", "layershell", "x11"}, problems, "backend");
    c.corner = oneOf(j.value("corner").toString(), {"bottom-right", "bottom-left", "top-right", "top-left"}, problems, "corner");
    c.monitor = j.value("monitor").toString(QStringLiteral("focused"));
    c.slideAxis = oneOf(j.value("slide_axis").toString(), {"horizontal", "vertical"}, problems, "slide_axis");
    c.edgeMarginX = j.value("edge_margin_x").toInt(24);
    c.edgeMarginY = j.value("edge_margin_y").toInt(0);
    c.mirrorOnLeft = j.value("mirror_on_left").toBool(false);
    c.slideInMs = std::max(1, j.value("slide_in_ms").toInt(450));
    c.slideOutMs = std::max(1, j.value("slide_out_ms").toInt(350));
    c.overshoot = j.value("overshoot").toDouble(1.4);
    c.typeMs = std::max(1, j.value("typewriter_ms").toInt(35));
    c.holdBaseMs = std::max(0, j.value("hold_base_ms").toInt(2500));
    c.holdPerCharMs = std::max(0, j.value("hold_per_char_ms").toInt(60));
    c.bubbleMaxWidth = std::max(120, j.value("bubble_max_width").toInt(300));
    c.fontFamily = j.value("font_family").toString();
    c.fontSize = std::max(6, j.value("font_size").toInt(13));
    c.bubbleColor = QColor(j.value("bubble_color").toString());
    c.bubbleBorder = QColor(j.value("bubble_border").toString());
    c.textColor = QColor(j.value("text_color").toString());
    if (!c.bubbleColor.isValid()) c.bubbleColor = QColor(0xff, 0xfa, 0xf5);
    if (!c.bubbleBorder.isValid()) c.bubbleBorder = QColor(0x1c, 0x14, 0x18);
    c.bubbleStyle = oneOf(j.value("bubble_style").toString(), {"pixel", "rounded"}, problems, "bubble_style");
    if (!c.textColor.isValid()) c.textColor = QColor(0x3d, 0x2b, 0x33);

    c.greetOnStartup = j.value("greet_on_startup").toBool(true);
    const QJsonObject pres = j.value("presence").toObject();
    for (const QJsonValue &v : pres.value("peek_for").toArray())
        if (!v.toString().isEmpty())
            c.peekFor << v.toString();
    c.peekVisible = std::clamp(pres.value("peek_visible").toDouble(0.45), 0.15, 0.9);
    c.peekWaitS = std::clamp(pres.value("peek_wait_s").toInt(8), 1, 120);
    c.overlapPolicy = oneOf(j.value("overlap_policy").toString(), {"queue", "replace"}, problems, "overlap_policy");
    const QJsonObject dnd = j.value("dnd").toObject();
    c.dndSkipFullscreen = dnd.value("skip_when_fullscreen").toBool(true);
    c.dndPolicy = oneOf(dnd.value("policy").toString(), {"queue", "skip"}, problems, "dnd.policy");
    c.queueMaxAgeMin = std::max(1, dnd.value("queue_max_age_min").toInt(30));

    const QJsonObject s = j.value("schedule").toObject();
    c.minGapMin = std::max(0, s.value("min_gap_min").toInt(3));
    c.startupFallback = s.value("startup_fallback").toString(QStringLiteral("checkin"));
    for (const QJsonValue &v : s.value("slots").toArray()) {
        const QJsonObject o = v.toObject();
        ScheduleSlot slot;
        slot.trigger = o.value("trigger").toString();
        slot.id = o.value("id").toString(slot.trigger);
        slot.from = parseTime(o.value("from"), QTime());
        slot.to = parseTime(o.value("to"), QTime());
        slot.repeatMin = std::max(0, o.value("repeat_min").toInt(0));
        if (slot.trigger.isEmpty() || !slot.from.isValid() || !slot.to.isValid() || slot.from == slot.to) {
            problems << QStringLiteral("schedule.slots: ignoring invalid slot '%1'").arg(slot.id);
            continue;
        }
        c.scheduleSlots << slot;
    }
    const QJsonObject rnd = s.value("random").toObject();
    c.randomTriggers = toStringList(rnd.value("triggers"));
    c.randomMinMin = std::max(1, rnd.value("min_interval_min").toInt(60));
    c.randomMaxMin = std::max(c.randomMinMin, rnd.value("max_interval_min").toInt(150));
    c.randomQuietMin = std::max(0, rnd.value("quiet_after_any_min").toInt(20));
    const QJsonObject brk = s.value("break").toObject();
    c.breakTrigger = brk.value("trigger").toString(QStringLiteral("break_water"));
    c.breakActiveMin = std::max(0, brk.value("active_min").toInt(90));
    c.breakResetIdleMin = std::max(0, brk.value("reset_after_idle_min").toInt(5));
    const QJsonObject res = s.value("resume").toObject();
    c.resumeIdleMin = std::max(0, res.value("idle_threshold_min").toInt(20));
    c.resumeTriggers = toStringList(res.value("triggers"));

    if (warning)
        *warning = problems.join(QLatin1Char('\n'));
    return c;
}

bool Config::writeActivePack(const QString &path, const QString &pack, QString *error)
{
    return writeValue(path, QStringLiteral("active_pack"), pack, error);
}

bool Config::writeValue(const QString &path, const QString &key, const QJsonValue &value, QString *error)
{
    // A missing or empty file starts from the commented default template.
    return jsonedit::writeTopLevelValue(path, key, value, QString::fromUtf8(kDefaultConfig), error);
}

QString Config::resolvedPacksDir() const
{
    QStringList candidates;
    if (!packsDir.isEmpty())
        candidates << packsDir;
    candidates << paths::configDir() + QStringLiteral("/dialogue_packs");
    if (qstrlen(SAKSHI_SOURCE_DIR) > 0)
        candidates << QStringLiteral(SAKSHI_SOURCE_DIR "/dialogue_packs");
    candidates << paths::dataDir() + QStringLiteral("/dialogue_packs")
               << QStringLiteral(SAKSHI_INSTALL_DATADIR "/dialogue_packs");
    for (const QString &dir : candidates)
        if (QFileInfo::exists(dir + QStringLiteral("/packs.json")))
            return QDir::cleanPath(dir);
    return candidates.first();
}

} // namespace sakshi
