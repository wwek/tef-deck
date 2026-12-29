#include "cli.h"

#include "tefconsole/audio/recorder.h"
#include "tefconsole/decode/decoder.h"
#include "tefconsole/engine/controller.h"
#include "tefconsole/engine/operating_mode.h"
#include "tefconsole/protocol/protocol.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

namespace tefconsole::app {
namespace {

void printUsage(FILE* stream)
{
    std::fprintf(stream,
        "TEF668X Console headless CLI\n"
        "\n"
        "Usage:\n"
        "  tef_console_cli --port <path> [--baud 115200] --tune <khz>\n"
        "  tef_console_cli --port <path> --scan <from_khz> <to_khz> <step_khz> [--timeout-ms 5000]\n"
        "  tef_console_cli --decode <mode> <file.wav>\n"
        "  tef_console --headless <same options>\n"
        "\n"
        "Options:\n"
        "  -p, --port <path>       Serial device path (e.g. /dev/cu.usbmodem0001)\n"
        "      --baud <n>          Serial baud rate (default 115200)\n"
        "      --tune <khz>        Tune to frequency in kHz\n"
        "      --scan <f> <t> <s>  Scan from/to kHz with step kHz, print CSV points\n"
        "      --timeout-ms <ms>   Wait timeout for handshake/scan (default 5000)\n"
        "      --decode <mode> <wav>  Offline decode PCM16 WAV (cw/rtty/psk31/navtex/\n"
        "                          aprs/sstv/wefax/wspr/ft8/drm), print text\n"
        "  -h, --help              Show this help\n");
}

bool parseU32(const std::string& text, uint32_t* out)
{
    if (text.empty() || text[0] == '-') {
        return false;
    }
    char* endp = nullptr;
    const unsigned long value = std::strtoul(text.c_str(), &endp, 10);
    if (endp == nullptr || *endp != '\0') {
        return false;
    }
    *out = static_cast<uint32_t>(value);
    return true;
}

bool parseDecoderMode(const std::string& token, decode::DecoderMode* out)
{
    std::string lower = token;
    for (char& c : lower) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    for (const auto& preset : engine::decoderPresets()) {
        if (preset.mode == decode::DecoderMode::Off) {
            continue;
        }
        std::string id = decode::decoderModeId(preset.mode);
        std::string label = preset.label;
        for (char& c : label) {
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        if (lower == id || lower == label) {
            *out = preset.mode;
            return true;
        }
    }
    return false;
}

bool waitSessionReady(engine::RadioController& controller, int timeout_ms)
{
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < deadline) {
        if (controller.snapshot().session_ready) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return controller.snapshot().session_ready;
}

int decodeWavFile(const std::string& mode_token, const std::string& path)
{
    decode::DecoderMode mode = decode::DecoderMode::Off;
    if (!parseDecoderMode(mode_token, &mode)) {
        std::fprintf(stderr, "error: unknown decoder mode '%s'\n", mode_token.c_str());
        return 2;
    }
    audio::WavPcm wav;
    std::string error;
    if (!audio::readWavFile(path, &wav, &error)) {
        std::fprintf(stderr, "error: cannot read WAV '%s': %s\n", path.c_str(), error.c_str());
        return 1;
    }
    decode::DecoderEngine decoders;
    decoders.selectMode(mode);
    if (wav.channels == 2) {
        const size_t frames = wav.samples.size() / 2;
        decoders.processStereo(wav.samples.data(), frames, wav.sample_rate);
    } else {
        decoders.process(wav.samples.data(), wav.samples.size(), wav.sample_rate);
    }
    const std::string text = decoders.text();
    if (!text.empty()) {
        std::fwrite(text.data(), 1, text.size(), stdout);
        if (text.back() != '\n') {
            std::fputc('\n', stdout);
        }
    }
    return 0;
}

} // namespace

int runCli(int argc, char** argv)
{
    std::string port;
    int baud = 115200;
    uint32_t tune_khz = 0;
    bool has_tune = false;
    bool has_scan = false;
    uint32_t scan_from = 0;
    uint32_t scan_to = 0;
    uint32_t scan_step = 0;
    int timeout_ms = 5000;
    bool has_decode = false;
    std::string decode_mode;
    std::string decode_path;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i] != nullptr ? argv[i] : "";
        auto need = [&](int count) -> bool {
            if (i + count >= argc) {
                std::fprintf(stderr, "error: %s requires %d argument(s)\n", arg.c_str(), count);
                return false;
            }
            return true;
        };
        if (arg == "--headless") {
            continue;
        } else if (arg == "-h" || arg == "--help") {
            printUsage(stdout);
            return 0;
        } else if (arg == "-p" || arg == "--port") {
            if (!need(1)) return 2;
            port = argv[++i];
        } else if (arg == "--baud") {
            if (!need(1)) return 2;
            uint32_t v = 0;
            if (!parseU32(argv[++i], &v) || v < 1200 || v > 4000000) {
                std::fprintf(stderr, "error: invalid baud\n");
                return 2;
            }
            baud = static_cast<int>(v);
        } else if (arg == "--tune") {
            if (!need(1)) return 2;
            if (!parseU32(argv[++i], &tune_khz) || tune_khz == 0) {
                std::fprintf(stderr, "error: invalid tune frequency\n");
                return 2;
            }
            has_tune = true;
        } else if (arg == "--scan") {
            if (!need(3)) return 2;
            if (!parseU32(argv[++i], &scan_from) || !parseU32(argv[++i], &scan_to) ||
                !parseU32(argv[++i], &scan_step) || scan_to < scan_from || scan_step == 0) {
                std::fprintf(stderr, "error: invalid scan range/step\n");
                return 2;
            }
            has_scan = true;
        } else if (arg == "--timeout-ms") {
            if (!need(1)) return 2;
            uint32_t v = 0;
            if (!parseU32(argv[++i], &v) || v == 0) {
                std::fprintf(stderr, "error: invalid timeout\n");
                return 2;
            }
            timeout_ms = static_cast<int>(std::min<uint32_t>(v, 600000));
        } else if (arg == "--decode") {
            if (!need(2)) return 2;
            decode_mode = argv[++i];
            decode_path = argv[++i];
            has_decode = true;
        } else {
            std::fprintf(stderr, "error: unknown option '%s'\n", arg.c_str());
            printUsage(stderr);
            return 2;
        }
    }

