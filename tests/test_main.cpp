#include "tefconsole/audio/recorder.h"
#include "tefconsole/decode/decoder.h"
#include "tefconsole/dsp/spectrum.h"
#include "tefconsole/engine/controller.h"
#include "tefconsole/protocol/protocol.h"
#include "tefconsole/protocol/rds.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <thread>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

using namespace tefconsole;

namespace {

int g_failures = 0;
int g_checks = 0;

void check(bool condition, const std::string& name, const std::string& detail = "")
{
    ++g_checks;
    if (condition) {
        std::cout << "[ok] " << name << "\n";
    } else {
        ++g_failures;
        std::cerr << "[FAIL] " << name;
        if (!detail.empty()) {
            std::cerr << ": " << detail;
        }
        std::cerr << "\n";
    }
}

class LoopbackTransport final : public io::Transport {
public:
    bool open(const std::string&, int) override
    {
        open_ = true;
        return true;
    }
    void close() override { open_ = false; }
    bool isOpen() const override { return open_; }
    int read(uint8_t* buffer, size_t max_len, int) override
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!open_) {
            return -1;
        }
        if (rx_pos_ >= rx_.size()) {
            return 0;
        }
        size_t n = std::min(max_len, rx_.size() - rx_pos_);
        std::memcpy(buffer, rx_.data() + rx_pos_, n);
        rx_pos_ += n;
        return static_cast<int>(n);
    }
    int write(const uint8_t* data, size_t len) override
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!open_) {
            return -1;
        }
        tx_.append(reinterpret_cast<const char*>(data), len);
        return static_cast<int>(len);
    }
    std::string lastError() const override { return {}; }

    void queueRx(const std::string& line)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        rx_.insert(rx_.end(), line.begin(), line.end());
        rx_.push_back('\n');
    }
    std::string takeTx()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        std::string out;
        out.swap(tx_);
        return out;
    }

private:
    mutable std::mutex mutex_;
    bool open_ = false;
    std::vector<uint8_t> rx_;
    size_t rx_pos_ = 0;
    std::string tx_;
};

void testProtocolEncoding()
{
    using namespace protocol;
    check(commandMode(TunerMode::FM) == "M0", "encode M0");
    check(commandMode(TunerMode::SAM) == "M5", "encode M5");
    check(commandTune(87500) == "T87500", "encode tune");
    check(commandTune(7000, 42) == "T7000,42", "encode tune with fine");
    check(commandFine(99) == "E99", "encode fine");
    check(commandBandwidth(2700) == "W2700", "encode bandwidth");
    check(commandVolume(75) == "Y75", "encode volume");
    check(commandDeemphasis(1) == "D1", "encode deemphasis");
    check(commandAgc(2) == "A2", "encode agc");
    check(commandOutputMode(0) == "B0", "encode output mode");
    check(commandSquelch(-1) == "Q-1", "encode squelch");
    check(commandAntenna(1) == "Z1", "encode antenna");
    check(commandEqIms(true, false, true) == "G101", "encode eq/ims/nr");
    check(commandSsbAgc(true) == "L1", "encode ssb agc");
    check(commandNarrowPitch(700) == "N700", "encode narrow pitch");
    check(commandCalibrationPpm(-12) == "O-12", "encode calibration");
    check(commandScanFrom(87500) == "Sa87500", "encode scan from");
    check(commandScanTo(108000) == "Sb108000", "encode scan to");
    check(commandScanStep(100) == "Sc100", "encode scan step");
    check(commandScanBandwidth(200000) == "Sw200000", "encode scan bw");
    check(commandScanStart(false) == "S", "encode scan single");
    check(commandScanStart(true) == "Sm", "encode scan repeat");
    check(commandScanStop() == "x", "encode scan stop");
}

