cmake_minimum_required(VERSION 3.20)
project(AIOS LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_compile_definitions(UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
add_compile_options(/W4 /utf-8)
include_directories(src)

# One library per module, so each member builds and tests their own part.
# New .cpp files are picked up automatically when CMake runs again.
foreach(module common ipc process monitor)
  file(GLOB sources CONFIGURE_DEPENDS src/${module}/*.cpp)
  add_library(aios_${module} STATIC ${sources})
endforeach()
target_link_libraries(aios_common PUBLIC advapi32)
target_link_libraries(aios_ipc PUBLIC aios_common)
target_link_libraries(aios_process PUBLIC aios_common)
target_link_libraries(aios_monitor PUBLIC aios_common psapi)

# The parser is a library too, so tests can use it without the client's main().
file(GLOB client_sources CONFIGURE_DEPENDS src/client/*.cpp)
list(FILTER client_sources EXCLUDE REGEX "/main\\.cpp$")
add_library(aios_parser STATIC ${client_sources})
target_link_libraries(aios_parser PUBLIC aios_common)

add_executable(aios src/client/main.cpp)
target_link_libraries(aios PRIVATE aios_parser aios_ipc aios_monitor)

# The window: one more client. Direct2D and DirectWrite are part of Windows.
file(GLOB gui_sources CONFIGURE_DEPENDS src/gui/*.cpp)
list(FILTER gui_sources EXCLUDE REGEX "/main\\.cpp$")
add_library(aios_gui STATIC ${gui_sources})
target_link_libraries(aios_gui PUBLIC aios_parser d2d1 dwrite)
add_executable(aios-ui WIN32 src/gui/main.cpp)
target_link_libraries(aios-ui PRIVATE aios_gui aios_ipc aios_monitor dwmapi)
add_dependencies(aios-ui aiosd)

file(GLOB worker_sources CONFIGURE_DEPENDS src/worker/*.cpp)
add_executable(aiosd ${worker_sources})
target_link_libraries(aiosd PRIVATE aios_ipc aios_process aios_monitor)

# Runs modules directly, without the named pipe. For development only.
add_executable(aios_dev tools/aios_dev.cpp)
target_link_libraries(aios_dev PRIVATE aios_process aios_monitor)

enable_testing()
# A harmless process for tests to start, suspend and kill.
add_executable(test_child tests/test_child.cpp)

function(aios_test name)
  add_executable(${name} tests/${name}.cpp)
  target_link_libraries(${name} PRIVATE ${ARGN})
  target_compile_definitions(${name} PRIVATE TEST_CHILD="$<TARGET_FILE:test_child>")
  add_dependencies(${name} test_child)
  add_test(NAME ${name} COMMAND ${name})
  set_tests_properties(${name} PROPERTIES TIMEOUT 60)
endfunction()

aios_test(common_test aios_common)
aios_test(logger_test aios_common)
aios_test(trace_test aios_common)
aios_test(message_test aios_ipc)
aios_test(ipc_test aios_ipc)
aios_test(process_test aios_process)
aios_test(monitor_test aios_monitor)
aios_test(parser_test aios_parser)
aios_test(dashboard_test aios_parser)
aios_test(gui_test aios_gui windowscodecs ole32)
aios_test(worker_test aios_ipc)
add_dependencies(worker_test aiosd)
