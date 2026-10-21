#pragma once

#include <QQuickPaintedItem>

namespace zinc::ui {

// A small strip per misspelled word fragment; no document-sized texture.
class SpellingUnderline : public QQuickPaintedItem {
    Q_OBJECT
    Q_PROPERTY(QColor color READ color WRITE setColor NOTIFY colorChanged)
public:
    explicit SpellingUnderline(QQuickItem* parent = nullptr);
    QColor color() const { return m_color; }
    void setColor(const QColor& color);
    void paint(QPainter* painter) override;
signals:
    void colorChanged();
private:
    QColor m_color;
};

} // namespace zinc::ui
