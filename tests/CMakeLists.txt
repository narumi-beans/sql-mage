find_package(Qt6 REQUIRED COMPONENTS Test)

qt_add_executable(tst_e2e tst_e2e.cpp ${CMAKE_SOURCE_DIR}/resources/mage.qrc)
target_link_libraries(tst_e2e PRIVATE mage_ui Qt6::Test)
add_test(NAME tst_e2e COMMAND tst_e2e)
set_tests_properties(tst_e2e PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)

# Menu bar, About, licences and settings, driven through the real windows.
qt_add_executable(tst_shell tst_shell.cpp ${CMAKE_SOURCE_DIR}/resources/mage.qrc)
target_link_libraries(tst_shell PRIVATE mage_ui Qt6::Test)
add_test(NAME tst_shell COMMAND tst_shell)
set_tests_properties(tst_shell PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)

# tst_sqlite runs the bundled SQLite on temporary files; it needs no server.
# tst_postgres needs MAGE_TEST_POSTGRES=host:port:user:password[:database].
# tst_sqlserver needs MAGE_TEST_SQLSERVER=host:port:user:password[:database].
foreach(name tst_core tst_db tst_sqlite tst_postgres tst_sqlserver)
    qt_add_executable(${name} ${name}.cpp)
    target_link_libraries(${name} PRIVATE mage_core Qt6::Test)
    add_test(NAME ${name} COMMAND ${name})
endforeach()

# SSH tunnel tests: needs its own main() so the binary can act as the ssh askpass helper.
qt_add_executable(tst_ssh tst_ssh.cpp)
target_link_libraries(tst_ssh PRIVATE mage_core Qt6::Test)
add_test(NAME tst_ssh COMMAND tst_ssh)

# Uses the real OS credential store; skipped unless MAGE_TEST_KEYCHAIN=1.
qt_add_executable(tst_keychain tst_keychain.cpp)
target_link_libraries(tst_keychain PRIVATE mage_core Qt6::Test)
add_test(NAME tst_keychain COMMAND tst_keychain)

# The real windows on an SQLite file; needs no server.
qt_add_executable(tst_sqlite_ui tst_sqlite_ui.cpp ${CMAKE_SOURCE_DIR}/resources/mage.qrc)
target_link_libraries(tst_sqlite_ui PRIVATE mage_ui Qt6::Test)
add_test(NAME tst_sqlite_ui COMMAND tst_sqlite_ui)
set_tests_properties(tst_sqlite_ui PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)
