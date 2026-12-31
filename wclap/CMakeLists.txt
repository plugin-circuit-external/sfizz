cmake_minimum_required(VERSION 3.25)
project(sfizz VERSION 1.2.3 LANGUAGES C CXX ASM)
set(CIRCUIT_FORGE "" CACHE PATH "Checkout of circuit-forge")
include("${CIRCUIT_FORGE}/cmake/circuit-forge-vst3.cmake")

get_filename_component(ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
set(BUNDLE "${CMAKE_BINARY_DIR}/sfizz.wclap")
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# The original's library with its own CMake files
set(CMAKE_CXX_STANDARD 17 CACHE STRING "" FORCE)
foreach(option ENABLE_LTO WAVPACK_ENABLE_THREADS WAVPACK_ENABLE_ASM SFIZZ_JACK SFIZZ_RENDER SFIZZ_SHARED SFIZZ_USE_SNDFILE SFIZZ_GIT_SUBMODULE_CHECK)
    set(${option} OFF CACHE BOOL "" FORCE)
endforeach()
foreach(package OpenMP PkgConfig Qt5) # for its tools: a build must not depend on what the machine has
    set(CMAKE_DISABLE_FIND_PACKAGE_${package} ON)
endforeach()
set(CMAKE_ASM-ATT_COMPILER NOTFOUND CACHE FILEPATH "" FORCE) # WavPack's code for x86
set(SAMPLERATE_LIBRARY "" CACHE FILEPATH "" FORCE)
add_compile_options(${CIRCUIT_FORGE_COMPILE_OPTIONS})
if(NOT EMSCRIPTEN)
    add_compile_options(-pthread)
    add_compile_definitions(_WASI_EMULATED_SIGNAL _WASI_EMULATED_MMAN _WASI_EMULATED_PROCESS_CLOCKS
        ABSL_FORCE_THREAD_IDENTITY_MODE=2) # WASI has no signals to mask
endif()
add_subdirectory("${ROOT}/library" library EXCLUDE_FROM_ALL)

target_include_directories(sfizz_cpuid BEFORE PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/library")

target_compile_options(sfizz_atomic_queue INTERFACE "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/library/atomic_queue/defs.h>")

target_compile_options(sfizz_atomic_queue INTERFACE $<$<COMPILE_LANGUAGE:CXX>:-Wno-missing-template-arg-list-after-template-kw>)

target_compile_definitions(sfizz_internal PRIVATE FE_TOWARDZERO=FE_TONEAREST) # WebAssembly only rounds to nearest, which is all that sfizz uses
foreach(target sfizz_parser sfizz_messaging sfizz_internal) # its assertions would write from the audio thread and end the host
    get_target_property(definitions ${target} COMPILE_DEFINITIONS)
    list(FILTER definitions EXCLUDE REGEX "SFIZZ_ENABLE_RELEASE")
    set_target_properties(${target} PROPERTIES COMPILE_DEFINITIONS "${definitions}")
    get_target_property(definitions ${target} INTERFACE_COMPILE_DEFINITIONS)
    list(FILTER definitions EXCLUDE REGEX "SFIZZ_ENABLE_RELEASE")
    set_target_properties(${target} PROPERTIES INTERFACE_COMPILE_DEFINITIONS "${definitions}")
endforeach()

# library is a submodule: the one file with changes is here
get_target_property(sources sfizz_internal SOURCES)
list(FILTER sources EXCLUDE REGEX "sfizz/FilePool\\.cpp$")
set_target_properties(sfizz_internal PROPERTIES SOURCES "${sources}")
target_sources(sfizz_internal PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/library/FilePool.cpp")
target_include_directories(sfizz_internal PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/library")

# What plugins/ builds
set(PLUGINS "${ROOT}/plugins")
set(VST3_PLUGIN_NAME sfizz)
set(VST3_PLUGIN_VENDOR SFZTools)
set(VST3_PLUGIN_URL "http://sfztools.github.io/sfizz")
set(VST3_PLUGIN_EMAIL "")
configure_file("${PLUGINS}/vst/VstPluginDefs.h.in" "${CMAKE_CURRENT_BINARY_DIR}/plugin/VstPluginDefs.h")
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/plugin/PluginGitBuildId.c" CONTENT "const char* PluginGitBuildId = \"\";\n")

set(common "${PLUGINS}/common/plugin")
set(vst "${PLUGINS}/vst")
add_executable(sfizz factory.cpp files.h files.cpp
    ${common}/MessageUtils.cpp ${common}/InstrumentDescription.cpp ${common}/NativeHelpers.cpp ${common}/SfizzFileScan.cpp
    ${common}/FileTrie.cpp ${common}/SfizzForeignPaths.cpp ${common}/SfizzSettings.cpp
    ${vst}/SfizzVstController.cpp ${vst}/SfizzVstState.cpp ${vst}/SfizzVstUpdates.cpp)
target_include_directories(sfizz PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/plugin" "${vst}" "${vst}/external/ring_buffer"
    "${PLUGINS}/common" "${PLUGINS}/editor/src" "${PLUGINS}/editor/external/color-spaces" "${PLUGINS}/editor/external/stb_image"
    "${PLUGINS}/git-build-id")
target_link_libraries(sfizz PRIVATE sfizz::sfizz sfizz::import sfizz::internal sfizz::messaging sfizz::filesystem sfizz::pugixml
    sfizz::bit_array sfizz::spin_mutex sfizz::simde absl::strings absl::optional absl::container_common)

if(EMSCRIPTEN)
    set(editor "${PLUGINS}/editor/src/editor")
    target_sources(sfizz PRIVATE ${vst}/SfizzVstEditor.cpp web_helpers.cpp "${CMAKE_CURRENT_BINARY_DIR}/plugin/PluginGitBuildId.c"
        ${editor}/EditIds.cpp ${editor}/Editor.cpp ${editor}/EditorLibs.cpp ${editor}/GUIComponents.cpp ${editor}/GUIDefs.cpp
        ${editor}/GUIHelpers.cpp ${editor}/GUIPiano.cpp ${editor}/DlgAbout.cpp ${editor}/Theme.cpp ${editor}/ColorHelpers.cpp
        ${editor}/ImageHelpers.cpp)
    target_compile_definitions(sfizz PRIVATE "SFIZZ_VERSION=\"${PROJECT_VERSION}\"")
    set(resources "${PLUGINS}/editor/resources")
    set(files)
    foreach(name logo.png logo_orange.png logo_text.png logo_text_white.png logo_text_shaded.png logo_text@2x.png logo_text_white@2x.png
            logo_text_shaded@2x.png background.png background@2x.png background_button_about.png background_button_about@2x.png
            icon_white.png icon_white@2x.png knob48.png knob48@2x.png Fonts/sfizz-fluentui-system-r20.ttf Fonts/sfizz-fluentui-system-f20.ttf
            Fonts/sfizz-misc-icons.ttf Fonts/Roboto-Regular.ttf)
        list(APPEND files "${resources}/${name}")
    endforeach()
    circuit_forge_vst3_editor(sfizz BUNDLE "${BUNDLE}" PAGE "${CMAKE_CURRENT_SOURCE_DIR}/index.html" RESOURCES ${files})
    target_link_options(sfizz PRIVATE "SHELL:--embed-file ${resources}/Themes@/resources/Themes" "SHELL:--pre-js ${CMAKE_CURRENT_SOURCE_DIR}/files.js")
    set_property(TARGET sfizz APPEND PROPERTY LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/files.js")
else()
    target_sources(sfizz PRIVATE ${vst}/SfizzVstProcessor.cpp ${vst}/external/ring_buffer/ring_buffer/ring_buffer.cpp)
    target_link_libraries(sfizz PRIVATE wasi-emulated-mman wasi-emulated-process-clocks)
    circuit_forge_vst3_module(sfizz BUNDLE "${BUNDLE}" ID tools.sfz.sfizz SIZE 800 475 FEATURES sampler stereo
        DESCRIPTION "Plays SFZ instruments")
    circuit_forge_memfs(sfizz)
endif()
