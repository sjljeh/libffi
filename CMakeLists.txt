# CMake build for libffi, equivalent to the autotools build (configure.ac, configure.host, Makefile.am).
#
# Options mirror the configure switches:
#   FFI_DEBUG                  --enable-debug
#   FFI_STRUCTS                --disable-structs when OFF
#   FFI_RAW_API                --disable-raw-api when OFF
#   FFI_EXEC_STATIC_TRAMP      --disable-exec-static-tramp when OFF
#   FFI_PAX_EMUTRAMP           --enable-pax_emutramp=experimental
#   FFI_PURIFY_SAFETY          --enable-purify-safety
#   FFI_SYMVERS                --disable-symvers when OFF (GNU symbol versioning of the shared library)
# BUILD_SHARED_LIBS selects a shared or static library, as with any CMake project.
#
# The library is available as libffi::libffi, both from the build tree (add_subdirectory) and from the installed
# libffiConfig.cmake package; libffi.pc is installed for pkg-config users.

cmake_minimum_required(VERSION 3.27...4.3)

# The version has one source of truth: AC_INIT in configure.ac.
file(STRINGS "${CMAKE_CURRENT_LIST_DIR}/configure.ac" _ffi_ac_init REGEX "^AC_INIT\\(")
if(NOT _ffi_ac_init MATCHES "^AC_INIT\\(\\[libffi\\],[ ]*\\[([0-9]+\\.[0-9]+\\.[0-9]+)[^]]*\\],[ ]*\\[([^]]*)\\]")
    message(FATAL_ERROR "Could not read the libffi version from configure.ac")
endif()
set(_ffi_version "${CMAKE_MATCH_1}")
set(FFI_PACKAGE_BUGREPORT "${CMAKE_MATCH_2}")

project(libffi
    VERSION ${_ffi_version}
    DESCRIPTION "Library supporting Foreign Function Interfaces"
    HOMEPAGE_URL "https://sourceware.org/libffi/"
    LANGUAGES C)

include(CheckCCompilerFlag)
include(CheckCSourceCompiles)
include(CheckFunctionExists)
include(CheckIncludeFile)
include(CheckLinkerFlag)
include(CheckSymbolExists)
include(CheckTypeSize)
include(CMakeDependentOption)
include(CMakePackageConfigHelpers)
include(GNUInstallDirs)
include(cmake/FfiTarget.cmake)

option(FFI_DEBUG "Debugging mode" OFF)
option(FFI_STRUCTS "Support aggregate (struct) types" ON)
option(FFI_RAW_API "Provide the raw API" ON)
option(FFI_EXEC_STATIC_TRAMP "Use static exec trampolines where the platform supports them" ON)
option(FFI_PAX_EMUTRAMP "Enable PaX emulated trampolines (experimental)" OFF)
option(FFI_PURIFY_SAFETY "Purify-safe mode" OFF)
cmake_dependent_option(FFI_SYMVERS "Version the symbols of the shared library" ON "BUILD_SHARED_LIBS" OFF)
option(FFI_INSTALL "Install the headers, library, pkg-config file and CMake package" ${PROJECT_IS_TOP_LEVEL})

# The libtool interface version, current:revision:age.
file(STRINGS "${CMAKE_CURRENT_LIST_DIR}/libtool-version" _ffi_libtool_version REGEX "^[0-9]+:[0-9]+:[0-9]+$")
string(REPLACE ":" ";" _ffi_libtool_version "${_ffi_libtool_version}")
list(GET _ffi_libtool_version 0 _ffi_lt_current)
list(GET _ffi_libtool_version 1 _ffi_lt_revision)
list(GET _ffi_libtool_version 2 _ffi_lt_age)
math(EXPR _ffi_soversion "${_ffi_lt_current} - ${_ffi_lt_age}")

