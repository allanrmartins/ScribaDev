---
name: scriba-reunioes
description: >-
  Consulta a base LOCAL de reuniões do ScribaDev (índice SQLite+FTS5 com resumos,
  transcrições, participantes, clientes e pendências). Use sempre que o usuário
  perguntar sobre reuniões ou calls gravadas, mesmo sem citar o Scriba: "qual foi a
  última reunião do cliente X", "o que foi discutido/decidido sobre Y", "quem
  participou da call de sexta", "quais pendências ficaram da reunião", "em que
  reunião falamos de Z", "me resume a reunião de ontem". Também cobre a call EM
  ANDAMENTO (ainda gravando): "o que estão falando na call?", "o que você acha do
  que ele acabou de falar?", "me ajuda a responder isso", "gera contexto da call
  de agora", "faz sentido o que o cliente está pedindo?".
---

# Consultar a base de reuniões do ScribaDev

O ScribaDev grava e transcreve reuniões e mantém um índice de busca local em `%LOCALAPPDATA%\ScribaDev\index.db` no Windows e em `~/Library/Application Support/ScribaDev/index.db` no macOS.
O índice é derivado das pastas de gravação (fonte da verdade: `meta.json` + `notas.md` de cada reunião) e cobre título, cliente, participantes, resumo E transcrição completa (FTS5).
Tudo é local da máquina de quem roda: cada contribuidor consulta as próprias reuniões.

## Como invocar a CLI

1. Preferir o comando `scribadev` (a instalação padrão via `setup.ps1` no Windows ou `setup.sh` no macOS o coloca no PATH).
2. Se não estiver no PATH, usar o executável do venv da instalação:
   - Windows (PowerShell): `& "$env:LOCALAPPDATA\ScribaDev\venv\Scripts\python.exe" -m scriba.cli <comando>`.
   - macOS: `"$HOME/Library/Application Support/ScribaDev/venv/bin/scribadev" <comando>`.
3. Último recurso (checkout do repo sem instalação): `python -m scriba.cli <comando>` a partir da raiz do repo (os comandos `search`/`show`/`reindex` só usam stdlib).

Se `search` devolver `[]` e a pessoa tem reuniões gravadas, rodar `scribadev reindex` uma vez e buscar de novo.

## Comandos de consulta

### `search` - achar reuniões

```
scribadev search [termos...] [--client X] [--participant NOME] [--since AAAA-MM-DD] [--until AAAA-MM-DD] [--status done] [--limit N] --json
```

- Sempre usar `--json`: devolve registros completos com `id` (aceito pelo `show`), `folder`, `title`, `client`, `meeting_title`, `started_at`, `duration_s`, `status`, `export_path`, `participants` e, quando há termos de busca, `snippet` (o trecho indexado onde os termos casaram, marcados com « »).
- Os termos são full-text (AND implícito) sobre título + cliente + participantes + resumo + transcrição.
- `--status` tem default `done` (reuniões prontas); `--status ""` traz todas (inclusive em processamento).
- Ordenação: mais recente primeiro.

### `show` - ler uma reunião

```
scribadev show <id-ou-pasta> [--transcript] [--json]
```

- `show <id> --json`: meta + participantes (presentes/mencionados) + pendências (`action_items`, com `state` open/done/...) + `summary` (o resumo completo da nota).
- `show <id> --transcript`: só a transcrição completa (pode ter dezenas de milhares de linhas - ver o funil abaixo antes de usar).
- O `id` vem do `search --json`; também aceita o caminho da pasta da gravação.

### `live` - a call que está acontecendo agora

```
scribadev live [--desde 10m] [--json] [--pasta <pasta>]
```

