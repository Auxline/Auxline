// SPDX-License-Identifier: Apache-2.0
#include "media-input.h"
#include "clock.h"
#include <stdlib.h>
#include <string.h>
enum { idle, opening, active };
static iorc check_deadline(uint64_t deadline_mono_ns) {
 uint64_t now_ns;
 if(!deadline_mono_ns) return io_ok;
 if(!mono_now_ns(&now_ns)) return io_failure;
 return now_ns >= deadline_mono_ns ? io_timeout : io_ok;
}
static iorc check_context(const media_input *input) {
 iorc status = check_deadline(input->deadline_ns);
 if(status != io_ok) return status;
 if(cancel_wanted(input->cancel)) return io_cancelled;
 return input->ops.check ? input->ops.check(input->context) : io_ok;
}
iorc input_create(void *context, const in_ops *ops, media_input **out) {
 media_input *input = calloc(1, sizeof(*input));
 if(!input) return io_oom;
 atomic_init(&input->references, 1);
 atomic_init(&input->phase, idle);
 input->context = context;
 input->ops = *ops;
 *out = input;
 return io_ok;
}
bool in_is_segmented(const media_input *input) { return input->ops.segments != nullptr; }
bool in_is_seekable(const media_input *input) {
 if(in_is_segmented(input)) return true;
 if(!input->ops.seek) return false;
 return !input->ops.can_seek || input->ops.can_seek(input->context);
}
void input_retain(media_input *input) { atomic_fetch_add_explicit(&input->references, 1, memory_order_relaxed); }
void input_release(media_input *input) {
 if(!input || atomic_fetch_sub_explicit(&input->references, 1, memory_order_acq_rel) != 1) return;
 input->ops.destroy(input->context);
 free(input);
}
static void cancel_input(void *opaque) {
 media_input *input = opaque;
 input->ops.cancel(input->context);
}
iorc in_begin_op(media_input *input, cancel_token *cancel, uint64_t deadline_ns) {
 iorc status = check_deadline(deadline_ns);
 if(status != io_ok) return status;
 if(cancel_wanted(cancel)) return io_cancelled;
 unsigned char phase = idle;
 if(!atomic_compare_exchange_strong_explicit(&input->phase, &phase, opening, memory_order_acq_rel, memory_order_acquire)) return io_busy;
 input_retain(input);
 input->cancel = cancel;
 input->deadline_ns = deadline_ns;
 if(cancel && input->ops.cancel) cancel_subscribe(cancel, cancel_input, input, &input->subscription);
 if(input->ops.begin_operation) status = input->ops.begin_operation(input->context, cancel, deadline_ns);
 if(status == io_ok) status = check_context(input);
 if(status != io_ok) in_end_op(input);
 else atomic_store_explicit(&input->phase, active, memory_order_release);
 return status;
}
void in_end_op(media_input *input) {
 cancel_unsubscribe(&input->subscription);
 if(input->ops.end_operation) input->ops.end_operation(input->context);
 atomic_store_explicit(&input->phase, idle, memory_order_release);
 input_release(input);
}
iorc media_input_check(media_input *input) {
 if(atomic_load_explicit(&input->phase, memory_order_acquire) != active) return io_invalid_state;
 return check_context(input);
}
iorc media_input_read(media_input *input, uint8_t *buffer, size_t capacity, size_t *read) {
 iorc read_status;
 *read = 0;
 iorc status = media_input_check(input);
 if(status != io_ok || !capacity) return status;
 if(!input->ops.read) return io_no_source;
 read_status = input->ops.read(input->context, buffer, capacity, read);
 if(*read > capacity || (read_status == io_ok) != (*read != 0)) {
  *read = 0;
  return io_failure;
 }
 if(read_status == io_ok || read_status == io_eof) {
  status = media_input_check(input);
  if(status != io_ok) {
   *read = 0;
   return status;
  }
 }
 return read_status;
}
iorc media_input_size(media_input *input, uint64_t *size, bool *known) {
 *size = 0;
 *known = false;
 iorc status = media_input_check(input);
 if(status != io_ok) return status;
 if(!input->ops.size) return media_input_check(input);
 status = input->ops.size(input->context, size, known);
 if(status == io_ok) {
  if(!*known) *size = 0;
  status = media_input_check(input);
 }
 if(status != io_ok) {
  *size = 0;
  *known = false;
 }
 return status;
}
static iorc view_read(void *opaque, uint8_t *buffer, size_t capacity, size_t *read) {
 media_input *input = opaque;
 if(!input->ops.read) return io_no_source;
 iorc status = input->ops.read(input->context, buffer, capacity, read);
 if(status == io_eof && !*read) {
  const iorc readiness = media_input_check(input);
  if(readiness != io_ok) status = readiness;
 }
 if(cancel_wanted(input->cancel)) {
  *read = 0;
  return io_cancelled;
 }
 return status;
}
static iorc view_seek(void *opaque, uint64_t position) {
 media_input *input = opaque;
 const iorc status = !input->ops.seek ? io_no_source : input->ops.seek(input->context, position);
 return cancel_wanted(input->cancel) ? io_cancelled : status;
}
static iorc view_tell(void *opaque, uint64_t *position) {
 media_input *input = opaque;
 *position = 0;
 const iorc status = !input->ops.tell ? io_no_source : input->ops.tell(input->context, position);
 return cancel_wanted(input->cancel) ? io_cancelled : status;
}
static iorc view_size(void *opaque, uint64_t *size, bool *known) {
 media_input *input = opaque;
 const iorc status = !input->ops.size ? io_ok : input->ops.size(input->context, size, known);
 return cancel_wanted(input->cancel) ? io_cancelled : status;
}
static iorc view_check(void *opaque) { return media_input_check(opaque); }
static iorc view_borrow(void *opaque, size_t count, const uint8_t **data) {
 media_input *input = opaque;
 *data = nullptr;
 if(atomic_load_explicit(&input->references, memory_order_acquire) != 2) return io_ok;
 const iorc status = view_check(input);
 if(status != io_ok) return status;
 *data = input->ops.borrow(input->context, count);
 return *data ? view_check(input) : io_ok;
}
static iorc view_segments(void *opaque, const uint64_t **end_us, size_t *count) {
 media_input *input = opaque;
 iorc status = view_check(input);
 if(status != io_ok) return status;
 status = input->ops.segments(input->context, end_us, count);
 return status == io_ok ? view_check(input) : status;
}
static iorc view_segment(void *opaque, size_t segment, const uint8_t **data, size_t *size) {
 media_input *input = opaque;
 iorc status = view_check(input);
 if(status != io_ok) return status;
 status = input->ops.segment(input->context, segment, data, size);
 return status == io_ok ? view_check(input) : status;
}
static void view_prefetch(void *opaque, size_t segment, bool retain_only) {
 media_input *input = opaque;
 if(retain_only || view_check(input) == io_ok) input->ops.prefetch_segment(input->context, segment, retain_only);
}
ioref in_borrow_io(media_input *input) {
 return (ioref){
 .context = input,
 .read = view_read,
 .seek = view_seek,
 .tell = view_tell,
 .size = view_size,
 .check = view_check,
 .borrow = input->ops.borrow ? view_borrow : nullptr,
 .segments = input->ops.segments != nullptr ? view_segments : nullptr,
 .segment = input->ops.segment != nullptr ? view_segment : nullptr,
 .prefetch_segment = input->ops.prefetch_segment != nullptr ? view_prefetch : nullptr,
 };
}
