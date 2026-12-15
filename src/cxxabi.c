// SPDX-License-Identifier: Apache-2.0
#include <stdlib.h>
void _ZdlPvm(void *pointer, size_t size);
[[noreturn]] void _ZSt24__throw_out_of_range_fmtPKcz(const char *format, ...);
void _ZdlPvm(void *pointer, size_t) { free(pointer); }
void _ZSt24__throw_out_of_range_fmtPKcz(const char *, ...) { abort(); }
