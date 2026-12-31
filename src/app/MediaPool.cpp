#include "app/MediaPool.h"
#include "app/Controller.h"
#include "app/MediaImages.h"
#include "app/Theme.h"
#include <QCache>
#include <QCollator>
#include <QComboBox>
#include <QDrag>
#include <QDropEvent>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtConcurrent>

namespace sav {
namespace {
constexpr int binRole = Qt::UserRole + 1;
constexpr auto assetMime = "application/x-simpleavshow-asset";

QIcon posterIcon(const QImage& image, bool offline = false) {
    QPixmap pixmap(128, 72);
    pixmap.setDevicePixelRatio(2);
    pixmap.fill(Qt::transparent);
    QPainter p(&pixmap);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(offline ? theme::dangerDim : theme::background);
    QPainterPath frame;
    frame.addRoundedRect(QRectF(0, 0, 64, 36), 4, 4);
    p.fillPath(frame, p.brush());
    if (!image.isNull()) {
        p.setClipPath(frame);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        const auto size = image.size().scaled(64, 36, Qt::KeepAspectRatio);
        p.drawImage(QRect((64 - size.width()) / 2, (36 - size.height()) / 2, size.width(), size.height()), image);
    } else {
        p.setPen(QPen(offline ? theme::warning : theme::muted, 1.4, Qt::SolidLine, Qt::RoundCap));
        p.drawRoundedRect(QRectF(23, 12, 18, 12), 2, 2);
        if (offline) p.drawLine(23, 26, 41, 10);
        else p.drawPolyline(QPolygonF{{24, 22}, {29, 17}, {33, 21}, {36, 18}, {40, 22}});
    }
    p.end();
    return QIcon(pixmap);
}

struct Thumbnail {
    QString path;
    qint64 stillKey;
    std::weak_ptr<const AudioData> audio;
    QIcon icon;
    bool matches(const MediaAsset& a) const {
        return !a.offline && path == a.path && stillKey == a.still.cacheKey() && audio.lock() == a.audio;
    }
};
}

class MediaList : public QListWidget {
public:
    explicit MediaList(Controller& controller) : c_(controller) {
        setObjectName("mediaLibrary");
        setSelectionMode(ExtendedSelection);
        setDragDropMode(DragDrop);
        setDefaultDropAction(Qt::CopyAction);
        setIconSize({64, 36});
        setVerticalScrollMode(ScrollPerPixel);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        theme::useTwoLineRows(this);
    }
    ~MediaList() override { cancelThumbnail(); }
    void cancelThumbnail() { if (pending_) pending_->store(true); }
    void resetThumbnails() { cancelThumbnail(); thumbnails_.clear(); }
    std::function<void(const QStringList&, const QString&)> dropAssets;

