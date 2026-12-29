#pragma once
#include "qt_pages.hpp"
#include <QtCore/QRegularExpression>
#include <QtCore/QVariantAnimation>
#include <QtGui/QRegularExpressionValidator>
#include <QtWidgets/QCheckBox>

namespace scriba::ui {

class AnimatedCheck final : public QCheckBox {
    const Tokens& tokens;
    QVariantAnimation animation;
    double fill;
public:
    AnimatedCheck(const Tokens& theme,bool selected):tokens(theme),animation(this),fill(selected?1.:0.) {
        setChecked(selected);
        animation.setDuration(170);
        animation.setEasingCurve(QEasingCurve::OutCubic);
        connect(&animation,&QVariantAnimation::valueChanged,this,[this](const QVariant& v){
            fill=v.toDouble();
            update();
        });
        connect(this,&QCheckBox::toggled,this,[this](bool on){
            animation.stop();
            animation.setStartValue(fill);
            animation.setEndValue(on?1.:0.);
            animation.start();
        });
    }
    QSize sizeHint() const override {
        auto width=22+(text().isEmpty() ? 0 : 9+fontMetrics().horizontalAdvance(text()));
        return QCheckBox::sizeHint().expandedTo(QSize(width,24));
    }
    QSize minimumSizeHint() const override {return sizeHint();}
    bool hitButton(const QPoint& pos) const override {return rect().contains(pos);}
    void paintEvent(QPaintEvent*) override {ui::check(reinterpret_cast<uintptr_t>(this),tokens,fill);}
};

inline bool validSpeakerCount(const Handles& controls) {
    auto entry=static_cast<QLineEdit*>(widget(controls.at("_entry")));
    if (entry->text().isEmpty() || entry->text().toInt()>0) return true;
    static_cast<QLabel*>(widget(controls.at("_hint")))->setText(
        QStringLiteral("0 não vale — use \"Não sei / automático\"."));
    return false;
}

inline void profileResult(const Handles& controls,const QString& prompt,
                          const QString& words,const QString& source) {
    static_cast<QPlainTextEdit*>(widget(controls.at("_preview")))->setPlainText(prompt);
    auto hot=static_cast<QLabel*>(widget(controls.at("_hot")));
    hot->setProperty("hotwords",words);
    hot->setTextFormat(Qt::PlainText);
    hot->setText(QStringLiteral("Vocabulário para a transcrição (hotwords): ")+
                 (words.isEmpty() ? QStringLiteral("(mantém o atual)") : words));
    static_cast<QLabel*>(widget(controls.at("_status")))->setText(
        QStringLiteral("Prévia pronta (%1). Revise e clique em Aplicar.").arg(source));
}

// Preserve the minimum height of multi-line help text as the profile
// window is squeezed. Only the scrollable preview may give up height.
class DialogWrapLabel final : public QLabel {
public:
    explicit DialogWrapLabel(const QString& title) : QLabel(title) { setWordWrap(true); }
protected:
    void resizeEvent(QResizeEvent* event) override {
        QLabel::resizeEvent(event);
        setMinimumHeight(heightForWidth(std::max(1, width())));
    }
};

struct NewsCard {
    std::string title, body, location;
    bool action;
    uintptr_t button;
};

struct VoiceRow {
    std::string name, guess;
    bool automatic, labeled;
    uintptr_t checkbox, remove;
};

inline VoiceRow voiceRow(const Tokens& t,const QIcon& dismiss,const QString& name,
                         const QString& guess,bool automatic,bool labeled) {
    auto check=new AnimatedCheck(t,automatic || labeled);
    auto remove=new QToolButton;
    remove->setIcon(dismiss);
    remove->setIconSize({15,15});
    remove->setCursor(Qt::PointingHandCursor);
    remove->setToolTip(QStringLiteral("Remover esta voz (não era ninguém)"));
    return {utf8(name),utf8(guess),automatic,labeled,uintptr_t(check),uintptr_t(remove)};
}

inline void removeVoiceRow(QWidget* row,QLabel* status,int count) {
    row->hide();
    status->setText(count==1 ? QStringLiteral("1 voz será removida ao salvar.")
                            : QStringLiteral("%1 vozes serão removidas ao salvar.").arg(count));
}

inline void styleLog(uintptr_t status, uintptr_t view, const Tokens& t) {
    widget(status)->setStyleSheet("font-size:"+value(t,"font_size_small")+"pt;");
    widget(view)->setStyleSheet("QTextEdit { background:"+value(t,"code_bg")+"; color:"+value(t,"text")+
                                "; font-family:'"+value(t,"font_mono")+"','Consolas',monospace; border:none; }");
}

class Dialog {
    QWidget* window;
    const Tokens& t;
    double zoom;
    Handles controls;

