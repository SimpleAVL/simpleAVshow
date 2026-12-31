#pragma once
#include "app/Osc.h"
#include "core/Transport.h"
#include <QThread>
#include <unordered_map>

namespace sav {
// The only consumer of the OSC queue. The controller joins it before swapping shows.
class OscOutput : public QThread {
    Q_OBJECT
public:
    explicit OscOutput(Transport& transport) : transport_(transport) {}
    ~OscOutput() override { stop(); }
    void arm(const Show& show, const osc::Console& console);
    void stop();
    static QString test(const OscAction& action, const osc::Console& console);
signals:
    void message(QString text);
private:
    struct Cue { QString name; osc::Packet packet; };
    Transport& transport_;
    std::unordered_map<int, Cue> cues_;
    void run() override;
};
}
