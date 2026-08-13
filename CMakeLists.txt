cmake_minimum_required(VERSION 3.22)

project(hwi-qr VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_BUILD_WITH_INSTALL_RPATH ON)

option(HWI_QR_BUILD_TESTS "Build hwi-qr tests" ON)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(Dependencies)

add_library(hwi_qr_core
    src/account.cpp
    src/account.h
    src/descriptor.cpp
    src/descriptor.h
    src/profile_store.cpp
    src/profile_store.h
    src/psbt.cpp
    src/psbt.h
    src/ur_codec.cpp
    src/ur_codec.h
)
target_include_directories(hwi_qr_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(hwi_qr_core
    PUBLIC Qt6::Core
    PRIVATE bc_ur
)
target_compile_options(hwi_qr_core PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion)

add_executable(hwi-qr
    src/main.cpp
    src/qr_dialog.cpp
    src/qr_dialog.h
)
target_link_libraries(hwi-qr PRIVATE
    hwi_qr_core
    Qt6::Concurrent
    Qt6::Multimedia
    Qt6::Widgets
    ZXing::ZXing
    QRencode::QRencode
)
if(UNIX AND NOT APPLE AND TARGET Qt6::QXcbIntegrationPlugin)
    # Static Qt builds do not automatically retain a desktop platform plugin.
    target_link_libraries(hwi-qr PRIVATE Qt6::QXcbIntegrationPlugin)
endif()

target_compile_options(hwi-qr PRIVATE -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion)

install(TARGETS hwi-qr RUNTIME DESTINATION bin)

if(HWI_QR_BUILD_TESTS)
    find_package(Qt6 6.5 REQUIRED COMPONENTS Test)
    enable_testing()
    add_executable(hwi-qr-tests tests/test_main.cpp)
    target_link_libraries(hwi-qr-tests PRIVATE hwi_qr_core Qt6::Test)
    add_test(NAME hwi-qr-tests COMMAND hwi-qr-tests)

    add_executable(hwi-qr-camera-fixture tests/camera_fixture.cpp)
    target_link_libraries(hwi-qr-camera-fixture PRIVATE hwi_qr_core Qt6::Core QRencode::QRencode)
endif()
