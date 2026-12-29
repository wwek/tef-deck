# Third-party notices

| Component | Path | Version/Source | License |
|---|---|---|---|
| Dear ImGui | `third_party/imgui/` | 1.90.4, https://github.com/ocornut/imgui | MIT (`LICENSE.txt`) |
| miniaudio | `third_party/miniaudio/miniaudio.h` | single-header, https://github.com/mackron/miniaudio | Public Domain / MIT-0 |
| nlohmann/json | `third_party/nlohmann/json.hpp` | single-header, https://github.com/nlohmann/json | MIT |
| ft8_lib | `third_party/ft8_lib/` | commit `9fec6ca39886edbf96f4f5e71edc76da5074e871`, https://github.com/kgoba/ft8_lib | MIT (`LICENSE`) |

Callsign/DXCC prefix data: derived from AD1C country-files (`cty.dat`) via
the reference console's `callsign-data.js`, converted to a compact generated
include by `scripts/convert_callsign_data.py` (attributes: AD1C / country-files.com).

Reference-only (not vendored/copied into this app): TEF668X Radio Tuner Web
Console (GPL-3.0), cloned under `.local/` for protocol/feature study; OnAir
and DTV Viewer for directory/architecture conventions.
