#include "detection.hpp"
#include <QCoreApplication>
#include <QTemporaryDir>

// All observations below are injected. This test never queries devices,
// running processes, accessibility permissions or real window titles.
int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    using namespace scriba::pure::detection;
    QTemporaryDir tmp;
    QFile config(tmp.filePath("config.toml"));
    if (!tmp.isValid() || !config.open(QIODevice::WriteOnly)) return 1;
    config.write("[detection]\ngrace_seconds = 4.0\nsplit_gap_seconds = 2.0\nbrowsers = 'chrome.exe'");
    config.close();
    const auto options = Options::load(tmp.path());
    if (options.grace != 4 || options.browsers != QStringList{"chrome"}) return 2;
    if (!teamsWindow("Daily | Acme | me@example.org | Microsoft Teams") ||
        teamsWindow("Chat | Ana | Acme | me@example.org | Microsoft Teams")) return 3;
    if (titleMatches("Meet", "Meeting") || !titleMatches("Meet", "MEET - 123")) return 4;
    if (browserMatches("msedgewebview2.exe", "msedge")) return 5;
#ifdef __APPLE__
    const QString chrome = "com.google.chrome.helper";
#else
    const QString chrome = "chrome.exe";
#endif
    State state;
    QStringList titles{"Meet - sprint"};
    auto poll = [&](double now, const QStringList& users) {
        return state.update(options, users, now, [&](const QString&) { return titles; });
    };
    if (!poll(0, {chrome}).isEmpty() || poll(2, {chrome}) != "Meet") return 6;
    titles.clear();
    if (poll(4, {chrome}) != "Meet" || poll(6, {}) != "Meet" ||
        poll(8, {}) != "Meet" || !poll(10, {}).isEmpty()) return 7;
    if (!poll(12, {chrome}).isEmpty() || !poll(14, {chrome}).isEmpty()) return 8;
    if (!poll(16, {"ms-teams.exe"}).isEmpty() || poll(18, {"ms-teams.exe"}) != "Teams")
        return 9;
    if (poll(20, {}) != "Teams" || poll(21, {"ms-teams.exe"}) != "Teams") return 10;
    if (!poll(23, {"zoom.exe"}).isEmpty() || poll(25, {"zoom.exe"}) != "Zoom") return 11;
}
