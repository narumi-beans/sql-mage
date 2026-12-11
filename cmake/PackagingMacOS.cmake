# macOS: MAGE.app with Qt, libmariadb, FreeTDS and OpenSSL inside, signed, packed as a dmg.

# "-" signs ad hoc. A "Developer ID Application: ..." identity also turns on the hardened runtime.
set(MAGE_CODESIGN_IDENTITY "-" CACHE STRING "codesign identity for the installed MAGE.app")

# The Qt plugins that MAGE loads. macdeployqt would copy every plugin of every Qt module
# in use, and with them QtQuick, QtPdf and glib. libqoffscreen lets a packaged build start
# without a display, which the package checks use.
set(MAGE_QT_PLUGINS
    platforms/libqcocoa.dylib
    platforms/libqoffscreen.dylib
    styles/libqmacstyle.dylib
    iconengines/libqsvgicon.dylib
    imageformats/libqsvg.dylib
    imageformats/libqico.dylib
    imageformats/libqgif.dylib
    imageformats/libqjpeg.dylib
)

set(MAGE_BUNDLE_LOCALIZATIONS "")
foreach(code ${MAGE_LANGUAGES})
    string(REPLACE "_" "-" tag ${code})
    string(APPEND MAGE_BUNDLE_LOCALIZATIONS "\t\t<string>${tag}</string>\n")
endforeach()
set_target_properties(MAGE PROPERTIES
    MACOSX_BUNDLE_INFO_PLIST ${CMAKE_SOURCE_DIR}/packaging/macos/Info.plist.in
    MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION}
    MACOSX_BUNDLE_COPYRIGHT "Copyright (c) 2026 narumi. MIT License."
    INSTALL_RPATH @executable_path/../Frameworks
)

find_program(MAGE_MACDEPLOYQT macdeployqt HINTS ${MAGE_QT_BIN_DIR})

set(contents MAGE.app/Contents)
install(TARGETS MAGE BUNDLE DESTINATION .)
if(TARGET libmariadb)
    install(FILES $<TARGET_SONAME_FILE:libmariadb> DESTINATION ${contents}/Frameworks)
endif()
if(MAGE_SQLSERVER)
    install(FILES ${MAGE_FREETDS_LIBRARY} DESTINATION ${contents}/Frameworks)
endif()
foreach(plugin ${MAGE_QT_PLUGINS})
    get_filename_component(type ${plugin} DIRECTORY)
    install(FILES ${QT6_INSTALL_PREFIX}/${QT6_INSTALL_PLUGINS}/${plugin} DESTINATION ${contents}/PlugIns/${type})
endforeach()
install(FILES ${CMAKE_SOURCE_DIR}/packaging/macos/qt.conf DESTINATION ${contents}/Resources)
mage_install_qt_translations(${contents}/Resources/translations)
mage_install_licenses(${contents}/Resources/licenses)

install(CODE "
    execute_process(
        COMMAND ${CMAKE_SOURCE_DIR}/packaging/macos/deploy-bundle.sh
                \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/MAGE.app\"
                \"${MAGE_MACDEPLOYQT}\" \"${QT6_INSTALL_PREFIX}/${QT6_INSTALL_LIBS}\" \"${MAGE_CODESIGN_IDENTITY}\"
        COMMAND_ERROR_IS_FATAL ANY)
")

set(CPACK_GENERATOR DragNDrop)
set(CPACK_PACKAGE_FILE_NAME MAGE-${PROJECT_VERSION}-macos-${CMAKE_SYSTEM_PROCESSOR})
set(CPACK_DMG_VOLUME_NAME MAGE)
