// Local control socket ($XDG_RUNTIME_DIR/sakshi.sock).
// Protocol: one JSON object per line in each direction, e.g.
//   -> {"cmd":"summon","trigger":"late_night"}
//   <- {"ok":true,"msg":"summoning late_night"}
#pragma once

#include <QJsonObject>
#include <QLocalServer>
#include <QObject>
#include <functional>

namespace sakshi {

class ControlServer : public QObject
{
    Q_OBJECT
public:
    using Handler = std::function<QJsonObject(const QJsonObject &request)>;

    explicit ControlServer(Handler handler, QObject *parent = nullptr);
    ~ControlServer() override;

    // True if another instance is answering on `path` (single-instance check).
    static bool isRunning(const QString &path);
    bool listen(const QString &path, QString *error);

private:
    void onNewConnection();
    Handler m_handler;
    QLocalServer m_server;
};

} // namespace sakshi