    // Only painted rows request a thumbnail. Limit both the cache and concurrent file access.
    QIcon thumbnail(const QString& id) {
        const auto it = c_.project.assets.constFind(id);
        if (it == c_.project.assets.cend() || it->offline) return offline_;
        if (auto* cached = thumbnails_.object(id); cached && cached->matches(*it)) return cached->icon;
        if (!pending_ && c_.canEdit(false)) {
            pending_ = std::make_shared<std::atomic_bool>(false);
            auto* watcher = new QFutureWatcher<QImage>(this);
            connect(watcher, &QFutureWatcher<QImage>::finished, this,
                    [this, watcher, id, key = Thumbnail{it->path, it->still.cacheKey(), it->audio, {}}]() mutable {
                if (!pending_->load()) {
                    key.icon = posterIcon(watcher->result());
                    thumbnails_.insert(id, new Thumbnail(std::move(key)));
                }
                pending_.reset();
                watcher->deleteLater();
                viewport()->update(); // The next still-visible uncached row can now start.
            });
            watcher->setFuture(QtConcurrent::run([asset = *it, cancelled = pending_, directory = c_.project.packageDirectory] {
                return mediaThumbnail(asset, [cancelled] { return cancelled->load(); });
            }));
        }
        return placeholder_;
    }
protected:
    void startDrag(Qt::DropActions) override {
        if (!c_.canEdit(false)) return;
        dragging_.clear();
        for (auto* item : selectedItems()) {
            const auto id = item->data(Qt::UserRole).toString();
            if (id.isEmpty()) return;
            dragging_ << id;
        }
        if (dragging_.isEmpty()) return;
        dragRevision_ = c_.projectRevision();
        auto* data = new QMimeData;
        // The timeline accepts exactly one asset. Multiple items can move between bins together.
        if (dragging_.size() == 1) data->setData(assetMime, dragging_.front().toUtf8());
        else data->setData("application/x-simpleavshow-media-selection", QByteArray::number(dragging_.size()));
        auto* drag = new QDrag(this); drag->setMimeData(data);
        if (auto* item = currentItem()) drag->setPixmap(item->icon().pixmap(iconSize()));
        drag->exec(Qt::CopyAction | Qt::MoveAction, Qt::CopyAction);
        dragging_.clear();
    }
    void dragEnterEvent(QDragEnterEvent* event) override {
        if (event->source() == this && !dragging_.isEmpty()) event->acceptProposedAction();
        else event->ignore(); // Local files are handled by MainWindow.
    }
    void dragMoveEvent(QDragMoveEvent* event) override {
        const auto* target = dropTarget(event);
        const int row = target ? this->row(target) : -1;
        if (row != highlighted_) { highlighted_ = row; viewport()->update(); }
        if (target) { event->setDropAction(Qt::MoveAction); event->accept(); }
        else event->ignore();
    }
    void dragLeaveEvent(QDragLeaveEvent* event) override {
        highlighted_ = -1; viewport()->update(); event->accept();
    }
    void dropEvent(QDropEvent* event) override {
        highlighted_ = -1; viewport()->update();
        const auto* target = dropTarget(event);
        if (!target) { event->ignore(); return; }
        const QString destination = target->data(binRole).toString();
        event->setDropAction(Qt::MoveAction); event->accept();
        dropAssets(dragging_, destination);
    }
    void paintEvent(QPaintEvent* event) override {
        QListWidget::paintEvent(event);
        if (auto* target = item(highlighted_)) {
            QPainter p(viewport()); p.setPen(theme::accent);
            p.drawRect(visualItemRect(target).adjusted(1, 1, -2, -2));
        }
    }
private:
    const QListWidgetItem* dropTarget(QDropEvent* event) const {
        if (event->source() != this || dragRevision_ != c_.projectRevision() || !c_.canEdit(false)) return nullptr;
        auto* item = itemAt(event->position().toPoint());
        return item && item->data(binRole).isValid() ? item : nullptr;
    }
    Controller& c_;
    QCache<QString, Thumbnail> thumbnails_{192};
    QIcon placeholder_ = posterIcon({}), offline_ = posterIcon({}, true);
    std::shared_ptr<std::atomic_bool> pending_;
    QStringList dragging_;
    quint64 dragRevision_ = 0;
    int highlighted_ = -1;
};

namespace {
class MediaItem : public QListWidgetItem {
public:
    MediaItem(const QString& label, const QString& id, MediaList* list) : QListWidgetItem(label), list_(list) {
        setData(Qt::UserRole, id);
        list->addItem(this);
    }
    QVariant data(int role) const override {
        if (role == Qt::DecorationRole) return list_->thumbnail(QListWidgetItem::data(Qt::UserRole).toString());
        return QListWidgetItem::data(role);
    }
private:
    MediaList* list_;
};

QToolButton* tool(const QString& name, const QString& label, QHBoxLayout* row) {
    auto* button = new QToolButton;
    button->setObjectName(name); button->setAccessibleName(label); button->setToolTip(label);
    button->setCursor(Qt::PointingHandCursor); button->setFocusPolicy(Qt::TabFocus);
    button->setFixedWidth(26); button->setProperty("role", "ghost"); button->setStyleSheet("padding: 4px 0;");
    row->addWidget(button);
    return button;
}

QCollator mediaCollator() {
    QCollator collator;
    // Qt ignores numeric mode and case folding in the C locale, which minimal Linux setups use.
    if (collator.locale().language() == QLocale::C) collator.setLocale(QLocale(QLocale::English));
    collator.setNumericMode(true);
    collator.setCaseSensitivity(Qt::CaseInsensitive);
    return collator;
}
}

MediaPool::MediaPool(Controller& controller, QWidget* parent) : QWidget(parent), c_(controller) {
    auto* mediaLayout = new QVBoxLayout(this);
    mediaLayout->setContentsMargins(0, 8, 0, 0); mediaLayout->setSpacing(6);
    search_ = new QLineEdit; search_->setObjectName("mediaSearch");
    search_->setPlaceholderText("Filter media…"); search_->setClearButtonEnabled(true); search_->setAccessibleName("Filter media");
    auto* mediaTools = new QVBoxLayout; mediaTools->setContentsMargins(12, 0, 12, 0); mediaTools->setSpacing(6); mediaLayout->addLayout(mediaTools);
    mediaTools->addWidget(search_);
    auto* mediaControls = new QHBoxLayout; mediaControls->setContentsMargins(0, 0, 0, 0); mediaControls->setSpacing(4);
    sort_ = new QComboBox; sort_->setObjectName("mediaSort");
    sort_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    sort_->setMinimumContentsLength(6);
    sort_->setToolTip("Sort media library"); sort_->setAccessibleName("Sort media library");
    sort_->addItem("Name", "name");
    sort_->addItem("Type", "type");
    sort_->addItem("Duration", "duration");
    sort_->addItem("Timeline", "timeline");
    sort_->addItem("Usage", "usage");
    sortDir_ = new QToolButton; sortDir_->setObjectName("mediaSortDir");
    sortDir_->setCursor(Qt::PointingHandCursor); sortDir_->setFocusPolicy(Qt::TabFocus);
    sortDir_->setFixedWidth(26); sortDir_->setProperty("role", "ghost");
    sortDir_->setStyleSheet("padding: 4px 0;");
    filter_ = new QComboBox; filter_->setObjectName("mediaFilter");
    filter_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    filter_->setMinimumContentsLength(5);
    filter_->setToolTip("Filter media by type or status"); filter_->setAccessibleName("Filter media by type or status");
    filter_->addItem("All", "all");
    filter_->addItem("Audio", "audio");
    filter_->addItem("Video", "video");
    filter_->addItem("Image", "image");
    filter_->addItem("Used", "used");
    filter_->addItem("Unused", "unused");
    filter_->addItem("Offline", "offline");
    mediaControls->addWidget(sort_, 1);
    mediaControls->addWidget(sortDir_);
    mediaControls->addWidget(filter_, 1);
    mediaTools->addLayout(mediaControls);
    auto* nav = new QHBoxLayout; nav->setSpacing(3);
    mediaTools->addLayout(nav);
    up_ = tool("mediaBinUp", "Go up one bin", nav);
    up_->setIcon(theme::icon(theme::Icon::Up));
    bins_ = new QComboBox; bins_->setObjectName("mediaBin"); bins_->setAccessibleName("Current media bin");
    bins_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    bins_->setMinimumContentsLength(6);
    nav->addWidget(bins_, 1);
    newBin_ = tool("newMediaBin", "New bin…", nav);
    newBin_->setIcon(theme::icon(theme::Icon::NewFolder));
    options_ = tool("mediaBinOptions", "Move media or manage bins", nav);
    options_->setText("•••");
    list_ = new MediaList(c_);
    list_->setToolTip("Select to preview. Drop on a bin to organize, drag to a track or double-click to place at the playhead.");
    mediaLayout->addWidget(list_, 1);
    empty_ = new QLabel; empty_->setObjectName("mediaEmpty");
    empty_->setAlignment(Qt::AlignCenter); empty_->setProperty("tone", "muted");
    mediaLayout->addWidget(empty_, 1);
    search_->installEventFilter(this); list_->installEventFilter(this);
    const QString savedSort = QSettings().value("media/sort", "name").toString();
    if (const int idx = sort_->findData(savedSort); idx >= 0) sort_->setCurrentIndex(idx);
    descending_ = QSettings().value("media/sortDescending", false).toBool();
    auto updateSortDirButton = [this] {
        sortDir_->setText(descending_ ? "↓" : "↑");
        sortDir_->setToolTip(descending_ ? "Descending order — click for ascending" : "Ascending order — click for descending");
        sortDir_->setAccessibleName(descending_ ? "Descending order" : "Ascending order");
    };
    updateSortDirButton();
    connect(search_, &QLineEdit::textChanged, this, [this] { refreshList(); });
    connect(sort_, &QComboBox::currentIndexChanged, this, [this] {
        QSettings().setValue("media/sort", sort_->currentData().toString());
        refreshList(true);
    });
    connect(sortDir_, &QToolButton::clicked, this, [this, updateSortDirButton] {
        descending_ = !descending_;
        QSettings().setValue("media/sortDescending", descending_);
        updateSortDirButton();
        refreshList(true);
    });
    connect(filter_, &QComboBox::currentIndexChanged, this, [this] { refreshList(); });
    connect(bins_, &QComboBox::currentIndexChanged, this, [this](int index) {
        openBin(bins_->itemData(index).toString(), index == 1);
    });
    connect(up_, &QToolButton::clicked, this, [this] { openBin(c_.project.bins.value(bin_).parentId); });
    connect(newBin_, &QToolButton::clicked, this, [this] { editBin(); });
    connect(options_, &QToolButton::clicked, this, [this] {
        showOptions(options_->mapToGlobal(QPoint(0, options_->height())));
    });
    list_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(list_, &QListWidget::customContextMenuRequested, this, [this](const QPoint& point) {
        showOptions(list_->viewport()->mapToGlobal(point));
    });
    list_->dropAssets = [this](const QStringList& assets, const QString& destination) {
        moveToBin(assets, {}, destination);
    };
    connect(list_, &QListWidget::itemSelectionChanged, this, &MediaPool::selectionChanged);
    // Clicking an already selected row returns to its source after working on the timeline.
    connect(list_, &QListWidget::itemClicked, this, [this] { emit previewRequested(selectedAsset()); });
    connect(list_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* item) {
        const auto folder = item->data(binRole);
        if (folder.isValid()) openBin(folder.toString());
        else if (const auto id = item->data(Qt::UserRole).toString(); !id.isEmpty()) emit placeRequested(id);
    });
}