- Lê a transcrição ao vivo da gravação com status `recording` (a mesma que a capa do app mostra), em ordem de tempo, com o vocabulário aplicado.
- Cada fala vem como `[HH:MM:SS] Você: ...` ou `[HH:MM:SS] Outros: ...`; no `--json`, em `lines[]` com `at`, `offset_s`, `who` e `text`, mais `title`, `started_at` e `elapsed_s`.
- `--desde` aceita `90s`, `10m`, `1h` (número puro = minutos) e conta a partir do tempo decorrido da call.
- Código de saída: `0` ok (mesmo sem fala ainda), `1` nenhuma call gravando agora, `3` gravação sem transcrição ao vivo (ela só existe com o motor `apple` e "Transcrever ao vivo" ligados).
- Limites: "Você" é o microfone e "Outros" é todo o resto (sem nome de quem falou: a diarização só roda no fim); o texto vem do modo rápido da Apple e erra algumas palavras a mais que a nota final, então ler pelo sentido.

## Call em andamento: contexto e opinião

Quando a pergunta for sobre o que está sendo falado AGORA, ou pedir opinião, sugestão ou resposta para a call em curso:

1. Rodar `scribadev live --desde 15m` (ou sem `--desde` se a call é curta ou a pergunta é sobre o todo; `--desde 3m` para "o que ele acabou de falar").
   Se vier código `1` (nada gravando), avisar e oferecer a última reunião pronta pelo `search`.
2. Se a pergunta depender de histórico, puxar o contexto das reuniões anteriores do mesmo assunto ou cliente (`search ... --json` → `show <id> --json`) antes de opinar.
3. Responder como quem está no fone ao lado: curto, direto e escaneável, porque a pessoa está no meio da call.
   - Começar pela opinião ou pela resposta que ela pode dar, não pelo resumo do que foi dito.
   - Dar posição de verdade (concorda, discorda, risco, o que falta perguntar), com o porquê técnico em uma ou duas linhas.
   - Quando couber, sugerir a frase pronta para falar na call.
   - Citar o trecho que motivou a opinião pelo horário (`[10:12:40] Outros: ...`), resumido.
4. Se o texto estiver truncado ou ambíguo (erro de transcrição), dizer qual palavra está duvidosa em vez de inventar o sentido.
5. Pergunta seguinte na mesma call: rodar o `live` de novo (o arquivo cresce a cada frase), com `--desde` cobrindo o que mudou.

## Receitas por tipo de pergunta

| Pergunta | Comando |
|---|---|
| "Última reunião do cliente X?" | `search --client X --limit 5 --json` e pegar a primeira; se vier vazio, tentar `search X --json` (nem toda reunião tem o campo `client` preenchido, mas o nome costuma aparecer no título/resumo) |
| "O que foi decidido sobre Y?" | `search Y --json` → escolher pelo snippet/data → `show <id> --json` e responder pelo `summary` |
| "Quem participou da reunião Z?" | `search Z --json` (participants já vem na busca) |
| "Quais pendências ficaram?" | `show <id> --json` → `action_items` (filtrar `state == "open"`) |
| "Reuniões com a pessoa P este mês?" | `search --participant P --since AAAA-MM-01 --json` |
| "O que estão falando na call?" / "o que você acha disso?" | `live --desde 15m` → ver "Call em andamento: contexto e opinião" |
| "Em que momento falamos de W?" | `search W --json` → Grep por W no `<folder>\notas.md` (as falas têm timestamp `[HH:MM:SS]`) |

## Funil de leitura (importante)

1. `search --json` primeiro; julgar relevância por título, data, cliente e `snippet`.
2. `show <id> --json` e responder com o `summary` sempre que possível.
3. Só descer à transcrição quando o resumo não basta: preferir Grep (com contexto `-C`) no `<folder>\notas.md` a despejar `show --transcript` inteiro; a transcrição fica depois do marcador `## Transcrição completa`.
4. Na resposta, sempre citar a reunião usada: título, data em `DD/MM/AAAA` e cliente.

## Regras

- A saída da CLI é UTF-8; rodar os comandos como estão, sem redirecionar por conversores de encoding.
- Nunca reproduzir a transcrição inteira no chat; citar só os trechos relevantes.
- Os dados são de clientes e são privados: nunca copiar conteúdo de reunião para issues, PRs, Gists ou qualquer destino fora da máquina.
- Não editar `notas.md`, `meta.json` nem o `index.db` ao responder perguntas; esta skill é somente leitura (exceto o `reindex`, que só reconstrói o cache).
