# contributing to auxline

open prs against `dev`. keep your branch up to date by rebasing, not merging. skip comments in code, names should be enough

## commits and pr titles

use these prefixes:

- `feat:` for new functionality
- `fix:` for bug fixes
- `docs:` for documentation changes
- `refactor:` for reorganizing existing code
- `chore:` for anything that keeps behavior the same, like formatting, ci and dependency bumps

skip scopes. write `fix: handle opus seek`, not `fix(opus): handle seek`. if the area matters, put it in the subject

put `!` before the colon for a breaking change. `feat`, `fix`, and breaking changes end up in the release notes, so write the subject for someone reading them

## local checks

you'll need docker and the most recent clang-format (`pip install clang-format` matches ci). format the code and make sure the image builds. the first build takes a while, later ones are cached:

```sh
git ls-files '*.c' '*.h' | xargs clang-format -i
docker build .
```

anything that touches playback, voice or a source should be tested with a real bot playing audio
