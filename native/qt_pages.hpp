#pragma once
#include "qt_view.hpp"
#include "preferences_fleurs.hpp"
#include "timeline.hpp"
#include <QtGui/QIcon>
#include <QtWidgets/QTextBrowser>
#include <QtWidgets/QToolButton>
#include <QtWidgets/QTabWidget>
#include <QtWidgets/QTabBar>
#include <QtWidgets/QStackedWidget>
#include <QtWidgets/QSplitter>
#include <QtWidgets/QProgressBar>
#include <QtWidgets/QPlainTextEdit>
#include <QtWidgets/QRadioButton>
#include <QtWidgets/QButtonGroup>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QGroupBox>
#include <QtWidgets/QTreeWidget>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QListWidget>
#include <QtWidgets/QComboBox>

namespace scriba::ui {
// All exported controls are parented to the window. The binding borrows them.
using Handles = std::map<std::string,uintptr_t>;
inline std::string qt_type(uintptr_t ptr) {
    return reinterpret_cast<QObject*>(ptr)->metaObject()->className();
}
class Page {
    QWidget* window;
    const Tokens& t;
    double zoom;
    Handles controls;
    template<class T> T* keep(const std::string& key, T* w) {
        controls.emplace(key,reinterpret_cast<uintptr_t>(static_cast<QObject*>(w)));
        return w;
    }
    int pt(int size) const { return std::max(1,int(std::nearbyint(zoom*size))); }
    static QVBoxLayout* column(QWidget* parent, int x, int y, int right, int bottom, int gap) {
        auto lay = new QVBoxLayout(parent);
        lay->setContentsMargins(x,y,right,bottom);
        if (gap>=0) lay->setSpacing(gap);
        return lay;
    }
    static QHBoxLayout* row(QWidget* parent=nullptr,int x=0,int y=0,int gap=-1) {
        auto lay = new QHBoxLayout(parent);
        lay->setContentsMargins(x,y,x,y);
        if (gap>=0) lay->setSpacing(gap);
        return lay;
    }
    QLabel* label(const std::string& key, const QString& title, bool muted=false) {
        auto w=keep(key,new QLabel(title));
        if (muted) w->setProperty("role","muted");
        return w;
    }
    QPushButton* button(const std::string& key, const QString& title, bool primary=false) {
        auto w=keep(key,new QPushButton(title));
        w->setCursor(Qt::PointingHandCursor);
        w->setProperty("kind",primary ? "primary" : "secondary");
        return w;
    }
    QFrame* frame(const char* key, const char* name) {
        auto w=keep(key,new QFrame);
        w->setObjectName(name);
        return w;
    }
    QWidget* section(const char* key,int spacing,int top=0) {
        auto w=keep(key,new QWidget);
        column(w,0,top,0,0,spacing);
        return w;
    }
public:
    QLineEdit* entry(const char* name,const QString& placeholder) {
        auto w=keep(name,new QLineEdit);
        w->setPlaceholderText(placeholder);
        return w;
    }
    QToolButton* icon(const char* name,const QString& hint) {
        auto w=keep(name,new QToolButton);
        w->setCursor(Qt::PointingHandCursor);
        w->setIconSize({18,18});
        w->setToolTip(hint);
        return w;
    }
    Handles notes(uintptr_t filters,uintptr_t present,uintptr_t hint);
    Handles timesheet();
    Page(uintptr_t owner,const Tokens& theme,double z) : window(widget(owner)),t(theme),zoom(z) {}
    Handles settings() {
        auto root=column(window,14,10,14,10,-1);
        auto tabs=keep("_tabs",new QTabWidget);
        tabs->setUsesScrollButtons(false);
        tabs->setElideMode(Qt::ElideRight);
        tabs->tabBar()->setObjectName("settingsTabs");
        tabs->tabBar()->setStyleSheet("QTabBar#settingsTabs::tab { padding: 6px 10px; }");
        root->addWidget(tabs,1);
        auto foot=row();
        auto saved=label("_saved",{});
        saved->setProperty("role","ok");
        foot->addWidget(saved);
        foot->addStretch(1);
        foot->addWidget(button("_close_settings","Fechar"));
        foot->addWidget(button("_save_settings","Salvar",true));
        root->addLayout(foot);
        return controls;
    }
    Handles wizard(const std::vector<std::string>& models) {
        auto root=column(window,22,18,22,14,10);
        auto stack=keep("_stack",new QStackedWidget);
        root->addWidget(stack,1);
        auto page=[&](const QString& title,const QString& sub) {
            auto w=new QWidget;
            auto lay=new QVBoxLayout(w);
            auto big=new QLabel(title);
            big->setStyleSheet(QString("font-size:%1pt; font-weight:bold;").arg(value(t,"font_size").toInt()+5));
            lay->addWidget(big);
            auto hint=new QLabel(sub);
            hint->setWordWrap(true);
            hint->setStyleSheet("color:"+value(t,"muted")+";");
            lay->addWidget(hint);
            stack->addWidget(w);
            return lay;
        };
        auto nav=[&](QVBoxLayout* lay,const char* key,const QString& caption) {
            auto buttons=row();
            buttons->addStretch(1);
            buttons->addWidget(button(key,caption,true));
            lay->addLayout(buttons);
        };
        // Informational only. Acknowledging this page never records consent.
        auto deal=page("Primeiro, um combinado",QStringLiteral(
            "O ScribaDev grava direto da sua máquina, sem nenhum bot entrar na "
            "reunião. Isso é ótimo para a sua privacidade - e é justamente por "
            "isso que ninguém percebe sozinho. Essa parte fica com você."));
        deal->addSpacing(6);
        auto body=new QLabel(QStringLiteral(
            "<ul>"
            "<li><b>Avise no começo da call.</b> Um \"vou gravar para gerar a ata, "
            "tudo bem?\" resolve, e quase sempre a resposta é sim.</li>"
            "<li><b>Se alguém não estiver confortável, não grave.</b> O × na pílula "
            "descarta a gravação na hora, e nas Configurações dá para desligar a "
            "gravação automática e gravar só quando você quiser.</li>"
            "<li><b>Veja as regras do seu contexto.</b> As leis sobre gravar conversas "
            "mudam de país para país, e empresa ou cliente podem ter política própria "
            "e NDA. Vale conferir antes da primeira call.</li>"
            "<li><b>A ata é da conversa toda, não só sua.</b> Trate as notas e a "
            "transcrição com o mesmo cuidado que você trata a reunião.</li>"
            "</ul>"));
        body->setWordWrap(true);
        body->setTextFormat(Qt::RichText);
        deal->addWidget(body);
        deal->addSpacing(4);
        auto closing=new QLabel(QStringLiteral("Combinado assim? Então vamos configurar o resto."));
        closing->setWordWrap(true);
        closing->setStyleSheet("color:"+value(t,"muted")+";");
        deal->addWidget(closing);
        deal->addStretch(1);
        nav(deal,"_deal_next","Entendi, combinado");
        auto machine=page("Vamos preparar o ScribaDev",QStringLiteral(
            "Analisamos sua máquina e recomendamos a melhor configuração. Nada sai do seu computador."));
        auto desc=label("_machine_box",QStringLiteral("Analisando sua máquina…"));
        desc->setWordWrap(true);
        desc->setTextFormat(Qt::RichText);
        machine->addWidget(desc);
        machine->addSpacing(6);
        auto express=keep("_rb_express",new QRadioButton(QStringLiteral("Instalação Expressa - aplicar as recomendações e baixar tudo")));
        auto custom=keep("_rb_custom",new QRadioButton(QStringLiteral("Instalação Avançada - escolher modelo e componentes")));
        express->setChecked(true);
        auto group=new QButtonGroup(machine->parentWidget());
        for (auto choice : {express,custom}) {
            group->addButton(choice);
            machine->addWidget(choice);
        }
        machine->addStretch(1);
        nav(machine,"_machine_next","Continuar");
        auto model=page(QStringLiteral("Modelo de transcrição"),QStringLiteral(
            "Escolha um modelo para transcrever localmente. A recomendação considera o hardware desta máquina."));
        QStringList ids;
        for (const auto& id:models) ids<<text(id);
        auto comparison=keep("_comparison",new FleursTable(t,ids));
        keep("_model_group",comparison->group);
        for (size_t i=0;i<models.size();++i)
            keep("_model_"+std::to_string(i),comparison->button(int(i)));
        model->addWidget(comparison,1);
        auto language=keep("_tiny_language",new QComboBox);
        language->setAccessibleName("Idioma do TinyASR");
        language->hide();
        model->addWidget(language);
        auto buttons=row();
        buttons->addWidget(button("_model_back","Voltar"));
        buttons->addStretch(1);
        buttons->addWidget(button("_model_next","Continuar",true));
        model->addLayout(buttons);
        auto voices=page("Separar quem falou (opcional)",QStringLiteral(
            "Com a separação de vozes, a nota mostra quem disse o quê "
            "(\"Participante 1\", \"Participante 2\"…). Os modelos são locais. "
            "Você pode pular esta etapa e decidir depois em Configurações → Gravação."));
        auto hint=label("_voices_hint",QStringLiteral("Verificando os modelos locais…"));
        hint->setTextFormat(Qt::PlainText);
        hint->setWordWrap(true);
        voices->addWidget(hint);
        voices->addSpacing(10);
        auto step=[&](int number,const QString& html) {
            auto line=row();
            auto n=new QLabel(QString::number(number));
            n->setFixedWidth(26);
            n->setAlignment(Qt::AlignTop | Qt::AlignHCenter);
            n->setStyleSheet(QString("font-size:%1pt; font-weight:bold; color:%2;")
                             .arg(value(t,"font_size").toInt()+3).arg(value(t,"accent_hover")));
            line->addWidget(n,0,Qt::AlignTop);
            auto explanation=new QLabel(html);
            explanation->setWordWrap(true);
            explanation->setTextFormat(Qt::RichText);
            line->addWidget(explanation,1);
            voices->addLayout(line);
            voices->addSpacing(8);
        };
        step(1,QStringLiteral(
            "<b>Detecção de fala.</b><br>O modelo pyannote identifica os trechos em que cada pessoa fala."));
        step(2,QStringLiteral(
            "<b>Agrupamento das vozes.</b><br>O WeSpeaker compara os trechos e agrupa as falas de cada participante remoto."));
        step(3,QStringLiteral(
            "<b>Processamento local.</b><br>O motor sherpa-onnx usa a CPU, inclusive quando a transcrição usa a GPU. "
            "A separação pode aumentar o tempo de processamento da nota."));
        voices->addStretch(1);
        auto actions=row();
        actions->addWidget(button("_voices_previous","Voltar"));
        actions->addStretch(1);
        actions->addWidget(button("_voices_skip","Pular por enquanto"));
        actions->addWidget(button("_voices_next","Ativar e continuar",true));
        voices->addLayout(actions);
        auto download=page("Baixando o que falta",QStringLiteral("Só nesta primeira vez. Os downloads vão para a sua máquina e ficam lá."));
        auto summary=label("_dl_summary",{});
        summary->setWordWrap(true);
        download->addWidget(summary);
        auto progress=keep("_bar",new QProgressBar);
        progress->setRange(0,1000);
        progress->setValue(0);
        download->addWidget(progress);
        auto log=label("_dl_log",{});
        log->setWordWrap(true);
        log->setStyleSheet("color:"+value(t,"muted")+";");
        download->addWidget(log);
        download->addStretch(1);
        auto ready=page("Tudo pronto!",QStringLiteral("O ScribaDev fica na bandeja e detecta suas calls sozinho. Boa reunião!"));
        auto info=label("_ready_box",{});
        info->setWordWrap(true);
        ready->addWidget(info);
        auto report=button("_report_btn","Reportar erro no GitHub");
        report->hide();
        auto line=row();
        line->addWidget(report);
        line->addStretch(1);
        ready->addLayout(line);
        ready->addStretch(1);
        nav(ready,"_ready_next",QStringLiteral("Começar a usar"));
        return controls;
    }
    Handles home(uintptr_t version,uintptr_t banner,uintptr_t services) {
        auto root=column(window,18,14,18,12,0);
        auto header=row();
        auto title=new QLabel("ScribaDev");
        title->setStyleSheet(QString("font-size:%1pt; font-weight:bold;").arg(pt(16)));
        header->addWidget(title);
        auto v=widget(version);
        v->setProperty("role","muted");
        v->setStyleSheet(QString("font-size:%1pt;").arg(pt(9)));
        header->addWidget(v,0,Qt::AlignBottom);
        header->addStretch(1);
        header->addWidget(button("_notes_btn","Notas",true));
        auto hours=button("_timesheet_btn","Horas",true);
        hours->hide();
        header->addWidget(hours);
        header->addWidget(button("_log_btn","Log"));
        auto settings=keep("_settings_btn",new QToolButton);
        settings->setIconSize({18,18});
        settings->setCursor(Qt::PointingHandCursor);
        settings->setToolTip(QStringLiteral("Configurações"));
        header->addWidget(settings);
        root->addLayout(header);

        auto update=frame("_update_bar","updateBar");
        auto ub=row(update,12,8);
        ub->addWidget(label("_update_lbl",{}));
        ub->addStretch(1);
        ub->addWidget(button("_update_btn","Atualizar",true));
        update->hide();
        root->addWidget(update);
        root->addSpacing(8);

        auto wrap=keep("_claude_wrap",new QWidget);
        auto auth=frame("_claude_bar","claudeBar");
        auto cb=row(auth,12,8);
        cb->addWidget(widget(banner),1);
        cb->addWidget(button("_claude_btn","Verificar de novo"));
        column(wrap,0,0,0,8,-1)->addWidget(auth);
        wrap->hide();
        root->addWidget(wrap);

        auto card=frame("_card","callCard");
        auto cv=column(card,16,12,16,12,6);
        auto state=row();
        auto dot=label("_call_dot",{});
        dot->setFixedSize(10,10);
        state->addWidget(dot);
        state->addSpacing(7);
        state->addWidget(label("_call_state",QStringLiteral("Nenhuma ligação em andamento"),true));
        state->addStretch(1);
        state->addWidget(button("_rec_btn","Gravar agora",true));
        cv->addLayout(state);
        auto timer=label("_call_timer",QStringLiteral("—"));
        timer->setStyleSheet(QString("font-size:%1pt; font-weight:bold;").arg(pt(28)));
        timer->hide();
        cv->addWidget(timer);
        auto transcript=frame("_lt_panel","liveTranscript");
        auto lv=column(transcript,0,4,0,0,4);
        lv->addWidget(label("_lt_hint",QStringLiteral("Transcrição ao vivo · em cinza, a frase ainda sendo dita"),true));
        auto textView=keep("_lt_view",new QTextBrowser);
        textView->setObjectName("liveTranscriptView");
        textView->setOpenLinks(false);
        textView->setFixedHeight(200);
        lv->addWidget(textView);
        transcript->hide();
        cv->addWidget(transcript);
        root->addWidget(card);

        auto stats=frame("_stats","statsBar");
        auto metrics=row(stats,14,9,18);
        for (std::string key : {"_stat_meetings","_stat_hours","_stat_clients"}) {
            auto w=keep(key,new QWidget);
            auto layout=row(w,0,0,6);
            layout->addWidget(label(key+"_icon",{}));
            auto val=label(key+"_val",QStringLiteral("…"));
            val->setTextFormat(Qt::RichText);
            layout->addWidget(val);
            metrics->addWidget(w);
        }
        metrics->addStretch(1);
        root->addSpacing(10);
        root->addWidget(stats);
        auto scroll=new QScrollArea;
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        auto body=keep("_content",new QWidget);
        auto bodyLay=column(body,0,12,0,0,0);
        auto notes=frame("_note_card","noteCard");
        auto nl=column(notes,13,11,13,10,6);
        auto hdr=row();
        auto caption=new QLabel(QStringLiteral("Notas · reuniões recentes"));
        caption->setStyleSheet("font-weight:bold;");
        hdr->addWidget(caption);
        hdr->addStretch(1);
        hdr->addWidget(button("_open_btn","Abrir"));
        nl->addLayout(hdr);
        auto live=section("_live_box",2);
        live->hide();
        nl->addWidget(live);
        nl->addWidget(section("_recent_box",2));
        bodyLay->addWidget(notes);
        bodyLay->addSpacing(14);
        auto pending=row();
        auto heading=new QLabel(QStringLiteral("Minhas pendências"));
        heading->setStyleSheet("font-weight:bold;");
        pending->addWidget(heading);
        auto badge=label("_pending_badge",{});
        badge->setObjectName("badge");
        badge->hide();
        pending->addSpacing(7);
        pending->addWidget(badge);
        pending->addStretch(1);
        auto link=label("_pending_open","<a href=\"#\">abrir</a>");
        link->setStyleSheet("color:"+value(t,"muted")+";");
        pending->addWidget(link);
        bodyLay->addLayout(pending);
        bodyLay->addSpacing(4);
        bodyLay->addWidget(section("_pending_box",5));
        bodyLay->addStretch(1);
        bodyLay->addSpacing(10);
        bodyLay->addWidget(widget(services));
        scroll->setWidget(body);
        root->addWidget(scroll,1);
        return controls;
    }
};
inline Handles dashboard(uintptr_t window,const Tokens& theme,double zoom,
                         uintptr_t version,uintptr_t banner,uintptr_t services) {
    return Page(window,theme,zoom).home(version,banner,services);
}
inline Handles preferences(uintptr_t window,const Tokens& theme,bool wizard,const std::vector<std::string>& models) {
    Page page(window,theme,1.);
    return wizard ? page.wizard(models) : page.settings();
}
inline uintptr_t settingsForm(uintptr_t parent,const std::string& title,bool nested) {
    QFormLayout* form;
    if (nested) {
        auto outer=qobject_cast<QFormLayout*>(widget(parent)->layout());
        if (!outer) throw std::invalid_argument("formulário ausente");
        auto group=new QGroupBox(text(title));
        form=new QFormLayout(group);
        outer->addRow(group);
    } else {
        auto tabs=qobject_cast<QTabWidget*>(widget(parent));
        if (!tabs) throw std::invalid_argument("abas ausentes");
        auto page=new QWidget;
        auto outer=new QVBoxLayout(page);
        outer->setContentsMargins(0,0,0,0);
        auto scroll=new QScrollArea;
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        auto inner=new QWidget;
        auto column=new QVBoxLayout(inner);
        column->setContentsMargins(0,0,0,0);
        auto holder=new QWidget;
        form=new QFormLayout(holder);
        form->setLabelAlignment(Qt::AlignLeft);
        column->addWidget(holder);
        column->addStretch(1);
        scroll->setWidget(inner);
        outer->addWidget(scroll);
        tabs->addTab(page,text(title));
    }
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    return reinterpret_cast<uintptr_t>(form->parentWidget());
}
}
