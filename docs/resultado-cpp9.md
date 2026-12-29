# ScribaDev nativo · Validação no Windows

O motor local é o whisper.cpp. O padrão para um perfil sem configuração é `large-v3-turbo`. O assistente recomenda o modelo de acordo com a GPU, a memória e a CPU e preserva uma escolha explícita já salva. O pacote padrão não contém pesos do Whisper. A prévia ao vivo usa o modelo local configurado, instalado pelo assistente ou pela CLI. Para usar o Turbo sem rede, gere o pacote com `-BundleTurbo` no Windows ou `BUNDLE_TURBO=ON` no macOS. Veja o [guia de compilação e migração](desktop-nativo.md).

**Use uma conta de teste.** A instalação experimental compartilha dados e preferências com a versão atual. Revise as opções de retenção, arquivamento e serviços externos antes de usar reuniões reais. Para preservar os WAVs, defina `keep_audio = true` e `archive_format = "wav"` em `[audio]`. A retenção das reuniões regulares é configurada separadamente e pode ser desativada com `retention_days = 0`. Reuniões marcadas como teste seguem outra regra, de 24 horas.

## Compilação e testes

Windows 11 x64, Core Ultra 9 185H, Qt 6.11.3, MSVC, Ninja em Release, dependências em cache. Uma compilação limpa com sete tarefas e sem pesos de transcrição no cache levou 107,33 s. Os 13 testes que dispensam esses pesos passaram em 6,58 s. Na validação com pesos de teste externos, os 15 testes do CTest passaram em 9,52 s. A suíte cobre processamento de reunião, diarização de dois locutores, codecs, componentes Qt fora da tela e provedores HTTP simulados em loopback. O pacote foi verificado com PATH restrito ao sistema e perfil isolado. O pacote padrão contém 79 arquivos, ocupa 86,60 MiB e não inclui pesos do Whisper. Uma execução separada confirmou a ausência dos modelos Tiny e Turbo na instalação nova. Depois de instalar Large V3 Turbo em um perfil temporário, o comando `process` sem seleção explícita transcreveu a amostra com esse modelo em CPU.

A suíte Python de referência executou 1.434 testes com 18 pulados e quatro falhas. Os testes Qt da revisão original `a1b684e` também falharam nesses quatro casos no mesmo ambiente com PySide6 6.11.3. Três verificam ícones e um verifica a largura do botão Diagnóstico no log. O PR preserva as fontes e testes da versão Python.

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

## Comparação visual

O pacote gerou 360 imagens de 45 estados com quatro temas nas escalas de 100% e 150%. A comparação com as imagens de referência de [a1b684e](https://github.com/allanrmartins/ScribaDev/tree/a1b684ea1d4d2c7ddfa2d4a972c9a60eacd9237a) encontrou **332 imagens idênticas e 28 divergentes**. O teste usa dados sintéticos, data fixa nas telas de log e horas e uma pasta temporária com o nome esperado na tela de preferências.

| Tela | Imagens diferentes |
|---|---:|
| Gravação e vozes locais | 4 |
| Sobre e componentes | 8 |
| Assistente de hardware | 8 |
| Assistente de vozes | 8 |

[Contagens de pixels por tela](comparacao-visual-cpp9.csv). O conteúdo varia com os componentes nativos disponíveis e a configuração da diarização local. A comparação visual não determina o percentual de funcionalidades implementadas.

## Validações pendentes

Ainda faltam chamadas reais com dispositivos, migração de perfis acústicos históricos, provedores externos em produção, instaladores assinados e atualização em máquina limpa. O macOS exige validação própria de compilação, permissões, áudio do sistema, aceleração Metal, interface e DMG. Os resultados acima se referem ao pacote Windows em CPU.
