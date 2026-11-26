// Unit tests for the parts with rules that must not silently break:
// exact text, repeat avoidance, per-pack history, mixed packs, frame paths, config rewrite.
#include "Config.h"
#include "DialogueStore.h"
#include "HyprEvents.h"
#include "Hyprland.h"

#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSet>
#include <QTemporaryDir>
#include <QtTest>

using namespace sakshi;

namespace {
const QString kPacks = QStringLiteral(SAKSHI_SOURCE_DIR "/dialogue_packs");

QJsonObject readJson(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(f.readAll()).object();
}

// Lines straight from a pack's dialogues.json, resolved through its manifest like the app does.
QStringList rawLines(const QString &pack, const QString &trigger)
{
    const QJsonObject manifest = readJson(kPacks + "/" + pack + "/manifest.json");
    const QJsonObject dlg = readJson(kPacks + "/" + pack + "/" + manifest.value("dialogues_file").toString());
    QStringList out;
    for (const QJsonValue &v : dlg.value("triggers").toObject().value(trigger).toObject().value("lines").toArray())
        out << v.toString();
    return out;
}
} // namespace

class TestCore : public QObject
{
    Q_OBJECT

private slots:
    void loadsPacksThroughManifests()
    {
        QTemporaryDir tmp;
        DialogueStore s(kPacks, tmp.filePath("h.json"), 15);
        QString msg;
        QVERIFY2(s.reload(&msg), qPrintable(msg));
        QCOMPARE(s.defaultPack(), QStringLiteral("verbatim"));
        QCOMPARE(s.packIds(), (QStringList{"verbatim", "composed", "mixed"})); // default first
        QCOMPARE(s.packLabel("verbatim"), QStringLiteral("Exact from chat"));
        QCOMPARE(s.packLabel("composed"), QStringLiteral("Composed"));
        QCOMPARE(s.packLabel("mixed"), QStringLiteral("Mixed"));
        QVERIFY(s.setActivePack(""));
        QCOMPARE(s.activePack(), QStringLiteral("verbatim"));
        QVERIFY(!s.setActivePack("nope"));
        for (const QString &t : {"morning", "lunch_dinner", "break_water", "late_night", "checkin", "scold_tease",
                                 "affection", "cheer", "busy_bye"})
            QVERIFY2(s.hasTrigger(t), qPrintable(t));
        QCOMPARE(s.moodFor("late_night"), QStringLiteral("sleepy"));
        const CharacterAssets a = s.assets();
        QVERIFY(a.characterDir.endsWith("/assets/characters/sakshi"));
        QVERIFY(a.scale >= 1);                                   // integer display scale
        QCOMPARE(a.moods.value("wave").loop, false);             // the wave intro plays once
        QVERIFY(a.moods.value("loving").variants.contains("loving"));
        // The manifest written by tools/sprite_pipeline.py matches the exported frames.
        for (auto it = a.moods.cbegin(); it != a.moods.cend(); ++it) {
            const QStringList clips = it->variants.isEmpty() ? QStringList{it.key()} : it->variants;
            for (const QString &clip : clips) {
                const QImage f(a.framePath(clip, 0));
                QVERIFY2(!f.isNull(), qPrintable("missing frame_000 for " + clip));
                QCOMPARE(f.size(), a.size);
            }
        }
        // Docked mode: the same clips at 256 px (2x2 sub-cells), exported next to the 384 set.
        QVERIFY(a.docked.has_value());
        const CharacterAssets d = a.dockedVariant();
        QCOMPARE(d.size, QSize(256, 256));
        QVERIFY(d.characterDir.endsWith("/assets/characters/sakshi_256"));
        QVERIFY(d.bubbleTarget.has_value());
        QCOMPARE(d.moods.keys(), a.moods.keys());
        for (auto it = d.moods.cbegin(); it != d.moods.cend(); ++it) {
            const QStringList clips = it->variants.isEmpty() ? QStringList{it.key()} : it->variants;
            for (const QString &clip : clips) {
                const QImage f(d.framePath(clip, 0));
                QVERIFY2(!f.isNull(), qPrintable("missing docked frame_000 for " + clip));
                QCOMPARE(f.size(), d.size);
            }
        }
    }

