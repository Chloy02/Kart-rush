// Spike-only shim. mingw-w64's C headers define NULL as 0LL in C++ on Win64, and upstream's
// REQUIRE(ptr != NULL) in Tests_RecastFilter.cpp then fails to compile under Catch2.
// Pull in every header first, then make NULL a real null pointer and include the test unchanged.
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "catch2/catch_amalgamated.hpp"
#include "Recast.h"
#include "RecastAlloc.h"
#undef NULL
#define NULL nullptr
#include "Recast/Tests_RecastFilter.cpp"
