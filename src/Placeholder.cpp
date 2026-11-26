#include "Placeholder.h"

#include <QFont>
#include <QPainter>
#include <QPainterPath>
#include <cmath>

namespace sakshi {

namespace {

// The figure is designed in a 200x240 canvas and scaled to whatever box it gets.
constexpr double kW = 200, kH = 240;
constexpr double kPi = 3.14159265358979323846;

const QColor kSkin(246, 208, 178);
const QColor kHair(61, 38, 36);
const QColor kHairHi(96, 62, 56);
const QColor kDress(236, 112, 150);
const QColor kDressDark(205, 84, 124);
const QColor kInk(64, 38, 44);
const QColor kMouth(150, 52, 70);
const QColor kTongue(236, 120, 130);
const QColor kHeart(236, 64, 104);

void heart(QPainter &p, QPointF c, double s, QColor col)
{
    QPainterPath path;
    path.moveTo(c.x(), c.y() + s * 0.45);
    path.cubicTo(c.x() - s * 1.1, c.y() - s * 0.3, c.x() - s * 0.5, c.y() - s * 1.05, c.x(), c.y() - s * 0.45);
    path.cubicTo(c.x() + s * 0.5, c.y() - s * 1.05, c.x() + s * 1.1, c.y() - s * 0.3, c.x(), c.y() + s * 0.45);
    p.fillPath(path, col);
}

void arm(QPainter &p, QPointF shoulder, QPointF elbow, QPointF hand)
{
    p.setPen(QPen(kSkin, 11, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    QPainterPath path(shoulder);
    path.lineTo(elbow);
    path.lineTo(hand);
    p.drawPath(path);
    p.setPen(Qt::NoPen);
    p.setBrush(kDressDark); // little puff sleeve
    p.drawEllipse(shoulder, 9, 8);
}

void strokePath(QPainter &p, const QPainterPath &path, double width = 3.0, QColor c = kInk)
{
    p.setPen(QPen(c, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    p.drawPath(path);
}

void eye(QPainter &p, QPointF c, const QString &mood, bool blink, double t)
{
    if (mood == "happy" || mood == "wave") { // ^ ^
        QPainterPath a;
        a.moveTo(c.x() - 7, c.y() + 2);
        a.quadTo(c.x(), c.y() - 8, c.x() + 7, c.y() + 2);
        strokePath(p, a);
        return;
    }
    if (mood == "loving") {
        heart(p, c, 8 + std::sin(t * kPi * 2.4) * 0.8, kHeart);
        return;
    }
    if (mood == "sleepy" || blink) { // closed, relaxed
        QPainterPath a;
        a.moveTo(c.x() - 7, c.y());
        a.quadTo(c.x(), c.y() + 5, c.x() + 7, c.y());
        strokePath(p, a);
        return;
    }
    p.setPen(Qt::NoPen);
    if (mood == "sassy") { // half-lidded, glancing sideways
        p.setBrush(kInk);
        p.drawEllipse(QPointF(c.x() + 2, c.y() + 2), 5.0, 4.5);
        strokePath(p, [&] { QPainterPath l; l.moveTo(c.x() - 8, c.y() - 1); l.lineTo(c.x() + 8, c.y() - 2); return l; }(), 3.0);
        return;
    }
    const double r = mood == "neutral" ? 4.2 : 5.5;
    p.setBrush(kInk);
    p.drawEllipse(c, r, r * 1.3);
    p.setBrush(Qt::white);
    p.drawEllipse(QPointF(c.x() - r * 0.35, c.y() - r * 0.5), r * 0.35, r * 0.35);
}

void brows(QPainter &p, const QString &mood)
{
    QPainterPath l, r;
    if (mood == "caring") { // soft, slightly worried
        l.moveTo(70, 88); l.quadTo(80, 84, 89, 83);
        r.moveTo(111, 83); r.quadTo(120, 84, 130, 88);
    } else if (mood == "sassy") { // one eyebrow up
        l.moveTo(70, 88); l.lineTo(89, 88);
        r.moveTo(110, 84); r.quadTo(120, 74, 131, 81);
    } else if (mood == "sleepy") {
        l.moveTo(70, 91); l.lineTo(89, 92);
        r.moveTo(111, 92); r.lineTo(130, 91);
    } else {
        l.moveTo(70, 87); l.quadTo(80, 81, 89, 85);
        r.moveTo(111, 85); r.quadTo(120, 81, 130, 87);
    }
    strokePath(p, l, 2.6, kHair);
    strokePath(p, r, 2.6, kHair);
}

void mouth(QPainter &p, const QString &mood, double t)
{
    if (mood == "happy" || mood == "wave") { // open "D" smile
        QPainterPath m;
        m.moveTo(88, 124);
        m.lineTo(112, 124);
        m.quadTo(111, 142, 100, 142);
        m.quadTo(89, 142, 88, 124);
        p.fillPath(m, kMouth);
        p.setPen(Qt::NoPen);
        p.setBrush(kTongue);
        p.drawEllipse(QPointF(100, 136), 6, 4);
        return;
    }
    if (mood == "sleepy") { // slow yawn
        const double y = std::pow(std::max(0.0, std::sin(t * kPi * 0.4)), 2.0);
        p.setPen(Qt::NoPen);
        p.setBrush(kMouth);
        p.drawEllipse(QPointF(100, 130), 3.5 + 2.5 * y, 3.0 + 5.0 * y);
        return;
    }
    QPainterPath m;
    if (mood == "sassy") { m.moveTo(91, 129); m.quadTo(104, 131, 112, 122); }
    else if (mood == "neutral") { m.moveTo(93, 128); m.lineTo(107, 128); }
    else if (mood == "loving") { m.moveTo(92, 125); m.quadTo(100, 133, 108, 125); }
    else if (mood == "caring") { m.moveTo(89, 125); m.quadTo(100, 134, 111, 125); }
    else { m.moveTo(92, 126); m.quadTo(100, 132, 108, 126); } // idle
    strokePath(p, m, 3.0, kMouth);
}

} // namespace

void paintPlaceholder(QPainter &p, const QRectF &box, const QString &moodIn, double t)
{
    static const QStringList known{"idle", "happy", "caring", "sleepy", "sassy", "loving", "neutral", "wave"};
    const QString mood = known.contains(moodIn) ? moodIn : QStringLiteral("idle");

    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    const double s = std::min(box.width() / kW, box.height() / kH);
    p.translate(box.left() + (box.width() - kW * s) / 2.0, box.bottom() - kH * s);
    p.scale(s, s);

    // --- per-mood motion ---
    double bob = 0, tilt = 0;
    if (mood == "happy" || mood == "wave") bob = -std::abs(std::sin(t * kPi * 2.2)) * 9;
    else if (mood == "loving") { bob = -std::abs(std::sin(t * kPi * 1.2)) * 5; tilt = std::sin(t * kPi * 1.2) * 3; }
    else if (mood == "sleepy") { tilt = std::sin(t * kPi * 0.5) * 4; bob = 2; }
    else if (mood == "sassy") { tilt = -7 + std::sin(t * kPi * 0.8) * 1.5; bob = -std::abs(std::sin(t * kPi * 0.8)) * 2; }
    else if (mood == "caring") { bob = std::sin(t * kPi) * 2; tilt = std::sin(t * kPi) * 2.5; }
    else bob = std::sin(t * kPi * 0.9) * 1.5; // idle / neutral: breathing
    const bool blink = std::fmod(t + 0.7, 3.2) < 0.12;

    p.translate(0, bob);
    const QPointF neck(100, 150);
    auto tilted = [&](auto &&draw) {
        p.save();
        p.translate(neck);
        p.rotate(tilt);
        p.translate(-neck);
        draw();
        p.restore();
    };

    // back hair (behind the body)
    tilted([&] {
        QPainterPath back;
        back.addRoundedRect(QRectF(40, 52, 120, 126), 56, 56);
        p.fillPath(back, kHair);
    });

    // dress
    QPainterPath dress;
    dress.moveTo(72, 164);
    dress.lineTo(128, 164);
    dress.quadTo(150, 200, 160, 242);
    dress.lineTo(40, 242);
    dress.quadTo(50, 200, 72, 164);
    p.fillPath(dress, kDress);
    QPainterPath collar;
    collar.moveTo(86, 164);
    collar.quadTo(100, 180, 114, 164);
    p.fillPath(collar, kDressDark);

    // arms
    const QPointF ls(78, 172), rs(122, 172);
    if (mood == "wave") {
        const double a = (-100 + std::sin(t * kPi * 4.0) * 28) * kPi / 180.0;
        const QPointF elbow(150, 152);
        arm(p, ls, {66, 200}, {62, 226});
        arm(p, rs, elbow, elbow + QPointF(std::cos(a) * 30, std::sin(a) * 30));
    } else if (mood == "sassy") {
        arm(p, ls, {66, 200}, {62, 226});
        arm(p, rs, {150, 192}, {132, 208}); // hand on hip
    } else if (mood == "caring" || mood == "loving") {
        arm(p, ls, {84, 202}, {98, 196});
        arm(p, rs, {116, 202}, {102, 196});
        if (mood == "loving")
            heart(p, {100, 192}, 9 + std::sin(t * kPi * 2.4), kHeart);
    } else if (mood == "happy") {
        arm(p, ls, {58, 194}, {48, 210});
        arm(p, rs, {142, 194}, {152, 210});
    } else {
        arm(p, ls, {66, 200}, {62, 226});
        arm(p, rs, {134, 200}, {138, 226});
    }

    // neck + head
    p.setPen(Qt::NoPen);
    p.setBrush(kSkin);
    p.drawRoundedRect(QRectF(92, 140, 16, 28), 6, 6);
    tilted([&] {
        p.setPen(Qt::NoPen);
        p.setBrush(kHair);
        p.drawEllipse(QPointF(100, 40), 22, 17); // bun
        p.setBrush(kSkin);
        p.drawEllipse(QPointF(100, 98), 54, 56); // face

        QPainterPath bangs;
        bangs.moveTo(46, 100);
        bangs.cubicTo(38, 26, 162, 26, 154, 100);
        bangs.cubicTo(148, 78, 134, 64, 118, 62);
        bangs.cubicTo(110, 74, 96, 78, 82, 70);
        bangs.cubicTo(66, 72, 52, 84, 46, 100);
        p.fillPath(bangs, kHair);
        strokePath(p, [] { QPainterPath h; h.moveTo(70, 50); h.quadTo(90, 40, 112, 44); return h; }(), 3, kHairHi);

        // hair bow
        p.setPen(Qt::NoPen);
        p.setBrush(kDress);
        p.drawEllipse(QPointF(130, 52), 9, 6);
        p.drawEllipse(QPointF(146, 56), 9, 6);
        p.setBrush(kDressDark);
        p.drawEllipse(QPointF(138, 54), 4, 4);

        brows(p, mood);
        eye(p, {80, 104}, mood, blink, t);
        eye(p, {120, 104}, mood, blink, t);

        if (mood != "neutral" && mood != "sassy" && mood != "sleepy") {
            const int alpha = mood == "caring" || mood == "idle" ? 70 : 120;
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(255, 126, 150, alpha));
            p.drawEllipse(QPointF(70, 120), 9, 5);
            p.drawEllipse(QPointF(130, 120), 9, 5);
        }
        mouth(p, mood, t);
    });

    // floating extras
    if (mood == "sleepy") {
        QFont f = p.font();
        f.setBold(true);
        for (int i = 0; i < 3; ++i) {
            const double ph = std::fmod(t * 0.35 + i / 3.0, 1.0);
            f.setPixelSize(int(10 + ph * 10));
            p.setFont(f);
            p.setPen(QColor(kInk.red(), kInk.green(), kInk.blue(), int(255 * (1 - ph))));
            p.drawText(QPointF(150 + ph * 28, 70 - ph * 55), QStringLiteral("z"));
        }
    } else if (mood == "loving") {
        for (int i = 0; i < 3; ++i) {
            const double ph = std::fmod(t * 0.4 + i / 3.0, 1.0);
            QColor c = kHeart;
            c.setAlphaF(1 - ph);
            heart(p, {158 + std::sin((ph + i) * kPi * 2) * 6 + i * 4, 92 - ph * 72}, 5 + ph * 3, c);
        }
    }
    p.restore();
}

QPixmap placeholderIcon(int size)
{
    QPixmap pm(size, size);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    // Show the head region (x 28..172, y 18..162 of the 200x240 canvas).
    p.scale(size / 144.0, size / 144.0);
    p.translate(-28, -18);
    paintPlaceholder(p, QRectF(0, 0, kW, kH), QStringLiteral("idle"), 0.0);
    return pm;
}

} // namespace sakshi
