// SPDX-License-Identifier: Apache-2.0
#include "queue.h"
#include <stddefer.h>
#include "send.h"
#include "transport-state.h"
#include "../timing.h"
voice_result voice_send_frame(VoiceTransport *transport, encoded_frame frame) {
 if(!transport || !frame.opus || !frame.opus_length || frame.opus_length > 4096) return voice_bad_arg;
 bool queue_was_empty, deadline_moved = false;
 {
  mtx_lock(&transport->queue_mutex);
  defer mtx_unlock(&transport->queue_mutex);
  if(!atomic_load_explicit(&transport->started, memory_order_acquire) || atomic_load_explicit(&transport->stop_requested, memory_order_acquire)) return voice_shutdown;
  if(transport->paused || !atomic_load_explicit(&transport->ready, memory_order_acquire)) return voice_not_ready;
  queue_was_empty = frameq_count(&transport->frames) == 0;
  if(!frameq_push(&transport->frames, frame)) return voice_congestion;
  ++transport->counts.admitted;
  if(transport->next_frame_ns > transport->frame_slot_ns) {
   const int64_t admitted_at = monotonic_ns();
   const bool recent_slot = transport->frame_slot_ns != 0 && transport->frame_slot_ns >= admitted_at - frame_spacing_ns;
   const bool buffered_resume = !recent_slot && !queue_was_empty && !atomic_load_explicit(&transport->awaiting_dave, memory_order_acquire);
   const int64_t lead = media_phase_ns(buffered_resume ? admitted_at : time_add_sat(admitted_at, frame_spacing_ns));
   const int64_t earliest_frame = recent_slot && transport->frame_slot_ns < lead ? transport->frame_slot_ns : lead;
   deadline_moved = transport->next_frame_ns > earliest_frame;
   if(deadline_moved) transport->next_frame_ns = earliest_frame;
  }
 }
 if(queue_was_empty || deadline_moved) wake_serve(transport);
 return voice_ok;
}
void voice_guard_refill(VoiceTransport *transport, unsigned int duration_ms) {
 mtx_lock(&transport->queue_mutex);
 transport->refill_streak = -1 - (int)(duration_ms / (frame_spacing_ns / 1'000'000));
 mtx_unlock(&transport->queue_mutex);
}
void voice_clear_queue(VoiceTransport *transport) {
 if(!transport) return;
 mtx_lock(&transport->queue_mutex);
 const size_t queued = frameq_count(&transport->frames);
 frameq_clear(&transport->frames);
 transport->refill_streak = 0;
 transport->counts.discarded += queued;
 mtx_unlock(&transport->queue_mutex);
 wake_serve(transport);
 voice_link_notify(transport);
}
void voice_set_paused(VoiceTransport *transport, bool paused) {
 if(!transport) return;
 mtx_lock(&transport->send_mutex);
 mtx_lock(&transport->queue_mutex);
 const bool changed = transport->paused != paused;
 if(changed) {
  transport->paused = paused;
  transport->refill_streak = 0;
 }
 mtx_unlock(&transport->queue_mutex);
 mtx_unlock(&transport->send_mutex);
 if(!changed) return;
 wake_serve(transport);
 voice_link_notify(transport);
}
queuestate voice_link_queue(const VoiceTransport *transport) {
 if(!transport) return (queuestate){};
 VoiceTransport *mut_link = (VoiceTransport *)transport;
 mtx_lock(&mut_link->queue_mutex);
 defer mtx_unlock(&mut_link->queue_mutex);
 return (queuestate){.buffered = frameq_count(&transport->frames) + (transport->sending_frame ? 1 : 0), .ready = atomic_load_explicit(&transport->ready, memory_order_acquire)};
}
framestats voice_frame_counts(VoiceTransport *transport, size_t *buffered, stutterlog *report) {
 mtx_lock(&transport->queue_mutex);
 *buffered = frameq_count(&transport->frames) + transport->sending_frame;
 const framestats snapshot = transport->counts;
 if(report) *report = stutter_take(&transport->stutter);
 mtx_unlock(&transport->queue_mutex);
 return snapshot;
}
stutterlog voice_stutter_flush(VoiceTransport *transport) {
 if(!transport) return (stutterlog){};
 mtx_lock(&transport->send_mutex);
 mtx_lock(&transport->queue_mutex);
 stutter_reset(&transport->stutter);
 transport->counts.first_media_ns = 0;
 for(size_t i = 0; i < transport->frames.count; ++i) transport->frames.frames[(transport->frames.head + i) % frameq_cap].observe = false;
 const stutterlog report = stutter_take(&transport->stutter);
 mtx_unlock(&transport->queue_mutex);
 mtx_unlock(&transport->send_mutex);
 return report;
}
bool voice_has_audio(const VoiceTransport *transport) {
 if(!transport) return false;
 VoiceTransport *mut_link = (VoiceTransport *)transport;
 mtx_lock(&mut_link->queue_mutex);
 defer mtx_unlock(&mut_link->queue_mutex);
 return frameq_count(&transport->frames) != 0 || transport->sending_frame;
}
