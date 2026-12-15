# api

auxline speaks lavalink v4 under `/v4` and its own api under `/v1`. this page only covers what differs from lavalink v4

## detecting auxline

`GET /v4/info` adds an `auxline` block. if it's there, switch to `/v1`. `version` is the `/v1` api version and `features` lists what's enabled:

```json
{ "auxline": { "version": 1, "features": ["audioLevels", "health", "lyrics"] } }
```

| feature | present when |
|:--|:--|
| `audioLevels` | players can turn on `AudioLevelsEvent` |
| `health` | the source resolver is running |
| `lyrics` | `lyrics = true` in `auxline.conf` |

## tracks

- `encoded` is base64 of a json object, not lavalink's binary format. send it back unchanged
- clients that decode tracks locally won't work. use `GET /decodetrack?encodedTrack=…` or `POST /decodetracks` with up to 64 encoded strings
- the deprecated `encodedTrack` player field is rejected
- the player doesn't resolve `track.identifier`. load the url or search with `/loadtracks`, then send `track.encoded` in the player update

## /v1

the routes auxline implements use the same payloads as `/v4` unless listed below

| route | what's different |
|:--|:--|
| `GET /v1/info` | fields: `version`, `git`, `sources`, `filters`, `features` |
| `GET /v1/stats` | `processLoad` instead of `lavalinkLoad` |
| `GET /v1/health` | source resolver health. on `/v4` it lives at `/v4/auxline/health` |
| `/v1/websocket` | same messages as `/v4/websocket` except `stats`, poll `/v1/stats` if you need them |

errors use the lavalink v4 shape on both `/v1` and `/v4`:

```json
{ "timestamp": 1700000000000, "status": 404, "error": "Not Found", "message": "unknown route", "path": "/v1/sessions/abc" }
```

### GET /v1/info

sources include built-in `http` and the sources enabled in `auxline.conf`. filters only list enabled filters, same for `sourceManagers` and `filters` in `/v4/info`

```json
{
  "version": "1.0.0",
  "git": { "branch": "main", "commit": "f6ae28c..." },
  "sources": ["http", "youtube", "spotify", "soundcloud"],
  "filters": ["equalizer", "timescale"],
  "features": ["audioLevels", "health"]
}
```

### GET /v1/health

`503` when the source resolver isn't running

```json
{
  "status": "ok",
  "sessions": 1,
  "players": 3,
  "playingPlayers": 2,
  "voiceEnabled": true,
  "opusBitrate": 128000,
  "playbackWorkers": { "active": 3, "retiring": 0, "capacity": 4096 },
  "sourceResolver": {
    "workers": 4, "active": 0, "queued": 0, "queueCapacity": 256,
    "accepted": 120, "rejected": 0, "processed": 120, "cancelledBeforeStart": 0, "pendingDispatch": 0
  }
}
```

- `playbackWorkers`: active and retiring decks and the player limit
- `sourceResolver`: load workers and queue. `accepted`, `rejected`, `processed` and `cancelledBeforeStart` are totals since startup

### metrics

`GET /metrics` returns prometheus metrics and requires `Authorization`. `GET /version` is unauthenticated and only exists when the lavalink protocol is enabled

| metric | labels | what it counts |
|:--|:--|:--|
| `auxline_players` | | players |
| `auxline_players_playing` | | players currently playing |
| `auxline_sessions` | | websocket sessions |
| `auxline_process_cpu_ratio` | | process cpu load |
| `auxline_memory_bytes` | `state`: `free`, `used`, `allocated`, `reservable` | memory |
| `auxline_voice_packets_total` | `result`: `sent`, `lost` | voice packets |
| `auxline_source_resolves_total` | `source`, `result`: `ok`, `failed` | source resolutions, `http` included |
| `auxline_loads_total` | `source`, `result`: `track`, `playlist`, `search`, `empty`, `error`, `cancelled` | final outcome of a load that reached a source, not client retries |
| `auxline_plays_total` | `source` | first audio sent for a track, not a patch or voice resume |
| `auxline_track_ends_total` | `reason` | terminal track events, failures before audio included |
| `auxline_playback_faults_total` | `stage`: `source`, `decode`, `voice`, `other` | track exceptions |
| `auxline_voice_drops_total` | | disconnects after voice was ready |
| `auxline_duration_seconds` | `phase`: `load`, `first_audio`, `seek` | histogram, `load` is request to resolution, `first_audio` is track accepted to first audio (paused submissions excluded), `seek` is request to accepted seek, playback phases include service event delivery |

labels never carry guild ids, track ids or urls. both protocol routes feed the same metrics

## player fields

`PATCH /sessions/{id}/players/{guild}` takes these on top of lavalink's, on both `/v1` and `/v4`:

| field | type | what it does |
|:--|:--|:--|
| `nextTrack` | `{ "encoded": "..." }` or `null` | queued track, starts when the current one finishes on its own. stopping or replacing the track doesn't trigger it |
| `bitrate` | `32000` to `256000` | opus bitrate for this player |
| `filterRamp` | `0` to `1000` | ms to fade filter changes, `0` cuts |
| `seekRamp` | `0` to `1000` | ms to fade seeks, `0` cuts |
| `pauseRamp` | `0` to `1000` | ms to fade pause and resume, `0` cuts |
| `audioLevels` | bool | turns on `AudioLevelsEvent` for this player |

when a loaded track has `pluginInfo.audioTracks`, choose one by sending its `id` as `track.audioTrackId` alongside `track.encoded`

## player migration

`POST /sessions/{id}/players/{guild}/migrate` moves a playing, seekable track to another node, under `/v1` and `/v4`. send `{"node":"https://destination","sessionId":"...","password":"..."}` to the source. the destination session must be connected and have no player for that guild. one migration at a time per source node

the source keeps playing while the destination prepares a paused copy, then hands voice over. expect a short gap. the source returns `204` and emits `PlayerMigratedEvent` with `guildId`, `node` and `sessionId` once playback advances on the destination

if preparation fails the source keeps playing. if the handoff can't be confirmed the source stays paused without voice

## AudioLevelsEvent

sent every 200 ms of played audio while `audioLevels` is on:

```json
{
  "op": "event",
  "type": "AudioLevelsEvent",
  "guildId": "...",
  "position": 12345,
  "rms": { "left": 0.12, "right": 0.11 },
  "peak": { "left": 0.5, "right": 0.48 }
}
```

`envelope.left` and `envelope.right` each have 32 values, `bands.hz`, `bands.left` and `bands.right` each have 8

## lyrics

set `lyrics = true` in `auxline.conf`. works under `/v1` and `/v4`

- `GET /v1/lyrics?track=<encoded>` with `track.encoded` url-encoded. `200` with lyrics, `204` when there are none, `400` for an invalid track, `429` when the queue is busy, `502` or `503` when the provider is down
- `POST /v1/sessions/{id}/players/{guild}/lyrics/subscribe` starts live lyrics and `DELETE` stops them. no body, `204` on success, `404` when the player doesn't exist

`timestamp` and `duration` are in ms, `text` can be `null` and `lines` is empty when only plain lyrics exist

```json
{
  "sourceName": "lrclib",
  "provider": "lrclib",
  "text": "the lights come on",
  "lines": [
    { "timestamp": 1200, "duration": 2400, "line": "the lights come on", "plugin": {} }
  ],
  "plugin": {}
}
```

websocket events sent to the player's session:

- `LyricsFoundEvent` carries the result above in `lyrics`
- `LyricsNotFoundEvent` when there are no timed lines
- `LyricsLineEvent` with `lineIndex` from 0, `line` as in `lines` and `skipped` when playback jumped past the next line
