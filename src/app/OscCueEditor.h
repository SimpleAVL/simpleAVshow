#pragma once
#include "app/Osc.h"
#include <QGroupBox>

class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;

namespace sav {
class Controller;
QGroupBox* grandMA3Settings(Controller& controller);

class OscCueEditor : public QGroupBox {
    Q_OBJECT
public:
    explicit OscCueEditor(Controller& controller, QWidget* parent = nullptr);
    void setAction(const std::string& markerId, const OscAction& action);
    OscAction action() const;
    QString error() const;
signals:
    void edited();
    void editingFinished();
    void testRequested();
    void consoleSettingsRequested();
private:
    QFormLayout* form_;
    QComboBox* type_;
    QLineEdit *host_, *address_, *arguments_, *cue_;
    QSpinBox *port_, *sequence_;
    QLabel *help_, *preview_;
    QPushButton *settings_, *test_;
    const Controller& controller_;
    OscAction stored_;
    std::string markerId_;
    bool loading_ = false, hasGrandMA3Draft_ = false;
    void suggestGrandMA3();
    void updateFields();
    void updatePreview();
};
}
