# Run cmake -P tools/speech_model.cmake once before configuring the desktop.
# Keep weights outside the source tree and verify cached copies on every run.
cmake_minimum_required(VERSION 3.21)
set(destination "${CMAKE_CURRENT_LIST_DIR}/../build/speech")
file(MAKE_DIRECTORY "${destination}")

function(fetch_verified filename url digest)
    set(path "${destination}/${filename}")
    if(EXISTS "${path}")
        file(SHA256 "${path}" actual)
        if(actual STREQUAL digest)
            message(STATUS "Verified ${filename}")
            return()
        endif()
        message(FATAL_ERROR "Unexpected SHA-256 for ${path}. Move the file aside before retrying.")
    endif()
    file(DOWNLOAD "${url}" "${path}.part" TLS_VERIFY ON SHOW_PROGRESS
         EXPECTED_HASH "SHA256=${digest}" INACTIVITY_TIMEOUT 120)
    file(RENAME "${path}.part" "${path}")
endfunction()

fetch_verified("whisper-model-LICENSE.txt"
    "https://raw.githubusercontent.com/openai/whisper/main/LICENSE"
    "b5d65a59060e68c4ff940e1eddfa6f94b2d68fdf58ed7f4dd57721c997e35e9d")
# An explicit test run can seed the offline test profile. Never stage it in the app.
if(SCRIBA_SPEECH_TESTS)
    fetch_verified("ggml-tiny.bin"
        "https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-tiny.bin"
        "be07e048e1e599ad46341c8d2a135645097a538221678b7acdd1b1919c6e1b21")
endif()
if(SCRIBA_BUNDLE_TURBO)
    fetch_verified("ggml-large-v3-turbo.bin"
        "https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-large-v3-turbo.bin"
        "1fc70f774d38eb169993ac391eea357ef47c88757ef72ee5943879b7e8e2bc69")
endif()
