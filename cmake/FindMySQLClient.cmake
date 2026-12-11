# Locates the MySQL (or MariaDB) C client library and exposes it as MAGE::MySQLClient.
#
# Search order:
#   1. MYSQL_ROOT (cache variable or environment) — e.g. C:/Program Files/MySQL/MySQL Server 8.4
#   2. pkg-config: mysqlclient, then libmariadb
#   3. Well-known install prefixes per platform

set(MYSQL_ROOT "$ENV{MYSQL_ROOT}" CACHE PATH "MySQL / MariaDB client install prefix")

set(_mage_mysql_hints ${MYSQL_ROOT})
if(APPLE)
    list(APPEND _mage_mysql_hints /opt/homebrew/opt/mysql-client /usr/local/opt/mysql-client
                                   /opt/homebrew/opt/mariadb-connector-c /usr/local/mysql)
elseif(WIN32)
    file(GLOB _mage_win_mysql "C:/Program Files/MySQL/MySQL Server*" "C:/Program Files/MySQL/MySQL Connector C*"
                               "C:/Program Files/MariaDB/MariaDB Connector C*")
    list(APPEND _mage_mysql_hints ${_mage_win_mysql})
endif()

if(NOT MYSQL_ROOT)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(PC_MYSQL QUIET IMPORTED_TARGET mysqlclient)
        if(NOT PC_MYSQL_FOUND)
            pkg_check_modules(PC_MYSQL QUIET IMPORTED_TARGET libmariadb)
        endif()
    endif()
endif()

if(PC_MYSQL_FOUND)
    add_library(MAGE::MySQLClient ALIAS PkgConfig::PC_MYSQL)
    message(STATUS "MySQL client (pkg-config): ${PC_MYSQL_LINK_LIBRARIES}")
    return()
endif()

find_path(MYSQL_INCLUDE_DIR mysql.h
    HINTS ${_mage_mysql_hints}
    PATH_SUFFIXES include/mysql include/mariadb include)
find_library(MYSQL_LIBRARY
    NAMES mysqlclient libmysql libmariadb mariadb
    HINTS ${_mage_mysql_hints}
    PATH_SUFFIXES lib lib/mysql lib/mariadb lib64)

if(NOT MYSQL_INCLUDE_DIR OR NOT MYSQL_LIBRARY)
    message(FATAL_ERROR
        "MySQL client library not found. Install it and/or set MYSQL_ROOT:\n"
        "  macOS:   brew install mysql-client\n"
        "  Ubuntu:  sudo apt install libmysqlclient-dev   (or libmariadb-dev)\n"
        "  Windows: MySQL Server / Connector C, then -DMYSQL_ROOT=\"C:/Program Files/MySQL/MySQL Server 8.4\"")
endif()

message(STATUS "MySQL client: ${MYSQL_LIBRARY} (${MYSQL_INCLUDE_DIR})")
add_library(MAGE::MySQLClient UNKNOWN IMPORTED)
set_target_properties(MAGE::MySQLClient PROPERTIES
    IMPORTED_LOCATION "${MYSQL_LIBRARY}"
    INTERFACE_INCLUDE_DIRECTORIES "${MYSQL_INCLUDE_DIR}")
