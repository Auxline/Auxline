// SPDX-License-Identifier: Apache-2.0
#include "server-state.h"
typedef struct ws_timer {
 struct ws_timer *next;
 uint64_t id;
 int64_t due_ms;
 uint32_t repeat_ms;
 ws_timer_fn callback;
 void *user_data;
 bool cancelled;
} ws_timer;
int64_t ws_run_timers(struct ws_server *server, int64_t now) {
 for(;;) {
  int64_t next_due = INT64_MAX;
  bool remove = false;
  ws_lock(server);
  ws_timer **entry = &server->timers;
  for(; *entry; entry = &(*entry)->next) {
   ws_timer *timer = *entry;
   remove = timer->cancelled || server->stopping || server->destroyed;
   if(remove || timer->due_ms <= now) break;
   if(timer->due_ms < next_due) next_due = timer->due_ms;
  }
  ws_timer *selected = *entry;
  if(!selected) {
   ws_unlock(server);
   return next_due;
  }
  if(remove) *entry = selected->next;
  ws_unlock(server);
  if(remove) {
   free(selected);
   continue;
  }
  selected->callback(selected->user_data);
  ws_lock(server);
  remove = selected->cancelled || !selected->repeat_ms || server->stopping || server->destroyed;
  if(remove) {
   entry = &server->timers;
   while(*entry && *entry != selected) entry = &(*entry)->next;
   if(*entry) *entry = selected->next;
  } else selected->due_ms = deadline_after(ws_now_ms(), (int64_t)selected->repeat_ms);
  ws_unlock(server);
  if(remove) free(selected);
 }
}
void ws_drop_timers(struct ws_server *server) {
 ws_lock(server);
 ws_timer *timers = server->timers;
 server->timers = nullptr;
 ws_unlock(server);
 while(timers) {
  ws_timer *next = timers->next;
  free(timers);
  timers = next;
 }
}
uint64_t timer_schedule(ws_server *server, uint32_t delay_ms, uint32_t repeat_ms, ws_timer_fn callback, void *user_data) {
 ws_timer *timer = calloc(1, sizeof(*timer));
 if(!timer) return 0;
 *timer = (ws_timer){.due_ms = deadline_after(ws_now_ms(), (int64_t)delay_ms), .repeat_ms = repeat_ms, .callback = callback, .user_data = user_data};
 ws_lock(server);
 if(server->next_timer_id == UINT64_MAX || server->stopping || server->destroyed || !server->loop) {
  ws_unlock(server);
  free(timer);
  return 0;
 }
 const uint64_t timer_id = server->next_timer_id++;
 timer->id = timer_id;
 timer->next = server->timers;
 server->timers = timer;
 ws_unlock(server);
 ws_server_signal(server);
 return timer_id;
}
bool timer_cancel(ws_server *server, uint64_t timer_id) {
 ws_lock(server);
 ws_timer *timer = server->timers;
 while(timer && timer->id != timer_id) timer = timer->next;
 const bool found = timer != nullptr;
 if(found) timer->cancelled = true;
 ws_unlock(server);
 if(found) ws_server_signal(server);
 return found;
}
