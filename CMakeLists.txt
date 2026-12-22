cmake_minimum_required(VERSION 3.21)
project(the-line-core VERSION 1.2.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 6.5 REQUIRED COMPONENTS Core DBus Qml)
qt_standard_project_setup(REQUIRES 6.5)

qt_add_qml_module(thelinecore
    URI TheLine.Core
    VERSION 1.2
    PLUGIN_TARGET thelinecore
    OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/TheLine/Core
    SOURCES
        src/SystemSampler.h src/SystemSampler.cpp
        src/BacklightReader.h src/BacklightReader.cpp
        src/CavaReader.h src/CavaReader.cpp
        src/BluetoothAgent.h src/BluetoothAgent.cpp
)
target_include_directories(thelinecore PRIVATE src)
target_link_libraries(thelinecore PRIVATE Qt6::Core Qt6::DBus Qt6::Qml)
target_compile_options(thelinecore PRIVATE -Wall -Wextra)

# Where Qt looks for QML modules, as Qt itself says it (relative to the install prefix: lib/qt6/qml on Kira and Arch,
# lib/x86_64-linux-gnu/qt6/qml on Debian and Ubuntu). GNUInstallDirs' LIBDIR only gives the Debian one when the prefix is
# /usr at configure time, so `cmake --install --prefix /usr` landed in a folder Qt never reads there.
set(QML_DIR ${QT6_INSTALL_QML}/TheLine/Core)
# A plugin is loaded into a process that already has Qt: no run path of its own is needed (the one it got pointed at
# $ORIGIN/../lib64, which is nothing).
set_target_properties(thelinecore PROPERTIES INSTALL_RPATH "")
install(TARGETS thelinecore LIBRARY DESTINATION ${QML_DIR})
install(FILES ${CMAKE_BINARY_DIR}/TheLine/Core/qmldir
              ${CMAKE_BINARY_DIR}/TheLine/Core/thelinecore.qmltypes
        DESTINATION ${QML_DIR})

# Tests: SystemSampler against fixture /proc and hwmon trees (ctest, or build/tst_sampler)
option(THELINECORE_TESTS "Build the tests" OFF)
if(THELINECORE_TESTS)
    find_package(Qt6 6.5 REQUIRED COMPONENTS Test)
    enable_testing()
    qt_add_executable(tst_sampler tests/tst_sampler.cpp src/SystemSampler.cpp src/SystemSampler.h)
    target_include_directories(tst_sampler PRIVATE src)
    target_link_libraries(tst_sampler PRIVATE Qt6::Core Qt6::Qml Qt6::Test)
    add_test(NAME sampler COMMAND tst_sampler)
    qt_add_executable(tst_bluetoothagent tests/tst_bluetoothagent.cpp src/BluetoothAgent.cpp src/BluetoothAgent.h)
    target_include_directories(tst_bluetoothagent PRIVATE src)
    target_link_libraries(tst_bluetoothagent PRIVATE Qt6::Core Qt6::DBus Qt6::Qml Qt6::Test)
    add_test(NAME bluetoothagent COMMAND tst_bluetoothagent)
endif()

