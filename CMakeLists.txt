cmake_minimum_required(VERSION 3.16)
project(paipai-ai-assistant VERSION 1.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)

option(ADA_ASAN "Enable AddressSanitizer + UndefinedBehaviorSanitizer" OFF)
option(ADA_TSAN "Enable ThreadSanitizer" OFF)
option(ADA_BUILD_TESTS "Build unit/integration tests (ctest targets)" OFF)

find_package(PkgConfig REQUIRED)
pkg_check_modules(GLIB REQUIRED IMPORTED_TARGET glib-2.0)
pkg_check_modules(JSONGLIB REQUIRED IMPORTED_TARGET json-glib-1.0)
pkg_check_modules(GTK4 REQUIRED IMPORTED_TARGET gtk4)
find_program(GLIB_COMPILE_RESOURCES glib-compile-resources REQUIRED)

add_compile_options(-Wall -Wextra -Wpedantic -Wshadow -Wpointer-arith
                    -Wstrict-prototypes -Wmissing-prototypes)
if(ADA_ASAN)
  add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer -g)
  add_link_options(-fsanitize=address,undefined)
endif()
if(ADA_TSAN)
  add_compile_options(-fsanitize=thread -fno-omit-frame-pointer -g)
  add_link_options(-fsanitize=thread)
endif()

add_library(ada_cjson STATIC
  third_party/cJSON/cJSON.c
)
target_include_directories(ada_cjson PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/third_party/cJSON)
target_compile_options(ada_cjson PRIVATE -w)

add_library(ada_md4c STATIC
  third_party/md4c/md4c.c
  third_party/md4c/entity.c
)
target_include_directories(ada_md4c PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/third_party/md4c)
target_compile_options(ada_md4c PRIVATE -w)

add_library(pi_core STATIC
  src/pi_core/framing.c
  src/pi_core/json_util.c
  src/pi_core/protocol.c
  src/pi_core/process.c
  src/pi_core/session_state.c
  src/pi_core/client.c
)
target_include_directories(pi_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(pi_core PUBLIC PkgConfig::JSONGLIB)

if(ADA_BUILD_TESTS)
  find_package(Python3 COMPONENTS Interpreter REQUIRED)
  enable_testing()

function(ada_add_test name)
  add_executable(${name} tests/${name}.c)
  target_link_libraries(${name} PRIVATE pi_core)
  target_compile_definitions(${name} PRIVATE
    FAKE_PI_SCRIPT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fake_pi.py"
    PYTHON3="${Python3_EXECUTABLE}")
  add_test(NAME ${name} COMMAND ${name})
endfunction()

ada_add_test(test_framing)
ada_add_test(test_protocol)
ada_add_test(test_session_state)
ada_add_test(test_client)

add_executable(test_config tests/test_config.c src/config.c)
target_include_directories(test_config PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(test_config PRIVATE pi_core)
add_test(NAME test_config COMMAND test_config)

add_executable(test_session_store tests/test_session_store.c src/session_store.c src/i18n.c)
target_include_directories(test_session_store PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(test_session_store PRIVATE pi_core ada_cjson)
add_test(NAME test_session_store COMMAND test_session_store)

add_executable(test_session_history tests/test_session_history.c src/session_history.c src/i18n.c)
target_include_directories(test_session_history PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(test_session_history PRIVATE pi_core ada_cjson)
add_test(NAME test_session_history COMMAND test_session_history)

add_executable(test_attachments tests/test_attachments.c src/attachments.c src/i18n.c)
target_include_directories(test_attachments PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(test_attachments PRIVATE pi_core)
add_test(NAME test_attachments COMMAND test_attachments)

add_executable(test_i18n tests/test_i18n.c src/i18n.c)
target_include_directories(test_i18n PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(test_i18n PRIVATE pi_core)
add_test(NAME test_i18n COMMAND test_i18n)

add_executable(test_pi_cli tests/test_pi_cli.c src/pi_cli.c src/i18n.c)
target_include_directories(test_pi_cli PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(test_pi_cli PRIVATE pi_core)
add_test(NAME test_pi_cli COMMAND test_pi_cli)

add_executable(test_markdown tests/test_markdown.c src/markdown.c)
target_include_directories(test_markdown PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(test_markdown PRIVATE ada_md4c PkgConfig::GLIB)
add_test(NAME test_markdown COMMAND test_markdown)

ada_add_test(test_fuzz_smoke)

# Static i18n completeness check: every tr("...") literal must have a
# translation entry in src/i18n.c.
add_test(NAME check_i18n
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/check_i18n.py)
endif()

# Placeholder for the GTK UI target (added in Phase 2).
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/src/main.c)
  set(ADA_GENERATED_RESOURCES ${CMAKE_CURRENT_BINARY_DIR}/ada_resources.c)
  file(GLOB_RECURSE ADA_ICON_FILES
       ${CMAKE_CURRENT_SOURCE_DIR}/assets/icons/*.svg)
  add_custom_command(
    OUTPUT ${ADA_GENERATED_RESOURCES}
    COMMAND ${GLIB_COMPILE_RESOURCES}
            --sourcedir=${CMAKE_CURRENT_SOURCE_DIR}/assets
            --generate-source
            --target=${ADA_GENERATED_RESOURCES}
            ${CMAKE_CURRENT_SOURCE_DIR}/assets/ada.gresource.xml
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/assets/ada.gresource.xml
            ${ADA_ICON_FILES}
    COMMENT "Compiling icon resources")
  add_executable(paipai-ai-assistant
    src/main.c src/config.c src/session_store.c src/session_history.c
    src/attachments.c src/pi_cli.c src/i18n.c src/markdown.c
    src/ui/extension_ui.c src/ui/icons.c src/ui/markdown_view.c
    src/ui/bash_panel.c
    ${ADA_GENERATED_RESOURCES})
  target_link_libraries(paipai-ai-assistant PRIVATE pi_core ada_cjson ada_md4c PkgConfig::GTK4)
  target_include_directories(paipai-ai-assistant PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  set_source_files_properties(${ADA_GENERATED_RESOURCES} PROPERTIES
                              COMPILE_OPTIONS "-Wno-overlength-strings")
  install(TARGETS paipai-ai-assistant RUNTIME DESTINATION bin)
  install(FILES packaging/paipai-ai-assistant.desktop
          DESTINATION share/applications)
  install(FILES packaging/paipai-ai-assistant.png
          DESTINATION share/icons/hicolor/512x512/apps)
  install(FILES README.md LICENSE
          DESTINATION share/doc/paipai-ai-assistant)
  add_custom_target(packages
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/packaging/build-packages.sh
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMENT "Building .tar.gz, .deb and .rpm packages")
endif()
