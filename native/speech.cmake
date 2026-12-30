# Build a static speech backend directly into the desktop. A cached tarball
# allows an offline rebuild. FetchContent verifies both remote and local input.
include_guard(GLOBAL)
include(FetchContent)
enable_language(C)
option(SCRIBA_CUDA "Build the optional Windows CUDA speech plugin" OFF)
option(SCRIBA_METAL "Build the native Apple Metal speech backend" ${APPLE})
if(SCRIBA_CUDA AND NOT WIN32)
    message(FATAL_ERROR "SCRIBA_CUDA requires Windows")
endif()
if(SCRIBA_METAL AND NOT APPLE)
    message(FATAL_ERROR "SCRIBA_METAL requires macOS")
endif()

function(scriba_add_whisper)
    set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
    set(BUILD_SHARED_LIBS OFF)
    set(WHISPER_BUILD_TESTS OFF)
    set(WHISPER_BUILD_EXAMPLES OFF)
    set(WHISPER_BUILD_SERVER OFF)
    set(GGML_NATIVE OFF)
    set(GGML_OPENMP OFF)
    # Whisper calls the CPU backend directly. Keep it linked into the
    # desktop even in CUDA packages. Metal embeds its shader sources.
    set(GGML_BACKEND_DL OFF)
    set(GGML_CUDA OFF)
    set(GGML_METAL ${SCRIBA_METAL})
    set(GGML_METAL_EMBED_LIBRARY ${SCRIBA_METAL})
    set(GGML_CCACHE OFF)
    set(archive "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../build/speech/whisper-1.8.2.tgz")
    if(NOT EXISTS "${archive}")
        set(archive "https://codeload.github.com/ggml-org/whisper.cpp/tar.gz/refs/tags/v1.8.2")
    endif()
    if(POLICY CMP0135)
        cmake_policy(SET CMP0135 NEW)
    endif()
    FetchContent_Declare(scriba_whisper URL "${archive}"
        URL_HASH SHA256=bcee25589bb8052d9e155369f6759a05729a2022d2a8085c1aa4345108523077
        PATCH_COMMAND "${CMAKE_COMMAND}" -P "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/whisper_vad.cmake")
    FetchContent_MakeAvailable(scriba_whisper)
    set(SCRIBA_WHISPER_LICENSE "${scriba_whisper_SOURCE_DIR}/LICENSE" PARENT_SCOPE)
    set(SCRIBA_GGML_SRC "${scriba_whisper_SOURCE_DIR}/ggml/src" PARENT_SCOPE)
    set(SCRIBA_VAD_MODEL "${scriba_whisper_SOURCE_DIR}/models/for-tests-silero-v5.1.2-ggml.bin" PARENT_SCOPE)
endfunction()
scriba_add_whisper()

