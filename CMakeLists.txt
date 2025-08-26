cmake_minimum_required(VERSION 3.20)

project(SHA256 VERSION 1.0 LANGUAGES C)

set(CMAKE_MACOSX_RPATH 1)
set(BUILD_SHARED_LIBS ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

add_compile_options(-Wno-deprecated-declarations)

find_package(OpenSSL REQUIRED)

include_directories(SYSTEM ${PROJECT_SOURCE_DIR}/include ${OPENSSL_INCLUDE_DIR})

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${PROJECT_SOURCE_DIR}/bin)

add_executable(admin src/admin.c src/structures.h)

add_executable(server src/server.c src/structures.h)
target_link_libraries(server ${OPENSSL_LIBRARIES})

add_executable(client src/client.c src/structures.h)