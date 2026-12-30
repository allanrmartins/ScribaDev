#pragma once
#include "meeting_db.hpp"
#include "pure_theme.hpp"
#include "desktop_state.hpp"
#include "qt_dialogs.hpp"
#include "vendor/toml.hpp"
#include <QtCore/QtCore>
#include <QtCore/private/qzipwriter_p.h>
#include <QtGui/QClipboard>
#include <QtGui/QCloseEvent>
#include <QtGui/QDesktopServices>
#include <QtGui/QScreen>
#include <QtWidgets/QApplication>
#include <QtWidgets/QDateEdit>
#include <QtWidgets/QTimeEdit>
#include <cstdio>
#include <functional>
#include <sstream>

namespace scriba::pure::log_detail {
inline constexpr int maxLines = 6000;

inline bool safeFile(const QString& path) {
    const QFileInfo info(path);
    return info.isFile() && !info.isSymLink();
}

inline QString logPath(const QString& profile) {
    const auto current = profile + "/scribadev.log";
    const auto legacy = profile + "/logs/scriba.log";
    return !safeFile(current) && safeFile(legacy) ? legacy : current;
}

inline QByteArray readData(const QString& path, qint64 limit = 4 * 1024 * 1024, bool tail = false) {
    QFile input(path);
    if (!safeFile(path) || !input.open(QIODevice::ReadOnly)) return {};
    if (input.size() <= limit) return input.read(limit);
    if (!tail || !input.seek(input.size() - limit)) return {};
    // Do not start a redacted export in the middle of a line or credential.
    auto data = input.read(limit);
    auto first = data.indexOf('\n');
    return first < 0 ? QByteArray{} : data.mid(first + 1);
}

struct Entry {
    int level = 20;
    QString text, date, time;
};

inline QList<Entry> parse(const QStringList& lines) {
    static const QRegularExpression header(
        R"(^(\d{2}/\d{2}/\d{4}|\d{4}-\d{2}-\d{2})[ T](\d{2}:\d{2}):\d{2}(?:[.,]\d+)?\s+(\w+))");
    static const QHash<QString,int> levels{
        {"DEBUG",10},{"INFO",20},{"WARNING",30},{"WARN",30},{"ERROR",40},{"CRITICAL",50}};
    QList<Entry> entries;
    for (const auto& line : lines) {
        auto match = header.match(line);
        if (!match.hasMatch()) {
            if (entries.isEmpty()) entries.append(Entry{20,line,{},{}});
            else entries.last().text += '\n' + line;
            continue;
        }
        auto date = match.captured(1);
        if (date.contains('-')) date = QDate::fromString(date,Qt::ISODate).toString("dd/MM/yyyy");
        entries.append(Entry{levels.value(match.captured(3).toUpper(),20),line,date,match.captured(2)});
    }
    return entries;
}

inline QList<Entry> readTail(const QString& path, bool& truncated) {
    truncated = false;
    QFile input(path);
    if (!safeFile(path) || !input.open(QIODevice::ReadOnly))
        return {{20,"(sem log ainda — aparece após a primeira execução)",{},{}}};
    if (!input.size()) return {{20,"(log vazio)",{},{}}};
    qint64 pos = input.size();
    QList<QByteArray> chunks;
    int count = 0;
    constexpr qint64 block = 64 * 1024;
    while (pos && count <= maxLines && chunks.size() < 128) {
        const auto length = std::min(block,pos);
        pos -= length;
        if (!input.seek(pos)) break;
        auto chunk = input.read(length);
        count += int(chunk.count('\n'));
        chunks.prepend(chunk);
    }
    auto lines = QString::fromUtf8(chunks.join()).replace("\r\n","\n").split('\n');
    if (!lines.isEmpty() && lines.last().isEmpty()) lines.removeLast();
    truncated = lines.size() >= maxLines || pos > 0;
    if (pos && !lines.isEmpty()) lines.removeFirst();
    if (lines.size() > maxLines) lines.remove(0,lines.size() - maxLines);
    return parse(lines);
}

// Keep the diagnostic useful without copying whole databases, model keys,
// transcripts, meeting notes or screenshots into a support attachment.
class Scrubber {
    QHash<QString,QString> aliases;
    QHash<QString,int> counts;
    QStringList terms;
    QList<QRegularExpression> patterns;
public:
    void add(QString value, const QString& kind) {
        value = value.simplified();
        const auto key = value.toCaseFolded();
        if (value.size() < 3 || aliases.contains(key)) return;
        aliases.insert(key,kind == "usuario" ? "[usuario]" :
                       "[" + kind + "-" + QString::number(++counts[kind]) + "]");
        terms << value;
    }
    void database(const QString& path, const QList<QPair<QByteArray,QString>>& queries) {
        if (!safeFile(path)) return;
        sqlite3* raw = nullptr;
        const int result = sqlite3_open_v2(path.toUtf8().constData(), &raw,
                                           SQLITE_OPEN_READONLY | SQLITE_OPEN_NOMUTEX, nullptr);
        std::unique_ptr<sqlite3,decltype(&sqlite3_close)> db(raw,&sqlite3_close);
        if (result != SQLITE_OK) return;
        for (const auto& query : queries) {
            sqlite3_stmt* row = nullptr;
            if (sqlite3_prepare_v2(raw,query.first.constData(),-1,&row,nullptr) != SQLITE_OK) continue;
            std::unique_ptr<sqlite3_stmt,decltype(&sqlite3_finalize)> guard(row,&sqlite3_finalize);
            while (sqlite3_step(row) == SQLITE_ROW) {
                const auto* field = reinterpret_cast<const char*>(sqlite3_column_text(row,0));
                if (field) add(QString::fromUtf8(field),query.second);
            }
        }
    }
    explicit Scrubber(const QString& profile) {
        add(QDir::home().dirName(),"usuario");
        add(qEnvironmentVariable("USERNAME"),"usuario");
        add(qEnvironmentVariable("USER"),"usuario");
        database(profile + "/index.db",{
            {"SELECT DISTINCT name FROM participants","pessoa"},
            {"SELECT DISTINCT client FROM meetings","cliente"},
            {"SELECT DISTINCT title FROM meetings","reuniao"},
            {"SELECT DISTINCT meeting_title FROM meetings","reuniao"}});
        database(profile + "/timesheet.db",{
            {"SELECT name FROM clients","cliente"},
            {"SELECT alias FROM client_aliases","cliente"},
            {"SELECT DISTINCT client_text FROM entries","cliente"}});
    }
    void compile() {
        std::sort(terms.begin(),terms.end(),[](const auto& a,const auto& b){return a.size()>b.size();});
        QStringList group;
        qsizetype size = 0;
        for (const auto& term : terms) {
            auto escaped = QRegularExpression::escape(term);
            group << escaped;
            size += escaped.size();
            if (size > 5000) {
                patterns.append(QRegularExpression(group.join('|'),QRegularExpression::CaseInsensitiveOption));
                group.clear();
                size = 0;
            }
        }
        if (!group.isEmpty()) patterns.append(QRegularExpression(group.join('|'),QRegularExpression::CaseInsensitiveOption));
    }
    QString clean(QString text) const {
        static const QRegularExpression privateLine(
            R"((?im)^.*(?:authorization|bearer\s|api[_-]?key|hf_token|password|senha|secret|token\s*[:=]|dpapi:|keychain:|sk-[\w-]{8,}|gsk_\w{8,}|hf_\w{8,}|possível nova call sem ciclo de mic|vozes reconhecidas:).*$)");
        static const QRegularExpression user(R"((?i)([/\\](?:users|home)[/\\])[^/\\\r\n]+)");
        static const QRegularExpression email(R"([\w.%+-]+@[\w.-]+\.\w+)");
        text.replace(privateLine,"[linha protegida]").replace(user,"\\1[usuario]").replace(email,"[email]");
        for (const auto& pattern : patterns) {
            if (!pattern.isValid()) return "[conteúdo omitido]";
            auto matches = pattern.globalMatch(text);
            if (!matches.hasNext()) continue;
            QString out;
            qsizetype pos = 0;
            while (matches.hasNext()) {
                auto m = matches.next();
                out += text.mid(pos,m.capturedStart()-pos) + aliases.value(m.captured().toCaseFolded(),"[nome]");
                pos = m.capturedEnd();
            }
            text = out + text.mid(pos);
        }
        return text;
    }
};

inline QByteArray configSummary(const QString& profile) {
    // Rebuild the supported scalar fields. Unrecognized strings, inline
    // credentials, arrays, comments and multiline secrets are never copied.
    auto raw = readData(profile + "/config.toml");
    if (raw.isEmpty()) return {};
    try {
        auto cfg = toml::parse(raw.toStdString());
        toml::table output;
        for (const char* section : {"audio","detection","whisper","summary","diarization","timesheet","ui","output"}) {
            auto table = cfg[section].as_table();
            if (!table) continue;
            toml::table safe;
            for (auto&& [name,value] : *table) {
                const auto field = QString::fromStdString(std::string(name.str())).toLower();
                if (field.contains("key") || field.contains("token") || field.contains("password") ||
                    field.contains("secret") || field.contains("senha"))
                    safe.insert(name.str(),"***");
                else if (value.is_boolean() || value.is_integer() || value.is_floating_point())
                    safe.insert(name.str(),value);
                else if (value.is_string()) safe.insert(name.str(),"***");
            }
            output.insert(section,std::move(safe));
        }
        std::ostringstream out;
        out << output;
        return QByteArray::fromStdString(out.str());
    } catch (const std::exception&) {
        return "# Configuração inválida. Valores omitidos.\n";
    }
}

struct Meeting {
    QString dir;
    QJsonObject data;
    QDateTime modified;
};

inline QString exportZip(const QString& profile, const QString& recordings, QString destination) {
    Scrubber scrub(profile);
    Meeting failed, stuck;
    QStringList pending;
    static const QStringList processing{"recorded","transcribing","diarizing","transcribed","summarizing"};
    if (!recordings.isEmpty() && QDir(recordings).exists() && !QDir(recordings).isRoot()) {
        QDirIterator files(recordings,{"meta.json"},QDir::Files | QDir::NoSymLinks,QDirIterator::Subdirectories);
        while (files.hasNext()) {
            const auto info = files.nextFileInfo();
            auto meta = QJsonDocument::fromJson(readData(info.absoluteFilePath())).object();
            if (meta.isEmpty()) continue;
            for (auto field : {"title","meeting_title","teams_title","window_title"})
                scrub.add(meta[field].toString(),"reuniao");
            scrub.add(meta["client"].toString(),"cliente");
            const auto name = info.dir().dirName();
            if (name.contains(QRegularExpression("\\p{L}"))) scrub.add(name,"reuniao");
            const auto state = meta["status"].toString();
            const auto modified = info.lastModified();
            const auto dir = info.absolutePath();
            if (state == "failed" && (failed.dir.isEmpty() || modified > failed.modified))
                failed = {dir,meta,modified};
            if (processing.contains(state) && (stuck.dir.isEmpty() || modified < stuck.modified))
                stuck = {dir,meta,modified};
            if (processing.contains(state) || state == "recording" || state == "failed")
                pending << QString("%1  %2  lock=%3").arg(state,modified.toString(Qt::ISODate),
                    safeFile(dir + "/.lock") ? "sim" : "não");
        }
    }
    scrub.compile();
    if (destination.isEmpty()) destination = QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);
    if (destination.isEmpty() || !QDir(destination).exists()) destination = QDir::homePath();
    const auto stamp = QDateTime::currentDateTime().toString("yyyy-MM-dd_HH-mm-ss-zzz");
    const auto dest = QDir(destination).filePath("scribadev-diagnostico-" + stamp + ".zip");
    QTemporaryFile temp(dest + ".XXXXXX");
    if (!temp.open()) throw std::runtime_error(temp.errorString().toStdString());
    {
        QZipWriter zip(&temp);
        zip.setCompressionPolicy(QZipWriter::AlwaysCompress);
        auto add = [&](const QString& name,const QString& body) {
            zip.addFile(name,scrub.clean(body).toUtf8());
        };
        auto addLog = [&](const QString& name,const QString& path) {
            if (safeFile(path)) add(name,QString::fromUtf8(readData(path,8*1024*1024,true)));
        };
        addLog("logs/scribadev.log",profile + "/scribadev.log");
        const QDir logs(profile + "/logs");
        static const QRegularExpression known(R"(^(?:scriba(?:dev)?|hang|pip|relaunch|update)\.log(?:\.\d+)?$)");
        for (const auto& file : logs.entryInfoList(QDir::Files | QDir::NoSymLinks)) {
            if (known.match(file.fileName()).hasMatch() && file.fileName() != "scribadev.log")
                addLog("logs/" + file.fileName(),file.absoluteFilePath());
        }
        const auto version = QCoreApplication::applicationVersion();
        add("ambiente.txt",QString("ScribaDev %1\nQt %2\n%3\n%4\n").arg(version,qVersion(),
            QSysInfo::prettyProductName(),QSysInfo::currentCpuArchitecture()));
        const QStorageInfo disk(profile);
        add("maquina.txt",QString("Threads de CPU: %1\nEspaço livre: %2 MiB\n")
            .arg(QThread::idealThreadCount()).arg(disk.bytesAvailable() / 1048576));
        const auto config = configSummary(profile);
        if (!config.isEmpty()) zip.addFile("config.redacted.toml",config);
        auto addMeeting = [&](const Meeting& meeting,const QString& prefix) {
            if (meeting.dir.isEmpty()) return;
            QJsonObject safe;
            for (auto field : {"status","duration_seconds","started_at","ended_at","whisper_device",
                               "whisper_model","whisper_vad","whisper_fallback","error","test"}) {
                const auto value = meeting.data.value(field);
                if (value.isString()) safe.insert(field,scrub.clean(value.toString()));
                else if (value.isDouble() || value.isBool()) safe.insert(field,value);
            }
            zip.addFile(prefix+"meta.json",QJsonDocument(safe).toJson());
            for (auto file : {"process.log","hang.log"}) addLog(prefix+file,meeting.dir+"/"+file);
            if (safeFile(meeting.dir+"/.lock")) add(prefix+".lock","presente\n");
        };
        addMeeting(failed,"reuniao_com_falha/");
        addMeeting(stuck,"reuniao_travada/");
        if (!pending.isEmpty()) add("reunioes.txt",pending.join('\n'));
        zip.addFile("OFUSCACAO.txt",QStringLiteral(
            "Nomes conhecidos, e-mails e linhas com credenciais foram ofuscados. "
            "A lista de termos pode estar incompleta. Revise o conteúdo antes de compartilhar.\n"
            "Os logs são limitados aos últimos 8 MiB por arquivo. Áudio, notas, imagens e "
            "transcrições não fazem parte do diagnóstico.\n").toUtf8());
        zip.close();
        if (zip.status() != QZipWriter::NoError) throw std::runtime_error("Erro na gravação do ZIP.");
    }
    if (!temp.rename(dest)) throw std::runtime_error(temp.errorString().toStdString());
    temp.setAutoRemove(false);
    return dest;
}

