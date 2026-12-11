# CTest driver for the libffi testsuite, following the DejaGnu drivers (lib/libffi.exp and the per-directory *.exp
# files): the same directories, feature tests, compiler options and ABI variants. Every test program checks its own
# results and exits non-zero (or aborts) on failure, so CTest judges them by exit status.

include(CheckCSourceCompiles)

set(_ffi_test_includes
    "${PROJECT_BINARY_DIR}/include"
    "${PROJECT_BINARY_DIR}"
    "${PROJECT_SOURCE_DIR}/include")

# libffi_feature_test: true when the preprocessor condition holds with ffi.h included.
function(_ffi_feature_test variable condition)
    set(CMAKE_REQUIRED_INCLUDES ${_ffi_test_includes})
    set(CMAKE_REQUIRED_DEFINITIONS -DFFI_STATIC_BUILD)
    set(CMAKE_REQUIRED_QUIET TRUE)
    check_c_source_compiles("#include <ffi.h>\n${condition}\nint main(void) { return 0; }\n#else\n#error\n#endif\n"
                            ${variable})
endfunction()

_ffi_feature_test(FFI_TEST_CLOSURES "#if FFI_CLOSURES")
_ffi_feature_test(FFI_TEST_GO_CLOSURES "#ifdef FFI_GO_CLOSURES")
_ffi_feature_test(FFI_TEST_COMPLEX "#ifdef FFI_TARGET_HAS_COMPLEX_TYPE")
_ffi_feature_test(FFI_TEST_VECTOR "#ifdef FFI_TARGET_HAS_VECTOR_TYPE")
set(CMAKE_REQUIRED_QUIET TRUE)
check_c_source_compiles("typedef float probe_v4 __attribute__ ((vector_size (16)));
probe_v4 probe_var;
int main(void) { return 0; }" FFI_TEST_VECTOR_SYNTAX)
unset(CMAKE_REQUIRED_QUIET)

include(CheckLanguage)
check_language(CXX)
if(CMAKE_CXX_COMPILER)
    enable_language(CXX)
endif()

# Per-vendor options from run-many-tests and the MSVC warning suppressions from the *.exp files.
set(_ffi_test_options "")
if(MSVC)
    # The drivers pass -EHsc, but unwindtest_ffi_call.cc throws through the extern "C" ffi_call, which /EHsc lets the
    # optimizer assume cannot happen; /EHc- keeps the handler. The drivers only get away with -EHsc because they build
    # MSVC tests without optimization.
    set(_ffi_test_options /wd4005 /wd4244 /wd4305 /wd4477 /wd4312 /wd4311 "$<$<COMPILE_LANGUAGE:CXX>:/EHs;/EHc->")
elseif(CMAKE_C_COMPILER_ID STREQUAL "GNU")
    set(_ffi_test_options -W -Wall -Wno-psabi -fno-diagnostics-color)
elseif(CMAKE_C_COMPILER_ID MATCHES "Clang")
    set(_ffi_test_options -W -Wall)
endif()

# The ABI variants run-many-tests adds for tests that use ABI_NUM, with GCC only.
set(_ffi_test_abis "")
if(CMAKE_C_COMPILER_ID STREQUAL "GNU" AND FFI_TARGET MATCHES "^X86")
    _ffi_feature_test(FFI_TEST_I386 "#ifdef __i386__")
    _ffi_feature_test(FFI_TEST_X86_64_LP64 "#if !defined __ILP32__ && !defined __i386__")
    if(FFI_TEST_I386)
        set(_ffi_test_abis stdcall thiscall fastcall)
    elseif(FFI_TEST_X86_64_LP64)
        set(_ffi_test_abis msabi)
    endif()
endif()
set(_ffi_abi_stdcall ABI_NUM=FFI_STDCALL ABI_ATTR=__STDCALL__)
set(_ffi_abi_thiscall ABI_NUM=FFI_THISCALL ABI_ATTR=__THISCALL__)
set(_ffi_abi_fastcall ABI_NUM=FFI_FASTCALL ABI_ATTR=__FASTCALL__)
set(_ffi_abi_msabi ABI_NUM=FFI_GNUW64 ABI_ATTR=__MSABI__)

find_package(Threads)

# ffi_add_test(<source> [VARIANT <suffix>] [DEFINITIONS <definition>...] [OPTIONS <option>...] [LIBRARIES <library>...])
# Builds one test executable and registers it, plus one variant per ABI when the source uses ABI_NUM.
function(ffi_add_test source)
    cmake_parse_arguments(PARSE_ARGV 1 test "" "VARIANT" "DEFINITIONS;OPTIONS;LIBRARIES")
    cmake_path(GET source PARENT_PATH directory)
    cmake_path(GET directory FILENAME suite)
    cmake_path(GET source FILENAME file)
    set(abis "")
    file(STRINGS "${source}" uses_abi REGEX "ABI_NUM")
    if(uses_abi)
        set(abis ${_ffi_test_abis})
    endif()
    foreach(abi IN ITEMS "" ${abis})
        set(name "${suite}/${file}")
        if(test_VARIANT)
            string(APPEND name " ${test_VARIANT}")
        endif()
        set(definitions ${test_DEFINITIONS})
        if(abi)
            string(APPEND name " ${abi}")
            list(APPEND definitions ${_ffi_abi_${abi}})
        endif()
        string(MAKE_C_IDENTIFIER "ffi_test_${name}" executable)
        add_executable(${executable} "${source}")
        target_include_directories(${executable} PRIVATE "${directory}" ${_ffi_test_includes})
        target_compile_definitions(${executable} PRIVATE ${definitions})
        target_compile_options(${executable} PRIVATE ${_ffi_test_options} ${test_OPTIONS})
        target_link_libraries(${executable} PRIVATE libffi::libffi ${test_LIBRARIES})
        add_test(NAME "${name}" COMMAND ${executable})
        if(WIN32 AND BUILD_SHARED_LIBS)
            set_tests_properties("${name}" PROPERTIES
                ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:libffi::libffi>")
        endif()
    endforeach()
endfunction()

# The C++ sources need a C++ compiler; or1k is excluded by call.exp and closure.exp.
set(_ffi_test_cxx FALSE)
if(CMAKE_CXX_COMPILER AND NOT FFI_TARGET STREQUAL "OR1K")
    set(_ffi_test_cxx TRUE)
endif()

macro(_ffi_add_suite suite)
    file(GLOB _ffi_suite_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/${suite}/*.c")
    if(_ffi_test_cxx)
        file(GLOB _ffi_suite_cxx_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/${suite}/*.cc")
        list(APPEND _ffi_suite_sources ${_ffi_suite_cxx_sources})
    endif()
    list(SORT _ffi_suite_sources)
    foreach(_ffi_source IN LISTS _ffi_suite_sources)
        ffi_add_test("${_ffi_source}" ${ARGN})
    endforeach()
endmacro()

_ffi_add_suite(libffi.call)
if(FFI_TEST_CLOSURES)
    _ffi_add_suite(libffi.closures)
endif()
if(FFI_TEST_COMPLEX)
    _ffi_add_suite(libffi.complex)
endif()
if(FFI_TEST_GO_CLOSURES)
    _ffi_add_suite(libffi.go)
endif()
if(FFI_TEST_VECTOR AND FFI_TEST_VECTOR_SYNTAX)
    _ffi_add_suite(libffi.vector)
endif()
if(NOT MSVC AND NOT FFI_TARGET MATCHES "^wasm" AND Threads_FOUND)
    file(GLOB _ffi_thread_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/libffi.threads/*.c")
    foreach(_ffi_source IN LISTS _ffi_thread_sources)
        ffi_add_test("${_ffi_source}" LIBRARIES Threads::Threads)
    endforeach()
endif()

# Bruno Haible's generated call and callback tests, one build per DGTEST case.
if(MSVC)
    set(_ffi_bhaible_options /wd4996 /wd4116 /wd4101 /wd4244)
elseif(CMAKE_C_COMPILER_ID STREQUAL "GNU")
    set(_ffi_bhaible_options -Wno-unused-variable -Wno-unused-parameter -Wno-unused-but-set-variable -Wno-uninitialized)
else()
    set(_ffi_bhaible_options -Wno-unused-variable -Wno-unused-parameter -Wno-uninitialized)
endif()
foreach(_ffi_case RANGE 1 81)
    ffi_add_test("${CMAKE_CURRENT_SOURCE_DIR}/libffi.bhaible/test-call.c" VARIANT "DGTEST=${_ffi_case}"
                 DEFINITIONS DGTEST=${_ffi_case} OPTIONS ${_ffi_bhaible_options})
endforeach()
if(FFI_TEST_CLOSURES)
    foreach(_ffi_case RANGE 1 80)
        ffi_add_test("${CMAKE_CURRENT_SOURCE_DIR}/libffi.bhaible/test-callback.c" VARIANT "DGTEST=${_ffi_case}"
                     DEFINITIONS DGTEST=${_ffi_case} OPTIONS ${_ffi_bhaible_options})
    endforeach()
endif()

# GCC before 9.3 miscompiles a few MS-ABI bhaible cases (the "xfail gccbug" annotation).
if(CMAKE_C_COMPILER_ID STREQUAL "GNU" AND CMAKE_C_COMPILER_VERSION VERSION_LESS 9.3 AND "msabi" IN_LIST _ffi_test_abis)
    set_tests_properties("libffi.bhaible/test-call.c DGTEST=57 msabi"
                         "libffi.bhaible/test-callback.c DGTEST=54 msabi"
                         "libffi.bhaible/test-call.c DGTEST=55 msabi" "libffi.bhaible/test-call.c DGTEST=56 msabi"
                         "libffi.bhaible/test-callback.c DGTEST=55 msabi" "libffi.bhaible/test-callback.c DGTEST=56 msabi"
                         PROPERTIES WILL_FAIL TRUE)
endif()
