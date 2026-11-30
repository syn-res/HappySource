#include "audio.h"

#include <windows.h>
#include <xaudio2.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <stdexcept>

namespace hw {
namespace {

struct Reader {
    const Bytes& d;
    size_t o = 0;
    void Need(size_t n) const {
        if (o + n > d.size()) throw std::runtime_error("audio: read past end at " + std::to_string(o));
    }
    uint8_t U8() { Need(1); return d[o++]; }
    uint16_t U16() { Need(2); uint16_t v; std::memcpy(&v, &d[o], 2); o += 2; return v; }
    int16_t I16() { return int16_t(U16()); }
    uint32_t U32() { Need(4); uint32_t v; std::memcpy(&v, &d[o], 4); o += 4; return v; }
    void Skip(size_t n) { Need(n); o += n; }
};

std::string FixedString(const Bytes& d, size_t o, size_t n) {
    if (o + n > d.size()) throw std::runtime_error("audio: name past end");
    const char* p = reinterpret_cast<const char*>(&d[o]);
    return std::string(p, strnlen(p, n));
}

// XACT volume byte -> dB (4-parameter fit used by MonoGame XactHelpers.ParseDecibels; reference-derived).
float VolumeDb(uint8_t v) {
    const double a = -96.0, b = 0.432254984608615, c = 80.1748600297963, d = 67.7385212334047;
    return float((a - d) / (1 + std::pow(v / c, b)) + d);
}

CueSound ParseSound(const Bytes& d, uint32_t offset) {
    CueSound s;
    Reader r{d, offset};
    const uint8_t flags = r.U8();
    r.U16();  // category
    s.volumeDb = VolumeDb(r.U8());
    s.pitch = r.I16() / 1000.0f;
    r.U8();   // priority
    r.U16();  // filter
    uint8_t clips = 0;
    if (flags & 1) clips = r.U8();
    else {
        CueSound::Play p;
        uint16_t track = r.U16();
        p.choices.push_back({r.U8(), track});
        s.plays.push_back(p);
    }
    if (flags & 0x0E) {  // RPC curves: length-prefixed block
        size_t start = r.o;
        r.o = start + r.U16();
    }
    if (flags & 0x10) r.Skip(7);  // DSP (reverb)
    for (uint8_t c = 0; c < clips; ++c) {
        r.U8();  // clip volume
        Reader e{d, r.U32()};
        r.U16();
        r.U16();
        const uint8_t events = e.U8();
        for (uint8_t i = 0; i < events; ++i) {
            const uint32_t info = e.U32();
            e.U16();  // random offset
            const uint32_t id = info & 0x1F;
            const float time = ((info >> 5) & 0xFFFF) * 0.001f;
            CueSound::Play p;
            p.time = time;
            if (id == 1 || id == 4) {  // play wave (4: with pitch/volume/filter variation)
                e.U8();
                e.U8();
                uint16_t track = e.U16();
                p.choices.push_back({e.U8(), track});
                p.loopCount = e.U8();
                e.Skip(4);  // pan angle / arc
                if (id == 4) e.Skip(4 + 2 + 16 + 2);
                s.plays.push_back(p);
            } else if (id == 3 || id == 6) {  // play wave from a track variation list
                e.U8();
                e.U8();
                p.loopCount = e.U8();
                e.Skip(4);
                if (id == 6) e.Skip(4 + 2 + 16 + 2);
                const uint16_t n = e.U16();
                e.U8();
                e.Skip(5);
                for (uint16_t k = 0; k < n; ++k) {
                    uint16_t track = e.U16();
                    p.choices.push_back({e.U8(), track});
                    e.Skip(2);  // weights
                }
                s.plays.push_back(p);
            } else if (id == 8) {  // volume
                e.Skip(2 + 1 + 4 + 9);
                s.unsupported.push_back("volume event");
            } else {
                // Stop (0), pitch (7), marker (9), volume repeat (17)...: layout not established, so the rest of
                // this clip cannot be read. Recorded, not silently ignored.
                s.unsupported.push_back("event " + std::to_string(id));
                break;
            }
        }
    }
    return s;
}

}  // namespace

WaveBank LoadWaveBank(const std::filesystem::path& path) {
    const Bytes d = ReadFile(path);
    Reader r{d};
    if (r.U32() != 0x444E4257) throw std::runtime_error(path.string() + ": not WBND");
    const uint32_t version = r.U32();
    if (version != 46) throw std::runtime_error(path.string() + ": wave bank version " + std::to_string(version));
    r.U32();  // header version
    uint32_t region[5][2];
    for (auto& g : region) g[0] = r.U32(), g[1] = r.U32();
    WaveBank b;
    Reader h{d, region[0][0]};
    h.U32();  // flags
    const uint32_t count = h.U32();
    b.name = FixedString(d, h.o, 64);
    h.Skip(64);
    const uint32_t metaSize = h.U32();
    if (metaSize < 24) throw std::runtime_error(path.string() + ": compact wave banks unsupported");
    for (uint32_t i = 0; i < count; ++i) {
        Reader m{d, region[1][0] + size_t{i} * metaSize};
        WaveEntry e;
        e.samples = m.U32() >> 4;
        const uint32_t f = m.U32();
        e.codec = WaveEntry::Codec(f & 3);
        e.channels = (f >> 2) & 7;
        e.rate = (f >> 5) & 0x3FFFF;
        const uint32_t block = (f >> 23) & 0xFF;
        e.bits = (f >> 31) ? 16 : 8;
        e.blockAlign = e.codec == WaveEntry::Codec::Adpcm ? (block + 22) * e.channels : block;
        e.offset = m.U32();
        e.length = m.U32();
        e.loopStart = m.U32();
        e.loopLength = m.U32();
        if (size_t{e.offset} + e.length > region[4][1]) throw std::runtime_error(path.string() + ": wave past end");
        b.entries.push_back(e);
    }
    if (size_t{region[4][0]} + region[4][1] > d.size()) throw std::runtime_error(path.string() + ": truncated");
    b.data.assign(d.begin() + region[4][0], d.begin() + region[4][0] + region[4][1]);
    return b;
}

SoundBank LoadSoundBank(const std::filesystem::path& path) {
    const Bytes d = ReadFile(path);
    Reader r{d};
    if (r.U32() != 0x4B424453) throw std::runtime_error(path.string() + ": not SDBK");
    r.U16();  // tool version
    const uint16_t format = r.U16();
    if (format != 43) throw std::runtime_error(path.string() + ": sound bank format " + std::to_string(format));
    r.U16();
    r.U32();
    r.U32();
    r.U8();
    const uint16_t simple = r.U16(), complex = r.U16();
    r.U16();
    r.U16();
    const uint8_t banks = r.U8();
    r.U16();
    const uint16_t namesLen = r.U16();
    r.U16();
    const uint32_t simpleOff = r.U32(), complexOff = r.U32(), namesOff = r.U32();
    r.U32();
    r.U32();
    r.U32();
    const uint32_t banksOff = r.U32();
    SoundBank sb;
    sb.name = path.stem().string();
    for (uint8_t i = 0; i < banks; ++i) sb.waveBanks.push_back(FixedString(d, banksOff + 64u * i, 64));
    std::vector<std::string> names;
    for (size_t o = namesOff, end = size_t{namesOff} + namesLen; o < end;) {
        names.push_back(FixedString(d, o, end - o));
        o += names.back().size() + 1;
    }
    if (names.size() < size_t{simple} + complex) throw std::runtime_error(path.string() + ": cue names missing");
    Reader c{d, simpleOff};
    for (uint16_t i = 0; i < simple; ++i) {
        c.U8();
        sb.cues[names[i]] = {ParseSound(d, c.U32())};
    }
    c.o = complexOff;
    for (uint16_t i = 0; i < complex; ++i) {
        const std::string& name = names[size_t{simple} + i];
        const uint8_t flags = c.U8();
        std::vector<CueSound> variations;
        if ((flags >> 2) & 1) {
            variations.push_back(ParseSound(d, c.U32()));
            c.U32();
        } else {
            Reader v{d, c.U32()};
            c.U32();  // transition table
            const uint16_t n = v.U16();
            const uint16_t vflags = v.U16();
            v.Skip(4);
            const int kind = (vflags >> 3) & 7;
            for (uint16_t k = 0; k < n; ++k) {
                CueSound s;
                if (kind == 0 || kind == 4) {  // wave / compact wave
                    CueSound::Play p;
                    uint16_t track = v.U16();
                    p.choices.push_back({v.U8(), track});
                    if (kind == 0) v.Skip(2);
                    s.plays.push_back(p);
                } else if (kind == 1) {
                    s = ParseSound(d, v.U32());
                    v.Skip(2);
                } else if (kind == 3) {
                    s = ParseSound(d, v.U32());
                    v.Skip(12);
                } else {
                    s.unsupported.push_back("variation table " + std::to_string(kind));
                }
                variations.push_back(s);
            }
        }
        c.Skip(6);  // instance limit, fade in/out, instance flags
        sb.cues[name] = std::move(variations);
    }
    return sb;
}

std::vector<int16_t> DecodeAdpcm(const uint8_t* src, size_t size, uint32_t ch, uint32_t blockAlign, uint32_t maxSamples) {
    static const int kCoef[7][2] = {{256, 0}, {512, -256}, {0, 0}, {192, 64}, {240, 0}, {460, -208}, {392, -232}};
    static const int kAdapt[16] = {230, 230, 230, 230, 307, 409, 512, 614, 768, 614, 512, 409, 307, 230, 230, 230};
    if (ch == 0 || ch > 2 || blockAlign < 7 * ch) throw std::runtime_error("adpcm: bad format");
    const uint32_t perBlock = (blockAlign - 7 * ch) * 2 / ch + 2;
    std::vector<int16_t> out;
    out.reserve(size_t{maxSamples} * ch);
    for (size_t b = 0; b + blockAlign <= size && out.size() < size_t{maxSamples} * ch; b += blockAlign) {
        const uint8_t* p = src + b;
        int pred[2], delta[2], s1[2], s2[2];
        for (uint32_t c = 0; c < ch; ++c) pred[c] = std::min<int>(p[c], 6);
        p += ch;
        auto i16 = [&](const uint8_t* q) { return int(int16_t(q[0] | (q[1] << 8))); };
        for (uint32_t c = 0; c < ch; ++c) delta[c] = i16(p + 2 * c);
        p += 2 * ch;
        for (uint32_t c = 0; c < ch; ++c) s1[c] = i16(p + 2 * c);
        p += 2 * ch;
        for (uint32_t c = 0; c < ch; ++c) s2[c] = i16(p + 2 * c);
        p += 2 * ch;
        for (uint32_t c = 0; c < ch; ++c) out.push_back(int16_t(s2[c]));
        for (uint32_t c = 0; c < ch; ++c) out.push_back(int16_t(s1[c]));
        uint32_t c = 0;
        const size_t nibbles = size_t{perBlock - 2} * ch;
        for (size_t n = 0; n < nibbles; ++n) {
            const int byte = p[n / 2];
            const int nib = (n & 1) ? (byte & 0xF) : (byte >> 4);
            const int signedNib = nib >= 8 ? nib - 16 : nib;
            int predicted = (s1[c] * kCoef[pred[c]][0] + s2[c] * kCoef[pred[c]][1]) / 256 + signedNib * delta[c];
            predicted = std::clamp(predicted, -32768, 32767);
            s2[c] = s1[c];
            s1[c] = predicted;
            out.push_back(int16_t(predicted));
            delta[c] = std::max(16, delta[c] * kAdapt[nib] / 256);
            c = (c + 1) % ch;
        }
    }
    out.resize(std::min(out.size(), size_t{maxSamples} * ch));
    return out;
}

std::vector<int16_t> WavePcm(const WaveBank& bank, const WaveEntry& e) {
    const uint8_t* src = bank.Wave(e);
    if (e.codec == WaveEntry::Codec::Adpcm) return DecodeAdpcm(src, e.length, e.channels, e.blockAlign, e.samples);
    if (e.codec != WaveEntry::Codec::Pcm) throw std::runtime_error("audio: XMA/xWMA waves are not supported");
    std::vector<int16_t> out;
    if (e.bits == 16) {
        out.resize(e.length / 2);
        std::memcpy(out.data(), src, out.size() * 2);
    } else {
        for (uint32_t i = 0; i < e.length; ++i) out.push_back(int16_t((int(src[i]) - 128) << 8));
    }
    return out;
}

void WriteWav(const std::filesystem::path& path, const std::vector<int16_t>& pcm, uint32_t channels, uint32_t rate) {
    FILE* f = _wfopen(path.c_str(), L"wb");
    if (!f) throw std::runtime_error("cannot write " + path.string());
    const uint32_t bytes = uint32_t(pcm.size() * 2), riff = 36 + bytes, fmtSize = 16, byteRate = rate * channels * 2;
    const uint16_t tag = 1, ch = uint16_t(channels), align = uint16_t(channels * 2), bits = 16;
    std::fwrite("RIFF", 1, 4, f);
    std::fwrite(&riff, 4, 1, f);
    std::fwrite("WAVEfmt ", 1, 8, f);
    std::fwrite(&fmtSize, 4, 1, f);
    std::fwrite(&tag, 2, 1, f);
    std::fwrite(&ch, 2, 1, f);
    std::fwrite(&rate, 4, 1, f);
    std::fwrite(&byteRate, 4, 1, f);
    std::fwrite(&align, 2, 1, f);
    std::fwrite(&bits, 2, 1, f);
    std::fwrite("data", 1, 4, f);
    std::fwrite(&bytes, 4, 1, f);
    std::fwrite(pcm.data(), 2, pcm.size(), f);
    std::fclose(f);
}

int ExportWaveCommand(const std::filesystem::path& dataDir, const std::string& spec, const std::filesystem::path& out) {
    const size_t colon = spec.find(':');
    if (colon == std::string::npos) throw std::runtime_error("--export-wave expects BANK:INDEX OUT.wav");
    const WaveBank bank = LoadWaveBank(dataDir / "audio" / (spec.substr(0, colon) + ".xwb"));
    const size_t index = std::stoul(spec.substr(colon + 1));
    if (index >= bank.entries.size()) throw std::runtime_error("wave index out of range");
    const WaveEntry& e = bank.entries[index];
    const std::vector<int16_t> pcm = WavePcm(bank, e);
    WriteWav(out, pcm, e.channels, e.rate);
    double sum = 0;
    for (int16_t s : pcm) sum += double(s) * s;
    const char* codec = e.codec == WaveEntry::Codec::Adpcm ? "adpcm" : e.codec == WaveEntry::Codec::Pcm ? "pcm" : "other";
    std::printf("wave %s#%zu codec=%s channels=%u rate=%u header_samples=%u decoded_samples=%zu loop=%u+%u rms=%.1f\n",
                bank.name.c_str(), index, codec, e.channels, e.rate, e.samples, pcm.size() / std::max(1u, e.channels),
                e.loopStart, e.loopLength, pcm.empty() ? 0.0 : std::sqrt(sum / pcm.size()));
    return 0;
}

// ---- Playback ----

struct Audio::Impl {
    IXAudio2* xa = nullptr;
    IXAudio2MasteringVoice* master = nullptr;
    bool failed = false;
    struct Voice {
        IXAudio2SourceVoice* voice;
        std::vector<int16_t> pcm;
        std::string group;  // sound bank name
        float base = 1;     // cue volume (linear) before the group gain
    };
    std::vector<std::unique_ptr<Voice>> voices;
    struct Pending {
        float time;
        std::string bank;
        int track, loopCount;
        float volumeDb, pitch;
        std::string group;
    };
    std::map<std::string, float> gains;  // sound bank -> linear gain
    std::vector<Pending> pending;
    std::mt19937 rng{12345};

