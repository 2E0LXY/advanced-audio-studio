cmake_minimum_required(VERSION 3.21)
project(AdvancedAudioStudio VERSION 0.2.2 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(AAS_BUILD_TESTS "Build DSP unit tests" ON)
option(AAS_BUILD_APP "Build the Qt6 Windows application" ON)

add_library(aas_core INTERFACE)
target_include_directories(aas_core INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/src)

if(AAS_BUILD_TESTS)
    enable_testing()
    add_executable(test_dsp tests/test_dsp.cpp)
    target_link_libraries(test_dsp PRIVATE aas_core)
    if(MSVC)
        target_compile_options(test_dsp PRIVATE /W4)
    else()
        target_compile_options(test_dsp PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME dsp COMMAND test_dsp)

    find_package(Threads REQUIRED)
    add_executable(test_dsp_regression tests/test_dsp_regression.cpp)
    target_link_libraries(test_dsp_regression PRIVATE aas_core Threads::Threads)
    if(MSVC)
        target_compile_options(test_dsp_regression PRIVATE /W4)
    else()
        target_compile_options(test_dsp_regression PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME dsp_regression COMMAND test_dsp_regression)

    add_executable(test_graphic_eq tests/test_graphic_eq.cpp)
    target_link_libraries(test_graphic_eq PRIVATE aas_core)
    if(MSVC)
        target_compile_options(test_graphic_eq PRIVATE /W4)
    else()
        target_compile_options(test_graphic_eq PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME graphic_eq COMMAND test_graphic_eq)

    add_executable(test_rt_safety tests/test_rt_safety.cpp)
    target_link_libraries(test_rt_safety PRIVATE aas_core Threads::Threads)
    if(MSVC)
        target_compile_options(test_rt_safety PRIVATE /W4)
    else()
        target_compile_options(test_rt_safety PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME rt_safety COMMAND test_rt_safety)

    add_executable(test_transitions tests/test_transitions.cpp)
    target_link_libraries(test_transitions PRIVATE aas_core Threads::Threads)
    if(MSVC)
        target_compile_options(test_transitions PRIVATE /W4)
    else()
        target_compile_options(test_transitions PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME transitions COMMAND test_transitions)

    add_executable(test_feedback_guard tests/test_feedback_guard.cpp)
    target_link_libraries(test_feedback_guard PRIVATE aas_core Threads::Threads)
    add_test(NAME feedback_guard COMMAND test_feedback_guard)
endif()

if(AAS_BUILD_APP AND WIN32)
    find_package(Qt6 REQUIRED COMPONENTS Widgets)
    set(CMAKE_AUTOMOC ON)
    add_executable(AdvancedAudioStudio WIN32
        src/app/logger.hpp
        src/app/main.cpp
        src/app/mainwindow.cpp
        src/app/mainwindow.hpp
        src/app/preset.hpp
        src/app/spectrumwidget.cpp
        src/app/spectrumwidget.hpp
        src/audio/wasapi_engine.cpp
        src/audio/wasapi_engine.hpp
        src/audio/ring_buffer.hpp)
    target_link_libraries(AdvancedAudioStudio PRIVATE aas_core Qt6::Widgets
        ole32 avrt uuid propsys)
    target_compile_definitions(AdvancedAudioStudio PRIVATE AAS_VERSION_STR="${PROJECT_VERSION}" NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
    if(MSVC)
        target_compile_options(AdvancedAudioStudio PRIVATE /W4 /permissive-)
    endif()
endif()
