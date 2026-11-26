#include "DialogueStore.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>

#include <cmath>

Q_LOGGING_CATEGORY(lcDlg, "sakshi.dialogue")

namespace sakshi {

namespace {

std::optional<QJsonObject> readJsonObject(const QString &path, QString *error)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("%1: %2").arg(path, f.errorString());
        return std::nullopt;
    }
    QJsonParseError pe{};
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &pe);
    if (!doc.isObject()) {
        if (error) *error = QStringLiteral("%1: %2 at offset %3").arg(path, pe.errorString()).arg(pe.offset);
        return std::nullopt;
    }
    return doc.object();
}

// "Sakshi – exact from chat" -> "Exact from chat" (strip the "<character> –" prefix).
QString labelFromName(const QString &name, const QString &character, const QString &id)
{
    QString l = name.trimmed();
    if (!character.isEmpty() && l.startsWith(character, Qt::CaseInsensitive)) {
        static const QRegularExpression sep(QStringLiteral(R"(^\s*[-–—:|]\s*)"));
        QString rest = l.mid(character.size());
        const auto m = sep.match(rest);
        if (m.hasMatch())
            l = rest.mid(m.capturedLength());
    }
    if (l.isEmpty())
        l = id;
    l[0] = l[0].toUpper();
    return l;
}

} // namespace

CharacterAssets CharacterAssets::dockedVariant() const
{
    CharacterAssets c = *this;
    if (docked) {
        c.characterDir = docked->characterDir;
        c.size = docked->size;
        c.scale = docked->scale;
        c.bubbleTarget = docked->bubbleTarget;
    }
    return c;
}

QString CharacterAssets::framePath(const QString &mood, int index) const
{
    QString rel = framePattern;
    rel.replace(QStringLiteral("<mood>"), mood);
    // printf-style frame number: %d, %3d, %03d ...
    static const QRegularExpression num(QStringLiteral(R"(%(0?)(\d*)d)"));
    const auto m = num.match(rel);
    if (m.hasMatch()) {
        const int width = m.captured(2).isEmpty() ? 0 : m.captured(2).toInt();
        const QChar fill = m.captured(1).isEmpty() ? QLatin1Char(' ') : QLatin1Char('0');
        rel.replace(m.capturedStart(), m.capturedLength(), QStringLiteral("%1").arg(index, width, 10, fill));
    }
    return QDir(characterDir).filePath(rel);
}

DialogueStore::DialogueStore(const QString &packsDir, const QString &historyPath, int historySize, QObject *parent)
    : QObject(parent)
    , m_packsDir(packsDir)
    , m_historyPath(historyPath)
    , m_historySize(std::max(1, historySize))
{
    loadHistory();
    // Editors often save by writing a temp file and renaming it over the original. The watcher
    // then loses the file, so we also watch the directories and re-add paths after every reload.
    m_debounce.setSingleShot(true);
    m_debounce.setInterval(300);
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, &m_debounce, qOverload<>(&QTimer::start));
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, &m_debounce, qOverload<>(&QTimer::start));
    connect(&m_debounce, &QTimer::timeout, this, [this] {
        QString msg;
        if (reload(&msg))
            qCInfo(lcDlg).noquote() << "dialogue packs hot-reloaded:" << msg;
        else
            qCWarning(lcDlg).noquote() << "hot-reload failed, keeping previous dialogues:" << msg;
    });
}

