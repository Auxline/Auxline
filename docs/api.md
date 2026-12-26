# api

only what's different from the [lavalink v4 api](https://lavalink.dev/api). `auxline.features` in `GET /v4/info` has `audioLevels`, `health` and, when it's on, `lyrics`

`encoded` is just base64 of a json, so clients that decode it themselves break. old stuff like `encodedTrack` and `track.identifier` is ignored, send `track.encoded`

### player

extras in `PATCH /v4/sessions/{id}/players/{guild}`:

| field | value | what it does |
|:--|:--|:--|
| `bitrate` | `32000` to `256000` | opus bitrate |
| `filterRamp` `seekRamp` `pauseRamp` | `0` to `1000` | fade in ms, `0` cuts |
| `audioLevels` | bool | sends `AudioLevelsEvent` every 200 ms |
| `track.audioTrackId` | id from `pluginInfo.audioTracks` | picks a dub, goes with `track.encoded` |

### migration

`POST /v4/sessions/{id}/players/{guild}/migrate` moves a playing track to another node:

```json
{ "node": "https://destination", "sessionId": "...", "password": "..." }
```

- `204` and a `PlayerMigratedEvent` once it's playing there
- the other session has to be connected, with no player in that guild
- the track has to be playing, not paused and not a live. only one migration at a time. otherwise it answers `409`
- if the other node refuses, nothing changes. if it dies midway, the player stays here paused

### lyrics

needs `lyrics=true`. times are in ms

- `GET /v4/lyrics?track=<encoded>`: `204` when there are none, `502` when lrclib is down
- `POST /v4/sessions/{id}/players/{guild}/lyrics/subscribe`: live lyrics, `DELETE` stops them

```json
{
  "text": "the lights come on",
  "lines": [{ "timestamp": 1200, "duration": 2400, "line": "the lights come on" }]
}
```

| event | what comes |
|:--|:--|
| `LyricsFoundEvent` | `lyrics`, same json as above |
| `LyricsNotFoundEvent` | nothing, there's no synced lyrics |
| `LyricsLineEvent` | `line`, `lineIndex` and `skipped` when it jumped lines |

### monitoring

- `GET /v4/auxline/health`: players, workers and the load queue
- `GET /metrics`: prometheus, needs the password
