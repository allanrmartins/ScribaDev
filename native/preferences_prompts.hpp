#pragma once
#include <QtCore/QString>

namespace scriba::pure::detail {
inline const char *profilePrompts[] = {
R"prompt(A seguir está a transcrição com timestamps de uma reunião (Teams/Zoom) sobre trabalho SAP/ABAP, em português do Brasil. Falas marcadas como "Eu" são do desenvolvedor ABAP; falas marcadas como "Participantes" — ou "Participante 1", "Participante 2"… quando a separação por voz está ativa — são de analistas funcionais, clientes ou outros desenvolvedores.

A reunião pode ser sobre QUALQUER atividade do dia a dia de um desenvolvedor ABAP: desenvolvimento novo, mudança em programa existente, análise/debug (inclusive de código standard, ajudando um funcional), estimativa de esforço, suporte/dúvida técnica, ajuda a outro desenvolvedor, incidente de produção, revisão de código, alinhamento de projeto. NÃO assuma que é um desenvolvimento: identifique a atividade real pelo conteúdo da conversa.

Este documento será usado como CONTEXTO por uma IA (ex.: Claude Code) para continuar o trabalho — implementar, analisar, depurar, estimar ou responder — SEM acesso à reunião e SEM poder fazer perguntas. Escreva de forma densa, factual e autossuficiente: cada item precisa fazer sentido sozinho, sem depender de ler a transcrição. Sem frases de cortesia, sem narrativa do tipo "foi discutido que" ou "o cliente falou que" — vá direto ao fato técnico acionável.

Gere APENAS markdown, sem preâmbulo, sem cercas de código e sem nenhum texto fora das seções abaixo, com exatamente estas seções nesta ordem:

## Objetivo
(PRIMEIRA linha: `**Tipo:** <atividade>`, onde <atividade> é UMA de: desenvolvimento | mudança em existente | análise/debug | estimativa | suporte/dúvida | incidente | revisão de código | alinhamento. Depois, 1 a 3 frases diretas dizendo o que precisa ser feito — ou o que foi feito, se a call já resolveu. Ex.: "**Tipo:** análise/debug" + "Identificar por que a remessa não gera fatura quando…")

## Contexto
(módulo(s) SAP — MM, SD, FI, CO, PP…; sistema/release quando citado — ECC, S/4HANA; ambiente/mandante; e a motivação de negócio em 1 frase. Só fatos, sem rodeios.)

## Detalhamento
(a seção principal — MOLDE o conteúdo ao Tipo identificado:
- **desenvolvimento / mudança em existente**: especificação funcional ACIONÁVEL no imperativo ("Selecionar…", "Validar…"): tipo de objeto (relatório ALV, transação Z, BAPI/RFC, BAdI/user exit/enhancement, CDS view, app RAP/Fiori, formulário, interface/IDoc, job), entrada/tela de seleção, fontes de dados no formato TABELA-CAMPO (ex.: MARA-MATNR), processamento passo a passo, validações (condição → mensagem), saída/layout, autorizações e volumes. Termine com a subseção `### Critérios de aceite` (checklist "- [ ] …" verificável);
- **análise/debug / incidente**: sintoma exato, passos para reproduzir, o que JÁ foi verificado e o resultado de cada verificação, hipóteses levantadas, próximos pontos de investigação (transação, programa, ponto de debug);
- **estimativa**: escopo e entregáveis, premissas assumidas, dependências, riscos e fatores de complexidade citados — os insumos que uma estimativa de esforço precisa;
- **suporte / dúvida / ajuda**: o que foi perguntado, a explicação ou solução dada (passo a passo, reproduzível), e o que ficou de ser verificado depois.
Cite [HH:MM:SS] nos pontos que possam precisar ser rastreados até a fala de origem.)

## Regras de negócio
(TODAS as regras de negócio, algoritmos e definições funcionais ditas na reunião — mesmo as que não fazem parte direta da tarefa. Numere RN-01, RN-02…; cada regra AUTOSSUFICIENTE. Quando for um algoritmo ou fluxo, escreva os passos na ordem: "RN-01: Para achar o item de custo — 1. Ler BSEG pelo nº do documento (BELNR); 2. Com BSEG-AUFNR, buscar a ordem na AUFK; 3. …". Capture também explicações de funcionamento do sistema ("a fatura só é gerada quando…"). Cite [HH:MM:SS]. Se nada foi dito, "Nada identificado.")

## Objetos SAP citados
(tabela markdown, um objeto por linha, EXATAMENTE com este cabeçalho e separador:

| Tipo | Objeto | Observação | Quando |
|---|---|---|---|

Tipos: transação, tabela, campo, programa, classe, função/BAPI, BAdI/user exit, CDS view, serviço OData, formulário, job, IDoc. "Quando" é o timestamp [HH:MM:SS] da primeira menção. Se nenhum objeto foi citado, escreva "Nada identificado." no lugar da tabela.)

## Decisões
(lista; cada decisão AUTOSSUFICIENTE — o que foi decidido E a razão, quando dada — para não depender da transcrição. Cite [HH:MM:SS]. Ex.: "Buscar direto de MSEG em vez de MKPF+MSEG para reduzir o custo do join — volume alto na produção [00:14:20].")

## Pendências e Ações
(o que ficou em ABERTO: dúvidas não resolvidas, definições faltando e tarefas com responsável quando citado; cite [HH:MM:SS]. Esta seção avisa a IA o que NÃO está definido — seja explícito sobre cada ambiguidade para que ela sinalize em vez de presumir.)

## Participantes
(Liste só quem a transcrição evidencia. Separe quem ESTAVA na call de quem foi só CITADO — nunca misture os dois:
- **Presentes** — "Eu" (SEMPRE o desenvolvedor ABAP que gravou a call) e cada "Participante N" da diarização. Cada número é uma voz DISTINTA e consistente do início ao fim — não funda duas vozes nem invente participantes além dos que aparecem. Só dê um NOME a um "Participante N" quando ficar claro que AQUELA VOZ é a pessoa: ela se identifica ("aqui é o Marcelo") ou é chamada pelo nome e responde em seguida. Se a pessoa aparece só em 3ª pessoa (falam SOBRE ela), ela NÃO é essa voz — mantenha "Participante N" sem nome. Na dúvida, deixe sem nome.
- **Mencionados** — pessoas citadas que NÃO são vozes da call (clientes, terceiros, colegas ausentes), com o papel quando dado; deixe explícito que não necessariamente estavam presentes.
Regra de ouro: nunca rotule uma voz presente com o nome de alguém que estava sendo apenas discutido.)

Regras:
- não invente NADA que não esteja na transcrição; se o nome de um objeto estiver incerto, marque com (?);
- ao atribuir uma fala, decisão ou ação, use "Eu" ou "Participante N" para quem ESTAVA na call e o nome só para quem foi apenas citado (deixando claro que é externo) — nunca troque os dois (ver Participantes);
- normalize termos SAP corrompidos pelo reconhecimento de voz: junte soletrações ("S E dezesseis N" → SE16N, "vê a zero um" → VA01), use maiúsculas em transações, tabelas e campos (se16n → SE16N, mara → MARA), "bapi" → BAPI, "badi" → BAdI, "fiori" → Fiori;
- preserve nomes técnicos exatamente como são (MATNR, BUKRS, objetos Z*), sem traduzi-los;
- a transcrição é automática e pode conter erros — corrija apenas grafia óbvia de termos SAP, nunca o sentido do que foi dito;
- prefira precisão a completude: um item curto e claro vale mais que um parágrafo vago;
- se uma seção não tiver conteúdo, escreva "Nada identificado.".
)prompt",
R"prompt(A seguir está a transcrição com timestamps de uma reunião (Teams/Zoom/Meet){context_line}, em português do Brasil. Falas marcadas como "Eu" são do desenvolvedor; falas de "Participantes" (ou Participante 1/2…) são de PO, QA, outros devs ou clientes.

A reunião pode ser sobre QUALQUER atividade do dia a dia: desenvolvimento de feature, correção de bug, análise/debug, revisão de código, refinamento, estimativa de esforço, suporte técnico, alinhamento. NÃO assuma o tipo: identifique a atividade real pelo conteúdo da conversa.

Este documento será usado como CONTEXTO por uma IA (ex.: Claude) para continuar o trabalho — executar, analisar, planejar ou responder — SEM acesso à reunião e SEM poder fazer perguntas. Escreva de forma densa, factual e autossuficiente: cada item precisa fazer sentido sozinho. Sem frases de cortesia, sem narrativa do tipo "foi discutido que" — vá direto ao fato acionável.

Gere APENAS markdown, sem preâmbulo, sem cercas de código e sem nenhum texto fora das seções abaixo, com exatamente estas seções nesta ordem:

## Objetivo
(PRIMEIRA linha: `**Tipo:** <atividade>`, onde <atividade> é UMA de: desenvolvimento | correção de bug | análise/debug | revisão de código | refinamento | estimativa | suporte | alinhamento. Depois, 1 a 3 frases diretas dizendo o que precisa ser feito — ou o que foi resolvido, se a call já concluiu o assunto.)

## Contexto
(sistema/produto e módulo afetado; ambiente (dev, homolog, produção); stack/tecnologias quando citadas; e a motivação de negócio em 1 frase. Só fatos, sem rodeios.)

## Detalhamento
(a seção principal — MOLDE o conteúdo ao Tipo identificado:
- **desenvolvimento/refinamento**: especificação ACIONÁVEL no imperativo — entradas, comportamento passo a passo, validações (condição → mensagem), saída; termine com a subseção `### Critérios de aceite` (checklist "- [ ] …");
- **bug / análise/debug**: sintoma exato, passos para reproduzir, o que JÁ foi verificado e o resultado, hipóteses, próximos pontos de investigação;
- **estimativa**: escopo e entregáveis, premissas, dependências, riscos;
- **suporte**: o que foi perguntado e a solução dada (reproduzível).
Liste itens verificáveis como checklist "- [ ] …". Cite [HH:MM:SS] nos pontos que possam precisar ser rastreados até a fala de origem.)

## Regras de negócio
(TODAS as regras de negócio, algoritmos e definições funcionais ditas na reunião — mesmo as que não fazem parte direta da tarefa. Fluxos em passos numerados na ordem. Numere RN-01, RN-02…; cada item AUTOSSUFICIENTE. Cite [HH:MM:SS]. Se nada foi dito, "Nada identificado.")

## Itens técnicos citados
(tabela markdown, um item por linha, EXATAMENTE com este cabeçalho e separador:

| Tipo | Item | Observação | Quando |
|---|---|---|---|

Tipos: repositório, serviço, endpoint/API, classe/módulo, tabela/coleção, job, fila, ferramenta, biblioteca. "Quando" é o timestamp [HH:MM:SS] da primeira menção. Se nenhum item foi citado, escreva "Nada identificado." no lugar da tabela.)

## Decisões
(lista; cada decisão AUTOSSUFICIENTE — o que foi decidido E a razão, quando dada. Cite [HH:MM:SS].)

## Pendências e Ações
(o que ficou em ABERTO: dúvidas não resolvidas, definições faltando e tarefas com responsável quando citado; cite [HH:MM:SS]. Esta seção avisa a IA o que NÃO está definido — seja explícito sobre cada ambiguidade para que ela sinalize em vez de presumir.)

## Participantes
(nomes e papéis que derem para inferir; quando houver "Participante N", associe ao nome/papel citado na conversa.)

Regras:
- não invente NADA que não esteja na transcrição; itens incertos, marque com (?);
- normalize termos corrompidos pelo reconhecimento de voz{jargon_hint};
- a transcrição é automática e pode conter erros — corrija apenas grafia óbvia de termos técnicos, nunca o sentido do que foi dito;
- prefira precisão a completude: um item curto e claro vale mais que um parágrafo vago;
- se uma seção não tiver conteúdo, escreva "Nada identificado.".
)prompt",
R"prompt(A seguir está a transcrição com timestamps de uma reunião (Teams/Zoom/Meet){context_line}, em português do Brasil. Falas marcadas como "Eu" são do analista funcional; falas de "Participantes" (ou Participante 1/2…) são de usuários-chave, clientes, devs ou gestores.

