#pragma once

namespace scriba::pure::detail {
inline const char* META_PROMPT=R"ai(Escreva as INSTRUÇÕES (um prompt) que o ScribaDev — um programa que grava reuniões, transcreve localmente e gera atas em markdown — usará para transformar transcrições em atas personalizadas para o perfil abaixo. O prompt deve ter a mesma densidade e qualidade do EXEMPLO ao final (que atende um desenvolvedor SAP ABAP), porém moldado a este perfil.

PERFIL DO USUÁRIO:
- Profissão/papel: {role}
- Área/indústria: {area}
- Stack/ferramentas: {stack}
- Jargão e termos frequentes: {jargon}
- O que não pode faltar na ata: {must_have}

REGRAS INEGOCIÁVEIS — o prompt que você escrever DEVE impor à ata:
1. gerar APENAS markdown, sem preâmbulo, sem cercas de código, sem texto fora das seções;
2. seções `## ` (H2) com títulos fixos e em ordem — defina de 6 a 8 seções adequadas ao perfil, SEMPRE incluindo "## Objetivo" (cuja primeira linha é `**Tipo:** <atividade>`, com a lista fechada de atividades plausíveis do perfil), "## Decisões", "## Pendências e Ações" e "## Participantes";
3. ao menos UMA seção com tabela markdown — mostre o cabeçalho EXATO e a linha separadora (|---|...) no prompt — adequada ao perfil, com a última coluna "Quando" = timestamp [HH:MM:SS] da primeira menção;
4. ao menos uma instrução de checklist no formato "- [ ]" para itens verificáveis;
5. a instrução de escrever "Nada identificado." quando uma seção não tiver conteúdo;
6. citar timestamps [HH:MM:SS] nos itens rastreáveis;
7. não inventar NADA que não esteja na transcrição (itens incertos marcados com (?));
8. normalizar termos do jargão do perfil corrompidos pelo reconhecimento de voz (dê exemplos reais do jargão informado);
9. lembrar que falas "Eu" são do dono das notas e "Participantes"/"Participante N" são os demais.

FORMATO DA SUA RESPOSTA:
- PRIMEIRA linha: `HOTWORDS: ` seguida de 20 a 40 termos do jargão/stack do perfil separados por espaço (vocabulário que guiará a transcrição de voz) — nada além disso na linha;
- da segunda linha em diante, APENAS o texto do prompt (sem cercas, sem títulos seus, sem explicações).

EXEMPLO DE PROMPT BEM ESCRITO (para outro perfil — dev SAP ABAP):
{example}
)ai";
inline const char* JARGON_PROMPT=R"ai(Liste de 25 a 40 termos de jargão profissional que aparecem com FREQUÊNCIA em reuniões de trabalho do perfil abaixo — siglas, ferramentas, transações, artefatos, métricas e expressões típicas da área. Os termos vão guiar um reconhecedor de voz (Whisper) durante a transcrição das reuniões: prefira palavras e expressões curtas, como são ditas em voz alta, mantendo nomes técnicos no idioma original e o resto em português do Brasil.
Se puder, PESQUISE NA WEB os termos e siglas mais usados na stack/área informada e confirme a GRAFIA OFICIAL de cada um (maiúsculas, números: ex. VL02N, OData, Kubernetes) - priorize o que é específico da stack informada, não termos genéricos de qualquer profissão.

PERFIL:
- Profissão/papel: {role}
- Área/indústria: {area}
- Stack/ferramentas: {stack}

Responda APENAS com os termos separados por vírgula, em uma única linha, sem numeração, sem aspas e sem nenhum comentário.
)ai";
inline const char* JARGON_SAP_EXTRA=R"ai(CONTEXTO SAP: qualquer papel no SAP (desenvolvedor, funcional, gerente) usa no dia a dia transações e tabelas de VÁRIOS módulos, não só as do próprio papel. Monte a lista misturando: (1) ferramentas e objetos do papel; (2) TRANSAÇÕES funcionais mais usadas dos módulos citados na área - ou, se nenhum módulo for citado, de SD, MM, FI e da localização Brasil (nota fiscal: J1B1N, J1BNFE etc.) -, ex.: VA01, VL02N, VF01, MIGO, ME21N, FB60; (3) as TABELAS centrais desses módulos, ex.: VBAK, LIKP, VBRK, MARA, EKKO, BKPF, J_1BNFDOC. Cerca de metade da lista deve ser (2) e (3).
)ai";
}
