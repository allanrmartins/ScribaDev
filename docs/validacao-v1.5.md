# ScribaDev v1.5 · Validação da distribuição nativa

[Release](https://github.com/parallaxiserror/ScribaDev/releases/tag/v1.5) · [Código C++ avaliado](https://github.com/parallaxiserror/ScribaDev/commit/3a64311c33035761fc290e07f761de9e9f815d39) · [Teste do instalador Windows](https://github.com/parallaxiserror/ScribaDev/actions/runs/52810309103/job/163470065097) · [PR #237](https://github.com/allanrmartins/ScribaDev/pull/237)

A versão interna é 1.5.0. O desktop, a CLI e os testes do aplicativo usam C++20 e Qt 6. Os pacotes não contêm Python, Cython, PySide6, PyInstaller, o plugin TinyASR ou os pesos dos modelos de transcrição. O padrão de configuração continua sendo Whisper Large V3 Turbo.

## Mudanças da v1.5

- `scribadev live` consulta a transcrição em andamento, com filtro por duração, pasta e JSON. A interface acompanha o fim da prévia e preserva a posição de leitura ao subir a barra.
- O banco de apontamentos recebe a coluna `comp_time`. A nova categoria é exclusiva com hora extra. A edição, o agrupamento, a CLI e a coluna H do XLSX distinguem os dois casos.
- O atualizador reconhece a equivalência entre as tags v1.5 e v1.5.0, exige um pacote nativo e filtra rascunhos, pré-releases e plugins no canal estável. Quem usa a série anterior precisa instalar a v1.5 manualmente.
- **Faça uma cópia do perfil antes de atualizar.** A abertura dos apontamentos migra o banco para o esquema 4. Um aplicativo limitado ao esquema 3 não consegue abrir esse banco.

## Testes e tempos de execução no Windows

| Ambiente | CTest | Tempo da suíte | Verificação adicional |
| --- | ---: | ---: | --- |
| Windows x64 local, CPU | 17/17 | 19,61 s | ZIP extraído, Qt isolado, doctor, plugin sob demanda |
| Windows x64 local, CUDA | 18/18 | 24,36 s | RTX 4070 Laptop, fallback de CPU, doctor |
| [Windows x64, CI](https://github.com/parallaxiserror/ScribaDev/actions/runs/52810309103/job/163470065097) | 16/16 | 15,14 s | Instalação silenciosa e validação do runtime instalado |

As suítes locais rodaram em paralelo. Os tempos são de execução dos testes, não de compilação ou transcrição. As suítes variam com a presença de GPU e de amostras de duas vozes. Após ampliar o teste de reimportação XLSX, repeti os testes de registros e de runtime do Qt nas duas variantes locais. O teste de migração usou um perfil temporário do esquema 3, preservou o lançamento de hora extra e aceitou o novo lançamento de horas a compensar. A CLI rejeitou os dois sinalizadores juntos.

O comando `live` passou nos casos de duas trilhas, ordenação, linha incompleta, filtro decimal, pasta explícita e saídas 0, 1, 2 e 3. O `doctor` validou o perfil inicial sem pesos, a interface fora da tela, o TinyASR ausente e instalado, o SHA-256 e a exportação do diagnóstico.

## TinyASR opcional em CPU

Comparei os ZIPs CPU extraídos no mesmo computador, com a mesma revisão do plugin e o áudio sintético em português de 20,26 s. O script `tools/bench-tinyasr.ps1` alternou a ordem dos processos e descartou o aquecimento de cada caso. Rodei uma série de sete medições e repeti com 21 por caso e versão. A tabela usa a segunda série. A latência inclui a abertura da CLI e o carregamento do motor nos testes de transcrição. O desktop pode reutilizar o motor na sessão.

| Caso | Mediana .3 | Mediana v1.5 | Variação da latência | 50% centrais na v1.5 |
| --- | ---: | ---: | ---: | ---: |
| Português fixo | 516,89 ms | 503,88 ms | −2,5% | 468,73 a 550,50 ms |
| Idioma automático | 608,18 ms | 660,77 ms | +8,6% | 605,74 a 815,26 ms |
| Conferência de integridade | 96,64 ms | 98,72 ms | +2,2% | 93,50 a 102,27 ms |

O texto transcrito coincidiu nas comparações. A detecção automática demorou mais nas duas séries. As distribuições se sobrepõem e a direção das outras duas diferenças mudou entre as séries. Os dados não demonstram ganho geral de velocidade. Este ensaio usa uma única amostra e inicia um processo por chamada. A comparação de qualidade no FLEURS está no guia nativo.

[Tempos individuais das duas séries](bench-v1.5.csv)

## Comparação visual no Windows

O script `tools/audit-ui.ps1` comparou o ZIP CPU extraído da v1.5 e o da 1.4.28-native.3 com as mesmas referências da revisão `a1b684e`. Cada execução cobre 45 estados, quatro temas e escalas de 100% e 150%. Todas as imagens tinham as dimensões esperadas.

| Pacote | Idênticas à referência | Com diferença |
| --- | ---: | ---: |
| 1.4.28-native.3 | 300 | 60 |
| 1.5.0 | 276 | 84 |

As 60 divergências comuns aparecem na tela inicial, na gravação, nas preferências e no assistente. As 24 adicionais estão nas três grades de apontamentos. A v1.5 dimensiona as colunas pela fonte e pela largura de “compensar”. As referências anteriores à inclusão desse recurso não o exibem. Em comparação direta dos dois pacotes, 312 capturas coincidiram e 48 mudaram. As mudanças atingiram a tela inicial, a gravação, a tela Sobre e as três grades de apontamentos.

[Contagem de pixels diferentes por captura](comparacao-visual-v1.5.csv) · [Ensaios anteriores de desempenho e memória](resultado-cpp9.md)

A paridade integral ainda não foi demonstrada. Continuam pendentes os testes interativos com chamadas reais, permissões de áudio, migração de perfis acústicos e serviços externos em produção. O instalador do Windows não tem assinatura digital. O aplicativo para Apple Silicon tem assinatura ad hoc e não é notarizado.
