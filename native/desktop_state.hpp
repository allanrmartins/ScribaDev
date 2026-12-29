#pragma once
#include "qt_view.hpp"
#include <QtCore/QDir>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QJsonArray>
#include <QtCore/QSaveFile>
#include <QtCore/QVariantAnimation>
#include <QtGui/QScreen>
#include <QtWidgets/QApplication>

namespace scriba::pure {
inline QString recordingsDefault(const QString& profile) {
#ifdef Q_OS_WIN
    Q_UNUSED(profile)
    return "C:/temp/scribadev/gravacoes";
#else
    return profile+"/gravacoes";
#endif
}

inline QRect visibleRect(QRect bounds) {
    auto screen=QGuiApplication::screenAt(bounds.center());
    if(!screen)screen=QGuiApplication::primaryScreen();
    if(!screen)return bounds;
    auto area=screen->availableGeometry();
    bounds.setSize(bounds.size().boundedTo(area.size()));
    bounds.moveLeft(qBound(area.x(),bounds.x(),area.right()-bounds.width()+1));
    bounds.moveTop(qBound(area.y(),bounds.y(),area.bottom()-bounds.height()+1));
    return bounds;
}

class RememberGeometry final:public QObject {
    QWidget* window;
    QString file,key;
    QTimer save;
    QJsonObject state()const {
        QFile f(file);
        if(!f.open(QIODevice::ReadOnly))return {};
        return QJsonDocument::fromJson(f.readAll()).object();
    }
    void persist(){
        if(!window->isVisible()||window->isMinimized()||window->isMaximized())return;
        auto obj=state();
        if(obj.isEmpty()&&QFileInfo(file).size()>2)return;
        auto map=obj["_geom_qt"].toObject();
        auto b=window->geometry();
        map[key]=QJsonArray{b.x(),b.y(),b.width(),b.height()};
        obj["_geom_qt"]=map;
        QSaveFile target(file);
        auto data=QJsonDocument(obj).toJson();
        if(target.open(QFile::WriteOnly)&&target.write(data)==data.size())target.commit();
    }
    bool eventFilter(QObject*,QEvent* e)override{
        if(e->type()==QEvent::Move||e->type()==QEvent::Resize)save.start(600);
        if(e->type()==QEvent::Close)persist();
        return false;
    }
public:
    RememberGeometry(QWidget* w,QString profile,QString name,QRect bounds)
        :QObject(w),window(w),file(profile+"/state.json"),key(name){
        auto a=state()["_geom_qt"][key].toArray();
        if(a.size()==4&&a[2].toInt()>0&&a[3].toInt()>0)bounds=QRect(a[0].toInt(),a[1].toInt(),a[2].toInt(),a[3].toInt());
        w->setGeometry(visibleRect(bounds));
        save.setSingleShot(true);
        connect(&save,&QTimer::timeout,this,[this]{persist();});
        w->installEventFilter(this);
    }
};

class ToggleSwitch final:public QAbstractButton {
    Tokens theme;
    QVariantAnimation animation;
    double position=0;
public:
    explicit ToggleSwitch(const Tokens& t):theme(t) {
        setCheckable(true);setFixedSize(42,22);setCursor(Qt::PointingHandCursor);
        animation.setDuration(120);
        connect(&animation,&QVariantAnimation::valueChanged,this,[this](QVariant v){position=v.toDouble();update();});
        connect(this,&QAbstractButton::toggled,this,[this](bool checked){
            animation.stop();animation.setStartValue(position);animation.setEndValue(checked?1.:0.);animation.start();
        });
    }
    void settle(){animation.setCurrentTime(animation.duration());}
    void paintEvent(QPaintEvent*)override{ui::toggle(reinterpret_cast<uintptr_t>(this),theme,position);}
};
}
