// XDG path helpers. Header-only so sakshictl can share socketPath() without linking Gui.
#pragma once

#include <QDir>
#include <QString>
#include <QtGlobal>

namespace sakshi::paths {

inline QString xdg(const char *var, const QString &fallbackUnderHome)
{
    QString v = qEnvironmentVariable(var);
    if (v.isEmpty())
        v = QDir::homePath() + QLatin1Char('/') + fallbackUnderHome;
    return v;
}

inline QString configDir() { return xdg("XDG_CONFIG_HOME", QStringLiteral(".config")) + QStringLiteral("/sakshi"); }
inline QString configFile() { return configDir() + QStringLiteral("/config.json"); }
inline QString stateDir() { return xdg("XDG_STATE_HOME", QStringLiteral(".local/state")) + QStringLiteral("/sakshi"); }
inline QString dataDir() { return xdg("XDG_DATA_HOME", QStringLiteral(".local/share")) + QStringLiteral("/sakshi"); }

// $XDG_RUNTIME_DIR is per-user and mode 0700, so the socket is private to us.
inline QString socketPath()
{
    QString rt = qEnvironmentVariable("XDG_RUNTIME_DIR");
    if (rt.isEmpty())
        rt = QDir::tempPath();
    return rt + QStringLiteral("/sakshi.sock");
}

inline QString expandHome(QString p)
{
    if (p.startsWith(QStringLiteral("~/")))
        p.replace(0, 1, QDir::homePath());
    return p;
}

} // namespace sakshi::paths
