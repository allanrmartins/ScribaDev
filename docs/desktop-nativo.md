# ScribaDev nativo · C++20 e Qt 6

[**Baixar a versão nativa do fork de testes**](https://github.com/parallaxiserror/ScribaDev/releases/tag/v1.5) · [Validação no Windows e macOS](resultado-cpp9.md) · [Compilações do fork](https://github.com/parallaxiserror/ScribaDev/actions/workflows/native.yml)

## Primeira execução

1. Na página da versão, escolha o pacote do seu sistema em **Assets**. `Source code` contém os arquivos para compilação. O ZIP portátil do Windows inclui o aplicativo e a CLI. Extraia a pasta completa.
2. Use uma conta de teste se já possui gravações. No Windows, execute `ScribaDevApp.exe`. No Mac, escolha ARM64 para Apple Silicon ou x86_64 para Intel e arraste `ScribaDev-Nativo.app` para Aplicativos.
3. No assistente, confira a recomendação de hardware e instale o modelo de transcrição. O pacote padrão vem sem pesos do Whisper. Só é possível transcrever localmente sem internet depois de instalar o modelo.
4. Para conferir a instalação, abra um terminal na pasta do executável e execute `./scribadev.exe doctor` no Windows. A linha **Arquivo** indica se o modelo configurado está disponível. No Mac, a CLI fica em `Contents/MacOS/scribadev` no pacote do aplicativo.

A pré-release é experimental. O instalador Windows não tem assinatura digital. Antes de executar um arquivo baixado, compare seu hash com o valor em `SHA256SUMS.txt` (Windows e Mac Intel) ou no arquivo `.sha256` (Apple Silicon) usando `Get-FileHash -Algorithm SHA256 .\NOME_DO_ARQUIVO` no PowerShell ou `shasum -a 256 NOME_DO_ARQUIVO` no macOS.

## TinyASR e TinyLID

A partir de `1.4.28-native.2`, abra **Configurações → Transcrição → Comparar modelos** ou escolha **TinyASR** no assistente. A janela de confirmação informa o tamanho de cada item e o espaço em disco. É possível pausar, retomar ou cancelar. A seleção anterior continua válida se o download não terminar. O pacote inicial não inclui o plugin nem os pesos de transcrição.

O TinyASR usa a CPU. A opção automática usa o TinyLID para identificar português, espanhol, italiano ou inglês por canal. É possível escolher o idioma manualmente. A separação dos participantes continua a cargo do módulo de diarização do ScribaDev.

A comparação usa [FLEURS em português do projeto TinyASR](https://dkaraush.github.io/tinyasr/benchmark.html). WER mede erros por palavra e CER por caractere. Taxas menores indicam menos erros nesse conjunto de 399 a 400 áudios por modelo. O Whisper Medium fica sem pontuação porque ele não participou da mesma avaliação. Os números são referências publicadas e podem variar em reuniões reais.

Para instalar, verificar ou importar os arquivos de um computador conectado, use a CLI.

```sh
scribadev components --model tinyasr
scribadev components --model tinyasr --check
scribadev components --model tinyasr --from "pasta-do-plugin"
```

A importação offline precisa da biblioteca do sistema (`tinyasr.dll` ou `libtinyasr.dylib`), dos três arquivos `.qz`, de `LICENSE` e de `silero.LICENSE` da [mesma revisão](https://github.com/parallaxiserror/ScribaDev/releases/tag/tinyasr-api10-r1). A instalação fica em `plugins/tinyasr/api10-r1` no perfil. O aplicativo verifica o SHA-256 dos arquivos baixados e descompactados antes de ativar a pasta. A CLI instala os arquivos sem alterar a escolha salva do modelo.

A versão `1.4.28-native.3` usa CNG no Windows e CommonCrypto no macOS para verificar SHA-256. A instalação, o comando `--check` e cada carregamento de um motor novo conferem todos os componentes, incluindo o TinyLID quando o idioma é fixo. O motor recebe os bytes dos modelos já verificados. Nenhum hash de referência vem do perfil ou do servidor.

Quando o TinyASR já está instalado e selecionado para transcrição local, o desktop prepara o motor durante a gravação. Com a prévia ligada, a própria prévia faz a preparação. Sem prévia, a fila de trabalho prepara o motor sem bloquear a captura. O modo automático inicializa o TinyLID. O idioma fixo dispensa essa inicialização.

O aplicativo mantém um modelo em memória para as próximas transcrições da sessão. Cada gravação recebe decodificadores próprios. Antes de reutilizar o modelo, o aplicativo verifica caminho, identidade, tamanho e datas de modificação e alteração de cada arquivo. Mudanças invalidam a cópia residente. Trocar entre idioma automático e fixo também provoca novo carregamento. O cache não é gravado em disco e chamadas distintas da CLI não o compartilham. Uma sessão com o modelo carregado mantém memória reservada após o processamento.

O [workflow do plugin](../.github/workflows/tinyasr.yml) compila o código Rust da revisão fixada de TinyASR para Windows x64 e macOS universal e verifica os símbolos da API 10. O desktop C++ não precisa do compilador Rust. Para publicar uma nova compilação, use outra revisão e outra tag e atualize os tamanhos e hashes em [tiny_plugin.hpp](../native/tiny_plugin.hpp). Os binários de uma revisão publicada precisam permanecer intactos.

## Compilação

O aplicativo usa C++20, Qt 6 e whisper.cpp. O projeto CMake começa em `native/CMakeLists.txt`. Os scripts de compilação baixam os componentes ausentes e conferem os hashes dos modelos.

O compilador, o empacotamento, os testes CTest e a aplicação instalada dispensam Python, Cython, PySide6 e PyInstaller. O desktop e a CLI ficam em `native/`. Os links de download da v1.5 levam à distribuição nativa do fork de testes. A [última revisão antes da migração](https://github.com/allanrmartins/ScribaDev/tree/df33a1ebef440734c222ef876f7b842b10dd5bf3) está no histórico do Git.

Esta versão é experimental. A variante nativa usa outro nome para o aplicativo no macOS, outra pasta de instalação no Windows e atalhos de inicialização separados. Os dados continuam compartilhados. Antes de substituir a versão anterior, consulte o [relatório de validação](resultado-cpp9.md). Para experimentar o aplicativo em uma máquina com uma instalação existente, use uma conta de teste. O desktop reconhece os dados e configurações do usuário atual e grava nesse perfil. Não mantenha as duas versões gravando simultaneamente.

## Windows x64

Use PowerShell 7.2 ou superior, CMake 3.24 ou posterior, Visual Studio com a carga de C++ para desktop, Windows SDK e o redistribuível x64 do Visual C++. O pacote medido usa MSVC 19.52, Qt 6.11.3 e um processador com AVX2. Execute a partir da raiz com o CMake disponível no PATH.

```powershell
cmake -P tools/qt-sdk.cmake
./tools/native-windows.ps1
```

O pacote padrão é gerado sem pesos do Whisper. O script confere os hashes dos componentes, compila em Release com seis tarefas, executa o CTest, separa os arquivos de distribuição e testa a CLI e a interface com o PATH restrito ao Windows. O destino inicial é `dist/cpp9/scribadev`. Indique uma pasta nova por `-Stage` em montagens posteriores para impedir que sobrem DLLs de outra versão. Um SDK existente pode ser indicado por `-Qt`. Para o instalador, disponibilize o comando ISCC do Inno Setup 6 e execute `./installer/windows/build-native.ps1`.

Para compilar o teste do núcleo e a ferramenta de inspeção e reparo de WAV com o FTLC, forneça `-Ftlc caminho/ftlc.exe` ao script Windows. O desktop, o Qt e o backend de voz usam a cadeia MSVC. Sem FTLC, o CMake também compila o utilitário e o teste.

### Aceleração NVIDIA

No Developer PowerShell x64 do Visual Studio, execute os comandos abaixo para montar uma distribuição com o plugin opcional. O SDK é extraído no projeto, sem alterar os drivers do computador. Para uma compilação direcionada à RTX 4070, use `-CudaArchitectures 89`. Para integrar o Large V3 Turbo ao pacote offline, acrescente `-BundleTurbo`. O diretório de build da variante CUDA usa Ninja.

```powershell
./tools/cuda-sdk.ps1
./tools/native-windows.ps1 -Cuda -CudaToolkit build/cuda135 -Stage dist/cuda/scribadev
```

Use `scribadev components --cuda` para verificar a disponibilidade do plugin. A opção `--cpu` em `process` e `transcribe` força a CPU local. O arquivo `meta.json` registra o dispositivo solicitado, o efetivo e o motivo de eventual retorno à CPU. A opção `SCRIBA_DISABLE_CUDA=1` permite simular ausência de CUDA. A instalação do driver continua a cargo do sistema. A compilação com CUDA 13.5.1 foi validada neste Windows com MSVC 19.52. O compilador 13.2.1 falhou durante a identificação do compilador pelo CMake.

Extraia a pasta inteira do pacote portátil antes de abrir **ScribaDevApp.exe**. O executável de terminal é **scribadev.exe**. Mantenha os arquivos Qt6Core, Qt6Widgets, Qt6Gui, Qt6Svg, Qt6Network e scriba_desktop, as pastas de plugins, os recursos e a pasta `models` ao lado dos executáveis. Ela contém componentes de detecção de fala e identificação de locutores. Os pesos do Whisper baixados pelo assistente ficam no perfil do usuário.

## macOS

Em **Sobre Este Mac**, escolha o [pacote ARM64](https://github.com/parallaxiserror/ScribaDev/releases/download/v1.5/ScribaDev-Nativo-1.5.0-arm64.dmg) se aparecer um chip Apple e o pacote x86_64 se aparecer um processador Intel. Para conferir a integridade do download ARM64, salve também o [arquivo de verificação](https://github.com/parallaxiserror/ScribaDev/releases/download/v1.5/SHA256SUMS.txt) na mesma pasta e execute nela `grep 'arm64.dmg$' SHA256SUMS.txt | shasum -a 256 -c -`.

A versão mínima prevista é macOS 14.2. Use Xcode com as ferramentas de linha de comando e CMake. A geração de DMG requer um Mac. O script verifica a imagem com `hdiutil verify`. Se a criação ou a verificação da imagem falhar nas três tentativas, o script gera um ZIP com `ditto`, extrai o aplicativo e verifica novamente a assinatura local e a interface.

```bash
bash installer/macos/build-native.sh
```

O script prepara o SDK, gera o bundle, usa macdeployqt, aplica assinatura local ad hoc, verifica o pacote e chama hdiutil. A distribuição pública ainda depende de assinatura com identidade de desenvolvedor e validação no Mac de destino. O Info.plist inclui as descrições de acesso ao microfone e ao áudio do sistema. A captura de tela depende das permissões do macOS.

O Metal é habilitado por padrão, com os shaders incorporados à biblioteca. Use `SCRIBA_METAL=OFF` para uma compilação em CPU ou `BUNDLE_TURBO=ON` para incluir o modelo completo. O script testa a inferência com Metal quando o diagnóstico o detecta e o modelo de teste foi preparado conforme a seção de testes. Para exigir essa verificação, prepare primeiro o modelo de teste e use `REQUIRE_METAL=ON bash installer/macos/build-native.sh`. Para repetir o teste isolado, execute `build/metal8/check-speech tests/fixtures/reuniao_exemplo "$PWD/build/speech/ggml-tiny.bin" metal`. Esse comando falha se a inferência voltar à CPU.

## Novidades da v1.5

- `scribadev live --desde 10m --json` consulta a reunião em andamento. Use `--pasta PASTA` para ler os arquivos de prévia de outra reunião. A janela aceita segundos, minutos ou horas. Sem unidade, o valor indica minutos. O comando lê as trilhas de microfone e áudio do sistema geradas por **Transcrever ao vivo**. Os códigos de saída são 0 para consulta concluída, 1 para nenhuma reunião em andamento, 2 para parâmetros inválidos e 3 para prévia indisponível.
- O painel de transcrição acompanha as novas falas. Role para cima para reler um trecho e volte ao fim para retomar o acompanhamento.
- Em **Apontamentos**, escolha **hora extra** ou **horas a compensar**. A CLI aceita `timesheet add --extra` ou `timesheet add --compensar`. A coluna H do XLSX preserva a categoria. No agrupamento, hora extra tem prioridade.
- **Antes de atualizar**, salve uma cópia do perfil com o aplicativo fechado. Ao abrir os apontamentos, o banco migra para o esquema 4. As versões que só aceitam o esquema 3 não conseguem reabrir o banco migrado. Para retornar a uma delas, use a cópia anterior.

## Uso e diagnóstico

```powershell
./scribadev.exe --version
./scribadev.exe doctor --ui
./scribadev.exe --check-runtime
./scribadev.exe devices
./scribadev.exe search --json --limit 10
./scribadev.exe show 1 --json --transcript
./scribadev.exe purge --dry-run
```

Para salvar os dados de diagnóstico em uma pasta existente, execute `scribadev doctor --export PASTA`. Revise os registros antes de compartilhá-los. O diagnóstico de interface usa um perfil temporário e renderiza a tela inicial. A verificação completa abre os demais componentes fora da tela, testa configurações e metadados de capturas sintéticas e entra no laço de eventos. Para verificar manualmente uma gravação compatível, copie a pasta de reunião e execute `scribadev process PASTA`. O comando gera a transcrição, grava a nota, exporta e atualiza o índice. O reprocessamento cria cópias .bak da nota e da transcrição.

O perfil sem modelo configurado usa `large-v3-turbo`. Um modelo salvo explicitamente no TOML continua valendo. O assistente recomenda Turbo para NVIDIA com CUDA disponível e pelo menos 3.000 MiB de VRAM ou Apple Silicon com Metal. Em CPU recomenda Medium com pelo menos 16 GiB de RAM e oito núcleos lógicos, Small com pelo menos 8 GiB e Tiny nas demais máquinas. A prévia ao vivo usa o modelo local configurado. O assistente pode baixar o modelo escolhido na primeira execução. Para usar a prévia, instale esse modelo antes de gravar. Para a CLI, use `scribadev components --model large-v3-turbo` antes do processamento se os pesos não estiverem presentes. A distribuição GGML exige arquivos próprios, diferentes dos arquivos usados pelo faster-whisper.


Ative a diarização nas preferências se quiser identificar as vozes remotas. A análise é local em CPU, usa modelos ONNX e pode ser adiada enquanto o computador estiver na bateria. A opção `--speakers N` grava o número de vozes remotas no registro da reunião. Para conferir os arquivos instalados, use `scribadev components --voices`. A leitura de FLAC e Opus foi acrescentada à transcrição de reuniões antigas. A gravação de trabalho é WAV. Depois do processamento em uma pasta gerenciada, `audio.archive_format` permite `wav`, `flac` ou `opus` (padrão). A conversão usa mono a 16 kHz e valida os arquivos antes de enviar os WAVs à lixeira. Se precisar preservar a taxa e os canais originais, deixe `audio.keep_audio = true` e `audio.archive_format = "wav"`. O corte preserva o original.

O desktop compilado deste repositório consulta as [releases do projeto](https://github.com/allanrmartins/ScribaDev/releases). A partir da v1.5, só oferece versões estáveis `vX.Y` ou `vX.Y.Z` com pacote `ScribaDev-Nativo-`. A distribuição do fork consulta as releases do próprio fork. O plugin opcional é baixado separadamente do fork e validado por SHA-256 antes do uso. A retenção automática volta a seguir os intervalos configurados após o início do aplicativo e a cada seis horas. Em `[audio]`, defina `retention_days = 0` para preservar reuniões normais e `prints_retention_days = 0` para preservar capturas. Gravações marcadas como teste são tratadas separadamente após 24 horas. O processo usa a lixeira. Para avaliar as gravações normais antes de abrir o desktop, use `scribadev purge --dry-run`.

Para manter o processamento local, use `whisper.engine = "local"` e desative o resumo externo ou configure o Ollama local. A modalidade `cloud` transmite áudio e vocabulário ao provedor configurado. Os recursos de resumo e chat podem transmitir texto ao provedor selecionado. Verifique essas opções em perfis migrados antes de usar gravações reais.

## Testes reproduzíveis

O script `tools/bench-tinyasr.ps1` compara a CLI atual com executáveis anteriores, se disponíveis. Use PowerShell 7.3 ou mais recente, com CMake no PATH. Passe o caminho completo de cada executável e uma pasta com os arquivos oficiais do plugin. Apenas a instalação usa essa pasta. Os tempos incluem a abertura da CLI e o processamento de uma gravação sintética em perfil temporário. Inclua `-Dual` para duplicar a amostra no canal remoto e ativar a diarização.

```powershell
./tools/bench-tinyasr.ps1 -Current $atual -Package $componentes -Previous $anterior -Embedded $embarcado -Trials 7
./tools/bench-tinyasr.ps1 -Current $atual -Package $componentes -Previous $anterior -Embedded $embarcado -Trials 5 -Dual
```

A execução manual do workflow do TinyASR oferece `thin` e `fat` para o parâmetro LTO. O comando local equivalente é `./tools/build-tinyasr.ps1 -Lto fat -Output build/trial-fat`. Em ambos os casos o código Rust mantém a seleção SIMD do projeto original. Cada compilação gera um candidato separado. O aplicativo só aceita os arquivos cujos hashes foram incorporados ao código. Para comparar dois candidatos, use compilações de teste isoladas com os hashes correspondentes.

No Windows, compile os testes pelo CMake. Para conferir a interface, execute `ctest --test-dir build/release9 -C Release -R desktop-visual --output-on-failure`. O CTest verifica as bibliotecas Qt e os plugins com `qt-runtime` antes de iniciar os processos que dependem deles. Se algum arquivo estiver ausente, recompile com `cmake --build build/release9 --config Release`. Para conferir um pacote avulso sem iniciar a interface, execute `cmake -Druntime=dist/cpp9/scribadev -P native/check_qt_runtime.cmake`.

O CTest executa os testes de inferência um de cada vez para evitar disputa pela CPU. Outros testes continuam em paralelo. O arquivo `native/whisper_vad.cmake` ajusta apenas a cópia de compilação de whisper.cpp 1.8.2. O detector de fala Silero usa uma thread. O decodificador continua configurável e, no modo automático do Windows, respeita a afinidade do processo.

A compilação comum e os instaladores dispensam os pesos de transcrição. Para incluir os dois testes de inferência e executar os benchmarks, rode `cmake -DSCRIBA_SPEECH_TESTS=ON -P tools/speech_model.cmake` antes de configurar o CMake. Esse passo opcional, também usado na CI, baixa os pesos de teste em `build/speech`. O teste de fluxo simula a instalação no perfil temporário. Os pesos de teste ficam fora dos pacotes Windows e macOS.

```powershell
ctest --test-dir build/release9 -C Release -j 3 --output-on-failure
./tools/bench-native.ps1 -Package dist/cpp9/scribadev
./tools/audit-ui.ps1 -Package dist/cpp9/scribadev -Dialogs build/visual-dialogs
```

O benchmark usa a amostra sintética com Whisper Tiny. A comparação visual requer os PNGs originais em `build/visual` e `build/visual-dialogs`, que não acompanham o repositório. A compilação e o CTest independem desses arquivos. O CSV com as diferenças por tela acompanha o relatório.