void MediaPool::selectionChanged() {
    const auto selection = list_->selectedItems();
    const auto id = selection.size() == 1 ? selection.front()->data(Qt::UserRole).toString() : QString();
    if (selectedAsset_ == id) return;
    selectedAsset_ = id;
    emit previewRequested(id);
}

bool MediaPool::eventFilter(QObject* object, QEvent* event) {
    if (event->type() != QEvent::KeyPress) return false;
    auto* key = static_cast<QKeyEvent*>(event);
    if (object == search_ && key->key() == Qt::Key_Escape && !key->isAutoRepeat()) {
        if (search_->text().isEmpty()) list_->setFocus();
        else search_->clear();
        return true;
    }
    if (object == list_ && (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) && list_->currentItem()) {
        if (key->isAutoRepeat()) return true;
        const auto folder = list_->currentItem()->data(binRole);
        if (folder.isValid()) openBin(folder.toString());
        else if (!selectedAsset_.isEmpty() && c_.canEdit(false)) emit playRequested(selectedAsset_);
        return true;
    }
    return false;
}

void MediaPool::setEditingEnabled(bool enabled) {
    if (newBin_->isEnabled() == enabled) return;
    newBin_->setEnabled(enabled);
    options_->setEnabled(enabled);
    if (!enabled) list_->cancelThumbnail();
    else list_->viewport()->update();
}

