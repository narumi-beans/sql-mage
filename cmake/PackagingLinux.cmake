# Linux: the /usr layout that the DEB and the Flatpak share.
#
#   bin/mage
#   lib/mage/libmariadb.so.3                       private, found through the RPATH of bin/mage
#   lib/mage/libsybdb.so.5.1.0                     FreeTDS, private in the same way
#   share/applications/<app id>.desktop
#   share/metainfo/<app id>.metainfo.xml
#   share/icons/hicolor/<size>x<size>/apps/<app id>.png
#   share/licenses/mage/

set(MAGE_PRIVATE_LIBDIR lib/mage)
set_target_properties(MAGE PROPERTIES
    OUTPUT_NAME mage
    INSTALL_RPATH "$ORIGIN/../${MAGE_PRIVATE_LIBDIR}")

install(TARGETS MAGE RUNTIME DESTINATION bin)
if(TARGET libmariadb)
    install(FILES $<TARGET_SONAME_FILE:libmariadb> DESTINATION ${MAGE_PRIVATE_LIBDIR})
endif()
if(MAGE_SQLSERVER)
    install(FILES ${MAGE_FREETDS_LIBRARY} DESTINATION ${MAGE_PRIVATE_LIBDIR})
endif()

file(STRINGS ${CMAKE_SOURCE_DIR}/packaging/linux/mage.metainfo.xml.in current_release
     REGEX "<release version=\"${PROJECT_VERSION}\"")
if(NOT current_release)
    message(FATAL_ERROR "packaging/linux/mage.metainfo.xml.in has no <release> entry for version "
                        "${PROJECT_VERSION}. Flathub requires one for every published version.")
endif()

configure_file(${CMAKE_SOURCE_DIR}/packaging/linux/mage.desktop.in
               ${CMAKE_BINARY_DIR}/packaging/${MAGE_APP_ID}.desktop @ONLY)
configure_file(${CMAKE_SOURCE_DIR}/packaging/linux/mage.metainfo.xml.in
               ${CMAKE_BINARY_DIR}/packaging/${MAGE_APP_ID}.metainfo.xml @ONLY)
install(FILES ${CMAKE_BINARY_DIR}/packaging/${MAGE_APP_ID}.desktop DESTINATION share/applications)
install(FILES ${CMAKE_BINARY_DIR}/packaging/${MAGE_APP_ID}.metainfo.xml DESTINATION share/metainfo)

# tools/make_icons.cpp writes these sizes.
foreach(size 16 24 32 48 64 128 256 512)
    install(FILES ${CMAKE_SOURCE_DIR}/resources/platform/hicolor/mage-${size}.png
            DESTINATION share/icons/hicolor/${size}x${size}/apps
            RENAME ${MAGE_APP_ID}.png)
endforeach()

mage_install_licenses(share/licenses/mage)

# The DEB depends on the distribution's Qt 6 instead of bundling it. A DEB is already
# specific to one distribution release, the distribution patches its Qt for security
# fixes, and the system Qt carries the platform theme and Wayland integration.
set(CPACK_GENERATOR DEB)
set(CPACK_PACKAGE_NAME mage)
set(CPACK_PACKAGING_INSTALL_PREFIX /usr)
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
set(CPACK_DEBIAN_PACKAGE_SECTION database)
set(CPACK_DEBIAN_PACKAGE_DESCRIPTION
    "Desktop client for MySQL and MariaDB servers: browse and edit tables, run SQL, connect through SSH tunnels.")
# dpkg-shlibdeps derives the Qt, OpenSSL and libc dependencies from the binaries.
# It must be told where the private libmariadb and libsybdb are.
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS_PRIVATE_DIRS ${CMAKE_BINARY_DIR}/_deps/mariadb_connector_c-build/libmariadb
    ${CMAKE_BINARY_DIR}/_deps/freetds/src/freetds_ep-build/src/dblib)
# Plugins and data that Qt loads at run time, which dpkg-shlibdeps cannot see:
# the platform plugins and Qt's own translations. The SVG plugins are in libqt6svg6.
set(CPACK_DEBIAN_PACKAGE_DEPENDS "qt6-qpa-plugins, qt6-translations-l10n")
set(CPACK_DEBIAN_PACKAGE_RECOMMENDS "openssh-client, qt6-wayland")
