cmake_minimum_required(VERSION 3.20)
project(gateway_demo LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
option(NCU_SANITIZE "Run with AddressSanitizer and UndefinedBehaviorSanitizer" OFF)

find_package(Threads REQUIRED)
find_package(ZLIB REQUIRED)
find_package(OpenSSL REQUIRED)
find_package(CURL 7.85 REQUIRED)
find_library(MOSQUITTO_LIBRARY NAMES mosquitto REQUIRED)
find_library(SYSTEMD_LIBRARY NAMES systemd libsystemd.so.0 REQUIRED)
find_library(SODIUM_LIBRARY NAMES sodium libsodium.so.23 REQUIRED)
add_library(ncu_options INTERFACE)
target_include_directories(ncu_options INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/Project")
target_compile_options(ncu_options INTERFACE
    -Wall -Wextra -Wpedantic -Werror -Wshadow -Wconversion -Wformat=2)
if(NCU_SANITIZE)
    target_compile_options(ncu_options INTERFACE
        -O1 -g -fno-omit-frame-pointer -fno-pie -fsanitize=address,undefined)
    target_link_options(ncu_options INTERFACE -no-pie -fsanitize=address,undefined)
endif()

add_subdirectory(Project)
add_executable(tbox main.cpp)
target_link_libraries(tbox PRIVATE ncu_system)
add_custom_target(gateway_link ALL
    COMMAND "${CMAKE_COMMAND}" -E create_symlink "$<TARGET_FILE_NAME:tbox>" gateway
    DEPENDS tbox VERBATIM)

include(CTest)
if(BUILD_TESTING)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_executable(test_signals tests/unit/test_signals.cpp)
    target_link_libraries(test_signals PRIVATE ncu_bsw)
    target_compile_options(test_signals PRIVATE -UNDEBUG)
    add_test(NAME signals COMMAND test_signals)
    add_executable(test_queue tests/unit/test_queue.cpp)
    target_link_libraries(test_queue PRIVATE ncu_options Threads::Threads)
    target_compile_options(test_queue PRIVATE -UNDEBUG)
    add_test(NAME queue COMMAND test_queue)
    add_test(NAME layers COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/architecture/check_layers.py")
    foreach(suite IN ITEMS replay native cloud commands ethernet product)
        add_test(NAME ${suite} COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/integration/test_${suite}.py" "$<TARGET_FILE:tbox>")
        set_tests_properties(${suite} PROPERTIES TIMEOUT 90)
    endforeach()
endif()
