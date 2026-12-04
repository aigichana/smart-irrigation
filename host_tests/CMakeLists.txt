# Host (PC) unit tests for the hardware-independent code.
# Run: scripts/run_host_tests.ps1   (or see README.md)
cmake_minimum_required(VERSION 3.16)
project(smart_irrigation_host_tests C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

include(FetchContent)
FetchContent_Declare(unity
    GIT_REPOSITORY https://github.com/ThrowTheSwitch/Unity.git
    GIT_TAG        v2.6.0
    GIT_SHALLOW    TRUE)
FetchContent_MakeAvailable(unity)

enable_testing()

set(COMPONENTS ${CMAKE_CURRENT_SOURCE_DIR}/../components)
set(STRICT_WARNINGS -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wno-sign-conversion -Werror)

# --- code under test (strict warnings) ---
add_library(sms_cmd STATIC ${COMPONENTS}/sms_cmd/src/sms_cmd.c)
target_include_directories(sms_cmd PUBLIC ${COMPONENTS}/sms_cmd/include)

add_library(gsm_core STATIC
    ${COMPONENTS}/gsm_modem/src/at_parser.c
    ${COMPONENTS}/gsm_modem/src/gsm_modem.c)
target_include_directories(gsm_core PUBLIC ${COMPONENTS}/gsm_modem/include)

add_library(irrigation_logic STATIC
    ${COMPONENTS}/irrigation_logic/src/irrigation.c
    ${COMPONENTS}/irrigation_logic/src/irr_commands.c)
target_include_directories(irrigation_logic PUBLIC ${COMPONENTS}/irrigation_logic/include)
target_link_libraries(irrigation_logic PUBLIC sms_cmd)

foreach(lib sms_cmd gsm_core irrigation_logic)
    target_compile_options(${lib} PRIVATE ${STRICT_WARNINGS})
endforeach()

add_library(mock_port STATIC mocks/mock_port.c)
target_include_directories(mock_port PUBLIC mocks)
target_link_libraries(mock_port PUBLIC gsm_core)

# --- test executables ---
function(add_unit_test name)
    add_executable(${name} ${name}.c)
    target_link_libraries(${name} PRIVATE unity ${ARGN})
    target_compile_options(${name} PRIVATE -Wall -Wextra)
    add_test(NAME ${name} COMMAND ${name})
endfunction()

add_unit_test(test_sms_cmd sms_cmd)
add_unit_test(test_at_parser gsm_core)
add_unit_test(test_gsm_modem gsm_core mock_port)
add_unit_test(test_irrigation irrigation_logic)
add_unit_test(test_irr_commands irrigation_logic)
