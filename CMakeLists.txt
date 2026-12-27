cmake_minimum_required(VERSION 3.25)

project(MeetingAudioNormalizer VERSION 1.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

include(CTest)

add_executable(meeting_normalizer
    src/main.cpp
    src/audio/feedback_controller.cpp
    src/audio/level_analyzer.cpp
    src/audio/loopback_capture.cpp
    src/audio/normalization_engine.cpp
    src/audio/session_manager.cpp
)

target_include_directories(meeting_normalizer PRIVATE include)

target_compile_definitions(meeting_normalizer PRIVATE
    UNICODE
    _UNICODE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
)

if(MSVC)
    target_compile_options(meeting_normalizer PRIVATE /W4 /permissive- /EHsc)
endif()

target_link_libraries(meeting_normalizer PRIVATE
    ole32
    uuid
    mmdevapi
    runtimeobject
    avrt
)

add_executable(meeting_tone_source
    src/tone_source_main.cpp
)

target_compile_definitions(meeting_tone_source PRIVATE
    UNICODE
    _UNICODE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
)

if(MSVC)
    target_compile_options(meeting_tone_source PRIVATE /W4 /permissive- /EHsc)
endif()

target_link_libraries(meeting_tone_source PRIVATE
    ole32
    uuid
    mmdevapi
    runtimeobject
    avrt
)

add_executable(meeting_normalizer_gui WIN32
    src/gui_main.cpp
    src/update_service.cpp
    src/gui_resources.rc
    src/audio/feedback_controller.cpp
    src/audio/level_analyzer.cpp
    src/audio/loopback_capture.cpp
    src/audio/normalization_engine.cpp
    src/audio/process_tracker.cpp
    src/audio/session_manager.cpp
    src/preset_store.cpp
)

target_include_directories(meeting_normalizer_gui PRIVATE include)

target_compile_definitions(meeting_normalizer_gui PRIVATE
    UNICODE
    _UNICODE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
)

if(MSVC)
    target_compile_options(meeting_normalizer_gui PRIVATE /W4 /permissive- /EHsc /utf-8)
endif()

target_link_libraries(meeting_normalizer_gui PRIVATE
    ole32
    uuid
    mmdevapi
    runtimeobject
    avrt
    shell32
    comctl32
    comdlg32
    winhttp
    bcrypt
)

if(BUILD_TESTING)
    add_executable(level_analyzer_tests
        tests/level_analyzer_tests.cpp
        src/audio/level_analyzer.cpp
    )

    target_include_directories(level_analyzer_tests PRIVATE include)

    target_compile_definitions(level_analyzer_tests PRIVATE
        UNICODE
        _UNICODE
        NOMINMAX
        WIN32_LEAN_AND_MEAN
    )

    if(MSVC)
        target_compile_options(level_analyzer_tests PRIVATE /W4 /permissive- /EHsc)
    endif()

    target_link_libraries(level_analyzer_tests PRIVATE
        ole32
        uuid
    )

    add_test(NAME level_analyzer_tests COMMAND level_analyzer_tests)

    add_executable(audio_stats_accumulator_tests
        tests/audio_stats_accumulator_tests.cpp
        src/audio/level_analyzer.cpp
    )

    target_include_directories(audio_stats_accumulator_tests PRIVATE include src)

    target_compile_definitions(audio_stats_accumulator_tests PRIVATE
        UNICODE
        _UNICODE
        NOMINMAX
        WIN32_LEAN_AND_MEAN
    )

    if(MSVC)
        target_compile_options(audio_stats_accumulator_tests PRIVATE /W4 /permissive- /EHsc)
    endif()

    target_link_libraries(audio_stats_accumulator_tests PRIVATE
        ole32
        uuid
    )

    add_test(NAME audio_stats_accumulator_tests COMMAND audio_stats_accumulator_tests)

    add_executable(update_service_tests
        tests/update_service_tests.cpp
        src/update_service.cpp
    )

    target_include_directories(update_service_tests PRIVATE include src)

    target_compile_definitions(update_service_tests PRIVATE
        UNICODE
        _UNICODE
        NOMINMAX
        WIN32_LEAN_AND_MEAN
    )

    if(MSVC)
        target_compile_options(update_service_tests PRIVATE /W4 /permissive- /EHsc /utf-8)
    endif()

    target_link_libraries(update_service_tests PRIVATE
        winhttp
        bcrypt
    )

    add_test(NAME update_service_tests COMMAND update_service_tests)

    add_executable(feedback_controller_tests
        tests/feedback_controller_tests.cpp
        src/audio/feedback_controller.cpp
        src/audio/level_analyzer.cpp
    )

    target_include_directories(feedback_controller_tests PRIVATE include)

    target_compile_definitions(feedback_controller_tests PRIVATE
        UNICODE
        _UNICODE
        NOMINMAX
        WIN32_LEAN_AND_MEAN
    )

    if(MSVC)
        target_compile_options(feedback_controller_tests PRIVATE /W4 /permissive- /EHsc)
    endif()

    target_link_libraries(feedback_controller_tests PRIVATE
        ole32
        uuid
    )

    add_test(NAME feedback_controller_tests COMMAND feedback_controller_tests)

    add_executable(normalization_engine_tests
        tests/normalization_engine_tests.cpp
        src/audio/feedback_controller.cpp
        src/audio/level_analyzer.cpp
        src/audio/normalization_engine.cpp
    )

    target_include_directories(normalization_engine_tests PRIVATE include)

    target_compile_definitions(normalization_engine_tests PRIVATE
        UNICODE
        _UNICODE
        NOMINMAX
        WIN32_LEAN_AND_MEAN
    )

    if(MSVC)
        target_compile_options(normalization_engine_tests PRIVATE /W4 /permissive- /EHsc)
    endif()

    target_link_libraries(normalization_engine_tests PRIVATE
        ole32
        uuid
    )

    add_test(NAME normalization_engine_tests COMMAND normalization_engine_tests)

    add_test(
        NAME phase1_self_test
        COMMAND $<TARGET_FILE:meeting_normalizer> self-test)

    add_executable(process_tracker_tests
        tests/process_tracker_tests.cpp
        src/audio/process_tracker.cpp
    )

    target_include_directories(process_tracker_tests PRIVATE include)

    target_compile_definitions(process_tracker_tests PRIVATE
        UNICODE
        _UNICODE
        NOMINMAX
        WIN32_LEAN_AND_MEAN
    )

    if(MSVC)
        target_compile_options(process_tracker_tests PRIVATE /W4 /permissive- /EHsc)
    endif()

    target_link_libraries(process_tracker_tests PRIVATE
        ole32
    )

    add_test(NAME process_tracker_tests COMMAND process_tracker_tests)

    add_executable(preset_store_tests
        tests/preset_store_tests.cpp
        src/preset_store.cpp
    )

    target_include_directories(preset_store_tests PRIVATE include)

    target_compile_definitions(preset_store_tests PRIVATE
        UNICODE
        _UNICODE
        NOMINMAX
        WIN32_LEAN_AND_MEAN
    )

    if(MSVC)
        target_compile_options(preset_store_tests PRIVATE /W4 /permissive- /EHsc /utf-8)
    endif()

    target_link_libraries(preset_store_tests PRIVATE
        ole32
    )

    add_test(NAME preset_store_tests COMMAND preset_store_tests)
endif()
