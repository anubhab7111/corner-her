// Dialogue packs: dialogue_packs/packs.json -> <pack>/manifest.json -> <pack>/<dialogues_file>.
//
// Everything is reached through the manifests (no hard-coded file names besides packs.json).
// "mixed" is a virtual pack that merges every pack's lines per trigger.
// Text is kept byte-for-byte as written in the JSON: no trimming, normalising or rewriting.
#pragma once

#include <QFileSystemWatcher>
#include <QHash>
#include <QMap>
#include <QObject>
#include <QPointF>
#include <QSize>
#include <QStringList>
#include <QTimer>
#include <optional>

namespace sakshi {

struct MoodSpec
{
    int fps = 12;
    bool loop = true;
    QStringList variants; // clip names; one is picked per appearance (empty = the mood's own clip)
};

// The "assets" block of a pack manifest, with paths already resolved to absolute ones.
struct CharacterAssets
{
    QString characterDir;  // absolute
    QString framePattern = QStringLiteral("<mood>/frame_%03d.png");
    QSize size{256, 256};  // frame size in pixels
    int scale = 1;         // integer display scale (nearest-neighbour): on-screen box = size * scale
    QString anchor = QStringLiteral("bottom-right"); // where frames are pinned inside the box
    std::optional<QPointF> bubbleTarget; // optional: point (box coords) the bubble tail aims at
    QMap<QString, MoodSpec> moods;

    // The smaller set for docked mode (assets.docked): same clips, frame pattern and moods.
    struct Docked
    {
        QString characterDir; // absolute
        QSize size;
        int scale = 1;
        std::optional<QPointF> bubbleTarget;
    };
    std::optional<Docked> docked;

    // These assets switched to the docked set (or an unchanged copy when there is none).
    CharacterAssets dockedVariant() const;

    // Absolute path of frame `index` of `mood` (frame_pattern with <mood> and %0Nd expanded).
    QString framePath(const QString &mood, int index) const;
};

class DialogueStore : public QObject
{
    Q_OBJECT
public:
    static inline const QString kMixed = QStringLiteral("mixed");

    DialogueStore(const QString &packsDir, const QString &historyPath, int historySize, QObject *parent = nullptr);

    bool reload(QString *message = nullptr);
    void setHistorySize(int n) { m_historySize = std::max(1, n); }
    void setPacksDir(const QString &dir) { m_packsDir = dir; }
    QString packsDir() const { return m_packsDir; }

    // --- packs ---
    QStringList packIds() const;            // real packs in packs.json order, then "mixed" if >= 2 packs
    QString packLabel(const QString &id) const; // "Exact from chat", "Composed", "Mixed"
    QString defaultPack() const { return m_default; }
    QString activePack() const { return m_active; }
    bool setActivePack(const QString &id, QString *error = nullptr); // "" = default pack

    // --- dialogue for the active pack ---
    QStringList triggers() const { return m_merged.keys(); }
    bool hasTrigger(const QString &t) const { return m_merged.contains(t); }
    QString moodFor(const QString &trigger) const;
    QStringList triggersWithMood(const QString &mood) const;
    // Random line, never the same as the previous one, avoiding the last N shown (per pack).
    std::optional<QString> pick(const QString &trigger);

    CharacterAssets assets() const; // for "mixed": the default pack's assets
    QString emojiFont() const;

signals:
    void changed(); // reloaded from disk or active pack switched

private:
    struct Trigger
    {
        QString mood;
        QStringList lines;
    };
    struct Pack
    {
        QString id, name, label, manifestPath, dialoguesPath, emojiFont;
        QMap<QString, Trigger> triggers;
        CharacterAssets assets;
    };

    bool loadPacks(QMap<QString, Pack> &packs, QStringList &order, QString &def, QStringList &files, QString *message) const;
    std::optional<Pack> loadPack(const QString &id, const QString &manifestPath, QStringList &files, QStringList &warnings) const;
    void rebuildMerged();
    void rewatch(const QStringList &files);
    void loadHistory();
    void saveHistory() const;
    const Pack *assetPack() const;

    QString m_packsDir, m_historyPath;
    int m_historySize;
    QMap<QString, Pack> m_packs;
    QStringList m_order;
    QString m_default, m_active;
    QMap<QString, Trigger> m_merged;          // trigger table of the active pack
    QHash<QString, QStringList> m_history;    // pack id -> recently shown lines (oldest first)
    QFileSystemWatcher m_watcher;
    QTimer m_debounce;
};

} // namespace sakshi
