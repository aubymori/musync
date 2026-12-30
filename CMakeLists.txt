cmake_minimum_required(VERSION 3.20)
project(musync VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(MUSYNC_BUILD_TESTS "Build unit tests for core playlist and metadata logic" ON)

# On Windows, if WXWIN is set in environment and wxWidgets_ROOT_DIR is not specified, use it.
if(WIN32 AND NOT wxWidgets_ROOT_DIR AND DEFINED ENV{WXWIN})
    set(wxWidgets_ROOT_DIR "$ENV{WXWIN}" CACHE PATH "wxWidgets root directory")
endif()

find_package(wxWidgets REQUIRED COMPONENTS core base)
include(${wxWidgets_USE_FILE})

# Core non-GUI library (shared between GUI app and unit tests)
set(MUSYNC_CORE_SOURCES
    src/PlatformPaths.h
    src/PlatformPaths.cpp
    src/TrackMetadata.h
    src/TrackMetadata.cpp
    src/Playlist.h
    src/Playlist.cpp
    src/MusicLibrary.h
    src/MusicLibrary.cpp
    src/FtpSync.h
    src/FtpSync.cpp
)

if(WIN32)
    list(APPEND MUSYNC_CORE_SOURCES
        src/Foobar2000Import.h
        src/Foobar2000Import.cpp
    )
endif()

add_library(musync_core STATIC ${MUSYNC_CORE_SOURCES})

target_include_directories(musync_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

if(WIN32)
    target_link_libraries(musync_core PUBLIC shell32 ole32 version ws2_32)
endif()

if(MSVC)
    target_compile_options(musync_core PRIVATE /W4 /utf-8 /permissive-)
    target_compile_definitions(musync_core PUBLIC _CRT_SECURE_NO_WARNINGS NOMINMAX)
else()
    target_compile_options(musync_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

set(MUSYNC_GUI_SOURCES
    src/main.cpp
    src/DragDropData.h
    src/DragDropData.cpp
    src/TrackInfoPanel.h
    src/TrackInfoPanel.cpp
    src/LibraryBrowserPanel.h
    src/LibraryBrowserPanel.cpp
    src/PlaylistPane.h
    src/PlaylistPane.cpp
    src/FtpSyncDialog.h
    src/FtpSyncDialog.cpp
    src/MainFrame.h
    src/MainFrame.cpp
)

if(WIN32)
    list(APPEND MUSYNC_GUI_SOURCES resources/musync.rc)
    add_executable(musync WIN32 ${MUSYNC_GUI_SOURCES})
elseif(APPLE)
    add_executable(musync MACOSX_BUNDLE ${MUSYNC_GUI_SOURCES})
else()
    add_executable(musync ${MUSYNC_GUI_SOURCES})
endif()

target_link_libraries(musync PRIVATE musync_core ${wxWidgets_LIBRARIES})
target_include_directories(musync PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

if(MSVC)
    target_compile_options(musync PRIVATE /W4 /utf-8 /permissive-)
    target_compile_definitions(musync PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
else()
    target_compile_options(musync PRIVATE -Wall -Wextra -Wpedantic)
endif()

# On Windows, copy wxWidgets runtime DLLs next to the executable if using a DLL build
if(WIN32 AND wxWidgets_LIB_DIR)
    file(GLOB WX_RELEASE_DLLS
        "${wxWidgets_LIB_DIR}/wxbase*u_vc*.dll"
        "${wxWidgets_LIB_DIR}/wxmsw*u_core_vc*.dll"
    )
    file(GLOB WX_DEBUG_DLLS
        "${wxWidgets_LIB_DIR}/wxbase*ud_vc*.dll"
        "${wxWidgets_LIB_DIR}/wxmsw*ud_core_vc*.dll"
    )

    foreach(dll IN LISTS WX_RELEASE_DLLS)
        add_custom_command(TARGET musync POST_BUILD
            COMMAND $<$<NOT:$<CONFIG:Debug>>:${CMAKE_COMMAND}> $<$<NOT:$<CONFIG:Debug>>:-E> $<$<NOT:$<CONFIG:Debug>>:copy_if_different> $<$<NOT:$<CONFIG:Debug>>:${dll}> $<$<NOT:$<CONFIG:Debug>>:$<TARGET_FILE_DIR:musync>>
            VERBATIM
        )
    endforeach()

    foreach(dll IN LISTS WX_DEBUG_DLLS)
        add_custom_command(TARGET musync POST_BUILD
            COMMAND $<$<CONFIG:Debug>:${CMAKE_COMMAND}> $<$<CONFIG:Debug>:-E> $<$<CONFIG:Debug>:copy_if_different> $<$<CONFIG:Debug>:${dll}> $<$<CONFIG:Debug>:$<TARGET_FILE_DIR:musync>>
            VERBATIM
        )
    endforeach()
endif()

if(MUSYNC_BUILD_TESTS)
    enable_testing()
    add_executable(musync_tests tests/CoreTests.cpp)
    target_link_libraries(musync_tests PRIVATE musync_core)
    if(MSVC)
        target_compile_options(musync_tests PRIVATE /W4 /utf-8 /permissive-)
    else()
        target_compile_options(musync_tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME CoreTests COMMAND musync_tests)
endif()
