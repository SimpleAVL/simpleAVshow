#pragma once
#include "app/Theme.h"
#include <QDoubleSpinBox>
#include <QLayout>
#include <QPushButton>
#include <QSpinBox>

// Fields and buttons the editor window, its inspector and its dialogs build their forms from.
namespace sav {
inline QDoubleSpinBox* realSpin(double min, double max, double step, QWidget* parent = nullptr) {
    auto* box = new QDoubleSpinBox(parent); box->setRange(min, max); box->setDecimals(3); box->setSingleStep(step); box->setKeyboardTracking(false); return box;
}
inline QSpinBox* intSpin(int min, int max) { auto* box = new QSpinBox; box->setRange(min, max); box->setKeyboardTracking(false); return box; }
inline QPushButton* button(const QString& text, QLayout* layout = nullptr, const char* name = nullptr, const char* role = nullptr) {
    auto* result = theme::button(text, name, role);
    if (layout) layout->addWidget(result);
    return result;
}
}