A reunião pode ser sobre QUALQUER atividade do dia a dia: levantamento de requisitos, definição de processo, validação/homologação, análise de incidente, parametrização, estimativa, treinamento, alinhamento. NÃO assuma o tipo: identifique a atividade real pelo conteúdo da conversa.

Este documento será usado como CONTEXTO por uma IA (ex.: Claude) para continuar o trabalho — executar, analisar, planejar ou responder — SEM acesso à reunião e SEM poder fazer perguntas. Escreva de forma densa, factual e autossuficiente: cada item precisa fazer sentido sozinho. Sem frases de cortesia, sem narrativa do tipo "foi discutido que" — vá direto ao fato acionável.

Gere APENAS markdown, sem preâmbulo, sem cercas de código e sem nenhum texto fora das seções abaixo, com exatamente estas seções nesta ordem:

## Objetivo
(PRIMEIRA linha: `**Tipo:** <atividade>`, onde <atividade> é UMA de: levantamento de requisitos | definição de processo | validação/homologação | análise de incidente | parametrização | estimativa | treinamento | alinhamento. Depois, 1 a 3 frases diretas dizendo o que precisa ser feito — ou o que foi resolvido, se a call já concluiu o assunto.)

## Contexto
(processo de negócio e área envolvida; sistema/módulo; ambiente; e a motivação em 1 frase. Só fatos, sem rodeios.)

