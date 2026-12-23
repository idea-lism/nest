#pragma once

#include "ustr.h"

int32_t ustr_validate_scalar(const uint8_t* data, size_t sz, uint8_t* marks);

int32_t ustr_validate(const uint8_t* data, size_t sz, uint8_t* marks);

int32_t ustr_size_naive(const char* s);
UstrByteSlice ustr_slice_bytes_naive(const char* s, int32_t cp_start, int32_t cp_end);