std::optional<DialogueStore::Pack> DialogueStore::loadPack(const QString &id, const QString &manifestPath,
                                                           QStringList &files, QStringList &warnings) const
{
    QString err;
    const auto manifest = readJsonObject(manifestPath, &err);
    files << manifestPath;
    if (!manifest) {
        warnings << err;
        return std::nullopt;
    }
    const QDir mdir = QFileInfo(manifestPath).absoluteDir();

    Pack p;
    p.id = manifest->value("id").toString(id);
    if (p.id != id)
        warnings << QStringLiteral("pack '%1': manifest id is '%2', using '%1'").arg(id, p.id);
    p.id = id;
    p.name = manifest->value("name").toString(id);
    p.label = labelFromName(p.name, manifest->value("character").toString(), id);
    p.manifestPath = manifestPath;
    p.dialoguesPath = mdir.absoluteFilePath(manifest->value("dialogues_file").toString(QStringLiteral("dialogues.json")));
    p.emojiFont = manifest->value("display").toObject().value("emoji_font").toString(QStringLiteral("Noto Color Emoji"));
    files << p.dialoguesPath;

    // --- assets ---
    const QJsonObject a = manifest->value("assets").toObject();
    p.assets.characterDir = QDir::cleanPath(mdir.absoluteFilePath(a.value("character_dir").toString(QStringLiteral("."))));
    p.assets.framePattern = a.value("frame_pattern").toString(p.assets.framePattern);
    const QJsonArray size = a.value("size").toArray();
    if (size.size() == 2 && size[0].toInt() > 0 && size[1].toInt() > 0)
        p.assets.size = QSize(size[0].toInt(), size[1].toInt());
    p.assets.anchor = a.value("anchor").toString(p.assets.anchor);
    // Integer display scale only (pixel art must not be scaled by fractions or smoothed).
    const QJsonValue sc = a.value("scale");
    if (!sc.isUndefined()) {
        const double v = sc.toDouble(1.0);
        p.assets.scale = (v >= 1.0 && v == std::floor(v)) ? int(v) : 1;
        if (p.assets.scale != v)
            warnings << QStringLiteral("pack '%1': assets.scale must be a whole number >= 1, using 1").arg(id);
    }
    const QJsonArray bt = a.value("bubble_target").toArray();
    if (bt.size() == 2)
        p.assets.bubbleTarget = QPointF(bt[0].toDouble(), bt[1].toDouble());
    // Docked mode's smaller set (tools/sprite_pipeline.py writes it next to the full-size one).
    const QJsonObject dk = a.value("docked").toObject();
    const QJsonArray dsize = dk.value("size").toArray();
    if (!dk.isEmpty() && dsize.size() == 2 && dsize[0].toInt() > 0 && dsize[1].toInt() > 0) {
        CharacterAssets::Docked d;
        d.characterDir = QDir::cleanPath(mdir.absoluteFilePath(dk.value("character_dir").toString()));
        d.size = QSize(dsize[0].toInt(), dsize[1].toInt());
        const double v = dk.value("scale").toDouble(1.0);
        d.scale = (v >= 1.0 && v == std::floor(v)) ? int(v) : 1;
        const QJsonArray dbt = dk.value("bubble_target").toArray();
        if (dbt.size() == 2)
            d.bubbleTarget = QPointF(dbt[0].toDouble(), dbt[1].toDouble());
        p.assets.docked = d;
    }
    const QJsonObject moods = a.value("moods").toObject();
    for (auto it = moods.begin(); it != moods.end(); ++it) {
        const QJsonObject mo = it.value().toObject();
        MoodSpec ms;
        ms.fps = std::clamp(mo.value("fps").toInt(12), 1, 60);
        ms.loop = mo.value("loop").toBool(true);
        for (const QJsonValue &v : mo.value("variants").toArray())
            if (!v.toString().isEmpty())
                ms.variants << v.toString();
        p.assets.moods.insert(it.key(), ms);
    }

    // --- dialogues ---
    const auto dlg = readJsonObject(p.dialoguesPath, &err);
    if (!dlg) {
        warnings << err;
        return std::nullopt;
    }
    const QJsonObject declared = manifest->value("triggers").toObject();
    const QJsonObject trig = dlg->value("triggers").toObject();
    for (auto it = trig.begin(); it != trig.end(); ++it) {
        const QJsonObject to = it.value().toObject();
        Trigger t;
        // Mood: dialogues.json first, then the manifest's trigger table.
        t.mood = to.value("mood").toString(declared.value(it.key()).toObject().value("mood").toString(QStringLiteral("happy")));
        for (const QJsonValue &line : to.value("lines").toArray())
            if (line.isString() && !line.toString().isEmpty())
                t.lines << line.toString(); // exactly as written
        if (t.lines.isEmpty())
            continue;
        const int expected = declared.value(it.key()).toObject().value("count").toInt(-1);
        if (expected >= 0 && expected != t.lines.size())
            warnings << QStringLiteral("pack '%1' trigger '%2': manifest says %3 lines, found %4")
                            .arg(id, it.key()).arg(expected).arg(t.lines.size());
        p.triggers.insert(it.key(), t);
    }
    if (p.triggers.isEmpty()) {
        warnings << QStringLiteral("pack '%1' has no usable lines").arg(id);
        return std::nullopt;
    }
    return p;
}

