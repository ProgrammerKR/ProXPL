cmake_minimum_required(VERSION 3.15)

# ==============================================================================
# ProXPL Test Suite Configuration
# ==============================================================================

# --- C/C++ VM Unit Tests ---
set(VM_TEST_TARGETS)

macro(add_prox_c_test TARGET_NAME SOURCE_FILE)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${SOURCE_FILE}")
        add_executable(${TARGET_NAME} ${SOURCE_FILE})
        target_link_libraries(${TARGET_NAME} PRIVATE prox_core)
        target_include_directories(${TARGET_NAME} PRIVATE ${CMAKE_SOURCE_DIR}/include)
        add_test(NAME "Unit_${TARGET_NAME}" COMMAND ${TARGET_NAME})
        set_tests_properties("Unit_${TARGET_NAME}" PROPERTIES
            LABELS "unit;vm"
            TIMEOUT 15
        )
        list(APPEND VM_TEST_TARGETS ${TARGET_NAME})
    endif()
endmacro()

add_prox_c_test(bytecode_tests vm/bytecode_tests.c)
add_prox_c_test(test_opcode_roundtrip vm/test_opcode_roundtrip.c)
add_prox_c_test(test_opcode_values vm/test_opcode_values.c)
add_prox_c_test(verifier_test vm/verifier_test.c)
add_prox_c_test(vm_stack_test vm/vm_stack_test.c)
add_prox_c_test(gc_instance_test vm/gc_instance_test.c)
add_prox_c_test(print_value_test vm/print_value_test.c)
add_prox_c_test(type_checker_test vm/type_checker_test.c)
add_prox_c_test(ir_scope_test vm/ir_scope_test.c)

file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/run_empty_stdin.cmake"
"if(WIN32)
  set(_null_dev NUL)
else()
  set(_null_dev /dev/null)
endif()
execute_process(
  COMMAND \"\${PROXPL}\" \"\${TEST_FILE}\"
  INPUT_FILE \"\${_null_dev}\"
  RESULT_VARIABLE _rc
)
if(NOT _rc EQUAL 0)
  message(FATAL_ERROR \"Test exited with code \${_rc}\")
endif()
")

# --- Helper macro for registering .prox test suites ---
macro(add_prox_script_suite SUITE_NAME SUITE_DIR LABEL_NAME)
    file(GLOB_RECURSE SUITE_FILES "${CMAKE_CURRENT_SOURCE_DIR}/${SUITE_DIR}/*.prox")
    foreach(TEST_FILE ${SUITE_FILES})
        get_filename_component(TEST_NAME ${TEST_FILE} NAME_WE)

        # ffi_test.prox is platform-branched and resolves externs at
        # runtime; it needs a libffi-enabled binary (LIBFFI_FOUND is
        # set by the root CMakeLists.txt auto-detection).
        if(TEST_NAME STREQUAL "ffi_test" AND NOT LIBFFI_FOUND)
            continue()
        endif()

        # test_net_http.prox needs its loopback HTTP fixture
        # (tests/integration/http_echo_server.py) started and its
        # ephemeral port passed as argv[2]. tests/run_all_tests.sh
        # provisions that fixture; under plain CTest the test
        # could only SKIP-pass without testing anything, so it is
        # not registered here. The script exits nonzero when run
        # without a fixture port, so no other harness can
        # false-pass it either.
        if(TEST_NAME STREQUAL "test_net_http")
            continue()
        endif()

        set(TEST_IDENTIFIER "${SUITE_NAME}_${TEST_NAME}")
        if(TEST_NAME STREQUAL "repro_input" OR TEST_NAME STREQUAL "repro_import")
            add_test(NAME "${TEST_IDENTIFIER}"
                     COMMAND "${CMAKE_COMMAND}"
                             "-DPROXPL=$<TARGET_FILE:proxpl>"
                             "-DTEST_FILE=${TEST_FILE}"
                             -P "${CMAKE_CURRENT_BINARY_DIR}/run_empty_stdin.cmake")
        else()
            add_test(NAME "${TEST_IDENTIFIER}"
                     COMMAND $<TARGET_FILE:proxpl> "${TEST_FILE}")
        endif()
        set_tests_properties("${TEST_IDENTIFIER}" PROPERTIES
            LABELS "${LABEL_NAME};script"
            TIMEOUT 10
            WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
            ENVIRONMENT "PATH=$<TARGET_FILE_DIR:proxpl>;$ENV{PATH}"
        )
    endforeach()
endmacro()

# --- 1. Language Core Tests ---
add_prox_script_suite("Lang" "language" "language")

# --- 2. Integration & Standard Library Tests ---
add_prox_script_suite("Integ" "integration" "integration")

# --- 3. Intent-Oriented, Context-Aware & ASR Tests (IOP) ---
add_prox_script_suite("IOP" "iop" "iop")

# --- 4. Miscellaneous Feature Tests ---
add_prox_script_suite("Misc" "misc" "misc")

# --- 5. Regression Reproduction Tests ---
add_prox_script_suite("Repro" "repro" "repro")

# --- 6. Root-Level Script Tests ---
file(GLOB ROOT_PROX_TESTS "${CMAKE_CURRENT_SOURCE_DIR}/*.prox")
foreach(TEST_FILE ${ROOT_PROX_TESTS})
    get_filename_component(TEST_NAME ${TEST_FILE} NAME_WE)
    set(TEST_IDENTIFIER "Root_${TEST_NAME}")
    add_test(NAME "${TEST_IDENTIFIER}"
             COMMAND $<TARGET_FILE:proxpl> "${TEST_FILE}")
    set_tests_properties("${TEST_IDENTIFIER}" PROPERTIES
        LABELS "root;script"
        TIMEOUT 10
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        ENVIRONMENT "PATH=$<TARGET_FILE_DIR:proxpl>;$ENV{PATH}"
    )
endforeach()