    template<typename T> T* keep(const std::string& name, T* item) {
        controls.emplace(name, reinterpret_cast<uintptr_t>(static_cast<QObject*>(item)));
        return item;
    }
    QString font(double points) const {
        int size=std::max(1,int(std::nearbyint(points*zoom)));
        return QString("font-size:%1pt;").arg(size);
    }
    QString small() const { return "font-size:"+value(t,"font_size_small")+"pt;"; }
    static QLabel* label(const QString& content, bool wrap=false, const char* role=nullptr) {
        auto item=new QLabel(content);
        if (wrap) item->setWordWrap(true);
        if (role) item->setProperty("role",role);
        return item;
    }
    static QLabel* help(const QString& content, const char* role="muted") {
        auto item=new DialogWrapLabel(content);
        item->setProperty("role",role);
        return item;
    }
    QPushButton* button(const std::string& name, const QString& title, bool primary=false) {
        auto b=keep(name,new QPushButton(title));
        b->setProperty("kind",primary ? "primary" : "secondary");
        b->setCursor(Qt::PointingHandCursor);
        return b;
    }
    QLabel* notice(const QString& content, double size=0, bool bold=false,
                   bool muted=false, bool wrap=true) {
        auto item=label(content,wrap,muted ? "muted" : nullptr);
        item->setTextFormat(Qt::PlainText);
        QStringList styles;
        if (size) styles.append(font(size));
        if (bold) styles.append("font-weight:600;");
        if (!styles.isEmpty()) item->setStyleSheet(styles.join(" "));
        return item;
    }
public:
    Dialog(uintptr_t owner,const Tokens& theme,double z)
        : window(widget(owner)), t(theme), zoom(z) {}

    Handles news(const std::string& subtitle,const std::string& url,
                 const std::vector<NewsCard>& cards,const std::vector<std::string>& changes,
                 const std::vector<std::string>& fixes) {
        window->setWindowTitle(QStringLiteral("ScribaDev — O que há de novo"));
        window->setWindowFlag(Qt::Window,true);
        window->resize(600,680);
        auto root=new QVBoxLayout(window);
        root->setContentsMargins(24,22,24,18);
        root->setSpacing(14);
        auto top=new QHBoxLayout;
        top->addWidget(keep("_sparkle",new QLabel),0,Qt::AlignTop);
        auto titles=new QVBoxLayout;
        titles->setSpacing(2);
        titles->addWidget(notice(QStringLiteral("O que há de novo"),17,true));
        titles->addWidget(notice(text(subtitle),0,false,true));
        top->addLayout(titles,1);
        root->addLayout(top);

        auto scroll=new QScrollArea;
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        auto content=new QWidget;
        auto col=new QVBoxLayout(content);
        col->setContentsMargins(0,0,6,0);
        col->setSpacing(12);
        for (const auto& item : cards) {
            auto card=new QFrame;
            card->setObjectName("novCard");
            card->setStyleSheet(QString("QFrame#novCard { background:%1; border:1px solid %2; border-radius:%3px; }")
                                .arg(value(t,"surface"),value(t,"accent")).arg(value(t,"radius").toInt()+2));
            auto v=new QVBoxLayout(card);
            v->setContentsMargins(16,14,16,14);
            v->setSpacing(6);
            v->addWidget(notice(text(item.title),12.5,true));
            v->addWidget(notice(text(item.body)));
            if (item.action || !item.location.empty()) {
                auto action=new QHBoxLayout;
                action->setSpacing(10);
                if (item.button) action->addWidget(widget(item.button));
                if (!item.location.empty()) action->addWidget(notice(text(item.location),0,false,true),1);
                else action->addStretch(1);
                v->addSpacing(2);
                v->addLayout(action);
            }
            col->addWidget(card);
        }
        auto group=[&](const QString& name,const std::vector<std::string>& items) {
            if (items.empty()) return;
            col->addSpacing(4);
            col->addWidget(notice(name,0,true));
            for (const auto& item : items) {
                auto line=new QHBoxLayout;
                line->setSpacing(8);
                line->addWidget(notice(QStringLiteral("•"),0,false,true,false),0,Qt::AlignTop);
                line->addWidget(notice(text(item)),1);
                col->addLayout(line);
            }
        };
        group("Melhorias",changes);
        group(QStringLiteral("Correções"),fixes);
        col->addStretch(1);
        scroll->setWidget(content);
        root->addWidget(scroll,1);
        auto foot=new QHBoxLayout;
        auto link=new QLabel(QStringLiteral("<a href=\"%1\">Todas as mudanças no GitHub</a>").arg(text(url)));
        link->setOpenExternalLinks(true);
        foot->addWidget(link);
        foot->addStretch(1);
        auto close=button("_dismiss","Entendi",true);
        QObject::connect(close,&QPushButton::clicked,window,&QWidget::close);
        foot->addWidget(close);
        root->addLayout(foot);
        return controls;
    }

