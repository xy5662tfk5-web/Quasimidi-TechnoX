cmake_minimum_required(VERSION 3.22)
project(QuasimidiTechnoX VERSION 0.1.0)

include(CTest)

# Configure with -DCMAKE_OSX_ARCHITECTURES=x86_64 for Intel Macs.
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_OSX_DEPLOYMENT_TARGET "10.15" CACHE STRING "Minimum macOS version" FORCE)

include(FetchContent)
FetchContent_Declare(
    JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG 8.0.13
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(JUCE)

juce_add_binary_data(TechnoXAssets
    SOURCES
        assets/technox_front_panel.svg
        TECHNOX.MID
        data/technox_ins.json
        technox_IC51_nm27c010_v105.bin
        technox_IC4_mx27c1000_v105.bin
        technox_3140_factory_performances.syx.gz
)

juce_add_plugin(QuasimidiTechnoX
    COMPANY_NAME "TechnoX Lab"
    BUNDLE_ID "audio.technoxlab.quasimiditechnox"
    PLUGIN_MANUFACTURER_CODE QmTx
    PLUGIN_CODE Tx01
    PRODUCT_NAME "Quasimidi TechnoX Lab"
    FORMATS AU VST3 Standalone
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS TRUE
    COPY_PLUGIN_AFTER_BUILD FALSE
)

juce_generate_juce_header(QuasimidiTechnoX)

target_sources(QuasimidiTechnoX PRIVATE
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp
    Source/TechnoXPartModel.h
    Source/TechnoXSoundCatalog.h
    Source/TechnoXPerformanceLayers.h
    Source/TechnoXMidiControlRouter.h
    Source/MASSVoiceManager.h
    Source/MASSModulationMatrix.h
    Source/MASSAudioEngine.h
    Source/MASSWaveformMemoryView.h
    Source/MASSResourceROM.h
    Source/MASSFirmwareResourceCommandPlanner.h
    Source/MASSFirmwarePitchParameterExecution.h
    Source/MASSFirmwarePitchInterpolationPacketProjection.h
    Source/MASSFirmwarePitchSlotCorrectionProjection.h
    Source/MASSOriginalVoiceProgramRuntime.h
    Source/TechnoXSoundDeviceTimeline.h
    Source/BasicMASSVoiceBackend.h
    Source/SAM9407VoiceBackend.h
    Source/SAM9407ExternalMemoryBus.h
    Source/MCS51Core.h
    Source/TechnoX8032Machine.h
    Source/TechnoXPanelControlEvents.h
    Source/TechnoXPanelControlMap.h
    Source/TechnoXFirmwarePanelEvents.h
    Source/MCS51Timers.h
)

target_compile_definitions(QuasimidiTechnoX PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
)

target_link_libraries(QuasimidiTechnoX PRIVATE
    TechnoXAssets
    juce::juce_audio_utils
    juce::juce_audio_processors
    juce::juce_gui_extra
    juce::juce_cryptography
    PUBLIC
    juce::juce_recommended_config_flags
    juce::juce_recommended_lto_flags
    juce::juce_recommended_warning_flags
)


# MCS-51 CPU architectural foundation tests are dependency-free and do not instantiate JUCE.
if (BUILD_TESTING)
    add_executable(technox_mcs51_core_tests
        tests/test_mcs51_core.cpp
    )
    target_compile_features(technox_mcs51_core_tests PRIVATE cxx_std_17)
    target_compile_options(technox_mcs51_core_tests PRIVATE -UNDEBUG)
    add_test(NAME technox_mcs51_core_tests
        COMMAND technox_mcs51_core_tests
    )
endif()

# Intel 8032 bus and IC4 ROM-loader tests are dependency-free.
if (BUILD_TESTING)
    # The 8032 integration test also verifies the factory Performance SysEx
    # selectors. Generate its lossless timed fixture from the checked-in MIDI
    # dump instead of silently omitting the third test argument.
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    set(TECHNOX_FACTORY_STREAM "${CMAKE_CURRENT_BINARY_DIR}/technox_factory_ram_bank.txsb")
    add_custom_command(
        OUTPUT "${TECHNOX_FACTORY_STREAM}"
        COMMAND ${Python3_EXECUTABLE}
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/parse_technox_mid.py"
            "${CMAKE_CURRENT_SOURCE_DIR}/TECHNOX.MID"
            --serial-stream-output "${TECHNOX_FACTORY_STREAM}"
        DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/TECHNOX.MID"
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/parse_technox_mid.py"
        COMMENT "Extracting timed factory Performance SysEx fixture"
        VERBATIM
    )
    add_custom_target(technox_factory_stream_fixture
        DEPENDS "${TECHNOX_FACTORY_STREAM}"
    )

    add_executable(technox_8032_machine_tests
        tests/test_technox_8032_machine.cpp
    )
    add_dependencies(technox_8032_machine_tests technox_factory_stream_fixture)
    target_compile_features(technox_8032_machine_tests PRIVATE cxx_std_17)
    target_compile_options(technox_8032_machine_tests PRIVATE -UNDEBUG)
    add_test(NAME technox_8032_machine_tests
        COMMAND technox_8032_machine_tests
            "${CMAKE_CURRENT_SOURCE_DIR}/technox_IC4_mx27c1000_v105.bin"
            "${CMAKE_CURRENT_SOURCE_DIR}/technox_IC51_nm27c010_v105.bin"
            "${TECHNOX_FACTORY_STREAM}"
    )
endif()

# Firmware transaction decoder tests are dependency-free and do not instantiate JUCE.
if (BUILD_TESTING)
    add_executable(technox_firmware_transaction_tests
        tests/test_firmware_transaction.cpp
    )
    target_compile_features(technox_firmware_transaction_tests PRIVATE cxx_std_17)
    add_test(NAME technox_firmware_transaction_tests
        COMMAND technox_firmware_transaction_tests
    )
endif()

# Dependency-free IC51 directory, descriptor, pitch and command-stream tests.
if (BUILD_TESTING)
    set(TECHNOX_DESCRAMBLED_IC4 "${CMAKE_CURRENT_BINARY_DIR}/technox_ic4_descrambled.bin")
    add_custom_command(
        OUTPUT "${TECHNOX_DESCRAMBLED_IC4}"
        COMMAND ${Python3_EXECUTABLE}
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/analyze_technox_rom.py"
            --ic4 "${CMAKE_CURRENT_SOURCE_DIR}/technox_IC4_mx27c1000_v105.bin"
            --write-descrambled-ic4 "${TECHNOX_DESCRAMBLED_IC4}"
        DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/technox_IC4_mx27c1000_v105.bin"
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/analyze_technox_rom.py"
        COMMENT "Building descrambled IC4 firmware fixture for resource/pitch tests"
        VERBATIM
    )
    add_custom_target(technox_descrambled_ic4_fixture
        DEPENDS "${TECHNOX_DESCRAMBLED_IC4}"
    )

    add_executable(technox_mass_resource_rom_tests
        tests/test_mass_resource_rom.cpp
    )
    add_dependencies(technox_mass_resource_rom_tests technox_descrambled_ic4_fixture)
    target_compile_features(technox_mass_resource_rom_tests PRIVATE cxx_std_17)
    target_compile_options(technox_mass_resource_rom_tests PRIVATE -UNDEBUG)
    add_test(NAME technox_mass_resource_rom_tests
        COMMAND technox_mass_resource_rom_tests
            "${CMAKE_CURRENT_SOURCE_DIR}/technox_IC51_nm27c010_v105.bin"
            "${TECHNOX_DESCRAMBLED_IC4}"
    )
endif()

# Dependency-free smoke test for the first audible generic voice backend.
if (BUILD_TESTING)
    add_executable(technox_basic_audio_backend_tests
        tests/test_basic_audio_backend.cpp
    )
    target_compile_features(technox_basic_audio_backend_tests PRIVATE cxx_std_17)
    add_test(NAME technox_basic_audio_backend_tests
        COMMAND technox_basic_audio_backend_tests
    )
endif()

# Dependency-free panel-to-audio edit mailbox tests.
if (BUILD_TESTING)
    add_executable(technox_panel_control_events_tests
        tests/test_panel_control_events.cpp
    )
    target_compile_features(technox_panel_control_events_tests PRIVATE cxx_std_17)
    target_compile_options(technox_panel_control_events_tests PRIVATE -UNDEBUG)
    add_test(NAME technox_panel_control_events_tests
        COMMAND technox_panel_control_events_tests
    )
endif()

# Dependency-free tests for manual-based mode/encoder control semantics.
if (BUILD_TESTING)
    add_executable(technox_panel_control_map_tests
        tests/test_panel_control_map.cpp
    )
    target_compile_features(technox_panel_control_map_tests PRIVATE cxx_std_17)
    target_compile_options(technox_panel_control_map_tests PRIVATE -UNDEBUG)
    add_test(NAME technox_panel_control_map_tests
        COMMAND technox_panel_control_map_tests
    )
endif()

# Dependency-free tests for IC4 firmware panel encoder event decoding.
if (BUILD_TESTING)
    add_executable(technox_firmware_panel_events_tests
        tests/test_firmware_panel_events.cpp
    )
    target_compile_features(technox_firmware_panel_events_tests PRIVATE cxx_std_17)
    target_compile_options(technox_firmware_panel_events_tests PRIVATE -UNDEBUG)
    add_test(NAME technox_firmware_panel_events_tests
        COMMAND technox_firmware_panel_events_tests
    )
endif()

# Dependency-free tests for injected external P1/P3 panel input levels.
if (BUILD_TESTING)
    add_executable(technox_panel_gpio_input_tests
        tests/test_panel_gpio_inputs.cpp
    )
    target_compile_features(technox_panel_gpio_input_tests PRIVATE cxx_std_17)
    target_compile_options(technox_panel_gpio_input_tests PRIVATE -UNDEBUG)
    add_test(NAME technox_panel_gpio_input_tests
        COMMAND technox_panel_gpio_input_tests
            "${CMAKE_CURRENT_SOURCE_DIR}/technox_IC4_mx27c1000_v105.bin"
    )
endif()

# Raw external waveform memory view tests (no codec or sample format assumptions).
if (BUILD_TESTING)
    add_executable(technox_waveform_memory_view_tests
        tests/test_waveform_memory_view.cpp
    )
    target_compile_features(technox_waveform_memory_view_tests PRIVATE cxx_std_17)
    target_compile_options(technox_waveform_memory_view_tests PRIVATE -UNDEBUG)
    add_test(NAME technox_waveform_memory_view_tests
        COMMAND technox_waveform_memory_view_tests
    )
endif()

# Bounded-memory integrity checks for candidate external TechnoX waveform dumps.
if (BUILD_TESTING)
    add_test(NAME technox_waveform_dump_inspector_tests
        COMMAND ${Python3_EXECUTABLE}
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_waveform_dump_inspector.py"
    )
endif()

# Dependency-free tests for the SAM9407-oriented 16-bit sample voice path.
# This validates the generic sample-memory playback contract only; it does
# not claim a recovered TechnoX waveform map or a SAM9407 instruction emulator.
if (BUILD_TESTING)
    add_executable(technox_sam9407_voice_backend_tests
        tests/test_sam9407_voice_backend.cpp
    )
    target_compile_features(technox_sam9407_voice_backend_tests PRIVATE cxx_std_17)
    target_compile_options(technox_sam9407_voice_backend_tests PRIVATE -UNDEBUG)
    add_test(NAME technox_sam9407_voice_backend_tests
        COMMAND technox_sam9407_voice_backend_tests
    )
endif()

# Functional 25-bit word-address / S1-S0 external-memory bus model.
if (BUILD_TESTING)
    add_executable(technox_sam9407_memory_bus_tests
        tests/test_sam9407_external_memory_bus.cpp
    )
    target_compile_features(technox_sam9407_memory_bus_tests PRIVATE cxx_std_17)
    target_compile_options(technox_sam9407_memory_bus_tests PRIVATE -UNDEBUG)
    add_test(NAME technox_sam9407_memory_bus_tests
        COMMAND technox_sam9407_memory_bus_tests
    )
endif()

# Datasheet-level SAM9407 BOOT-pin / 256-word host-burst boundary.
# This is not connected to the unverified TechnoX IC4 host-port mapping.
if (BUILD_TESTING)
    add_executable(technox_sam9407_bootstrap_tests
        tests/test_sam9407_bootstrap_receiver.cpp
    )
    target_compile_features(technox_sam9407_bootstrap_tests PRIVATE cxx_std_17)
    target_compile_options(technox_sam9407_bootstrap_tests PRIVATE -UNDEBUG)
    add_test(NAME technox_sam9407_bootstrap_tests
        COMMAND technox_sam9407_bootstrap_tests
    )
endif()

# Regression tests for captured-WAV sample-bank conversion.
if (BUILD_TESTING)
    add_test(NAME technox_sam9407_sample_bank_builder_tests
        COMMAND ${Python3_EXECUTABLE}
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_sam9407_sample_bank_builder.py"
    )
endif()


# Regression tests for deterministic synthetic audition PCM generated from the
# 76 factory-used Bank/Program identities. These are placeholders, not ROM data.
if (BUILD_TESTING)
    add_test(NAME technox_synthetic_bank_generator_tests
        COMMAND ${Python3_EXECUTABLE}
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_synthetic_technox_bank.py"
    )
endif()

# Evidence-only structural tests for external Dream .94B reference banks.
# This does not decode PCM or imply that TechnoX uses the .94B format.
if (BUILD_TESTING)
    add_test(NAME technox_dream_94b_inspector_tests
        COMMAND ${Python3_EXECUTABLE}
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_dream_94b_inspector.py"
    )
endif()

# Factory SysEx import, 50 typed Performances, and IC51 program/voice binding.
if (BUILD_TESTING)
    juce_add_console_app(technox_performance_bank_tests
        PRODUCT_NAME "TechnoX Performance Bank Tests"
    )
    juce_generate_juce_header(technox_performance_bank_tests)
    target_sources(technox_performance_bank_tests PRIVATE
        tests/test_performance_bank.cpp
    )
    target_compile_features(technox_performance_bank_tests PRIVATE cxx_std_17)
    target_compile_options(technox_performance_bank_tests PRIVATE -UNDEBUG)
    target_link_libraries(technox_performance_bank_tests PRIVATE
        juce::juce_audio_basics
        juce::juce_recommended_config_flags
    )
    add_test(NAME technox_performance_bank_tests
        COMMAND technox_performance_bank_tests
            "${CMAKE_CURRENT_SOURCE_DIR}/technox_3140_factory_performances.syx.gz"
            "${CMAKE_CURRENT_SOURCE_DIR}/TECHNOX.MID"
            "${CMAKE_CURRENT_SOURCE_DIR}/technox_IC51_nm27c010_v105.bin"
    )
endif()


# Export and regression-test the firmware-derived IC51 resource catalog.
# The catalog inventories descriptors/command streams; it intentionally does not decode PCM.
if (BUILD_TESTING)
    add_test(NAME technox_ic51_resource_catalog_export_tests
        COMMAND ${Python3_EXECUTABLE}
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_ic51_resource_catalog_export.py"
    )
endif()


# Join factory Performance SysEx Part records to firmware-derived IC51 program descriptors.
if (BUILD_TESTING)
    add_test(NAME technox_performance_ic51_crossref_tests
        COMMAND ${Python3_EXECUTABLE}
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_technox_performance_ic51_crossref.py"
    )
endif()

# End-to-end renderer regression for the 76 synthetic factory-used sample mappings.
# The generator remains explicitly placeholder PCM; this checks real backend resolution.
if (BUILD_TESTING)
    set(TECHNOX_SYNTHETIC_RUNTIME_BANK_DIR "${CMAKE_CURRENT_BINARY_DIR}/synthetic_sam9407_runtime_bank")

    add_test(NAME technox_synthetic_bank_runtime_fixture
        COMMAND ${Python3_EXECUTABLE}
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/generate_synthetic_technox_bank.py"
            --sample-rate 8000
            --sustain-cycles 12
            --output-dir "${TECHNOX_SYNTHETIC_RUNTIME_BANK_DIR}"
    )
    set_tests_properties(technox_synthetic_bank_runtime_fixture PROPERTIES
        FIXTURES_SETUP technox_synthetic_bank_runtime
    )

    add_executable(technox_sam9407_synthetic_bank_runtime_tests
        tests/test_sam9407_synthetic_bank_runtime.cpp
    )
    target_compile_features(technox_sam9407_synthetic_bank_runtime_tests PRIVATE cxx_std_17)
    target_compile_options(technox_sam9407_synthetic_bank_runtime_tests PRIVATE -UNDEBUG)
    add_test(NAME technox_sam9407_synthetic_bank_runtime_tests
        COMMAND technox_sam9407_synthetic_bank_runtime_tests
            "${TECHNOX_SYNTHETIC_RUNTIME_BANK_DIR}/waveforms.raw"
            "${TECHNOX_SYNTHETIC_RUNTIME_BANK_DIR}/sample_map.json"
    )
    set_tests_properties(technox_sam9407_synthetic_bank_runtime_tests PROPERTIES
        FIXTURES_REQUIRED technox_synthetic_bank_runtime
    )
endif()
