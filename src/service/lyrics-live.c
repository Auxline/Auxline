// SPDX-License-Identifier: Apache-2.0
#include "lyrics-live.h"
#include "lyrics.h"
#include "deck-state.h"
#include "../protocol/response-writer.h"
#include <stdlib.h>
#include <string.h>
typedef struct livelyrics {
 struct livelyrics *next;
 char session_id[session_id_len];
 char guild_id[guild_cap];
 size_t guild_size;
 uint64_t src_rev;
 uint64_t request_id;
 lyrics_data data;
 size_t current;
 bool announced;
} livelyrics;
static strview session(const livelyrics *live) { return (strview){live->session_id, sizeof(live->session_id)}; }
static strview guild(const livelyrics *live) { return (strview){live->guild_id, live->guild_size}; }
static void reset(livelyrics *live) {
 lyrics_data_free(&live->data);
 live->current = SIZE_MAX;
 live->request_id = 0;
 live->announced = false;
}
static bool send_event(Service *service, livelyrics *live, size_t index, bool found, bool skipped) {
 jsonreply out = {};
 const lyrics_data *data = &live->data;
 bool ok = lit(&out, "{\"op\":\"event\",\"type\":") &&
           (found ? (data->count ? lit(&out, "\"LyricsFoundEvent\"") : lit(&out, "\"LyricsNotFoundEvent\"")) : lit(&out, "\"LyricsLineEvent\"")) && lit(&out, ",\"guildId\":") &&
           string(&out, guild(live));
 if(ok && found && data->count) {
  ok = lit(&out, ",\"lyrics\":") && append(&out, data->body.data, data->body.size);
 } else if(ok && !found) {
  const lyricsline *line = &data->lines[index];
  ok = lit(&out, ",\"lineIndex\":") && unsigned_number(&out, index) && lit(&out, ",\"skipped\":") && boolean(&out, skipped) && lit(&out, ",\"line\":") &&
       append(&out, data->body.data + line->json.offset, line->json.size);
 }
 ok = ok && byte(&out, '}');
 if(found && data->count && ok && out.size > (64UL * 1024UL)) {
  json_reply_free(&out);
  reset(live);
  live->request_id = UINT64_MAX;
  return false;
 }
 ok = ok && send_to_session(service, session(live), out.data, out.size);
 json_reply_free(&out);
 return ok;
}
static size_t line_at(const livelyrics *live, int64_t position) {
 size_t low = 0, high = live->data.count;
 while(low < high) {
  const size_t mid = low + (high - low) / 2U;
  if(live->data.lines[mid].time <= position) low = mid + 1U;
  else high = mid;
 }
 return low == 0 ? SIZE_MAX : low - 1U;
}
static void disarm(Service *service, livelyrics *live) {
 struct ServiceDeck *entry = deck_find(service, session(live), guild(live));
 if(entry) deck_lyrics_next(entry->deck, UINT64_MAX);
}
static void unannounce(Service *service, livelyrics *live) {
 live->announced = false;
 live->current = SIZE_MAX;
 disarm(service, live);
}
static void remove_live(Service *service, livelyrics **link) {
 livelyrics *live = *link;
 *link = live->next;
 if(service) disarm(service, live);
 lyrics_data_free(&live->data);
 free(live);
}
void lyrics_disconnect(Service *service, strview session_id) {
 for(livelyrics *live = service->live_lyrics; live != nullptr; live = live->next)
  if(text_equal(session(live), session_id)) unannounce(service, live);
}
void lyrics_drop(Service *service) {
 while(service->live_lyrics) remove_live(nullptr, &service->live_lyrics);
}
unsigned int lyrics_subscribe(Service *service, strview session_id, strview guild_id, bool enabled, uint64_t now_ms) {
 if(enabled && !registry_peek(service->registry, session_id, guild_id, now_ms)) return 404;
 livelyrics **link = &service->live_lyrics;
 while(*link && (!text_equal(session(*link), session_id) || !text_equal(guild(*link), guild_id))) link = &(*link)->next;
 if(!enabled && *link) remove_live(service, link);
 if(!enabled || *link) return 204;
 livelyrics *live = calloc(1, sizeof(*live));
 if(!live) return 500;
 memcpy(live->session_id, session_id.data, session_id.size);
 memcpy(live->guild_id, guild_id.data, guild_id.size);
 live->guild_size = guild_id.size;
 live->current = SIZE_MAX;
 *link = live;
 return 204;
}
void lyrics_tick(Service *service, uint64_t now_ms) {
 lyrics_data data = {};
 uint64_t completed;
 while((completed = lyrics_take(service->lyrics, &data))) {
  for(livelyrics *live = service->live_lyrics; live != nullptr; live = live->next) {
   if(live->request_id != completed) continue;
   const plr *player = registry_peek(service->registry, session(live), guild(live), now_ms);
   if(player && player->has_track && player->src_rev == live->src_rev) {
    if(data.count) {
     live->data = data;
     data = (lyrics_data){};
    }
    live->request_id = UINT64_MAX;
   }
   break;
  }
  lyrics_data_free(&data);
 }
 livelyrics **link = &service->live_lyrics;
 while(*link) {
  livelyrics *live = *link;
  const plr *player = registry_peek(service->registry, session(live), guild(live), now_ms);
  if(!player) {
   remove_live(service, link);
   continue;
  }
  link = &live->next;
  const uint64_t generation = player->has_track ? player->track_gen : 0;
  const uint64_t revision = player->has_track ? player->src_rev : 0;
  if(live->src_rev != revision) {
   disarm(service, live);
   reset(live);
   live->src_rev = revision;
  }
  if(!generation) continue;
  if(!live->request_id) live->request_id = lyrics_submit(service->lyrics, player->encoded_track);
  if(live->request_id != UINT64_MAX) continue;
  if(!session_up(service, session(live))) {
   unannounce(service, live);
   continue;
  }
  if(!live->announced) {
   live->announced = send_event(service, live, 0, true, false);
   if(!live->announced) continue;
  }
  if(!live->data.count) continue;
  struct ServiceDeck *entry = deck_find(service, session(live), guild(live));
  int64_t position = player->position_ms;
  if(entry && entry->deck && !deck_lyrics_pos(entry->deck, generation, &position)) continue;
  const size_t index = line_at(live, position);
  if(index != live->current) {
   const bool skipped = index != SIZE_MAX && (live->current == SIZE_MAX ? index != 0 : index != live->current + 1U);
   if(index == SIZE_MAX || send_event(service, live, index, false, skipped)) live->current = index;
  }
  const size_t next = index == SIZE_MAX ? 0 : index + 1U;
  if(entry) deck_lyrics_next(entry->deck, next < live->data.count ? (uint64_t)live->data.lines[next].time : UINT64_MAX);
 }
}
