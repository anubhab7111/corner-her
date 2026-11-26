#include "Hyprland.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTimer>
#include <memory>

namespace sakshi::hypr {

bool available()
{
    return !qEnvironmentVariableIsEmpty("HYPRLAND_INSTANCE_SIGNATURE");
}

FullscreenState parseActiveWindowState(const QByteArray &json)
{
    const QJsonValue v = QJsonDocument::fromJson(json).object().value("fullscreen");
    if (v.isBool()) // old Hyprland
        return v.toBool() ? FullscreenState::Fullscreen : FullscreenState::None;
    const int flags = v.toInt();
    if (flags & 2)
        return FullscreenState::Fullscreen;
    return (flags & 1) ? FullscreenState::Maximized : FullscreenState::None;
}

void queryActiveFullscreen(QObject *context, std::function<void(FullscreenState)> done)
{
    auto *proc = new QProcess(context);
    auto reported = std::make_shared<bool>(false);
    auto report = [proc, reported, done](FullscreenState fs) {
        if (*reported)
            return;
        *reported = true;
        proc->deleteLater();
        done(fs);
    };
    QObject::connect(proc, &QProcess::finished, context, [proc, report](int code, QProcess::ExitStatus st) {
        report(st == QProcess::NormalExit && code == 0 ? parseActiveWindowState(proc->readAllStandardOutput())
                                                       : FullscreenState::None);
    });
    QObject::connect(proc, &QProcess::errorOccurred, context, [report](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart)
            report(FullscreenState::None);
    });
    QTimer::singleShot(1500, proc, [proc, report] {
        proc->kill();
        report(FullscreenState::None);
    });
    proc->start(QStringLiteral("hyprctl"), {QStringLiteral("activewindow"), QStringLiteral("-j")});
}

} // namespace sakshi::hypr