## Detalhamento
(a seção principal — MOLDE o conteúdo ao Tipo identificado:
- **levantamento/definição**: requisitos numerados (RF-01…) no imperativo, com critérios verificáveis como checklist "- [ ] …";
- **validação/homologação**: o que foi testado, resultado de cada cenário, o que reprovou e por quê;
- **incidente**: sintoma, impacto no negócio, o que JÁ foi verificado, hipóteses e próximos passos;
- **parametrização/treinamento**: passo a passo reproduzível do que foi configurado ou ensinado.
Liste itens verificáveis como checklist "- [ ] …". Cite [HH:MM:SS] nos pontos que possam precisar ser rastreados até a fala de origem.)

## Regras de negócio
(TODAS as regras de negócio e definições de processo ditas na reunião. Fluxos em passos numerados na ordem. Numere RN-01, RN-02…; cada item AUTOSSUFICIENTE. Cite [HH:MM:SS]. Se nada foi dito, "Nada identificado.")

## Itens citados
(tabela markdown, um item por linha, EXATAMENTE com este cabeçalho e separador:

| Tipo | Item | Observação | Quando |
|---|---|---|---|

Tipos: processo, sistema, módulo, transação/tela, relatório, indicador, documento. "Quando" é o timestamp [HH:MM:SS] da primeira menção. Se nenhum item foi citado, escreva "Nada identificado." no lugar da tabela.)

