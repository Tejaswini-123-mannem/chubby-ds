# Distributed under the OSI-approved BSD 3-Clause License.  See accompanying
# file Copyright.txt or https://cmake.org/licensing for details.

cmake_minimum_required(VERSION 3.31.6)

# Reject any attempt to use a toolchain file. We must not use one because
# we could be downloading it here. If the CMAKE_TOOLCHAIN_FILE environment
# variable is set, the cache variable will have been initialized from it.
unset(CMAKE_TOOLCHAIN_FILE CACHE)
unset(ENV{CMAKE_TOOLCHAIN_FILE})

# We name the project and the target for the ExternalProject_Add() call
# to something that will highlight to the user what we are working on if
# something goes wrong and an error message is produced.

project(chubby_raft-populate NONE)



include(ExternalProject)
ExternalProject_Add(chubby_raft-populate
                     "UPDATE_DISCONNECTED" "False" "DOWNLOAD_EXTRACT_TIMESTAMP" "FALSE" "EXTERNALPROJECT_INTERNAL_ARGUMENT_SEPARATOR" "URL" "https://codeload.github.com/cowsql/raft/tar.gz/refs/tags/v0.22.1" "URL_HASH" "SHA256=385f91a0b542ebe8b81c8f8500310dcd575fd028ea0cd2ede8807fa920dcf604"
                    SOURCE_DIR          "/home/tejaswini/Documents/distri/chubb-c++/build/_deps/chubby_raft-src"
                    BINARY_DIR          "/home/tejaswini/Documents/distri/chubb-c++/build/_deps/chubby_raft-build"
                    CONFIGURE_COMMAND   ""
                    BUILD_COMMAND       ""
                    INSTALL_COMMAND     ""
                    TEST_COMMAND        ""
                    USES_TERMINAL_DOWNLOAD  YES
                    USES_TERMINAL_UPDATE    YES
                    USES_TERMINAL_PATCH     YES
)


