// sakshi - desktop companion overlay. See README.md.
#include "CharacterWidget.h"
#include "Clock.h"
#include "Config.h"
#include "ControlServer.h"
#include "Controller.h"
#include "DialogueStore.h"
#include "Paths.h"
#include "Placeholder.h"

#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QImage>
#include <QLoggingCategory>
#include <QPainter>
#include <QSocketNotifier>
#include <QTimer>

#include <csignal>
#include <cstdio>
#include <sys/socket.h>
#include <unistd.h>

using namespace sakshi;

namespace {

const char kUsage[] = R"(usage: sakshi [options]

  --config PATH            config file (default ~/.config/sakshi/config.json, or $SAKSHI_CONFIG)
  --backend B              auto | layershell | x11 (overrides config)
  --no-greet               don't show the startup greeting
  --fast                   debug: run the schedule 60x faster (1 s = 1 virtual minute)
  --scale N                debug: custom speed-up factor (implies a simulated clock)
  --fake-time HH:MM        debug: start the simulated clock at this time of day
  --verbose                log scheduler decisions
  --export-placeholder DIR write the placeholder character as PNG frames using the
                           active pack's frame_pattern / size / fps (an asset template)
  --version, --help

Control a running instance with sakshictl.
)";

struct Options
{
    QString config, backend, exportDir;
    bool noGreet = false, verbose = false;
    double scale = 1.0;
    std::optional<QTime> fakeTime;
};

int g_sigFd[2] = {-1, -1};

void onSignal(int sig)
{
    // Only async-signal-safe work here: hand the signal number to the event loop.
    const char c = char(sig);
    [[maybe_unused]] const auto n = ::write(g_sigFd[0], &c, 1);
}

bool parseArgs(int argc, char **argv, Options &o)
{
    for (int i = 1; i < argc; ++i) {
        const QString a = QString::fromLocal8Bit(argv[i]);
        auto value = [&]() -> QString {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "sakshi: %s needs a value\n", argv[i]);
                std::exit(2);
            }
            return QString::fromLocal8Bit(argv[++i]);
        };
        if (a == "--help" || a == "-h") {
            std::fputs(kUsage, stdout);
            std::exit(0);
        } else if (a == "--version") {
            std::puts("sakshi " SAKSHI_VERSION);
            std::exit(0);
        } else if (a == "--config") o.config = value();
        else if (a == "--backend") o.backend = value();
        else if (a == "--no-greet") o.noGreet = true;
        else if (a == "--verbose") o.verbose = true;
        else if (a == "--fast") o.scale = 60.0;
        else if (a == "--scale") o.scale = value().toDouble();
        else if (a == "--export-placeholder") o.exportDir = value();
        else if (a == "--fake-time") {
            const QString v = value();
            const QTime t = QTime::fromString(v, "HH:mm").isValid() ? QTime::fromString(v, "HH:mm") : QTime::fromString(v, "H:mm");
            if (!t.isValid()) {
                std::fprintf(stderr, "sakshi: --fake-time expects HH:MM\n");
                return false;
            }
            o.fakeTime = t;
        } else if (a.startsWith('-') && !a.startsWith("--")) {
            continue; // let Qt's own single-dash options (-platform, ...) through
        } else {
            std::fprintf(stderr, "sakshi: unknown option %s\n\n%s", argv[i], kUsage);
            return false;
        }
    }
    if (o.scale <= 0) {
        std::fprintf(stderr, "sakshi: --scale must be > 0\n");
        return false;
    }
    return true;
}

// Writes the procedural placeholder as sprite frames laid out exactly like real art.
int exportPlaceholder(const Config &cfg, const QString &outDir)
{
    DialogueStore store(cfg.resolvedPacksDir(), QDir::temp().filePath("sakshi-export-history.json"), 1);
    QString msg;
    if (!store.reload(&msg)) {
        std::fprintf(stderr, "sakshi: cannot load packs: %s\n", qPrintable(msg));
        return 1;
    }
    store.setActivePack(cfg.activePack);
    CharacterAssets a = store.assets();
    a.characterDir = QDir(outDir).absolutePath();
    QStringList moods = CharacterWidget::knownMoods();
    moods << QStringLiteral("wave");
    int total = 0;
    for (const QString &mood : moods) {
        const MoodSpec ms = a.moods.value(mood, MoodSpec{});
        const double seconds = mood == "wave" ? 1.3 : 2.0;
        const int frames = std::max(1, int(std::lround(seconds * ms.fps)));
        for (int i = 0; i < frames; ++i) {
            QImage img(a.size, QImage::Format_ARGB32_Premultiplied);
            img.fill(Qt::transparent);
            QPainter p(&img);
            paintPlaceholder(p, QRectF(QPointF(0, 0), QSizeF(a.size)), mood, double(i) / ms.fps);
            p.end();
            const QString path = a.framePath(mood, i);
            QDir().mkpath(QFileInfo(path).absolutePath());
            if (!img.save(path)) {
                std::fprintf(stderr, "sakshi: failed to write %s\n", qPrintable(path));
                return 1;
            }
            ++total;
        }
        std::printf("%-8s %3d frames @ %2d fps  %s\n", qPrintable(mood), frames, ms.fps, ms.loop ? "loop" : "once");
    }
    std::printf("wrote %d frames (%dx%d) to %s using pattern %s\n", total, a.size.width(), a.size.height(),
                qPrintable(a.characterDir), qPrintable(a.framePattern));
    return 0;
}

} // namespace

