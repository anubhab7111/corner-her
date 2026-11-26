#include "HyprEvents.h"

#include <QLoggingCategory>

Q_LOGGING_CATEGORY(lcHyprEv, "sakshi.hyprevents")

namespace sakshi {

namespace {
QString socketPath()
{
    const QString sig = qEnvironmentVariable("HYPRLAND_INSTANCE_SIGNATURE");
    const QString rt = qEnvironmentVariable("XDG_RUNTIME_DIR");
    if (sig.isEmpty() || rt.isEmpty())
        return {};
    return rt + QStringLiteral("/hypr/") + sig + QStringLiteral("/.socket2.sock");
}
} // namespace

HyprEvents::HyprEvents(QObject *parent)
    : QObject(parent)
{
    m_retry.setSingleShot(true);
    connect(&m_retry, &QTimer::timeout, this, &HyprEvents::tryConnect);
    connect(&m_sock, &QLocalSocket::readyRead, this, &HyprEvents::onReadyRead);
    connect(&m_sock, &QLocalSocket::connected, this, [this] {
        m_backoffMs = 1000;
        m_buf.clear();
        qCDebug(lcHyprEv) << "connected to Hyprland's event socket";
        emit connected();
    });
    connect(&m_sock, &QLocalSocket::disconnected, this, [this] { m_retry.start(m_backoffMs); });
    connect(&m_sock, &QLocalSocket::errorOccurred, this, [this](QLocalSocket::LocalSocketError) {
        if (m_sock.state() == QLocalSocket::UnconnectedState && !m_retry.isActive()) {
            m_retry.start(m_backoffMs);
            m_backoffMs = std::min(m_backoffMs * 2, 30000);
        }
    });
}

void HyprEvents::start()
{
    if (!socketPath().isEmpty())
        tryConnect();
}

void HyprEvents::tryConnect()
{
    if (m_sock.state() != QLocalSocket::UnconnectedState)
        return;
    m_sock.connectToServer(socketPath(), QIODevice::ReadOnly);
}

void HyprEvents::onReadyRead()
{
    m_buf += m_sock.readAll();
    qsizetype nl;
    while ((nl = m_buf.indexOf('\n')) >= 0) {
        const QByteArray line = m_buf.left(nl);
        m_buf.remove(0, nl + 1);
        if (const auto ev = parse(line))
            emit received(ev->first, ev->second);
    }
}

std::optional<std::pair<QString, QString>> HyprEvents::parse(const QByteArray &line)
{
    const QByteArray l = line.trimmed();
    const qsizetype sep = l.indexOf(">>");
    if (sep <= 0)
        return std::nullopt;
    return std::pair{QString::fromUtf8(l.left(sep)), QString::fromUtf8(l.mid(sep + 2))};
}

} // namespace sakshi
