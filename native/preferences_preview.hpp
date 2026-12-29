#pragma once

#include "pure_theme.hpp"
#include "qt_view.hpp"
#include <QtGui/QMouseEvent>
#include <QtGui/QStyleHints>
#include <QtWidgets/QFrame>
#include <functional>

namespace scriba::pure::detail {

class ThemeCard final : public QFrame {
    const QString key;
    const double scale;
    const std::function<void(QString)> pick;
    QLabel *dot=nullptr,*heading=nullptr,*subtitle=nullptr;

    QString sizeRule(double pt) const {
        return QString("font-size:%1pt;").arg(qMax(1,int(std::nearbyint(pt*scale))));
    }
    static QLabel* label(QString text,QString style={}) {
        auto item=new QLabel(text);
        item->setTextFormat(Qt::PlainText);
        item->setStyleSheet(style);
        return item;
    }
    QWidget* miniature(const Tokens& palette) const {
        auto c=[&](const char* k){return ui::value(palette,k);};
        const auto xs=sizeRule(7),xxs=sizeRule(6);
        const auto normal="color:"+c("text")+";",subdued="color:"+c("muted")+";";
        const auto accent="background:"+c("accent")+";color:"+c("on_accent")+";";
        auto root=new QFrame;
        root->setObjectName("miniRoot");
        root->setStyleSheet("#miniRoot {background:"+c("bg")+";border:1px solid "+c("border_strong")+";border-radius:7px;}");
        auto v=new QVBoxLayout(root);
        v->setContentsMargins(7,6,7,7);
        v->setSpacing(4);

        auto head=new QHBoxLayout;
        head->setSpacing(3);
        head->addWidget(label("ScribaDev",normal+"font-weight:bold;"+xs));
        head->addStretch(1);
        const auto pill=xxs+"padding:1px 5px;border-radius:4px;";
        head->addWidget(label("Notas",accent+pill));
        head->addWidget(label("Log","background:"+c("surface")+";"+normal+pill));
        v->addLayout(head);

        auto call=new QFrame;
        call->setObjectName("miniCall");
        call->setStyleSheet("#miniCall {background:"+c("surface")+";border-radius:5px;}");
        auto line=new QHBoxLayout(call);
        line->setContentsMargins(6,4,6,4);
        line->setSpacing(5);
        line->addWidget(label("Nenhuma ligação",subdued+xxs));
        line->addStretch(1);
        line->addWidget(label("● Gravar",accent+xxs+"font-weight:bold;padding:2px 6px;border-radius:4px;"));
        v->addWidget(call);
        v->addWidget(label("46 reuniões · 17h59 · 11 clientes",subdued+xxs));

        auto notes=new QFrame;
        notes->setObjectName("miniNotes");
        notes->setStyleSheet("#miniNotes {background:"+c("surface")+";border:1px solid "+c("accent")+";border-radius:5px;}");
        auto items=new QVBoxLayout(notes);
        items->setContentsMargins(7,5,7,6);
        items->setSpacing(3);
        items->addWidget(label("Notas · recentes",normal+"font-weight:bold;"+xxs));
        items->addWidget(label("Nota 1",normal+xs));
        items->addWidget(label("Nota 2",normal+xs));
        v->addWidget(notes);
        return root;
    }
    void mousePressEvent(QMouseEvent* event) override {
        if (event->button()==Qt::LeftButton) pick(key);
        else QFrame::mousePressEvent(event);
    }
    void keyPressEvent(QKeyEvent* event) override {
        if (event->key()==Qt::Key_Return || event->key()==Qt::Key_Space) pick(key);
        else QFrame::keyPressEvent(event);
    }
public:
    ThemeCard(QString slug,double zoom,std::function<void(QString)> onPick)
        : key(slug),scale(zoom),pick(std::move(onPick)) {
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::StrongFocus);
        dot=label("");
        if (key.isEmpty()) {
            setObjectName("autoopt");
            auto h=new QHBoxLayout(this);
            h->setContentsMargins(12,9,12,9);
            h->setSpacing(9);
            h->addWidget(dot);
            auto col=new QVBoxLayout;
            col->setSpacing(1);
            heading=label("Automático");
#ifdef __APPLE__
            subtitle=label("Segue o modo claro/escuro do macOS");
#else
            subtitle=label("Segue o modo claro/escuro do Windows");
#endif
            col->addWidget(heading);
            col->addWidget(subtitle);
            h->addLayout(col);
            h->addStretch(1);
        } else {
            setObjectName("tcard");
            const auto& palette=themePalette(key);
            auto v=new QVBoxLayout(this);
            v->setContentsMargins(9,8,9,9);
            v->setSpacing(6);
            auto top=new QHBoxLayout;
            heading=label(ui::value(palette,"label"));
            top->addWidget(heading);
            top->addStretch(1);
            top->addWidget(dot);
            v->addLayout(top);
            v->addWidget(miniature(palette));
        }
        setAccessibleName(heading->text());
    }
    void refresh(const Tokens& theme,const QString& selection) {
        auto c=[&](const char* k){return ui::value(theme,k);};
        bool selected=selection==key;
        auto edge=c(selected ? "accent" : "border");
        setStyleSheet("#"+objectName()+" {border:"+(selected ? "2" : "1")+"px solid "+edge+
                      ";border-radius:9px;background:"+c("surface")+";}");
        dot->setText(selected ? "●" : "○");
        dot->setStyleSheet("color:"+c(selected ? "accent" : "muted")+";"+sizeRule(key.isEmpty()?12:11));
        heading->setStyleSheet("color:"+c("text")+";font-weight:bold;"+sizeRule(key.isEmpty()?10:9.5));
        if (subtitle) subtitle->setStyleSheet("color:"+c("muted")+";"+sizeRule(8));
    }
};
}
