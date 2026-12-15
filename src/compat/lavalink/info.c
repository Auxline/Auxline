// SPDX-License-Identifier: Apache-2.0
#include "lavalink.h"
#include "../../protocol/response-writer.h"
bool lavalink_info(const infoview *info, jsonreply *out) {
 jsonreply buffer = {};
 const bool ok = lit(&buffer, "{\"version\":{\"semver\":\"" appver "\",\"major\":") && unsigned_number(&buffer, version_major) && lit(&buffer, ",\"minor\":") &&
                 unsigned_number(&buffer, version_minor) && lit(&buffer, ",\"patch\":") && unsigned_number(&buffer, version_patch) &&
                 lit(&buffer, ",\"preRelease\":null,\"build\":null},\"buildTime\":") && unsigned_number(&buffer, info->build_time) && lit(&buffer, ",\"git\":{\"branch\":") &&
                 string(&buffer, info->git_branch) && lit(&buffer, ",\"commit\":") && string(&buffer, info->git_commit) && lit(&buffer, ",\"commitTime\":") &&
                 unsigned_number(&buffer, info->commit_time) &&
                 lit(&buffer, "},\"jvm\":\"not-applicable\",\"lavaplayer\":\"not-applicable\","
                              "\"sourceManagers\":") &&
                 json_text_list(&buffer, info->managers, info->manager_count) && lit(&buffer, ",\"filters\":") && json_text_list(&buffer, info->filters, info->filter_count) &&
                 lit(&buffer, ",\"plugins\":[],\"auxline\":{\"version\":1,\"features\":") && json_info_features(&buffer, info) && lit(&buffer, "}}");
 return finish(out, &buffer, ok);
}