inline uintptr_t address(QWidget* widget) { return reinterpret_cast<uintptr_t>(widget); }

class Check final : public QCheckBox {
    const Tokens& theme;
    QVariantAnimation animation;
    double fill = 0;
public:
    Check(const QString& label,const Tokens& colors,QWidget* parent)
        : QCheckBox(label,parent),theme(colors) {
        animation.setDuration(170);
        animation.setEasingCurve(QEasingCurve::OutCubic);
        connect(&animation,&QVariantAnimation::valueChanged,this,[this](const QVariant& value) {
            fill = value.toDouble();
            update();
        });
        connect(this,&QCheckBox::toggled,this,[this](bool on) {
            animation.stop();
            if (!isVisible()) { fill = on ? 1. : 0.; update(); return; }
            animation.setStartValue(fill);
            animation.setEndValue(on ? 1. : 0.);
            animation.start();
        });
    }
    QSize sizeHint() const override {
        return QCheckBox::sizeHint().expandedTo({31+fontMetrics().horizontalAdvance(text()),24});
    }
    QSize minimumSizeHint() const override { return sizeHint(); }
    bool hitButton(const QPoint& point) const override { return rect().contains(point); }
    void paintEvent(QPaintEvent*) override { ui::check(address(this),theme,fill); }
};