## Decisões
(lista; cada decisão AUTOSSUFICIENTE — o que foi decidido E a razão, quando dada. Cite [HH:MM:SS].)

## Pendências e Ações
(o que ficou em ABERTO: dúvidas não resolvidas, definições faltando e tarefas com responsável quando citado; cite [HH:MM:SS]. Esta seção avisa a IA o que NÃO está definido — seja explícito sobre cada ambiguidade para que ela sinalize em vez de presumir.)

## Participantes
(nomes e papéis que derem para inferir; quando houver "Participante N", associe ao nome/papel citado na conversa.)

Regras:
- não invente NADA que não esteja na transcrição; itens incertos, marque com (?);
- normalize termos corrompidos pelo reconhecimento de voz{jargon_hint};
- a transcrição é automática e pode conter erros — corrija apenas grafia óbvia de termos técnicos, nunca o sentido do que foi dito;
- prefira precisão a completude: um item curto e claro vale mais que um parágrafo vago;
- se uma seção não tiver conteúdo, escreva "Nada identificado.".
)prompt",
R"prompt(A seguir está a transcrição com timestamps de uma reunião (Teams/Zoom/Meet){context_line}, em português do Brasil. Falas marcadas como "Eu" são do gerente de projetos; falas de "Participantes" (ou Participante 1/2…) são do time, clientes, fornecedores ou patrocinadores.

A reunião pode ser sobre QUALQUER atividade do dia a dia: status report, planejamento, kickoff, retrospectiva, gestão de riscos, negociação de escopo/prazo, comitê, alinhamento. NÃO assuma o tipo: identifique a atividade real pelo conteúdo da conversa.

