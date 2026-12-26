// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../media/media.h"
#include "writer.h"
#include "jval.h"
fltset fltnone(void);
const char *readflt(const jval *filters, unsigned allowed, fltset *out);
void addflt(json *b, const fltset *v);
