# ScribaDev nativo · C++20 e Qt 6

O aplicativo usa C++20, Qt 6 e whisper.cpp. O projeto CMake começa em `native/CMakeLists.txt`. Os scripts de compilação baixam os componentes ausentes e conferem os hashes dos modelos.

O compilador, o empacotamento, os testes CTest e a aplicação instalada dispensam Python, Cython, PySide6 e PyInstaller. Os projetos de referência do repositório permitem comparar o comportamento antigo. O ZIP de fontes nativas exclui esses projetos.

Esta é uma alternativa experimental. O fluxo de distribuição atual continua disponível. A variante nativa usa outro nome para o aplicativo no macOS, outra pasta de instalação no Windows e atalhos de inicialização separados. Os dados continuam compartilhados. Antes de substituir a versão anterior, consulte o [relatório de validação](resultado-cpp9.md). Para experimentar o aplicativo em uma máquina com uma instalação existente, use uma conta de teste. O desktop reconhece os dados e configurações do usuário atual e grava nesse perfil. Não mantenha as duas versões gravando simultaneamente.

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

Extraia a pasta inteira do pacote portátil antes de abrir **ScribaDevApp.exe**. O executável de terminal é **scribadev.exe**. Mantenha os arquivos Qt6Core, Qt6Widgets, Qt6Gui, Qt6Svg, Qt6Network e scriba_desktop, as pastas de plugins, os recursos e o modelo ao lado dos executáveis.

## macOS

A versão mínima prevista é macOS 14.2. Use Xcode com as ferramentas de linha de comando e CMake. A geração de DMG requer um Mac. Esse fluxo ainda precisa ser executado e validado no sistema de destino.

```bash
bash installer/macos/build-native.sh
```

O script prepara o SDK, gera o bundle, usa macdeployqt, aplica assinatura local ad hoc, verifica o pacote e chama hdiutil. A distribuição pública ainda depende de assinatura com identidade de desenvolvedor e validação no Mac de destino. O Info.plist inclui as descrições de acesso ao microfone e ao áudio do sistema. A captura de tela depende das permissões do macOS.

O Metal é habilitado por padrão, com os shaders incorporados à biblioteca. Use `SCRIBA_METAL=OFF` para uma compilação em CPU ou `BUNDLE_TURBO=ON` para incluir o modelo completo. O script testa a inferência com Metal quando o diagnóstico o detecta e o modelo de teste foi preparado conforme a seção de testes. Para exigir essa verificação, prepare primeiro o modelo de teste e use `REQUIRE_METAL=ON bash installer/macos/build-native.sh`. Para repetir o teste isolado, execute `build/metal8/check-speech tests/fixtures/reuniao_exemplo "$PWD/build/speech/ggml-tiny.bin" metal`. Esse comando falha se a inferência voltar à CPU.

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

O desktop verifica lançamentos públicos no repositório do ScribaDev no GitHub. A retenção automática volta a seguir os intervalos configurados após o início do aplicativo e a cada seis horas. Em `[audio]`, defina `retention_days = 0` para preservar reuniões normais e `prints_retention_days = 0` para preservar capturas. Gravações marcadas como teste são tratadas separadamente após 24 horas. O processo usa a lixeira. Para avaliar as gravações normais antes de abrir o desktop, use `scribadev purge --dry-run`.

Para manter o processamento local, use `whisper.engine = "local"` e desative o resumo externo ou configure o Ollama local. A modalidade `cloud` transmite áudio e vocabulário ao provedor configurado. Os recursos de resumo e chat podem transmitir texto ao provedor selecionado. Verifique essas opções em perfis migrados antes de usar gravações reais.

## Testes reproduzíveis

A compilação comum e os instaladores dispensam os pesos de transcrição. Para incluir os dois testes de inferência e executar os benchmarks, rode `cmake -DSCRIBA_SPEECH_TESTS=ON -P tools/speech_model.cmake` antes de configurar o CMake. Esse passo opcional, também usado na CI, baixa os pesos de teste em `build/speech`. O teste de fluxo simula a instalação no perfil temporário. Os pesos de teste ficam fora dos pacotes Windows e macOS.

```powershell
ctest --test-dir build/release9 -C Release -j 3 --output-on-failure
./tools/bench-native.ps1 -Package dist/cpp9/scribadev
./tools/audit-ui.ps1 -Package dist/cpp9/scribadev -Dialogs build/visual-dialogs
```

O benchmark usa a amostra sintética com Whisper Tiny. A comparação visual requer os PNGs originais em `build/visual` e `build/visual-dialogs`, que não acompanham o repositório. A compilação e o CTest independem desses arquivos. O CSV com as diferenças por tela acompanha o relatório.
