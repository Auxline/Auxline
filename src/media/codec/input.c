// SPDX-License-Identifier: Apache-2.0
#include "input.h"
#include "clock.h"
mediastatus iocheck(const mediain *input) {
 if(gaveup(input->cancel)) return cancelled;
 return input->deadline_ns && mono_ns() >= input->deadline_ns ? timedout : mediaok;
}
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
