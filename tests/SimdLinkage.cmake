# Every SIMD backend (Scalar, Sse2, Avx2, Avx512, Neon, Sve) is compiled with its own instruction
# set and instantiates the kernels of src/simd/KernelsGeneric.h, all of them with ScalarV4 for the
# tail of a row. If one of those instances had external linkage, it would carry the same name in
# every backend object and the linker would keep one copy for all of them: possibly the one built
# with AVX-512, called by the scalar backend on a processor that has no AVX-512. This test reads
# the symbol tables of the SIMD objects and fails on any template instance, or any member of
# ScalarV4, that another object could resolve to.
#
# Usage: cmake -DNM=<llvm-nm or nm> -DOBJECTS=<objects joined by '|'> -P SimdLinkage.cmake

if(NOT NM OR NOT OBJECTS)
    message(FATAL_ERROR "NM and OBJECTS must be set")
endif()
string(REPLACE "|" ";" objects "${OBJECTS}")
list(FILTER objects INCLUDE REGEX "[/\\\\]simd[/\\\\][A-Za-z0-9_]+\\.cpp\\.(o|obj)$")
list(LENGTH objects object_count)
if(object_count LESS 2)
    message(FATAL_ERROR "expected the SIMD objects of CyTexyrRuntime, found: ${objects}")
endif()

set(failures "")
foreach(object IN LISTS objects)
    # Defined symbols with external linkage, demangled (COFF and ELF alike).
    execute_process(COMMAND "${NM}" -g --defined-only -C "${object}"
        RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "${NM} failed on ${object} (${rc}): ${err}")
    endif()
    string(REPLACE "\r" "" out "${out}")
    string(REPLACE ";" "," out "${out}")
    string(REPLACE "\n" ";" lines "${out}")
    set(entry_points 0)
    foreach(line IN LISTS lines)
        if(NOT line MATCHES "cytexyr::simd::")
            continue()
        endif()
        if(line MATCHES "cytexyr::simd::[A-Za-z0-9_]+<" OR line MATCHES "ScalarV4")
            string(APPEND failures "  ${object}: ${line}\n")
        else()
            math(EXPR entry_points "${entry_points} + 1")
        endif()
    endforeach()
    # A symbol table that lists nothing would pass vacuously: each object exports its entry points.
    if(entry_points EQUAL 0)
        message(FATAL_ERROR "no cytexyr::simd entry point found in ${object}; is ${NM} able to read it?")
    endif()
    get_filename_component(name "${object}" NAME)
    message(STATUS "${name}: ${entry_points} entry points with external linkage")
endforeach()

if(failures)
    message(FATAL_ERROR "SIMD kernel instances with external linkage (one copy would be kept for every backend):\n${failures}")
endif()
message(STATUS "${object_count} SIMD objects: no kernel instance shared between backends")
