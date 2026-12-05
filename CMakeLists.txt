cmake_minimum_required(VERSION 3.25)

project(MeetingAudioNormalizer VERSION 1.0.0 LANGUAGES CXX)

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
    target_compile_options(meeting_normalizer PRIVATE /W4 /permissive- /EHsc /utf-8)
endif()

target_link_libraries(meeting_normalizer PRIVATE
    ole32
    uuid
    mmdevapi
    runtimeobject
    avrt
    propsys
)

add_executable(meeting_tone_source
    src/tone_source_main.cpp
)

add_executable(meeting_audio_device_baseline
    src/device_baseline_main.cpp
    src/audio/session_manager.cpp
)

target_include_directories(meeting_audio_device_baseline PRIVATE include)

target_compile_definitions(meeting_audio_device_baseline PRIVATE
    UNICODE
    _UNICODE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
)

if(MSVC)
    target_compile_options(meeting_audio_device_baseline PRIVATE /W4 /permissive- /EHsc /utf-8)
    target_link_options(meeting_audio_device_baseline PRIVATE
        "/MANIFESTUAC:level='asInvoker' uiAccess='false'")
endif()

target_link_libraries(meeting_audio_device_baseline PRIVATE
    meeting_audio_system_gain
    ole32
    uuid
    mmdevapi
    runtimeobject
    avrt
    propsys
)

add_executable(meeting_apo_runtime_diagnostic
    src/apo_runtime_diagnostic_main.cpp
    src/audio/session_manager.cpp
    src/preset_store.cpp
)

target_include_directories(meeting_apo_runtime_diagnostic PRIVATE include)

target_compile_definitions(meeting_apo_runtime_diagnostic PRIVATE
    UNICODE
    _UNICODE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
)

if(MSVC)
    target_compile_options(meeting_apo_runtime_diagnostic PRIVATE
        /W4 /permissive- /EHsc /utf-8)
    target_link_options(meeting_apo_runtime_diagnostic PRIVATE
        "/MANIFESTUAC:level='asInvoker' uiAccess='false'")
endif()

