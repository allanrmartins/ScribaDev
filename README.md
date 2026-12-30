# ScribaDev · Desktop nativo

[**Baixar a v1.5 do fork de testes**](https://github.com/parallaxiserror/ScribaDev/releases/tag/v1.5) · [Guia nativo](docs/desktop-nativo.md) · [Testes e limitações](docs/resultado-cpp9.md) · [English](README.en.md)

O ScribaDev oferece o aplicativo e a CLI em **C++20, Qt 6 e whisper.cpp**. O pacote padrão não inclui pesos de transcrição nem exige Python.

- **Windows x64** · [Instalador](https://github.com/parallaxiserror/ScribaDev/releases/download/v1.5/ScribaDev-Nativo-1.5.0-setup.exe) · [ZIP portátil para CPU](https://github.com/parallaxiserror/ScribaDev/releases/download/v1.5/ScribaDev-v1.5-Windows-x64-CPU.zip) · [ZIP portátil para CUDA](https://github.com/parallaxiserror/ScribaDev/releases/download/v1.5/ScribaDev-v1.5-Windows-x64-CUDA.zip)
- **macOS Apple Silicon** · [DMG ARM64](https://github.com/parallaxiserror/ScribaDev/releases/download/v1.5/ScribaDev-Nativo-1.5.0-arm64.dmg)
- **macOS Intel** · [DMG x86_64](https://github.com/parallaxiserror/ScribaDev/releases/download/v1.5/ScribaDev-Nativo-1.5.0-x86_64.dmg)
- **SHA-256** · [Conferir os cinco pacotes](https://github.com/parallaxiserror/ScribaDev/releases/download/v1.5/SHA256SUMS.txt)

Se você usa uma pré-release `-native.N`, baixe a v1.5 manualmente. O verificador antigo só reconhece tags de pré-release.

No Windows, use o instalador ou extraia o ZIP inteiro e abra `ScribaDevApp.exe`. A edição CUDA foi compilada para GPUs NVIDIA de arquitetura 8.9, como a RTX 4070, e requer driver compatível com CUDA 13.5. No Mac, escolha ARM64 para Apple Silicon ou x86_64 para Intel. Arraste o aplicativo para Aplicativos. O instalador do Windows não é assinado e o app para Mac tem assinatura local ad hoc, sem notarização.

O assistente recomenda um modelo conforme a CPU, a memória e a GPU. Ele baixa o modelo escolhido e preserva a escolha existente. O padrão sem configuração é `large-v3-turbo`. Instale o modelo antes de usar a prévia ao vivo ou de trabalhar sem internet.

A partir da versão **1.4.28-native.2**, o assistente e **Configurações → Transcrição → Comparar modelos** mostram WER e CER do FLEURS em português. O [TinyASR com TinyLID](docs/desktop-nativo.md#tinyasr-e-tinylid) é opcional. Ao selecioná-lo, o aplicativo informa o espaço necessário e pede autorização para baixar o motor e os modelos.

A versão **1.4.28-native.3** verifica SHA-256 com as APIs do sistema e mantém o motor TinyASR carregado entre gravações. [Compare Whisper Tiny, TinyASR e as versões anteriores](docs/resultado-cpp9.md#whisper-tiny-e-tinyasr-na-mesma-versão).

> **Antes de testar**, use uma conta separada. O aplicativo original e o nativo compartilham configurações e gravações. Confira as [opções de retenção, arquivamento e nuvem](docs/desktop-nativo.md#uso-e-diagnóstico) antes de abrir dados reais. Grave somente com a autorização necessária.

Na [v1.5](docs/desktop-nativo.md#novidades-da-v15), use `scribadev live --desde 10m` para ler a prévia em andamento. Apontamentos inclui horas a compensar e migra o banco para o esquema 4. **Faça backup antes de atualizar**, pois a versão anterior não abre o banco migrado.

## Código-fonte

Este repositório contém a implementação nativa em [C++](native/). O [projeto CMake](native/CMakeLists.txt) compila o desktop e a CLI. Para comparar com a implementação anterior, consulte a [revisão anterior à migração](https://github.com/allanrmartins/ScribaDev/tree/df33a1ebef440734c222ef876f7b842b10dd5bf3).
