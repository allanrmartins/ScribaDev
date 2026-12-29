#pragma once
#include "qt_pages.hpp"
#include <QtGui/QActionGroup>
#include <QtGui/QPixmap>
#include <QtWidgets/QMenu>

namespace scriba::ui {

// The receiving QIcon is owned by the caller. No native image or pointer is
// kept after returning, so QApplication shutdown cannot leave a pixmap cache.
inline void trayIcon(uintptr_t out, const std::string& png, const std::string& mask,
                     bool recording, bool dim) {
    if (!out) throw std::invalid_argument("ícone de bandeja inválido");
    auto& result=*reinterpret_cast<QIcon*>(out);
    if (!recording && !mask.empty()) {
        QPixmap image(text(mask));
        if (!image.isNull()) {
            result=QIcon(image);
            result.setIsMask(true);
            return;
        }
    }
    QPixmap image(text(png));
    if (image.isNull()) {
        image=QPixmap(64,64);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setBrush(QColor(recording ? "#e54545" : "#f0f0f5"));
        painter.setPen(Qt::NoPen);
        painter.drawEllipse(14,14,36,36);
    }
    if (recording && dim) {
        QPixmap faded(image.size());
        faded.fill(Qt::transparent);
        QPainter painter(&faded);
        painter.setOpacity(0.4);
        painter.drawPixmap(0,0,image);
        painter.end();
        image=faded;
    }
    result=QIcon(image);
}

// The root QMenu belongs to the desktop controller. Every submenu, action and
// radio group below it is owned by Qt. These handles never extend their lives.
class TrayMenu {
    QPointer<QMenu> root;
    Handles controls;
    QAction *status, *hours, *record, *test, *split, *stop, *discard, *participants, *startup;
    QActionGroup *speakers, *themes;

    template<class T> T* keep(const std::string& key,T* object) {
        controls.emplace(key,reinterpret_cast<uintptr_t>(static_cast<QObject*>(object)));
        return object;
    }
    QAction* action(const char* key,const QString& label) {
        return keep(key,root->addAction(label));
    }
    QActionGroup* options(QMenu* menu,const char* key,const std::vector<std::string>& labels) {
        auto group=keep(key,new QActionGroup(menu));
        group->setExclusive(true);
        for (auto& label:labels) {
            auto item=menu->addAction(text(label));
            item->setCheckable(true);
            group->addAction(item);
        }
        return group;
    }
public:
    TrayMenu(uintptr_t owner,const std::string& autostart,const std::vector<std::string>& labels)
        : root(qobject_cast<QMenu*>(widget(owner))) {
        if (!root) throw std::invalid_argument("menu de bandeja inválido");
        status=action("_status",{});
        status->setEnabled(false);
        root->addSeparator();
        action("_act_main","Abrir ScribaDev");
        action("_act_notes","Notas");
        action("_act_pending",QStringLiteral("Pendências"));
        hours=action("_act_timesheet","Apontamento de horas");
        action("_act_log","Log");
        action("_act_news","Novidades");
        action("_act_settings",QStringLiteral("Configurações"));
        auto theme=keep("_theme_menu",root->addMenu("Tema"));
        themes=options(theme,"_theme_group",labels);
        record=action("_act_record","Gravar agora");
        test=action("_act_record_test","Gravar teste");
        split=action("_act_split",QStringLiteral("Nova call (dividir gravação)"));
        stop=action("_act_stop",QStringLiteral("Parar gravação"));
        discard=action("_act_discard",QStringLiteral("Descartar gravação"));
        auto people=keep("_spk_menu",root->addMenu("Participantes"));
        participants=keep("_act_speakers",people->menuAction());
        speakers=options(people,"_spk_group",{"1","2","3","4","5","6","7","8"});
        action("_act_recordings_dir",QStringLiteral("Abrir pasta de reuniões"));
        action("_act_notes_dir","Abrir pasta de notas");
        action("_act_scan","Processar pendentes");
        action("_act_updates",QStringLiteral("Buscar atualizações"));
        startup=action("_act_autostart",text(autostart));
        startup->setCheckable(true);
        root->addSeparator();
        action("_act_quit","Sair");
    }
    const Handles& bindings() const { return controls; }
    void sync(const std::string& message,bool recording,bool timesheet,int count,bool autostart,int choice) {
        if (!root) throw std::runtime_error("menu de bandeja encerrado");
        status->setText(text(message));
        hours->setVisible(timesheet);
        record->setVisible(!recording);
        test->setVisible(!recording);
        for (auto item:{split,stop,discard,participants}) item->setVisible(recording);
        if (recording) {
            int number=1;
            for (auto item:speakers->actions()) item->setChecked(number++==count);
        }
        startup->setChecked(autostart);
        int index=0;
        for (auto item:themes->actions()) item->setChecked(index++==choice);
    }
};
}
