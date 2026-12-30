#pragma once
#include "qt_view.hpp"
#include "chat.hpp"
#include <QtCore/QEvent>

namespace scriba::ui {
inline QString rgba(const QColor& c, const char* alpha) {
    return QString("rgba(%1, %2, %3, %4)").arg(c.red()).arg(c.green()).arg(c.blue()).arg(alpha);
}

// A child of the top-level QWidget. No Python objects are retained here.
class ChatPanel final : public QObject {
    QScrollArea* scroll;
    QVBoxLayout* rows;
    QLineEdit* entry;
    QPushButton* send;
    QTimer pulse;
    QTimer refit;
    QPointer<QLabel> thinking;
    QList<QPointer<QLabel>> bubbles;
    QString phase;
    int dots = 1;
    Tokens theme;
    bool follow = true;
    chat::Conversation session;

    QString style(const QString& kind) const {
        auto size = value(theme,"font_size").toInt();
        if (kind=="system")
            return QString("color:%1; font-size:%2pt; font-style:italic; padding:4px;")
                .arg(value(theme,"muted")).arg(size+1);
        bool mine = kind=="user";
        auto bg = rgba(color(theme,mine?"accent":"surface"),mine?"0.2":"0.6");
        auto border = rgba(color(theme,mine?"accent":"border"),mine?"0.42":"0.55");
        return QString("background:%1; border:1px solid %2; border-radius:13px; padding:10px 14px; color:%3; font-size:%4pt;")
            .arg(bg,border,value(theme,"text")).arg(size+2);
    }
    void addRow(QLabel* label, const QString& kind) {
        auto row = new QWidget;
        auto lay = new QHBoxLayout(row);
        lay->setContentsMargins(0,0,0,0);
        if (kind!="assistant") lay->addStretch(1);
        lay->addWidget(label);
        if (kind!="user") lay->addStretch(1);
        rows->insertWidget(rows->count()-1,row);
    }
    void fit(QLabel* label) const {
        const int max = std::max(320,int(scroll->viewport()->width()*.86));
        label->setMinimumWidth(0);
        label->setMaximumWidth(QWIDGETSIZE_MAX);
        label->setWordWrap(false);
        auto natural = label->sizeHint().width();
        label->setWordWrap(true);
        label->setFixedWidth(std::min(natural,max));
    }
    void paintPhase() {
        if (!thinking) return;
        thinking->setText(phase+" "+QString(dots,'.'));
        dots = dots%4+1;
    }
    void pulseStyle() {
        if (thinking) thinking->setStyleSheet(QString("color:%1; font-style:italic; padding:2px 8px;")
                                               .arg(value(theme,"accent")));
    }
    bool eventFilter(QObject*, QEvent* event) override {
        if (event->type()==QEvent::Resize || event->type()==QEvent::Show) refit.start();
        return false;
    }
public:
    ChatPanel(QWidget* window, QWidget* toggle, const Tokens& t) : QObject(window), theme(t) {
        window->setMinimumSize(560,460);
        window->setWindowOpacity(.98);
        auto root = new QVBoxLayout(window);
        root->setContentsMargins(12,10,12,10);
        root->setSpacing(6);
        scroll = new QScrollArea;
        scroll->setObjectName("chatScroll");
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        auto content = new QWidget;
        rows = new QVBoxLayout(content);
        rows->setContentsMargins(2,2,2,2);
        rows->setSpacing(8);
        rows->addStretch(1);
        scroll->setWidget(content);
        root->addWidget(scroll,1);
        auto bar = scroll->verticalScrollBar();
        connect(bar,&QScrollBar::rangeChanged,this,[this,bar]() {
            if (follow) bar->setValue(bar->maximum());
        });
        connect(bar,&QScrollBar::valueChanged,this,[this,bar](int v) { follow=v>=bar->maximum()-8; });
        if (toggle) {
            auto options = new QHBoxLayout;
            auto hint = new QLabel(QStringLiteral("buscar na transcrição (mais preciso; +1 chamada)"));
            hint->setProperty("role","muted");
            hint->setStyleSheet("font-size:"+value(theme,"font_size_small")+"pt;");
            options->addWidget(toggle);
            options->addWidget(hint);
            options->addStretch(1);
            root->addLayout(options);
        }
        auto input = new QHBoxLayout;
        entry = new QLineEdit;
        entry->setObjectName("chatEntry");
        entry->setPlaceholderText(QStringLiteral("Pergunte sobre esta reunião…"));
        send = new QPushButton("Perguntar");
        send->setObjectName("chatSend");
        send->setProperty("kind","primary");
        send->setCursor(Qt::PointingHandCursor);
        input->addWidget(entry,1);
        input->addWidget(send);
        root->addLayout(input);
        pulse.setInterval(380);
        connect(&pulse,&QTimer::timeout,this,[this] { paintPhase(); });
        refit.setSingleShot(true);
        refit.setInterval(0);
        connect(&refit,&QTimer::timeout,this,[this] {
            for (const auto& b : bubbles) if (b) fit(b);
        });
        window->installEventFilter(this);
        append("assistant",toggle ?
               "Pergunte sobre esta reunião. Por padrão respondo pelo resumo (rápido). Para "
               "detalhes que só aparecem na fala, ligue \"buscar na transcrição\" acima — eu "
               "vasculho a transcrição inteira e uso só os trechos relevantes." :
               "Pergunte sobre esta reunião (esta nota não tem transcrição salva; uso o resumo).");
    }
    void append(const std::string& kind, const std::string& message) {
        auto label = new QLabel;
        label->setWordWrap(true);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse|Qt::LinksAccessibleByMouse);
        label->setOpenExternalLinks(true);
        if (kind=="assistant") label->setTextFormat(Qt::MarkdownText);
        label->setText(text(message));
        label->setProperty("bubbleKind", text(kind));
        if (kind=="system") label->setAlignment(Qt::AlignCenter);
        label->setStyleSheet(style(text(kind)));
        fit(label);
        addRow(label,text(kind));
        bubbles.append(label);
    }
    void restyle(const Tokens& next) {
        theme=next;
        for (const auto& b : bubbles)
            if (b) b->setStyleSheet(style(b->property("bubbleKind").toString()));
        pulseStyle();
        refit.start();
    }
    void setPhase(const std::string& message) {
        auto s = text(message).trimmed();
        while (s.endsWith('.') || s.endsWith(QChar(0x2026)) || s.endsWith(' ')) s.chop(1);
        if (!s.trimmed().isEmpty()) phase=s.trimmed();
    }
    void stop() {
        pulse.stop();
        if (thinking) {
            thinking->parentWidget()->deleteLater();
            thinking.clear();
        }
    }
    void reset() {
        stop();
        session.reset();
        while (rows->count()>1) {
            auto item = rows->takeAt(0);
            if (item->widget()) item->widget()->deleteLater();
            delete item;
        }
        bubbles.clear();
        append("system","🧹 Contexto limpo — a conversa recomeça do zero. O resumo e a busca na transcrição seguem disponíveis.");
    }
    std::string ask() {
        auto q = entry->text().trimmed();
        if (q.isEmpty() || session.busy) return {};
        entry->clear();
        if (q.toLower()=="/clear") {
            reset();
            return {};
        }
        follow=true;
        append("user",utf8(q));
        session.busy=true;
        send->setText(QStringLiteral("…"));
        dots=1;
        phase="pensando";
        thinking=new QLabel;
        pulseStyle();
        addRow(thinking,"assistant");
        pulse.start();
        paintPhase();
        return utf8(q);
    }
    void answer(const std::string& q, const std::string& a) {
        stop();
        send->setText("Perguntar");
        bool warn=session.accept(q,a);
        append("assistant",a.empty() ?
               "(não consegui responder — confira o provedor de IA na aba Resumo das Configurações)" : a);
        if (warn)
            append("system","⚠️ Já são "+std::to_string(session.history.size())+
                   " trocas nesta conversa. Daqui pra frente cada nova pergunta reenvia todo o "
                   "histórico — fica gradualmente mais lenta e cara. Digite /clear para zerar o contexto "
                   "(o resumo e a busca na transcrição continuam funcionando).");
    }
    bool autoscroll() const { return follow; }
    bool warned() const { return session.warned; }
    bool busy() const { return session.busy; }
    const chat::History& history() const { return session.history; }
};

class ChatHandle {
    QPointer<ChatPanel> panel;
public:
    ChatHandle(uintptr_t owner, uintptr_t toggle, const Tokens& t)
        : panel(new ChatPanel(widget(owner),toggle ? widget(toggle) : nullptr,t)) {}
    ChatPanel& get() const {
        if (!panel) throw std::runtime_error("chat fechado");
        return *panel;
    }
};
}