void MediaPool::openBin(const QString& id, bool allMedia) {
    if (!id.isEmpty() && !c_.project.bins.contains(id)) return;
    bin_ = id;
    allMedia_ = allMedia;
    const QSignalBlocker search(search_), filter(filter_);
    search_->clear(); filter_->setCurrentIndex(0);
    list_->clearSelection();
    refresh();
    list_->scrollToTop();
}

void MediaPool::refresh() {
    if (showEpoch_ != c_.showEpoch()) {
        showEpoch_ = c_.showEpoch();
        bin_.clear(); allMedia_ = false;
        list_->resetThumbnails();
        list_->clearSelection();
        const QSignalBlocker search(search_), filter(filter_);
        search_->clear(); filter_->setCurrentIndex(0);
    }
    // A focused search field would swallow Space during a performance.
    search_->setEnabled(!c_.showMode);
    const auto& folders = c_.project.bins;
    if (!folders.contains(bin_)) bin_.clear();
    if (folders.isEmpty()) allMedia_ = false;
    const QSignalBlocker block(bins_);
    bins_->clear();
    const auto folderIcon = theme::icon(theme::Icon::Folder, theme::accent);
    bins_->addItem(folderIcon, "Media pool", QString());
    if (!folders.isEmpty()) {
        bins_->addItem("All media");
        QHash<QString, QStringList> children;
        for (auto it = folders.cbegin(); it != folders.cend(); ++it) children[it->parentId] << it.key();
        const auto collator = mediaCollator();
        for (auto& ids : children) {
            std::sort(ids.begin(), ids.end(), [&](const QString& a, const QString& b) {
                return collator.compare(folders.constFind(a)->name, folders.constFind(b)->name) > 0;
            });
        }
        // Depth-first order without recursive widgets or fully expanded paths for a deep project.
        QList<QPair<QString, int>> stack;
        for (const auto& id : children.value({})) stack.append({id, 0});
        while (!stack.isEmpty()) {
            const auto [id, depth] = stack.takeLast();
            bins_->addItem(folderIcon, QString(std::min(depth, 12) * 2, ' ') + folders.constFind(id)->name, id);
            for (const auto& child : children.value(id)) stack.append({child, depth + 1});
        }
    }
    bins_->setCurrentIndex(allMedia_ ? 1 : bin_.isEmpty() ? 0 : bins_->findData(bin_));
    QStringList path;
    for (auto id = bin_; !id.isEmpty(); id = folders.constFind(id)->parentId) path.prepend(folders.constFind(id)->name);
    path.prepend("Media pool");
    bins_->setToolTip(allMedia_ ? "Show all media across bins" : path.join("  ›  "));
    up_->setVisible(!bin_.isEmpty() || allMedia_);
    refreshList();
}

