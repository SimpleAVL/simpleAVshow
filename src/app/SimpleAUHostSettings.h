#pragma once
#include "app/SimpleAUHost.h"
#include <QGroupBox>

class QCheckBox;
class QLabel;
class QLineEdit;
class QNetworkAccessManager;
class QNetworkReply;
class QPushButton;

namespace sav {
class Controller;

// The Outputs panel can check an uncommitted connection without firing a cue.
class SimpleAUHostSettings : public QGroupBox {
public:
    explicit SimpleAUHostSettings(Controller& controller, QWidget* parent = nullptr);
    ~SimpleAUHostSettings() override;
protected:
    void changeEvent(QEvent* event) override;
private:
    Controller& controller_;
    QLineEdit *url_, *token_;
    QCheckBox* remember_;
    QLabel* feedback_;
    QPushButton *test_, *apply_;
    QNetworkAccessManager* network_;
    QNetworkReply* checking_ = nullptr;
    QString tokenOrigin_;
    tune::Connection input() const;
    void updateFields();
    void check();
    void cancelCheck();
    void feedback(const QString& text, const QColor& color);
};
}
