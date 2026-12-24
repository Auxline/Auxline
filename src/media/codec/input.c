// SPDX-License-Identifier: Apache-2.0
#include "input.h"
mediastatus iocheck(const mediain *input) { return gaveup(input->cancel) ? cancelled : mediaok; }
mediastatus ioexact(mediain *input, uint8_t *buffer, size_t count) {
 while(count) {
  size_t n;
  const mediastatus status = input->ops->read(input, buffer, count, &n);
  if(status != mediaok) return status == mediaeof ? badmedia : status;
  buffer += n;
  count -= n;
 }
 return mediaok;
}
void inputfree(mediain *input) {
 if(input) input->ops->destroy(input);
}