void testProtocolParsing()
{
    using namespace protocol;
    auto ev = parseLine("OK");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::Ok, "parse OK");

    ev = parseLine("X");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::Disconnect, "parse X");

    ev = parseLine("E_BUSY");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::Error && ev[0].error == "BUSY", "parse E_BUSY");

    ev = parseLine("E42");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::Fine && ev[0].fine_10hz == 42, "parse fine E42");

    ev = parseLine("M5");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::Mode &&
              ev[0].mode == TunerMode::SAM, "parse M5");

    ev = parseLine("T87500,10");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::Frequency &&
              ev[0].freq_khz == 87500 && ev[0].step_khz == 10, "parse T freq,step");

    ev = parseLine("Ss-12.3,15,20,236");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::Signal &&
              ev[0].stereo == StereoState::Stereo && std::fabs(ev[0].level + 12.3) < 1e-6 &&
              ev[0].value == 15 && ev[0].value2 == 20 && ev[0].value3 == 236, "parse S signal");

    ev = parseLine("P1A2B");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::Pi && ev[0].pi_hex == 0x1A2B, "parse P PI");

    ev = parseLine("R0001ABCD12340F");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::Rds &&
              ev[0].rds_b == 0x0001 && ev[0].rds_c == 0xABCD &&
              ev[0].rds_d == 0x1234 && ev[0].rds_err == 0x0F, "parse R legacy RDS");

    ev = parseLine("G101");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::EqIms &&
              ev[0].value == 1 && ev[0].value2 == 0 && ev[0].value3 == 1, "parse G eq/ims/nr");

    ev = parseLine("UB");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::ScanBegin, "parse UB");

    ev = parseLine("U87000=12.34");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::ScanPoint &&
              ev[0].freq_khz == 87000 && std::fabs(ev[0].level - 12.34) < 1e-6, "parse single scan point");

    ev = parseLine("U87000=12.3,87100=45.6");
    check(ev.size() == 2 && ev[0].type == WireEvent::Type::ScanPoint &&
              ev[0].freq_khz == 87000 && ev[1].freq_khz == 87100, "parse comma scan pass");

    ev = parseLine("UE");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::ScanEnd, "parse UE");

    ev = parseLine("C0");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::SeekDone, "parse C0");
}

void testRdsDecoder()
{
    using namespace protocol;
    RdsDecoder dec;
    dec.setPi(0x1A2B);
    check(dec.pi() == 0x1A2B, "RDS PI set");

    // Group 0A: PS "TEST    " plus AF 1 (87.6 MHz) in C.
    // B = group0 A, TP=1, PTY=10 (Pop Music), TA=0, MS=0, pos=0 => 0x0000 | (1<<10) | (10<<5) = 0x0540
    RdsGroup g0;
    g0.b = 0x0540;
    g0.c = 0x0101;
    g0.d = ('T' << 8) | 'E';
    g0.err = 0;
    auto ch = dec.group(g0);
    check(ch.pty && dec.pty() == 10, "RDS PTY decode");
    check(dec.tp() && ch.ps, "RDS TP/PS flags");
    check(dec.ps() == "TE", "RDS PS partial", dec.ps());

    g0.b = 0x0541;
    g0.d = ('S' << 8) | 'T';
    dec.group(g0);
    g0.b = 0x0542;
    g0.d = (' ' << 8) | ' ';
    dec.group(g0);
    g0.b = 0x0543;
    g0.d = (' ' << 8) | ' ';
    dec.group(g0);
    check(dec.ps() == "TEST", "RDS PS complete", dec.ps());
    check(dec.afCodes().size() == 1 && dec.afCodes()[0] == 0x01, "RDS AF decode");
    check(RdsDecoder::afToFreqKhz(1) == 87500 && RdsDecoder::afToFreqKhz(2) == 87510,
          "RDS AF to kHz");

    // Group 2A radio text: B: group 2, version A(0), TP, PTY, A/B flag=0, pos=0
    // 2<<12 = 0x2000; PTY 10<<5=0x140; TP 0x400 => 0x2540
    RdsGroup g2;
    g2.b = 0x2540;
    g2.c = ('H' << 8) | 'I';
    g2.d = ('!' << 8) | ' ';
    g2.err = 0;
    auto ch2 = dec.group(g2);
    check(ch2.rt && dec.rt() == "HI!", "RDS RT decode", dec.rt());
}

