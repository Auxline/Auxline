// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "media.h"
typedef struct inops {
 mediastatus (*read)(void *input, uint8_t *buffer, size_t cap, size_t *read);
 const uint8_t *(*borrow)(void *input, size_t *available);
 mediastatus (*seek)(void *input, uint64_t position);
 mediastatus (*size)(void *input, uint64_t *size);
 mediastatus (*segments)(void *input, const uint64_t **ends, size_t *count);
 mediastatus (*segment)(void *input, size_t segment, const uint8_t **data, size_t *size);
 void (*prefetch)(void *input, size_t segment);
 void (*destroy)(void *input);
} inops;
struct mediain {
 const inops *ops;
 stopflag *cancel;
 uint64_t position;
 int64_t deadline_ns;
};
mediastatus iocheck(const mediain *input);
mediastatus ioexact(mediain *input, uint8_t *buffer, size_t count);
static inline mediastatus ioseek(mediain *input, uint64_t position) { return input->ops->seek(input, position); }
