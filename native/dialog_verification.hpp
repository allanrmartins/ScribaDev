#pragma once
#include "pure_theme.hpp"
#include "qt_dialogs.hpp"
#include <QtWidgets/QApplication>

namespace scriba::pure {

// Same inputs and transitions as the original desktop dialog snapshots.
// Use the production builders without running the AI, writing a profile, or
// saving any speaker labels.
template<class Grab>
void verifyDialogs(const Tokens& t,double zoom,Grab grab) {
    auto capture=[&](QWidget& window,const QString& name) {
        window.show();
        qApp->processEvents();
        if (auto focused=qApp->focusWidget()) focused->clearFocus();
        for (auto anim:window.findChildren<QVariantAnimation*>())
            if (anim->state()==QAbstractAnimation::Running && anim->duration()>=0)
                anim->setCurrentTime(anim->duration());
        qApp->processEvents();
        grab(&window,name);
        window.hide();
    };
    for (bool enabled:{false,true}) {
        QWidget window;
        auto controls=ui::Dialog(uintptr_t(&window),t,zoom).profile(!enabled);
        if (enabled) {
            static_cast<QLineEdit*>(ui::widget(controls.at("_role")))->setText("Professora");
            ui::profileResult(controls,"Resuma os objetivos da aula.","Matemática, álgebra","modelo pronto");
            capture(window,"profile-preview");
        } else {
            capture(window,"profile");
            window.resize(window.minimumSize());
            capture(window,"profile-minimum");
        }
    }
    for (bool multiple:{false,true}) {
        QWidget window;
        auto experiment=multiple ? nullptr : new QPushButton("Experimentar");
        if (experiment) experiment->setProperty("kind","secondary");
        std::vector<ui::NewsCard> cards{
            {"Novo modelo","Transcrição em português.","Configurações",true,uintptr_t(experiment)},
            {"Notas","Pesquise durante a reunião.","Janela principal",false,0}
        };
        if (multiple) cards.push_back({"Áudio","Ajuste da captura.","",false,0});
        const auto subtitle=multiple ? "2 versões desde a sua última atualização · agora na 1.4.28"
                                     : "Versão 1.4.28 · 2026-07-01";
        auto controls=ui::Dialog(uintptr_t(&window),t,zoom).news(subtitle,
            "https://github.com/allanrmartins/ScribaDev/releases",cards,
            {"Mais agilidade na busca."},{"Exportação de notas."});
        static_cast<QLabel*>(ui::widget(controls.at("_sparkle")))->setPixmap(
            icon("sparkle",ui::value(t,"accent")).pixmap(28,28));
        capture(window,multiple ? "news-multiple" : "news");
    }
    {
        QWidget window;
        auto controls=ui::Dialog(uintptr_t(&window),t,zoom).ask("3");
        if (!ui::validSpeakerCount(controls)) throw std::runtime_error("Contagem de vozes válida recusada");
        capture(window,"ask");
        static_cast<QLineEdit*>(ui::widget(controls.at("_entry")))->setText("0");
        if (ui::validSpeakerCount(controls)) throw std::runtime_error("Contagem de vozes inválida aceita");
        capture(window,"ask-zero");
    }
    {
        QWidget empty;
        ui::Dialog(uintptr_t(&empty),t,zoom).voices({});
        capture(empty,"voices-empty");
    }
    {
        QWidget window;
        const auto dismiss=icon("dismiss",ui::value(t,"muted"));
        std::vector<ui::VoiceRow> rows{
            ui::voiceRow(t,dismiss,"Ana",{},true,false),
            ui::voiceRow(t,dismiss,"Tomás",{},false,true),
            ui::voiceRow(t,dismiss,"Participante 3","Mário",false,false),
            ui::voiceRow(t,dismiss,"Participante 4",{},false,false)
        };
        auto controls=ui::Dialog(uintptr_t(&window),t,zoom).voices(rows);
        capture(window,"voices");
        static_cast<QCheckBox*>(ui::widget(rows[2].checkbox))->setChecked(true);
        ui::removeVoiceRow(ui::widget(controls.at("_voice_row_3")),
                           static_cast<QLabel*>(ui::widget(controls.at("_status"))),1);
        capture(window,"voices-edited");
    }
}
}
