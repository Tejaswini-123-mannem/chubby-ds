cmake_minimum_required(VERSION 3.16)
project(Chubby LANGUAGES CXX)
include(CTest)

add_executable(lock_demo lock_demo.cpp)
add_executable(session_demo session_demo.cpp)
add_executable(resource_write resource_write.cpp)
add_executable(fencing_demo fencing_demo.cpp)
set_target_properties(lock_demo session_demo resource_write fencing_demo PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED YES
    CXX_EXTENSIONS NO
)
if(BUILD_TESTING)
    add_test(NAME lock_demo COMMAND lock_demo)
    add_test(NAME session_demo COMMAND session_demo)
endif()

option(CHUBBY_BUILD_REPLICAS "Build the three-replica coordination service" OFF)
if(CHUBBY_BUILD_REPLICAS)
    enable_language(C)
    include(FetchContent)
    if(POLICY CMP0135)
        cmake_policy(SET CMP0135 NEW)
    endif()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(LIBUV REQUIRED IMPORTED_TARGET libuv)
    find_package(Threads REQUIRED)

    FetchContent_Declare(chubby_raft
        URL https://codeload.github.com/cowsql/raft/tar.gz/refs/tags/v0.22.1
        URL_HASH SHA256=385f91a0b542ebe8b81c8f8500310dcd575fd028ea0cd2ede8807fa920dcf604
    )
    FetchContent_MakeAvailable(chubby_raft)
    set(raft_build_source "${CMAKE_CURRENT_BINARY_DIR}/raft-source")
    file(COPY "${chubby_raft_SOURCE_DIR}/include" "${chubby_raft_SOURCE_DIR}/src"
         DESTINATION "${raft_build_source}")
    set(enable_v0 yes)
    # Upstream uses C-only anonymous types inside the ABI assertions.
    # Keep the assertions enabled for the compiled C library.
    file(READ "${chubby_raft_SOURCE_DIR}/include/raft.h.in" raft_header)
    string(REPLACE "#if defined(RAFT__LEGACY_no)\n#define RAFT__ASSERT_COMPATIBILITY"
                   "#if defined(RAFT__LEGACY_no) || defined(__cplusplus)\n#define RAFT__ASSERT_COMPATIBILITY"
                   raft_header "${raft_header}")
    string(CONFIGURE "${raft_header}" raft_header @ONLY)
    file(WRITE "${raft_build_source}/include/raft.h" "${raft_header}")
    file(GLOB raft_sources "${raft_build_source}/src/*.c")
    list(FILTER raft_sources EXCLUDE REGEX "/fixture[.]c$")
    add_library(chubby_raft STATIC ${raft_sources})
    target_compile_definitions(chubby_raft PRIVATE _GNU_SOURCE V0_ENABLED HAVE_LINUX_AIO_ABI_H=1)
    target_include_directories(chubby_raft PUBLIC "${raft_build_source}/include")
    target_link_libraries(chubby_raft PUBLIC PkgConfig::LIBUV)

    set(CHUBBY_HEADER_DIR "${CMAKE_CURRENT_BINARY_DIR}/headers" CACHE PATH
        "Directory for the pinned HTTP and JSON headers")
    file(MAKE_DIRECTORY "${CHUBBY_HEADER_DIR}")
    function(chubby_header name url hash)
        set(destination "${CHUBBY_HEADER_DIR}/${name}")
        if(EXISTS "${destination}")
            file(SHA256 "${destination}" existing_hash)
            if(existing_hash STREQUAL hash)
                return()
            endif()
        endif()
        file(DOWNLOAD "${url}" "${destination}" EXPECTED_HASH "SHA256=${hash}"
             TLS_VERIFY ON TIMEOUT 60)
    endfunction()
    chubby_header(httplib.h
        https://raw.githubusercontent.com/yhirose/cpp-httplib/v0.18.7/httplib.h
        4770f8ea3d3fcd27b0b713c783d9b53bce3baddbd5adad13714011df96142526)
    chubby_header(json.hpp
        https://raw.githubusercontent.com/nlohmann/json/v3.11.3/single_include/nlohmann/json.hpp
        9bea4c8066ef4a1c206b2be5a36302f8926f7fdc6087af5d20b417d0cf103ea6)

    add_executable(chubby_replica replica.cpp)
    add_executable(chubby_cli chubby_cli.cpp)
    add_executable(lock_workload lock_workload.cpp)
    foreach(target chubby_replica chubby_cli lock_workload)
        target_compile_features(${target} PRIVATE cxx_std_17)
        target_include_directories(${target} SYSTEM PRIVATE "${CHUBBY_HEADER_DIR}")
    endforeach()
    target_link_libraries(chubby_replica PRIVATE chubby_raft Threads::Threads)
    target_link_libraries(chubby_cli PRIVATE Threads::Threads)
    target_link_libraries(lock_workload PRIVATE Threads::Threads)

    if(BUILD_TESTING)
        find_package(Python3 QUIET COMPONENTS Interpreter)
        if(Python3_Interpreter_FOUND)
            function(chubby_scenario name)
                add_test(NAME ${name}
                    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/replica_demo.py"
                            $<TARGET_FILE:chubby_replica> ${ARGN})
                set_tests_properties(${name} PROPERTIES RUN_SERIAL TRUE TIMEOUT 60)
            endfunction()
            chubby_scenario(replica_recovery)
            chubby_scenario(replica_leases --leases)
            chubby_scenario(replica_files --files)
            chubby_scenario(replica_partition --partition)
            chubby_scenario(replica_fencing --fencing-writer $<TARGET_FILE:resource_write>)
        endif()
    endif()
endif()
