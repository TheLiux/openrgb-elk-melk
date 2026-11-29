cmake_minimum_required(VERSION 3.16)
project(OpenRGBElkBledomPlugin LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_AUTOMOC ON)
find_package(Qt6 REQUIRED COMPONENTS Core Widgets Bluetooth)
set(OPENRGB_SOURCE_DIR "" CACHE PATH "Path to OpenRGB 1.x source")
if(NOT EXISTS "${OPENRGB_SOURCE_DIR}/OpenRGBPluginInterface.h")
    message(FATAL_ERROR "Set OPENRGB_SOURCE_DIR to the OpenRGB 1.x source directory")
endif()

add_library(OpenRGBElkBledomPlugin MODULE plugin.cpp)
target_include_directories(OpenRGBElkBledomPlugin PRIVATE
    "${OPENRGB_SOURCE_DIR}"
    "${OPENRGB_SOURCE_DIR}/RGBController"
    "${OPENRGB_SOURCE_DIR}/dependencies/json")
target_link_libraries(OpenRGBElkBledomPlugin PRIVATE Qt6::Core Qt6::Widgets Qt6::Bluetooth)
set_target_properties(OpenRGBElkBledomPlugin PROPERTIES PREFIX "")
