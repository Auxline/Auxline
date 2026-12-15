// SPDX-License-Identifier: Apache-2.0
#include "info.h"
#if lavalink
#include "../compat/lavalink/lavalink.h"
#endif
#include <stdint.h>
bool info_reply(infoview info, jsonreply *out) {
 info.git_branch = (strview){gitbranch, sizeof(gitbranch) - 1U};
 info.git_commit = (strview){git_rev, sizeof(git_rev) - 1U};
 info.build_time = (uint64_t)build_ms;
 info.commit_time = (uint64_t)commit_ms;
#if lavalink
 if(!info.v1) return lavalink_info(&info, out);
#endif
 return write_info(&info, out);
}
