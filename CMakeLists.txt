cmake_minimum_required(VERSION 3.22)
project(Patchboxxx VERSION 0.3.0 LANGUAGES C CXX OBJC OBJCXX)

set(CMAKE_OSX_ARCHITECTURES "arm64" CACHE STRING "" FORCE)
set(CMAKE_OSX_DEPLOYMENT_TARGET "14.2" CACHE STRING "" FORCE)   # Core Audio process taps

set(JUCE_DIR "$ENV{HOME}/lacquer-prep/JUCE" CACHE PATH "JUCE 8 checkout")
add_subdirectory(${JUCE_DIR} JUCE)

juce_add_gui_app(Patchboxxx
    PRODUCT_NAME "Patchboxxx"
    COMPANY_NAME "RB"
    BUNDLE_ID "com.rb.hostbox"
    VERSION ${PROJECT_VERSION}
    ICON_BIG "${CMAKE_SOURCE_DIR}/Resources/icon.png"
    MICROPHONE_PERMISSION_ENABLED TRUE
    MICROPHONE_PERMISSION_TEXT "Patchboxxx records the audio inputs you assign to its channels."
    PLIST_TO_MERGE "<plist><dict><key>NSAudioCaptureUsageDescription</key><string>Patchboxxx captures audio from the apps you assign to its channels.</string><key>NSRequiresAquaSystemAppearance</key><false/></dict></plist>")

juce_generate_juce_header(Patchboxxx)
target_sources(Patchboxxx PRIVATE
    Source/Main.cpp
    Source/Engine.cpp
    Source/MixerView.cpp
    Source/Patch.cpp
    Source/ProcessTap.mm)
set_source_files_properties(Source/ProcessTap.mm PROPERTIES COMPILE_FLAGS "-fobjc-arc")
target_compile_features(Patchboxxx PRIVATE cxx_std_17)
target_compile_definitions(Patchboxxx PRIVATE
    JUCE_PLUGINHOST_AU=1
    JUCE_PLUGINHOST_VST3=1
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_DISPLAY_SPLASH_SCREEN=0
    JUCE_APPLICATION_NAME_STRING="$<TARGET_PROPERTY:Patchboxxx,JUCE_PRODUCT_NAME>"
    JUCE_APPLICATION_VERSION_STRING="$<TARGET_PROPERTY:Patchboxxx,JUCE_VERSION>")
target_link_libraries(Patchboxxx
    PRIVATE juce::juce_audio_utils juce::juce_audio_processors juce::juce_gui_extra
            "-framework CoreAudio" "-framework AudioToolbox" "-framework AppKit"
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)

# Sign with a stable local identity when it exists, so macOS keeps the microphone and
# System Audio Recording permissions across rebuilds (ad-hoc signatures change every build).
set(PBX_SIGN_IDENTITY "Patchboxxx Local Signing" CACHE STRING "Code signing identity ('-' = ad-hoc)")
execute_process(COMMAND security find-identity -p codesigning OUTPUT_VARIABLE PBX_IDENTITIES ERROR_QUIET)
if(NOT PBX_SIGN_IDENTITY STREQUAL "-" AND NOT PBX_IDENTITIES MATCHES "${PBX_SIGN_IDENTITY}")
    message(STATUS "Signing identity '${PBX_SIGN_IDENTITY}' not found: signing ad-hoc")
    set(PBX_SIGN_IDENTITY "-")
endif()
add_custom_command(TARGET Patchboxxx POST_BUILD
    COMMAND codesign --force --deep -s "${PBX_SIGN_IDENTITY}" "$<TARGET_BUNDLE_DIR:Patchboxxx>"
    COMMENT "Signing Patchboxxx.app (${PBX_SIGN_IDENTITY})")
