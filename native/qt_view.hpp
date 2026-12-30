#pragma once
#include "desktop.hpp"
#include <QtCore/QFile>
#include <QtCore/QPointer>
#include <QtCore/QTimer>
#include <QtCore/QVariant>
#include <QtGui/QPainter>
#include <QtSvg/QSvgRenderer>
#include <QtWidgets/QAbstractButton>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QScrollBar>
#include <QtWidgets/QVBoxLayout>
#include <cmath>
#include <memory>
#include <cstdint>

namespace scriba::ui {
inline QString text(const std::string& s) { return QString::fromUtf8(s.data(), s.size()); }
inline std::string utf8(const QString& s) { return s.toUtf8().toStdString(); }
inline QString value(const Tokens& t, const char* k) { return text(t.at(k)); }
inline QColor color(const Tokens& t, const char* k) { return QColor(value(t,k)); }
inline QWidget* widget(uintptr_t ptr) {
    if (!ptr) throw std::invalid_argument("widget inválido");
    return reinterpret_cast<QWidget*>(ptr);
}

inline QColor mix(QColor a, QColor b, double t) {
    auto channel = [t](int x, int y) { return int(std::nearbyint(x+(y-x)*t)); };
    return QColor(channel(a.red(),b.red()), channel(a.green(),b.green()), channel(a.blue(),b.blue()));
}

inline void toggle(uintptr_t ptr, const Tokens& t, double knob) {
    auto w = widget(ptr);
    QPainter p(w);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(mix(color(t,"border"),color(t,"accent"),knob));
    p.drawRoundedRect(1,1,40,20,10,10);
    p.setBrush(Qt::white);
    p.drawEllipse(6 + int(18*knob),5,12,12);
}

inline void check(uintptr_t ptr, const Tokens& t, double fill) {
    auto w = static_cast<QAbstractButton*>(widget(ptr));
    QPainter p(w);
    p.setRenderHint(QPainter::Antialiasing);
    auto f = std::clamp(fill,0.,1.);
    QRectF rect(1,(w->height()-18)/2.,18,18);
    const int radius = value(t,"radius_sm").toInt();
    p.setPen(QPen(mix(color(t,"border_strong"),color(t,"ok"),f),1.6));
    p.setBrush(color(t,"field"));
    p.drawRoundedRect(rect,radius,radius);
    if (f > .02) {
        p.setOpacity(f);
        p.setPen(QPen(color(t,"ok"),2.2,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
        auto c = rect.center();
        auto bend = c+QPointF(-.06*18,.22*18);
        p.drawLine(c+QPointF(-.30*18,.02*18),bend);
        p.drawLine(bend,c+QPointF(.30*18,-.22*18));
        p.setOpacity(1);
    }
    if (!w->text().isEmpty()) {
        p.setPen(color(t,w->isEnabled() ? "text" : "faint"));
        p.drawText(QRectF(27,0,w->width()-27,w->height()), Qt::AlignVCenter|Qt::AlignLeft, w->text());
    }
}

struct Region { std::string name; int x,width; };
inline std::vector<Region> regions(const std::string& mode, bool status, bool camera) {
    if (mode == "idle") return {{"rec",8,150}};
    if (mode != "recording" || status) return {};
    std::vector<Region> r{{"split",231,24},{"stop",262,26},{"discard",294,26},
                          {"spk_minus",141,18},{"spk_count",159,18},{"spk_plus",177,18}};
    if (camera) r.push_back({"print",198,26});
    return r;
}

class Pill {
    std::map<std::string,std::unique_ptr<QSvgRenderer>> icons;
    QString directory;
    void draw(QPainter& p, const char* name, const std::string& shade, QRect rect, int size) {
        auto& icon = icons[std::string(name)+shade];
        if (!icon) {
            QFile file(directory + "/" + QString::fromLatin1(name) + ".svg");
            if (!file.open(QIODevice::ReadOnly)) return;
            auto svg = file.readAll().replace("#212121", QByteArray::fromStdString(shade));
            icon = std::make_unique<QSvgRenderer>(svg);
        }
        auto c = rect.center();
        icon->render(&p,QRectF(c.x()-size/2.,c.y()-size/2.,size,size));
    }
public:
    explicit Pill(const std::string& dir) : directory(text(dir)) {}
    void paint(uintptr_t ptr, const Tokens& t, double zoom, const std::string& mode,
               const std::string& status, const std::string& elapsed, const std::string& hover,
               int speakers, bool committed, bool camera, bool flash, bool pulse) {
        QPainter p(widget(ptr));
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(color(t,"border"));
        p.setBrush(color(t,"surface"));
        p.drawRoundedRect(1,1,332,42,21,21);
        auto font = [&](int size) {
            QFont f;
            f.setFamilies({value(t,"font_family"),"Segoe UI Variable","Segoe UI","sans-serif"});
            f.setPointSize(std::max(1,int(std::nearbyint(size*zoom))));
            f.setBold(true);
            p.setFont(f);
        };
        if (mode == "idle") {
            auto rec = color(t,"rec");
            p.setPen(QPen(rec,2));
            p.setBrush(Qt::NoBrush);
            p.drawEllipse(15,14,16,16);
            p.setPen(Qt::NoPen);
            p.setBrush(rec);
            p.drawEllipse(19,18,8,8);
            p.setPen(hover=="rec" ? rec : color(t,"text"));
            font(10);
            p.drawText(44,0,200,44,Qt::AlignVCenter|Qt::AlignLeft,QStringLiteral("Gravar reunião"));
            return;
        }
        const bool processing = mode=="processing";
        p.setPen(Qt::NoPen);
        p.setBrush(color(t,processing ? "warn" : pulse ? "rec" : "rec_dim"));
        p.drawEllipse(16,16,12,12);
        p.setPen(color(t,"text"));
        font(12);
        p.drawText(44,0,150,44,Qt::AlignVCenter|Qt::AlignLeft,
                   text(processing || !status.empty() ? status : elapsed));
        if (processing || !status.empty()) return;
        for (const auto& button : regions(mode,false,camera)) {
            const auto& key = button.name;
            QRect rect(button.x,0,button.width,44);
            auto ink = hover==key ? "text" : "muted";
            if (key=="spk_minus" || key=="spk_plus") {
                font(13);
                p.setPen(color(t,ink));
                p.drawText(rect,Qt::AlignCenter,key=="spk_minus" ? QStringLiteral("−") : QStringLiteral("+"));
            } else if (key=="spk_count") {
                font(11);
                p.setPen(color(t,committed ? "text" : "muted"));
                p.drawText(rect,Qt::AlignCenter,QString::number(speakers));
            } else if (key=="print") draw(p,"camera",t.at(flash ? "ok" : ink),rect,17);
            else if (key=="split") draw(p,"cut",t.at(ink),rect,17);
            else if (key=="stop") draw(p,"stop",t.at(hover==key ? "rec" : "text"),rect,16);
            else draw(p,"dismiss",t.at(ink),rect,16);
        }
    }
};
}