    void textIsExactlyAsWritten()
    {
        QTemporaryDir tmp;
        for (const QString &pack : {"verbatim", "composed"}) {
            DialogueStore s(kPacks, tmp.filePath(pack + ".json"), 15);
            QVERIFY(s.reload());
            QVERIFY(s.setActivePack(pack));
            for (const QString &t : s.triggers()) {
                const QStringList lines = rawLines(pack, t);
                const QSet<QString> raw(lines.cbegin(), lines.cend());
                for (int i = 0; i < 40; ++i) {
                    const auto line = s.pick(t);
                    QVERIFY(line.has_value());
                    QVERIFY2(raw.contains(*line), qPrintable(pack + "/" + t + ": not byte-identical: " + *line));
                }
            }
        }
    }

    void neverRepeatsWithinHistoryWindow()
    {
        QTemporaryDir tmp;
        const int N = 15;
        DialogueStore s(kPacks, tmp.filePath("h.json"), N);
        QVERIFY(s.reload());
        QVERIFY(s.setActivePack("verbatim"));
        for (const QString &t : s.triggers()) {
            const int L = int(rawLines("verbatim", t).size());
            // L > N: any N+1 consecutive picks are distinct. L <= N: any L consecutive are.
            const int window = std::min(L, N + 1);
            QStringList seq;
            for (int i = 0; i < 300; ++i)
                seq << *s.pick(t);
            for (int i = 0; i + window <= seq.size(); ++i) {
                const QStringList w = seq.mid(i, window);
                QVERIFY2(QSet<QString>(w.cbegin(), w.cend()).size() == window,
                         qPrintable(QStringLiteral("%1: repeat inside a window of %2 at %3").arg(t).arg(window).arg(i)));
            }
        }
    }

    void historyIsPerPackAndPersisted()
    {
        QTemporaryDir tmp;
        const QString hist = tmp.filePath("history.json");
        {
            DialogueStore s(kPacks, hist, 15);
            QVERIFY(s.reload());
            QVERIFY(s.setActivePack("verbatim"));
            s.pick("morning");
            s.pick("morning");
            QVERIFY(s.setActivePack("composed"));
            s.pick("cheer");
            QVERIFY(s.setActivePack("mixed"));
            s.pick("checkin");
        }
        const QJsonObject packs = readJson(hist).value("packs").toObject();
        QCOMPARE(packs.value("verbatim").toArray().size(), 2);
        QCOMPARE(packs.value("composed").toArray().size(), 1);
        QCOMPARE(packs.value("mixed").toArray().size(), 1);

        // A new instance continues from the saved history: the last verbatim line isn't repeated.
        const QString last = packs.value("verbatim").toArray().last().toString();
        DialogueStore s2(kPacks, hist, 15);
        QVERIFY(s2.reload());
        QVERIFY(s2.setActivePack("verbatim"));
        for (int i = 0; i < 5; ++i)
            QVERIFY(*s2.pick("morning") != last || i > 0);
    }

    void mixedMergesAndDeduplicates()
    {
        QTemporaryDir tmp;
        DialogueStore s(kPacks, tmp.filePath("h.json"), 1);
        QVERIFY(s.reload());
        QVERIFY(s.setActivePack("mixed"));
        for (const QString &t : s.triggers()) {
            const QStringList v = rawLines("verbatim", t), c = rawLines("composed", t);
            QSet<QString> all(v.cbegin(), v.cend());
            all.unite(QSet<QString>(c.cbegin(), c.cend()));
            QSet<QString> seen;
            for (int i = 0; i < 2000 && seen.size() < all.size(); ++i)
                seen.insert(*s.pick(t));
            QCOMPARE(seen, all); // every line of both packs reachable, nothing else
        }
    }

    void framePatternExpands()
    {
        CharacterAssets a;
        a.characterDir = "/x/sakshi";
        a.framePattern = "<mood>/frame_%03d.png";
        QCOMPARE(a.framePath("happy", 7), QStringLiteral("/x/sakshi/happy/frame_007.png"));
        QCOMPARE(a.framePath("wave", 123), QStringLiteral("/x/sakshi/wave/frame_123.png"));
        a.framePattern = "<mood>_%d.png";
        QCOMPARE(a.framePath("idle", 12), QStringLiteral("/x/sakshi/idle_12.png"));
    }