function(scriba_add_cuda)
    # Use the same pinned ggml sources and plugin ABI as the host.
    # Scope DL to this extra backend, leaving ggml, CPU and Whisper static.
    include(GNUInstallDirs)
    find_package(CUDAToolkit REQUIRED)
    set(GGML_BACKEND_DL ON)
    set(BUILD_SHARED_LIBS OFF)
    set(GGML_NATIVE OFF)
    set(GGML_CUDA ON)
    set(GGML_BACKEND_DIR "")
    get_property(multi GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
    set(output "${CMAKE_CURRENT_BINARY_DIR}")
    if(multi)
        string(APPEND output "/$<CONFIG>")
    endif()
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${output}/cuda")
    # Avoid passing raw MSVC flags inherited from the desktop to nvcc.
    get_directory_property(original_options COMPILE_OPTIONS)
    set_directory_properties(PROPERTIES COMPILE_OPTIONS "")
    add_subdirectory("${SCRIBA_GGML_SRC}/ggml-cuda" "${CMAKE_CURRENT_BINARY_DIR}/speech-cuda")
    set_directory_properties(PROPERTIES COMPILE_OPTIONS "${original_options}")
    set_target_properties(ggml-cuda PROPERTIES
        PREFIX "" OUTPUT_NAME "ggml-cuda"
        CUDA_STANDARD 17 CUDA_STANDARD_REQUIRED ON CUDA_RUNTIME_LIBRARY Shared
        LIBRARY_OUTPUT_DIRECTORY "${output}/cuda"
        RUNTIME_OUTPUT_DIRECTORY "${output}/cuda")
    target_compile_definitions(ggml-cuda PRIVATE GGML_BACKEND_BUILD GGML_BACKEND_SHARED)
    if(MSVC)
        target_compile_options(ggml-cuda PRIVATE "$<$<COMPILE_LANGUAGE:CUDA>:-Xcompiler=/Zc:preprocessor>")
    endif()
    # The pinned Whisper implementation uses this for KV-cache padding.
    target_compile_definitions(whisper PRIVATE GGML_USE_CUDA)

    # Windows CUDA 13 moved runtime DLLs into bin/x64. Never source a
    # potentially unrelated version from PATH or copy the driver itself.
    set(runtime_files)
    foreach(component IN ITEMS cudart64 cublas64 cublasLt64)
        file(GLOB candidates LIST_DIRECTORIES false
            "${CUDAToolkit_BIN_DIR}/${component}_*.dll"
            "${CUDAToolkit_BIN_DIR}/x64/${component}_*.dll"
            "${CUDAToolkit_LIBRARY_ROOT}/bin/x64/${component}_*.dll")
        list(REMOVE_DUPLICATES candidates)
        list(LENGTH candidates count)
        if(NOT count EQUAL 1)
            message(FATAL_ERROR "Expected one ${component} runtime from ${CUDAToolkit_BIN_DIR}, found: ${candidates}")
        endif()
        list(APPEND runtime_files ${candidates})
    endforeach()
    add_custom_target(scriba-cuda-runtime
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${runtime_files} "$<TARGET_FILE_DIR:ggml-cuda>"
        DEPENDS ggml-cuda VERBATIM)
endfunction()

add_library(scriba-speech STATIC "${CMAKE_CURRENT_LIST_DIR}/speech.cpp" "${CMAKE_CURRENT_LIST_DIR}/tiny_plugin.cpp")
set_target_properties(scriba-speech PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(scriba-speech PUBLIC "${CMAKE_CURRENT_LIST_DIR}")
target_compile_definitions(scriba-speech PRIVATE QT_NO_KEYWORDS)
if(NOT TARGET Qt6::Network)
    find_package(Qt6 REQUIRED COMPONENTS Network)
endif()
target_link_libraries(scriba-speech PUBLIC Qt6::Core PRIVATE whisper Qt6::Network)
if(SCRIBA_CUDA)
    scriba_add_cuda()
    add_dependencies(scriba-speech scriba-cuda-runtime)
    target_compile_definitions(scriba-speech PUBLIC SCRIBA_CUDA=1)
    target_include_directories(scriba-speech PRIVATE "${SCRIBA_GGML_SRC}")
elseif(SCRIBA_METAL)
    target_compile_definitions(scriba-speech PUBLIC SCRIBA_METAL=1)
endif()
if(WIN32)
    target_link_libraries(scriba-speech PRIVATE ole32 uuid bcrypt)
elseif(APPLE)
    target_link_libraries(scriba-speech PRIVATE "-framework CoreAudio" "-framework CoreFoundation" "-framework IOKit"
        "-framework Foundation" "-framework AudioToolbox" objc)
endif()

include("${CMAKE_CURRENT_LIST_DIR}/speech_archives.cmake")

set(SCRIBA_TEST_MODEL "${CMAKE_CURRENT_LIST_DIR}/../build/speech/ggml-tiny.bin")
if(BUILD_TESTING)
    if(MSVC AND CMAKE_GENERATOR MATCHES "Ninja")
        # A localized /showIncludes prefix can be misdecoded by Ninja. Ensure
        # every consumer is rebuilt when the SpeechOptions layout changes.
        set_property(SOURCE "${CMAKE_CURRENT_LIST_DIR}/speech.cpp" "${CMAKE_CURRENT_LIST_DIR}/pure_app.cpp"
            "${CMAKE_CURRENT_LIST_DIR}/../tools/speech_check.cpp" "${CMAKE_CURRENT_LIST_DIR}/../tools/tiny_session_check.cpp"
            APPEND PROPERTY OBJECT_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/speech.hpp")
    endif()
    add_executable(check-tiny-session "${CMAKE_CURRENT_LIST_DIR}/../tools/tiny_session_check.cpp")
    target_link_libraries(check-tiny-session PRIVATE scriba-speech)
    add_executable(check-detection "${CMAKE_CURRENT_LIST_DIR}/../tools/speech_detection_check.cpp")
    target_compile_definitions(check-detection PRIVATE QT_NO_KEYWORDS TOML_EXCEPTIONS=1)
    target_link_libraries(check-detection PRIVATE scriba-speech)
    if(APPLE)
        target_link_libraries(check-detection PRIVATE "-framework ApplicationServices")
    endif()
    add_test(NAME detection COMMAND check-detection)
endif()
if(BUILD_TESTING AND EXISTS "${SCRIBA_TEST_MODEL}")
    add_executable(check-speech "${CMAKE_CURRENT_LIST_DIR}/../tools/speech_check.cpp")
    target_link_libraries(check-speech PRIVATE scriba-speech)
    add_test(NAME offline-speech COMMAND check-speech
             "${CMAKE_CURRENT_LIST_DIR}/../tests/fixtures/reuniao_exemplo" "${SCRIBA_TEST_MODEL}")
    set_tests_properties(offline-speech PROPERTIES ENVIRONMENT "QT_FORCE_STDERR_LOGGING=1")
    if(SCRIBA_CUDA)
        add_test(NAME offline-speech-no-cuda COMMAND check-speech
                 "${CMAKE_CURRENT_LIST_DIR}/../tests/fixtures/reuniao_exemplo"
                 "${SCRIBA_TEST_MODEL}" --without-cuda)
        set_tests_properties(offline-speech-no-cuda PROPERTIES ENVIRONMENT "QT_FORCE_STDERR_LOGGING=1")
    endif()
endif()
