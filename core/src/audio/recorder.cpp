#include "tefconsole/audio/recorder.h"

#include "shine.h"

#include <algorithm>
#include <cmath>
#include <cerrno>
#include <cstring>
#include <fstream>
#include <limits>
#include <vector>

namespace tefconsole::audio {
namespace {

void putU16LE(uint8_t* dst, uint16_t value)
{
    dst[0] = static_cast<uint8_t>(value & 0xFFU);
    dst[1] = static_cast<uint8_t>((value >> 8) & 0xFFU);
}

void putU32LE(uint8_t* dst, uint32_t value)
{
    dst[0] = static_cast<uint8_t>(value & 0xFFU);
    dst[1] = static_cast<uint8_t>((value >> 8) & 0xFFU);
    dst[2] = static_cast<uint8_t>((value >> 16) & 0xFFU);
    dst[3] = static_cast<uint8_t>((value >> 24) & 0xFFU);
}

} // namespace

const char* recordingFormatName(RecordingFormat format)
{
    switch (format) {
    case RecordingFormat::Mp3_128: return "MP3 128k";
    case RecordingFormat::Mp3_192: return "MP3 192k";
    case RecordingFormat::Wav:
    default: return "WAV PCM16";
    }
}

const char* recordingFormatExtension(RecordingFormat format)
{
    return format == RecordingFormat::Wav ? ".wav" : ".mp3";
}

int recordingFormatBitrateKbps(RecordingFormat format)
{
    switch (format) {
    case RecordingFormat::Mp3_128: return 128;
    case RecordingFormat::Mp3_192: return 192;
    case RecordingFormat::Wav:
    default: return 0;
    }
}

WavRecorder::~WavRecorder()
{
    stop();
}

void WavRecorder::writeHeader(uint32_t data_bytes)
{
    uint8_t header[44] = {};
    std::memcpy(header + 0, "RIFF", 4);
    putU32LE(header + 4, 36U + data_bytes);
    std::memcpy(header + 8, "WAVE", 4);
    std::memcpy(header + 12, "fmt ", 4);
    putU32LE(header + 16, 16U);
    putU16LE(header + 20, 1U); // PCM
    putU16LE(header + 22, channels_);
    putU32LE(header + 24, sample_rate_);
    const uint32_t byte_rate = sample_rate_ * channels_ * 2U;
    putU32LE(header + 28, byte_rate);
    putU16LE(header + 32, static_cast<uint16_t>(channels_ * 2U));
    putU16LE(header + 34, 16U);
    std::memcpy(header + 36, "data", 4);
    putU32LE(header + 40, data_bytes);
    if (std::fseek(file_, 0, SEEK_SET) == 0) {
        (void)std::fwrite(header, 1, sizeof(header), file_);
    }
}

bool WavRecorder::flushHeader()
{
    if (file_ == nullptr) {
        return false;
    }
    if (data_bytes_ > 0xFFFFFFFFULL - 36ULL) {
        last_error_ = "recording exceeds WAV 4GB limit";
        return false;
    }
    writeHeader(static_cast<uint32_t>(data_bytes_));
    if (std::fflush(file_) != 0) {
        last_error_ = std::string("fflush failed: ") + std::strerror(errno);
        return false;
    }
    header_finalized_ = true;
    return true;
}

bool WavRecorder::start(const std::string& path, uint32_t sample_rate, uint16_t channels,
                        RecordingFormat format)
{
    stop();
    if (sample_rate < 8000 || sample_rate > 384000 || channels == 0 || channels > 8) {
        last_error_ = "invalid audio format";
        return false;
    }
    if (format != RecordingFormat::Wav) {
        if (channels != 1 && channels != 2) {
            last_error_ = "MP3 recording requires mono or stereo input";
            return false;
        }
        const int kbps = recordingFormatBitrateKbps(format);
        if (shine_check_config(static_cast<int>(sample_rate), kbps) < 0) {
            last_error_ = "unsupported MP3 sample rate or bitrate";
            return false;
        }
    }

    path_ = path;
    format_ = format;
    sample_rate_ = sample_rate;
    channels_ = channels;
    frames_written_ = 0;
    frames_skipped_ = 0;
    data_bytes_ = 0;
    header_finalized_ = false;
    mp3_pcm_buf_.clear();
    mp3_samples_per_pass_ = 0;
    gate_power_ = 0.0;
    gate_time_ms_ = 0.0;
    gate_hold_until_ms_ = 0.0;
    last_level_db_ = -120.0;
    gate_paused_ = false;

    file_ = std::fopen(path.c_str(), "w+b");
    if (file_ == nullptr) {
        last_error_ = std::string("open ") + path + " failed: " + std::strerror(errno);
        return false;
    }

    if (format_ == RecordingFormat::Wav) {
        writeHeader(0);
        if (std::ferror(file_)) {
            last_error_ = "write WAV header failed";
            std::fclose(file_);
            file_ = nullptr;
            return false;
        }
    } else {
        shine_config_t cfg {};
        shine_set_config_mpeg_defaults(&cfg.mpeg);
        cfg.wave.channels = static_cast<int>(channels_);
        cfg.wave.samplerate = static_cast<int>(sample_rate_);
        cfg.mpeg.mode = (channels_ == 1) ? SHINE_MONO : SHINE_JOINT_STEREO;
        cfg.mpeg.bitrate = recordingFormatBitrateKbps(format_);
        cfg.mpeg.quality = SHINE_QUALITY_MAX;
        shine_t enc = shine_initialise(&cfg);
        if (enc == nullptr) {
            last_error_ = "failed to initialize MP3 encoder";
            std::fclose(file_);
            file_ = nullptr;
            return false;
        }
        mp3_handle_ = enc;
        mp3_samples_per_pass_ = shine_samples_per_pass(enc);
        mp3_pcm_buf_.reserve(static_cast<size_t>(mp3_samples_per_pass_) * channels_ * 2U);
    }
    last_error_.clear();
    return true;
}

bool WavRecorder::encodeAndWriteMp3Chunk(const int16_t* interleaved_pcm, size_t frames)
{
    if (mp3_handle_ == nullptr || file_ == nullptr || mp3_samples_per_pass_ <= 0) {
        return false;
    }
    auto enc = static_cast<shine_t>(mp3_handle_);
    const size_t ch = static_cast<size_t>(channels_);
    const size_t pass_samples = static_cast<size_t>(mp3_samples_per_pass_) * ch;
    mp3_pcm_buf_.insert(mp3_pcm_buf_.end(), interleaved_pcm, interleaved_pcm + frames * ch);

    size_t consumed = 0;
    while (mp3_pcm_buf_.size() - consumed >= pass_samples) {
        int written = 0;
        unsigned char* data =
            shine_encode_buffer_interleaved(enc, mp3_pcm_buf_.data() + consumed, &written);
        if (written < 0) {
            last_error_ = "MP3 encoding error";
            mp3_pcm_buf_.clear();
            return false;
        }
        if (written > 0 && data != nullptr) {
            if (std::fwrite(data, 1, static_cast<size_t>(written), file_) !=
                static_cast<size_t>(written)) {
                last_error_ = std::string("write MP3 data failed: ") + std::strerror(errno);
                mp3_pcm_buf_.clear();
                return false;
            }
            data_bytes_ += static_cast<uint64_t>(written);
        }
        consumed += pass_samples;
    }
    if (consumed > 0) {
        mp3_pcm_buf_.erase(mp3_pcm_buf_.begin(),
                           mp3_pcm_buf_.begin() + static_cast<long>(consumed));
    }
    return true;
}

bool WavRecorder::flushMp3()
{
    if (mp3_handle_ == nullptr) {
        return true;
    }
    auto enc = static_cast<shine_t>(mp3_handle_);
    bool ok = true;
    const size_t pass_samples = static_cast<size_t>(mp3_samples_per_pass_) * channels_;
    if (!mp3_pcm_buf_.empty() && pass_samples > 0 && file_ != nullptr) {
        mp3_pcm_buf_.resize(pass_samples, 0);
        int written = 0;
        unsigned char* data =
            shine_encode_buffer_interleaved(enc, mp3_pcm_buf_.data(), &written);
        if (written < 0) {
            last_error_ = "MP3 final frame encoding error";
            ok = false;
        } else if (written > 0 && data != nullptr) {
            if (std::fwrite(data, 1, static_cast<size_t>(written), file_) !=
                static_cast<size_t>(written)) {
                last_error_ = std::string("write final MP3 frame failed: ") + std::strerror(errno);
                ok = false;
            } else {
                data_bytes_ += static_cast<uint64_t>(written);
            }
        }
        mp3_pcm_buf_.clear();
    }
    if (ok && file_ != nullptr) {
        int written = 0;
        unsigned char* data = shine_flush(enc, &written);
        if (written < 0) {
            last_error_ = "MP3 flush encoding error";
            ok = false;
        } else if (written > 0 && data != nullptr) {
            if (std::fwrite(data, 1, static_cast<size_t>(written), file_) !=
                static_cast<size_t>(written)) {
                last_error_ = std::string("write MP3 flush failed: ") + std::strerror(errno);
                ok = false;
            } else {
                data_bytes_ += static_cast<uint64_t>(written);
            }
        }
        if (ok && std::fflush(file_) != 0) {
            last_error_ = std::string("fflush MP3 failed: ") + std::strerror(errno);
            ok = false;
        }
    }
    shine_close(enc);
    mp3_handle_ = nullptr;
    mp3_samples_per_pass_ = 0;
    return ok;
}

void WavRecorder::configureGate(bool enabled, double threshold_db, double hold_ms)
{
    gate_enabled_ = enabled;
    gate_threshold_db_ = std::clamp(threshold_db, -80.0, 0.0);
    gate_hold_ms_ = std::clamp(hold_ms, 0.0, 10000.0);
    gate_power_ = 0.0;
    gate_hold_until_ms_ = 0.0;
    gate_paused_ = false;
}

double WavRecorder::elapsedSeconds() const
{
    if (sample_rate_ == 0) {
        return 0.0;
    }
    return static_cast<double>(frames_written_) / static_cast<double>(sample_rate_);
}

bool WavRecorder::writeFrames(const float* interleaved, size_t frames)
{
    if (file_ == nullptr || interleaved == nullptr) {
        return file_ == nullptr ? false : true;
    }
    if (frames == 0) {
        return true;
    }
    const double block_ms =
        static_cast<double>(frames) * 1000.0 / static_cast<double>(sample_rate_);
    double sum = 0.0;
    const size_t sample_count = frames * static_cast<size_t>(channels_);
    for (size_t i = 0; i < sample_count; ++i) {
        const double v = static_cast<double>(interleaved[i]);
        sum += v * v;
    }
    const double power = sum / static_cast<double>(sample_count);
    if (gate_enabled_) {
        const double alpha = 1.0 - std::exp(-block_ms / 150.0);
        if (gate_power_ <= 0.0) {
            gate_power_ = power;
        } else {
            gate_power_ += (power - gate_power_) * alpha;
        }
        const double db = 10.0 * std::log10(std::max(gate_power_, 1e-18));
        last_level_db_ = db;
        const bool over = db >= gate_threshold_db_;
        if (over) {
            gate_hold_until_ms_ = gate_time_ms_ + block_ms + gate_hold_ms_;
        }
        const bool active = over || gate_time_ms_ < gate_hold_until_ms_;
        gate_time_ms_ += block_ms;
        if (!active) {
            gate_paused_ = true;
            frames_skipped_ += frames;
            return true;
        }
        gate_paused_ = false;
    } else {
        last_level_db_ = 10.0 * std::log10(std::max(power, 1e-18));
        gate_time_ms_ += block_ms;
        gate_paused_ = false;
    }

    std::vector<int16_t> pcm(sample_count);
    for (size_t i = 0; i < pcm.size(); ++i) {
        float v = std::clamp(interleaved[i], -1.0f, 1.0f);
        pcm[i] = static_cast<int16_t>(std::lrintf(v * 32767.0f));
    }
    if (format_ == RecordingFormat::Wav) {
        const size_t bytes = pcm.size() * sizeof(int16_t);
        const size_t written = std::fwrite(pcm.data(), 1, bytes, file_);
        if (written != bytes) {
            last_error_ = std::string("write WAV data failed: ") + std::strerror(errno);
            return false;
        }
        data_bytes_ += bytes;
    } else {
        if (!encodeAndWriteMp3Chunk(pcm.data(), frames)) {
            return false;
        }
    }
    frames_written_ += frames;
    return true;
}

bool WavRecorder::stop()
{
    if (file_ == nullptr) {
        if (mp3_handle_ != nullptr) {
            shine_close(static_cast<shine_t>(mp3_handle_));
            mp3_handle_ = nullptr;
        }
        return true;
    }
    bool ok = (format_ == RecordingFormat::Wav) ? flushHeader() : flushMp3();
    if (std::fclose(file_) != 0 && ok) {
        last_error_ = std::string("close recording failed: ") + std::strerror(errno);
        ok = false;
    }
    file_ = nullptr;
    return ok;
}

bool readWavFile(const std::string& path, WavPcm* out, std::string* error)
{
    auto fail = [error](const std::string& message) {
        if (error != nullptr) {
            *error = message;
        }
        return false;
    };
    if (out == nullptr) {
        return fail("null output");
    }
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) {
        return fail("open failed: " + path);
    }
    const std::streamoff file_size = in.tellg();
    if (file_size < 44) {
        return fail("WAV file too small");
    }
    in.seekg(0, std::ios::beg);
    auto readU16 = [&in](uint16_t* v) {
        uint8_t b[2];
        if (!in.read(reinterpret_cast<char*>(b), 2)) return false;
        *v = static_cast<uint16_t>(b[0] | (static_cast<uint16_t>(b[1]) << 8));
        return true;
    };
    auto readU32 = [&in](uint32_t* v) {
        uint8_t b[4];
        if (!in.read(reinterpret_cast<char*>(b), 4)) return false;
        *v = static_cast<uint32_t>(b[0]) | (static_cast<uint32_t>(b[1]) << 8) |
             (static_cast<uint32_t>(b[2]) << 16) | (static_cast<uint32_t>(b[3]) << 24);
        return true;
    };
    char riff[12];
    if (!in.read(riff, 12) || std::memcmp(riff, "RIFF", 4) != 0 ||
        std::memcmp(riff + 8, "WAVE", 4) != 0) {
        return fail("not a RIFF/WAVE file");
    }
    bool have_fmt = false;
    bool have_data = false;
    uint16_t format = 0;
    uint16_t channels = 0;
    uint32_t sample_rate = 0;
    uint16_t bits = 0;
    std::vector<uint8_t> data;
    while (in) {
        char chunk_id[4];
        uint32_t chunk_size = 0;
        if (!in.read(chunk_id, 4) || !readU32(&chunk_size)) {
            break;
        }
        const std::streampos chunk_start = in.tellg();
        if (std::memcmp(chunk_id, "fmt ", 4) == 0) {
            uint16_t block_align = 0;
            uint32_t byte_rate = 0;
            if (chunk_size < 16 || !readU16(&format) || !readU16(&channels) ||
                !readU32(&sample_rate) || !readU32(&byte_rate) ||
                !readU16(&block_align) || !readU16(&bits)) {
                return fail("invalid fmt chunk");
            }
            if (block_align == 0) {
                return fail("invalid block align");
            }
            have_fmt = true;
        } else if (std::memcmp(chunk_id, "data", 4) == 0) {
            constexpr uint32_t kMaxWavDataBytes = 256U * 1024U * 1024U;
            if (chunk_size > kMaxWavDataBytes ||
                static_cast<std::streamoff>(chunk_size) > file_size - chunk_start) {
                return fail("invalid or oversized WAV data chunk");
            }
            data.resize(chunk_size);
            if (chunk_size > 0 && !in.read(reinterpret_cast<char*>(data.data()), chunk_size)) {
                return fail("truncated data chunk");
            }
            have_data = true;
        }
        const std::streampos next = chunk_start + static_cast<std::streamoff>(chunk_size) +
                                    static_cast<std::streamoff>(chunk_size & 1U);
        in.clear();
        in.seekg(next);
    }
    if (!have_fmt || !have_data) {
        return fail("missing fmt/data chunk");
    }
    if (format != 1 || bits != 16 || channels == 0 || channels > 8 || sample_rate < 8000) {
        return fail("unsupported WAV format (need PCM16)");
    }
    if (data.size() % (static_cast<size_t>(channels) * 2U) != 0) {
        return fail("data chunk not frame aligned");
    }
    const size_t count = data.size() / 2U;
    out->sample_rate = sample_rate;
    out->channels = channels;
    out->samples.resize(count);
    for (size_t i = 0; i < count; ++i) {
        const int16_t v = static_cast<int16_t>(
            static_cast<uint16_t>(data[i * 2]) |
            (static_cast<uint16_t>(data[i * 2 + 1]) << 8));
        out->samples[i] = static_cast<float>(v) / 32768.0f;
    }
    return true;
}

