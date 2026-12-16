// SPDX-License-Identifier: Apache-2.0
#include "migrate.h"
#include "decks.h"
#include "deck-state.h"
#include "route.h"
#include "service-state.h"
#include "../media/http/connection.h"
#include "../protocol/response-writer.h"
#include <stdatomic.h>
#include <stdio.h>
#include <threads.h>
enum phase { staging, pausing, detaching, starting };
enum method { get, patch };
struct migration {
 thrd_t worker;
 atomic_bool done, stopping;
 enum phase phase;
 bool ok;
 ws_reply *reply;
 webcurl_url url;
 jsonreply body;
 char route[80], node[sizeof("https://") + url_host_max + 9U], target[session_id_cap];
 char password[1025];
 char session[session_id_cap], guild[21];
 uint64_t source_rev, voice, seek, until;
 int64_t position;
};
static webcurl_bytes bytes(strview s) { return (webcurl_bytes){(const uint8_t *)s.data, s.size}; }
static bool status(ws_reply *reply, unsigned code, const char *body) {
 reply_send(reply, code, "application/json", body, strlen(body));
 return true;
}
static webcurl_result check_stop(const void *data) { return atomic_load_explicit(&((const migration *)data)->stopping, memory_order_relaxed) ? wc_timeout : wc_ok; }
static unsigned remote(migration *job, enum method method, jsonreply *body, int64_t until) {
 char host[url_host_max + 10U];
 size_t size;
 if(webcurl_url_authority(&job->url, host, sizeof(host), &size) != wc_ok) return 0;
 const webcurl_field fields[] = {{bytes(text_from("Host")), bytes((strview){host, size})},
                                 {bytes(text_from("Authorization")), bytes(text_from(job->password))},
                                 {bytes(text_from("Content-Type")), bytes(text_from("application/json"))},
                                 {bytes(text_from("Connection")), bytes(text_from("close"))}};
 const webcurl_request request = {.method = bytes(text_from(method == patch ? "PATCH" : "GET")),
                                  .target = bytes(text_from(job->url.target)),
                                  .fields = fields,
                                  .field_count = _Countof(fields),
                                  .body = method == patch ? bytes((strview){job->body.data, job->body.size}) : (webcurl_bytes){}};
 const media_web_check check = {.callback = check_stop, .context = job};
 web_transfer *http = nullptr;
 bool busy;
 webcurl_bytes chunk;
 webcurl_result rc = web_transfer_open(&job->url, &request, false, 256U * 1024U, &check, until, &busy, &http);
 while(rc == wc_ok) rc = web_transfer_step(http, &check, until, &chunk);
 unsigned code = rc == wc_headers ? web_transfer_head(http)->status : 0;
 if(body && code == 200) {
  while((rc = web_transfer_step(http, &check, until, &chunk)) == wc_body && append(body, (const char *)chunk.data, chunk.len)) {}
  if(rc != wc_done) code = 0;
 }
 web_transfer_free(http);
 return code;
}
static bool ready(const jsonreply *body, int64_t position) {
 yyjson_doc *doc = yyjson_read(body->data, body->size, 0);
 yyjson_val *root = yyjson_doc_get_root(doc), *state = yyjson_obj_get(root, "state");
 yyjson_val *at = yyjson_obj_get(state, "position");
 const bool playing = yyjson_is_obj(yyjson_obj_get(root, "track")) && yyjson_get_bool(yyjson_obj_get(state, "ready")) && yyjson_is_int(at) && yyjson_get_sint(at) > position;
 yyjson_doc_free(doc);
 return playing;
}
static int migrate_worker(void *data) {
 migration *job = data;
 const int64_t until = webcurl_now_ms() + 8000;
 if(job->phase == staging) {
  job->ok = remote(job, get, nullptr, until) == 404 && remote(job, patch, nullptr, until) == 200;
 } else if(remote(job, patch, nullptr, until) == 200) {
  while(webcurl_now_ms() < until && check_stop(job) == wc_ok) {
   jsonreply response = {};
   const unsigned code = remote(job, get, &response, until);
   job->ok = code == 200 && ready(&response, job->position);
   json_reply_free(&response);
   if(job->ok || code != 200) break;
   thrd_sleep(&(struct timespec){.tv_nsec = 250000000}, nullptr);
  }
 }
 atomic_store_explicit(&job->done, true, memory_order_release);
 return 0;
}
static bool launch(migration *job, enum phase phase) {
 job->phase = phase;
 job->ok = false;
 atomic_store_explicit(&job->done, false, memory_order_relaxed);
 return thrd_create(&job->worker, migrate_worker, job) == thrd_success;
}
static void dispose(migration **active) {
 migration *job = *active;
 json_reply_free(&job->body);
 reply_release(job->reply);
 free(job);
 *active = nullptr;
}
void migrate_stop(migration **active) {
 migration *job = *active;
 if(!job) return;
 if(job->phase == staging || job->phase == starting) {
  atomic_store_explicit(&job->stopping, true, memory_order_relaxed);
  thrd_join(job->worker, nullptr);
 }
 dispose(active);
}
static bool settings(jsonreply *b, const plr *p) {
 return lit(b, "{\"track\":{\"encoded\":") && string(b, p->encoded_track) && (!p->wanted_rendition.size || (lit(b, ",\"audioTrackId\":") && string(b, p->wanted_rendition))) &&
        (!p->user_data_json.size || (lit(b, ",\"userData\":") && append(b, p->user_data_json.data, p->user_data_json.size))) && lit(b, "},\"paused\":true,\"volume\":") &&
        signed_number(b, p->volume) && (!p->bitrate || (lit(b, ",\"bitrate\":") && signed_number(b, p->bitrate))) &&
        (p->filter_ramp < 0 || (lit(b, ",\"filterRamp\":") && signed_number(b, p->filter_ramp))) &&
        (p->seek_ramp < 0 || (lit(b, ",\"seekRamp\":") && signed_number(b, p->seek_ramp))) &&
        (p->pause_ramp < 0 || (lit(b, ",\"pauseRamp\":") && signed_number(b, p->pause_ramp))) && lit(b, ",\"audioLevels\":") && boolean(b, p->audio_levels) &&
        (!p->end_time_ms || (lit(b, ",\"endTime\":") && signed_number(b, p->end_time_ms))) &&
        (!p->next_encoded.size || (lit(b, ",\"nextTrack\":{\"encoded\":") && string(b, p->next_encoded) && byte(b, '}'))) && lit(b, ",\"filters\":") && append_filters(b, p) &&
        byte(b, '}');
}
static bool startup(jsonreply *b, const plr *p) {
 return lit(b, "{\"paused\":false,\"position\":") && signed_number(b, p->position_ms) && lit(b, ",\"voice\":{\"token\":") && string(b, p->voice.token) &&
        lit(b, ",\"endpoint\":") && string(b, p->voice.endpoint) && lit(b, ",\"sessionId\":") && string(b, p->voice.session_id) && lit(b, ",\"channelId\":") &&
        string(b, p->voice.channel_id) && lit(b, "}}");
}
static bool apply(Service *service, const migration *job, const char *method, const char *body) {
 const routerequest req = {
 .method = text_from(method), .path = text_from(job->route), .authorization = text_from(service->config->password), .body = body, .body_size = body ? strlen(body) : 0};
 route_reply res;
 const bool ok = service_http(service, &req, &res) && (res.status == 200 || res.status == 204);
 http_reply_free(&res);
 return ok;
}
static void complete_migration(migration **active, unsigned code, const char *body) {
 status((*active)->reply, code, body);
 dispose(active);
}
void migrate_tick(migration **active, Service *service, uint64_t now) {
 migration *job = *active;
 if(!job) return;
 if(job->phase == staging || job->phase == starting) {
  if(!atomic_load_explicit(&job->done, memory_order_acquire)) return;
  thrd_join(job->worker, nullptr);
  if(!job->ok) {
   complete_migration(active, 502,
                      job->phase == staging ? "{\"error\":\"destination rejected preparation, source unchanged\"}"
                                            : "{\"error\":\"destination did not confirm playback, source left paused\"}");
   return;
  }
 }
 const strview session = text_from(job->session), guild = text_from(job->guild);
 const plr *p = registry_peek(service->registry, session, guild, now);
 const bool cut = job->phase == detaching || job->phase == starting;
 if(!p || !p->has_track || p->src_rev != job->source_rev || p->seek_generation != job->seek || (cut ? p->has_voice : !p->has_voice || p->voice_gen != job->voice)) {
  complete_migration(active, 409, "{\"error\":\"source player changed during migration\"}");
  return;
 }
 if(job->phase == staging) {
  if(!apply(service, job, "PATCH", "{\"paused\":true}")) {
   complete_migration(active, 409, "{\"error\":\"could not pause source player\"}");
   return;
  }
  job->phase = pausing;
  job->until = now + 3000;
 } else if(job->phase == pausing) {
  if(p->playing && now < job->until) return;
  json_reply_free(&job->body);
  job->position = p->position_ms;
  if(p->playing || !startup(&job->body, p) || !apply(service, job, "PATCH", "{\"voice\":null}")) {
   complete_migration(active, 502, "{\"error\":\"could not disconnect source voice, source left paused\"}");
   return;
  }
  job->phase = detaching;
  job->until = now + 3000;
 } else if(job->phase == detaching) {
  const struct ServiceDeck *entry = deck_find(service, session, guild);
  if(entry && entry->deck && !deck_voice_closed(entry->deck)) {
   if(now >= job->until) complete_migration(active, 502, "{\"error\":\"could not disconnect source voice, source left paused\"}");
  } else if(!launch(job, starting)) complete_migration(active, 502, "{\"error\":\"could not start destination, source left paused\"}");
 } else {
  if(!apply(service, job, "DELETE", nullptr)) {
   complete_migration(active, 409, "{\"error\":\"destination resumed. could not remove paused source\"}");
   return;
  }
  jsonreply event = {};
  if(lit(&event, "{\"op\":\"event\",\"type\":\"PlayerMigratedEvent\",\"guildId\":") && string(&event, guild) && lit(&event, ",\"node\":") && string(&event, text_from(job->node)) &&
     lit(&event, ",\"sessionId\":") && string(&event, text_from(job->target)) && byte(&event, '}'))
   send_to_session(service, session, event.data, event.size);
  json_reply_free(&event);
  complete_migration(active, 204, "");
 }
}
bool migrate_route(migration **active, Service *service, const routerequest *req, ws_reply *reply, uint64_t now) {
 const strview path = req->path;
 if(!text_is(req->method, "POST")) {
  if(*active && path.size > 3 && (text_starts(path, "/v1/") || (lavalink && text_starts(path, "/v4/"))) &&
     text_is((strview){path.data + 3U, path.size - 3U}, (*active)->route + 3U) && (text_is(req->method, "PATCH") || text_is(req->method, "DELETE")) &&
     authorize(service, req->authorization))
   return status(reply, 409, "{\"error\":\"player migration in progress\"}");
  return false;
 }
 const size_t suffix = sizeof("/migrate") - 1U;
 if(path.size <= 3U + suffix || !text_is((strview){path.data + path.size - suffix, suffix}, "/migrate") ||
    (!text_starts(path, "/v1/") && (!lavalink || !text_starts(path, "/v4/"))))
  return false;
 strview session, guild;
 if(!route_player((strview){path.data + 3U, path.size - 3U - suffix}, &session, &guild)) return false;
 if(!authorize(service, req->authorization)) return status(reply, 401, "{\"error\":\"Unauthorized\"}");
 if(*active) return status(reply, 409, "{\"error\":\"migration in progress\"}");
 const plr *p = registry_peek(service->registry, session, guild, now);
 if(!p) return status(reply, 404, "{\"error\":\"unknown player\"}");
 if(!p->has_track || !p->has_voice || p->paused || !p->playing || !p->track.seekable || p->track.stream)
  return status(reply, 409, "{\"error\":\"player must be playing a seekable track\"}");
 migration *job = calloc(1, sizeof(*job));
 if(!job) return status(reply, 500, "{}");
 yyjson_doc *doc = yyjson_read(req->body, req->body_size, 0);
 yyjson_val *root = yyjson_doc_get_root(doc), *node = yyjson_obj_get(root, "node"), *target = yyjson_obj_get(root, "sessionId"), *password = yyjson_obj_get(root, "password");
 const char *node_text = yyjson_get_str(node), *target_text = yyjson_get_str(target), *pass_text = yyjson_get_str(password);
 const size_t node_size = yyjson_get_len(node), target_size = yyjson_get_len(target), pass_size = yyjson_get_len(password);
 bool valid = node_text && node_size < sizeof(job->node) && strlen(node_text) == node_size && webcurl_url_parse(bytes((strview){node_text, node_size}), &job->url) &&
              job->url.tls && !strcmp(job->url.target, "/") && session_id_valid(target_text, target_size) && pass_text && pass_size < sizeof(job->password) &&
              strcspn(pass_text, "\r\n") == pass_size;
 if(valid) {
  memcpy(job->node, node_text, node_size);
  memcpy(job->target, target_text, target_size);
  memcpy(job->password, pass_text, pass_size);
 }
 yyjson_doc_free(doc);
 if(!valid) {
  free(job);
  return status(reply, 400, "{\"error\":\"expected an https node, sessionId and password\"}");
 }
 memcpy(job->route, path.data, path.size - suffix);
 memcpy(job->session, session.data, session.size);
 memcpy(job->guild, guild.data, guild.size);
 job->source_rev = p->src_rev;
 job->voice = p->voice_gen;
 job->seek = p->seek_generation;
 snprintf(job->url.target, sizeof(job->url.target), "%.3s/sessions/%s/players/%s", job->route, job->target, job->guild);
 if(!settings(&job->body, p) || !reply_retain(reply)) {
  json_reply_free(&job->body);
  free(job);
  return status(reply, 500, "{}");
 }
 job->reply = reply;
 *active = job;
 if(!launch(job, staging)) complete_migration(active, 503, "{\"error\":\"could not prepare migration\"}");
 return true;
}