    bool Init() {
        if (xa || failed) return xa != nullptr;
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (FAILED(XAudio2Create(&xa, 0, XAUDIO2_DEFAULT_PROCESSOR)) || FAILED(xa->CreateMasteringVoice(&master))) {
            std::fprintf(stderr, "audio: XAudio2 unavailable; sound disabled\n");
            if (xa) xa->Release();
            xa = nullptr;
            failed = true;
        }
        return xa != nullptr;
    }
    ~Impl() {
        for (auto& v : voices) v->voice->DestroyVoice();
        if (master) master->DestroyVoice();
        if (xa) xa->Release();
    }
    void Reap() {
        std::erase_if(voices, [](const std::unique_ptr<Voice>& v) {
            XAUDIO2_VOICE_STATE st;
            v->voice->GetState(&st, XAUDIO2_VOICE_NOSAMPLESPLAYED);
            if (st.BuffersQueued) return false;
            v->voice->DestroyVoice();
            return true;
        });
    }
};

Audio::Audio(const std::filesystem::path& dataDir) : impl_(std::make_unique<Impl>()) {
    const auto dir = dataDir / "audio";
    for (const char* name : {"BGM", "Se", "Voice"}) {
        const auto p = dir / (std::string(name) + ".xsb");
        if (!std::filesystem::exists(p)) continue;
        soundBanks_.push_back(LoadSoundBank(p));
        for (const auto& wb : soundBanks_.back().waveBanks)
            if (!waveBanks_.count(wb) && std::filesystem::exists(dir / (wb + ".xwb")))
                waveBanks_.emplace(wb, LoadWaveBank(dir / (wb + ".xwb")));
    }
}

Audio::~Audio() = default;

const WaveBank* Audio::FindWaveBank(const std::string& name) const {
    auto it = waveBanks_.find(name);
    return it == waveBanks_.end() ? nullptr : &it->second;
}

bool Audio::PlayCue(const std::string& cue) {
    for (const auto& sb : soundBanks_) {
        auto it = sb.cues.find(cue);
        if (it == sb.cues.end() || it->second.empty()) continue;
        const auto& vars = it->second;
        const CueSound& s = vars[std::uniform_int_distribution<size_t>(0, vars.size() - 1)(impl_->rng)];
        for (const auto& p : s.plays) {
            if (p.choices.empty()) continue;
            const auto& t = p.choices[std::uniform_int_distribution<size_t>(0, p.choices.size() - 1)(impl_->rng)];
            if (t.bank < 0 || size_t(t.bank) >= sb.waveBanks.size()) continue;
            impl_->pending.push_back({p.time, sb.waveBanks[t.bank], t.track, p.loopCount, s.volumeDb, s.pitch, sb.name});
        }
        Update(0);
        return true;
    }
    std::fprintf(stderr, "audio: unknown cue %s\n", cue.c_str());
    return false;
}

void Audio::SetGroupGain(const std::string& bank, float gain) {
    gain = std::clamp(gain, 0.0f, 2.0f);  // options slider 0..20 with 10 = unity (ASSUMED)
    impl_->gains[bank] = gain;
    for (auto& v : impl_->voices)
        if (v->group == bank && v->voice) v->voice->SetVolume(v->base * gain);
}

float Audio::GroupGain(const std::string& bank) const {
    auto it = impl_->gains.find(bank);
    return it != impl_->gains.end() ? it->second : 1.0f;
}

void Audio::StopAll() {
    impl_->pending.clear();
    for (auto& v : impl_->voices) v->voice->DestroyVoice();
    impl_->voices.clear();
}

void Audio::Update(float dt) {
    for (auto& p : impl_->pending) p.time -= dt;
    std::vector<Impl::Pending> due;
    std::erase_if(impl_->pending, [&](const Impl::Pending& p) {
        if (p.time > 0) return false;
        due.push_back(p);
        return true;
    });
    if (due.empty() || !impl_->Init()) return;
    impl_->Reap();
    for (const auto& p : due) {
        const WaveBank* wb = FindWaveBank(p.bank);
        if (!wb || p.track < 0 || size_t(p.track) >= wb->entries.size()) {
            std::fprintf(stderr, "audio: missing wave %s#%d\n", p.bank.c_str(), p.track);
            continue;
        }
        const WaveEntry& e = wb->entries[p.track];
        auto v = std::make_unique<Impl::Voice>();
        v->pcm = WavePcm(*wb, e);
        WAVEFORMATEX fmt{};
        fmt.wFormatTag = WAVE_FORMAT_PCM;
        fmt.nChannels = WORD(e.channels);
        fmt.nSamplesPerSec = e.rate;
        fmt.wBitsPerSample = 16;
        fmt.nBlockAlign = WORD(e.channels * 2);
        fmt.nAvgBytesPerSec = e.rate * fmt.nBlockAlign;
        if (FAILED(impl_->xa->CreateSourceVoice(&v->voice, &fmt))) continue;
        XAUDIO2_BUFFER buf{};
        buf.AudioBytes = UINT32(v->pcm.size() * 2);
        buf.pAudioData = reinterpret_cast<const BYTE*>(v->pcm.data());
        buf.Flags = XAUDIO2_END_OF_STREAM;
        if (p.loopCount > 0) {
            buf.LoopBegin = e.loopLength ? e.loopStart : 0;
            buf.LoopLength = e.loopLength;
            buf.LoopCount = p.loopCount == 255 ? XAUDIO2_LOOP_INFINITE : std::min<UINT32>(p.loopCount, XAUDIO2_MAX_LOOP_COUNT);
        }
        v->group = p.group;
        v->base = std::pow(10.0f, p.volumeDb / 20.0f);
        v->voice->SetVolume(v->base * GroupGain(p.group));
        if (p.pitch != 0) v->voice->SetFrequencyRatio(std::pow(2.0f, p.pitch / 12.0f));
        v->voice->SubmitSourceBuffer(&buf);
        v->voice->Start();
        impl_->voices.push_back(std::move(v));
    }
}

int Audio::Check() const {
    int unresolved = 0;
    for (const auto& sb : soundBanks_) {
        int ok = 0, bad = 0, plays = 0;
        for (const auto& [name, vars] : sb.cues) {
            bool good = !vars.empty();
            for (const auto& s : vars) {
                if (s.plays.empty() || !s.unsupported.empty()) good = false;
                for (const auto& p : s.plays)
                    for (const auto& t : p.choices) {
                        ++plays;
                        const WaveBank* wb = size_t(t.bank) < sb.waveBanks.size() ? FindWaveBank(sb.waveBanks[t.bank]) : nullptr;
                        if (!wb || size_t(t.track) >= wb->entries.size()) good = false;
                    }
            }
            if (good) ++ok;
            else {
                ++bad;
                std::string why;
                for (const auto& s : vars)
                    for (const auto& u : s.unsupported) why += " " + u;
                std::printf("unresolved %s/%s:%s\n", sb.name.c_str(), name.c_str(), why.c_str());
            }
        }
        std::printf("soundbank %s: cues=%zu resolved=%d unresolved=%d wave-refs=%d\n", sb.name.c_str(), sb.cues.size(), ok,
                    bad, plays);
        unresolved += bad;
    }
    for (const auto& [name, wb] : waveBanks_) {
        size_t pcm = 0, adpcm = 0, other = 0;
        for (const auto& e : wb.entries)
            (e.codec == WaveEntry::Codec::Pcm ? pcm : e.codec == WaveEntry::Codec::Adpcm ? adpcm : other)++;
        std::printf("wavebank %s: entries=%zu pcm=%zu adpcm=%zu other=%zu\n", name.c_str(), wb.entries.size(), pcm, adpcm,
                    other);
    }
    return unresolved;
}

}  // namespace hw