namespace {
// A modal editor must yield to the operator if playback or a project change arrives remotely.
bool confirmEdit(Controller& c, QDialog& dialog) {
    const auto revision = c.projectRevision();
    QObject guard;
    auto cancel = [&] { if (c.projectRevision() != revision || !c.canEdit(false)) dialog.reject(); };
    QObject::connect(&c, &Controller::changed, &guard, cancel);
    QObject::connect(&c, &Controller::tick, &guard, cancel);
    QObject::connect(&c, &Controller::aboutToPlay, &guard, [&] { dialog.reject(); });
    const int result = dialog.exec();
    return (result == QDialog::Accepted || result == QMessageBox::Ok) && c.canEdit() && c.projectRevision() == revision;
}
}

void MediaPool::editBin(QString id, const QStringList& assets) {
    emit aboutToEdit();
    if (!c_.canEdit()) return;
    const bool create = id.isEmpty();
    if (!create && !c_.project.bins.contains(id)) return;
    QInputDialog dialog(this);
    dialog.setWindowTitle(create ? "New bin" : "Rename bin");
    dialog.setLabelText("Bin name");
    dialog.setTextValue(create ? QString() : c_.project.bins.value(id).name);
    dialog.setOkButtonText(create ? "Create bin" : "Rename");
    if (!confirmEdit(c_, dialog)) return;
    const auto name = dialog.textValue().trimmed();
    if (name.isEmpty()) { c_.report("Enter a name for the media bin."); return; }
    if (!create && name == c_.project.bins.value(id).name) return;
    if (create) id = newId();
    if (c_.edit([&](Project& p) {
        if (create) p.bins.insert(id, MediaBin{name, bin_});
        else p.bins[id].name = name;
        for (const auto& asset : assets) if (auto it = p.assets.find(asset); it != p.assets.end()) it->binId = id;
    }) && create) openBin(id);
}

