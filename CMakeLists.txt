cmake_minimum_required(VERSION 3.21)
project(the-line-core VERSION 1.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Qml)
qt_standard_project_setup(REQUIRES 6.5)

qt_add_qml_module(thelinecore
    URI TheLine.Core
    VERSION 1.1
    PLUGIN_TARGET thelinecore
    OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/TheLine/Core
    SOURCES
        src/SystemSampler.h src/SystemSampler.cpp
        src/BacklightReader.h src/BacklightReader.cpp
        src/CavaReader.h src/CavaReader.cpp
)
target_include_directories(thelinecore PRIVATE src)
target_link_libraries(thelinecore PRIVATE Qt6::Core Qt6::Qml)
target_compile_options(thelinecore PRIVATE -Wall -Wextra)

set(QML_DIR ${CMAKE_INSTALL_LIBDIR}/qt6/qml/TheLine/Core)
install(TARGETS thelinecore LIBRARY DESTINATION ${QML_DIR})
install(FILES ${CMAKE_BINARY_DIR}/TheLine/Core/qmldir
              ${CMAKE_BINARY_DIR}/TheLine/Core/thelinecore.qmltypes
        DESTINATION ${QML_DIR})
