# contributing to auxline

open prs against `dev`. keep your branch up to date by rebasing, not merging. no comments in code, ci rejects them. names should be enough. the only exception is the `SPDX-License-Identifier` line at the top of each file

## commits and pr titles

use these prefixes:

- `feat:` for new functionality
- `fix:` for bug fixes
- `docs:` for documentation changes
- `refactor:` for reorganizing existing code
- `chore:` for anything that keeps behavior the same, like formatting, ci and dependency bumps

skip scopes, i dont like it

`!` before the colon if it breaks something. `feat`, `fix` and `!` go to the release notes

## before you open a pr

format the code with the latest clang-format and check that the image builds

```sh
clang-format -i $(find src -type f)
docker build .
```

building without docker needs clang 23

```sh
CC=clang-23 ./build.sh
```

if you touched playback, voice or a source, test it with a real bot playing audio
