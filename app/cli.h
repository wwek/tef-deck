#pragma once

namespace tefconsole::app {

// Headless CLI: tune/scan via RadioController and offline WAV decoding via
// DecoderEngine. Works without SDL2/ImGui (built as tef_console_cli; also
// reachable through `tef_console --headless ...`).
int runCli(int argc, char** argv);

} // namespace tefconsole::app