    Handles profile(bool offerTimesheet) {
        auto opt=offerTimesheet ? new AnimatedCheck(t,false) : nullptr;
        if (opt) {
            keep("_timesheet_opt",opt);
            opt->setText(QStringLiteral("Ativar o apontamento de horas ao aplicar"));
        }
        return profile({"Dev SAP / ABAP","Dev de software (outras stacks)","Analista funcional / BA",
                        "Gerente de projetos","Geral / outra profissão"},
                       "Geral / outra profissão",uintptr_t(opt));
    }

    Handles profile(const std::vector<std::string>& bases,const std::string& selected,uintptr_t opt) {
        window->setWindowTitle(QStringLiteral("ScribaDev — Assistente de perfil"));
        window->setMinimumSize(780,640);
        window->setWindowOpacity(0.98);
        window->resize(840,720);
        auto root=new QVBoxLayout(window);
        root->setContentsMargins(16,12,16,12);
        auto head=label(QStringLiteral("Atas na língua da sua profissão"));
        head->setStyleSheet(font(13)+" font-weight:bold;");
        root->addWidget(head);
        root->addWidget(help(QStringLiteral("Descreva seu perfil e o ScribaDev escreve as instruções (prompt.md) que moldam o "
                                           "resumo das suas reuniões — e o vocabulário que guia a transcrição. Você revisa antes.")));
        auto warning=help(QStringLiteral("Ao gerar com IA, os dados deste formulário são enviados ao provedor de IA configurado."),"warn");
        warning->setStyleSheet(small());
        root->addWidget(warning);

        auto row=[](const QString& title) {
            auto line=new QHBoxLayout;
            auto name=new QLabel(title);
            name->setFixedWidth(150);
            line->addWidget(name);
            return line;
        };
        auto baseRow=row("Perfil base");
        auto combo=keep("_base",new QComboBox);
        for (const auto& item : bases) combo->addItem(text(item));
        combo->setCurrentText(text(selected));
        baseRow->addWidget(combo);
        baseRow->addStretch(1);
        root->addLayout(baseRow);

        auto field=[&](const char* name,const QString& title,const QString& hint) {
            auto line=row(title);
            auto e=keep(name,new QLineEdit);
            e->setPlaceholderText(hint);
            line->addWidget(e,1);
            root->addLayout(line);
        };
        field("_role",QStringLiteral("Profissão / papel"),"ex.: Gerente de projetos de TI");
        field("_area",QStringLiteral("Área / indústria"),QStringLiteral("ex.: varejo, projetos SAP, logística"));
        field("_stack","Stack / ferramentas","ex.: Jira, MS Project, SAP, Excel");
        auto area=[&](const char* name,const QString& title,const QString& hint,bool suggest) {
            auto line=new QHBoxLayout;
            line->addWidget(label(title));
            line->addStretch(1);
            if (suggest) line->addWidget(button("_jargon_link","Sugerir com IA"));
            root->addLayout(line);
            auto editor=keep(name,new QPlainTextEdit);
            editor->setFixedHeight(48);
            editor->setPlaceholderText(hint);
            root->addWidget(editor);
        };
        area("_jargon",QStringLiteral("Jargão e termos frequentes"),
             QStringLiteral("termos que aparecem nas suas calls (a transcrição aprende com eles)"),true);
        area("_musthave",QStringLiteral("O que não pode faltar na ata"),
             QStringLiteral("ex.: ações com responsável e prazo, riscos, decisões"),false);

        if (opt) {
            auto card=new QFrame;
            card->setObjectName("wizTimesheet");
            card->setStyleSheet(QString("QFrame#wizTimesheet { background:%1; border:1.5px solid %2; border-radius:%3px; }"
                                        "QFrame#wizTimesheet QLabel { border:none; background:transparent; }")
                                .arg(value(t,"surface"),value(t,"warn"),value(t,"radius")));
            auto lines=new QVBoxLayout(card);
            lines->setContentsMargins(12,8,12,10);
            lines->setSpacing(4);
            auto title=label("Novo: apontamento de horas (opcional)");
            title->setStyleSheet("font-weight:bold; color:"+value(t,"warn")+";");
            lines->addWidget(title);
            lines->addWidget(help(QStringLiteral("Reuniões processadas viram sugestões de apontamento (cliente, horários, "
                                                "descrição), com entrada manual e exportação Excel. Ativar cria o banco "
                                                "local timesheet.db; sem ativar, nada roda nem é criado.")));
            lines->addWidget(widget(opt));
            root->addWidget(card);
        }
        auto actions=new QHBoxLayout;
        actions->addWidget(button("_ai_btn","Gerar com IA (recomendado)",true));
        actions->addWidget(button("_tpl_btn","Usar modelo pronto"));
        actions->addStretch(1);
        actions->addWidget(button("_apply_btn","Aplicar"));
        root->addLayout(actions);
        auto status=keep("_status",label({},false,"muted"));
        status->setStyleSheet("font-style:italic;");
        root->addWidget(status);
        auto title=label(QStringLiteral("Prévia do prompt (o que vai reger as suas atas)"));
        title->setStyleSheet("font-weight:bold;");
        root->addWidget(title);
        auto preview=keep("_preview",new QPlainTextEdit);
        preview->setReadOnly(true);
        root->addWidget(preview,1);
        auto hot=keep("_hot",label({},true,"muted"));
        hot->setStyleSheet(small());
        root->addWidget(hot);
        return controls;
    }

