#include "app/MainWindow.h"
#include "app/MediaPool.h"
#include "app/SourceMonitor.h"
#include "app/Theme.h"
#include "ReportUncaught.h"
#include <QtTest>
#include <QComboBox>
#include <QDrag>
#include <QDropEvent>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPushButton>
#include <QSlider>
#include <QStandardPaths>
#include <QThreadPool>
#include <QToolButton>

using namespace sav;
namespace {
QListWidgetItem* itemFor(QListWidget* list, const QString& id) {
    for (int i = 0; i < list->count(); ++i)
        if (list->item(i)->data(Qt::UserRole).toString() == id) return list->item(i);
    return nullptr;
}

void enterName(QWidget& owner, const QString& name) {
    QTimer::singleShot(0, &owner, [name] {
        auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget());
        if (!dialog) return;
        dialog->setTextValue(name); dialog->accept();
    });
}

void chooseOption(QWidget& owner, const QString& option, const QString& destination = {},
                  const std::function<void()>& dialogAction = {}) {
    bool found = false;
    QObject guard;
    QTimer::singleShot(0, &guard, [&] {
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        if (!menu) return;
        menu->close();
        for (auto* action : menu->actions()) {
            if (action->text() != option || !action->isEnabled()) continue;
            if (destination.isEmpty()) {
                if (dialogAction) QTimer::singleShot(0, &guard, dialogAction);
                found = true; action->trigger(); return;
            }
            for (auto* target : action->menu()->actions()) if (target->text().trimmed() == destination && target->isEnabled()) {
                found = true; target->trigger(); return;
            }
        }
    });
    owner.findChild<QToolButton*>("mediaBinOptions")->click();
    QVERIFY(found);
}

QColor centre(QWidget* widget) {
    const auto image = widget->grab().toImage();
    return image.pixelColor(image.rect().center());
}
QColor thumbnail(QListWidgetItem* item) {
    const auto image = item->icon().pixmap(64, 36).toImage();
    return image.pixelColor(image.rect().center());
}
}

