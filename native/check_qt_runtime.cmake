# This fixture must run in CMake itself. Starting a Qt-linked helper to
# diagnose missing Qt would trigger a Windows loader dialog first.
cmake_minimum_required(VERSION 3.24)
if(NOT DEFINED runtime OR runtime STREQUAL "")
    message(FATAL_ERROR "Specify -Druntime=<Qt deployment directory>")
endif()
set(missing "")
foreach(item Qt6Core Qt6Gui Qt6Network Qt6Widgets Qt6Svg platforms/qwindows
             platforms/qoffscreen iconengines/qsvgicon imageformats/qico
             imageformats/qsvg styles/qmodernwindowsstyle tls/qschannelbackend)
    if(NOT EXISTS "${runtime}/${item}${suffix}.dll")
        list(APPEND missing "${item}${suffix}.dll")
    endif()
endforeach()
if(DEFINED voices_dir AND NOT EXISTS "${voices_dir}/Qt6Core${suffix}.dll")
    list(APPEND missing "${voices_dir}/Qt6Core${suffix}.dll")
endif()
if(missing)
    list(JOIN missing ", " description)
    message(FATAL_ERROR "Qt incompleto em ${runtime}. Faltam ${description}. Recompile o aplicativo antes de executar testes.")
endif()
