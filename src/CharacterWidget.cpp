#include "CharacterWidget.h"
#include "Placeholder.h"

#include <QBitmap>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QMouseEvent>
#include <QPainter>
#include <QRandomGenerator>

Q_LOGGING_CATEGORY(lcChar, "sakshi.character")

namespace sakshi {

namespace {
constexpr int kPlaceholderFps = 30;
constexpr qint64 kPlaceholderWaveMs = 1300;
constexpr int kMaxFrames = 2000;
const QString kWave = QStringLiteral("wave");
const QString kTalk = QStringLiteral("talk");
} // namespace

CharacterWidget::CharacterWidget(QWidget *parent)
    : QWidget(parent)
{
    setAttribute(Qt::WA_TranslucentBackground);
    setCursor(Qt::PointingHandCursor);
    setToolTip(QString()); // tooltips would create extra popup surfaces
    connect(&m_timer, &QTimer::timeout, this, &CharacterWidget::tick);
}

QStringList CharacterWidget::knownMoods()
{
    return {"idle", "happy", "caring", "sleepy", "sassy", "loving", "neutral"};
}

QString CharacterWidget::pickVariant(const QStringList &variants, const QString &last, quint32 random)
{
    if (variants.size() <= 1)
        return variants.value(0);
    QStringList choices = variants;
    if (choices.size() > 1)
        choices.removeAll(last);
    if (choices.isEmpty())
        choices = variants;
    return choices.at(int(random % quint32(choices.size())));
}

void CharacterWidget::setAssets(const CharacterAssets &assets)
{
    stop();
    m_assets = assets;
    m_anims.clear();
    resize(boxSize());
}

QPointF CharacterWidget::bubbleTarget() const
{
    const QPointF t = m_assets.bubbleTarget ? *m_assets.bubbleTarget
                                            : QPointF(m_assets.size.width() * 0.5, m_assets.size.height() * 0.12); // top of the head
    return t * scale();
}

std::optional<MoodSpec> CharacterWidget::specFor(const QString &clip) const
{
    if (m_assets.moods.contains(clip))
        return m_assets.moods.value(clip);
    for (const MoodSpec &m : m_assets.moods) // a variant clip shares its mood's fps / loop
        if (m.variants.contains(clip))
            return m;
    return std::nullopt;
}

bool CharacterWidget::hasArt(const QString &clip) const
{
    return specFor(clip).has_value() && QFileInfo::exists(m_assets.framePath(clip, 0));
}

CharacterWidget::Anim &CharacterWidget::anim(const QString &clip)
{
    auto it = m_anims.find(clip);
    if (it != m_anims.end())
        return *it;
    // Resolved on first use in each appearance, so art dropped into the folder later is picked
    // up without a restart. Needs a manifest entry (mood or variant) and frame_000.
    Anim a;
    const std::optional<MoodSpec> spec = specFor(clip);
    if (spec) {
        for (int i = 0; i < kMaxFrames; ++i) {
            const QString f = m_assets.framePath(clip, i);
            if (!QFileInfo::exists(f))
                break;
            a.files << f;
        }
    }
    if (!a.files.isEmpty()) {
        a.sprite = true;
        a.fps = spec->fps;
        a.loop = spec->loop;
        a.cache.resize(a.files.size());
    } else {
        a.fps = kPlaceholderFps;
    }
    return *m_anims.insert(clip, a);
}

void CharacterWidget::play(const QString &mood, bool talk, bool intro)
{
    m_mood = mood;
    m_clip = mood;
    const std::optional<MoodSpec> spec = specFor(mood);
    if (spec && !spec->variants.isEmpty()) {
        m_clip = pickVariant(spec->variants, m_lastVariant.value(mood), QRandomGenerator::global()->generate());
        m_lastVariant.insert(mood, m_clip);
    }
    m_clock.start();
    const Anim &m = anim(m_clip);
    // Talking is only drawn for the neutral face (talk.png is neutral with an open mouth).
    m_talking = talk && (mood == QLatin1String("neutral") || mood == QLatin1String("idle")) && m.sprite && anim(kTalk).sprite;
    // Intro wave: real "wave" frames if present; the placeholder wave if the mood itself is a
    // placeholder too; skipped when the mood has real art but no wave (mixing styles looks odd).
    const Anim &w = anim(kWave);
    if (w.sprite)
        m_waveMs = w.loop ? kPlaceholderWaveMs : qint64(w.files.size()) * 1000 / w.fps;
    else
        m_waveMs = m.sprite ? 0 : kPlaceholderWaveMs;
    if (!intro)
        m_waveMs = 0;
    qCDebug(lcChar).noquote() << "mood" << mood << "clip" << m_clip
                              << (m.sprite ? QStringLiteral("sprite: %1 frames @ %2 fps x%3").arg(m.files.size()).arg(m.fps).arg(scale())
                                           : QStringLiteral("placeholder"))
                              << "| wave" << (m_waveMs == 0 ? QStringLiteral("skipped") : w.sprite ? QStringLiteral("sprite") : QStringLiteral("placeholder"))
                              << "| talk" << m_talking;
    if (m_waveMs > 0)
        enter(kWave);
    else
        afterWave();
}

void CharacterWidget::afterWave()
{
    enter(m_talking ? kTalk : m_clip);
}

void CharacterWidget::stopTalking()
{
    m_talking = false;
    if (m_current == kTalk)
        enter(m_clip);
}

void CharacterWidget::enter(const QString &clip)
{
    m_current = clip;
    m_frame = 0;
    m_enteredAt = m_clock.elapsed();
    m_timer.start(1000 / std::max(1, anim(clip).fps));
    update();
}

void CharacterWidget::tick()
{
    if (m_current == kWave && m_clock.elapsed() - m_enteredAt >= m_waveMs) {
        afterWave();
        return;
    }
    Anim &a = anim(m_current);
    if (a.sprite) {
        if (++m_frame >= a.files.size()) {
            if (a.loop) {
                m_frame = 0;
            } else {
                m_frame = a.files.size() - 1;
                if (m_current == kWave) {
                    afterWave();
                    return;
                }
                m_timer.stop(); // one-shot animation finished: hold the last frame, no more ticks
            }
        }
    }
    update();
}

void CharacterWidget::stop()
{
    m_timer.stop();
    m_anims.clear(); // frees the decoded frames between appearances
    m_current.clear();
    m_talking = false;
}

QImage CharacterWidget::frame(Anim &a, int index)
{
    if (index < 0 || index >= a.files.size())
        return {};
    if (a.cache[index].isNull())
        a.cache[index] = QImage(a.files[index]);
    return a.cache[index];
}

QPoint CharacterWidget::framePos(const QSize &frameSize) const
{
    // Pin the (integer-scaled) frame inside the box according to the manifest anchor. A frame of
    // a different size than declared is NOT resized; it is just placed (and clipped if larger).
    const QSize sz = frameSize * scale();
    const QString anc = m_assets.anchor;
    const int x = anc.contains("left") ? 0 : anc.contains("right") ? width() - sz.width() : (width() - sz.width()) / 2;
    const int y = anc.contains("top") ? 0 : anc.contains("bottom") ? height() - sz.height() : (height() - sz.height()) / 2;
    return {x, y};
}

QRegion CharacterWidget::opaqueRegion()
{
    QStringList clips{m_clip};
    if (m_waveMs > 0)
        clips << kWave;
    if (m_talking)
        clips << kTalk;
    QRegion r;
    for (const QString &c : clips) {
        Anim &a = anim(c);
        if (!a.sprite)
            return QRegion(rect()); // placeholder: the whole box
        // first frame and the middle one (bob / hand positions differ between them)
        for (int i : {0, int(a.files.size()) / 2}) {
            const QImage f = frame(a, i);
            if (f.isNull())
                continue;
            QRegion fr(QBitmap::fromImage(f.createAlphaMask()));
            if (scale() > 1)
                fr = QTransform::fromScale(scale(), scale()).map(fr);
            r += fr.translated(framePos(f.size()));
        }
    }
    if (m_mirrored)
        r = QTransform(-1, 0, 0, 1, width(), 0).map(r);
    return r.isEmpty() ? QRegion(rect()) : r & QRegion(rect());
}

void CharacterWidget::paintEvent(QPaintEvent *)
{
    if (m_current.isEmpty())
        return;
    QPainter p(this);
    if (m_mirrored) { // optional (mirror_on_left); the final art is front-facing and not mirrored
        p.translate(width(), 0);
        p.scale(-1, 1);
    }
    Anim &a = anim(m_current);
    if (!a.sprite) {
        paintPlaceholder(p, QRectF(rect()), m_current, m_clock.elapsed() / 1000.0);
        return;
    }
    const QImage img = frame(a, m_frame);
    if (img.isNull())
        return;
    // Pixel art: whole-number scale, nearest-neighbour sampling. With SmoothPixmapTransform off
    // the raster engine samples the nearest source pixel, so every art pixel becomes an exact
    // scale x scale block of its own colour.
    p.setRenderHint(QPainter::SmoothPixmapTransform, false);
    p.drawImage(QRect(framePos(img.size()), img.size() * scale()), img);
}

void CharacterWidget::enterEvent(QEnterEvent *e)
{
    emit hovered();
    QWidget::enterEvent(e);
}

void CharacterWidget::mousePressEvent(QMouseEvent *e)
{
    if (e->button() == Qt::LeftButton)
        emit clicked();
    e->accept();
}

} // namespace sakshi