class MediaPoolTests : public QObject {
    Q_OBJECT
    QTemporaryDir directory_;
private slots:
    void initTestCase() {
        QVERIFY(directory_.isValid());
        QCoreApplication::setOrganizationName("SimpleAVShowTests");
        QCoreApplication::setApplicationName("MediaPool-" + newId());
        QStandardPaths::setTestModeEnabled(true);
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, directory_.path());
        QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, directory_.path());
        theme::apply(*qApp);
    }
    void init() { QSettings().clear(); }
    void cleanupTestCase() {
        QThreadPool::globalInstance()->waitForDone();
        const auto cache = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
        if (!cache.isEmpty()) QVERIFY(QDir(cache).removeRecursively());
    }

    void binsSurviveSavePackageMissingMediaAndUndo() {
        QTemporaryDir dir;
        const auto path = dir.filePath("stage.png");
        QImage still(90, 60, QImage::Format_RGB32); still.fill(Qt::cyan); QVERIFY(still.save(path));
        Project p = newProject();
        auto a = loadMedia(path);
        p.assets.insert(a.id, a);
        Clip clip; clip.id = "picture"; clip.assetId = a.id.toStdString(); p.show.clips.push_back(clip);
        const auto legacy = projectJson(p);
        QVERIFY(!legacy.contains("bins"));
        QVERIFY(!legacy["assets"].toArray().first().toObject().contains("bin"));
        QVERIFY(parseProject(QJsonDocument(legacy).toJson(), {}).assets.value(a.id).binId.isEmpty());
        p.bins.insert("act", MediaBin{"Act 1", {}});
        p.bins.insert("stage", MediaBin{"Bühne 一", "act"});
        p.bins.insert("empty", MediaBin{"Empty", "stage"});
        p.assets[a.id].binId = "stage";
        const auto manifest = dir.filePath("show.savshow"), pack = dir.filePath("show.savpack");
        writeProject(p, manifest); writeProjectPackage(p, pack);
        const auto loaded = readProject(manifest);
        QVERIFY(loaded.bins == p.bins); QCOMPARE(loaded.assets.value(a.id).binId, QString("stage"));
        QVERIFY(QFile::remove(path));
        const auto missing = readProject(manifest);
        QVERIFY(missing.assets.value(a.id).offline); QCOMPARE(missing.assets.value(a.id).binId, QString("stage"));
        const auto packed = readProject(pack);
        QVERIFY(packed.bins == p.bins); QCOMPARE(packed.assets.value(a.id).binId, QString("stage"));
        QVERIFY(!packed.assets.value(a.id).offline);
        Controller c; c.replace(packed);
        QVERIFY(c.edit([](Project& next) { removeMediaBin(next, "stage"); }));
        QCOMPARE(c.project.assets.value(a.id).binId, QString("act"));
        QCOMPARE(c.project.bins.value("empty").parentId, QString("act"));
        QCOMPARE(c.project.show.clips.front().assetId, a.id.toStdString());
        QCOMPARE(c.project.assets.value(a.id).path, packed.assets.value(a.id).path);
        c.undo(); QVERIFY(c.project.bins == p.bins); QCOMPARE(c.project.assets.value(a.id).binId, QString("stage"));
        c.redo(); QVERIFY(!c.project.bins.contains("stage"));
        const auto saveAs = dir.filePath("unpacked.savshow");
        QVERIFY(c.save(saveAs));
        const auto saved = readProject(saveAs);
        QCOMPARE(saved.assets.value(a.id).binId, QString("act"));
        QCOMPARE(saved.bins.value("empty").parentId, QString("act"));
        c.undo(); QCOMPARE(c.project.assets.value(a.id).binId, QString("stage"));
        QVERIFY(QFileInfo::exists(c.project.assets.value(a.id).path));
    }

    void invalidBinsAreRejectedBeforeOpeningMedia() {
        auto root = projectJson(newProject());
        QJsonObject bin{{"id", "one"}, {"name", "Act"}, {"parent", ""}};
        auto rejected = [&](const QJsonValue& bins) {
            root.insert("bins", bins);
            QVERIFY_THROWS_EXCEPTION(std::runtime_error, parseProject(QJsonDocument(root).toJson(), {}));
        };
        rejected("wrong type");
        rejected(QJsonArray{bin, bin});
        rejected(QJsonArray{bin, QJsonObject{{"id", "2"}, {"name", " ACT "}}});
        rejected(QJsonArray{QJsonObject{{"id", "2"}, {"name", " "}}});
        bin["parent"] = "missing"; rejected(QJsonArray{bin});
        bin["parent"] = "one"; rejected(QJsonArray{bin});
        bin["parent"] = "two";
        rejected(QJsonArray{bin, QJsonObject{{"id", "two"}, {"name", "Child"}, {"parent", "one"}}});
        root["assets"] = QJsonArray{QJsonObject{{"id", "image"}, {"path", "image.png"}, {"bin", "gone"}}};
        rejected(QJsonArray{});
    }

    void organizeSeveralItemsSearchAndImportIntoNestedBin() {
        MainWindow window;
        auto& c = window.controller(); c.replace(demoProject());
        window.show(); QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto* list = window.findChild<QListWidget*>("mediaLibrary");
        auto* bins = window.findChild<QComboBox*>("mediaBin");
        auto* add = window.findChild<QToolButton*>("newMediaBin");
        auto* up = window.findChild<QToolButton*>("mediaBinUp");
        auto* search = window.findChild<QLineEdit*>("mediaSearch");
        auto* pool = window.findChild<MediaPool*>();
        QVERIFY(list && bins && add && up && search && pool);
        enterName(window, "Act 1"); add->click();
        const QString act = pool->currentBin();
        QVERIFY(!act.isEmpty()); QCOMPARE(c.project.bins.value(act).name, QString("Act 1"));
        enterName(window, "Sound"); add->click();
        const auto sound = pool->currentBin();
        QCOMPARE(c.project.bins.value(sound).parentId, act);
        up->click(); QCOMPARE(pool->currentBin(), act); up->click();
        QVERIFY(pool->currentBin().isEmpty());
        QCOMPARE(list->count(), 4);
        list->setCurrentItem(itemFor(list, "demo-ambience"), QItemSelectionModel::ClearAndSelect);
        itemFor(list, "demo-click")->setSelected(true);
        QCOMPARE(list->selectedItems().size(), 2);
        chooseOption(window, "Move to bin", "Sound");
        QCOMPARE(c.project.assets.value("demo-click").binId, sound);
        QCOMPARE(c.project.assets.value("demo-ambience").binId, sound);
        QCOMPARE(c.undoCount(), std::size_t(3));
        QCOMPARE(list->count(), 2);
        search->setText("Ambient"); QCOMPARE(list->count(), 1);
        QVERIFY(itemFor(list, "demo-ambience"));
        QTest::keyClick(search, Qt::Key_Escape);
        QVERIFY(search->text().isEmpty());
        bins->setCurrentIndex(bins->findText("All media"));
        QCOMPARE(list->count(), 3);
        bins->setCurrentIndex(0);
        list->setCurrentRow(0);
        QTest::keyClick(list, Qt::Key_Return);
        QCOMPARE(pool->currentBin(), act);
        const auto folderPoint = list->visualItemRect(list->item(0)).center();
        QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, folderPoint);
        QTest::mouseDClick(list->viewport(), Qt::LeftButton, {}, folderPoint);
        QCOMPARE(pool->currentBin(), sound);
        QCOMPARE(list->count(), 2);
        QTemporaryDir imports;
        const auto path = imports.filePath("file.png");
        QImage image(20, 20, QImage::Format_RGB32); image.fill(Qt::green); QVERIFY(image.save(path));
        QMimeData data; data.setUrls({QUrl::fromLocalFile(path)});
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
        const QPointF start(3, 3);
