cmake_minimum_required(VERSION 3.21)
project(OpenAudioEditor
    VERSION 0.1.0
    DESCRIPTION "Open-source audio editor built on Qt and FFmpeg"
    HOMEPAGE_URL "https://github.com/glenwrhodes/open-audio-editor"
    LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

option(OAE_BUILD_TESTS "Build the test suite" ON)
# Each platform keeps its own FFmpeg so one checkout can be built on several systems.
if(WIN32)
    set(OAE_FFMPEG_DEFAULT "${CMAKE_CURRENT_SOURCE_DIR}/third_party/ffmpeg")
elseif(APPLE)
    set(OAE_FFMPEG_DEFAULT "${CMAKE_CURRENT_SOURCE_DIR}/third_party/ffmpeg-macos")
else()
    set(OAE_FFMPEG_DEFAULT "${CMAKE_CURRENT_SOURCE_DIR}/third_party/ffmpeg-linux")
endif()
set(OAE_FFMPEG_DIR "${OAE_FFMPEG_DEFAULT}" CACHE PATH
    "Folder containing the ffmpeg/ffprobe binaries to bundle (see scripts/fetch-ffmpeg.*)")

find_package(Qt6 6.4 REQUIRED COMPONENTS Core Gui Widgets Concurrent Multimedia)
qt_standard_project_setup()

if(MSVC)
    add_compile_options(/W3 /utf-8 /permissive-)
endif()
if(WIN32)
    add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN)
endif()

