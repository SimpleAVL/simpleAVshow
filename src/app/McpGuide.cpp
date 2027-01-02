#include "app/McpTools.h"
#include <QFile>
#include <algorithm>

namespace sav {
using namespace mcp;
namespace mcp {
QString DocChapter::read() const {
    QFile file(resource);
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
}
const std::vector<DocChapter>& docChapters() {
    static const std::vector<DocChapter> chapters{
        {"overview", ":/docs/README.md", "User manual overview and seven core rules"},
        {"getting-started", ":/docs/getting-started.md", "1. Getting started and interface tour"},
        {"editing-a-show", ":/docs/editing-a-show.md", "2. Editing a show, tracks, clips, text, and automation"},
        {"audio-and-outputs", ":/docs/audio-and-outputs.md", "3. Audio interfaces, routing, async media, and audience display"},
        {"cues-and-midi", ":/docs/cues-and-midi.md", "4. Holds, timed cues, MIDI, HTTP and OSC output"},
        {"running-a-show", ":/docs/running-a-show.md", "5. Running a show, Show mode, preflight, and fault recovery"},
        {"remote-control", ":/docs/remote-control.md", "6. Phone remote control"},
        {"saving-and-recovery", ":/docs/saving-and-recovery.md", "7. Saving .savshow, .savpack packages, autosave, and relinking"},
        {"agent-collaboration", ":/docs/agent-collaboration.md", "8. Agent chat (ACP) and MCP collaboration"},
        {"reference-and-troubleshooting", ":/docs/reference-and-troubleshooting.md", "9. Reference, shortcuts, health readouts, cache, and troubleshooting"},
        {"hardware-validation", ":/docs/hardware-validation.md", "Show-machine hardware validation checklist"}
    };
    return chapters;
}
const DocChapter* docChapter(const QString& topic) {
    const auto& chapters = docChapters();
    const auto match = std::find_if(chapters.begin(), chapters.end(), [&](const DocChapter& chapter) { return chapter.topic == topic; });
    return match == chapters.end() ? nullptr : &*match;
}
}

void McpServer::getAppGuide(const Call& call) {
    const auto& a = call.arguments;
    QJsonArray topicList;
    for (const auto& chapter : docChapters()) topicList.append(QJsonObject{{"topic", chapter.topic}, {"title", chapter.title}});

    const QString topic = a["topic"].toString().trimmed().toLower();
    const QString query = a["query"].toString().trimmed();
    if (!topic.isEmpty()) {
        const auto* chapter = docChapter(topic);
        if (!chapter) fail("Unknown guide topic: " + topic + ". Call get_app_guide without arguments to list topics.");
        call.finish(toolResult({{"topic", chapter->topic}, {"title", chapter->title}, {"content", chapter->read()}}));
        return;
    }
    if (query.isEmpty()) {
        const auto& overview = docChapters().front();
        call.finish(toolResult({{"topic", overview.topic}, {"title", overview.title}, {"topics", topicList}, {"content", overview.read()}}));
        return;
    }

    QJsonArray matches;
    const auto search = [&](const QStringList& terms) {
        for (const auto& chapter : docChapters()) {
            const QStringList lines = chapter.read().split('\n');
            for (qsizetype i = 0; i < lines.size() && matches.size() < 12; ++i) {
                if (!std::all_of(terms.begin(), terms.end(), [&](const QString& term) { return lines[i].contains(term, Qt::CaseInsensitive); })) continue;
                const auto start = std::max<qsizetype>(0, i - 1), end = std::min(lines.size() - 1, i + 2);
                matches.append(QJsonObject{{"topic", chapter.topic}, {"title", chapter.title}, {"line", static_cast<int>(i + 1)},
                    {"snippet", lines.mid(start, end - start + 1).join('\n').trimmed()}});
                i = end;
            }
        }
    };
    // The exact phrase first, then lines with all of its words.
    search({query});
    if (matches.isEmpty()) search(query.split(' ', Qt::SkipEmptyParts));
    call.finish(toolResult({{"query", query}, {"matches", matches}, {"topics", topicList}}));
}
}