    void writeActivePackOnlyTouchesThatValue()
    {
        QTemporaryDir tmp;
        const QString path = tmp.filePath("config.json");
        const QByteArray original = "{\n  \"_comment\": \"mine\",\n  \"active_pack\": \"verbatim\",\n  \"corner\": \"bottom-left\"\n}\n";
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(original);
        f.close();
        QVERIFY(Config::writeActivePack(path, "mixed"));
        QFile r(path);
        QVERIFY(r.open(QIODevice::ReadOnly));
        QCOMPARE(r.readAll(), QByteArray(original).replace("\"verbatim\"", "\"mixed\""));
        QCOMPARE(Config::load(path).activePack, QStringLiteral("mixed"));
        QCOMPARE(Config::load(path).corner, QStringLiteral("bottom-left"));

        // Key missing: it gets inserted, file stays valid JSON.
        const QString p2 = tmp.filePath("c2.json");
        QFile f2(p2);
        QVERIFY(f2.open(QIODevice::WriteOnly));
        f2.write("{ \"corner\": \"top-right\" }");
        f2.close();
        QVERIFY(Config::writeActivePack(p2, "composed"));
        QCOMPARE(Config::load(p2).activePack, QStringLiteral("composed"));
        QCOMPARE(Config::load(p2).corner, QStringLiteral("top-right"));
    }

    void writeValueOnlyTouchesTheTopLevelKey()
    {
        // A nested key with the same name comes first; only the top-level one may change, and
        // everything else (comment keys, layout) stays byte-identical.
        QTemporaryDir tmp;
        const QString path = tmp.filePath("config.json");
        const QByteArray original = "{\n  \"_comment\": \"mine\",\n  \"notifications\": { \"enabled\": true },\n"
                                    "  \"enabled\": true,\n  \"corner\": \"bottom-left\"\n}\n";
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(original);
        f.close();
        QVERIFY(Config::writeValue(path, "enabled", false));
        QFile r(path);
        QVERIFY(r.open(QIODevice::ReadOnly));
        QCOMPARE(r.readAll(), QByteArray(original).replace("\"enabled\": true,\n  \"corner\"", "\"enabled\": false,\n  \"corner\""));
        QCOMPARE(Config::load(path).enabled, false);
        QCOMPARE(Config::load(path).corner, QStringLiteral("bottom-left"));
    }

    void writeValueInsertsMissingKeysAndEscapesStrings()
    {
        QTemporaryDir tmp;
        const QString path = tmp.filePath("c.json");
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("{ \"corner\": \"top-right\" }");
        f.close();
        QVERIFY(Config::writeValue(path, "enabled", false));
        QCOMPARE(Config::load(path).enabled, false);
        QCOMPARE(Config::load(path).corner, QStringLiteral("top-right"));
        QVERIFY(Config::writeValue(path, "enabled", true));
        QCOMPARE(Config::load(path).enabled, true);
        const QString family = QStringLiteral("Comic \"Neue\" \\ Sans");
        QVERIFY(Config::writeValue(path, "font_family", family));
        QCOMPARE(Config::load(path).fontFamily, family);
    }

    void switchedOffDaemonExitsAtOnce()
    {
        // "enabled": false (the notification-center switch) must stop the daemon before it
        // touches the display, so autostart at login leaves her off.
        QTemporaryDir tmp;
        const QString cfg = tmp.filePath("config.json");
        QFile f(cfg);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("{ \"enabled\": false }");
        f.close();
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(QStringLiteral("XDG_RUNTIME_DIR"), tmp.path()); // never near a real instance's socket
        env.remove(QStringLiteral("WAYLAND_DISPLAY"));
        env.remove(QStringLiteral("DISPLAY"));
        QProcess p;
        p.setProcessEnvironment(env);
        p.start(QStringLiteral(SAKSHI_BINARY), {QStringLiteral("--config"), cfg});
        QVERIFY(p.waitForFinished(5000));
        QCOMPARE(p.exitStatus(), QProcess::NormalExit);
        QCOMPARE(p.exitCode(), 0);
        QVERIFY(p.readAllStandardError().contains("sakshictl power on"));
    }

