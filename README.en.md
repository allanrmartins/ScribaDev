# ScribaDev · Native desktop

[**Download v1.5 from the test fork**](https://github.com/parallaxiserror/ScribaDev/releases/tag/v1.5) · [Build guide in Portuguese](docs/desktop-nativo.md) · [Validation and limitations](docs/resultado-cpp9.md) · [Português](README.md)

ScribaDev provides a desktop app and CLI built with **C++20, Qt 6 and whisper.cpp**. The standard package ships without transcription weights and requires no Python runtime.

- **Windows x64** · [Installer](https://github.com/parallaxiserror/ScribaDev/releases/download/v1.5/ScribaDev-Nativo-1.5.0-setup.exe) · [Portable CPU ZIP](https://github.com/parallaxiserror/ScribaDev/releases/download/v1.5/ScribaDev-v1.5-Windows-x64-CPU.zip) · [Portable CUDA ZIP](https://github.com/parallaxiserror/ScribaDev/releases/download/v1.5/ScribaDev-v1.5-Windows-x64-CUDA.zip)
- **macOS Apple Silicon** · [DMG ARM64](https://github.com/parallaxiserror/ScribaDev/releases/download/v1.5/ScribaDev-Nativo-1.5.0-arm64.dmg)
- **macOS Intel** · [DMG x86_64](https://github.com/parallaxiserror/ScribaDev/releases/download/v1.5/ScribaDev-Nativo-1.5.0-x86_64.dmg)
- **SHA-256** · [Verify all five packages](https://github.com/parallaxiserror/ScribaDev/releases/download/v1.5/SHA256SUMS.txt)

Users of earlier `-native.N` builds should download v1.5 manually. The old update checker only recognizes preview tags.

On Windows, run the installer or extract the full ZIP and launch `ScribaDevApp.exe`. The CUDA package targets NVIDIA compute capability 8.9, such as the RTX 4070, and requires a CUDA 13.5 compatible driver. On Mac, choose ARM64 for Apple Silicon or x86_64 for Intel. Drag the app to Applications. The Windows installer is unsigned. The Mac app uses an ad hoc signature and is not notarized.

The setup wizard recommends a model based on CPU, memory and GPU. It downloads the selected model and preserves existing preferences. The default for an unconfigured profile is `large-v3-turbo`. Install the model before starting live transcription or working offline.

Starting with **1.4.28-native.2**, the setup wizard and transcription settings show Portuguese FLEURS word and character error rates. [TinyASR with TinyLID](docs/desktop-nativo.md#tinyasr-e-tinylid) is optional. Selecting it opens a confirmation dialog with download and storage sizes.

Version **1.4.28-native.3** uses native SHA-256 APIs and reuses the verified TinyASR model between recordings. [Compare Whisper Tiny, TinyASR and earlier builds](docs/resultado-cpp9.md#whisper-tiny-e-tinyasr-na-mesma-versão).

> **Use a separate test account.** The original and native apps share settings and recordings. Review retention, audio archiving and cloud settings before opening real recordings. Obtain the required consent before recording.

In [v1.5](docs/desktop-nativo.md#novidades-da-v15), use `scribadev live --desde 10m` to read the live preview. Timesheets now support compensatory time and migrate the database to schema 4. **Back up before upgrading** because earlier versions cannot open the migrated database.

## Source code

This repository contains the native [C++ implementation](native/). The [CMake project](native/CMakeLists.txt) builds the desktop app and CLI. For comparison, the previous implementation is available in the [Git history](https://github.com/allanrmartins/ScribaDev/tree/df33a1ebef440734c222ef876f7b842b10dd5bf3).
