cmake_minimum_required(VERSION 3.16)
project(EthRpcUiBackendTests LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Core RemoteObjects Test)

# The backend's own source, built against fakes of the SDK the builder generates (fakes/).
add_library(backend STATIC
    ../../src/eth_rpc_ui_backend.h
    ../../src/eth_rpc_ui_backend.cpp)
qt6_add_repc_sources(backend ../../src/eth_rpc_ui.rep)
# fakes/ first: it stands in for the generated logos_sdk.h. The binary dir has the repc header.
target_include_directories(backend BEFORE PUBLIC fakes ../../src ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(backend PUBLIC Qt6::Core Qt6::RemoteObjects)

foreach(test deliver_test unload_test routing_test)
    add_executable(${test} ${test}.cpp)
    target_link_libraries(${test} PRIVATE backend Qt6::Test)
endforeach()
