#pragma once

[[noreturn]] void assert_fail(const char* condition, const char* file, int line);

#define assert(condition) ((condition) ? (void)0 : assert_fail(#condition, __FILE__, __LINE__))
