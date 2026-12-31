#include "app/HttpCueEditor.h"
#include "app/Project.h"
#include "app/SimpleAUHost.h"
#include "app/Theme.h"
#include <QComboBox>
#include <QFocusEvent>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTextDocument>
#include <QUrl>
#include <limits>

namespace sav {
namespace {
using namespace tune;
enum Type { None, Custom, SimpleAUHost };
QString title(QString value) {
    if (value.size() == 2 && roots.contains(value)) {
        if (value.at(1) == '#') value[1] = QChar(0x266f);
        else if (value.at(1) == 'b') value[1] = QChar(0x266d);
    }
    if (!value.isEmpty()) value[0] = value.at(0).toUpper();
    return value;
}
QComboBox* combo(const char* name, const QStringList& choices = {}) {
    auto* box = new QComboBox;
    box->setObjectName(name);
    box->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    box->setMinimumContentsLength(8);
    box->addItems(choices);
    return box;
}
bool isKeyPair(const std::vector<HttpRequest>& requests, std::size_t index) {
    QJsonObject values;
    return index + 1 < requests.size() && requests[index + 1] == tuneRequest(ApplyKey) &&
           presetFor(requests[index], values) == StageKey;
}
QString actionSummary(const HttpRequest& request, bool apply) {
    QJsonObject values;
    const int preset = presetFor(request, values);
    if (preset == StageKey)
        return (apply ? "Set key " : "Stage key ") + title(values.value("root").toString()) + " " + values.value("scaleMode").toString();
    if (preset == Scale) return "Stage scale " + values.value("scaleMode").toString();
    if (preset == Letter) return "Stage note " + title(values.value("noteLetter").toString());
    if (preset == Accidental) return "Stage " + values.value("accidental").toString();
    if (preset >= 0) return presets.at(preset);
    const QUrl url(QString::fromStdString(request.url));
    if (url.host().isEmpty()) return "New request";
    return QString::fromStdString(request.method) + " " + url.adjusted(QUrl::RemoveUserInfo).authority();
}
}

QString httpSummary(const std::vector<HttpRequest>& requests) {
    if (requests.empty()) return {};
    const bool apply = isKeyPair(requests, 0);
    QString text = "HTTP · " + actionSummary(requests.front(), apply);
    int extra = 0;
    for (std::size_t i = apply ? 2 : 1; i < requests.size(); ++i) {
        if (isKeyPair(requests, i)) ++i;
        ++extra;
    }
    if (extra) text += QString(" +%1").arg(extra);
    return text;
}

HttpCueEditor::HttpCueEditor(QWidget* parent) : QWidget(parent), hostUrl_(tune::localUrl) {
    form_ = new QFormLayout(this);
    form_->setContentsMargins(0, 0, 0, 0);
    form_->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    form_->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form_->setHorizontalSpacing(10); form_->setVerticalSpacing(6);
    step_ = combo("httpStep");
    type_ = combo("httpRequestType", {"No request", "Custom JSON", "SimpleAUHost"});
    method_ = combo("httpMethod", {"POST", "PUT", "PATCH"});
    url_ = new QLineEdit; url_->setObjectName("httpUrl"); url_->setPlaceholderText("https://example.com/cue");
    url_->setMaxLength(std::numeric_limits<int>::max());
    body_ = new QPlainTextEdit; body_->setObjectName("httpJsonBody"); body_->setFixedHeight(86);
    body_->setStyleSheet("font-family: 'Menlo', 'Consolas', monospace;");
    body_->setTabChangesFocus(true); body_->setPlaceholderText("{}"); body_->installEventFilter(this);
    preset_ = combo("httpTunePreset", presets);
    const auto options = [](const char* name, const QStringList& values) {
        auto* box = combo(name);
        for (const auto& value : values) box->addItem(title(value), value);
        return box;
    };
    root_ = options("httpTuneRoot", roots); scale_ = options("httpTuneScale", scales);
    letter_ = options("httpTuneLetter", letters); accidental_ = options("httpTuneAccidental", accidentals);
    form_->addRow("Step", step_); form_->addRow("Request", type_);
    form_->addRow("Preset", preset_); form_->addRow("Root", root_); form_->addRow("Scale", scale_);
    form_->addRow("Note", letter_); form_->addRow("Accidental", accidental_);
    form_->addRow("Method", method_); form_->addRow("URL", url_); form_->addRow("JSON body", body_);
    for (int i = 0; i < form_->rowCount(); ++i) {
        auto* label = qobject_cast<QLabel*>(form_->itemAt(i, QFormLayout::LabelRole)->widget());
        label->setProperty("tone", "secondary"); label->setMinimumWidth(64); label->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    }
    hint_ = new QLabel; hint_->setObjectName("httpPreview"); hint_->setTextFormat(Qt::PlainText); hint_->setWordWrap(true);
    hint_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred); form_->addRow(hint_);
    auto* buttons = new QHBoxLayout; buttons->setSpacing(4);
    add_ = new QPushButton(" Add request"); add_->setObjectName("addHttpRequest"); add_->setIcon(theme::icon(theme::Icon::Plus));
    host_ = new QPushButton("Host…"); host_->setObjectName("httpHostSettings");
    host_->setToolTip("Set the SimpleAUHost URL and access token for this computer in Outputs.");
    connect(host_, &QPushButton::clicked, this, &HttpCueEditor::hostSettingsRequested);
    test_ = new QPushButton("Test HTTP"); test_->setObjectName("testHttpRequest");
    for (auto* b : {add_, host_, test_}) { theme::setRole(b, "ghost"); b->setCursor(Qt::PointingHandCursor); b->setFocusPolicy(Qt::TabFocus); }
    buttons->addWidget(add_); buttons->addStretch(); buttons->addWidget(host_); buttons->addWidget(test_); form_->addRow(buttons);
    add_->setToolTip("Send another request after the previous one succeeds.");
    test_->setToolTip("Send all HTTP requests for this cue now, without sending MIDI or moving the playhead.");
    connect(test_, &QPushButton::clicked, this, &HttpCueEditor::testRequested);
    connect(add_, &QPushButton::clicked, this, [this] {
        finish();
        steps_.push_back({{"POST", "", "{}"}, false, true});
        showStep(static_cast<int>(steps_.size()) - 1);
        url_->setFocus();
    });
    connect(step_, &QComboBox::activated, this, &HttpCueEditor::showStep);
    connect(type_, &QComboBox::activated, this, [this](int type) {
        const int index = step_->currentIndex();
        if (type == None) {
            steps_.erase(steps_.begin() + index);
            if (steps_.empty()) steps_.push_back({});
            showStep(std::min(index, static_cast<int>(steps_.size()) - 1));
        } else if (type == Custom) {
            // Switching a guided action to raw JSON exposes both POSTs without
            // changing the saved cue. Keep raw steps editable when navigating.
            if (steps_[index].request.method.empty()) steps_[index].request = {"POST", "", "{}"};
            steps_[index].custom = true;
            if (steps_[index].apply) {
                steps_[index].apply = false;
                steps_.insert(steps_.begin() + index + 1, Step{tuneRequest(ApplyKey), false, true});
            }
            showStep(index);
            return;
        } else {
            updateFields();
            readStep();
            finish();
            return;
        }
        emit edited();
        finish();
    });
    for (auto* box : {method_, preset_, root_, scale_, letter_, accidental_})
        connect(box, &QComboBox::activated, this, [this] { updateFields(); readStep(); finish(); });
    connect(url_, &QLineEdit::textChanged, this, &HttpCueEditor::readStep);
    connect(url_, &QLineEdit::editingFinished, this, &HttpCueEditor::finish);
    connect(body_, &QPlainTextEdit::textChanged, this, [this] {
        if (loading_) return;
        // toPlainText() changes nonbreaking spaces inside JSON strings.
        steps_[step_->currentIndex()].request.body = body_->document()->toRawText().replace(QChar::ParagraphSeparator, '\n').toStdString();
        readStep();
    });
    setRequests({}, {});
}
void HttpCueEditor::setSimpleAUHost(const QString& url, const QString& error) {
    hostUrl_ = url;
    hostError_ = error;
    const auto& r = steps_[step_->currentIndex()].request;
    if (r.simpleAUHost) {
        const QSignalBlocker block(url_);
        url_->setText(tune::actionUrl(r, hostUrl_));
        url_->setCursorPosition(0);
    }
    updatePreview();
}
void HttpCueEditor::setRequests(const std::string& markerId, const std::vector<HttpRequest>& requests) {
    if (!steps_.empty() && markerId_ == markerId) {
        // A MIDI or timing edit on this cue must not discard an unfinished JSON
        // draft. An undo or an external change to the requests does replace it.
        if (stored_ == requests) return;
        if (this->requests() == requests) { stored_ = requests; return; }
    }
    markerId_ = markerId;
    stored_ = requests;
    steps_.clear();
    for (std::size_t i = 0; i < requests.size(); ++i) {
        const bool apply = isKeyPair(requests, i);
        steps_.push_back({requests[i], apply});
        if (apply) ++i;
    }
    if (steps_.empty()) steps_.push_back({});
    showStep(0);
}
std::vector<HttpRequest> HttpCueEditor::requests() const {
    std::vector<HttpRequest> result;
    for (const auto& step : steps_) {
        if (!step.request.method.empty()) result.push_back(step.request);
        if (step.apply) result.push_back(tuneRequest(ApplyKey));
    }
    return result;
}
QString HttpCueEditor::error() const {
    for (std::size_t i = 0; i < steps_.size(); ++i) {
        if (steps_[i].request.method.empty()) continue;
        const auto error = httpRequestError(steps_[i].request);
        if (!error.isEmpty()) return steps_.size() == 1 ? error : QString("Step %1 · %2").arg(i + 1).arg(error);
    }
    return {};
}
QString HttpCueEditor::stepLabel(int index) const {
    const auto& step = steps_[index];
    return QString("%1/%2 · %3").arg(index + 1).arg(steps_.size()).arg(actionSummary(step.request, step.apply));
}
void HttpCueEditor::showStep(int index) {
    loading_ = true;
    step_->clear();
    for (int i = 0; i < static_cast<int>(steps_.size()); ++i) step_->addItem(stepLabel(i));
    step_->setCurrentIndex(index);
    type_->setItemText(None, steps_.size() > 1 ? "Remove this request" : "No request");
    const auto& step = steps_[index]; const auto& r = step.request;
    QJsonObject values;
    const int preset = presetFor(r, values);
    type_->setCurrentIndex(r.method.empty() ? None : (step.custom || preset < 0) ? Custom : SimpleAUHost);
    preset_->setCurrentIndex(step.apply || preset < 0 ? SetKey : preset);
    const auto choose = [&values](QComboBox* box, const char* field) {
        box->setCurrentIndex(std::max(0, box->findData(values.value(field).toString())));
    };
    choose(root_, "root"); choose(scale_, "scaleMode"); choose(letter_, "noteLetter"); choose(accidental_, "accidental");
    method_->setCurrentText(r.method.empty() ? "POST" : QString::fromStdString(r.method));
    url_->setText(tune::actionUrl(r, hostUrl_)); url_->setCursorPosition(0);
    body_->setPlainText(r.method.empty() ? "{}" : QString::fromStdString(r.body));
    updateFields();
    loading_ = false;
    updatePreview();
}
void HttpCueEditor::updateFields() {
    const bool custom = type_->currentIndex() == Custom, tune = type_->currentIndex() == SimpleAUHost;
    const int preset = preset_->currentIndex();
    form_->setRowVisible(step_, steps_.size() > 1);
    for (auto* field : std::initializer_list<QWidget*>{method_, url_, body_}) form_->setRowVisible(field, custom);
    form_->setRowVisible(preset_, tune);
    form_->setRowVisible(root_, tune && (preset == SetKey || preset == StageKey));
    form_->setRowVisible(scale_, tune && (preset == SetKey || preset == StageKey || preset == Scale));
    form_->setRowVisible(letter_, tune && preset == Letter);
    form_->setRowVisible(accidental_, tune && preset == Accidental);
    add_->setVisible(custom || tune); test_->setVisible(custom || tune);
    host_->setVisible(tune || steps_[step_->currentIndex()].request.simpleAUHost);
    form_->setRowVisible(hint_, custom || tune);
}
void HttpCueEditor::readStep() {
    if (loading_) return;
    auto& step = steps_[step_->currentIndex()];
    if (type_->currentIndex() == SimpleAUHost) {
        const int preset = preset_->currentIndex();
        step = {tuneRequest(preset, root_->currentData().toString(), scale_->currentData().toString(),
                           letter_->currentData().toString(), accidental_->currentData().toString()), preset == SetKey};
    } else if (type_->currentIndex() == Custom) {
        // Inspecting a preset as JSON is harmless. Editing it makes this a
        // literal request, which must never inherit the host's bearer token.
        step.request.simpleAUHost = false;
        host_->hide();
        step.request.method = method_->currentText().toStdString();
        step.request.url = url_->text().trimmed().toStdString();
        step.custom = true;
    }
    if (steps_.size() > 1) step_->setItemText(step_->currentIndex(), stepLabel(step_->currentIndex()));
    updatePreview();
    emit edited();
}
void HttpCueEditor::updatePreview() {
    const auto problem = error();
    const auto& step = steps_[step_->currentIndex()];
    step_->setToolTip(step_->currentText());
    const bool valid = problem.isEmpty() && !step.request.method.empty();
    const auto actions = requests();
    const bool missingConnection = !hostError_.isEmpty() && tune::usesConnection(actions);
    test_->setEnabled(valid && !missingConnection); add_->setEnabled(valid);
    hint_->setStyleSheet(QString("color: %1; font-size: 11px;").arg(theme::css(valid && !missingConnection ? theme::secondary : theme::danger)));
    QString hint = problem;
    if (!problem.isEmpty() && !stored_.empty()) hint += "\nPlayback still uses the last saved HTTP settings.";
    if (valid && missingConnection) hint = hostError_;
    else if (valid && type_->currentIndex() == SimpleAUHost) {
        hint = "SimpleAUHost · " + QUrl(hostUrl_).authority();
        if (step.apply) hint += "\nStages the key, then applies it on success.";
        else if (preset_->currentIndex() == StageKey || preset_->currentIndex() >= Scale)
            hint += "\nUse Apply staged key to make it live.";
    } else if (valid && step.request.simpleAUHost) {
        hint = "Uses SimpleAUHost. Editing this request detaches it from the host and its token.";
    } else if (valid) hint = "Content-Type: application/json";
    hint_->setText(hint);
    QStringList details;
    if (valid) for (const auto& r : actions)
        details << (QString::fromStdString(r.method) + " " + tune::actionUrl(r, hostUrl_) + "\n" + QString::fromStdString(r.body)).toHtmlEscaped();
    const QString setup = step.request.simpleAUHost ? "Check SimpleAUHost → Setup → Companion on the host Mac. Use Host… for LAN settings." : "";
    hint_->setToolTip(details.isEmpty() ? QString() : setup + "<pre>" + details.join("\n\n") + "</pre>");
}
void HttpCueEditor::finish() {
    if (!loading_) emit editingFinished();
}
bool HttpCueEditor::eventFilter(QObject* object, QEvent* event) {
    if (object == body_ && event->type() == QEvent::FocusOut && static_cast<QFocusEvent*>(event)->reason() != Qt::PopupFocusReason) finish();
    return QWidget::eventFilter(object, event);
}
}
