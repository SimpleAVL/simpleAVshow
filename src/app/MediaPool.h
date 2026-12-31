#pragma once
#include <QWidget>

class QComboBox;
class QLabel;
class QLineEdit;
class QToolButton;

namespace sav {
class Controller;
class MediaList;

class MediaPool : public QWidget {
    Q_OBJECT
public:
    explicit MediaPool(Controller& controller, QWidget* parent = nullptr);
    void refresh();
    void setEditingEnabled(bool enabled);
    QString currentBin() const { return bin_; }
    QString selectedAsset() const { return selectedAsset_; }
signals:
    void previewRequested(QString id);
    void playRequested(QString id);
    void placeRequested(QString id);
    void aboutToEdit();
private:
    Controller& c_;
    MediaList* list_;
    QComboBox *bins_, *sort_, *filter_;
    QToolButton *up_, *newBin_, *options_, *sortDir_;
    QLineEdit* search_;
    QLabel* empty_;
    QString bin_, selectedAsset_;
    quint64 showEpoch_ = 0;
    bool allMedia_ = false, descending_ = false;
    void refreshList(bool revealSelection = false);
    void selectionChanged();
    void openBin(const QString& id, bool allMedia = false);
    void showOptions(const QPoint& location);
    void editBin(QString id = {}, const QStringList& assets = {});
    void removeBin(QString id);
    void moveToBin(const QStringList& assets, const QString& folder, const QString& destination);
    bool eventFilter(QObject* object, QEvent* event) override;
};
}
