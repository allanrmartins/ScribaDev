// Included by pure_app.cpp after Profile and out(). Reading never starts an audio device.
static int liveCommand(const Profile& profile,const QStringList& args) {
    QString folder,duration;
    bool json=false;
    double window=-1;
    for(int i=1;i<args.size();++i) {
        const auto arg=args[i];
        if(arg=="--json"){json=true;continue;}
        if(arg=="--help")return out("scribadev live [--desde 10m|90s|1h] [--pasta PASTA] [--json]");
        const auto key=arg.section('=',0,0);
        if(key!="--desde"&&key!="--pasta")return out("Opção inválida: "+arg,2);
        const auto value=arg.contains('=')?arg.mid(key.size()+1):args.value(++i);
        if(value.isEmpty()||value.startsWith("--"))return out("Falta o valor de "+key,2);
        if(key=="--pasta"){folder=value;continue;}
        duration=value.trimmed().toLower();
        static const QRegularExpression pattern(R"(^([0-9]+(?:[.,][0-9]+)?)([smh]?)$)");
        const auto m=pattern.match(duration);
        const auto unit=m.captured(2);
        window=m.captured(1).replace(',','.').toDouble()*(unit=="s"?1:unit=="h"?3600:60);
        if(!m.hasMatch()||window<=0||!qIsFinite(window))return out("Duração inválida em --desde. Use 10m, 90s ou 1h.",2);
    }
    if(folder.isEmpty()){
        QDirIterator it(profile.recordings,{"meta.json"},QDir::Files|QDir::NoSymLinks,QDirIterator::Subdirectories);
        QString latest;
        while(it.hasNext()){
            const auto path=it.next();
            const auto info=QJsonDocument::fromJson(read(path)).object();
            const auto start=info["started_at"].toString();
            if(info["status"]=="recording"&&(folder.isEmpty()||start>latest)){
                latest=start;
                folder=QFileInfo(path).absolutePath();
            }
        }
        if(folder.isEmpty())return out("Nenhuma call sendo gravada agora.",1);
    }
    const QDir dir(folder);
    if(!dir.exists())return out("Pasta de gravação não encontrada: "+folder,2);
    if(!dir.exists("mic.live.jsonl")&&!dir.exists("loopback.live.jsonl"))
        return out(profile.live?"A transcrição ao vivo ainda não começou.":"Ative Transcrever ao vivo em Configurações > Transcrição.",3);
    const auto meta=QJsonDocument::fromJson(read(dir.filePath("meta.json"))).object();
    const auto status=meta["status"].toString();
    const auto started=meta["started_at"].toString();
    const auto origin=QDateTime::fromString(started,Qt::ISODate);
    auto title=meta["title"].toString().trimmed();
    if(title.isEmpty())title=meta["meeting_title"].toString().trimmed();
    const auto lines=readLiveLines(folder,profile.speech);
    const bool active=status=="recording";
    const double seconds=active&&origin.isValid()?qMax(0.,origin.msecsTo(QDateTime::currentDateTime())/1000.):
        (lines.isEmpty()?0.:lines.last().start);
    QJsonArray result;
    QStringList display;
    for(const auto& line:lines){
        if(window>=0&&line.start<seconds-window)continue;
        const auto who=line.stream=="mic"?QStringLiteral("Você"):QStringLiteral("Outros");
        const auto at=origin.addMSecs(qRound64(line.start*1000)).toString("HH:mm:ss");
        result.append(QJsonObject{{"at",at.isEmpty()?QJsonValue(QJsonValue::Null):QJsonValue(at)},
            {"offset_s",qRound64(line.start*10)/10.},{"who",who},{"text",line.text}});
        if(!json){
            const auto stamp=at.isEmpty()?QString("+%1:%2").arg(qint64(line.start)/60,2,10,QChar('0')).arg(qint64(line.start)%60,2,10,QChar('0')):at;
            display<<QString("[%1] %2: %3").arg(stamp,who,line.text);
        }
    }
    if(json){
        const QJsonObject response{{"folder",folder},{"status",status},{"recording",active},{"title",title},
            {"started_at",started},{"elapsed_s",qRound64(seconds)},
            {"window_s",window<0?QJsonValue(QJsonValue::Null):QJsonValue(std::round(window))},{"lines",result}};
        return out(QString::fromUtf8(QJsonDocument(response).toJson(QJsonDocument::Compact)));
    }
    if(display.isEmpty())display<<(window<0?"(ninguém falou nada ainda)":"(ninguém falou nada ainda nesse intervalo)");
    display.prepend(QString("%1 · %2 · %3 min").arg(title.isEmpty()?dir.dirName():title,active?"gravando":status)
        .arg(qint64(seconds/60))+(window<0?QString{}:" · últimos "+duration));
    return out(display.join('\n'));
}
