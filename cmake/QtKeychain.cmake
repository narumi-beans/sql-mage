# Builds QtKeychain (BSD-3-Clause) as a static library and exposes it as MAGE::QtKeychain.
# It is fetched rather than taken from the system so that every platform ships the same version
# and no extra runtime library has to be bundled.

include(FetchContent)

set(MAGE_QTKEYCHAIN_TAG 0.18.0 CACHE STRING "QtKeychain git tag")

# QtKeychain's options read these as normal variables (CMP0077). The previous values are
# restored afterwards so MAGE's own BUILD_SHARED_LIBS and BUILD_TESTING are unaffected.
set(_mage_qtkeychain_options
    BUILD_SHARED_LIBS=OFF BUILD_TESTING=OFF BUILD_WITH_QT5=OFF
    BUILD_TRANSLATIONS=OFF BUILD_TEST_APPLICATION=OFF BUILD_QTQUICK_DEMO=OFF)
if(UNIX AND NOT APPLE)
    # Without libsecret's headers QtKeychain still reaches KWallet over D-Bus.
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(MAGE_LIBSECRET QUIET libsecret-1>=0.18.0)
    endif()
    if(MAGE_LIBSECRET_FOUND)
        list(APPEND _mage_qtkeychain_options LIBSECRET_SUPPORT=ON)
    else()
        list(APPEND _mage_qtkeychain_options LIBSECRET_SUPPORT=OFF)
        message(WARNING "libsecret-1 not found: the credential store will only work with KWallet")
    endif()
endif()
foreach(_option IN LISTS _mage_qtkeychain_options)
    string(REPLACE "=" ";" _pair ${_option})
    list(GET _pair 0 _name)
    list(GET _pair 1 _value)
    if(DEFINED ${_name})
        set(_mage_saved_${_name} "${${_name}}")
    endif()
    set(${_name} ${_value})
endforeach()
set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)

FetchContent_Declare(qtkeychain
    GIT_REPOSITORY https://github.com/frankosterfeld/qtkeychain.git
    GIT_TAG ${MAGE_QTKEYCHAIN_TAG}
    GIT_SHALLOW TRUE
    EXCLUDE_FROM_ALL)
FetchContent_MakeAvailable(qtkeychain)

foreach(_option IN LISTS _mage_qtkeychain_options)
    string(REPLACE "=" ";" _pair ${_option})
    list(GET _pair 0 _name)
    if(DEFINED _mage_saved_${_name})
        set(${_name} "${_mage_saved_${_name}}")
        unset(_mage_saved_${_name})
    else()
        unset(${_name})
    endif()
endforeach()
unset(CMAKE_POLICY_DEFAULT_CMP0077)

# The generated export header expects this for a static build (dllimport otherwise on Windows).
target_compile_definitions(qt6keychain PUBLIC QT6KEYCHAIN_STATIC_DEFINE)
set_target_properties(qt6keychain PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)

add_library(MAGE::QtKeychain INTERFACE IMPORTED)
target_link_libraries(MAGE::QtKeychain INTERFACE qt6keychain)
message(STATUS "QtKeychain: bundled ${MAGE_QTKEYCHAIN_TAG}")