# FFI_VERSION_NUMBER encodes X.Y.Z as X*10000 + Y*100 + Z.
set(FFI_VERSION_STRING "${PROJECT_VERSION}")
math(EXPR FFI_VERSION_NUMBER "${PROJECT_VERSION_MAJOR} * 10000 + ${PROJECT_VERSION_MINOR} * 100 + ${PROJECT_VERSION_PATCH}")

# configure's "$GCC = yes": GCC and the compilers that present its command line.
set(_ffi_gnu_like FALSE)
if(CMAKE_C_COMPILER_ID MATCHES "^(GNU|Clang|AppleClang|IntelLLVM)$" AND NOT CMAKE_C_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
    set(_ffi_gnu_like TRUE)
endif()
# MSVC-style toolchains build the Intel- and armasm-syntax sources with MASM or armasm.
set(_ffi_msvc FALSE)
if(MSVC OR CMAKE_C_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
    set(_ffi_msvc TRUE)
endif()

# --- Types, headers and functions ----------------------------------------------------------------------------------

check_type_size(size_t SIZEOF_SIZE_T)
check_type_size(double SIZEOF_DOUBLE)
check_type_size("long double" SIZEOF_LONG_DOUBLE)
check_type_size(__int128_t INT128)

foreach(_ffi_header IN ITEMS alloca.h dlfcn.h inttypes.h stdint.h stdio.h stdlib.h strings.h string.h sys/memfd.h
                             sys/stat.h sys/types.h unistd.h)
    string(MAKE_C_IDENTIFIER "HAVE_${_ffi_header}" _ffi_variable)
    string(TOUPPER "${_ffi_variable}" _ffi_variable)
    check_include_file("${_ffi_header}" ${_ffi_variable})
endforeach()
check_function_exists(memcpy HAVE_MEMCPY)
check_function_exists(memfd_create HAVE_MEMFD_CREATE)
check_function_exists(mkostemp HAVE_MKOSTEMP)

if(CMAKE_C_BYTE_ORDER STREQUAL "BIG_ENDIAN")
    set(WORDS_BIGENDIAN 1)
endif()

# --- Target selection (configure.host) -------------------------------------------------------------------------------

ffi_select_target("${SIZEOF_SIZE_T}" ${_ffi_msvc})
set(TARGETDIR "${FFI_TARGETDIR}")
message(STATUS "libffi target: ${FFI_TARGET} (src/${TARGETDIR}: ${FFI_TARGET_SOURCES})")

# @HAVE_LONG_DOUBLE@ in ffi.h is an expression; the fficonfig.h defines are only set when configure computes them.
if(FFI_HAVE_LONG_DOUBLE)
    set(_ffi_have_long_double "${FFI_HAVE_LONG_DOUBLE}")
else()
    set(_ffi_have_long_double 0)
    if(SIZEOF_LONG_DOUBLE)
        if(FFI_HAVE_LONG_DOUBLE_VARIANT)
            set(HAVE_LONG_DOUBLE_VARIANT 1)
            set(_ffi_have_long_double 1)
        elseif(NOT SIZEOF_DOUBLE EQUAL SIZEOF_LONG_DOUBLE)
            set(HAVE_LONG_DOUBLE 1)
            set(_ffi_have_long_double 1)
        endif()
    endif()
endif()

# --- Assembler and toolchain features ------------------------------------------------------------------------------

check_c_source_compiles([[
#ifdef _MSC_VER
#error MSVC has no .cfi directives
#endif
int foo(void)
{
    __asm__(".cfi_remember_state");
    __asm__(".cfi_restore_state");
    return 0;
}
int main(void) { return foo(); }]] HAVE_AS_CFI_PSEUDO_OP)

if(FFI_TARGET STREQUAL "SPARC")
    set(CMAKE_REQUIRED_FLAGS -fpic)
    set(CMAKE_REQUIRED_LINK_OPTIONS -shared)
    check_c_source_compiles([[
__asm__(".text; foo: nop; .data; .align 4; .byte 0; .uaword %r_disp32(foo); .text");
int main(void) { return 0; }]] HAVE_AS_SPARC_UA_PCREL)
    unset(CMAKE_REQUIRED_FLAGS)
    unset(CMAKE_REQUIRED_LINK_OPTIONS)
    check_c_source_compiles([[int main(void) { __asm__(".register %g2, #scratch"); return 0; }]]
                            HAVE_AS_REGISTER_PSEUDO_OP)
elseif(FFI_TARGET MATCHES "^X86" AND NOT _ffi_msvc)
    check_c_source_compiles([[
__asm__(".text; foo: nop; .data; .long foo-.; .text");
int main(void) { return 0; }]] HAVE_AS_X86_PCREL)
elseif(FFI_TARGET STREQUAL "S390")
    # configure looks for brasl in the compiler's output, which it emits exactly when targeting z/Architecture.
    check_symbol_exists(__zarch__ "" HAVE_AS_S390_ZARCH)
endif()

check_c_source_compiles([[
#ifdef __clang__
# if __has_feature(ptrauth_calls)
#  define HAVE_ARM64E_PTRAUTH 1
# endif
#endif
#ifndef HAVE_ARM64E_PTRAUTH
# error Pointer authentication not supported
#endif
int main(void) { return 0; }]] FFI_COMPILER_PTRAUTH)
if(FFI_COMPILER_PTRAUTH)
    set(HAVE_ARM64E_PTRAUTH 1)
endif()

if(FFI_TARGET STREQUAL "X86_64" AND _ffi_gnu_like)
    # Both the assembler and the linker must accept an @unwind .eh_frame section.
    message(CHECK_START "Checking whether the toolchain supports the unwind section type")
    try_compile(HAVE_AS_X86_64_UNWIND_SECTION_TYPE
        SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/cmake/probes/x86_64_unwind_section.c"
        COMPILE_DEFINITIONS -Wa,--fatal-warnings)
    if(HAVE_AS_X86_64_UNWIND_SECTION_TYPE)
        message(CHECK_PASS "yes")
    else()
        message(CHECK_FAIL "no")
    endif()
endif()

# libtool's symbol-underscore test: compile a function and look at the name the object file gives it.
block(PROPAGATE SYMBOL_UNDERSCORE)
    set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
    set(probe "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/ffi_symbol_underscore${CMAKE_STATIC_LIBRARY_SUFFIX}")
    message(CHECK_START "Checking whether symbols are prefixed with an underscore")
    try_compile(built
        SOURCE_FROM_CONTENT symbol_underscore.c "int nm_test_func(void);\nint nm_test_func(void) { return 0; }\n"
        NO_CACHE
        COPY_FILE "${probe}")
    if(built)
        file(STRINGS "${probe}" symbols REGEX "nm_test_func$")
        list(FILTER symbols INCLUDE REGEX "(^|[^A-Za-z0-9_])_nm_test_func$")
        if(symbols)
            set(SYMBOL_UNDERSCORE 1)
        endif()
    endif()
    if(SYMBOL_UNDERSCORE)
        message(CHECK_PASS "yes")
    else()
        message(CHECK_FAIL "no")
    endif()
endblock()

if(_ffi_gnu_like)
    check_c_compiler_flag(-fno-lto FFI_HAVE_FNO_LTO)

    # .eh_frame is read-only unless the compiler emits it writable ("WA" in readelf's section flags).
    set(HAVE_RO_EH_FRAME 1)
    if(CMAKE_READELF)
        block(PROPAGATE HAVE_RO_EH_FRAME)
            set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
            set(probe "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/ffi_eh_frame${CMAKE_STATIC_LIBRARY_SUFFIX}")
            set(flags -fpic -fexceptions)
            if(FFI_HAVE_FNO_LTO)
                list(APPEND flags -fno-lto)
            endif()
            message(CHECK_START "Checking whether .eh_frame sections should be read-only")
            try_compile(built
                SOURCE_FROM_CONTENT eh_frame.c "extern void foo(void);\nvoid bar(void) { foo(); foo(); }\n"
                COMPILE_DEFINITIONS ${flags}
                NO_CACHE
                COPY_FILE "${probe}")
            if(built)
                execute_process(COMMAND "${CMAKE_READELF}" -WS "${probe}" OUTPUT_VARIABLE sections ERROR_QUIET)
                if(sections MATCHES "eh_frame [^\n]* WA")
                    unset(HAVE_RO_EH_FRAME)
                endif()
            endif()
            if(HAVE_RO_EH_FRAME)
                message(CHECK_PASS "yes")
            else()
                message(CHECK_FAIL "no")
            endif()
        endblock()
    endif()
    if(HAVE_RO_EH_FRAME)
        set(EH_FRAME_FLAGS "a")
    else()
        set(EH_FRAME_FLAGS "aw")
    endif()

    set(CMAKE_REQUIRED_FLAGS -Werror)
    check_c_source_compiles([[
int __attribute__ ((visibility ("hidden"))) foo(void) { return 1; }
int main(void) { return foo(); }]] HAVE_HIDDEN_VISIBILITY_ATTRIBUTE)
    unset(CMAKE_REQUIRED_FLAGS)
endif()

# GNU symbol versioning of the shared library (LIBFFI_ENABLE_SYMVERS).
set(LIBFFI_GNU_SYMBOL_VERSIONING FALSE)
if(FFI_SYMVERS AND BUILD_SHARED_LIBS AND _ffi_gnu_like AND NOT APPLE AND NOT WIN32)
    set(_ffi_probe_map "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/ffi_symvers_probe.map")
    file(WRITE "${_ffi_probe_map}" "PROBE_1.0 { global: *; };\n")
    check_linker_flag(C "LINKER:--version-script=${_ffi_probe_map}" FFI_LINKER_VERSION_SCRIPT)
    if(FFI_LINKER_VERSION_SCRIPT)
        set(LIBFFI_GNU_SYMBOL_VERSIONING TRUE)
    endif()
endif()

# --- Trampolines ---------------------------------------------------------------------------------------------------

set(FFI_EXEC_TRAMPOLINE_TABLE 0)
if(APPLE AND FFI_TARGET MATCHES "^(AARCH64|ARM)$")
    set(FFI_EXEC_TRAMPOLINE_TABLE 1)
elseif(APPLE OR CMAKE_SYSTEM_NAME MATCHES "^(DragonFly|FreeBSD|GNU/kFreeBSD|kFreeBSD|OpenBSD|Android)$"
       OR (CMAKE_SYSTEM_NAME STREQUAL "SunOS" AND TARGETDIR STREQUAL "x86"))
    set(FFI_MMAP_EXEC_WRIT 1)
endif()

set(_ffi_static_trampolines FALSE)
if(FFI_EXEC_STATIC_TRAMP)
    if(CMAKE_SYSTEM_NAME MATCHES "^(CYGWIN|MSYS)$")
        # Only with the cygwin runtime.
        set(_ffi_static_trampolines ${_ffi_gnu_like})
    elseif(CMAKE_SYSTEM_NAME MATCHES "^(Linux|Android)$"
           AND (FFI_TARGET MATCHES "^(ARM|AARCH64|X86|X86_64|LOONGARCH32|LOONGARCH64|POWERPC|RISCV)$"
                OR (FFI_TARGET STREQUAL "S390" AND SIZEOF_SIZE_T EQUAL 8)))
        set(_ffi_static_trampolines TRUE)
    endif()
endif()

# --- Generated headers ---------------------------------------------------------------------------------------------

# cmake/fficonfig.h.cmake uses the define names; several options are named differently or only apply to some targets.
block(SCOPE_FOR VARIABLES)
    set(FFI_EXEC_STATIC_TRAMP ${_ffi_static_trampolines})
    if(NOT FFI_EXEC_TRAMPOLINE_TABLE)
        unset(FFI_EXEC_TRAMPOLINE_TABLE)
    endif()
    set(FFI_MMAP_EXEC_EMUTRAMP_PAX ${FFI_PAX_EMUTRAMP})
    if(NOT FFI_RAW_API)
        set(FFI_NO_RAW_API 1)
    endif()
    if(NOT FFI_STRUCTS)
        set(FFI_NO_STRUCTS 1)
    endif()
    set(USING_PURIFY ${FFI_PURIFY_SAFETY})
    configure_file(cmake/fficonfig.h.cmake "${CMAKE_CURRENT_BINARY_DIR}/fficonfig.h")
endblock()

block(SCOPE_FOR VARIABLES)
    set(VERSION "${PROJECT_VERSION}")
    set(TARGET "${FFI_TARGET}")
    set(HAVE_LONG_DOUBLE "${_ffi_have_long_double}")
    configure_file(include/ffi.h.in "${CMAKE_CURRENT_BINARY_DIR}/include/ffi.h" @ONLY)
endblock()
configure_file("src/${TARGETDIR}/ffitarget.h" "${CMAKE_CURRENT_BINARY_DIR}/include/ffitarget.h" COPYONLY)

# --- Library -------------------------------------------------------------------------------------------------------

add_library(ffi
    src/prep_cif.c
    src/types.c
    src/raw_api.c
    src/java_raw_api.c
    src/closures.c
    src/tramp.c)
add_library(libffi::libffi ALIAS ffi)
if(FFI_DEBUG)
    target_sources(ffi PRIVATE src/debug.c)
    target_compile_definitions(ffi PRIVATE FFI_DEBUG)
endif()

target_include_directories(ffi
    PRIVATE
        "${CMAKE_CURRENT_BINARY_DIR}"
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/${TARGETDIR}"
    PUBLIC
        "$<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/include>"
        "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_compile_definitions(ffi PRIVATE ${FFI_TARGET_COMPILE_DEFINITIONS})
target_compile_options(ffi PRIVATE ${FFI_TARGET_COMPILE_OPTIONS})
if(_ffi_gnu_like)
    target_compile_options(ffi PRIVATE -fexceptions)
endif()
if(_ffi_msvc)
    # ffi.h marks the API dllimport unless the DLL itself is being built or FFI_STATIC_BUILD is defined.
    if(BUILD_SHARED_LIBS)
        target_compile_definitions(ffi PRIVATE FFI_BUILDING_DLL)
    else()
        target_compile_definitions(ffi PUBLIC FFI_STATIC_BUILD)
    endif()
endif()

set(_ffi_asm_sources "")
foreach(_ffi_source IN LISTS FFI_TARGET_SOURCES)
    if(_ffi_source MATCHES "\\.c$")
        target_sources(ffi PRIVATE "src/${TARGETDIR}/${_ffi_source}")
    else()
        list(APPEND _ffi_asm_sources "${CMAKE_CURRENT_SOURCE_DIR}/src/${TARGETDIR}/${_ffi_source}")
    endif()
endforeach()

if(_ffi_asm_sources AND _ffi_msvc)
    # The Intel- and armasm-syntax sources use the C preprocessor; preprocess them, then assemble the result.
    if(TARGETDIR STREQUAL "x86")
        set(_ffi_assembler ASM_MASM)
    else()
        if(CMAKE_VERSION VERSION_LESS 3.26)
            message(FATAL_ERROR "Building libffi for ${FFI_TARGET} with MSVC requires CMake 3.26 or newer (ASM_MARMASM).")
        endif()
        set(_ffi_assembler ASM_MARMASM)
    endif()
    enable_language(${_ffi_assembler})
    set(_ffi_includes "$<TARGET_PROPERTY:ffi,INCLUDE_DIRECTORIES>")
    set(_ffi_defines "$<TARGET_PROPERTY:ffi,COMPILE_DEFINITIONS>")
    foreach(_ffi_source IN LISTS _ffi_asm_sources)
        cmake_path(GET _ffi_source STEM _ffi_name)
        set(_ffi_preprocessed "${CMAKE_CURRENT_BINARY_DIR}/src/${TARGETDIR}/${_ffi_name}.asm")
        add_custom_command(
            OUTPUT "${_ffi_preprocessed}"
            COMMAND "${CMAKE_C_COMPILER}" /nologo /EP /TC
                    "$<LIST:TRANSFORM,${_ffi_includes},PREPEND,/I>"
                    "$<LIST:TRANSFORM,${_ffi_defines},PREPEND,/D>"
                    /P "/Fi${_ffi_preprocessed}" "${_ffi_source}"
            DEPENDS "${_ffi_source}" "${CMAKE_CURRENT_BINARY_DIR}/fficonfig.h"
                    "${CMAKE_CURRENT_BINARY_DIR}/include/ffi.h" "${CMAKE_CURRENT_BINARY_DIR}/include/ffitarget.h"
            COMMENT "Preprocessing src/${TARGETDIR}/${_ffi_name}.S"
            COMMAND_EXPAND_LISTS
            VERBATIM)
        set_source_files_properties("${_ffi_preprocessed}" PROPERTIES LANGUAGE ${_ffi_assembler})
        target_sources(ffi PRIVATE "${_ffi_preprocessed}")
    endforeach()
    if(_ffi_assembler STREQUAL "ASM_MASM" AND SIZEOF_SIZE_T EQUAL 4)
        # 32-bit images built with /SAFESEH need every object to declare its exception handlers.
        target_compile_options(ffi PRIVATE $<$<COMPILE_LANGUAGE:ASM_MASM>:/safeseh>)
    endif()
elseif(_ffi_asm_sources)
    enable_language(ASM)
    set_source_files_properties(${_ffi_asm_sources} PROPERTIES LANGUAGE ASM)
    target_sources(ffi PRIVATE ${_ffi_asm_sources})
endif()

set_target_properties(ffi PROPERTIES
    C_STANDARD 99
    C_EXTENSIONS ON
    VERSION "${_ffi_soversion}.${_ffi_lt_age}.${_ffi_lt_revision}"
    SOVERSION ${_ffi_soversion}
    EXPORT_NAME libffi)
if(APPLE)
    # libtool's Mach-O numbering: compatibility version current + 1, current version current + 1 . revision.
    math(EXPR _ffi_macho_version "${_ffi_lt_current} + 1")
    set_target_properties(ffi PROPERTIES
        MACHO_COMPATIBILITY_VERSION ${_ffi_macho_version}
        MACHO_CURRENT_VERSION ${_ffi_macho_version}.${_ffi_lt_revision})
endif()
if(WIN32)
    # libtool names the DLL after the interface number (libffi-8.dll); the import library keeps the plain name.
    set_target_properties(ffi PROPERTIES RUNTIME_OUTPUT_NAME "ffi-${_ffi_soversion}")
endif()

if(LIBFFI_GNU_SYMBOL_VERSIONING)
    # libffi.map is libffi.map.in run through the target's C preprocessor, as in Makefile.am.
    set(_ffi_map "${CMAKE_CURRENT_BINARY_DIR}/libffi.map")
    set(_ffi_cpp_flags "")
    if(CMAKE_C_COMPILER_TARGET)
        list(APPEND _ffi_cpp_flags "${CMAKE_C_COMPILE_OPTIONS_TARGET}${CMAKE_C_COMPILER_TARGET}")
    endif()
    if(CMAKE_SYSROOT)
        list(APPEND _ffi_cpp_flags "${CMAKE_C_COMPILE_OPTIONS_SYSROOT}${CMAKE_SYSROOT}")
    endif()
    add_custom_command(
        OUTPUT "${_ffi_map}"
        COMMAND "${CMAKE_C_COMPILER}" ${_ffi_cpp_flags}
                "$<LIST:TRANSFORM,$<TARGET_PROPERTY:ffi,INCLUDE_DIRECTORIES>,PREPEND,-I>"
                -D${FFI_TARGET} -DGENERATE_LIBFFI_MAP -E -P -x assembler-with-cpp
                -o "${_ffi_map}" "${CMAKE_CURRENT_SOURCE_DIR}/libffi.map.in"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/libffi.map.in" "${CMAKE_CURRENT_BINARY_DIR}/fficonfig.h"
                "${CMAKE_CURRENT_BINARY_DIR}/include/ffitarget.h"
        COMMENT "Generating libffi.map"
        COMMAND_EXPAND_LISTS
        VERBATIM)
    add_custom_target(ffi_symbol_map DEPENDS "${_ffi_map}")
    add_dependencies(ffi ffi_symbol_map)
    target_link_options(ffi PRIVATE "LINKER:--version-script=${_ffi_map}")
    set_property(TARGET ffi APPEND PROPERTY LINK_DEPENDS "${_ffi_map}")
endif()

# --- Tests ---------------------------------------------------------------------------------------------------------

if(PROJECT_IS_TOP_LEVEL)
    include(CTest)
endif()
cmake_dependent_option(FFI_BUILD_TESTING "Build the testsuite and register it with CTest" ON
                       "BUILD_TESTING;PROJECT_IS_TOP_LEVEL" OFF)
if(FFI_BUILD_TESTING)
    add_subdirectory(testsuite)
endif()

# --- Install -------------------------------------------------------------------------------------------------------

if(FFI_INSTALL)
    install(TARGETS ffi EXPORT libffiTargets
        ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
        LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
        RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
        INCLUDES DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
    install(FILES "${CMAKE_CURRENT_BINARY_DIR}/include/ffi.h" "${CMAKE_CURRENT_BINARY_DIR}/include/ffitarget.h"
            DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
    install(FILES man/ffi.3 man/ffi_call.3 man/ffi_prep_cif.3 man/ffi_prep_cif_var.3
            DESTINATION "${CMAKE_INSTALL_MANDIR}/man3")

    set(_ffi_package_dir "${CMAKE_INSTALL_LIBDIR}/cmake/libffi")
    install(EXPORT libffiTargets NAMESPACE libffi:: DESTINATION "${_ffi_package_dir}")
    configure_package_config_file(cmake/libffiConfig.cmake.in "${CMAKE_CURRENT_BINARY_DIR}/libffiConfig.cmake"
                                  INSTALL_DESTINATION "${_ffi_package_dir}")
    write_basic_package_version_file("${CMAKE_CURRENT_BINARY_DIR}/libffiConfigVersion.cmake"
                                     COMPATIBILITY SameMajorVersion)
    install(FILES "${CMAKE_CURRENT_BINARY_DIR}/libffiConfig.cmake" "${CMAKE_CURRENT_BINARY_DIR}/libffiConfigVersion.cmake"
            DESTINATION "${_ffi_package_dir}")

    # libffi.pc from the autotools template.
    block(SCOPE_FOR VARIABLES)
        set(prefix "${CMAKE_INSTALL_PREFIX}")
        set(exec_prefix "\${prefix}")
        set(libdir "\${exec_prefix}/${CMAKE_INSTALL_LIBDIR}")
        if(IS_ABSOLUTE "${CMAKE_INSTALL_LIBDIR}")
            set(libdir "${CMAKE_INSTALL_LIBDIR}")
        endif()
        set(toolexeclibdir "\${libdir}")
        set(includedir "\${prefix}/${CMAKE_INSTALL_INCLUDEDIR}")
        if(IS_ABSOLUTE "${CMAKE_INSTALL_INCLUDEDIR}")
            set(includedir "${CMAKE_INSTALL_INCLUDEDIR}")
        endif()
        set(PACKAGE_NAME libffi)
        set(PACKAGE_VERSION "${PROJECT_VERSION}")
        configure_file(libffi.pc.in "${CMAKE_CURRENT_BINARY_DIR}/libffi.pc" @ONLY)
    endblock()
    install(FILES "${CMAKE_CURRENT_BINARY_DIR}/libffi.pc" DESTINATION "${CMAKE_INSTALL_LIBDIR}/pkgconfig")
endif()
