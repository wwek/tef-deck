#pragma once

namespace tefdeck::app {

// Headless CLI: tune/scan via RadioController and offline WAV decoding via
// DecoderEngine. Works without SDL2/ImGui (built as tefdeck_cli; also
// reachable through `tefdeck --headless ...`).
int runCli(int argc, char** argv);

} // namespace tefdeck::app
