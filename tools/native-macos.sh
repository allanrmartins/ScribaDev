#!/bin/bash
set -euo pipefail
if [[ "$(uname -m)" != arm64 ]]; then
    echo "A distribuição para macOS requer Apple Silicon em modo nativo (arm64)." >&2
    exit 1
fi
cd "$(dirname "$0")/.."
qt="${QT_ROOT_DIR:-$PWD/build/qt/6.11.3/macos}"
build="${BUILD_DIR:-build/metal8}"
stage="${STAGE_DIR:-dist/native-macos}"
app="$stage/ScribaDev-Nativo.app"
if [[ -e "$app" ]]; then echo "Escolha um STAGE_DIR novo" >&2; exit 1; fi
cmake -DSCRIBA_BUNDLE_TURBO="${BUNDLE_TURBO:-OFF}" -P tools/speech_model.cmake
cmake -P tools/speech_archives.cmake
cmake -S native -B "$build" -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$qt" -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=14.2 -DBUILD_TESTING=ON -DSCRIBA_METAL="${SCRIBA_METAL:-ON}" -DSCRIBA_DIARIZATION=ON
cmake --build "$build" --config Release --parallel 4
export QT_QPA_FONTDIR="/System/Library/Fonts/Supplemental"
ctest --test-dir "$build" -C Release -j 3 --output-on-failure --timeout 180
mkdir -p "$stage"
ditto "$build/ScribaDevApp.app" "$app"
resources="$app/Contents/Resources"
for model in "$resources"/models/*; do
    case "$(basename "$model")" in
        ggml-silero-v5.1.2.bin|silero.LICENSE|whisper-model-LICENSE.txt|diarization) ;;
        *) echo "Componente inesperado em models. Use um BUILD_DIR novo." >&2; exit 1 ;;
    esac
done
if [[ "${BUNDLE_TURBO:-OFF}" = ON ]]; then
    cp build/speech/ggml-large-v3-turbo.bin "$resources/models/"
fi
cp LICENSE THIRD-PARTY-LICENSES.md native/vendor/toml.LICENSE "$build/archive-codecs/archive-audio.LICENSE" "$resources/"
icons="$build/scriba.iconset"
mkdir -p "$icons"
for size in 16 32 128 256 512; do
    for factor in 1 2; do
        suffix=""
        if [[ "$factor" = 2 ]]; then suffix="@2x"; fi
        sips -Z $(( size * factor )) scriba/assets/scriba.png --out "$icons/icon_${size}x${size}${suffix}.png" >/dev/null
    done
done
iconutil -c icns "$icons" -o "$resources/scriba.icns"
"$qt/bin/macdeployqt" "$app" -executable="$app/Contents/Frameworks/libscriba_desktop.dylib" -executable="$app/Contents/MacOS/scribadev" -always-overwrite
for plugin in platforms/libqoffscreen.dylib iconengines/libqsvgicon.dylib; do
    target="$app/Contents/PlugIns/$plugin"
    if [[ ! -f "$target" ]]; then
        mkdir -p "$(dirname "$target")"
        cp "$qt/plugins/$plugin" "$target"
        if ! otool -l "$target" | grep -F '@loader_path/../../Frameworks' >/dev/null; then
            install_name_tool -add_rpath '@loader_path/../../Frameworks' "$target"
        fi
    fi
done
for binary in "$app/Contents/MacOS/"{ScribaDevApp,scribadev} "$app/Contents/Frameworks/libscriba_desktop.dylib"; do
    lipo "$binary" -verify_arch arm64
done
codesign --force --deep --sign - "$app"
codesign --verify --deep --strict "$app"
if find "$app" -iname '*python*' -o -iname '*pyside*' -o -iname '*.py' | grep -q .; then exit 1; fi
env -u DYLD_LIBRARY_PATH -u QT_PLUGIN_PATH QT_QPA_PLATFORM=offscreen "$app/Contents/MacOS/scribadev" --check-runtime
"$build/check-providers" "$app/Contents/MacOS/scribadev" "$PWD/tests/fixtures/reuniao_exemplo"
profile=$(mktemp -d)
mkdir -p "$profile/Library/Application Support/ScribaDev"
diagnosis=$(env -u DYLD_LIBRARY_PATH -u QT_PLUGIN_PATH HOME="$profile" QT_QPA_PLATFORM=offscreen "$app/Contents/MacOS/scribadev" doctor)
printf '%s\n' "$diagnosis"
if [[ "$diagnosis" != *"Disponíveis:"* ]]; then echo "Diagnóstico incompleto" >&2; exit 1; fi
if [[ "$diagnosis" == *"Disponíveis: "*"metal"* && -f "$PWD/build/speech/ggml-tiny.bin" ]]; then
    "$build/check-speech" tests/fixtures/reuniao_exemplo "$PWD/build/speech/ggml-tiny.bin" metal
elif [[ "${REQUIRE_METAL:-OFF}" = ON ]]; then
    echo "Metal e modelo de teste são obrigatórios para a validação solicitada" >&2
    exit 1
fi
out="${1:-installer/macos/out}"
mkdir -p "$out"
version=$("$app/Contents/MacOS/scribadev" --version | sed 's/^scribadev v//')
ln -s /Applications "$stage/Applications"
base="ScribaDev-Nativo-$version-arm64"
# A hosted runner may temporarily have no disk image device available.
# Keep incomplete images out of the directory uploaded by CI.
scratch=$(mktemp -d)
for delay in 0 5 15; do
    sleep "$delay"
    image="$scratch/$delay.dmg"
    if hdiutil create -srcfolder "$stage" -format UDZO -volname ScribaDev "$image" &&
       hdiutil verify "$image"; then
        mv "$image" "$out/$base.dmg"
        exit 0
    fi
done
echo "DMG indisponível. Verificando a distribuição ZIP do aplicativo." >&2
ditto -c -k --sequesterRsrc --keepParent "$app" "$scratch/$base.zip"
ditto -x -k "$scratch/$base.zip" "$scratch/test"
restored="$scratch/test/ScribaDev-Nativo.app"
codesign --verify --deep --strict "$restored"
env -u DYLD_LIBRARY_PATH -u QT_PLUGIN_PATH HOME="$profile" QT_QPA_PLATFORM=offscreen "$restored/Contents/MacOS/scribadev" --check-runtime
mv "$scratch/$base.zip" "$out/$base.zip"