    void powerStatusAndOffWorkWithoutADaemon()
    {
        // What the notification-center toggle runs: status answers false when nothing listens, and
        // "off" persists even if she isn't running (so the next login keeps her off).
        QTemporaryDir tmp;
        const QString cfg = tmp.filePath("config.json");
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(QStringLiteral("XDG_RUNTIME_DIR"), tmp.path()); // no daemon listens here
        env.insert(QStringLiteral("SAKSHI_CONFIG"), cfg);
        auto run = [&](const QStringList &args, QByteArray *out) {
            QProcess p;
            p.setProcessEnvironment(env);
            p.start(QStringLiteral(SAKSHICTL_BINARY), args);
            p.waitForFinished(5000);
            *out = p.readAllStandardOutput().trimmed();
            return p.exitStatus() == QProcess::NormalExit ? p.exitCode() : -1;
        };
        QByteArray out;
        QCOMPARE(run({"power", "status"}, &out), 0);
        QCOMPARE(out, QByteArray("false"));
        QCOMPARE(run({"power", "off"}, &out), 0);
        QCOMPARE(Config::load(cfg).enabled, false);
        QCOMPARE(run({"power", "status"}, &out), 0);
        QCOMPARE(out, QByteArray("false"));
    }

    void hyprEventLinesParse()
    {
        using Ev = std::pair<QString, QString>;
        QCOMPARE(HyprEvents::parse("fullscreen>>1"), std::optional<Ev>(Ev{"fullscreen", "1"}));
        QCOMPARE(HyprEvents::parse("activewindowv2>>55d1c7a0\n"), std::optional<Ev>(Ev{"activewindowv2", "55d1c7a0"}));
        QCOMPARE(HyprEvents::parse("windowtitlev2>>abc,a>>b"), std::optional<Ev>(Ev{"windowtitlev2", "abc,a>>b"}));
        QVERIFY(!HyprEvents::parse("garbage").has_value());
        QVERIFY(!HyprEvents::parse(">>x").has_value());
    }

    void activeWindowFullscreenStateParses()
    {
        using hypr::FullscreenState;
        const auto st = [](const char *json) { return hypr::parseActiveWindowState(json); };
        QCOMPARE(st(R"({"class":"Alacritty","fullscreen":0})"), FullscreenState::None);
        QCOMPARE(st(R"({"fullscreen":1})"), FullscreenState::Maximized);  // SUPER+F (mode = maximized)
        QCOMPARE(st(R"({"fullscreen":2})"), FullscreenState::Fullscreen); // SUPER+SHIFT+F, video players
        QCOMPARE(st(R"({"fullscreen":3})"), FullscreenState::Fullscreen);
        QCOMPARE(st(R"({"fullscreen":true})"), FullscreenState::Fullscreen); // old Hyprland: bool
        QCOMPARE(st(R"({"fullscreen":false})"), FullscreenState::None);
        QCOMPARE(st("{}"), FullscreenState::None); // no focused window
        QCOMPARE(st("not json"), FullscreenState::None);
    }

    void configDefaultsAreSane()
    {
        QTemporaryDir tmp;
        const Config c = Config::load(tmp.filePath("new/config.json")); // created with defaults
        QVERIFY(QFile::exists(tmp.filePath("new/config.json")));
        QCOMPARE(c.corner, QStringLiteral("bottom-right"));
        QCOMPARE(c.historySize, 15);
        QCOMPARE(c.scheduleSlots.size(), 4);
        QCOMPARE(c.scheduleSlots.last().repeatMin, 30);
        QCOMPARE(c.randomMinMin, 60);
        QCOMPARE(c.randomMaxMin, 150);
        QCOMPARE(c.breakActiveMin, 90);
        QCOMPARE(c.resumeIdleMin, 20);
        QCOMPARE(c.mirrorOnLeft, false);                         // the art is front-facing
        QCOMPARE(c.bubbleStyle, QStringLiteral("pixel"));
        QCOMPARE(c.enabled, true);                               // the on/off switch starts "on"
        QCOMPARE(c.peekFor, QStringList{"random"});              // random check-ins peek first
        QCOMPARE(c.peekVisible, 0.45);
        QCOMPARE(c.peekWaitS, 8);
    }
};

QTEST_GUILESS_MAIN(TestCore)
#include "test_core.moc"
