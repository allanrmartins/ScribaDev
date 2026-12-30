# Applied only to the extracted, hash-pinned whisper.cpp 1.8.2 sources.
# whisper_full() creates a separate Silero context with four workers even
# when the decoder requests one. Synchronizing them for every 32 ms frame
# can dominate inference on small or shared CPUs. Keep the decoder unchanged.
cmake_minimum_required(VERSION 3.21)
set(path "src/whisper.cpp")
file(READ "${path}" source)
set(init "struct whisper_vad_context_params vad_ctx_params = whisper_vad_default_context_params();")
set(replacement "${init}\n        vad_ctx_params.n_threads = 1;")
string(FIND "${source}" "${replacement}" applied)
if(applied EQUAL -1)
    string(REPLACE "${init}" "${replacement}" patched "${source}")
    if(patched STREQUAL source)
        message(FATAL_ERROR "Whisper VAD initialization changed. Review the thread setting.")
    endif()
    file(WRITE "${path}" "${patched}")
endif()
