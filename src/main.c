// SPDX-License-Identifier: Apache-2.0
#include "config/config.h"
#include "log/log.h"
#include "service/transport.h"
#include "sources/youtube/oauth.h"
#include "session/registry.h"
#include "stats/process.h"
#include "update.h"
#include <signal.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
static_assert(ATOMIC_BOOL_LOCK_FREE == 2);
static atomic_bool quit_requested;
typedef struct runtimer {
 ServiceAdapter *adapter;
 ws_server *server;
} runtimer;
static void request_stop(int) { atomic_store_explicit(&quit_requested, true, memory_order_relaxed); }
static void runtime_tick(void *user_data) {
 runtimer *timer = user_data;
 if(atomic_load_explicit(&quit_requested, memory_order_relaxed)) {
  ws_server_stop(timer->server);
  return;
 }
 adapter_tick(timer->adapter);
}
static const char *version_string(char out[16]) {
 if(relflag) return appver;
 snprintf(out, 16, "dev (%.7s)", git_rev);
 return out;
}
int main(void) {
 config *config = nullptr;
 Registry *registry = nullptr;
 StatsCollector *stats = nullptr;
 ServiceAdapter *adapter = nullptr;
 Service *service = nullptr;
 ws_server *server = nullptr;
 uint64_t timer_id = 0;
 runtimer timer_context = {};
 ws_callbacks callbacks;
 ws_result server_status;
 const char *error = nullptr;
 char server_error[512] = {};
 char version_text[16];
 const char *shown_version = version_string(version_text);
 int exit_code = 1;
 if(!config_load(&config, &error)) {
  log_line(log_error, "config", "%s", error);
  return 2;
 }
 log_set_level(config->log_level);
 if(config->oauth && (!config->token || !config->token[0])) {
  media_error_view login_error = {};
  char *token = nullptr;
  if(yt_login(&token, &login_error) != result_ok) {
   log_line(log_error, "youtube", "login failed · %.*s", (int)login_error.detail.size, login_error.detail.data);
   config_free(config);
   return 1;
  }
  if(config_set_token(config, token, &error)) log_line(log_info, "youtube", "token saved to auxline.conf");
  else log_line(log_error, "youtube", "token save failed, paste manually: %s", config->token);
 }
 registry = registry_create(registry_cap);
 stats = stats_create();
 adapter = adapter_create();
 if(!registry || !stats || !adapter) {
  log_line(log_error, "server", "startup failed · unable to allocate runtime state");
  goto cleanup;
 }
 service = service_create(config, registry, stats, adapter_send, adapter);
 if(!service) {
  log_line(log_error, "server", "startup failed · unable to create service");
  goto cleanup;
 }
 bind_service(adapter, service);
 callbacks = adapter_cbs();
 server_status = ws_server_create(config->host, config->port, &callbacks, adapter, &server, server_error, sizeof(server_error));
 if(server_status != ws_ok) {
  log_line(log_error, "server", "transport startup failed%s%s · status %d", server_error[0] ? " · " : "", server_error, (int)server_status);
  goto cleanup;
 }
 bind_server(adapter, server);
 if(!start_catalog(adapter, config)) {
  log_line(log_error, "server", "startup failed · catalog creation");
  goto cleanup;
 }
 signal(SIGINT, request_stop);
 signal(SIGTERM, request_stop);
 timer_context = (runtimer){.adapter = adapter, .server = server};
 timer_id = timer_schedule(server, 250, 250, runtime_tick, &timer_context);
 if(!timer_id) {
  log_line(log_error, "server", "startup failed · runtime timer");
  goto cleanup;
 }
 log_line(log_info, "server", "auxline %s · listening · %s:%u", shown_version, config->host, (unsigned int)config->port);
 char clients[64] = "";
 for(size_t i = 0, used = 0; i < config->client_count && used < sizeof(clients); ++i)
  used += (size_t)snprintf(clients + used, sizeof(clients) - used, "%s%s", i ? " → " : "", config->clients[i]);
 log_line(log_info, "server", "sources %zu · filters %d · lyrics %s", config->source_count + 1, __builtin_popcount(config->filters), config->lyrics ? "on" : "off");
 log_line(log_info, "youtube", "clients %s · oauth %s", clients[0] ? clients : "default", config->oauth ? "on" : "off");
 update_check();
 server_status = ws_server_run(server);
 if(server_status != ws_ok) {
  log_line(log_error, "server", "transport stopped · status %d", (int)server_status);
  goto cleanup;
 }
 exit_code = 0;
cleanup:
 const int64_t stopping = log_clock_us();
 if(!stop_catalog(adapter)) return 1;
 if(!service_free(service)) return 1;
 bind_service(adapter, nullptr);
 if(server) {
  if(timer_id) (void)timer_cancel(server, timer_id);
  ws_server_destroy(server);
 }
 if(!free_catalog(adapter)) return 1;
 free(adapter);
 free(stats);
 registry_free(registry);
 config_free(config);
 if(!exit_code) { log_line(log_info, "server", "stopped · %s", log_elapsed(stopping).text); }
 return exit_code;
}
