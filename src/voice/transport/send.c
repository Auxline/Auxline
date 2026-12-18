// SPDX-License-Identifier: Apache-2.0
#include "send.h"
#include "byte-order.h"
#include "../timing.h"
static atomic_uint_fast64_t packets_sent, packets_lost;
packettotals voice_packet_totals(void) {
 return (packettotals){atomic_load_explicit(&packets_sent, memory_order_relaxed), atomic_load_explicit(&packets_lost, memory_order_relaxed)};
}
static udp_send_result fail_send(VoiceTransport *transport, voice_retry_error failure) {
 if(failure == retry_bad_nonce) transport->nonce_unusable = true;
 request_retry(transport, failure);
 return send_fatal_error;
}
static udp_send_result send_encrypted(VoiceTransport *transport, const uint8_t *opus, size_t opus_length, int64_t rtp_ns) {
 if(transport->udp == voice_bad_udp || !transport->udp_key_ready || !transport->dave || !dave_send_ready(transport->dave) || !opus_length || opus_length > 4096)
  return send_fatal_error;
 if(!nonces_ready(&transport->nonce_history)) return fail_send(transport, retry_bad_nonce);
 uint8_t packet[rtp_header_bytes + 4096UL + 16U + 16UL + sizeof(uint32_t)];
 size_t enc_length = 0;
 if(!dave_encrypt_opus(transport->dave, transport->ssrc, opus, opus_length, packet + rtp_header_bytes, &enc_length)) return fail_send(transport, retry_dave_error);
 if(transport->rtp_clock_ns) {
  const int64_t elapsed = rtp_ns - transport->rtp_clock_ns;
  if(elapsed >= frame_spacing_ns * 2) {
   const uint32_t missed = (uint32_t)((elapsed + frame_spacing_ns / 2) / frame_spacing_ns - 1);
   transport->rtp_timestamp += missed * framesamples;
  }
 }
 transport->rtp_clock_ns = rtp_ns;
 packet[0] = 0x80;
 packet[1] = 0x78;
 write_be16(packet + 2, transport->rtp_sequence);
 write_be32(packet + 4, transport->rtp_timestamp);
 write_be32(packet + 8, transport->ssrc);
 ++transport->rtp_sequence;
 transport->rtp_timestamp += framesamples;
 uint32_t nonce_counter = 0;
 if(!nonces_next(&transport->nonce_history, &nonce_counter)) return fail_send(transport, retry_bad_nonce);
 size_t packet_size = 0;
 if(!encrypt_rtp(transport->aead_context, transport->cipher, packet, enc_length, nonce_counter, &packet_size)) return fail_send(transport, retry_crypto_error);
 return udp_send_datagram(transport->udp, packet, packet_size);
}
void voice_send_frames(VoiceTransport *transport, int64_t now_ns, int64_t *queued_by_ns) {
 if(!atomic_load_explicit(&transport->ready, memory_order_acquire) || !transport->udp_key_ready || !transport->dave) return;
 const bool awaiting = atomic_load_explicit(&transport->awaiting_dave, memory_order_acquire);
 if(!awaiting && (!dave_send_ready(transport->dave) || transport->speak_refresh_pending)) return;
 bool notify = false, wake = false, speaking_stop = false, reconnect = false;
 mtx_lock(&transport->send_mutex);
 mtx_lock(&transport->queue_mutex);
 if(transport->paused || !atomic_load_explicit(&transport->ready, memory_order_acquire)) goto done;
 const size_t queued = transport->frames.count;
 if(awaiting) {
  if(queued && now_ns >= transport->next_frame_ns && frameq_drop(&transport->frames)) {
   ++transport->counts.clocked_no_key;
   atomic_fetch_add_explicit(&packets_lost, 1, memory_order_relaxed);
   const int64_t due = transport->next_frame_ns != 0 ? transport->next_frame_ns : media_phase_ns(now_ns);
   int64_t next = time_add_sat(due, frame_spacing_ns);
   if(next < now_ns - frame_spacing_ns) next = media_phase_ns(time_add_sat(now_ns, frame_spacing_ns));
   transport->frame_slot_ns = next;
   transport->next_frame_ns = transport->frame_slot_ns;
   notify = true;
  }
  goto done;
 }
 if(!transport->speaking && queued) {
  if(!transport->speaking_pending) {
   wake = queue_speaking(transport, true, speaking_start);
   transport->speaking_pending = wake;
   if(wake) transport->silence_left = 0;
  }
  goto done;
 }
 if(transport->speaking_pending || now_ns < transport->next_frame_ns) goto done;
 const int64_t scheduled_ns = transport->next_frame_ns != 0 ? transport->next_frame_ns : media_phase_ns(now_ns);
 const queuedframe frame = frameq_pop(&transport->frames);
 const bool has_media = frame.opus != nullptr;
 if(!has_media) {
  if(transport->speaking && !transport->last_packet_ns) {
   speaking_stop = transport->stop_speaking;
   transport->speaking = false;
   transport->speak_refresh_dirty = false;
   transport->silence_left = 0;
   notify = true;
   goto done;
  }
  if(!transport->silence_left && transport->speaking && transport->last_packet_ns > 0 && now_ns - transport->last_packet_ns >= INT64_C(250'000'000)) {
   transport->silence_left = 5;
   transport->next_frame_ns = now_ns;
  }
  if(!transport->silence_left) goto done;
 }
 transport->sending_frame = true;
 mtx_unlock(&transport->queue_mutex);
 const uint8_t *opus = has_media ? frame.opus : (const uint8_t[]){0xfc, 0xff, 0xfe};
 const size_t opus_length = has_media ? frame.opus_length : 3;
 const int64_t next_ns = time_add_sat(scheduled_ns, frame_spacing_ns);
 const bool resync = next_ns < now_ns - frame_spacing_ns;
 const int64_t rtp_ns = has_media && !resync ? scheduled_ns : now_ns;
 const udp_send_result result = send_encrypted(transport, opus, opus_length, rtp_ns);
 if(result == udp_send_sent) transport->last_packet_ns = now_ns;
 reconnect = send_budget_retry(&transport->udp_send_budget, result);
 mtx_lock(&transport->queue_mutex);
 transport->sending_frame = false;
 const size_t remaining = transport->frames.count;
 if(!has_media || result != udp_send_sent || !remaining || now_ns - scheduled_ns >= frame_spacing_ns) {
  if(transport->refill_streak > 0) transport->refill_streak = 0;
 } else if(transport->refill_streak < 16) {
  ++transport->refill_streak;
 }
 const unsigned int refill_at = transport->refill_streak == 16 ? 2 : 4;
 notify = !has_media || result != udp_send_sent || !transport->counts.local_sent || remaining <= refill_at;
 if(has_media) {
  frameq_recycle(&transport->frames, frame);
  if(result == udp_send_sent) {
   if(frame.observe) {
    if(!transport->counts.first_media_ns) transport->counts.first_media_ns = now_ns;
    stutter_sent(&transport->stutter, now_ns, frame.position_ms);
   } else stutter_reset(&transport->stutter);
   ++transport->counts.local_sent;
   atomic_fetch_add_explicit(&packets_sent, 1, memory_order_relaxed);
   transport->silence_left = 0;
  } else {
   ++transport->counts.send_failed;
   atomic_fetch_add_explicit(&packets_lost, 1, memory_order_relaxed);
  }
 } else if(result == udp_send_sent) {
  if(transport->silence_left > 0) --transport->silence_left;
  if(!transport->silence_left) {
   speaking_stop = transport->stop_speaking;
   transport->speaking = false;
   transport->speak_refresh_dirty = false;
  }
 }
 const int64_t slot_ns = resync ? media_phase_ns(time_add_sat(now_ns, frame_spacing_ns)) : next_ns;
 transport->frame_slot_ns = slot_ns;
 if(result == udp_send_sent && has_media && !remaining) transport->next_frame_ns = time_add_sat(now_ns, INT64_C(250'000'000));
 else transport->next_frame_ns = slot_ns;
 if(result == udp_send_sent && has_media && remaining && !transport->speak_refresh_pending && !transport->speak_refresh_dirty) *queued_by_ns = slot_ns;
done:
 mtx_unlock(&transport->queue_mutex);
 mtx_unlock(&transport->send_mutex);
 if(wake) wake_serve(transport);
 if(reconnect) request_retry(transport, retry_udp_link);
 if(speaking_stop) (void)queue_speaking(transport, false, control_none);
 if(notify) voice_link_notify(transport);
}
