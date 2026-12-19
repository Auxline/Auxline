// SPDX-License-Identifier: Apache-2.0
#include "media-input.h"
#include "clock.h"
enum { idle, opening, active };
static iorc check_deadline(uint64_t deadline_mono_ns) { return deadline_mono_ns && mono_now_ns() >= deadline_mono_ns ? io_timeout : io_ok; }
static iorc check_context(const media_input *input) {
 iorc status = check_deadline(input->deadline_ns);
 if(status != io_ok) return status;
 if(cancel_wanted(input->cancel)) return io_cancelled;
 return input->ops->check ? input->ops->check(input->context) : io_ok;
}
media_input *input_init(media_input *input, void *context, const in_ops *ops) {
 atomic_init(&input->references, 1);
 atomic_init(&input->phase, idle);
 input->context = context;
 input->ops = ops;
 return input;
}
bool in_is_segmented(const media_input *input) { return input->ops->segments != nullptr; }
bool in_is_seekable(const media_input *input) { return in_is_segmented(input) || (input->ops->can_seek && input->ops->can_seek(input->context)); }
void input_retain(media_input *input) { atomic_fetch_add_explicit(&input->references, 1, memory_order_relaxed); }
void input_release(media_input *input) {
 if(!input || atomic_fetch_sub_explicit(&input->references, 1, memory_order_acq_rel) != 1) return;
 input->ops->destroy(input->context);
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
 if(input->ops->begin_operation) input->ops->begin_operation(input->context);
 status = check_context(input);
 if(status != io_ok) in_end_op(input);
 else atomic_store_explicit(&input->phase, active, memory_order_release);
 return status;
}
void in_end_op(media_input *input) {
 if(input->ops->cancel && cancel_wanted(input->cancel)) input->ops->cancel(input->context);
 atomic_store_explicit(&input->phase, idle, memory_order_release);
 input_release(input);
}
iorc media_input_check(const media_input *input) {
 if(atomic_load_explicit(&input->phase, memory_order_acquire) != active) return io_invalid_state;
 return check_context(input);
}
static iorc recheck(const media_input *input, iorc status) { return status == io_ok ? media_input_check(input) : status; }
static iorc view_status(const media_input *input, iorc status) { return cancel_wanted(input->cancel) ? io_cancelled : recheck(input, status); }
iorc io_view_read(const media_input *input, uint8_t *buffer, size_t capacity, size_t *read) {
 *read = 0;
 if(!capacity) return io_ok;
 iorc status = media_input_check(input);
 if(status != io_ok) return status;
 size_t amount = 0;
 status = input->ops->read(input->context, buffer, capacity, &amount);
 if(status == io_eof && !amount) {
  const iorc ready = media_input_check(input);
  if(ready != io_ok) status = ready;
 }
 if(cancel_wanted(input->cancel)) return io_cancelled;
 if(amount > capacity || (status == io_ok) != (amount != 0)) return io_failure;
 status = recheck(input, status);
 if(status == io_ok) *read = amount;
 return status;
}
iorc io_view_seek(const media_input *input, uint64_t position) {
 const iorc status = media_input_check(input);
 if(status != io_ok) return status;
 return view_status(input, input->ops->seek(input->context, position));
}
iorc io_view_tell(const media_input *input, uint64_t *position) {
 const iorc status = media_input_check(input);
 if(status == io_ok) *position = input->position;
 return status;
}
static iorc input_size(const media_input *input, uint64_t *size, bool view) {
 *size = 0;
 iorc status = media_input_check(input);
 if(status != io_ok) return status;
 status = input->ops->size ? input->ops->size(input->context, size) : io_ok;
 status = view ? view_status(input, status) : recheck(input, status);
 if(status != io_ok) *size = 0;
 return status;
}
iorc media_input_size(const media_input *input, uint64_t *size) { return input_size(input, size, false); }
iorc io_view_size(const media_input *input, uint64_t *size) { return input_size(input, size, true); }
iorc io_view_borrow(const media_input *input, size_t count, const uint8_t **data) {
 *data = nullptr;
 if(!input->ops->borrow || atomic_load_explicit(&input->references, memory_order_acquire) != 2) return io_ok;
 const iorc status = media_input_check(input);
 if(status != io_ok) return status;
 *data = input->ops->borrow(input->context, count);
 return *data ? media_input_check(input) : io_ok;
}
iorc io_view_segments(const media_input *input, const uint64_t **end_us, size_t *count) {
 const iorc status = media_input_check(input);
 if(status != io_ok) return status;
 return recheck(input, input->ops->segments(input->context, end_us, count));
}
iorc io_view_segment(const media_input *input, size_t segment, const uint8_t **data, size_t *size) {
 const iorc status = media_input_check(input);
 if(status != io_ok) return status;
 return recheck(input, input->ops->segment(input->context, segment, data, size));
}
void io_view_prefetch(const media_input *input, size_t segment, bool retain_only) {
 if(retain_only || media_input_check(input) == io_ok) input->ops->prefetch_segment(input->context, segment, retain_only);
}