void testSpectrum()
{
    using namespace dsp;
    std::vector<std::complex<float>> data(64);
    for (size_t i = 0; i < data.size(); ++i) {
        data[i] = {static_cast<float>(std::cos(2.0 * 3.141592653589793 * 4.0 * i / 64.0)), 0.0f};
    }
    fft(data, false);
    size_t peak = 0;
    float peak_mag = 0;
    for (size_t i = 1; i < data.size() / 2; ++i) {
        float mag = std::abs(data[i]);
        if (mag > peak_mag) {
            peak_mag = mag;
            peak = i;
        }
    }
    check(peak == 4 && peak_mag > 30.0f, "FFT tone bin peak");

    SpectrumAnalyzer analyzer({.fft_size = 1024, .sample_rate = 48000.0f, .waterfall_rows = 8,
                               .min_db = -120.0f, .max_db = 0.0f});
    std::vector<float> tone(4096);
    for (size_t i = 0; i < tone.size(); ++i) {
        tone[i] = 0.5f * std::sin(2.0f * 3.14159265f * 1000.0f * static_cast<float>(i) / 48000.0f);
    }
    analyzer.process(tone.data(), tone.size());
    auto snap = analyzer.snapshot();
    size_t bin_peak = 0;
    for (size_t i = 1; i < snap.bins_db.size(); ++i) {
        if (snap.bins_db[i] > snap.bins_db[bin_peak]) {
            bin_peak = i;
        }
    }
    float freq = snap.frequencies_hz[bin_peak];
    check(std::fabs(freq - 1000.0f) <= 50.0f, "spectrum 1 kHz tone peak",
          std::to_string(freq));
    check(snap.waterfall_rows > 0, "spectrum waterfall populated");
}

void testCwDecoder()
{
    decode::CwDecoder cw;
    cw.setToneHz(700.0);
    cw.setWpm(20.0);
    // Encode "CQ DE TEF" at 20 WPM: dit=60ms, mark 700Hz amplitude 0.7.
    const double sr = 48000.0;
    const double dit = 0.060;
    auto add_tone = [&](std::vector<float>& out, double seconds, bool tone) {
        size_t start = out.size();
        size_t n = static_cast<size_t>(seconds * sr);
        out.resize(start + n);
        for (size_t i = 0; i < n; ++i) {
            double t = static_cast<double>(i) / sr;
            out[start + i] = tone ? static_cast<float>(0.7 * std::sin(2.0 * 3.141592653589793 * 700.0 * t))
                                  : 0.0f;
        }
    };
    auto add_morse = [&](std::vector<float>& out, const std::string& morse) {
        for (size_t i = 0; i < morse.size(); ++i) {
            char c = morse[i];
            if (c == '.') add_tone(out, dit, true);
            else if (c == '-') add_tone(out, dit * 3.0, true);
            if (i + 1 < morse.size()) add_tone(out, dit, false);
        }
    };
    std::vector<float> audio;
    add_tone(audio, 0.1, false);
    add_morse(audio, "-.-.");
    add_tone(audio, dit * 2.0, false);
    add_morse(audio, "--.-");
    add_tone(audio, dit * 6.0, false);
    add_morse(audio, "-..");
    add_tone(audio, dit * 2.0, false);
    add_morse(audio, ".");
    add_tone(audio, dit * 6.0, false);
    add_morse(audio, "-");
    add_tone(audio, dit * 2.0, false);
    add_morse(audio, ".");
    add_tone(audio, dit * 2.0, false);
    add_morse(audio, "..-.");
    add_tone(audio, dit * 6.0, false);

    cw.process(audio.data(), audio.size(), 48000);
    std::string decoded = cw.text();
    check(decoded.find("CQ") != std::string::npos &&
              decoded.find("DE") != std::string::npos &&
              decoded.find("TEF") != std::string::npos,
          "CW decodes CQ DE TEF", decoded);
}

