# Run cmake -P tools/speech_archives.cmake to prepare the offline build.
# Inclusion from the desktop build only verifies local files.
cmake_minimum_required(VERSION 3.21)
set(SCRIBA_ARCHIVE_CACHE "${CMAKE_CURRENT_LIST_DIR}/../build/speech")
set(SCRIBA_ARCHIVE_READY TRUE)

function(scriba_archive_source name url hash)
    set(file "${SCRIBA_ARCHIVE_CACHE}/${name}")
    if(NOT EXISTS "${file}")
        if(NOT CMAKE_SCRIPT_MODE_FILE)
            set(SCRIBA_ARCHIVE_READY FALSE PARENT_SCOPE)
            return()
        endif()
        file(MAKE_DIRECTORY "${SCRIBA_ARCHIVE_CACHE}")
        file(DOWNLOAD "${url}" "${file}.part" TLS_VERIFY ON SHOW_PROGRESS
             EXPECTED_HASH "SHA256=${hash}" INACTIVITY_TIMEOUT 120)
        file(RENAME "${file}.part" "${file}")
    endif()
    file(SHA256 "${file}" actual)
    if(NOT actual STREQUAL hash)
        message(FATAL_ERROR "Unexpected SHA-256 for ${file}. Move the file aside before retrying.")
    endif()
endfunction()

scriba_archive_source("libogg-1.3.6.tar.gz"
    "https://downloads.xiph.org/releases/ogg/libogg-1.3.6.tar.gz"
    "83e6704730683d004d20e21b8f7f55dcb3383cdf84c0daedf30bde175f774638")
scriba_archive_source("flac-1.5.0.tar.xz"
    "https://downloads.xiph.org/releases/flac/flac-1.5.0.tar.xz"
    "f2c1c76592a82ffff8413ba3c4a1299b6c7ab06c734dee03fd88630485c2b920")
scriba_archive_source("opus-1.6.1.tar.gz"
    "https://downloads.xiph.org/releases/opus/opus-1.6.1.tar.gz"
    "6ffcb593207be92584df15b32466ed64bbec99109f007c82205f0194572411a1")
scriba_archive_source("opusfile-0.12.tar.gz"
    "https://downloads.xiph.org/releases/opus/opusfile-0.12.tar.gz"
    "118d8601c12dd6a44f52423e68ca9083cc9f2bfe72da7a8c1acb22a80ae3550b")
scriba_archive_source("dr_flac.h"
    "https://raw.githubusercontent.com/mackron/dr_libs/09e1d68709127b32e74c0029e04198df6ee0b4b2/dr_flac.h"
    "bd569c910a7c465e481fd50af84e2871e81e2154e30ac510d98f953cc0d5a546")
