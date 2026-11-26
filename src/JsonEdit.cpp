#include "JsonEdit.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <utility>

namespace sakshi::jsonedit {

namespace {
// Where the value of a top-level `key` sits in JSON object text: {start, end}, {-1, -1} when the
// key is missing, {-2, -2} when its value is an object or array. A tiny scanner rather than a
// regex, so a nested key of the same name ("notifications": {"enabled": ...}) is never matched.
std::pair<qsizetype, qsizetype> topLevelValueSpan(const QString &t, const QString &key)
{
    int depth = 0;
    qsizetype strStart = -1;
    for (qsizetype i = 0; i < t.size(); ++i) {
        const QChar ch = t.at(i);
        if (strStart >= 0) { // inside a string
            if (ch == QLatin1Char('\\')) {
                ++i;
                continue;
            }
            if (ch != QLatin1Char('"'))
                continue;
            const QStringView name = QStringView(t).mid(strStart + 1, i - strStart - 1);
            strStart = -1;
            if (depth != 1 || name != key)
                continue;
            qsizetype j = i + 1;
            while (j < t.size() && t.at(j).isSpace())
                ++j;
            if (j >= t.size() || t.at(j) != QLatin1Char(':'))
                continue; // a string value that happens to equal the key, not the key itself
            ++j;
            while (j < t.size() && t.at(j).isSpace())
                ++j;
            qsizetype k = j;
            if (k < t.size() && (t.at(k) == QLatin1Char('{') || t.at(k) == QLatin1Char('[')))
                return {-2, -2};
            if (k < t.size() && t.at(k) == QLatin1Char('"')) {
                for (++k; k < t.size() && t.at(k) != QLatin1Char('"'); ++k)
                    if (t.at(k) == QLatin1Char('\\'))
                        ++k;
                return {j, k + 1};
            }
            while (k < t.size() && !QStringView(u",}] \t\r\n").contains(t.at(k)))
                ++k;
            return {j, k};
        }
        if (ch == QLatin1Char('"'))
            strStart = i;
        else if (ch == QLatin1Char('{') || ch == QLatin1Char('['))
            ++depth;
        else if (ch == QLatin1Char('}') || ch == QLatin1Char(']'))
            --depth;
    }
    return {-1, -1};
}

// QJsonDocument can't serialise a bare scalar: wrap it in an array and strip the brackets.
QString jsonScalar(const QJsonValue &v)
{
    const QByteArray a = QJsonDocument(QJsonArray{v}).toJson(QJsonDocument::Compact);
    return QString::fromUtf8(a.mid(1, a.size() - 2));
}
} // namespace

bool writeTopLevelValue(const QString &path, const QString &key, const QJsonValue &value, const QString &textIfMissing,
                        QString *error)
{
    if (value.isObject() || value.isArray() || value.isUndefined()) {
        if (error) *error = QStringLiteral("only plain values can be written");
        return false;
    }
    QFile in(path);
    QString text;
    if (in.open(QIODevice::ReadOnly))
        text = QString::fromUtf8(in.readAll());
    in.close();
    if (text.trimmed().isEmpty())
        text = textIfMissing;

    // Targeted edit instead of re-serialising: QJsonDocument would re-sort keys and drop the
    // user's layout. Only this one value changes.
    const QString v = jsonScalar(value);
    const auto [start, end] = topLevelValueSpan(text, key);
    if (start == -2) {
        if (error) *error = QStringLiteral("\"%1\" holds an object or list, not a plain value").arg(key);
        return false;
    }
    if (start >= 0) {
        text.replace(start, end - start, v);
    } else {
        const qsizetype brace = text.indexOf(QLatin1Char('{'));
        if (brace < 0) {
            if (error) *error = QStringLiteral("config is not a JSON object");
            return false;
        }
        const bool empty = QStringView(text).mid(brace + 1).trimmed().startsWith(QLatin1Char('}'));
        text.insert(brace + 1, QStringLiteral("\n  \"%1\": %2%3").arg(key, v, empty ? QString() : QStringLiteral(",")));
    }
    if (!QJsonDocument::fromJson(text.toUtf8()).isObject()) {
        if (error) *error = QStringLiteral("refusing to write: edit would produce invalid JSON");
        return false;
    }
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile out(path); // atomic: write temp file, then rename over the original
    if (!out.open(QIODevice::WriteOnly)) {
        if (error) *error = out.errorString();
        return false;
    }
    out.write(text.toUtf8());
    return out.commit();
}

} // namespace sakshi::jsonedit
