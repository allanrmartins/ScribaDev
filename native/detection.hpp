#pragma once
#include "speech.hpp"
#include "calls.hpp"
#include "vendor/toml.hpp"
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QMutex>
#include <QRegularExpression>
#include <QSet>

#ifdef _WIN32
#include <windows.h>
#elif defined(__APPLE__)
#include "mac_capture.hpp"
#include <ApplicationServices/ApplicationServices.h>
#endif

namespace scriba::pure::detection {
struct Options {
    QStringList apps{"teams", "zoom"};
    QStringList browsers{"chrome", "msedge", "firefox", "brave", "opera", "vivaldi"};
    QStringList titles{"Meet", "Microsoft Teams", "Zoom", "Webex"};
    double grace = 8., split = 3., maximum = 14400., poll = 2.;

    static Options load(const QString& profile) {
        Options o;
        QFile file(profile + "/config.toml");
        if (!file.exists()) return o;
        if (!file.open(QIODevice::ReadOnly)) throw std::runtime_error(file.errorString().toStdString());
        auto config = toml::parse(file.readAll().toStdString());
        auto d = config["detection"];
        auto list = [&](const char* key, QStringList& target) {
            const auto value = d[key].value<std::string>();
            if (!value) return;
            target.clear();
            for (const auto& item : QString::fromStdString(*value).split(',')) {
                auto expression = item.trimmed();
                if (!expression.isEmpty()) target << expression;
            }
        };
        list("apps", o.apps);
        list("browsers", o.browsers);
        list("browser_titles", o.titles);
        const auto legacy = QString::fromStdString(d["registry_key"].value_or(std::string{})).trimmed();
        if (!legacy.isEmpty()) o.apps << legacy;
        if (o.apps.isEmpty()) o.apps << "teams";
        for (auto& browser : o.browsers) {
            browser = browser.toLower();
            if (browser.endsWith(".exe")) browser.chop(4);
        }
        o.grace = std::clamp(d["grace_seconds"].value_or(o.grace), 0., 120.);
        o.split = std::clamp(d["split_gap_seconds"].value_or(o.split), 0., 60.);
        o.maximum = std::clamp(d["max_call_hours"].value_or(4.), 0.5, 24.) * 3600.;
        o.poll = std::clamp(d["poll_seconds"].value_or(o.poll), 0.5, 60.);
        return o;
    }
};

inline QString friendly(QString pattern) {
    for (auto name : {"Teams", "Zoom", "Meet", "Webex", "Slack", "Discord"})
        if (pattern.contains(name, Qt::CaseInsensitive)) return name;
    pattern = pattern.section('_', 0, 0).toLower();
    if (!pattern.isEmpty()) pattern[0] = pattern[0].toUpper();
    return pattern;
}

inline bool browserMatches(const QString& process, const QString& browser) {
#ifdef __APPLE__
    static const QHash<QString, QString> bundles{
        {"chrome", "com.google.chrome"}, {"msedge", "com.microsoft.edgemac"},
        {"firefox", "org.mozilla.firefox"}, {"brave", "com.brave.browser"},
        {"opera", "com.operasoftware"}, {"vivaldi", "com.vivaldi"}, {"safari", "com.apple.safari"}};
    const auto prefix = bundles.value(browser, browser);
    return process == prefix || process.startsWith(prefix + ".");
#else
    // Do not treat embedded msedgewebview2.exe as an Edge meeting.
    return process == browser + ".exe";
#endif
}

inline bool titleMatches(const QString& pattern, const QString& title) {
    QRegularExpression regex("(?<!\\w)" + QRegularExpression::escape(pattern) + "(?!\\w)",
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    return regex.match(title).hasMatch();
}

inline bool teamsWindow(QString title) {
    title = title.trimmed().toLower().remove(QRegularExpression("^\\(\\d+\\)\\s*"));
    auto parts = title.split(" | ");
    bool pinned = parts.last() == "pinned window";
    if (pinned) parts.removeLast();
    if (!parts.isEmpty() && parts.last() == "microsoft teams") parts.removeLast();
    qsizetype account = 0;
    while (account < parts.size() && !parts[account].contains('@')) ++account;
    const auto content = parts.mid(0, std::max<qsizetype>(0, account - 1));
    if (content.isEmpty()) return pinned;
    const auto& first = content.first();
    for (auto name : {"meeting join", "sharing control bar", "meeting compact view", "meeting controls",
                      "barra de controle de compartilhamento", "modo de exibição compacto"})
        if (first.startsWith(name)) return true;
    static const QSet<QString> navigation{
        "chat", "atividade", "activity", "equipes", "teams", "calendário", "calendar",
        "arquivos", "files", "chamadas", "calls", "comunidades", "communities", "feed",
        "aplicativos", "apps", "pessoas", "people", "copilot", "onedrive", "planner", ""};
    return content.size() == 1 && !navigation.contains(first);
}

// Only read titles from visible windows of the app using the microphone.
// On macOS AX is optional. Never prompt for permissions while polling.
inline QStringList windowTitles(const QString& process) {
#ifdef _WIN32
    struct Query {
        QString executable;
        QStringList titles;
        QHash<DWORD, bool> matches;
        static BOOL CALLBACK visit(HWND window, LPARAM param) {
            if (!IsWindowVisible(window)) return TRUE;
            auto& q = *reinterpret_cast<Query*>(param);
            DWORD pid = 0;
            GetWindowThreadProcessId(window, &pid);
            if (!pid || pid == GetCurrentProcessId()) return TRUE;
            if (!q.matches.contains(pid)) {
                auto handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
                if (!handle) return TRUE;
                wchar_t path[32768];
                DWORD length = 32768;
                const auto success = QueryFullProcessImageNameW(handle, 0, path, &length);
                CloseHandle(handle);
                q.matches.insert(pid, success &&
                    QFileInfo(QString::fromWCharArray(path, length)).fileName().toLower() == q.executable);
            }
            if (q.matches.value(pid)) {
                wchar_t buffer[2048];
                int size = GetWindowTextW(window, buffer, 2048);
                if (size > 0) q.titles << QString::fromWCharArray(buffer, size);
            }
            return TRUE;
        }
    } query{process, {}, {}};
    EnumWindows(Query::visit, reinterpret_cast<LPARAM>(&query));
    return query.titles;
#elif defined(__APPLE__)
    QStringList titles;
    if (!AXIsProcessTrusted()) return titles;
    using mac::send;
    mac::Obj pool(send<id>(send<id>(reinterpret_cast<id>(objc_getClass("NSAutoreleasePool")),
                                     "alloc"), "init"));
    auto workspace = send<id>(reinterpret_cast<id>(objc_getClass("NSWorkspace")), "sharedWorkspace");
    auto applications = send<id>(workspace, "runningApplications");
    auto count = send<unsigned long>(applications, "count");
    for (unsigned long index = 0; index < count; ++index) {
        auto app = send<id>(applications, "objectAtIndex:", index);
        auto bundle = send<id>(app, "bundleIdentifier");
        if (!bundle) continue;
        auto key = QString::fromUtf8(send<const char*>(bundle, "UTF8String")).toLower();
        if (process != key && !process.startsWith(key + ".")) continue;
        auto element = AXUIElementCreateApplication(send<pid_t>(app, "processIdentifier"));
        if (!element) continue;
        mac::Owned<AXUIElementRef> client(element);
        AXUIElementSetMessagingTimeout(element, 0.2f);
        CFTypeRef raw = nullptr;
        if (AXUIElementCopyAttributeValue(element, kAXWindowsAttribute, &raw) != kAXErrorSuccess) continue;
        mac::Owned<CFTypeRef> array(raw);
        if (CFGetTypeID(raw) != CFArrayGetTypeID()) continue;
        auto windows = static_cast<CFArrayRef>(raw);
        for (CFIndex i = 0; i < CFArrayGetCount(windows); ++i) {
            auto window = static_cast<AXUIElementRef>(const_cast<void*>(CFArrayGetValueAtIndex(windows, i)));
            AXUIElementSetMessagingTimeout(window, 0.2f);
            CFTypeRef value = nullptr;
            if (AXUIElementCopyAttributeValue(window, kAXTitleAttribute, &value) != kAXErrorSuccess) continue;
            mac::Owned<CFTypeRef> title(value);
            if (CFGetTypeID(value) == CFStringGetTypeID())
                titles << QString::fromCFString(static_cast<CFStringRef>(value));
        }
    }
    return titles;
#else
    return {};
#endif
}

struct Session {
    QString name, process, title;
    bool web = false;
};

struct State {
    Session current, pending;
    double since = 0., missing = -1.;
    template<class ReadTitles>
    QString update(const Options& o, const QStringList& users, double now, ReadTitles titles) {
        Session next;
        for (const auto& process : users) {
            for (const auto& app : o.apps) {
                if (!process.contains(app, Qt::CaseInsensitive)) continue;
                next = {friendly(app), process, {}, false};
                break;
            }
            if (!next.name.isEmpty()) break;
        }
        if (next.name.isEmpty()) {
            for (const auto& process : users) {
                for (const auto& browser : o.browsers) {
                    if (!browserMatches(process, browser)) continue;
                    // A validated call survives switching tabs until that
                    // browser releases the microphone.
                    if (current.web && current.process == process && missing < 0.) next = current;
                    else if (o.titles.isEmpty()) next = {friendly(browser), process, {}, true};
                    else for (const auto& title : titles(process)) {
                        for (const auto& pattern : o.titles)
                            if (titleMatches(pattern, title)) {
                                next = {friendly(pattern), process, title, true};
                                break;
                            }
                        if (!next.name.isEmpty()) break;
                    }
                    if (!next.name.isEmpty()) break;
                }
                if (!next.name.isEmpty()) break;
            }
        }
        Poll poll{};
        poll.idle = current.name.isEmpty();
        poll.grace = missing >= 0.;
        poll.active = !next.name.isEmpty();
        poll.different = current.process != next.process;
        poll.closed = !users.contains(current.process);
        poll.now = now;
        poll.deadline = missing + o.grace;
        poll.since = since;
        poll.maximum = o.maximum;
        poll.threshold = o.split;
        poll.gap = now - missing;
        auto action = poll.decide(false);
        if (action == ReadWindow) {
#ifdef _WIN32
            if (!current.web && current.name == "Teams")
                for (const auto& title : titles(current.process))
                    if (teamsWindow(title)) { poll.window = true; break; }
#endif
            action = poll.decide(true);
        } else if (action == ReadTitle) {
            poll.same = !next.title.isEmpty() && current.title == next.title;
            action = poll.decide(true);
        }
        if (action != Begin) pending = {};
        switch (action) {
        case Begin:
            if (pending.process != next.process || pending.name != next.name) {
                pending = next;
                return {};
            }
            since = now;
            pending = {};
            current = next;
            break;
        case Hold: missing = -1.; break;
        case Grace:
            if (o.grace > 0.) { missing = now; break; }
            [[fallthrough]];
        case Expire: case Timeout: case SplitOther: case SplitGap: case SplitSwitch:
            current = {};
            pending = next;
            missing = -1.;
            break;
        case Wait: break;
        default:
            current = next;
            missing = -1.;
        }
        return current.name;
    }
};
}

namespace scriba::pure {
class Detector {
    QMutex mutex;
    QElapsedTimer timer;
    detection::State state;
    QString profilePath;
    double nextPoll = 0.;
public:
    Detector() { timer.start(); }
    QString active(const QString& profile) {
        QMutexLocker lock(&mutex);
        if (profile != profilePath) {
            state = {};
            profilePath = profile;
            nextPoll = 0.;
        }
        const auto now = timer.elapsed() / 1000.;
        if (now < nextPoll) return state.current.name;
        try {
            auto options = detection::Options::load(profile);
            nextPoll = now + options.poll - 0.05;
            return state.update(options, microphoneUsers(), now, detection::windowTitles);
        } catch (const std::exception&) {
            // A temporary device or config failure is not a mic release.
            // Bound the hold if the audio service remains unavailable.
            nextPoll = now + 1.;
            if (state.missing < 0.) state.missing = now;
            if (now - state.missing > 8.) state = {};
            return state.current.name;
        }
    }
};
}
