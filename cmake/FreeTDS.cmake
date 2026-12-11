# Builds FreeTDS (LGPL 2) as a shared library for the SQL Server client and exposes the DB-Library
# part of it as MAGE::FreeTDS. It stays a shared library so that MAGE's own licence remains open,
# the same reason MariaDB Connector/C is. FreeTDS's CMake build assumes it is the top-level project,
# so it is built by a separate CMake run and only the sybdb library is taken from it.
#
# SQL Server support is compiled in only where this works: macOS and Linux. The Windows build of
# FreeTDS needs an OpenSSL development package that the Windows CI does not have yet.

include(ExternalProject)

if(WIN32)
    set(mage_sqlserver_default OFF)
else()
    set(mage_sqlserver_default ON)
endif()
option(MAGE_SQLSERVER "Build FreeTDS and connect to SQL Server" ${mage_sqlserver_default})

set(MAGE_FREETDS_TAG v1.6.3 CACHE STRING "FreeTDS git tag")

add_library(mage_freetds INTERFACE)
add_library(MAGE::FreeTDS ALIAS mage_freetds)

if(NOT MAGE_SQLSERVER)
    message(STATUS "SQL Server client: disabled")
    return()
endif()

find_package(OpenSSL REQUIRED)

set(freetds_prefix ${CMAKE_BINARY_DIR}/_deps/freetds)
set(freetds_src ${freetds_prefix}/src/freetds_ep)
set(freetds_bin ${freetds_prefix}/src/freetds_ep-build)
if(APPLE)
    set(freetds_lib ${freetds_bin}/src/dblib/libsybdb.5.1.0.dylib)
else()
    set(freetds_lib ${freetds_bin}/src/dblib/libsybdb.so.5.1.0)
endif()

set(freetds_args
    -DCMAKE_BUILD_TYPE=Release
    -DCMAKE_POLICY_VERSION_MINIMUM=3.5
    -DWITH_OPENSSL=ON
    -DENABLE_KRB5=OFF
    -DOPENSSL_ROOT_DIR=${OPENSSL_ROOT_DIR}
    -DOPENSSL_INCLUDE_DIR=${OPENSSL_INCLUDE_DIR}
    -DOPENSSL_CRYPTO_LIBRARY=${OPENSSL_CRYPTO_LIBRARY}
    -DOPENSSL_SSL_LIBRARY=${OPENSSL_SSL_LIBRARY}
    -DCMAKE_POSITION_INDEPENDENT_CODE=ON)
if(APPLE)
    # iconv is a separate library on macOS and FreeTDS's CMake build does not link it.
    list(APPEND freetds_args -DCMAKE_SHARED_LINKER_FLAGS=-liconv)
    if(CMAKE_OSX_ARCHITECTURES)
        list(APPEND freetds_args "-DCMAKE_OSX_ARCHITECTURES=${CMAKE_OSX_ARCHITECTURES}")
    endif()
    if(CMAKE_OSX_DEPLOYMENT_TARGET)
        list(APPEND freetds_args -DCMAKE_OSX_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET})
    endif()
endif()

ExternalProject_Add(freetds_ep
    PREFIX ${freetds_prefix}
    GIT_REPOSITORY https://github.com/FreeTDS/freetds.git
    GIT_TAG ${MAGE_FREETDS_TAG}
    GIT_SHALLOW TRUE
    CMAKE_ARGS ${freetds_args}
    BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --target sybdb
    INSTALL_COMMAND ""
    BUILD_BYPRODUCTS ${freetds_lib})

# The header directories exist only after the first build; an imported target may name them early.
file(MAKE_DIRECTORY ${freetds_src}/include ${freetds_bin}/include)
add_library(mage_sybdb SHARED IMPORTED GLOBAL)
set_target_properties(mage_sybdb PROPERTIES
    IMPORTED_LOCATION ${freetds_lib}
    IMPORTED_NO_SONAME TRUE)
add_dependencies(mage_sybdb freetds_ep)
target_include_directories(mage_freetds SYSTEM INTERFACE ${freetds_src}/include ${freetds_bin}/include)
target_link_libraries(mage_freetds INTERFACE mage_sybdb)
target_compile_definitions(mage_freetds INTERFACE MAGE_HAVE_SQLSERVER=1)
set(MAGE_FREETDS_LIBRARY ${freetds_lib})
set(MAGE_FREETDS_SOURCE_DIR ${freetds_src})
message(STATUS "SQL Server client: FreeTDS ${MAGE_FREETDS_TAG}")
