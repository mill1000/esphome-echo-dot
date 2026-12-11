# deps/

Third-party source dependencies, tracked as **git submodules pinned by tag
or commit** (PLAN.md §3). No vendored copies and no in-repo downloads of
source — a submodule gitlink is the pin; the source stays upstream.

Binary artifacts (the NDK, wake models, OEM libraries) do **not** live here:
they are downloaded at setup time and verified against `manifest.yaml`
(`scripts/artifacts.py`), into `build/` or `models/`.

Submodule convention: `deps/<repo-name>` checked out at the pinned ref.
