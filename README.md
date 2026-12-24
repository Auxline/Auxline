<p align="center">
  <img src=".github/banner.svg" alt="auxline">
</p>

<p align="center"><b>lavalink v4 compatible audio node in c</b></p>

<p align="center">
  <img src="https://img.shields.io/github/v/release/Auxline/Auxline?label=release&color=3a6ea5&labelColor=2e363e" alt="release">
  <img src="https://img.shields.io/badge/protocol-lavalink%20v4-f05d23?labelColor=2e363e" alt="protocol">
  <img src="https://img.shields.io/badge/linux-amd64%20%7C%20arm64-2ea44f?labelColor=2e363e" alt="linux">
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-apache--2.0-7c3aed?labelColor=2e363e" alt="license"></a>
</p>

<p align="center">
  <a href="#benchmark">benchmark</a> ·
  <a href="#sources">sources</a> ·
  <a href="#setup">setup</a> ·
  <a href="#connecting">connecting</a> ·
  <a href="#clients">clients</a> ·
  <a href="#config">config</a>
</p>

---

### benchmark

quick test with the same track on a ryzen 9 5900x, linux 7.3. 100% cpu is one full core

| | auxline 1.3.0 | lavalink 4.3.0 | nodelink 3.10.0 |
|:--|:-:|:-:|:-:|
| ram idle | 0.6 MiB | 303.8 MiB | 192.0 MiB |
| ram with 1 player | 0.7 MiB | 546.6 MiB | 200.8 MiB |
| cpu with 1 player | 0.05% | 2.54% | 1.12% |
| ram with 100 players | 4.3 MiB | 749.8 MiB | 311.5 MiB |
| cpu with 100 players | 1.08% | 18.64% | 11.61% |
| ram with 25 players (eq + timescale) | 3.9 MiB | 649.2 MiB | 254.0 MiB |
| cpu with 25 players (eq + timescale) | 4.55% | 45.19% | 59.31% |
| docker image | 1.03 MB | 562.2 MB | 316.4 MB |

### sources

| source | search | links | plays from |
|:--|:--|:--|:--|
| youtube | `ytsearch:`, `ytmsearch:` | youtube.com, music.youtube.com | direct |
| spotify | `spsearch:` | open.spotify.com | mirror |
| apple music | `apsearch:` | music.apple.com | mirror |
| soundcloud | `scsearch:` | soundcloud.com, on.soundcloud.com | direct |
| deezer | `dzsearch:` | deezer.com, link.deezer.com | direct with `arl` + `dzkey`, else mirror |
| amazon music | `amsearch:` | music.amazon.com | mirror |
| bandcamp | `bcsearch:` | bandcamp.com | direct |

youtube also takes `ytmradio:`, `ytrec:` and `ytmrec:`

### setup

grab [`compose.yaml`](compose.yaml) and run:

```sh
docker compose up -d
```

listens on `2777`. update with `docker compose pull && docker compose up -d`

without docker, grab the [latest release](https://github.com/Auxline/Auxline/releases/latest), extract the `.tar.gz` and run `./auxline`

for the newest commits clone `dev` and run `docker compose up -d --build`

### connecting

same as any lavalink node. with Shoukaku:

```js
const shoukaku = new Shoukaku(new Connectors.DiscordJS(client), [
    { name: "auxline", url: "localhost:2777", auth: "youshallnotpass" },
]);
```

the extra player fields are in [`docs/api.md`](docs/api.md)

### clients

any lavalink v4 client should work, as long as it's not still sending old stuff like `encodedTrack`. i know these do:

| language | works |
|:--|:--|
| typescript | [Shoukaku](https://github.com/shipgirlproject/Shoukaku) · [lavalink-client](https://github.com/tomato6966/lavalink-client) · [Poru](https://github.com/parasop/poru) · [Magmastream](https://gitryx.com/MagmaStream/magmastream) · [Moonlink.js](https://github.com/Ecliptia/moonlink.js) · [Hoshimi](https://github.com/Ganyu-Studios/Hoshimi) |
| javascript | [Riffy](https://github.com/riffy-team/riffy) · [AquaLink](https://github.com/ToddyTheNoobDud/AquaLink) |
| python | [Lavalink.py](https://github.com/Devoxin/Lavalink.py) · [lavaplay.py](https://github.com/HazemMeqdad/lavaplay.py) · [Ongaku](https://github.com/hikari-ongaku/hikari-ongaku) |
| go | [DisGoLink](https://github.com/disgoorg/disgolink) |
| java/kotlin | [Lavalink-Client](https://github.com/lavalink-devs/lavalink-client) |
| c# | [Nyra](https://github.com/Akinori107/Nyra) |

### config

runs fine without one, but you can copy [`auxline.example.conf`](auxline.example.conf) to `auxline.conf` and change what you want. the keys that don't explain themselves:

- `fade`: fade in ms for filters, seek and pause, `0` turns it off
- `clients`: youtube clients to try in order
- `oauth=true` with an empty `token`: asks you to sign in and saves the token for you
- `playback`: where mirrored tracks play from, in order. deezer gets skipped without `arl` + `dzkey`
- `ipv6`: an ipv6 block to switch address when youtube search or apple music blocks you
