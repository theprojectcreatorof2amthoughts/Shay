cmake_minimum_required(VERSION 3.20)
project(Shay VERSION 0.3.0 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(shay_frontend STATIC src/lexer.cpp src/parser.cpp src/shui_language.cpp)
target_include_directories(shay_frontend PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_library(shay_runtime STATIC src/runtime.c)
target_include_directories(shay_runtime PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_executable(ishai src/ishai.cpp)
target_link_libraries(ishai PRIVATE shay_frontend shay_runtime)

add_executable(shlang src/shlang.cpp)
target_link_libraries(shlang PRIVATE shay_frontend)

add_executable(shentrypak src/shentrypak.cpp)
target_link_libraries(shentrypak PRIVATE shay_frontend)

if(WIN32)
    target_link_libraries(ishai PRIVATE advapi32)
endif()
target_include_directories(shentrypak PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

foreach(target ishai shlang shentrypak shay_frontend shay_runtime)
    target_compile_options(${target} PRIVATE
        $<$<COMPILE_LANG_AND_ID:CXX,GNU,Clang>:-Wall;-Wextra;-Wpedantic>
        $<$<COMPILE_LANG_AND_ID:C,GNU,Clang>:-Wall;-Wextra;-Wpedantic>
    )
endforeach()

enable_testing()
add_test(NAME shay_toolchain_suite
         COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/run.sh
                 $<TARGET_FILE:ishai> $<TARGET_FILE:shlang> $<TARGET_FILE:shentrypak>)
set_tests_properties(shay_toolchain_suite PROPERTIES
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
add_test(NAME shay_entry_package_suite
         COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/entry-install.sh
                 $<TARGET_FILE:ishai> $<TARGET_FILE:shlang> $<TARGET_FILE:shentrypak>)
set_tests_properties(shay_entry_package_suite PROPERTIES
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})

install(FILES src/pyinit_runtime.hpp DESTINATION share/shay/include)
