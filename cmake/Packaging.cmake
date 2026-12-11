# Install, deploy and CPack rules for every platform. The top-level CMakeLists.txt includes
# this file after the MAGE target exists.
#
#   macOS    cmake --install gives a self-contained, signed MAGE.app. cpack gives a dmg.
#   Windows  cmake --install gives a folder that runs on a clean machine. cpack gives a ZIP and an NSIS installer.
#   Linux    cmake --install gives the /usr layout. cpack gives a DEB that depends on the distro's Qt 6.
#
# docs/RELEASING.md has the commands.

# Reverse-DNS id of the desktop file, the AppStream metainfo and the Flatpak manifest.
set(MAGE_APP_ID io.github.narumi_beans.MAGE)
set(MAGE_HOMEPAGE https://github.com/narumi-beans/mage)
target_compile_definitions(MAGE PRIVATE MAGE_APP_ID="${MAGE_APP_ID}")

# Japanese is the source language. Every other language has a i18n/mage_<code>.ts.
set(MAGE_LANGUAGES ja)
foreach(ts ${MAGE_TS_FILES})
    get_filename_component(name ${ts} NAME_WE)
    string(REPLACE "mage_" "" code ${name})
    list(APPEND MAGE_LANGUAGES ${code})
endforeach()

if(NOT EXISTS ${CMAKE_SOURCE_DIR}/packaging/flatpak/${MAGE_APP_ID}.yml)
    message(FATAL_ERROR "MAGE_APP_ID is ${MAGE_APP_ID}, but packaging/flatpak/${MAGE_APP_ID}.yml does not exist. "
                        "Rename the Flatpak manifest and its app-id together with MAGE_APP_ID.")
endif()

set(MAGE_LICENSE_FILES ${CMAKE_SOURCE_DIR}/LICENSE)
foreach(name THIRD_PARTY_LICENSES THIRD_PARTY_LICENSES.md THIRD_PARTY_LICENSES.txt)
    list(APPEND MAGE_OPTIONAL_LICENSE_FILES ${CMAKE_SOURCE_DIR}/${name})
endforeach()

# Installs LICENSE, the third-party notices if the repository has them, and the LGPL text
# of the bundled Connector/C.
function(mage_install_licenses destination)
    install(FILES ${MAGE_LICENSE_FILES} DESTINATION ${destination})
    install(FILES ${MAGE_OPTIONAL_LICENSE_FILES} DESTINATION ${destination} OPTIONAL)
    install(DIRECTORY ${CMAKE_SOURCE_DIR}/licenses/ DESTINATION ${destination} OPTIONAL)
    if(TARGET libmariadb)
        install(FILES ${mariadb_connector_c_SOURCE_DIR}/COPYING.LIB DESTINATION ${destination}
                RENAME MariaDB-Connector-C-LGPL-2.1.txt)
    endif()
endfunction()

# Installs Qt's own catalogue (standard buttons, dialogs) for each UI language of MAGE.
function(mage_install_qt_translations destination)
    foreach(code ${MAGE_LANGUAGES})
        install(FILES ${QT6_INSTALL_PREFIX}/${QT6_INSTALL_TRANSLATIONS}/qtbase_${code}.qm DESTINATION ${destination})
    endforeach()
endfunction()

set(MAGE_QT_BIN_DIR ${QT6_INSTALL_PREFIX}/${QT6_INSTALL_BINS})

set(CPACK_PACKAGE_NAME MAGE)
set(CPACK_PACKAGE_VENDOR "narumi-beans")
set(CPACK_PACKAGE_VERSION ${PROJECT_VERSION})
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "MySQL and MariaDB client")
set(CPACK_PACKAGE_HOMEPAGE_URL ${MAGE_HOMEPAGE})
set(CPACK_PACKAGE_CONTACT "narumi-beans (${MAGE_HOMEPAGE}/issues)")
set(CPACK_PACKAGE_CHECKSUM SHA256)

if(APPLE)
    include(${CMAKE_CURRENT_LIST_DIR}/PackagingMacOS.cmake)
elseif(WIN32)
    include(${CMAKE_CURRENT_LIST_DIR}/PackagingWindows.cmake)
else()
    include(${CMAKE_CURRENT_LIST_DIR}/PackagingLinux.cmake)
endif()

include(CPack)
