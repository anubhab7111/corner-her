cmake_minimum_required(VERSION 3.24)
project(sakshi VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON) # for clangd
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

include(GNUInstallDirs)
find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Widgets Network DBus)
# Optional at build time: without it only the X11/XWayland fallback window exists.
find_package(LayerShellQt QUIET)

# ---- sakshi: the daemon / overlay ----
add_executable(sakshi
  src/main.cpp
  src/Clock.cpp
  src/Config.cpp
  src/JsonEdit.cpp
  src/DialogueStore.cpp
  src/Placeholder.cpp
  src/CharacterWidget.cpp
  src/SpeechBubble.cpp
  src/OverlayWindow.cpp
  src/Hyprland.cpp
  src/HyprEvents.cpp
  src/ControlServer.cpp
  src/Scheduler.cpp
  src/TrayIcon.cpp
  src/Controller.cpp
)
target_link_libraries(sakshi PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network Qt6::DBus)
target_compile_definitions(sakshi PRIVATE
  SAKSHI_VERSION="${PROJECT_VERSION}"
  # Fallback search locations for dialogue_packs/ (see Config::resolvedPacksDir)
  SAKSHI_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
  SAKSHI_INSTALL_DATADIR="${CMAKE_INSTALL_FULL_DATADIR}/sakshi")
if(LayerShellQt_FOUND)
  target_link_libraries(sakshi PRIVATE LayerShellQt::Interface)
  target_compile_definitions(sakshi PRIVATE SAKSHI_HAVE_LAYERSHELL=1)
  message(STATUS "LayerShellQt ${LayerShellQt_VERSION}: wlr-layer-shell overlay enabled")
else()
  message(WARNING "LayerShellQt not found: only the X11/XWayland fallback window will be built")
endif()
target_compile_options(sakshi PRIVATE -Wall -Wextra)

# ---- sakshictl: tiny CLI client (QtCore + QtNetwork only, so it starts fast) ----
add_executable(sakshictl ctl/sakshictl.cpp src/JsonEdit.cpp)
target_include_directories(sakshictl PRIVATE src)
target_link_libraries(sakshictl PRIVATE Qt6::Core Qt6::Network)
target_compile_options(sakshictl PRIVATE -Wall -Wextra)

# ---- install (e.g. cmake --install build --prefix ~/.local) ----
install(TARGETS sakshi sakshictl RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY dialogue_packs DESTINATION ${CMAKE_INSTALL_DATADIR}/sakshi
        PATTERN "*.md" EXCLUDE)
install(DIRECTORY assets DESTINATION ${CMAKE_INSTALL_DATADIR}/sakshi)
configure_file(packaging/sakshi.service.in ${CMAKE_CURRENT_BINARY_DIR}/sakshi.service @ONLY)
# share/systemd/user is searched for both /usr and ~/.local prefixes ($XDG_DATA_HOME/systemd/user)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/sakshi.service DESTINATION ${CMAKE_INSTALL_DATADIR}/systemd/user)

# ---- unit tests (ctest --test-dir build) ----
option(SAKSHI_BUILD_TESTS "Build unit tests" ON)
if(SAKSHI_BUILD_TESTS)
  find_package(Qt6 QUIET COMPONENTS Test)
  if(Qt6Test_FOUND)
    enable_testing()
    add_executable(sakshi_tests tests/test_core.cpp src/Config.cpp src/JsonEdit.cpp src/DialogueStore.cpp src/HyprEvents.cpp src/Hyprland.cpp)
    target_include_directories(sakshi_tests PRIVATE src)
    target_link_libraries(sakshi_tests PRIVATE Qt6::Core Qt6::Gui Qt6::Network Qt6::Test)
    target_compile_definitions(sakshi_tests PRIVATE
      SAKSHI_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
      SAKSHI_INSTALL_DATADIR="${CMAKE_INSTALL_FULL_DATADIR}/sakshi"
      SAKSHI_BINARY="$<TARGET_FILE:sakshi>"
      SAKSHICTL_BINARY="$<TARGET_FILE:sakshictl>")
    add_dependencies(sakshi_tests sakshi sakshictl) # some tests run the real binaries
    add_test(NAME sakshi_tests COMMAND sakshi_tests)

    # Rendering: sprites must be drawn nearest-neighbour at an integer scale.
    add_executable(sakshi_render_tests tests/test_render.cpp
      src/CharacterWidget.cpp src/Placeholder.cpp src/SpeechBubble.cpp src/DialogueStore.cpp
      src/OverlayWindow.cpp src/Config.cpp src/JsonEdit.cpp)
    target_include_directories(sakshi_render_tests PRIVATE src)
    target_link_libraries(sakshi_render_tests PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Test)
    target_compile_options(sakshi_render_tests PRIVATE -Wall -Wextra)
    add_test(NAME sakshi_render_tests COMMAND sakshi_render_tests -platform offscreen)
  endif()
endif()
