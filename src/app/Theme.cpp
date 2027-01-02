#include "app/Theme.h"
#include <QFormLayout>
#include <algorithm>
#include <QApplication>
#include <QBuffer>
#include <QFrame>
#include <QLabel>
#include <QListWidget>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QProxyStyle>
#include <QPushButton>
#include <QStyleFactory>
#include <QStyleOption>
#include <QStyledItemDelegate>

namespace sav::theme {
namespace {
// Fusion draws arrows and check marks that disappear on a flat dark palette; these stay crisp.
class FlatStyle : public QProxyStyle {
public:
    FlatStyle() : QProxyStyle(QStyleFactory::create("Fusion")) {}
    void drawPrimitive(PrimitiveElement element, const QStyleOption* option, QPainter* p, const QWidget* widget) const override {
        const bool enabled = option->state & State_Enabled;
        switch (element) {
        case PE_IndicatorArrowDown: case PE_IndicatorArrowUp: case PE_IndicatorArrowLeft: case PE_IndicatorArrowRight: {
            p->save(); p->setRenderHint(QPainter::Antialiasing);
            p->setPen(QPen(enabled ? secondary : muted.darker(130), 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            const QRectF r = option->rect; const QPointF c = r.center(); const double s = std::min({r.width(), r.height(), 10.}) / 2 - 1;
            QPolygonF chevron;
            if (element == PE_IndicatorArrowDown) chevron << QPointF(c.x() - s, c.y() - s / 2) << QPointF(c.x(), c.y() + s / 2) << QPointF(c.x() + s, c.y() - s / 2);
            else if (element == PE_IndicatorArrowUp) chevron << QPointF(c.x() - s, c.y() + s / 2) << QPointF(c.x(), c.y() - s / 2) << QPointF(c.x() + s, c.y() + s / 2);
            else if (element == PE_IndicatorArrowLeft) chevron << QPointF(c.x() + s / 2, c.y() - s) << QPointF(c.x() - s / 2, c.y()) << QPointF(c.x() + s / 2, c.y() + s);
            else chevron << QPointF(c.x() - s / 2, c.y() - s) << QPointF(c.x() + s / 2, c.y()) << QPointF(c.x() - s / 2, c.y() + s);
            p->drawPolyline(chevron); p->restore(); return;
        }
        case PE_IndicatorCheckBox: case PE_IndicatorItemViewItemCheck: {
            p->save(); p->setRenderHint(QPainter::Antialiasing);
            const double side = std::min(option->rect.width(), option->rect.height()) - 2;
            const QRectF box(option->rect.center().x() - side / 2 + .5, option->rect.center().y() - side / 2 + .5, side, side);
            const bool on = option->state & State_On;
            p->setPen(on ? Qt::NoPen : QPen(enabled ? QColor("#4a4c51") : hairline, 1));
            p->setBrush(on ? (enabled ? accent : accent.darker(200)) : field);
            p->drawRoundedRect(box, 3, 3);
            if (on) {
                p->setPen(QPen(background, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                p->drawPolyline(QPolygonF{box.topLeft() + QPointF(side * .24, side * .52), box.topLeft() + QPointF(side * .43, side * .7), box.topLeft() + QPointF(side * .76, side * .32)});
            } else if (option->state & State_NoChange) {
                p->setPen(QPen(accent, 1.8, Qt::SolidLine, Qt::RoundCap)); p->drawLine(QPointF(box.left() + side * .28, box.center().y()), QPointF(box.right() - side * .28, box.center().y()));
            }
            p->restore(); return;
        }
        default: QProxyStyle::drawPrimitive(element, option, p, widget);
        }
    }
    int pixelMetric(PixelMetric metric, const QStyleOption* option, const QWidget* widget) const override {
        if (metric == PM_IndicatorWidth || metric == PM_IndicatorHeight) return 16;
        if (metric == PM_SmallIconSize || metric == PM_ButtonIconSize) return 14;
        return QProxyStyle::pixelMetric(metric, option, widget);
    }
};

class TwoLineDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        p->save();
        const QRect r = option.rect;
        if (option.state & QStyle::State_Selected) { p->fillRect(r, selection); p->fillRect(QRect(r.left(), r.top(), 2, r.height()), accent); }
        else if (option.state & QStyle::State_MouseOver) p->fillRect(r, hover);
        const QStringList lines = index.data(Qt::DisplayRole).toString().split('\n');
        const QVariant foreground = index.data(Qt::ForegroundRole);
        QFont title = option.font; title.setPixelSize(12); title.setWeight(QFont::Medium);
        QFont sub = option.font; sub.setPixelSize(11);
        const QFontMetrics tm(title), sm(sub);
        int left = r.left() + 12;
        const auto icon = index.data(Qt::DecorationRole).value<QIcon>();
        if (!icon.isNull()) {
            const auto size = lines.size() == 1 ? QSize(18, 18) : option.decorationSize;
            icon.paint(p, QRect(left, r.top() + (r.height() - size.height()) / 2, size.width(), size.height()));
            left += size.width() + 10;
        }
        const int height = tm.height() + (int(lines.size()) - 1) * (sm.height() + 1);
        int y = r.top() + (r.height() - height) / 2;
        const int width = std::max(0, r.right() + 1 - left - 12);
        p->setFont(title); p->setPen(foreground.isValid() ? foreground.value<QBrush>().color() : text);
        p->drawText(QRect(left, y, width, tm.height()), Qt::AlignLeft | Qt::AlignVCenter, tm.elidedText(lines.value(0), Qt::ElideRight, width));
        y += tm.height() + 1; p->setFont(sub);
        p->setPen(foreground.isValid() ? foreground.value<QBrush>().color().darker(115) : muted);
        for (int i = 1; i < lines.size(); ++i, y += sm.height() + 1)
            p->drawText(QRect(left, y, width, sm.height()), Qt::AlignLeft | Qt::AlignVCenter, sm.elidedText(lines[i], Qt::ElideRight, width));
        p->setPen(hairline); p->drawLine(r.left() + 12, r.bottom(), r.right(), r.bottom());
        p->restore();
    }
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        QFont title = option.font; title.setPixelSize(12); QFont sub = option.font; sub.setPixelSize(11);
        const int extra = static_cast<int>(index.data(Qt::DisplayRole).toString().count('\n'));
        const int textHeight = 15 + QFontMetrics(title).height() + extra * (QFontMetrics(sub).height() + 1);
        const int iconHeight = extra ? option.decorationSize.height() : 18;
        return {200, std::max(textHeight, iconHeight + 14)};
    }
};
}

void apply(QApplication& app) {
    app.setStyle(new FlatStyle);
    QPalette palette;
    palette.setColor(QPalette::Window, background); palette.setColor(QPalette::WindowText, text);
    palette.setColor(QPalette::Base, field); palette.setColor(QPalette::AlternateBase, surface);
    palette.setColor(QPalette::Text, text); palette.setColor(QPalette::Button, field);
    palette.setColor(QPalette::ButtonText, text); palette.setColor(QPalette::Highlight, accentDim.lighter(150));
    palette.setColor(QPalette::HighlightedText, text); palette.setColor(QPalette::ToolTipBase, field);
    palette.setColor(QPalette::ToolTipText, text); palette.setColor(QPalette::PlaceholderText, muted);
    palette.setColor(QPalette::Link, accent); palette.setColor(QPalette::Mid, hairline); palette.setColor(QPalette::Dark, hairline);
    for (auto role : {QPalette::Text, QPalette::WindowText, QPalette::ButtonText}) palette.setColor(QPalette::Disabled, role, muted);
    app.setPalette(palette);
}

QString styleSheet() {
    QString sheet = R"(
      QMainWindow, QDialog { background: @bg; }
      QWidget { color: @text; font-size: 12px; }
      QWidget#pane { background: @surface; }
      QLabel[tone="muted"] { color: @muted; font-size: 11px; }
      QLabel[tone="secondary"] { color: @secondary; }
      QFrame#hairline { background: @hairline; border: none; }

      QPushButton, QToolButton { background: @field; border: none; border-radius: 5px; padding: 4px 10px; min-height: 18px; }
      QPushButton:hover, QToolButton:hover { background: @hover; }
      QPushButton:pressed, QToolButton:pressed { background: @pressed; }
      QPushButton:checked, QToolButton:checked { background: @accentDim; color: @accent; }
      QPushButton:disabled, QToolButton:disabled { color: @muted; background: @surface; }
      QPushButton[role="ghost"], QToolButton[role="ghost"] { background: transparent; color: @secondary; }
      QPushButton[role="ghost"]:hover, QToolButton[role="ghost"]:hover { background: @hover; color: @text; }
      QPushButton[role="ghost"]:checked { background: @accentDim; color: @accent; }
      QPushButton[role="ghost"]:disabled { background: transparent; color: @mutedDisabled; }
      QPushButton[role="primary"] { background: @accent; color: #0d1217; font-weight: 600; }
      QPushButton[role="primary"]:hover { background: @accentHover; }
      QPushButton[role="primary"]:disabled { background: @field; color: @muted; }
      QPushButton[role="danger"] { background: @dangerDim; color: @danger; font-weight: 600; }
      QPushButton[role="danger"]:hover { background: @dangerHover; }
      QPushButton[role="locked"], QPushButton[role="locked"]:checked { background: @warningDim; color: @warning; font-weight: 600; }

      QLineEdit, QSpinBox, QDoubleSpinBox, QTextEdit, QPlainTextEdit, QComboBox {
        background: @field; border: 1px solid @field; border-radius: 4px; padding: 3px 6px;
        selection-background-color: @selectionStrong; }
      QLineEdit, QSpinBox, QDoubleSpinBox, QComboBox { min-height: 18px; }
      QTextEdit, QPlainTextEdit { padding: 4px; }
      QSpinBox, QDoubleSpinBox { max-height: 26px; }
      QLineEdit:hover, QSpinBox:hover, QDoubleSpinBox:hover, QTextEdit:hover, QPlainTextEdit:hover, QComboBox:hover { border-color: @pressed; }
      QLineEdit:focus, QSpinBox:focus, QDoubleSpinBox:focus, QTextEdit:focus, QPlainTextEdit:focus, QComboBox:focus { border-color: @accent; }
      QLineEdit:disabled, QSpinBox:disabled, QDoubleSpinBox:disabled, QComboBox:disabled { color: @muted; background: @surface; border-color: @surface; }
      QComboBox::drop-down { border: none; width: 20px; }
      QComboBox::down-arrow { image: url(:/ui/chevron-down.png); width: 10px; height: 10px; }
      QComboBox::down-arrow:disabled { image: url(:/ui/chevron-down-disabled.png); }
      QComboBox QAbstractItemView { background: @field; border: 1px solid @hairline; selection-background-color: @selectionStrong; outline: none; }

      QListWidget, QTableWidget, QTreeView, QListView { background: transparent; border: none; outline: none; }
      QListWidget::item { padding: 6px 10px; border-bottom: 1px solid @hairline; }
      QListWidget::item:hover { background: @hover; }
      QListWidget::item:selected { background: @selection; color: @text; }
      QTableWidget { gridline-color: @hairline; }
      QTableWidget::item:selected { background: @selection; color: @text; }
      QHeaderView { background: transparent; }
      QHeaderView::section { background: transparent; color: @muted; border: none; border-bottom: 1px solid @hairline; padding: 4px 6px; font-size: 11px; }
      QTableCornerButton::section { background: transparent; border: none; }

      QGroupBox { border: none; border-top: 1px solid @hairline; margin-top: 22px; padding-top: 6px; }
      QGroupBox::title { subcontrol-origin: margin; subcontrol-position: top left; left: 0; padding: 0 0 4px 0; color: @muted; font-size: 11px; font-weight: 600; }

      QScrollArea { border: none; background: transparent; }
      QScrollArea > QWidget > QWidget { background: transparent; }
      QTabWidget::pane { border: none; border-top: 1px solid @hairline; top: -1px; }
      QTabBar { qproperty-drawBase: 0; }
      QTabBar::tab { background: transparent; color: @secondary; padding: 7px 2px 6px 2px; margin-right: 14px; border: none; border-bottom: 2px solid transparent; }
      QTabBar::tab:hover { color: @text; }
      QTabBar::tab:selected { color: @text; border-bottom: 2px solid @accent; }
      QSplitter::handle { background: @hairline; }
      QSplitter::handle:horizontal { width: 1px; }
      QSplitter::handle:vertical { height: 1px; }
      QSplitter::handle:hover { background: @accent; }

      QMenuBar { background: @bg; border-bottom: 1px solid @hairline; padding: 2px; }
      QMenuBar::item { background: transparent; padding: 4px 9px; border-radius: 4px; }
      QMenuBar::item:selected { background: @hover; }
      QMenu { background: @field; border: 1px solid @hairline; padding: 4px; }
      QMenu::item { padding: 5px 22px 5px 12px; border-radius: 4px; }
      QMenu::item:selected { background: @selectionStrong; }
      QMenu::item:disabled { color: @muted; }
      QMenu::separator { height: 1px; background: @hairline; margin: 4px 6px; }
      QStatusBar { background: @bg; color: @muted; border-top: 1px solid @hairline; font-size: 11px; }
      QStatusBar::item { border: none; }
      QToolTip { background: @field; color: @text; border: 1px solid @hairline; padding: 4px 6px; }

      QScrollBar:horizontal { height: 8px; background: transparent; margin: 0; }
      QScrollBar:vertical { width: 8px; background: transparent; margin: 0; }
      QScrollBar::handle { background: @pressed; border-radius: 4px; min-width: 24px; min-height: 24px; }
      QScrollBar::handle:hover { background: #3c3e43; }
      QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
      QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }

      QSlider::groove:horizontal { height: 3px; background: @pressed; border-radius: 1px; }
      QSlider::sub-page:horizontal { background: @secondary; border-radius: 1px; }
      QSlider::handle:horizontal { width: 12px; height: 12px; margin: -5px 0; border-radius: 6px; background: @text; }
      QCheckBox { spacing: 8px; }
      QProgressBar { background: @field; border: none; border-radius: 3px; text-align: center; }
      QProgressBar::chunk { background: @accent; border-radius: 3px; }
      QDialogButtonBox QPushButton { min-width: 72px; }
    )";
    const std::pair<const char*, QColor> tokens[] = {
        {"@selectionStrong", accentDim.lighter(140)}, {"@mutedDisabled", muted.darker(140)},
        {"@accentHover", accent.lighter(110)}, {"@accentDim", accentDim}, {"@accent", accent},
        {"@dangerHover", dangerDim.lighter(130)}, {"@dangerDim", dangerDim}, {"@danger", danger},
        {"@warningDim", QColor("#3a2c12")}, {"@warning", warning},
        {"@surface", surface}, {"@selection", selection}, {"@secondary", secondary}, {"@muted", muted},
        {"@hairline", hairline}, {"@pressed", pressed}, {"@hover", hover}, {"@field", field}, {"@text", text}, {"@bg", background}};
    for (const auto& [name, color] : tokens) sheet.replace(name, css(color));
    return sheet;
}

QIcon icon(Icon kind, const QColor& color, int size) {
    QPixmap pixmap(size * 2, size * 2); pixmap.setDevicePixelRatio(2); pixmap.fill(Qt::transparent);
    QPainter p(&pixmap); p.setRenderHint(QPainter::Antialiasing); p.scale(size / 16., size / 16.);
    const QPen stroke(color, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(stroke); p.setBrush(Qt::NoBrush);
    switch (kind) {
    case Icon::Play: p.setPen(Qt::NoPen); p.setBrush(color); p.drawPolygon(QPolygonF{QPointF(4.5, 2.5), QPointF(13.5, 8), QPointF(4.5, 13.5)}); break;
    case Icon::Pause: p.setPen(Qt::NoPen); p.setBrush(color); p.drawRoundedRect(QRectF(3.5, 2.5, 3.2, 11), 1, 1); p.drawRoundedRect(QRectF(9.3, 2.5, 3.2, 11), 1, 1); break;
    case Icon::Stop: p.setPen(Qt::NoPen); p.setBrush(color); p.drawRoundedRect(QRectF(3, 3, 10, 10), 1.5, 1.5); break;
    case Icon::Plus: p.drawLine(QPointF(8, 3), QPointF(8, 13)); p.drawLine(QPointF(3, 8), QPointF(13, 8)); break;
    case Icon::Minus: p.drawLine(QPointF(3, 8), QPointF(13, 8)); break;
    case Icon::Display: p.drawRoundedRect(QRectF(1.75, 2.75, 12.5, 8.5), 1.5, 1.5); p.drawLine(QPointF(8, 11.25), QPointF(8, 13.5)); p.drawLine(QPointF(5, 13.5), QPointF(11, 13.5)); break;
    case Icon::Lock: p.drawArc(QRectF(5, 2.5, 6, 8), 0, 180 * 16); p.drawLine(QPointF(5, 6.5), QPointF(5, 7.5)); p.drawLine(QPointF(11, 6.5), QPointF(11, 7.5));
        p.setPen(Qt::NoPen); p.setBrush(color); p.drawRoundedRect(QRectF(3, 7.25, 10, 7), 1.5, 1.5); break;
    case Icon::Chat: { QPainterPath path; path.addRoundedRect(QRectF(1.75, 2.25, 12.5, 9), 2.5, 2.5); p.drawPath(path);
        p.setBrush(color); p.setPen(Qt::NoPen); p.drawPolygon(QPolygonF{QPointF(4.5, 10.5), QPointF(4.5, 14.5), QPointF(8.5, 10.5)}); break; }
    case Icon::Close: p.drawLine(QPointF(4, 4), QPointF(12, 12)); p.drawLine(QPointF(12, 4), QPointF(4, 12)); break;
    case Icon::Folder: case Icon::NewFolder: {
        QPainterPath path; path.moveTo(1.75, 4); path.lineTo(1.75, 13); path.lineTo(14.25, 13); path.lineTo(14.25, 5.5); path.lineTo(7.5, 5.5);
        path.lineTo(6, 3.25); path.lineTo(2.5, 3.25); path.closeSubpath(); p.drawPath(path);
        if (kind == Icon::NewFolder) { p.drawLine(8, 7, 8, 11); p.drawLine(6, 9, 10, 9); }
        break;
    }
    case Icon::Up: p.drawLine(8, 3, 8, 13); p.drawPolyline(QPolygonF{{3, 8}, {8, 3}, {13, 8}}); break;
    case Icon::ChevronDown: p.drawPolyline(QPolygonF{QPointF(4.5, 6.5), QPointF(8, 10), QPointF(11.5, 6.5)}); break;
    case Icon::Fit: p.drawLine(QPointF(2, 3.5), QPointF(2, 12.5)); p.drawLine(QPointF(14, 3.5), QPointF(14, 12.5)); p.drawLine(QPointF(4.5, 8), QPointF(11.5, 8));
        p.drawPolyline(QPolygonF{QPointF(6.5, 6), QPointF(4.5, 8), QPointF(6.5, 10)}); p.drawPolyline(QPolygonF{QPointF(9.5, 6), QPointF(11.5, 8), QPointF(9.5, 10)}); break;
    }
    p.end();
    QIcon result(pixmap);
    if (kind != Icon::Play && kind != Icon::Pause && kind != Icon::Stop) {
        // Disabled icons dim with their label.
        QPixmap disabled(pixmap.size()); disabled.setDevicePixelRatio(2); disabled.fill(Qt::transparent);
        QPainter d(&disabled); d.setOpacity(.35); d.drawPixmap(0, 0, pixmap); d.end();
        result.addPixmap(disabled, QIcon::Disabled);
    }
    return result;
}

void paintCue(QPainter& p, const QRectF& rect, bool hold, bool sends, const QColor& color) {
    p.save(); p.setRenderHint(QPainter::Antialiasing);
    p.translate(rect.topLeft()); p.scale(rect.width() / 14., rect.height() / 14.);
    QPainterPath outline, glyph;
    outline.addRoundedRect(QRectF(1, 1, 12, 12), 2, 2);
    if (hold) { glyph.addRect(QRectF(4.25, 4, 2, 6)); glyph.addRect(QRectF(7.75, 4, 2, 6)); }
    else glyph.addPolygon(QPolygonF{QPointF(4.75, 3.75), QPointF(10.25, 7), QPointF(4.75, 10.25), QPointF(4.75, 3.75)});
    if (sends) p.fillPath(outline.subtracted(glyph), color);
    else {
        p.fillPath(glyph, color);
        p.setBrush(Qt::NoBrush); p.setPen(QPen(color, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin)); p.drawPath(outline);
    }
    p.restore();
}

static QPixmap cuePixmap(bool hold, bool sends) {
    QPixmap pixmap(32, 32); pixmap.setDevicePixelRatio(2); pixmap.fill(Qt::transparent);
    QPainter p(&pixmap); paintCue(p, QRectF(1, 1, 14, 14), hold, sends, cueColor(hold)); p.end();
    return pixmap;
}
QIcon cueIcon(bool hold, bool sends) { return QIcon(cuePixmap(hold, sends)); }

QString cueImage(bool hold, bool sends) {
    static QString cached[2][2];
    auto& image = cached[hold][sends];
    if (image.isEmpty()) {
        QByteArray png; QBuffer buffer(&png); buffer.open(QIODevice::WriteOnly); cuePixmap(hold, sends).save(&buffer, "PNG");
        image = "<img src='data:image/png;base64," + QString::fromLatin1(png.toBase64()) + "' width='16' height='16' style='vertical-align: middle;'>";
    }
    return image;
}

QIcon dot(const QColor& color) {
    QPixmap pixmap(32, 32); pixmap.setDevicePixelRatio(2); pixmap.fill(Qt::transparent);
    QPainter p(&pixmap); p.setRenderHint(QPainter::Antialiasing); p.setPen(Qt::NoPen);
    QColor glow = color; glow.setAlpha(60); p.setBrush(glow); p.drawEllipse(QPointF(8, 8), 5.5, 5.5);
    p.setBrush(color); p.drawEllipse(QPointF(8, 8), 3.5, 3.5); p.end();
    return QIcon(pixmap);
}

QWidget* hairlineWidget(bool vertical) {
    auto* line = new QFrame; line->setObjectName("hairline");
    if (vertical) line->setFixedWidth(1); else line->setFixedHeight(1);
    return line;
}

QPushButton* button(const QString& text, const char* objectName, const char* role) {
    auto* result = new QPushButton(text); result->setCursor(Qt::PointingHandCursor); result->setFocusPolicy(Qt::TabFocus);
    if (objectName) result->setObjectName(objectName);
    if (role) setRole(result, role);
    return result;
}
QFormLayout* compactForm(QWidget* parent) {
    auto* form = new QFormLayout(parent); form->setContentsMargins(0, 0, 0, 0);
    form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter); form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form->setHorizontalSpacing(10); form->setVerticalSpacing(6);
    return form;
}
void addRow(QFormLayout* form, const QString& label, QWidget* field) {
    auto* text = new QLabel(label); text->setBuddy(field); text->setProperty("tone", "secondary");
    text->setMinimumWidth(64); text->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    form->addRow(text, field);
}
QLabel* note(const QString& text) {
    auto* label = new QLabel(text); label->setWordWrap(true); label->setProperty("tone", "muted");
    return label;
}
void setRole(QPushButton* button, const char* role) {
    if (button->property("role").toString() == role) return;
    button->setProperty("role", role);
    // Re-polish so the stylesheet picks up the new variant immediately.
    button->style()->unpolish(button); button->style()->polish(button); button->update();
}

void useTwoLineRows(QListWidget* list) {
    list->setItemDelegate(new TwoLineDelegate(list)); list->setMouseTracking(true);
    list->viewport()->setAttribute(Qt::WA_Hover);
}
}
