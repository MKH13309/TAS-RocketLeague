cmake_minimum_required(VERSION 3.24)
project(TAS VERSION 2.3.3 LANGUAGES CXX)

if(NOT MSVC)
    message(FATAL_ERROR "TAS requires MSVC")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(BAKKESMOD_SDK "${CMAKE_SOURCE_DIR}/vendor/BakkesModSDK" CACHE PATH "BakkesMod SDK root")
set(IMGUI_DIR "${CMAKE_SOURCE_DIR}/vendor/imgui")
option(TAS_BUILD_TESTS "Build TAS core tests" ON)

add_library(TASUpdates STATIC src/Updater.cpp)
target_include_directories(TASUpdates PRIVATE vendor)
target_compile_definitions(TASUpdates PUBLIC TAS_VERSION="${PROJECT_VERSION}" PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(TASUpdates PRIVATE /W4 /permissive- /EHsc)
target_link_libraries(TASUpdates PRIVATE winhttp bcrypt)
set_property(TARGET TASUpdates PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_library(TAS SHARED
    src/Plugin.cpp
    src/PluginActions.cpp
    src/GameContext.cpp
    src/GameMode.cpp
    src/TasSession.cpp
    src/DiskFrames.cpp
    src/JsonCodec.cpp
    src/JsonStore.cpp
    src/WorldState.cpp
    src/Gui.cpp
    src/GuiControls.cpp
    src/GuiTimeline.cpp
    src/GuiFiles.cpp
    src/GuiSettings.cpp
    vendor/imgui/imgui.cpp
    vendor/imgui/imgui_draw.cpp
    vendor/imgui/imgui_widgets.cpp
    vendor/imgui/imgui_stdlib.cpp
)

target_include_directories(TAS PRIVATE
    src
    vendor
    vendor/imgui
    "${BAKKESMOD_SDK}/include"
)

target_link_libraries(TAS PRIVATE
    "${BAKKESMOD_SDK}/lib/pluginsdk.lib"
    user32.lib
    TASUpdates
)
target_compile_definitions(TAS PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(TAS PRIVATE /W4 /permissive- /EHsc)
set_property(TARGET TAS PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

set_target_properties(TAS PROPERTIES
    OUTPUT_NAME "TAS"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/dist"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/dist"
    PDB_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/dist"
)

foreach(configuration Debug Release RelWithDebInfo MinSizeRel)
    string(TOUPPER "${configuration}" configuration_upper)
    set_target_properties(TAS PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY_${configuration_upper} "${CMAKE_SOURCE_DIR}/dist"
        PDB_OUTPUT_DIRECTORY_${configuration_upper} "${CMAKE_SOURCE_DIR}/dist"
    )
endforeach()

if(TAS_BUILD_TESTS)
    enable_testing()
    add_executable(TASCoreTests
        tests/TasSessionTests.cpp
        src/JsonStore.cpp
        src/TasSession.cpp
        src/DiskFrames.cpp
        src/JsonCodec.cpp
    )
    target_include_directories(TASCoreTests PRIVATE
        src
        vendor
        "${BAKKESMOD_SDK}/include"
    )
    target_compile_definitions(TASCoreTests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_options(TASCoreTests PRIVATE /W4 /permissive- /EHsc)
    set_property(TARGET TASCoreTests PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    add_test(NAME TasSessionHistory COMMAND TASCoreTests)

    add_library(TASUpdateFixture SHARED tests/UpdateFixture.cpp)
    add_executable(TASUpdaterTests tests/UpdaterTests.cpp)
    target_include_directories(TASUpdaterTests PRIVATE src)
    target_link_libraries(TASUpdaterTests PRIVATE TASUpdates)
    set_property(TARGET TASUpdaterTests PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    add_dependencies(TASUpdaterTests TASUpdateFixture)
    add_test(NAME TASUpdater COMMAND TASUpdaterTests $<TARGET_FILE:TASUpdateFixture>)
endif()
