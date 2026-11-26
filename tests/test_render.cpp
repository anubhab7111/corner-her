// Rendering tests: pixel art must be drawn with nearest-neighbour sampling at an integer scale.
// Run with "-platform offscreen" (ctest does).
#include "CharacterWidget.h"
#include "Config.h"
#include "OverlayWindow.h"
#include "SpeechBubble.h"

#include <QDir>
#include <QImage>
#include <QPainter>
#include <QEnterEvent>
#include <QRandomGenerator>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

using namespace sakshi;

namespace {

QImage checker(int n, const QColor &a, const QColor &b)
{
    QImage img(n, n, QImage::Format_ARGB32);
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x)
            img.setPixelColor(x, y, (x + y) % 2 ? a : b);
    return img;
}

QImage render(QWidget &w)
{
    QImage out(w.size(), QImage::Format_ARGB32);
    out.fill(Qt::transparent);
    w.render(&out, QPoint(), QRegion(), QWidget::DrawChildren);
    return out;
}

CharacterAssets assetsWith(const QTemporaryDir &dir, const QImage &frame, QSize declared, int scale)
{
    QDir(dir.path()).mkpath("idle");
    frame.save(dir.filePath("idle/frame_000.png"));
    CharacterAssets a;
    a.characterDir = dir.path();
    a.framePattern = "<mood>/frame_%03d.png";
    a.size = declared;
    a.scale = scale;
    a.anchor = "bottom";
    MoodSpec s;
    s.fps = 1;
    a.moods.insert("idle", s);
    return a;
}

// Full-size 8x8 frames plus a 4x4 docked set, for the moods the overlay tests use.
CharacterAssets overlayAssets(const QTemporaryDir &dir)
{
    CharacterAssets a;
    a.characterDir = dir.filePath("big");
    a.framePattern = "<mood>/frame_%03d.png";
    a.size = QSize(8, 8);
    a.anchor = "bottom";
    CharacterAssets::Docked d;
    d.characterDir = dir.filePath("small");
    d.size = QSize(4, 4);
    a.docked = d;
    for (const char *m : {"idle", "neutral", "sleepy"}) {
        for (const auto &[sub, n] : {std::pair{"big", 8}, std::pair{"small", 4}}) {
            QDir(dir.filePath(sub)).mkpath(m);
            QImage f(n, n, QImage::Format_ARGB32);
            f.fill(QColor(200, 40, 80));
            f.save(dir.filePath(QStringLiteral("%1/%2/frame_000.png").arg(sub, m)));
        }
        MoodSpec s;
        s.fps = 4;
        a.moods.insert(m, s);
    }
    return a;
}

Config fastConfig()
{
    Config c;
    c.corner = "bottom-left";
    c.slideAxis = "horizontal";
    c.slideInMs = c.slideOutMs = 10;
    c.typeMs = 1;
    c.holdBaseMs = 20;
    c.holdPerCharMs = 0;
    c.bubbleMaxWidth = 200;
    c.fontSize = 10;
    c.bubbleStyle = "pixel";
    c.peekWaitS = 1;
    return c;
}

} // namespace

class TestRender : public QObject
{
    Q_OBJECT

private slots:
    void spritesAreDrawnWithoutSmoothing()
    {
        QTemporaryDir dir;
        const QColor A(200, 30, 40), B(20, 160, 220);
        CharacterWidget w;
        w.setAssets(assetsWith(dir, checker(8, A, B), QSize(8, 8), 3));
        QCOMPARE(w.boxSize(), QSize(24, 24));
        w.play("idle");
        QCOMPARE(w.currentClip(), QStringLiteral("idle"));
        const QImage out = render(w);
        // Every source pixel became an exact 3x3 block of its own colour: no blended pixels.
        for (int y = 0; y < 24; ++y)
            for (int x = 0; x < 24; ++x)
                QCOMPARE(out.pixelColor(x, y), ((x / 3) + (y / 3)) % 2 ? A : B);
    }

    void neverScaledByAFraction()
    {
        // A 4x4 frame in a box declared 5x5 at scale 2 is drawn 8x8 (centred, on the bottom
        // edge) - not stretched to fill the 10x10 box.
        QTemporaryDir dir;
        QImage f(4, 4, QImage::Format_ARGB32);
        f.fill(QColor(10, 200, 90));
        CharacterWidget w;
        w.setAssets(assetsWith(dir, f, QSize(5, 5), 2));
        QCOMPARE(w.boxSize(), QSize(10, 10));
        w.play("idle");
        const QImage out = render(w);
        int opaque = 0, x0 = 99, y0 = 99, x1 = -1, y1 = -1;
        for (int y = 0; y < out.height(); ++y)
            for (int x = 0; x < out.width(); ++x)
                if (out.pixelColor(x, y).alpha() > 0) {
                    ++opaque;
                    x0 = std::min(x0, x); y0 = std::min(y0, y); x1 = std::max(x1, x); y1 = std::max(y1, y);
                }
        QCOMPARE(opaque, 64);
        QCOMPARE(QRect(QPoint(x0, y0), QPoint(x1, y1)), QRect(1, 2, 8, 8));
    }

