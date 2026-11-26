#include "ControlServer.h"

#include <QJsonDocument>
#include <QLocalSocket>

namespace sakshi {

ControlServer::ControlServer(Handler handler, QObject *parent)
    : QObject(parent)
    , m_handler(std::move(handler))
{
    connect(&m_server, &QLocalServer::newConnection, this, &ControlServer::onNewConnection);
}

ControlServer::~ControlServer()
{
    m_server.close(); // also unlinks the socket file
}

bool ControlServer::isRunning(const QString &path)
{
    QLocalSocket probe;
    probe.connectToServer(path);
    return probe.waitForConnected(500);
}

bool ControlServer::listen(const QString &path, QString *error)
{
    // Only reached when isRunning() said nobody is listening, so a leftover socket file
    // (e.g. after a crash) is stale and safe to remove.
    QLocalServer::removeServer(path);
    m_server.setSocketOptions(QLocalServer::UserAccessOption);
    if (!m_server.listen(path)) {
        if (error) *error = m_server.errorString();
        return false;
    }
    return true;
}

void ControlServer::onNewConnection()
{
    while (QLocalSocket *sock = m_server.nextPendingConnection()) {
        connect(sock, &QLocalSocket::disconnected, sock, &QObject::deleteLater);
        connect(sock, &QLocalSocket::readyRead, this, [this, sock] {
            if (!sock->canReadLine()) {
                if (sock->bytesAvailable() > 64 * 1024) // nobody sends that much legitimately
                    sock->abort();
                return;
            }
            const QByteArray line = sock->readLine();
            QJsonParseError err{};
            const QJsonDocument doc = QJsonDocument::fromJson(line, &err);
            QJsonObject reply;
            if (!doc.isObject())
                reply = {{"ok", false}, {"msg", QStringLiteral("bad request: %1").arg(err.errorString())}};
            else
                reply = m_handler(doc.object());
            sock->write(QJsonDocument(reply).toJson(QJsonDocument::Compact) + '\n');
            sock->flush();
            sock->disconnectFromServer();
        });
    }
}

} // namespace sakshi
