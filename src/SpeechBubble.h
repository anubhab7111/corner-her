// Rounded speech bubble with a tail and a typewriter effect.
//
// The full text is laid out once (QTextLayout) to size the bubble, then revealed by clipping,
// so words never jump between lines while typing. The reveal advances one *grapheme cluster*
// at a time (QTextBoundaryFinder), so emoji such as 🫡 / 🥲 or ZWJ sequences never appear half-drawn.
#pragma once

#include <QColor>
#include <QFont>
#include <QTextLayout>
#include <QTimer>
#include <QVector>
#include <QWidget>

class QPainter;

namespace sakshi {

class SpeechBubble : public QWidget
{
    Q_OBJECT
public:
    explicit SpeechBubble(QWidget *parent = nullptr);

    void setStyle(const QFont &font, const QColor &fill, const QColor &border, const QColor &text, int maxWidth, int typeMs);
    QSize prepare(const QString &text); // lays out `text`; returns the bubble size incl. tail
    void setTail(bool pointsDown, qreal baseX, qreal tipX);
    // Pixel style (default): square corners, 2 px border, stepped tail - matches the pixel-art sprite.
    // Otherwise the rounded, anti-aliased bubble.
    void setPixelStyle(bool on) { m_pixel = on; }
    void startTyping();
    void stop();
    int graphemeCount() const { return int(m_breaks.size()); }

    static constexpr int kTail = 14;
    static constexpr int kRadius = 16;

signals:
    void typingFinished();

protected:
    void paintEvent(QPaintEvent *) override;

private:
    void tick();
    void paintFrameRounded(QPainter &p, qreal top);
    void paintFramePixel(QPainter &p, int top);

    QFont m_font;
    QColor m_fill, m_border, m_textColor;
    int m_maxWidth = 300, m_typeMs = 35;
    QString m_text;
    QTextLayout m_layout;
    QVector<int> m_breaks; // string index after each grapheme
    int m_shown = 0;       // graphemes revealed
    QSize m_body;
    bool m_down = true;
    bool m_pixel = true;
    qreal m_baseX = 0, m_tipX = 0;
    QTimer m_timer;
};

} // namespace sakshi
