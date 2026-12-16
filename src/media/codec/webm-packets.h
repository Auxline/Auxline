// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "webm-state.h"
static inline void webm_enter_cluster(WebmDemuxer *demuxer, const ebml_element *cluster) {
 demuxer->cluster_start = cluster->header;
 demuxer->cluster_end = cluster->end;
 demuxer->cluster_unknown = cluster->unknown;
 demuxer->has_cluster_ts = false;
 demuxer->pending_anchor = UINT64_MAX;
}
[[gnu::visibility("hidden")]] void webm_clear_pending(WebmDemuxer *demuxer);
[[nodiscard, gnu::visibility("hidden")]] mediastatus webm_fill_pending(WebmDemuxer *demuxer);
[[nodiscard, gnu::visibility("hidden")]] mediastatus webm_next(void *state, packet_view *packet);
