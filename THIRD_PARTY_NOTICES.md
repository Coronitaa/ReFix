# Third-party notices

ReFix itself is licensed under GPL-3.0-or-later (see [LICENSE](LICENSE)). The components below are third-party code or SDK files in this repository. Each keeps its own licence. Paths are relative to the repository root. Directories `bin/`, `release/` and `build/` (compiled output) are not listed here.

| Component | Path | Licence | Source |
|---|---|---|---|
| Dear ImGui 1.91.8 (incl. stb_truetype / stb_rectpack derived headers `imstb_*.h`) | `src/imgui/` | MIT | https://github.com/ocornut/imgui |
| MinHook | `src/minhook/`, `src/include/MinHook.h` | BSD-2-Clause (see `src/minhook/LICENSE.txt`) | Tsuda Kageyu |
| JSON for Modern C++ 3.11.3 | `third_party/nlohmann/json.hpp` | MIT | https://github.com/nlohmann/json |
| csgo_gc (schema / keyvalue reference) | `src/csgo_schema.*`, `src/keyvalue.*` | BSD-2-Clause | https://github.com/mikkokko/csgo_gc |
| miniz 3.1.2 | `src/mods/miniz/` | MIT (text in `miniz.c`) | upstream miniz project |
| Monocypher | `src/mods/crypto/monocypher*.{c,h}` | BSD-2-Clause or CC0-1.0 (dual licence, choose one) | https://monocypher.org |
| xxHash XXH64 port | `src/mods/wasm3/m3_xxh64.c` | BSD-2-Clause (per file header) | https://github.com/Cyan4973/xxHash |
| Microsoft Fluent System Icons (glyphs in ReFix icon font) | `src/overlay/refix_icons_font.h` | MIT, Copyright (c) 2020 Microsoft | https://github.com/microsoft/fluentui-system-icons |
| Microsoft WebView2 SDK 1.0.2903.40 (headers and loader) | `src/webview2/` | Microsoft BSD-style licence (see `src/webview2/LICENSE.txt`) | NuGet Microsoft.Web.WebView2 |
| CS:GO protobuf definitions | `third_party/protos/csgo/` | No explicit licence; "fair use for interoperability" per file | https://github.com/SteamDatabase/Protobufs (commit 5414eb56e4a033fefbe667f1988af5297864a784) |
| wasm3 interpreter (headers and sources) | `src/mods/wasm3/` | Not stated in the folder; upstream is MIT | https://github.com/wasm3/wasm3 |
| Steamworks SDK headers | `src/include/steam/`, `src/steam_*` helper headers | Valve Steamworks SDK licence (headers) | https://partner.steamgames.com/ |
| Epic Online Services SDK headers | `src/eossdk/sdk/`, `src/eossdk/gen/` | Epic Games EOS SDK licence | https://dev.epicgames.com/docs/epic-online-services |

## Not found

- No code from Goldberg / gbe_fork (LGPL-3.0) is vendored. The only matches are identifiers and file-format handling that refer to the Goldberg emulator.

## Notas

- **Steamworks SDK and EOS SDK headers** (`src/include/steam/`, `src/eossdk/sdk/`): their licences restrict redistribution and do not grant GPL-compatible terms. Check that shipping these headers in a GPL repository is allowed, or replace them with self-written declarations.
- **CS:GO protobufs** (`third_party/protos/csgo/`): no explicit licence. Confirm before redistributing under GPL.
- **wasm3** (`src/mods/wasm3/`): the folder has no licence file. Add the upstream MIT text.
- **bin/**: contains redistributed binaries (for example `steam_api64.dll`, EOS DLLs). Not inspected here.

## Full notices (previous list)

```
# THIRD PARTY NOTICES

This project incorporates code and assets from the following third-party projects:

---

## csgo_gc
Source: https://github.com/mikkokko/csgo_gc
License: BSD-2-Clause

Copyright (c) 2024-2026, Mikko Kokko
Copyright (c) 2024-2026, Theeto

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice, this
   list of conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

---

## SteamDatabase/Protobufs
Source: https://github.com/SteamDatabase/Protobufs
Commit: 5414eb56e4a033fefbe667f1988af5297864a784
Copyright (c) Valve Corporation. All rights reserved.
Protobuf message definitions used under fair use for interoperability.


---

## JSON for Modern C++ (nlohmann/json)
Source: https://github.com/nlohmann/json
License: MIT License
Copyright (c) 2013-2022 Niels Lohmann <https://nlohmann.me>
Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files (the "Software"), to deal in the Software without restriction.

```