    Handles ask(const std::string& last) {
        window->setWindowTitle(QStringLiteral("ScribaDev — Quantas vozes?"));
        window->setWindowFlags(Qt::Window | Qt::WindowStaysOnTopHint);
        auto root=new QVBoxLayout(window);
        root->setContentsMargins(22,18,22,18);
        root->addWidget(label(QStringLiteral("Reunião encerrada"),false,"muted"));
        auto question=label(QStringLiteral("Quantas pessoas, além de você, participaram?"),true);
        question->setStyleSheet(font(12)+" font-weight:bold;");
        root->addWidget(question);
        auto sub=label(QStringLiteral("Conte só as outras vozes (não conte você). Isso ajuda a separar os "
                                      "participantes na transcrição."),true,"muted");
        sub->setStyleSheet(small());
        root->addWidget(sub);
        auto entry=keep("_entry",new QLineEdit(text(last)));
        entry->setPlaceholderText("ex.: 3");
        entry->setValidator(new QRegularExpressionValidator(QRegularExpression("\\d{0,3}"),entry));
        entry->setAlignment(Qt::AlignCenter);
        entry->setStyleSheet(font(22)+" font-weight:bold;");
        root->addWidget(entry);
        auto actions=new QHBoxLayout;
        auto confirm=button("_confirm_btn","Confirmar",true);
        actions->addWidget(confirm);
        actions->addWidget(button("_automatic",QStringLiteral("Não sei / automático")));
        actions->addStretch(1);
        root->addLayout(actions);
        auto hint=keep("_hint",label({},true,"muted"));
        hint->setStyleSheet(small());
        root->addWidget(hint);
        auto sync=[confirm,hint](const QString& raw) {
            const auto n=raw.trimmed();
            confirm->setText(n.toInt()>0 ? "Confirmar "+n : "Confirmar");
            if (n!="0") hint->clear();
        };
        QObject::connect(entry,&QLineEdit::textChanged,window,sync);
        sync(entry->text());
        return controls;
    }