bool DialogueStore::loadPacks(QMap<QString, Pack> &packs, QStringList &order, QString &def, QStringList &files,
                              QString *message) const
{
    const QString index = QDir(m_packsDir).filePath(QStringLiteral("packs.json"));
    files << index;
    QString err;
    const auto idx = readJsonObject(index, &err);
    if (!idx) {
        if (message) *message = err;
        return false;
    }
    QStringList warnings;
    for (const QJsonValue &v : idx->value("packs").toArray()) {
        const QJsonObject e = v.toObject();
        const QString id = e.value("id").toString();
        if (id.isEmpty() || id == kMixed || packs.contains(id)) {
            warnings << QStringLiteral("packs.json: skipping entry with bad/duplicate id '%1'").arg(id);
            continue;
        }
        const QString manifestPath = QDir(m_packsDir).absoluteFilePath(e.value("path").toString(id + QStringLiteral("/manifest.json")));
        if (auto p = loadPack(id, manifestPath, files, warnings)) {
            packs.insert(id, *p);
            order << id;
        } else if (m_packs.contains(id)) {
            // Typically a half-saved file mid-edit: keep serving the last good version.
            warnings << QStringLiteral("pack '%1' failed to load; keeping the previous version").arg(id);
            packs.insert(id, m_packs.value(id));
            order << id;
        }
    }
    if (packs.isEmpty()) {
        if (message) *message = (QStringList{QStringLiteral("no usable packs in %1").arg(index)} + warnings).join(QStringLiteral("; "));
        return false;
    }
    def = idx->value("default_pack").toString();
    if (!packs.contains(def))
        def = order.first();
    for (const QString &w : warnings)
        qCWarning(lcDlg).noquote() << w;
    if (message) {
        QStringList parts;
        for (const QString &id : order) {
            int n = 0;
            for (const Trigger &t : packs[id].triggers)
                n += t.lines.size();
            parts << QStringLiteral("%1=%2 lines").arg(id).arg(n);
        }
        *message = parts.join(QStringLiteral(", ")) + (warnings.isEmpty() ? QString() : QStringLiteral(" (%1 warnings)").arg(warnings.size()));
    }
    return true;
}

bool DialogueStore::reload(QString *message)
{
    QMap<QString, Pack> packs;
    QStringList order, files;
    QString def;
    const bool ok = loadPacks(packs, order, def, files, message);
    rewatch(files); // even on failure, so fixing the file triggers another reload
    if (!ok)
        return false; // keep whatever we had before
    m_packs = packs;
    m_order = order;
    m_default = def;
    if (m_active != kMixed && !m_packs.contains(m_active))
        m_active = m_default;
    if (m_active == kMixed && m_packs.size() < 2)
        m_active = m_default;
    rebuildMerged();
    emit changed();
    return true;
}

void DialogueStore::rewatch(const QStringList &files)
{
    if (!m_watcher.files().isEmpty())
        m_watcher.removePaths(m_watcher.files());
    if (!m_watcher.directories().isEmpty())
        m_watcher.removePaths(m_watcher.directories());
    QSet<QString> dirs;
    QStringList existing;
    for (const QString &f : files) {
        if (QFileInfo::exists(f))
            existing << f;
        dirs.insert(QFileInfo(f).absolutePath());
    }
    if (!existing.isEmpty())
        m_watcher.addPaths(existing);
    for (const QString &d : dirs)
        if (QFileInfo::exists(d))
            m_watcher.addPath(d);
}

QStringList DialogueStore::packIds() const
{
    QStringList ids{m_default}; // default pack first, then packs.json order
    for (const QString &id : m_order)
        if (id != m_default)
            ids << id;
    if (m_packs.size() >= 2)
        ids << kMixed;
    return ids;
}

QString DialogueStore::packLabel(const QString &id) const
{
    if (id == kMixed)
        return QStringLiteral("Mixed");
    return m_packs.contains(id) ? m_packs[id].label : id;
}

bool DialogueStore::setActivePack(const QString &idIn, QString *error)
{
    const QString id = idIn.isEmpty() ? m_default : idIn;
    if (!packIds().contains(id)) {
        if (error) *error = QStringLiteral("unknown pack '%1' (available: %2)").arg(id, packIds().join(QStringLiteral(", ")));
        return false;
    }
    if (id != m_active) {
        m_active = id;
        rebuildMerged();
        emit changed();
    }
    return true;
}

