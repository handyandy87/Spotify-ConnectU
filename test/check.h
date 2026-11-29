// The checks every test file in here shares: a line for each, a count of failures.

#pragma once

#include <cstdio>
#include <string>

inline int failures = 0;

inline void check(bool ok, const char* what, const std::string& detail = { })
{
    printf("%s %s%s%s\n", ok ? "PASS" : "FAIL", what, detail.empty() ? "" : ": ", detail.c_str());
    if (!ok)
        ++failures;
}
