cmake_minimum_required(VERSION 3.20)

project(minecraft_cpp VERSION 0.1.0 LANGUAGES CXX)

option(MINECRAFT_ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)

set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)

add_library(minecraft_core
    src/login.cpp
    src/packet.cpp
    src/protocol.cpp
    src/server.cpp
    src/status.cpp
    src/tycoon.cpp
    src/tycoon_java.cpp
    src/world.cpp
)

target_include_directories(minecraft_core PUBLIC src)
target_compile_features(minecraft_core PUBLIC cxx_std_20)
target_link_libraries(minecraft_core PRIVATE Threads::Threads)

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(minecraft_core PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion)
endif()

if(MINECRAFT_ENABLE_SANITIZERS AND CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(minecraft_core PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(minecraft_core PUBLIC -fsanitize=address,undefined)
endif()

add_executable(minecraft_server src/main.cpp)
target_link_libraries(minecraft_server PRIVATE minecraft_core)
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(minecraft_server PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion)
endif()

include(CTest)
if(BUILD_TESTING)
    add_executable(protocol_tests tests/protocol_tests.cpp)
    target_link_libraries(protocol_tests PRIVATE minecraft_core)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
        target_compile_options(protocol_tests PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion)
    endif()
    add_test(NAME protocol_tests COMMAND protocol_tests)

    find_package(Python3 QUIET COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(NAME connection_tests
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/connection_tests.py"
                    "$<TARGET_FILE:minecraft_server>")
        set_tests_properties(connection_tests PROPERTIES TIMEOUT 30)
    endif()
endif()
