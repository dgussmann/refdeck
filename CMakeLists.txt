cmake_minimum_required(VERSION 3.22)

set(CMAKE_OSX_ARCHITECTURES "arm64" CACHE STRING "macOS architectures to build")
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Minimum macOS version")

project(RefDeck VERSION 0.12.2 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

option(RD_BUILD_TESTS "Build the command-line self-test" OFF)
option(RD_STANDALONE "Also build a standalone app (local testing)" OFF)

include(FetchContent)
FetchContent_Declare(JUCE GIT_REPOSITORY https://github.com/juce-framework/JUCE.git GIT_TAG 8.0.15 GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(JUCE)

set(RD_FORMATS VST3)
if(APPLE)
    list(APPEND RD_FORMATS AU)
endif()
if(RD_STANDALONE)
    list(APPEND RD_FORMATS Standalone)
endif()

juce_add_plugin(RefDeck
    PRODUCT_NAME "RefDeck"
    COMPANY_NAME "dgussmann"
    BUNDLE_ID com.dgussmann.refdeck
    PLUGIN_MANUFACTURER_CODE Dgsm
    PLUGIN_CODE Rfdk
    FORMATS ${RD_FORMATS}
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    VST3_CATEGORIES Fx Analyzer Tools
    AU_MAIN_TYPE kAudioUnitType_Effect)

juce_generate_juce_header(RefDeck)

target_sources(RefDeck PRIVATE Source/PluginProcessor.cpp Source/PluginEditor.cpp)
target_include_directories(RefDeck PRIVATE Source)
target_compile_definitions(RefDeck PUBLIC
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_USE_MP3AUDIOFORMAT=1 JUCE_USE_FLAC=1 JUCE_USE_OGGVORBIS=1
    JUCE_DISPLAY_SPLASH_SCREEN=0
    JUCE_COREGRAPHICS_RENDER_WITH_MULTIPLE_PAINT_CALLS=1)
target_link_libraries(RefDeck
    PRIVATE juce::juce_audio_utils juce::juce_dsp
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_lto_flags juce::juce_recommended_warning_flags)

# RefDeck Send: goes on each track and streams it to the RefDeck on the master (Phasing page)
juce_add_plugin(RefDeckSend
    PRODUCT_NAME "RefDeck Send"
    COMPANY_NAME "dgussmann"
    BUNDLE_ID com.dgussmann.refdecksend
    PLUGIN_MANUFACTURER_CODE Dgsm
    PLUGIN_CODE Rfds
    FORMATS ${RD_FORMATS}
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    VST3_CATEGORIES Fx Tools
    AU_MAIN_TYPE kAudioUnitType_Effect)
juce_generate_juce_header(RefDeckSend)
target_sources(RefDeckSend PRIVATE Source/Send/SendPlugin.cpp)
target_include_directories(RefDeckSend PRIVATE Source)
target_compile_definitions(RefDeckSend PUBLIC JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0 JUCE_DISPLAY_SPLASH_SCREEN=0)
target_link_libraries(RefDeckSend
    PRIVATE juce::juce_audio_utils
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_lto_flags juce::juce_recommended_warning_flags)

if(RD_BUILD_TESTS)
    add_executable(RefDeckTests Tests/SelfTest.cpp)
    target_include_directories(RefDeckTests PRIVATE Source)
endif()
