#pragma once
#include "qt_view.hpp"
#include "tiny_plugin.hpp"
#include <QtGui/QMouseEvent>
#include <QtWidgets/QButtonGroup>
#include <QtWidgets/QDialog>
#include <QtWidgets/QRadioButton>
#include <QtWidgets/QStyle>
#include <QtWidgets/QToolButton>
#include <algorithm>

namespace scriba::ui {
// Portuguese FLEURS, one evaluation only. Rates are in hundredths of a
// percentage point; -1 is missing, never a zero error rate.
// https://dkaraush.github.io/tinyasr/benchmark.html
struct FleursModel {
    QString id, name, size;
    int mib, wer, cer, clips;
    QString metrics() const {
        auto percent=[](int value) {
            return QString::number(value/100.,'f',2).replace('.',',')+"%";
        };
        return wer<0 ? QString("Sem dados comparáveis") : percent(wer)+"  /  "+percent(cer);
    }
};
inline const QList<FleursModel>& fleursCatalog() {
    static const int pluginMiB=[] {
        qint64 bytes=0;
        for (const auto& a:scriba::pure::tiny::assets) bytes+=a.downloadSize();
        return int((bytes+524288)/1048576);
    }();
    static const QList<FleursModel> data{
        {"tinyasr","TinyASR",QString("≈ %1 MiB").arg(pluginMiB),pluginMiB,653,223,400},
        {"tiny","Whisper Tiny","75 MiB",75,2423,865,400},
        {"base","Whisper Base","142 MiB",142,1242,408,399},
        {"small","Whisper Small","466 MiB",466,731,279,400},
        {"medium","Whisper Medium","1,5 GiB",1536,-1,-1,0},
        {"large-v3","Whisper Large v3","2,9 GiB",2970,336,123,399},
        {"large-v3-turbo","Whisper Large v3 Turbo","1,5 GiB",1549,367,135,399}
    };
    return data;
}
inline FleursModel fleursModel(const QString& id) {
    for (const auto& item : fleursCatalog()) if (item.id==id) return item;
    return {id,id,"—",-1,-1,-1,0};
}
inline QStringList fleursIds() {
    QStringList ids;
    for (const auto& item:fleursCatalog()) ids<<item.id;
    return ids;
}
inline void showFleursSources(QWidget* owner) {
    QDialog dialog(owner);
    dialog.setWindowTitle("FLEURS em português");
    auto layout=new QVBoxLayout(&dialog);
    layout->setContentsMargins(22,18,22,18);
    auto content=new QLabel(QStringLiteral(
        "<h3>Taxas de erro em português</h3>"
        "<p>WER mede erros por palavra e CER, por caractere. Ambas consideram "
        "inserções, substituições e exclusões em relação à transcrição de referência.</p>"
        "<p><a href='https://dkaraush.github.io/tinyasr/benchmark.html'>Benchmark TinyASR</a> · "
        "Portuguese (pt), FLEURS. Foram avaliados 400 áudios para TinyASR, Tiny e Small, "
        "e 399 para Base, Large v3 e Large v3 Turbo. O Medium não consta desse teste.</p>"
        "<p>Em outra avaliação, a <a href='https://cdn.openai.com/papers/whisper.pdf#page=24'>"
        "OpenAI</a> publicou WER de 5,0% para o Medium em português, sem CER na tabela. "
        "Essa avaliação não entra na comparação acima.</p>"
        "<p>Tamanhos aproximados segundo <a href='https://github.com/dkaraush/tinyasr'>TinyASR</a> "
        "e <a href='https://github.com/ggml-org/whisper.cpp/blob/master/models/README.md'>"
        "whisper.cpp</a>. O download do TinyASR inclui o motor, o modelo, Silero VAD e TinyLID. "
        "Os resultados de referência podem variar em reuniões reais.</p>"));
    content->setWordWrap(true);
    content->setOpenExternalLinks(true);
    layout->addWidget(content);
    auto close=new QPushButton("Fechar");
    QObject::connect(close,&QPushButton::clicked,&dialog,&QDialog::accept);
    layout->addWidget(close,0,Qt::AlignRight);
    dialog.resize(520,360);
    dialog.exec();
}

class FleursTable final : public QWidget {
    class Row final : public QFrame {
    public:
        FleursModel item;
        QRadioButton* radio;
        QLabel* badge;
        explicit Row(const QString& id):item(fleursModel(id)),radio(new QRadioButton(item.name)),badge(new QLabel) {}
        void mouseReleaseEvent(QMouseEvent* event) override {
            if (event->button()==Qt::LeftButton && rect().contains(event->position().toPoint())) radio->click();
            else QFrame::mouseReleaseEvent(event);
        }
    };
    QList<Row*> rows;
    QVBoxLayout* body=nullptr;
    QToolButton* header[3]{};
    int sortColumn=-1;
    bool ascending=true;
    void sortRows(int column) {
        ascending=sortColumn!=column || !ascending;
        sortColumn=column;
        for (int i=0;i<3;++i) {
            const auto label=header[i]->property("caption").toString();
            header[i]->setText(label+(i!=column?"  ↕":ascending?"  ↑":"  ↓"));
        }
        auto ordered=rows;
        std::stable_sort(ordered.begin(),ordered.end(),[=,this](const Row* a,const Row* b) {
            auto key=[column](const Row* r){return column==1?r->item.mib:r->item.wer;};
            if (column && (key(a)<0 || key(b)<0)) return key(a)>=0;
            int cmp=column ? key(a)-key(b) : a->item.name.localeAwareCompare(b->item.name);
            return ascending ? cmp<0 : cmp>0;
        });
        for (auto item:ordered) {
            body->removeWidget(item);
            body->addWidget(item);
        }
    }
public:
    QButtonGroup* group=new QButtonGroup(this);
    explicit FleursTable(const Tokens& t,const QStringList& ids) {
        setObjectName("fleursTable");
        auto root=new QVBoxLayout(this);
        root->setContentsMargins(0,4,0,0);
        auto scroll=new QScrollArea;
        scroll->setObjectName("fleursScroll");
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setMinimumHeight(170);
        auto contents=new QWidget;
        auto table=new QVBoxLayout(contents);
        table->setContentsMargins(0,0,0,0);
        table->setSpacing(0);
        scroll->setWidget(contents);
        root->addWidget(scroll,1);
        auto muted=value(t,"muted"), border=value(t,"border"), surface=value(t,"surface");
        auto accent=value(t,"accent_hover");
        auto selected=mix(color(t,"surface"),color(t,"accent"),.24).name();
        auto ok=t.count("ok")?value(t,"ok"):accent;
        setStyleSheet(QString(
            "QScrollArea#fleursScroll {border:1px solid %1;border-radius:7px;}"
            "QFrame#fleursRow {border:0;border-bottom:1px solid %1;}"
            "QFrame#fleursRow:hover, QWidget#fleursTitles {background:%2;}"
            "QWidget#fleursTitles QToolButton {background:transparent;border:0;font-weight:bold;padding:2px;}"
            "QWidget#fleursTitles QToolButton:hover, QWidget#fleursTitles QToolButton:focus {color:%3;}"
            "QLabel#recommended {color:%4;font-weight:bold;}"
            "QLabel#optional {color:%3;font-weight:bold;}"
            "QRadioButton:checked {font-weight:bold;}"
            "QRadioButton:focus {text-decoration:underline;}"
        ).arg(border,surface,accent,ok));
        auto line=[](QWidget* w) {
            auto layout=new QHBoxLayout(w);
            layout->setContentsMargins(12,6,12,6);
            layout->setSpacing(10);
            return layout;
        };
        auto bar=new QWidget;
        bar->setObjectName("fleursTitles");
        auto headings=line(bar);
        const QStringList captions={"Modelo","Download","FLEURS (WER / CER)"};
        for(int i=0;i<3;++i) {
            auto b=header[i]=new QToolButton;
            b->setProperty("caption",captions[i]);
            b->setText(captions[i]+"  ↕");
            b->setToolTip(i==2?"Ordenar por WER, com dados ausentes ao final":"Ordenar por "+captions[i].toLower());
            b->setObjectName(i==2?"sortWer":i==1?"sortSize":"sortModel");
            b->setCursor(Qt::PointingHandCursor);
            connect(b,&QToolButton::clicked,this,[this,i]{sortRows(i);});
            headings->addWidget(b);
            if (i==0) headings->addStretch(1);
        }
        auto sizeWidth=qMax(94,header[1]->sizeHint().width());
        auto scoresWidth=qMax(header[2]->sizeHint().width(),fontMetrics().horizontalAdvance("Sem dados comparáveis")+14);
        header[1]->setFixedWidth(sizeWidth);
        header[2]->setFixedWidth(scoresWidth);
        table->addWidget(bar);
        auto intro=new QLabel("Benchmark TinyASR   ·   Português (pt)   ·   399 a 400 áudios por modelo");
        intro->setWordWrap(true);
        intro->setStyleSheet("color:"+muted+";padding:6px 12px;border-bottom:1px solid "+border+";");
        table->addWidget(intro);
        body=new QVBoxLayout;
        body->setObjectName("fleursRows");
        body->setSpacing(0);
        table->addLayout(body);
        table->addStretch();
        for (const auto& id:ids) {
            auto r=new Row(id);
            r->setObjectName("fleursRow");
            r->setCursor(Qt::PointingHandCursor);
            r->setMinimumHeight(38);
            rows.append(r);
            auto layout=line(r);
            auto radio=r->radio;
            radio->setObjectName("fleurs."+id);
            radio->setCursor(Qt::PointingHandCursor);
            radio->setProperty("modelId",id);
            group->addButton(radio,int(rows.size()-1));
            layout->addWidget(radio);
            layout->addWidget(r->badge);
            layout->addStretch(1);
            auto size=new QLabel(r->item.size);
            size->setFixedWidth(sizeWidth);
            size->setAlignment(Qt::AlignCenter);
            layout->addWidget(size);
            auto scores=new QLabel(r->item.metrics());
            scores->setObjectName("metrics."+id);
            scores->setFixedWidth(scoresWidth);
            scores->setAlignment(Qt::AlignCenter);
            if (!r->item.clips) scores->setStyleSheet("font-style:italic;color:"+muted+";");
            layout->addWidget(scores);
            for (auto label:{r->badge,size,scores}) label->setAttribute(Qt::WA_TransparentForMouseEvents);
            radio->setAccessibleDescription(size->text()+" · FLEURS em português · "+scores->text());
            r->setToolTip(r->item.clips ? QString("%1 áudios avaliados em português").arg(r->item.clips)
                                        : QString("Modelo ausente nesta avaliação"));
            connect(radio,&QRadioButton::toggled,r,[r,selected,accent](bool on){
                r->setStyleSheet(on?"QFrame#fleursRow {background:"+selected+";border-left:3px solid "+accent+";}":QString());
            });
            body->addWidget(r);
        }
        recommend({});
        auto footer=new QHBoxLayout;
        auto hint=new QLabel("WER mede erros por palavra e CER, por caractere. Quanto menor, melhor.");
        hint->setWordWrap(true);
        hint->setStyleSheet("color:"+muted+";");
        footer->addWidget(hint,1);
        auto source=new QPushButton("Dados e fontes");
        source->setCursor(Qt::PointingHandCursor);
        connect(source,&QPushButton::clicked,this,[this]{showFleursSources(this);});
        footer->addWidget(source);
        root->addLayout(footer);
    }
    void recommend(const QString& id) {
        for (auto r:rows) {
            bool best=r->item.id==id;
            r->badge->setObjectName(best?"recommended":"optional");
            r->badge->setText(best?"Recomendado":r->item.id=="tinyasr"?"Opcional":"");
            r->badge->setVisible(!r->badge->text().isEmpty());
            r->badge->style()->unpolish(r->badge);
            r->badge->style()->polish(r->badge);
        }
    }
    QRadioButton* button(int index) const {return rows.at(index)->radio;}
    QString selection() const {
        auto radio=group->checkedButton();
        return radio?radio->property("modelId").toString():QString();
    }
};
}