# ---------------------------------------------------------------- core library
# Buffers, FFmpeg I/O, DSP, analysis, effects, documents and the audio engine. No widgets.
file(GLOB CORE_SOURCES CONFIGURE_DEPENDS src/core/*.cpp src/core/*.h)
add_library(audio_core STATIC ${CORE_SOURCES})
target_include_directories(audio_core PUBLIC src)
target_link_libraries(audio_core PUBLIC Qt6::Core Qt6::Gui Qt6::Concurrent Qt6::Multimedia)
target_compile_definitions(audio_core PUBLIC OAE_VERSION="${PROJECT_VERSION}")

# ---------------------------------------------------------------- application
file(GLOB UI_SOURCES CONFIGURE_DEPENDS src/ui/*.cpp src/ui/*.h)
set(APP_SOURCES src/main.cpp ${UI_SOURCES})
if(WIN32)
    configure_file(resources/app.rc.in ${CMAKE_CURRENT_BINARY_DIR}/app.rc @ONLY)
    list(APPEND APP_SOURCES ${CMAKE_CURRENT_BINARY_DIR}/app.rc)
endif()
if(APPLE)
    # Application icon, generated from the PNG at build time.
    set(OAE_ICNS "${CMAKE_CURRENT_BINARY_DIR}/OpenAudioEditor.icns")
    add_custom_command(OUTPUT "${OAE_ICNS}"
        COMMAND ${CMAKE_COMMAND} -DSRC=${CMAKE_CURRENT_SOURCE_DIR}/resources/icon-512.png -DOUT=${OAE_ICNS}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/MakeIcns.cmake
        DEPENDS resources/icon-512.png cmake/MakeIcns.cmake)
    set_source_files_properties("${OAE_ICNS}" PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
    list(APPEND APP_SOURCES "${OAE_ICNS}")
endif()
qt_add_executable(OpenAudioEditor WIN32 MACOSX_BUNDLE ${APP_SOURCES})
target_link_libraries(OpenAudioEditor PRIVATE audio_core Qt6::Widgets)
# Window icon, compiled in so it matches the installer artwork.
qt_add_resources(OpenAudioEditor "icon" PREFIX "/" BASE resources FILES resources/icon-512.png)
if(WIN32)
    target_link_libraries(OpenAudioEditor PRIVATE dwmapi)
endif()
if(APPLE)
    set_target_properties(OpenAudioEditor PROPERTIES
        OUTPUT_NAME "Open Audio Editor"
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/resources/macos/Info.plist.in"
        MACOSX_BUNDLE_BUNDLE_NAME "Open Audio Editor"
        MACOSX_BUNDLE_GUI_IDENTIFIER "com.tinymooshgames.openaudioeditor"
        MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
        MACOSX_BUNDLE_ICON_FILE "OpenAudioEditor.icns"
        MACOSX_BUNDLE_COPYRIGHT "Copyright (c) Tiny Moosh Games Inc. MIT License.")
endif()

# ---------------------------------------------------------------- bundled FFmpeg
set(OAE_FFMPEG_FILES "")
foreach(f ffmpeg${CMAKE_EXECUTABLE_SUFFIX} ffprobe${CMAKE_EXECUTABLE_SUFFIX})
    if(EXISTS "${OAE_FFMPEG_DIR}/${f}")
        list(APPEND OAE_FFMPEG_FILES "${OAE_FFMPEG_DIR}/${f}")
    endif()
endforeach()
if(OAE_FFMPEG_FILES)
    add_custom_target(bundle_ffmpeg ALL
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:OpenAudioEditor>"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${OAE_FFMPEG_FILES} "$<TARGET_FILE_DIR:OpenAudioEditor>"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${OAE_FFMPEG_FILES} "${CMAKE_CURRENT_BINARY_DIR}"
        COMMENT "Copying bundled FFmpeg")
    add_dependencies(OpenAudioEditor bundle_ffmpeg)
else()
    message(WARNING "Bundled FFmpeg not found in ${OAE_FFMPEG_DIR}. Run scripts/fetch-ffmpeg.ps1 (Windows) "
                    "or scripts/fetch-ffmpeg.sh (Linux/macOS); until then the app falls back to an ffmpeg on PATH.")
endif()

# ---------------------------------------------------------------- install / package layout
if(WIN32)
    install(TARGETS OpenAudioEditor RUNTIME DESTINATION .)
    set(OAE_BIN_DIR .)
    set(OAE_DOC_DIR .)
elseif(APPLE)
    # Self-contained bundle; FFmpeg is already copied into Contents/MacOS by bundle_ffmpeg.
    install(TARGETS OpenAudioEditor BUNDLE DESTINATION .)
    set(OAE_DOC_DIR "Open Audio Editor.app/Contents/Resources")
else()
    # Standard Unix layout (also used inside the AppImage and the .deb).
    include(GNUInstallDirs)
    install(TARGETS OpenAudioEditor RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
    set(OAE_BIN_DIR ${CMAKE_INSTALL_BINDIR})
    set(OAE_DOC_DIR ${CMAKE_INSTALL_DATADIR}/doc/open-audio-editor)
    install(FILES resources/linux/open-audio-editor.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
    install(FILES resources/icon-512.png DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/512x512/apps
            RENAME open-audio-editor.png)
endif()
if(OAE_FFMPEG_FILES)
    if(OAE_BIN_DIR)
        install(PROGRAMS ${OAE_FFMPEG_FILES} DESTINATION ${OAE_BIN_DIR})
    endif()
    install(FILES "${OAE_FFMPEG_DIR}/LICENSE.txt" DESTINATION ${OAE_DOC_DIR}/licenses RENAME FFmpeg-LICENSE.txt
            OPTIONAL)
    install(FILES "${OAE_FFMPEG_DIR}/README.txt" DESTINATION ${OAE_DOC_DIR}/licenses RENAME FFmpeg-BUILD-README.txt
            OPTIONAL)
endif()
install(FILES LICENSE README.md DESTINATION ${OAE_DOC_DIR})

# ---------------------------------------------------------------- tests
if(OAE_BUILD_TESTS)
    find_package(Qt6 REQUIRED COMPONENTS Test)
    enable_testing()
    qt_add_executable(core_tests tests/tst_core.cpp)
    target_link_libraries(core_tests PRIVATE audio_core Qt6::Test)
    if(TARGET bundle_ffmpeg)
        add_dependencies(core_tests bundle_ffmpeg)
    endif()
    add_test(NAME core_tests COMMAND core_tests)
    set_tests_properties(core_tests PROPERTIES TIMEOUT 600)
endif()
