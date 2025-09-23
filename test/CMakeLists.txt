cmake_minimum_required (VERSION 2.6)
project(test)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Debug)
endif()

set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -g")

set(CMAKE_C_FLAGS_DEBUG "${CMAKE_C_FLAGS} -O0 -ggdb -Wall")
set(CMAKE_C_FLAGS_RELEASE "${CMAKE_C_FLAGS} -O2 -DNDEBUG -Wall")

aux_source_directory(../nd_core ND_CORE_SRC)

set(
    COMMON_SOURCES
    "my_tools.c"
    ${ND_CORE_SRC}
)

include_directories(../)


add_executable(raw_tcp_c raw_tcp_c.c ${COMMON_SOURCES})
add_executable(raw_tcp_s raw_tcp_s.c ${COMMON_SOURCES})
add_executable(block_tcp_c block_tcp_c.c ${COMMON_SOURCES})
add_executable(block_tcp_s block_tcp_s.c ${COMMON_SOURCES})
add_executable(raw_tcp2_c raw_tcp2_c.c ${COMMON_SOURCES})
add_executable(raw_tcp2_s raw_tcp2_s.c ${COMMON_SOURCES})

target_link_libraries(raw_tcp_c pthread)
target_link_libraries(raw_tcp_s pthread)
target_link_libraries(block_tcp_c pthread)
target_link_libraries(block_tcp_s pthread)
target_link_libraries(raw_tcp2_c pthread)
target_link_libraries(raw_tcp2_s pthread)

set (EXECUTABLE_OUTPUT_PATH ${CMAKE_BINARY_DIR}/bin)