bool transcodeWavToMp3(const std::string& wav_path, const std::string& mp3_path,
                       int bitrate_kbps, std::string* error)
{
    WavPcm wav;
    std::string read_err;
    if (!readWavFile(wav_path, &wav, &read_err)) {
        if (error) *error = read_err;
        return false;
    }
    if (wav.channels != 1 && wav.channels != 2) {
        if (error) *error = "MP3 transcode requires mono or stereo WAV";
        return false;
    }
    const RecordingFormat fmt =
        bitrate_kbps >= 160 ? RecordingFormat::Mp3_192 : RecordingFormat::Mp3_128;
    WavRecorder enc;
    if (!enc.start(mp3_path, wav.sample_rate, wav.channels, fmt)) {
        if (error) *error = enc.lastError();
        return false;
    }
    const size_t total_frames = wav.samples.size() / static_cast<size_t>(wav.channels);
    constexpr size_t kChunkFrames = 2048;
    size_t offset = 0;
    while (offset < total_frames) {
        const size_t chunk = std::min(kChunkFrames, total_frames - offset);
        if (!enc.writeFrames(wav.samples.data() + offset * wav.channels, chunk)) {
            if (error) *error = enc.lastError();
            (void)enc.stop();
            return false;
        }
        offset += chunk;
    }
    if (!enc.stop()) {
        if (error) *error = enc.lastError();
        return false;
    }
    return true;
}

} // namespace tefconsole::audio