    if (!has_tune && !has_scan && !has_decode && port.empty()) {
        printUsage(stderr);
        return 2;
    }
    if ((has_tune || has_scan) && port.empty()) {
        std::fprintf(stderr, "error: --tune/--scan require --port <device>\n");
        return 2;
    }

    int result = 0;
    if (has_decode) {
        result = decodeWavFile(decode_mode, decode_path);
        if (result != 0) {
            return result;
        }
    }

    if (!port.empty()) {
        engine::RadioController controller;
        if (!controller.connect(port, baud)) {
            std::fprintf(stderr, "error: connect %s failed: %s\n", port.c_str(),
                         controller.lastError().c_str());
            return 1;
        }
        if (!waitSessionReady(controller, timeout_ms)) {
            std::fprintf(stderr, "error: handshake/OK timeout after %d ms\n", timeout_ms);
            controller.disconnect();
            return 1;
        }
        if (has_tune) {
            if (!controller.tune(tune_khz)) {
                std::fprintf(stderr, "error: tune command failed\n");
                controller.disconnect();
                return 1;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(150));
            const auto snap = controller.snapshot();
            std::printf("tuned freq_khz=%u band=%s demod=%s\n", snap.freq_khz,
                        protocol::bandName(snap.band), protocol::demodName(snap.demod));
        }
        if (has_scan) {
            if (!controller.startScan(scan_from, scan_to, scan_step, 0, false)) {
                std::fprintf(stderr, "error: scan start failed\n");
                controller.disconnect();
                return 1;
            }
            const auto deadline = std::chrono::steady_clock::now() +
                                  std::chrono::milliseconds(timeout_ms);
            auto snap = controller.snapshot();
            while (std::chrono::steady_clock::now() < deadline) {
                snap = controller.snapshot();
                if (!snap.scan_active && !snap.scan_points.empty()) {
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            snap = controller.snapshot();
            if (snap.scan_active) {
                std::fprintf(stderr, "error: scan timeout after %d ms\n", timeout_ms);
                controller.disconnect();
                return 1;
            }
            for (const auto& pt : snap.scan_points) {
                std::printf("%u,%.2f\n", pt.freq_khz, pt.level);
            }
            std::fflush(stdout);
        }
        if (!has_tune && !has_scan) {
            const auto snap = controller.snapshot();
            std::printf("connected freq_khz=%u band=%s demod=%s\n", snap.freq_khz,
                        protocol::bandName(snap.band), protocol::demodName(snap.demod));
        }
        controller.disconnect();
    }
    return result;
}

} // namespace tefconsole::app
