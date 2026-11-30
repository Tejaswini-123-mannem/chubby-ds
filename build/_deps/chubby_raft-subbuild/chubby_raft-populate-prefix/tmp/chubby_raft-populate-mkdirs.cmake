# Distributed under the OSI-approved BSD 3-Clause License.  See accompanying
# file Copyright.txt or https://cmake.org/licensing for details.

cmake_minimum_required(VERSION ${CMAKE_VERSION}) # this file comes with cmake

# If CMAKE_DISABLE_SOURCE_CHANGES is set to true and the source directory is an
# existing directory in our source tree, calling file(MAKE_DIRECTORY) on it
# would cause a fatal error, even though it would be a no-op.
if(NOT EXISTS "/home/tejaswini/Documents/distri/chubb-c++/build/_deps/chubby_raft-src")
  file(MAKE_DIRECTORY "/home/tejaswini/Documents/distri/chubb-c++/build/_deps/chubby_raft-src")
endif()
file(MAKE_DIRECTORY
  "/home/tejaswini/Documents/distri/chubb-c++/build/_deps/chubby_raft-build"
  "/home/tejaswini/Documents/distri/chubb-c++/build/_deps/chubby_raft-subbuild/chubby_raft-populate-prefix"
  "/home/tejaswini/Documents/distri/chubb-c++/build/_deps/chubby_raft-subbuild/chubby_raft-populate-prefix/tmp"
  "/home/tejaswini/Documents/distri/chubb-c++/build/_deps/chubby_raft-subbuild/chubby_raft-populate-prefix/src/chubby_raft-populate-stamp"
  "/home/tejaswini/Documents/distri/chubb-c++/build/_deps/chubby_raft-subbuild/chubby_raft-populate-prefix/src"
  "/home/tejaswini/Documents/distri/chubb-c++/build/_deps/chubby_raft-subbuild/chubby_raft-populate-prefix/src/chubby_raft-populate-stamp"
)

set(configSubDirs )
foreach(subDir IN LISTS configSubDirs)
    file(MAKE_DIRECTORY "/home/tejaswini/Documents/distri/chubb-c++/build/_deps/chubby_raft-subbuild/chubby_raft-populate-prefix/src/chubby_raft-populate-stamp/${subDir}")
endforeach()
if(cfgdir)
  file(MAKE_DIRECTORY "/home/tejaswini/Documents/distri/chubb-c++/build/_deps/chubby_raft-subbuild/chubby_raft-populate-prefix/src/chubby_raft-populate-stamp${cfgdir}") # cfgdir has leading slash
endif()
