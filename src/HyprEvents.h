#pragma once
// Hyprland's event socket (socket2): one "EVENT>>DATA" line per compositor event. Used to notice
// fullscreen / focus changes without polling. Does nothing outside Hyprland.
#include <QByteArray>
#include <QLocalSocket>
#include <QObject>
#include <QTimer>
#include <optional>
#include <utility>

namespace sakshi {

class HyprEvents : public QObject
{
    Q_OBJECT
public:
    explicit HyprEvents(QObject *parent = nullptr);
    void start(); // connect (and keep reconnecting with backoff) if running under Hyprland

    // "name>>data" -> {name, data}; only the first ">>" separates (titles may contain ">>").
    static std::optional<std::pair<QString, QString>> parse(const QByteArray &line);

signals:
    void received(const QString &name, const QString &data);
    void connected(); // (re)connected: anything missed while away should be re-checked

private:
    void tryConnect();
    void onReadyRead();

    QLocalSocket m_sock;
    QTimer m_retry;
    QByteArray m_buf;
    int m_backoffMs = 1000;
};

} // namespace sakshi