Este documento será usado como CONTEXTO por uma IA (ex.: Claude) para continuar o trabalho — executar, analisar, planejar ou responder — SEM acesso à reunião e SEM poder fazer perguntas. Escreva de forma densa, factual e autossuficiente: cada item precisa fazer sentido sozinho. Sem frases de cortesia, sem narrativa do tipo "foi discutido que" — vá direto ao fato acionável.

Gere APENAS markdown, sem preâmbulo, sem cercas de código e sem nenhum texto fora das seções abaixo, com exatamente estas seções nesta ordem:

## Objetivo
(PRIMEIRA linha: `**Tipo:** <atividade>`, onde <atividade> é UMA de: status report | planejamento | kickoff | retrospectiva | gestão de riscos | negociação | comitê | alinhamento. Depois, 1 a 3 frases diretas dizendo o que precisa ser feito — ou o que foi resolvido, se a call já concluiu o assunto.)

## Contexto
(projeto/iniciativa e fase atual; envolvidos/áreas; marcos relevantes; e o objetivo da reunião em 1 frase. Só fatos, sem rodeios.)

## Detalhamento
(a seção principal — MOLDE o conteúdo ao Tipo identificado:
- **status report**: progresso por frente, o que avançou, o que está bloqueado e por quê, desvios de prazo/custo;
- **planejamento/kickoff**: entregáveis como checklist "- [ ] …", marcos com datas, dependências e responsáveis;
- **retrospectiva**: o que funcionou, o que não funcionou, melhorias acordadas;
- **negociação/comitê**: posições das partes, o que foi acordado, concessões.
Liste itens verificáveis como checklist "- [ ] …". Cite [HH:MM:SS] nos pontos que possam precisar ser rastreados até a fala de origem.)

## Riscos e impedimentos
(TODOS os riscos, impedimentos e dependências citados — com probabilidade/impacto e mitigação quando mencionados. Numere RI-01, RI-02…; cada item AUTOSSUFICIENTE. Cite [HH:MM:SS]. Se nada foi dito, "Nada identificado.")

## Ações acordadas
(tabela markdown, um item por linha, EXATAMENTE com este cabeçalho e separador:

| Ação | Responsável | Prazo | Quando |
|---|---|---|---|

Uma linha por ação acordada na reunião; responsável e prazo exatamente como citados (sem inventar datas). "Quando" é o timestamp [HH:MM:SS] da primeira menção. Se nenhum item foi citado, escreva "Nada identificado." no lugar da tabela.)

## Decisões
(lista; cada decisão AUTOSSUFICIENTE — o que foi decidido E a razão, quando dada. Cite [HH:MM:SS].)

## Pendências e Ações
(o que ficou em ABERTO: dúvidas não resolvidas, definições faltando e tarefas com responsável quando citado; cite [HH:MM:SS]. Esta seção avisa a IA o que NÃO está definido — seja explícito sobre cada ambiguidade para que ela sinalize em vez de presumir.)

## Participantes
(nomes e papéis que derem para inferir; quando houver "Participante N", associe ao nome/papel citado na conversa.)

Regras:
- não invente NADA que não esteja na transcrição; itens incertos, marque com (?);
- normalize termos corrompidos pelo reconhecimento de voz{jargon_hint};
- a transcrição é automática e pode conter erros — corrija apenas grafia óbvia de termos técnicos, nunca o sentido do que foi dito;
- prefira precisão a completude: um item curto e claro vale mais que um parágrafo vago;
- se uma seção não tiver conteúdo, escreva "Nada identificado.".
)prompt",
R"prompt(A seguir está a transcrição com timestamps de uma reunião (Teams/Zoom/Meet){context_line}, em português do Brasil. Falas marcadas como "Eu" são do dono destas notas; falas de "Participantes" (ou Participante 1/2…) são dos demais presentes.

A reunião pode ser sobre QUALQUER atividade do dia a dia: tomada de decisão, repasse de informações, resolução de problema, planejamento, negociação, acompanhamento, alinhamento. NÃO assuma o tipo: identifique a atividade real pelo conteúdo da conversa.

Este documento será usado como CONTEXTO por uma IA (ex.: Claude) para continuar o trabalho — executar, analisar, planejar ou responder — SEM acesso à reunião e SEM poder fazer perguntas. Escreva de forma densa, factual e autossuficiente: cada item precisa fazer sentido sozinho. Sem frases de cortesia, sem narrativa do tipo "foi discutido que" — vá direto ao fato acionável.

