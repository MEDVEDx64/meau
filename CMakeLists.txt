cmake_minimum_required(VERSION 3.16)
project(meau C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

if(MSVC)
  add_compile_options(/W3 /fp:precise)
  add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
else()
  add_compile_options(-Wall -Wextra -O2 -ffp-contract=off)
  set(MEAU_MATH_LIB m)
endif()

add_library(meau STATIC
  src/prims.c
  src/parse.c
  src/ape.c
  src/tagedit.c
  src/decoder.c
  src/kernel_scalar.c
  src/kern_dispatch.c
)
if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64|i.86")
  target_sources(meau PRIVATE
    src/kernel_sse2.c
    src/kernel_avx2.c
    src/kernel_avx512.c
  )
  if(MSVC)
    set_source_files_properties(src/kernel_avx2.c PROPERTIES COMPILE_OPTIONS "/arch:AVX2")
    set_source_files_properties(src/kernel_avx512.c PROPERTIES COMPILE_OPTIONS "/arch:AVX512")
  endif()
endif()
target_include_directories(meau PUBLIC include)
if(MEAU_MATH_LIB)
  target_link_libraries(meau ${MEAU_MATH_LIB})
endif()

add_executable(meau_cli tools/meau.c)
target_link_libraries(meau_cli meau ${MEAU_MATH_LIB})
set_target_properties(meau_cli PROPERTIES OUTPUT_NAME meau)

enable_testing()
add_executable(selftest tests/selftest.c)
target_link_libraries(selftest meau ${MEAU_MATH_LIB})
add_test(NAME selftest COMMAND selftest)

add_executable(kernchk tests/kernchk.c)
target_link_libraries(kernchk meau ${MEAU_MATH_LIB})
add_test(NAME kernchk COMMAND kernchk)

# End-to-end tag editing over the sample file, on a copy.  The sample is
# not part of the repository, so the test skips (success) when absent.
add_executable(tagchk tests/tagchk.c)
target_link_libraries(tagchk meau ${MEAU_MATH_LIB})
set(MEAU_TAG_SAMPLE "${CMAKE_CURRENT_SOURCE_DIR}/02. En Force.mea"
    CACHE FILEPATH "sample MEA file for tagchk (must carry an APEv2 tag)")
add_test(NAME tagchk COMMAND tagchk "${MEAU_TAG_SAMPLE}" "${CMAKE_CURRENT_BINARY_DIR}")

# Cross-implementation differential test: build the randomised MEA v2
# stream generator against the reference implementation (../MEA) and check
# that libmeau and the reference decoder produce byte-identical WAV output.
# Requires the reference tree; skipped otherwise.
set(MEA_REF_DIR "" CACHE PATH "reference MEA implementation (for difftest)")
if(NOT MEA_REF_DIR AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../MEA/CMakeLists.txt")
  set(MEA_REF_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../MEA")
endif()
if(MEA_REF_DIR)
  add_executable(gentest tools/gentest.c)
  target_include_directories(gentest PRIVATE
    "${MEA_REF_DIR}/src/common" "${MEA_REF_DIR}/src/meraxes")
  target_sources(gentest PRIVATE
    "${MEA_REF_DIR}/src/common/mea_frame.c"
    "${MEA_REF_DIR}/src/common/mea_bits.c"
    "${MEA_REF_DIR}/src/meraxes/mea_pack.c")
  if(MEAU_MATH_LIB)
    target_link_libraries(gentest ${MEAU_MATH_LIB})
  endif()
  add_executable(difftest tools/difftest.c)
  if(MEAU_MATH_LIB)
    target_link_libraries(difftest ${MEAU_MATH_LIB})
  endif()
  find_program(MEA_MEATOOL_EXECUTABLE
    NAMES meatool meatool.exe
    PATHS "${MEA_REF_DIR}/build/Release" "${MEA_REF_DIR}/build"
    NO_DEFAULT_PATH)
  if(MEA_MEATOOL_EXECUTABLE)
    add_test(NAME difftest COMMAND difftest
             "$<TARGET_FILE:gentest>" "${MEA_MEATOOL_EXECUTABLE}"
             "$<TARGET_FILE:meau_cli>" "${CMAKE_CURRENT_BINARY_DIR}")
  endif()
endif()
