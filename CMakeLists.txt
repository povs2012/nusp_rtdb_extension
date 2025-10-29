cmake_minimum_required(VERSION 3.5)

# Set extension name here
set(TARGET_NAME nusp_rtdb)

# DuckDB's extension distribution supports vcpkg. As such, dependencies can be added in ./vcpkg.json and then
# used in cmake with find_package. Feel free to remove or replace with other dependencies.
# Note that it should also be removed from vcpkg.json to prevent needlessly installing it..
# find_package(OpenSSL REQUIRED)

set(EXTENSION_NAME ${TARGET_NAME}_extension)
set(LOADABLE_EXTENSION_NAME ${TARGET_NAME}_loadable_extension)

set(MYSYS_HOME $ENV{SMARTSYS_HOME})

project(${TARGET_NAME})
include_directories(
        src/include
        ${MYSYS_HOME}/dev/include
        ${MYSYS_HOME}/platform/include
)

set(EXTENSION_SOURCES src/nusp_rtdb_extension.cpp)

build_static_extension(${TARGET_NAME} ${EXTENSION_SOURCES})
build_loadable_extension(${TARGET_NAME} " " ${EXTENSION_SOURCES})

# Link OpenSSL in both the static library as the loadable extension
# target_link_libraries(${EXTENSION_NAME} OpenSSL::SSL OpenSSL::Crypto)
# target_link_libraries(${LOADABLE_EXTENSION_NAME} OpenSSL::SSL OpenSSL::Crypto)

link_directories(
        ${MYSYS_HOME}/platform/lib
        ${MYSYS_HOME}/sifang/bin
)

target_link_libraries(${EXTENSION_NAME}
        ${MYSYS_HOME}/sifang/bin/libdatastream.so
        ${MYSYS_HOME}/sifang/bin/librtdb_nusp.so
        ${MYSYS_HOME}/sifang/bin/libeco.so
        ${MYSYS_HOME}/sifang/bin/libelog.so
)
target_link_libraries(${LOADABLE_EXTENSION_NAME} datastream rtdb_nusp eco elog)

install(
  TARGETS ${EXTENSION_NAME}
  EXPORT "${DUCKDB_EXPORT_SET}"
  LIBRARY DESTINATION "${INSTALL_LIB_DIR}"
  ARCHIVE DESTINATION "${INSTALL_LIB_DIR}")
