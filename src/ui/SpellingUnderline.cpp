#include "ui/SpellingUnderline.hpp"

#include <QPainter>
#include <QPainterPath>

namespace zinc::ui {

SpellingUnderline::SpellingUnderline(QQuickItem* parent) : QQuickPaintedItem(parent) {
    setAntialiasing(true);
    setHeight(4);
}

void SpellingUnderline::setColor(const QColor& color) {
    if (m_color == color) return;
    m_color = color;
    emit colorChanged();
    update();
}

void SpellingUnderline::paint(QPainter* painter) {
    QPainterPath wave;
    wave.moveTo(0, 1);
    for (int x = 2; x < width() + 2; x += 2)
        wave.lineTo(x, (x / 2) % 2 ? 3 : 1);
    painter->setPen(QPen(m_color, 1));
    painter->drawPath(wave);
}

} // namespace zinc::ui
