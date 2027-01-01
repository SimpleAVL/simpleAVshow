#include "app/OscCueEditor.h"
#include "app/Controller.h"
#include "app/Theme.h"
#include <QComboBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <algorithm>
#include <limits>

namespace sav {
namespace {
enum Type { None, Custom, GrandMA3 };
QLineEdit* field(const char* name, const QString& placeholder) {
    auto* edit = new QLineEdit;
    edit->setObjectName(name);
    edit->setMaxLength(std::numeric_limits<int>::max());
    edit->setPlaceholderText(placeholder);
    return edit;
}
QSpinBox* number(const char* name, int maximum) {
    auto* box = new QSpinBox;
    box->setObjectName(name);
    box->setRange(1, maximum);
    return box;
}
QLabel* note() {
    auto* label = new QLabel;
    label->setWordWrap(true);
    label->setTextFormat(Qt::PlainText);
    label->setProperty("tone", "muted");
    label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    return label;
}
}

OscCueEditor::OscCueEditor(Controller& controller, QWidget* parent) : QGroupBox("OSC", parent), controller_(controller) {
    setObjectName("oscCueEditor");
    form_ = new QFormLayout(this);
    form_->setContentsMargins(0, 0, 0, 0);
    form_->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    form_->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form_->setHorizontalSpacing(10); form_->setVerticalSpacing(6);
    type_ = new QComboBox; type_->setObjectName("oscMessageType");
    type_->addItems({"No message", "Custom OSC", "grandMA3 · Goto cue"});
    type_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    type_->setMinimumContentsLength(10);
    host_ = field("oscHost", "192.0.2.34");
    port_ = number("oscPort", 65535);
    address_ = field("oscAddress", "/scene/go");
    arguments_ = field("oscArguments", R"(7 0.5 "Front wash")");
    cue_ = field("grandMA3Cue", "4.5");
    sequence_ = number("grandMA3Sequence", std::numeric_limits<int>::max());
    form_->addRow("Action", type_);
    form_->addRow("Cue", cue_); form_->addRow("Sequence", sequence_);
    form_->addRow("IP address", host_); form_->addRow("UDP port", port_);
    form_->addRow("Address", address_); form_->addRow("Arguments", arguments_);
    for (int i = 0; i < form_->rowCount(); ++i) {
        auto* label = qobject_cast<QLabel*>(form_->itemAt(i, QFormLayout::LabelRole)->widget());
        label->setProperty("tone", "secondary"); label->setMinimumWidth(64);
        label->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    }
    help_ = note();
    help_->setText("Separate values with spaces. Use 1 for an integer, 1.0 for a float, \"text\", true or false. Leave blank for no arguments.");
    form_->addRow(help_);
    preview_ = note(); preview_->setObjectName("oscPreview");
    preview_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    form_->addRow(preview_);
    auto* buttons = new QHBoxLayout;
    settings_ = new QPushButton("Console…"); settings_->setObjectName("oscConsoleSettings");
    settings_->setToolTip("Change the grandMA3 destination for all presets on this computer.");
    test_ = new QPushButton("Test OSC"); test_->setObjectName("testOscMessage");
    test_->setToolTip("Send only this OSC message now. This can trigger the actual lighting cue.");
    for (auto* b : {settings_, test_}) {
        theme::setRole(b, "ghost"); b->setCursor(Qt::PointingHandCursor); b->setFocusPolicy(Qt::TabFocus);
    }
    buttons->addWidget(settings_); buttons->addStretch(); buttons->addWidget(test_); form_->addRow(buttons);
    connect(settings_, &QPushButton::clicked, this, &OscCueEditor::consoleSettingsRequested);
    connect(test_, &QPushButton::clicked, this, &OscCueEditor::testRequested);
    const auto changed = [this] { if (!loading_) { updatePreview(); emit edited(); } };
    const auto finish = [this] { if (!loading_) emit editingFinished(); };
    for (auto* edit : {host_, address_, arguments_, cue_}) {
        connect(edit, &QLineEdit::textChanged, this, changed);
        connect(edit, &QLineEdit::editingFinished, this, finish);
    }
    for (auto* box : {port_, sequence_}) {
        // Only inspector fields defer typing so a whole number makes one undo step.
        // In Outputs, each digit must update the Apply button immediately.
        box->setKeyboardTracking(false);
        connect(box, &QSpinBox::valueChanged, this, changed);
        connect(box, &QSpinBox::valueChanged, this, finish);
    }
    connect(&controller_, &Controller::grandMA3Changed, this, &OscCueEditor::updatePreview);
    connect(type_, &QComboBox::activated, this, [this](int type) {
        if (type == GrandMA3 && !hasGrandMA3Draft_) {
            suggestGrandMA3();
            hasGrandMA3Draft_ = true;
        }
        updateFields();
        emit edited();
        emit editingFinished();
    });
    setAction({}, {});
}
void OscCueEditor::suggestGrandMA3() {
    // Match the Cues list: time first, then insertion order for simultaneous cues.
    const auto& markers = controller_.project.show.markers;
    const auto current = std::find_if(markers.begin(), markers.end(), [this](const Marker& m) { return m.id == markerId_; });
    if (current == markers.end()) return;
    auto previous = markers.end();
    for (auto it = markers.begin(); it != markers.end(); ++it) {
        if (it->time > current->time || (it->time == current->time && it >= current)) continue;
        if (std::holds_alternative<GrandMA3Goto>(it->osc) && (previous == markers.end() || it->time >= previous->time))
            previous = it;
    }
    if (previous == markers.end()) return;

    // Increment just the whole part so 4.001 becomes 5.001 exactly. Never wrap to cue 1.
    const auto& go = std::get<GrandMA3Goto>(previous->osc);
    const auto cue = QString::fromStdString(go.cue);
    const auto whole = cue.section('.', 0, 0);
    const int next = whole.toInt() + 1;
    const QSignalBlocker blockCue(cue_), blockSequence(sequence_);
    cue_->setText(next > 999999 ? QString() : QString::number(next) + cue.mid(whole.size()));
    sequence_->setValue(go.sequence);
}
void OscCueEditor::setAction(const std::string& markerId, const OscAction& action) {
    // Keep an incomplete draft while the operator edits another output on this cue.
    if (!markerId.empty() && markerId == markerId_) {
        if (stored_ == action) return;
        if (this->action() == action) { stored_ = action; updatePreview(); return; }
    }
    markerId_ = markerId;
    stored_ = action;
    loading_ = true;
    const auto* go = std::get_if<GrandMA3Goto>(&action);
    hasGrandMA3Draft_ = go != nullptr;
    const auto* message = std::get_if<OscMessage>(&action);
    type_->setCurrentIndex(go ? GrandMA3 : message ? Custom : None);
    cue_->setText(go ? QString::fromStdString(go->cue) : "1");
    sequence_->setValue(go ? go->sequence : 1);
    host_->setText(message ? QString::fromStdString(message->host) : "127.0.0.1");
    port_->setValue(message ? message->port : 8000);
    address_->setText(message ? QString::fromStdString(message->address) : QString());
    arguments_->setText(message ? QString::fromStdString(message->arguments) : QString());
    updateFields();
    loading_ = false;
}
OscAction OscCueEditor::action() const {
    if (type_->currentIndex() == GrandMA3) return GrandMA3Goto{cue_->text().trimmed().toStdString(), sequence_->value()};
    if (type_->currentIndex() == Custom) return OscMessage{host_->text().trimmed().toStdString(), port_->value(),
        address_->text().trimmed().toStdString(), arguments_->text().toStdString()};
    return {};
}
QString OscCueEditor::error() const {
    // A show can be edited before the show computer's console is set up.
    return type_->currentIndex() == None ? QString() : osc::prepare(action()).error;
}
void OscCueEditor::updateFields() {
    const bool custom = type_->currentIndex() == Custom, go = type_->currentIndex() == GrandMA3;
    for (auto* w : std::initializer_list<QWidget*>{host_, port_, address_, arguments_, help_}) form_->setRowVisible(w, custom);
    form_->setRowVisible(cue_, go); form_->setRowVisible(sequence_, go);
    form_->setRowVisible(preview_, custom || go);
    settings_->setVisible(go); test_->setVisible(custom || go);
    updatePreview();
}
void OscCueEditor::updatePreview() {
    const auto draft = action();
    const auto& console = controller_.grandMA3();
    const auto packet = osc::prepare(draft, console);
    const bool valid = packet.error.isEmpty();
    test_->setEnabled(valid);
    preview_->setStyleSheet(QString("color: %1; font-size: 11px;").arg(theme::css(valid ? theme::secondary : theme::danger)));
    QString text = packet.error;
    if (valid) {
        auto host = packet.host.toString();
        if (host.contains(':')) host = "[" + host + "]";
        text = QString("UDP · %1:%2 · ").arg(host).arg(packet.port);
        if (const auto* go = std::get_if<GrandMA3Goto>(&draft)) text += console.address() + "\n" + osc::command(*go);
        else text += packet.tags.size() == 1 ? "No arguments" : "Types " + QString::fromLatin1(packet.tags);
    } else if (!std::holds_alternative<std::monostate>(stored_) && !error().isEmpty()) {
        text += "\nPlayback still uses the last saved OSC settings.";
    }
    preview_->setText(text);
}

QGroupBox* grandMA3Settings(Controller& controller) {
    auto* group = new QGroupBox("grandMA3 · OSC");
    group->setObjectName("grandMA3Settings");
    auto* form = new QFormLayout(group);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    auto* instructions = note();
    instructions->setText("In grandMA3, enable OSC input and set Receive Command to Yes. Match the UDP port and prefix. Use Test OSC in a cue to send the actual command.");
    form->addRow(instructions);
    const auto& active = controller.grandMA3();
    auto* host = field("grandMA3Host", "127.0.0.1"); host->setText(active.host); group->setFocusProxy(host);
    auto* port = number("grandMA3Port", 65535); port->setValue(active.port);
    auto* prefix = field("grandMA3Prefix", "Optional, e.g. gma3"); prefix->setText(active.prefix);
    form->addRow("IP address", host); form->addRow("UDP port", port); form->addRow("Prefix", prefix);
    auto* apply = new QPushButton("Apply connection"); apply->setObjectName("applyGrandMA3");
    apply->setAutoDefault(false); apply->setCursor(Qt::PointingHandCursor);
    form->addRow("", apply);
    auto* feedback = note(); feedback->setObjectName("grandMA3Feedback"); form->addRow(feedback);
    const auto input = [host, port, prefix] {
        return osc::Console{host->text().trimmed(), port->value(), prefix->text().trimmed()};
    };
    const auto refresh = [input, apply, feedback, &controller] {
        const auto next = input();
        const auto error = next.error();
        const bool changed = next != controller.grandMA3();
        apply->setEnabled(error.isEmpty() && changed);
        feedback->setStyleSheet("color: " + theme::css(!error.isEmpty() ? theme::danger : changed ? theme::warning : theme::secondary));
        feedback->setText(!error.isEmpty() ? error : next.address() + (changed
            ? " · Apply to update all grandMA3 cues on this computer." : " · Used by all grandMA3 cues on this computer."));
    };
    QObject::connect(host, &QLineEdit::textChanged, group, refresh);
    QObject::connect(prefix, &QLineEdit::textChanged, group, refresh);
    QObject::connect(port, &QSpinBox::valueChanged, group, refresh);
    QObject::connect(apply, &QPushButton::clicked, group, [port, input, refresh, &controller] {
        port->interpretText();
        controller.configureGrandMA3(input());
        refresh();
    });
    refresh();
    return group;
}
}