void MediaPool::removeBin(QString id) {
    emit aboutToEdit();
    if (!c_.canEdit() || !c_.project.bins.contains(id)) return;
    const auto bin = c_.project.bins.value(id);
    QMessageBox dialog(QMessageBox::Question, "Remove bin", QString(), QMessageBox::Ok | QMessageBox::Cancel, this);
    dialog.setTextFormat(Qt::PlainText);
    dialog.setText(QString("Remove “%1” and move its contents up one level? Files and timeline clips will stay in place.").arg(bin.name));
    dialog.setDefaultButton(QMessageBox::Cancel);
    dialog.button(QMessageBox::Ok)->setText("Remove bin");
    const bool inside = id == bin_;
    if (confirmEdit(c_, dialog) && c_.edit([&](Project& p) { removeMediaBin(p, id); }) && inside)
        openBin(bin.parentId);
}

void MediaPool::moveToBin(const QStringList& assets, const QString& folder, const QString& destination) {
    emit aboutToEdit();
    if (!c_.canEdit()) return;
    const auto& p = c_.project;
    if (!destination.isEmpty() && !p.bins.contains(destination)) return;
    if (!folder.isEmpty() && (!p.bins.contains(folder) || p.bins.value(folder).parentId == destination)) return;
    if (folder.isEmpty() && std::all_of(assets.cbegin(), assets.cend(), [&](const QString& id) {
        return p.assets.value(id).binId == destination;
    })) return;
    c_.edit([&](Project& next) {
        if (!folder.isEmpty()) next.bins[folder].parentId = destination;
        for (const auto& id : assets) if (next.assets.contains(id)) next.assets[id].binId = destination;
    });
}

void MediaPool::showOptions(const QPoint& location) {
    if (!c_.canEdit(false)) return;
    const auto selection = list_->selectedItems();
    QString folder;
    QStringList assets;
    for (const auto* item : selection) {
        if (item->data(binRole).isValid()) folder = item->data(binRole).toString();
        else assets << item->data(Qt::UserRole).toString();
    }
    const bool mixed = !folder.isEmpty() && selection.size() != 1;
    const QString target = selection.isEmpty() ? bin_ : folder;
    QMenu menu(this);
    connect(&c_, &Controller::changed, &menu, &QMenu::close);
    connect(&c_, &Controller::aboutToPlay, &menu, &QMenu::close);
    if (!folder.isEmpty() && !mixed) menu.addAction("Open bin", this, [this, folder] { openBin(folder); });
    if (!mixed && (!assets.isEmpty() || !folder.isEmpty())) {
        auto* move = menu.addMenu("Move to bin");
        for (int i = 0; i < bins_->count(); ++i) {
            if (i == 1) continue; // "All media" is a view, not a destination.
            const auto dest = bins_->itemData(i).toString();
            auto* action = move->addAction(bins_->itemText(i).replace("&", "&&"), this, [this, assets, folder, dest] {
                moveToBin(assets, folder, dest);
            });
            if (!folder.isEmpty()) {
                if (c_.project.bins.value(folder).parentId == dest) action->setEnabled(false);
                for (auto id = dest; !id.isEmpty(); id = c_.project.bins.value(id).parentId)
                    if (id == folder) { action->setEnabled(false); break; }
            } else if (std::all_of(assets.cbegin(), assets.cend(), [&](const QString& id) {
                return c_.project.assets.value(id).binId == dest;
            })) action->setEnabled(false);
        }
        if (!assets.isEmpty()) move->addAction("New bin…", this, [this, assets] { editBin({}, assets); });
        menu.addSeparator();
    }
    menu.addAction("New bin…", this, [this] { editBin(); });
    if (!target.isEmpty() && !mixed) {
        menu.addAction("Rename bin…", this, [this, target] { editBin(target); });
        menu.addAction("Remove bin…", this, [this, target] { removeBin(target); });
    }
    menu.exec(location);
}

