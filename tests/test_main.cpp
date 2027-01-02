#include "tefdeck/audio/audio_engine.h"
#include "tefdeck/audio/audio_pipeline.h"
#include "tefdeck/audio/audio_prefs.h"
#include "tefdeck/audio/net_audio_receiver.h"
#include "tefdeck/audio/recorder.h"
#include "tefdeck/decode/decoder.h"
#include "tefdeck/dsp/dsp_ring_iq.h"
#include "tefdeck/dsp/iq_demodulator.h"
#include "tefdeck/dsp/spectrum.h"
#include "tefdeck/engine/callsign_lookup.h"
#include "tefdeck/engine/console_engine.h"
#include "tefdeck/engine/controller.h"
#include "tefdeck/engine/decode_log_exporter.h"
#include "tefdeck/engine/favorites.h"
#include "tefdeck/engine/operating_mode.h"
#include "tefdeck/engine/radio_map.h"
#include "tefdeck/engine/server_profiles.h"
#include "tefdeck/engine/signal_routing.h"
#include "tefdeck/engine/spectrum_routing.h"
#include "tefdeck/engine/update_checker.h"
#include "tefdeck/engine/wefax_scheduler.h"
#include "tefdeck/io/queue_transport.h"
#include "tefdeck/io/tcp_transport.h"
#include "tefdeck/io/transport.h"
#include "tefdeck/protocol/protocol.h"
#include "tefdeck/protocol/rds.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <ft8/constants.h>
#include <ft8/encode.h>
#include <ft8/message.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <mutex>
#include <thread>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

using namespace tefdeck;

namespace {

int g_failures = 0;
int g_checks = 0;

std::string tempTestPath(const char* filename)
{
#if defined(_WIN32)
    const char* tmp = std::getenv("TEMP");
    if (!tmp || !*tmp) tmp = std::getenv("TMP");
    if (!tmp || !*tmp) tmp = ".";
    std::string dir(tmp);
    if (!dir.empty() && dir.back() != '\\' && dir.back() != '/') {
        dir.push_back('\\');
    }
    return dir + filename;
#else
    return std::string("/tmp/") + filename;
#endif
}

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

template <typename Pred>
bool waitUntil(Pred pred, int timeout_ms = 2000)
{
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < deadline) {
        if (pred()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
    return pred();
}

class LoopbackTransport final : public io::Transport {
public:
    bool open(const std::string&, int) override
    {
        std::lock_guard<std::mutex> lock(mutex_);
        open_ = true;
        fail_reads_ = false;
        rx_.clear();
        rx_pos_ = 0;
        return true;
    }
    void close() override
    {
        std::lock_guard<std::mutex> lock(mutex_);
        open_ = false;
    }
    bool isOpen() const override
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return open_;
    }
    int read(uint8_t* buffer, size_t max_len, int) override
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!open_ || fail_reads_) {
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
    void queueRaw(const std::string& bytes)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        rx_.insert(rx_.end(), bytes.begin(), bytes.end());
    }
    void failReads()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        fail_reads_ = true;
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
    bool fail_reads_ = false;
    std::vector<uint8_t> rx_;
    size_t rx_pos_ = 0;
    std::string tx_;
};

std::string iqHexByte(uint8_t b)
{
    static const char* const kHex = "0123456789abcdef";
    std::string out;
    out.push_back(kHex[(b >> 4) & 0x0F]);
    out.push_back(kHex[b & 0x0F]);
    return out;
}

std::string makeIqChunkHex(int base_index, int pairs)
{
    std::string out;
    for (int p = 0; p < pairs; ++p) {
        const int16_t i = static_cast<int16_t>(base_index + p);
        const int16_t q = static_cast<int16_t>(-(base_index + p) - 100);
        const uint16_t ui = static_cast<uint16_t>(i);
        const uint16_t uq = static_cast<uint16_t>(q);
        out += iqHexByte(static_cast<uint8_t>(ui & 0xFF));
        out += iqHexByte(static_cast<uint8_t>((ui >> 8) & 0xFF));
        out += iqHexByte(static_cast<uint8_t>(uq & 0xFF));
        out += iqHexByte(static_cast<uint8_t>((uq >> 8) & 0xFF));
    }
    return out;
}

std::string makeIqMetaLine(uint32_t seq, bool stream, int block, int blocks, int t_ms,
                           int pairs, int fs, int center, bool inverted)
{
    std::string line = "@IQ,meta,seq=" + std::to_string(seq) + ",tap=dsp_ring,mode=";
    line += stream ? "stream" : "snapshot";
    if (stream) {
        line += ",block=" + std::to_string(block) + ",blocks=" + std::to_string(blocks) +
                ",t_ms=" + std::to_string(t_ms);
    }
    line += ",pairs=" + std::to_string(pairs) + ",fs=" + std::to_string(fs) +
            ",center=" + std::to_string(center) +
            ",inverted=" + (inverted ? "1" : "0");
    return line;
}

void appendSyntheticIqBlockLines(std::vector<std::string>* lines, uint32_t seq, bool stream,
                                 int block, int blocks, int t_ms, int pairs, int fs,
                                 int center, bool inverted, int skip_chunk = -1,
                                 bool reverse_chunks = false, int short_pairs = -1)
{
    lines->push_back(makeIqMetaLine(seq, stream, block, blocks, t_ms, pairs, fs, center,
                                    inverted));
    const int chunk_count = (pairs + dsp::kDspRingIqPairsPerChunk - 1) /
                            dsp::kDspRingIqPairsPerChunk;
    for (int n = 0; n < chunk_count; ++n) {
        const int ci = reverse_chunks ? (chunk_count - 1 - n) : n;
        if (ci == skip_chunk) continue;
        const int base = ci * dsp::kDspRingIqPairsPerChunk;
        int pc = std::min(dsp::kDspRingIqPairsPerChunk, pairs - base);
        if (ci == 0 && short_pairs >= 0) pc = std::min(pc, short_pairs);
        lines->push_back("@IQ,data," + std::to_string(seq) + "," + std::to_string(ci) + "," +
                         makeIqChunkHex(base, pc));
    }
    lines->push_back("@IQ,END," + std::to_string(seq));
}

bool feedDspRingIqLine(dsp::DspRingIqAssembler& assembler, const std::string& line,
                       uint64_t now_ms)
{
    const auto events = protocol::parseLine(line);
    bool handled = false;
    for (const auto& ev : events) {
        switch (ev.type) {
        case protocol::WireEvent::Type::ExtIqMeta: {
            dsp::DspRingIqMeta meta;
            meta.seq = ev.iq_seq;
            meta.tap = ev.iq_tap;
            meta.mode = ev.iq_mode;
            meta.stream = ev.iq_stream;
            meta.block = ev.iq_block;
            meta.blocks = ev.iq_blocks;
            meta.t_ms = ev.iq_t_ms;
            meta.pairs = ev.iq_pairs;
            meta.fs_hz = ev.iq_fs_hz;
            meta.center_hz = ev.iq_center_hz;
            meta.inverted = ev.iq_inverted;
            assembler.onMeta(meta, now_ms);
            handled = true;
            break;
        }
        case protocol::WireEvent::Type::ExtIqData:
            assembler.onData(ev.iq_seq, ev.iq_chunk, ev.iq_hex, now_ms);
            handled = true;
            break;
        case protocol::WireEvent::Type::ExtIqEnd:
            assembler.onEnd(ev.iq_seq, now_ms);
            handled = true;
            break;
        case protocol::WireEvent::Type::ExtIqStreamEnd: {
            dsp::DspRingIqStreamSummary summary;
            summary.valid = true;
            summary.ok = ev.iq_ok;
            summary.failed = ev.iq_failed;
            summary.elapsed_ms = ev.iq_elapsed_ms;
            summary.avg_block_ms = ev.iq_avg_block_ms;
            summary.blocks = ev.iq_blocks;
            assembler.onStreamEnd(summary, now_ms);
            handled = true;
            break;
        }
        case protocol::WireEvent::Type::ExtError:
            if (assembler.requestPending()) {
                assembler.onError(ev.error, ev.text, now_ms);
            }
            handled = true;
            break;
        default:
            break;
        }
    }
    return handled;
}

bool readFixtureLines(const char* filename, std::vector<std::string>* lines)
{
    lines->clear();
    std::string path = "tests/fixtures/";
    path += filename;
#ifdef TEF_DECK_SOURCE_DIR
    path = std::string(TEF_DECK_SOURCE_DIR) + "/tests/fixtures/" + filename;
#endif
    std::ifstream in(path);
    if (!in) {
        return false;
    }
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (!line.empty()) {
            lines->push_back(line);
        }
    }
    return !lines->empty();
}

dsp::DspRingIqBlock makeSyntheticIqBlock(uint32_t seq, bool stream, int block, int blocks,
                                         int t_ms, int pairs, int fs, int center,
                                         bool inverted)
{
    dsp::DspRingIqBlock block_data;
    block_data.meta.seq = seq;
    block_data.meta.tap = "dsp_ring";
    block_data.meta.mode = stream ? "stream" : "snapshot";
    block_data.meta.stream = stream;
    block_data.meta.block = block;
    block_data.meta.blocks = blocks;
    block_data.meta.t_ms = t_ms;
    block_data.meta.pairs = pairs;
    block_data.meta.fs_hz = fs;
    block_data.meta.center_hz = center;
    block_data.meta.inverted = inverted;
    block_data.expected_pairs = pairs;
    block_data.expected_chunks = (pairs + dsp::kDspRingIqPairsPerChunk - 1) /
                                 dsp::kDspRingIqPairsPerChunk;
    block_data.chunks_received = block_data.expected_chunks;
    block_data.complete = true;
    for (int i = 0; i < pairs; ++i) {
        const int16_t iv = static_cast<int16_t>(((i % 11) - 5) * 100);
        const int16_t qv = static_cast<int16_t>(((i % 7) - 3) * 100);
        block_data.raw.emplace_back(iv, qv);
        block_data.iq.emplace_back(static_cast<float>(iv) / 32768.0f,
                                   static_cast<float>(qv) / 32768.0f);
    }
    return block_data;
}

void testProtocolEncoding()
{
    using namespace protocol;
    check(commandMode(TunerMode::FM) == "M0", "encode M0");
    check(commandMode(TunerMode::AM) == "M1", "encode M1 (M2..M5 retired)");
    check(commandTune(87500) == "T87500", "encode tune");
    check(commandTune(7000, 42) == "T7000,42", "encode tune with fine");
    check(commandBandwidth(2700) == "W2700", "encode bandwidth");
    check(commandVolume(75) == "Y75", "encode volume");
    check(commandDeemphasis(1) == "D1", "encode deemphasis");
    check(commandAgc(2) == "A2", "encode agc");
    check(commandOutputMode(0) == "B0", "encode output mode");
    check(commandSquelch(-1) == "Q-1", "encode squelch");
    check(commandAntenna(1) == "Z1", "encode antenna");
    check(commandEqIms(true, false, true) == "G10",
          "encode eq/ims strictly 2 binary digits");
    check(commandScanFrom(87500) == "Sa87500", "encode scan from");
    check(commandScanTo(108000) == "Sb108000", "encode scan to");
    check(commandScanStep(100) == "Sc100", "encode scan step");
    check(commandScanBandwidth(200000) == "Sw200000", "encode scan bw");
    check(commandScanStart(false) == "S", "encode scan single");
    check(commandScanStart(true) == "Sm", "encode scan repeat");
    check(commandScanStop().empty(), "encode scan stop (empty line)");

    // FMDX/XDR Layer A extensions.
    check(commandSeek(1) == "C1" && commandSeek(2) == "C2", "encode seek C1/C2");
    check(commandAutoSquelch() == "H" && commandAutoSquelch(true) == "H1" &&
              commandAutoSquelch(false) == "H0", "encode auto squelch H");
    check(commandQualityInterval(200) == "I200", "encode quality interval I200");
    check(commandDxScan(true) == "J1" && commandDxScan() == "J", "encode dx scan J");
    check(commandScanHold(5) == "K5", "encode scan hold K");
    check(commandScanFilter(2) == "Sf2" && commandScanAntenna(1) == "Sz1",
          "encode scan filter/antenna Sf/Sz");
    check(commandFilterIndex(3) == "F3", "encode filter index F");
    check(commandAlignmentDb(12) == "V12", "encode alignment V");

    // Layer B Clean Slate @ extension namespace (7 Core + Optional).
    check(commandExtCap() == "@CAP", "encode @CAP");
    check(commandExtInfo() == "@INFO", "encode @INFO");
    check(commandExtDiag() == "@DIAG", "encode @DIAG");
    check(commandExtMode(Demod::WFM) == "@MODE,wfm", "encode @MODE wfm");
    check(commandExtMode(Demod::USB) == "@MODE,usb", "encode @MODE usb");
    check(commandExtMode(Demod::PSK) == "@MODE,psk", "encode @MODE psk");
    check(commandExtBand(Band::AIR) == "@BAND,AIR", "encode @BAND AIR");
    check(commandExtTuneHz(87500000) == "@TUNE,87500000", "encode @TUNE");
    check(commandExtBandwidth(6000) == "@BW,6000", "encode @BW");
    check(commandExtOpt("step", "1000") == "@OPT,step,1000", "encode @OPT,step");
    check(commandExtOpt("mute_tune", "1") == "@OPT,mute_tune,1", "encode @OPT,mute_tune");
    check(commandExtOpt("ssb_agc", "fast") == "@OPT,ssb_agc,fast", "encode @OPT,ssb_agc");
    check(commandExtOpt("sam_side", "lsb") == "@OPT,sam_side,lsb", "encode @OPT,sam_side");
    check(commandExtOpt("polar", "mono") == "@OPT,polar,mono", "encode @OPT,polar");
    check(commandExtOpt("fmsi", "1") == "@OPT,fmsi,1" && commandExtOpt("fmsi") == "@OPT,fmsi",
          "encode @OPT,fmsi");
    check(commandExtDecoder("cw", 1, true, 800) == "@OPT,decoder,cw,1,1,800" &&
              commandExtDecoder("off") == "@OPT,decoder,off",
          "encode @OPT,decoder");
    check(commandExtSigOff() == "@SIG,off", "encode @SIG,off");
    check(commandExtSigDisc(DiscProfile::Fm28) == "@SIG,disc,fm28", "encode @SIG,disc");
    check(commandExtSigIf() == "@SIG,if" && commandExtSigIf(17) == "@SIG,if,17",
          "encode @SIG,if");
    check(commandExtSigIq("zero_if") == "@SIG,iq,zero_if" &&
              commandExtSigIq("offset6", 12) == "@SIG,iq,offset6,12" &&
              commandExtSigIq("offset8", 12) == "@SIG,iq,offset8,12" &&
              commandExtSigIq("offset12", 17) == "@SIG,iq,offset12,17",
          "encode @SIG,iq");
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

    // Ghost single-letter commands E<num>, L, N, O are retired -> Raw.
    ev = parseLine("E42");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::Raw, "ghost E42 rejected as Raw");
    ev = parseLine("L1");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::Raw, "ghost L1 rejected as Raw");
    ev = parseLine("N700");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::Raw, "ghost N700 rejected as Raw");
    ev = parseLine("O-12");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::Raw, "ghost O-12 rejected as Raw");

    ev = parseLine("M0");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::Mode &&
              ev[0].mode == TunerMode::FM, "parse M0");
    ev = parseLine("M1");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::Mode &&
              ev[0].mode == TunerMode::AM, "parse M1");
    ev = parseLine("M5");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::Raw,
          "reject M2..M5 as Raw per Layer A");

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

    ev = parseLine("G10");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::EqIms &&
              ev[0].value == 1 && ev[0].value2 == 0 && ev[0].value3 == -1,
          "parse strict 2-digit G eq/ims");
    check(parseLine("G101").empty() && parseLine("GDFU").empty() && parseLine("G?").empty(),
          "reject 3-digit G, GDFU, and G?");

    ev = parseLine("UB");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::Raw, "retired UB rejected as Raw");

    ev = parseLine("U87000=12.34");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::ScanPoint &&
              ev[0].freq_khz == 87000 && std::fabs(ev[0].level - 12.34) < 1e-6, "parse single scan point");

    ev = parseLine("U87000=12.3,87100=45.6");
    check(ev.size() == 2 && ev[0].type == WireEvent::Type::ScanPoint &&
              ev[0].freq_khz == 87000 && ev[1].freq_khz == 87100, "parse comma scan pass");

    ev = parseLine("UE");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::Raw, "retired UE rejected as Raw");

    // P0-2 regression: full 206-point (100 kHz) and 411-point (50 kHz) FM U sweep lines.
    {
        std::string u206 = "U";
        for (uint32_t f = 87500; f <= 108000; f += 100) {
            if (f > 87500) u206.push_back(',');
            u206 += std::to_string(f) + "=23.5";
        }
        auto pts206 = parseLine(u206);
        check(pts206.size() == 206 && pts206.front().type == WireEvent::Type::ScanPoint &&
                  pts206.front().freq_khz == 87500 && pts206.back().freq_khz == 108000,
              "P0-2 parse full 206-point FM U sweep line");

        std::string u411 = "U";
        for (uint32_t f = 87500; f <= 108000; f += 50) {
            if (f > 87500) u411.push_back(',');
            u411 += std::to_string(f) + "=18.2";
        }
        auto pts411 = parseLine(u411);
        check(pts411.size() == 411 && pts411.front().type == WireEvent::Type::ScanPoint &&
                  pts411.front().freq_khz == 87500 && pts411.back().freq_khz == 108000,
              "P0-2 parse full 411-point FM U sweep line");
    }

    // P1-12 regressions: X trailing junk, H/J/F non-numeric, decoder_text case/control chars.
    ev = parseLine("Xjunk");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::Raw,
          "P1-12 reject X with trailing junk as Raw");
    ev = parseLine("Habc");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::Raw,
          "P1-12 reject non-numeric H as Raw");
    ev = parseLine("Jabc");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::Raw,
          "P1-12 reject non-numeric J as Raw");
    ev = parseLine("Fabc");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::Raw,
          "P1-12 reject non-numeric F as Raw");
    ev = parseLine("@OPT,DECODER,cw,0,0,700");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::ExtDecoder && ev[0].text == "cw",
          "P1-12 @OPT,decoder key is case-insensitive");
    ev = parseLine(std::string("@OPT,DECODER_TEXT,cw,HI\x07\x1b""THERE"));
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::ExtDecoderText &&
              ev[0].text == "cw" && ev[0].text2 == "HITHERE",
          "P1-12 @OPT,decoder_text case-insensitive and strips control chars");
    check(minFreqHz(Band::AIR, true) == 108000000U,
          "P1-12 AIR extended minFreqHz is 108 MHz");
    check(classifyFrequencyHz(108000000U, Band::FM).suggested_band == Band::FM,
          "P1-12 108.000 MHz stays FM when current_band is FM");

    ev = parseLine("C0");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::SeekDone, "parse C0");
    ev = parseLine("C1");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::SeekStart && ev[0].value == 1,
          "parse C1 seek start");
    ev = parseLine("H1");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::AutoSquelch && ev[0].value == 1,
          "parse H auto squelch");
    ev = parseLine("J0");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::DxScan && ev[0].value == 0,
          "parse J dx scan");
    ev = parseLine("K5");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::ScanHold && ev[0].value == 5,
          "parse K scan hold");
    ev = parseLine("V12");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::AlignmentValue && ev[0].value == 12,
          "parse V alignment value");
    ev = parseLine("F3");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::Filter && ev[0].value == 3,
          "parse F filter index");
    check(parseLine("I20").empty(), "reject I<1..30> dual semantics");
    ev = parseLine("I200");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::QualityInterval && ev[0].value == 200,
          "parse I200 quality interval");

    // Layer B Clean Slate @ extension lines.
    ev = parseLine("@MODE,usb");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::ExtMode &&
              ev[0].raw_mode == RawMode::Off && ev[0].demod == Demod::USB, "parse @MODE usb");
    // Obsolete @MODE,disc / @MODE,iq / @DISC / @IQ / @FILTER are rejected as Raw.
    ev = parseLine("@MODE,disc");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::Raw, "obsolete @MODE,disc -> Raw");
    ev = parseLine("@MODE,iq,17");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::Raw, "obsolete @MODE,iq -> Raw");
    ev = parseLine("@DISC,fm28");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::Raw, "obsolete @DISC -> Raw");
    ev = parseLine("@FILTER,am:7");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::Raw, "obsolete @FILTER am -> Raw");
    ev = parseLine("@FILTER,fm:32");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::Raw, "obsolete @FILTER fm -> Raw");
    ev = parseLine("@IQ,lowif12,offset=12000,experimental=0,draft=0");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::Raw, "obsolete @IQ -> Raw");

    ev = parseLine("@BAND,AIR,118008000");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::ExtBand &&
              ev[0].band == Band::AIR && ev[0].freq_hz == 118008000U, "parse @BAND AIR");
    ev = parseLine("@TUNE,7000000");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::ExtTune &&
              ev[0].freq_hz == 7000000U && ev[0].freq_khz == 7000U, "parse @TUNE");
    ev = parseLine("@BW,6000");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::ExtBandwidth && ev[0].value == 6000,
          "parse @BW");
    ev = parseLine("@OPT,step,1000");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::ExtOpt &&
              ev[0].text == "step" && ev[0].text2 == "1000" &&
              ev[0].flag && ev[0].flag2 && ev[0].value == 1000,
          "parse @OPT,step");
    ev = parseLine("@OPT,mute_tune,1");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::ExtOpt &&
              ev[0].text == "mute_tune" && ev[0].text2 == "1" &&
              ev[0].flag && ev[0].flag2 && ev[0].value == 1,
          "parse @OPT,mute_tune");
    ev = parseLine("@OPT,ssb_agc,fast");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::ExtOpt &&
              ev[0].text == "ssb_agc" && ev[0].text2 == "fast" &&
              ev[0].flag && ev[0].flag2 && ev[0].value == 1,
          "parse @OPT,ssb_agc");
    ev = parseLine("@OPT,sam_side,lsb");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::ExtOpt &&
              ev[0].text == "sam_side" && ev[0].text2 == "lsb" &&
              ev[0].flag && ev[0].flag2 && ev[0].value == 2,
          "parse @OPT,sam_side");
    ev = parseLine("@OPT,polar,mono");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::ExtOpt &&
              ev[0].text == "polar" && ev[0].text2 == "mono" &&
              ev[0].flag && ev[0].flag2 && ev[0].value == 2,
          "parse @OPT,polar");
    ev = parseLine("@OPT,fmsi,1");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::ExtOpt &&
              ev[0].text == "fmsi" && ev[0].text2 == "1" &&
              ev[0].flag && ev[0].flag2 && ev[0].value == 1,
          "parse @OPT,fmsi");
    ev = parseLine("@OPT,fmsi");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::ExtOpt &&
              ev[0].text == "fmsi" && !ev[0].flag && !ev[0].flag2,
          "parse @OPT,fmsi query without value");
    // Removed legacy top-level commands must stay Raw (zero aliases).
    for (const char* legacy : {"@STEP,1000", "@MUTE_TUNE,1", "@SSB_AGC,fast",
                               "@SAM_SIDE,lsb", "@POLAR,mono", "@FMSI,1"}) {
        ev = parseLine(legacy);
        check(ev.size() == 1 && ev[0].type == WireEvent::Type::Raw,
              std::string("retired legacy command rejected as Raw: ") + legacy);
    }
    ev = parseLine("@OPT,decoder,cw,1,1,800");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::ExtDecoder &&
              ev[0].text == "cw" && ev[0].value == 1 && ev[0].value2 == 1 &&
              ev[0].value3 == 800, "parse @OPT,decoder");
    ev = parseLine("@OPT,decoder_text,cw,CQ DE TEF");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::ExtDecoderText &&
              ev[0].text == "cw" && ev[0].text2 == "CQ DE TEF", "parse @OPT,decoder_text");
    ev = parseLine("@OPT,decoder_text,cw,CQ, DE TEF");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::ExtDecoderText &&
              ev[0].text == "cw" && ev[0].text2 == "CQ, DE TEF",
          "parse @OPT,decoder_text preserves commas in text");
    for (const char* legacy : {"@DECODER,cw,1,1,800", "@DEC,cw,CQ DE TEF"}) {
        ev = parseLine(legacy);
        check(ev.size() == 1 && ev[0].type == WireEvent::Type::Raw,
              std::string("retired legacy decoder command rejected as Raw: ") + legacy);
    }

    // Unified flat @SIG parsing.
    ev = parseLine("@SIG,off,fmt=off,fs=48000,center=0,bw=0,draft=0");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::ExtSig &&
              ev[0].raw_mode == RawMode::Off &&
              ev[0].signal_format == SignalFormat::RealAf, "parse @SIG,off");
    ev = parseLine("@SIG,disc,fm28,fmt=real_disc,fs=48000,center=0,bw=28000,draft=0");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::ExtSig &&
              ev[0].raw_mode == RawMode::DISC &&
              ev[0].disc_profile == DiscProfile::Fm28 &&
              ev[0].signal_format == SignalFormat::RealDisc &&
              ev[0].bw_hz == 28000, "parse @SIG,disc,fm28");
    ev = parseLine("@SIG,if,17,fmt=real_if,fs=48000,center=12000,bw=17000,draft=0");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::ExtSig &&
              ev[0].raw_mode == RawMode::IQ &&
              ev[0].signal_format == SignalFormat::RealIf &&
              ev[0].center_hz == 12000 && ev[0].bw_khz == 17 &&
              ev[0].bw_hz == 17000 && !ev[0].flag2, "parse @SIG,if,17");
    ev = parseLine("@SIG,if,fmt=real_if,fs=48000,center=12000,bw=120,draft=0");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::ExtSig &&
              ev[0].bw_hz == 120, "@SIG bw= parsed strictly in Hz without kHz heuristic");
    ev = parseLine("@SIG,iq,offset12,17,fmt=complex_iq,fs=48000,center=12000,bw=17000,draft=1");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::ExtSig &&
              ev[0].raw_mode == RawMode::IQ &&
              ev[0].signal_format == SignalFormat::ComplexIq &&
              ev[0].text2 == "offset12" && ev[0].bw_khz == 17 &&
              ev[0].center_hz == 12000 && ev[0].flag2, "parse @SIG,iq,offset12,17");
    // STM32 DSP memory IQ echo over USB UAC (48 kHz stereo complex IQ).
    ev = parseLine("@SIG,iq,mem,fmt=complex_iq,fs=48000,center=0,bw=40000,draft=1");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::ExtSig &&
              ev[0].raw_mode == RawMode::IQ &&
              ev[0].signal_format == SignalFormat::ComplexIq &&
              ev[0].text2 == "mem" && ev[0].sample_rate_hz == 48000 &&
              ev[0].center_hz == 0 && ev[0].bw_hz == 40000 && ev[0].bw_khz == 40 &&
              ev[0].flag2, "parse @SIG,iq,mem,fmt=complex_iq,fs=48000,center=0,bw=40000,draft=1");

    // @INFO and @DIAG parsing.
    ev = parseLine("@INFO,band=SW,mode=usb,freq=14074000,bw=2700,sig=off,fmt=off,draft=0,stage=2");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::ExtInfo &&
              ev[0].band == Band::SW && ev[0].demod == Demod::USB &&
              ev[0].freq_hz == 14074000U && ev[0].bw_hz == 2700 &&
              ev[0].raw_mode == RawMode::Off &&
              ev[0].signal_format == SignalFormat::RealAf &&
              ev[0].value == 2 && !ev[0].has_snr, "parse @INFO");
    ev = parseLine("@INFO,band=SW,mode=usb,freq=14074000,bw=2700,sig=off,fmt=off,draft=0,stage=2,snr=21.5");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::ExtInfo &&
              ev[0].has_snr && std::abs(ev[0].snr_db - 21.5) < 1e-6 &&
              ev[0].value == 2, "parse @INFO optional snr=");
    ev = parseLine("@INFO,band=SW,mode=usb,freq=14074000,bw=2700,sig=off,fmt=off,draft=0,snr=bad");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::ExtInfo && !ev[0].has_snr,
          "parse @INFO ignores invalid snr=");
    ev = parseLine("@DIAG,i2c_err=0,i2s=1,tef_status=2");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::ExtDiag &&
              ev[0].fields.size() == 3, "parse @DIAG");

    // @ERR preserves 3rd token detail.
    ev = parseLine("@ERR,busy");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::ExtError &&
              ev[0].error == "busy" && ev[0].text.empty(), "parse @ERR without detail");
    ev = parseLine("@ERR,band,iq_am_band_only");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::ExtError &&
              ev[0].error == "band" && ev[0].text == "iq_am_band_only",
          "parse @ERR preserves 3rd token detail");

    // Full-range EXT clamps and sub-band classification.
    check(minFreqKhz(TunerMode::FM, false) == 64000U &&
              maxFreqKhz(TunerMode::FM, false) == 108000U &&
              minFreqKhz(TunerMode::FM, true) == 46000U &&
              maxFreqKhz(TunerMode::FM, true) == 327100U &&
              minFreqKhz(TunerMode::AM, false) == 144U &&
              maxFreqKhz(TunerMode::AM, false) == 27000U &&
              minFreqKhz(TunerMode::AM, true) == 5U &&
              maxFreqKhz(TunerMode::AM, true) == 32766U,
          "full-range Extended vs Standard XDR min/max clamps");
    auto c_vlf = classifyFrequencyHz(100000U);
    auto c_10m = classifyFrequencyHz(28500000U);
    auto c_6m = classifyFrequencyHz(50313000U);
    auto c_fm = classifyFrequencyHz(98500000U);
    auto c_air = classifyFrequencyHz(121500000U);
    auto c_2m = classifyFrequencyHz(145500000U);
    auto c_uhf = classifyFrequencyHz(243000000U);
    check(c_vlf.is_ext && std::string(c_vlf.sub_band_label) == "VLF / Sub-LW" &&
              c_10m.is_ext && std::string(c_10m.sub_band_label) == "10m Ham" &&
              c_6m.is_ext && std::string(c_6m.sub_band_label) == "6m Ham" &&
              !c_fm.is_ext && c_fm.suggested_band == Band::FM &&
              !c_air.is_ext && c_air.suggested_band == Band::AIR &&
              c_2m.is_ext && std::string(c_2m.sub_band_label) == "2m VHF" &&
              c_uhf.is_ext && std::string(c_uhf.sub_band_label) == "UHF Mil",
          "full-range EXT sub-band classification");

    // P0-3: LW/MW decimal kHz input must never be multiplied into MHz in Extended mode.
    check(parseFrequencyInputHz("198.5", Band::LW, true) == std::optional<uint32_t>(198500U) &&
              parseFrequencyInputHz("531.0", Band::MW, true) == std::optional<uint32_t>(531000U) &&
              parseFrequencyInputHz("198.5M", Band::LW, true) == std::optional<uint32_t>(198500000U) &&
              parseFrequencyInputHz("14.074", Band::SW, true) == std::optional<uint32_t>(14074000U) &&
              parseFrequencyInputHz("145.500", Band::FM, true) == std::optional<uint32_t>(145500000U) &&
              parseFrequencyInputHz("243.0", Band::AIR, true) == std::optional<uint32_t>(243000000U) &&
              parseFrequencyInputHz("145.500", Band::FM, false) == std::optional<uint32_t>(108000000U) &&
              !parseFrequencyInputHz("1e20", Band::FM, true).has_value() &&
              !parseFrequencyInputHz("1e300M", Band::SW, true).has_value(),
          "parseFrequencyInputHz preserves LW/MW decimal kHz, clamps Standard XDR, and guards overflow");

    // P1-1: Rated scan range defaults never spill into EXT (AM <= 27000 kHz, LW 144..519).
    const auto sw_ctx = engine::scanContextFor(Demod::AM, Band::SW);
    const auto lw_ctx = engine::scanContextFor(Demod::AM, Band::LW);
    check(defaultScanToKhz(TunerMode::AM) == 27000U &&
              sw_ctx.to_khz == 27000U &&
              lw_ctx.from_khz == 144U && lw_ctx.to_khz == 519U,
          "default scan ranges stay inside rated broadcast bands");
}

void testDspRingIqProtocolAndReassembly()
{
    using namespace protocol;
    // Command builders.
    check(commandExtIqRead() == "@IQ,read" && commandExtIqRead(128) == "@IQ,read,128" &&
              commandExtIqRead(1) == "@IQ,read,1" && commandExtIqRead(0).empty() &&
              commandExtIqRead(129).empty(),
          "encode @IQ,read snapshot command with pairs bounds");
    check(commandExtIqStream() == "@IQ,stream" &&
              commandExtIqStream(8) == "@IQ,stream,8" &&
              commandExtIqStream(64) == "@IQ,stream,64" &&
              commandExtIqStream(0).empty() && commandExtIqStream(65).empty(),
          "encode @IQ,stream command with blocks bounds");
    check(commandExtIqStop() == "@IQ,stop", "encode @IQ,stop");

    // Meta parsing: snapshot and stream fields.
    auto ev = parseLine(
        "@IQ,meta,seq=18,tap=dsp_ring,mode=snapshot,pairs=128,fs=42187,center=15000000,inverted=1");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::ExtIqMeta && ev[0].iq_seq == 18 &&
              ev[0].iq_tap == "dsp_ring" && ev[0].iq_mode == "snapshot" && !ev[0].iq_stream &&
              ev[0].iq_pairs == 128 && ev[0].iq_fs_hz == 42187 &&
              ev[0].iq_center_hz == 15000000 && ev[0].iq_inverted,
          "parse @IQ,meta snapshot fields");
    ev = parseLine(
        "@IQ,meta,seq=31,tap=dsp_ring,mode=stream,block=1,blocks=16,t_ms=53,pairs=128,fs=40625,center=7050000,inverted=0");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::ExtIqMeta && ev[0].iq_seq == 31 &&
              ev[0].iq_stream && ev[0].iq_mode == "stream" && ev[0].iq_block == 1 &&
              ev[0].iq_blocks == 16 && ev[0].iq_t_ms == 53 && ev[0].iq_pairs == 128 &&
              ev[0].iq_fs_hz == 40625 && ev[0].iq_center_hz == 7050000 &&
              !ev[0].iq_inverted,
          "parse @IQ,meta stream fields");
    ev = parseLine("@IQ,data,18,3,d9ff8900d9ff8500");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::ExtIqData && ev[0].iq_seq == 18 &&
              ev[0].iq_chunk == 3 && ev[0].iq_hex == "d9ff8900d9ff8500",
          "parse @IQ,data chunk line");
    ev = parseLine("@IQ,END,18");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::ExtIqEnd && ev[0].iq_seq == 18,
          "parse @IQ,END");
    ev = parseLine("@IQ,stream,end,ok=16,failed=1,elapsed_ms=850,avg_block_ms=53.1,blocks=17");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::ExtIqStreamEnd &&
              ev[0].iq_ok == 16 && ev[0].iq_failed == 1 && ev[0].iq_elapsed_ms == 850 &&
              std::fabs(ev[0].iq_avg_block_ms - 53.1) < 1e-6 && ev[0].iq_blocks == 17,
          "parse @IQ,stream,end summary");
    // Malformed / non-frame @IQ lines stay Raw / bounded without crashing.
    ev = parseLine("@IQ,meta,tap=dsp_ring,mode=snapshot");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::Raw,
          "reject @IQ,meta missing seq as Raw");
    ev = parseLine("@IQ,data,abc,0,00112233");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::Raw,
          "reject @IQ,data bad seq as Raw");
    ev = parseLine("@IQ,stream,end,ok=x,failed=-1,avg_block_ms=nan");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::ExtIqStreamEnd &&
              ev[0].iq_ok == 0 && ev[0].iq_failed == 0 && ev[0].iq_avg_block_ms == 0.0,
          "malformed @IQ,stream,end fields default safely");
    ev = parseLine("@IQ,stream,2");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::Raw,
          "@IQ,stream command echo remains Raw");

    // Little-endian int16 hex decode: 01 00 = +1, fe ff = -2.
    std::vector<std::complex<int16_t>> decoded;
    bool ok = false;
    int count = dsp::decodeDspRingIqHex("0100feff", 16, &decoded, &ok);
    check(count == 1 && ok && decoded.size() == 1 && decoded[0].real() == 1 &&
              decoded[0].imag() == -2,
          "decode little-endian int16 I/Q hex pair");
    count = dsp::decodeDspRingIqHex("0100020003000400", 16, &decoded, &ok);
    check(count == 2 && ok && decoded[1].real() == 3 && decoded[1].imag() == 4,
          "decode multiple interleaved I/Q hex pairs");
    count = dsp::decodeDspRingIqHex("0100zz00", 16, &decoded, &ok);
    check(!ok && count == 0, "reject non-hex @IQ,data payload");
    count = dsp::decodeDspRingIqHex("0100", 16, &decoded, &ok);
    check(!ok && count == 0, "reject short @IQ,data payload");

    // Reassembly: 8 chunks x 16 pairs delivered out of order, then END.
    dsp::DspRingIqAssembler assembler;
    std::vector<std::string> lines;
    appendSyntheticIqBlockLines(&lines, 101, false, -1, -1, 0, 128, 42187, 15000000, true,
                                -1, true);
    for (const auto& line : lines) {
        check(feedDspRingIqLine(assembler, line, 1000), "feed reversed-chunk IQ line",
              line.substr(0, 32));
    }
    auto blocks = assembler.takeBlocks();
    auto st = assembler.status();
    check(blocks.size() == 1 && blocks[0].complete && !blocks[0].short_block &&
              blocks[0].raw.size() == 128 && blocks[0].raw[0].real() == 0 &&
              blocks[0].raw[0].imag() == -100 && blocks[0].raw[127].real() == 127 &&
              blocks[0].raw[127].imag() == -227 && blocks[0].chunks_received == 8 &&
              blocks[0].expected_chunks == 8 && st.stats.out_of_order_chunks > 0 &&
              st.stats.blocks_completed == 1,
          "reassemble 8x16 out-of-order chunks into 128 complete I/Q pairs");

    // Missing chunk -> short/incomplete block, no crash.
    lines.clear();
    appendSyntheticIqBlockLines(&lines, 102, false, -1, -1, 0, 128, 42187, 15000000, true, 4);
    for (const auto& line : lines) feedDspRingIqLine(assembler, line, 2000);
    blocks = assembler.takeBlocks();
    st = assembler.status();
    check(blocks.size() == 1 && !blocks[0].complete && blocks[0].short_block &&
              blocks[0].raw.size() == 112 && blocks[0].chunks_received == 7 &&
              blocks[0].expected_chunks == 8 && st.stats.blocks_short == 1,
          "missing chunk marks short block without crashing");

    // Short chunk payload -> incomplete block.
    lines.clear();
    appendSyntheticIqBlockLines(&lines, 103, false, -1, -1, 0, 128, 42187, 15000000, true, -1,
                                false, 3);
    for (const auto& line : lines) feedDspRingIqLine(assembler, line, 3000);
    blocks = assembler.takeBlocks();
    check(blocks.size() == 1 && !blocks[0].complete && blocks[0].short_block &&
              blocks[0].raw.size() == 115 && blocks[0].chunks_received == 8,
          "short chunk payload yields incomplete block");

    // Interleaved seqs with chunks out of order across seqs and END out of order;
    // data before meta is buffered until meta+END arrive.
    assembler.reset();
    std::vector<std::string> lines20;
    std::vector<std::string> lines21;
    appendSyntheticIqBlockLines(&lines20, 20, false, -1, -1, 0, 128, 42187, 15000000, false);
    appendSyntheticIqBlockLines(&lines21, 21, false, -1, -1, 0, 128, 42187, 15000000, false);
    // lines* layout: meta, data 0..7, END.
    feedDspRingIqLine(assembler, lines20[8], 4000); // seq20 data chunk 6 before meta
    feedDspRingIqLine(assembler, lines20[0], 4000);
    feedDspRingIqLine(assembler, lines21[0], 4001);
    for (int n = 0; n < 8; ++n) {
        const int ci = 7 - n;
        feedDspRingIqLine(assembler, lines20[static_cast<size_t>(1 + ci)], 4010 + n * 2);
        feedDspRingIqLine(assembler, lines21[static_cast<size_t>(1 + ci)], 4011 + n * 2);
    }
    feedDspRingIqLine(assembler, lines21[9], 4030);
    feedDspRingIqLine(assembler, lines20[9], 4031);
    blocks = assembler.takeBlocks();
    st = assembler.status();
    check(blocks.size() == 2 && blocks[0].complete && blocks[1].complete &&
              blocks[0].meta.seq == 21 && blocks[1].meta.seq == 20 &&
              blocks[0].raw.size() == 128 && blocks[1].raw.size() == 128 &&
              st.stats.orphan_chunks >= 1 && st.stats.blocks_completed == 2 &&
              st.stats.out_of_order_chunks > 0,
          "reassemble interleaved multi-seq stream with out-of-order chunks/meta");

    // Duplicate chunk dropped, block still completes.
    assembler.reset();
    lines.clear();
    appendSyntheticIqBlockLines(&lines, 22, false, -1, -1, 0, 128, 42187, 15000000, false);
    feedDspRingIqLine(assembler, lines[0], 5000);
    feedDspRingIqLine(assembler, lines[1], 5000);
    feedDspRingIqLine(assembler, lines[1], 5001);
    for (size_t i = 2; i < lines.size(); ++i) feedDspRingIqLine(assembler, lines[i], 5002);
    blocks = assembler.takeBlocks();
    st = assembler.status();
    check(blocks.size() == 1 && blocks[0].complete && st.stats.chunks_dropped >= 1,
          "duplicate chunk increments dropped and keeps complete block");

    // Stream timing + summary.
    assembler.reset();
    assembler.beginRequest(true, 128, 2, 100);
    lines.clear();
    appendSyntheticIqBlockLines(&lines, 30, true, 0, 2, 0, 128, 40625, 7050000, false);
    appendSyntheticIqBlockLines(&lines, 31, true, 1, 2, 53, 128, 40625, 7050000, false);
    uint64_t feed_ms = 1100;
    for (const auto& line : lines) {
        feedDspRingIqLine(assembler, line, feed_ms);
        if (line.rfind("@IQ,END,", 0) == 0) feed_ms += 53;
    }
    feedDspRingIqLine(
        assembler, "@IQ,stream,end,ok=2,failed=0,elapsed_ms=13,avg_block_ms=6.5,blocks=2", 1300);
    st = assembler.status();
    const double expected_sample_ms = 1000.0 * 128.0 / 40625.0;
    const double expected_gap_ms = 53.0 - expected_sample_ms;
    check(st.has_summary && st.last_summary.ok == 2 && st.last_summary.failed == 0 &&
              st.last_summary.elapsed_ms == 13 &&
              std::fabs(st.last_summary.avg_block_ms - 6.5) < 1e-9 &&
              st.last_summary.blocks == 2 && !st.request_pending && !st.stream_active,
          "apply @IQ,stream,end summary and clear active state");
    check(st.stats.blocks_completed == 2 && st.stats.period_samples == 1 &&
              st.stats.has_last_t_ms && st.stats.last_t_ms == 53 &&
              std::fabs(st.stats.last_period_ms - 53.0) < 1e-9 &&
              std::fabs(st.stats.avg_period_ms - 53.0) < 1e-9 &&
              std::fabs(st.stats.last_sample_ms - expected_sample_ms) < 1e-6 &&
              std::fabs(st.stats.last_gap_ms - expected_gap_ms) < 1e-6 &&
              std::fabs(st.stats.avg_gap_ms - expected_gap_ms) < 1e-6,
          "stream t_ms period/gap timing stats");
    check(st.stats.arrival_samples == 1 &&
              st.stats.last_arrival_period_ms >= 53.0,
          "host arrival period timing stats");

    // Error line marks pending request failed.
    assembler.beginRequest(false, 128, 0, 2000);
    feedDspRingIqLine(assembler, "@ERR,state,dsp_ring_iq_requires_non_wfm", 2100);
    st = assembler.status();
    check(st.last_error_code == "state" &&
              st.last_error_detail == "dsp_ring_iq_requires_non_wfm" &&
              !st.request_pending && !st.stream_active,
          "assemble @ERR state detail and clear request pending");
    // Stray END / malformed data never crash.
    feedDspRingIqLine(assembler, "@IQ,END,999", 2200);
    feedDspRingIqLine(assembler, "@IQ,data,999,0,zzzzzzzz", 2201);
    st = assembler.status();
    check(st.stats.chunks_dropped >= 1 || st.stats.malformed_lines >= 1,
          "stray END and malformed data are counted and ignored");

    // Controller integration: command TX path + RX -> block/status + stop.
    {
        engine::RadioController controller;
        auto transport = std::make_unique<LoopbackTransport>();
        LoopbackTransport* raw = transport.get();
        controller.setTransport(std::move(transport));
        check(controller.connect("iq-loop", 115200), "DSP IQ loopback connect");
        raw->queueRx("OK");
        raw->queueRx("@CAP,proto=1,fw=test,board=esp32s3");
        raw->queueRx("@CAP,END");
        check(waitUntil([&]() { return controller.isExtendedMode(); }),
              "DSP IQ loopback enters Extended mode");
        (void)raw->takeTx();
        check(controller.requestExtIqRead(128), "requestExtIqRead sends command");
        check(raw->takeTx().find("@IQ,read,128\n") != std::string::npos,
              "controller TX @IQ,read,128");
        std::vector<std::string> fixture;
        check(readFixtureLines("iq-15000-multi.txt", &fixture) && fixture.size() >= 10,
              "read iq-15000-multi fixture");
        for (size_t i = 0; i < 10 && i < fixture.size(); ++i) raw->queueRx(fixture[i]);
        check(waitUntil([&]() { return controller.dspRingIqStatus().stats.blocks_completed >= 1; }),
              "controller assembles fixture snapshot block");
        auto taken = controller.takeDspRingIqBlocks();
        auto cstatus = controller.dspRingIqStatus();
        check(taken.size() == 1 && taken[0].complete && taken[0].meta.seq == 18 &&
                  taken[0].meta.fs_hz == 42187 && taken[0].meta.center_hz == 15000000 &&
                  taken[0].meta.inverted && cstatus.last_meta.tap == "dsp_ring",
              "controller exposes complete DSP Ring IQ snapshot block");

        check(controller.requestExtIqStream(2), "requestExtIqStream sends command");
        check(raw->takeTx().find("@IQ,stream,2\n") != std::string::npos,
              "controller TX @IQ,stream,2");
        std::vector<std::string> stream_lines;
        appendSyntheticIqBlockLines(&stream_lines, 40, true, 0, 2, 0, 128, 40625, 7050000,
                                    false);
        appendSyntheticIqBlockLines(&stream_lines, 41, true, 1, 2, 53, 128, 40625, 7050000,
                                    false);
        stream_lines.push_back(
            "@IQ,stream,end,ok=2,failed=0,elapsed_ms=13,avg_block_ms=6.5,blocks=2");
        for (const auto& line : stream_lines) raw->queueRx(line);
        check(waitUntil([&]() { return controller.dspRingIqStatus().has_summary; }),
              "controller receives stream summary");
        cstatus = controller.dspRingIqStatus();
        check(cstatus.last_summary.ok == 2 && cstatus.last_summary.failed == 0 &&
                  cstatus.last_summary.blocks == 2 && cstatus.stats.blocks_completed == 2,
              "controller stream summary and stats");
        (void)controller.takeDspRingIqBlocks();

        check(controller.requestExtIqStop(), "requestExtIqStop sends command");
        check(raw->takeTx().find("@IQ,stop\n") != std::string::npos,
              "controller TX @IQ,stop");

        check(controller.requestExtIqRead(128), "requestExtIqRead for error test");
        (void)raw->takeTx();
        raw->queueRx("@ERR,state,dsp_ring_iq_raw_active");
        check(waitUntil([&]() {
                  return controller.dspRingIqStatus().last_error_code == "state";
              }),
              "controller captures @IQ error detail");
        cstatus = controller.dspRingIqStatus();
        check(cstatus.last_error_detail == "dsp_ring_iq_raw_active" &&
                  !cstatus.request_pending,
              "controller exposes DSP Ring IQ @ERR detail");
        controller.disconnect();
    }

    // ConsoleEngine drains blocks into independent spectrum/waterfall, with gap rows.
    {
        engine::ConsoleEngine eng;
        auto transport = std::make_unique<LoopbackTransport>();
        LoopbackTransport* raw = transport.get();
        eng.radio().setTransport(std::move(transport));
        check(eng.radio().connect("iq-eng", 115200), "ConsoleEngine DSP IQ connect");
        raw->queueRx("OK");
        raw->queueRx("@CAP,proto=1,fw=test,board=esp32s3");
        raw->queueRx("@CAP,END");
        check(waitUntil([&]() { return eng.radio().isExtendedMode(); }),
              "ConsoleEngine DSP IQ Extended mode");
        (void)raw->takeTx();
        check(eng.radio().requestExtIqStream(3), "ConsoleEngine stream request");
        std::vector<std::string> stream_lines;
        appendSyntheticIqBlockLines(&stream_lines, 50, true, 0, 3, 0, 128, 40625, 7050000,
                                    false);
        appendSyntheticIqBlockLines(&stream_lines, 51, true, 1, 3, 53, 128, 40625, 7050000,
                                    false);
        appendSyntheticIqBlockLines(&stream_lines, 52, true, 2, 3, 106, 128, 40625, 7050000,
                                    false);
        stream_lines.push_back(
            "@IQ,stream,end,ok=3,failed=0,elapsed_ms=159,avg_block_ms=53.0,blocks=3");
        for (const auto& line : stream_lines) raw->queueRx(line);
        check(waitUntil([&]() { return eng.dspRingIqStatus().has_summary; }),
              "ConsoleEngine receives stream blocks and summary");
        eng.poll();
        const auto snap = eng.dspRingIqSpectrum().snapshot();
        check(snap.has_block && snap.has_meta && snap.blocks_analyzed == 3 &&
                  snap.spectrum.dsp_ring_iq && snap.spectrum.fft_size == 128 &&
                  snap.spectrum.bins_db.size() == 128 && snap.spectrum.waterfall_rows > 3 &&
                  snap.gap_rows > 0 && snap.data_rows == 3 &&
                  snap.spectrum.waterfall_gap_flags.size() ==
                      static_cast<size_t>(snap.spectrum.waterfall_rows),
              "ConsoleEngine DSP Ring IQ spectrum/waterfall contains gap rows");
        check(std::fabs(snap.last_period_ms - 53.0) < 1e-6 &&
                  std::fabs(snap.avg_period_ms - 53.0) < 1e-6 &&
                  std::fabs(snap.last_gap_ms - (53.0 - 1000.0 * 128.0 / 40625.0)) < 1e-4,
              "ConsoleEngine DSP Ring IQ timing stats");
        eng.radio().disconnect();
    }
}

void testDspRingIqSpectrum()
{
    // Load real captured fixture block seq=18 from iq-15000-multi.txt.
    std::vector<std::string> fixture;
    bool loaded = readFixtureLines("iq-15000-multi.txt", &fixture);
    check(loaded && fixture.size() >= 10, "read iq-15000-multi.txt fixture");
    if (loaded) {
        dsp::DspRingIqAssembler assembler;
        std::vector<std::string> first_block;
        for (const auto& line : fixture) {
            first_block.push_back(line);
            if (line.rfind("@IQ,END,", 0) == 0) break;
        }
        for (const auto& line : first_block) feedDspRingIqLine(assembler, line, 1000);
        auto blocks = assembler.takeBlocks();
        check(blocks.size() == 1 && blocks[0].complete && blocks[0].raw.size() == 128 &&
                  blocks[0].raw[0].real() == -39 && blocks[0].raw[0].imag() == 137 &&
                  blocks[0].meta.fs_hz == 42187 && blocks[0].meta.center_hz == 15000000 &&
                  blocks[0].meta.inverted,
              "fixture 15000 block reassembly + first little-endian I/Q pair (-39,137)");

        dsp::DspRingIqSpectrum spectrum;
        const bool processed = !blocks.empty() && spectrum.processBlock(blocks[0], 5000);
        const auto snap = spectrum.snapshot();
        check(processed && snap.has_block && snap.has_meta && snap.meta.seq == 18 &&
                  snap.spectrum.dsp_ring_iq && snap.spectrum.iq_mode &&
                  snap.spectrum.fft_size == 128 && snap.spectrum.bins_db.size() == 128 &&
                  snap.spectrum.frequencies_hz.size() == 128 &&
                  std::fabs(static_cast<double>(snap.spectrum.center_hz) - 15000000.0) < 1e-6 &&
                  snap.spectrum.inverted && snap.meta.inverted,
              "fixture 15000 DSP Ring IQ 128-point complex spectrum metadata");
        check(!snap.spectrum.frequencies_hz.empty() &&
                  snap.spectrum.frequencies_hz.front() < -20000.0f &&
                  snap.spectrum.frequencies_hz.back() > 20000.0f &&
                  snap.spectrum.min_freq_hz == snap.spectrum.frequencies_hz.front() &&
                  snap.spectrum.max_freq_hz == snap.spectrum.frequencies_hz.back(),
              "fixture 15000 frequency axis spans +-fs/2 in ascending order");
        check(snap.spectrum.snr_bins_db.size() == 128 &&
                  snap.spectrum.waterfall_snr_db.size() ==
                      snap.spectrum.waterfall_db.size() &&
                  snap.spectrum.noise_floor_db < 0.0f &&
                  snap.spectrum.snr_min_db == 1.5f && snap.spectrum.snr_max_db == 36.0f,
              "DSP Ring IQ exports adaptive noise floor SNR bins and waterfall rows",
              "floor=" + std::to_string(snap.spectrum.noise_floor_db) +
                  " snr_rows=" + std::to_string(snap.spectrum.waterfall_snr_db.size()));
        if (snap.spectrum.snr_bins_db.size() == snap.spectrum.bins_db.size()) {
            std::vector<float> snr_sorted = snap.spectrum.snr_bins_db;
            std::sort(snr_sorted.begin(), snr_sorted.end());
            const float floor_snr = snr_sorted[snr_sorted.size() * 32 / 100];
            const float peak_snr =
                *std::max_element(snap.spectrum.snr_bins_db.begin(), snap.spectrum.snr_bins_db.end());
            check(std::fabs(floor_snr) < 3.0f && peak_snr > 18.0f,
                  "DSP Ring IQ SNR display curve keeps noise near 0 dB and carrier sharp",
                  "floor_snr=" + std::to_string(floor_snr) + " peak_snr=" + std::to_string(peak_snr));
        }

        // Noise floor from median bin; strong station features at 0 Hz carrier and
        // sidelobes near +-317 Hz (+-330 Hz bin) / +-635 Hz (+-659 Hz bin).
        std::vector<float> sorted = snap.spectrum.bins_db;
        std::sort(sorted.begin(), sorted.end());
        const float median_db = sorted[sorted.size() / 2];
        auto binNear = [&](float target_hz) -> float {
            float best_db = -1000.0f;
            for (size_t i = 0; i < snap.spectrum.bins_db.size(); ++i) {
                if (std::fabs(snap.spectrum.frequencies_hz[i] - target_hz) <=
                    static_cast<float>(42187.0 / 128.0) * 1.05f) {
                    best_db = std::max(best_db, snap.spectrum.bins_db[i]);
                }
            }
            return best_db;
        };
        const float carrier_db = binNear(0.0f);
        const float minus317_db = binNear(-317.0f);
        const float plus317_db = binNear(317.0f);
        const float minus635_db = binNear(-635.0f);
        const float plus635_db = binNear(635.0f);
        check(carrier_db > median_db + 18.0f &&
                  std::fabs(snap.spectrum.peak_freq_hz) < 330.0f,
              "fixture 15000 0 Hz carrier is strongest peak",
              "carrier=" + std::to_string(carrier_db) + " med=" + std::to_string(median_db) +
                  " peakf=" + std::to_string(snap.spectrum.peak_freq_hz));
        check(minus317_db > median_db + 12.0f && plus317_db > median_db + 8.0f,
              "fixture 15000 +-317 Hz sidebands present near +-330 Hz bins",
              "-317=" + std::to_string(minus317_db) + " +317=" + std::to_string(plus317_db) +
                  " med=" + std::to_string(median_db));
        check(std::max(minus635_db, plus635_db) > median_db + 10.0f &&
                  std::min(minus635_db, plus635_db) > median_db + 2.0f,
              "fixture 15000 +-635 Hz sidebands present near +-659 Hz bins",
              "-635=" + std::to_string(minus635_db) + " +635=" + std::to_string(plus635_db) +
                  " med=" + std::to_string(median_db));
    }

    // Second real fixture 6080 kHz: metadata parse/analysis sanity.
    {
        std::vector<std::string> fixture6080;
        bool loaded6080 = readFixtureLines("iq-6080-multi.txt", &fixture6080);
        check(loaded6080 && fixture6080.size() >= 10, "read iq-6080-multi.txt fixture");
        if (loaded6080) {
            dsp::DspRingIqAssembler assembler;
            for (const auto& line : fixture6080) {
                feedDspRingIqLine(assembler, line, 2000);
                if (line.rfind("@IQ,END,", 0) == 0) break;
            }
            auto blocks = assembler.takeBlocks();
            dsp::DspRingIqSpectrum spectrum;
            const bool processed = !blocks.empty() && spectrum.processBlock(blocks[0], 2000);
            const auto snap = spectrum.snapshot();
            check(processed && snap.has_block && snap.meta.fs_hz == 40625 &&
                      snap.meta.center_hz == 6080000 && snap.meta.inverted &&
                      snap.spectrum.bins_db.size() == 128,
                  "fixture 6080 block parses/analyzes with fs=40625 center=6080000 inv=1");
        }
    }

    // Inverted flag mirrors frequency axis: +1500 Hz synthetic tone -> -1500 Hz when inverted.
    {
        auto makeTone = [](bool inverted) {
            dsp::DspRingIqBlock block = makeSyntheticIqBlock(
                60, false, -1, -1, 0, 128, 48000, 1000000, inverted);
            for (int i = 0; i < 128; ++i) {
                const float phase =
                    2.0f * 3.14159265358979323846f * 1500.0f * static_cast<float>(i) / 48000.0f;
                const std::complex<float> s(0.5f * std::cos(phase), 0.5f * std::sin(phase));
                block.iq[static_cast<size_t>(i)] = s;
                block.raw[static_cast<size_t>(i)] = std::complex<int16_t>(
                    static_cast<int16_t>(s.real() * 32768.0f),
                    static_cast<int16_t>(s.imag() * 32768.0f));
            }
            return block;
        };
        dsp::DspRingIqSpectrum normal;
        normal.processBlock(makeTone(false), 3000);
        const auto normal_snap = normal.snapshot();
        dsp::DspRingIqSpectrum mirrored;
        mirrored.processBlock(makeTone(true), 3000);
        const auto mirrored_snap = mirrored.snapshot();
        check(std::fabs(normal_snap.spectrum.peak_freq_hz - 1500.0f) < 375.0f &&
                  std::fabs(mirrored_snap.spectrum.peak_freq_hz + 1500.0f) < 375.0f,
              "inverted metadata mirrors complex FFT frequency axis",
              "normal=" + std::to_string(normal_snap.spectrum.peak_freq_hz) +
                  " mirrored=" + std::to_string(mirrored_snap.spectrum.peak_freq_hz));
        bool bins_mirrored = normal_snap.spectrum.bins_db.size() ==
                             mirrored_snap.spectrum.bins_db.size();
        if (bins_mirrored) {
            // FFTShift bin k maps to (-k) mod 128; DC stays at index N/2.
            const size_t n = normal_snap.spectrum.bins_db.size();
            for (size_t i = 1; i + 1 < n; ++i) {
                if (std::fabs(normal_snap.spectrum.bins_db[i] -
                              mirrored_snap.spectrum.bins_db[n - i]) > 0.5f) {
                    bins_mirrored = false;
                    break;
                }
            }
        }
        check(bins_mirrored, "inverted frequency bins are mirrored around DC");
    }

    // Stream gap rows + timing stats + short block skip.
    {
        dsp::DspRingIqSpectrum config_spectrum(dsp::DspRingIqSpectrumConfig {64, -110.0f, 0.0f});
        config_spectrum.clear();
        const int fs = 40625;
        for (int i = 0; i < 3; ++i) {
            dsp::DspRingIqBlock block =
                makeSyntheticIqBlock(70 + static_cast<uint32_t>(i), true, i, 3, i * 53, 128,
                                     fs, 7050000, false);
            config_spectrum.processBlock(block, static_cast<uint64_t>(10000 + i * 53));
        }
        const auto snap = config_spectrum.snapshot();
        const double sample_ms = 1000.0 * 128.0 / fs;
        const int gap_flag_count = static_cast<int>(
            std::count(snap.spectrum.waterfall_gap_flags.begin(),
                       snap.spectrum.waterfall_gap_flags.end(), uint8_t{1}));
        check(snap.data_rows == 3 && snap.gap_rows > 0 &&
                  snap.gap_rows == gap_flag_count &&
                  snap.data_rows + snap.gap_rows == snap.spectrum.waterfall_rows &&
                  snap.spectrum.waterfall_gap_flags.size() ==
                      static_cast<size_t>(snap.spectrum.waterfall_rows),
              "stream block gaps insert dark waterfall rows by time axis",
              "data=" + std::to_string(snap.data_rows) +
                  " gap=" + std::to_string(snap.gap_rows));
        check(std::fabs(snap.last_period_ms - 53.0) < 1e-6 &&
                  std::fabs(snap.avg_period_ms - 53.0) < 1e-6 &&
                  std::fabs(snap.sample_ms - sample_ms) < 1e-6 &&
                  std::fabs(snap.last_gap_ms - (53.0 - sample_ms)) < 1e-6 &&
                  std::fabs(snap.avg_gap_ms - (53.0 - sample_ms)) < 1e-6 &&
                  std::fabs(snap.last_arrival_period_ms - 53.0) < 1e-6,
              "stream gap/timing stats from t_ms and arrival timestamps");
        dsp::DspRingIqBlock incomplete =
            makeSyntheticIqBlock(80, true, 0, 1, 0, 128, fs, 7050000, false);
        incomplete.complete = false;
        incomplete.short_block = true;
        check(!config_spectrum.processBlock(incomplete, 10200),
              "spectrum skips incomplete/short block safely");
        const auto snap_after = config_spectrum.snapshot();
        check(snap_after.blocks_skipped == 1 && snap_after.blocks_analyzed == 3,
              "skipped short block counted without altering spectrum");
    }
}

void testDspRingIqWebParity()
{
    // 合成 TEF6686 通带滚降（±20 kHz 衰减 12 dB）+ 复高斯白噪声，
    // 叠加中心强台（+0 Hz）、±18 kHz 边缘弱台（约 +6 dB）与 -5 kHz 邻近弱台（约 +4 dB）。
    const int fs = 40625;
    struct Rng {
        uint32_t state = 987654321u;
        float gauss()
        {
            state = 1664525u * state + 1013904223u;
            float u1 = static_cast<float>(state) / 4294967296.0f;
            state = 1664525u * state + 1013904223u;
            float u2 = static_cast<float>(state) / 4294967296.0f;
            if (u1 < 1e-7f) u1 = 1e-7f;
            return std::sqrt(-2.0f * std::log(u1)) * std::cos(6.2831853f * u2);
        }
    };
    auto makeBlock = [&](Rng& rng, bool withTones, uint32_t seq) {
        dsp::DspRingIqBlock b;
        b.complete = true;
        b.meta.seq = seq;
        b.meta.pairs = 128;
        b.meta.fs_hz = fs;
        b.meta.center_hz = 7260000;
        b.meta.inverted = false;
        b.meta.stream = false;
        b.iq.resize(128);
        b.raw.resize(128);
        std::vector<std::complex<float>> freq(128);
        for (int k = 0; k < 128; ++k) {
            const int kk = (k < 64) ? k : (k - 128);
            const double fh = static_cast<double>(kk) * static_cast<double>(fs) / 128.0;
            const double t = std::clamp((std::fabs(fh) - 7300.0) / 12700.0, 0.0, 1.0);
            const double gain = std::pow(10.0, (-12.0 * t * t) / 20.0);
            freq[static_cast<size_t>(k)] =
                std::complex<float>(rng.gauss() * static_cast<float>(gain),
                                    rng.gauss() * static_cast<float>(gain));
        }
        dsp::fft(freq, true);
        const double scale = 1200.0 * std::sqrt(128.0);
        for (int i = 0; i < 128; ++i) {
            double ai = freq[static_cast<size_t>(i)].real() * scale;
            double aq = freq[static_cast<size_t>(i)].imag() * scale;
            if (withTones) {
                ai += 12000.0;
                const double p1 = 2.0 * 3.14159265358979323846 * 18000.0 * i / fs;
                ai += 1000.0 * std::cos(p1);
                aq += 1000.0 * std::sin(p1);
                const double p2 = 2.0 * 3.14159265358979323846 * (-18000.0) * i / fs;
                ai += 1000.0 * std::cos(p2);
                aq += 1000.0 * std::sin(p2);
                const double p3 = 2.0 * 3.14159265358979323846 * (-5000.0) * i / fs;
                ai += 400.0 * std::cos(p3);
                aq += 400.0 * std::sin(p3);
            }
            ai = std::clamp(ai, -32768.0, 32767.0);
            aq = std::clamp(aq, -32768.0, 32767.0);
            const int16_t vi = static_cast<int16_t>(std::lround(ai));
            const int16_t vq = static_cast<int16_t>(std::lround(aq));
            b.raw[static_cast<size_t>(i)] = std::complex<int16_t>(vi, vq);
            b.iq[static_cast<size_t>(i)] =
                std::complex<float>(static_cast<float>(vi) / 32768.0f,
                                    static_cast<float>(vq) / 32768.0f);
        }
        return b;
    };

    // 1) 纯噪声：滚降补偿后 0~20 kHz 噪底平直，无中间拱起/边缘塌陷，基线归零。
    {
        dsp::DspRingIqSpectrum sp;
        Rng rng;
        for (uint32_t i = 0; i < 80; ++i) sp.processBlock(makeBlock(rng, false, i), 0);
        const auto snap = sp.snapshot();
        check(snap.spectrum.profile_points == 501 && snap.spectrum.profile.size() == 501 &&
                  snap.spectrum.fft_detail_size == 512 && snap.spectrum.fft_pairs == 128 &&
                  snap.spectrum.profile_min_freq_hz == -20000.0f &&
                  snap.spectrum.profile_max_freq_hz == 20000.0f,
              "web-parity 512-point 4x zero-padded FFT exports 501-point +-20 kHz profile");
        check(snap.spectrum.waterfall_norm.size() ==
                  static_cast<size_t>(snap.spectrum.waterfall_rows) * 501U,
              "web-parity normalized waterfall rows are 501 columns aligned to profile");
        double center_sum = 0.0;
        int center_n = 0;
        double edge_sum = 0.0;
        int edge_n = 0;
        for (size_t k = 0; k < snap.spectrum.snr_bins_db.size(); ++k) {
            const float f = snap.spectrum.frequencies_hz[k];
            const float af = std::fabs(f);
            if (af <= 8000.0f) {
                center_sum += snap.spectrum.snr_bins_db[k];
                ++center_n;
            } else if (af >= 14000.0f && af <= 19500.0f) {
                edge_sum += snap.spectrum.snr_bins_db[k];
                ++edge_n;
            }
        }
        const double center_mean = center_n > 0 ? center_sum / center_n : 0.0;
        const double edge_mean = edge_n > 0 ? edge_sum / edge_n : 0.0;
        check(std::fabs(center_mean) < 1.5 && std::fabs(edge_mean) < 1.5 &&
                  std::fabs(center_mean - edge_mean) < 2.0,
              "web-parity noise floor is flat across 0~20 kHz after rolloff compensation",
              "center=" + std::to_string(center_mean) + " edge=" + std::to_string(edge_mean));
        check(snap.spectrum.noise_floor_db < 0.0f &&
                  snap.spectrum.display_peak_db >= 7.6f &&
                  snap.spectrum.display_peak_db < 12.0f,
              "web-parity pure noise baseline stays near 0 dB with adaptive peak floor",
              "floor=" + std::to_string(snap.spectrum.noise_floor_db) +
                  " peak=" + std::to_string(snap.spectrum.display_peak_db));
    }

    // 2) 强台 + 边缘弱台 + 邻近弱台：profile 与 waterfall 均清晰高亮，不被压黑。
    {
        dsp::DspRingIqSpectrum sp;
        Rng rng;
        for (uint32_t i = 0; i < 80; ++i) sp.processBlock(makeBlock(rng, true, i), 0);
        const auto snap = sp.snapshot();
        const auto& profile = snap.spectrum.profile;
        const auto& wf = snap.spectrum.waterfall_norm;
        check(profile.size() == 501 && wf.size() >= 501,
              "web-parity strong-scene profile and waterfall snapshot present");
        if (profile.size() == 501 && wf.size() >= 501) {
            const size_t wf_base = wf.size() - 501;
            std::vector<uint8_t> wf_noise_head(wf.begin() + static_cast<long>(wf_base),
                                               wf.begin() + static_cast<long>(wf_base + 501));
            std::vector<uint8_t> sorted_wf = wf_noise_head;
            std::sort(sorted_wf.begin(), sorted_wf.end());
            const uint8_t wf_median = sorted_wf[sorted_wf.size() / 2];
            std::vector<uint8_t> sorted_profile(profile.begin(), profile.end());
            std::sort(sorted_profile.begin(), sorted_profile.end());
            const uint8_t prof_median = sorted_profile[sorted_profile.size() / 2];
            auto maxNear = [](const std::vector<uint8_t>& v, int center, int radius) {
                int best = 0;
                for (int x = std::max(0, center - radius);
                     x <= std::min(static_cast<int>(v.size()) - 1, center + radius); ++x) {
                    best = std::max(best, static_cast<int>(v[static_cast<size_t>(x)]));
                }
                return best;
            };
            const int neg_edge_prof = maxNear(profile, 25, 4);   // -18 kHz
            const int pos_edge_prof = maxNear(profile, 475, 4);  // +18 kHz
            const int near_prof = maxNear(profile, 188, 4);      // -5 kHz
            const int center_prof = maxNear(profile, 250, 4);
            const int neg_edge_wf = maxNear(wf_noise_head, 25, 4);
            const int pos_edge_wf = maxNear(wf_noise_head, 475, 4);
            const int near_wf = maxNear(wf_noise_head, 188, 4);
            check(center_prof > prof_median + 120 && neg_edge_prof > 80 &&
                      pos_edge_prof > 80 && near_prof > 80,
                  "web-parity edge +-18 kHz and near -5 kHz weak stations stay tall in profile",
                  "center=" + std::to_string(center_prof) + " -18k=" +
                      std::to_string(neg_edge_prof) + " +18k=" +
                      std::to_string(pos_edge_prof) + " -5k=" + std::to_string(near_prof) +
                      " med=" + std::to_string(prof_median));
            check(neg_edge_wf >= 153 && pos_edge_wf >= 153 && near_wf >= 153 &&
                      neg_edge_wf > static_cast<int>(wf_median) + 100 &&
                      pos_edge_wf > static_cast<int>(wf_median) + 100 &&
                      near_wf > static_cast<int>(wf_median) + 100,
                  "web-parity weak stations light up normalized waterfall well above noise",
                  "-18k=" + std::to_string(neg_edge_wf) +
                      " +18k=" + std::to_string(pos_edge_wf) +
                      " -5k=" + std::to_string(near_wf) +
                      " med=" + std::to_string(wf_median));
            check(snap.spectrum.peak_snr_db > 25.0f &&
                      snap.spectrum.display_peak_db > 30.0f,
                  "web-parity strong carrier drives adaptive peak watermark",
                  "peak_snr=" + std::to_string(snap.spectrum.peak_snr_db) +
                      " peak=" + std::to_string(snap.spectrum.display_peak_db));
        }
    }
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

    SpectrumConfig spec_cfg;
    spec_cfg.fft_size = 1024;
    spec_cfg.sample_rate = 48000.0f;
    spec_cfg.waterfall_rows = 8;
    spec_cfg.min_db = -120.0f;
    spec_cfg.max_db = 0.0f;
    SpectrumAnalyzer analyzer(spec_cfg);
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
    check(snap.frames_analyzed >= static_cast<uint64_t>(snap.waterfall_rows) &&
              snap.waterfall_times_ms.size() ==
                  static_cast<size_t>(snap.waterfall_rows) &&
              snap.waterfall_times_ms.front() > 1000000000000ULL &&
              snap.waterfall_times_ms.back() >= snap.waterfall_times_ms.front(),
          "spectrum waterfall frame counter and UTC row timestamps",
          "frames=" + std::to_string(snap.frames_analyzed));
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
    decode::CwDecoder cw_default;
    cw_default.process(audio.data(), audio.size(), 48000);
    check(cw_default.text().find("CQ DE TEF") != std::string::npos,
          "CW default config decodes without explicit setToneHz", cw_default.text());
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

void testPsk31Decoder()
{
    static const uint32_t kVaricode[128] = {
        0x2AB, 0x2DB, 0x2ED, 0x377, 0x2EB, 0x35F, 0x2EF, 0x2FD,
        0x2FF, 0xEF, 0x1D, 0x36F, 0x2DD, 0x1F, 0x375, 0x3AB,
        0x2F7, 0x2F5, 0x3AD, 0x3AF, 0x35B, 0x36B, 0x36D, 0x357,
        0x37B, 0x37D, 0x3D7, 0x355, 0x35D, 0x3BB, 0x2FB, 0x37F,
        0x1, 0x1FF, 0x15F, 0x1F5, 0x1DB, 0x2D5, 0x2BB, 0x17F,
        0xFB, 0xF7, 0x16F, 0x1DF, 0x75, 0x35, 0x57, 0x1AF,
        0xB7, 0xBD, 0xED, 0xFF, 0x177, 0x15B, 0x16B, 0x1AD,
        0x1AB, 0x1B7, 0xF5, 0x1BD, 0x1ED, 0x55, 0x1D7, 0x2AF,
        0x2BD, 0x7D, 0xEB, 0xAD, 0xB5, 0x77, 0xDB, 0xFD,
        0x155, 0x7F, 0x1FD, 0x17D, 0xD7, 0xBB, 0xDD, 0xAB,
        0xD5, 0x1DD, 0xAF, 0x6F, 0x6D, 0x157, 0x1B5, 0x15D,
        0x175, 0x17B, 0x2AD, 0x1F7, 0x1EF, 0x1FB, 0x2BF, 0x16D,
        0x2DF, 0xB, 0x5F, 0x2F, 0x2D, 0x3, 0x3D, 0x5B,
        0x2B, 0xD, 0x1EB, 0xBF, 0x1B, 0x3B, 0xF, 0x7,
        0x3F, 0x1BF, 0x15, 0x17, 0x5, 0x37, 0x7B, 0x6B,
        0xDF, 0x5D, 0x1D5, 0x2B7, 0x1BB, 0x2B5, 0x2D7, 0x3B5,
    };
    std::vector<int> bits;
    for (int i = 0; i < 8; ++i) {
        bits.push_back(0); // preamble: phase reversals give the bit clock lock
    }
    const std::string message = "CQ PSK31";
    for (char ch : message) {
        uint32_t code = kVaricode[static_cast<unsigned char>(ch)];
        int msb = 31;
        while (msb > 0 && ((code >> msb) & 1U) == 0) {
            --msb;
        }
        for (int b = msb; b >= 0; --b) {
            bits.push_back((code >> b) & 1U);
        }
        bits.push_back(0);
        bits.push_back(0);
    }
    const double sr = 48000.0;
    const double freq = 1000.0;
    const double symbol_samples = sr / 31.25;
    const double total = static_cast<double>(bits.size()) * symbol_samples;
    std::vector<float> audio(static_cast<size_t>(std::ceil(total)) + 1);
    double phase = 0.0;
    for (size_t k = 0; k < bits.size(); ++k) {
        if (k > 0 && bits[k] == 0) {
            phase += 3.14159265358979323846;
        }
        size_t start = static_cast<size_t>(k * symbol_samples);
        size_t end = static_cast<size_t>((k + 1) * symbol_samples);
        for (size_t n = start; n < end && n < audio.size(); ++n) {
            double t = static_cast<double>(n) / sr;
            audio[n] = static_cast<float>(0.7 * std::cos(2.0 * 3.14159265358979323846 * freq * t + phase));
        }
    }
    decode::Psk31Decoder psk;
    psk.setToneHz(1000.0);
    psk.setAutoTone(false);
    psk.setAfc(false);
    psk.process(audio.data(), audio.size(), 48000);
    const std::string decoded = psk.text();
    check(decoded.find("CQ PSK31") != std::string::npos, "PSK31 decodes CQ PSK31", decoded);
    auto st = psk.status();
    check(std::fabs(st.tone_hz - 1000.0) < 1.0 && std::fabs(st.baud - 31.25) < 0.01 &&
              st.snr_db > 0.0,
          "PSK31 status tone/baud/snr",
          "tone=" + std::to_string(st.tone_hz) + " baud=" + std::to_string(st.baud) +
              " snr=" + std::to_string(st.snr_db));

    // Auto tone acquisition: start 300 Hz off and let the 8192-pt FFT converge.
    decode::Psk31Decoder auto_psk;
    auto_psk.setToneHz(1300.0);
    auto_psk.setAutoTone(true);
    auto_psk.setAfc(false);
    std::vector<float> carrier(48000);
    for (size_t i = 0; i < carrier.size(); ++i) {
        carrier[i] = static_cast<float>(0.7 * std::cos(2.0 * 3.14159265358979323846 * 1000.0 *
                                                       static_cast<double>(i) / 48000.0));
    }
    auto_psk.process(carrier.data(), carrier.size(), 48000);
    check(std::fabs(auto_psk.status().tone_hz - 1000.0) < 10.0,
          "PSK31 auto tone detects 1000 Hz",
          std::to_string(auto_psk.status().tone_hz));
}

void testNavtexDecoder()
{
    struct NavtexCode {
        uint8_t code;
        char ch;
    };
    static const NavtexCode kLtrs[] = {
        {0x47, 'A'}, {0x72, 'B'}, {0x1D, 'C'}, {0x53, 'D'}, {0x56, 'E'}, {0x1B, 'F'},
        {0x35, 'G'}, {0x69, 'H'}, {0x4D, 'I'}, {0x17, 'J'}, {0x1E, 'K'}, {0x65, 'L'},
        {0x39, 'M'}, {0x59, 'N'}, {0x71, 'O'}, {0x2D, 'P'}, {0x2E, 'Q'}, {0x55, 'R'},
        {0x4B, 'S'}, {0x74, 'T'}, {0x4E, 'U'}, {0x3C, 'V'}, {0x27, 'W'}, {0x3A, 'X'},
        {0x2B, 'Y'}, {0x63, 'Z'}, {0x78, '\n'}, {0x6C, '\n'}, {0x5C, ' '},
    };
    static const NavtexCode kFigs[] = {
        {0x2D, '0'}, {0x2E, '1'}, {0x27, '2'}, {0x56, '3'}, {0x55, '4'}, {0x74, '5'},
        {0x2B, '6'}, {0x4E, '7'}, {0x4D, '8'}, {0x71, '9'}, {0x17, '\''}, {0x1B, '!'},
        {0x1D, ':'}, {0x1E, '('}, {0x35, '&'}, {0x39, '.'}, {0x3A, '/'}, {0x3C, '='},
        {0x47, '-'}, {0x53, '$'}, {0x59, ','}, {0x63, '+'}, {0x65, ')'}, {0x69, '#'},
        {0x72, '?'}, {0x78, '\n'}, {0x6C, '\n'}, {0x5C, ' '},
    };
    auto findCode = [](const NavtexCode* table, size_t count, char ch, uint8_t* out) {
        for (size_t i = 0; i < count; ++i) {
            if (table[i].ch == ch) {
                *out = table[i].code;
                return true;
            }
        }
        return false;
    };

    const std::string text =
        "ZCZC SA01 TEST MESSAGE NNNN"
        "ZCZC EB02 GALE WARNING NNNN"
        "ZCZC EC03 MAYDAY RELAY NNNN";
    std::vector<uint8_t> codes;
    // Preamble uses varied constant-weight codes so the 7-bit phase lock can
    // only settle on the true character boundary.
    for (char ch : std::string("NAVTEXPREAMBLEOK")) {
        uint8_t code = 0;
        if (findCode(kLtrs, sizeof(kLtrs) / sizeof(kLtrs[0]), ch, &code)) {
            codes.push_back(code);
        }
    }
    bool fig = false;
    for (char ch : text) {
        if (ch >= 'A' && ch <= 'Z') {
            if (fig) {
                codes.push_back(0x5A);
                fig = false;
            }
            uint8_t code = 0;
            if (findCode(kLtrs, sizeof(kLtrs) / sizeof(kLtrs[0]), ch, &code)) {
                codes.push_back(code);
            }
        } else if (ch >= '0' && ch <= '9') {
            if (!fig) {
                codes.push_back(0x36);
                fig = true;
            }
            uint8_t code = 0;
            if (findCode(kFigs, sizeof(kFigs) / sizeof(kFigs[0]), ch, &code)) {
                codes.push_back(code);
            }
        } else if (ch == ' ') {
            codes.push_back(0x5C);
        } else if (ch == '\n') {
            codes.push_back(0x6C);
        }
    }
    while (codes.size() % 5 != 0) {
        codes.push_back(0x5A);
    }

    // SITOR-B: blocks of five characters followed by their five repeats.
    std::vector<uint8_t> slots;
    for (size_t base = 0; base < codes.size(); base += 5) {
        const size_t end = std::min(base + 5, codes.size());
        for (size_t i = base; i < end; ++i) {
            slots.push_back(codes[i]);
        }
        for (size_t i = base; i < end; ++i) {
            slots.push_back(codes[i]);
        }
    }

    const double sr = 48000.0;
    const int bit_samples = 480; // 100 baud
    std::vector<float> audio;
    audio.reserve(slots.size() * 7 * bit_samples);
    double phase = 0.0;
    for (uint8_t code : slots) {
        for (int bi = 6; bi >= 0; --bi) {
            const int bit = (code >> bi) & 1;
            const double f = bit ? 1615.0 : 1785.0;
            for (int s = 0; s < bit_samples; ++s) {
                audio.push_back(static_cast<float>(0.7 * std::cos(phase)));
                phase += 2.0 * 3.14159265358979323846 * f / sr;
            }
        }
    }

    decode::NavtexDecoder navtex;
    navtex.setAutoTone(false);
    navtex.setMarkHz(1615.0);
    navtex.setSpaceHz(1785.0);
    navtex.process(audio.data(), audio.size(), 48000);

    const auto& msgs = navtex.messages();
    check(msgs.size() == 3, "NAVTEX decodes 3 ZCZC messages",
          std::to_string(msgs.size()));
    if (msgs.size() == 3) {
        check(msgs[0].station == "S" && msgs[0].type == 'A' &&
                  msgs[0].serial == "01" &&
                  msgs[0].body.find("TEST MESSAGE") != std::string::npos,
              "NAVTEX message header/body parsed", msgs[0].body);
        check(msgs[0].priority == decode::NavtexPriority::Warning &&
                  msgs[0].type_title.find("Navigational") != std::string::npos,
              "NAVTEX type A parsed as navigational warning");
        check(msgs[1].station == "E" && msgs[1].type == 'B' &&
                  msgs[1].priority == decode::NavtexPriority::Warning,
              "NAVTEX body keyword marks warning");
        check(msgs[2].station == "E" && msgs[2].type == 'C' &&
                  msgs[2].priority == decode::NavtexPriority::Critical,
              "NAVTEX MAYDAY body marks critical");
    }
    const std::string decoded = navtex.text();
    check(decoded.find("ZCZC SA01") != std::string::npos &&
              decoded.find("NNNN") != std::string::npos,
          "NAVTEX raw text contains ZCZC/NNNN", decoded);
    const auto st = navtex.status();
    check(std::fabs(st.baud - 100.0) < 0.01 && std::fabs(st.shift_hz - 170.0) < 0.5 &&
              st.running,
          "NAVTEX status baud/shift", st.status);
}

void testAprsDecoder()
{
    auto buildAx25 = [](const std::string& dest, int dest_ssid,
                        const std::string& src, int src_ssid,
                        const std::vector<std::string>& path,
                        const std::string& info) {
        std::vector<uint8_t> bytes;
        auto appendAddr = [&bytes](const std::string& call, int ssid, bool last,
                                   bool has_repeated) {
            for (size_t i = 0; i < 6; ++i) {
                const char c = i < call.size() ? call[i] : ' ';
                bytes.push_back(static_cast<uint8_t>(static_cast<unsigned char>(c) << 1));
            }
            uint8_t b = static_cast<uint8_t>(0x60 | ((ssid & 0x0F) << 1) |
                                             (has_repeated ? 0x80 : 0) |
                                             (last ? 1 : 0));
            bytes.push_back(b);
        };
        const bool no_path = path.empty();
        appendAddr(dest, dest_ssid, false, false);
        appendAddr(src, src_ssid, no_path, false);
        for (size_t i = 0; i < path.size(); ++i) {
            std::string p = path[i];
            bool repeated = false;
            if (!p.empty() && p.back() == '*') {
                repeated = true;
                p.pop_back();
            }
            int ssid = 0;
            const size_t dash = p.find('-');
            if (dash != std::string::npos) {
                ssid = std::stoi(p.substr(dash + 1));
                p = p.substr(0, dash);
            }
            appendAddr(p, ssid, i + 1 == path.size(), repeated);
        }
        bytes.push_back(0x03);
        bytes.push_back(0xF0);
        for (char c : info) {
            bytes.push_back(static_cast<uint8_t>(static_cast<unsigned char>(c) & 0x7F));
        }
        uint16_t crc = 0xFFFF;
        for (uint8_t b : bytes) {
            crc ^= static_cast<uint16_t>(b);
            for (int j = 0; j < 8; ++j) {
                if ((crc & 1U) != 0) {
                    crc = static_cast<uint16_t>((crc >> 1) ^ 0x8408U);
                } else {
                    crc = static_cast<uint16_t>(crc >> 1);
                }
            }
        }
        crc = static_cast<uint16_t>(~crc & 0xFFFFU);
        bytes.push_back(static_cast<uint8_t>(crc & 0xFF));
        bytes.push_back(static_cast<uint8_t>((crc >> 8) & 0xFF));
        return bytes;
    };

    std::vector<std::vector<uint8_t>> frames;
    frames.push_back(buildAx25(
        "APRS", 0, "N0CALL", 9, {"WIDE1-1*", "WIDE2-1"},
        "!2301.00N/11412.00E_TEST COMMENT"));
    frames.push_back(buildAx25(
        "APRS", 0, "N0CALL", 9, {"WIDE1-1*"},
        "!2301.00N/11412.00E_g005t068r000p000P000h55b10132"));
    frames.push_back(buildAx25(
        "APRS", 0, "N0CALL", 9, {"WIDE1-1*"},
        ":TEST     :HELLO{12"));
    frames.push_back(buildAx25(
        "APRS", 0, "BA1ABC", 0, {},
        ":N0CALL   :ack12"));
    frames.push_back(buildAx25(
        "APRS", 0, "N0CALL", 9, {"WIDE1-1*"},
        ";OBJECT   *123456z2301.00N/11412.00E>Obj"));
    frames.push_back(buildAx25(
        "APRS", 0, "N0CALL", 9, {"WIDE1-1*"},
        "T#123,456,789,000,000,000#10101"));

    // HDLC bitstream: preamble flags, then each frame bracketed by flags.
    std::vector<uint8_t> bits;
    auto pushFlag = [&bits]() {
        for (int j = 7; j >= 0; --j) {
            bits.push_back(static_cast<uint8_t>((0x7E >> j) & 1));
        }
    };
    for (int i = 0; i < 6; ++i) {
        pushFlag();
    }
    for (const auto& frame : frames) {
        pushFlag();
        int ones = 0;
        for (uint8_t byte : frame) {
            for (int j = 0; j < 8; ++j) {
                const uint8_t bit = static_cast<uint8_t>((byte >> j) & 1);
                bits.push_back(bit);
                if (bit != 0) {
                    ++ones;
                    if (ones == 5) {
                        bits.push_back(0);
                        ones = 0;
                    }
                } else {
                    ones = 0;
                }
            }
        }
        pushFlag();
    }

    // Bell 202 AFSK: mark 1200 Hz, space 2200 Hz, NRZI, 1200 baud.
    const double sr = 48000.0;
    const int bit_samples = 40;
    std::vector<float> audio;
    audio.reserve(bits.size() * static_cast<size_t>(bit_samples));
    double phase = 0.0;
    double freq = 1200.0;
    for (uint8_t bit : bits) {
        if (bit == 0) {
            freq = freq == 1200.0 ? 2200.0 : 1200.0;
        }
        for (int s = 0; s < bit_samples; ++s) {
            audio.push_back(static_cast<float>(0.7 * std::cos(phase)));
            phase += 2.0 * 3.14159265358979323846 * freq / sr;
        }
    }

    decode::AprsDecoder aprs;
    aprs.process(audio.data(), audio.size(), 48000);
    check(aprs.framesOk() == 6 && aprs.crcErrors() == 0 && aprs.droppedFrames() == 0,
          "APRS decodes 6 AX.25 frames",
          "ok=" + std::to_string(aprs.framesOk()) +
              " crc=" + std::to_string(aprs.crcErrors()) +
              " drop=" + std::to_string(aprs.droppedFrames()));
    const auto& stations = aprs.stations();
    const decode::AprsStation* pos_station = nullptr;
    const decode::AprsStation* obj_station = nullptr;
    for (const auto& st : stations) {
        if (st.key == "N0CALL-9") {
            pos_station = &st;
        }
        if (st.key == "obj:OBJECT") {
            obj_station = &st;
        }
    }
    check(pos_station != nullptr && pos_station->has_position &&
              std::fabs(pos_station->position.lat - (23.0 + 1.0 / 60.0)) < 1e-4 &&
              std::fabs(pos_station->position.lon - (114.0 + 12.0 / 60.0)) < 1e-4 &&
              pos_station->position.symbol == '_',
          "APRS position parsed");
    check(pos_station != nullptr && pos_station->has_weather &&
              pos_station->weather.has_temp_f && pos_station->weather.temp_f == 68 &&
              pos_station->weather.has_humidity && pos_station->weather.humidity == 55 &&
              pos_station->weather.has_gust_mph && pos_station->weather.gust_mph == 5 &&
              pos_station->weather.has_pressure_hpa &&
              std::fabs(pos_station->weather.pressure_hpa - 1013.2) < 0.01,
          "APRS weather parsed");
    check(obj_station != nullptr && obj_station->object &&
              obj_station->owner == "N0CALL-9" && obj_station->has_position &&
              obj_station->position.comment == "Obj",
          "APRS object parsed", obj_station ? obj_station->position.comment : "");
    const auto& messages = aprs.messages();
    check(messages.size() == 2 &&
              messages[0].from == "N0CALL-9" && messages[0].to == "TEST" &&
              messages[0].text == "HELLO" && messages[0].msg_id == "12" &&
              messages[0].kind == "msg" && messages[1].kind == "ack",
          "APRS messages parsed",
          std::to_string(messages.size()) +
              (messages.empty() ? "" : (" " + messages[0].kind + ":" + messages[0].text)));
    const auto& last = aprs.lastPacket();
    check(last.has_telemetry && last.telemetry.analog.size() == 6 &&
              last.telemetry.analog[0] == 123 && last.telemetry.digital == "10101",
          "APRS telemetry parsed", last.telemetry.digital);
    const std::string decoded = aprs.text();
    check(decoded.find("N0CALL-9>APRS,WIDE1-1*,WIDE2-1:") != std::string::npos &&
              decoded.find("{weather:") != std::string::npos &&
              decoded.find("HB9?") == std::string::npos,
          "APRS text output", decoded.substr(0, 120));
    const auto st = aprs.status();
    check(std::fabs(st.baud - 1200.0) < 0.01 && std::fabs(st.shift_hz - 1000.0) < 0.5 &&
              st.status.find("ok=6") != std::string::npos,
          "APRS status baud/shift/count", st.status);
}

void testSstvDecoder()
{
    const double sr = 48000.0;
    const double two_pi = 2.0 * 3.14159265358979323846;
    auto appendTone = [sr, two_pi](std::vector<float>& audio, double& phase,
                                   double freq, double ms) {
        const long long count = std::llround(ms * sr / 1000.0);
        for (long long n = 0; n < count; ++n) {
            audio.push_back(static_cast<float>(0.7 * std::cos(phase)));
            phase += two_pi * freq / sr;
        }
    };
    auto appendVis = [&appendTone](std::vector<float>& audio, double& phase, int code) {
        appendTone(audio, phase, 1900.0, 300.0);
        appendTone(audio, phase, 1200.0, 10.0);
        appendTone(audio, phase, 1900.0, 300.0);
        appendTone(audio, phase, 1200.0, 30.0);
        int ones = 0;
        for (int b = 0; b < 7; ++b) {
            ones += (code >> b) & 1;
        }
        for (int b = 0; b < 8; ++b) {
            int bit = 0;
            if (b < 7) {
                bit = (code >> b) & 1;
            } else {
                bit = ones & 1;
            }
            appendTone(audio, phase, bit ? 1100.0 : 1300.0, 30.0);
        }
        appendTone(audio, phase, 1200.0, 30.0);
    };
    auto appendScan = [sr, two_pi](std::vector<float>& audio, double& phase,
                                   int width, double scan_ms,
                                   const std::function<double(int)>& value_at) {
        const long long total = std::llround(scan_ms * sr / 1000.0);
        for (int x = 0; x < width; ++x) {
            const long long s0 = total * x / width;
            const long long s1 = total * (x + 1) / width;
            const double v = std::clamp(value_at(x), 0.0, 1.0);
            const double freq = 1500.0 + 800.0 * v;
            for (long long n = s0; n < s1; ++n) {
                audio.push_back(static_cast<float>(0.7 * std::cos(phase)));
                phase += two_pi * freq / sr;
            }
        }
    };

    // Full Martin M1 frame: VIS 44, four quadrant colour bars.
    std::vector<float> martin;
    double phase = 0.0;
    appendVis(martin, phase, 44);
    for (int row = 0; row < 256; ++row) {
        const bool bottom = row >= 128;
        const auto g_at = [bottom](int x) -> double {
            return bottom ? (x < 160 ? 1.0 : 1.0) : 0.0;
        };
        const auto b_at = [bottom](int x) -> double {
            return bottom ? (x < 160 ? 0.0 : 1.0) : (x < 160 ? 0.0 : 1.0);
        };
        const auto r_at = [bottom](int x) -> double {
            return bottom ? (x < 160 ? 0.0 : 1.0) : (x < 160 ? 1.0 : 0.0);
        };
        appendTone(martin, phase, 1200.0, 4.862);
        appendTone(martin, phase, 1500.0, 0.572);
        appendScan(martin, phase, 320, 146.432, g_at);
        appendTone(martin, phase, 1500.0, 0.572);
        appendScan(martin, phase, 320, 146.432, b_at);
        appendTone(martin, phase, 1500.0, 0.572);
        appendScan(martin, phase, 320, 146.432, r_at);
    }
    appendTone(martin, phase, 1500.0, 5.0);

    decode::SstvDecoder sstv;
    sstv.process(martin.data(), martin.size(), 48000);
    check(sstv.imagesCompleted() == 1 && sstv.imageComplete() &&
              std::string(sstv.modeName()) == "Martin M1" &&
              sstv.rowsRendered() == 256,
          "SSTV Martin M1 VIS + full frame decoded",
          "mode=" + std::string(sstv.modeName()) +
              " rows=" + std::to_string(sstv.rowsRendered()));
    const auto& image = sstv.image();
    check(image.width == 320 && image.height == 256 &&
              image.rgb.size() == 320U * 256U * 3U,
          "SSTV image buffer size");
    auto pixel = [&image](int x, int y, int ch) -> int {
        return image.rgb[(static_cast<size_t>(y) * image.width + x) * 3 + ch];
    };
    check(pixel(40, 10, 0) > 200 && pixel(40, 10, 1) < 40 &&
              pixel(40, 10, 2) < 40,
          "SSTV Martin row red bar",
          "rgb=" + std::to_string(pixel(40, 10, 0)) + "," +
              std::to_string(pixel(40, 10, 1)) + "," +
              std::to_string(pixel(40, 10, 2)));
    check(pixel(280, 10, 0) < 40 && pixel(280, 10, 1) < 40 &&
              pixel(280, 10, 2) > 200,
          "SSTV Martin row blue bar");
    check(pixel(40, 200, 0) < 40 && pixel(40, 200, 1) > 200 &&
              pixel(40, 200, 2) < 40,
          "SSTV Martin bottom green bar");
    check(pixel(280, 200, 0) > 200 && pixel(280, 200, 1) > 200 &&
              pixel(280, 200, 2) > 200,
          "SSTV Martin bottom white bar");
    decode::SstvImage taken;
    check(sstv.takeCompletedImage(&taken) && taken.complete && taken.id == 1 &&
              taken.mode == "Martin M1" && taken.rgb == image.rgb,
          "SSTV gallery hook takeCompletedImage");
    check(!sstv.takeCompletedImage(&taken), "SSTV gallery hook drains once");
    const std::string sstv_text = sstv.text();
    check(sstv_text.find("SSTV Martin M1 320x256 complete") != std::string::npos,
          "SSTV completion text", sstv_text);
    const auto sstv_status = sstv.status();
    check(sstv_status.status.find("Martin M1") != std::string::npos &&
              sstv_status.status.find("complete") != std::string::npos,
          "SSTV status mode/complete", sstv_status.status);

    // Partial Scottie S1 frame: VIS 60, preamble G/B row 0, next sync + R row 0.
    std::vector<float> scottie;
    phase = 0.0;
    appendVis(scottie, phase, 60);
    const auto s_g = [](int x) -> double { return x < 160 ? 1.0 : 1.0; };
    const auto s_b = [](int) -> double { return 0.0; };
    const auto s_r = [](int x) -> double { return x < 320 ? 1.0 : 1.0; };
    appendTone(scottie, phase, 1200.0, 9.0);
    appendTone(scottie, phase, 1500.0, 1.5);
    appendScan(scottie, phase, 320, 138.24, s_g);
    appendTone(scottie, phase, 1500.0, 1.5);
    appendScan(scottie, phase, 320, 138.24, s_b);
    appendTone(scottie, phase, 1500.0, 1.5);
    appendTone(scottie, phase, 1200.0, 9.0);
    appendTone(scottie, phase, 1500.0, 1.5);
    appendScan(scottie, phase, 320, 138.24, s_r);
    appendTone(scottie, phase, 1500.0, 10.0);

    decode::SstvDecoder scottie_dec;
    scottie_dec.process(scottie.data(), scottie.size(), 48000);
    check(std::string(scottie_dec.modeName()) == "Scottie S1" &&
              scottie_dec.rowsRendered() == 1 && !scottie_dec.imageComplete(),
          "SSTV Scottie S1 VIS + row 0 rendered",
          "mode=" + std::string(scottie_dec.modeName()) +
              " rows=" + std::to_string(scottie_dec.rowsRendered()));
    const auto& s_image = scottie_dec.image();
    auto s_pixel = [&s_image](int x, int y, int ch) -> int {
        return s_image.rgb[(static_cast<size_t>(y) * s_image.width + x) * 3 + ch];
    };
    check(s_pixel(40, 0, 0) > 200 && s_pixel(40, 0, 1) > 200 &&
              s_pixel(40, 0, 2) < 40,
          "SSTV Scottie row yellow",
          "rgb=" + std::to_string(s_pixel(40, 0, 0)) + "," +
              std::to_string(s_pixel(40, 0, 1)) + "," +
              std::to_string(s_pixel(40, 0, 2)));
}

void testWefaxDecoder()
{
    const double sr = 48000.0;
    const double two_pi = 2.0 * 3.14159265358979323846;
    auto appendTone = [sr, two_pi](std::vector<float>& audio, double& phase,
                                   double freq, double ms) {
        const long long count = std::llround(ms * sr / 1000.0);
        for (long long n = 0; n < count; ++n) {
            audio.push_back(static_cast<float>(0.7 * std::cos(phase)));
            phase += two_pi * freq / sr;
        }
    };
    auto appendScan = [sr, two_pi](std::vector<float>& audio, double& phase,
                                   int width, double scan_ms,
                                   const std::function<double(int)>& value_at) {
        const long long total = std::llround(scan_ms * sr / 1000.0);
        for (int x = 0; x < width; ++x) {
            const long long s0 = total * x / width;
            const long long s1 = total * (x + 1) / width;
            const double v = std::clamp(value_at(x), 0.0, 1.0);
            const double freq = 1500.0 + 800.0 * v;
            for (long long n = s0; n < s1; ++n) {
                audio.push_back(static_cast<float>(0.7 * std::cos(phase)));
                phase += two_pi * freq / sr;
            }
        }
    };

    // 120 LPM, IOC 576, 4 lines then 450 Hz stop tone.
    std::vector<float> audio;
    double phase = 0.0;
    appendTone(audio, phase, 300.0, 320.0);
    const auto line0 = [](int x) { return x < 900 ? 1.0 : 0.0; };
    const auto line1 = [](int x) { return x < 900 ? 0.0 : 1.0; };
    const auto line2 = [](int) { return 0.5; };
    const auto line3 = [](int) { return 1.0; };
    appendScan(audio, phase, 1809, 500.0, line0);
    appendScan(audio, phase, 1809, 500.0, line1);
    appendScan(audio, phase, 1809, 500.0, line2);
    appendScan(audio, phase, 1809, 500.0, line3);
    appendTone(audio, phase, 450.0, 320.0);

    decode::WefaxDecoder wefax;
    wefax.process(audio.data(), audio.size(), 48000);
    check(wefax.imageComplete() && wefax.linesReceived() == 4 &&
              wefax.width() == 1809 && wefax.lpm() == 120 &&
              decode::WefaxDecoder::ioc() == 576,
          "WEFAX 120 LPM start tone + 4 lines + stop tone",
          "lines=" + std::to_string(wefax.linesReceived()) +
              " status=" + wefax.status().status);
    const auto& image = wefax.image();
    check(image.width == 1809 && image.lines == 4 && image.complete &&
              image.id == 1 && image.gray.size() == 1809U * 4U,
          "WEFAX grayscale image buffer");
    auto px = [&image](int x, int y) -> int {
        return image.gray[static_cast<size_t>(y) * static_cast<size_t>(image.width) +
                          static_cast<size_t>(x)];
    };
    check(px(300, 0) > 200 && px(1500, 0) < 50,
          "WEFAX line 0 white/black",
          std::to_string(px(300, 0)) + "/" + std::to_string(px(1500, 0)));
    check(px(300, 1) < 50 && px(1500, 1) > 200,
          "WEFAX line 1 black/white");
    check(std::abs(px(300, 2) - 127) <= 3,
          "WEFAX line 2 mid gray", std::to_string(px(300, 2)));
    check(px(300, 3) > 200 && px(1500, 3) > 200,
          "WEFAX line 3 white");
    decode::WefaxImage taken;
    check(wefax.takeCompletedImage(&taken) && taken.complete && taken.id == 1 &&
              taken.lines == 4 && taken.gray == image.gray,
          "WEFAX gallery hook takeCompletedImage");
    check(!wefax.takeCompletedImage(&taken), "WEFAX gallery hook drains once");
    check(wefax.text().find("WEFAX 120 LPM IOC576 4 lines 1809 px") != std::string::npos,
          "WEFAX completion text", wefax.text());
    check(wefax.status().status.find("120 LPM") != std::string::npos &&
              wefax.status().status.find("complete") != std::string::npos,
          "WEFAX status complete", wefax.status().status);

    // 240 LPM single line.
    std::vector<float> audio240;
    double phase240 = 0.0;
    appendTone(audio240, phase240, 300.0, 320.0);
    appendScan(audio240, phase240, 1809, 250.0, line0);
    appendTone(audio240, phase240, 450.0, 320.0);
    decode::WefaxDecoder wefax240;
    wefax240.setLpm(240);
    wefax240.process(audio240.data(), audio240.size(), 48000);
    const auto& image240 = wefax240.image();
    check(wefax240.imageComplete() && wefax240.lpm() == 240 &&
              wefax240.linesReceived() == 1 && image240.width == 1809 &&
              image240.lines == 1 &&
              image240.gray[300] > 200 && image240.gray[1500] < 50,
          "WEFAX 240 LPM line decode",
          "lines=" + std::to_string(wefax240.linesReceived()));
}

void testWsprDecoder()
{
    check(decode::wsprNextSlotStartMs(0) == 1000U &&
              decode::wsprNextSlotStartMs(1400) == 1000U &&
              decode::wsprNextSlotStartMs(1501) == 121000U &&
              decode::wsprNextSlotStartMs(60000) == 121000U &&
              decode::wsprNextSlotStartMs(121000) == 121000U &&
              decode::wsprNextSlotStartMs(121501) == 241000U,
          "WSPR UTC even-minute slot scheduler");

    static const int kSync[162] = {
        1, 1, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 1, 1, 0, 0, 0, 1, 0, 0, 1, 0, 1, 1, 1, 1, 0,
        0, 0, 0, 0, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 0, 0, 0, 0, 1, 0, 1, 1, 0, 0, 1, 1, 0, 1,
        0, 0, 0, 1, 1, 0, 1, 0, 0, 0, 0, 1, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 0, 1, 0, 0, 1, 0,
        1, 1, 0, 0, 0, 1, 1, 0, 1, 0, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, 1, 0, 0, 1, 1,
        1, 0, 1, 1, 0, 0, 1, 1, 0, 1, 0, 0, 0, 1, 1, 1, 0, 0, 0, 0, 0, 1, 0, 1, 0, 0, 1, 1,
        0, 0, 0, 0, 0, 0, 0, 1, 1, 0, 1, 0, 1, 1, 0, 0, 0, 1, 1, 0, 0, 0,
    };
    auto parity32 = [](uint32_t v) {
        v ^= v >> 16;
        v ^= v >> 8;
        v ^= v >> 4;
        v &= 0x0fU;
        return (0x6996U >> v) & 1U;
    };
    auto reverse8 = [](int v) {
        int r = 0;
        for (int i = 0; i < 8; ++i) {
            r = (r << 1) | ((v >> i) & 1);
        }
        return r;
    };
    auto callIndex = [](char ch) -> int {
        static const char* chars = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ ";
        const char* p = std::strchr(chars, ch);
        return p != nullptr ? static_cast<int>(p - chars) : -1;
    };

    const std::string call6 = " K1ABC";
    int ci[6];
    for (int i = 0; i < 6; ++i) {
        ci[i] = callIndex(call6[static_cast<size_t>(i)]);
    }
    uint64_t call_val = static_cast<uint64_t>(ci[0]);
    call_val = call_val * 36U + static_cast<uint64_t>(ci[1]);
    call_val = call_val * 10U + static_cast<uint64_t>(ci[2]);
    call_val = call_val * 27U + static_cast<uint64_t>(ci[3] - 10);
    call_val = call_val * 27U + static_cast<uint64_t>(ci[4] - 10);
    call_val = call_val * 27U + static_cast<uint64_t>(ci[5] - 10);
    const int loc_a = 'F' - 'A';
    const int loc_b = 'N' - 'A';
    const int loc_c = 4;
    const int loc_d = 2;
    const int xx = loc_a * 10 + loc_c;
    const int n = 179 - xx;
    const int m = n * 18 + loc_b;
    const int locator_val = m * 10 + loc_d;
    const int power = 30;
    const uint64_t locpow = static_cast<uint64_t>(locator_val) * 128U + (power + 64);

    int msg_bits[81];
    for (int i = 0; i < 28; ++i) {
        msg_bits[i] = static_cast<int>((call_val >> (27 - i)) & 1U);
    }
    for (int i = 0; i < 22; ++i) {
        msg_bits[28 + i] = static_cast<int>((locpow >> (21 - i)) & 1U);
    }
    for (int i = 50; i < 81; ++i) {
        msg_bits[i] = 0;
    }
    uint8_t coded[162];
    uint32_t reg = 0;
    for (int i = 0; i < 81; ++i) {
        const uint32_t known = (reg << 1) & 0xFFFFFFFFU;
        const uint32_t p1 = parity32(known & 0xF2D05351U);
        const uint32_t p2 = parity32(known & 0xE4613C47U);
        const uint32_t b = static_cast<uint32_t>(msg_bits[i] & 1);
        coded[2 * i] = static_cast<uint8_t>(b ^ p1);
        coded[2 * i + 1] = static_cast<uint8_t>(b ^ p2);
        reg = (known | b) & 0xFFFFFFFFU;
    }
    uint8_t data_bits[162] = {};
    int src = 0;
    for (int i = 0; i < 256 && src < 162; ++i) {
        const int dest = reverse8(i);
        if (dest < 162) {
            data_bits[dest] = coded[src++];
        }
    }

    const double sr = 48000.0;
    const double two_pi = 2.0 * 3.14159265358979323846;
    const double bin_hz = 375.0 / 4096.0;
    const double base_freq = 1500.0 + 100.0 * bin_hz;
    const double tone_spacing = 1.46484375;
    const size_t slot_len = 162U * 256U * 128U;
    std::vector<float> audio(slot_len);
    double phase = 0.0;
    size_t pos = 0;
    for (int s = 0; s < 162; ++s) {
        const int tone = kSync[s] + 2 * data_bits[s];
        const double freq = base_freq + static_cast<double>(tone) * tone_spacing;
        const size_t symbol_samples = 32768U;
        const double step = two_pi * freq / sr;
        const double amp = 0.7;
        for (size_t k = 0; k < symbol_samples && pos < slot_len; ++k) {
            audio[pos++] = static_cast<float>(amp * std::cos(phase));
            phase += step;
        }
    }

    decode::WsprDecoder wspr;
    wspr.process(audio.data(), audio.size(), 48000);
    check(wspr.slotsDecoded() == 1 && wspr.results().size() == 1,
          "WSPR slot decoded",
          "slots=" + std::to_string(wspr.slotsDecoded()) +
              " results=" + std::to_string(wspr.results().size()) +
              " status=" + wspr.status().status);
    if (!wspr.results().empty()) {
        const auto& r = wspr.results()[0];
        check(r.callsign == "K1ABC" && r.locator == "FN42" &&
                  r.power_dbm == 30 && std::fabs(r.base_freq_hz - base_freq) < 0.1 &&
                  r.sync == 162 && r.parity_ok == 81 && r.snr_est_db > 0.0,
              "WSPR callsign/locator/power/freq",
              r.callsign + " " + r.locator + " " + std::to_string(r.power_dbm) +
                  " " + std::to_string(r.base_freq_hz) + " sync=" +
                  std::to_string(r.sync) + " parity=" + std::to_string(r.parity_ok) +
                  " snr=" + std::to_string(r.snr_est_db));
    }
    check(wspr.text().find("K1ABC FN42 30 dBm") != std::string::npos &&
              wspr.text().find("sync 162/162") != std::string::npos,
          "WSPR decoded text", wspr.text());
    const auto st = wspr.status();
    check(st.status.find("decoded 1") != std::string::npos &&
              st.status.find("slots=1") != std::string::npos,
          "WSPR status decoded", st.status);
}

void testFt8Decoder()
{
    check(decode::ft8NextSlotStartMs(0) == 0U &&
              decode::ft8NextSlotStartMs(400) == 0U &&
              decode::ft8NextSlotStartMs(501) == 15000U &&
              decode::ft8NextSlotStartMs(15000) == 15000U &&
              decode::ft8NextSlotStartMs(15501) == 30000U,
          "FT8 15-second UTC slot scheduler");

    ftx_message_t msg;
    const ftx_message_rc_t rc = ftx_message_encode(&msg, nullptr, "CQ K1ABC FN42");
    check(rc == FTX_MESSAGE_RC_OK, "FT8 test message encode");
    uint8_t tones[FT8_NN];
    ft8_encode(msg.payload, tones);

    const double pi = 3.14159265358979323846;
    auto synth_gfsk = [pi](const uint8_t* symbols, int n_sym, float f0, float symbol_bt,
                           float symbol_period, int signal_rate, float* signal) {
        const int n_spsym = static_cast<int>(0.5f + signal_rate * symbol_period);
        const int n_wave = n_sym * n_spsym;
        const float gfsk_k = 5.336446f;
        std::vector<float> dphi(static_cast<size_t>(n_wave + 2 * n_spsym),
                                2.0f * static_cast<float>(pi) * f0 / signal_rate);
        std::vector<float> pulse(static_cast<size_t>(3 * n_spsym));
        for (int i = 0; i < 3 * n_spsym; ++i) {
            const float t = static_cast<float>(i) / n_spsym - 1.5f;
            const float arg1 = gfsk_k * symbol_bt * (t + 0.5f);
            const float arg2 = gfsk_k * symbol_bt * (t - 0.5f);
            pulse[static_cast<size_t>(i)] =
                (std::erf(arg1) - std::erf(arg2)) / 2.0f;
        }
        const float dphi_peak = 2.0f * static_cast<float>(pi) / n_spsym;
        for (int i = 0; i < n_sym; ++i) {
            const int ib = i * n_spsym;
            for (int j = 0; j < 3 * n_spsym; ++j) {
                dphi[static_cast<size_t>(j + ib)] +=
                    dphi_peak * static_cast<float>(symbols[i]) *
                    pulse[static_cast<size_t>(j)];
            }
        }
        for (int j = 0; j < 2 * n_spsym; ++j) {
            dphi[static_cast<size_t>(j)] +=
                dphi_peak * pulse[static_cast<size_t>(j + n_spsym)] *
                static_cast<float>(symbols[0]);
            dphi[static_cast<size_t>(j + n_wave)] +=
                dphi_peak * pulse[static_cast<size_t>(j)] *
                static_cast<float>(symbols[n_sym - 1]);
        }
        float phi = 0.0f;
        for (int k = 0; k < n_wave; ++k) {
            signal[k] = std::sin(phi);
            phi = std::fmod(phi + dphi[static_cast<size_t>(k + n_spsym)],
                            2.0f * static_cast<float>(pi));
        }
        const int n_ramp = n_spsym / 8;
        for (int i = 0; i < n_ramp; ++i) {
            const float env =
                (1.0f - std::cos(2.0f * static_cast<float>(pi) * i / (2 * n_ramp))) / 2.0f;
            signal[i] *= env;
            signal[n_wave - 1 - i] *= env;
        }
    };

    const int rate12 = 12000;
    const int slot12 = 15 * rate12;
    const int num_samples =
        static_cast<int>(0.5f + FT8_NN * FT8_SYMBOL_PERIOD * static_cast<float>(rate12));
    const int silence = (slot12 - num_samples) / 2;
    std::vector<float> audio12(static_cast<size_t>(slot12), 0.0f);
    synth_gfsk(tones, FT8_NN, 1000.0f, 2.0f, FT8_SYMBOL_PERIOD, rate12,
               audio12.data() + silence);
    std::vector<float> audio48(static_cast<size_t>(slot12) * 4U);
    for (int i = 0; i < slot12; ++i) {
        const float v = audio12[static_cast<size_t>(i)] * 0.8f;
        for (int k = 0; k < 4; ++k) {
            audio48[static_cast<size_t>(i * 4 + k)] = v;
        }
    }

    decode::Ft8Decoder ft8;
    ft8.process(audio48.data(), audio48.size(), 48000);
    check(ft8.slotsDecoded() == 1 && !ft8.messages().empty(),
          "FT8 slot decoded",
          "slots=" + std::to_string(ft8.slotsDecoded()) +
              " messages=" + std::to_string(ft8.messages().size()) +
              " status=" + ft8.status().status);
    if (!ft8.messages().empty()) {
        const auto& m = ft8.messages()[0];
        check(m.text == "CQ K1ABC FN42" && m.df > 900.0f && m.df < 1100.0f &&
                  std::isfinite(m.dt) && std::isfinite(m.db),
              "FT8 message text/frequency",
              m.text + " df=" + std::to_string(m.df) + " dt=" + std::to_string(m.dt) +
                  " db=" + std::to_string(m.db));
        check(m.type == "CQ" && m.from == "K1ABC" && m.grid == "FN42",
              "FT8 parsed message fields",
              m.type + " " + m.from + " " + m.grid);
    }
    check(ft8.text().find("CQ K1ABC FN42") != std::string::npos,
          "FT8 output text", ft8.text());
    const auto st = ft8.status();
    check(st.status.find("decoded 1") != std::string::npos &&
              st.status.find("slots=1") != std::string::npos,
          "FT8 status decoded", st.status);
}

void testDrmFacDecode()
{
    constexpr double two_pi = 2.0 * 3.14159265358979323846;
    auto from_phase = [&](double amp, int phase) {
        const double a = two_pi * static_cast<double>(phase % 1024) / 1024.0;
        return std::complex<double>(amp * std::cos(a), amp * std::sin(a));
    };
    auto pilot_at = [&](int s, int k, std::complex<double>* out) -> bool {
        static const int time_k[] = {14, 16, 18, 20, 24, 26, 32, 36, 42, 44,
                                     48, 49, 50, 54, 56, 62, 64, 66, 68};
        static const int time_phase[] = {304, 331, 108, 620, 192, 704, 44, 432, 588, 844,
                                         651, 651, 651, 460, 460, 944, 555, 940, 428};
        if (s == 0) {
            for (size_t i = 0; i < sizeof(time_k) / sizeof(time_k[0]); ++i) {
                if (time_k[i] == k) {
                    *out = from_phase(std::sqrt(2.0), time_phase[i]);
                    return true;
                }
            }
        }
        static const int freq_k[] = {16, 48, 64};
        static const int freq_phase[] = {331, 651, 555};
        for (size_t i = 0; i < 3; ++i) {
            if (freq_k[i] == k) {
                *out = from_phase(std::sqrt(2.0), freq_phase[i]);
                return true;
            }
        }
        const int n = s % 3;
        const int m = s / 3;
        const int base = 1 + 2 * n;
        if (m < 0 || m >= 5 || k < -103 || k > 103 || ((k - base) % 6) != 0) {
            return false;
        }
        const int p = (k - base) / 6;
        static const int w[3][5] = {
            {512, 0, 512, 0, 512}, {0, 512, 0, 512, 0}, {512, 0, 512, 0, 512}};
        static const int z[3][5] = {
            {0, 57, 164, 64, 12}, {168, 255, 161, 106, 118}, {25, 232, 132, 233, 38}};
        int phase = (4 * z[n][m] + p * w[n][m] + p * p * (1 + s) * 12) % 1024;
        if (phase < 0) phase += 1024;
        const double amp = (k == -103 || k == -101 || k == 101 || k == 103) ? 2.0
                                                                           : std::sqrt(2.0);
        *out = from_phase(amp, phase);
        return true;
    };
    auto next_prbs = [](uint16_t& prbs) {
        const int fb = static_cast<int>(((prbs >> 4) & 1u) ^ ((prbs >> 8) & 1u));
        prbs = static_cast<uint16_t>(((prbs << 1) & 0x1FFu) | fb);
        return fb;
    };
    auto crc8 = [](const std::vector<int>& bits) {
        unsigned crc = 0xFF;
        for (size_t i = 0; i < 64; ++i) {
            const unsigned top = ((crc >> 7) & 1u) ^ static_cast<unsigned>(bits[i]);
            crc = (crc << 1) & 0xFFu;
            if (top) crc ^= 0x1Du;
        }
        return static_cast<unsigned>((~crc) & 0xFFu);
    };
    auto crc16 = [](const std::vector<int>& bits) {
        unsigned crc = 0xFFFF;
        for (int bit : bits) {
            const unsigned top = ((crc >> 15) & 1u) ^ static_cast<unsigned>(bit);
            crc = (crc << 1) & 0xFFFFu;
            if (top) crc ^= 0x1021u;
        }
        return static_cast<unsigned>((~crc) & 0xFFFFu);
    };
    auto encode_mother_pair = [](int state, int a, int* b0, int* b1) {
        *b0 = a ^ ((state >> 1) & 1) ^ ((state >> 2) & 1) ^ ((state >> 4) & 1) ^
              ((state >> 5) & 1);
        *b1 = a ^ (state & 1) ^ ((state >> 1) & 1) ^ ((state >> 2) & 1) ^
              ((state >> 5) & 1);
    };
    auto make_fac_cells = [&](int identity, int sdc_mode) {
        std::vector<int> data;
        auto push_bits = [&](uint32_t value, int count) {
            for (int i = count - 1; i >= 0; --i) {
                data.push_back(static_cast<int>((value >> i) & 1u));
            }
        };
        push_bits(0, 1);
        push_bits(static_cast<uint32_t>(identity), 2);
        push_bits(0, 1);
        push_bits(3, 3);
        push_bits(1, 1);
        push_bits(3, 2);  // MSC mode: 16-QAM, no hierarchical
        push_bits(static_cast<uint32_t>(sdc_mode), 1);
        push_bits(4, 4);
        push_bits(0, 3);
        push_bits(0, 1);
        push_bits(0, 1);
        push_bits(0x123456u, 24);
        push_bits(1, 2);
        push_bits(0, 1);
        push_bits(5, 4);
        push_bits(0, 1);
        push_bits(10, 5);
        push_bits(0, 1);
        push_bits(0, 6);
        const unsigned crc = crc8(data);
        push_bits(crc, 8);
        uint16_t prbs = 0x1FF;
        std::vector<int> scrambled(72);
        for (int i = 0; i < 72; ++i) {
            scrambled[static_cast<size_t>(i)] = data[static_cast<size_t>(i)] ^ next_prbs(prbs);
        }
        std::vector<int> encoded;
        int state = 0;
        for (int i = 0; i < 78; ++i) {
            const int a = i < 72 ? scrambled[static_cast<size_t>(i)] : 0;
            int b0 = 0;
            int b1 = 0;
            encode_mother_pair(state, a, &b0, &b1);
            state = ((state << 1) & 0x3F) | a;
            encoded.push_back(b0);
            if (i % 3 != 1) {
                encoded.push_back(b1);
            }
        }
        std::vector<int> perm(130, 0);
        for (int i = 1; i < 130; ++i) {
            int v = (21 * perm[static_cast<size_t>(i - 1)] + 63) % 256;
            while (v >= 130) v = (21 * v + 63) % 256;
            perm[static_cast<size_t>(i)] = v;
        }
        std::vector<int> interleaved(130, 0);
        for (int i = 0; i < 130; ++i) {
            interleaved[static_cast<size_t>(i)] =
                encoded[static_cast<size_t>(perm[static_cast<size_t>(i)])];
        }
        std::vector<std::complex<float>> cells;
        const double a_qpsk = 1.0 / std::sqrt(2.0);
        for (int i = 0; i < 65; ++i) {
            const double re = interleaved[static_cast<size_t>(i * 2)] ? -a_qpsk : a_qpsk;
            const double im = interleaved[static_cast<size_t>(i * 2 + 1)] ? -a_qpsk : a_qpsk;
            cells.emplace_back(static_cast<float>(re), static_cast<float>(im));
        }
        return cells;
    };
    auto make_sdc_cells = [&](int protection_b) {
        std::vector<int> data_bits;
        auto push = [&](uint32_t value, int count) {
            for (int i = count - 1; i >= 0; --i) {
                data_bits.push_back(static_cast<int>((value >> i) & 1u));
            }
        };
        // Entity 0: multiplex description (length 9).
        push(9, 7);
        push(0, 1);
        push(0, 4);
        push(0, 2);   // protection A
        push(static_cast<uint32_t>(protection_b), 2);   // protection B
        push(0, 12);
        push(200, 12);
        push(0, 12);
        push(50, 12);
        push(0, 12);
        push(0, 12);
        // Entity 1: label "TEST FM" (length 8).
        push(8, 7);
        push(0, 1);
        push(1, 4);
        push(1, 2);   // short id
        push(0, 2);   // rfu
        const char* label = "TEST FM";
        for (int i = 0; i < 8; ++i) {
            push(i < 7 ? static_cast<uint32_t>(label[i]) : 0u, 8);
        }
        data_bits.resize(37 * 8, 0);
        std::vector<int> crc_bits = {0, 0, 0, 0, 0, 0, 1, 0}; // AFS index 2 in 8-bit field
        crc_bits.insert(crc_bits.end(), data_bits.begin(), data_bits.end());
        const unsigned crc = crc16(crc_bits);
        std::vector<int> block;
        block.push_back(0); // AFS = 2 (4 bits)
        block.push_back(0);
        block.push_back(1);
        block.push_back(0);
        block.insert(block.end(), data_bits.begin(), data_bits.end());
        for (int i = 15; i >= 0; --i) {
            block.push_back(static_cast<int>((crc >> i) & 1u));
        }
        check(block.size() == 316, "DRM SDC block length", std::to_string(block.size()));
        uint16_t prbs = 0x1FF;
        std::vector<int> scrambled(316);
        for (int i = 0; i < 316; ++i) {
            scrambled[static_cast<size_t>(i)] = block[static_cast<size_t>(i)] ^ next_prbs(prbs);
        }
        std::vector<int> encoded;
        int state = 0;
        for (int i = 0; i < 322; ++i) {
            const int a = i < 316 ? scrambled[static_cast<size_t>(i)] : 0;
            int b0 = 0;
            int b1 = 0;
            encode_mother_pair(state, a, &b0, &b1);
            state = ((state << 1) & 0x3F) | a;
            encoded.push_back(b0);
            encoded.push_back(b1);
        }
        check(encoded.size() == 644, "DRM SDC coded length", std::to_string(encoded.size()));
        int s = 1;
        while (s < 644) s <<= 1;
        const int q = s / 4 - 1;
        std::vector<int> perm(644, 0);
        for (int i = 1; i < 644; ++i) {
            int v = (21 * perm[static_cast<size_t>(i - 1)] + q) % s;
            while (v >= 644) v = (21 * v + q) % s;
            perm[static_cast<size_t>(i)] = v;
        }
        std::vector<int> interleaved(644, 0);
        for (int i = 0; i < 644; ++i) {
            interleaved[static_cast<size_t>(i)] =
                encoded[static_cast<size_t>(perm[static_cast<size_t>(i)])];
        }
        std::vector<std::complex<float>> cells;
        const double a_qpsk = 1.0 / std::sqrt(2.0);
        for (int i = 0; i < 322; ++i) {
            const double re = interleaved[static_cast<size_t>(i * 2)] ? -a_qpsk : a_qpsk;
            const double im = interleaved[static_cast<size_t>(i * 2 + 1)] ? -a_qpsk : a_qpsk;
            cells.emplace_back(static_cast<float>(re), static_cast<float>(im));
        }
        return cells;
    };
    auto make_sdc16_cells = [&](int protection_b, int protection_a = 0, int part_a = 0, const char* label_text = "DRM16") {
        std::vector<int> data_bits;
        auto push = [&](uint32_t value, int count) {
            for (int i = count - 1; i >= 0; --i) {
                data_bits.push_back(static_cast<int>((value >> i) & 1u));
            }
        };
        push(9, 7);
        push(0, 1);
        push(0, 4);
        push(static_cast<uint32_t>(protection_a), 2);
        push(static_cast<uint32_t>(protection_b), 2);
        if (part_a > 0) {
            push(static_cast<uint32_t>(part_a), 12); push(100, 12);
            push(0, 12); push(0, 12);
            push(0, 12); push(100, 12);
        } else {
            push(0, 12); push(200, 12);
            push(0, 12); push(50, 12);
            push(0, 12); push(0, 12);
        }
        push(6, 7);
        push(0, 1);
        push(1, 4);
        push(1, 2);
        push(0, 2);
        for (int i = 0; i < 6; ++i) {
            push(i < 5 ? static_cast<uint32_t>(label_text[i]) : 0u, 8);
        }
        data_bits.resize(76 * 8, 0);
        std::vector<int> crc_bits = {0, 0, 0, 0, 0, 1, 0, 1}; // AFS index 5
        crc_bits.insert(crc_bits.end(), data_bits.begin(), data_bits.end());
        const unsigned crc = crc16(crc_bits);
        std::vector<int> block = {0, 1, 0, 1}; // AFS = 5 (4 bits)
        block.insert(block.end(), data_bits.begin(), data_bits.end());
        for (int i = 15; i >= 0; --i) {
            block.push_back(static_cast<int>((crc >> i) & 1u));
        }
        block.resize(630, 0); // AFS4 + 76-byte data + CRC16 + 2 padding bits
        check(block.size() == 630, "DRM SDC 16QAM block length", std::to_string(block.size()));
        uint16_t prbs = 0x1FF;
        std::vector<int> scrambled(630);
        for (int i = 0; i < 630; ++i) {
            scrambled[static_cast<size_t>(i)] = block[static_cast<size_t>(i)] ^ next_prbs(prbs);
        }
        auto encode_level = [&](const std::vector<int>& x, bool one_third) {
            std::vector<int> out;
            int state = 0;
            const int data_bits_count = static_cast<int>(x.size());
            for (int i = 0; i < data_bits_count + 6; ++i) {
                const int a = i < data_bits_count ? x[static_cast<size_t>(i)] : 0;
                const int b0 = a ^ ((state >> 1) & 1) ^ ((state >> 2) & 1) ^
                               ((state >> 4) & 1) ^ ((state >> 5) & 1);
                const int b1 = a ^ (state & 1) ^ ((state >> 1) & 1) ^ ((state >> 2) & 1) ^
                               ((state >> 5) & 1);
                const int b2 = a ^ (state & 1) ^ ((state >> 3) & 1) ^ ((state >> 5) & 1);
                state = ((state << 1) & 0x3F) | a;
                if (i < data_bits_count) {
                    if (one_third) {
                        out.push_back(b0);
                        out.push_back(b1);
                        out.push_back(b2);
                    } else if (i % 2 == 0) {
                        out.push_back(b0);
                        out.push_back(b1);
                    } else {
                        out.push_back(b0);
                    }
                } else {
                    const int k = i - data_bits_count;
                    out.push_back(b0);
                    out.push_back(b1);
                    if (k == 0 || k == 3) out.push_back(b2);
                }
            }
            return out;
        };
        std::vector<int> x0(scrambled.begin(), scrambled.begin() + 210);
        std::vector<int> x1(scrambled.begin() + 210, scrambled.end());
        std::vector<int> enc0 = encode_level(x0, true);
        std::vector<int> enc1 = encode_level(x1, false);
        check(enc0.size() == 644 && enc1.size() == 644,
              "DRM SDC 16QAM coded lengths",
              std::to_string(enc0.size()) + "/" + std::to_string(enc1.size()));
        auto interleave = [](const std::vector<int>& enc, int t) {
            int s = 1;
            while (s < 644) s <<= 1;
            const int q = s / 4 - 1;
            std::vector<int> perm(644, 0);
            for (int i = 1; i < 644; ++i) {
                int v = (t * perm[static_cast<size_t>(i - 1)] + q) % s;
                while (v >= 644) v = (t * v + q) % s;
                perm[static_cast<size_t>(i)] = v;
            }
            std::vector<int> out(644, 0);
            for (int i = 0; i < 644; ++i) {
                out[static_cast<size_t>(i)] =
                    enc[static_cast<size_t>(perm[static_cast<size_t>(i)])];
            }
            return out;
        };
        const std::vector<int> y0 = interleave(enc0, 13);
        const std::vector<int> y1 = interleave(enc1, 21);
        std::vector<std::complex<float>> cells;
        const double a = 1.0 / std::sqrt(10.0);
        for (int m = 0; m < 322; ++m) {
            const int i0 = y0[static_cast<size_t>(m * 2)];
            const int i1 = y1[static_cast<size_t>(m * 2)];
            const int q0 = y0[static_cast<size_t>(m * 2 + 1)];
            const int q1 = y1[static_cast<size_t>(m * 2 + 1)];
            double re = 0.0;
            if (i0 == 1 && i1 == 1) re = -3.0 * a;
            else if (i0 == 0 && i1 == 1) re = -1.0 * a;
            else if (i0 == 1 && i1 == 0) re = 1.0 * a;
            else re = 3.0 * a;
            double im = 0.0;
            if (q0 == 0 && q1 == 0) im = 3.0 * a;
            else if (q0 == 1 && q1 == 0) im = 1.0 * a;
            else if (q0 == 0 && q1 == 1) im = -1.0 * a;
            else im = -3.0 * a;
            cells.emplace_back(static_cast<float>(re), static_cast<float>(im));
        }
        return cells;
    };
    static const int fac_lists[12][6] = {
        {13, 25, 43, 55, 67, 0}, {15, 27, 45, 57, 69, 0},
        {17, 29, 47, 59, 71, 0}, {19, 31, 49, 61, 73, 0},
        {9, 21, 33, 51, 63, 75}, {11, 23, 35, 53, 65, 77},
        {13, 25, 37, 55, 67, 79}, {15, 27, 39, 57, 69, 81},
        {17, 29, 41, 59, 71, 83}, {19, 31, 43, 61, 73, 0},
        {21, 33, 45, 63, 75, 0}, {23, 35, 47, 65, 77, 0},
    };
    static const int fac_counts[12] = {5, 5, 5, 5, 6, 6, 6, 6, 6, 5, 5, 5};
    const std::vector<std::complex<float>> sdc_cells = make_sdc_cells(0);
    check(sdc_cells.size() == 322, "DRM SDC cell count", std::to_string(sdc_cells.size()));
    const std::vector<std::complex<float>> sdc16_cells = make_sdc16_cells(0);
    check(sdc16_cells.size() == 322, "DRM SDC 16QAM cell count",
          std::to_string(sdc16_cells.size()));
    const std::vector<std::complex<float>> sdc16_l1_cells = make_sdc16_cells(1);
    const std::vector<std::complex<float>> sdc16_uep_cells =
        make_sdc16_cells(0, 1, 5, "UEP16");
    // Generate 15 transmission frames (5 super frames) at 48 kHz IQ.
    const size_t body = 1024;
    const size_t guard = 256;
    const size_t symbol = body + guard;
    const int frames = 15;
    std::vector<float> iq(static_cast<size_t>(frames) * 15 * symbol * 2);
    const float scale = 64.0f;
    auto msc_logical_bit = [](int frame, size_t i) {
        return ((i * 37 + 11 + static_cast<size_t>(frame) * 17) % 101) < 50 ? 1 : 0;
    };
    auto encode_msc_frame = [&](int frame_index, int protection_level) {
        const int data0 = protection_level == 0 ? 1554 : 2331;
        const int data1 = protection_level == 0 ? 3108 : 3495;
        const int total = data0 + data1;
        const int rate0 = protection_level == 0 ? 0 : 1; // 1/3 or 1/2
        const int rate1 = protection_level == 0 ? 2 : 3; // 2/3 or 3/4
        std::vector<int> bits(static_cast<size_t>(total));
        uint16_t msc_prbs = 0x1FF;
        for (int i = 0; i < total; ++i) {
            bits[static_cast<size_t>(i)] =
                msc_logical_bit(frame_index, static_cast<size_t>(i)) ^ next_prbs(msc_prbs);
        }
        std::vector<int> x0(bits.begin(), bits.begin() + data0);
        std::vector<int> x1(bits.begin() + data0, bits.end());
        auto encode_level = [&](const std::vector<int>& x, int rate_mode, int tail_rp) {
            std::vector<int> out;
            int state = 0;
            const int count = static_cast<int>(x.size());
            for (int i = 0; i < count + 6; ++i) {
                const int a = i < count ? x[static_cast<size_t>(i)] : 0;
                const int b0 = a ^ ((state >> 1) & 1) ^ ((state >> 2) & 1) ^
                               ((state >> 4) & 1) ^ ((state >> 5) & 1);
                const int b1 = a ^ (state & 1) ^ ((state >> 1) & 1) ^ ((state >> 2) & 1) ^
                               ((state >> 5) & 1);
                const int b2 = a ^ (state & 1) ^ ((state >> 3) & 1) ^ ((state >> 5) & 1);
                state = ((state << 1) & 0x3F) | a;
                if (i < count) {
                    if (rate_mode == 0) {
                        out.push_back(b0);
                        out.push_back(b1);
                        out.push_back(b2);
                    } else if (rate_mode == 1) {
                        out.push_back(b0);
                        out.push_back(b1);
                    } else if (rate_mode == 2) {
                        if (i % 2 == 0) {
                            out.push_back(b0);
                            out.push_back(b1);
                        } else {
                            out.push_back(b0);
                        }
                    } else {
                        if (i % 3 == 0) {
                            out.push_back(b0);
                            out.push_back(b1);
                        } else {
                            out.push_back(b0);
                        }
                    }
                } else {
                    const int k = i - count;
                    out.push_back(b0);
                    out.push_back(b1);
                    if ((tail_rp == 1 && k == 0) ||
                        (tail_rp == 2 && (k == 0 || k == 3))) {
                        out.push_back(b2);
                    }
                }
            }
            return out;
        };
        const std::vector<int> enc0 = encode_level(x0, rate0, 0);
        const std::vector<int> enc1 = encode_level(x1, rate1, protection_level == 0 ? 0 : 2);
        auto interleave = [](const std::vector<int>& enc, int t) {
            int s = 1;
            while (s < 4674) s <<= 1;
            const int q = s / 4 - 1;
            std::vector<int> perm(4674, 0);
            for (int i = 1; i < 4674; ++i) {
                int v = (t * perm[static_cast<size_t>(i - 1)] + q) % s;
                while (v >= 4674) v = (t * v + q) % s;
                perm[static_cast<size_t>(i)] = v;
            }
            std::vector<int> out(4674, 0);
            for (int i = 0; i < 4674; ++i) {
                out[static_cast<size_t>(i)] =
                    enc[static_cast<size_t>(perm[static_cast<size_t>(i)])];
            }
            return out;
        };
        const std::vector<int> y0 = interleave(enc0, 13);
        const std::vector<int> y1 = interleave(enc1, 21);
        std::vector<std::complex<float>> cells;
        const double a = 1.0 / std::sqrt(10.0);
        for (int m = 0; m < 2337; ++m) {
            const int i0 = y0[static_cast<size_t>(m * 2)];
            const int i1 = y1[static_cast<size_t>(m * 2)];
            const int q0 = y0[static_cast<size_t>(m * 2 + 1)];
            const int q1 = y1[static_cast<size_t>(m * 2 + 1)];
            const double re = (i0 == 1 && i1 == 1) ? -3.0 * a :
                              (i0 == 0 && i1 == 1) ? -1.0 * a :
                              (i0 == 1 && i1 == 0) ? 1.0 * a : 3.0 * a;
            const double im = (q0 == 0 && q1 == 0) ? 3.0 * a :
                              (q0 == 1 && q1 == 0) ? 1.0 * a :
                              (q0 == 0 && q1 == 1) ? -1.0 * a : -3.0 * a;
            cells.emplace_back(static_cast<float>(re), static_cast<float>(im));
        }
        return cells;
    };
    std::vector<int> perm_cell(2337, 0);
    {
        const int s = 4096;
        const int q = s / 4 - 1;
        for (int i = 1; i < 2337; ++i) {
            int v = (5 * perm_cell[static_cast<size_t>(i - 1)] + q) % s;
            while (v >= 2337) v = (5 * v + q) % s;
            perm_cell[static_cast<size_t>(i)] = v;
        }
    }
    auto build_msc_superframe = [&](int protection_level) {
        std::vector<std::complex<float>> seq;
        seq.reserve(7013);
        for (int f = 0; f < 3; ++f) {
            const auto encoded = encode_msc_frame(f, protection_level);
            for (int i = 0; i < 2337; ++i) {
                seq.push_back(encoded[static_cast<size_t>(perm_cell[static_cast<size_t>(i)])]);
            }
        }
        seq.emplace_back(0.0f, 0.0f);
        seq.emplace_back(0.0f, 0.0f);
        return seq;
    };
    const auto superframe_msc_seq = build_msc_superframe(0);
    const auto superframe_msc_seq_l1 = build_msc_superframe(1);
    auto encode_msc_uep_frame = [&](int frame_index) {
        const int N1 = 16, N2 = 2321;
        const int dataA0 = 16, dataA1 = 24, body = 2 * N2 - 12;
        const int dataB0 = body / 3, dataB1 = 2 * (body / 3);
        const int total = dataA0 + dataA1 + dataB0 + dataB1;
        std::vector<int> bits(static_cast<size_t>(total));
        uint16_t prbs = 0x1FF;
        for (int i = 0; i < total; ++i)
            bits[static_cast<size_t>(i)] =
                msc_logical_bit(frame_index, static_cast<size_t>(i)) ^ next_prbs(prbs);
        std::vector<int> x0a(bits.begin(), bits.begin() + dataA0);
        std::vector<int> x1a(bits.begin() + dataA0, bits.begin() + dataA0 + dataA1);
        std::vector<int> x0b(bits.begin() + dataA0 + dataA1,
                             bits.begin() + dataA0 + dataA1 + dataB0);
        std::vector<int> x1b(bits.begin() + dataA0 + dataA1 + dataB0, bits.end());
        auto encode = [](const std::vector<int>& x, int rate, int tail_rp) {
            std::vector<int> out;
            int st = 0;
            const int count = static_cast<int>(x.size());
            const int steps = count + (tail_rp >= 0 ? 6 : 0);
            for (int i = 0; i < steps; ++i) {
                const int a = i < count ? x[static_cast<size_t>(i)] : 0;
                const int b0 = a ^ ((st >> 1) & 1) ^ ((st >> 2) & 1) ^ ((st >> 4) & 1) ^ ((st >> 5) & 1);
                const int b1 = a ^ (st & 1) ^ ((st >> 1) & 1) ^ ((st >> 2) & 1) ^ ((st >> 5) & 1);
                const int b2 = a ^ (st & 1) ^ ((st >> 3) & 1) ^ ((st >> 5) & 1);
                st = ((st << 1) & 0x3F) | a;
                if (i < count) {
                    if (rate == 0) { out.push_back(b0); out.push_back(b1); out.push_back(b2); }
                    else if (rate == 1) { out.push_back(b0); out.push_back(b1); }
                    else if (rate == 2) { out.push_back(b0); if (i % 2 == 0) out.push_back(b1); }
                    else { out.push_back(b0); if (i % 3 == 0) out.push_back(b1); }
                } else {
                    const int k = i - count;
                    out.push_back(b0); out.push_back(b1);
                    if ((tail_rp == 1 && k == 0) || (tail_rp == 2 && (k == 0 || k == 3)))
                        out.push_back(b2);
                }
            }
            return out;
        };
        auto interleave = [](const std::vector<int>& enc, int xin, int t) {
            int sv = 1; while (sv < xin) sv <<= 1;
            const int q = sv / 4 - 1;
            std::vector<int> perm(static_cast<size_t>(xin), 0);
            for (int i = 1; i < xin; ++i) {
                int v = (t * perm[static_cast<size_t>(i - 1)] + q) % sv;
                while (v >= xin) v = (t * v + q) % sv;
                perm[static_cast<size_t>(i)] = v;
            }
            std::vector<int> out(static_cast<size_t>(xin), 0);
            for (int i = 0; i < xin; ++i)
                out[static_cast<size_t>(i)] = enc[static_cast<size_t>(perm[static_cast<size_t>(i)])];
            return out;
        };
        auto concat = [](const std::vector<int>& a, const std::vector<int>& b) {
            std::vector<int> out = a;
            out.insert(out.end(), b.begin(), b.end());
            return out;
        };
        const std::vector<int> e0a = encode(x0a, 1, -1);
        const std::vector<int> e0b = encode(x0b, 0, 1);
        const std::vector<int> e1a = encode(x1a, 3, -1);
        const std::vector<int> e1b = encode(x1b, 2, 1);
        const std::vector<int> y0 = concat(interleave(e0a, 2 * N1, 13),
                                           interleave(e0b, 2 * N2, 13));
        const std::vector<int> y1 = concat(interleave(e1a, 2 * N1, 21),
                                           interleave(e1b, 2 * N2, 21));
        std::vector<std::complex<float>> cells;
        const double a = 1.0 / std::sqrt(10.0);
        for (int m = 0; m < 2337; ++m) {
            const int i0 = y0[static_cast<size_t>(m * 2)], i1 = y1[static_cast<size_t>(m * 2)];
            const int q0 = y0[static_cast<size_t>(m * 2 + 1)], q1 = y1[static_cast<size_t>(m * 2 + 1)];
            const double re = (i0 == 1 && i1 == 1) ? -3*a : (i0 == 0 && i1 == 1) ? -a :
                              (i0 == 1 && i1 == 0) ? a : 3*a;
            const double im = (q0 == 0 && q1 == 0) ? 3*a : (q0 == 1 && q1 == 0) ? a :
                              (q0 == 0 && q1 == 1) ? -a : -3*a;
            cells.emplace_back(static_cast<float>(re), static_cast<float>(im));
        }
        return cells;
    };
    std::vector<std::complex<float>> superframe_msc_seq_uep;
    superframe_msc_seq_uep.reserve(7013);
    for (int f = 0; f < 3; ++f) {
        const auto enc = encode_msc_uep_frame(f);
        for (int i = 0; i < 2337; ++i)
            superframe_msc_seq_uep.push_back(enc[static_cast<size_t>(perm_cell[static_cast<size_t>(i)])]);
    }
    superframe_msc_seq_uep.emplace_back(0.0f, 0.0f);
    superframe_msc_seq_uep.emplace_back(0.0f, 0.0f);
    check(superframe_msc_seq.size() == 7013 && superframe_msc_seq_l1.size() == 7013 &&
              superframe_msc_seq_uep.size() == 7013,
          "DRM MSC transmit sequence length", std::to_string(superframe_msc_seq.size()));
    size_t msc_tx_index = 0;
    for (int f = 0; f < frames; ++f) {
        const int identity = f % 3 == 0 ? 0 : (f % 3 == 1 ? 1 : 2);
        if (identity == 0) msc_tx_index = 0;
        const int sf = f / 3;
        const bool mode16 = (sf >= 2);
        const bool level1 = (sf == 3);
        const bool uep16 = (sf == 4);
        const std::vector<std::complex<float>> fac_cells =
            make_fac_cells(identity, mode16 ? 0 : 1);
        const auto& sdc_cells_frame = uep16 ? sdc16_uep_cells :
            (level1 ? sdc16_l1_cells : (mode16 ? sdc16_cells : sdc_cells));
        const auto& msc_seq = uep16 ? superframe_msc_seq_uep :
            (level1 ? superframe_msc_seq_l1 : superframe_msc_seq);
        const bool has_sdc = (identity == 0);
        size_t fac_index = 0;
        for (int s = 0; s < 15; ++s) {
            std::vector<std::complex<float>> bins(1024, {0.0f, 0.0f});
            for (int k = -103; k <= 103; ++k) {
                std::complex<double> p;
                if (pilot_at(s, k, &p)) {
                    const size_t idx = static_cast<size_t>((k + 1024) % 1024);
                    bins[idx] = std::complex<float>(static_cast<float>(p.real()) * scale,
                                                    static_cast<float>(p.imag()) * scale);
                }
            }
            if (has_sdc && (s == 0 || s == 1)) {
                // SDC cells in order of increasing carrier index over symbols 0,1.
                size_t base = 0;
                if (s == 1) {
                    for (int k = -103; k <= 103; ++k) {
                        std::complex<double> dummy;
                        if (k != 0 && !pilot_at(0, k, &dummy)) ++base;
                    }
                }
                size_t idx = base;
                for (int k = -103; k <= 103; ++k) {
                    std::complex<double> dummy;
                    if (k == 0 || pilot_at(s, k, &dummy)) continue;
                    if (idx < sdc_cells_frame.size()) {
                        bins[static_cast<size_t>((k + 1024) % 1024)] =
                            sdc_cells_frame[idx] * scale;
                    }
                    ++idx;
                }
            } else {
                for (int k = -103; k <= 103; ++k) {
                    std::complex<double> dummy;
                    if (k == 0 || pilot_at(s, k, &dummy)) continue;
                    bool is_fac = false;
                    if (s >= 2 && s <= 13) {
                        for (int i = 0; i < fac_counts[s - 2]; ++i) {
                            if (fac_lists[s - 2][i] == k) {
                                is_fac = true;
                                break;
                            }
                        }
                    }
                    if (is_fac) continue;
                    bins[static_cast<size_t>((k + 1024) % 1024)] =
                        msc_seq[msc_tx_index] * scale;
                    ++msc_tx_index;
                }
            }
            if (s >= 2 && s <= 13) {
                for (int i = 0; i < fac_counts[s - 2]; ++i) {
                    const int k = fac_lists[s - 2][i];
                    bins[static_cast<size_t>((k + 1024) % 1024)] =
                        fac_cells[fac_index++] * scale;
                }
            }
            dsp::fft(bins, true);
            const size_t base = (static_cast<size_t>(f) * 15 + static_cast<size_t>(s)) * symbol;
            for (size_t n = 0; n < guard; ++n) {
                const auto& v = bins[body - guard + n];
                iq[(base + n) * 2] = v.real();
                iq[(base + n) * 2 + 1] = v.imag();
            }
            for (size_t n = 0; n < body; ++n) {
                const auto& v = bins[n];
                iq[(base + guard + n) * 2] = v.real();
                iq[(base + guard + n) * 2 + 1] = v.imag();
            }
        }
        check(fac_index == 65, "DRM FAC cell count", std::to_string(fac_index));
        if (f % 3 == 2) {
            check(msc_tx_index == 7013, "DRM MSC cells per super frame",
                  std::to_string(msc_tx_index));
        }
    }
    decode::DrmDecoder drm;
    drm.setSourceMode(decode::DrmSourceMode::IqStereo);
    const size_t first_frames = 6 * 15 * symbol;
    drm.processStereo(iq.data(), first_frames, 48000);
    const auto& fac = drm.facInfo();
    check(drm.ofdmLocked() && drm.facValid() && fac.frames_decoded >= 1 &&
              fac.crc_errors == 0 && fac.base_layer && fac.spectrum_occupancy == 3 &&
              fac.short_interleaving && fac.service_id == 0x123456u && fac.short_id == 1 &&
              fac.language == 5 && !fac.audio_data && fac.service_descriptor == 10 &&
              drm.status().status.find("FAC ok") != std::string::npos,
          "DRM FAC decode (Mode B frame sync + pilots + Viterbi + CRC)",
          "locked=" + std::to_string(drm.ofdmLocked()) +
              " valid=" + std::to_string(fac.valid) +
              " frames=" + std::to_string(fac.frames_decoded) +
              " crc_err=" + std::to_string(fac.crc_errors) +
              " occ=" + std::to_string(fac.spectrum_occupancy) +
              " sid=0x" + std::to_string(fac.service_id) +
              " lang=" + std::to_string(fac.language) +
              " status=" + drm.status().status);
    const auto& sdc = drm.sdcInfo();
    bool has_test_fm = false;
    for (const auto& label : sdc.labels) {
        if (label == "TEST FM") has_test_fm = true;
    }
    check(drm.sdcValid() && sdc.afs_index == 2 && sdc.blocks_decoded >= 1 &&
              sdc.crc_errors == 0 && sdc.data.size() == 37 && sdc.entities.size() >= 2 &&
              sdc.entities[0].type == 0 && sdc.entities[0].length == 9 &&
              sdc.entities[1].type == 1 && sdc.entities[1].length == 8 && has_test_fm &&
              drm.status().status.find("SDC ok") != std::string::npos,
          "DRM SDC decode (4-QAM rate 1/2 + CRC16 + entities + label)",
          "valid=" + std::to_string(sdc.valid) +
              " afs=" + std::to_string(sdc.afs_index) +
              " blocks=" + std::to_string(sdc.blocks_decoded) +
              " crc_err=" + std::to_string(sdc.crc_errors) +
              " entities=" + std::to_string(sdc.entities.size()) +
              " labels=" + std::to_string(sdc.labels.size()) +
              " status=" + drm.status().status);
    const auto& msc = drm.mscInfo();
    bool msc_ok = msc.valid && msc.superframes_decoded >= 1 && msc.frames.size() == 3 &&
                  msc.cells_per_frame == 2337 && msc.logical_bits.size() == 3 &&
                  msc.logical_frames_decoded >= 3;
    if (msc_ok) {
        for (int f = 0; f < 3 && msc_ok; ++f) {
            if (msc.logical_bits[static_cast<size_t>(f)].size() != 4662) {
                msc_ok = false;
                break;
            }
            for (size_t i = 0; i < 4662; ++i) {
                if (msc.logical_bits[static_cast<size_t>(f)][i] != msc_logical_bit(f, i)) {
                    msc_ok = false;
                    break;
                }
            }
        }
    }
    check(msc_ok && drm.status().status.find("MSC ok") != std::string::npos,
          "DRM MSC 16-QAM EEP logical frame decode (demap + Viterbi + descramble)",
          "valid=" + std::to_string(msc.valid) +
              " frames=" + std::to_string(msc.frames.size()) +
              " logical=" + std::to_string(msc.logical_bits.size()) +
              " logical_decoded=" + std::to_string(msc.logical_frames_decoded) +
              " status=" + drm.status().status);
    // Third super frame carries 16-QAM SDC mode 0 (76-byte data field).
    const size_t second_frames = 3 * 15 * symbol;
    drm.processStereo(iq.data() + first_frames * 2, second_frames, 48000);
    const auto& sdc2 = drm.sdcInfo();
    bool has_drm16 = false;
    for (const auto& label2 : sdc2.labels) {
        if (label2 == "DRM16") has_drm16 = true;
    }
    check(drm.sdcValid() && sdc2.data.size() == 76 && sdc2.blocks_decoded >= 2 &&
              sdc2.crc_errors == 0 && sdc2.afs_index == 5 && has_drm16 &&
              sdc2.entities.size() >= 2 && sdc2.entities[0].type == 0 &&
              sdc2.entities[1].type == 1 && sdc2.entities[1].length == 6 &&
              drm.mscInfo().superframes_decoded >= 2 &&
              drm.mscInfo().logical_frames_decoded >= 3,
          "DRM SDC 16-QAM mode 0 decode (2-level rate 1/3 + 2/3 + CRC16)",
          "valid=" + std::to_string(sdc2.valid) +
              " data=" + std::to_string(sdc2.data.size()) +
              " blocks=" + std::to_string(sdc2.blocks_decoded) +
              " crc_err=" + std::to_string(sdc2.crc_errors) +
              " afs=" + std::to_string(sdc2.afs_index) +
              " labels=" + std::to_string(sdc2.labels.size()) +
              " status=" + drm.status().status);
    // Fourth super frame: 16-QAM EEP protection level 1 MSC (R0=1/2, R1=3/4).
    drm.processStereo(iq.data() + 9 * 15 * symbol * 2, 3 * 15 * symbol, 48000);
    {
        std::vector<float> flush(15 * symbol * 2, 0.0f);
        drm.processStereo(flush.data(), 15 * symbol, 48000);
    }
    const auto& sdc3 = drm.sdcInfo();
    const auto& msc3 = drm.mscInfo();
    bool msc3_ok = drm.sdcValid() && sdc3.protection_b == 1 && sdc3.part_a_bytes == 0 &&
                   msc3.valid && msc3.protection_level == 1 &&
                   msc3.logical_bits.size() == 3;
    if (msc3_ok) {
        for (int f = 0; f < 3 && msc3_ok; ++f) {
            if (msc3.logical_bits[static_cast<size_t>(f)].size() != 5826) {
                msc3_ok = false;
                break;
            }
            for (size_t i = 0; i < 5826; ++i) {
                if (msc3.logical_bits[static_cast<size_t>(f)][i] != msc_logical_bit(f, i)) {
                    msc3_ok = false;
                    break;
                }
            }
        }
    }
    check(msc3_ok,
          "DRM MSC 16-QAM EEP level 1 decode (1/2 + 3/4, rp=2 tails)",
          "sdc_b=" + std::to_string(sdc3.protection_b) +
              " msc_level=" + std::to_string(msc3.protection_level) +
              " logical=" + std::to_string(msc3.logical_bits.size()));
    // Fifth super frame: 16-QAM UEP part A/B (protA=1, protB=0, partA=5 bytes).
    drm.processStereo(iq.data() + 12 * 15 * symbol * 2, 3 * 15 * symbol, 48000);
    {
        std::vector<float> flush(15 * symbol * 2, 0.0f);
        drm.processStereo(flush.data(), 15 * symbol, 48000);
    }
    const auto& sdc4 = drm.sdcInfo();
    const auto& msc4 = drm.mscInfo();
    bool msc4_ok = drm.sdcValid() && sdc4.protection_a == 1 && sdc4.protection_b == 0 &&
                   sdc4.part_a_bytes == 5 && msc4.valid && msc4.uep &&
                   msc4.protection_a == 1 && msc4.logical_bits.size() == 3;
    if (msc4_ok) {
        for (int f = 0; f < 3 && msc4_ok; ++f) {
            if (msc4.logical_bits[static_cast<size_t>(f)].size() != 4669) {
                msc4_ok = false;
                break;
            }
            int errs = 0; size_t first = 0;
            for (size_t i = 0; i < 4669; ++i) {
                if (msc4.logical_bits[static_cast<size_t>(f)][i] != msc_logical_bit(f, i)) {
                    if (!errs) first = i;
                    ++errs;
                }
            }
            (void)first;
            // Equalization interpolation across pilots allows a few isolated
            // hard-decision errors; a structural mismatch would corrupt most bits.
            if (errs > 16) msc4_ok = false;
        }
    }
    check(msc4_ok,
          "DRM MSC 16-QAM UEP decode (part A rate 1/2+3/4, part B 1/3+2/3)",
          "protA=" + std::to_string(sdc4.protection_a) +
              " protB=" + std::to_string(sdc4.protection_b) +
              " partA=" + std::to_string(sdc4.part_a_bytes) +
              " uep=" + std::to_string(msc4.uep) +
              " logical=" + std::to_string(msc4.logical_bits.size()));
}

void testDrmStereoFrontEnd()
{
    const double sr = 48000.0;
    const double two_pi = 2.0 * 3.14159265358979323846;
    const size_t frames = 8192;
    const double offsets[] = {-3600.0, -2400.0, -1200.0, 0.0, 1200.0, 2400.0, 3600.0};

    // Complex baseband IQ stereo (L=I, R=Q), 10 kHz OFDM-like multi-tone.
    std::vector<float> iq(frames * 2);
    for (size_t n = 0; n < frames; ++n) {
        double i = 0.0;
        double q = 0.0;
        for (double off : offsets) {
            const double phase = two_pi * off * static_cast<double>(n) / sr;
            i += 0.1 * std::cos(phase);
            q += 0.1 * std::sin(phase);
        }
        iq[n * 2] = static_cast<float>(i);
        iq[n * 2 + 1] = static_cast<float>(q);
    }
    decode::DrmDecoder drm_iq;
    drm_iq.setSourceMode(decode::DrmSourceMode::Auto);
    drm_iq.processStereo(iq.data(), frames, 48000);
    check(drm_iq.detectedSourceMode() == decode::DrmSourceMode::IqStereo &&
              drm_iq.iqSamples() == frames,
          "DRM stereo auto-detects IQ L=I/R=Q",
          "mode=" + std::to_string(static_cast<int>(drm_iq.detectedSourceMode())) +
              " iq=" + std::to_string(drm_iq.iqSamples()));
    check(drm_iq.inbandDb() > -20.0 && drm_iq.estimatedSnrDb() > 20.0 &&
              drm_iq.status().status.find("10 kHz OFDM detected") != std::string::npos &&
              drm_iq.status().status.find("IQ stereo") != std::string::npos,
          "DRM IQ in-band/SNR analysis",
          "inband=" + std::to_string(drm_iq.inbandDb()) +
              " noise=" + std::to_string(drm_iq.noiseDb()) +
              " snr=" + std::to_string(drm_iq.estimatedSnrDb()) +
              " status=" + drm_iq.status().status);

    // 12 kHz low-IF real signal (L=R=IF).
    std::vector<float> lowif(frames * 2);
    for (size_t n = 0; n < frames; ++n) {
        double x = 0.0;
        for (double off : offsets) {
            x += 0.1 * std::cos(two_pi * (12000.0 + off) * static_cast<double>(n) / sr);
        }
        lowif[n * 2] = static_cast<float>(x);
        lowif[n * 2 + 1] = static_cast<float>(x);
    }
    decode::DrmDecoder drm_if;
    drm_if.setSourceMode(decode::DrmSourceMode::Auto);
    drm_if.processStereo(lowif.data(), frames, 48000);
    check(drm_if.detectedSourceMode() == decode::DrmSourceMode::LowIf12 &&
              drm_if.iqSamples() == frames &&
              drm_if.estimatedSnrDb() > 20.0 &&
              drm_if.status().status.find("low-IF 12 kHz real") != std::string::npos &&
              drm_if.status().status.find("10 kHz OFDM detected") != std::string::npos,
          "DRM low-IF 12 kHz downconvert + analysis",
          "mode=" + std::to_string(static_cast<int>(drm_if.detectedSourceMode())) +
              " snr=" + std::to_string(drm_if.estimatedSnrDb()) +
              " status=" + drm_if.status().status);
    check(std::fabs(drm_if.peakOffsetHz()) <= 4000.0,
          "DRM low-IF peak within 10 kHz band",
          std::to_string(drm_if.peakOffsetHz()));

    decode::DecoderEngine engine;
    engine.selectMode(decode::DecoderMode::DRM);
    engine.processStereo(iq.data(), frames, 48000);
    const auto engine_status = engine.status();
    check(engine_status.mode == decode::DecoderMode::DRM &&
              engine_status.status.find("DRM30 IQ stereo") != std::string::npos &&
              engine_status.snr_db > 20.0,
          "DecoderEngine processStereo routes DRM IQ",
          engine_status.status);

    // Mode B OFDM frame front-end: 12 kHz complex baseband (4x at 48 kHz),
    // Tu=256, Tg=64, symbols with cyclic prefix and QPSK data carriers.
    {
        const double carrier_spacing = 12000.0 / 256.0;
        const size_t body = 256 * 4;
        const size_t guard = 64 * 4;
        const size_t symbol = body + guard;
        const size_t symbols = 12;
        std::vector<float> ofdm_iq(symbols * symbol * 2);
        std::vector<int> bins;
        for (int k = -80; k <= 80; ++k) {
            if (k != 0) bins.push_back(k);
        }
        uint32_t lcg = 0x12345678u;
        auto next_phase = [&]() {
            lcg = lcg * 1664525u + 1013904223u;
            const uint32_t q = (lcg >> 30) & 3u;
            return 0.25 * 3.14159265358979323846 * static_cast<double>(q) * 2.0;
        };
        std::vector<std::complex<double>> amps;
        amps.reserve(bins.size());
        for (size_t i = 0; i < bins.size(); ++i) {
            const double ph = next_phase();
            amps.emplace_back(std::cos(ph), std::sin(ph));
        }
        std::vector<std::complex<double>> body_samples(body);
        for (size_t n = 0; n < body; ++n) {
            std::complex<double> v(0.0, 0.0);
            const double t = static_cast<double>(n) / 48000.0;
            for (size_t i = 0; i < bins.size(); ++i) {
                const double ang = 2.0 * 3.14159265358979323846 *
                                   static_cast<double>(bins[i]) * carrier_spacing * t;
                v += amps[i] * std::complex<double>(std::cos(ang), std::sin(ang));
            }
            body_samples[n] = v / std::sqrt(static_cast<double>(bins.size()));
        }
        for (size_t s = 0; s < symbols; ++s) {
            // New QPSK per symbol so the cyclic prefix is the only periodic
            // structure the synchronizer can exploit.
            for (auto& amp : amps) {
                const double ph = next_phase();
                amp = std::complex<double>(std::cos(ph), std::sin(ph));
            }
            for (size_t n = 0; n < body; ++n) {
                std::complex<double> v(0.0, 0.0);
                const double t = static_cast<double>(n) / 48000.0;
                for (size_t i = 0; i < bins.size(); ++i) {
                    const double ang = 2.0 * 3.14159265358979323846 *
                                       static_cast<double>(bins[i]) * carrier_spacing * t;
                    v += amps[i] * std::complex<double>(std::cos(ang), std::sin(ang));
                }
                body_samples[n] = v / std::sqrt(static_cast<double>(bins.size()));
            }
            const size_t base = s * symbol;
            for (size_t n = 0; n < guard; ++n) {
                const auto& v = body_samples[body - guard + n];
                ofdm_iq[(base + n) * 2] = static_cast<float>(v.real());
                ofdm_iq[(base + n) * 2 + 1] = static_cast<float>(v.imag());
            }
            for (size_t n = 0; n < body; ++n) {
                const auto& v = body_samples[n];
                ofdm_iq[(base + guard + n) * 2] = static_cast<float>(v.real());
                ofdm_iq[(base + guard + n) * 2 + 1] = static_cast<float>(v.imag());
            }
        }
        decode::DrmDecoder drm_ofdm;
        drm_ofdm.setSourceMode(decode::DrmSourceMode::IqStereo);
        drm_ofdm.processStereo(ofdm_iq.data(), symbols * symbol, 48000);
        check(drm_ofdm.ofdmLocked() && drm_ofdm.ofdmSymbols() >= 6 &&
                  drm_ofdm.ofdmSnrDb() > 15.0 && drm_ofdm.ofdmCarriers() > 100 &&
                  drm_ofdm.status().status.find("OFDM sync Mode B") != std::string::npos &&
                  drm_ofdm.status().status.find("10 kHz OFDM detected") != std::string::npos,
              "DRM Mode B OFDM synchronization + demod",
              "locked=" + std::to_string(drm_ofdm.ofdmLocked()) +
                  " symbols=" + std::to_string(drm_ofdm.ofdmSymbols()) +
                  " snr=" + std::to_string(drm_ofdm.ofdmSnrDb()) +
                  " carriers=" + std::to_string(drm_ofdm.ofdmCarriers()) +
                  " status=" + drm_ofdm.status().status);
        drm_ofdm.reset();
        check(!drm_ofdm.ofdmLocked() && drm_ofdm.ofdmSymbols() == 0,
              "DRM OFDM state resets");
    }

    // Default processStereo mixes to mono for existing mono decoders.
    decode::CwDecoder cw;
    cw.setToneHz(700.0);
    cw.setWpm(20.0);
    std::vector<float> mono;
    auto add = [&](double seconds, bool tone) {
        const size_t count = static_cast<size_t>(seconds * sr);
        const size_t start = mono.size();
        mono.resize(start + count);
        for (size_t i = 0; i < count; ++i) {
            const double t = static_cast<double>(i) / sr;
            mono[start + i] = tone ? static_cast<float>(0.7 * std::sin(two_pi * 700.0 * t))
                                   : 0.0f;
        }
    };
    add(0.1, false);
    add(0.06, true); // dot = E
    add(0.4, false);
    std::vector<float> stereo_mono(mono.size() * 2);
    for (size_t i = 0; i < mono.size(); ++i) {
        stereo_mono[i * 2] = mono[i];
        stereo_mono[i * 2 + 1] = mono[i];
    }
    cw.processStereo(stereo_mono.data(), mono.size(), 48000);
    check(cw.text().find('E') != std::string::npos,
          "Decoder default processStereo mixes to mono", cw.text());
}

void testDecoderEngineConfig()
{
    decode::DecoderEngine decoders;
    decoders.configureCw(800.0, 25.0);
    decoders.selectMode(decode::DecoderMode::CW);
    auto st = decoders.status();
    check(std::fabs(st.tone_hz - 800.0) < 0.1 && std::fabs(st.wpm - 25.0) < 0.1,
          "DecoderEngine configureCw", st.status);

    decoders.configureRtty(2000.0, 2200.0, 50.0, true);
    decoders.selectMode(decode::DecoderMode::RTTY);
    st = decoders.status();
    check(std::fabs(st.tone_hz - 2100.0) < 0.1 && std::fabs(st.shift_hz - 200.0) < 0.1 &&
              std::fabs(st.baud - 50.0) < 0.01,
          "DecoderEngine configureRtty", st.status);

    decoders.configurePsk31(1200.0, false, false, true);
    decoders.selectMode(decode::DecoderMode::PSK31);
    st = decoders.status();
    check(std::fabs(st.tone_hz - 1200.0) < 0.1 && std::fabs(st.baud - 31.25) < 0.01,
          "DecoderEngine configurePsk31", st.status);

    decoders.configureNavtex(1600.0, 1800.0, false, true);
    decoders.selectMode(decode::DecoderMode::NAVTEX);
    st = decoders.status();
    check(std::fabs(st.tone_hz - 1700.0) < 0.1 && std::fabs(st.shift_hz - 200.0) < 0.1,
          "DecoderEngine configureNavtex", st.status);

    decoders.selectMode(decode::DecoderMode::WEFAX);
    decoders.configureWefaxLpm(240);
    std::vector<float> wefax_probe;
    for (int i = 0; i < 48000; ++i) {
        const double t = static_cast<double>(i) / 48000.0;
        const double freq = i < 16000 ? 300.0 : 1500.0;
        wefax_probe.push_back(
            static_cast<float>(0.7 * std::sin(2.0 * 3.141592653589793 * freq * t)));
    }
    decoders.process(wefax_probe.data(), wefax_probe.size(), 48000);
    st = decoders.status();
    check(st.status.find("240 LPM") != std::string::npos,
          "DecoderEngine configureWefaxLpm", st.status);

    decoders.selectMode(decode::DecoderMode::SSTV);
    decode::SstvImage sstv_out;
    decode::WefaxImage wefax_out;
    check(decoders.sstvImage().width == 0 && !decoders.takeCompletedSstvImage(&sstv_out) &&
              decoders.wefaxImage().lines == 0 &&
              !decoders.takeCompletedWefaxImage(&wefax_out),
          "DecoderEngine image accessors empty before reception");
}

void testModeContext()
{
    using namespace engine;
    const auto usb_bw = protocol::bandwidthOptionsForDemod(protocol::Demod::USB);
    const auto cw_bw = protocol::bandwidthOptionsForDemod(protocol::Demod::CW);
    const auto rtty_bw = protocol::bandwidthOptionsForDemod(protocol::Demod::RTTY);
    const auto psk_bw = protocol::bandwidthOptionsForDemod(protocol::Demod::PSK);
    const auto lsb_bw = protocol::bandwidthOptionsForDemod(protocol::Demod::LSB);
    const auto sam_bw = protocol::bandwidthOptionsForDemod(protocol::Demod::SAM);
    check(usb_bw.size() == 7 && usb_bw[1].value == 500 &&
              cw_bw.size() == 7 && rtty_bw.size() == 7 && psk_bw.size() == 7 &&
              lsb_bw.size() == 7 && sam_bw.size() == 5 &&
              protocol::bandwidthOptionsForDemod(protocol::Demod::WFM).size() > 5 &&
              protocol::bandwidthOptionsForDemod(protocol::Demod::AM).size() == 15,
          "bandwidth lists per demod");

    const ScanContext fm = scanContextFor(protocol::Demod::WFM, protocol::Band::FM);
    const ScanContext air = scanContextFor(protocol::Demod::AM, protocol::Band::AIR);
    const ScanContext sw = scanContextFor(protocol::Demod::USB, protocol::Band::SW);
    const ScanContext vhf = scanContextFor(protocol::Demod::NFM, protocol::Band::FM);
    const ScanContext mw = scanContextFor(protocol::Demod::AM, protocol::Band::MW);
    check(fm.from_khz == 87000 && fm.to_khz == 108000 && fm.step_khz == 100 &&
              air.from_khz == 108000 && air.to_khz == 137000 && air.step_khz == 25 &&
              sw.from_khz == 2300 && sw.to_khz == 27000 && sw.step_khz == 10 &&
              vhf.from_khz == 136000 && vhf.to_khz == 174000 && vhf.step_khz == 25 &&
              mw.from_khz == 520 && mw.to_khz == 1710 && mw.step_khz == 9,
          "scan context per band/demod");
    check(airBandStepHz() == 8330U, "AIR 8.33 kHz step constant");

    const auto air_presets = quickTunePresets(protocol::Band::AIR);
    const auto mw_presets = quickTunePresets(protocol::Band::MW);
    const auto sw_presets = quickTunePresets(protocol::Band::SW);
    check(!air_presets.empty() && air_presets[1].freq_khz == 121500 &&
              !mw_presets.empty() && mw_presets.size() >= 4 &&
              !sw_presets.empty(),
          "quick tune presets per band");
    bool presets_in_band = true;
    for (const auto& p : mw_presets) {
        if (p.freq_khz < 520 || p.freq_khz > 1710) presets_in_band = false;
    }
    for (const auto& p : air_presets) {
        if (p.freq_khz < 108000 || p.freq_khz > 137000) presets_in_band = false;
    }
    check(presets_in_band, "quick tune presets within band range");

    check(narrowPitchForDemod(protocol::Demod::CW, 700, 2125, 2295, 1000) == 700 &&
              narrowPitchForDemod(protocol::Demod::RTTY, 700, 2125, 2295, 1000) == 2210 &&
              narrowPitchForDemod(protocol::Demod::PSK, 700, 2125, 2295, 1000) == 1000 &&
              narrowPitchForDemod(protocol::Demod::AM, 700, 2125, 2295, 1000) == 700 &&
              narrowPitchForDemod(protocol::Demod::CW, 10, 0, 0, 0) == 200,
          "W200 narrow pitch helper");
}

void testCallsignLookup()
{
    using namespace engine;
    CallsignInfo info;
    check(lookupCallsign("K1ABC", &info) && info.entity == "United States" &&
              info.cq == 5 && info.itu == 8 && info.continent == "NA" &&
              info.continent_name == "North America" && info.matched == "K" &&
              !info.exact && info.text.find("United States") != std::string::npos,
          "callsign lookup K1ABC prefix", info.entity + " " + info.matched);
    check(lookupCallsign("k1abc/p", &info) && info.entity == "United States" &&
              info.suffix.find("Portable /P") != std::string::npos,
          "callsign lookup /P suffix", info.suffix);
    check(lookupCallsign("BA1ABC", &info) && info.entity == "China" &&
              info.cq == 24 && info.itu == 44 && info.continent == "AS" &&
              info.continent_name == "Asia",
          "callsign lookup BA1ABC");
    check(lookupCallsign("3D2CCC", &info) && info.entity == "Conway Reef" &&
              info.exact && info.matched == "3D2CCC" && info.continent == "OC",
          "callsign lookup exact override", info.entity + " " + info.matched);
    check(lookupCallsign("DL1ABC", &info) && info.entity == "Fed. Rep. of Germany" &&
              info.continent == "EU" && info.cq == 14 && info.itu == 28,
          "callsign lookup DL1ABC");
    check(!lookupCallsign("", &info) && !lookupCallsign("///", &info),
          "callsign lookup rejects empty");
    check(callsignInfoText("VR2ABC").find("Hong Kong") != std::string::npos &&
              callsignInfoText("VR2ABC").find("CQ 24") != std::string::npos,
          "callsign info text VR2ABC", callsignInfoText("VR2ABC"));
}

void testFavoritesStore()
{
    const std::string path = tempTestPath("tefdeck_favorites_test.json");
    std::remove(path.c_str());
    engine::FavoritesStore store;
    std::string cat_id;
    check(store.addCategory("Repeaters", &cat_id) && !cat_id.empty(),
          "favorites add category");
    std::string dup;
    check(store.addCategory("repeaters", &dup) && dup == cat_id,
          "favorites duplicate category reuses id");
    check(store.addCategory("broadcast", &dup) && dup == "broadcast",
          "favorites builtin category");

    engine::FavoriteItem item;
    item.category = cat_id;
    item.freq_khz = 145500;
    item.demod = protocol::Demod::NFM;
    item.name = "Local repeater";
    item.note = "PTT 88.5";
    item.bandwidth = 8000;
    item.narrow_pitch_hz = 1500;
    check(store.addItem(item), "favorites add item");
    engine::FavoriteItem auto_name;
    auto_name.freq_khz = 87500;
    auto_name.demod = protocol::Demod::WFM;
    check(store.addItem(auto_name), "favorites add auto-name item");
    check(store.items().size() == 2 &&
              store.items()[1].name.find("WFM") != std::string::npos,
          "favorites auto-generated name", store.items()[1].name);
    check(store.save(path), "favorites save");
    engine::FavoritesStore loaded;
    check(loaded.load(path) && loaded.items().size() == 2 &&
              loaded.categories().size() == 1,
          "favorites load roundtrip");
    bool found = false;
    for (const auto& it : loaded.items()) {
        if (it.freq_khz == 145500 && it.demod == protocol::Demod::NFM &&
            it.name == "Local repeater" && it.note == "PTT 88.5" &&
            it.bandwidth == 8000 && it.narrow_pitch_hz == 1500 &&
            it.category == cat_id) {
            found = true;
        }
    }
    check(found, "favorites item fields roundtrip");
    check(loaded.renameCategory(cat_id, "Repeaters 2") &&
              loaded.categoryName(cat_id) == "Repeaters 2",
          "favorites rename category");
    check(loaded.deleteCategory(cat_id) && loaded.items()[0].category == "ham" &&
              loaded.categories().empty(),
          "favorites delete category reassigns items");
    check(loaded.removeItem(loaded.items()[0].id) && loaded.items().size() == 1,
          "favorites remove item");

    {
        std::ofstream out(path, std::ios::trunc);
        out << "{not valid json";
    }
    engine::FavoritesStore broken;
    broken.addItem(item);
    check(!broken.load(path) && broken.items().empty() &&
              broken.categories().empty(),
          "favorites malformed file fallback empty");
    std::remove(path.c_str());
}

void testOperatingModePresets()
{
    using namespace engine;
    using decode::DecoderMode;

    const auto& signals = signalPresets();
    check(signals.size() == 9 && std::string(signals[0].label) == "WFM" &&
              std::string(signals[1].label) == "NFM" &&
              std::string(signals[2].label) == "AM" &&
              std::string(signals[3].label) == "SAM" &&
              std::string(signals[4].label) == "USB" &&
              std::string(signals[5].label) == "LSB" &&
              std::string(signals[6].label) == "CW" &&
              std::string(signals[7].label) == "DISC" &&
              std::string(signals[8].label) == "IQ",
          "signal presets include CW and exclude RTTY/PSK31 flat modes");
    check(signalPresetIndex(protocol::RawMode::Off, protocol::Demod::USB) == 4 &&
              signalPresetIndex(protocol::RawMode::Off, protocol::Demod::CW) == 6 &&
              signalPresetIndex(protocol::RawMode::DISC, protocol::Demod::WFM) == 7 &&
              signalPresetIndex(protocol::RawMode::IQ, protocol::Demod::USB) == 8 &&
              signalPresetIndex(protocol::RawMode::Off, protocol::Demod::RTTY) == -1,
          "signal preset index maps CW and raw/data modes");

    const auto* cw = findDecoderPreset(DecoderMode::CW);
    const auto* rtty = findDecoderPreset(DecoderMode::RTTY);
    const auto* psk = findDecoderPreset(DecoderMode::PSK31);
    const auto* navtex = findDecoderPreset(DecoderMode::NAVTEX);
    const auto* aprs = findDecoderPreset(DecoderMode::APRS);
    const auto* drm = findDecoderPreset(DecoderMode::DRM);
    check(cw != nullptr && cw->route_signal && cw->demod == protocol::Demod::CW &&
              cw->firmware_decoder &&
              std::string(cw->firmware_decoder_mode) == "cw" &&
              rtty != nullptr && rtty->demod == protocol::Demod::RTTY &&
              psk != nullptr && psk->demod == protocol::Demod::PSK,
          "CW/RTTY/PSK31 presets route firmware data demods");
    check(navtex != nullptr && navtex->demod == protocol::Demod::USB &&
              aprs != nullptr && aprs->demod == protocol::Demod::NFM,
          "NAVTEX/APRS presets route USB/NFM");
    check(drm != nullptr && drm->raw_mode == protocol::RawMode::IQ &&
              drm->iq_lowif12 && drm->iq_bw_khz == 12 && drm->requires_stereo,
          "DRM30 preset routes to IQ lowif12 stereo source");
    check(std::string(decode::decoderModeId(DecoderMode::DRM)) == "drm" &&
              std::string(decode::decoderModeName(DecoderMode::DRM)) == "DRM30",
          "DRM decoder mode names");
    check(decoderPresetMatchesSignal(*navtex, protocol::RawMode::Off,
                                     protocol::Demod::USB) &&
              !decoderPresetMatchesSignal(*navtex, protocol::RawMode::Off,
                                          protocol::Demod::AM) &&
              decoderPresetMatchesSignal(*drm, protocol::RawMode::IQ,
                                         protocol::Demod::WFM),
          "preset signal route matching");

    decode::DecoderEngine decoders;
    decoders.selectMode(DecoderMode::DRM);
    const auto st = decoders.status();
    check(st.mode == DecoderMode::DRM && !st.running && st.status == "idle",
          "DRM decoder mode selected idle", st.status);
}

void testWavRecorder()
{
    const std::string path = tempTestPath("tefdeck_test.wav");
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
    audio::WavPcm wav;
    std::string wav_error;
    check(audio::readWavFile(path, &wav, &wav_error) && wav.sample_rate == 48000 &&
              wav.channels == 2 && wav.samples.size() == 960 &&
              std::fabs(wav.samples[0] - 0.25f) < 0.001f,
          "WAV reader roundtrip", wav_error);
    std::remove(path.c_str());
    const std::string bad_path = tempTestPath("tefdeck_bad.wav");
    {
        std::ofstream bad(bad_path, std::ios::binary | std::ios::trunc);
        bad << "not a wav file";
    }
    check(!audio::readWavFile(bad_path, &wav, &wav_error) && !wav_error.empty(),
          "WAV reader rejects malformed file", wav_error);
    std::remove(bad_path.c_str());
}

void testRecorderGate()
{
    const std::string path = tempTestPath("tefdeck_gate_test.wav");
    audio::WavRecorder rec;
    rec.configureGate(true, -20.0, 100.0);
    check(rec.gateEnabled() && std::fabs(rec.gateThresholdDb() + 20.0) < 1e-6 &&
              std::fabs(rec.gateHoldMs() - 100.0) < 1e-6,
          "WAV gate configuration");
    check(rec.start(path, 48000, 2), "WAV gate recorder start");

    const size_t block = 960; // 20 ms stereo
    std::vector<float> silence(block * 2, 0.0f);
    std::vector<float> tone(block * 2);
    for (size_t i = 0; i < block; ++i) {
        const double t = static_cast<double>(i) / 48000.0;
        const float v = static_cast<float>(0.5 * std::sin(2.0 * 3.141592653589793 * 1000.0 * t));
        tone[i * 2] = v;
        tone[i * 2 + 1] = v;
    }

    for (int i = 0; i < 25; ++i) {
        rec.writeFrames(silence.data(), block);
    }
    check(rec.framesWritten() == 0 && rec.framesSkipped() == 25U * block &&
              rec.gatePaused(),
          "WAV gate skips silence before signal",
          "written=" + std::to_string(rec.framesWritten()) +
              " skipped=" + std::to_string(rec.framesSkipped()));

    for (int i = 0; i < 10; ++i) {
        rec.writeFrames(tone.data(), block);
    }
    check(rec.framesWritten() == 10U * block && !rec.gatePaused() &&
              rec.lastLevelDb() > -20.0,
          "WAV gate records signal",
          "written=" + std::to_string(rec.framesWritten()) +
              " level=" + std::to_string(rec.lastLevelDb()));

    for (int i = 0; i < 4; ++i) {
        rec.writeFrames(silence.data(), block);
    }
    const uint64_t after_short_gap = rec.framesWritten();
    check(after_short_gap == 14U * block && !rec.gatePaused(),
          "WAV gate hold keeps short gap",
          "written=" + std::to_string(after_short_gap));

    for (int i = 0; i < 50; ++i) {
        rec.writeFrames(silence.data(), block);
    }
    check(rec.gatePaused() && rec.framesWritten() < 64U * block &&
              rec.framesSkipped() > 25U * block,
          "WAV gate pauses after hold expires",
          "written=" + std::to_string(rec.framesWritten()) +
              " skipped=" + std::to_string(rec.framesSkipped()));
    const uint64_t written_paused = rec.framesWritten();
    const uint64_t skipped_paused = rec.framesSkipped();

    for (int i = 0; i < 10; ++i) {
        rec.writeFrames(silence.data(), block);
    }
    check(rec.framesWritten() == written_paused &&
              rec.framesSkipped() == skipped_paused + 10U * block,
          "WAV gate keeps skipping while paused");

    for (int i = 0; i < 5; ++i) {
        rec.writeFrames(tone.data(), block);
    }
    check(!rec.gatePaused() && rec.framesWritten() == written_paused + 5U * block,
          "WAV gate resumes on signal",
          "written=" + std::to_string(rec.framesWritten()));
    const double elapsed = rec.elapsedSeconds();
    check(std::fabs(elapsed - static_cast<double>(rec.framesWritten()) / 48000.0) < 1e-6 &&
              elapsed > 0.0,
          "WAV elapsed timer counts recorded frames", std::to_string(elapsed));
    check(rec.stop(), "WAV gate recorder stop");

    std::ifstream in(path, std::ios::binary);
    in.seekg(0, std::ios::end);
    const std::streamoff size = in.tellg();
    check(size == static_cast<std::streamoff>(44U +
                                              rec.framesWritten() * 2U * 2U),
          "WAV gate file size matches recorded frames",
          std::to_string(size));
    std::remove(path.c_str());
}

void testAudioPipelineIsolation()
{
    // CW "E" (700 Hz, 20 WPM): 0.56 s total, kept under the 1 s queue limit.
    const double sr = 48000.0;
    std::vector<float> mono;
    auto add = [&](double seconds, bool tone) {
        const size_t count = static_cast<size_t>(seconds * sr);
        const size_t start = mono.size();
        mono.resize(start + count);
        for (size_t i = 0; i < count; ++i) {
            const double t = static_cast<double>(i) / sr;
            mono[start + i] =
                tone ? static_cast<float>(0.7 * std::sin(2.0 * 3.141592653589793 * 700.0 * t))
                     : 0.0f;
        }
    };
    add(0.1, false);
    add(0.06, true);
    add(0.4, false);
    const size_t frames = mono.size();
    std::vector<float> stereo(frames * 2);
    for (size_t i = 0; i < frames; ++i) {
        stereo[i * 2] = mono[i];
        stereo[i * 2 + 1] = mono[i];
    }

    audio::AudioPipeline pipeline(48000, 2, 1);
    pipeline.setMonitorEnabled(false);
    pipeline.pushCaptured(stereo.data(), frames);
    std::vector<float> monitor(frames * 2, 1.0f);
    pipeline.renderMonitor(monitor.data(), frames);
    bool monitor_all_zero = true;
    for (float v : monitor) {
        if (v != 0.0f) {
            monitor_all_zero = false;
            break;
        }
    }
    auto pipe_snap = pipeline.snapshot();
    check(monitor_all_zero && pipe_snap.captured_frames == frames &&
              pipe_snap.monitor_muted_frames == frames && pipe_snap.dropped_frames == 0,
          "AudioPipeline muted monitor outputs silence, capture still counts",
          "captured=" + std::to_string(pipe_snap.captured_frames) +
              " muted=" + std::to_string(pipe_snap.monitor_muted_frames));

    const std::vector<float> captured = pipeline.takeCapturedFrames();
    check(captured.size() == frames * 2 && captured[100] == stereo[100],
          "AudioPipeline muted monitor keeps capture queue intact");
    decode::CwDecoder cw;
    cw.setToneHz(700.0);
    cw.setWpm(20.0);
    cw.process(mono.data(), mono.size(), 48000);
    check(cw.text().find('E') != std::string::npos,
          "decoder consumes capture audio independently of monitor mute",
          cw.text());

    // Unmuted monitor applies gain and drains its own queue without consuming
    // the capture queue.
    pipeline.setMonitorEnabled(true);
    pipeline.setMonitorVolume(0.5f);
    std::vector<float> block(480 * 2, 0.4f);
    pipeline.pushCaptured(block.data(), 480);
    std::vector<float> out(480 * 2, 0.0f);
    pipeline.renderMonitor(out.data(), 480);
    bool gain_ok = true;
    for (float v : out) {
        if (std::fabs(v - 0.2f) > 1e-5f) {
            gain_ok = false;
            break;
        }
    }
    pipe_snap = pipeline.snapshot();
    check(gain_ok && pipe_snap.monitor_rendered_frames == 480,
          "AudioPipeline monitor applies gain and tracks rendered frames",
          std::to_string(pipe_snap.monitor_rendered_frames));
    std::vector<float> captured_after_gain = pipeline.takeCapturedFrames();
    check(captured_after_gain.size() == 480 * 2 &&
              std::fabs(captured_after_gain[0] - 0.4f) < 1e-6f,
          "AudioPipeline monitor drain does not consume capture queue");

    // Queue overflow is tracked independently per path.
    pipeline.setMonitorEnabled(false);
    const size_t overflow_frames = 48000U + 480U;
    std::vector<float> big(overflow_frames * 2, 0.1f);
    pipeline.pushCaptured(big.data(), overflow_frames);
    pipe_snap = pipeline.snapshot();
    const size_t bucket_before = pipeline.takeCapturedFrames().size();
    check(pipe_snap.dropped_frames == 480U &&
              pipe_snap.queued_capture_frames == 48000U &&
              pipe_snap.monitor_dropped_frames == 0 && bucket_before == 48000U * 2U,
          "AudioPipeline capture overflow isolated from muted monitor",
          "dropped=" + std::to_string(pipe_snap.dropped_frames));
}

void testAudioPrefs()
{
    const std::string path = tempTestPath("tefdeck_audio_test.cfg");
    std::remove(path.c_str());
    audio::AudioPreferences prefs;
    check(!audio::loadAudioPreferences(path, &prefs) && prefs.input_id.empty() &&
              prefs.output_id.empty() && prefs.monitor_enabled &&
              std::fabs(prefs.monitor_volume - 0.8f) < 1e-6 &&
              prefs.record_format == "wav",
          "audio prefs missing file defaults");
    prefs.input_id = "MacBook Mic (Built-in)";
    prefs.output_id = "External USB DAC";
    prefs.monitor_enabled = false;
    prefs.monitor_volume = 1.25f;
    check(audio::saveAudioPreferences(path, prefs), "audio prefs save");
    audio::AudioPreferences loaded;
    check(audio::loadAudioPreferences(path, &loaded) &&
              loaded.input_id == prefs.input_id &&
              loaded.output_id == prefs.output_id && !loaded.monitor_enabled &&
              std::fabs(loaded.monitor_volume - 1.25f) < 0.01f &&
              loaded.record_format == "wav",
          "audio prefs roundtrip",
          loaded.input_id + " / " + loaded.output_id);

    {
        std::ofstream out(path, std::ios::trunc);
        out << "version=1\ninput=Dev=One\noutput=\nmonitor_enabled=maybe\n"
               "monitor_volume=9.5\nrecord_format=mp3\n";
    }
    check(audio::loadAudioPreferences(path, &loaded) && loaded.input_id == "Dev=One" &&
              loaded.output_id.empty() && loaded.monitor_enabled &&
              std::fabs(loaded.monitor_volume - 2.0f) < 0.01f &&
              loaded.record_format == "wav",
          "audio prefs malformed values fallback/clamp",
          loaded.input_id + " vol=" + std::to_string(loaded.monitor_volume) +
              " fmt=" + loaded.record_format);
    std::remove(path.c_str());
}

void testRdsHistory()
{
    auto transport = std::make_unique<LoopbackTransport>();
    LoopbackTransport* raw = transport.get();
    engine::RadioController controller(std::move(transport));
    check(controller.connect("loop", 115200), "RDS history connects");
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    raw->queueRx("OK");
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    raw->takeTx();
    raw->queueRx("P1A2B");
    raw->queueRx("R05400101544500");
    raw->queueRx("R05410101535400");
    raw->queueRx("R05420101202000");
    raw->queueRx("R05430101202000");
    raw->queueRx("R25404849212000");
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    const auto snap = controller.snapshot();
    auto has_line = [&snap](const std::string& line) {
        return std::find(snap.rds.history.begin(), snap.rds.history.end(), line) !=
               snap.rds.history.end();
    };
    check(snap.rds.pi == 0x1A2B && snap.rds.ps == "TEST" && snap.rds.rt == "HI!" &&
              snap.rds.pty == 10 && snap.rds.tp && !snap.rds.ta && !snap.rds.ms &&
              snap.rds.af.size() == 1 && snap.rds.af[0] == 1,
          "RDS history snapshot state");
    check(has_line("PI 1A2B") && has_line("PTY 10 Pop Music") &&
              has_line("PS TEST") && has_line("RT HI!") &&
              has_line("TP=1 TA=0 MS=0") && has_line("AF 87.5 MHz"),
          "RDS history tracks PI/PS/RT/PTY/flags/AF",
          snap.rds.history.empty() ? "empty" : snap.rds.history.back());
    controller.disconnect();
}

void testScanInteractions()
{
    using namespace engine;
    check(snapScanFrequencyKhz(87149.0, 100, 87000, 90000) == 87100U &&
              snapScanFrequencyKhz(87151.0, 100, 87000, 90000) == 87200U &&
              snapScanFrequencyKhz(10.0, 100, 87000, 90000) == 87000U &&
              snapScanFrequencyKhz(99999.0, 100, 87000, 90000) == 90000U &&
              snapScanFrequencyKhz(1234.4, 1, 0, 30000) == 1234U,
          "scan frequency snapping to tune step/range");
    std::vector<protocol::ScanPoint> pts = {
        {87000, 10.0}, {87100, 20.0}, {87200, 15.0}};
    protocol::ScanPoint nearest;
    check(nearestScanPoint(pts, 87140.0, &nearest) && nearest.freq_khz == 87100U &&
              nearestScanPoint(pts, 87300.0, &nearest) && nearest.freq_khz == 87200U &&
              !nearestScanPoint({}, 87000.0, &nearest),
          "nearest scan point lookup");

    auto transport = std::make_unique<LoopbackTransport>();
    LoopbackTransport* raw = transport.get();
    RadioController controller(std::move(transport));
    check(controller.connect("loop", 115200), "scan test connects");
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    raw->queueRx("OK");
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    raw->takeTx();

    controller.setScanMaxHold(true);
    controller.startScan(87000, 87300, 100, 0, false);
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    raw->takeTx();
    raw->queueRx("U87000=10.5,87100=25.0,87200=15.0");
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    auto snap = controller.snapshot();
    check(snap.scan_points.size() == 3 && !snap.scan_active &&
              snap.scan_total_points == 4 && snap.scan_round_points == 3 &&
              snap.has_scan_peak && snap.scan_peak.freq_khz == 87100U &&
              std::fabs(snap.scan_peak.level - 25.0) < 1e-6 &&
              snap.scan_last_freq_khz == 87200U &&
              std::fabs(snap.scan_last_level - 15.0) < 1e-6,
          "scan round progress/peak state");

    controller.startScan(87000, 87300, 100, 0, false);
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    raw->takeTx();
    raw->queueRx("U87000=15.0,87100=5.0,87300=30.0");
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    snap = controller.snapshot();
    bool merged_ok = snap.scan_points.size() == 4;
    for (const auto& pt : snap.scan_points) {
        if (pt.freq_khz == 87000U && std::fabs(pt.level - 15.0) > 1e-6) merged_ok = false;
        if (pt.freq_khz == 87100U && std::fabs(pt.level - 25.0) > 1e-6) merged_ok = false;
        if (pt.freq_khz == 87200U && std::fabs(pt.level - 15.0) > 1e-6) merged_ok = false;
        if (pt.freq_khz == 87300U && std::fabs(pt.level - 30.0) > 1e-6) merged_ok = false;
    }
    check(merged_ok && snap.scan_round_points == 3 &&
              snap.has_scan_peak && snap.scan_peak.freq_khz == 87300U &&
              std::fabs(snap.scan_peak.level - 30.0) < 1e-6,
          "scan max-hold merge across rounds and peak update",
          "points=" + std::to_string(snap.scan_points.size()));

    controller.tuneToScanFrequency(87100);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    check(raw->takeTx() == "T87100\n", "scan click tune sends T command");
    controller.disconnect();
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
    raw->queueRx("U87000=12.3,87100=45.6");
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    check(raw->takeTx() == "@CAP\n", "controller auto-requests @CAP after OK");
    auto basic = controller.snapshot();
    check(basic.connected && basic.session_ready, "controller session ready");
    check(basic.freq_khz == 87500 && basic.mode == protocol::TunerMode::FM,
          "controller state freq/mode");
    check(basic.stereo == protocol::StereoState::Stereo &&
              std::fabs(basic.level_dbf + 12.3) < 1e-6, "controller signal state");
    check(basic.rds.pi == 0x1A2B, "controller RDS PI");
    check(basic.scan_points.size() == 2 && !basic.scan_active, "controller scan points");
    raw->queueRx("@CAP,proto=1,fw=0.2.0,board=headless_esp32,chip=TEF6687,patch=205,rtc=RX8010SJ");
    raw->queueRx("@CAP,rx,bands=fm|lw|mw|sw|oirt|air,demod=wfm|nfm|am|sam|usb|lsb|cw|rtty|psk,am_flt=14,fm_flt=5,feat=fmsi|polar|dec");
    raw->queueRx("@CAP,sig,i2s=1,fs=48000,paths=af|disc|if|iq,disc=nfm12|nfm17|fm28|fm32|fm36|fm42|fm48,iq_modes=zero_if|offset6|offset8|offset12,sig_bw=12|17,iq_draft=1");
    raw->queueRx("@CAP,END");
    raw->queueRx("@MODE,usb");
    raw->queueRx("@BAND,MW,7000000");
    raw->queueRx("@TUNE,7000000");
    raw->queueRx("@BW,6000");
    raw->queueRx("@OPT,step,1000");
    raw->queueRx("@OPT,mute_tune,1");
    raw->queueRx("@OPT,ssb_agc,fast");
    raw->queueRx("@OPT,sam_side,lsb");
    raw->queueRx("@OPT,polar,mono");
    raw->queueRx("@OPT,fmsi,1");
    // Query-only echo and mismatched/invalid values must not clobber existing state.
    raw->queueRx("@OPT,fmsi");
    raw->queueRx("@OPT,step,fast");
    raw->queueRx("@OPT,mute_tune,2");
    raw->queueRx("@OPT,polar,bogus");
    raw->queueRx("@SIG,disc,nfm17,fmt=real_disc,fs=48000,center=0,bw=17000,draft=0");
    raw->queueRx("@SIG,if,17,fmt=real_if,fs=48000,center=12000,bw=17000,draft=0");
    raw->queueRx("@OPT,decoder,cw,0,0,700");
    raw->queueRx("@OPT,decoder_text,cw,CQ DE TEF");
    raw->queueRx("@DIAG,i2c_err=0,i2s=1");
    raw->queueRx("@ERR,band,iq_am_band_only");
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    auto snap = controller.snapshot();
    check(snap.protocol_mode == protocol::ProtocolMode::Extended &&
              snap.has_capabilities && snap.chip_version == 205 &&
              snap.cap_iq_draft_q && snap.cap_fmsi && snap.cap_am_filters == 14 &&
              snap.cap_sig_bw_options.size() == 2 &&
              snap.cap_sig_bw_options[0] == 12 && snap.cap_sig_bw_options[1] == 17,
          "controller @CAP proto=1 fields and sig_bw");
    check(snap.demod == protocol::Demod::USB && snap.mode == protocol::TunerMode::AM,
          "controller @MODE keeps last normal demod baseline");
    check(snap.freq_hz == 7000000U && snap.freq_khz == 7000U &&
              snap.band == protocol::Band::MW, "controller @BAND/@TUNE state");
    check(snap.bandwidth_hz == 6000 && snap.step_hz == 1000 &&
              snap.step_khz == 1, "controller bw/step state");
    check(snap.no_mute_tuning && snap.ssb_agc_fast && snap.sam_side == 2 &&
              snap.polar_mode == 2 && snap.fmsi_enabled, "controller ext control state");
    check(snap.raw_mode == protocol::RawMode::IQ && snap.iq_mode == "if" &&
              snap.sig_format == protocol::SignalFormat::RealIf &&
              snap.sig_center_hz == 12000 && snap.iq_bw_khz == 17 &&
              snap.disc_profile == protocol::DiscProfile::Nfm17,
          "controller @SIG DISC/IF state");
    check(snap.decoder_mode == "cw" && snap.decoder_text == "CQ DE TEF\n",
          "controller @OPT,decoder/@OPT,decoder_text");
    check(snap.last_diag.find("i2c_err=0") != std::string::npos &&
              snap.last_error_code == "band" &&
              snap.last_error_detail == "iq_am_band_only",
          "controller @DIAG and @ERR detail");
    const std::string auto_info_tx = raw->takeTx();
    check(auto_info_tx.find("@INFO\n") != std::string::npos,
          "controller auto-requests @INFO after @CAP,END", auto_info_tx);
    controller.tune(87600);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    check(raw->takeTx() == "T87600\n", "controller tune command");
    controller.setExtMode(protocol::Demod::LSB);
    controller.setExtBand(protocol::Band::AIR);
    controller.enterSigDisc(protocol::DiscProfile::Fm28);
    controller.setExtDecoder("rtty", 2, true, 900);
    controller.enterSigIq("offset8", 17);
    controller.setBandwidthSmart(6000);
    controller.requestDiag();
    controller.seek(1);
    controller.setAutoSquelch(true);
    controller.setDxScan(true);
    controller.setScanHold(5);
    controller.setScanFilter(2);
    controller.setScanAntenna(1);
    controller.setAlignmentDb(12);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    std::string tx = raw->takeTx();
    check(tx.find("@MODE,lsb\n") != std::string::npos &&
              tx.find("@BAND,AIR\n") != std::string::npos &&
              tx.find("@SIG,disc,fm28\n") != std::string::npos &&
              tx.find("@OPT,decoder,rtty,2,1,900\n") != std::string::npos &&
              tx.find("@SIG,iq,offset8,17\n") != std::string::npos &&
              tx.find("@BW,6000\n") != std::string::npos &&
              tx.find("@DIAG\n") != std::string::npos &&
              tx.find("C1\n") != std::string::npos &&
              tx.find("H1\n") != std::string::npos &&
              tx.find("J1\n") != std::string::npos &&
              tx.find("K5\n") != std::string::npos &&
              tx.find("Sf2\n") != std::string::npos &&
              tx.find("Sz1\n") != std::string::npos &&
              tx.find("V12\n") != std::string::npos,
          "controller FMDX/Layer B command methods", tx);
    auto route = engine::applyDecoderPreset(controller, decode::DecoderMode::RTTY);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    check(route.ok && raw->takeTx() == "@MODE,rtty\n",
          "decoder preset routes RTTY @MODE", route.message);
    route = engine::applyDecoderPreset(controller, decode::DecoderMode::DRM);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    check(route.ok && raw->takeTx() == "@SIG,if,12\n",
          "decoder preset routes DRM30 @SIG,if,12", route.message);
    route = engine::applyDecoderPreset(controller, decode::DecoderMode::Off);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    check(route.ok && raw->takeTx().empty(), "decoder preset Off sends nothing");
    controller.disconnect();
    check(events.load() > 0, "controller callbacks fired");
}

void testMalformedInputHardening()
{
    using namespace protocol;

    // Numeric overflow / sign / whitespace rejection.
    check(parseLine("W2147483648").empty(), "parseInt rejects int overflow");
    check(parseLine("W-2147483649").empty(), "parseInt rejects negative overflow");
    auto bw_ws = parseLine("@BW, 12");
    auto bw_ctl = parseLine("@BW,\x01" "12");
    check(parseLine("W12x").empty() && parseLine("W\x01" "12").empty() &&
              bw_ws.size() == 1 && bw_ws[0].type == WireEvent::Type::ExtBandwidth &&
              bw_ws[0].value == 0 && bw_ctl.size() == 1 && bw_ctl[0].value == 0,
          "parseInt rejects trailing/control/field whitespace");
    auto isRawOnly = [](const std::vector<WireEvent>& events) {
        return events.size() == 1 && events[0].type == WireEvent::Type::Raw;
    };
    check(isRawOnly(parseLine("T-1")) && isRawOnly(parseLine("T4294967296")) &&
              isRawOnly(parseLine("T+87500")),
          "parseUint rejects negative/overflow/plus");
    auto ev = parseLine("T4294967295");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::Frequency &&
              ev[0].freq_khz == 4294967295U,
          "parseUint accepts uint32 max");
    check(parseLine("Ss1e999").empty() && parseLine("Ssnan").empty() &&
              parseLine("Ss0x10").empty(),
          "parseDouble rejects non-finite/hex/nan");
    check(parseLine("Ss-12.5").size() == 1 &&
              parseLine("Ss-12.5")[0].type == WireEvent::Type::Signal,
          "parseDouble accepts plain signed decimal");

    // Strict hex parsing (no silent truncation / trailing garbage).
    check(parseLine("P1A2BZZ").empty() && parseLine("P1A2G").empty() &&
              parseLine("P1A2B ").size() == 1,
          "parseHexUint rejects invalid/trailing hex");
    check(parseLine("R0001ABCD12340F").size() == 1 &&
              parseLine("R0001ABCD1234ZZ").empty() &&
              parseLine("R0001ABCD123").empty(),
          "RDS parser rejects malformed hex/length");

    // Embedded NUL / binary garbage.
    check(parseLine(std::string("T87500\0junk", 11)).empty(),
          "parseLine rejects embedded NUL");
    check(parseLine(std::string("\x00\x01\x02", 3)).empty(),
          "parseLine rejects binary-only line");
    check(parseLine("\r\n").empty() && parseLine("   ").empty(),
          "parseLine ignores empty/whitespace lines");

    // Oversized lines are bounded.
    std::string huge(100000, 'A');
    ev = parseLine(huge);
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::Raw &&
              ev[0].text.size() <= 128,
          "oversized line returns bounded Raw event");

    // Oversized U sweep lines (>64 KB) remain bounded while 2000-point sweeps parse cleanly.
    std::string many_commas = "U";
    for (int i = 0; i < 2000; ++i) {
        if (i > 0) many_commas.push_back(',');
        many_commas += "1=2";
    }
    ev = parseLine(many_commas);
    check(ev.size() == 2000 && ev[0].type == WireEvent::Type::ScanPoint,
          "2000-point U sweep line parses without 64-token truncation",
          "events=" + std::to_string(ev.size()));
    std::string huge_u = "U";
    huge_u.append(70000, '9');
    ev = parseLine(huge_u);
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::Raw &&
              ev[0].text.size() <= 128,
          "oversized >64KB U sweep line returns bounded Raw event");
    std::string cap_line = "@CAP";
    for (int i = 0; i < 120; ++i) {
        cap_line += ",k" + std::to_string(i) + "=v";
    }
    ev = parseLine(cap_line);
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::ExtCapability &&
              ev[0].fields.size() <= 64 && ev[0].text.size() <= 1024,
          "oversized @CAP fields capped");
    std::string long_field = "@CAP," + std::string(200, 'k') + "=" +
                             std::string(100, 'v') + ",ok=1";
    ev = parseLine(long_field);
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::ExtCapability &&
              ev[0].fields.size() == 1 && ev[0].fields[0].first == "ok",
          "overlong @CAP key skipped");
    ev = parseLine("@MODE,iq,999999");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::Raw, "obsolete @MODE,iq rejected as Raw");
    ev = parseLine("@OPT,decoder_text,cw," + std::string(1500, 'x'));
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::ExtDecoderText &&
              ev[0].text2.size() <= 1024,
          "oversized @OPT,decoder_text truncated",
          "size=" + std::to_string(ev.empty() ? 0 : ev[0].text2.size()));
    ev = parseLine("@SIG,if," + std::string(60, 'k') + "=1");
    check(ev.size() == 1 && ev[0].type == WireEvent::Type::ExtSig &&
              ev[0].fields.empty(),
          "overlong @SIG key skipped");

    // Deterministic fuzz-ish sweep: no crashes / unbounded growth.
    uint32_t rng = 0x12345678U;
    auto next = [&rng]() {
        rng = rng * 1664525U + 1013904223U;
        return rng;
    };
    size_t total_events = 0;
    for (int iter = 0; iter < 4000; ++iter) {
        const size_t len = next() % 600U;
        std::string line;
        line.reserve(len);
        for (size_t i = 0; i < len; ++i) {
            const uint32_t r = next();
            if ((r & 3U) == 0) {
                line.push_back(static_cast<char>(' ' + (r >> 8) % 95U));
            } else {
                line.push_back(static_cast<char>((r >> 8) & 0xFFU));
            }
        }
        auto parsed = parseLine(line);
        total_events += parsed.size();
        for (const auto& e : parsed) {
            if (e.text.size() > 2048 || e.error.size() > 2048) {
                check(false, "fuzz event text bounded");
                break;
            }
        }
    }
    check(total_events > 0, "fuzz-ish parser sweep ran without crash");
}

void testReconnectStress()
{
    auto transport = std::make_unique<LoopbackTransport>();
    LoopbackTransport* raw = transport.get();
    engine::RadioController controller(std::move(transport));

    // Garbage before handshake: binary/noise lines, oversized unterminated
    // burst, then a valid OK should still establish the session.
    check(controller.connect("loop", 115200), "stress connect");
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    raw->takeTx();
    raw->queueRaw(std::string(6000, 'A'));
    raw->queueRaw("\n");
    raw->queueRaw(std::string("\x00" "\xff" "\x02" "bad\n", 7));
    raw->queueRx("W99999999999999999999");
    raw->queueRx("@CAP,broken=");
    raw->queueRx("@CAP,,=,k=");
    raw->queueRx("R0001ABCD1234ZZ");
    raw->queueRx("PK");
    raw->queueRx("OK");
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    auto snap = controller.snapshot();
    check(snap.session_ready && snap.connected,
          "session recovers after garbage + oversized burst");
    check(!snap.has_capabilities || snap.cap_am_filters == 0,
          "malformed @CAP does not invent capabilities");
    controller.disconnect();

    // Repeated connect/handshake/disconnect cycles.
    bool cycles_ok = true;
    for (int i = 0; i < 20; ++i) {
        if (!controller.connect("loop", 115200)) {
            cycles_ok = false;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(8));
        raw->queueRx("OK");
        raw->queueRx("T87500");
        std::this_thread::sleep_for(std::chrono::milliseconds(18));
        const auto s = controller.snapshot();
        if (!s.session_ready || s.freq_khz != 87500U || !controller.isConnected()) {
            cycles_ok = false;
            break;
        }
        controller.disconnect();
        const auto after = controller.snapshot();
        if (after.session_ready || after.connected || controller.isConnected()) {
            cycles_ok = false;
            break;
        }
    }
    check(cycles_ok, "20 connect/handshake/disconnect cycles stay clean");

    // Reader failure marks disconnected, then reconnect recovers.
    check(controller.connect("loop", 115200), "reconnect after IO error connect");
    std::this_thread::sleep_for(std::chrono::milliseconds(8));
    raw->queueRx("OK");
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    check(controller.snapshot().session_ready, "IO error session ready");
    raw->failReads();
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    snap = controller.snapshot();
    check(!snap.connected && !snap.session_ready && !controller.isConnected(),
          "read error marks controller disconnected");
    check(controller.connect("loop", 115200), "reconnect after read error");
    std::this_thread::sleep_for(std::chrono::milliseconds(8));
    raw->queueRx("OK");
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    snap = controller.snapshot();
    check(snap.connected && snap.session_ready,
          "session recovers after read error + reconnect");
    controller.disconnect();
}

void testSha1AndXdrTcpProtocol()
{
    // Standard FIPS 180-4 / RFC 3174 vectors.
    check(protocol::sha1Hex("") == "da39a3ee5e6b4b0d3255bfef95601890afd80709",
          "SHA-1 empty vector");
    check(protocol::sha1Hex("abc") == "a9993e364706816aba3e25717850c26c9cd0d89d",
          "SHA-1 abc vector");
    check(protocol::sha1Hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
              "84983e441c3bd26ebaae4aa1f95129e5e54670f1",
          "SHA-1 448-bit vector");

    const std::string salt = "AbCdEf0123456789";
    const std::string auth = protocol::xdrTcpAuthHash(salt, "secret123");
    check(auth.size() == 40 && auth == protocol::sha1Hex(salt + "secret123"),
          "xdrTcpAuthHash computes 40-hex SHA1(salt+password)");

    auto ev_fail = protocol::parseLine("a0");
    check(ev_fail.size() == 1 && ev_fail[0].type == protocol::WireEvent::Type::TcpAuthFailed,
          "parseLine a0 -> TcpAuthFailed");

    auto ev_guest = protocol::parseLine("a1");
    check(ev_guest.size() == 1 && ev_guest[0].type == protocol::WireEvent::Type::TcpGuestMode,
          "parseLine a1 -> TcpGuestMode");

    auto ev_online = protocol::parseLine("o2,3");
    check(ev_online.size() == 1 &&
              ev_online[0].type == protocol::WireEvent::Type::TcpOnlineUsers &&
              ev_online[0].value == 2 && ev_online[0].value2 == 3,
          "parseLine o2,3 -> TcpOnlineUsers(2, 3)");

    check(protocol::commandDisconnect() == "X", "commandDisconnect -> X");

    std::string host;
    uint16_t port = 0;
    check(io::TcpTransport::parseEndpoint("192.168.1.50:7374", &host, &port) &&
              host == "192.168.1.50" && port == 7374,
          "TcpTransport::parseEndpoint host:port");
    check(io::TcpTransport::parseEndpoint("xdr://dx.example.org", &host, &port) &&
              host == "dx.example.org" && port == 7373,
          "TcpTransport::parseEndpoint default port + scheme");
    check(io::TcpTransport::parseEndpoint("[::1]:8373", &host, &port) &&
              host == "::1" && port == 8373,
          "TcpTransport::parseEndpoint IPv6");
}

void testServerProfileStore()
{
    const std::string path = tempTestPath("tefdeck_test_servers.json");
    const std::string export_path = tempTestPath("tefdeck_test_servers_nopw.json");
    std::remove(path.c_str());
    std::remove(export_path.c_str());

    engine::ServerProfileStore store;
    engine::ServerProfile p1;
    p1.name = "Balcony TEF";
    p1.host = "192.168.1.88:7374";
    p1.password = "top-secret";
    p1.auto_reconnect = true;
    std::string id1;
    check(store.addProfile(p1, &id1) && !id1.empty(), "ServerProfileStore addProfile host:port");
    const auto* f1 = store.findProfile(id1);
    check(f1 != nullptr && f1->host == "192.168.1.88" && f1->port == 7374,
          "ServerProfileStore normalizes host:port");

    engine::ServerProfile p2;
    p2.name = "Remote DX";
    p2.host = "dx.local";
    p2.port = 7373;
    p2.guest_only = true;
    std::string id2;
    check(store.addProfile(p2, &id2), "ServerProfileStore addProfile second");
    check(store.touchConnected(id2, 19), "ServerProfileStore touchConnected promotes recent");
    check(store.profiles().size() == 2 && store.profiles()[0].id == id2 &&
              store.profiles()[0].last_rtt_ms == 19,
          "ServerProfileStore recent ordering + RTT");

    check(store.save(path, true), "ServerProfileStore save with password");
    check(store.save(export_path, false), "ServerProfileStore export stripped passwords");

    engine::ServerProfileStore loaded;
    check(loaded.load(path) && loaded.profiles().size() == 2 &&
              loaded.findProfile(id1)->password == "top-secret",
          "ServerProfileStore load round-trip preserves password");

    engine::ServerProfileStore loaded_nopw;
    check(loaded_nopw.load(export_path) && loaded_nopw.findProfile(id1)->password.empty(),
          "ServerProfileStore export strips password");

    check(loaded.removeProfile(id1) && loaded.profiles().size() == 1,
          "ServerProfileStore removeProfile");

    std::remove(path.c_str());
    std::remove(export_path.c_str());
}

#ifndef _WIN32
class MockXdrTcpServer {
public:
    enum class Mode {
        AuthOk,
        AuthFail,
        GuestReadOnly,
        DropFirstThenOk,
        StallAuth,
        GuestIdleNoAuth,
        StandardXdrNoCap,
    };

    explicit MockXdrTcpServer(Mode mode, std::string password = "pw123")
        : mode_(mode), password_(std::move(password))
    {
    }

    ~MockXdrTcpServer() { stop(); }

    bool start()
    {
        listen_fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
        if (listen_fd_ < 0) {
            return false;
        }
        int one = 1;
        ::setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
        struct sockaddr_in addr {};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = 0;
        if (::bind(listen_fd_, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) != 0) {
            ::close(listen_fd_);
            listen_fd_ = -1;
            return false;
        }
        socklen_t len = sizeof(addr);
        if (::getsockname(listen_fd_, reinterpret_cast<struct sockaddr*>(&addr), &len) != 0) {
            ::close(listen_fd_);
            listen_fd_ = -1;
            return false;
        }
        port_ = ntohs(addr.sin_port);
        if (::listen(listen_fd_, 4) != 0) {
            ::close(listen_fd_);
            listen_fd_ = -1;
            return false;
        }
        running_.store(true);
        thread_ = std::thread(&MockXdrTcpServer::serveLoop, this);
        return true;
    }

    void stop()
    {
        running_.store(false);
        if (listen_fd_ >= 0) {
            ::shutdown(listen_fd_, SHUT_RDWR);
            ::close(listen_fd_);
            listen_fd_ = -1;
        }
        if (thread_.joinable()) {
            thread_.join();
        }
    }

    uint16_t port() const { return port_; }
    int connections() const { return conn_count_.load(); }
    bool sawGracefulX() const { return saw_x_.load(); }
    bool sawTuneCommand() const { return saw_tune_.load(); }

private:
    static bool sendStr(int fd, const std::string& s)
    {
        size_t sent = 0;
        while (sent < s.size()) {
            ssize_t n = ::send(fd, s.data() + sent, s.size() - sent, 0);
            if (n <= 0) {
                return false;
            }
            sent += static_cast<size_t>(n);
        }
        return true;
    }

    static bool recvExact(int fd, char* buf, size_t len, int timeout_ms)
    {
        size_t got = 0;
        while (got < len) {
            fd_set rfds;
            FD_ZERO(&rfds);
            FD_SET(fd, &rfds);
            struct timeval tv {timeout_ms / 1000, (timeout_ms % 1000) * 1000};
            int sel = ::select(fd + 1, &rfds, nullptr, nullptr, &tv);
            if (sel <= 0) {
                return false;
            }
            ssize_t n = ::recv(fd, buf + got, len - got, 0);
            if (n <= 0) {
                return false;
            }
            got += static_cast<size_t>(n);
        }
        return true;
    }

    void serveLoop()
    {
        while (running_.load()) {
            fd_set rfds;
            FD_ZERO(&rfds);
            FD_SET(listen_fd_, &rfds);
            struct timeval tv {0, 50000};
            int sel = ::select(listen_fd_ + 1, &rfds, nullptr, nullptr, &tv);
            if (sel <= 0) {
                continue;
            }
            int fd = ::accept(listen_fd_, nullptr, nullptr);
            if (fd < 0) {
                continue;
            }
            const int idx = ++conn_count_;
            handleClient(fd, idx);
            ::close(fd);
        }
    }

    void handleClient(int fd, int conn_index)
    {
        const std::string salt = "TeStSaLt12345678";
        if (!sendStr(fd, salt + "\n")) {
            return;
        }
        char reply[42] = {};
        if (!recvExact(fd, reply, 41, 2000)) {
            return;
        }
        const std::string got_hex(reply, 40);
        const std::string expected = protocol::xdrTcpAuthHash(salt, password_);
        const bool auth_ok = (got_hex == expected);

        if (mode_ == Mode::StallAuth) {
            // Keep connection open after receiving auth hash without replying,
            // allowing client to test WaitAuth timeout and pre-Ready write blocking.
            char dummy[64];
            while (running_.load()) {
                fd_set rfds;
                FD_ZERO(&rfds);
                FD_SET(fd, &rfds);
                struct timeval tv {0, 30000};
                int sel = ::select(fd + 1, &rfds, nullptr, nullptr, &tv);
                if (sel < 0) {
                    break;
                }
                if (sel > 0) {
                    ssize_t n = ::recv(fd, dummy, sizeof(dummy), 0);
                    if (n <= 0) {
                        break;
                    }
                    if (std::string(dummy, static_cast<size_t>(n)).find('T') != std::string::npos) {
                        saw_tune_.store(true);
                    }
                }
            }
            return;
        }
        if (mode_ == Mode::AuthFail || (!auth_ok && mode_ != Mode::GuestReadOnly &&
                                        mode_ != Mode::GuestIdleNoAuth)) {
            (void)sendStr(fd, "a0\n");
            return;
        }
        if (mode_ == Mode::GuestIdleNoAuth) {
            (void)sendStr(fd, "a1\n");
            (void)sendStr(fd, "o0,1\n");
        } else if (mode_ == Mode::GuestReadOnly) {
            (void)sendStr(fd, "a1\n");
            (void)sendStr(fd, "T98500\n");
            (void)sendStr(fd, "o1,1\n");
        } else {
            (void)sendStr(fd, "o1,0\n");
        }

        std::string rx;
        char ch_buf[128];
        int rx_lines = 0;
        while (running_.load()) {
            fd_set rfds;
            FD_ZERO(&rfds);
            FD_SET(fd, &rfds);
            struct timeval tv {0, 40000};
            int sel = ::select(fd + 1, &rfds, nullptr, nullptr, &tv);
            if (sel < 0) {
                break;
            }
            if (sel == 0) {
                if (mode_ == Mode::DropFirstThenOk && conn_index == 1 && rx_lines >= 1) {
                    // Drop the first connection abruptly to trigger auto-reconnect.
                    break;
                }
                continue;
            }
            ssize_t n = ::recv(fd, ch_buf, sizeof(ch_buf), 0);
            if (n <= 0) {
                break;
            }
            rx.append(ch_buf, static_cast<size_t>(n));
            size_t nl = 0;
            while ((nl = rx.find('\n')) != std::string::npos) {
                std::string line = rx.substr(0, nl);
                rx.erase(0, nl + 1);
                if (!line.empty() && line.back() == '\r') {
                    line.pop_back();
                }
                ++rx_lines;
                if (line == "x") {
                    if (mode_ == Mode::StandardXdrNoCap) {
                        (void)sendStr(fd, "OK\nT87500\nSs42.5,4,2,114\n\n");
                    } else {
                        (void)sendStr(fd, "OK\nT87500\nSs55.0,4,2,114\n");
                    }
                } else if (line == "@CAP") {
                    if (mode_ != Mode::StandardXdrNoCap) {
                        (void)sendStr(
                            fd,
                            "@CAP,proto=1,fw=3.0.0,board=mock,chip=TEF6686,patch=205,rtc=none\n"
                            "@CAP,rx,bands=fm|lw|mw|sw|air,demod=wfm|am|usb|lsb,am_flt=14,fm_flt=5\n"
                            "@CAP,sig,i2s=1,fs=48000,paths=af\n"
                            "@CAP,net,http_port=0\n"
                            "@CAP,END\n");
                    }
                } else if (line == "X") {
                    saw_x_.store(true);
                    return;
                } else if (!line.empty() && line[0] == 'T') {
                    saw_tune_.store(true);
                    (void)sendStr(fd, line + "\n");
                }
            }
        }
    }

    Mode mode_;
    std::string password_;
    int listen_fd_ = -1;
    uint16_t port_ = 0;
    std::atomic<bool> running_ {false};
    std::atomic<int> conn_count_ {0};
    std::atomic<bool> saw_x_ {false};
    std::atomic<bool> saw_tune_ {false};
    std::thread thread_;
};

void testXdrTcpMockServerScenarios()
{
    // 1. Normal auth + online count o1,0 + log redaction + graceful 'X' on disconnect.
    {
        MockXdrTcpServer srv(MockXdrTcpServer::Mode::AuthOk, "mySecretPass!");
        check(srv.start(), "MockXdrTcpServer AuthOk started");
        engine::RadioController ctrl;
        engine::TcpConnectOptions opts;
        opts.host = "127.0.0.1";
        opts.port = srv.port();
        opts.password = "mySecretPass!";
        opts.auto_reconnect = false;
        check(ctrl.connectTcp(opts), "connectTcp async starts immediately");

        const bool ready = waitUntil([&]() {
            auto s = ctrl.snapshot();
            return s.session_ready && s.online_auth == 1 && s.has_capabilities;
        });
        auto snap = ctrl.snapshot();
        check(ready, "XDR TCP AuthOk reaches Ready + o1,0 + @CAP");
        check(snap.transport_kind == engine::TransportKind::XdrTcp &&
                  snap.conn_phase == engine::ConnectionPhase::Ready &&
                  snap.auth_role == engine::AuthRole::Owner &&
                  snap.rtt_ms >= 0 && snap.freq_khz == 87500,
              "XDR TCP AuthOk state fields populated");

        // Verify password and full SHA-1 response never leak into logs.
        const std::string expected_hash =
            protocol::xdrTcpAuthHash("TeStSaLt12345678", "mySecretPass!");
        bool leaked = false;
        for (const auto& entry : ctrl.logs()) {
            if (entry.text.find("mySecretPass!") != std::string::npos ||
                entry.text.find(expected_hash) != std::string::npos) {
                leaked = true;
            }
        }
        check(!leaked, "XDR TCP logs strictly redact password and SHA-1 hash");

        check(ctrl.tune(101100), "XDR TCP Owner tune sends T101100");
        check(waitUntil([&]() { return ctrl.snapshot().freq_khz == 101100; }),
              "XDR TCP Owner tune echoed back");

        ctrl.disconnect();
        check(waitUntil([&]() { return srv.sawGracefulX(); }, 500),
              "XDR TCP disconnect sends graceful X command");
    }

    // 2. Wrong password -> a0 -> AuthFailed circuit breaker (no reconnect loop).
    {
        MockXdrTcpServer srv(MockXdrTcpServer::Mode::AuthFail, "rightPass");
        check(srv.start(), "MockXdrTcpServer AuthFail started");
        engine::RadioController ctrl;
        engine::TcpConnectOptions opts;
        opts.host = "127.0.0.1";
        opts.port = srv.port();
        opts.password = "wrongPass";
        opts.auto_reconnect = true;
        opts.initial_reconnect_ms = 50;
        check(ctrl.connectTcp(opts), "connectTcp wrong password starts");
        check(waitUntil([&]() {
                  return ctrl.snapshot().conn_phase == engine::ConnectionPhase::AuthFailed;
              }),
              "XDR TCP a0 transitions to AuthFailed");
        std::this_thread::sleep_for(std::chrono::milliseconds(160));
        check(srv.connections() == 1 &&
                  ctrl.snapshot().conn_phase == engine::ConnectionPhase::AuthFailed,
              "XDR TCP AuthFailed trips circuit breaker without reconnect loop");
        ctrl.disconnect();
    }

    // 3. Guest mode (a1 + o1,1) -> read-only blocks write commands.
    {
        MockXdrTcpServer srv(MockXdrTcpServer::Mode::GuestReadOnly, "rightPass");
        check(srv.start(), "MockXdrTcpServer Guest started");
        engine::RadioController ctrl;
        engine::TcpConnectOptions opts;
        opts.host = "127.0.0.1";
        opts.port = srv.port();
        opts.guest_only = true;
        opts.auto_reconnect = false;
        check(ctrl.connectTcp(opts), "connectTcp guest starts");
        check(waitUntil([&]() {
                  auto s = ctrl.snapshot();
                  return s.session_ready && s.auth_role == engine::AuthRole::Guest &&
                         s.protocol_mode == protocol::ProtocolMode::StandardXdr &&
                         s.online_auth == 1 && s.online_guest == 1 && s.freq_khz == 98500;
              }),
              "XDR TCP a1 guest enters Ready read-only (StandardXdr) with state + o1,1");
        check(!ctrl.tune(103900), "XDR TCP guest blocks tune write command");
        check(!ctrl.startScan(87500, 108000, 100, 0, false),
              "XDR TCP guest blocks startScan");
        check(!ctrl.snapshot().scan_active,
              "XDR TCP guest startScan rejection keeps scan_active false");
        std::this_thread::sleep_for(std::chrono::milliseconds(80));
        check(!srv.sawTuneCommand(), "XDR TCP guest never transmits tune over wire");
        ctrl.disconnect();
    }

    // 3b. TCP Standard XDR mode (no @CAP reply + double-newline S frame) falls back after 400ms.
    {
        MockXdrTcpServer srv(MockXdrTcpServer::Mode::StandardXdrNoCap, "pw123");
        check(srv.start(), "MockXdrTcpServer StandardXdrNoCap started");
        engine::RadioController ctrl;
        engine::TcpConnectOptions opts;
        opts.host = "127.0.0.1";
        opts.port = srv.port();
        opts.password = "pw123";
        opts.auto_reconnect = false;
        check(ctrl.connectTcp(opts), "connectTcp StandardXdrNoCap starts");
        check(waitUntil([&]() {
                  auto s = ctrl.snapshot();
                  return s.session_ready &&
                         s.protocol_mode == protocol::ProtocolMode::StandardXdr &&
                         s.has_level && std::fabs(s.level_dbf - 42.5) < 1e-6;
              }, 1200),
              "TCP 400ms @CAP timeout enters StandardXdr and tolerates double-newline S frames");
        ctrl.disconnect();
    }

    // 4. Abrupt server disconnect -> exponential backoff auto-reconnect recovers Ready.
    {
        MockXdrTcpServer srv(MockXdrTcpServer::Mode::DropFirstThenOk, "pw123");
        check(srv.start(), "MockXdrTcpServer DropFirstThenOk started");
        engine::RadioController ctrl;
        engine::TcpConnectOptions opts;
        opts.host = "127.0.0.1";
        opts.port = srv.port();
        opts.password = "pw123";
        opts.auto_reconnect = true;
        opts.initial_reconnect_ms = 60;
        opts.max_reconnect_ms = 240;
        check(ctrl.connectTcp(opts), "connectTcp auto-reconnect starts");
        check(waitUntil([&]() {
                  auto s = ctrl.snapshot();
                  return srv.connections() >= 2 && s.session_ready &&
                         s.conn_phase == engine::ConnectionPhase::Ready;
              }, 3000),
              "XDR TCP auto-reconnect recovers Ready after abrupt drop");
        ctrl.disconnect();
    }

    // 5. WaitAuth blocks pre-Ready write commands and times out cleanly.
    {
        MockXdrTcpServer srv(MockXdrTcpServer::Mode::StallAuth, "pw123");
        check(srv.start(), "MockXdrTcpServer StallAuth started");
        engine::RadioController ctrl;
        engine::TcpConnectOptions opts;
        opts.host = "127.0.0.1";
        opts.port = srv.port();
        opts.password = "pw123";
        opts.auto_reconnect = false;
        opts.connect_timeout_ms = 260;
        check(ctrl.connectTcp(opts), "connectTcp StallAuth starts");
        check(waitUntil([&]() {
                  return ctrl.snapshot().conn_phase == engine::ConnectionPhase::Authenticating;
              }, 800),
              "XDR TCP enters Authenticating while waiting for auth response");
        check(!ctrl.tune(99900), "XDR TCP blocks tune command during Authenticating phase");
        check(!srv.sawTuneCommand(), "XDR TCP never transmits pre-Ready tune");
        check(waitUntil([&]() {
                  auto s = ctrl.snapshot();
                  return s.conn_phase == engine::ConnectionPhase::Disconnected &&
                         s.last_error.find("timed out") != std::string::npos;
              }, 1500),
              "XDR TCP WaitAuth timeout exits cleanly instead of hanging forever");
        ctrl.disconnect();
    }

    // 6. Idle Guest with 0 authenticated owners (o0,1) exempt from stall reconnect loop.
    {
        MockXdrTcpServer srv(MockXdrTcpServer::Mode::GuestIdleNoAuth, "pw123");
        check(srv.start(), "MockXdrTcpServer GuestIdleNoAuth started");
        engine::RadioController ctrl;
        engine::TcpConnectOptions opts;
        opts.host = "127.0.0.1";
        opts.port = srv.port();
        opts.guest_only = true;
        opts.auto_reconnect = true;
        opts.stall_timeout_ms = 180;
        opts.initial_reconnect_ms = 50;
        check(ctrl.connectTcp(opts), "connectTcp GuestIdleNoAuth starts");
        check(waitUntil([&]() {
                  auto s = ctrl.snapshot();
                  return s.conn_phase == engine::ConnectionPhase::Ready &&
                         s.auth_role == engine::AuthRole::Guest && s.online_auth == 0 &&
                         s.online_guest == 1;
              }, 1000),
              "XDR TCP GuestIdleNoAuth reaches Ready with o0,1");
        std::this_thread::sleep_for(std::chrono::milliseconds(420));
        auto snap = ctrl.snapshot();
        check(srv.connections() == 1 && snap.conn_phase == engine::ConnectionPhase::Ready,
              "XDR TCP idle guest with 0 owners stays Ready without stall reconnect loop");
        ctrl.disconnect();
    }

    // 7. Sensitive NP,/WF, commands are redacted in controller logs.
    {
        MockXdrTcpServer srv(MockXdrTcpServer::Mode::AuthOk, "pw123");
        check(srv.start(), "MockXdrTcpServer LogRedact started");
        engine::RadioController ctrl;
        engine::TcpConnectOptions opts;
        opts.host = "127.0.0.1";
        opts.port = srv.port();
        opts.password = "pw123";
        opts.auto_reconnect = false;
        check(ctrl.connectTcp(opts), "connectTcp LogRedact starts");
        check(waitUntil([&]() { return ctrl.snapshot().session_ready; }, 1000),
              "LogRedact reaches Ready");
        (void)ctrl.sendRaw("NP,UltraSecretAdmin99");
        (void)ctrl.sendRaw("WF,HomeSSID,SuperSecretWifiKey!");
        bool secret_leaked = false;
        for (const auto& entry : ctrl.logs()) {
            if (entry.text.find("UltraSecretAdmin99") != std::string::npos ||
                entry.text.find("SuperSecretWifiKey!") != std::string::npos) {
                secret_leaked = true;
            }
        }
        check(!secret_leaked, "NP,/WF, commands redact credentials in logs");
        ctrl.disconnect();
    }

    // 8. Concurrent requestStop / connectTcp / disconnect stress test (no UB / deadlock).
    {
        MockXdrTcpServer srv(MockXdrTcpServer::Mode::AuthOk, "pw123");
        check(srv.start(), "MockXdrTcpServer ConcurrentLifecycle started");
        engine::RadioController ctrl;
        engine::TcpConnectOptions opts;
        opts.host = "127.0.0.1";
        opts.port = srv.port();
        opts.password = "pw123";
        opts.auto_reconnect = true;
        opts.initial_reconnect_ms = 30;

        std::thread stopper([&]() {
            for (int i = 0; i < 20; ++i) {
                ctrl.requestStop();
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
        });
        std::thread disconnector([&]() {
            for (int i = 0; i < 10; ++i) {
                ctrl.disconnect();
                std::this_thread::sleep_for(std::chrono::milliseconds(9));
            }
        });
        for (int i = 0; i < 8; ++i) {
            (void)ctrl.connectTcp(opts);
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        stopper.join();
        disconnector.join();
        ctrl.disconnect();
        check(ctrl.snapshot().conn_phase == engine::ConnectionPhase::Disconnected,
              "Concurrent requestStop/connectTcp/disconnect settles cleanly in Disconnected");
    }
}
#endif

void testUtf8Sanitization()
{
    // Valid ASCII and multi-byte UTF-8 remain untouched.
    const std::string valid = "FM 103.9 MHz \xE4\xB8\xAD\xE6\x96\x87 \xF0\x9F\x93\xBB";
    check(protocol::sanitizeUtf8(valid) == valid, "sanitizeUtf8 preserves valid ASCII/CJK/emoji");

    // Embedded NUL and invalid single bytes replaced with '?'.
    std::string with_nul = "AB";
    with_nul.push_back('\0');
    with_nul += "CD";
    check(protocol::sanitizeUtf8(with_nul) == "AB?CD", "sanitizeUtf8 replaces embedded NUL");

    const std::string bad_bytes = std::string("X") + '\x80' + '\xFF' + "Y";
    check(protocol::sanitizeUtf8(bad_bytes) == "X??Y",
          "sanitizeUtf8 replaces lone continuation and 0xFF bytes");

    // Overlong encoding (0xC0 0xAF) and UTF-16 surrogate (0xED 0xA0 0x80) replaced.
    const std::string overlong = "\xC0\xAF";
    check(protocol::sanitizeUtf8(overlong) == "??", "sanitizeUtf8 rejects overlong UTF-8");

    const std::string surrogate = "\xED\xA0\x80";
    check(protocol::sanitizeUtf8(surrogate) == "???", "sanitizeUtf8 rejects UTF-16 surrogates");

    // Truncated 3-byte sequence at end.
    const std::string truncated = "OK\xE4\xB8";
    check(protocol::sanitizeUtf8(truncated) == "OK??", "sanitizeUtf8 replaces truncated sequence");

    // utf8ToUtf16: 4-byte emoji (U+1F4FB 📻) encodes to valid UTF-16 surrogate pair (0xD83D 0xDCFB),
    // preventing Android CheckJNI NewStringUTF abort on 0xF0..0xF4 bytes.
    const std::string emoji_mix = "A\xE4\xB8\xAD\xF0\x9F\x93\xBB";
    const std::vector<uint16_t> u16 = protocol::utf8ToUtf16(emoji_mix);
    check(u16.size() == 4 && u16[0] == 0x0041U && u16[1] == 0x4E2DU && u16[2] == 0xD83DU &&
              u16[3] == 0xDCFBU,
          "utf8ToUtf16 encodes ASCII + CJK + 4-byte emoji to valid UTF-16 surrogate pair");

    // utf8ToUtf16: embedded NUL, invalid bytes, overlong, and surrogate bytes map to U+FFFD.
    std::string corrupt_u16 = "Z";
    corrupt_u16.push_back('\0');
    corrupt_u16 += "\x80\xFF\xC0\xAF\xED\xA0\x80\xF0\x9F";
    const std::vector<uint16_t> u16_bad = protocol::utf8ToUtf16(corrupt_u16);
    bool all_repl = !u16_bad.empty() && u16_bad[0] == static_cast<uint16_t>('Z');
    for (size_t i = 1; i < u16_bad.size(); ++i) {
        if (u16_bad[i] != 0xFFFDU) {
            all_repl = false;
        }
    }
    check(all_repl && u16_bad.size() == 11,
          "utf8ToUtf16 maps NUL/invalid/overlong/surrogate/truncated bytes to U+FFFD");
}

void testUpdateChecker()
{
    // Semantic version comparisons (stable, beta, rc, prefixes, invalid input).
    check(engine::compareSemVer("v0.2.0", "0.1.9") > 0, "SemVer v0.2.0 > 0.1.9");
    check(engine::compareSemVer("0.2.0", "v0.2.0") == 0, "SemVer 0.2.0 == v0.2.0");
    check(engine::compareSemVer("0.2.0", "0.2.0-beta.2") > 0, "SemVer stable > beta");
    check(engine::compareSemVer("0.2.0-beta.2", "0.2.0-beta.1") > 0,
          "SemVer beta.2 > beta.1");
    check(engine::compareSemVer("0.2.0-beta.10", "0.2.0-beta.2") > 0,
          "SemVer beta.10 > beta.2 numeric");
    check(engine::compareSemVer("0.2.0-rc.1", "0.2.0-beta.9") > 0,
          "SemVer rc > beta");
    check(engine::compareSemVer("0.2.0", "0.2.0-debug") == 0,
          "SemVer ignores -debug build suffix");
    check(engine::compareSemVer("0.1.0", "not-a-version") > 0,
          "SemVer valid version > garbage");
    check(engine::compareSemVer("garbage", "") == 0,
          "SemVer two invalid strings safely compare equal");
    check(!engine::parseSemVer("1.2.3.4").valid, "SemVer rejects 4-part version");

    // Official release URL whitelist (exact prefix boundary & traversal defense).
    check(engine::isOfficialReleaseUrl("https://github.com/wwek/tef-deck/releases"),
          "Accepts exact GitHub releases URL");
    check(engine::isOfficialReleaseUrl("https://github.com/wwek/tef-deck/releases/tag/v0.2.0"),
          "Accepts official GitHub release tag URL");
    check(engine::isOfficialReleaseUrl(
              "https://github.com/wwek/tef-deck/releases/download/v0.2.0/tef-deck-0.2.0-macos-arm64.zip"),
          "Accepts official GitHub release asset URL");
    check(engine::isOfficialReleaseUrl("https://api.github.com/repos/wwek/tef-deck/releases"),
          "Accepts exact GitHub Releases API URL");
    check(!engine::isOfficialReleaseUrl("https://api.github.com/repos/wwek/tef-deck/readme"),
          "Rejects non-releases GitHub API path under /r");
    check(!engine::isOfficialReleaseUrl("https://api.github.com/repos/wwek/tef-deck/releases2"),
          "Rejects lookalike /releases2 prefix");
    check(!engine::isOfficialReleaseUrl("https://github.com/wwek/tef-deck.evil.com/releases/tag/v1"),
          "Rejects spoofing repo prefix");
    check(!engine::isOfficialReleaseUrl(
              "https://github.com/wwek/tef-deck/releases/../../../attacker/evil/releases/download/v1/a.zip"),
          "Rejects .. path traversal");
    check(!engine::isOfficialReleaseUrl(
              "https://github.com/wwek/tef-deck/releases/%2e%2e/evil"),
          "Rejects lowercase percent-encoded %2e%2e traversal");
    check(!engine::isOfficialReleaseUrl(
              "https://github.com/wwek/tef-deck/releases/%2E%2E/%2Fevil"),
          "Rejects uppercase percent-encoded traversal");
    check(!engine::isOfficialReleaseUrl(
              "https://github.com/wwek/tef-deck/releases/tag\\v0.2.0"),
          "Rejects backslash in URL");
    check(!engine::isOfficialReleaseUrl(
              "https://github.com/wwek/tef-deck/releases/%5cevil"),
          "Rejects encoded backslash %5c");
    check(!engine::isOfficialReleaseUrl(
              "https://github.com/wwek/tef-deck/releases/tag/v1@evil.com"),
          "Rejects @ character in URL");
    check(!engine::isOfficialReleaseUrl(
              "https://github.com/wwek/tef-deck/releases/tag/v1?x=1"),
          "Rejects query string in official URL");
    check(!engine::isOfficialReleaseUrl(
              "https://github.com/wwek/tef-deck/releases/tag/v1#frag"),
          "Rejects fragment in official URL");
    check(!engine::isOfficialReleaseUrl("https://evil.example/wwek/tef-deck/releases/v0.2.0"),
          "Rejects non-GitHub URL");
    check(!engine::isOfficialReleaseUrl("http://github.com/wwek/tef-deck/releases/tag/v0.2.0"),
          "Rejects insecure HTTP URL");
    check(!engine::isOfficialReleaseUrl("https://github.com/wwek/tef-deck/releases/tag/v1;rm"),
          "Rejects URL with suspicious characters");
    check(!engine::isOfficialReleaseUrl("https://github.com/wwek/tef-deck/releases/tag/v1 \"x"),
          "Rejects URL with spaces or quotes");

    // Platform asset selection & fallback to html_url.
    const std::string sample_json = R"({
        "tag_name": "v0.2.0",
        "draft": false,
        "prerelease": false,
        "html_url": "https://github.com/wwek/tef-deck/releases/tag/v0.2.0",
        "body": "Release notes here",
        "assets": [
            {"name": "SHA256SUMS.txt", "browser_download_url": "https://github.com/wwek/tef-deck/releases/download/v0.2.0/SHA256SUMS.txt", "size": 512},
            {"name": "tef-deck-0.2.0-macos-arm64.zip", "browser_download_url": "https://github.com/wwek/tef-deck/releases/download/v0.2.0/tef-deck-0.2.0-macos-arm64.zip", "size": 2000000},
            {"name": "tef-deck-0.2.0-windows-x64.zip", "browser_download_url": "https://github.com/wwek/tef-deck/releases/download/v0.2.0/tef-deck-0.2.0-windows-x64.zip", "size": 3000000},
            {"name": "tef-deck-0.2.0-linux-x86_64.tar.gz", "browser_download_url": "https://github.com/wwek/tef-deck/releases/download/v0.2.0/tef-deck-0.2.0-linux-x86_64.tar.gz", "size": 2500000},
            {"name": "tef-deck-0.2.0-android-arm64-v8a.apk", "browser_download_url": "https://github.com/wwek/tef-deck/releases/download/v0.2.0/tef-deck-0.2.0-android-arm64-v8a.apk", "size": 9000000},
            {"name": "evil.dmg", "browser_download_url": "https://evil.example/evil.dmg", "size": 100}
        ]
    })";

    engine::ReleaseInfo mac_rel, win_rel, lin_rel, and_rel;
    check(engine::parseLatestReleaseJson(sample_json, engine::TargetPlatform::MacOS, &mac_rel) &&
              mac_rel.asset_name == "tef-deck-0.2.0-macos-arm64.zip",
          "Selects macOS asset and ignores untrusted host");
    check(engine::parseLatestReleaseJson(sample_json, engine::TargetPlatform::Windows, &win_rel) &&
              win_rel.asset_name == "tef-deck-0.2.0-windows-x64.zip",
          "Selects Windows asset");
    check(engine::parseLatestReleaseJson(sample_json, engine::TargetPlatform::Linux, &lin_rel) &&
              lin_rel.asset_name == "tef-deck-0.2.0-linux-x86_64.tar.gz",
          "Selects Linux asset");
    check(engine::parseLatestReleaseJson(sample_json, engine::TargetPlatform::Android, &and_rel) &&
              and_rel.asset_name == "tef-deck-0.2.0-android-arm64-v8a.apk",
          "Selects Android APK asset");

    // Fallback to html_url when no matching platform asset exists.
    const std::string no_assets_json = R"({
        "tag_name": "v0.3.0",
        "draft": false,
        "html_url": "https://github.com/wwek/tef-deck/releases/tag/v0.3.0",
        "assets": []
    })";
    engine::ReleaseInfo fb_rel;
    check(engine::parseLatestReleaseJson(no_assets_json, engine::TargetPlatform::MacOS, &fb_rel) &&
              fb_rel.asset_name.empty() &&
              fb_rel.download_url == "https://github.com/wwek/tef-deck/releases/tag/v0.3.0",
          "Falls back to html_url when no matching asset");

    // Rejects draft and malformed JSON.
    check(!engine::parseLatestReleaseJson(R"({"tag_name":"v0.9.0","draft":true})",
                                          engine::TargetPlatform::MacOS, &fb_rel),
          "Rejects draft release");
    check(!engine::parseLatestReleaseJson("not-json", engine::TargetPlatform::MacOS, &fb_rel),
          "Rejects invalid JSON");

    // 24h throttle & skipped_version policy.
    engine::UpdatePrefs prefs;
    prefs.auto_check_updates = true;
    prefs.last_check_epoch = 100000;
    check(!engine::shouldAutoCheckUpdates(prefs, 100000 + 3600),
          "24h throttle blocks auto-check within 1 hour");
    check(engine::shouldAutoCheckUpdates(prefs, 100000 + 86400),
          "24h throttle allows auto-check at 24 hours");
    prefs.auto_check_updates = false;
    check(!engine::shouldAutoCheckUpdates(prefs, 100000 + 200000),
          "Disabled auto_check_updates never triggers auto-check");

    prefs.auto_check_updates = true;
    prefs.skipped_version = "0.2.0";
    check(!engine::shouldNotifyUpdate("0.1.0", mac_rel, prefs, false),
          "Auto-check honors skipped_version");
    check(engine::shouldNotifyUpdate("0.1.0", mac_rel, prefs, true),
          "Manual check surfaces skipped_version when newer");
    check(!engine::shouldNotifyUpdate("0.2.0", mac_rel, prefs, true),
          "Does not notify when already on same version");

    // Mirror template ({url}, {urlenc}, base append) & HTTPS enforcement.
    const std::string official_api = engine::kLatestReleaseApiUrl;
    check(engine::isOfficialReleaseUrl(official_api), "Accepts official GitHub API URL");
    check(engine::buildMirrorUrl("https://mirror.example/{url}", official_api) ==
              ("https://mirror.example/" + official_api),
          "Mirror {url} template substitutes official URL");
    check(engine::buildMirrorUrl("https://mirror.example/proxy", official_api) ==
              ("https://mirror.example/proxy/" + official_api),
          "Mirror base URL appends official URL");
    const std::string enc =
        engine::buildMirrorUrl("https://mirror.example/get?u={urlenc}", official_api);
    check(enc.rfind("https://mirror.example/get?u=https%3A%2F%2Fapi.github.com", 0) == 0,
          "Mirror {urlenc} template percent-encodes official URL");
    check(engine::buildMirrorUrl("http://mirror.example/{url}", official_api).empty(),
          "Mirror rejects non-HTTPS template");
    check(engine::buildMirrorUrl("https://{url}", official_api).empty(),
          "Mirror rejects placeholder in authority");
    check(engine::buildMirrorUrl("https://user@mirror.example/{url}", official_api).empty(),
          "Mirror rejects userinfo @ in authority");
    check(engine::buildMirrorUrl("https://mirror.example/{url}/{url}/{url}", official_api).empty(),
          "Mirror rejects excessive placeholder expansion");
    check(engine::buildMirrorUrl("https://mirror.example/{url}", "https://evil.example/x").empty(),
          "Mirror rejects non-official target URL");

    // SHA-256 vector, SHA256SUMS.txt parsing & digest conflict detection.
    const std::string abc_sha =
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
    check(engine::sha256Hex("abc") == abc_sha, "SHA-256 matches FIPS 180-4 test vector");
    const std::string h1(64, 'a');
    const std::string h2(64, 'B');
    const std::string sums =
        h1 + "  tef-deck-0.2.0-macos-arm64.zip\r\n" + h2 + " *other.zip\n" +
        std::string(63, 'c') + "  short.bin\n";
    check(engine::checksumForAsset(sums, "tef-deck-0.2.0-macos-arm64.zip") == h1,
          "checksumForAsset parses standard two-space SHA256SUMS entry");
    check(engine::checksumForAsset(sums, "other.zip") == std::string(64, 'b'),
          "checksumForAsset parses binary-mode *filename and lowercases hex");
    check(engine::checksumForAsset(sums, "short.bin").empty() &&
              engine::checksumForAsset(sums, "macos-arm64.zip").empty(),
          "checksumForAsset rejects short hash and partial filename match");
    std::string resolved;
    check(engine::resolveExpectedChecksum(sums, "tef-deck-0.2.0-macos-arm64.zip",
                                          "sha256:" + h1, &resolved) &&
              resolved == h1,
          "resolveExpectedChecksum accepts matching SHA256SUMS and API digest");
    check(!engine::resolveExpectedChecksum(sums, "tef-deck-0.2.0-macos-arm64.zip",
                                           "sha256:" + std::string(64, 'd'), &resolved),
          "resolveExpectedChecksum refuses conflicting SHA256SUMS and API digest");
    check(mac_rel.sha256sums_url ==
              "https://github.com/wwek/tef-deck/releases/download/v0.2.0/SHA256SUMS.txt",
          "parseLatestReleaseJson extracts official SHA256SUMS.txt URL");
}

void testRadioMap()
{
    // Maidenhead grid validation and round-trip.
    check(engine::isValidMaidenhead("PM01"), "Accepts 4-char Maidenhead PM01");
    check(engine::isValidMaidenhead("om91ab"), "Accepts lowercase 6-char Maidenhead om91ab");
    check(!engine::isValidMaidenhead("RR73"), "Rejects FT8 RR73 token as Maidenhead grid");
    check(!engine::isValidMaidenhead("ZZ99"), "Rejects out-of-range Maidenhead field ZZ99");

    double lat = 0.0, lon = 0.0;
    check(engine::maidenheadToLatLon("OM89", &lat, &lon) &&
              std::fabs(lat - 39.5) < 0.01 && std::fabs(lon - 117.0) < 0.01,
          "Converts OM89 to center lat/lon");
    const std::string back = engine::latLonToMaidenhead(31.23, 121.47, 6);
    check(back.size() == 6 && back.rfind("PM01", 0) == 0,
          "Converts Shanghai coordinates to PM01xx Maidenhead grid");

    // Great-circle distance & bearing (Beijing OM89 -> Tokyo PM95 ~ 2100 km, east-southeast).
    double bj_lat = 0.0, bj_lon = 0.0, ty_lat = 0.0, ty_lon = 0.0;
    engine::maidenheadToLatLon("OM89", &bj_lat, &bj_lon);
    engine::maidenheadToLatLon("PM95", &ty_lat, &ty_lon);
    const double dist = engine::greatCircleDistanceKm(bj_lat, bj_lon, ty_lat, ty_lon);
    const double brg = engine::greatCircleBearingDeg(bj_lat, bj_lon, ty_lat, ty_lon);
    check(dist > 1800.0 && dist < 2400.0, "Great-circle distance OM89->PM95 in plausible range");
    check(brg > 85.0 && brg < 120.0, "Great-circle bearing OM89->PM95 points east-southeast");

    // Antimeridian great-circle split (Tokyo -> San Francisco).
    const auto chains = engine::sampleGreatCirclePath(35.7, 139.7, 37.8, -122.4, 32);
    check(chains.size() >= 2, "Great-circle path splits cleanly across antimeridian");

    // Solar terminator (Grayline) curve.
    const auto term = engine::computeSolarTerminator(1700000000LL, 36);
    check(term.curve.size() == 37 && std::fabs(term.subsolar_lat) <= 23.6,
          "Solar terminator produces valid curve and declination");

    // Natural coastline compliance check: includes Mainland China, Taiwan Island, Hainan Island;
    // valid lat/lon bounds; zero political borders.
    const auto& coasts = engine::naturalCoastlines();
    bool has_mainland = false, has_taiwan = false, has_hainan = false;
    bool all_bounds_ok = true;
    for (const auto& f : coasts) {
        const std::string id(f.id);
        if (id == "eurasia_mainland") has_mainland = true;
        if (id == "china_taiwan_island") has_taiwan = (f.count >= 12);
        if (id == "china_hainan_island") has_hainan = (f.count >= 10);
        for (size_t i = 0; i < f.count; ++i) {
            if (f.points[i].lat < -90.0 || f.points[i].lat > 90.0 ||
                f.points[i].lon < -180.0 || f.points[i].lon > 180.0) {
                all_bounds_ok = false;
            }
        }
    }
    check(has_mainland && has_taiwan && has_hainan && all_bounds_ok,
          "Natural coastlines include Mainland China, Taiwan Island, Hainan Island with valid coords");

    // RadioMapStore ingestion for FT8, WSPR, and APRS (position, track, weather, message).
    engine::RadioMapStore store;
    check(store.setHomeGrid("PM01"), "Sets home QTH Maidenhead grid");

    decode::Ft8Message ft8;
    ft8.from = "JA1ABC";
    ft8.grid = "PM95";
    ft8.db = -8.0f;
    ft8.text = "CQ JA1ABC PM95";
    check(store.ingestFt8(ft8, 14074000ULL, 1700000000000ULL), "Ingests FT8 message into map");

    decode::WsprResult wspr;
    wspr.callsign = "BA1AA";
    wspr.locator = "OM89";
    wspr.power_dbm = 23;
    wspr.snr_est_db = -14.0;
    check(store.ingestWspr(wspr, 7038600ULL, 1700000005000ULL), "Ingests WSPR spot into map");

    decode::AprsPacket aprs;
    aprs.src = "BH7IHB-9";
    aprs.dest = "APRS";
    aprs.has_position = true;
    aprs.position.lat = 23.1291;
    aprs.position.lon = 113.2644;
    aprs.position.comment = "Guangzhou Mobile";
    aprs.position.has_weather = true;
    aprs.position.weather.has_temp_f = true;
    aprs.position.weather.temp_f = 77;
    aprs.position.weather.has_humidity = true;
    aprs.position.weather.humidity = 65;
    aprs.position.weather.has_pressure_hpa = true;
    aprs.position.weather.pressure_hpa = 1012.5;
    aprs.has_message = true;
    aprs.message.from = "BH7IHB-9";
    aprs.message.to = "BA1AA";
    aprs.message.text = "73 via TEF Deck";
    check(store.ingestAprs(aprs, 144640000ULL, 1700000010000ULL), "Ingests APRS position/wx/msg");

    // Second moved APRS packet extends station track.
    aprs.position.lat = 23.2291;
    aprs.has_message = false;
    check(store.ingestAprs(aprs, 144640000ULL, 1700000020000ULL), "Updates APRS station track");

    const auto snap = store.snapshot();
    check(snap.contacts.size() == 4, "Map snapshot contains FT8, WSPR, and APRS contacts");
    check(snap.aprs_stations.size() == 1 && snap.aprs_stations[0].track.size() == 2 &&
              snap.aprs_stations[0].weather.has_temp_c &&
              std::fabs(snap.aprs_stations[0].weather.temp_c - 25.0) < 0.2,
          "APRS station tracks trail points and converts weather F->C");
    check(snap.aprs_messages.size() == 1 && snap.aprs_messages[0].text == "73 via TEF Deck",
          "APRS messages recorded in map snapshot");
}

void testDecodeLogExporterAndAlerts()
{
    // CSV RFC 4180 + OWASP formula injection protection.
    check(engine::escapeCsvFieldSafe("=cmd|'/C calc'!A0") == "'=cmd|'/C calc'!A0",
          "CSV escapes leading = formula injection");
    check(engine::escapeCsvFieldSafe("+SUM(A1:A2)") == "'+SUM(A1:A2)",
          "CSV escapes leading + formula injection");
    check(engine::escapeCsvFieldSafe("-1+1") == "'-1+1",
          "CSV escapes leading - formula injection");
    check(engine::escapeCsvFieldSafe("@HYPERLINK(\"x\")") == "\"'@HYPERLINK(\"\"x\"\")\"",
          "CSV escapes leading @ formula and doubles inner quotes");
    check(engine::escapeCsvFieldSafe("  =2+2") == "'  =2+2",
          "CSV escapes formula trigger after leading spaces");
    check(engine::escapeCsvFieldSafe("\t=1+1") == "'\t=1+1",
          "CSV escapes leading tab formula injection");
    check(engine::escapeCsvFieldSafe("\r=1+1") == "\"'\n=1+1\"",
          "CSV normalizes CR and escapes leading carriage-return formula injection");
    check(engine::escapeCsvFieldSafe("\n=1+1") == "\"'\n=1+1\"",
          "CSV escapes leading newline formula injection");
    check(engine::escapeCsvFieldSafe("\r\n=1+1") == "\"'\n=1+1\"",
          "CSV normalizes CRLF and escapes leading formula injection");
    check(engine::escapeCsvFieldSafe(" \n+SUM(A1)") == "\"' \n+SUM(A1)\"",
          "CSV escapes formula trigger after mixed whitespace");
    check(engine::escapeCsvFieldSafe("hello, world") == "\"hello, world\"",
          "CSV quotes fields containing commas");

    // Keyword & NAVTEX B2 urgent alert detection.
    engine::DecodeAlertConfig cfg;
    cfg.keywords_csv = "mayday, typhoon , ba1aa";
    cfg.navtex_urgent_alert = true;
    const auto m1 = engine::evaluateDecodeAlert("CW", "CQ DE BA1AA K", 0, cfg);
    check(m1.matched && m1.reason == "keyword:BA1AA", "Case-insensitive keyword alert matches");
    const auto m2 = engine::evaluateDecodeAlert("NAVTEX", "ZCZC QA12 GALE WARNING", 'A', cfg);
    check(m2.matched && m2.reason.find("B2=A") != std::string::npos,
          "NAVTEX B2=A navigational warning triggers alert");
    const auto m3 = engine::evaluateDecodeAlert("NAVTEX", "ZCZC QB05 STORM", 0, cfg);
    check(m3.matched && m3.reason.find("B2=B") != std::string::npos,
          "NAVTEX ZCZC B2=B auto-detected from text triggers alert");
    const auto m4 = engine::evaluateDecodeAlert("FT8", "CQ W1AW FN31", 0, cfg);
    check(!m4.matched, "Normal FT8 message does not false-trigger alert");

    // Store, TXT/CSV/JSON export, and atomic file write + auto-save throttling.
    engine::DecodeLogStore logs;
    logs.setAlertConfig(cfg);
    logs.addEntry("FT8", 14074000ULL, "=CQ BA1AA OM89", "BA1AA", "OM89", 0, 1700000000000ULL);
    logs.addEntry("NAVTEX", 518000ULL, "ZCZC QA01 NAV WARNING", "Q", "", 'A', 1700000005000ULL);
    check(logs.entryCount() == 2 && logs.alertCount() == 2,
          "DecodeLogStore tracks entries and alert count");

    const auto all = logs.entries();
    const std::string txt = engine::exportDecodeLogsTxt(all);
    const std::string csv = engine::exportDecodeLogsCsv(all);
    const std::string js = engine::exportDecodeLogsJson(all);
    check(txt.find("[ALERT ") != std::string::npos && txt.find("BA1AA") != std::string::npos,
          "TXT export includes alert markers and callsign");
    check(csv.find("'=CQ BA1AA OM89") != std::string::npos,
          "CSV export protects formula payload");
    check(js.find("\"dxcc_entity\"") != std::string::npos && js.find("\"FT8\"") != std::string::npos,
          "JSON export includes structured fields");

    // Non-UTF-8 raw bytes from radio text must never throw nlohmann::json::type_error.
    engine::DecodeLogStore bad_utf8_logs;
    bad_utf8_logs.addEntry("RTTY", 14080000ULL, std::string("\xFF\xFE=BAD\x80TEXT", 11),
                           std::string("DE\xC0\xAF"), "", 0, 1700000009000ULL);
    const std::string bad_js = engine::exportDecodeLogsJson(bad_utf8_logs.entries());
    check(!bad_js.empty() && bad_js.front() == '[' &&
              bad_js.find("\"RTTY\"") != std::string::npos,
          "JSON export safely replaces invalid UTF-8 bytes without throwing");

    const std::string tmp_csv = tempTestPath("tefdeck_test_decode_log.csv");
    std::string err;
    check(logs.exportNow(tmp_csv, engine::DecodeExportFormat::Csv, &err),
          "Atomic CSV export succeeds");
    std::remove(tmp_csv.c_str());

    engine::AutoSaveConfig as_cfg;
    as_cfg.enabled = true;
    as_cfg.interval_sec = 60;
    as_cfg.path = tempTestPath("tefdeck_test_autosave.json");
    as_cfg.format = engine::DecodeExportFormat::Json;
    logs.setAutoSaveConfig(as_cfg);
    check(logs.pollAutoSave(1000), "Auto-save triggers when dirty");
    check(!logs.pollAutoSave(1010), "Auto-save skips when no new entries");
    logs.addEntry("CW", 7020000ULL, "TEST", "", "", 0, 1700000010000ULL);
    check(!logs.pollAutoSave(1020), "Auto-save throttles within configured interval");
    check(logs.pollAutoSave(1070), "Auto-save triggers again after interval elapsed");
    std::remove(as_cfg.path.c_str());
}

void testMp3RecordingAndTranscode()
{
    // Generate 1.2s stereo 48 kHz 1 kHz sine wave.
    constexpr uint32_t sr = 48000;
    constexpr size_t frames = sr + sr / 5;
    std::vector<float> stereo(frames * 2);
    for (size_t i = 0; i < frames; ++i) {
        const float s = 0.4f * std::sin(2.0f * 3.14159265f * 1000.0f *
                                        static_cast<float>(i) / static_cast<float>(sr));
        stereo[i * 2] = s;
        stereo[i * 2 + 1] = s;
    }

    auto verifyMp3File = [&](const std::string& path, const char* label) {
        std::ifstream in(path, std::ios::binary);
        check(in.good(), std::string(label) + ": file opens");
        std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)),
                                   std::istreambuf_iterator<char>());
        check(bytes.size() > 4000, std::string(label) + ": non-trivial MP3 output size");
        // Verify valid MPEG-1 Layer III frame sync header (0xFF, 0xE0 mask, version=MPEG1 (3), layer=III (1)).
        bool found_sync = false;
        for (size_t i = 0; i + 4 <= std::min<size_t>(bytes.size(), 256); ++i) {
            if (bytes[i] == 0xFF && (bytes[i + 1] & 0xE0U) == 0xE0U) {
                const uint8_t ver = (bytes[i + 1] >> 3) & 0x03U;
                const uint8_t layer = (bytes[i + 1] >> 1) & 0x03U;
                const uint8_t br_idx = (bytes[i + 2] >> 4) & 0x0FU;
                if (ver == 3 && layer == 1 && br_idx >= 1 && br_idx <= 14) {
                    found_sync = true;
                    break;
                }
            }
        }
        check(found_sync, std::string(label) + ": contains valid MPEG-1 Layer III frame header");
    };

    const std::string mp3_128 = tempTestPath("tefdeck_test_128.mp3");
    const std::string mp3_192 = tempTestPath("tefdeck_test_192.mp3");
    const std::string wav_path = tempTestPath("tefdeck_test_src.wav");
    const std::string mp3_trans = tempTestPath("tefdeck_test_trans.mp3");

    audio::WavRecorder rec;
    check(!rec.start(wav_path, 500000, 2, audio::RecordingFormat::Wav),
          "WavRecorder rejects excessive sample rate > 384 kHz");
    check(rec.start(mp3_128, sr, 2, audio::RecordingFormat::Mp3_128) &&
              rec.writeFrames(stereo.data(), frames) && rec.stop(),
          "Streams 48 kHz stereo audio directly to 128 kbps MP3");
    verifyMp3File(mp3_128, "MP3 128k direct");

    check(rec.start(mp3_192, sr, 2, audio::RecordingFormat::Mp3_192) &&
              rec.writeFrames(stereo.data(), frames) && rec.stop(),
          "Streams 48 kHz stereo audio directly to 192 kbps MP3");
    verifyMp3File(mp3_192, "MP3 192k direct");

    check(rec.start(wav_path, sr, 2, audio::RecordingFormat::Wav) &&
              rec.writeFrames(stereo.data(), frames) && rec.stop(),
          "Writes source WAV for transcode test");
    std::string terr;
    check(audio::transcodeWavToMp3(wav_path, mp3_trans, 128, &terr),
          "Transcodes WAV to MP3 cleanly");
    verifyMp3File(mp3_trans, "MP3 transcoded");

    std::remove(mp3_128.c_str());
    std::remove(mp3_192.c_str());
    std::remove(wav_path.c_str());
    std::remove(mp3_trans.c_str());
}

void testWefaxSlantAndScheduler()
{
    // Synthesize a 120-line WEFAX image with a known +1200 ppm horizontal slant on vertical bars.
    decode::WefaxImage skewed;
    skewed.width = 600;
    skewed.lines = 120;
    skewed.max_lines = 120;
    skewed.lpm = 120;
    skewed.gray.assign(static_cast<size_t>(skewed.width * skewed.lines), 230);
    constexpr double kTrueSlantPpm = 1200.0;
    const double shift_per_line = (kTrueSlantPpm * 1e-6) * static_cast<double>(skewed.width);
    for (int y = 0; y < skewed.lines; ++y) {
        const double off = static_cast<double>(y) * shift_per_line;
        for (int bar_x : {40, 220, 410}) {
            const int sx = (static_cast<int>(std::lround(bar_x + off)) % skewed.width + skewed.width) %
                           skewed.width;
            for (int k = -2; k <= 2; ++k) {
                const int px = (sx + k + skewed.width) % skewed.width;
                skewed.gray[static_cast<size_t>(y * skewed.width + px)] = 20;
            }
        }
    }

    const double est_ppm = decode::estimateWefaxSlantPpm(skewed);
    check(std::fabs(est_ppm - kTrueSlantPpm) < 120.0,
          "WEFAX auto slant estimation recovers synthetic +1200 ppm slant");

    decode::WefaxImage fixed;
    check(decode::applyWefaxSlantCorrection(skewed, est_ppm, &fixed) &&
              fixed.gray.size() == skewed.gray.size(),
          "WEFAX slant correction resamples image cleanly");
    // After correction, residual estimated slant should be near zero.
    const double residual_ppm = decode::estimateWefaxSlantPpm(fixed);
    check(std::fabs(residual_ppm) < 120.0,
          "Corrected WEFAX image has near-zero residual slant");

    // Non-finite slant must be rejected, and in-place correction (out == &src) must match out-of-place.
    decode::WefaxImage tmp_invalid;
    check(!decode::applyWefaxSlantCorrection(skewed, std::numeric_limits<double>::quiet_NaN(),
                                             &tmp_invalid),
          "WEFAX slant correction rejects NaN slant");
    check(!decode::applyWefaxSlantCorrection(skewed, std::numeric_limits<double>::infinity(),
                                             &tmp_invalid),
          "WEFAX slant correction rejects Inf slant");
    decode::WefaxImage inplace = skewed;
    check(decode::applyWefaxSlantCorrection(inplace, est_ppm, &inplace) &&
              inplace.gray == fixed.gray,
          "WEFAX in-place slant correction matches out-of-place without aliasing corruption");
    decode::WefaxDecoder wefax_dec;
    wefax_dec.setManualSlantPpm(std::numeric_limits<double>::quiet_NaN());
    check(wefax_dec.manualSlantPpm() == 0.0,
          "WefaxDecoder::setManualSlantPpm clamps non-finite input to 0");

    // Verify zero-dependency PNG export header & chunks.
    const std::string png_path = tempTestPath("tefdeck_test_wefax.png");
    std::string png_err;
    check(engine::saveWefaxImagePng(fixed, png_path, &png_err), "Saves WEFAX grayscale PNG");
    {
        std::ifstream in(png_path, std::ios::binary);
        uint8_t sig[8] = {};
        in.read(reinterpret_cast<char*>(sig), 8);
        check(sig[0] == 137 && sig[1] == 'P' && sig[2] == 'N' && sig[3] == 'G',
              "Saved WEFAX PNG begins with valid PNG signature");
    }
    std::remove(png_path.c_str());

    // UTC schedule window including midnight wraparound (23:55 UTC for 20 min -> 00:15 UTC).
    constexpr uint64_t kDay0 = 1700006400ULL; // exact UTC midnight (divisible by 86400)
    uint64_t ws = 0;
    check(!engine::isInWefaxUtcWindow(kDay0 + 23 * 3600 + 54 * 60, 23, 55, 20, &ws),
          "Before 23:55 UTC window is inactive");
    check(engine::isInWefaxUtcWindow(kDay0 + 23 * 3600 + 56 * 60, 23, 55, 20, &ws) &&
              ws == kDay0 + 23 * 3600 + 55 * 60,
          "Inside 23:55 UTC window before midnight is active");
    check(engine::isInWefaxUtcWindow(kDay0 + 86400 + 10 * 60, 23, 55, 20, &ws) &&
              ws == kDay0 + 23 * 3600 + 55 * 60,
          "Cross-midnight 00:10 UTC remains in same 23:55 window");
    check(!engine::isInWefaxUtcWindow(kDay0 + 86400 + 16 * 60, 23, 55, 20, &ws),
          "After 00:15 UTC cross-midnight window ends");

    engine::WefaxScheduler sched;
    engine::WefaxScheduleEntry e;
    e.name = "JMH Tokyo";
    e.start_hour_utc = 23;
    e.start_minute_utc = 55;
    e.duration_min = 20;
    e.freq_hz = 7795000ULL;
    sched.addOrUpdate(e);
    const auto ev0 = sched.tick(kDay0 + 23 * 3600 + 50 * 60);
    check(ev0.type == engine::WefaxScheduleEventType::None, "Scheduler idle before window");
    const auto ev1 = sched.tick(kDay0 + 23 * 3600 + 55 * 60 + 5);
    check(ev1.type == engine::WefaxScheduleEventType::Start && ev1.entry.freq_hz == 7795000ULL,
          "Scheduler emits Start at window entry");
    const auto ev2 = sched.tick(kDay0 + 86400 + 5 * 60);
    check(ev2.type == engine::WefaxScheduleEventType::None && sched.isActive(),
          "Scheduler stays active across midnight without re-triggering Start");
    const auto ev3 = sched.tick(kDay0 + 86400 + 15 * 60 + 5);
    check(ev3.type == engine::WefaxScheduleEventType::Stop && !sched.isActive(),
          "Scheduler emits Stop at window exit");
}

void testComplexIqEngine()
{
    constexpr double kFs = 48000.0;
    constexpr double kTwoPi = 6.28318530717958647692;
    constexpr size_t kFrames = 8192;

    // 1. Complex FFT +/-20 kHz spectrum & FFTShift verification at -12 kHz and +15 kHz.
    dsp::SpectrumConfig scfg;
    scfg.fft_size = 2048;
    scfg.sample_rate = static_cast<float>(kFs);
    dsp::SpectrumAnalyzer spec(scfg);

    std::vector<float> iq_neg12(kFrames * 2U, 0.0f);
    for (size_t n = 0; n < kFrames; ++n) {
        const double ph = kTwoPi * (-12000.0) * static_cast<double>(n) / kFs;
        iq_neg12[n * 2U] = static_cast<float>(0.6 * std::cos(ph));
        iq_neg12[n * 2U + 1U] = static_cast<float>(0.6 * std::sin(ph));
    }
    spec.processComplexIq(iq_neg12.data(), kFrames, false, true);
    const auto s1 = spec.snapshot();
    check(s1.iq_mode && s1.min_freq_hz <= -19900.0f && s1.max_freq_hz >= 19900.0f,
          "Complex IQ FFT spans +/-20 kHz (40 kHz bandwidth)");
    check(std::fabs(s1.peak_freq_hz - (-12000.0f)) < 60.0f,
          "Complex IQ FFT detects -12 kHz negative frequency peak accurately");

    // 2. USB vs LSB image rejection > 45 dB using +5 kHz desired tone vs -5 kHz image tone.
    // Tune carrier offset to +4 kHz (USB passband covers +4.15..+6.95 kHz, so +5 kHz -> 1 kHz audio).
    auto makeToneIq = [&](double freq_hz, size_t count) {
        std::vector<float> buf(count * 2U, 0.0f);
        for (size_t n = 0; n < count; ++n) {
            const double ph = kTwoPi * freq_hz * static_cast<double>(n) / kFs;
            buf[n * 2U] = static_cast<float>(0.5 * std::cos(ph));
            buf[n * 2U + 1U] = static_cast<float>(0.5 * std::sin(ph));
        }
        return buf;
    };
    auto rmsTail = [](const std::vector<float>& x) {
        double sum = 0.0;
        const size_t start = x.size() / 2;
        for (size_t i = start; i < x.size(); ++i) {
            sum += static_cast<double>(x[i]) * static_cast<double>(x[i]);
        }
        return std::sqrt(sum / static_cast<double>(x.size() - start));
    };
    auto dominantAudioFreq = [&](const std::vector<float>& x) {
        const size_t n = 2048;
        std::vector<std::complex<float>> fft_buf(n);
        const size_t start = x.size() - n;
        for (size_t i = 0; i < n; ++i) {
            const float win = 0.5f * (1.0f - std::cos(static_cast<float>(kTwoPi) * i / (n - 1)));
            fft_buf[i] = std::complex<float>(x[start + i] * win, 0.0f);
        }
        dsp::fft(fft_buf, false);
        size_t best_k = 1;
        float best_mag = -1.0f;
        for (size_t k = 1; k < n / 2; ++k) {
            const float m = std::abs(fft_buf[k]);
            if (m > best_mag) {
                best_mag = m;
                best_k = k;
            }
        }
        return static_cast<double>(best_k) * kFs / static_cast<double>(n);
    };

    dsp::IqDemodConfig cfg;
    cfg.enabled = true;
    cfg.mode = dsp::IqDemodMode::USB;
    cfg.offset_hz = 4000.0;
    cfg.bandwidth_hz = 2800.0;
    cfg.sample_rate = kFs;

    dsp::IqDemodulator demod(cfg);
    const auto iq_plus5k = makeToneIq(+5000.0, kFrames);
    const auto iq_minus5k = makeToneIq(-5000.0, kFrames);
    const auto iq_img_usb = makeToneIq(+3000.0, kFrames); // -1 kHz below +4 kHz carrier (adjacent LSB image)
    std::vector<float> out_sig(kFrames), out_img_far(kFrames), out_img_adj(kFrames);

    demod.processStereoIq(iq_plus5k.data(), out_sig.data(), kFrames);
    demod.reset();
    demod.processStereoIq(iq_minus5k.data(), out_img_far.data(), kFrames);
    demod.reset();
    demod.processStereoIq(iq_img_usb.data(), out_img_adj.data(), kFrames);

    const double rms_sig = rmsTail(out_sig);
    const double rms_far = rmsTail(out_img_far);
    const double rms_adj = rmsTail(out_img_adj);
    const double irr_far_db = 20.0 * std::log10(rms_sig / std::max(rms_far, 1e-12));
    const double irr_adj_db = 20.0 * std::log10(rms_sig / std::max(rms_adj, 1e-12));
    check(rms_sig > 0.15, "USB demodulator outputs strong desired +5 kHz tone");
    check(std::fabs(dominantAudioFreq(out_sig) - 1000.0) < 40.0,
          "USB demodulator maps +5 kHz tone at +4 kHz offset to 1000 Hz audio");
    check(irr_far_db > 45.0 && irr_adj_db > 45.0,
          "USB demodulator achieves > 45 dB image rejection (both -5 kHz and adjacent LSB)");

    // LSB verification at -4 kHz offset: -5 kHz desired -> 1000 Hz, -3 kHz & +5 kHz rejected > 45 dB.
    cfg.mode = dsp::IqDemodMode::LSB;
    cfg.offset_hz = -4000.0;
    demod.configure(cfg);
    demod.reset();
    std::vector<float> out_lsb(kFrames), out_lsb_img(kFrames);
    demod.processStereoIq(iq_minus5k.data(), out_lsb.data(), kFrames);
    demod.reset();
    demod.processStereoIq(iq_plus5k.data(), out_lsb_img.data(), kFrames);
    const double lsb_irr_db = 20.0 * std::log10(rmsTail(out_lsb) / std::max(rmsTail(out_lsb_img), 1e-12));
    check(std::fabs(dominantAudioFreq(out_lsb) - 1000.0) < 40.0 && lsb_irr_db > 45.0,
          "LSB demodulator maps -5 kHz tone cleanly and rejects +5 kHz image > 45 dB");

    // 3. +/-15 kHz NCO soft-tuning verification.
    cfg.mode = dsp::IqDemodMode::USB;
    cfg.offset_hz = 15000.0;
    demod.configure(cfg);
    demod.reset();
    const auto iq_plus16k = makeToneIq(+16000.0, kFrames);
    std::vector<float> out_15k(kFrames);
    demod.processStereoIq(iq_plus16k.data(), out_15k.data(), kFrames);
    check(std::fabs(dominantAudioFreq(out_15k) - 1000.0) < 40.0 && rmsTail(out_15k) > 0.15,
          "+15 kHz NCO shift recovers +16 kHz USB tone at 1000 Hz");

    cfg.mode = dsp::IqDemodMode::LSB;
    cfg.offset_hz = -15000.0;
    demod.configure(cfg);
    demod.reset();
    const auto iq_minus16k = makeToneIq(-16000.0, kFrames);
    std::vector<float> out_m15k(kFrames);
    demod.processStereoIq(iq_minus16k.data(), out_m15k.data(), kFrames);
    check(std::fabs(dominantAudioFreq(out_m15k) - 1000.0) < 40.0 && rmsTail(out_m15k) > 0.15,
          "-15 kHz NCO shift recovers -16 kHz LSB tone at 1000 Hz");

    // 4. CW (700 Hz BFO, 500 Hz narrow filter) verification.
    cfg.mode = dsp::IqDemodMode::CW;
    cfg.offset_hz = 8000.0;
    cfg.bandwidth_hz = 500.0;
    cfg.cw_bfo_hz = 700.0;
    demod.configure(cfg);
    demod.reset();
    const auto iq_cw = makeToneIq(8000.0, kFrames);
    std::vector<float> out_cw(kFrames);
    demod.processStereoIq(iq_cw.data(), out_cw.data(), kFrames);
    check(std::fabs(dominantAudioFreq(out_cw) - 700.0) < 40.0 && rmsTail(out_cw) > 0.15,
          "CW demodulator shifts +8 kHz carrier to 700 Hz BFO tone");

    // 5. AM & SAM demodulation of 50% 1 kHz modulated carrier at -10 kHz offset.
    std::vector<float> iq_am(kFrames * 2U, 0.0f);
    for (size_t n = 0; n < kFrames; ++n) {
        const double t = static_cast<double>(n) / kFs;
        const double env = 0.4 * (1.0 + 0.5 * std::cos(kTwoPi * 1000.0 * t));
        const double cph = kTwoPi * (-10000.0) * t + 0.35; // arbitrary carrier phase
        iq_am[n * 2U] = static_cast<float>(env * std::cos(cph));
        iq_am[n * 2U + 1U] = static_cast<float>(env * std::sin(cph));
    }
    cfg.mode = dsp::IqDemodMode::AM;
    cfg.offset_hz = -10000.0;
    cfg.bandwidth_hz = 6000.0;
    demod.configure(cfg);
    demod.reset();
    std::vector<float> out_am(kFrames);
    demod.processStereoIq(iq_am.data(), out_am.data(), kFrames);
    check(std::fabs(dominantAudioFreq(out_am) - 1000.0) < 40.0 && rmsTail(out_am) > 0.08,
          "AM demodulator recovers 1000 Hz modulation envelope at -10 kHz offset");

    cfg.mode = dsp::IqDemodMode::SAM;
    demod.configure(cfg);
    demod.reset();
    std::vector<float> out_sam(kFrames);
    demod.processStereoIq(iq_am.data(), out_sam.data(), kFrames);
    check(std::fabs(dominantAudioFreq(out_sam) - 1000.0) < 40.0 && rmsTail(out_sam) > 0.08,
          "SAM synchronous PLL demodulator locks carrier and recovers 1000 Hz audio");

    // 6. NaN / Inf safety guard & P2-1 sample rate change re-clamping.
    demod.setOffsetHz(15000.0);
    demod.setSampleRate(8000.0);
    check(std::fabs(demod.config().offset_hz) <= 3600.0 + 1e-6 &&
              demod.config().bandwidth_hz <= 3200.0 + 1e-6,
          "IqDemodulator::setSampleRate re-clamps offset_hz and bandwidth_hz within Nyquist");
    demod.setSampleRate(kFs);
    demod.setOffsetHz(std::numeric_limits<double>::quiet_NaN());
    std::vector<float> bad_iq(256 * 2U, std::numeric_limits<float>::quiet_NaN());
    std::vector<float> out_bad(256, 1.0f);
    demod.processStereoIq(bad_iq.data(), out_bad.data(), 256);
    bool all_finite = true;
    for (float v : out_bad) {
        if (!std::isfinite(v)) all_finite = false;
    }
    check(all_finite, "IQ demodulator outputs 0 NaN/Inf on malformed inputs");
}

void testDspMemoryIqUacPipeline()
{
    using namespace tefdeck;
    constexpr double kFs = 48000.0;
    constexpr double kTwoPi = 6.28318530717958647692;

    // 1. Input device classification: explicit TEF/UAC markers always map to UsbUac,
    // even when firmware reports i2s=0/unknown (STM32 TEF I2S -> USB UAC bridge).
    check(engine::classifyLocalInputDataPlane("2- TEF668X Audio",
                                              protocol::TriState::False) ==
                  engine::DataPlane::UsbUac &&
              engine::classifyLocalInputDataPlane("2- TEF668X Audio",
                                                  protocol::TriState::Unknown) ==
                  engine::DataPlane::UsbUac &&
              engine::classifyLocalInputDataPlane("TEF668X Audio",
                                                  protocol::TriState::True) ==
                  engine::DataPlane::UsbUac &&
              engine::classifyLocalInputDataPlane("USB Audio Device",
                                                  protocol::TriState::False) ==
                  engine::DataPlane::LocalSoundCard &&
              engine::classifyLocalInputDataPlane("USB Microphone",
                                                  protocol::TriState::False) ==
                  engine::DataPlane::LocalSoundCard,
          "classifyLocalInputDataPlane maps TEF668X Audio UAC microphone to UsbUac");

    // 2. UI / status label helpers for DSP memory IQ stream.
    check(engine::isDspMemoryIqFormat(protocol::SignalFormat::ComplexIq, "mem") &&
              !engine::isDspMemoryIqFormat(protocol::SignalFormat::ComplexIq, "zero_if") &&
              !engine::isDspMemoryIqFormat(protocol::SignalFormat::RealIf, "mem"),
          "isDspMemoryIqFormat detects @SIG,iq,mem complex IQ");
    check(engine::formatDataPlaneSlotLabel(engine::DataPlane::UsbUac,
                                           engine::SignalMode::Iq40k, true, false) ==
                  "USB IQ (48 kHz)" &&
              engine::formatDataPlaneSlotLabel(engine::DataPlane::UsbUac,
                                               engine::SignalMode::Iq40k, true, true)
                      .find("USB 连续 IQ（48 kHz）") != std::string::npos &&
              engine::formatDataPlaneSlotLabel(engine::DataPlane::UsbUac,
                                               engine::SignalMode::Iq40k, false, false) ==
                  "USB IQ (48 kHz)",
          "formatDataPlaneSlotLabel renders product copy for USB IQ (48 kHz)");

    // 3. STM32 @SIG,iq,mem echo auto-routes to Iq40k without any @IQ command.
    {
        engine::ConsoleEngine eng;
        auto transport = std::make_unique<LoopbackTransport>();
        LoopbackTransport* raw = transport.get();
        eng.radio().setTransport(std::move(transport));
        check(eng.radio().connect("COM13", 115200), "DSP memory IQ ConsoleEngine connects");
        raw->queueRx("OK");
        raw->queueRx("@CAP,proto=1,fw=auto-full,board=stm32");
        raw->queueRx("@CAP,sig,paths=af|iq,iq_modes=mem,sig_bw=40");
        raw->queueRx("@CAP,END");
        check(waitUntil([&]() { return eng.radio().isExtendedMode(); }),
              "DSP memory IQ ConsoleEngine enters Extended mode");
        raw->queueRx("@INFO,band=SW,mode=am,freq=15000000,bw=6000,sig=iq,fmt=complex_iq,draft=1");
        raw->queueRx("@SIG,iq,mem,fmt=complex_iq,fs=48000,center=0,bw=40000,draft=1");
        check(waitUntil([&]() {
                  const auto st = eng.radio().snapshot();
                  return st.iq_mode == "mem" &&
                         st.sig_format == protocol::SignalFormat::ComplexIq;
              }),
              "DSP memory IQ controller receives @SIG,iq,mem");
        eng.poll();
        auto rs = eng.radio().snapshot();
        check(rs.raw_mode == protocol::RawMode::IQ &&
                  rs.sig_format == protocol::SignalFormat::ComplexIq &&
                  rs.sig_fs_hz == 48000 && rs.sig_center_hz == 0 &&
                  rs.sig_bw_hz == 40000 && rs.sig_draft && rs.iq_draft &&
                  rs.iq_mode == "mem" && rs.iq_bw_khz == 40,
              "RadioState parses STM32 @SIG,iq,mem fs/center/bw/draft fields");
        check(eng.signalMode() == engine::SignalMode::Iq40k &&
                  eng.iqDemodulator().enabled() &&
                  !eng.iqDemodulator().config().dc_remove,
              "@SIG,iq,mem auto-routes ConsoleEngine to Iq40k with dc_remove off");

        // A subsequent @INFO must keep mem mode and complex IQ format.
        raw->queueRx("@INFO,band=SW,mode=am,freq=15000000,bw=6000,sig=iq,fmt=complex_iq,draft=1");
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        rs = eng.radio().snapshot();
        check(rs.iq_mode == "mem" &&
                  rs.sig_format == protocol::SignalFormat::ComplexIq &&
                  rs.sig_bw_hz == 40000 && rs.sig_draft,
              "@INFO after @SIG,iq,mem preserves mem IQ format/bw/draft state");

        // 4. Feed synthetic 48 kHz stereo int16-quantized IQ frames: AM carrier at
        // -70 Hz with 1 kHz modulation -> carrier/sidebands + waterfall rows.
        const size_t frames = 8192;
        std::vector<float> iq(frames * 2U, 0.0f);
        for (size_t n = 0; n < frames; ++n) {
            const double t = static_cast<double>(n) / kFs;
            const double env = 0.35 * (1.0 + 0.5 * std::cos(kTwoPi * 1000.0 * t));
            const double ph = kTwoPi * (-70.0) * t + 0.4;
            const int16_t qi = static_cast<int16_t>(
                std::lround(env * std::cos(ph) * 20000.0));
            const int16_t qq = static_cast<int16_t>(
                std::lround(env * std::sin(ph) * 20000.0));
            iq[n * 2U] = static_cast<float>(qi) / 32768.0f;
            iq[n * 2U + 1U] = static_cast<float>(qq) / 32768.0f;
        }
        eng.audio().pushExternalCapturedFrames(iq.data(), frames);
        eng.poll();
        const auto spec = eng.spectrum().snapshot();
        check(spec.iq_mode && spec.frequencies_hz.size() == spec.bins_db.size() &&
                  spec.frequencies_hz.size() >= 2048 &&
                  spec.frequencies_hz.front() <= -23900.0f &&
                  spec.frequencies_hz.back() >= 23900.0f &&
                  spec.min_freq_hz <= -23900.0f && spec.max_freq_hz >= 23900.0f,
              "Iq40k complex spectrum at 48 kHz spans full +/-24 kHz axis",
              "min=" + std::to_string(spec.min_freq_hz) +
                  " max=" + std::to_string(spec.max_freq_hz));
        check(spec.waterfall_rows > 0 &&
                  spec.waterfall_cols == static_cast<int>(spec.bins_db.size()) &&
                  spec.waterfall_db.size() ==
                      static_cast<size_t>(spec.waterfall_rows) *
                          static_cast<size_t>(spec.waterfall_cols) &&
                  spec.frames_analyzed >=
                      static_cast<uint64_t>(spec.waterfall_rows),
              "Iq40k complex IQ feeds live waterfall rows from UAC frames");
        std::vector<float> sorted_bins = spec.bins_db;
        std::sort(sorted_bins.begin(), sorted_bins.end());
        const float median_db = sorted_bins[sorted_bins.size() / 2];
        auto binNear = [&](float target_hz) -> float {
            float best_db = -1000.0f;
            for (size_t i = 0; i < spec.bins_db.size(); ++i) {
                if (std::fabs(spec.frequencies_hz[i] - target_hz) <= 35.0f) {
                    best_db = std::max(best_db, spec.bins_db[i]);
                }
            }
            return best_db;
        };
        const float carrier_db = binNear(-70.0f);
        const float usb_db = binNear(930.0f);
        const float lsb_db = binNear(-1070.0f);
        check(carrier_db > median_db + 18.0f &&
                  std::fabs(spec.peak_freq_hz - (-70.0f)) < 40.0f,
              "Iq40k waterfall/spectrum shows -70 Hz AM carrier peak",
              "carrier=" + std::to_string(carrier_db) + " med=" +
                  std::to_string(median_db) + " peakf=" +
                  std::to_string(spec.peak_freq_hz));
        check(usb_db > median_db + 8.0f && lsb_db > median_db + 8.0f,
              "Iq40k AM sidebands near +930 Hz and -1070 Hz visible",
              "usb=" + std::to_string(usb_db) + " lsb=" + std::to_string(lsb_db));
        eng.radio().disconnect();
    }

    // 5. dc_remove default/behavior: default OFF keeps 0 Hz / near-DC carrier visible;
    // enabling it subtracts the window mean (removes 0 Hz only, not -70 Hz).
    check(!dsp::IqDemodConfig {}.dc_remove,
          "IqDemodConfig dc_remove defaults to false for near-DC memory IQ carriers");
    {
        dsp::SpectrumConfig sc;
        sc.fft_size = 2048;
        sc.sample_rate = 48000.0f;
        sc.waterfall_rows = 4;
        sc.min_db = -120.0f;
        sc.max_db = 0.0f;
        dsp::SpectrumAnalyzer dc_spec(sc);
        std::vector<float> dc_only(4096U * 2U, 0.0f);
        for (size_t n = 0; n < 4096U; ++n) {
            dc_only[n * 2U] = 0.5f;
            dc_only[n * 2U + 1U] = 0.0f;
        }
        dc_spec.processComplexIq(dc_only.data(), 4096U, false, true);
        const auto with_dc_remove = dc_spec.snapshot();
        dc_spec.clear();
        dc_spec.processComplexIq(dc_only.data(), 4096U); // default 3-arg path
        const auto default_no_remove = dc_spec.snapshot();
        auto zeroBinDb = [](const dsp::SpectrumSnapshot& snap) {
            float best = -1000.0f;
            for (size_t i = 0; i < snap.bins_db.size() && i < snap.frequencies_hz.size(); ++i) {
                if (std::fabs(snap.frequencies_hz[i]) <= 12.0f) {
                    best = std::max(best, snap.bins_db[i]);
                }
            }
            return best;
        };
        check(default_no_remove.iq_mode &&
                  zeroBinDb(default_no_remove) > zeroBinDb(with_dc_remove) + 40.0f,
              "SpectrumAnalyzer processComplexIq default keeps 0 Hz DC instead of notching it",
              "default=" + std::to_string(zeroBinDb(default_no_remove)) +
                  " removed=" + std::to_string(zeroBinDb(with_dc_remove)));

        // Near-DC -70 Hz carrier survives even when dc_remove is explicitly enabled.
        dc_spec.clear();
        std::vector<float> near_dc(4096U * 2U, 0.0f);
        for (size_t n = 0; n < 4096U; ++n) {
            const double ph = kTwoPi * (-70.0) * static_cast<double>(n) / kFs;
            near_dc[n * 2U] = 0.5f + static_cast<float>(0.25 * std::cos(ph));
            near_dc[n * 2U + 1U] = static_cast<float>(0.25 * std::sin(ph));
        }
        dc_spec.processComplexIq(near_dc.data(), 4096U, false, true);
        const auto near_dc_on = dc_spec.snapshot();
        dc_spec.clear();
        dc_spec.processComplexIq(near_dc.data(), 4096U, false, false);
        const auto near_dc_off = dc_spec.snapshot();
        auto near70Db = [](const dsp::SpectrumSnapshot& snap) {
            float best = -1000.0f;
            for (size_t i = 0; i < snap.bins_db.size() && i < snap.frequencies_hz.size(); ++i) {
                if (std::fabs(snap.frequencies_hz[i] - (-70.0f)) <= 30.0f) {
                    best = std::max(best, snap.bins_db[i]);
                }
            }
            return best;
        };
        check(std::fabs(near70Db(near_dc_on) - near70Db(near_dc_off)) < 3.0f &&
                  near70Db(near_dc_on) > -30.0f,
              "dc_remove only removes 0 Hz spike and preserves near-DC -70 Hz carrier",
              "on=" + std::to_string(near70Db(near_dc_on)) +
                  " off=" + std::to_string(near70Db(near_dc_off)));
    }
}

void testWsAudioProtocol()
{
    // 1. IADP IMA-ADPCM block decode: known vector checks L/R output and index advance.
    {
        std::vector<uint8_t> block(18, 0);
        block[0] = 'I'; block[1] = 'A'; block[2] = 'D'; block[3] = 'P';
        block[4] = 1;
        block[6] = 2; // frames = 2
        // pred[0]=0 index[0]=0, pred[1]=1000 index[1]=10
        block[8] = 0; block[9] = 0; block[10] = 0;
        block[12] = static_cast<uint8_t>(1000 & 0xFF);
        block[13] = static_cast<uint8_t>((1000 >> 8) & 0xFF);
        block[14] = 10;
        block[16] = 0x07; // L=7 (delta 11), R=0 (delta 2)
        block[17] = 0x81; // L=1 (delta 6), R=8 (delta 2 negative)
        std::vector<int16_t> pcm;
        uint16_t frames = 0;
        check(audio::decodeImaAdpcmBlock(block.data(), block.size(), &pcm, &frames) &&
                  frames == 2 && pcm.size() == 4 && pcm[0] == 11 && pcm[1] == 1002 &&
                  pcm[2] == 17 && pcm[3] == 1000,
              "IADP IMA-ADPCM known vector decodes left/right samples and advances indexes",
              pcm.size() == 4 ? ("pcm=" + std::to_string(pcm[0]) + "," + std::to_string(pcm[1]) +
                                 "," + std::to_string(pcm[2]) + "," + std::to_string(pcm[3]))
                              : "empty");
        block[0] = 'X';
        check(!audio::decodeImaAdpcmBlock(block.data(), block.size(), &pcm, &frames),
              "IADP decoder rejects bad magic");
        block[0] = 'I'; block[10] = 99;
        check(!audio::decodeImaAdpcmBlock(block.data(), block.size(), &pcm, &frames),
              "IADP decoder rejects out-of-range step index");
        block[10] = 0;
        check(!audio::decodeImaAdpcmBlock(block.data(), 17, &pcm, &frames),
              "IADP decoder rejects truncated payload");
    }

    // 2. 8-byte 0x54 header, PCM unpack, raw_iq safe gain, seq loss and wrap.
    {
        auto makePacket = [](uint8_t flags, uint16_t seq, uint8_t raw_iq,
                             const std::vector<uint8_t>& payload) {
            std::vector<uint8_t> msg(8U + payload.size(), 0);
            msg[0] = 0x54;
            msg[1] = flags;
            msg[2] = static_cast<uint8_t>(seq & 0xFFU);
            msg[3] = static_cast<uint8_t>((seq >> 8) & 0xFFU);
            msg[4] = raw_iq;
            msg[5] = 0;
            msg[6] = static_cast<uint8_t>(payload.size() & 0xFFU);
            msg[7] = static_cast<uint8_t>((payload.size() >> 8) & 0xFFU);
            std::copy(payload.begin(), payload.end(), msg.begin() + 8);
            return msg;
        };
        auto pcm16 = [](int16_t l, int16_t r) {
            std::vector<uint8_t> out(4);
            const uint16_t ul = static_cast<uint16_t>(l);
            const uint16_t ur = static_cast<uint16_t>(r);
            out[0] = static_cast<uint8_t>(ul & 0xFFU);
            out[1] = static_cast<uint8_t>((ul >> 8) & 0xFFU);
            out[2] = static_cast<uint8_t>(ur & 0xFFU);
            out[3] = static_cast<uint8_t>((ur >> 8) & 0xFFU);
            return out;
        };
        auto pkt = makePacket(0, 7, 0, pcm16(16384, -16384));
        audio::WsAudioPacketView view;
        check(audio::parseWsAudioPacket(pkt.data(), pkt.size(), &view) &&
                  view.flags == 0 && view.seq == 7 && view.raw_iq == 0 &&
                  view.payload_len == 4 && view.payload == pkt.data() + 8,
              "8-byte 0x54 audio packet header parses flags/seq/raw_iq/payload_len");
        auto bad_magic = pkt; bad_magic[0] = 0x55;
        check(!audio::parseWsAudioPacket(bad_magic.data(), bad_magic.size(), &view),
              "audio packet parser rejects non-0x54 magic");
        auto truncated = pkt; truncated.pop_back();
        check(!audio::parseWsAudioPacket(truncated.data(), truncated.size(), &view),
              "audio packet parser rejects payload shorter than declared length");

        audio::WsAudioPacketDecoder dec;
        std::vector<float> out;
        check(dec.feed(pkt.data(), pkt.size(), &out) && out.size() == 2 &&
                  std::fabs(out[0] - 0.5f) < 1e-4f && std::fabs(out[1] + 0.5f) < 1e-4f,
              "WS audio decoder unpacks PCM16 stereo little-endian to float");
        auto raw_pkt = makePacket(0, 8, 1, pcm16(16384, -16384));
        check(dec.feed(raw_pkt.data(), raw_pkt.size(), &out) && out.size() == 2 &&
                  std::fabs(out[0] - 0.125f) < 1e-4f && std::fabs(out[1] + 0.125f) < 1e-4f,
              "WS audio decoder applies 0.25 safe gain for raw_iq packets");
        auto loss_pkt = makePacket(0, 11, 0, pcm16(1000, 2000)); // expected 9 -> jump to 11 => 2 lost
        check(dec.feed(loss_pkt.data(), loss_pkt.size(), &out) &&
                  dec.stats().dropped_packets == 2 && dec.stats().packets == 3,
              "WS audio decoder counts seq gaps as dropped_packets");
        auto bad_pkt = pkt; bad_pkt[0] = 0x00;
        check(!dec.feed(bad_pkt.data(), bad_pkt.size(), &out) &&
                  dec.stats().invalid_packets == 1,
              "WS audio decoder counts malformed packets");

        audio::WsAudioPacketDecoder wrap;
        wrap.feed(makePacket(0, 0xFFFE, 0, pcm16(1, 1)).data(), 12, &out);
        const auto wrap_pkt_a = makePacket(0, 0xFFFF, 0, pcm16(1, 1));
        const auto wrap_pkt_b = makePacket(0, 0x0000, 0, pcm16(1, 1));
        const auto wrap_pkt_c = makePacket(0, 0x0003, 0, pcm16(1, 1));
        wrap.feed(wrap_pkt_a.data(), wrap_pkt_a.size(), &out);
        wrap.feed(wrap_pkt_b.data(), wrap_pkt_b.size(), &out);
        check(wrap.stats().dropped_packets == 0, "WS audio seq tracking wraps 0xFFFF -> 0x0000 cleanly");
        wrap.feed(wrap_pkt_c.data(), wrap_pkt_c.size(), &out);
        check(wrap.stats().dropped_packets == 2, "WS audio seq tracking counts loss across wrap");

        // ADPCM packet uses flags.bit0=1 and decodes IADP payload.
        std::vector<uint8_t> block(18, 0);
        block[0] = 'I'; block[1] = 'A'; block[2] = 'D'; block[3] = 'P';
        block[4] = 1; block[6] = 2; block[14] = 10; block[16] = 0x07; block[17] = 0x81;
        auto adpcm_pkt = makePacket(1, 12, 0, block);
        audio::WsAudioPacketDecoder adpcm_dec;
        check(adpcm_dec.feed(adpcm_pkt.data(), adpcm_pkt.size(), &out) && out.size() == 4 &&
                  adpcm_dec.stats().last_packet_adpcm && adpcm_dec.stats().frames == 2,
              "WS audio packet decoder adaptively decodes IMA-ADPCM via flags.bit0");
    }

    // 3. RFC6455 frame parse, masked client frames, and CLOSE codes.
    {
        const uint8_t bin5[] = {0x82, 0x05, 1, 2, 3, 4, 5};
        audio::WsFrameHeader hdr;
        check(audio::parseWsFrameHeader(bin5, sizeof(bin5), &hdr) == audio::WsFrameParseResult::Ok &&
                  hdr.fin && hdr.opcode == 0x2 && !hdr.masked && hdr.payload_len == 5 &&
                  hdr.header_len == 2,
              "RFC6455 parses unmasked binary frame with 7-bit length");
        const uint8_t bin16[] = {0x82, 126, 0x00, 0xC8};
        check(audio::parseWsFrameHeader(bin16, sizeof(bin16), &hdr) ==
                      audio::WsFrameParseResult::NeedMore &&
                  audio::parseWsFrameHeader(bin16, sizeof(bin16), &hdr, 200) ==
                      audio::WsFrameParseResult::NeedMore,
              "RFC6455 16-bit length frame waits for full payload");
        std::vector<uint8_t> bin16_full(4 + 200, 0);
        std::memcpy(bin16_full.data(), bin16, sizeof(bin16));
        check(audio::parseWsFrameHeader(bin16_full.data(), bin16_full.size(), &hdr) ==
                      audio::WsFrameParseResult::Ok &&
                  hdr.payload_len == 200 && hdr.header_len == 4,
              "RFC6455 parses 16-bit extended payload length");
        std::vector<uint8_t> bin64_full(10 + 66000, 0);
        bin64_full[0] = 0x82; bin64_full[1] = 127;
        const uint64_t plen = 66000;
        for (int i = 0; i < 8; ++i) {
            bin64_full[2 + i] = static_cast<uint8_t>((plen >> ((7 - i) * 8)) & 0xFFU);
        }
        check(audio::parseWsFrameHeader(bin64_full.data(), bin64_full.size(), &hdr) ==
                      audio::WsFrameParseResult::Ok &&
                  hdr.payload_len == 66000 && hdr.header_len == 10,
              "RFC6455 parses 64-bit extended payload length");
        const uint8_t bad_rsv[] = {0xC2, 0x00};
        check(audio::parseWsFrameHeader(bad_rsv, sizeof(bad_rsv), &hdr) ==
                  audio::WsFrameParseResult::Error,
              "RFC6455 rejects non-zero RSV bits");
        const uint8_t bad_ctl[] = {0x89, 126, 0x00, 0x7E};
        check(audio::parseWsFrameHeader(bad_ctl, sizeof(bad_ctl), &hdr, 200) ==
                  audio::WsFrameParseResult::Error,
              "RFC6455 rejects oversized control frame");

        const uint8_t pong_payload[] = {'h', 'i'};
        const auto masked = audio::buildWsClientFrame(0xAU, pong_payload, 2, 0x11223344U);
        check(masked.size() == 8 && masked[0] == 0x8A && (masked[1] & 0x80U) != 0 &&
                  (masked[1] & 0x7FU) == 2 &&
                  static_cast<uint8_t>(masked[6] ^ 0x44U) == 'h' &&
                  static_cast<uint8_t>(masked[7] ^ 0x33U) == 'i',
              "RFC6455 client frame builder masks PONG payload");
        check(audio::parseWsFrameHeader(masked.data(), masked.size(), &hdr) ==
                      audio::WsFrameParseResult::Ok &&
                  hdr.masked && hdr.opcode == 0xAU && hdr.payload_len == 2 &&
                  hdr.mask[0] == 0x44 && hdr.mask[1] == 0x33,
              "RFC6455 parser decodes masked client frame header");

        const uint8_t close_1008[] = {0x03, 0xF0};
        uint16_t close_code = 0;
        check(audio::parseWsCloseCode(close_1008, 2, &close_code) && close_code == 1008,
              "RFC6455 CLOSE payload parses 1008 policy violation code");
        check(!audio::parseWsCloseCode(nullptr, 0, &close_code) && close_code == 1005,
              "RFC6455 empty CLOSE payload yields 1005 no-status");
    }
}

void testNetAudioReceiverAndProfiles()
{
    // 1. Safe HTTP URL validation (CRLF injection, bad scheme, port bounds).
    audio::ParsedAudioUrl parsed;
    std::string err;
    check(audio::parseSafeHttpAudioUrl("http://192.168.1.50:8080/audio?fmt=pcm", &parsed, &err) &&
              parsed.host == "192.168.1.50" && parsed.port == 8080 &&
              parsed.path == "/audio?fmt=pcm",
          "Valid HTTP audio URL parses host, port, and query path");
    check(audio::parseSafeHttpAudioUrl("http://[::1]:8000/stream", &parsed, &err) &&
              parsed.host == "::1" && parsed.port == 8000 && parsed.path == "/stream",
          "IPv6 HTTP audio URL parses cleanly");
    check(!audio::parseSafeHttpAudioUrl("http://127.0.0.1/audio\r\nX-Injected: 1", &parsed, &err),
          "HTTP audio URL rejects CRLF header injection");
    check(!audio::parseSafeHttpAudioUrl("https://example.com/audio", &parsed, &err),
          "HTTP audio URL rejects unsupported scheme");
    check(!audio::parseSafeHttpAudioUrl("http://127.0.0.1:99999/audio", &parsed, &err),
          "HTTP audio URL rejects out-of-range port");
    check(audio::defaultHttpAudioUrlForHost("10.0.0.8") == "http://10.0.0.8/audio",
          "Default HTTP audio URL derives from host");
    check(audio::defaultWsAudioUrlForHost("10.8.8.56") == "ws://10.8.8.56/ws/audio",
          "Default WebSocket audio URL is minimal /ws/audio without fmt query");
    check(audio::parseSafeWsAudioUrl("ws://10.8.8.56/ws/audio?fmt=pcm", &parsed, &err) &&
              parsed.host == "10.8.8.56" && parsed.port == 80 &&
              parsed.path == "/ws/audio?fmt=pcm",
          "Valid ws:// audio URL parses host, port, and query path");
    check(!audio::parseSafeWsAudioUrl("http://10.8.8.56/audio", &parsed, &err),
          "ws URL parser rejects http scheme");
    check(!audio::parseSafeWsAudioUrl("ws://10.8.8.56/ws/audio\r\nX-Inject: 1", &parsed, &err),
          "ws URL parser rejects CRLF injection");

    // 2. ServerProfileStore backward compatibility (legacy JSON without audio_mode/rtp_port)
    //    and round-trip persistence of new fields.
    {
        const std::string legacy_path = tempTestPath("tefdeck_legacy_servers.json");
        {
            std::ofstream out(legacy_path, std::ios::trunc);
            out << "{\"version\":1,\"profiles\":[{\"id\":\"legacy_1\",\"name\":\"Old\","
                   "\"host\":\"10.1.2.3\",\"port\":7373,\"password\":\"\"}]}\n";
        }
        engine::ServerProfileStore store;
        check(store.load(legacy_path) && store.profiles().size() == 1 &&
                  store.profiles()[0].audio_mode == "none" &&
                  store.profiles()[0].rtp_port == 5004,
              "Legacy server profile JSON loads safely with default audio_mode=none and rtp_port=5004");
        std::remove(legacy_path.c_str());

        const std::string new_path = tempTestPath("tefdeck_net_audio_servers.json");
        engine::ServerProfile p;
        p.name = "Roof TEF";
        p.host = "192.168.50.10";
        p.port = 7373;
        p.audio_mode = "rtp_push";
        p.audio_stream_url = "http://192.168.50.10/audio";
        p.rtp_port = 5012;
        std::string pid;
        check(store.addProfile(p, &pid) && store.save(new_path, false),
              "Saves server profile with companion audio fields");
        engine::ServerProfileStore reloaded;
        check(reloaded.load(new_path) && reloaded.findProfile(pid) != nullptr &&
                  reloaded.findProfile(pid)->audio_mode == "rtp_push" &&
                  reloaded.findProfile(pid)->rtp_port == 5012 &&
                  reloaded.findProfile(pid)->audio_stream_url == "http://192.168.50.10/audio",
              "Reloads server profile audio_mode, audio_stream_url, and rtp_port");
        std::remove(new_path.c_str());

        // ws_pull serialization and legacy http://host/audio -> ws://host/ws/audio migration.
        const std::string ws_path = tempTestPath("tefdeck_ws_audio_servers.json");
        engine::ServerProfile w;
        w.name = "ESP32 WS";
        w.host = "10.8.8.56";
        w.port = 7373;
        w.audio_mode = "ws_pull";
        w.audio_stream_url = "ws://10.8.8.56/ws/audio";
        std::string wid;
        check(store.addProfile(w, &wid) && store.save(ws_path, true),
              "Saves ws_pull server profile");
        engine::ServerProfileStore ws_loaded;
        check(ws_loaded.load(ws_path) && ws_loaded.findProfile(wid) != nullptr &&
                  ws_loaded.findProfile(wid)->audio_mode == "ws_pull" &&
                  ws_loaded.findProfile(wid)->audio_stream_url == "ws://10.8.8.56/ws/audio",
              "Reloads ws_pull server profile audio_mode and ws URL");
        std::remove(ws_path.c_str());

        engine::ServerProfile legacy_http;
        legacy_http.name = "Legacy ESP32";
        legacy_http.host = "10.8.8.56";
        legacy_http.port = 7373;
        legacy_http.audio_mode = "http_pull";
        legacy_http.audio_stream_url = "http://10.8.8.56/audio";
        std::string lid;
        check(store.addProfile(legacy_http, &lid) && store.findProfile(lid) != nullptr,
              "Adds legacy http://10.8.8.56/audio profile");
        const auto* migrated_l = store.findProfile(lid);
        check(migrated_l != nullptr && migrated_l->audio_mode == "ws_pull" &&
                  migrated_l->audio_stream_url == "ws://10.8.8.56/ws/audio",
              "Legacy http://host/audio profile migrates to ws://host/ws/audio ws_pull");

        const std::string legacy_json_path = tempTestPath("tefdeck_legacy_http_audio.json");
        {
            std::ofstream out(legacy_json_path, std::ios::trunc);
            out << "{\"version\":1,\"profiles\":[{\"id\":\"legacy_ws\","
                   "\"name\":\"Legacy\",\"host\":\"10.8.8.56\",\"port\":7373,"
                   "\"audio_mode\":\"http_pull\","
                   "\"audio_stream_url\":\"http://10.8.8.56/audio\"}]}\n";
        }
        engine::ServerProfileStore legacy_loaded;
        check(legacy_loaded.load(legacy_json_path) &&
                  legacy_loaded.findProfile("legacy_ws") != nullptr &&
                  legacy_loaded.findProfile("legacy_ws")->audio_mode == "ws_pull" &&
                  legacy_loaded.findProfile("legacy_ws")->audio_stream_url ==
                      "ws://10.8.8.56/ws/audio",
              "Loading legacy http://10.8.8.56/audio JSON migrates to ws://10.8.8.56/ws/audio");
        std::remove(legacy_json_path.c_str());
    }

#ifndef _WIN32
    // 3. Loopback Mock HTTP Pull server with chunked WAV 48kHz stereo stream + clean disconnect exit.
    {
        int listen_fd = ::socket(AF_INET, SOCK_STREAM, 0);
        check(listen_fd >= 0, "Mock HTTP audio server socket creates");
        int reuse = 1;
        ::setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
        struct sockaddr_in addr {};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = 0;
        check(::bind(listen_fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) == 0 &&
                  ::listen(listen_fd, 4) == 0,
              "Mock HTTP audio server binds and listens on loopback");
        socklen_t alen = sizeof(addr);
        ::getsockname(listen_fd, reinterpret_cast<struct sockaddr*>(&addr), &alen);
        const uint16_t port = ntohs(addr.sin_port);

        std::atomic<bool> server_stop {false};
        std::thread srv([&]() {
            struct pollfd pfd {};
            pfd.fd = listen_fd;
            pfd.events = POLLIN;
            while (!server_stop.load()) {
                if (::poll(&pfd, 1, 50) <= 0) continue;
                int cfd = ::accept(listen_fd, nullptr, nullptr);
                if (cfd < 0) continue;
                char req_buf[1024];
                (void)::recv(cfd, req_buf, sizeof(req_buf), 0);

                // Build a 44-byte RIFF/WAVE header + 480 frames of known stereo PCM16.
                std::vector<uint8_t> body(44 + 480 * 4, 0);
                std::memcpy(body.data(), "RIFF", 4);
                const uint32_t riff_sz = static_cast<uint32_t>(body.size() - 8);
                std::memcpy(body.data() + 4, &riff_sz, 4);
                std::memcpy(body.data() + 8, "WAVEfmt ", 8);
                const uint32_t fmt_sz = 16;
                const uint16_t pcm_fmt = 1, ch = 2, align = 4, bits = 16;
                const uint32_t sr = 48000, byte_rate = 48000 * 4;
                std::memcpy(body.data() + 16, &fmt_sz, 4);
                std::memcpy(body.data() + 20, &pcm_fmt, 2);
                std::memcpy(body.data() + 22, &ch, 2);
                std::memcpy(body.data() + 24, &sr, 4);
                std::memcpy(body.data() + 28, &byte_rate, 4);
                std::memcpy(body.data() + 32, &align, 2);
                std::memcpy(body.data() + 34, &bits, 2);
                std::memcpy(body.data() + 36, "data", 4);
                const uint32_t data_sz = 480 * 4;
                std::memcpy(body.data() + 40, &data_sz, 4);
                for (int i = 0; i < 480; ++i) {
                    const int16_t l = 16384;  // +0.5
                    const int16_t r = -8192;  // -0.25
                    std::memcpy(body.data() + 44 + i * 4, &l, 2);
                    std::memcpy(body.data() + 44 + i * 4 + 2, &r, 2);
                }

                // Send chunked HTTP response split across two chunks.
                const std::string hdr =
                    "HTTP/1.1 200 OK\r\n"
                    "Content-Type: audio/wav\r\n"
                    "Transfer-Encoding: chunked\r\n\r\n";
                (void)::send(cfd, hdr.data(), hdr.size(), 0);
                const size_t split = 100;
                char csz1[32], csz2[32];
                std::snprintf(csz1, sizeof(csz1), "%zx\r\n", split);
                std::snprintf(csz2, sizeof(csz2), "%zx\r\n", body.size() - split);
                (void)::send(cfd, csz1, std::strlen(csz1), 0);
                (void)::send(cfd, body.data(), split, 0);
                (void)::send(cfd, "\r\n", 2, 0);
                (void)::send(cfd, csz2, std::strlen(csz2), 0);
                (void)::send(cfd, body.data() + split, body.size() - split, 0);
                (void)::send(cfd, "\r\n0\r\n\r\n", 7, 0);
                ::close(cfd);
                break;
            }
        });

        audio::NetAudioReceiver rx;
        audio::NetAudioConfig cfg;
        cfg.mode = audio::NetAudioMode::HttpPull;
        cfg.http_url = "http://127.0.0.1:" + std::to_string(port) + "/audio";
        check(rx.start(cfg), "HTTP Pull receiver starts against loopback mock server");

        std::vector<float> got;
        for (int attempt = 0; attempt < 40 && got.size() < 480 * 2; ++attempt) {
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
            auto chunk = rx.takeFrames();
            got.insert(got.end(), chunk.begin(), chunk.end());
        }
        rx.stop();
        server_stop.store(true);
        srv.join();
        ::close(listen_fd);

        check(got.size() >= 480 * 2, "HTTP Pull decodes all 480 stereo frames across chunked WAV");
        if (got.size() >= 20) {
            check(std::fabs(got[0] - 0.5f) < 0.002f && std::fabs(got[1] - (-0.25f)) < 0.002f,
                  "HTTP Pull preserves exact L/R PCM16 channel samples");
        }
        check(!rx.isRunning(), "HTTP Pull stops cleanly without hanging after EOF/disconnect");
    }

    // 3b. Loopback mock WS /ws/audio: auto-login token, IADP binary, PING/PONG, kick takeover.
    {
        int listen_fd = ::socket(AF_INET, SOCK_STREAM, 0);
        check(listen_fd >= 0, "Mock WS audio server socket creates");
        int reuse = 1;
        ::setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
        struct sockaddr_in addr {};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = 0;
        check(::bind(listen_fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) == 0 &&
                  ::listen(listen_fd, 4) == 0,
              "Mock WS audio server binds and listens");
        socklen_t alen = sizeof(addr);
        ::getsockname(listen_fd, reinterpret_cast<struct sockaddr*>(&addr), &alen);
        const uint16_t ws_port = ntohs(addr.sin_port);

        std::atomic<bool> srv_stop {false};
        std::atomic<int> login_ok {0};
        std::atomic<int> handshake_ok {0};
        std::atomic<int> pong_ok {0};
        std::thread srv([&]() {
            auto acceptWithTimeout = [&](int ms) -> int {
                for (int waited = 0; waited < ms && !srv_stop.load(); waited += 25) {
                    struct pollfd pfd {};
                    pfd.fd = listen_fd;
                    pfd.events = POLLIN;
                    if (::poll(&pfd, 1, 25) > 0) {
                        return ::accept(listen_fd, nullptr, nullptr);
                    }
                }
                return -1;
            };
            auto recvUntil = [&](int fd, const std::string& needle, int ms) -> std::string {
                std::string data;
                const auto deadline = std::chrono::steady_clock::now() +
                                      std::chrono::milliseconds(ms);
                while (!srv_stop.load() && std::chrono::steady_clock::now() < deadline &&
                       data.size() < 8192) {
                    struct pollfd pfd {};
                    pfd.fd = fd;
                    pfd.events = POLLIN;
                    if (::poll(&pfd, 1, 50) <= 0) continue;
                    char buf[1024];
                    const auto n = ::recv(fd, buf, sizeof(buf), 0);
                    if (n <= 0) break;
                    data.append(buf, static_cast<size_t>(n));
                    if (data.find(needle) != std::string::npos) break;
                }
                return data;
            };

            auto b64 = [](const uint8_t* data, size_t len) -> std::string {
                static const char kTab[] =
                    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
                std::string out;
                size_t i = 0;
                while (i + 3U <= len) {
                    const uint32_t v = (static_cast<uint32_t>(data[i]) << 16) |
                                       (static_cast<uint32_t>(data[i + 1]) << 8) |
                                       static_cast<uint32_t>(data[i + 2]);
                    out.push_back(kTab[(v >> 18) & 63U]);
                    out.push_back(kTab[(v >> 12) & 63U]);
                    out.push_back(kTab[(v >> 6) & 63U]);
                    out.push_back(kTab[v & 63U]);
                    i += 3U;
                }
                if (i < len) {
                    const uint32_t v = (static_cast<uint32_t>(data[i]) << 16) |
                                       (i + 1U < len ? (static_cast<uint32_t>(data[i + 1]) << 8) : 0U);
                    out.push_back(kTab[(v >> 18) & 63U]);
                    out.push_back(kTab[(v >> 12) & 63U]);
                    out.push_back((i + 1U < len) ? kTab[(v >> 6) & 63U] : '=');
                    out.push_back('=');
                }
                return out;
            };
            auto sendIadpAndPing = [&](int fd) {
                std::vector<uint8_t> block(18, 0);
                block[0] = 'I'; block[1] = 'A'; block[2] = 'D'; block[3] = 'P';
                block[4] = 1; block[6] = 2;
                block[12] = static_cast<uint8_t>(1000 & 0xFF); block[13] = 0x03;
                block[14] = 10; block[16] = 0x07; block[17] = 0x81;
                std::vector<uint8_t> pkt(8 + block.size(), 0);
                pkt[0] = 0x54; pkt[1] = 1; pkt[2] = 0; pkt[3] = 0; pkt[4] = 0;
                pkt[6] = static_cast<uint8_t>(block.size());
                std::copy(block.begin(), block.end(), pkt.begin() + 8);
                std::vector<uint8_t> frame = {0x82, static_cast<uint8_t>(pkt.size())};
                frame.insert(frame.end(), pkt.begin(), pkt.end());
                (void)::send(fd, frame.data(), frame.size(), 0);
                const uint8_t ping[] = {0x89, 0x02, 'h', 'i'};
                (void)::send(fd, ping, sizeof(ping), 0);
            };
            auto waitMaskedPong = [&](int fd) -> bool {
                std::string pong_bytes;
                const auto deadline = std::chrono::steady_clock::now() +
                                      std::chrono::milliseconds(1200);
                while (!srv_stop.load() && std::chrono::steady_clock::now() < deadline &&
                       pong_bytes.size() < 8) {
                    struct pollfd pfd {};
                    pfd.fd = fd;
                    pfd.events = POLLIN;
                    if (::poll(&pfd, 1, 50) <= 0) continue;
                    char buf[64];
                    const auto n = ::recv(fd, buf, sizeof(buf), 0);
                    if (n <= 0) break;
                    pong_bytes.append(buf, static_cast<size_t>(n));
                }
                if (pong_bytes.size() < 8) return false;
                if (static_cast<uint8_t>(pong_bytes[0]) != 0x8A) return false;
                if ((static_cast<uint8_t>(pong_bytes[1]) & 0x80U) == 0) return false;
                if ((static_cast<uint8_t>(pong_bytes[1]) & 0x7FU) != 2) return false;
                const uint8_t* mask = reinterpret_cast<const uint8_t*>(pong_bytes.data() + 2);
                const uint8_t b0 = static_cast<uint8_t>(pong_bytes[6]) ^ mask[0];
                const uint8_t b1 = static_cast<uint8_t>(pong_bytes[7]) ^ mask[1];
                return b0 == 'h' && b1 == 'i';
            };

            // 1) /api/auth/login POST -> 32-hex token.
            int cfd = acceptWithTimeout(2000);
            if (cfd >= 0) {
                const std::string req = recvUntil(cfd, "\"password\":\"secret\"", 1000);
                if (req.find("POST /api/auth/login HTTP/1.1") != std::string::npos &&
                    req.find("\"password\":\"secret\"") != std::string::npos) {
                    login_ok.store(1);
                }
                const std::string body =
                    "{\"ok\":true,\"token\":\"a1b2c3d4e5f60718293a4b5c6d7e8f90\"}";
                const std::string resp = "HTTP/1.1 200 OK\r\n"
                                         "Content-Type: application/json\r\n"
                                         "Content-Length: " + std::to_string(body.size()) +
                                         "\r\nConnection: close\r\n\r\n" + body;
                (void)::send(cfd, resp.data(), resp.size(), 0);
                ::close(cfd);
            }

            // 2) Two short WS sessions: valid token handshake + IADP frame + PING/PONG,
            //    then abrupt TCP close to simulate being replaced by a newer client.
            for (int session = 0; session < 2; ++session) {
                cfd = acceptWithTimeout(2000);
                if (cfd < 0) break;
                const std::string req = recvUntil(cfd, "\r\n\r\n", 1000);
                std::string ws_key;
                const size_t key_pos = req.find("Sec-WebSocket-Key:");
                if (key_pos != std::string::npos) {
                    const size_t vstart = req.find(':', key_pos) + 1U;
                    const size_t vend = req.find("\r\n", vstart);
                    ws_key = req.substr(vstart, vend - vstart);
                    while (!ws_key.empty() && (ws_key.front() == ' ' || ws_key.front() == '\t')) {
                        ws_key.erase(ws_key.begin());
                    }
                }
                bool valid = req.find("GET /ws/audio") != std::string::npos &&
                             req.find("token=a1b2c3d4e5f60718293a4b5c6d7e8f90") != std::string::npos &&
                             !ws_key.empty();
                std::string accept;
                if (!ws_key.empty()) {
                    const std::string hex_digest = protocol::sha1Hex(
                        ws_key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11");
                    std::vector<uint8_t> digest;
                    for (size_t i = 0; i + 1 < hex_digest.size(); i += 2) {
                        digest.push_back(static_cast<uint8_t>(
                            std::stoi(hex_digest.substr(i, 2), nullptr, 16)));
                    }
                    accept = b64(digest.data(), digest.size());
                }
                if (valid && !accept.empty()) handshake_ok.fetch_add(1);
                const std::string resp = "HTTP/1.1 101 Switching Protocols\r\n"
                                         "Upgrade: websocket\r\n"
                                         "Connection: Upgrade\r\n"
                                         "Sec-WebSocket-Accept: " + accept + "\r\n\r\n";
                (void)::send(cfd, resp.data(), resp.size(), 0);
                sendIadpAndPing(cfd);
                if (waitMaskedPong(cfd)) pong_ok.fetch_add(1);
                ::close(cfd);
            }
        });

        audio::NetAudioReceiver rx;
        audio::NetAudioConfig cfg;
        cfg.mode = audio::NetAudioMode::WsPull;
        cfg.http_url = "ws://127.0.0.1:" + std::to_string(ws_port) + "/ws/audio";
        cfg.password = "secret";
        cfg.reconnect_initial_ms = 100;
        cfg.reconnect_max_ms = 200;
        check(rx.start(cfg), "WsPull receiver starts against loopback mock WS server");
        std::vector<float> got;
        audio::NetAudioStatus st;
        for (int i = 0; i < 80; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
            auto chunk = rx.takeFrames();
            got.insert(got.end(), chunk.begin(), chunk.end());
            st = rx.status();
            if (st.taken_over && !rx.isRunning()) break;
        }
        rx.stop();
        srv_stop.store(true);
        srv.join();
        ::close(listen_fd);
        check(login_ok.load() == 1 && handshake_ok.load() == 2,
              "WsPull auto-login obtains token, validates Sec-WebSocket-Accept and reconnects");
        check(pong_ok.load() == 2, "WsPull replies to server PING with masked PONG");
        check(st.codec == "adpcm" && st.bitrate_kbps == 397 && st.packets_received >= 2 &&
                  st.frames_received >= 4 && st.bad_packets == 0 && got.size() >= 8,
              "WsPull decodes live 0x54 IADP frames into stereo float audio",
              "codec=" + st.codec + " packets=" + std::to_string(st.packets_received) +
                  " frames=" + std::to_string(st.frames_received) + " bad=" +
                  std::to_string(st.bad_packets));
        check(st.taken_over && !rx.isRunning(),
              "WsPull repeated short abrupt EOF marks taken_over and stops auto-reconnect",
              "taken_over=" + std::to_string(st.taken_over) + " running=" + std::to_string(rx.isRunning()) +
                  " err=" + st.last_error + " packets=" + std::to_string(st.packets_received));
    }

    // 4. Loopback Mock RTP/UDP Push sender (firmware PT=96 big-endian L16, loss & reorder).
    {
        audio::NetAudioReceiver rx;
        audio::NetAudioConfig cfg;
        cfg.mode = audio::NetAudioMode::RtpPush;
        cfg.rtp_port = 0; // ephemeral loopback port
        check(rx.start(cfg), "RTP Push receiver starts on ephemeral UDP port");

        uint16_t bound_port = 0;
        for (int i = 0; i < 30 && bound_port == 0; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            bound_port = rx.status().bound_rtp_port;
        }
        check(bound_port > 0, "RTP Push receiver binds UDP port");

        int tx_fd = ::socket(AF_INET, SOCK_DGRAM, 0);
        struct sockaddr_in dst {};
        dst.sin_family = AF_INET;
        dst.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        dst.sin_port = htons(bound_port);

        auto sendRtpPacket = [&](uint16_t seq, uint32_t ts, int16_t left_val, int16_t right_val) {
            constexpr size_t kFrames = 240;
            std::vector<uint8_t> pkt(12 + kFrames * 4, 0);
            pkt[0] = 0x80; // V=2
            pkt[1] = 96;   // firmware dynamic PT=96 stereo L16 48kHz
            pkt[2] = static_cast<uint8_t>((seq >> 8) & 0xFF);
            pkt[3] = static_cast<uint8_t>(seq & 0xFF);
            pkt[4] = static_cast<uint8_t>((ts >> 24) & 0xFF);
            pkt[5] = static_cast<uint8_t>((ts >> 16) & 0xFF);
            pkt[6] = static_cast<uint8_t>((ts >> 8) & 0xFF);
            pkt[7] = static_cast<uint8_t>(ts & 0xFF);
            pkt[8] = 0x12; pkt[9] = 0x34; pkt[10] = 0x56; pkt[11] = 0x78; // SSRC
            const uint16_t lbe = static_cast<uint16_t>(left_val);
            const uint16_t rbe = static_cast<uint16_t>(right_val);
            for (size_t i = 0; i < kFrames; ++i) {
                pkt[12 + i * 4 + 0] = static_cast<uint8_t>((lbe >> 8) & 0xFF);
                pkt[12 + i * 4 + 1] = static_cast<uint8_t>(lbe & 0xFF);
                pkt[12 + i * 4 + 2] = static_cast<uint8_t>((rbe >> 8) & 0xFF);
                pkt[12 + i * 4 + 3] = static_cast<uint8_t>(rbe & 0xFF);
            }
            (void)::sendto(tx_fd, pkt.data(), pkt.size(), 0,
                           reinterpret_cast<struct sockaddr*>(&dst), sizeof(dst));
        };

        // Send seq 10, then skip seq 11 (simulate 1 lost packet), then send 12, 13, 14.
        sendRtpPacket(10, 0, 16384, -16384);
        sendRtpPacket(12, 480, 8192, -8192);
        sendRtpPacket(13, 720, 8192, -8192);
        sendRtpPacket(14, 960, 8192, -8192);

        std::vector<float> got;
        audio::NetAudioStatus st;
        for (int attempt = 0; attempt < 40; ++attempt) {
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
            auto chunk = rx.takeFrames();
            got.insert(got.end(), chunk.begin(), chunk.end());
            st = rx.status();
            if (st.packets_received >= 4 && got.size() >= 240 * 5 * 2) break;
        }
        ::close(tx_fd);
        rx.stop();

        check(st.packets_received == 4 && st.packets_lost == 1,
              "RTP Push receives 4 packets and detects 1 missing sequence loss");
        check(got.size() >= 240 * 5 * 2,
              "RTP Push conceals lost packet gap and delivers continuous stereo audio");
        if (got.size() >= 2) {
            check(std::fabs(got[0] - 0.5f) < 0.002f && std::fabs(got[1] - (-0.5f)) < 0.002f,
                  "RTP Push converts big-endian L16 stereo samples accurately");
        }
    }

    // 5. P2-2: parseRtpL16Packet filters non-L16 payload types (e.g., PCMU PT=0) while accepting PT=10/11/96.
    {
        uint8_t pkt[20] = {};
        pkt[0] = 0x80; // V=2
        pkt[1] = 0;    // PCMU (non-L16)
        audio::RtpPacketView view;
        check(!audio::parseRtpL16Packet(pkt, sizeof(pkt), &view),
              "RTP parser rejects non-L16 payload type PT=0");
        pkt[1] = 96;
        check(audio::parseRtpL16Packet(pkt, sizeof(pkt), &view) && view.payload_type == 96,
              "RTP parser accepts firmware dynamic L16 payload type PT=96");
    }

    // 6. P0-3 & P1-2: Oversized malicious WAV JUNK chunks (>64 KiB) abort cleanly without OOM,
    //    and non-200 status line containing " 200" substring ("HTTP/1.1 404 Error 200") is rejected.
    {
        auto runBadHttpServer = [](const std::string& payload, std::string* out_err) {
            int lfd = ::socket(AF_INET, SOCK_STREAM, 0);
            int reuse = 1;
            ::setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
            struct sockaddr_in addr {};
            addr.sin_family = AF_INET;
            addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            addr.sin_port = 0;
            ::bind(lfd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr));
            ::listen(lfd, 2);
            socklen_t alen = sizeof(addr);
            ::getsockname(lfd, reinterpret_cast<struct sockaddr*>(&addr), &alen);
            const uint16_t port = ntohs(addr.sin_port);

            std::atomic<bool> stop_srv {false};
            std::thread srv([&]() {
                struct pollfd pfd {lfd, POLLIN, 0};
                while (!stop_srv.load()) {
                    if (::poll(&pfd, 1, 30) <= 0) continue;
                    int cfd = ::accept(lfd, nullptr, nullptr);
                    if (cfd < 0) continue;
                    char req[512];
                    (void)::recv(cfd, req, sizeof(req), 0);
                    size_t off = 0;
                    while (off < payload.size()) {
                        const ssize_t n = ::send(cfd, payload.data() + off, payload.size() - off, 0);
                        if (n <= 0) break;
                        off += static_cast<size_t>(n);
                    }
                    ::close(cfd);
                    break;
                }
            });

            audio::NetAudioReceiver rx;
            audio::NetAudioConfig cfg;
            cfg.mode = audio::NetAudioMode::HttpPull;
            cfg.http_url = "http://127.0.0.1:" + std::to_string(port) + "/audio";
            cfg.reconnect_initial_ms = 2000;
            rx.start(cfg);
            for (int i = 0; i < 40; ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(15));
                const auto st = rx.status();
                if (!st.last_error.empty()) {
                    *out_err = st.last_error;
                    break;
                }
            }
            rx.requestStop();
            rx.stop();
            stop_srv.store(true);
            srv.join();
            ::close(lfd);
        };

        std::string err_404;
        runBadHttpServer("HTTP/1.1 404 Error 200\r\nContent-Length: 0\r\n\r\n", &err_404);
        check(err_404.find("404") != std::string::npos,
              "HTTP Pull strictly rejects non-200 status line containing '200' text");

        // Build RIFF....WAVE followed by 3 x 30 KiB JUNK chunks (> 64 KiB total, no data chunk).
        std::string wav_bomb = "HTTP/1.1 200 OK\r\nContent-Type: audio/wav\r\n\r\n";
        wav_bomb.append("RIFF\xFF\xFF\xFF\x00WAVE", 12);
        for (int k = 0; k < 3; ++k) {
            wav_bomb.append("JUNK", 4);
            const uint32_t jsz = 30000U;
            wav_bomb.append(reinterpret_cast<const char*>(&jsz), 4);
            wav_bomb.append(jsz, '\0');
        }
        std::string err_oom;
        runBadHttpServer(wav_bomb, &err_oom);
        check(err_oom.find("WAV header") != std::string::npos,
              "HTTP Pull rejects oversized malicious WAV JUNK header (>64 KiB) without OOM");
    }

    // 7. P0-1: Concurrent start()/stop() race stress test must never std::terminate.
    {
        audio::NetAudioReceiver rx;
        auto worker_fn = [&]() {
            for (int i = 0; i < 6; ++i) {
                audio::NetAudioConfig c;
                c.mode = audio::NetAudioMode::RtpPush;
                c.rtp_port = 0;
                (void)rx.start(c);
                rx.requestStop();
                rx.stop();
            }
        };
        std::thread t1(worker_fn);
        std::thread t2(worker_fn);
        t1.join();
        t2.join();
        check(!rx.isRunning(), "Concurrent NetAudioReceiver start/stop stress completes cleanly");
    }

    // 8. Isolation check: requestStopNetAudio() / stopNetAudio() must never drop an active RadioController.
    {
        engine::ConsoleEngine eng;
        auto q = std::make_shared<io::QueueTransport>();
        eng.radio().setSharedTransport(q);
        check(eng.radio().connect("loopback-usb", 115200),
              "ConsoleEngine connects loopback RadioController");
        const char kHandshake[] = "OK\nM0\nT99900\n";
        q->pushRx(reinterpret_cast<const uint8_t*>(kHandshake), sizeof(kHandshake) - 1);
        for (int i = 0; i < 30 && !eng.radio().snapshot().session_ready; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        check(eng.radio().snapshot().connected && eng.radio().snapshot().session_ready,
              "RadioController reaches session_ready before net_audio toggle");

        audio::NetAudioConfig rtp_cfg;
        rtp_cfg.mode = audio::NetAudioMode::RtpPush;
        rtp_cfg.rtp_port = 0;
        check(eng.netAudio().start(rtp_cfg), "Starts companion RTP audio while radio is connected");
        eng.requestStopNetAudio();
        eng.stopNetAudio();
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        const auto rs = eng.radio().snapshot();
        check(rs.connected && rs.session_ready,
              "requestStopNetAudio/stopNetAudio leaves active RadioController connected and ready");
        eng.radio().disconnect();
    }
#endif
}

void testSignalUnitsAndAdvancedRds()
{
    // 1. Signal unit conversions (standard FM-DX 75-ohm system: dBuV = dBf - 11.2, dBm = dBf - 120.0).
    check(std::fabs(protocol::convertSignalFromDbf(60.0, protocol::SignalUnit::Dbf) - 60.0) < 1e-6,
          "Signal unit dBf identity conversion");
    check(std::fabs(protocol::convertSignalFromDbf(60.0, protocol::SignalUnit::Dbuv) - 48.8) < 1e-6,
          "Signal unit dBuV (75-ohm) = dBf - 11.2");
    check(std::fabs(protocol::convertSignalFromDbf(60.0, protocol::SignalUnit::Dbm) - (-60.0)) < 1e-6,
          "Signal unit dBm = dBf - 120.0");
    check(protocol::convertSignalFromDbf(std::numeric_limits<double>::quiet_NaN(),
                                         protocol::SignalUnit::Dbm) == 0.0,
          "Signal unit conversion guards non-finite input");
    protocol::SignalUnit parsed_u = protocol::SignalUnit::Dbf;
    check(protocol::parseSignalUnit("dbuv", &parsed_u) && parsed_u == protocol::SignalUnit::Dbuv &&
              protocol::parseSignalUnit("dBm", &parsed_u) && parsed_u == protocol::SignalUnit::Dbm &&
              protocol::parseSignalUnit("dbf", &parsed_u) && parsed_u == protocol::SignalUnit::Dbf,
          "Signal unit parser handles dBf / dBuV / dBm");

    // 2. RDS Group 1A Extended Country Code (ECC) -> DXCC Entity / Region.
    protocol::RdsDecoder rds;
    rds.setPi(0xC201);
    protocol::RdsGroup g1a {};
    g1a.b = static_cast<uint16_t>(1U << 12); // Group 1A
    g1a.c = 0x00F0; // variant 0, ECC = 0xF0 (Asia-Pacific)
    g1a.d = 0x0000;
    const auto ch1a = rds.group(g1a);
    check(ch1a.ecc && rds.ecc() == 0xF0 && rds.eccEntity() == "China",
          "RDS Group 1A ECC=F0 + PI=C201 resolves Entity China");
    check(protocol::RdsDecoder::eccEntityName(0x9100, 0xF0) == "Japan" &&
              protocol::RdsDecoder::eccEntityName(0xE100, 0xF1) == "South Korea" &&
              protocol::RdsDecoder::eccEntityName(0xD200, 0xF1) == "China (Taiwan)" &&
              protocol::RdsDecoder::eccEntityName(0xC201, 0xE1) == "United Kingdom",
          "RDS ECC table maps Japan, South Korea, China (Taiwan), and United Kingdom");

    // 3. RDS Group 3A (ODA AID=0x4BD7 -> Group 11A) + Group 2A RT + Group 11A RT+ tags.
    // RadioText: "Now: Coldplay - Yellow"
    //   Artist: start=5, len=8 ("Coldplay" -> raw_len = 7)
    //   Title : start=16, len=6 ("Yellow" -> raw_len = 5)
    const std::string rt_text = "Now: Coldplay - Yellow";
    for (size_t seg = 0; seg * 4 < rt_text.size(); ++seg) {
        protocol::RdsGroup g2a {};
        g2a.b = static_cast<uint16_t>((2U << 12) | (seg & 0x0F));
        auto chAt = [&](size_t idx) -> uint8_t {
            return idx < rt_text.size() ? static_cast<uint8_t>(rt_text[idx]) : static_cast<uint8_t>(' ');
        };
        g2a.c = static_cast<uint16_t>((chAt(seg * 4) << 8) | chAt(seg * 4 + 1));
        g2a.d = static_cast<uint16_t>((chAt(seg * 4 + 2) << 8) | chAt(seg * 4 + 3));
        rds.group(g2a);
    }
    protocol::RdsGroup g3a {};
    g3a.b = static_cast<uint16_t>((3U << 12) | (11U << 1)); // Group 3A announcing Group 11A
    g3a.c = 0x0000;
    g3a.d = 0x4BD7; // RT+ ODA Application ID
    const auto ch3a = rds.group(g3a);
    check(ch3a.rtplus && rds.rtPlusActive(), "RDS Group 3A recognizes RT+ ODA (0x4BD7 -> 11A)");

    // Pack Group 11A: tag1 = Artist (type=4, start=5, raw_len=7), tag2 = Title (type=1, start=16, raw_len=5).
    const uint8_t t1_type = 4, t1_start = 5, t1_len = 7;
    const uint8_t t2_type = 1, t2_start = 16, t2_len = 5;
    protocol::RdsGroup g11a {};
    g11a.b = static_cast<uint16_t>((11U << 12) | (1U << 3) | ((t1_type >> 3) & 0x07));
    g11a.c = static_cast<uint16_t>(((t1_type & 0x07) << 13) | ((t1_start & 0x3F) << 7) |
                                   ((t1_len & 0x3F) << 1) | ((t2_type >> 5) & 0x01));
    g11a.d = static_cast<uint16_t>(((t2_type & 0x1F) << 11) | ((t2_start & 0x3F) << 5) |
                                   (t2_len & 0x1F));
    const auto ch11a = rds.group(g11a);
    check(ch11a.rtplus && rds.rtPlusRunning() &&
              rds.rtPlusArtist() == "Coldplay" && rds.rtPlusTitle() == "Yellow",
          "RDS Group 11A RT+ extracts Artist=Coldplay and Title=Yellow from RadioText");

    // 4. RDS Group 4A Clock Time (CT): 2026-04-12 22:30 UTC +08:00 -> 2026-04-13 06:30 +08:00.
    // MJD for 2026-04-12 = 61142 (1970-01-01 is 40587; 20555 days elapsed).
    constexpr int kMjd = 61142;
    constexpr int kHour = 22;
    constexpr int kMin = 30;
    constexpr int kOffSign = 0; // +
    constexpr int kOffHalfHours = 16; // +8:00
    protocol::RdsGroup g4a {};
    g4a.b = static_cast<uint16_t>((4U << 12) | ((kMjd >> 15) & 0x03));
    g4a.c = static_cast<uint16_t>(((kMjd & 0x7FFF) << 1) | ((kHour >> 4) & 0x01));
    g4a.d = static_cast<uint16_t>(((kHour & 0x0F) << 12) | ((kMin & 0x3F) << 6) |
                                  ((kOffSign & 0x01) << 5) | (kOffHalfHours & 0x1F));
    const auto ch4a = rds.group(g4a);
    check(ch4a.ct && rds.ctValid() &&
              rds.ctUtc() == "2026-04-12 22:30 UTC" &&
              rds.ctLocal() == "2026-04-13 06:30 +08:00",
          "RDS Group 4A CT converts MJD date, UTC time, and cross-midnight local offset");

    // Malformed CT (hour=27) must be ignored without corrupting valid CT.
    protocol::RdsGroup bad4a = g4a;
    bad4a.c = static_cast<uint16_t>(((kMjd & 0x7FFF) << 1) | 1U);
    bad4a.d = static_cast<uint16_t>((11U << 12) | (30U << 6)); // hour=27 (invalid)
    const auto ch_bad = rds.group(bad4a);
    check(!ch_bad.ct && rds.ctUtc() == "2026-04-12 22:30 UTC",
          "Malformed RDS Group 4A CT (hour=27) is safely rejected");

    // 1970-01-01 01:00 UTC with -05:00 offset wraps cleanly to 1969-12-31 20:00 -05:00.
    constexpr int kMjd1970 = 40587;
    protocol::RdsGroup g4a_wrap {};
    g4a_wrap.b = static_cast<uint16_t>((4U << 12) | ((kMjd1970 >> 15) & 0x03));
    g4a_wrap.c = static_cast<uint16_t>(((kMjd1970 & 0x7FFF) << 1) | 0U);
    g4a_wrap.d = static_cast<uint16_t>((1U << 12) | (0U << 6) | (1U << 5) | 10U); // -05:00
    const auto ch_wrap = rds.group(g4a_wrap);
    check(ch_wrap.ct && rds.ctLocal() == "1969-12-31 20:00 -05:00",
          "RDS Group 4A CT handles 1970-01-01 negative timezone wrap to 1969-12-31");
}

void testDualPlaneSignalRoutingAndPresets()
{
    using namespace engine;

    // 1. @CAP i2s=0|1|unknown TriState parsing and backward compatibility with third-party firmware.
    check(protocol::parseTriState("1") == protocol::TriState::True &&
              protocol::parseTriState("0") == protocol::TriState::False &&
              protocol::parseTriState("") == protocol::TriState::Unknown &&
              protocol::parseTriState("invalid") == protocol::TriState::Unknown &&
              std::string(protocol::triStateName(protocol::TriState::Unknown)) == "unknown" &&
              std::string(protocol::triStateName(protocol::TriState::False)) == "false" &&
              std::string(protocol::triStateName(protocol::TriState::True)) == "true",
          "TriState parses 0/1/empty/invalid safely");

    {
        auto transport = std::make_unique<LoopbackTransport>();
        LoopbackTransport* raw = transport.get();
        RadioController controller(std::move(transport));
        check(controller.connect("loop", 115200), "i2s @CAP test connects");
        raw->queueRx("OK");
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        // Omitted i2s field (e.g. third-party firmware) -> Unknown.
        raw->queueRx("@CAP,proto=1,fw=3.1,board=test,chip=TEF6686");
        raw->queueRx("@CAP,sig,fs=48000,paths=af|iq");
        raw->queueRx("@CAP,END");
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
        auto st = controller.snapshot();
        check(st.has_capabilities && st.cap_has_i2s == protocol::TriState::Unknown,
              "@CAP omitting i2s parses as TriState::Unknown");

        // Explicit i2s=0 (e.g. DP-666 without digital audio) -> False.
        raw->queueRx("@CAP,proto=1,fw=3.2,board=test,chip=TEF6686");
        raw->queueRx("@CAP,sig,i2s=0,fs=48000,paths=af|disc");
        raw->queueRx("@CAP,END");
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
        st = controller.snapshot();
        check(st.cap_has_i2s == protocol::TriState::False && st.cap_disc_supported,
              "@CAP i2s=0 parses as TriState::False");

        // Explicit i2s=1 -> True.
        raw->queueRx("@CAP,proto=1,fw=3.2,board=test,chip=TEF6686");
        raw->queueRx("@CAP,sig,i2s=1,fs=48000,paths=af|iq");
        raw->queueRx("@CAP,END");
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
        st = controller.snapshot();
        check(st.cap_has_i2s == protocol::TriState::True && st.cap_iq_supported,
              "@CAP i2s=1 parses as TriState::True");

        // P1-3 regression: @MODE / M echoes reset sig_format and @SIG metadata.
        raw->queueRx("@SIG,if,12,fmt=real_if,fs=48000,center=12000,bw=12000,draft=0");
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        st = controller.snapshot();
        check(st.raw_mode == protocol::RawMode::IQ &&
                  st.sig_format == protocol::SignalFormat::RealIf,
              "P1-3 setup active @SIG,if state");

        // P1-10 regression: @BAND / @TUNE emit @SIG,off before tuning while @SIG is active.
        raw->takeTx();
        check(controller.setExtBand(protocol::Band::MW), "P1-10 setExtBand succeeds");
        check(raw->takeTx() == "@SIG,off\n@BAND,MW\n",
              "P1-10 @BAND sends @SIG,off before switching while @SIG active");
        check(controller.setExtTuneHz(7000000U), "P1-10 setExtTuneHz succeeds");
        check(raw->takeTx() == "@SIG,off\n@TUNE,7000000\n",
              "P1-10 @TUNE sends @SIG,off before tuning while @SIG active");

        raw->queueRx("@MODE,usb");
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        st = controller.snapshot();
        check(st.raw_mode == protocol::RawMode::Off &&
                  st.sig_format == protocol::SignalFormat::RealAf &&
                  st.iq_mode == "off" &&
                  st.disc_profile == protocol::DiscProfile::Off &&
                  st.iq_offset_hz == 0 && st.iq_bw_khz == 0,
              "P1-3 @MODE echo resets sig_format and @SIG metadata");

        raw->queueRx("@SIG,disc,fm28,fmt=real_disc,fs=48000,center=0,bw=28000,draft=0");
        raw->queueRx("M0");
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        st = controller.snapshot();
        check(st.raw_mode == protocol::RawMode::Off &&
                  st.sig_format == protocol::SignalFormat::RealAf &&
                  st.iq_mode == "off" &&
                  st.disc_profile == protocol::DiscProfile::Off &&
                  st.iq_offset_hz == 0 && st.iq_bw_khz == 0,
              "P1-3 M echo resets sig_format and @SIG metadata");

        // P1-8 regression: 3-token, 4-token (@SYS,tcp,set,pass,...), and whitespace variants are redacted.
        controller.clearLogs();
        check(controller.sendRaw("@SYS,tcp,password,TopSecretPw99"),
              "P1-8 sendRaw @SYS,tcp,password");
        check(controller.sendRaw("@SYS,tcp,pwd,AnotherSecret"),
              "P1-8 sendRaw @SYS,tcp,pwd");
        check(controller.sendRaw("@SYS,wifi,sta,MySsid,WifiSecret123"),
              "P1-8 sendRaw @SYS,wifi,sta");
        check(controller.sendRaw("@SYS,tcp,set,pass,FourTokenSecret4"),
              "P1-8 sendRaw @SYS,tcp,set,pass");
        check(controller.sendRaw("@SYS,tcp,set,password,FourTokenSecret5"),
              "P1-8 sendRaw @SYS,tcp,set,password");
        check(controller.sendRaw("@SYS,wifi,set,sta,HomeWifi,FourTokenSecret6"),
              "P1-8 sendRaw @SYS,wifi,set,sta");
        check(controller.sendRaw("@SYS, tcp , set , pass , SpacedSecret7"),
              "P1-8 sendRaw spaced @SYS, tcp , set , pass");
        bool sys_leaked = false;
        for (const auto& entry : controller.logs()) {
            if (entry.text.find("TopSecretPw99") != std::string::npos ||
                entry.text.find("AnotherSecret") != std::string::npos ||
                entry.text.find("WifiSecret123") != std::string::npos ||
                entry.text.find("FourTokenSecret4") != std::string::npos ||
                entry.text.find("FourTokenSecret5") != std::string::npos ||
                entry.text.find("FourTokenSecret6") != std::string::npos ||
                entry.text.find("SpacedSecret7") != std::string::npos) {
                sys_leaked = true;
            }
        }
        check(!sys_leaked, "P1-8 @SYS 3-token and 4-token credential variants strictly redacted in logs");

        // P1-9 / BL-1 regression: unsupported @OPT,step values (9000/5000) are rejected,
        // while 0 is accepted to reset hardware fine step back to default.
        raw->takeTx();
        check(!controller.setExtStep(9000U) && !controller.setExtStep(5000U),
              "P1-9 rejects invalid @OPT,step 9000/5000");
        check(raw->takeTx().empty(), "P1-9 nothing transmitted for invalid @OPT,step");
        check(controller.setExtStep(8330U) && controller.setExtStep(0U),
              "BL-1 setExtStep accepts 8330 and 0 reset");
        check(raw->takeTx() == "@OPT,step,8330\n@OPT,step,0\n",
              "BL-1 @OPT,step,0 reset transmitted cleanly");

        controller.disconnect();
    }

    // 2. SignalMode 3-tier parsing and ConsoleEngine Disc/IF unfiltered passthrough + raw WAV.
    SignalMode parsed_sm = SignalMode::Audio;
    check(parseSignalMode("audio", &parsed_sm) && parsed_sm == SignalMode::Audio &&
              parseSignalMode("iq40k", &parsed_sm) && parsed_sm == SignalMode::Iq40k &&
              parseSignalMode("disc_if", &parsed_sm) && parsed_sm == SignalMode::DiscIf &&
              !parseSignalMode("bogus", &parsed_sm),
          "SignalMode parses audio/iq40k/disc_if and rejects unknown");

    {
        engine::ConsoleEngine eng;
        eng.setSignalMode(SignalMode::DiscIf);
        check(eng.signalMode() == SignalMode::DiscIf && eng.isDiscIfPassthrough() &&
                  !eng.iqDemodulator().enabled(),
              "ConsoleEngine DiscIf mode disables narrowband IQ demod for unfiltered passthrough");

        const std::string wav_path = tempTestPath("tefdeck_disc_if_raw.wav");
        std::remove(wav_path.c_str());
        check(eng.startRecording(wav_path, audio::RecordingFormat::Wav),
              "ConsoleEngine starts raw WAV recording in DiscIf mode");
        // Feed a 12 kHz carrier tone (DRM/IF center) and verify wideband spectrum preserves it.
        std::vector<float> if12k(4096 * 2);
        for (size_t i = 0; i < 4096; ++i) {
            const float s =
                0.5f * std::sin(2.0f * 3.14159265f * 12000.0f * static_cast<float>(i) / 48000.0f);
            if12k[i * 2] = s;
            if12k[i * 2 + 1] = s;
        }
        eng.audio().pushExternalCapturedFrames(if12k.data(), 4096);
        eng.poll();
        check(eng.stopRecording(), "ConsoleEngine finalizes raw DiscIf WAV");
        auto spec = eng.spectrum().snapshot();
        size_t peak_bin = 0;
        for (size_t i = 1; i < spec.bins_db.size(); ++i) {
            if (spec.bins_db[i] > spec.bins_db[peak_bin]) peak_bin = i;
        }
        const float peak_hz =
            peak_bin < spec.frequencies_hz.size() ? spec.frequencies_hz[peak_bin] : 0.0f;
        std::ifstream wav_in(wav_path, std::ios::binary | std::ios::ate);
        const auto wav_bytes = wav_in.is_open() ? wav_in.tellg() : std::streampos(0);
        wav_in.close();
        std::remove(wav_path.c_str());
        check(!spec.iq_mode && std::fabs(peak_hz - 12000.0f) <= 100.0f && wav_bytes > 10000,
              "DiscIf passthrough preserves 12 kHz IF spectrum peak and writes raw WAV",
              "peak_hz=" + std::to_string(peak_hz));
    }

    // 3. SignalRoutingAdvisor covering all 6 user cases + boundaries.
    // Case 1: Single-cable USB + UAC + 40 kHz IQ + FT8 -> clean match, hint hidden.
    {
        RoutingContext ctx;
        ctx.control_plane = ControlPlane::UsbSerial;
        ctx.control_connected = true;
        ctx.data_plane = DataPlane::UsbUac;
        ctx.data_running = true;
        ctx.signal_mode = SignalMode::Iq40k;
        ctx.active_decoder = decode::DecoderMode::FT8;
        ctx.cap_has_i2s = protocol::TriState::True;
        ctx.iq_demod_mode = dsp::IqDemodMode::USB;
        ctx.iq_bandwidth_hz = 2700.0;
        const auto adv = SignalRoutingAdvisor::evaluate(ctx);
        check(adv.severity == HintSeverity::None &&
                  adv.flow_chain_en.find("Continuous IQ (48 kHz)") != std::string::npos &&
                  adv.flow_chain_en.find("USB 2.7k") != std::string::npos &&
                  adv.flow_chain_en.find("FT8") != std::string::npos,
              "Case 1 (USB IQ + FT8) emits flow chain and stays quiet");
    }

    // Case 2: Remote XDR TCP + RTP Push + Audio + APRS -> clean match, hint hidden.
    {
        RoutingContext ctx;
        ctx.control_plane = ControlPlane::XdrTcp;
        ctx.control_connected = true;
        ctx.data_plane = DataPlane::RtpPush;
        ctx.data_running = true;
        ctx.signal_mode = SignalMode::Audio;
        ctx.active_decoder = decode::DecoderMode::APRS;
        ctx.tuner_demod = protocol::Demod::NFM;
        const auto adv = SignalRoutingAdvisor::evaluate(ctx);
        check(adv.severity == HintSeverity::None &&
                  adv.flow_chain_en.find("RTP Audio") != std::string::npos &&
                  adv.flow_chain_en.find("APRS") != std::string::npos,
              "Case 2 (XDR TCP + RTP + APRS) matches cleanly with zero warning");
    }

    // Case 3: DP-666 (i2s=0) connected with no audio input -> gentle Info when idle, Warning when decoding.
    {
        RoutingContext ctx;
        ctx.control_plane = ControlPlane::UsbSerial;
        ctx.control_connected = true;
        ctx.data_plane = DataPlane::None;
        ctx.data_running = false;
        ctx.cap_has_i2s = protocol::TriState::False;
        ctx.active_decoder = decode::DecoderMode::Off;
        const auto idle_adv = SignalRoutingAdvisor::evaluate(ctx);
        ctx.active_decoder = decode::DecoderMode::FT8;
        const auto dec_adv = SignalRoutingAdvisor::evaluate(ctx);
        check(idle_adv.severity == HintSeverity::Info && idle_adv.hint_key == "no_i2s_audio" &&
                  idle_adv.action == HintAction::OpenDataPlane &&
                  dec_adv.severity == HintSeverity::Warning && dec_adv.hint_key == "no_i2s_audio",
              "Case 3 (i2s=0 without audio) surfaces gentle 3.5 mm cable guidance");
    }

    // Case 4: Standard Audio + connected TEF6686 in AM/FM + FT8/WEFAX/RTTY -> amber hint + SwitchToIq40k.
    {
        RoutingContext ctx;
        ctx.control_plane = ControlPlane::UsbSerial;
        ctx.control_connected = true;
        ctx.data_plane = DataPlane::LocalSoundCard;
        ctx.data_running = true;
        ctx.signal_mode = SignalMode::Audio;
        ctx.tuner_demod = protocol::Demod::AM;
        ctx.active_decoder = decode::DecoderMode::FT8;
        const auto adv = SignalRoutingAdvisor::evaluate(ctx);
        check(adv.severity == HintSeverity::Warning &&
                  adv.hint_key == "ssb_decoder_on_am_fm" &&
                  adv.action == HintAction::SwitchToIq40k &&
                  adv.hint_zh.find("连续 IQ（48 kHz）") != std::string::npos,
              "Case 4 (Audio mode + TEF6686 AM + FT8) shows amber hint with SwitchToIq40k action");
    }

    // Case 5: Standard Audio + DRM30 -> amber hint asking for Disc/IF or 40 kHz IQ.
    {
        RoutingContext ctx;
        ctx.control_plane = ControlPlane::UsbSerial;
        ctx.control_connected = true;
        ctx.data_plane = DataPlane::LocalSoundCard;
        ctx.data_running = true;
        ctx.signal_mode = SignalMode::Audio;
        ctx.active_decoder = decode::DecoderMode::DRM;
        ctx.cap_iq_supported = true; // e.g. 12 kHz Low-IF only (NOT complex IQ)
        ctx.cap_iq_complex_supported = false;
        const auto adv_disc = SignalRoutingAdvisor::evaluate(ctx);
        ctx.cap_iq_complex_supported = true;
        const auto adv_iq = SignalRoutingAdvisor::evaluate(ctx);
        check(adv_disc.severity == HintSeverity::Warning &&
                  adv_disc.hint_key == "drm_needs_if_or_iq" &&
                  adv_disc.action == HintAction::SwitchToDiscIf &&
                  adv_iq.action == HintAction::SwitchToIq40k,
              "Case 5 (Audio mode + DRM30) routes real IF to DiscIf and complex IQ to Iq40k");
    }

    // Case 6: Audio-Only mode with external SSB radio on sound card + FT8 -> zero false warning.
    {
        RoutingContext ctx;
        ctx.control_plane = ControlPlane::AudioOnly;
        ctx.control_connected = false;
        ctx.data_plane = DataPlane::LocalSoundCard;
        ctx.data_running = true;
        ctx.signal_mode = SignalMode::Audio;
        ctx.tuner_demod = protocol::Demod::WFM; // stale default must not trigger warning
        ctx.active_decoder = decode::DecoderMode::FT8;
        const auto adv = SignalRoutingAdvisor::evaluate(ctx);
        check(adv.severity == HintSeverity::None &&
                  adv.flow_chain_zh.find("FT8") != std::string::npos,
              "Case 6 (Audio-Only external SSB radio + FT8) stays completely silent");
    }

    // Additional boundaries: DiscIf wideband (no decoder / DRM) stays silent; DiscIf + FT8 gives gentle Info.
    {
        RoutingContext ctx;
        ctx.data_plane = DataPlane::LocalSoundCard;
        ctx.data_running = true;
        ctx.signal_mode = SignalMode::DiscIf;
        ctx.active_decoder = decode::DecoderMode::Off;
        const auto adv_idle = SignalRoutingAdvisor::evaluate(ctx);
        ctx.active_decoder = decode::DecoderMode::DRM;
        const auto adv_drm = SignalRoutingAdvisor::evaluate(ctx);
        ctx.active_decoder = decode::DecoderMode::FT8;
        const auto adv_ft8 = SignalRoutingAdvisor::evaluate(ctx);
        check(adv_idle.severity == HintSeverity::None &&
                  adv_idle.flow_chain_en.find("Disc / IF") != std::string::npos &&
                  adv_drm.severity == HintSeverity::None &&
                  adv_ft8.severity == HintSeverity::Info &&
                  adv_ft8.action == HintAction::SwitchToAudio,
              "Disc/IF mode matches wideband & DRM silently and gently advises Audio for AF decoders");
    }

    // 4. IQ mode automatic sideband linkage per decoder.
    {
        const auto r_ft8 = recommendedIqForDecoder(decode::DecoderMode::FT8);
        const auto r_wspr = recommendedIqForDecoder(decode::DecoderMode::WSPR);
        const auto r_wefax = recommendedIqForDecoder(decode::DecoderMode::WEFAX);
        const auto r_psk = recommendedIqForDecoder(decode::DecoderMode::PSK31);
        const auto r_nav = recommendedIqForDecoder(decode::DecoderMode::NAVTEX);
        const auto r_cw = recommendedIqForDecoder(decode::DecoderMode::CW);
        const auto r_off = recommendedIqForDecoder(decode::DecoderMode::Off);
        check(r_ft8.should_apply && r_ft8.mode == dsp::IqDemodMode::USB &&
                  r_wspr.should_apply && r_wspr.mode == dsp::IqDemodMode::USB &&
                  r_wefax.should_apply && r_wefax.mode == dsp::IqDemodMode::USB &&
                  r_psk.should_apply && r_psk.mode == dsp::IqDemodMode::USB &&
                  r_nav.should_apply && r_nav.mode == dsp::IqDemodMode::USB &&
                  r_cw.should_apply && r_cw.mode == dsp::IqDemodMode::CW &&
                  std::fabs(r_cw.bandwidth_hz - 500.0) < 1.0 && !r_off.should_apply,
              "IQ 40k auto-links recommended sideband/BW for FT8/WSPR/WEFAX/PSK31/NAVTEX/CW");
    }

    // 5. Decoder Quick Presets catalog & one-click apply (tune + mode + IQ sideband + decoder).
    {
        const auto& all = decoderQuickPresets();
        const auto featured = decoderQuickPresetsFor(decode::DecoderMode::Off);
        const auto ft8_list = decoderQuickPresetsFor(decode::DecoderMode::FT8);
        const auto wspr_list = decoderQuickPresetsFor(decode::DecoderMode::WSPR);
        const auto aprs_list = decoderQuickPresetsFor(decode::DecoderMode::APRS);
        const auto wefax_list = decoderQuickPresetsFor(decode::DecoderMode::WEFAX);
        const auto navtex_list = decoderQuickPresetsFor(decode::DecoderMode::NAVTEX);
        check(all.size() >= 20 && !featured.empty() && ft8_list.size() >= 4 &&
                  !wspr_list.empty() && !aprs_list.empty() && !wefax_list.empty() &&
                  !navtex_list.empty(),
              "Decoder Quick Presets populate FT8/FT4/WSPR/APRS/WEFAX/NAVTEX catalogs");

        auto transport = std::make_unique<LoopbackTransport>();
        LoopbackTransport* raw = transport.get();
        RadioController radio(std::move(transport));
        dsp::IqDemodulator iq;
        decode::DecoderEngine dec;
        SignalMode sm = SignalMode::Iq40k;
        iq.setEnabled(true);
        iq.setMode(dsp::IqDemodMode::AM);
        iq.setBandwidthHz(6000.0);

        check(radio.connect("loop", 115200), "Quick preset loopback connects");
        raw->queueRx("OK");
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        raw->takeTx();

        // Apply 20m FT8 preset -> tunes 14074 kHz, sets IQ to USB 2700 Hz, starts FT8,
        // and MUST NOT emit @MODE while in SignalMode::Iq40k (L2 P1-1 regression guard).
        const auto* ft8_20m = &ft8_list[1]; // 14074 kHz
        check(applyDecoderQuickPreset(&radio, &iq, &dec, &sm, *ft8_20m, true),
              "applyDecoderQuickPreset succeeds for 20m FT8");
        const std::string tx = raw->takeTx();
        check(tx.find("T14074") != std::string::npos &&
                  tx.find("@MODE") == std::string::npos &&
                  dec.activeMode() == decode::DecoderMode::FT8 &&
                  iq.config().mode == dsp::IqDemodMode::USB &&
                  std::fabs(iq.config().bandwidth_hz - 2700.0) < 1.0,
              "Quick preset tunes 14074 kHz, aligns IQ USB 2700 Hz, starts FT8, and never sends @MODE in Iq40k",
              "tx=" + tx);

        // Apply DRM preset from Audio mode -> switches signal mode to DiscIf and starts DRM.
        sm = SignalMode::Audio;
        iq.setEnabled(false);
        const auto drm_list = decoderQuickPresetsFor(decode::DecoderMode::DRM);
        check(!drm_list.empty() &&
                  applyDecoderQuickPreset(&radio, &iq, &dec, &sm, drm_list.front(), true) &&
                  sm == SignalMode::DiscIf && dec.activeMode() == decode::DecoderMode::DRM,
              "DRM quick preset promotes Audio signal mode to DiscIf and starts DRM");
        radio.disconnect();
    }
}

// 频谱自动路由引擎全矩阵单测：自动/手动、ESP32/STM32/基础板、WFM/SW/SSB/CW/NFM、音频开关态、回退与 allow_tap_to_tune。
void testSpectrumAutoRoutingMatrix()
{
    using namespace engine;

    auto make = [](protocol::Band band, protocol::Demod demod, bool direct, bool usb, bool fft,
                   bool audio_iq, bool audio_running, SpectrumSource selection) {
        SpectrumRoutingInput in;
        in.band = band;
        in.demod = demod;
        in.has_direct_if_iq = direct;
        in.has_usb_iq = usb;
        in.has_audio_fft = fft;
        in.has_audio_iq = audio_iq;
        in.audio_stream_running = audio_running;
        in.selection = selection;
        return in;
    };

    // 1. 默认 Auto · SW AM + ESP32 Extended(@IQ) -> 机内直采 ±20 kHz，允许点击调台。
    {
        const auto d = resolveSpectrumRoute(
            make(protocol::Band::SW, protocol::Demod::AM, true, false, true, false, false,
                 SpectrumSource::Auto));
        check(d.effective_source == SpectrumSource::DirectIf40k && d.is_auto &&
                  d.allow_tap_to_tune && !d.uses_usb_iq && !d.needs_audio_playback &&
                  d.fallback_reason == SpectrumFallbackReason::None,
              "Auto SW AM + ESP32 direct IF -> DirectIf40k (±20 kHz) with tap-to-tune");
    }

    // 2. Auto · 窄带 + 基础板/STM32 无 @IQ -> 音频频谱 AF，不哑音，禁用点击调台。
    {
        const auto d = resolveSpectrumRoute(
            make(protocol::Band::SW, protocol::Demod::USB, false, true, true, false, true,
                 SpectrumSource::Auto));
        check(d.effective_source == SpectrumSource::AudioFft && d.is_auto &&
                  !d.allow_tap_to_tune && !d.uses_usb_iq && !d.needs_audio_playback &&
                  d.fallback_reason == SpectrumFallbackReason::None,
              "Auto SW SSB without direct IF -> AudioFft and never auto-hijacks USB IQ");
    }

    // 3. Auto 所有窄带波段/模式（LW/MW/SW/AIR + AM/SAM/USB/LSB/CW/NFM）均符合规则。
    {
        const protocol::Band bands[] = {protocol::Band::LW, protocol::Band::MW,
                                        protocol::Band::SW, protocol::Band::AIR};
        for (protocol::Band b : bands) {
            const auto d = resolveSpectrumRoute(
                make(b, protocol::Demod::AM, true, false, true, false, true,
                     SpectrumSource::Auto));
            check(d.effective_source == SpectrumSource::DirectIf40k,
                  std::string("Auto narrowband band -> DirectIf40k: ") + protocol::bandName(b));
        }
        const protocol::Demod demods[] = {protocol::Demod::AM, protocol::Demod::SAM,
                                          protocol::Demod::USB, protocol::Demod::LSB,
                                          protocol::Demod::CW, protocol::Demod::NFM};
        for (protocol::Demod m : demods) {
            const auto d = resolveSpectrumRoute(
                make(protocol::Band::FM, m, true, false, true, false, true,
                     SpectrumSource::Auto));
            const auto d_no_direct = resolveSpectrumRoute(
                make(protocol::Band::FM, m, false, true, true, false, true,
                     SpectrumSource::Auto));
            check(d.effective_source == SpectrumSource::DirectIf40k && d.allow_tap_to_tune &&
                      d_no_direct.effective_source == SpectrumSource::AudioFft &&
                      !d_no_direct.allow_tap_to_tune,
                  std::string("Auto narrowband demod rule: ") + protocol::demodName(m));
        }
    }

    // 4. Auto · FM + WFM 宽带：音频频谱 0–16 kHz，禁止点击调台；音频未开启时提示播放。
    {
        const auto d_off = resolveSpectrumRoute(
            make(protocol::Band::FM, protocol::Demod::WFM, true, false, true, false, false,
                 SpectrumSource::Auto));
        check(d_off.effective_source == SpectrumSource::AudioFft && d_off.is_auto &&
                  !d_off.allow_tap_to_tune && d_off.needs_audio_playback &&
                  d_off.fallback_reason == SpectrumFallbackReason::None,
              "Auto FM WFM -> AudioFft (0-16 kHz), tap disabled, needs_audio_playback when stopped");
        const auto d_on = resolveSpectrumRoute(
            make(protocol::Band::FM, protocol::Demod::WFM, true, false, true, false, true,
                 SpectrumSource::Auto));
        check(d_on.effective_source == SpectrumSource::AudioFft && !d_on.needs_audio_playback &&
                  !d_on.allow_tap_to_tune,
              "Auto FM WFM with audio running -> AudioFft, no playback prompt");
        const auto d_oirt = resolveSpectrumRoute(
            make(protocol::Band::OIRT, protocol::Demod::WFM, true, false, true, false, true,
                 SpectrumSource::Auto));
        check(d_oirt.effective_source == SpectrumSource::AudioFft,
              "Auto OIRT + WFM wideband -> AudioFft");
    }

    // 5. Auto · 平台未实现音频 FFT 但有直采 -> 回退机内直采并标明原因。
    {
        const auto d = resolveSpectrumRoute(
            make(protocol::Band::FM, protocol::Demod::WFM, true, false, false, false, true,
                 SpectrumSource::Auto));
        check(d.effective_source == SpectrumSource::DirectIf40k && d.is_auto &&
                  d.allow_tap_to_tune &&
                  d.fallback_reason == SpectrumFallbackReason::AudioFftUnsupported,
              "Auto FM WFM without platform audio FFT falls back to DirectIf40k with reason");
        const auto d_none = resolveSpectrumRoute(
            make(protocol::Band::FM, protocol::Demod::WFM, false, true, false, false, false,
                 SpectrumSource::Auto));
        check(d_none.effective_source == SpectrumSource::AudioFft &&
                  d_none.needs_audio_playback && !d_none.uses_usb_iq &&
                  d_none.fallback_reason == SpectrumFallbackReason::AudioFftUnsupported,
              "Auto with no local FFT/direct never selects USB IQ and reports unsupported");
    }

    // 6. 硬护栏 1：Auto 在任何组合都不会尝试 UsbIq48k（即使它是唯一可用能力）。
    {
        const protocol::Band bands[] = {protocol::Band::FM, protocol::Band::SW,
                                        protocol::Band::MW};
        const protocol::Demod demods[] = {protocol::Demod::WFM, protocol::Demod::AM,
                                          protocol::Demod::USB, protocol::Demod::NFM};
        bool any_usb = false;
        for (protocol::Band b : bands) {
            for (protocol::Demod m : demods) {
                for (bool running : {false, true}) {
                    const auto d = resolveSpectrumRoute(
                        make(b, m, false, true, true, false, running, SpectrumSource::Auto));
                    if (d.effective_source == SpectrumSource::UsbIq48k || d.uses_usb_iq) {
                        any_usb = true;
                    }
                }
            }
        }
        check(!any_usb, "Auto mode never selects UsbIq48k under any band/mode/audio state");
    }

    // 7. 手动锁定：跨波段/模式保持不擅自切回。
    {
        const auto d_sw = resolveSpectrumRoute(
            make(protocol::Band::SW, protocol::Demod::AM, true, true, true, false, true,
                 SpectrumSource::AudioFft));
        const auto d_fm = resolveSpectrumRoute(
            make(protocol::Band::FM, protocol::Demod::WFM, true, true, true, false, false,
                 SpectrumSource::AudioFft));
        check(d_sw.effective_source == SpectrumSource::AudioFft && !d_sw.is_auto &&
                  d_fm.effective_source == SpectrumSource::AudioFft && !d_fm.is_auto &&
                  d_fm.needs_audio_playback && !d_fm.allow_tap_to_tune &&
                  d_sw.fallback_reason == SpectrumFallbackReason::None,
              "Manual AudioFft lock holds across SW AM <-> FM WFM without auto switching");
        const auto d_manual_direct = resolveSpectrumRoute(
            make(protocol::Band::FM, protocol::Demod::WFM, true, false, true, false, true,
                 SpectrumSource::DirectIf40k));
        check(d_manual_direct.effective_source == SpectrumSource::DirectIf40k &&
                  !d_manual_direct.is_auto && d_manual_direct.allow_tap_to_tune &&
                  !d_manual_direct.needs_audio_playback,
              "Manual DirectIf40k lock stays selected even on FM WFM");
        const auto d_manual_usb = resolveSpectrumRoute(
            make(protocol::Band::SW, protocol::Demod::AM, true, true, true, false, true,
                 SpectrumSource::UsbIq48k));
        check(d_manual_usb.effective_source == SpectrumSource::UsbIq48k &&
                  !d_manual_usb.is_auto && d_manual_usb.uses_usb_iq &&
                  d_manual_usb.allow_tap_to_tune && !d_manual_usb.needs_audio_playback &&
                  d_manual_usb.fallback_reason == SpectrumFallbackReason::None,
              "Manual UsbIq48k is allowed only when explicitly selected and available");
        const auto d_manual_audio_iq = resolveSpectrumRoute(
            make(protocol::Band::SW, protocol::Demod::AM, false, false, false, true, true,
                 SpectrumSource::AudioIq));
        check(d_manual_audio_iq.effective_source == SpectrumSource::AudioIq &&
                  !d_manual_audio_iq.allow_tap_to_tune && !d_manual_audio_iq.is_auto,
              "Manual AudioIq selectable on platform that supports it");
    }

    // 8. 手动锁定不可用回退 + 原因（从 ESP32 切到基础板等）。
    {
        const auto d_direct = resolveSpectrumRoute(
            make(protocol::Band::SW, protocol::Demod::AM, false, false, true, false, true,
                 SpectrumSource::DirectIf40k));
        check(d_direct.effective_source == SpectrumSource::AudioFft &&
                  d_direct.fallback_reason == SpectrumFallbackReason::DirectIfUnsupported &&
                  !d_direct.allow_tap_to_tune && !d_direct.is_auto,
              "Manual DirectIf40k on base board falls back to AudioFft with clear reason");
        const auto d_usb = resolveSpectrumRoute(
            make(protocol::Band::SW, protocol::Demod::AM, true, false, true, false, true,
                 SpectrumSource::UsbIq48k));
        check(d_usb.effective_source == SpectrumSource::AudioFft &&
                  d_usb.fallback_reason == SpectrumFallbackReason::UsbIqUnsupported,
              "Manual UsbIq48k unavailable falls back to AudioFft without hijack");
        const auto d_usb_direct_only = resolveSpectrumRoute(
            make(protocol::Band::SW, protocol::Demod::AM, true, false, false, false, true,
                 SpectrumSource::UsbIq48k));
        check(d_usb_direct_only.effective_source == SpectrumSource::DirectIf40k &&
                  d_usb_direct_only.fallback_reason ==
                      SpectrumFallbackReason::UsbIqUnsupported &&
                  d_usb_direct_only.allow_tap_to_tune,
              "Manual UsbIq48k unavailable falls back to direct IF when AudioFft missing");
        const auto d_fft = resolveSpectrumRoute(
            make(protocol::Band::SW, protocol::Demod::AM, true, false, false, false, true,
                 SpectrumSource::AudioFft));
        check(d_fft.effective_source == SpectrumSource::DirectIf40k &&
                  d_fft.fallback_reason == SpectrumFallbackReason::AudioFftUnsupported,
              "Manual AudioFft unsupported falls back to DirectIf40k with reason");
        const auto d_audio_iq = resolveSpectrumRoute(
            make(protocol::Band::SW, protocol::Demod::AM, false, false, true, false, true,
                 SpectrumSource::AudioIq));
        check(d_audio_iq.effective_source == SpectrumSource::AudioFft &&
                  d_audio_iq.fallback_reason == SpectrumFallbackReason::AudioIqUnsupported,
              "Manual AudioIq unsupported falls back to AudioFft with reason");
        const auto d_fft_stopped = resolveSpectrumRoute(
            make(protocol::Band::FM, protocol::Demod::WFM, false, false, true, false, false,
                 SpectrumSource::AudioFft));
        check(d_fft_stopped.effective_source == SpectrumSource::AudioFft &&
                  d_fft_stopped.needs_audio_playback,
              "Manual AudioFft needs audio playback when stream is stopped");
    }

    // 9. 键/解析往返与窄带判定。
    {
        SpectrumSource parsed = SpectrumSource::Auto;
        check(parseSpectrumSource("auto", &parsed) && parsed == SpectrumSource::Auto &&
                  parseSpectrumSource("direct_if_40k", &parsed) &&
                  parsed == SpectrumSource::DirectIf40k &&
                  parseSpectrumSource("usb_iq_48k", &parsed) &&
                  parsed == SpectrumSource::UsbIq48k &&
                  parseSpectrumSource("audio_fft", &parsed) &&
                  parsed == SpectrumSource::AudioFft &&
                  parseSpectrumSource("audio_iq", &parsed) &&
                  parsed == SpectrumSource::AudioIq &&
                  !parseSpectrumSource("bogus", &parsed) &&
                  std::string(spectrumSourceKey(SpectrumSource::Auto)) == "auto" &&
                  std::string(spectrumFallbackReasonKey(
                      SpectrumFallbackReason::DirectIfUnsupported)) ==
                      "direct_if_unsupported",
              "Spectrum source keys and parser round-trip");
        check(isNarrowbandSpectrumScene(protocol::Band::MW, protocol::Demod::WFM) &&
                  isNarrowbandSpectrumScene(protocol::Band::FM, protocol::Demod::NFM) &&
                  isNarrowbandSpectrumScene(protocol::Band::FM, protocol::Demod::USB) &&
                  !isNarrowbandSpectrumScene(protocol::Band::FM, protocol::Demod::WFM) &&
                  !isNarrowbandSpectrumScene(protocol::Band::OIRT, protocol::Demod::WFM),
              "Narrowband scene classification matches band/demod matrix");
    }

    // 10. @CAP,rx,feat 的 dsp_ring_iq 独立能力位 + STM32/ESP32 区分。
    {
        auto transport = std::make_unique<LoopbackTransport>();
        LoopbackTransport* raw = transport.get();
        RadioController controller(std::move(transport));
        check(controller.connect("loop", 115200), "cap test loopback connects");
        raw->queueRx("OK");
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        raw->queueRx("@CAP,proto=1,fw=esp32-test,board=esp32s3,chip=TEF6686");
        raw->queueRx("@CAP,rx,bands=fm|lw|mw|sw|air,demod=wfm|am|usb|lsb|cw|sam|nfm,feat=fmsi|mpx|dsp_ring_iq|sweep");
        raw->queueRx("@CAP,sig,paths=af|iq|if,iq_modes=mem,sig_bw=40");
        raw->queueRx("@CAP,END");
        std::this_thread::sleep_for(std::chrono::milliseconds(80));
        const auto st = controller.snapshot();
        check(st.cap_dsp_ring_iq_known && st.cap_dsp_ring_iq &&
                  st.cap_iq_supported && st.cap_mpx_spectrum,
              "@CAP,rx,feat dsp_ring_iq token sets independent cap_dsp_ring_iq field");
        check(hostSupportsDirectIfIq(true, true, st.cap_iq_supported,
                                     st.cap_dsp_ring_iq_known, st.cap_dsp_ring_iq,
                                     true, protocol::Demod::AM) &&
                  !hostSupportsDirectIfIq(true, true, st.cap_iq_supported,
                                          st.cap_dsp_ring_iq_known, st.cap_dsp_ring_iq,
                                          true, protocol::Demod::WFM),
              "dsp_ring_iq capability allows @IQ in non-WFM and rejects WFM");
        controller.disconnect();
    }
    {
        auto transport = std::make_unique<LoopbackTransport>();
        LoopbackTransport* raw = transport.get();
        RadioController controller(std::move(transport));
        check(controller.connect("loop", 115200), "stm32 cap test connects");
        raw->queueRx("OK");
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        raw->queueRx("@CAP,proto=1,fw=auto-full,board=stm32f072,chip=TEF6686");
        raw->queueRx("@CAP,rx,bands=fm|lw|mw|sw,demod=wfm|am|usb|lsb|cw|sam|nfm,feat=fmsi|mpx|sweep");
        raw->queueRx("@CAP,sig,paths=af|iq,iq_modes=mem,sig_bw=40");
        raw->queueRx("@CAP,END");
        std::this_thread::sleep_for(std::chrono::milliseconds(80));
        const auto st = controller.snapshot();
        check(!st.cap_dsp_ring_iq_known && !st.cap_dsp_ring_iq && st.cap_iq_supported,
              "STM32 @CAP keeps audio IQ capability but has no dsp_ring_iq");
        check(!hostSupportsDirectIfIq(true, true, st.cap_iq_supported,
                                      st.cap_dsp_ring_iq_known, st.cap_dsp_ring_iq,
                                      false, protocol::Demod::AM) &&
                  hostSupportsDirectIfIq(true, true, st.cap_iq_supported,
                                         false, false, true, protocol::Demod::AM),
              "STM32 (USB serial) is never misdetected as @IQ direct IF; old ESP32 XDR TCP falls back safely");
        controller.disconnect();
    }

    // 11. mem 模式禁止附带第 4 个带宽参数。
    {
        const std::string mem_cmd = protocol::commandExtSigIq("mem", 17);
        check(mem_cmd == "@SIG,iq,mem" &&
                  protocol::commandExtSigIq("offset12", 17) == "@SIG,iq,offset12,17",
              "@SIG,iq,mem never appends bandwidth parameter; offset modes unchanged");
    }
}

void testExtendedXdrProtocolUpgrades()
{
    using namespace engine;

    // 1. P0-1: Multi-line @CAP,proto=1 incremental merge + unknown group tolerance + @CAP,END.
    {
        auto transport = std::make_unique<LoopbackTransport>();
        LoopbackTransport* raw = transport.get();
        RadioController controller(std::move(transport));
        check(controller.connect("loop", 115200), "Extended @CAP proto=1 loopback connects");
        raw->queueRx("OK");
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        raw->takeTx();

        // Start proto=1 block: has_capabilities remains false until @CAP,END.
        raw->queueRx("@CAP,proto=1,fw=0.2.0,board=headless_esp32s3,chip=TEF6686,patch=205,rtc=ds3231");
        raw->queueRx("@CAP,rx,bands=fm|lw|mw|sw|oirt|air,demod=wfm|nfm|am|sam|usb|lsb|cw,feat=fmsi_unlocked|mpx|polar|dec,am_flt=14,fm_flt=5");
        raw->queueRx("@CAP,sig,i2s=1,fs=48000,paths=af|disc|if,disc=nfm12|fm28,iq_modes=zero_if|offset6|offset12,sig_bw=12|17,iq_draft=0");
        raw->queueRx("@CAP,net,http_port=8080,audio_ws=/ws/audio,audio_http=/pcm,rtsp_port=8554,rtp_push=1,rtp_port=5010,rtp_fmt=l16_48k_2ch");
        raw->queueRx("@CAP,future_ext,unknown_key=999");
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
        auto mid = controller.snapshot();
        check(!mid.has_capabilities && mid.cap_proto_version == 1 &&
                  mid.board_id == "headless_esp32s3" && mid.rtc_chip == "ds3231",
              "@CAP,proto=1 merges segments incrementally before @CAP,END");

        raw->queueRx("@CAP,END");
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        auto st = controller.snapshot();
        check(st.has_capabilities && st.cap_proto_version == 1 &&
                  st.firmware_version == "0.2.0" && st.chip_model == "TEF6686" &&
                  st.chip_version == 205 && st.cap_air && st.cap_oirt && st.cap_ssb &&
                  st.cap_fmsi_unlocked && st.cap_am_filters == 14 && st.cap_fm_own_filters == 5 &&
                  st.cap_has_i2s == protocol::TriState::True && st.cap_sig_fs_hz == 48000 &&
                  st.cap_disc_supported && st.cap_iq_lowif12 && !st.cap_iq_complex_supported &&
                  st.cap_has_net && st.cap_net_http_port == 8080 &&
                  st.cap_net_audio_http == "/pcm" && st.cap_net_audio_ws == "/ws/audio" &&
                  st.cap_net_rtsp_port == 8554 && st.cap_net_rtp_push &&
                  st.cap_net_rtp_port == 5010 && st.cap_net_rtp_fmt == "l16_48k_2ch",
              "@CAP,END finalizes merged proto=1 rx/sig/net capabilities and ignores unknown groups");

        // 2. P0-4: Companion network audio endpoint builder from @CAP,net.
        check(buildCompanionHttpAudioUrl("192.168.1.50", st) == "http://192.168.1.50:8080/pcm" &&
                  buildCompanionHttpAudioUrl("fe80::1", st) == "http://[fe80::1]:8080/pcm" &&
                  companionRtpPort(st, 5004) == 5010,
              "@CAP,net builds companion HTTP Pull URL (IPv4/IPv6 + port) and RTP port");

        RadioState st_port80 = st;
        st_port80.cap_net_http_port = 80;
        st_port80.cap_net_audio_http = "/audio";
        RadioState st_no_http = st;
        st_no_http.cap_net_audio_http.clear();
        RadioState st_legacy;
        check(buildCompanionHttpAudioUrl("10.0.0.5", st_port80) == "http://10.0.0.5/audio" &&
                  buildCompanionHttpAudioUrl("10.0.0.5", st_no_http).empty() &&
                  buildCompanionHttpAudioUrl("10.0.0.5", st_legacy) == "http://10.0.0.5/audio",
              "@CAP,net handles port 80, explicit empty audio_http, and legacy fallback");

        // Security regression (L2 P1-1): reject cross-host SSRF, https://, malformed paths,
        // userinfo '@', protocol-relative '//', and clamp out-of-range http_port to 80.
        {
            RadioState s = st;
            s.cap_net_audio_http = "http://127.0.0.1:9000/internal";
            const bool rej_loopback = buildCompanionHttpAudioUrl("192.168.1.50", s).empty();
            s.cap_net_audio_http = "http://169.254.169.254/latest/meta-data";
            const bool rej_meta = buildCompanionHttpAudioUrl("192.168.1.50", s).empty();
            s.cap_net_audio_http = "https://192.168.1.50/audio";
            const bool rej_https = buildCompanionHttpAudioUrl("192.168.1.50", s).empty();
            s.cap_net_audio_http = "//evil.example/audio";
            const bool rej_proto_rel = buildCompanionHttpAudioUrl("192.168.1.50", s).empty();
            s.cap_net_audio_http = "relative/no-leading-slash";
            const bool rej_no_slash = buildCompanionHttpAudioUrl("192.168.1.50", s).empty();
            s.cap_net_audio_http = "/audio\r\nX-Inject: 1";
            const bool rej_crlf = buildCompanionHttpAudioUrl("192.168.1.50", s).empty();
            s.cap_net_audio_http = "/audio with space";
            const bool rej_space = buildCompanionHttpAudioUrl("192.168.1.50", s).empty();
            s.cap_net_audio_http = "http://user@192.168.1.50/audio";
            const bool rej_at = buildCompanionHttpAudioUrl("192.168.1.50", s).empty();
            // Strict same-host absolute http:// URL is allowed.
            s.cap_net_audio_http = "http://192.168.1.50:8080/pcm";
            const bool ok_same_host =
                buildCompanionHttpAudioUrl("192.168.1.50", s) == "http://192.168.1.50:8080/pcm";
            // Out-of-range ports safely fall back to port 80.
            s.cap_net_audio_http = "/audio";
            s.cap_net_http_port = -5;
            const bool ok_neg_port =
                buildCompanionHttpAudioUrl("192.168.1.50", s) == "http://192.168.1.50/audio";
            s.cap_net_http_port = 99999;
            const bool ok_high_port =
                buildCompanionHttpAudioUrl("192.168.1.50", s) == "http://192.168.1.50/audio";
            check(rej_loopback && rej_meta && rej_https && rej_proto_rel && rej_no_slash &&
                      rej_crlf && rej_space && rej_at && ok_same_host && ok_neg_port &&
                      ok_high_port,
                  "buildCompanionHttpAudioUrl rejects cross-host SSRF/https/malformed paths and clamps ports");

            // Switching to a new server with fresh RadioState{} must not inherit old cap_net.
            check(buildCompanionHttpAudioUrl("10.10.10.2", RadioState {}) ==
                      "http://10.10.10.2/audio",
                  "Fresh server switch uses default RadioState without inheriting stale cap_net");
        }

        // Security regression (L2 P2-2): cap state_.capabilities map size against unknown-group flood.
        {
            for (int i = 0; i < 200; ++i) {
                raw->queueRx("@CAP,unk" + std::to_string(i) + ",k1=v1,k2=v2");
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(80));
            const auto flooded = controller.snapshot();
            check(flooded.capabilities.size() <= 256U && flooded.cap_has_net &&
                      flooded.cap_net_http_port == 8080 && flooded.cap_net_audio_http == "/pcm",
                  "@CAP unknown-group flood is bounded at <= 256 entries without corrupting typed caps",
                  "size=" + std::to_string(flooded.capabilities.size()));
        }

        // 3. P0-5 + P1-1: With Extended mode active, smart helpers emit @ commands and requestStateDump sends @INFO.
        raw->takeTx();
        check(controller.setBandSmart(protocol::Band::SW) &&
                  controller.tuneSmartHz(14074000U) &&
                  controller.setDemodSmart(protocol::Demod::USB) &&
                  controller.setBandwidthSmart(2700) &&
                  controller.setSsbAgcSmart(true) &&
                  controller.setExtStep(8330U) &&
                  controller.setExtMuteTune(true) &&
                  controller.setExtSamSide(2) &&
                  controller.setExtPolar(2) &&
                  controller.setExtFmsi(true) &&
                  controller.setExtFmsi() &&
                  controller.requestStateDump(),
              "Smart helpers and requestStateDump succeed in Extended mode");
        const std::string ext_tx = raw->takeTx();
        check(ext_tx.find("@BAND,SW") != std::string::npos &&
                  ext_tx.find("@TUNE,14074000") != std::string::npos &&
                  ext_tx.find("@MODE,usb") != std::string::npos &&
                  ext_tx.find("@BW,2700") != std::string::npos &&
                  ext_tx.find("@OPT,ssb_agc,fast") != std::string::npos &&
                  ext_tx.find("@OPT,step,8330") != std::string::npos &&
                  ext_tx.find("@OPT,mute_tune,1") != std::string::npos &&
                  ext_tx.find("@OPT,sam_side,lsb") != std::string::npos &&
                  ext_tx.find("@OPT,polar,mono") != std::string::npos &&
                  ext_tx.find("@OPT,fmsi,1\n") != std::string::npos &&
                  ext_tx.find("@OPT,fmsi\n") != std::string::npos &&
                  ext_tx.find("@INFO\n") != std::string::npos &&
                  ext_tx.find("M?") == std::string::npos &&
                  ext_tx.find("T?") == std::string::npos,
              "In Extended mode, smart helpers send @BAND/@TUNE/@MODE/@BW/@OPT/@INFO",
              "tx=" + ext_tx);

        // Log redaction check for @SYS,tcp,pass, and @SYS,wifi,sta, plus case-insensitive/trimmed NP,/WF,.
        controller.sendRaw("@SYS,tcp,pass,TcpSecret999");
        controller.sendRaw("@SYS,wifi,sta,HomeSSID,WifiSecret888");
        controller.sendRaw("  np,LegacyTcpPw");
        controller.sendRaw("\twf,LegacySsid,LegacyWifiPw");
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        std::string combined_logs;
        for (const auto& entry : controller.logs()) {
            combined_logs += entry.text + "\n";
        }
        check(combined_logs.find("TcpSecret999") == std::string::npos &&
                  combined_logs.find("WifiSecret888") == std::string::npos &&
                  combined_logs.find("LegacyTcpPw") == std::string::npos &&
                  combined_logs.find("LegacyWifiPw") == std::string::npos &&
                  combined_logs.find("@SYS,tcp,pass,<redacted>") != std::string::npos &&
                  combined_logs.find("@SYS,wifi,sta,HomeSSID,<redacted>") != std::string::npos &&
                  combined_logs.find("np,<redacted>") != std::string::npos &&
                  combined_logs.find("wf,LegacySsid,<redacted>") != std::string::npos,
              "@SYS,tcp,pass / @SYS,wifi,sta / NP / WF passwords are strictly redacted in logs");

        // 4. P1-2: Non-repeat batched U line without UB/UE auto-clears scan_active.
        check(controller.startScan(87500, 88000, 100, 0, false),
              "Non-repeat scan starts for batched U auto-clear check");
        raw->queueRx("U87500=12.5,87600=24.0,87700=18.0");
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        auto scan_st = controller.snapshot();
        check(!scan_st.scan_active && scan_st.scan_points.size() == 3,
              "Non-repeat batched U line without UB/UE automatically clears scan_active");

        controller.disconnect();
    }

    // 5a. Dual-mode negotiation: 400ms @CAP timeout -> Standard XDR mode (PE5PVB v3.0.0).
    {
        auto transport = std::make_unique<LoopbackTransport>();
        LoopbackTransport* raw = transport.get();
        RadioController controller(std::move(transport));
        check(controller.connect("loop", 115200), "Standard XDR timeout loopback connects");
        raw->queueRx("OK");
        // Send PE5PVB v3.0.0 S frame with double newline \n\n and no @CAP reply.
        raw->queueRx("Ss45.5,12,8,150\n\n");
        std::this_thread::sleep_for(std::chrono::milliseconds(480));
        raw->takeTx(); // drain initial x + @CAP probe

        auto std_st = controller.snapshot();
        check(std_st.protocol_mode == protocol::ProtocolMode::StandardXdr &&
                  !std_st.has_capabilities &&
                  std_st.has_level && std::fabs(std_st.level_dbf - 45.5) < 1e-6,
              "400ms @CAP timeout enters Standard XDR mode and tolerates double-newline S frames");

        check(!controller.isExtendedMode() && controller.isStandardXdrMode() &&
                  controller.setBandSmart(protocol::Band::SW) &&
                  controller.tuneSmartHz(98100000U) &&
                  controller.tuneSmartKhz(7074U) &&
                  controller.setDemodSmart(protocol::Demod::WFM) &&
                  controller.setDemodSmart(protocol::Demod::USB) &&
                  controller.setBandwidthSmart(56000) &&
                  !controller.setSsbAgcSmart(true) &&
                  !controller.enterSigIf(12) &&
                  !controller.requestDiag(),
              "Standard XDR mode falls back to M/T/W and blocks @ commands");
        const std::string legacy_tx = raw->takeTx();
        check(legacy_tx.find('@') == std::string::npos &&
                  legacy_tx.find("M1\n") != std::string::npos &&
                  legacy_tx.find("T98100\n") != std::string::npos &&
                  legacy_tx.find("T7074\n") != std::string::npos &&
                  legacy_tx.find("M0\n") != std::string::npos &&
                  legacy_tx.find("W56000\n") != std::string::npos,
              "Standard XDR mode emits pure Layer A M0/M1/T/W with zero @ commands",
              "tx=" + legacy_tx);
        controller.disconnect();
    }

    // 5b. Dual-mode negotiation: immediate @ERR,unknown -> Standard XDR mode.
    {
        auto transport = std::make_unique<LoopbackTransport>();
        LoopbackTransport* raw = transport.get();
        RadioController controller(std::move(transport));
        check(controller.connect("loop", 115200), "@ERR,unknown fallback loopback connects");
        raw->queueRx("OK");
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        raw->queueRx("@ERR,unknown");
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        check(controller.isStandardXdrMode() && !controller.hasCapabilities(),
              "@ERR,unknown immediately transitions probing session to Standard XDR mode");
        controller.disconnect();
    }

    // 5c. P0-1: Truncated @CAP,proto=1 (missing @CAP,END) must still time out to StandardXdr.
    {
        auto transport = std::make_unique<LoopbackTransport>();
        LoopbackTransport* raw = transport.get();
        RadioController controller(std::move(transport));
        check(controller.connect("loop", 115200), "Truncated @CAP loopback connects");
        raw->queueRx("OK");
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        raw->queueRx("@CAP,proto=1,fw=0.2.0,board=test,chip=TEF6686,patch=102");
        std::this_thread::sleep_for(std::chrono::milliseconds(480));
        check(controller.isStandardXdrMode() && !controller.hasCapabilities(),
              "Truncated @CAP,proto=1 without @CAP,END still falls back to StandardXdr after 400ms");
        controller.disconnect();
    }

    // 5d. P0-2, P1-3, P1-4: AIR+AM keeps FM-family mode, unsorted sig_bw sorts asc, @INFO syncs/clears sig fields.
    {
        auto transport = std::make_unique<LoopbackTransport>();
        LoopbackTransport* raw = transport.get();
        RadioController controller(std::move(transport));
        check(controller.connect("loop", 115200), "AIR+AM / sig_bw / @INFO loopback connects");
        raw->queueRx("OK");
        raw->queueRx("@CAP,proto=1,fw=0.2.0,board=test,chip=TEF6686,patch=102");
        raw->queueRx("@CAP,sig,i2s=1,fs=48000,paths=af|disc|if,sig_bw=40|17|12|17");
        raw->queueRx("@CAP,END");
        raw->queueRx("@SIG,if,17,fmt=real_if,fs=48000,center=12000,bw=17000,draft=0");
        raw->queueRx("@INFO,band=AIR,mode=am,freq=121500000,bw=6000,sig=off,fmt=off,draft=0,stage=3");
        std::this_thread::sleep_for(std::chrono::milliseconds(80));
        auto st = controller.snapshot();
        check(st.cap_sig_bw_options.size() == 3 &&
                  st.cap_sig_bw_options[0] == 12 &&
                  st.cap_sig_bw_options[1] == 17 &&
                  st.cap_sig_bw_options[2] == 40,
              "unsorted duplicate sig_bw=40|17|12|17 is sorted ascending and deduplicated");
        check(st.band == protocol::Band::AIR &&
                  st.demod == protocol::Demod::AM &&
                  st.mode == protocol::TunerMode::FM &&
                  protocol::maxFreqHz(st.band, true) == 327100000U,
              "AIR + AM keeps FM-family TunerMode and full-range VHF/UHF tuning ceiling");
        check(st.has_info && st.info_stage == 3 &&
                  st.raw_mode == protocol::RawMode::Off &&
                  st.iq_mode == "off" && st.disc_profile == protocol::DiscProfile::Off &&
                  st.sig_center_hz == 0 && st.sig_bw_hz == 0,
              "@INFO with sig=off clears stale baseband iq_mode/disc_profile/center/bw");
        controller.disconnect();
    }

    // 6. P0-3: Baseband fmt=real_if vs fmt=complex_iq auto-routing in ConsoleEngine.
    {
        engine::ConsoleEngine eng;
        auto transport = std::make_unique<LoopbackTransport>();
        LoopbackTransport* raw = transport.get();
        eng.radio().setTransport(std::move(transport));
        check(eng.radio().connect("loop", 115200), "fmt routing ConsoleEngine connects");
        raw->queueRx("OK");
        std::this_thread::sleep_for(std::chrono::milliseconds(40));

        // Firmware echoes 12 kHz real Low-IF -> MUST route to DiscIf (NOT Iq40k).
        raw->queueRx("@SIG,if,12,fmt=real_if,fs=48000,center=12000,bw=12000,draft=0");
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        eng.poll();
        auto rs1 = eng.radio().snapshot();
        check(rs1.sig_format == protocol::SignalFormat::RealIf &&
                  rs1.sig_fs_hz == 48000 && rs1.sig_center_hz == 12000 && rs1.sig_bw_hz == 12000 &&
                  eng.signalMode() == SignalMode::DiscIf && !eng.iqDemodulator().enabled(),
              "fmt=real_if routes ConsoleEngine to SignalMode::DiscIf (never complex IQ)");

        // Firmware echoes true complex IQ -> routes to Iq40k.
        raw->queueRx("@SIG,iq,zero_if,fmt=complex_iq,fs=48000,center=0,bw=40000,draft=0");
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        eng.poll();
        auto rs2 = eng.radio().snapshot();
        check(rs2.sig_format == protocol::SignalFormat::ComplexIq &&
                  eng.signalMode() == SignalMode::Iq40k && eng.iqDemodulator().enabled(),
              "fmt=complex_iq routes ConsoleEngine to SignalMode::Iq40k");

        // Firmware echoes @SIG,off -> returns to Audio.
        raw->queueRx("@SIG,off,fmt=off,fs=48000,center=0,bw=0,draft=0");
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        eng.poll();
        check(eng.signalMode() == SignalMode::Audio && !eng.iqDemodulator().enabled(),
              "@SIG,off returns ConsoleEngine to SignalMode::Audio");
        eng.radio().disconnect();
    }
}

void testOscilloscopeAutoScaleAndScanZoom()
{
    // 1. Real-time Audio Oscilloscope: rising-edge zero-crossing trigger, clamping, and IQ feed.
    {
        dsp::SpectrumConfig cfg;
        cfg.fft_size = 1024;
        cfg.sample_rate = 48000.0f;
        dsp::SpectrumAnalyzer analyzer(cfg);

        // Feed 1 kHz sine wave (0.4 amplitude) over 60 ms (2880 samples).
        constexpr size_t kN = 2880;
        std::vector<float> sine(kN, 0.0f);
        for (size_t i = 0; i < kN; ++i) {
            sine[i] = 0.4f * std::sin(2.0f * 3.14159265f * 1000.0f *
                                      static_cast<float>(i) / 48000.0f + 1.1f);
        }
        analyzer.process(sine.data(), sine.size());
        const dsp::OscilloscopeSnapshot snap1 = analyzer.oscilloscopeSnapshot(20.0f, 1.0f, 256);
        check(snap1.triggered, "Oscilloscope locks rising-edge zero crossing on 1 kHz sine");
        check(snap1.samples.size() == 256, "Oscilloscope honors max_points downsampling");
        check(snap1.samples[0] >= -0.05f && snap1.samples[0] <= 0.15f &&
                  snap1.samples[2] > snap1.samples[0],
              "Oscilloscope waveform starts near 0 on a rising slope");
        check(snap1.peak_amplitude > 0.35f && snap1.peak_amplitude < 0.45f &&
                  snap1.rms_amplitude > 0.25f && snap1.rms_amplitude < 0.32f,
              "Oscilloscope reports accurate peak and RMS");

        // Amplitude gain scales output and clamps invalid window_ms / gain safely (2 ms @ 48 kHz = 96 samples).
        const dsp::OscilloscopeSnapshot snap2 = analyzer.oscilloscopeSnapshot(0.1f, 2.0f, 128);
        check(snap2.window_ms >= 2.0f && snap2.gain == 2.0f && snap2.samples.size() == 96,
              "Oscilloscope clamps window_ms floor and applies 2x gain");
        float max_abs_2 = 0.0f;
        for (float v : snap2.samples) {
            max_abs_2 = std::max(max_abs_2, std::fabs(v));
        }
        check(max_abs_2 > 0.7f && max_abs_2 <= 0.85f,
              "Oscilloscope 2x gain doubles 0.4 sine amplitude to ~0.8");

        // Silence / DC offset falls back cleanly to free-run (triggered == false).
        std::vector<float> dc(8192, 0.25f);
        analyzer.pushOscilloscopeAudio(dc.data(), dc.size());
        const dsp::OscilloscopeSnapshot snap_dc = analyzer.oscilloscopeSnapshot(10.0f, 1.0f, 64);
        check(!snap_dc.triggered && snap_dc.samples.size() == 64 &&
                  std::fabs(snap_dc.rms_amplitude - 0.25f) < 0.01f,
              "Oscilloscope falls back to free-run on constant DC signal");
    }

    // 2. Adaptive / Auto Scale Waterfall: anti-flicker asymmetric EMA, min span, NaN resilience.
    {
        dsp::WaterfallAutoScaleConfig acfg;
        acfg.enabled = true;
        acfg.min_span_db = 24.0f;
        acfg.alpha_expand = 0.30f;
        acfg.alpha_decay = 0.05f;
        dsp::WaterfallAutoScale auto_scale(acfg);

        // Baseline noise floor at -95 dB with one peak at -45 dB.
        std::vector<float> quiet(256, -95.0f);
        quiet[100] = -45.0f;
        quiet[101] = -46.0f;
        quiet[102] = -47.0f;
        quiet[103] = -48.0f;
        quiet[104] = -49.0f;
        quiet[105] = -50.0f;
        auto_scale.update(quiet.data(), quiet.size());
        const float init_lo = auto_scale.minDb();
        const float init_hi = auto_scale.maxDb();
        check(init_hi - init_lo >= 24.0f, "WaterfallAutoScale enforces >= 24 dB span");

        // Sudden strong burst to -10 dB expands rapidly (alpha_expand).
        std::vector<float> burst = quiet;
        for (size_t i = 95; i <= 110; ++i) burst[i] = -10.0f;
        auto_scale.update(burst.data(), burst.size());
        const float after_burst_hi = auto_scale.maxDb();
        const float expand_delta = after_burst_hi - init_hi;

        // Return to quiet decays much more slowly (alpha_decay < alpha_expand) to prevent flicker.
        auto_scale.update(quiet.data(), quiet.size());
        const float after_quiet_hi = auto_scale.maxDb();
        const float decay_delta = after_burst_hi - after_quiet_hi;
        check(expand_delta > 5.0f && decay_delta > 0.0f && decay_delta < expand_delta * 0.5f,
              "WaterfallAutoScale expands quickly on bursts and decays slowly to avoid flicker");

        // NaN / Inf bins are safely ignored without poisoning smoothed bounds.
        std::vector<float> corrupt = {std::numeric_limits<float>::quiet_NaN(),
                                      std::numeric_limits<float>::infinity(),
                                      -std::numeric_limits<float>::infinity()};
        auto_scale.update(corrupt.data(), corrupt.size());
        check(std::isfinite(auto_scale.minDb()) && std::isfinite(auto_scale.maxDb()),
              "WaterfallAutoScale ignores NaN/Inf frames");

        // Disabling returns fixed bounds immediately.
        acfg.enabled = false;
        acfg.fixed_min_db = -105.0f;
        acfg.fixed_max_db = -15.0f;
        auto_scale.configure(acfg);
        check(std::fabs(auto_scale.minDb() - (-105.0f)) < 1e-4f &&
                  std::fabs(auto_scale.maxDb() - (-15.0f)) < 1e-4f,
              "WaterfallAutoScale falls back to fixed bounds when disabled");

        // Narrow hard range clamps min_span_db <= hard_max_db - hard_min_db (no inverted clamp UB).
        {
            dsp::WaterfallAutoScaleConfig narrow_cfg;
            narrow_cfg.enabled = true;
            narrow_cfg.hard_min_db = -80.0f;
            narrow_cfg.hard_max_db = -40.0f;
            narrow_cfg.min_span_db = 60.0f; // exceeds 40 dB hard span
            dsp::WaterfallAutoScale narrow_scale(narrow_cfg);
            narrow_scale.update(quiet.data(), quiet.size());
            check(std::isfinite(narrow_scale.minDb()) && std::isfinite(narrow_scale.maxDb()) &&
                      narrow_scale.minDb() >= -80.0f && narrow_scale.maxDb() <= -40.0f &&
                      narrow_scale.maxDb() > narrow_scale.minDb(),
                  "WaterfallAutoScale clamps min_span_db to narrow hard_max - hard_min without UB");
        }

        // SpectrumAnalyzer snapshot populates valid auto_min_db / auto_max_db.
        dsp::SpectrumAnalyzer spec_an;
        std::vector<float> tone(4096, 0.0f);
        for (size_t i = 0; i < tone.size(); ++i) {
            tone[i] = 0.5f * std::sin(2.0f * 3.14159265f * 1500.0f *
                                      static_cast<float>(i) / 48000.0f);
        }
        spec_an.process(tone.data(), tone.size());
        const auto s = spec_an.snapshot();
        check(std::isfinite(s.auto_min_db) && std::isfinite(s.auto_max_db) &&
                  (s.auto_max_db - s.auto_min_db) >= 24.0f,
              "SpectrumSnapshot exposes finite adaptive auto_min_db/auto_max_db bounds");
    }

    // 3. Band Scan Zoom & Pan viewport bounds.
    {
        engine::ScanViewport vp;
        vp.setFullRange(520.0, 1710.0, 9.0);
        check(std::fabs(vp.zoomRatio() - 1.0) < 1e-6 &&
                  std::fabs(vp.view_from_khz - 520.0) < 1e-6 &&
                  std::fabs(vp.view_to_khz - 1710.0) < 1e-6,
              "ScanViewport initializes to full band range at 1.0x");

        // Zoom in 2x around center (1115 kHz).
        vp.zoomBy(0.5, 0.5);
        check(std::fabs(vp.zoomRatio() - 2.0) < 1e-3 &&
                  std::fabs((vp.view_from_khz + vp.view_to_khz) * 0.5 - 1115.0) < 1e-3,
              "ScanViewport zooms symmetrically around anchor");

        // Extreme zoom clamps to min_span_khz without inverting or collapsing.
        for (int i = 0; i < 40; ++i) {
            vp.zoomBy(0.5, 0.25);
        }
        check(vp.viewSpanKhz() >= vp.min_span_khz - 1e-6 &&
                  vp.view_from_khz >= 520.0 - 1e-6 && vp.view_to_khz <= 1710.0 + 1e-6,
              "ScanViewport enforces min_span_khz and full-range boundaries");

        // Pan right past end clamps cleanly to full_to_khz, pan left past start clamps to full_from_khz.
        vp.reset();
        vp.zoomBy(0.5, 0.5);
        vp.panByNormalizedDelta(10.0);
        check(std::fabs(vp.view_to_khz - 1710.0) < 1e-6, "ScanViewport pan right clamps at upper bound");
        vp.panByNormalizedDelta(-10.0);
        check(std::fabs(vp.view_from_khz - 520.0) < 1e-6, "ScanViewport pan left clamps at lower bound");

        vp.reset();
        check(std::fabs(vp.zoomRatio() - 1.0) < 1e-6, "ScanViewport reset restores 1.0x full range");
    }

    // 4. 9 kHz MW step snapping & Single-Scan Max Hold merge / cross-band reset fix.
    {
        check(engine::snapScanFrequencyKhz(520.0, 9, 520, 1710) == 522,
              "9 kHz snap clamps 520 -> 522 kHz");
        check(engine::snapScanFrequencyKhz(638.0, 9, 520, 1710) == 639,
              "9 kHz snap aligns 638 -> 639 kHz");
        check(engine::snapScanFrequencyKhz(1214.0, 9, 520, 1710) == 1215,
              "9 kHz snap aligns 1214 -> 1215 kHz");
        check(engine::snapScanFrequencyKhz(1709.0, 9, 520, 1710) == 1710,
              "9 kHz snap aligns 1709 -> 1710 kHz");
        check(engine::snapScanFrequencyKhz(std::numeric_limits<double>::quiet_NaN(), 9, 520, 1710) == 520 &&
                  engine::snapScanFrequencyKhz(std::numeric_limits<double>::infinity(), 9, 520, 1710) == 520 &&
                  engine::snapScanFrequencyKhz(-std::numeric_limits<double>::infinity(), 9, 520, 1710) == 520,
              "snapScanFrequencyKhz guards NaN/Inf inputs and falls back to from_khz");

        auto transport = std::make_unique<LoopbackTransport>();
        LoopbackTransport* raw = transport.get();
        engine::RadioController ctrl(std::move(transport));
        check(ctrl.connect("loop", 115200), "Connects loopback transport for scan max-hold test");
        raw->queueRx("OK");
        raw->queueRx("@BAND,MW,531000");
        std::this_thread::sleep_for(std::chrono::milliseconds(40));

        // Single scan #1 with Max Hold ON (MW 520..1710 step 9).
        ctrl.setScanMaxHold(true);
        check(ctrl.startScan(520, 1710, 9, 0, false), "Starts single scan #1 with Max Hold");
        raw->queueRx("U531=30.0,639=55.0,720=40.0");
        raw->queueRx("U"); // Scan end
        std::this_thread::sleep_for(std::chrono::milliseconds(50));

        // Single scan #2 on SAME band/range/step: must merge max(old, new) and stay sorted.
        check(ctrl.startScan(520, 1710, 9, 0, false), "Starts single scan #2 with Max Hold");
        raw->queueRx("U720=62.5,531=20.0,639=48.0,999=44.0");
        raw->queueRx("U");
        std::this_thread::sleep_for(std::chrono::milliseconds(50));

        auto st1 = ctrl.snapshot();
        check(st1.scan_points.size() == 4, "Single-scan Max Hold merges 4 unique MW frequencies");
        check(st1.scan_points[0].freq_khz == 531 && std::fabs(st1.scan_points[0].level - 30.0) < 0.01,
              "Max Hold keeps higher 30.0 dBf at 531 kHz");
        check(st1.scan_points[1].freq_khz == 639 && std::fabs(st1.scan_points[1].level - 55.0) < 0.01,
              "Max Hold keeps higher 55.0 dBf at 639 kHz");
        check(st1.scan_points[2].freq_khz == 720 && std::fabs(st1.scan_points[2].level - 62.5) < 0.01,
              "Max Hold updates to higher 62.5 dBf at 720 kHz");
        check(st1.scan_points[3].freq_khz == 999 && std::fabs(st1.scan_points[3].level - 44.0) < 0.01,
              "Max Hold keeps points sorted ascending (999 kHz at index 3)");
        check(st1.has_scan_peak && st1.scan_peak.freq_khz == 720 &&
                  std::fabs(st1.scan_peak.level - 62.5) < 0.01,
              "Max Hold updates scan_peak to merged maximum");

        // Changing scan range/step MUST clear stale Max Hold points (no cross-range pollution).
        check(ctrl.startScan(87500, 108000, 100, 0, false),
              "Starts scan on different range with Max Hold still ON");
        auto st2 = ctrl.snapshot();
        check(st2.scan_points.empty() && !st2.has_scan_peak,
              "Changing scan range resets Max Hold points automatically");
        raw->queueRx("U90000=45.0");
        raw->queueRx("U");
        std::this_thread::sleep_for(std::chrono::milliseconds(40));

        // Band change (@BAND) clears stale scan points when idle.
        raw->queueRx("@BAND,SW,7074000");
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        auto st3 = ctrl.snapshot();
        check(st3.scan_points.empty(), "Band switch clears stale scan points from prior band");

        // Explicit clearScanData() clears scan points and peak.
        check(ctrl.startScan(7000, 7300, 5, 0, false), "Starts SW scan");
        raw->queueRx("U7074=50.0");
        raw->queueRx("U");
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
        ctrl.clearScanData();
        auto st4 = ctrl.snapshot();
        check(st4.scan_points.empty() && !st4.has_scan_peak,
              "clearScanData clears points and scan peak");

        ctrl.disconnect();
    }
}

void testWindowsSerialPortSortingAndAudioEnum()
{
    const std::vector<io::WindowsSerialPortEntry> entries = {
        {"\\Device\\BthModem0", "COM3"},
        {"\\Device\\BthModem1", "COM4"},
        {"\\Device\\BthModem2", "COM12"},
        {"\\Device\\BthModem3", "COM8"},
        {"\\Device\\Serial0", "COM1"},
        {"\\Device\\USBSER000", "COM13"},
        {"\\Device\\VCP0", "COM2"},
        {"\\Device\\USBSER001", "COM105"},
        {"\\Device\\BthModem4", "com3"},  // duplicate (case-insensitive)
        {"\\Device\\USBSER002", std::string("  COM13\0\0", 9)},
        {"\\Device\\Invalid0", "   "},
    };

    const auto sorted = io::sortWindowsSerialPorts(entries);
    const std::vector<std::string> expected = {
        "COM2", "COM13", "COM105", "COM1", "COM3", "COM4", "COM8", "COM12",
    };
    check(sorted == expected,
          "Windows serial port sorting prioritizes USB over Bluetooth with natural numeric order",
          sorted.empty() ? "empty" : sorted.front());

    std::vector<audio::AudioDeviceInfo> inputs;
    std::vector<audio::AudioDeviceInfo> outputs;
    audio::AudioEngine::listDevices(&inputs, &outputs);
    check(!inputs.empty() && !outputs.empty(),
          "AudioEngine::listDevices returns capture and playback lists in one context init");
}

void testWinDualBoardQaRegressions()
{
    // Bug 4 (P2-F): bandwidth formatting and exact option matching.
    check(protocol::formatBandwidthLabel(0) == "Auto" &&
              protocol::formatBandwidthLabel(500) == "500 Hz" &&
              protocol::formatBandwidthLabel(1800) == "1.8 kHz" &&
              protocol::formatBandwidthLabel(2000) == "2 kHz" &&
              protocol::formatBandwidthLabel(2400) == "2.4 kHz" &&
              protocol::formatBandwidthLabel(3500) == "3.5 kHz" &&
              protocol::formatBandwidthLabel(2350) == "2.35 kHz" &&
              protocol::formatBandwidthLabel(72000) == "72 kHz",
          "formatBandwidthLabel preserves fractional kHz without rounding 2400 to 2 kHz");
    const auto am_opts = protocol::bandwidthOptionsForDemod(protocol::Demod::AM);
    const auto sam_opts = protocol::bandwidthOptionsForDemod(protocol::Demod::SAM);
    check(protocol::findBandwidthOptionIndex(am_opts, 2400) >= 0 &&
              protocol::findBandwidthOptionIndex(sam_opts, 2000) == -1 &&
              protocol::findBandwidthOptionIndex(sam_opts, 4000) >= 0,
          "findBandwidthOptionIndex returns -1 instead of falling back to Default 4 kHz");

    // Bug 3 (P2-6): band default step mapping.
    check(engine::defaultStepHzForBand(protocol::Band::LW) == 9000U &&
              engine::defaultStepHzForBand(protocol::Band::MW) == 9000U &&
              engine::defaultStepHzForBand(protocol::Band::SW) == 5000U &&
              engine::defaultStepHzForBand(protocol::Band::AIR) == 8330U &&
              engine::defaultStepHzForBand(protocol::Band::FM) == 100000U &&
              engine::defaultStepHzForBand(protocol::Band::OIRT) == 100000U,
          "defaultStepHzForBand returns expected per-band step");

    // Bug 5 (P2-8): dynamic raw signal label.
    check(engine::formatRawSignalLabel(protocol::RawMode::IQ, protocol::SignalFormat::RealIf,
                                         17000, 12, "if") == "IF 17 kHz" &&
              engine::formatRawSignalLabel(protocol::RawMode::IQ, protocol::SignalFormat::RealIf,
                                           0, 12, "if") == "IF 12 kHz" &&
              engine::formatRawSignalLabel(protocol::RawMode::IQ, protocol::SignalFormat::ComplexIq,
                                           40000, 0, "zero_if") == "IQ 40 kHz" &&
              engine::formatRawSignalLabel(protocol::RawMode::DISC, protocol::SignalFormat::RealDisc,
                                           28000, 0, "off") == "Disc 28 kHz" &&
              engine::formatRawSignalLabel(protocol::RawMode::Off, protocol::SignalFormat::Unknown,
                                           0, 0, "off") == "Disc / IF",
          "formatRawSignalLabel reflects live sig mode and bandwidth instead of hardcoded 12 kHz");

    // Bug 7 (P2-I): deterministic local audio input classification.
    check(engine::classifyLocalInputDataPlane("Network Audio", protocol::TriState::Unknown) ==
                  engine::DataPlane::None &&
              engine::classifyLocalInputDataPlane("USB Microphone", protocol::TriState::False) ==
                  engine::DataPlane::LocalSoundCard &&
              engine::classifyLocalInputDataPlane("USB Microphone", protocol::TriState::Unknown) ==
                  engine::DataPlane::LocalSoundCard &&
              engine::classifyLocalInputDataPlane("TEF6686 USB Audio", protocol::TriState::Unknown) ==
                  engine::DataPlane::UsbUac &&
              engine::classifyLocalInputDataPlane("USB Audio Device", protocol::TriState::True) ==
                  engine::DataPlane::UsbUac &&
              engine::classifyLocalInputDataPlane("Realtek Line-In", protocol::TriState::True) ==
                  engine::DataPlane::LocalSoundCard,
          "classifyLocalInputDataPlane prevents false USB UAC badges on control-only boards");

    // Bug 1 (P1-C), Bug 2 (P2-7), Bug 3 (P2-6), Bug 4 (P2-F), Bug 6 (P2-G), Bug 8 (P3-L):
    // Full controller switch from COM12-like session to COM13-like session.
    engine::RadioController controller;
    // Bug 8: disconnected IQ request returns false instead of silently succeeding.
    check(!controller.enterSigIf(12) && !controller.enterSigIq("zero_if", 40),
          "enterSigIf/enterSigIq return false when disconnected");

    auto com12 = std::make_shared<LoopbackTransport>();
    controller.setSharedTransport(com12);
    check(controller.connect("COM12", 115200), "connect COM12 mock");
    com12->queueRx("OK");
    com12->queueRx("@CAP,proto=1,fw=b903c00,board=esp32s3");
    com12->queueRx("@CAP,rx,bands=FM|LW|MW|SW|AIR,demod=wfm|nfm|am|sam|usb|lsb|cw");
    com12->queueRx("@CAP,sig,i2s=0,paths=af|if,sig_bw=12");
    com12->queueRx("@CAP,END");
    com12->queueRx("@INFO,band=SW,mode=nfm,freq=7050000,bw=2000,sig=off");
    com12->queueRx("U7000=30,7050=65,7100=25");
    check(waitUntil([&]() {
              auto s = controller.snapshot();
              return s.has_info && s.cap_cw && s.has_scan_peak && s.freq_khz == 7050U;
          }),
          "COM12 session populates SW/NFM/7050/BW2k/CW/scan peak");
    auto s12 = controller.snapshot();
    check(s12.cap_cw && s12.cap_has_i2s == protocol::TriState::False &&
              s12.scan_points.size() == 3 && s12.bw_khz == 2,
          "COM12 snapshot tracks cap_cw, i2s=0, scan points, and bw_khz");

    // Bug 4: @BW,2400 survives rounded S-frame bw_khz=2, then clears on @MODE change.
    com12->queueRx("@BW,2400");
    com12->queueRx("Ss45,0,0,2");
    check(waitUntil([&]() {
              auto s = controller.snapshot();
              return s.has_level && s.bw_khz == 2 && s.bandwidth_hz == 2400;
          }),
          "@BW,2400 preserved over rounded S-frame 2 kHz");
    com12->queueRx("@MODE,usb");
    com12->queueRx("Ss45,0,0,4");
    check(waitUntil([&]() {
              auto s = controller.snapshot();
              return s.demod == protocol::Demod::USB && s.bandwidth_hz == 4000;
          }),
          "@MODE,usb clears stale 2400 Hz and adopts S-frame 4 kHz");

    // Bug 3: AIR 8.33k resets when switching back to FM.
    com12->queueRx("@BAND,AIR,121500000");
    com12->queueRx("@OPT,step,8330");
    check(waitUntil([&]() {
              auto s = controller.snapshot();
              return s.band == protocol::Band::AIR && s.step_hz == 8330U;
          }),
          "AIR band applies 8330 Hz step");
    (void)com12->takeTx();
    check(controller.setExtBand(protocol::Band::FM), "send @BAND,FM from AIR");
    const std::string band_tx = com12->takeTx();
    check(band_tx.find("@BAND,FM\n") != std::string::npos &&
              band_tx.find("@OPT,step,0\n") != std::string::npos,
          "leaving AIR emits @OPT,step,0 after @BAND,FM", band_tx);
    com12->queueRx("@BAND,FM,87500000");
    check(waitUntil([&]() {
              auto s = controller.snapshot();
              return s.band == protocol::Band::FM && s.step_hz == 0U && s.step_khz == 100U;
          }),
          "@BAND,FM clears AIR 8330 Hz step back to 100 kHz default");

    // Bug 2: disconnect clears scan curve and peak.
    controller.disconnect();
    auto s_disc = controller.snapshot();
    check(s_disc.scan_points.empty() && !s_disc.has_scan_peak,
          "disconnect clears stale band scan points and peak");

    // Bug 1 + Bug 6 (missing cw in @CAP): switch to COM13 without cw, verify zero COM12 carryover.
    auto com13 = std::make_shared<LoopbackTransport>();
    controller.setSharedTransport(com13);
    check(controller.connect("COM13", 115200), "connect COM13 mock");
    com13->queueRx("OK");
    com13->queueRx("@CAP,proto=1,fw=auto-full,board=stm32f072");
    com13->queueRx("@CAP,rx,bands=FM|LW|MW|SW,demod=wfm|nfm|am|sam|usb|lsb");
    com13->queueRx("@CAP,sig,paths=af|if,sig_bw=17");
    com13->queueRx("@CAP,END");
    com13->queueRx("@INFO,band=FM,mode=wfm,freq=87500000,bw=72000,sig=off");
    check(waitUntil([&]() {
              auto s = controller.snapshot();
              return s.has_info && s.band == protocol::Band::FM &&
                     s.demod == protocol::Demod::WFM && s.freq_hz == 87500000U &&
                     s.bandwidth_hz == 72000 && s.bw_khz == 72;
          }),
          "COM13 @INFO cleanly syncs FM/WFM/87.5MHz/72kHz with no COM12 carryover");
    auto s13 = controller.snapshot();
    check(!s13.cap_cw && s13.scan_points.empty() && !s13.has_scan_peak &&
              s13.raw_mode == protocol::RawMode::Off &&
              s13.cap_has_i2s == protocol::TriState::Unknown,
          "COM13 snapshot has fresh cap_cw=false, empty scan, and reset i2s");

    // Bug 5 + Bug 8: Extended mode emits @SIG,if,17 and formats as IF 17 kHz.
    (void)com13->takeTx();
    check(controller.enterSigIf(17), "enterSigIf(17) succeeds in Extended mode");
    check(com13->takeTx().find("@SIG,if,17\n") != std::string::npos,
          "enterSigIf(17) writes @SIG,if,17");
    controller.disconnect();
}

void testSigTapCompatibilityAndUnifiedIqSource()
{
    using namespace tefdeck;

    // 1. 显式携带 tap=i2s_mem 的 @SIG,iq,mem 行解析
    {
        const auto evs = protocol::parseLine(
            "@SIG,iq,mem,tap=i2s_mem,fmt=complex_iq,fs=48000,center=0,bw=40000,draft=1");
        check(evs.size() == 1 && evs[0].type == protocol::WireEvent::Type::ExtSig &&
                  evs[0].raw_mode == protocol::RawMode::IQ &&
                  evs[0].text2 == "mem" &&
                  evs[0].sig_tap == "i2s_mem" &&
                  evs[0].signal_format == protocol::SignalFormat::ComplexIq &&
                  evs[0].sample_rate_hz == 48000 &&
                  evs[0].center_hz == 0 &&
                  evs[0].bw_hz == 40000 &&
                  evs[0].flag2,
              "parseLine parses explicit tap=i2s_mem on @SIG,iq,mem");
    }

    // 2. 老固件省略 tap= 时，@SIG,iq,mem 自动兜底推断为 i2s_mem
    {
        const auto evs = protocol::parseLine(
            "@SIG,iq,mem,fmt=complex_iq,fs=48000,center=0,bw=40000,draft=1");
        check(evs.size() == 1 && evs[0].type == protocol::WireEvent::Type::ExtSig &&
                  evs[0].raw_mode == protocol::RawMode::IQ &&
                  evs[0].text2 == "mem" &&
                  evs[0].sig_tap == "i2s_mem" &&
                  evs[0].signal_format == protocol::SignalFormat::ComplexIq &&
                  evs[0].sample_rate_hz == 48000 &&
                  evs[0].bw_hz == 40000 &&
                  evs[0].flag2,
              "parseLine infers tap=i2s_mem when older firmware omits tap= on @SIG,iq,mem");
    }

    // 3. 显式自定义 tap= 原样保留；非 mem 的 @SIG,if 不触发 i2s_mem 兜底
    {
        const auto ev_custom = protocol::parseLine(
            "@SIG,iq,mem,tap=custom_tap,fmt=complex_iq,fs=48000,center=0,bw=40000,draft=1");
        check(ev_custom.size() == 1 && ev_custom[0].sig_tap == "custom_tap",
              "parseLine preserves explicit non-default tap= value");

        const auto ev_if = protocol::parseLine(
            "@SIG,if,12,fmt=real_if,fs=48000,center=12000,bw=12000,draft=0");
        check(ev_if.size() == 1 && ev_if[0].sig_tap.empty(),
              "parseLine leaves sig_tap empty for @SIG,if without tap=");
    }

    // 4. RadioController 状态机：@SIG 显式/缺省 tap、后续 @INFO 保留不丢、@SIG,off/@MODE/@INFO off 正确复位
    {
        engine::RadioController ctrl;
        auto transport = std::make_shared<LoopbackTransport>();
        ctrl.setSharedTransport(transport);
        check(ctrl.connect("COM13", 115200), "sig_tap loopback controller connects");
        transport->queueRx("OK");
        transport->queueRx("@CAP,proto=1,fw=auto-full,board=stm32");
        transport->queueRx("@CAP,sig,paths=af|iq,iq_modes=mem,sig_bw=40");
        transport->queueRx("@CAP,END");
        check(waitUntil([&]() { return ctrl.isExtendedMode(); }),
              "sig_tap loopback controller enters Extended mode");

        // 4a. 显式 tap=i2s_mem + 后续 @INFO 保留 sig_tap
        transport->queueRx(
            "@SIG,iq,mem,tap=i2s_mem,fmt=complex_iq,fs=48000,center=0,bw=40000,draft=1");
        check(waitUntil([&]() {
                  auto s = ctrl.snapshot();
                  return s.iq_mode == "mem" && s.sig_tap == "i2s_mem";
              }),
              "RadioState stores explicit sig_tap=i2s_mem");

        transport->queueRx(
            "@INFO,band=SW,mode=am,freq=15000000,bw=6000,sig=iq,fmt=complex_iq,draft=1");
        check(waitUntil([&]() {
                  auto s = ctrl.snapshot();
                  return s.has_info && s.freq_hz == 15000000U;
              }),
              "RadioState processes @INFO after explicit @SIG,iq,mem");
        {
            const auto s = ctrl.snapshot();
            check(s.sig_tap == "i2s_mem" && s.iq_mode == "mem" &&
                      s.sig_format == protocol::SignalFormat::ComplexIq &&
                      s.sig_bw_hz == 40000 && s.sig_draft && !s.has_snr,
                  "@INFO without tap= preserves sig_tap=i2s_mem and mem IQ metadata");
        }

        // 4a-2. @INFO 可选 snr= 兼容解析（老固件省略时保持未提供）
        transport->queueRx(
            "@INFO,band=SW,mode=am,freq=7100000,bw=6000,sig=off,fmt=off,draft=0,snr=18.5");
        check(waitUntil([&]() { return ctrl.snapshot().has_snr; }),
              "RadioState parses @INFO optional snr=");
        {
            const auto s = ctrl.snapshot();
            check(s.has_snr && std::abs(s.snr_db - 18.5) < 1e-6 &&
                      s.freq_hz == 7100000U,
                  "RadioState stores snr_db from @INFO");
        }

        // 4b. @SIG,off 正确复位 sig_tap
        transport->queueRx("@SIG,off,fmt=off");
        check(waitUntil([&]() {
                  auto s = ctrl.snapshot();
                  return s.raw_mode == protocol::RawMode::Off && s.sig_tap.empty();
              }),
              "@SIG,off clears sig_tap");

        // 4c. 缺省 tap= 的老固件 @SIG,iq,mem 兜底推断为 i2s_mem，且经 @INFO 后不丢，经 @MODE 复位
        transport->queueRx(
            "@SIG,iq,mem,fmt=complex_iq,fs=48000,center=0,bw=40000,draft=1");
        check(waitUntil([&]() {
                  auto s = ctrl.snapshot();
                  return s.raw_mode == protocol::RawMode::IQ && s.sig_tap == "i2s_mem";
              }),
              "RadioState infers sig_tap=i2s_mem when legacy @SIG,iq,mem omits tap=");

        transport->queueRx(
            "@INFO,band=SW,mode=am,freq=9655000,bw=6000,sig=iq,fmt=complex_iq,draft=1");
        check(waitUntil([&]() { return ctrl.snapshot().freq_hz == 9655000U; }),
              "RadioState receives follow-up @INFO after legacy @SIG,iq,mem");
        check(ctrl.snapshot().sig_tap == "i2s_mem",
              "Follow-up @INFO keeps inferred sig_tap=i2s_mem intact");

        transport->queueRx("@MODE,am");
        check(waitUntil([&]() {
                  auto s = ctrl.snapshot();
                  return s.raw_mode == protocol::RawMode::Off && s.sig_tap.empty();
              }),
              "@MODE,am clears sig_tap when leaving IQ mode");

        // 4d. 经 @INFO,sig=off 也能正确复位 sig_tap
        transport->queueRx(
            "@SIG,iq,mem,tap=i2s_mem,fmt=complex_iq,fs=48000,center=0,bw=40000,draft=1");
        check(waitUntil([&]() { return ctrl.snapshot().sig_tap == "i2s_mem"; }),
              "Re-enters @SIG,iq,mem with sig_tap=i2s_mem");
        transport->queueRx("@INFO,band=FM,mode=wfm,freq=87500000,bw=72000,sig=off,fmt=off,draft=0");
        check(waitUntil([&]() {
                  auto s = ctrl.snapshot();
                  return s.raw_mode == protocol::RawMode::Off && s.sig_tap.empty();
              }),
              "@INFO with sig=off clears sig_tap");

        ctrl.disconnect();
    }

    // 5. 统一 IQ 源切换与核心 helper 判定逻辑
    {
        using engine::IqSourceKind;
        using engine::SignalMode;
        check(std::string(engine::iqSourceKindKey(IqSourceKind::None)) == "none" &&
                  std::string(engine::iqSourceKindKey(IqSourceKind::UsbUacMem)) == "usb_uac_mem" &&
                  std::string(engine::iqSourceKindKey(IqSourceKind::XdrDspRing)) == "xdr_dsp_ring",
              "iqSourceKindKey returns stable keys");

        check(engine::resolveActiveIqSource(SignalMode::Audio, false) == IqSourceKind::None &&
                  engine::resolveActiveIqSource(SignalMode::DiscIf, false) == IqSourceKind::None &&
                  engine::resolveActiveIqSource(SignalMode::Iq40k, false) ==
                      IqSourceKind::UsbUacMem &&
                  engine::resolveActiveIqSource(SignalMode::Audio, true) ==
                      IqSourceKind::XdrDspRing &&
                  engine::resolveActiveIqSource(SignalMode::Iq40k, true) ==
                      IqSourceKind::XdrDspRing,
              "resolveActiveIqSource distinguishes None / UsbUacMem / XdrDspRing");

        check(engine::resolveEffectiveSigTap(protocol::RawMode::IQ,
                                             protocol::SignalFormat::ComplexIq, "mem", "") ==
                      "i2s_mem" &&
                  engine::resolveEffectiveSigTap(protocol::RawMode::IQ,
                                                 protocol::SignalFormat::ComplexIq, "mem",
                                                 "i2s_mem") == "i2s_mem" &&
                  engine::resolveEffectiveSigTap(protocol::RawMode::IQ,
                                                 protocol::SignalFormat::ComplexIq, "zero_if",
                                                 "custom") == "custom" &&
                  engine::resolveEffectiveSigTap(protocol::RawMode::Off,
                                                 protocol::SignalFormat::RealAf, "off", "")
                      .empty(),
              "resolveEffectiveSigTap returns explicit tap or i2s_mem fallback for mem IQ");

        check(engine::isDspMemoryIqFormat(protocol::SignalFormat::ComplexIq, "iq", "i2s_mem") &&
                  engine::isDspMemoryIqFormat(protocol::SignalFormat::ComplexIq, "mem", "") &&
                  !engine::isDspMemoryIqFormat(protocol::SignalFormat::RealIf, "mem", "i2s_mem"),
              "isDspMemoryIqFormat recognizes both iq_mode=mem and sig_tap=i2s_mem");

        engine::RadioState st;
        check(!engine::canRequestDspMemoryIq(st),
              "canRequestDspMemoryIq returns false when disconnected");
        st.connected = true;
        st.session_ready = true;
        st.protocol_mode = protocol::ProtocolMode::Extended;
        st.cap_iq_complex_supported = true;
        st.cap_iq_modes_list = {"zero_if"};
        check(!engine::canRequestDspMemoryIq(st),
              "canRequestDspMemoryIq returns false when iq_modes lacks mem");
        st.cap_iq_modes_list = {"mem"};
        check(engine::canRequestDspMemoryIq(st),
              "canRequestDspMemoryIq returns true for Extended owner advertising mem");
        st.auth_role = engine::AuthRole::Guest;
        check(!engine::canRequestDspMemoryIq(st),
              "canRequestDspMemoryIq blocks Guest read-only sessions");
    }
}

} // namespace

int main()
{
    testProtocolEncoding();
    testProtocolParsing();
    testDspRingIqProtocolAndReassembly();
    testDspRingIqSpectrum();
    testDspRingIqWebParity();
    testSha1AndXdrTcpProtocol();
    testUtf8Sanitization();
    testUpdateChecker();
    testRadioMap();
    testDecodeLogExporterAndAlerts();
    testMp3RecordingAndTranscode();
    testWefaxSlantAndScheduler();
    testWsAudioProtocol();
    testNetAudioReceiverAndProfiles();
    testServerProfileStore();
#ifndef _WIN32
    testXdrTcpMockServerScenarios();
#endif
    testRdsDecoder();
    testSignalUnitsAndAdvancedRds();
    testDualPlaneSignalRoutingAndPresets();
    testSpectrumAutoRoutingMatrix();
    testExtendedXdrProtocolUpgrades();
    testOscilloscopeAutoScaleAndScanZoom();
    testSpectrum();
    testComplexIqEngine();
    testDspMemoryIqUacPipeline();
    testSigTapCompatibilityAndUnifiedIqSource();
    testCwDecoder();
    testRttyDecoder();
    testPsk31Decoder();
    testNavtexDecoder();
    testAprsDecoder();
    testSstvDecoder();
    testWefaxDecoder();
    testWsprDecoder();
    testFt8Decoder();
    testDrmStereoFrontEnd();
    testDrmFacDecode();
    testDecoderEngineConfig();
    testModeContext();
    testCallsignLookup();
    testFavoritesStore();
    testOperatingModePresets();
    testWavRecorder();
    testRecorderGate();
    testAudioPipelineIsolation();
    testAudioPrefs();
    testRdsHistory();
    testScanInteractions();
    testControllerLoopback();
    testMalformedInputHardening();
    testReconnectStress();
    testWindowsSerialPortSortingAndAudioEnum();
    testWinDualBoardQaRegressions();

    std::cout << "tefdeck tests: " << (g_checks - g_failures) << "/" << g_checks
              << " passed\n";
    if (g_failures > 0) {
        std::cerr << g_failures << " test(s) failed\n";
        return 1;
    }
    return 0;
}
