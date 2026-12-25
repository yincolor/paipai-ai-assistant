cmake_minimum_required(VERSION 3.16)
project(paipai-ai-assistant VERSION 2.3.2 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

option(ADA_ASAN "Build with AddressSanitizer/UBSan" OFF)
if(ADA_ASAN)
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
endif()

find_package(Qt6 6.4 REQUIRED COMPONENTS Widgets Svg Network)

add_library(ada_core STATIC
    third_party/md4c/md4c.c
    third_party/md4c/entity.c
    third_party/simdjson/simdjson.cpp
    src/core/util.h
    src/core/app_log.h src/core/app_log.cpp
    src/core/config.h src/core/config.cpp
    src/core/i18n.h src/core/i18n.cpp
    src/core/attachments.h src/core/attachments.cpp
    src/core/markdown.h src/core/markdown.cpp
    src/core/pi_rpc.h src/core/pi_rpc.cpp
    src/core/pi_locator.h src/core/pi_locator.cpp
    src/core/pi_runtime.h src/core/pi_runtime.cpp
    src/core/session_state.h src/core/session_state.cpp
    src/core/session_store.h src/core/session_store.cpp
    src/core/session_history.h src/core/session_history.cpp
    src/core/chat_model.h src/core/chat_model.cpp
    src/core/single_instance.h src/core/single_instance.cpp
)
target_include_directories(ada_core PUBLIC src third_party/md4c)
target_include_directories(ada_core PRIVATE third_party/simdjson)
target_compile_options(ada_core PRIVATE -w)
target_compile_options(ada_core PRIVATE $<$<COMPILE_LANGUAGE:C>:-std=c11>)
target_link_libraries(ada_core PUBLIC Qt6::Core Qt6::Gui Qt6::Network)

add_executable(paipai-ai-assistant
    assets/app_icon.qrc
    assets/icons/icons.qrc
    src/main.cpp
    src/ui/message_bubble.h src/ui/message_bubble.cpp
    src/ui/virtual_chat_view.h src/ui/virtual_chat_view.cpp
    src/ui/chat_tab.h src/ui/chat_tab.cpp
    src/ui/main_window.h src/ui/main_window.cpp
    src/ui/settings_dialog.h src/ui/settings_dialog.cpp
    src/ui/branch_dialog.h src/ui/branch_dialog.cpp
    src/ui/plugin_dialog.h src/ui/plugin_dialog.cpp
    src/ui/clipboard_history.h src/ui/clipboard_history.cpp
    src/ui/theme.h src/ui/theme.cpp
    src/ui/toast.h src/ui/toast.cpp
    src/ui/pi_setup_dialog.h src/ui/pi_setup_dialog.cpp
)
target_link_libraries(paipai-ai-assistant PRIVATE ada_core Qt6::Widgets Qt6::Svg)
target_compile_definitions(paipai-ai-assistant PRIVATE APP_VERSION="${PROJECT_VERSION}")

enable_testing()
add_executable(test_core tests/test_core.cpp)
target_link_libraries(test_core PRIVATE ada_core Qt6::Core Qt6::Gui)
add_test(NAME test_core COMMAND test_core)
set_tests_properties(test_core PROPERTIES ENVIRONMENT "ADA_LOG_FILE=${CMAKE_CURRENT_BINARY_DIR}/test_app.log")
add_executable(test_chat tests/test_chat.cpp
    assets/app_icon.qrc
    assets/icons/icons.qrc
    src/ui/message_bubble.h src/ui/message_bubble.cpp
    src/ui/virtual_chat_view.h src/ui/virtual_chat_view.cpp
    src/ui/chat_tab.h src/ui/chat_tab.cpp
    src/ui/main_window.h src/ui/main_window.cpp
    src/ui/settings_dialog.h src/ui/settings_dialog.cpp
    src/ui/branch_dialog.h src/ui/branch_dialog.cpp
    src/ui/plugin_dialog.h src/ui/plugin_dialog.cpp
    src/ui/clipboard_history.h src/ui/clipboard_history.cpp
    src/ui/theme.h src/ui/theme.cpp
    src/ui/toast.h src/ui/toast.cpp
)
target_link_libraries(test_chat PRIVATE ada_core Qt6::Widgets Qt6::Svg)
target_compile_definitions(test_chat PRIVATE FAKE_PI_SCRIPT="${CMAKE_CURRENT_SOURCE_DIR}/tests/fake_pi.py" APP_VERSION="${PROJECT_VERSION}")
add_test(NAME test_chat COMMAND test_chat)
set_tests_properties(test_chat PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;ADA_LOG_FILE=${CMAKE_CURRENT_BINARY_DIR}/test_app.log")

add_executable(test_ui tests/test_ui.cpp
    assets/icons/icons.qrc
    src/ui/message_bubble.h src/ui/message_bubble.cpp
    src/ui/virtual_chat_view.h src/ui/virtual_chat_view.cpp
    src/ui/theme.h src/ui/theme.cpp
    src/ui/toast.h src/ui/toast.cpp
    src/ui/pi_setup_dialog.h src/ui/pi_setup_dialog.cpp)
target_link_libraries(test_ui PRIVATE ada_core Qt6::Widgets Qt6::Svg)
add_test(NAME test_ui COMMAND test_ui)
set_tests_properties(test_ui PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;ADA_LOG_FILE=${CMAKE_CURRENT_BINARY_DIR}/test_app.log")
