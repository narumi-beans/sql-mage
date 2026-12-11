# Windows: one folder with MAGE.exe, the Qt DLLs and plugins, libmariadb.dll, FreeTDS with OpenSSL and the MSVC
# runtime, packed as a ZIP and as an NSIS installer. NOT VERIFIED on a Windows machine yet.

find_program(MAGE_WINDEPLOYQT windeployqt HINTS ${MAGE_QT_BIN_DIR})

install(TARGETS MAGE RUNTIME DESTINATION .)
if(TARGET libmariadb)
    install(FILES $<TARGET_FILE:libmariadb> DESTINATION .)
endif()
if(MAGE_SQLSERVER)
    install(FILES ${MAGE_FREETDS_LIBRARY} ${MAGE_OPENSSL_DLLS} DESTINATION .)
endif()
mage_install_licenses(licenses)
# windeployqt would merge the catalogues into qt_<code>.qm, but Translations.cpp loads qtbase_<code>.qm.
mage_install_qt_translations(translations)

# The MSVC runtime DLLs go next to MAGE.exe, so that no separate vc_redist has to run.
set(CMAKE_INSTALL_SYSTEM_RUNTIME_DESTINATION .)
include(InstallRequiredSystemLibraries)

install(CODE "
    execute_process(
        COMMAND \"${MAGE_WINDEPLOYQT}\" --release --no-compiler-runtime --no-translations
                \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/MAGE.exe\"
        COMMAND_ERROR_IS_FATAL ANY)
")

set(CPACK_GENERATOR "ZIP;NSIS")
# The licence page of the installer.
set(CPACK_RESOURCE_FILE_LICENSE ${CMAKE_SOURCE_DIR}/LICENSE)
set(CPACK_PACKAGE_FILE_NAME MAGE-${PROJECT_VERSION}-windows-x64)
set(CPACK_PACKAGE_INSTALL_DIRECTORY MAGE)
# The Start menu shortcut. CPack looks for the executable in bin/ unless told otherwise.
set(CPACK_PACKAGE_EXECUTABLES "MAGE;MAGE")
set(CPACK_NSIS_EXECUTABLES_DIRECTORY .)
set(CPACK_NSIS_PACKAGE_NAME MAGE)
# Name and version in "Apps & features".
set(CPACK_NSIS_DISPLAY_NAME "MAGE ${PROJECT_VERSION}")
set(CPACK_NSIS_INSTALLED_ICON_NAME MAGE.exe)
set(CPACK_NSIS_MUI_ICON ${CMAKE_SOURCE_DIR}/resources/platform/mage.ico)
set(CPACK_NSIS_MUI_UNIICON ${CMAKE_SOURCE_DIR}/resources/platform/mage.ico)
set(CPACK_NSIS_URL_INFO_ABOUT ${MAGE_HOMEPAGE})
set(CPACK_NSIS_HELP_LINK ${MAGE_HOMEPAGE}/issues)
set(CPACK_NSIS_ENABLE_UNINSTALL_BEFORE_INSTALL ON)
set(CPACK_NSIS_MANIFEST_DPI_AWARE ON)
