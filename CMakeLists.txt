cmake_minimum_required(VERSION 3.24)
project(SimpleAVShow VERSION 1.8.0 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
option(SAV_BUILD_APP "Build the native desktop editor" ON)
option(SAV_BUILD_DEMO_VALIDATION "Build the opt-in real-device demonstration runner" OFF)
set(SAV_FFMPEG_ROOT "" CACHE PATH "Use an existing FFmpeg SDK (include/, lib/, bin/) instead of system libraries")
option(SAV_SANITIZE "Enable address and undefined behavior sanitizers" OFF)
option(SAV_TSAN "Enable the thread sanitizer" OFF)
if(SAV_SANITIZE AND SAV_TSAN)
  message(FATAL_ERROR "SAV_SANITIZE and SAV_TSAN cannot be combined; ThreadSanitizer is incompatible with AddressSanitizer.")
endif()
if(SAV_TSAN AND MSVC)
  message(FATAL_ERROR "SAV_TSAN requires Clang or GCC.")
endif()
if(SAV_SANITIZE AND NOT MSVC)
  add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
endif()
if(SAV_TSAN)
  add_compile_options(-fsanitize=thread -fno-omit-frame-pointer -g)
  add_link_options(-fsanitize=thread)
endif()
find_package(Threads REQUIRED)
add_library(sav_core src/core/Transport.cpp src/core/AudioBuffer.cpp)
target_link_libraries(sav_core PUBLIC Threads::Threads)
target_include_directories(sav_core PUBLIC src)
if(MSVC)
  target_compile_options(sav_core PRIVATE /W4)
else()
  target_compile_options(sav_core PRIVATE -Wall -Wextra -Wpedantic)
endif()
enable_testing()
add_executable(transport_tests tests/transport_tests.cpp)
target_link_libraries(transport_tests PRIVATE sav_core)
add_test(NAME transport COMMAND transport_tests)

if(SAV_BUILD_APP)
  set(CMAKE_AUTOMOC ON)
  find_package(Qt6 6.4 REQUIRED COMPONENTS Widgets Concurrent Network)
  # Homebrew's libarchive is keg-only; prefer it to the older macOS SDK library.
  if(APPLE AND EXISTS "/opt/homebrew/opt/libarchive")
    list(APPEND CMAKE_PREFIX_PATH "/opt/homebrew/opt/libarchive")
  endif()
  find_package(LibArchive 3.6 REQUIRED)
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(FFMPEG QUIET IMPORTED_TARGET libavformat libavcodec libavutil libswresample libswscale)
    pkg_check_modules(RTAUDIO QUIET IMPORTED_TARGET rtaudio>=6.0)
    pkg_check_modules(RTMIDI QUIET IMPORTED_TARGET rtmidi)
  endif()
  if(SAV_FFMPEG_ROOT)
    find_path(FFMPEG_INCLUDE_DIR libavformat/avformat.h PATHS "${SAV_FFMPEG_ROOT}/include" NO_DEFAULT_PATH REQUIRED)
    foreach(lib avformat avcodec avutil swresample swscale)
      find_library(FFMPEG_${lib}_LIBRARY NAMES ${lib} PATHS "${SAV_FFMPEG_ROOT}/lib" NO_DEFAULT_PATH REQUIRED)
      list(APPEND SAV_FFMPEG ${FFMPEG_${lib}_LIBRARY})
    endforeach()
  elseif(TARGET PkgConfig::FFMPEG)
    set(SAV_FFMPEG PkgConfig::FFMPEG)
  else()
    find_path(FFMPEG_INCLUDE_DIR libavformat/avformat.h REQUIRED)
    foreach(lib avformat avcodec avutil swresample swscale)
      find_library(FFMPEG_${lib}_LIBRARY NAMES ${lib} REQUIRED)
      list(APPEND SAV_FFMPEG ${FFMPEG_${lib}_LIBRARY})
    endforeach()
  endif()
  if(TARGET PkgConfig::RTAUDIO)
    set(SAV_RTAUDIO PkgConfig::RTAUDIO)
  else()
    find_package(RtAudio CONFIG REQUIRED)
    set(SAV_RTAUDIO RtAudio::rtaudio)
  endif()
  if(TARGET PkgConfig::RTMIDI)
    set(SAV_RTMIDI PkgConfig::RTMIDI)
  else()
    find_package(RtMidi CONFIG REQUIRED)
    set(SAV_RTMIDI RtMidi::rtmidi)
    get_target_property(RTMIDI_INCLUDE_HINTS RtMidi::rtmidi INTERFACE_INCLUDE_DIRECTORIES)
    find_path(RTMIDI_HEADER_DIR RtMidi.h HINTS ${RTMIDI_INCLUDE_HINTS} PATH_SUFFIXES rtmidi REQUIRED)
  endif()
  add_library(sav_desktop
    src/app/Project.cpp src/app/ProjectPackage.cpp src/app/FilePublish.cpp src/app/Relink.cpp
    src/app/Controller.cpp src/app/ControllerMedia.cpp src/app/ControllerOutputs.cpp src/app/ControllerPicture.cpp src/app/ClipVideoReader.cpp
    src/app/Timeline.cpp src/app/ProgramView.cpp src/app/Inspector.cpp
    src/app/MainWindow.cpp src/app/MainWindowLayout.cpp src/app/MainWindowEdits.cpp src/app/MainWindowFiles.cpp
    src/app/MainWindowOutputs.cpp src/app/MainWindowDialogs.cpp
    src/app/MediaPool.cpp src/app/MediaImages.cpp src/app/SourceMonitor.cpp
    src/app/MidiMessageEditor.cpp src/app/HttpCueEditor.cpp src/app/HttpOutput.cpp
    src/app/Osc.cpp src/app/OscOutput.cpp src/app/OscCueEditor.cpp
    src/app/SimpleAUHost.cpp src/app/SimpleAUHostCredentials.cpp src/app/SimpleAUHostSettings.cpp
    src/app/Theme.cpp
    src/app/McpServer.cpp src/app/McpTools.cpp src/app/McpSchemas.cpp src/app/McpEdits.cpp src/app/McpFiles.cpp
    src/app/McpOutputs.cpp src/app/McpPreview.cpp src/app/McpGuide.cpp src/app/McpProxy.cpp src/app/JsonRpc.cpp src/app/LocalHttp.cpp
    src/app/AcpClient.cpp src/app/AgentChatPanel.cpp src/app/RemoteServer.cpp src/app/UpdateChecker.cpp
    src/media/Media.cpp src/media/AudioSources.cpp src/media/AudioDevice.cpp src/media/MidiOutput.cpp
  )
  target_include_directories(sav_desktop PUBLIC src ${RTMIDI_HEADER_DIR} PRIVATE ${FFMPEG_INCLUDE_DIR})
  qt_add_resources(sav_desktop remote PREFIX "/remote" BASE src/app FILES src/app/remote.html)
  qt_add_resources(sav_desktop app_icon PREFIX "/app" BASE assets FILES assets/icon.png)
  qt_add_resources(sav_desktop ui_images PREFIX "/ui" BASE assets/ui FILES
    assets/ui/chevron-down.png assets/ui/chevron-down@2x.png assets/ui/chevron-down-disabled.png assets/ui/chevron-down-disabled@2x.png)
  qt_add_resources(sav_desktop docs PREFIX "/docs" BASE docs FILES
    docs/README.md docs/getting-started.md docs/editing-a-show.md
    docs/audio-and-outputs.md docs/cues-and-midi.md docs/running-a-show.md
    docs/remote-control.md docs/saving-and-recovery.md docs/agent-collaboration.md
    docs/reference-and-troubleshooting.md docs/hardware-validation.md
  )
  target_link_libraries(sav_desktop PUBLIC sav_core Qt6::Widgets Qt6::Concurrent Qt6::Network ${SAV_RTAUDIO} ${SAV_RTMIDI} PRIVATE ${SAV_FFMPEG} LibArchive::LibArchive)
  if(APPLE)
    target_link_libraries(sav_desktop PRIVATE "-framework CoreMIDI" "-framework CoreFoundation" "-framework Security")
  endif()
  if(WIN32)
    target_link_libraries(sav_desktop PRIVATE winmm advapi32)
  endif()
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND PkgConfig_FOUND)
    pkg_check_modules(LIBSECRET QUIET IMPORTED_TARGET libsecret-1)
    if(LIBSECRET_FOUND)
      target_compile_definitions(sav_desktop PRIVATE SAV_LIBSECRET)
      target_link_libraries(sav_desktop PRIVATE PkgConfig::LIBSECRET)
    endif()
  endif()
  if(MSVC)
    target_compile_options(sav_desktop PUBLIC /utf-8)
    target_compile_definitions(sav_desktop PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN)
  else()
    target_compile_options(sav_desktop PRIVATE -Wall -Wextra -Wpedantic)
  endif()
  set(SAV_APP_SOURCES src/app/main.cpp)
  if(APPLE)
    set(SAV_MACOS_ICON "${CMAKE_CURRENT_SOURCE_DIR}/assets/icon.icns")
    set_source_files_properties("${SAV_MACOS_ICON}" PROPERTIES MACOSX_PACKAGE_LOCATION "Resources")
    list(APPEND SAV_APP_SOURCES "${SAV_MACOS_ICON}")
  elseif(WIN32)
    list(APPEND SAV_APP_SOURCES packaging/simpleavshow.rc)
  endif()
  add_executable(simpleavshow WIN32 MACOSX_BUNDLE ${SAV_APP_SOURCES})
  target_link_libraries(simpleavshow PRIVATE sav_desktop)
  # --version reports the project version, so packages and the app cannot drift apart.
  target_compile_definitions(simpleavshow PRIVATE SAV_VERSION="${PROJECT_VERSION}")
  if(WIN32)
    target_link_libraries(simpleavshow PRIVATE winmm)
    # The portable ZIP carries this as SimpleAVShow.exe in its root. Static CRT: the bundled runtime is in bin.
    add_executable(portable_launcher WIN32 packaging/portable_launcher.cpp packaging/simpleavshow.rc)
    set_target_properties(portable_launcher PROPERTIES AUTOMOC OFF MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  endif()
  find_package(Qt6 REQUIRED COMPONENTS Test)
  if(SAV_BUILD_DEMO_VALIDATION)
    add_executable(lighthouse_validation tools/demo/validate_lighthouse.cpp)
    target_link_libraries(lighthouse_validation PRIVATE sav_desktop)
    if(APPLE)
      enable_language(OBJCXX)
      add_executable(lighthouse_loopback MACOSX_BUNDLE tools/demo/loopback_recorder.cpp tools/demo/microphone_permission.mm)
      target_link_libraries(lighthouse_loopback PRIVATE Qt6::Widgets ${SAV_RTAUDIO} "-framework AVFoundation")
      set_target_properties(lighthouse_loopback PROPERTIES
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/tools/demo/loopback-recorder-Info.plist.in")
      add_custom_command(TARGET lighthouse_loopback POST_BUILD
        COMMAND codesign --force --sign - --entitlements "${CMAKE_CURRENT_SOURCE_DIR}/tools/demo/loopback-recorder.entitlements" "$<TARGET_BUNDLE_DIR:lighthouse_loopback>")
    endif()
  endif()
  # tests/<name>_tests.cpp is a program of its own. Extra arguments are libraries it needs.
  function(sav_add_test name)
    add_executable(${name}_tests tests/${name}_tests.cpp)
    target_link_libraries(${name}_tests PRIVATE sav_desktop Qt6::Test ${ARGN})
    add_test(NAME ${name} COMMAND ${name}_tests)
    set_tests_properties(${name} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
  endfunction()
  foreach(name project media streaming playback timeline window media_pool mcp acp remote update http_cue osc_cue)
    sav_add_test(${name})
  endforeach()
  sav_add_test(package LibArchive::LibArchive)
  add_executable(mock_acp_agent tests/mock_acp_agent.cpp)
  target_link_libraries(mock_acp_agent PRIVATE Qt6::Core)
  target_compile_definitions(acp_tests PRIVATE
    SAV_MOCK_ACP_AGENT="$<TARGET_FILE:mock_acp_agent>"
    SAV_APP_EXECUTABLE="$<TARGET_FILE:simpleavshow>"
  )
  add_dependencies(acp_tests mock_acp_agent simpleavshow)
  # Keep the generated Info.plist in sync with --version and release tags.
  set_target_properties(simpleavshow PROPERTIES
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/packaging/simpleavshow-Info.plist.in"
    MACOSX_BUNDLE_GUI_IDENTIFIER "org.simpleavshow.app"
    MACOSX_BUNDLE_BUNDLE_NAME "SimpleAVShow"
    MACOSX_BUNDLE_ICON_FILE "icon.icns"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
    MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
  )
  install(TARGETS simpleavshow BUNDLE DESTINATION . RUNTIME DESTINATION bin)
  if(WIN32)
    if(SAV_FFMPEG_ROOT)
      install(DIRECTORY "${SAV_FFMPEG_ROOT}/bin/" DESTINATION bin FILES_MATCHING PATTERN "*.dll")
    endif()
    if(DEFINED VCPKG_INSTALLED_DIR)
      install(DIRECTORY "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/bin/" DESTINATION bin FILES_MATCHING PATTERN "*.dll")
    endif()
    qt_generate_deploy_app_script(TARGET simpleavshow OUTPUT_SCRIPT qt_deploy NO_UNSUPPORTED_PLATFORM_ERROR)
    install(SCRIPT ${qt_deploy})
  endif()
endif()
