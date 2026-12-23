# api

lavalink v4 lives under `/v4`, auxline's own api under `/v1`. only the differences are here, the rest is in the [lavalink docs](https://lavalink.dev/api)

`GET /v4/info` has an `auxline` block with the `/v1` version and what's enabled. `lyrics` only shows up when it's on in `auxline.conf`

```json
{ "auxline": { "version": 1, "features": ["audioLevels", "health", "lyrics"] } }
```

### tracks

- `encoded` is base64 of a json, not lavalink's binary. clients that decode it locally break, use `/decodetrack` or `/decodetracks`
- the old `encodedTrack` in the player update is ignored
- so is `track.identifier`. get the track from `/loadtracks` and send its `encoded`

### v1

same payloads as `/v4` except:

| route | what changes |
|:--|:--|
| `GET /v1/info` | only `version`, `git`, `sources`, `filters` and `features` |
| `GET /v1/stats` | `processLoad` instead of `lavalinkLoad` |
| `GET /v1/health` | players, workers and the load queue. on v4 it's `/v4/auxline/health` |
| `/v1/websocket` | doesn't send `stats`, poll `/v1/stats` |

### player fields

extra stuff `PATCH /sessions/{id}/players/{guild}` takes, on both apis:

| field | value | what it does |
|:--|:--|:--|
| `nextTrack` | `{ "encoded": "..." }` or `null` | plays when the current track finishes by itself, not on stop or replace |
| `bitrate` | `32000` to `256000` | opus bitrate |
| `filterRamp` | `0` to `1000` | filter fade in ms |
| `seekRamp` | `0` to `1000` | seek fade in ms |
| `pauseRamp` | `0` to `1000` | pause and resume fade in ms |
| `audioLevels` | bool | sends `AudioLevelsEvent` |
| `track.audioTrackId` | id from `pluginInfo.audioTracks` | picks a dub, goes with `track.encoded` |

`0` on a ramp cuts with no fade

### audio levels

`AudioLevelsEvent` comes every 200 ms of played audio. `envelope` has 32 values per side, `bands` has 8

```json
{
  "op": "event",
  "type": "AudioLevelsEvent",
  "guildId": "...",
  "position": 12345,
  "rms": { "left": 0.12, "right": 0.11 },
  "peak": { "left": 0.5, "right": 0.48 },
  "envelope": { "left": [], "right": [] },
  "bands": { "hz": [], "left": [], "right": [] }
}
```

### migration

moves a playing track to another node with a short gap. `POST /sessions/{id}/players/{guild}/migrate` on the node it's leaving:

```json
{ "node": "https://destination", "sessionId": "...", "password": "..." }
```

`204` and a `PlayerMigratedEvent` with `guildId`, `node` and `sessionId` once it's playing there

- the other session has to be connected and have no player in that guild
- no livestreams, the track has to be seekable
- one at a time per node
- if the other node refuses, nothing changes. if it dies midway, the player stays here paused

### lyrics

needs `lyrics = true`, works on both apis

- `GET /v1/lyrics?track=<encoded>`: `204` when there are none, `502` or `503` when lrclib is down
- `POST /v1/sessions/{id}/players/{guild}/lyrics/subscribe`: live lyrics, `DELETE` stops them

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

times are in ms. `text` can be `null`, and `lines` is empty when there's no synced version

| event | what comes |
|:--|:--|
| `LyricsFoundEvent` | `lyrics`, same json as above |
| `LyricsNotFoundEvent` | nothing, no synced lyrics |
| `LyricsLineEvent` | `line`, `lineIndex` from 0 and `skipped` when it jumped lines |

### metrics

`GET /metrics` is prometheus and needs the password

| metric | labels |
|:--|:--|
| `auxline_players` | |
| `auxline_players_playing` | |
| `auxline_sessions` | |
| `auxline_process_cpu_ratio` | |
| `auxline_memory_bytes` | `state`: `free`, `used`, `allocated`, `reservable` |
| `auxline_voice_packets_total` | `result`: `sent`, `lost` |
| `auxline_source_resolves_total` | `source`, `result`: `ok`, `failed` |
| `auxline_loads_total` | `source`, `result`: `track`, `playlist`, `search`, `empty`, `error`, `cancelled` |
| `auxline_plays_total` | `source` |
| `auxline_track_ends_total` | `reason`: `finished`, `replaced`, `stopped`, `failed` |
| `auxline_playback_faults_total` | `stage`: `source`, `decode`, `voice`, `other` |
| `auxline_voice_drops_total` | |
| `auxline_duration_seconds` | `phase`: `load`, `first_audio`, `seek` |

`auxline_playback_faults_total` counts track exceptions, `auxline_duration_seconds` is a histogram
