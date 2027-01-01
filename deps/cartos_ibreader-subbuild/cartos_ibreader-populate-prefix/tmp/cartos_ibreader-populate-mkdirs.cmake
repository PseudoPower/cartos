# Distributed under the OSI-approved BSD 3-Clause License.  See accompanying
# file LICENSE.rst or https://cmake.org/licensing for details.

cmake_minimum_required(VERSION ${CMAKE_VERSION}) # this file comes with cmake

# If CMAKE_DISABLE_SOURCE_CHANGES is set to true and the source directory is an
# existing directory in our source tree, calling file(MAKE_DIRECTORY) on it
# would cause a fatal error, even though it would be a no-op.
if(NOT EXISTS "/Users/han/projects/cartos/deps/cartos_ibreader-src")
  file(MAKE_DIRECTORY "/Users/han/projects/cartos/deps/cartos_ibreader-src")
endif()
file(MAKE_DIRECTORY
  "/Users/han/projects/cartos/deps/cartos_ibreader-build"
  "/Users/han/projects/cartos/deps/cartos_ibreader-subbuild/cartos_ibreader-populate-prefix"
  "/Users/han/projects/cartos/deps/cartos_ibreader-subbuild/cartos_ibreader-populate-prefix/tmp"
  "/Users/han/projects/cartos/deps/cartos_ibreader-subbuild/cartos_ibreader-populate-prefix/src/cartos_ibreader-populate-stamp"
  "/Users/han/projects/cartos/deps/cartos_ibreader-subbuild/cartos_ibreader-populate-prefix/src"
  "/Users/han/projects/cartos/deps/cartos_ibreader-subbuild/cartos_ibreader-populate-prefix/src/cartos_ibreader-populate-stamp"
)

set(configSubDirs )
foreach(subDir IN LISTS configSubDirs)
    file(MAKE_DIRECTORY "/Users/han/projects/cartos/deps/cartos_ibreader-subbuild/cartos_ibreader-populate-prefix/src/cartos_ibreader-populate-stamp/${subDir}")
endforeach()
if(cfgdir)
  file(MAKE_DIRECTORY "/Users/han/projects/cartos/deps/cartos_ibreader-subbuild/cartos_ibreader-populate-prefix/src/cartos_ibreader-populate-stamp${cfgdir}") # cfgdir has leading slash
endif()
