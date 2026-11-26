// Procedural placeholder character, drawn with QPainter until real art exists.
#pragma once

#include <QPixmap>
#include <QRectF>
#include <QString>

class QPainter;

namespace sakshi {

// Draws the figure for `mood` at animation time `t` (seconds) fitted into `box`
// (uniformly scaled, bottom-centred). Unknown moods are drawn as "idle".
// "wave" is the greeting pose used at the start of every appearance.
void paintPlaceholder(QPainter &p, const QRectF &box, const QString &mood, double t);

// Head-and-shoulders icon for the tray.
QPixmap placeholderIcon(int size);

} // namespace sakshi
