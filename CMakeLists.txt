cmake_minimum_required(VERSION 3.16)
project(cpp-sh
    VERSION 1.0.0
    DESCRIPTION "Modern C++20 Custom Unix Shell for Linux"
    LANGUAGES CXX
)

if(NOT UNIX)
    message(FATAL_ERROR "cpp-sh targets POSIX/Linux systems.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Export compile_commands.json for IDEs and static analysis tools
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(CPPSH_ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)

add_library(cppsh_core STATIC
    src/unique_fd.cpp
    src/parser.cpp
    src/line_editor.cpp
    src/signal_handler.cpp
    src/job_manager.cpp
    src/executor.cpp
    src/shell.cpp
)

target_include_directories(cppsh_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_compile_options(cppsh_core
    PUBLIC
        -Wall
        -Wextra
        -Wpedantic
        -Wshadow
        -Wconversion
        -Wsign-conversion
)

if(CPPSH_ENABLE_SANITIZERS)
    target_compile_options(cppsh_core PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(cppsh_core PUBLIC -fsanitize=address,undefined)
endif()

add_executable(cpp-sh
    src/main.cpp
)

target_link_libraries(cpp-sh
    PRIVATE
        cppsh_core
)

enable_testing()
add_test(
    NAME integration_tests
    COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/tests/integration_test.sh $<TARGET_FILE:cpp-sh>
)
add_test(
    NAME pty_job_control_tests
    COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tests/pty_test.py $<TARGET_FILE:cpp-sh>
)

install(TARGETS cpp-sh RUNTIME DESTINATION bin)
