#include "pure_theme.hpp"
#include "tiny_plugin.hpp"
#include "preferences_model.hpp"
#include <QtCore/QTemporaryDir>
#include <QtCore/QSaveFile>
#include <QtCore/QRegularExpression>
#include <QtGui/QStyleHints>
#include <QtWidgets/QApplication>
#include <QtWidgets/QProgressDialog>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <cmath>

namespace scriba::pure {
static const std::map<QString,Tokens> palettes {
    {"vscode", {
        {"name","vscode"}, {"label","Escuro (VS Code)"}, {"dark","True"},
        {"bg","#1f1f1f"}, {"bg2","#26262b"}, {"surface","#252526"}, {"field","#2d2d2d"}, {"overlay","#2b2b2b"},
        {"border","#333333"}, {"border_strong","#454545"},
        {"text","#d4d4d4"}, {"muted","#9d9d9d"}, {"faint","#6e6e6e"},
        {"accent","#0e639c"}, {"accent_hover","#1177bb"}, {"accent_press","#0d5289"}, {"on_accent","#ffffff"},
        {"ok","#4ec9b0"}, {"warn","#d7ba7d"}, {"rec","#f14c4c"}, {"rec_dim","#7a2626"}, {"info","#3794ff"},
        {"highlight","#ffe14d"}, {"highlight_current","#ff8c1a"}, {"on_highlight","#1f1f1f"},
        {"code_bg","#181818"}, {"code_err","#f14c4c"},
        {"selection_bg","#264f78"}, {"selection_fg","#ffffff"},
        {"font_family","Inter"}, {"font_mono","Cascadia Code"}, {"font_size","9"}, {"font_size_small","8"},
        {"radius","6"}, {"radius_sm","4"},
    }},
    {"sublime", {
        {"name","sublime"}, {"label","Escuro (Sublime/Mariana)"}, {"dark","True"},
        {"bg","#2d3540"}, {"bg2","#333e4c"}, {"surface","#343d46"}, {"field","#3b4553"}, {"overlay","#343d46"},
        {"border","#3f4954"}, {"border_strong","#556071"},
        {"text","#d8dee9"}, {"muted","#a6accd"}, {"faint","#7a8aa0"},
        {"accent","#6699cc"}, {"accent_hover","#7aa8d6"}, {"accent_press","#5589bd"}, {"on_accent","#10151b"},
        {"ok","#99c794"}, {"warn","#fac761"}, {"rec","#ec5f67"}, {"rec_dim","#7a3236"}, {"info","#5fb3b3"},
        {"highlight","#fac761"}, {"highlight_current","#f9ae58"}, {"on_highlight","#2d3540"},
        {"code_bg","#232a33"}, {"code_err","#ec5f67"},
        {"selection_bg","#4e5a65"}, {"selection_fg","#ffffff"},
        {"font_family","Inter"}, {"font_mono","Cascadia Code"}, {"font_size","9"}, {"font_size_small","8"},
        {"radius","6"}, {"radius_sm","4"},
    }},
    {"claude", {
        {"name","claude"}, {"label","Escuro (Claude)"}, {"dark","True"},
        {"bg","#262624"}, {"bg2","#2d2a26"}, {"surface","#2f2e2b"}, {"field","#35342f"}, {"overlay","#2f2e2b"},
        {"border","#3d3a33"}, {"border_strong","#514c40"},
        {"text","#ece9e3"}, {"muted","#a39d91"}, {"faint","#736e62"},
        {"accent","#b85c3c"}, {"accent_hover","#c96442"}, {"accent_press","#a04f33"}, {"on_accent","#ffffff"},
        {"ok","#87a96b"}, {"warn","#d9a441"}, {"rec","#e5484d"}, {"rec_dim","#7a2f2c"}, {"info","#6a9ec9"},
        {"highlight","#f2c94c"}, {"highlight_current","#f2994a"}, {"on_highlight","#262624"},
        {"code_bg","#1f1e1c"}, {"code_err","#e5484d"},
        {"selection_bg","#4a3b2f"}, {"selection_fg","#ffffff"},
        {"font_family","Inter"}, {"font_mono","Cascadia Code"}, {"font_size","9"}, {"font_size_small","8"},
        {"radius","8"}, {"radius_sm","5"},
    }},
    {"light", {
        {"name","light"}, {"label","Claro"}, {"dark","False"},
        {"bg","#f4f6f8"}, {"bg2","#eef1f6"}, {"surface","#ffffff"}, {"field","#ffffff"}, {"overlay","#ffffff"},
        {"border","#dde1e6"}, {"border_strong","#b6bfca"},
        {"text","#1a1d21"}, {"muted","#586170"}, {"faint","#8a929e"},
        {"accent","#0067c0"}, {"accent_hover","#0078d4"}, {"accent_press","#005ba1"}, {"on_accent","#ffffff"},
        {"ok","#1a7f37"}, {"warn","#8a5d00"}, {"rec","#c9302f"}, {"rec_dim","#e5a3a2"}, {"info","#0067c0"},
        {"highlight","#ffd23f"}, {"highlight_current","#f08000"}, {"on_highlight","#1f1f1f"},
        {"code_bg","#eef1f5"}, {"code_err","#c9302f"},
        {"selection_bg","#cce4f7"}, {"selection_fg","#1f1f1f"},
        {"font_family","Inter"}, {"font_mono","Cascadia Code"}, {"font_size","9"}, {"font_size_small","8"},
        {"radius","6"}, {"radius_sm","4"},
    }},
};
const Tokens& themePalette(const QString& slug) { return palettes.at(slug); }
static QString foreground;
QString asset(const QString& path) {
    auto base=QCoreApplication::applicationDirPath();
#ifdef Q_OS_MACOS
    base+="/../Resources";
#endif
    return QDir(base).absoluteFilePath(path);
}

static QString svgFile(const QString& name, const QByteArray& data) {
    static QTemporaryDir cache;
    if (!cache.isValid()) return {};
    QFile f(cache.filePath(name+".svg"));
    if (!f.exists() && (!f.open(QFile::WriteOnly) || f.write(data)!=data.size())) return {};
    return f.fileName();
}
QIcon icon(const QString& name, const QString& color) {
    const auto col=color.isEmpty()?foreground:color;
    QFile f(asset("qt/icons/"+name+".svg"));
    if (!f.open(QFile::ReadOnly)) return {};
    return QIcon(svgFile(name+col.mid(1),f.readAll().replace("#212121",col.toUtf8())));
}
Tokens applyTheme(const QString& slug, double zoom) {
    auto t=palettes.at(palettes.count(slug)?slug:qApp->styleHints()->colorScheme()==Qt::ColorScheme::Dark?"vscode":"light");
    foreground=QString::fromStdString(t["text"]);
    for(auto key:{"font_size","font_size_small"})
        t[key]=std::to_string(std::max(1,int(std::nearbyint(std::stoi(t[key])*zoom))));
    t["field_radius"]=std::to_string(std::stoi(t["radius"])+3);
    t["ui"]=R"("Inter", "Segoe UI Variable", "Segoe UI", "sans-serif")";
    auto svg=[&](const char* key,int size,const QString& body,const char* token="text") {
        auto color=QString::fromStdString(t[token]);
        auto data=QString("<svg xmlns='http://www.w3.org/2000/svg' width='%1' height='%1'>%2</svg>").arg(size).arg(body.arg(color));
        t[key]=svgFile(key+color.mid(1),data.toUtf8()).toStdString();
    };
    svg("arrow_up",12,"<polygon points='3,8 9,8 6,3.5' fill='%1'/>");
    svg("arrow_dn",12,"<polygon points='3,4 9,4 6,8.5' fill='%1'/>");
    svg("cal_icon",16,"<g stroke='%1' stroke-width='1.3' fill='none'><rect x='2.2' y='3.4' width='11.6' height='10.4' rx='1.6'/><path d='M2.2 6.6H13.8'/><path d='M5.2 1.9V4.2M10.8 1.9V4.2' stroke-width='1.4' stroke-linecap='round'/></g>");
    svg("checked",16,"<polyline points='3.5,8.4 6.6,11.3 12.5,4.9' fill='none' stroke='%1' stroke-width='2' stroke-linecap='round' stroke-linejoin='round'/>","on_accent");
    svg("partial",16,"<line x1='4' y1='8' x2='12' y2='8' stroke='%1' stroke-width='2' stroke-linecap='round'/>","on_accent");
    QFont font;
    font.setFamilies({"Inter","Segoe UI Variable","Segoe UI","sans-serif"});
    font.setPointSize(std::stoi(t["font_size"]));
    qApp->setFont(font);
    qApp->setStyleSheet(QString::fromStdString(stylesheet(t)));
    auto pal=qApp->palette();
    for(auto role:{QPalette::Link,QPalette::LinkVisited}) pal.setColor(role,QColor(QString::fromStdString(t["accent"])));
    qApp->setPalette(pal);
    qApp->setWindowIcon(QIcon(asset("assets/scriba.ico")));
    return t;
}

QString modelPath(const QString& profile, const QString& model, QWidget* owner) {
    if (model=="tinyasr")
        return owner ? installTinyPlugin(profile,owner) : tiny::installed(profile);
    const auto env=qEnvironmentVariable("SCRIBA_WHISPER_MODEL");
    if (QFileInfo(env).isFile()) return env;
    if (QFileInfo(model).isAbsolute() && QFileInfo(model).isFile()) return model;
    static const QRegularExpression valid("^[a-zA-Z0-9_.-]+$");
    if (!valid.match(model).hasMatch()) return {};
    auto rel="models/ggml-"+model+".bin";
    auto local=QDir(profile).filePath(rel);
    if (QFileInfo(local).isFile()) return local;
    if (QFileInfo(asset(rel)).isFile()) return asset(rel);
    if (!owner || !QDir(profile).mkpath("models")) return {};
    QSaveFile out(local);
    if (!out.open(QIODevice::WriteOnly)) return {};
    QProgressDialog progress("Baixando modelo "+model+"…","Cancelar",0,0,owner);
    progress.setWindowModality(Qt::ApplicationModal);
    QNetworkAccessManager net;
    QNetworkRequest request(QUrl("https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-"+model+".bin"));
    request.setTransferTimeout(90000);
    auto reply=net.get(request);
    reply->setReadBufferSize(4*1024*1024);
    QEventLoop loop;
    QObject::connect(reply,&QNetworkReply::finished,&loop,&QEventLoop::quit);
    QObject::connect(&progress,&QProgressDialog::canceled,reply,&QNetworkReply::abort);
    QObject::connect(reply,&QNetworkReply::downloadProgress,&progress,[&](qint64 n,qint64 total){
        if(total>0) { progress.setMaximum(1000); progress.setValue(int(n*999/total)); }
    });
    bool header=false;
    detail::ModelIntegrity integrity(model);
    QObject::connect(reply,&QNetworkReply::readyRead,&loop,[&]{
        if (!header && reply->bytesAvailable()<4) return;
        if (!header && reply->peek(4)!="lmgg") { reply->abort(); return; }
        header=true;
        auto bytes=reply->readAll();
        integrity.append(bytes);
        if(out.write(bytes)!=bytes.size()) reply->abort();
    });
    loop.exec();
    if (!header || reply->error()) return {};
    if (!integrity.valid()) {
        qWarning("Falha na validação SHA-256 do modelo Whisper. Download descartado.");
        return {};
    }
    return out.commit()?local:QString{};
}
}
