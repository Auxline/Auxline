// SPDX-License-Identifier: Apache-2.0
#include "grow.h"
#include "service-state.h"
#include "decks.h"
#include "lyrics-live.h"
#include "log/log.h"
#include "../protocol/responses.h"
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
struct ServiceClient {
 uint64_t connection;
 char session_id[session_id_cap];
 bool v1;
 struct HeldEvent *head, *tail;
};
struct HeldEvent {
 struct HeldEvent *next;
 char *data;
 size_t size;
};
static size_t client_index(const Service *service, strview session_id, size_t count) {
 size_t i = 0;
 while(i < count && memcmp(service->clients[i].session_id, session_id.data, session_id_len)) ++i;
 return i;
}
void deliver_event(Service *service, strview session_id, char **data, size_t size) {
 const size_t i = client_index(service, session_id, service->session_count);
 if(i == service->session_count) return;
 struct ServiceClient *client = &service->clients[i];
 if(i < service->connected_count && !client->head) {
  service->send(service->transport_context, client->connection, *data, size);
  return;
 }
 struct HeldEvent *event = malloc(sizeof(*event));
 if(!event) return;
 *event = (struct HeldEvent){.data = *data, .size = size};
 *data = nullptr;
 if(client->tail) client->tail->next = event;
 else client->head = event;
 client->tail = event;
}
static void release_held(Service *service, struct ServiceClient *client, bool send) {
 while(client->head) {
  struct HeldEvent *event = client->head;
  if(send && !service->send(service->transport_context, client->connection, event->data, event->size)) return;
  client->head = event->next;
  free(event->data);
  free(event);
 }
 client->tail = nullptr;
}
static void swap_clients(struct ServiceClient *a, struct ServiceClient *b) {
 struct ServiceClient temp = *a;
 *a = *b;
 *b = temp;
}
static bool client_attach(Service *service, strview session_id, uint64_t connection, bool v1, bool resumed) {
 const size_t slot = resumed ? client_index(service, session_id, service->session_count) : service->session_count;
 if(slot == service->session_count) {
  if(slot == service->session_capacity) {
   struct ServiceClient *clients = grow_array(service->clients, &service->session_capacity, slot + 1U, 16, SIZE_MAX, sizeof(*clients));
   if(!clients) return false;
   service->clients = clients;
  }
  struct ServiceClient *client = &service->clients[service->session_count++];
  *client = (struct ServiceClient){};
  text_copyz(client->session_id, session_id);
 }
 struct ServiceClient *client = &service->clients[service->connected_count++];
 swap_clients(client, &service->clients[slot]);
 client->connection = connection;
 client->v1 = v1;
 return true;
}
static void prune_sessions(Service *service, uint64_t now_ms) {
 size_t index = service->connected_count;
 while(index < service->session_count) {
  strview session_id = {service->clients[index].session_id, session_id_len};
  if(registry_exists(service->registry, session_id, now_ms)) {
   ++index;
   continue;
  }
  stop_session(service, session_id);
  release_held(service, &service->clients[index], false);
  --service->session_count;
  if(index != service->session_count) service->clients[index] = service->clients[service->session_count];
 }
}
static void service_prune(Service *service, uint64_t now_ms) {
 registry_prune(service->registry, now_ms);
 if(service->session_count != registry_size(service->registry)) prune_sessions(service, now_ms);
 deck_tick(service, now_ms);
}
void clients_free(Service *service) {
 const uint64_t now_ms = mono_ms();
 for(size_t index = 0; index < service->connected_count; ++index) registry_drop(service->registry, (strview){service->clients[index].session_id, session_id_len}, now_ms);
 for(size_t i = 0; i < service->session_count; ++i) release_held(service, &service->clients[i], false);
 free(service->clients);
}
service_rc service_ws_open(Service *service, uint64_t connection, bool v1, strview user_id, strview client_name, strview wanted_session_id, uint64_t now_ms) {
 service_prune(service, now_ms);
 char session_buf[session_id_cap] = {};
 const strview session_id = {session_buf, session_id_len};
 const bool resumed = registry_resume(service->registry, wanted_session_id, user_id, now_ms);
 if(resumed) memcpy(session_buf, wanted_session_id.data, session_id_len);
 else {
  if(!new_session_id(session_buf)) return svc_rejected;
  const registry_rc status = registry_new_session(service->registry, session_id, user_id, now_ms);
  if(status == registry_nomem) return service_oom;
  if(status != registry_ok) return svc_rejected;
 }
 if(!client_attach(service, session_id, connection, v1, resumed)) {
  registry_drop(service->registry, session_id, now_ms);
  return service_oom;
 }
 jsonreply ready = {};
 const bool ready_written = response_ready(session_id, resumed, &ready);
 const bool ready_sent = ready_written && service->send(service->transport_context, connection, ready.data, ready.size);
 if(ready_written) json_reply_free(&ready);
 if(!ready_sent) {
  --service->connected_count;
  registry_drop(service->registry, session_id, now_ms);
  return ready_written ? svc_send_failed : service_oom;
 }
 if(resumed) release_held(service, &service->clients[service->connected_count - 1U], true);
 route_reply stats_response = {};
 if(!v1 && stats_reply(service, &stats_response, false, true)) {
  service->send(service->transport_context, connection, stats_response.body.data, stats_response.body.size);
  http_reply_free(&stats_response);
 }
 log_line(log_info, "session", "%s · %.4s · bot %.*s · %.*s", resumed ? "resumed" : "connected", session_buf, (int)user_id.size, user_id.data, (int)client_name.size,
          client_name.data);
 return service_ok;
}
void service_ws_close(Service *service, uint64_t connection, uint64_t now_ms) {
 size_t i = 0;
 while(i < service->connected_count && service->clients[i].connection != connection) ++i;
 if(i == service->connected_count) return;
 struct ServiceClient *client = &service->clients[--service->connected_count];
 swap_clients(client, &service->clients[i]);
 const strview session_id = {client->session_id, session_id_len};
 const int64_t resumable = registry_drop(service->registry, session_id, now_ms);
 lyrics_disconnect(service, session_id);
 if(resumable) log_line(log_info, "session", "disconnected · %.4s · resumable %" PRId64 "s", session_id.data, resumable);
 else log_line(log_info, "session", "disconnected · %.4s", session_id.data);
}
bool session_up(const Service *service, strview session_id) { return client_index(service, session_id, service->connected_count) < service->connected_count; }
bool send_to_session(Service *service, strview session_id, const char *data, size_t size) {
 const size_t i = client_index(service, session_id, service->connected_count);
 return i < service->connected_count && service->send(service->transport_context, service->clients[i].connection, data, size);
}
void service_tick(Service *service, uint64_t now_ms) {
 service_prune(service, now_ms);
 if(service->lyrics) lyrics_tick(service, now_ms);
 for(size_t i = 0; i < service->connected_count; ++i) release_held(service, &service->clients[i], true);
 if(now_ms >= service->next_log_ms) {
  service->next_log_ms = now_ms + 300'000U;
  size_t players = 0;
  size_t playing = 0;
  statssnap snapshot;
  registry_counts(service->registry, &players, &playing);
  const bool active = players != 0 || service->connected_count != 0;
  const bool was_active = service->stats_active;
  service->stats_active = active;
  if(active || was_active) {
   stats_sample(service->stats, players, playing, &snapshot);
   const double cpu = snapshot.process_load * 100.0;
   log_line(log_debug, "stats", "%zu player%s · %zu playing · %zu session%s · cpu %.*f%% · mem %" PRIu64 " MB", players, players == 1 ? "" : "s", playing, service->connected_count,
            service->connected_count == 1 ? "" : "s", cpu < 1.0 ? 2 : 0, cpu, snapshot.memory.used_bytes / (1024U * 1024U));
  }
 }
 if(now_ms < service->next_stats_ms) return;
 size_t index = 0;
 while(index < service->connected_count && service->clients[index].v1) ++index;
 if(index == service->connected_count) return;
 service->next_stats_ms = now_ms + 60000U;
 route_reply response = {};
 if(!stats_reply(service, &response, false, true)) return;
 for(; index < service->connected_count; ++index)
  if(!service->clients[index].v1) service->send(service->transport_context, service->clients[index].connection, response.body.data, response.body.size);
 http_reply_free(&response);
}
