#pragma once
// Targeted edits of JSON config files: change one top-level value and leave every other byte
// (comment keys, layout, key order) alone. QtCore only, so sakshictl can use it and stay fast.
#include <QJsonValue>
#include <QString>

namespace sakshi::jsonedit {

// Sets top-level `key` to a plain value (string, bool, number), inserting the key if missing.
// Nested keys of the same name are never touched. A missing or empty file starts from
// `textIfMissing`. Refuses (returns false) instead of writing invalid JSON; the write is atomic.
bool writeTopLevelValue(const QString &path, const QString &key, const QJsonValue &value, const QString &textIfMissing,
                        QString *error = nullptr);

} // namespace sakshi::jsonedit
