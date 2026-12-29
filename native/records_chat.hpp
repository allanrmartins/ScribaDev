// Keep provider prompts and history limits consistent across the two chat modes.
const QString plannerPrompt=
    "Você prepara buscas para responder a uma pergunta sobre uma reunião. Recebe o RESUMO "
    "da reunião e a pergunta; a transcrição completa NÃO está aqui, mas existe uma busca por "
    "palavra-chave (FTS) sobre ela. Sua ÚNICA tarefa é decidir o que buscar:\n"
    "- Se o RESUMO já basta para responder com segurança, escreva exatamente: SEM_BUSCA\n"
    "- Senão, liste de 1 a 4 buscas que achariam os trechos na transcrição. Como a busca é "
    "por palavra-chave, inclua SINÔNIMOS e variações (nomes próprios, números, o jeito falado). "
    "Uma busca por linha, só os termos — sem numeração, sem aspas, sem explicação.";
const QString answerPrompt=
    "Você responde perguntas sobre uma reunião, em português, de forma direta e fiel ao "
    "material. O material é o RESUMO e, quando houver, TRECHOS da transcrição recuperados por "
    "busca (podem vir fora de ordem ou incompletos) — baseie-se só nele. Cite o carimbo "
    "[HH:MM:SS] quando ajudar a localizar. Se a resposta não estiver no material, diga que não "
    "encontrou na reunião e sugira reformular a pergunta; não invente.";
const QString summaryPrompt=
    "Você responde perguntas sobre uma reunião cujo material (resumo e, se incluída, a "
    "transcrição) é dado a seguir. Responda em português, de forma direta e fiel ao "
    "conteúdo; se a resposta não estiver no material, diga que não consta na reunião.";

QStringList parseQueries(QString response) {
    if(QString(response).remove(' ').contains("SEM_BUSCA",Qt::CaseInsensitive)) return {};
    static const QRegularExpression prefix(R"(^\s*[-*•]?\s*(?:\d+[.)]\s*)?(?:(?:buscas?|queries?|termos?)\s*:\s*)?)",
                                            QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression quotes(R"(^"+|"+$)");
    QStringList result;
    for(auto line:response.split('\n',Qt::SkipEmptyParts)) {
        auto text=line.trimmed().remove(prefix).remove(quotes).trimmed();
        if(!text.isEmpty()) result<<text;
        if(result.size()==4) break;
    }
    return result;
}

// Each panel holds an immutable transcript and one lazy SQLite index. All
// parsing, indexing, planning and inference run on the worker pool.
class MeetingSearch {
    QString transcript;
    chat::Lines chunks;
    std::unique_ptr<chat::TranscriptIndex> index;
public:
    explicit MeetingSearch(QString value):transcript(std::move(value)) {}
    chat::Lines search(const QStringList& queries) {
        if(queries.isEmpty()) return {};
        if(!index) {
            chat::Lines turns;
            static const QRegularExpression separator(R"(\n\s*\n)");
            for(auto block:transcript.split(separator,Qt::SkipEmptyParts)) {
                auto line=block.trimmed();
                if(!line.isEmpty()) turns.push_back(line.toStdString());
            }
            chunks=group_blocks(turns,800,2);
            index=std::make_unique<chat::TranscriptIndex>(chunks);
            transcript.clear();
        }
        chat::Lines matches,result;
        for(const auto& query:queries) {
            chat::Lines words;
            for(const auto& word:query.simplified().split(' ',Qt::SkipEmptyParts)) words.push_back(word.toStdString());
            if(!words.empty()) matches.push_back(chat::match(words));
        }
        for(auto id:index->search(matches,5,10)) if(id>0&&id<=int(chunks.size())) result.push_back(chunks[id-1]);
        return result;
    }
};

template<class Complete,class Notify>
std::string answerMeeting(const std::string& summary,const std::string& question,const chat::History& history,
                          MeetingSearch* search,Complete complete,Notify notify) {
    chat::Lines snippets;
    if(search) {
        notify("planejando a busca…");
        QStringList queries;
        try {
            auto plan=complete(plannerPrompt,chat::payload(summary,question,history,{},"plan"));
            if(plan.trimmed().isEmpty()) queries<<QString::fromStdString(question);
            else queries=parseQueries(plan);
        } catch(const std::exception&) {queries<<QString::fromStdString(question);}
        if(!queries.isEmpty()) {
            notify("buscando na transcrição…");
            snippets=search->search(queries);
        }
        notify("redigindo a resposta…");
    }
    auto payload=chat::payload(summary,question,history,snippets,search?"answer":"summary");
    return complete(search?answerPrompt:summaryPrompt,payload).toStdString();
}