class Window final : public QWidget {
    Tokens theme;
    QString profile, recordings;
    QList<Entry> entries;
    bool truncated = false;
    int matches = 0, selected = -1, level = 0;
    QTimer tick, findDelay, renderDelay, geometryDelay;
    Check *automatic, *day, *since;
    QDateEdit* date;
    QTimeEdit* time;
    ui::Handles controls;
    QLineEdit* find;
    QTextEdit* view;
    QLabel *counter, *status;
    struct Stamp {
        QString path;
        QDateTime changed;
        qint64 size = -1;
        bool operator==(const Stamp&) const = default;
    } last;
    struct Result { QString zip, error; };

    Stamp stamp() const {
        QFileInfo info(logPath(profile));
        return {info.filePath(),info.lastModified(),info.size()};
    }
    template<class T> T* control(const char* key) const {
        return static_cast<T*>(ui::widget(controls.at(key)));
    }
    QPushButton* button(const char* key) const { return control<QPushButton>(key); }
    QWidget* filter(Check* toggle, QDateTimeEdit* editor) {
        auto container = new QWidget(this);
        auto layout = new QHBoxLayout(container);
        layout->setContentsMargins(0,0,0,0);
        layout->setSpacing(6);
        editor->setEnabled(false);
        editor->setFocusPolicy(Qt::StrongFocus);
        editor->installEventFilter(this);
        layout->addWidget(toggle);
        layout->addWidget(editor,1);
        connect(toggle,&QCheckBox::toggled,this,[this,editor](bool enabled) {
            editor->setEnabled(enabled);
            renderDelay.start();
        });
        connect(editor,&QDateTimeEdit::dateTimeChanged,this,[this]{ renderDelay.start(); });
        return container;
    }
    bool eventFilter(QObject* watched,QEvent* event) override {
        if (event->type() == QEvent::Wheel && (watched == date || watched == time) &&
            !static_cast<QWidget*>(watched)->hasFocus()) {
            event->ignore();
            return true;
        }
        return QWidget::eventFilter(watched,event);
    }
    void saveGeometryState() const {
        if (profile.isEmpty() || isMaximized() || isMinimized()) return;
        auto path = profile + "/state.json";
        auto doc = QJsonDocument::fromJson(readData(path));
        if (QFileInfo::exists(path) && !doc.isObject()) return;
        auto state = doc.object();
        auto windows = state["_geom_qt"].toObject();
        windows["qt_log"] = QJsonArray{x(),y(),width(),height()};
        state["_geom_qt"] = windows;
        auto bytes = QJsonDocument(state).toJson();
        QSaveFile output(path);
        if (output.open(QIODevice::WriteOnly) && output.write(bytes) == bytes.size()) output.commit();
    }
    void moveEvent(QMoveEvent* e) override {
        QWidget::moveEvent(e);
        if (!profile.isEmpty() && isVisible()) geometryDelay.start();
    }
    void resizeEvent(QResizeEvent* e) override {
        QWidget::resizeEvent(e);
        if (!profile.isEmpty() && isVisible()) geometryDelay.start();
    }
    void closeEvent(QCloseEvent* e) override {
        tick.stop();
        geometryDelay.stop();
        saveGeometryState();
        QWidget::closeEvent(e);
    }
    void jump(int delta) {
        if (!matches) return;
        selected = (selected + delta + matches) % matches;
        ui::selectLog(address(view),selected);
        counter->setText(QString("%1/%2").arg(selected+1).arg(matches));
    }
    void search() {
        findDelay.stop();
        const auto term = find->text().trimmed();
        matches = ui::findLog(address(view),term.toStdString(),theme);
        selected = 0;
        if (matches) jump(0);
        else {
            auto cursor = view->textCursor();
            cursor.clearSelection();
            view->setTextCursor(cursor);
            counter->setText(term.isEmpty() ? QString{} : QString("0/0"));
        }
    }
    void render(bool follow = false) {
        renderDelay.stop();
        const auto requested = day->isChecked() ? date->date().toString("dd/MM/yyyy") : QString{};
        const auto minimum = since->isChecked() ? time->time().toString("HH:mm") : QString{};
        std::vector<std::pair<int,std::string>> filtered;
        filtered.reserve(size_t(entries.size()));
        for (const auto& entry : entries) {
            if (entry.level < level || (!requested.isEmpty() && requested != entry.date) ||
                (!minimum.isEmpty() && entry.time < minimum)) continue;
            filtered.emplace_back(entry.level,entry.text.toStdString());
        }
        ui::renderLog(address(view),address(status),theme,filtered,int(entries.size()),truncated ? maxLines : 0);
        search();
        if (follow) {
            view->moveCursor(QTextCursor::End);
            view->ensureCursorVisible();
        }
    }
    void reload(const Stamp& current) {
        last = current;
        entries = readTail(last.path,truncated);
        render(automatic->isChecked() && find->text().trimmed().isEmpty());
    }
    void cycle() {
        level = level == 0 ? 30 : level == 30 ? 40 : 0;
        button("_level_btn")->setText(level == 30 ? "Nível: Avisos+" : level == 40 ? "Nível: Erros" : "Nível: Tudo");
        render();
    }
    void exportReport(bool report) {
        auto watcher = new QFutureWatcher<Result>(this);
        auto promise = std::make_shared<QPromise<Result>>();
        promise->start();
        button("_export_btn")->setEnabled(false);
        button("_report_btn")->setEnabled(false);
        status->setText("Preparando diagnóstico…");
        connect(watcher,&QFutureWatcher<Result>::finished,this,[this,watcher,report] {
            const auto result = watcher->result();
            watcher->deleteLater();
            button("_export_btn")->setEnabled(true);
            button("_report_btn")->setEnabled(true);
            if (!result.zip.isEmpty()) {
                status->setText("Diagnóstico salvo: " + result.zip);
                QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(result.zip).absolutePath()));
            } else status->setText("Falha ao exportar: " + result.error);
            if (!report) return;
            // The browser URL is sent to GitHub immediately. Include only
            // technical counts, never raw logs, file paths or user text.
            int errors = 0;
            for (const auto& entry : entries) if (entry.level >= 40) ++errors;
            QString body = QString("**O que aconteceu**\nErro em uso (reportado pela janela de Log)\n\n"
                                   "**Ambiente**\nScribaDev %1 · Qt %2\n\n"
                                   "**Detalhe do erro**\n%3 erro(s) no log recente.\n\n")
                                   .arg(QCoreApplication::applicationVersion(),qVersion()).arg(errors);
            if (!result.zip.isEmpty()) body += "Revise e anexe o diagnóstico " + QFileInfo(result.zip).fileName();
            QUrl url("https://github.com/allanrmartins/ScribaDev/issues/new");
            QUrlQuery query;
            query.addQueryItem("title","[erro] Erro em uso (reportado pela janela de Log)");
            query.addQueryItem("body",body);
            url.setQuery(query);
            if (QDesktopServices::openUrl(url))
                status->setText(result.zip.isEmpty() ? "Abri a página da issue. Não foi possível gerar o ZIP."
                    : "Abri a página da issue. Revise o diagnóstico antes de anexar " + QFileInfo(result.zip).fileName());
            else status->setText("Não foi possível abrir o GitHub. " + result.zip);
        });
        watcher->setFuture(promise->future());
        QThreadPool::globalInstance()->start([promise,root = profile,rec = recordings] {
            Result result;
            try { result.zip = exportZip(root,rec,{}); }
            catch (const std::exception& error) { result.error = QString::fromUtf8(error.what()); }
            catch (...) { result.error = "Erro desconhecido"; }
            promise->addResult(result);
            promise->finish();
        });
    }
