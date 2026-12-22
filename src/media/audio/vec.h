// SPDX-License-Identifier: Apache-2.0
#pragma once
typedef float f2 [[gnu::vector_size(8)]];
typedef float f4 [[gnu::vector_size(16)]];
typedef float f8 [[gnu::vector_size(32)]];
static inline f8 load8(const void *p) {
 f8 v;
 __builtin_memcpy_inline(&v, p, sizeof v);
 return v;
}
static inline void store8(void *p, f8 v) { __builtin_memcpy_inline(p, &v, sizeof v); }
static inline float sum8(f8 v) {
 const f4 four = __builtin_shufflevector(v, v, 0, 1, 2, 3) + __builtin_shufflevector(v, v, 4, 5, 6, 7), two = four + __builtin_shufflevector(four, four, 2, 3, -1, -1);
 return two[0] + two[1];
}
static inline void turn4(f8 *v) {
 const f8 a = __builtin_shufflevector(v[0], v[1], 0, 8, 1, 9, 4, 12, 5, 13), b = __builtin_shufflevector(v[0], v[1], 2, 10, 3, 11, 6, 14, 7, 15);
 const f8 c = __builtin_shufflevector(v[2], v[3], 0, 8, 1, 9, 4, 12, 5, 13), d = __builtin_shufflevector(v[2], v[3], 2, 10, 3, 11, 6, 14, 7, 15);
 v[0] = __builtin_shufflevector(a, c, 0, 1, 8, 9, 4, 5, 12, 13);
 v[1] = __builtin_shufflevector(a, c, 2, 3, 10, 11, 6, 7, 14, 15);
 v[2] = __builtin_shufflevector(b, d, 0, 1, 8, 9, 4, 5, 12, 13);
 v[3] = __builtin_shufflevector(b, d, 2, 3, 10, 11, 6, 7, 14, 15);
}
static inline void turn2(f8 *v) {
 const f8 a = __builtin_shufflevector(v[0], v[1], 0, 1, 8, 9, 4, 5, 12, 13), b = __builtin_shufflevector(v[0], v[1], 2, 3, 10, 11, 6, 7, 14, 15);
 const f8 c = __builtin_shufflevector(v[2], v[3], 0, 1, 8, 9, 4, 5, 12, 13), d = __builtin_shufflevector(v[2], v[3], 2, 3, 10, 11, 6, 7, 14, 15);
 v[0] = __builtin_shufflevector(a, c, 0, 1, 2, 3, 8, 9, 10, 11);
 v[1] = __builtin_shufflevector(b, d, 0, 1, 2, 3, 8, 9, 10, 11);
 v[2] = __builtin_shufflevector(a, c, 4, 5, 6, 7, 12, 13, 14, 15);
 v[3] = __builtin_shufflevector(b, d, 4, 5, 6, 7, 12, 13, 14, 15);
}
