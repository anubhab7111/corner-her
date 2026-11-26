#include "SpeechBubble.h"

#include <QPainter>
#include <QPainterPath>
#include <QTextBoundaryFinder>
#include <cmath>

namespace sakshi {

namespace {
constexpr int kPadX = 14, kPadY = 10;
}

SpeechBubble::SpeechBubble(QWidget *parent)
    : QWidget(parent)
{
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_TransparentForMouseEvents); // the bubble is click-through; only the character is clickable
    m_timer.setSingleShot(true);
    connect(&m_timer, &QTimer::timeout, this, &SpeechBubble::tick);
}

void SpeechBubble::setStyle(const QFont &font, const QColor &fill, const QColor &border, const QColor &text, int maxWidth,
                            int typeMs)
{
    m_font = font;
    m_fill = fill;
    m_border = border;
    m_textColor = text;
    m_maxWidth = maxWidth;
    m_typeMs = typeMs;
}

QSize SpeechBubble::prepare(const QString &text)
{
    stop();
    m_text = text;
    m_shown = 0;

    m_breaks.clear();
    QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, m_text);
    for (qsizetype pos = finder.toNextBoundary(); pos > 0; pos = finder.toNextBoundary())
        m_breaks << int(pos);

    m_layout.setText(m_text);
    m_layout.setFont(m_font);
    QTextOption opt;
    opt.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    m_layout.setTextOption(opt);
    const qreal lineWidth = m_maxWidth - 2 * kPadX;
    qreal y = 0, w = 0;
    m_layout.beginLayout();
    for (QTextLine line = m_layout.createLine(); line.isValid(); line = m_layout.createLine()) {
        line.setLineWidth(lineWidth);
        line.setPosition(QPointF(0, y));
        y += line.height();
        w = std::max(w, line.naturalTextWidth());
    }
    m_layout.endLayout();

    m_body = QSize(std::max(56, int(std::ceil(w)) + 2 * kPadX), int(std::ceil(y)) + 2 * kPadY);
    return {m_body.width(), m_body.height() + kTail};
}

void SpeechBubble::setTail(bool pointsDown, qreal baseX, qreal tipX)
{
    m_down = pointsDown;
    m_baseX = baseX;
    m_tipX = tipX;
    update();
}

void SpeechBubble::startTyping()
{
    m_shown = 0;
    update();
    if (m_breaks.isEmpty()) {
        emit typingFinished();
        return;
    }
    m_timer.start(m_typeMs);
}

void SpeechBubble::stop()
{
    m_timer.stop();
}

void SpeechBubble::tick()
{
    ++m_shown;
    update();
    if (m_shown >= m_breaks.size()) {
        emit typingFinished();
        return;
    }
    // A short pause after punctuation reads more like someone typing.
    const QChar last = m_text.at(m_breaks[m_shown - 1] - 1);
    int next = m_typeMs;
    if (last == QLatin1Char(','))
        next *= 4;
    else if (last == QLatin1Char('.') || last == QLatin1Char('!') || last == QLatin1Char('?'))
        next *= 5;
    m_timer.start(next);
}

void SpeechBubble::paintFramePixel(QPainter &p, int top)
{
    // Whole pixels only: no anti-aliasing, integer rects.
    p.setRenderHint(QPainter::Antialiasing, false);
    const QRect body(0, top, m_body.width(), m_body.height());
    p.fillRect(body, m_border);
    p.fillRect(body.adjusted(2, 2, -2, -2), m_fill);
    // Stepped tail: 2 px rows from the body edge to the tip, narrowing and drifting towards tipX.
    const int steps = kTail / 2;
    const int base = qRound(m_baseX), tip = qRound(m_tipX);
    for (int i = 0; i < steps; ++i) {
        const double t = steps > 1 ? double(i) / (steps - 1) : 1.0;
        const int cx = qRound(base + (tip - base) * t);
        const int half = std::max(1, qRound(6 * (1.0 - t)));
        const int y = m_down ? body.bottom() + 1 + 2 * i : body.top() - 2 - 2 * i;
        p.fillRect(QRect(cx - half - 2, y, 2 * half + 4, 2), m_border);
        if (half > 1)
            p.fillRect(QRect(cx - half, y, 2 * half, 2), m_fill);
    }
    // open the body's border where the tail joins it
    p.fillRect(QRect(base - 6, m_down ? body.bottom() - 1 : body.top(), 12, 2), m_fill);
}

void SpeechBubble::paintFrameRounded(QPainter &p, qreal top)
{
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF body(1, top + 1, m_body.width() - 2, m_body.height() - 2);
    QPainterPath shape;
    shape.addRoundedRect(body, kRadius, kRadius);

    // Tail: a curved wedge from the body edge towards the character.
    const qreal edgeY = m_down ? body.bottom() - 2 : body.top() + 2;
    const qreal tipY = m_down ? height() - 1 : 1;
    const qreal midY = (edgeY + tipY) / 2;
    QPainterPath tail;
    tail.moveTo(m_baseX - 10, edgeY);
    tail.quadTo(m_baseX - 2, midY, m_tipX, tipY);
    tail.quadTo(m_baseX + 4, midY + (m_down ? -3 : 3), m_baseX + 10, edgeY);
    tail.closeSubpath();
    shape = shape.united(tail).simplified();

    p.setPen(QPen(m_border, 2));
    p.setBrush(m_fill);
    p.drawPath(shape);
}

void SpeechBubble::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    const int top = m_down ? 0 : kTail;
    if (m_pixel)
        paintFramePixel(p, top);
    else
        paintFrameRounded(p, top);
    p.setRenderHint(QPainter::TextAntialiasing);

    if (m_shown <= 0)
        return;
    const int visibleEnd = m_breaks[std::min<qsizetype>(m_shown, m_breaks.size()) - 1];
    const QPointF origin(kPadX, top + kPadY);
    p.setPen(m_textColor);
    for (int i = 0; i < m_layout.lineCount(); ++i) {
        const QTextLine line = m_layout.lineAt(i);
        const int start = line.textStart();
        const int end = start + line.textLength();
        if (visibleEnd <= start)
            break;
        if (visibleEnd >= end) {
            line.draw(&p, origin);
            continue;
        }
        // Partially revealed line: clip at the x of the last revealed grapheme boundary.
        // (Clipping instead of drawing a substring keeps colour emoji intact and wrapping stable.)
        const qreal x = line.cursorToX(visibleEnd);
        p.save();
        p.setClipRect(QRectF(origin.x() + line.x() - 4, origin.y() + line.y(), x + 4, line.height()));
        line.draw(&p, origin);
        p.restore();
    }
}

} // namespace sakshi
