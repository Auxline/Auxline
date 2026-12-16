// SPDX-License-Identifier: Apache-2.0
#include "results.h"
#include "grow.h"
#include <stdckdint.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
typedef struct result_block {
 struct result_block *next;
 size_t capacity;
 size_t used;
 alignas(trackopt) unsigned char data[];
} result_block;
struct results_builder {
 load_result_view view;
 size_t track_capacity;
 result_block *blocks;
};
static void *arena_alloc(results_builder *result, size_t size, size_t alignment) {
 result_block *block = result->blocks;
 size_t padding = !block ? 0 : -block->used & (alignment - 1);
 if(!block || padding > block->capacity - block->used || size > block->capacity - block->used - padding) {
  const size_t capacity = size > 4096 ? size : 4096;
  size_t alloc_size;
  if(ckd_add(&alloc_size, sizeof(*block), capacity)) return nullptr;
  block = malloc(alloc_size);
  if(!block) return nullptr;
  *block = (result_block){.next = result->blocks, .capacity = capacity};
  result->blocks = block;
  padding = 0;
 }
 void *data = block->data + block->used + padding;
 block->used += padding + size;
 return data;
}
static bool arena_copy(results_builder *result, strview source, strview *destination) {
 if(!source.size) {
  *destination = (strview){};
  return true;
 }
 size_t size;
 if(ckd_add(&size, source.size, 1)) return false;
 char *copy = arena_alloc(result, size, 1);
 if(!copy) return false;
 *destination = text_copyz(copy, source);
 return true;
}
static bool copy_track(results_builder *result, const trackref *source, trackref *destination) {
 if(source->audio_track_count > 32 || (source->audio_track_count && !source->audio_tracks)) return false;
 *destination = *source;
 strview *fields[] = {&destination->identifier, &destination->source_name, &destination->title, &destination->author,
                      &destination->uri,        &destination->artwork_url, &destination->isrc};
 for(size_t i = 0; i < _Countof(fields); ++i) {
  const strview text = *fields[i];
  const bool included = i < 5 || (i == 5 ? source->has_artwork_url : source->has_isrc);
  if(!arena_copy(result, included ? text : (strview){}, fields[i])) return false;
 }
 destination->audio_tracks = nullptr;
 if(source->audio_track_count) {
  trackopt *options = arena_alloc(result, source->audio_track_count * sizeof(*options), alignof(trackopt));
  if(!options) return false;
  for(size_t index = 0; index < source->audio_track_count; ++index) {
   const trackopt *input = &source->audio_tracks[index];
   trackopt *output = &options[index];
   *output = *input;
   if(!arena_copy(result, input->id, &output->id) || !arena_copy(result, input->name, &output->name)) return false;
  }
  destination->audio_tracks = options;
 }
 return true;
}
results_builder *results_create(uint32_t type) {
 if(type != load_track && type != load_search && type != load_playlist) return nullptr;
 results_builder *result = calloc(1, sizeof(*result));
 if(!result) return nullptr;
 result->view = (load_result_view){.type = type, .selected_track = -1};
 return result;
}
bool results_set_collection(results_builder *result, strview name, const collection_view *source) {
 if(!arena_copy(result, name, &result->view.playlist_name)) return false;
 if(!source) return true;
 collection_view collection = *source;
 strview *fields[] = {&collection.identifier, &collection.uri, &collection.artwork_url, &collection.author, &collection.author_url, &collection.source_name};
 for(size_t i = 0; i < _Countof(fields); ++i)
  if(!arena_copy(result, *fields[i], fields[i])) return false;
 result->view.collection = collection;
 result->view.has_collection = true;
 return true;
}
bool results_add_track(results_builder *result, const trackref *track) {
 trackref *tracks = (trackref *)(uintptr_t)result->view.tracks;
 if(result->view.track_count == result->track_capacity) {
  tracks = grow_array(tracks, &result->track_capacity, result->view.track_count + 1, 8, SIZE_MAX, sizeof(*tracks));
  if(!tracks) return false;
  result->view.tracks = tracks;
 }
 if(!copy_track(result, track, &tracks[result->view.track_count])) return false;
 ++result->view.track_count;
 return true;
}
size_t results_count(const results_builder *result) { return result->view.track_count; }
bool results_has_id(const results_builder *result, strview id) {
 for(size_t index = 0; index < result->view.track_count; ++index)
  if(text_equal(result->view.tracks[index].identifier, id)) return true;
 return false;
}
void results_set_partial(results_builder *result, bool partial) {
 if(result) result->view.partial = partial;
}
void results_select(results_builder *result, int32_t selected) { result->view.selected_track = selected; }
void results_view(const results_builder *result, load_result_view *view) {
 if(!result->view.track_count) {
  *view = (load_result_view){.type = load_empty, .selected_track = result->view.selected_track};
  return;
 }
 *view = result->view;
 if(view->type == load_track) view->playlist_name = (strview){};
}
void results_free(results_builder *result) {
 if(!result) return;
 result_block *block = result->blocks;
 while(block) {
  result_block *next = block->next;
  free(block);
  block = next;
 }
 free((void *)(uintptr_t)result->view.tracks);
 free(result);
}