#else
        const QPoint start(3, 3);
#endif
        QDragEnterEvent drag(start, Qt::CopyAction, &data, Qt::LeftButton, {});
        QApplication::sendEvent(&window, &drag); QVERIFY(drag.isAccepted());
        QDropEvent drop(QPointF(3, 3), Qt::CopyAction, &data, Qt::LeftButton, {});
        QApplication::sendEvent(&window, &drop); QVERIFY(drop.isAccepted());
        QTRY_VERIFY(!c.busy);
        QCOMPARE(list->count(), 3);
        const auto imported = std::find_if(c.project.assets.cbegin(), c.project.assets.cend(),
            [&](const MediaAsset& a) { return a.path == path; });
        QVERIFY(imported != c.project.assets.cend());
        QCOMPARE(imported->binId, sound);
        QCOMPARE(c.project.show.clips.size(), std::size_t(4));
        c.undo(); QCOMPARE(list->count(), 2);
        c.redo(); QCOMPARE(list->count(), 3);
        c.setShowMode(true);
        QVERIFY(!add->isEnabled()); QVERIFY(!search->isEnabled());
        c.setShowMode(false);
        QVERIFY(add->isEnabled());
    }

    void renameAndRemoveBinFromInsideAndCancelStaleDialog() {
        MainWindow window;
        auto p = demoProject();
        p.bins.insert("one", MediaBin{"Act", {}});
        p.bins.insert("two", MediaBin{"Cues", "one"});
        p.assets["demo-click"].binId = "two";
        auto& c = window.controller(); c.replace(p);
        window.show(); QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto* pool = window.findChild<MediaPool*>();
        auto* bins = window.findChild<QComboBox*>("mediaBin");
        auto* list = window.findChild<QListWidget*>("mediaLibrary");
        bins->setCurrentIndex(bins->findData("two"));
        QCOMPARE(pool->currentBin(), QString("two"));
        chooseOption(window, "Rename bin…", {}, [] {
            if (auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) {
                dialog->setTextValue("Private"); dialog->accept();
            }
        });
        QCOMPARE(c.project.bins.value("two").name, QString("Private"));
        chooseOption(window, "Remove bin…", {}, [] {
            if (auto* dialog = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
                dialog->button(QMessageBox::Ok)->click();
        });
        QCOMPARE(pool->currentBin(), QString("one"));
        QCOMPARE(c.project.assets.value("demo-click").binId, QString("one"));
        QCOMPARE(list->count(), 1);
        c.undo(); QCOMPARE(c.project.assets.value("demo-click").binId, QString("two"));
        QCOMPARE(c.project.bins.value("two").name, QString("Private"));
        QTimer::singleShot(0, &window, [&c] { c.replace(newProject()); });
        window.findChild<QToolButton*>("newMediaBin")->click();
        QVERIFY(c.project.bins.isEmpty()); QVERIFY(!c.dirty); QVERIFY(pool->currentBin().isEmpty());
    }

    void moveBinPreventsCyclesAndRollsBackNameConflicts() {
        MainWindow window;
        auto p = demoProject();
        p.bins.insert("act", MediaBin{"Act", {}});
        p.bins.insert("sound", MediaBin{"Sound", "act"});
        p.bins.insert("festival", MediaBin{"Festival", {}});
        p.assets["demo-click"].binId = "sound";
        auto& c = window.controller(); c.replace(p);
        window.show(); QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto* list = window.findChild<QListWidget*>("mediaLibrary");
        list->setCurrentRow(0);
        QCOMPARE(list->currentItem()->text(), QString("Act"));
        QSet<QString> disabled;
        QTimer::singleShot(0, &window, [&] {
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            if (!menu) return;
            for (auto* action : menu->actions()) if (action->text() == "Move to bin")
                for (auto* target : action->menu()->actions()) if (!target->isEnabled()) disabled << target->text().trimmed();
            menu->close();
        });
        window.findChild<QToolButton*>("mediaBinOptions")->click();
        QVERIFY(disabled.contains("Act") && disabled.contains("Sound") && !disabled.contains("Festival"));
        chooseOption(window, "Move to bin", "Festival");
        QCOMPARE(c.project.bins.value("act").parentId, QString("festival"));
        QCOMPARE(c.project.bins.value("sound").parentId, QString("act"));
        QCOMPARE(c.project.assets.value("demo-click").binId, QString("sound"));
        c.undo(); QVERIFY(c.project.bins == p.bins);
        c.redo();
        QVERIFY(c.edit([](Project& next) {
            next.bins.insert("other", MediaBin{"SOUND", "festival"});
            next.bins.insert("taken", MediaBin{"Act", {}});
        }));
        const auto before = projectJson(c.project); const auto count = c.undoCount();
        QVERIFY(!c.edit([](Project& next) { removeMediaBin(next, "act"); }));
        QCOMPARE(projectJson(c.project), before); QCOMPARE(c.undoCount(), count);
        auto* bins = window.findChild<QComboBox*>("mediaBin");
        bins->setCurrentIndex(bins->findData("festival"));
        list->setCurrentRow(0); QCOMPARE(list->currentItem()->text(), QString("Act"));
        chooseOption(window, "Move to bin", "Media pool");
        QVERIFY(c.status.contains("same name"));
        QCOMPARE(projectJson(c.project), before); QCOMPARE(c.undoCount(), count);
    }

    void unavailablePreviewChannelsFallBackToMuted() {
        QSettings().setValue("audio/channels", 4);
        MainWindow window; auto& c = window.controller(); c.replace(demoProject());
        auto* list = window.findChild<QListWidget*>("mediaLibrary");
        auto* output = window.findChild<QComboBox*>("sourceOutput");
        list->setCurrentItem(itemFor(list, "demo-ambience"), QItemSelectionModel::ClearAndSelect);
        output->setCurrentIndex(output->findData(2));
        QCOMPARE(output->currentText(), QString("Out 3 + 4"));
        QSettings().setValue("audio/channels", 2);
        list->setCurrentItem(itemFor(list, "demo-click"), QItemSelectionModel::ClearAndSelect);
        QCOMPARE(output->currentData().toInt(), -1);
        QCOMPARE(output->currentText(), QString("Muted"));
        QVERIFY(!c.device.running());
    }

    void dragToBinAndTimeline() {
        if (QGuiApplication::platformName() != "minimal") QSKIP("Use QT_QPA_PLATFORM=minimal for the Qt drag loop");
        MainWindow window;
        auto p = newProject(); p.assets = demoProject().assets;
        p.bins.insert("one", MediaBin{"Folder", {}});
        auto& c = window.controller(); c.replace(p);
        window.show(); QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto* list = window.findChild<QListWidget*>("mediaLibrary");
        auto* viewport = list->viewport();
        const auto drag = [&](QPoint from, QWidget* to, QPoint where) {
            QTest::mousePress(viewport, Qt::LeftButton, {}, from);
            const auto trigger = from + QPoint(QApplication::startDragDistance() + 5, 0);
            // The threshold-crossing move enters QDrag's nested loop. Deliver the rest there.
            QTimer::singleShot(50, &window, [=] {
                QTest::mouseMove(to, where - QPoint(2, 0));
                QTest::mouseMove(to, where);
                QTest::mouseRelease(to, Qt::LeftButton, {}, where);
            });
            QTimer cancel; cancel.setSingleShot(true);
            connect(&cancel, &QTimer::timeout, &window, &QDrag::cancel);
            cancel.start(3000);
            QMouseEvent move(QEvent::MouseMove, trigger, viewport->mapToGlobal(trigger), Qt::NoButton, Qt::LeftButton, {});
            QApplication::sendEvent(viewport, &move);
            QTest::qWait(80);
        };
        list->setCurrentRow(1); list->item(2)->setSelected(true);
        drag(list->visualItemRect(list->item(1)).center(), viewport, list->visualItemRect(list->item(0)).center());
        QCOMPARE(c.project.assets.value("demo-ambience").binId, QString("one"));
        QCOMPARE(c.project.assets.value("demo-click").binId, QString("one"));
        QCOMPARE(list->count(), 2);
        QVERIFY(c.project.show.clips.empty()); QCOMPARE(c.undoCount(), std::size_t(1));
        drag(list->visualItemRect(list->item(1)).center(), window.findChild<Timeline*>()->viewport(), {420, 80});
        QCOMPARE(c.project.show.clips.size(), std::size_t(1));
        QCOMPARE(c.project.show.clips.front().assetId, std::string("demo-backdrop"));
        QVERIFY(!window.findChild<SourceMonitor*>()->active());
    }

    void selectionOpensSourceAndKeepsProgramAndTimelineIndependent() {
        MainWindow window;
        auto& c = window.controller(); auto p = newProject();
        MediaAsset image;
        image.id = "picture"; image.name = "Full frame"; image.image = true; image.duration = 10;
        image.still = QImage(100, 100, QImage::Format_RGB32); image.still.fill(Qt::green);
        p.assets.insert(image.id, image);
        MediaAsset offline; offline.id = "missing"; offline.name = "Offline"; offline.offline = true;
        p.assets.insert(offline.id, offline);
        p.show.markers.push_back({"cue", "Stop", frames(3), true, CueTiming::Arrival, {0xc0, 3}});
        c.replace(std::move(p)); QVERIFY(c.seek(frames(3)));
        window.show(); QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto* list = window.findChild<QListWidget*>("mediaLibrary");
        auto* monitor = window.findChild<SourceMonitor*>();
        auto* program = window.findChild<QPushButton*>("programMonitorButton");
        auto* canvas = window.findChild<QWidget*>("sourceCanvas");
        auto* play = window.findChild<QPushButton*>("sourcePlay");
        auto* notice = window.findChild<QLabel*>("sourceNotice");
        QVERIFY(list && monitor && program && canvas && play && notice);
        auto* row = itemFor(list, image.id); QVERIFY(row);
        QTRY_COMPARE(thumbnail(row), QColor(Qt::green));
        QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, list->visualItemRect(row).center());
        QVERIFY(monitor->isVisible()); QCOMPARE(monitor->sourceId(), image.id);
        QCOMPARE(centre(canvas), QColor(Qt::green)); QVERIFY(!play->isVisible());
        QCOMPARE(c.position(), frames(3)); QCOMPARE(c.undoCount(), std::size_t(0)); QVERIFY(!c.dirty);
        QVERIFY(c.project.show.clips.empty()); QVERIFY(!c.device.running());
        if (QGuiApplication::platformName() == "offscreen") {
            QTimer::singleShot(0, &window, [] {
                if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) box->button(QMessageBox::Ok)->click();
            });
            window.findChild<QPushButton*>("showOutputButton")->click();
            ProgramView* output = nullptr;
            for (auto* view : window.findChildren<ProgramView*>()) if (view->window() != &window) output = view;
            QVERIFY(output); QTRY_VERIFY(output->isVisible());
            QCOMPARE(centre(output), QColor(Qt::black)); QCOMPARE(centre(canvas), QColor(Qt::green));
        }
        program->click(); QVERIFY(!monitor->active());
        QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, list->visualItemRect(row).center());
        QCOMPARE(monitor->sourceId(), image.id);
        QTest::keyClick(list, Qt::Key_Down); QCOMPARE(monitor->sourceId(), offline.id);
        QVERIFY(notice->isVisible()); QVERIFY(notice->text().contains("Relink"));
        QVERIFY(!play->isVisible());
        list->setCurrentItem(row); QVERIFY(!notice->isVisible());
        window.findChild<QLineEdit*>("mediaSearch")->setText("no match");
        QVERIFY(!monitor->active());
        window.findChild<QLineEdit*>("mediaSearch")->clear();
        list->setCurrentItem(itemFor(list, image.id));
        c.seek(frames(6)); QVERIFY(!monitor->active());
        QVERIFY(c.project.show.clips.empty());
        const auto point = list->visualItemRect(itemFor(list, image.id)).center();
        QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, point);
        QTest::mouseDClick(list->viewport(), Qt::LeftButton, {}, point);
        QCOMPARE(c.project.show.clips.size(), std::size_t(1));
        QCOMPARE(c.project.show.clips.front().start, frames(6));
        QVERIFY(!monitor->active());
        QTest::keyClick(list, Qt::Key_Delete);
        QCOMPARE(c.project.show.clips.size(), std::size_t(1));
        CueEvent event; QVERIFY(!c.transport.takeMidi(event)); QVERIFY(!c.transport.takeHttp(event));
    }

    void waveformCanPlaySeekPauseStopAndYieldToShowControls() {
        MainWindow window;
        auto& c = window.controller(); c.replace(demoProject()); c.seek(frames(7));
        window.show(); QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto* list = window.findChild<QListWidget*>("mediaLibrary");
        auto* monitor = window.findChild<SourceMonitor*>();
        auto* play = window.findChild<QPushButton*>("sourcePlay");
        auto* stop = window.findChild<QPushButton*>("sourceStop");
        auto* output = window.findChild<QComboBox*>("sourceOutput");
        auto* slider = window.findChild<QSlider*>("sourceSeek");
        auto* canvas = window.findChild<QWidget*>("sourceCanvas");
        QVERIFY(list && monitor && play && stop && output && slider && canvas);
        list->setCurrentItem(itemFor(list, "demo-ambience"), QItemSelectionModel::ClearAndSelect);
        QCOMPARE(monitor->sourceId(), QString("demo-ambience"));
        QVERIFY(play->isVisible()); QVERIFY(output->isVisible());
        QTRY_COMPARE(canvas->cursor().shape(), Qt::PointingHandCursor);
        QTRY_VERIFY(centre(canvas).blue() > 100);
        QTest::mouseClick(canvas, Qt::LeftButton, {}, canvas->rect().center());
        QVERIFY(std::abs(monitor->position() - frames(4)) < frames(.1));
        output->setCurrentIndex(output->findData(-1));
        QTest::keyClick(list, Qt::Key_Return); QTRY_VERIFY(monitor->position() > frames(4.05));
        QVERIFY(monitor->playing()); QCOMPARE(c.position(), frames(7)); QVERIFY(!c.device.running());
        play->click(); QVERIFY(!monitor->playing());
        const auto paused = monitor->position(); QTest::qWait(55); QCOMPARE(monitor->position(), paused);
        slider->setValue(slider->maximum() / 4); QCOMPARE(monitor->position(), frames(2));
        play->click();
        QTest::mouseClick(slider, Qt::LeftButton, {}, slider->rect().center());
        QVERIFY(monitor->playing()); QVERIFY(std::abs(monitor->position() - frames(4)) < frames(.2));
        QTest::mouseClick(slider, Qt::LeftButton, {}, {slider->width() - 1, slider->height() / 2});
        QCOMPARE(monitor->position(), frames(8)); QVERIFY(!monitor->playing());
        play->click(); QVERIFY(monitor->playing()); QVERIFY(monitor->position() < frames(1));
        stop->click(); QCOMPARE(monitor->position(), Frame{0}); QVERIFY(!monitor->playing());
        slider->setValue(slider->maximum() - 15000);
        play->click(); QTRY_VERIFY(!monitor->playing()); QCOMPARE(monitor->position(), frames(8));
        play->click(); QTRY_VERIFY(monitor->playing() && monitor->position() < frames(2));
        window.findChild<QToolButton*>("mediaSortDir")->click();
        QVERIFY(monitor->playing()); QCOMPARE(monitor->sourceId(), QString("demo-ambience"));
        list->setCurrentItem(itemFor(list, "demo-click"), QItemSelectionModel::ClearAndSelect);
        QVERIFY(!monitor->playing()); QCOMPARE(monitor->position(), Frame{0});
        play->click(); QVERIFY(monitor->playing()); c.stopAll(); QVERIFY(!monitor->active());
        QCOMPARE(c.position(), frames(7)); QVERIFY(!c.dirty); QCOMPARE(c.undoCount(), std::size_t(0));
        window.findChild<QPushButton*>("sourceMonitorButton")->click();
        play->click(); c.setShowMode(true);
        QVERIFY(!monitor->active()); QVERIFY(!play->isVisible());
        list->setCurrentItem(itemFor(list, "demo-ambience"), QItemSelectionModel::ClearAndSelect); QVERIFY(!monitor->active());
        c.setShowMode(false);
        list->setCurrentItem(itemFor(list, "demo-click"), QItemSelectionModel::ClearAndSelect); play->click();
        QVERIFY(monitor->playing());
        QVERIFY(c.transport.command({Action::Play})); c.transport.render(nullptr, 1, 0);
        QTRY_VERIFY(!monitor->active());
        c.stopAll();
        QVERIFY(c.canEdit(false));
        QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, list->visualItemRect(itemFor(list, "demo-ambience")).center());
        QVERIFY(monitor->active());
        const auto oldEpoch = c.showEpoch();
        bool detachedBeforeReplacement = false;
        connect(&c, &Controller::returnToProgram, &window, [&] {
            detachedBeforeReplacement = c.showEpoch() == oldEpoch && !monitor->active();
        });
        c.replace(demoProject());
        QVERIFY(detachedBeforeReplacement);
        QVERIFY(!monitor->active()); QVERIFY(list->selectedItems().isEmpty());
    }

    void videoThumbnailAndPlaybackShowRealFrames() {
        const auto ffmpeg = QStandardPaths::findExecutable("ffmpeg");
        if (ffmpeg.isEmpty()) QSKIP("FFmpeg CLI needed for the video fixture");
        QTemporaryDir dir;
        const auto path = dir.filePath("two colours.mkv");
        QProcess process;
        process.start(ffmpeg, {"-hide_banner", "-loglevel", "error", "-f", "lavfi", "-i", "color=red:s=320x180:r=24:d=2",
            "-f", "lavfi", "-i", "anullsrc=r=48000:cl=stereo:d=2",
            "-vf", "drawbox=x=0:y=0:w=iw:h=ih:color=blue:t=fill:enable='gte(t,1)'", "-c:v", "ffv1", "-c:a", "pcm_s16le", path});
        QVERIFY(process.waitForFinished(15000)); QCOMPARE(process.exitCode(), 0);
        const auto asset = loadMedia(path); QVERIFY(asset.video); QVERIFY(asset.audio);
        auto p = newProject(); p.assets.insert(asset.id, asset);
        MainWindow window;
        auto& c = window.controller(); c.replace(p);
        window.show(); QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto* list = window.findChild<QListWidget*>("mediaLibrary");
        auto* monitor = window.findChild<SourceMonitor*>();
        auto* canvas = window.findChild<QWidget*>("sourceCanvas");
        auto* output = window.findChild<QComboBox*>("sourceOutput");
        auto* slider = window.findChild<QSlider*>("sourceSeek");
        auto* play = window.findChild<QPushButton*>("sourcePlay");
        QVERIFY(list && monitor && canvas && output && slider && play);
        QTRY_VERIFY(thumbnail(list->item(0)).red() > 230);
        list->setCurrentRow(0);
        QTRY_VERIFY(centre(canvas).red() > 230);
        output->setCurrentIndex(output->findData(-1));
        slider->setValue(slider->maximum() * 3 / 4);
        QTRY_VERIFY(centre(canvas).blue() > 230);
        slider->setValue(slider->maximum() * 2 / 5);
        QTRY_VERIFY(centre(canvas).red() > 230);
        play->click();
        QTRY_VERIFY(centre(canvas).blue() > 230);
        QCOMPARE(c.position(), Frame{0}); QVERIFY(!c.dirty); QVERIFY(c.project.show.clips.empty());
        c.stopAll(); QVERIFY(!monitor->active());
        // A silent video still has its own wall clock, without connecting an audio device.
        p.assets[asset.id].audio.reset();
        c.replace(p); list->setCurrentRow(0); QVERIFY(!output->isVisible());
        play->click(); QTRY_VERIFY(monitor->position() > frames(.05));
        QVERIFY(!c.device.running()); c.stopAll();
    }

    void sourceAudioUsesRealDeviceWhenRequested() {
        if (qEnvironmentVariable("SAV_TEST_AUDIO_DEVICE") != "1") QSKIP("Set SAV_TEST_AUDIO_DEVICE=1 to open the default output with silence");
        auto audio = std::make_shared<AudioData>(); audio->samples.resize(frames(3) * 2);
        MediaAsset asset; asset.name = "Silent test"; asset.id = "test"; asset.duration = 3; asset.audio = audio;
        auto p = newProject(); p.assets.insert(asset.id, asset);
        p.show.tracks[2].left = 9999; // An unrelated out-of-range show route must not block source audio.
        MainWindow window; auto& c = window.controller(); c.replace(p);
        window.show(); QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto* monitor = window.findChild<SourceMonitor*>();
        auto* play = window.findChild<QPushButton*>("sourcePlay");
        auto* list = window.findChild<QListWidget*>("mediaLibrary");
        list->setCurrentRow(0); play->click();
        QTRY_VERIFY_WITH_TIMEOUT(c.device.running(), 5000);
        QTRY_VERIFY(monitor->position() > frames(.05));
        QVERIFY(!window.findChild<QLabel*>("sourceNotice")->isVisible());
        QCOMPARE(c.position(), Frame{0});
        play->click(); QVERIFY(!monitor->playing());
        window.findChild<QSlider*>("sourceSeek")->setValue(500000);
        play->click(); QTRY_VERIFY(monitor->position() > frames(1.55));
        QVERIFY(!c.play()); QVERIFY(!monitor->active()); QVERIFY(c.status.contains("output channels"));
        QVERIFY(c.edit([](Project& next) { next.show.tracks[2].left = 0; }));
        list->setCurrentRow(0, QItemSelectionModel::ClearAndSelect);
        window.findChild<QPushButton*>("sourceMonitorButton")->click();
        play->click(); QTRY_VERIFY(monitor->position() > 0);
        // Force arm() through the stream-reopen path on a driver that normally resumes.
        c.device.pause();
        QVERIFY(c.edit([](Project& next) { next.title = "Reopen"; }));
        QVERIFY(c.device.running()); QVERIFY(!monitor->active());
        window.findChild<QPushButton*>("sourceMonitorButton")->click();
        play->click(); QTRY_VERIFY(monitor->position() > frames(.05));
        QVERIFY(c.play()); QVERIFY(!monitor->active()); QTRY_VERIFY(c.position() > 0);
        c.stopAll();
    }
};
QTEST_MAIN(MediaPoolTests)
#include "media_pool_tests.moc"
