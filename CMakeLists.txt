cmake_minimum_required(VERSION 3.21)
project(MAGE VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTOUIC_SEARCH_PATHS ${CMAKE_SOURCE_DIR}/ui)

find_package(Qt6 6.4 REQUIRED COMPONENTS Core Gui Widgets Svg Network LinguistTools)
qt_standard_project_setup()

# The bundled MariaDB Connector/C is LGPL, which leaves MAGE's own licence open.
# Oracle's libmysqlclient is GPLv2; linking it makes the distributed binary GPL.
option(MAGE_BUNDLED_MARIADB "Fetch and build MariaDB Connector/C instead of using a system client library" ON)
if(MAGE_BUNDLED_MARIADB)
    include(cmake/MariaDBConnector.cmake)
else()
    include(cmake/FindMySQLClient.cmake)
endif()
include(cmake/QtKeychain.cmake)
include(cmake/SQLite.cmake)
include(cmake/FreeTDS.cmake)

file(GLOB MAGE_CORE_SOURCES CONFIGURE_DEPENDS src/core/*.cpp src/core/*.h src/db/*.cpp src/db/*.h)
add_library(mage_core STATIC ${MAGE_CORE_SOURCES})
target_include_directories(mage_core PUBLIC src)
target_link_libraries(mage_core PUBLIC Qt6::Core Qt6::Network MAGE::MySQLClient)
target_link_libraries(mage_core PRIVATE MAGE::SQLite)
target_link_libraries(mage_core PUBLIC MAGE::FreeTDS)
target_link_libraries(mage_core PRIVATE MAGE::QtKeychain)
if(WIN32)
    target_link_libraries(mage_core PRIVATE ws2_32)  # LoopbackConnect uses Winsock directly
endif()

file(GLOB MAGE_UI_SOURCES CONFIGURE_DEPENDS src/ui/*.cpp src/ui/*.h)
file(GLOB MAGE_UI_FORMS CONFIGURE_DEPENDS ui/*.ui)

set(MAGE_APP_ICON "")
if(APPLE)
    set(MAGE_APP_ICON ${CMAKE_SOURCE_DIR}/resources/platform/MAGE.icns)
    set_source_files_properties(${MAGE_APP_ICON} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
elseif(WIN32)
    set(MAGE_APP_ICON ${CMAKE_SOURCE_DIR}/resources/platform/mage.rc)
endif()

add_library(mage_ui STATIC ${MAGE_UI_SOURCES} ${MAGE_UI_FORMS})
target_link_libraries(mage_ui PUBLIC mage_core Qt6::Widgets Qt6::Svg)

qt_add_executable(MAGE WIN32 MACOSX_BUNDLE
    src/main.cpp
    resources/mage.qrc
    ${MAGE_APP_ICON}
)
target_link_libraries(MAGE PRIVATE mage_ui)

# Compiles i18n/mage_<code>.ts and embeds the results in `target` under :/i18n.
file(GLOB MAGE_TS_FILES CONFIGURE_DEPENDS i18n/mage_*.ts)
function(mage_embed_translations target)
    set(qm_files "")
    foreach(ts ${MAGE_TS_FILES})
        get_filename_component(name ${ts} NAME_WE)
        set(qm ${CMAKE_CURRENT_BINARY_DIR}/${target}_i18n/${name}.qm)
        add_custom_command(OUTPUT ${qm}
            COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/${target}_i18n
            COMMAND Qt6::lrelease -silent ${ts} -qm ${qm}
            DEPENDS ${ts} VERBATIM)
        list(APPEND qm_files ${qm})
    endforeach()
    if(qm_files)
        qt_add_resources(${target} "${target}_i18n" PREFIX /i18n
            BASE ${CMAKE_CURRENT_BINARY_DIR}/${target}_i18n FILES ${qm_files})
    endif()
endfunction()
mage_embed_translations(MAGE)
target_compile_definitions(MAGE PRIVATE MAGE_VERSION="${PROJECT_VERSION}")

set_target_properties(MAGE PROPERTIES
    MACOSX_BUNDLE_BUNDLE_NAME MAGE
    MACOSX_BUNDLE_GUI_IDENTIFIER app.mage.client
    MACOSX_BUNDLE_ICON_FILE MAGE.icns
    MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION}
)

if(APPLE)
    # Finder shows the bundle folder's date, which a rebuild does not change otherwise.
    add_custom_command(TARGET MAGE POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E touch_nocreate $<TARGET_BUNDLE_DIR:MAGE>)
endif()

include(cmake/Packaging.cmake)

# Regenerates resources/platform from resources/icon.png; built only on request.
qt_add_executable(make_icons EXCLUDE_FROM_ALL tools/make_icons.cpp)
target_link_libraries(make_icons PRIVATE Qt6::Gui)

option(MAGE_BUILD_TESTS "Build tests" ON)
if(MAGE_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
