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
  <a href="#setup">setup</a> ·
  <a href="#numbers">numbers</a> ·
  <a href="#connecting">connecting</a> ·
  <a href="#clients">clients</a> ·
  <a href="#config">config</a> ·
  <a href="#sources">sources</a>
</p>

---

### setup

grab [`compose.yaml`](compose.yaml) and [`auxline.example.conf`](auxline.example.conf), save it as `auxline.conf`, edit it and run:

```sh
docker compose up -d
```

listens on `2777`. update with `docker compose pull && docker compose up -d`

no docker? the [latest release](https://github.com/Auxline/Auxline/releases/latest) has a linux `.tar.gz` per arch. extract and run `./auxline`

if you want the newest commits clone the `dev` branch and run `docker compose up -d --build`

#### building

needs clang 23 with lld, cmake 4.3+, ninja and static boringssl, yyjson and zlib

```sh
CC=clang-23 cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DOPENSSL_ROOT_DIR=/path/to/boringssl
cmake --build build
```

`-Dlavalink=OFF` drops the lavalink v4 api and keeps only the native `/v1`

### numbers

same track on every node, passthrough and filter, not a formal benchmark

cpu is per core, so 100% is one full core

versions: auxline 1.0.0, lavalink 4.3.0, nodelink 3.10.0, rezaletlink 1.7.1

| metric | auxline | lavalink | nodelink | rezaletlink |
|:--|:-:|:-:|:-:|:-:|
| ram idle | 2.3 MiB | 303.8 MiB | 192.0 MiB | 10.3 MiB |
| ram with 1 player | 3.4 MiB | 546.6 MiB | 200.8 MiB | 15.0 MiB |
| cpu with 1 player | 0.13% | 2.54% | 1.12% | 0.92% |
| ram with 100 players | 17.7 MiB | 749.8 MiB | 311.5 MiB | 73.9 MiB |
| cpu with 100 players | 1.47% | 18.64% | 11.61% | 4.08% |
| ram with 25 players (eq + timescale) | 10.4 MiB | 649.2 MiB | 254.0 MiB | 36.6 MiB |
| cpu with 25 players (eq + timescale) | 9.11% | 45.19% | 59.31% | 35.23% |
| docker image | 5.0 MB | 562.2 MB | 316.4 MB | - |

that's a ryzen 9 5900x on linux 7.3. rezaletlink ran without docker because pulling its docker image failed

and on an old laptop (i5-4210u, 2 cores):

| metric | auxline | lavalink | nodelink | rezaletlink |
|:--|:-:|:-:|:-:|:-:|
| ram idle | 2.3 MiB | 272.9 MiB | 196.1 MiB | 9.2 MiB |
| ram with 1 player | 3.4 MiB | 348.9 MiB | 204.7 MiB | 14.5 MiB |
| cpu with 1 player | 0.21% | 5.43% | 3.44% | 1.50% |
| ram with 100 players | 17.9 MiB | 411.5 MiB | 344.5 MiB | 51.5 MiB |
| cpu with 100 players | 7.79% | 38.70% | 31.02% | 11.48% |
| ram with 25 players (eq + timescale) | 10.4 MiB | 357.3 MiB | 257.9 MiB | 34.2 MiB |
| cpu with 25 players (eq + timescale) | 29.13% | 131.70% | 113.05% | 91.07% |

somehow, nodelink only sent 74% of the expected audio with eq + timescale, lol

### connecting

auxline looks like any other lavalink node to your bot, so you connect to it the same way. here's how it goes with Shoukaku:

```js
const shoukaku = new Shoukaku(new Connectors.DiscordJS(client), [
    { name: "auxline", url: "localhost:2777", auth: "youshallnotpass" },
]);
```

using `/v1` or the extra player fields? see [`docs/api.md`](docs/api.md)

### clients

auxline speaks the current lavalink v4 api and nothing older. deprecated fields like `encodedTrack` are ignored, so clients that still send them won't work. here's where the ones i know of stand:

| language | works | doesn't work |
|:--|:--|:--|
| typescript | [Shoukaku](https://github.com/shipgirlproject/Shoukaku) · [lavalink-client](https://github.com/tomato6966/lavalink-client) · [Poru](https://github.com/parasop/poru) · [Magmastream](https://gitryx.com/MagmaStream/magmastream) · [Moonlink.js](https://github.com/Ecliptia/moonlink.js) · [Hoshimi](https://github.com/Ganyu-Studios/Hoshimi) | [Lavacord](https://github.com/lavacord/lavacord) |
| javascript | [Riffy](https://github.com/riffy-team/riffy) · [AquaLink](https://github.com/ToddyTheNoobDud/AquaLink) | - |
| python | [Lavalink.py](https://github.com/Devoxin/Lavalink.py) · [lavaplay.py](https://github.com/HazemMeqdad/lavaplay.py) · [Ongaku](https://github.com/hikari-ongaku/hikari-ongaku) | [Wavelink](https://github.com/PythonistaGuild/Wavelink) · [Pomice](https://github.com/cloudwithax/pomice) · [Mafic](https://github.com/ooliver1/mafic) · [lava-lyra](https://github.com/ParrotXray/lava-lyra) |
| go | [DisGoLink](https://github.com/disgoorg/disgolink) | - |
| java/kotlin | [Lavalink-Client](https://github.com/lavalink-devs/lavalink-client) | - |
| c# | [Nyra](https://github.com/Akinori107/Nyra) | [Lavalink4NET](https://github.com/angelobreuer/Lavalink4NET) · [DisCatSharp](https://github.com/Aiko-IT-Systems/DisCatSharp) |

### config

everything lives in [`auxline.example.conf`](auxline.example.conf). most keys explain themselves, the ones that don't:

- `filter_ramp`, `seek_ramp`, `pause_ramp`: fade length in ms, default `250`, max `1000`, `0` disables
- `clients`: youtube clients to try in order
- `oauth = true` with an empty `token`: asks you to sign in on startup and saves the token

### sources

you can search and play from all of these out of the box:

| source | search | links | plays from |
|:--|:--|:--|:--|
| youtube | `ytsearch:`, `ytmsearch:` | youtube.com, music.youtube.com | direct |
| spotify | `spsearch:` | open.spotify.com | youtube match |
| apple music | `apsearch:` | music.apple.com | youtube match |
| soundcloud | `scsearch:` | soundcloud.com, on.soundcloud.com | direct |
| deezer | `dzsearch:` | deezer.com, link.deezer.com | youtube match |
| amazon music | `amsearch:` | music.amazon.com | youtube match |
| audius | `ausearch:` | audius.co | direct |
| bandcamp | `bcsearch:` | bandcamp.com | direct |

youtube also takes `ytmartist:`, `ytmradio:`, `ytrec:` and `ytmrec:`