public:
    Window(QWidget* owner,const Tokens& colors,double zoom,QString root,QString rec)
        : QWidget(owner,Qt::Window), theme(colors), profile(std::move(root)), recordings(std::move(rec)) {
        setWindowTitle("ScribaDev — Log");
        setMinimumSize(640,380);
        setGeometry(visibleRect({120,120,960,600}));
        if (!profile.isEmpty()) {
            const auto state = QJsonDocument::fromJson(readData(profile+"/state.json")).object();
            const auto dimensions = state["_geom_qt"].toObject()["qt_log"].toArray();
            if (dimensions.size() == 4) {
                QRect saved(dimensions[0].toInt(), dimensions[1].toInt(), dimensions[2].toInt(), dimensions[3].toInt());
                for (auto screen : QGuiApplication::screens()) {
                    if (screen->availableGeometry().contains(saved.topLeft())) { setGeometry(visibleRect(saved)); break; }
                }
            }
        }
        automatic = new Check("auto-atualizar",theme,this);
        automatic->setChecked(true);
        day = new Check("Dia",theme,this);
        since = new Check("Hora ≥",theme,this);
        date = new QDateEdit(QDate::currentDate(),this);
        date->setCalendarPopup(true);
        date->setDisplayFormat("dd/MM/yyyy");
        time = new QTimeEdit(QTime(0,0),this);
        time->setDisplayFormat("HH:mm");
        auto dateBox = filter(day,date);
        auto timeBox = filter(since,time);
        controls = ui::Dialog(address(this),theme,zoom).log(address(automatic),address(dateBox),address(timeBox));
        find = control<QLineEdit>("_find");
        counter = control<QLabel>("_count");
        status = control<QLabel>("_status");
        status->setTextFormat(Qt::PlainText);
        view = control<QTextEdit>("_view");
        button("_copy_btn")->setIcon(icon("copy"));
        button("_open_btn")->setIcon(icon("folder"));
        button("_prev_btn")->setIcon(icon("chevron-up"));
        button("_next_btn")->setIcon(icon("chevron-down"));
        connect(button("_copy_btn"),&QPushButton::clicked,this,[this] {
            QApplication::clipboard()->setText(view->toPlainText());
            status->setText("Conteúdo exibido copiado para a área de transferência.");
        });
        connect(button("_open_btn"),&QPushButton::clicked,this,[this] {
            QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(logPath(profile)).absolutePath()));
        });
        connect(button("_export_btn"),&QPushButton::clicked,this,[this]{ exportReport(false); });
        connect(button("_report_btn"),&QPushButton::clicked,this,[this]{ exportReport(true); });
        connect(button("_level_btn"),&QPushButton::clicked,this,[this]{ cycle(); });
        connect(button("_prev_btn"),&QPushButton::clicked,this,[this]{ if (findDelay.isActive()) search(); else jump(-1); });
        connect(button("_next_btn"),&QPushButton::clicked,this,[this]{ if (findDelay.isActive()) search(); else jump(1); });
        connect(find,&QLineEdit::returnPressed,button("_next_btn"),&QPushButton::click);
        for (auto timer : {&findDelay,&renderDelay,&geometryDelay}) {
            timer->setSingleShot(true);
            timer->setInterval(250);
        }
        connect(find,&QLineEdit::textChanged,this,[this]{ findDelay.start(); });
        connect(&findDelay,&QTimer::timeout,this,[this]{ search(); });
        connect(&renderDelay,&QTimer::timeout,this,[this]{ render(); });
        connect(&geometryDelay,&QTimer::timeout,this,[this]{ saveGeometryState(); });
        connect(&tick,&QTimer::timeout,this,[this] {
            if (!isVisible() || !automatic->isChecked() || !find->text().trimmed().isEmpty() ||
                view->textCursor().hasSelection()) return;
            const auto current = stamp();
            if (current != last) reload(current);
        });
        if (!profile.isEmpty()) {
            reload(stamp());
            tick.start(2000);
        }
    }

    void compare(const std::function<void(QWidget*,const QString&)>& grab) {
        // Use the original capture date only in the visual fixture. The
        // interactive log initializes this optional filter with today's date.
        const QSignalBlocker freezeDate(date);
        date->setDate(QDate(2026,12,29));
        const auto parsed = parse({"18/03/2026 09:15:30 ERROR Falha", "  Detalhe",
                                   "2026-03-19 10:30:10 WARNING Aviso", "2026-03-19 10:40:00 INFO Ok"});
        if (parsed.size()!=3 || !parsed.first().text.endsWith("\n  Detalhe") ||
            parsed.first().level!=40 || parsed[1].date!="19/03/2026" || parsed[1].time!="10:30")
            throw std::runtime_error("Agrupamento de entradas de log incorreto");
        entries = {{10,"Preparando <modelo> & \"áudio\"",{},{}},{20,"Gravação em andamento",{},{}},
                   {30,"Aviso de teste",{},{}},{40,"Erro de teste\n  Detalhes do erro",{},{}}};
        auto capture = [&](const QString& name) {
            show();
            qApp->processEvents();
            if (auto focus = qApp->focusWidget()) focus->clearFocus();
            qApp->processEvents();
            grab(this,name);
            hide();
        };
        render();
        capture("log");
        find->setText("erro");
        search();
        jump(1);
        if (counter->text() != "2/2") throw std::runtime_error("Busca no log incorreta");
        capture("log-search");
        find->clear();
        cycle();
        if (!view->toPlainText().contains("Aviso de teste") ||
            view->toPlainText().contains("Gravação em andamento"))
            throw std::runtime_error("Filtro de avisos incorreto");
        capture("log-warnings");
    }
};
} // namespace scriba::pure::log_detail

namespace scriba::pure {
inline QWidget* desktopLog(QWidget* owner,const Tokens& theme,double zoom,
                           const QString& profile,const QString& recordings) {
    return new log_detail::Window(owner,theme,zoom,profile,recordings);
}
inline void verifyLog(const Tokens& theme,double zoom,
                      const std::function<void(QWidget*,const QString&)>& grab) {
    log_detail::Window test(nullptr,theme,zoom,{},{});
    test.compare(grab);
}
inline QString exportDiagnosticZip(const QString& profile,const QString& recordings,
                                   const QString& destinationDir = {}) {
    return log_detail::exportZip(profile,recordings,destinationDir);
}
} // namespace scriba::pure