    void inputRegionFollowsTheSprite()
    {
        // Only the opaque 2x2 centre of a 4x4 frame (scale 2) is clickable.
        QTemporaryDir dir;
        QImage f(4, 4, QImage::Format_ARGB32);
        f.fill(Qt::transparent);
        for (int y = 1; y < 3; ++y)
            for (int x = 1; x < 3; ++x)
                f.setPixelColor(x, y, Qt::black);
        CharacterWidget w;
        w.setAssets(assetsWith(dir, f, QSize(4, 4), 2));
        w.play("idle");
        QCOMPARE(w.opaqueRegion(), QRegion(2, 2, 4, 4));
    }

    void variantsNeverRepeatBackToBack()
    {
        const QStringList v{"loving", "loving_hug", "loving_teary"};
        QString last;
        QSet<QString> seen;
        QRandomGenerator rng(42); // seeded: deterministic test
        for (int i = 0; i < 300; ++i) {
            const QString p = CharacterWidget::pickVariant(v, last, rng.generate());
            QVERIFY(v.contains(p));
            QVERIFY(p != last);
            seen.insert(p);
            last = p;
        }
        QCOMPARE(seen.size(), 3);
        QCOMPARE(CharacterWidget::pickVariant({"only"}, "only", 7), QStringLiteral("only"));
    }

    void dockedModeRestsBetweenLines()
    {
        QTemporaryDir dir;
        OverlayWindow w(fastConfig(), false);
        w.setAssets(overlayAssets(dir), QString());
        w.setDocked(true);
        QTRY_VERIFY(w.resting());                       // slid in and stays out
        QVERIFY(w.isVisible());
        QVERIFY(!w.busy());                             // free to take a line
        QCOMPARE(w.characterBox(), QSize(4, 4));        // the docked (smaller) set
        w.present({QStringLiteral("hi"), QStringLiteral("neutral")});
        QVERIFY(w.busy());
        QTRY_VERIFY(w.resting());                       // the line ends: back to rest, not gone
        QVERIFY(w.isVisible());
        w.setDozing(true);
        QCOMPARE(w.currentClip(), QStringLiteral("sleepy"));
        w.setDozing(false);
        w.setSuppressed(true);                          // a fullscreen window got focus
        QVERIFY(!w.isVisible());
        QVERIFY(w.busy());                              // nothing may show meanwhile
        w.setSuppressed(false);
        QTRY_VERIFY(w.resting());
        QVERIFY(w.isVisible());
        w.setDocked(false);
        QTRY_VERIFY(!w.isVisible());
        QVERIFY(!w.busy());
    }

    void peekComesOutOnHover()
    {
        QTemporaryDir dir;
        OverlayWindow w(fastConfig(), false);
        w.setAssets(overlayAssets(dir), QString());
        QSignalSpy accepted(&w, &OverlayWindow::peekAccepted);
        w.peek(QStringLiteral("neutral"));
        QTRY_VERIFY(w.peeking());
        QCOMPARE(w.characterBox(), QSize(8, 8));        // peeks use the full-size set
        auto *ch = w.findChild<CharacterWidget *>();
        QEnterEvent enter(QPointF(1, 1), QPointF(1, 1), QPointF(1, 1));
        QCoreApplication::sendEvent(ch, &enter);
        QCOMPARE(accepted.count(), 1);
        w.continuePeek({QStringLiteral("hello"), QStringLiteral("neutral")});
        QVERIFY(w.busy());
        QTRY_VERIFY(!w.isVisible());                    // a normal visit from here on
        QVERIFY(!w.busy());
    }

    void ignoredPeekSlipsBack()
    {
        QTemporaryDir dir;
        OverlayWindow w(fastConfig(), false);
        w.setAssets(overlayAssets(dir), QString());
        QSignalSpy accepted(&w, &OverlayWindow::peekAccepted);
        QSignalSpy finished(&w, &OverlayWindow::finished);
        w.peek(QStringLiteral("neutral"));
        QTRY_VERIFY(w.peeking());
        QTRY_VERIFY_WITH_TIMEOUT(!w.isVisible(), 3000);  // ~1 s wait, then back out of sight
        QCOMPARE(accepted.count(), 0);
        QCOMPARE(finished.count(), 1);
    }

    void pixelBubbleFrameIsCrisp()
    {
        // The pixel-style frame (before any text is typed) uses only the fill and border colours.
        const QColor fill(255, 250, 245), border(28, 20, 24);
        SpeechBubble b;
        b.setStyle(QFont(), fill, border, Qt::black, 300, 35);
        b.setPixelStyle(true);
        const QSize s = b.prepare("Gmm babyy");
        b.resize(s);
        b.setTail(true, s.width() - 40, s.width() - 30);
        const QImage out = render(b);
        int bad = 0;
        for (int y = 0; y < out.height(); ++y)
            for (int x = 0; x < out.width(); ++x) {
                const QColor c = out.pixelColor(x, y);
                if (c.alpha() != 0 && c != fill && c != border)
                    ++bad;
            }
        QCOMPARE(bad, 0);
        QCOMPARE(out.pixelColor(0, 0), border);          // square corner, no rounding
        QCOMPARE(out.pixelColor(3, 3), fill);            // 2 px border
    }
};

QTEST_MAIN(TestRender)
#include "test_render.moc"
