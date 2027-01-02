#pragma once
#include <QColor>
#include <QIcon>
#include <QString>

class QApplication;
class QFormLayout;
class QLabel;
class QListWidget;
class QPainter;
class QPushButton;
class QWidget;

// Flat, compact look shared by every editor surface: one dark canvas, structure from
// hairlines instead of nested boxes, quiet section titles, and controls that show state
// (colored dots, accent when active) rather than describing it in text.
namespace sav::theme {
inline const QColor background{"#131417"};   // Base canvas.
inline const QColor surface{"#17181b"};      // Side panes (library, inspector, chat).
inline const QColor field{"#1e2023"};        // Inputs and resting buttons.
inline const QColor hover{"#26282c"};
inline const QColor pressed{"#2e3035"};
inline const QColor hairline{"#25272b"};
inline const QColor selection{"#1f2a35"};    // Accent-tinted row selection.
inline const QColor accent{"#7db3e6"};
inline const QColor accentDim{"#22303d"};
inline const QColor success{"#5ccc85"};
inline const QColor warning{"#fca81f"};
inline const QColor danger{"#f56154"};
inline const QColor dangerDim{"#3a1f1e"};
inline const QColor text{"#ebebec"};
inline const QColor secondary{"#a2a3a5"};
inline const QColor muted{"#737476"};

// Track-kind colors used by the timeline and the inspector header.
inline const QColor picture{"#6f93e8"};
inline const QColor asyncAudio{"#4cbfa6"};
inline const QColor audio{"#ab8ddb"};
inline const QColor cue{"#e3b85c"};         // Cues that hold.
inline const QColor timedCue{"#8fc1f2"};    // Cues that playback passes without stopping.

enum class Icon { Play, Pause, Stop, Plus, Minus, Display, Lock, Chat, Close, Folder, NewFolder, Up, Fit, ChevronDown };

// Fusion with flat chevrons and checkboxes, the dark palette, and the system UI font.
void apply(QApplication& app);
QString styleSheet();
QIcon icon(Icon kind, const QColor& color = secondary, int size = 16);
// Cue symbols, the same on the timeline, in lists and on the phone remote: a flag with pause bars holds,
// one with a play triangle does not. Solid symbols send MIDI, HTTP or OSC; outlined ones send nothing.
inline const QColor& cueColor(bool hold) { return hold ? cue : timedCue; }
void paintCue(QPainter& p, const QRectF& rect, bool hold, bool sends, const QColor& color);
QIcon cueIcon(bool hold, bool sends);
// The same symbol as an <img> for rich-text labels.
QString cueImage(bool hold, bool sends);
// A small filled circle for state indicators on buttons.
QIcon dot(const QColor& color);
QWidget* hairlineWidget(bool vertical = false);
// Button roles map to stylesheet variants: "primary", "danger", "ghost", or empty for secondary.
void setRole(QPushButton* button, const char* role);
// A button that Tab reaches but a click does not focus, so Space keeps controlling playback.
QPushButton* button(const QString& text, const char* objectName = nullptr, const char* role = nullptr);
// The compact form of the inspector and its cue editors. Its rows have quiet labels of one width.
QFormLayout* compactForm(QWidget* parent = nullptr);
void addRow(QFormLayout* form, const QString& label, QWidget* field);
// Quiet explanatory text.
QLabel* note(const QString& text = {});
// Title on the first line, remaining lines rendered smaller and muted.
void useTwoLineRows(QListWidget* list);
// Color as "#rrggbb" for inline style sheets and rich text.
inline QString css(const QColor& color) { return color.name(QColor::HexRgb); }
}