void testRttyDecoder()
{
    decode::RttyDecoder rtty;
    rtty.configure(2125.0, 2295.0, 45.45, false);
    const double sr = 48000.0;
    const double baud = 45.45;
    const double bit = 1.0 / baud;
    // ITA2 "TEST": T=16, E=1, S=5, T=16 (LSB first), start=0, stop=1.
    const int codes[] = {16, 1, 5, 16};
    std::vector<float> audio;
    auto add_fsk = [&](double seconds, bool mark) {
        size_t start = audio.size();
        size_t n = static_cast<size_t>(seconds * sr);
        audio.resize(start + n);
        double freq = mark ? 2125.0 : 2295.0;
        for (size_t i = 0; i < n; ++i) {
            double t = static_cast<double>(start + i) / sr;
            audio[start + i] = static_cast<float>(0.8 * std::sin(2.0 * 3.141592653589793 * freq * t));
        }
    };
    add_fsk(bit * 5.0, true); // idle mark
    for (int code : codes) {
        add_fsk(bit, false); // start
        for (int b = 0; b < 5; ++b) {
            add_fsk(bit, ((code >> b) & 1) != 0);
        }
        add_fsk(bit * 1.5, true); // stop
    }
    add_fsk(bit * 3.0, true);
    rtty.process(audio.data(), audio.size(), 48000);
    check(rtty.text().find("TEST") != std::string::npos, "RTTY decodes TEST", rtty.text());
}

void testWavRecorder()
{
    const std::string path = "/tmp/tef_console_test.wav";
    audio::WavRecorder rec;
    check(rec.start(path, 48000, 2), "WAV recorder start");
    std::vector<float> frames(480 * 2, 0.25f);
    check(rec.writeFrames(frames.data(), 480), "WAV write frames");
    check(rec.stop(), "WAV stop");
    std::ifstream in(path, std::ios::binary);
    char header[12] = {};
    in.read(header, 12);
    check(std::memcmp(header, "RIFF", 4) == 0 && std::memcmp(header + 8, "WAVE", 4) == 0,
          "WAV header written");
    in.seekg(0, std::ios::end);
    check(in.tellg() == 44 + 480 * 2 * 2, "WAV size matches 480 stereo frames");
    std::remove(path.c_str());
}

void testControllerLoopback()
{
    auto transport = std::make_unique<LoopbackTransport>();
    LoopbackTransport* raw = transport.get();
    engine::RadioController controller(std::move(transport));
    std::atomic<int> events{0};
    controller.setEventCallback([&]() { events.fetch_add(1); });
    check(controller.connect("loop", 115200), "controller connects loopback");
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    check(raw->takeTx() == "x\n", "controller sends handshake");
    raw->queueRx("OK");
    raw->queueRx("T87500,1");
    raw->queueRx("M0");
    raw->queueRx("Ss-12.3,15,20,236");
    raw->queueRx("P1A2B");
    raw->queueRx("UB");
    raw->queueRx("U87000=12.3");
    raw->queueRx("U87100=45.6");
    raw->queueRx("UE");
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    auto snap = controller.snapshot();
    check(snap.connected && snap.session_ready, "controller session ready");
    check(snap.freq_khz == 87500 && snap.mode == protocol::TunerMode::FM, "controller state freq/mode");
    check(snap.stereo == protocol::StereoState::Stereo && std::fabs(snap.level_dbf + 12.3) < 1e-6,
          "controller signal state");
    check(snap.rds.pi == 0x1A2B, "controller RDS PI");
    check(snap.scan_points.size() == 2 && !snap.scan_active, "controller scan points");
    controller.tune(87600);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    check(raw->takeTx() == "T87600\n", "controller tune command");
    controller.disconnect();
    check(events.load() > 0, "controller callbacks fired");
}

} // namespace

int main()
{
    testProtocolEncoding();
    testProtocolParsing();
    testRdsDecoder();
    testSpectrum();
    testCwDecoder();
    testRttyDecoder();
    testWavRecorder();
    testControllerLoopback();

    std::cout << "tef_console tests: " << (g_checks - g_failures) << "/" << g_checks
              << " passed\n";
    if (g_failures > 0) {
        std::cerr << g_failures << " test(s) failed\n";
        return 1;
    }
    return 0;
}