    Handles voices(const std::vector<VoiceRow>& rows) {
        window->setWindowTitle(QStringLiteral("ScribaDev — Quem é cada voz?"));
        window->setWindowFlags(Qt::Window | Qt::WindowStaysOnTopHint);
        auto root=new QVBoxLayout(window);
        root->setContentsMargins(20,16,20,16);
        if (rows.empty()) {
            root->addWidget(label(QStringLiteral("Esta reunião não tem vozes separadas para rotular.")));
            auto close=button("_dismiss","Fechar",true);
            QObject::connect(close,&QPushButton::clicked,window,&QWidget::close);
            root->addWidget(close);
            return controls;
        }
        auto title=label("Rotular participantes");
        title->setStyleSheet(font(12)+" font-weight:bold;");
        root->addWidget(title);
        auto sub=label(QStringLiteral("Revise o nome de cada voz e MARQUE o check só nas que tiver certeza — só as "
                                   "marcadas são salvas. O ScribaDev aprende as marcadas e corrige esta nota na hora. "
                                   "Uma voz que não era ninguém (a separação às vezes divide uma pessoa em várias) "
                                   "pode ser removida no × à direita."),true,"muted");
        sub->setStyleSheet(small());
        root->addWidget(sub);
        for (size_t i=0;i<rows.size();++i) {
            const auto& item=rows[i];
            const auto name=text(item.name);
            const auto guess=text(item.guess).trimmed();
            const bool anon=name.startsWith("Participante ");
            const auto id=std::to_string(i);
            auto holder=keep("_voice_row_"+id,new QWidget);
            auto line=new QHBoxLayout(holder);
            line->setContentsMargins(0,0,0,0);
            auto who=label(name);
            who->setFixedWidth(120);
            who->setStyleSheet("font-weight:bold;");
            line->addWidget(who);
            auto entry=keep("_voice_name_"+id,new QLineEdit(guess.isEmpty() && !anon ? name : guess));
            entry->setPlaceholderText("nome desta pessoa");
            line->addWidget(entry,1);

            auto check=qobject_cast<QCheckBox*>(widget(item.checkbox));
            if (!check) throw std::invalid_argument("controle de voz inválido");
            check->setChecked(item.automatic || item.labeled);
            QString caption, ink;
            if (item.automatic) {
                caption=QStringLiteral("✓ reconhecido");
                ink=value(t,"ok");
            } else if (item.labeled) {
                caption=QStringLiteral("✎ você rotulou");
                ink=value(t,"text");
            } else if (anon && !guess.isEmpty()) {
                caption=QStringLiteral("★ palpite");
                ink=value(t,"warn");
            } else {
                caption=QStringLiteral("○ confirmar");
                ink=value(t,"muted");
            }
            auto sync=[check,caption,ink,ok=value(t,"ok"),size=small()](bool on) {
                check->setText(on ? QStringLiteral("✓ Confirmado") : caption);
                check->setStyleSheet("color:"+(on ? ok : ink)+"; "+size);
            };
            QObject::connect(check,&QCheckBox::toggled,check,sync);
            sync(check->isChecked());
            line->addWidget(check);
            line->addWidget(widget(item.remove));
            root->addWidget(holder);
        }
        auto status=keep("_status",label({},true));
        status->setStyleSheet("color:"+value(t,"warn")+"; "+small());
        root->addWidget(status);
        auto actions=new QHBoxLayout;
        actions->addStretch(1);
        actions->addWidget(button("_cancel_btn","Cancelar"));
        actions->addWidget(button("_save_btn","Salvar",true));
        root->addLayout(actions);
        return controls;
    }

    Handles log(uintptr_t refresh,uintptr_t date,uintptr_t hour) {
        auto root=new QVBoxLayout(window);
        root->setContentsMargins(12,8,12,8);
        auto top=new QHBoxLayout;
        auto title=label("Log do app");
        title->setStyleSheet(font(13)+" font-weight:bold;");
        top->addWidget(title);
        top->addStretch(1);
        auto tool=[&](QHBoxLayout* bar,const char* key,const QString& caption,const QString& tooltip,bool primary=false) {
            auto b=button(key,caption,primary);
            b->setToolTip(tooltip);
            bar->addWidget(b);
        };
        tool(top,"_copy_btn",{},"Copiar o log");
        tool(top,"_open_btn",{},"Abrir a pasta do log");
        tool(top,"_export_btn",QStringLiteral("Diagnóstico"),QStringLiteral("Exportar diagnóstico (.zip) para suporte"));
        tool(top,"_report_btn","Reportar",QStringLiteral("Reportar erro no GitHub: salva o diagnóstico (.zip) e abre "
                                                        "uma issue já preenchida com os últimos erros do log"),true);
        root->addLayout(top);

        auto search=new QHBoxLayout;
        auto find=keep("_find",new QLineEdit);
        find->setPlaceholderText(QStringLiteral("buscar no log…"));
        search->addWidget(find,1);
        tool(search,"_prev_btn",{},QStringLiteral("Ocorrência anterior"));
        tool(search,"_next_btn",{},QStringLiteral("Próxima ocorrência"));
        auto counter=keep("_count",label({},false,"muted"));
        counter->setFixedWidth(56);
        search->addWidget(counter);
        search->addWidget(widget(refresh));
        root->addLayout(search);
        auto filters=new QHBoxLayout;
        filters->addWidget(button("_level_btn",QStringLiteral("Nível: Tudo")));
        filters->addWidget(widget(date));
        filters->addWidget(widget(hour));
        filters->addStretch(1);
        root->addLayout(filters);
        auto status=keep("_status",label({},false,"muted"));
        root->addWidget(status);
        auto view=keep("_view",new QTextEdit);
        view->setReadOnly(true);
        view->setLineWrapMode(QTextEdit::NoWrap);
        styleLog(controls.at("_status"),controls.at("_view"),t);
        root->addWidget(view,1);
        return controls;
    }

