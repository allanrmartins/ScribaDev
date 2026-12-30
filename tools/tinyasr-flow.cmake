cmake_minimum_required(VERSION 3.24)
if(WIN32)
    get_filename_component(runtime "${cli}" DIRECTORY)
    if(EXISTS "${runtime}/Qt6Cored.dll" AND NOT EXISTS "${runtime}/Qt6Core.dll")
        set(suffix d)
    endif()
    include("${CMAKE_CURRENT_LIST_DIR}/../native/check_qt_runtime.cmake")
endif()
# CI uses a fresh profile. For offline runs, pass the directory containing
# the DLL/dylib, the three .qz files and both licenses via -Dlocal_package=...
if(NOT IS_ABSOLUTE "${cli}" OR NOT EXISTS "${cli}")
    message(FATAL_ERROR "Specify an absolute -Dcli path to the packaged scribadev executable")
endif()
string(RANDOM LENGTH 16 ALPHABET "0123456789abcdef" nonce)
set(home "${CMAKE_CURRENT_BINARY_DIR}/tinyasr-test-${nonce}")
set(ENV{LOCALAPPDATA} "${home}")
set(ENV{HOME} "${home}")
set(ENV{QT_QPA_PLATFORM} offscreen)
set(ENV{SCRIBA_WHISPER_MODEL} "")
if(APPLE)
    set(profile "${home}/Library/Application Support/ScribaDev")
    set(library libtinyasr.dylib)
elseif(WIN32)
    set(profile "${home}/ScribaDev")
    set(library tinyasr.dll)
else()
    message(FATAL_ERROR "TinyASR plugin test requires Windows or macOS")
endif()
set(plugin "${profile}/plugins/tinyasr/api10-r1")
set(folder "${profile}/gravacoes/reunião teste")
file(MAKE_DIRECTORY "${folder}")
file(COPY "${CMAKE_CURRENT_LIST_DIR}/../tests/fixtures/reuniao_exemplo/" DESTINATION "${folder}")
file(COPY_FILE "${folder}/mic.wav" "${folder}/loopback.wav")
file(WRITE "${profile}/config.toml" "
[output]
recordings_dir='${profile}/gravacoes'
export_dir='${profile}/Notas'
[summary]
enabled=false
[audio]
archive_format='wav'
keep_audio=true
[whisper]
engine='local'
model='tinyasr'
language='auto'
[diarization]
enabled=true
only_on_ac=false
")

function(expect_exit expected)
    execute_process(COMMAND "${cli}" ${ARGN} WORKING_DIRECTORY "${home}" TIMEOUT 240
        RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err ENCODING UTF-8)
    # Compare the exit code strictly. A timeout or loader crash isn't a valid rejection.
    if(NOT "${rc}" STREQUAL "${expected}")
        message(FATAL_ERROR "ScribaDev ${ARGN}: expected ${expected}, got ${rc}\n${err}\n${out}")
    endif()
endfunction()

set(check components --model tinyasr --check)
expect_exit(1 ${check})
if(local_package)
    cmake_path(ABSOLUTE_PATH local_package NORMALIZE)
    expect_exit(0 components --model tinyasr --from "${local_package}")
else()
    expect_exit(0 components --model tinyasr)
endif()
expect_exit(0 ${check})
foreach(name IN ITEMS "${library}" en-es-it-pt.tzf silero_vad.onnx tinylid.bin)
    if(NOT EXISTS "${plugin}/${name}" OR IS_SYMLINK "${plugin}/${name}")
        message(FATAL_ERROR "Missing plugin file or unexpected link: ${name}")
    endif()
endforeach()

if(session_test)
    if(WIN32)
        get_filename_component(runtime "${session_test}" DIRECTORY)
        include("${CMAKE_CURRENT_LIST_DIR}/../native/check_qt_runtime.cmake")
    endif()
    execute_process(COMMAND "${session_test}" "${CMAKE_CURRENT_LIST_DIR}/../tests/fixtures/reuniao_exemplo"
        "${plugin}" TIMEOUT 240 COMMAND_ERROR_IS_FATAL ANY)
endif()

expect_exit(0 transcribe "${folder}" --cpu)
file(READ "${folder}/meta.json" meta)
string(JSON engine GET "${meta}" asr_engine)
string(JSON device GET "${meta}" whisper_device)
string(JSON mic GET "${meta}" asr_languages mic)
string(JSON remote GET "${meta}" asr_languages loopback)
if(NOT engine STREQUAL "tinyasr" OR NOT device STREQUAL "cpu"
   OR NOT mic STREQUAL "pt" OR NOT remote STREQUAL "pt")
    message(FATAL_ERROR "Unexpected transcription engine, device or TinyLID result: ${meta}")
endif()
file(READ "${folder}/transcript.json" transcript)
string(JSON count LENGTH "${transcript}")
if(count LESS 2)
    message(FATAL_ERROR "Expected both tracks in the transcript")
endif()
math(EXPR last "${count} - 1")
set(labels)
set(words "")
foreach(i RANGE 0 ${last})
    string(JSON speaker GET "${transcript}" ${i} speaker)
    string(JSON text GET "${transcript}" ${i} text)
    list(APPEND labels "${speaker}")
    string(APPEND words " ${text}")
endforeach()
if(NOT "Eu" IN_LIST labels OR NOT words MATCHES "teste de gravação")
    message(FATAL_ERROR "Unexpected TinyASR transcript: ${transcript}")
endif()
if(diarization)
    file(READ "${folder}/voices.json" voices)
    string(JSON dimensions LENGTH "${voices}" "Participante 1" embedding)
    if(dimensions LESS 1 OR NOT "Participante 1" IN_LIST labels)
        message(FATAL_ERROR "Missing remote voice or label: ${transcript}")
    endif()
endif()

# Only use the read-only integrity check on broken files. Substitute new files
# instead of mutating the originals, even if the installer used a hard link.
foreach(name IN ITEMS tinylid.bin en-es-it-pt.tzf silero_vad.onnx "${library}")
    set(path "${plugin}/${name}")
    file(RENAME "${path}" "${path}.original")
    if(name STREQUAL library OR name STREQUAL "tinylid.bin")
        # Equal-size replacements exercise SHA-256 validation, not just a size check.
        file(SIZE "${path}.original" length)
        string(REPEAT "x" ${length} replacement)
        file(WRITE "${path}" "${replacement}")
        unset(replacement)
    else()
        file(WRITE "${path}" "damaged test file")
    endif()
    expect_exit(1 ${check})
    file(RENAME "${path}.original" "${path}")
endforeach()
expect_exit(0 ${check})
message(STATUS "TinyASR API 10: plugin, Portuguese TinyLID on two tracks and integrity checks passed")
