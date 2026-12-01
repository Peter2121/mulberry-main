# Mulberry builds litehtml as C++20, like its own code
# (ASYNC-HARMONIZATION-PLAN.md, task H0).  litehtml's CMakeLists.txt sets
# CXX_STANDARD 17 on its target, which CMAKE_CXX_STANDARD does not override.
# This file, given to CMake as CMAKE_PROJECT_litehtml_INCLUDE by
# Libraries/Makefile.in, runs after litehtml's project() command and changes
# the property once the directory has been processed, so the litehtml
# submodule stays unchanged.  Needs CMake 3.19 or later.
cmake_language(DEFER CALL set_target_properties litehtml PROPERTIES CXX_STANDARD 20)