int main(int argc, char **argv)
{
    Options opt;
    if (!parseArgs(argc, argv, opt))
        return 2;
    Clock::init(opt.scale, opt.fakeTime);

    QString warning;
    const Config cfg = Config::load(opt.config.isEmpty() ? qEnvironmentVariable("SAKSHI_CONFIG") : opt.config, &warning);

    // The on/off switch (sakshictl power, the notification-center button). Checked before
    // anything touches the display, so autostart at login simply leaves her off.
    if (!cfg.enabled && opt.exportDir.isEmpty()) {
        std::fprintf(stderr, "sakshi is switched off (\"enabled\": false in %s); turn her on with: sakshictl power on\n",
                     qPrintable(cfg.sourcePath));
        return 0;
    }

    // Pick the window backend *before* QApplication exists, because that's when Qt loads
    // its platform plugin. layer-shell needs the native "wayland" plugin; the fallback
    // uses "xcb" (a real X server, or XWayland under any Wayland compositor).
    const QString backend = opt.backend.isEmpty() ? cfg.backend : opt.backend;
    bool wantLayerShell = false;
#ifdef SAKSHI_HAVE_LAYERSHELL
    const bool waylandSession = !qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY");
    if (backend == "layershell")
        wantLayerShell = true;
    else if (backend == "auto") // GNOME's compositor doesn't implement wlr-layer-shell
        wantLayerShell = waylandSession && !qEnvironmentVariable("XDG_CURRENT_DESKTOP").contains("GNOME", Qt::CaseInsensitive);
#endif
    if (!opt.exportDir.isEmpty())
        qputenv("QT_QPA_PLATFORM", "offscreen");
    else if (wantLayerShell) {
        qputenv("QT_QPA_PLATFORM", "wayland");
        // Qt marks a window "inexposed" when a frame callback is ~100 ms late and stops
        // committing. Hyprland often sends none while she slides or resizes, so the slide froze
        // part-way and docked bubbles never appeared (layer-shell margins and sizes only apply on
        // commit). 0 disables that timeout; a value set by the user still wins.
        if (!qEnvironmentVariableIsSet("QT_WAYLAND_FRAME_CALLBACK_TIMEOUT"))
            qputenv("QT_WAYLAND_FRAME_CALLBACK_TIMEOUT", "0");
    }
    else if (!qEnvironmentVariableIsEmpty("DISPLAY"))
        qputenv("QT_QPA_PLATFORM", "xcb");

    qSetMessagePattern("[%{time hh:mm:ss}] %{if-category}%{category}: %{endif}%{message}");
    const bool debug = opt.verbose || Clock::simulated();
    QLoggingCategory::setFilterRules(debug ? "sakshi.*.debug=true" : "sakshi.*.debug=false");

    QApplication app(argc, argv);
    // Our UI is fully custom-painted, so don't load the desktop's widget style. Styles like
    // Kvantum would otherwise request compositor blur behind every translucent window.
    QApplication::setStyle(QStringLiteral("Fusion"));
    QApplication::setApplicationName(QStringLiteral("sakshi"));
    QApplication::setApplicationDisplayName(QStringLiteral("Sakshi"));
    QApplication::setQuitOnLastWindowClosed(false); // the overlay hides between appearances

    if (!warning.isEmpty())
        qWarning().noquote() << warning;
    if (!opt.exportDir.isEmpty())
        return exportPlaceholder(cfg, opt.exportDir);

    if (ControlServer::isRunning(paths::socketPath())) {
        std::fprintf(stderr, "sakshi is already running (talk to it with sakshictl)\n");
        return 1;
    }
    if (wantLayerShell && QGuiApplication::platformName() != "wayland") {
        qWarning() << "not on the wayland platform; using the plain window fallback";
        wantLayerShell = false;
    }
    if (Clock::simulated())
        qInfo().noquote() << "simulated clock: x" << Clock::scale() << "starting at" << Clock::now().toString("HH:mm");

    Controller controller(cfg, wantLayerShell);
    QString error;
    const bool greet = cfg.greetOnStartup && !opt.noGreet;
    if (!controller.start(&error, greet)) {
        std::fprintf(stderr, "sakshi: cannot listen on %s: %s\n", qPrintable(paths::socketPath()), qPrintable(error));
        return 1;
    }
    if (greet)
        QTimer::singleShot(1200, &controller, &Controller::greet); // let the session settle first

    // Clean shutdown on SIGTERM (systemd stop) / SIGINT; SIGHUP reloads config + packs.
    if (::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, g_sigFd) == 0) {
        auto *notifier = new QSocketNotifier(g_sigFd[1], QSocketNotifier::Read, &app);
        QObject::connect(notifier, &QSocketNotifier::activated, &app, [&] {
            char sig = 0;
            if (::read(g_sigFd[1], &sig, 1) == 1 && sig == SIGHUP) {
                QString msg;
                controller.reload(&msg);
                qInfo().noquote() << msg;
                return;
            }
            app.quit();
        });
        struct sigaction sa = {};
        sa.sa_handler = onSignal;
        sigemptyset(&sa.sa_mask);
        sa.sa_flags = SA_RESTART;
        sigaction(SIGTERM, &sa, nullptr);
        sigaction(SIGINT, &sa, nullptr);
        sigaction(SIGHUP, &sa, nullptr);
    }
    return app.exec(); // Controller's destructor saves state and removes the socket
}