    Handles crash(const std::string& detail) {
        window->setWindowTitle(QStringLiteral("ScribaDev — erro inesperado"));
        window->resize(680,440);
        auto root=new QVBoxLayout(window);
        auto title=label("O ScribaDev encontrou um erro inesperado");
        title->setStyleSheet("color:"+value(t,"accent")+"; "+font(13)+" font-weight:bold;");
        root->addWidget(title);
        root->addWidget(label(QStringLiteral("O app continua rodando. Se isso atrapalhou uma gravação, exporte o "
                                             "diagnóstico e me avise — o detalhe técnico está abaixo."),true,"muted"));
        auto details=new QTextEdit;
        details->setReadOnly(true);
        details->setPlainText(text(detail));
        details->setStyleSheet("background:"+value(t,"code_bg")+"; font-family:'Consolas',monospace;");
        root->addWidget(details,1);
        auto buttons=new QHBoxLayout;
        buttons->addStretch(1);
        buttons->addWidget(button("_copy_btn","Copiar erro"));
        buttons->addWidget(button("_open_btn","Abrir log"));
        buttons->addWidget(button("_export_btn",QStringLiteral("Exportar diagnóstico")));
        buttons->addWidget(button("_report_btn","Reportar no GitHub",true));
        buttons->addWidget(button("_close_btn","Fechar"));
        root->addLayout(buttons);
        return controls;
    }
};

inline void renderLog(uintptr_t view,uintptr_t status,const Tokens& t,
                      const std::vector<std::pair<int,std::string>>& entries,int total,int truncated) {
    auto output=qobject_cast<QTextEdit*>(widget(view));
    auto summary=qobject_cast<QLabel*>(widget(status));
    if (!output || !summary) throw std::invalid_argument("janela de log inválida");
    int errors=0,warnings=0;
    QString html="<pre style=\"margin:0\">";
    const auto error=value(t,"code_err"),warning=value(t,"warn"),muted=value(t,"muted"),normal=value(t,"text");
    for (const auto& item : entries) {
        const auto level=item.first;
        errors+=level>=40;
        warnings+=level==30;
        const auto& ink=level>=40 ? error : level==30 ? warning : level<=10 ? muted : normal;
        html+="<span style=\"color:";
        html+=ink;
        html+="\">";
        html+=text(item.second).toHtmlEscaped();
        html+="</span>\n";
    }
    html+="</pre>";
    output->setHtml(html);
    auto msg=QStringLiteral("%1 de %2 entradas · %3 erro(s) · %4 aviso(s)")
             .arg(qulonglong(entries.size())).arg(total).arg(errors).arg(warnings);
    if (truncated>0) msg+=QStringLiteral(" · últimas %1 linhas — log completo em Abrir pasta").arg(truncated);
    summary->setText(msg);
}

inline int findLog(uintptr_t view,const std::string& term,const Tokens& t) {
    auto output=qobject_cast<QTextEdit*>(widget(view));
    if (!output) throw std::invalid_argument("leitor de log inválido");
    QList<QTextEdit::ExtraSelection> matches;
    if (!term.empty()) {
        QTextCharFormat fmt;
        fmt.setBackground(color(t,"highlight"));
        fmt.setForeground(color(t,"on_highlight"));
        QTextCursor cursor(output->document());
        const auto query=text(term);
        while (!(cursor=output->document()->find(query,cursor)).isNull())
            matches.append({cursor,fmt});
    }
    output->setExtraSelections(matches);
    return int(matches.size());
}

inline void selectLog(uintptr_t view,int index) {
    auto output=qobject_cast<QTextEdit*>(widget(view));
    if (!output) throw std::invalid_argument("leitor de log inválido");
    auto selections=output->extraSelections();
    if (index>=0 && index<selections.size()) {
        output->setTextCursor(selections.at(index).cursor);
        output->ensureCursorVisible();
    }
}

}
