cmake_minimum_required(VERSION 3.22)
project(titans-cast-receiver VERSION 0.2.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(BUILD_TESTS "Build unit tests" ON)

# Open Screen's standalone cast_receiver is the default receiver backend.
# scripts/bootstrap_openscreen.sh builds it into third_party/; point
# TITANS_OPENSCREEN_RECEIVER at another build to use that instead.
set(TITANS_OPENSCREEN_RECEIVER
    "${CMAKE_SOURCE_DIR}/third_party/openscreen-src/openscreen/out/Release/cast_receiver"
    CACHE FILEPATH "Open Screen cast_receiver binary to search for and install")
set(TITANS_OPENSCREEN_INSTALL_DIR "lib/titans-cast-receiver")

find_package(Threads REQUIRED)
find_package(OpenSSL REQUIRED)
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(AVCODEC IMPORTED_TARGET libavcodec)
    pkg_check_modules(AVFORMAT IMPORTED_TARGET libavformat)
    pkg_check_modules(SWSCALE IMPORTED_TARGET libswscale)
    pkg_check_modules(SWRESAMPLE IMPORTED_TARGET libswresample)
    pkg_check_modules(AVUTIL IMPORTED_TARGET libavutil)
    pkg_check_modules(SDL2 IMPORTED_TARGET sdl2)
    pkg_check_modules(PULSE IMPORTED_TARGET libpulse-simple)
endif()
if(OpenSSL_FOUND)
    set(TITANS_HAVE_OPENSSL TRUE)
endif()

add_library(titans_core STATIC
    src/utilities/Json.cpp
    src/platform/logging/Logger.cpp
    src/core/EventBus.cpp
    src/core/StateMachine.cpp
    src/core/ConfigManager.cpp
    src/core/Metrics.cpp
    src/platform/timers/MonotonicClock.cpp
    src/platform/threading/TaskRunner.cpp
    src/platform/network/NetworkInterfaceProvider.cpp
    src/platform/network/SocketProvider.cpp
    src/platform/process/ProcessManager.cpp
    src/security/SecurityPolicy.cpp
    src/cast/authentication/CertManager.cpp
    src/cast/authentication/DeveloperRootCertificate.cpp
    src/cast/OpenScreenReceiver.cpp
    src/discovery/DiscoveryService.cpp
    src/discovery/CastAdvertiser.cpp
    src/discovery/DialServer.cpp
    src/cast/wire/CastMessage.cpp
    src/cast/CastServer.cpp
    src/cast/authentication/DeviceAuthHandler.cpp
    src/cast/ApplicationRegistry.cpp
    src/cast/SessionManager.cpp
    src/cast/VirtualConnectionRouter.cpp
    src/cast/applications/MirroringApplication.cpp
    src/cast/applications/MediaReceiverApplication.cpp
    src/streaming/RtpReceiver.cpp
    src/streaming/Aes128CtrDecryptor.cpp
    src/streaming/FrameReassembler.cpp
    src/streaming/StreamingSession.cpp
    src/media/VideoDecoder.cpp
    src/media/AudioDecoder.cpp
    src/media/VideoRenderer.cpp
    src/media/AudioOutput.cpp
    src/media/MediaPipeline.cpp
    src/media/CastMediaSession.cpp
    src/media/MpvPlayer.cpp
    src/media/MediaPlayerService.cpp
    src/media/YouTubeTvApp.cpp
)

target_include_directories(titans_core PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_compile_options(titans_core PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_link_libraries(titans_core PUBLIC Threads::Threads)
target_compile_definitions(titans_core PRIVATE
    TITANS_OPENSCREEN_BUILD_PATH="${TITANS_OPENSCREEN_RECEIVER}"
    TITANS_OPENSCREEN_INSTALL_PATH="${CMAKE_INSTALL_PREFIX}/${TITANS_OPENSCREEN_INSTALL_DIR}/cast_receiver")
if(OpenSSL_FOUND)
    target_compile_definitions(titans_core PUBLIC TITANS_HAVE_OPENSSL)
    target_link_libraries(titans_core PUBLIC OpenSSL::Crypto OpenSSL::SSL)
endif()
if(PkgConfig_FOUND AND AVCODEC_FOUND AND SWSCALE_FOUND AND SWRESAMPLE_FOUND)
    target_compile_definitions(titans_core PUBLIC TITANS_HAVE_FFMPEG)
    target_link_libraries(titans_core PUBLIC PkgConfig::AVCODEC PkgConfig::SWSCALE PkgConfig::SWRESAMPLE)
    if(AVUTIL_FOUND)
        target_link_libraries(titans_core PUBLIC PkgConfig::AVUTIL)
    endif()
    if(AVFORMAT_FOUND)
        target_link_libraries(titans_core PUBLIC PkgConfig::AVFORMAT)
    endif()
endif()
if(PkgConfig_FOUND AND SDL2_FOUND)
    target_compile_definitions(titans_core PUBLIC TITANS_HAVE_SDL2)
    target_link_libraries(titans_core PUBLIC PkgConfig::SDL2)
endif()
if(PkgConfig_FOUND AND PULSE_FOUND)
    target_compile_definitions(titans_core PUBLIC TITANS_HAVE_PULSE)
    target_link_libraries(titans_core PUBLIC PkgConfig::PULSE)
endif()

add_executable(titans-cast-receiver
    src/main.cpp
    src/integration/IpcServer.cpp
    src/core/ReceiverController.cpp
)
target_include_directories(titans-cast-receiver PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_options(titans-cast-receiver PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_link_libraries(titans-cast-receiver PRIVATE titans_core)

install(TARGETS titans-cast-receiver RUNTIME DESTINATION bin)
install(PROGRAMS src/integration/titans_cast_tray.py
        DESTINATION bin RENAME titans-cast-tray)
install(FILES config/default-config.json
        DESTINATION share/titans-cast-receiver RENAME config.json)
install(FILES config/titans-cast-tray.desktop
        DESTINATION share/applications)
install(PROGRAMS src/integration/titans_cast_client.py
        DESTINATION bin RENAME titans-cast-ctl)
install(FILES config/systemd/titans-cast-receiver.service
        DESTINATION lib/systemd/user)
if(EXISTS "${TITANS_OPENSCREEN_RECEIVER}")
    install(PROGRAMS "${TITANS_OPENSCREEN_RECEIVER}"
            DESTINATION ${TITANS_OPENSCREEN_INSTALL_DIR})
else()
    message(WARNING "Open Screen cast_receiver not found at ${TITANS_OPENSCREEN_RECEIVER}; "
                    "run scripts/bootstrap_openscreen.sh before installing")
endif()

if(BUILD_TESTS)
    enable_testing()
    add_executable(titans_test_batch1_core tests/unit/test_batch1_core.cpp)
    target_link_libraries(titans_test_batch1_core PRIVATE titans_core)
    target_compile_options(titans_test_batch1_core PRIVATE -Wall -Wextra -Wpedantic -Werror -UNDEBUG)
    add_test(NAME Batch1CoreUnitTests COMMAND titans_test_batch1_core)

    add_executable(titans_test_batch2_platform_discovery tests/unit/test_batch2_platform_discovery.cpp)
    target_link_libraries(titans_test_batch2_platform_discovery PRIVATE titans_core)
    target_compile_options(titans_test_batch2_platform_discovery PRIVATE -Wall -Wextra -Wpedantic -Werror -UNDEBUG)
    add_test(NAME Batch2PlatformDiscoveryUnitTests COMMAND titans_test_batch2_platform_discovery)

    add_executable(titans_test_process_manager tests/unit/test_process_manager.cpp)
    target_link_libraries(titans_test_process_manager PRIVATE titans_core)
    target_compile_options(titans_test_process_manager PRIVATE -Wall -Wextra -Wpedantic -Werror -UNDEBUG)
    add_test(NAME ProcessManagerUnitTests COMMAND titans_test_process_manager)

    add_executable(titans_test_openscreen_backend tests/unit/test_openscreen_backend.cpp)
    target_link_libraries(titans_test_openscreen_backend PRIVATE titans_core)
    target_compile_options(titans_test_openscreen_backend PRIVATE -Wall -Wextra -Wpedantic -Werror -UNDEBUG)
    add_test(NAME OpenScreenBackendUnitTests COMMAND titans_test_openscreen_backend)

    add_executable(titans_test_discovery_responder tests/unit/test_discovery_responder.cpp)
    target_link_libraries(titans_test_discovery_responder PRIVATE titans_core)
    target_compile_options(titans_test_discovery_responder PRIVATE -Wall -Wextra -Wpedantic -Werror -UNDEBUG)
    add_test(NAME DiscoveryResponderUnitTests COMMAND titans_test_discovery_responder)

    add_executable(titans_test_media_player tests/unit/test_media_player.cpp)
    target_link_libraries(titans_test_media_player PRIVATE titans_core)
    target_compile_options(titans_test_media_player PRIVATE -Wall -Wextra -Wpedantic -Werror -UNDEBUG)
    add_test(NAME MediaPlayerUnitTests COMMAND titans_test_media_player)

    add_executable(titans_test_dial tests/unit/test_dial.cpp)
    target_link_libraries(titans_test_dial PRIVATE titans_core)
    target_compile_options(titans_test_dial PRIVATE -Wall -Wextra -Wpedantic -Werror -UNDEBUG)
    add_test(NAME DialUnitTests COMMAND titans_test_dial)
endif()