void DialogueStore::rebuildMerged()
{
    m_merged.clear();
    QStringList sources;
    if (m_active == kMixed) {
        // Default pack first so its moods win, then the rest in packs.json order.
        sources << m_default;
        for (const QString &id : m_order)
            if (id != m_default)
                sources << id;
    } else if (m_packs.contains(m_active)) {
        sources << m_active;
    }
    for (const QString &id : sources) {
        for (auto it = m_packs[id].triggers.cbegin(); it != m_packs[id].triggers.cend(); ++it) {
            Trigger &dst = m_merged[it.key()];
            if (dst.mood.isEmpty())
                dst.mood = it->mood;
            for (const QString &line : it->lines)
                if (!dst.lines.contains(line)) // a few lines exist in both packs; don't double their weight
                    dst.lines << line;
        }
    }
}

QString DialogueStore::moodFor(const QString &trigger) const
{
    return m_merged.value(trigger).mood.isEmpty() ? QStringLiteral("happy") : m_merged.value(trigger).mood;
}

QStringList DialogueStore::triggersWithMood(const QString &mood) const
{
    QStringList out;
    for (auto it = m_merged.cbegin(); it != m_merged.cend(); ++it)
        if (it->mood == mood)
            out << it.key();
    return out;
}

std::optional<QString> DialogueStore::pick(const QString &trigger)
{
    const auto it = m_merged.constFind(trigger);
    if (it == m_merged.cend() || it->lines.isEmpty())
        return std::nullopt;
    const QStringList &lines = it->lines;
    QStringList &hist = m_history[m_active];

    const qsizetype window = std::min<qsizetype>(hist.size(), m_historySize);
    const QSet<QString> recent(hist.cend() - window, hist.cend());
    QStringList candidates;
    for (const QString &l : lines)
        if (!recent.contains(l))
            candidates << l;

    if (candidates.isEmpty()) {
        // Every line of this trigger was shown recently (small triggers): take the least recently
        // shown ones, but never the line that was shown last.
        const QString last = hist.isEmpty() ? QString() : hist.last();
        qsizetype best = std::numeric_limits<qsizetype>::max();
        for (const QString &l : lines) {
            if (l == last && lines.size() > 1)
                continue;
            const qsizetype idx = hist.lastIndexOf(l);
            if (idx < best) {
                best = idx;
                candidates = {l};
            } else if (idx == best) {
                candidates << l;
            }
        }
    }
    const QString chosen = candidates.at(QRandomGenerator::global()->bounded(candidates.size()));
    hist << chosen;
    while (hist.size() > m_historySize)
        hist.removeFirst();
    saveHistory();
    return chosen;
}

const DialogueStore::Pack *DialogueStore::assetPack() const
{
    const QString id = m_active == kMixed ? m_default : m_active;
    const auto it = m_packs.constFind(id);
    return it == m_packs.cend() ? nullptr : &*it;
}

CharacterAssets DialogueStore::assets() const
{
    const Pack *p = assetPack();
    return p ? p->assets : CharacterAssets{};
}

QString DialogueStore::emojiFont() const
{
    const Pack *p = assetPack();
    return p ? p->emojiFont : QStringLiteral("Noto Color Emoji");
}

// history.json: { "version": 2, "packs": { "verbatim": ["line", ...], "mixed": [...] } }
// This is the only place dialogue text is ever written to disk, and only the last N lines per pack.
void DialogueStore::loadHistory()
{
    QString err;
    const auto o = readJsonObject(m_historyPath, &err);
    if (!o)
        return;
    const QJsonObject packs = o->value("packs").toObject();
    for (auto it = packs.begin(); it != packs.end(); ++it) {
        QStringList l;
        for (const QJsonValue &v : it.value().toArray())
            l << v.toString();
        m_history.insert(it.key(), l);
    }
}

void DialogueStore::saveHistory() const
{
    QJsonObject packs;
    for (auto it = m_history.cbegin(); it != m_history.cend(); ++it)
        packs.insert(it.key(), QJsonArray::fromStringList(it.value()));
    QJsonObject root{{"version", 2}, {"packs", packs}};
    QDir().mkpath(QFileInfo(m_historyPath).absolutePath());
    QSaveFile f(m_historyPath);
    if (f.open(QIODevice::WriteOnly)) {
        f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
        f.commit();
    }
}

} // namespace sakshi
