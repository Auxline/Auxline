// SPDX-License-Identifier: Apache-2.0
#include <stddefer.h>
#include "lyrics.h"
#include "../media/internal/source-url.h"
#include "../protocol/response-writer.h"
#include "../sources/fetch-body.h"
#include "../sources/json.h"
#include "../sources/search-internal.h"
#include "route.h"
#include "webcurl.h"
#include "log/log.h"
#include <errno.h>
#include <inttypes.h>
#include <stdatomic.h>
#include <stdio.h>
#include <threads.h>
#include <stdlib.h>
typedef struct lyricsjob {
 struct lyricsjob *next;
 ws_reply *response;
 DecodedTrack *track;
 char url[ref_max_bytes + 1U];
 size_t url_size;
 uint64_t id;
 unsigned int status;
 lyrics_data data;
} lyricsjob;
struct LyricsRuntime {
 thrd_t workers[8];
 size_t started;
 mtx_t mutex;
 cnd_t ready;
 atomic_bool stopping;
 int64_t next_request_ms;
 lyricsjob *head;
 lyricsjob **tail;
 lyricsjob *completed;
 size_t pending;
 uint64_t next_id;
};
static void send_json(ws_reply *response, unsigned int status, const char *body, size_t size) { (void)reply_send(response, status, "application/json", body, size); }
static void send_text(ws_reply *response, unsigned int status, const char *body) { send_json(response, status, body, strlen(body)); }
static bool cancelled(void *context) {
 const LyricsRuntime *runtime = context;
 return atomic_load_explicit(&runtime->stopping, memory_order_acquire);
}
static strview lyrics_artist(const trackref *track) {
 strview artist = {track->author.data, track->author.size};
 const size_t n = sizeof(" - Topic") - 1U;
 if(artist.size > n && text_is_ci((strview){artist.data + artist.size - n, n}, " - Topic")) artist.size -= n;
 return artist;
}
static bool build_url(const trackref *track, char *url, size_t capacity, size_t *length) {
 if(track->stream || !track->title.size || !track->author.size || track->length_ms < 1000 || track->length_ms > 3'600'000) return false;
 char duration[32];
 const int n = snprintf(duration, sizeof(duration), "&duration=%" PRId64, (track->length_ms + 500) / 1000);
 *length = 0;
 return search_append(url, capacity, length, "https://lrclib.net/api/get?track_name=", sizeof("https://lrclib.net/api/get?track_name=") - 1U) &&
        url_append_encoded(url, capacity, length, track->title) && search_append(url, capacity, length, "&artist_name=", sizeof("&artist_name=") - 1U) &&
        url_append_encoded(url, capacity, length, lyrics_artist(track)) && n > 0 && (size_t)n < sizeof(duration) && search_append(url, capacity, length, duration, (size_t)n);
}
static unsigned int parse_lyrics(const trackref *track, const char *data, size_t size, lyricsjob *job) {
 yyjson_doc *doc = yyjson_read(data, size, 0);
 if(!doc) return 502;
 yyjson_val *root = yyjson_doc_get_root(doc);
 const unsigned int status = yyjson_is_obj(root) ? lyrics_format(root, track->length_ms, &job->data, job->id != 0) : 502;
 yyjson_doc_free(doc);
 return status;
}
static int64_t retry_delay(const char *header) {
 if(*header >= '0' && *header <= '9') {
  char *end;
  errno = 0;
  const unsigned long long seconds = strtoull(header, &end, 10);
  if(errno == ERANGE || seconds > (unsigned long long)INT64_MAX / 1000U) return INT64_MAX;
  if(!*end) return (int64_t)seconds * 1000;
 }
 return 60000;
}
static void load(LyricsRuntime *runtime, lyricsjob *job) {
 const int64_t started_ms = webcurl_now_ms();
 const trackref *track = decoded_view(job->track);
 char retry_after[64] = "";
 const strview app_id_header = text_from("Lrclib-App-Id: pkXsiZ-nVM17wsgIsb2it7LSNKO4fW9Tgal983Yusfg");
 const fetch_request request = {
 .url = {job->url, job->url_size},
 .allowed_host = {"lrclib.net", sizeof("lrclib.net") - 1U},
 .user_agent = {useragent, sizeof(useragent) - 1U},
 .response_limit = 512U * 1024U,
 .timeout_ms = 4000,
 .connect_timeout_ms = 3000,
 .headers = &app_id_header,
 .header_count = 1,
 .is_cancelled = cancelled,
 .cancel_context = runtime,
 .retry_after = retry_after,
 .retry_after_capacity = sizeof(retry_after),
 };
 HttpReply *body = nullptr;
 long code = 0;
 const media_result result = sources_fetch(&request, &body, &code, nullptr);
 if(code == 429 || code == 503 || retry_after[0]) {
  const int64_t delay = retry_delay(retry_after);
  const int64_t now = webcurl_now_ms();
  const int64_t until = now < 0 || delay > INT64_MAX - now ? INT64_MAX : now + delay;
  mtx_lock(&runtime->mutex);
  if(until > runtime->next_request_ms) runtime->next_request_ms = until;
  mtx_unlock(&runtime->mutex);
 }
 job->status = 502;
 if(!cancelled(runtime) && result == result_ok) {
  if(code == 200) job->status = parse_lyrics(track, (const char *)reply_data(body), reply_size(body), job);
  else if(code == 404) job->status = 204;
  else if(code == 429 || code == 503) job->status = 503;
 }
 const int64_t ms = webcurl_now_ms() - started_ms;
 const bool slow = job->status == 200 && ms >= 1000;
 if(slow || log_enabled(log_debug)) {
  log_line(slow ? log_warn : log_debug, "lyrics", "%slrclib · %.*s · %.*s · %s · %s", slow ? "slow · " : "", (int)track->author.size, track->author.data, (int)track->title.size,
           track->title.data,
           job->status == 200   ? "matched"
           : job->status == 204 ? "no match"
                                : "failed",
           log_ms(ms).text);
 }
 reply_free(body);
}
static lyricsjob *pop(lyricsjob **head) {
 lyricsjob *job = *head;
 if(job) *head = job->next;
 return job;
}
static void job_free(lyricsjob *job) {
 free(job->track);
 if(job->response) reply_release(job->response);
 lyrics_data_free(&job->data);
 free(job);
}
static void send_job(lyricsjob *job) {
 if(job->status == 200) send_json(job->response, 200, job->data.body.data, job->data.body.size);
 else if(job->status == 204) send_json(job->response, 204, nullptr, 0);
 else send_text(job->response, job->status, "{\"error\":\"lyrics provider unavailable\"}");
}
static int worker(void *context) {
 LyricsRuntime *runtime = context;
 mtx_lock(&runtime->mutex);
 while(!cancelled(runtime)) {
  lyricsjob *job = pop(&runtime->head);
  if(!job) {
   cnd_wait(&runtime->ready, &runtime->mutex);
   continue;
  }
  if(!runtime->head) runtime->tail = &runtime->head;
  const bool cooling_down = webcurl_now_ms() < runtime->next_request_ms;
  mtx_unlock(&runtime->mutex);
  if(cooling_down) job->status = 503;
  else load(runtime, job);
  if(job->response && !cancelled(runtime)) send_job(job);
  mtx_lock(&runtime->mutex);
  if(job->id && !cancelled(runtime)) {
   job->next = runtime->completed;
   runtime->completed = job;
  } else {
   --runtime->pending;
   job_free(job);
  }
 }
 mtx_unlock(&runtime->mutex);
 return 0;
}
LyricsRuntime *lyrics_create(void) {
 LyricsRuntime *runtime = calloc(1, sizeof(*runtime));
 if(!runtime) return nullptr;
 runtime->tail = &runtime->head;
 atomic_init(&runtime->stopping, false);
 mtx_init(&runtime->mutex, mtx_plain);
 cnd_init(&runtime->ready);
 for(; runtime->started < _Countof(runtime->workers); ++runtime->started) {
  if(thrd_create(&runtime->workers[runtime->started], worker, runtime) != thrd_success) {
   lyrics_free(runtime);
   return nullptr;
  }
 }
 return runtime;
}
void lyrics_stop(LyricsRuntime *runtime) {
 if(!runtime || cancelled(runtime)) return;
 mtx_lock(&runtime->mutex);
 atomic_store_explicit(&runtime->stopping, true, memory_order_release);
 cnd_broadcast(&runtime->ready);
 mtx_unlock(&runtime->mutex);
 for(size_t i = 0; i < runtime->started; ++i) thrd_join(runtime->workers[i], nullptr);
}
void lyrics_free(LyricsRuntime *runtime) {
 if(!runtime) return;
 lyrics_stop(runtime);
 lyricsjob *job;
 while((job = pop(&runtime->head))) job_free(job);
 while((job = pop(&runtime->completed))) job_free(job);
 cnd_destroy(&runtime->ready);
 mtx_destroy(&runtime->mutex);
 free(runtime);
}
static unsigned int submit(LyricsRuntime *runtime, strview encoded, ws_reply *response, uint64_t *id) {
 if(cancelled(runtime)) return 503;
 lyricsjob *job = calloc(1, sizeof(*job));
 if(!job) return 503;
 defer if(job) job_free(job);
 if(track_decode(encoded, &job->track) != codec_ok) return 400;
 if(!build_url(decoded_view(job->track), job->url, sizeof(job->url), &job->url_size)) return 204;
 mtx_lock(&runtime->mutex);
 defer mtx_unlock(&runtime->mutex);
 if(webcurl_now_ms() < runtime->next_request_ms) return 503;
 if(runtime->pending >= 256) return 429;
 if(response && !reply_retain(response)) return 503;
 job->response = response;
 job->id = !response ? ++runtime->next_id : 0;
 *id = job->id;
 *runtime->tail = job;
 runtime->tail = &job->next;
 ++runtime->pending;
 job = nullptr;
 cnd_signal(&runtime->ready);
 return 200;
}
uint64_t lyrics_submit(LyricsRuntime *runtime, strview encoded) {
 uint64_t id = 0;
 const unsigned int status = submit(runtime, encoded, nullptr, &id);
 return status == 200 ? id : status == 429 ? 0 : UINT64_MAX;
}
uint64_t lyrics_take(LyricsRuntime *runtime, lyrics_data *out) {
 mtx_lock(&runtime->mutex);
 lyricsjob *job = pop(&runtime->completed);
 uint64_t id = 0;
 if(job) {
  --runtime->pending;
  id = job->id;
  *out = job->data;
  job->data = (lyrics_data){};
  job_free(job);
 }
 mtx_unlock(&runtime->mutex);
 return id;
}
void lyrics_load(LyricsRuntime *runtime, strview query, ws_reply *response) {
 char encoded[encoded_limit];
 size_t size;
 uint64_t id;
 const unsigned int status = route_track(query, "track", encoded, sizeof(encoded), &size) ? submit(runtime, (strview){encoded, size}, response, &id) : 400;
 switch(status) {
 case 200: break;
 case 204: send_json(response, 204, nullptr, 0); break;
 case 400: send_text(response, 400, "{\"error\":\"invalid encoded track\"}"); break;
 case 429: send_text(response, 429, "{\"error\":\"lyrics lookup busy\"}"); break;
 default: send_text(response, 503, "{\"error\":\"lyrics provider unavailable\"}"); break;
 }
}
