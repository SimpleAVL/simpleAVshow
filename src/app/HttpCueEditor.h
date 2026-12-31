#pragma once
#include "core/Model.h"
#include <QWidget>

class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;

namespace sav {
QString httpSummary(const std::vector<HttpRequest>& requests);

class HttpCueEditor : public QWidget {
    Q_OBJECT
public:
    explicit HttpCueEditor(QWidget* parent = nullptr);
    void setSimpleAUHost(const QString& url, const QString& error);
    void setRequests(const std::string& markerId, const std::vector<HttpRequest>& requests);
    std::vector<HttpRequest> requests() const;
    QString error() const;
signals:
    void edited();
    void editingFinished();
    void testRequested();
    void hostSettingsRequested();
protected:
    bool eventFilter(QObject* object, QEvent* event) override;
private:
    QFormLayout* form_;
    QComboBox *step_, *type_, *method_, *preset_, *root_, *scale_, *letter_, *accidental_;
    QLineEdit* url_;
    QPlainTextEdit* body_;
    QLabel* hint_;
    QPushButton *add_, *host_, *test_;
    QString hostUrl_, hostError_;
    // One editable action per step. "Set key now" expands to two ordered POSTs.
    struct Step { HttpRequest request; bool apply = false, custom = false; };
    std::vector<Step> steps_;
    std::vector<HttpRequest> stored_;
    std::string markerId_;
    bool loading_ = false;
    QString stepLabel(int index) const;
    void showStep(int index);
    void updateFields();
    void updatePreview();
    void readStep();
    void finish();
};
}
