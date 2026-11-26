// sakshictl - tiny client for the sakshi control socket. No widgets or windowing, so it starts
// fast enough to be called from hypridle, key bindings and the notification center.
#include "JsonEdit.h"
#include "Paths.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QProcess>
#include <QThread>
#include <cstdio>

namespace {

const char kUsage[] = R"(usage: sakshictl <command> [args]

  summon [trigger] [--if-idle]   show a line now (no trigger = whatever fits the time of day;
                            --if-idle: do nothing if she is already on screen or queued,
                            or the session is locked)
  say "text" [--mood M]     show your own text (moods: idle happy caring sleepy sassy loving neutral)
  pack [verbatim|composed|mixed]   switch dialogue pack (no arg = list packs)
  dnd on|off|toggle         do-not-disturb for scheduled appearances
  dock on|off|toggle        docked mode: she stays in the corner (smaller) until switched off
  peek [trigger]            she peeks out of the corner; hover her to bring her out
  snooze <minutes>          skip scheduled appearances for a while (0 = cancel)
  idle | resume             for hypridle: user went idle / came back
  lock | unlock             for hypridle: session locked / unlocked (nothing shows while locked)
  reload                    re-read config.json and the dialogue packs
  list                      triggers and moods of the active pack
  status                    daemon state as JSON
  quit                      stop the daemon (until the next login)
  power on|off|toggle|status   the master switch: "off" stops her and keeps her off across
                            logins ("enabled" in config.json); status prints true / false
)";

int fail(const char *msg, int code = 1)
{
    std::fprintf(stderr, "sakshictl: %s\n", msg);
    return code;
}

bool daemonRunning()
{
    QLocalSocket probe;
    probe.connectToServer(sakshi::paths::socketPath());
    return probe.waitForConnected(500);
}

// Polls until the daemon is (or is no longer) reachable, for at most `ms`.
bool waitUntilRunning(bool want, int ms)
{
    QElapsedTimer t;
    t.start();
    while (daemonRunning() != want) {
        if (t.elapsed() > ms)
            return false;
        QThread::msleep(100);
    }
    return true;
}

// Sends one request and prints the reply; returns the process exit code.
int request(const QJsonObject &req, bool quiet = false)
{
    QLocalSocket sock;
    sock.connectToServer(sakshi::paths::socketPath());
    if (!sock.waitForConnected(1000))
        return fail("sakshi is not running", 2);
    sock.write(QJsonDocument(req).toJson(QJsonDocument::Compact) + '\n');
    if (!sock.waitForBytesWritten(1000))
        return fail("write to socket failed");
    while (!sock.canReadLine())
        if (!sock.waitForReadyRead(5000))
            return fail("no reply from sakshi");

    const QJsonObject reply = QJsonDocument::fromJson(sock.readLine()).object();
    if (!quiet && (req.value("cmd") == QLatin1String("status") || reply.contains("data")))
        std::fputs(QJsonDocument(reply.value("data").toObject()).toJson(QJsonDocument::Indented).constData(), stdout);
    const QString msg = reply.value("msg").toString();
    if (!quiet && !msg.isEmpty())
        std::fprintf(reply.value("ok").toBool() ? stdout : stderr, "%s\n", qPrintable(msg));
    return reply.value("ok").toBool() ? 0 : 1;
}

// The master switch behind the notification-center button. "enabled" in config.json makes it
// stick across logins (the daemon exits at start while it is false).
int power(const QString &action)
{
    const bool running = daemonRunning();
    if (action.isEmpty() || action == QLatin1String("status")) {
        std::puts(running ? "true" : "false");
        return 0;
    }
    if (action != QLatin1String("on") && action != QLatin1String("off") && action != QLatin1String("toggle"))
        return fail("power expects on, off, toggle or status");
    const bool on = action == QLatin1String("on") || (action == QLatin1String("toggle") && !running);

    const QString cfg = qEnvironmentVariableIsEmpty("SAKSHI_CONFIG") ? sakshi::paths::configFile()
                                                                     : qEnvironmentVariable("SAKSHI_CONFIG");
    QString err; // a missing config just gets {"enabled": ...}; the daemon fills in defaults
    if (!sakshi::jsonedit::writeTopLevelValue(cfg, QStringLiteral("enabled"), on, QStringLiteral("{\n}\n"), &err))
        return fail(qPrintable(QStringLiteral("cannot update %1: %2").arg(cfg, err)));

    if (!on) {
        if (running) {
            request(QJsonObject{{"cmd", "quit"}}, /*quiet=*/true);
            waitUntilRunning(false, 3000);
        }
        std::puts("off");
        return 0;
    }
    if (!running) {
        // The daemon installed next to this binary; detached, so it outlives whoever called us
        // (swaync, a key binding) and inherits the session environment from it.
        QString bin = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("sakshi"));
        if (!QFileInfo(bin).isExecutable())
            bin = QStringLiteral("sakshi");
        QProcess p;
        p.setProgram(bin);
        p.setWorkingDirectory(QDir::homePath());
        p.setStandardOutputFile(QProcess::nullDevice());
        p.setStandardErrorFile(QProcess::nullDevice());
        if (!p.startDetached())
            return fail("could not start sakshi");
        if (!waitUntilRunning(true, 4000)) {
            std::puts("on (still starting)");
            return 0;
        }
    }
    std::puts("on");
    return 0;
}

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    const QStringList args = app.arguments().mid(1);
    if (args.isEmpty() || args[0] == "-h" || args[0] == "--help" || args[0] == "help") {
        std::fputs(kUsage, args.isEmpty() ? stderr : stdout);
        return args.isEmpty() ? 1 : 0;
    }

    const QString cmd = args[0];
    if (cmd == "power")
        return power(args.value(1));
    QJsonObject req{{"cmd", cmd}};
    if (cmd == "summon") {
        for (int i = 1; i < args.size(); ++i) {
            if (args[i] == "--if-idle")
                req["if_idle"] = true;
            else if (!req.contains("trigger"))
                req["trigger"] = args[i];
        }
    } else if (cmd == "say") {
        QString text, mood;
        for (int i = 1; i < args.size(); ++i) {
            if (args[i] == "--mood" && i + 1 < args.size())
                mood = args[++i];
            else if (args[i].startsWith("--mood="))
                mood = args[i].mid(7);
            else
                text = text.isEmpty() ? args[i] : text + ' ' + args[i];
        }
        if (text.isEmpty())
            return fail("say needs some text");
        req["text"] = text;
        if (!mood.isEmpty())
            req["mood"] = mood;
    } else if (cmd == "dnd" || cmd == "dock") {
        req["state"] = args.value(1, "toggle");
    } else if (cmd == "snooze") {
        bool ok = false;
        const int minutes = args.value(1).toInt(&ok);
        if (!ok || minutes < 0)
            return fail("snooze needs a number of minutes (0 cancels)");
        req["minutes"] = minutes;
    } else if (cmd == "peek") {
        if (args.size() > 1)
            req["trigger"] = args[1];
    } else if (cmd == "pack") {
        if (args.size() > 1)
            req["id"] = args[1];
    } else if (!QStringList{"idle", "resume", "lock", "unlock", "reload", "quit", "status", "list"}.contains(cmd)) {
        std::fputs(kUsage, stderr);
        return 1;
    }

    return request(req);
}