target_link_libraries(meeting_apo_runtime_diagnostic PRIVATE
    meeting_audio_system_gain
    ole32
    uuid
    mmdevapi
    runtimeobject
    avrt
    propsys
    shell32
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

add_library(meeting_audio_system_gain STATIC
    src/audio/apo_component_parent_plan.cpp
    src/audio/apo_component_preflight.cpp
    src/audio/apo_global_install_journal.cpp
    src/audio/apo_install_journal.cpp
    src/audio/apo_install_journal_executor.cpp
    src/audio/apo_install_manager_journal.cpp
    src/audio/apo_install_manager_request.cpp
    src/audio/apo_install_manager_result.cpp
    src/audio/apo_install_workflow.cpp
    src/audio/apo_install_workflow_store.cpp
    src/audio/device_baseline_report.cpp
    src/audio/apo_install_preflight.cpp
    src/audio/apo_pnp_provision_journal.cpp
    src/audio/apo_pnp_provision_executor.cpp
    src/audio/win32_apo_driver_package.cpp
    src/audio/win32_apo_global_install_device_store.cpp
    src/audio/win32_apo_install_journal_device_store.cpp
    src/audio/win32_apo_pnp_package_stager.cpp
    src/audio/win32_apo_pnp_provision_device_store.cpp
    src/audio/system_gain_control.cpp
    src/audio/system_gain_meter.cpp
    src/audio/system_gain_stage.cpp
)

target_include_directories(meeting_audio_system_gain PUBLIC include)
target_link_libraries(meeting_audio_system_gain PUBLIC
    advapi32 bcrypt cfgmgr32 crypt32 mmdevapi newdev ole32 setupapi shell32 uuid wintrust
)

if(MSVC)
    target_compile_options(meeting_audio_system_gain PRIVATE /W4 /permissive- /EHsc /utf-8)
endif()

add_library(meeting_audio_system_gain_apo_runtime STATIC
    src/audio/system_gain_control.cpp
    src/audio/system_gain_meter.cpp
    src/audio/system_gain_stage.cpp
)

target_include_directories(meeting_audio_system_gain_apo_runtime PRIVATE include)
target_compile_definitions(meeting_audio_system_gain_apo_runtime PRIVATE
    UNICODE
    _UNICODE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
)
target_link_libraries(meeting_audio_system_gain_apo_runtime PRIVATE advapi32)

if(MSVC)
    target_compile_options(meeting_audio_system_gain_apo_runtime PRIVATE
        /W4 /permissive- /EHsc /utf-8)
    set_property(TARGET meeting_audio_system_gain_apo_runtime PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
endif()

add_library(meeting_audio_system_apo SHARED
    src/apo/system_gain_apo.cpp
    src/apo/system_gain_apo.def
)

target_include_directories(meeting_audio_system_apo PRIVATE include)

target_compile_definitions(meeting_audio_system_apo PRIVATE
    UNICODE
    _UNICODE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
)

if(MSVC)
    target_compile_options(meeting_audio_system_apo PRIVATE /W4 /permissive- /EHsc)
    set_property(TARGET meeting_audio_system_apo PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
endif()

target_link_libraries(meeting_audio_system_apo PRIVATE
    meeting_audio_system_gain_apo_runtime
    ole32
    uuid
)

if(MSVC)
    # Windows protected AudioDG cannot load an APO DLL with an embedded manifest.
    target_link_options(meeting_audio_system_apo PRIVATE /MANIFEST:NO)
endif()

set_target_properties(meeting_audio_system_apo PROPERTIES
    OUTPUT_NAME "MeetingAudioNormalizerSystemGainAPO"
)

add_executable(meeting_normalizer_gui WIN32
    src/gui_main.cpp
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
    meeting_audio_system_gain
    ole32
    uuid
    mmdevapi
    runtimeobject
    avrt
    propsys
    shell32
    comctl32
    comdlg32
    wintrust
)

add_executable(meeting_normalizer_apo_manager WIN32
    src/apo_install_manager_main.cpp
    src/audio/session_manager.cpp
)

target_include_directories(meeting_normalizer_apo_manager PRIVATE include)

target_compile_definitions(meeting_normalizer_apo_manager PRIVATE
    UNICODE
    _UNICODE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
)

if(MSVC)
    target_compile_options(meeting_normalizer_apo_manager PRIVATE /W4 /permissive- /EHsc /utf-8)
    target_link_options(meeting_normalizer_apo_manager PRIVATE
        "/MANIFESTUAC:level='requireAdministrator' uiAccess='false'")
endif()

target_link_libraries(meeting_normalizer_apo_manager PRIVATE
    meeting_audio_system_gain
    ole32
    uuid
    mmdevapi
    runtimeobject
    avrt
    propsys
    shell32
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

    add_executable(session_manager_policy_tests
        tests/session_manager_policy_tests.cpp
    )

    target_include_directories(session_manager_policy_tests PRIVATE include)

    target_compile_definitions(session_manager_policy_tests PRIVATE
        UNICODE
        _UNICODE
        NOMINMAX
        WIN32_LEAN_AND_MEAN
    )

    if(MSVC)
        target_compile_options(session_manager_policy_tests PRIVATE /W4 /permissive- /EHsc)
    endif()

    add_test(NAME session_manager_policy_tests COMMAND session_manager_policy_tests)

    add_executable(system_gain_stage_tests
        tests/system_gain_stage_tests.cpp
    )

    target_link_libraries(system_gain_stage_tests PRIVATE meeting_audio_system_gain)

    if(MSVC)
        target_compile_options(system_gain_stage_tests PRIVATE /W4 /permissive- /EHsc)
    endif()

    add_test(NAME system_gain_stage_tests COMMAND system_gain_stage_tests)

    add_executable(system_gain_control_tests
        tests/system_gain_control_tests.cpp
    )

    target_link_libraries(system_gain_control_tests PRIVATE meeting_audio_system_gain)

    if(MSVC)
        target_compile_options(system_gain_control_tests PRIVATE /W4 /permissive- /EHsc)
    endif()

    add_test(NAME system_gain_control_tests COMMAND system_gain_control_tests)

    add_executable(system_gain_meter_tests
        tests/system_gain_meter_tests.cpp
    )

    target_link_libraries(system_gain_meter_tests PRIVATE meeting_audio_system_gain)

    if(MSVC)
        target_compile_options(system_gain_meter_tests PRIVATE /W4 /permissive- /EHsc)
    endif()

    add_test(NAME system_gain_meter_tests COMMAND system_gain_meter_tests)

    add_executable(apo_install_preflight_tests
        tests/apo_install_preflight_tests.cpp
    )

    target_link_libraries(apo_install_preflight_tests PRIVATE meeting_audio_system_gain)

    if(MSVC)
        target_compile_options(apo_install_preflight_tests PRIVATE /W4 /permissive- /EHsc)
    endif()

    add_test(NAME apo_install_preflight_tests COMMAND apo_install_preflight_tests)

    add_executable(apo_component_parent_plan_tests
        tests/apo_component_parent_plan_tests.cpp
    )

    target_link_libraries(apo_component_parent_plan_tests PRIVATE meeting_audio_system_gain)

    if(MSVC)
        target_compile_options(apo_component_parent_plan_tests PRIVATE /W4 /permissive- /EHsc)
    endif()

    add_test(NAME apo_component_parent_plan_tests COMMAND apo_component_parent_plan_tests)

    add_executable(apo_install_journal_tests
        tests/apo_install_journal_tests.cpp
    )

    target_link_libraries(apo_install_journal_tests PRIVATE meeting_audio_system_gain)

    if(MSVC)
        target_compile_options(apo_install_journal_tests PRIVATE /W4 /permissive- /EHsc)
    endif()

    add_test(NAME apo_install_journal_tests COMMAND apo_install_journal_tests)

    add_executable(apo_pnp_provision_journal_tests
        tests/apo_pnp_provision_journal_tests.cpp
    )

    target_link_libraries(apo_pnp_provision_journal_tests PRIVATE meeting_audio_system_gain)

    if(MSVC)
        target_compile_options(apo_pnp_provision_journal_tests PRIVATE /W4 /permissive- /EHsc)
    endif()

    add_test(NAME apo_pnp_provision_journal_tests COMMAND apo_pnp_provision_journal_tests)

    add_executable(apo_pnp_provision_executor_tests
        tests/apo_pnp_provision_executor_tests.cpp
    )

    target_link_libraries(apo_pnp_provision_executor_tests PRIVATE meeting_audio_system_gain)

    if(MSVC)
        target_compile_options(apo_pnp_provision_executor_tests PRIVATE /W4 /permissive- /EHsc)
    endif()

    add_test(NAME apo_pnp_provision_executor_tests COMMAND apo_pnp_provision_executor_tests)

    add_executable(apo_install_workflow_tests
        tests/apo_install_workflow_tests.cpp
    )

    target_link_libraries(apo_install_workflow_tests PRIVATE meeting_audio_system_gain)

    if(MSVC)
        target_compile_options(apo_install_workflow_tests PRIVATE /W4 /permissive- /EHsc)
    endif()

    add_test(NAME apo_install_workflow_tests COMMAND apo_install_workflow_tests)

    add_executable(apo_install_workflow_store_tests
        tests/apo_install_workflow_store_tests.cpp
    )

    target_link_libraries(apo_install_workflow_store_tests PRIVATE meeting_audio_system_gain)

    if(MSVC)
        target_compile_options(apo_install_workflow_store_tests PRIVATE /W4 /permissive- /EHsc)
    endif()

    add_test(NAME apo_install_workflow_store_tests COMMAND apo_install_workflow_store_tests)

    add_executable(device_baseline_report_tests
        tests/device_baseline_report_tests.cpp
    )

    target_link_libraries(device_baseline_report_tests PRIVATE meeting_audio_system_gain)

    if(MSVC)
        target_compile_options(device_baseline_report_tests PRIVATE /W4 /permissive- /EHsc)
    endif()

    add_test(NAME device_baseline_report_tests COMMAND device_baseline_report_tests)

    add_executable(apo_install_manager_request_tests
        tests/apo_install_manager_request_tests.cpp
    )

    target_link_libraries(apo_install_manager_request_tests PRIVATE meeting_audio_system_gain)

    if(MSVC)
        target_compile_options(apo_install_manager_request_tests PRIVATE /W4 /permissive- /EHsc)
    endif()

    add_test(NAME apo_install_manager_request_tests COMMAND apo_install_manager_request_tests)

    add_executable(apo_global_install_journal_tests
        tests/apo_global_install_journal_tests.cpp
    )

    target_link_libraries(apo_global_install_journal_tests PRIVATE meeting_audio_system_gain)

    if(MSVC)
        target_compile_options(apo_global_install_journal_tests PRIVATE /W4 /permissive- /EHsc /utf-8)
    endif()

    add_dependencies(apo_global_install_journal_tests meeting_audio_system_apo_test)
    add_test(NAME apo_global_install_journal_tests
        COMMAND apo_global_install_journal_tests $<TARGET_FILE:meeting_audio_system_apo_test>)

    find_program(POWERSHELL_EXECUTABLE NAMES pwsh powershell)
    if(POWERSHELL_EXECUTABLE)
        add_test(NAME apo_component_package_source_tests
            COMMAND "${POWERSHELL_EXECUTABLE}" -NoProfile -ExecutionPolicy Bypass
                -File "${CMAKE_CURRENT_SOURCE_DIR}/tools/verify_apo_component_package.ps1")
    endif()

    add_executable(system_gain_apo_tests
        tests/system_gain_apo_tests.cpp
    )

    add_library(meeting_audio_system_apo_test SHARED
        src/apo/system_gain_apo.cpp
        src/apo/system_gain_apo_test.def
    )

    target_include_directories(meeting_audio_system_apo_test PRIVATE include)
    target_compile_definitions(meeting_audio_system_apo_test PRIVATE
        UNICODE
        _UNICODE
        NOMINMAX
        WIN32_LEAN_AND_MEAN
        MEETING_AUDIO_SYSTEM_GAIN_APO_TEST_LOCAL_MAPPING
    )
    target_link_libraries(meeting_audio_system_apo_test PRIVATE
        meeting_audio_system_gain
        ole32
        uuid
    )
    set_target_properties(meeting_audio_system_apo_test PROPERTIES
        OUTPUT_NAME "MeetingAudioNormalizerSystemGainAPOTest"
    )

    target_include_directories(system_gain_apo_tests PRIVATE include)
    target_link_libraries(system_gain_apo_tests PRIVATE
        meeting_audio_system_gain
        ole32
        uuid
    )
    add_dependencies(system_gain_apo_tests meeting_audio_system_apo_test)

    if(MSVC)
        target_compile_options(system_gain_apo_tests PRIVATE /W4 /permissive- /EHsc)
        target_compile_options(meeting_audio_system_apo_test PRIVATE /W4 /permissive- /EHsc)
    endif()

    add_test(NAME system_gain_apo_tests
        COMMAND system_gain_apo_tests $<TARGET_FILE:meeting_audio_system_apo_test>)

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
