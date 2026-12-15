// SPDX-License-Identifier: Apache-2.0
#include "grow.h"
#include "clients.h"
#include "decks.h"
#include "lyrics-live.h"
#include "log/log.h"
#include "service-state.h"
#include "../protocol/responses.h"
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
struct ServiceClient {
 char session_id[session_id_cap];
 void *connection;
 bool v1;
};
struct HeldEvent {
 struct HeldEvent *next;
 char session_id[session_id_len];
 char *data;
 size_t size;
};
static size_t client_index(const Service *service, strview session_id) {
 size_t i = 0;
 while(i < service->client_count && memcmp(service->clients[i].session_id, session_id.data, session_id_len)) ++i;
 return i;
}
static size_t identity_index(const Service *service, strview session_id) {
 size_t i = 0;
 while(i < service->id_session_count && memcmp(service->id_sessions[i], session_id.data, session_id_len)) ++i;
 return i;
}
void deliver_event(Service *service, strview session_id, char **data, size_t size) {
 struct HeldEvent **tail = &service->held_events;
 while(*tail && memcmp((*tail)->session_id, session_id.data, session_id_len)) tail = &(*tail)->next;
 if(!*tail) {
  const size_t i = client_index(service, session_id);
  if(i < service->client_count) {
   (void)service->send(service->send_context, service->clients[i].connection, *data, size);
   return;
  }
 }
 if(service->held_count >= 1024 || identity_index(service, session_id) == service->id_session_count) return;
 struct HeldEvent *event = malloc(sizeof(*event));
 if(!event) return;
 *event = (struct HeldEvent){.data = *data, .size = size};
 memcpy(event->session_id, session_id.data, session_id_len);
 *data = nullptr;
 while(*tail) tail = &(*tail)->next;
 *tail = event;
 ++service->held_count;
}
static void release_held(Service *service, const char *session_id, void *connection) {
 struct HeldEvent **link = &service->held_events;
 while(*link) {
  struct HeldEvent *event = *link;
  if(session_id && memcmp(event->session_id, session_id, session_id_len)) {
   link = &event->next;
   continue;
  }
  if(connection && !service->send(service->send_context, connection, event->data, event->size)) return;
  *link = event->next;
  free(event->data);
  free(event);
  --service->held_count;
 }
}
static bool client_attach(Service *service, strview session_id, void *connection, bool v1) {
 const size_t i = client_index(service, session_id);
 if(i == service->client_count) {
  if(service->client_count >= registry_cap) return false;
  if(service->client_count == service->client_capacity) {
   struct ServiceClient *clients = grow_array(service->clients, &service->client_capacity, service->client_count + 1U, 16, registry_cap, sizeof(*service->clients));
   if(!clients) return false;
   service->clients = clients;
  }
  text_copyz(service->clients[service->client_count++].session_id, session_id);
 }
 service->clients[i].connection = connection;
 service->clients[i].v1 = v1;
 return true;
}
static void client_remove(Service *service, size_t index) {
 --service->client_count;
 if(index != service->client_count) service->clients[index] = service->clients[service->client_count];
}
static bool client_detach(Service *service, void *connection, strview session_id) {
 const size_t i = client_index(service, session_id);
 if(i == service->client_count || service->clients[i].connection != connection) return false;
 client_remove(service, i);
 return true;
}
static bool identity_track(Service *service, strview session_id) {
 if(identity_index(service, session_id) < service->id_session_count) return true;
 if(service->id_session_count >= registry_cap) return false;
 text_copyz(service->id_sessions[service->id_session_count], session_id);
 ++service->id_session_count;
 return true;
}
static void prune_sessions(Service *service, uint64_t now_ms) {
 size_t index = 0;
 while(index < service->id_session_count) {
  strview session_id = {service->id_sessions[index], session_id_len};
  if(registry_exists(service->registry, session_id, now_ms)) {
   ++index;
   continue;
  }
  stop_session(service, session_id);
  release_held(service, session_id.data, nullptr);
  --service->id_session_count;
  if(index != service->id_session_count) memcpy(service->id_sessions[index], service->id_sessions[service->id_session_count], session_id_cap);
 }
}
void clients_free(Service *service) {
 uint64_t now_ms = 0;
 if(mono_ms(&now_ms)) {
  for(size_t index = 0; index < service->client_count; ++index) {
   strview session_id = {service->clients[index].session_id, session_id_len};
   registry_drop(service->registry, session_id, now_ms);
  }
 }
 release_held(service, nullptr, nullptr);
 free(service->id_sessions);
 free(service->clients);
}
service_rc service_ws_open(Service *service, void *connection, bool v1, strview user_id, strview client_name, strview wanted_session_id, uint64_t now_ms, char *session_id_out) {
 registry_prune(service->registry, now_ms);
 prune_sessions(service, now_ms);
 deck_tick(service, now_ms);
 char session_buf[session_id_cap] = {};
 const strview session_id = {session_buf, session_id_len};
 const bool resumed = session_id_valid(wanted_session_id.data, wanted_session_id.size) && registry_resume(service->registry, wanted_session_id, user_id, now_ms);
 if(resumed) {
  memcpy(session_buf, wanted_session_id.data, session_id_len);
 } else {
  registry_rc status = reg_rejected;
  for(unsigned int attempt = 0; attempt < 4 && status == reg_rejected; ++attempt) {
   if(!new_session_id(session_buf)) return svc_rejected;
   status = registry_new_session(service->registry, session_id, user_id, now_ms);
  }
  if(status == registry_nomem) return service_oom;
  if(status != registry_ok) return svc_rejected;
 }
 if(!identity_track(service, session_id)) {
  registry_drop(service->registry, session_id, now_ms);
  if(resumed) stop_session(service, session_id);
  return service_oom;
 }
 if(!client_attach(service, session_id, connection, v1)) {
  registry_drop(service->registry, session_id, now_ms);
  return service_oom;
 }
 jsonreply ready = {};
 const bool ready_written = response_ready(session_id, resumed, &ready);
 const bool ready_sent = ready_written && service->send(service->send_context, connection, ready.data, ready.size);
 if(ready_written) json_reply_free(&ready);
 if(!ready_sent) {
  client_detach(service, connection, session_id);
  registry_drop(service->registry, session_id, now_ms);
  return ready_written ? svc_send_failed : service_oom;
 }
 if(resumed) release_held(service, session_buf, connection);
 route_reply stats_response = {};
 if(!v1 && stats_reply(service, &stats_response, false, true)) {
  (void)service->send(service->send_context, connection, stats_response.body.data, stats_response.body.size);
  http_reply_free(&stats_response);
 }
 memcpy(session_id_out, session_buf, session_id_cap);
 log_line(log_info, "session", "%s · %.4s · bot %.*s · %.*s", resumed ? "resumed" : "connected", session_buf, (int)user_id.size, user_id.data, (int)client_name.size,
          client_name.data);
 return service_ok;
}
bool service_ws_close(Service *service, void *connection, strview session_id, uint64_t now_ms) {
 if(!session_id_valid(session_id.data, session_id.size) || !client_detach(service, connection, session_id)) return false;
 const int64_t resumable = registry_drop(service->registry, session_id, now_ms);
 lyrics_disconnect(service, session_id);
 if(resumable) log_line(log_info, "session", "disconnected · %.4s · resumable %" PRId64 "s", session_id.data, resumable);
 else log_line(log_info, "session", "disconnected · %.4s", session_id.data);
 return true;
}
bool session_up(const Service *service, strview session_id) { return client_index(service, session_id) < service->client_count; }
bool send_to_session(Service *service, strview session_id, const char *data, size_t size) {
 if(!session_id_valid(session_id.data, session_id.size)) return false;
 const size_t i = client_index(service, session_id);
 return i < service->client_count && service->send(service->send_context, service->clients[i].connection, data, size);
}
void service_tick(Service *service, uint64_t now_ms) {
 registry_prune(service->registry, now_ms);
 prune_sessions(service, now_ms);
 deck_tick(service, now_ms);
 if(service->lyrics) lyrics_tick(service, now_ms);
 size_t index = 0;
 while(index < service->client_count) {
  strview session_id = {service->clients[index].session_id, session_id_len};
  if(!registry_exists(service->registry, session_id, now_ms)) client_remove(service, index);
  else ++index;
 }
 for(size_t client = 0; service->held_events != nullptr && client < service->client_count; ++client)
  release_held(service, service->clients[client].session_id, service->clients[client].connection);
 if(now_ms >= service->next_log_ms) {
  service->next_log_ms = now_ms + 300'000U;
  size_t players = 0;
  size_t playing = 0;
  statssnap snapshot;
  registry_counts(service->registry, &players, &playing);
  const bool active = players != 0 || service->client_count != 0;
  const bool was_active = service->stats_active;
  service->stats_active = active;
  if((active || was_active) && stats_sample(service->stats, players, playing, &snapshot)) {
   const double cpu = snapshot.process_load * 100.0;
   log_line(log_debug, "stats", "%zu player%s · %zu playing · %zu session%s · cpu %.*f%% · mem %" PRIu64 " MB", players, players == 1 ? "" : "s", playing, service->client_count,
            service->client_count == 1 ? "" : "s", cpu < 1.0 ? 2 : 0, cpu, snapshot.memory.used_bytes / (1024U * 1024U));
  }
 }
 if(now_ms < service->next_stats_ms) return;
 index = 0;
 while(index < service->client_count && service->clients[index].v1) ++index;
 if(index == service->client_count) return;
 service->next_stats_ms = now_ms + 60000U;
 route_reply response = {};
 if(!stats_reply(service, &response, false, true)) return;
 for(index = 0; index < service->client_count; ++index)
  if(!service->clients[index].v1) (void)service->send(service->send_context, service->clients[index].connection, response.body.data, response.body.size);
 http_reply_free(&response);
}
