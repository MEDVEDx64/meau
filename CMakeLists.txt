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

set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)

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
target_link_libraries(meau Threads::Threads)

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