void MediaPool::refreshList(bool revealSelection) {
    const int libraryScroll = list_->verticalScrollBar()->value();
    const auto current = list_->currentIndex();
    const auto currentId = current.data(Qt::UserRole).toString();
    const auto currentFolder = current.data(binRole).toString();
    QSet<QString> selectedAssets, selectedBins;
    for (const auto* item : list_->selectedItems()) {
        if (item->data(binRole).isValid()) selectedBins.insert(item->data(binRole).toString());
        else selectedAssets.insert(item->data(Qt::UserRole).toString());
    }
    QHash<QString, int> usageCount;
    QHash<QString, Frame> firstUse;
    for (const auto& clip : c_.project.show.clips) {
        if (clip.assetId.empty()) continue;
        const QString id = QString::fromStdString(clip.assetId);
        usageCount[id] += 1;
        const auto it = firstUse.find(id);
        if (it == firstUse.end() || clip.start < it.value()) firstUse.insert(id, clip.start);
    }
    const auto query = search_->text().trimmed();
    const auto filter = filter_->currentData().toString();
    const auto sortKey = sort_->currentData().toString();
    // Filtering inside a bin also searches its children. The root searches the entire pool.
    const bool recursive = allMedia_ || !query.isEmpty() || filter != "all";
    const auto& folders = c_.project.bins;
    QHash<QString, QStringList> children;
    QHash<QString, int> counts;
    for (auto it = folders.cbegin(); it != folders.cend(); ++it) {
        children[it->parentId] << it.key();
        ++counts[it->parentId];
    }
    QSet<QString> included{bin_};
    if (recursive) {
        QStringList stack{bin_};
        while (!stack.isEmpty()) {
            for (const auto& id : children.value(stack.takeLast())) {
                stack << id;
                included.insert(id);
            }
        }
    }
    const bool desc = descending_;
    enum class MediaKind { Audio = 0, Image = 1, Video = 2, Unknown = 3 };
    auto mediaKind = [](const MediaAsset& a) -> MediaKind {
        if (a.image) return MediaKind::Image;
        if (a.video) return MediaKind::Video;
        if (!a.offline) return MediaKind::Audio;
        const QString ext = QFileInfo(a.path.isEmpty() ? a.name : a.path).suffix().toLower();
        if (ext == "png" || ext == "jpg" || ext == "jpeg" || ext == "bmp" || ext == "webp") return MediaKind::Image;
        if (ext == "mp4" || ext == "mov" || ext == "mkv" || ext == "webm" || ext == "avi") return MediaKind::Video;
        if (ext == "wav" || ext == "aiff" || ext == "aif" || ext == "flac" || ext == "mp3" || ext == "ogg" || ext == "m4a") return MediaKind::Audio;
        return MediaKind::Unknown;
    };
    auto typeLabel = [&](const MediaAsset& a) -> QString {
        switch (mediaKind(a)) {
        case MediaKind::Image: return QStringLiteral("Image");
        case MediaKind::Video: return QStringLiteral("Video");
        case MediaKind::Audio: return QStringLiteral("Audio");
        case MediaKind::Unknown: return QStringLiteral("Offline");
        }
        return QStringLiteral("Audio");
    };
    auto typeRank = [&](const MediaAsset& a) -> int { return static_cast<int>(mediaKind(a)); };
    std::vector<const MediaAsset*> items;
    items.reserve(static_cast<std::size_t>(c_.project.assets.size()));
    for (const auto& a : std::as_const(c_.project.assets)) {
        ++counts[a.binId];
        if (!included.contains(a.binId)) continue;
        const MediaKind kind = mediaKind(a);
        if (filter == "audio" && kind != MediaKind::Audio) continue;
        if (filter == "video" && kind != MediaKind::Video) continue;
        if (filter == "image" && kind != MediaKind::Image) continue;
        if (filter == "used" && usageCount.value(a.id) == 0) continue;
        if (filter == "unused" && usageCount.value(a.id) > 0) continue;
        if (filter == "offline" && !a.offline) continue;
        if (!query.isEmpty()) {
            const bool matches = a.name.contains(query, Qt::CaseInsensitive)
                || (!a.path.isEmpty() && QFileInfo(a.path).fileName().contains(query, Qt::CaseInsensitive))
                || typeLabel(a).contains(query, Qt::CaseInsensitive)
                || (a.offline && QStringLiteral("offline").contains(query, Qt::CaseInsensitive));
            if (!matches) continue;
        }
        items.push_back(&a);
    }
    const auto collator = mediaCollator();
    auto compareName = [&](const MediaAsset* a, const MediaAsset* b) -> int {
        if (const int c = collator.compare(a->name, b->name); c != 0) return c;
        if (const int c = a->name.compare(b->name); c != 0) return c;
        return a->id.compare(b->id);
    };
    std::sort(items.begin(), items.end(), [&](const MediaAsset* a, const MediaAsset* b) {
        if (sortKey == "type") {
            const int ra = typeRank(*a), rb = typeRank(*b);
            if (ra != rb) return desc ? ra > rb : ra < rb;
            return compareName(a, b) < 0;
        }
        if (sortKey == "duration") {
            if (a->duration != b->duration) return desc ? a->duration > b->duration : a->duration < b->duration;
            return compareName(a, b) < 0;
        }
        if (sortKey == "timeline") {
            const bool ua = firstUse.contains(a->id), ub = firstUse.contains(b->id);
            if (ua != ub) return ua;
            if (ua && ub) {
                const Frame fa = firstUse.value(a->id), fb = firstUse.value(b->id);
                if (fa != fb) return desc ? fa > fb : fa < fb;
            }
            return compareName(a, b) < 0;
        }
        if (sortKey == "usage") {
            const int ca = usageCount.value(a->id), cb = usageCount.value(b->id);
            if (ca != cb) return desc ? ca > cb : ca < cb;
            return compareName(a, b) < 0;
        }
        const int c = compareName(a, b);
        return desc ? c > 0 : c < 0;
    });
    const QSignalBlocker guard(list_);
    list_->clear();
    QListWidgetItem* restored = nullptr;
    if (!recursive) {
        auto ids = children.value(bin_);
        std::sort(ids.begin(), ids.end(), [&](const QString& a, const QString& b) {
            return collator.compare(folders.constFind(a)->name, folders.constFind(b)->name) < 0;
        });
        const auto icon = theme::icon(theme::Icon::Folder, theme::accent, 18);
        for (const auto& id : ids) {
            const auto& folder = folders.constFind(id).value();
            auto* item = new QListWidgetItem(icon, folder.name, list_);
            item->setData(binRole, id);
            item->setFlags(item->flags() & ~Qt::ItemIsDragEnabled);
            const auto count = counts.value(id);
            item->setToolTip(QString("%1 · %2 %3\nDouble-click to open or drop media here.").arg(folder.name).arg(count).arg(count == 1 ? "item" : "items"));
            if (id == currentFolder) restored = item;
            if (selectedBins.contains(id)) item->setSelected(true);
        }
    }
    for (const auto* a : items) {
        const int uses = usageCount.value(a->id);
        const QString usageSuffix = uses > 0 ? QString(" · %1 %2").arg(uses).arg(uses == 1 ? "clip" : "clips") : QString();
        const QString subtitle = a->offline
            ? QString("Offline · relink from File")
            : typeLabel(*a) + " · " + QString::number(a->duration, 'f', 1) + " s" + usageSuffix;
        auto* item = new MediaItem(a->name + "\n" + subtitle, a->id, list_);
        item->setToolTip(a->path.isEmpty() ? "Generated demonstration media" : a->offline ? a->path + "\n" + a->problem : a->path);
        if (a->offline) item->setForeground(theme::warning);
        if (a->id == currentId) restored = item;
        if (selectedAssets.contains(a->id)) item->setSelected(true);
    }
    if (restored) list_->setCurrentItem(restored, QItemSelectionModel::NoUpdate);
    const bool empty = list_->count() == 0;
    empty_->setText(!query.isEmpty() || filter != "all" ? "No matching media" :
                    bin_.isEmpty() ? "No media yet\nClick + or drop files on the window" :
                                     "This bin is empty\nClick + to import media here");
    list_->setVisible(!empty);
    empty_->setVisible(empty);
    selectionChanged();
    if (revealSelection && restored) list_->scrollToItem(restored, QAbstractItemView::EnsureVisible);
    else list_->verticalScrollBar()->setValue(libraryScroll);
}

}