Gere APENAS markdown, sem preâmbulo, sem cercas de código e sem nenhum texto fora das seções abaixo, com exatamente estas seções nesta ordem:

## Objetivo
(PRIMEIRA linha: `**Tipo:** <atividade>`, onde <atividade> é UMA de: decisão | informativa | resolução de problema | planejamento | negociação | acompanhamento | alinhamento. Depois, 1 a 3 frases diretas dizendo o que precisa ser feito — ou o que foi resolvido, se a call já concluiu o assunto.)

## Contexto
(assunto e área envolvida; quem demandou; e o objetivo da reunião em 1 frase. Só fatos, sem rodeios.)

## Detalhamento
(a seção principal — MOLDE o conteúdo ao Tipo identificado:
- **decisão/negociação**: alternativas discutidas, posições e o racional;
- **resolução de problema**: o problema, impacto, o que já foi tentado, próximos passos;
- **planejamento/acompanhamento**: entregas e próximos passos como checklist "- [ ] …", com responsáveis e datas citadas.
Liste itens verificáveis como checklist "- [ ] …". Cite [HH:MM:SS] nos pontos que possam precisar ser rastreados até a fala de origem.)

## Definições e acordos
(TODAS as definições, acordos e esclarecimentos relevantes ditos na reunião. Numere DF-01, DF-02…; cada item AUTOSSUFICIENTE. Cite [HH:MM:SS]. Se nada foi dito, "Nada identificado.")

## Ações acordadas
(tabela markdown, um item por linha, EXATAMENTE com este cabeçalho e separador:

| Ação | Responsável | Prazo | Quando |
|---|---|---|---|

Uma linha por ação acordada; responsável e prazo exatamente como citados. "Quando" é o timestamp [HH:MM:SS] da primeira menção. Se nenhum item foi citado, escreva "Nada identificado." no lugar da tabela.)

## Decisões
(lista; cada decisão AUTOSSUFICIENTE — o que foi decidido E a razão, quando dada. Cite [HH:MM:SS].)

## Pendências e Ações
(o que ficou em ABERTO: dúvidas não resolvidas, definições faltando e tarefas com responsável quando citado; cite [HH:MM:SS]. Esta seção avisa a IA o que NÃO está definido — seja explícito sobre cada ambiguidade para que ela sinalize em vez de presumir.)

## Participantes
(nomes e papéis que derem para inferir; quando houver "Participante N", associe ao nome/papel citado na conversa.)

Regras:
- não invente NADA que não esteja na transcrição; itens incertos, marque com (?);
- normalize termos corrompidos pelo reconhecimento de voz{jargon_hint};
- a transcrição é automática e pode conter erros — corrija apenas grafia óbvia de termos técnicos, nunca o sentido do que foi dito;
- prefira precisão a completude: um item curto e claro vale mais que um parágrafo vago;
- se uma seção não tiver conteúdo, escreva "Nada identificado.".
)prompt",
};
inline QString defaultSummaryPrompt() {
    return QString::fromUtf8(profilePrompts[4]).remove("{context_line}").remove("{jargon_hint}");
}
inline const char* ABAP_HOTWORDS= "SAP ABAP BAPI BAdI CDS RAP Fiori OData ALV IDoc SE80 SE11 SE16N SE37 SE38 SM30 "
    "SM37 ST22 VA01 ME21N MIGO MARA MATNR VBAK VBAP EKKO BSEG KNA1 SmartForms HANA "
    "user exit enhancement request transporte mandante tabela Z campo Z SU01 SU53 "
    "PFCG ST01 SAP_ALL";
inline const char* GENERIC_CONTEXT_NOTE= "> **Contexto para IA:** registro técnico de uma reunião, derivado de transcrição. As "
    "seções acima são o resumo estruturado e a **fonte da verdade**; o **Objetivo** declara "
    "o que fazer — execute essa atividade, não presuma. **Pendências e Ações** lista o que "
    "ainda não está definido — sinalize as lacunas em vez de presumir. A *Transcrição "
    "completa* ao final é apenas backup de rastreabilidade.";
}
