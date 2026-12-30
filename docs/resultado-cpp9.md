# ScribaDev nativo · Validação no Windows e macOS

O motor local padrão é o whisper.cpp. O TinyASR é um plugin opcional a partir da versão 1.4.28-native.2. O padrão para um perfil sem configuração é `large-v3-turbo`. O assistente recomenda o modelo de acordo com a GPU, a memória e a CPU e preserva uma escolha explícita já salva. O pacote padrão não contém pesos do Whisper. A prévia ao vivo usa o modelo local configurado, instalado pelo assistente ou pela CLI. Para usar o Turbo sem rede, gere o pacote com `-BundleTurbo` no Windows ou `BUNDLE_TURBO=ON` no macOS. Veja o [guia de compilação e migração](desktop-nativo.md).

**Use uma conta de teste.** A instalação experimental compartilha dados e preferências com a versão atual. Revise as opções de retenção, arquivamento e serviços externos antes de usar reuniões reais. Para preservar os WAVs, defina `keep_audio = true` e `archive_format = "wav"` em `[audio]`. A retenção das reuniões regulares é configurada separadamente e pode ser desativada com `retention_days = 0`. Reuniões marcadas como teste seguem outra regra, de 24 horas.

## Versão 1.4.28-native.3 · Desempenho do TinyASR

