// The animated character. Plays sprite clips from the active pack's assets when they exist for
// a mood, otherwise the procedural placeholder. One appearance = "wave" intro, then (for neutral
// and idle lines) the "talk" clip while the bubble types, then the mood clip. A mood with
// "variants" in the manifest picks one of its clips per appearance.
//
// Sprites are pixel art: they are drawn at the manifest's integer scale with nearest-neighbour
// sampling only - never smoothed, never fitted to the box by a fraction.
//
// The frame timer only runs between play() and stop(), so a hidden character costs no CPU, and
// decoded frames are dropped in stop(). Frames stay QImages in their file format (8-bit palette
// for the pipeline's PNGs), a quarter of the memory of 32-bit pixmaps.
#pragma once

#include "DialogueStore.h"

#include <QElapsedTimer>
#include <QHash>
#include <QImage>
#include <QRegion>
#include <QTimer>
#include <QVector>
#include <QWidget>
#include <optional>

namespace sakshi {

class CharacterWidget : public QWidget
{
    Q_OBJECT
public:
    explicit CharacterWidget(QWidget *parent = nullptr);

    static QStringList knownMoods(); // idle happy caring sleepy sassy loving neutral (+ wave, talk)
    // One of `variants`, never `last` when there is a choice. `random` is any random number.
    static QString pickVariant(const QStringList &variants, const QString &last, quint32 random);

    void setAssets(const CharacterAssets &assets);
    int scale() const { return std::max(1, m_assets.scale); }
    QSize boxSize() const { return m_assets.size * scale(); }
    QPointF bubbleTarget() const; // where the speech-bubble tail should point (widget coords)

    void setMirrored(bool on) { m_mirrored = on; }
    // `talk`: for neutral/idle lines, play the "talk" clip (if it has art) until stopTalking().
    // intro: start with the wave clip (arriving, waking up); docked lines skip it.
    void play(const QString &mood, bool talk = false, bool intro = true);
    void stopTalking();
    void stop();
    bool hasArt(const QString &clip) const;
    QString currentClip() const { return m_current; }
    // Opaque pixels of the clips this appearance will show (widget coords), so clicks on the
    // transparent parts of the box fall through. The whole box for the placeholder.
    QRegion opaqueRegion();

signals:
    void clicked();
    void hovered(); // the pointer entered her silhouette (peeks)

protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void enterEvent(QEnterEvent *) override;

private:
    struct Anim
    {
        bool sprite = false;
        int fps = 30;
        bool loop = true;
        QStringList files;
        QVector<QImage> cache; // decoded lazily, cleared in stop()
    };
    std::optional<MoodSpec> specFor(const QString &clip) const;
    Anim &anim(const QString &clip);
    void enter(const QString &clip);
    void afterWave();
    void tick();
    QImage frame(Anim &a, int index);
    QPoint framePos(const QSize &frameSize) const;

    CharacterAssets m_assets;
    QHash<QString, Anim> m_anims;
    QHash<QString, QString> m_lastVariant; // mood -> clip shown last time
    QString m_mood;    // the line's mood
    QString m_clip;    // the clip chosen for it (the mood itself or one of its variants)
    QString m_current; // what's playing now: "wave", "talk" or m_clip
    bool m_talking = false;
    int m_frame = 0;
    QTimer m_timer;
    QElapsedTimer m_clock;
    qint64 m_enteredAt = 0;
    qint64 m_waveMs = 0;
    bool m_mirrored = false;
};

} // namespace sakshi
