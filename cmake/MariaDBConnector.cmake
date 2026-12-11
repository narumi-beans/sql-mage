# Builds MariaDB Connector/C (LGPL 2.1) as a shared library and exposes it as MAGE::MySQLClient.
# The authentication plugins are compiled into the library so that no plugin directory has to ship.

include(FetchContent)

set(MAGE_MARIADB_TAG v3.4.11 CACHE STRING "MariaDB Connector/C git tag")

set(WITH_UNIT_TESTS OFF CACHE BOOL "" FORCE)
set(WITH_CURL OFF CACHE BOOL "" FORCE)
set(WITH_EXTERNAL_ZLIB OFF CACHE BOOL "" FORCE)
set(INSTALL_PLUGINDIR lib/mage/plugin CACHE STRING "" FORCE)
foreach(plugin CACHING_SHA2_PASSWORD SHA256_PASSWORD CLIENT_ED25519 MYSQL_CLEAR_PASSWORD DIALOG PARSEC ZSTD)
    set(CLIENT_PLUGIN_${plugin} STATIC CACHE STRING "" FORCE)
endforeach()
foreach(plugin AUTH_GSSAPI_CLIENT REMOTE_IO AURORA REPLICATION)
    set(CLIENT_PLUGIN_${plugin} OFF CACHE STRING "" FORCE)
endforeach()
if(WIN32)
    set(WITH_SSL SCHANNEL CACHE STRING "" FORCE)
else()
    set(WITH_SSL OPENSSL CACHE STRING "" FORCE)
    if(APPLE AND NOT OPENSSL_ROOT_DIR)
        foreach(prefix /opt/homebrew/opt/openssl@3 /usr/local/opt/openssl@3)
            if(EXISTS ${prefix})
                set(OPENSSL_ROOT_DIR ${prefix} CACHE PATH "OpenSSL prefix")
                break()
            endif()
        endforeach()
    endif()
endif()

# Connector/C still declares a CMake minimum that CMake 4 rejects.
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
FetchContent_Declare(mariadb_connector_c
    GIT_REPOSITORY https://github.com/mariadb-corporation/mariadb-connector-c.git
    GIT_TAG ${MAGE_MARIADB_TAG}
    GIT_SHALLOW TRUE
    EXCLUDE_FROM_ALL)
# Connector/C defines WIN32_LEAN_AND_MEAN and NOGDI only when it is the top-level project.
# Without them, sources that include <windows.h> before <winsock2.h> get <winsock.h> too and
# every socket declaration is defined twice. Subdirectories copy the directory's definitions
# when they are added, so set them for the fetch only and restore them afterwards.
get_directory_property(mage_saved_compile_definitions COMPILE_DEFINITIONS)
if(MSVC)
    add_compile_definitions(WIN32_LEAN_AND_MEAN NOGDI)
endif()
FetchContent_MakeAvailable(mariadb_connector_c)
set_directory_properties(PROPERTIES COMPILE_DEFINITIONS "${mage_saved_compile_definitions}")
unset(CMAKE_POLICY_VERSION_MINIMUM)

add_library(mage_mysqlclient INTERFACE)
target_link_libraries(mage_mysqlclient INTERFACE libmariadb)
target_include_directories(mage_mysqlclient SYSTEM INTERFACE
    ${mariadb_connector_c_SOURCE_DIR}/include
    ${mariadb_connector_c_BINARY_DIR}/include)
add_library(MAGE::MySQLClient ALIAS mage_mysqlclient)
message(STATUS "MySQL client: bundled MariaDB Connector/C ${MAGE_MARIADB_TAG}")
