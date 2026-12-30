#pragma once
#include "qt_pages.hpp"

namespace scriba::ui {
inline Handles Page::notes(uintptr_t filters,uintptr_t present,uintptr_t hint) {
    auto root=column(window,14,12,14,12,-1);
    auto split=keep("_split",new QSplitter(Qt::Horizontal));
    root->addWidget(split);
    auto left=new QWidget;
    left->setMinimumWidth(240);
    auto list=column(left,0,0,0,0,-1);
    auto title=new QLabel(QStringLiteral("Reuniões"));
    title->setStyleSheet("font-weight:bold;");
    list->addWidget(title);
    list->addWidget(entry("_search",QStringLiteral("filtrar notas (assunto, participante…)")));
    list->addWidget(widget(filters));
    auto tree=keep("_tree",new QTreeWidget);
    tree->setHeaderHidden(true);
    tree->setSelectionMode(QAbstractItemView::ExtendedSelection);
    tree->setContextMenuPolicy(Qt::CustomContextMenu);
    list->addWidget(tree,1);
    auto bottom=row();
    bottom->addWidget(icon("_refresh_btn","Atualizar a lista (F5)"));
    bottom->addWidget(icon("_folder_btn","Abrir a pasta das notas"));
    bottom->addWidget(icon("_pending_btn",QStringLiteral("Minhas pendências")));
    bottom->addStretch(1);
    list->addLayout(bottom);
    split->addWidget(left);

    auto right=new QWidget;
    right->setMinimumWidth(500);
    auto page=column(right,12,0,0,0,-1);
    auto header=row();
    header->addWidget(entry("_title",QStringLiteral("título da reunião")),3);
    header->addWidget(label("_client_label","Cliente:",true));
    auto client=entry("_client","empresa");
    client->setMinimumWidth(140);
    header->addWidget(client,1);
    auto save=button("_save_btn","Salvar");
    save->setEnabled(false);
    header->addWidget(save);
    page->addLayout(header);
    auto actions=row(nullptr,0,0,6);
    actions->addWidget(button("_chat_btn",QStringLiteral("Perguntar à reunião"),true));
    actions->addWidget(icon("_prompt_btn","Gerar Prompt de Contexto"));
    actions->addWidget(icon("_tr_btn",QStringLiteral("Copiar transcrição")));
    actions->addWidget(icon("_voice_btn",QStringLiteral("Rotular vozes…")));
    actions->addStretch(1);
    actions->addWidget(icon("_delete_btn",QStringLiteral("Excluir nota…")));
    page->addLayout(actions);
    page->addWidget(widget(hint));
    page->addWidget(widget(present));
    auto findBar=keep("_find_bar",new QWidget);
    auto find=row(findBar);
    find->addWidget(entry("_find",QStringLiteral("buscar nesta nota…")),1);
    find->addWidget(icon("_find_prev",QStringLiteral("Ocorrência anterior")));
    find->addWidget(icon("_find_next",QStringLiteral("Próxima ocorrência")));
    auto counter=label("_find_count",{},true);
    counter->setFixedWidth(48);
    find->addWidget(counter);
    page->addWidget(findBar);
    auto viewer=keep("_view",new QTextBrowser);
    viewer->setOpenLinks(false);
    page->addWidget(viewer,1);
    auto progress=keep("_progress",new QWidget);
    auto layout=new QVBoxLayout(progress);
    auto stage=label("_prog_stage",{});
    stage->setStyleSheet(QString("font-size:%1pt; font-weight:bold;").arg(pt(14)));
    auto bar=keep("_prog_bar",new QProgressBar);
    bar->setRange(0,0);
    bar->setTextVisible(false);
    auto info=label("_prog_hint",{},true);
    info->setWordWrap(true);
    layout->addWidget(stage);
    layout->addWidget(bar);
    layout->addWidget(info);
    layout->addStretch(1);
    page->addWidget(progress,1);
    progress->hide();
    split->addWidget(right);
    split->setStretchFactor(0,0);
    split->setStretchFactor(1,1);
    return controls;
}

inline int highlight(uintptr_t ptr,const std::string& query,const Tokens& t) {
    auto view=qobject_cast<QTextBrowser*>(widget(ptr));
    if (!view) throw std::invalid_argument("leitor de notas ausente");
    QTextCharFormat format;
    format.setBackground(color(t,"highlight"));
    format.setForeground(color(t,"on_highlight"));
    QList<QTextEdit::ExtraSelection> selections;
    auto word=text(query);
    if (!word.isEmpty()) {
        auto doc=view->document();
        QTextCursor cursor(doc);
        while (!(cursor=doc->find(word,cursor)).isNull()) selections.append({cursor,format});
    }
    view->setExtraSelections(selections);
    return int(selections.size());
}
inline void gotoHit(uintptr_t ptr,int index) {
    auto view=qobject_cast<QTextBrowser*>(widget(ptr));
    if (!view) throw std::invalid_argument("leitor de notas ausente");
    const auto matches=view->extraSelections();
    if (index>=0 && index<matches.size()) {
        view->setTextCursor(matches.at(index).cursor);
        view->ensureCursorVisible();
    }
}

inline Handles Page::timesheet() {
    auto root=column(window,12,8,12,8,-1);
    auto tabs=keep("_tabs",new QTabWidget);
    tabs->setUsesScrollButtons(false);
    tabs->setElideMode(Qt::ElideRight);
    auto grid=[&](const char* key,QStringList headers,std::vector<int> widths,int stretch,bool extended) {
        auto tree=keep(key,new QTreeWidget);
        tree->setHeaderLabels(headers);
        tree->setRootIsDecorated(stretch!=6);
        tree->setSelectionMode(extended ? QAbstractItemView::ExtendedSelection : QAbstractItemView::SingleSelection);
        tree->setAllColumnsShowFocus(true);
        tree->header()->setStretchLastSection(false);
        tree->ensurePolished();
        QFont bold=tree->font();
        bold.setBold(true);
        const QFontMetrics metrics(bold);
        for (int i=0;i<int(widths.size());++i) {
            if (!widths[i]) continue;
            int need=tree->header()->fontMetrics().horizontalAdvance(headers[i]);
            if(stretch==4 && (i==1||i==5))
                need=qMax(need,metrics.horizontalAdvance(i==1?"00:00":"compensar"));
            tree->setColumnWidth(i,qMax(widths[i],need+24));
        }
        tree->header()->setSectionResizeMode(stretch,QHeaderView::Stretch);
        return tree;
    };
    auto first=new QWidget;
    auto entries=column(first,4,8,4,4,6);
    auto nav=row(nullptr,0,0,6);
    nav->addWidget(icon("_month_previous",QStringLiteral("Mês anterior")));
    auto combo=keep("_month_combo",new QComboBox);
    combo->setFixedWidth(110);
    nav->addWidget(combo);
    nav->addWidget(icon("_month_next",QStringLiteral("Mês seguinte")));
    nav->addStretch(1);
    nav->addWidget(button("_manual",QStringLiteral("Adicionar…"),true));
    nav->addWidget(button("_day",QStringLiteral("Marcar dia…")));
    entries->addLayout(nav);
    QStringList common{"Horário","Total","Cliente","Projeto","Descrição","Extra"};
    auto headers=common;
    headers.append("Lançado");
    auto tree=grid("_tree",headers,{150,48,140,120,0,52,64},4,true);
    tree->setContextMenuPolicy(Qt::CustomContextMenu);
    entries->addWidget(tree,1);
    entries->addWidget(label("_footer",{},true));
    tabs->addTab(first,"Apontamentos");

    auto second=new QWidget;
    auto suggestions=column(second,4,8,4,4,6);
    suggestions->addWidget(label("_sug_hint","Reuniões processadas e blocos de trabalho do Claude Code viram "
                  "sugestões - revise, ajuste, agrupe e confirme. Em destaque = cliente não cadastrado ou sem OS.",true));
    suggestions->addWidget(grid("_sug_tree",{"Data","Horário","Total","Origem","Cliente","OS","Descrição"},
                                {84,96,48,60,120,70,0},6,true),1);
    auto btns=row(nullptr,0,0,6);
    btns->addWidget(button("_b_accept","Aceitar",true));
    btns->addWidget(button("_b_edit","Editar e aceitar…"));
    auto group=button("_b_group","Agrupar e aceitar…");
    group->setToolTip("Funde as sugestões selecionadas num apontamento só - horário do primeiro ao último, "
                      "descrições concatenadas - e abre para revisar antes de confirmar");
    btns->addWidget(group);
    btns->addWidget(button("_b_discard","Descartar"));
    btns->addWidget(button("_b_client","Cadastrar cliente…"));
    btns->addWidget(button("_b_open","Abrir reunião"));
    btns->addStretch(1);
    suggestions->addLayout(btns);
    tabs->addTab(second,"Sugestões");

    auto third=new QWidget;
    auto queue=column(third,4,8,4,4,6);
    queue->addWidget(label("_queue_hint","Confirmados ainda não lançados no seu sistema de horas "
                           "(Multi Dados etc.) - marque o que você já lançou lá.",true));
    queue->addWidget(grid("_queue_tree",common,{150,48,140,120,0,52},4,false),1);
    auto actions=row(nullptr,0,0,6);
    actions->addWidget(button("_post","Marcar selecionados como lançados",true));
    actions->addWidget(button("_export","Exportar Excel do mês…"));
    actions->addStretch(1);
    queue->addLayout(actions);
    tabs->addTab(third,"A lançar");

    auto fourth=new QWidget;
    auto registry=new QHBoxLayout(fourth);
    registry->setContentsMargins(4,8,4,4);
    auto split=keep("_registry_split",new QSplitter);
    registry->addWidget(split);
    auto left=new QWidget;
    auto clients=column(left,0,0,0,0,6);
    clients->addWidget(keep("_reg_list",new QListWidget),1);
    auto manage=row(nullptr,0,0,6);
    manage->addWidget(button("_new_client","Novo…",true));
    manage->addWidget(button("_rename_client","Renomear…"));
    manage->addWidget(button("_deactivate_client","Desativar"));
    manage->addWidget(button("_merge_client","Mesclar em…"));
    clients->addLayout(manage);
    auto seed=button("_seed","Cadastrar a partir do histórico…");
    seed->setToolTip("Cria os clientes e as OS que já aparecem nos seus apontamentos e liga cada apontamento a eles - "
                     "mostra a prévia antes de gravar");
    clients->addWidget(seed);
    split->addWidget(left);
    auto right=new QWidget;
    auto details=column(right,8,0,0,0,6);
    details->addWidget(new QLabel("Aliases (grafias que resolvem para este cliente):"));
    details->addWidget(keep("_alias_list",new QListWidget),1);
    auto aliases=row();
    aliases->addWidget(entry("_alias_entry","novo alias…"),1);
    aliases->addWidget(button("_alias_btn","Adicionar"));
    details->addLayout(aliases);
    details->addWidget(new QLabel("OS/projetos do cliente (duplo clique ativa/desativa):"));
    auto projects=keep("_proj_list",new QListWidget);
    projects->setToolTip("OS desativada (encerrada) sai do combo e do preenchimento automático; os apontamentos antigos continuam nela");
    details->addWidget(projects,1);
    auto project=row();
    project->addWidget(entry("_proj_code","código (ex.: 123456)…"),1);
    project->addWidget(entry("_proj_label","rótulo (opcional)…"),1);
    project->addWidget(button("_project_btn","Adicionar"));
    details->addLayout(project);
    split->addWidget(right);
    tabs->addTab(fourth,"Cadastro");
    root->addWidget(tabs);
    return controls;
}
inline Handles records(uintptr_t owner,const Tokens& t,double zoom,uintptr_t filters,uintptr_t presence,uintptr_t hint) {
    Page page(owner,t,zoom);
    return filters ? page.notes(filters,presence,hint) : page.timesheet();
}
}