O plugin continua [opcional](desktop-nativo.md#tinyasr-e-tinylid). O binário e os pesos da revisão api10-r1 são os mesmos da versão .2. O desktop agora usa BCrypt no Windows e CommonCrypto no Mac. A validação integral precede cada novo carregamento e o motor recebe diretamente os bytes verificados dos modelos. O aplicativo pode preparar o motor durante a gravação e reutilizá-lo em memória enquanto os arquivos permanecerem inalterados.

### Whisper Tiny e TinyASR na mesma versão

No Windows x64, o `doctor` confirmou CPU e o modelo esperado nos dois perfis da versão .3. Usamos a mesma gravação sintética mono de 20,26 s em português brasileiro, um aquecimento por cenário e modelo, processos independentes, ordem alternada e resumo desligado. O tempo inclui o carregamento e a gravação dos resultados com `transcribe --cpu`. O diagnóstico e o download ficaram fora do cronômetro. As medianas abaixo vêm de uma rodada separada da comparação entre versões.

| Cenário | Rodadas por modelo | Whisper Tiny | TinyASR | Redução de tempo |
| --- | ---: | ---: | ---: | ---: |
| Português fixo | 7 | 941,56 ms | 473,17 ms | 49,7% |
| Idioma automático | 7 | 1.387,06 ms | 583,05 ms | 58,0% |
| Dois canais, idioma automático e diarização | 5 | 5.735,97 ms | 3.944,86 ms | 31,2% |

O TinyASR atingiu 42,8 vezes a duração do áudio por unidade de tempo em português fixo, contra 21,5 vezes para o Whisper Tiny. A transcrição dos dois canais usa a mesma gravação no microfone e no canal remoto. A diarização é compartilhada pelos dois motores.

Em uma rodada separada com idioma fixo, medimos o pico de memória residente do processo da CLI, com amostragem do contador `PeakWorkingSet64` a cada 10 ms. Descartamos o aquecimento e usamos a mediana de cinco processos. O Whisper Tiny atingiu **207,56 MiB** e o TinyASR **109,27 MiB**, redução de 47,4%. O aplicativo mantém o modelo em memória quando a sessão está ativa. Esses dados de processo independente não medem consumo ocioso do desktop.

No disco, o arquivo do Whisper Tiny ocupa 74,09 MiB. Os seis arquivos do plugin instalado ocupam 42,70 MiB, incluindo o motor, o modelo multilíngue, o detector de fala, TinyLID e licenças. Para Windows, o download do plugin é de 37,31 MiB.

A [avaliação externa FLEURS em português](https://dkaraush.github.io/tinyasr/benchmark.html) informa WER/CER de 24,23%/8,65% para Whisper Tiny e 6,53%/2,23% para TinyASR. No exemplo sintético local, ambos tiveram dificuldade com o nome do aplicativo. O Whisper Tiny escreveu “dos scribas” e o TinyASR escreveu “dos Kriba”. O TinyASR escreveu os números por extenso e o Whisper Tiny, em algarismos. O trecho isolado não permite estimar taxas de erro de reuniões reais.

Os [tempos por rodada](bench-whisper-tiny-vs-tinyasr.csv) e [picos de memória](bench-whisper-tiny-vs-tinyasr-ram.csv) ficam disponíveis para conferência.

### Comparação no mesmo computador

No Windows 11 x64 com Intel Core Ultra 9 185H, alternamos as versões embarcada experimental (cpp9), plugin .2 e plugin .3 em um único ensaio. A CLI abriu um processo novo por transcrição, com modelo instalado, CPU, áudio WAV sintético de 20,26 s, resumo desligado e perfis de teste separados. A comparação conferiu texto idêntico, motor, idioma e dispositivo. Descartamos o aquecimento de cada versão. A tabela mostra medianas de sete rodadas por caso de um canal.

| Cenário | Embarcada | Plugin .2 | Plugin .3 | Redução de tempo vs. .2 |
| --- | ---: | ---: | ---: | ---: |
| Português fixo | 597,39 ms | 907,97 ms | 594,18 ms | 34,6% |
| Detecção automática | 707,61 ms | 1.024,21 ms | 737,43 ms | 28,0% |
| Dois canais com TinyLID e diarização | 5.806,33 ms | 6.332,82 ms | 5.068,52 ms | 20,0% |
| Verificação integral pela CLI | — | 390,68 ms | 105,17 ms | 73,1% |

A diferença de 3,21 ms em português fixo fica dentro da variação entre rodadas. Com identificação automática, a versão .3 levou 4,2% a mais que a embarcada. A mediana histórica de 463,33 ms da edição embarcada veio de outra sessão com o comando `process`. Este ensaio executou `transcribe --cpu` em todas as versões e inclui a inicialização de cada processo. A verificação inclui iniciar a CLI e validar seis arquivos. O comando `--check` sempre recalcula os hashes.

Em duas faixas, a mediana de cinco rodadas da .3 ficou 12,7% abaixo da embarcada. A dispersão é grande e os intervalos se sobrepõem. Duplicamos a gravação de microfone como canal remoto para medir tempo de processamento. Esse ensaio não avalia a qualidade da separação de pessoas.

O [CSV das 107 medições](bench-tinyasr-native3.csv) registra `pt` (português fixo), `auto` (detecção automática), `dual` (duas faixas e diarização) e `check` (verificação completa). As linhas `thin` e `fat` pertencem ao ensaio de compilação separado. Consulte a [receita de reprodução](desktop-nativo.md#testes-reproduzíveis).

### Motor preparado durante a gravação

O teste `check-tiny-session` usa o caminho nativo de transcrição em um mesmo processo. Em cada sessão, um trabalhador prepara o modelo em segundo plano e a thread de teste aguarda essa preparação antes de cronometrar a primeira transcrição. Os números representam o tempo de processamento com a preparação concluída. O teste não usa microfone físico nem mede latência de captura.

| Sessão | Preparação | Primeira transcrição após preparar | Mediana das cinco seguintes |
| --- | ---: | ---: | ---: |
| 1 | 208 ms | 291,67 ms | 323,60 ms |
| 2 | 222 ms | 372,21 ms | 507,01 ms |
| 3 | 213 ms | 296,11 ms | 299,57 ms |

A mediana das três medianas foi 323,60 ms. A dispersão entre sessões é relevante. O tempo para abrir a CLI e o tempo de preparação estão fora da coluna de reutilização. O teste também alterou um byte do TinyLID, restaurou a data de modificação e confirmou a rejeição antes de validar a recuperação e a troca de idioma.

### Escolha de compilação do plugin

Comparamos dois builds locais isolados da mesma revisão Rust, com os hashes específicos de cada biblioteca fixados em sua respectiva cópia do desktop. Mantivemos otimização de nível 3, uma unidade de geração de código e seleção SIMD do TinyASR conforme o processador. O teste usou nove rodadas por caso e conferiu a igualdade do texto.

| Variante | DLL Windows | Português fixo | Detecção automática |
| --- | ---: | ---: | ---: |
| ThinLTO | 1.186.816 bytes | 769,94 ms | 711,00 ms |
| LTO completo | 1.180.672 bytes | 845,25 ms | 810,04 ms |

Os tempos dessa rodada comparam apenas as duas variantes locais. O LTO completo aumentou o tempo mediano em 9,8% e 13,9%, respectivamente. Mantivemos o ThinLTO e a revisão publicada do plugin. O [workflow](https://github.com/parallaxiserror/ScribaDev/actions/runs/52800071015) permite testar a outra opção manualmente sem substituir os artefatos publicados.

### Validação dos pacotes

A suíte local passou em 17/17 casos no Windows CPU e 18/18 no CUDA. Na primeira compilação incremental, o Ninja reaproveitou um objeto do teste do Whisper gerado antes da alteração em `SpeechOptions`. Recompilamos o teste, repetimos as suítes e declaramos a dependência explícita desse cabeçalho para Ninja com MSVC. Ambos os ZIPs extraídos instalaram o plugin publicado e validaram a transcrição com TinyLID em duas faixas e a diarização. O teste de sessão detectou adulteração mesmo com tamanho e data de modificação restaurados.

No [Windows do GitHub](https://github.com/parallaxiserror/ScribaDev/actions/runs/52800071024/job/163434991452), a compilação limpa passou nos 16 testes, no fluxo do plugin e no instalador. O teste de sessão no runner mediu 273 ms de preparação e 564,46 ms de mediana com o modelo carregado. O hardware é diferente do ensaio local.

Nos perfis de teste do Windows, o `doctor` das três versões confirmou TinyASR, o arquivo `en-es-it-pt.tzf` e a execução em CPU. Nos dois ZIPs da .3, `doctor --ui` retornou `UI OK` e `doctor --export` gerou arquivos ZIP legíveis. Em um perfil sem pesos o diagnóstico mostrou arquivo indisponível. Com os pesos locais do Large v3 Turbo, o pacote CUDA detectou a RTX 4070 e selecionou CUDA. O diagnóstico mostra a presença e a seleção do modelo. Para validar o conteúdo do plugin, use `components --model tinyasr --check`.

No [macOS Intel](https://github.com/parallaxiserror/ScribaDev/actions/runs/52800071024/job/163434990977), os 14 testes passaram em 112,69 s. O diagnóstico detectou Metal e CPU. O runner verificou o DMG, o download real, o reconhecimento em português nas duas faixas, a diarização e a invalidação do cache. A preparação do TinyASR levou 563 ms e a mediana de cinco transcrições com o modelo em memória foi 1.129,76 ms. A comparação com o binário embarcado e com Whisper Tiny foi executada no Windows.

No [macOS 26 em Apple Silicon](https://github.com/parallaxiserror/ScribaDev/actions/runs/52800071024/job/163458391682), a reexecução do mesmo commit da tag `v1.4.28-native.3` passou nos 14 testes em 31,71 s. A primeira tentativa tinha sido cancelada por falta de capacidade do GitHub. A CLI retornou `UI OK`, o `doctor` detectou Metal e CPU e o Whisper transcreveu duas faixas com Metal sem recorrer à CPU. O TinyASR foi baixado sob demanda. O teste confirmou TinyLID em português nas duas faixas, diarização, reutilização do motor e rejeição dos componentes adulterados. A preparação levou 178 ms e a mediana das cinco transcrições com o motor carregado foi 509,25 ms nesse runner.

O [DMG para Apple Silicon](https://github.com/parallaxiserror/ScribaDev/releases/download/v1.4.28-native.3/ScribaDev-Nativo-1.4.28-native.3-arm64.dmg) passou no `hdiutil verify`. O aplicativo tem assinatura local ad hoc, sem notarização. A inspeção dos cabeçalhos Mach-O confirmou ARM64 em `ScribaDevApp`, `scribadev` e `libscriba_desktop.dylib`. As 20 dependências nativas verificadas incluem ARM64 e x86_64. O [SHA-256 do DMG](https://github.com/parallaxiserror/ScribaDev/releases/download/v1.4.28-native.3/ScribaDev-Nativo-1.4.28-native.3-arm64.dmg.sha256) é `40a6207b83a7ed8f1d4241ace2aed6acb18114dac48d685eeaf1f2adb2df8497`.

## Versão 1.4.28-native.2 · Plugin sob demanda

A [compilação do plugin](https://github.com/parallaxiserror/ScribaDev/actions/runs/52793082729) validou a API 10 e os símbolos necessários no Windows x64 e no macOS Intel. O arquivo universal contém as arquiteturas x86_64 e arm64. Os sete [arquivos publicados](https://github.com/parallaxiserror/ScribaDev/releases/tag/tinyasr-api10-r1) tiveram seus hashes conferidos. Cada plataforma baixa seis deles, incluindo as licenças. O download soma 37,31 MiB no Windows e 38,70 MiB no Mac.

No Windows 11 x64, a suíte local de CPU passou nos 17 testes em 17,61 s. Em uma pasta sem Qt, o CTest identificou as bibliotecas ausentes e bloqueou o teste visual antes da inicialização. O teste de cancelamento da janela de download preservou as configurações. O FTLC compilou a verificação do núcleo e a ferramenta WAV.

O teste com o ZIP extraído usou um perfil vazio e o PATH restrito ao Windows. A CLI baixou, verificou e instalou os arquivos. O TinyLID detectou português nos dois canais. A transcrição continha os rótulos de microfone e participante remoto, com dados de diarização. A verificação rejeitou adulterações dos componentes, inclusive substituições de mesmo tamanho da biblioteca e do TinyLID. Também testamos a instalação por pasta local.

A validação no Windows da [versão 1.4.28-native.2](https://github.com/parallaxiserror/ScribaDev/releases/tag/v1.4.28-native.2) passou nos 16 testes em 18,53 s e confirmou o fluxo com o plugin e a instalação silenciosa. O teste adicional da suíte local usa uma gravação com dois locutores.

No macOS Intel, a [revisão fcc5143](https://github.com/parallaxiserror/ScribaDev/commit/fcc51432ad228a3989016648fee6185ccdb9e09e) passou nos 14 testes em 130,19 s. O runner verificou o DMG, carregou o plugin publicado e confirmou o português nos dois canais, a transcrição, a diarização e as verificações de integridade. O binário universal do plugin inclui ARM64, mas esse teste carregou a versão x86_64. O GitHub cancelou a execução em Apple Silicon sem iniciar nenhuma etapa por falta de capacidade de execução ARM64. A pré-release do aplicativo para Mac inclui somente a edição Intel.

A edição CUDA para arquitetura 8.9 levou 7 min 26 s na etapa Ninja com seis tarefas, sem contar configuração e testes. A suíte local passou nos 18 testes em 18,32 s, incluindo o modo sem CUDA. O diagnóstico do pacote reconheceu a NVIDIA GeForce RTX 4070 Laptop GPU. O TinyASR continua usando CPU em ambas as edições.

### Tempo de transcrição em CPU

Usamos o mesmo pacote portátil no Intel Core Ultra 9 185H e o áudio sintético de 20,26 s em `tests/fixtures/reuniao_exemplo/mic.wav`. Cada medição inclui iniciar a CLI, carregar o motor, executar `transcribe --cpu` e gravar os resultados. Os modelos já estavam instalados, com resumo desativado e áudio WAV. Após uma execução de aquecimento por motor, alternamos a ordem e calculamos a mediana de cinco execuções por cenário.

| Cenário | Whisper Tiny | TinyASR | Redução de tempo |
| --- | ---: | ---: | ---: |
| Microfone, português fixo e diarização desativada | 1.046,2 ms | 888,3 ms | 15,1% |
| Dois canais, idioma automático e diarização ativada | 6.112,2 ms | 5.595,1 ms | 8,5% |

No segundo cenário, duplicamos o microfone em `loopback.wav` para verificar o processamento simultâneo de faixas. Isso limita as conclusões sobre reuniões reais ou a qualidade da separação de pessoas. O [FLEURS em português](https://dkaraush.github.io/tinyasr/benchmark.html) exibido no aplicativo é uma avaliação externa de precisão. Os tempos acima medem o desempenho local.

## Validação da integração no fork

A execução no Windows do [commit 256afc6](https://github.com/parallaxiserror/ScribaDev/commit/256afc6a4f6f688bf38f9d0904fe22548150d10a) passou nos 14 testes em 12,05 s. O teste `recording-flow` passou em 6,92 s e o `offline-speech` em 5,03 s. A [execução anterior](https://github.com/allanrmartins/ScribaDev/actions/runs/52601464545/job/162784913820) havia atingido o limite de 90 s ao processar a gravação.

O ajuste evita a concorrência entre testes de inferência, reduz o número de threads do detector de fala e respeita a afinidade de CPU no Windows. Os limites de tempo foram mantidos. Com duas CPUs lógicas, os mesmos 14 testes passaram em 27,91 s. A suíte local de 15 casos inclui também a amostra pública com dois locutores e passou em 14,59 s.

Na pré-release `v1.4.28-native.1`, os 15 testes locais passaram em 15,32 s. No Windows, a [revisão c8940cb](https://github.com/parallaxiserror/ScribaDev/commit/c8940cb976ef875206a826c8e45db65a78bc9e32) foi testada no GitHub Actions e os 14 testes passaram em 10,53 s. O teste `recording-flow` levou 6,09 s e o `offline-speech` levou 4,34 s. O instalador foi executado em uma pasta nova e a verificação da interface no aplicativo instalado retornou `UI OK`.

## Large V3 Turbo na pré-release

No Windows x64, o build CUDA com seis tarefas levou 16 min 16 s na etapa Ninja, sem contar configuração e testes. O FTLC compilou o utilitário WAV e a verificação do núcleo. Os 16 testes passaram em 20,32 s. A execução no Windows da [tag v1.4.28-native.1](https://github.com/parallaxiserror/ScribaDev/releases/tag/v1.4.28-native.1) passou em 14 testes de CPU em 18,68 s e validou o instalador.

Processamos o mesmo áudio sintético de 20,26 s com o mesmo executável e `large-v3-turbo` em um perfil de teste. A medição inclui a inicialização da CLI e o carregamento do modelo. Usamos detecção de voz, áudio em WAV e resumo desativado. Após um aquecimento por dispositivo, alternamos a ordem de execução e verificamos o dispositivo efetivo, a transcrição e a nota exportada.

| Dispositivo | Teste 1 | Teste 2 | Teste 3 | Mediana |
|---|---:|---:|---:|---:|
| CPU | 20,5394 s | 21,5538 s | 21,3253 s | 21,3253 s |
| RTX 4070 Laptop com CUDA | 2,1600 s | 3,7299 s | 2,1395 s | 2,1600 s |

A razão entre as medianas foi **9,87×** neste ensaio. O teste mede tempo de processamento e não avalia a precisão do texto. Para repetir, disponibilize os pesos em `build/speech/ggml-large-v3-turbo.bin` e execute `./tools/bench-turbo.ps1 -Package CAMINHO_DO_PACOTE_CUDA`.

## Medições anteriores ao ajuste de CPU

Os dados abaixo foram coletados para a revisão `f53ae92` do porte. A versão publicada pelo fork tem identificação e canal de atualização próprios. O tamanho exato dos arquivos e seus hashes acompanham a release.

Windows 11 x64, Core Ultra 9 185H, Qt 6.11.3, MSVC, Ninja em Release, dependências em cache. Uma compilação limpa com sete tarefas e sem pesos de transcrição no cache levou 107,33 s. Os 13 testes que dispensam esses pesos passaram em 6,58 s. Na validação com pesos de teste externos, os 15 testes do CTest passaram em 9,52 s. A suíte cobre processamento de reunião, diarização de dois locutores, codecs, componentes Qt fora da tela e provedores HTTP simulados em loopback. O pacote foi verificado com PATH restrito ao sistema e perfil isolado. O pacote padrão contém 79 arquivos, ocupa 86,60 MiB e não inclui pesos do Whisper. Uma execução separada confirmou a ausência dos modelos Tiny e Turbo na instalação nova. Depois de instalar Large V3 Turbo em um perfil temporário, o comando `process` sem seleção explícita transcreveu a amostra com esse modelo em CPU.

A suíte Python de referência executou 1.434 testes com 18 pulados e quatro falhas. Os testes Qt da revisão original `a1b684e` também falharam nesses quatro casos no mesmo ambiente com PySide6 6.11.3. Três verificam ícones e um verifica a largura do botão Diagnóstico no log. Esses quatro casos pertencem à suíte do programa de referência.

## Desempenho do pacote em CPU

Uma execução de aquecimento por operação. Os tempos incluem iniciar o processo da CLI. Os testes de interface rodam fora da tela. A transcrição usa o áudio sintético de 20,26 s do repositório com Whisper Tiny instalado apenas no perfil temporário de teste, na CPU, resumo e diarização desligados, e saída WAV. Outras compilações e testes locais podem afetar os tempos. Os resultados não estimam a latência de gravação nem o desempenho do Turbo.

| Operação | Repetições | Mediana |
|---|---:|---:|
| Informar versão | 7 | 30,08 ms |
| Buscar no perfil temporário | 7 | 30,97 ms |
| Diagnosticar a interface | 7 | 120,71 ms |
| Processar reunião sintética | 3 | 1.144,15 ms |

[Medições individuais](medidas-cpp9.csv). Para repetir o ensaio use `tools/bench-native.ps1`.

No ensaio de arquivamento do mesmo trecho, o WAV original de 648.338 bytes resultou em 275.196 bytes em FLAC e 47.401 em Opus a 24 kbps. A codificação com verificação levou 18,66 ms e 164,53 ms pela mediana, respectivamente. O arquivamento usa mono a 16 kHz. [Dados dos codecs](codecs-cpp9.csv).

## Comparação visual da pré-release no Windows

O pacote gerou 360 imagens de 45 estados com quatro temas nas escalas de 100% e 150%. A comparação com as imagens de referência de [a1b684e](https://github.com/allanrmartins/ScribaDev/tree/a1b684ea1d4d2c7ddfa2d4a972c9a60eacd9237a) encontrou **316 imagens idênticas e 44 divergentes**. O teste usa dados sintéticos, data fixa nas telas de log e horas e uma pasta temporária com o nome esperado na tela de preferências.

| Tela | Imagens diferentes |
|---|---:|
| Tela inicial e gravação com o identificador `-native.1` | 16 |
| Preferências de gravação e vozes locais | 4 |
| Sobre e componentes | 8 |
| Assistente de hardware | 8 |
| Assistente de vozes | 8 |

[Contagens de pixels por tela](comparacao-visual-cpp9.csv). Na medição anterior, 332 imagens coincidiam. A identificação da versão na tela inicial e durante a gravação acrescentou 16 diferenças. O conteúdo das demais telas varia com os componentes nativos disponíveis e a configuração da diarização local. A comparação visual não determina o percentual de funcionalidades implementadas.

## macOS Intel

O primeiro teste em macOS Intel da [revisão c8940cb](https://github.com/parallaxiserror/ScribaDev/commit/c8940cb976ef875206a826c8e45db65a78bc9e32) passou nos 14 casos em 142,02 s. O aplicativo empacotado retornou `UI OK`, e o teste de transcrição usou Metal sem retornar à CPU. A criação da imagem de disco falhou com `Resource busy`. O script passou a repetir a operação, verificar a imagem e oferecer um ZIP verificado caso o DMG continue indisponível.

Na [revisão publicada da v1.4.28-native.1](https://github.com/parallaxiserror/ScribaDev/commit/ce0b97594cd2dcd203d0f2f41612241ff17572ef), os 14 testes passaram em 117,31 s, e o teste de duas faixas de áudio confirmou o uso de Metal. O DMG passou em `hdiutil verify`. Após o download, os 115 arquivos da imagem passaram na verificação de integridade. O ensaio Metal usa pesos de teste e um ambiente virtualizado diferente do Windows, o que impede uma comparação direta com a tabela de CUDA.

## Validações pendentes

Ainda faltam chamadas reais com dispositivos, migração de perfis acústicos históricos, provedores externos em produção, instaladores assinados e atualização em máquina limpa. No macOS, as permissões, o áudio do sistema em chamadas reais e a paridade visual ainda exigem validação interativa em hardware de destino.
