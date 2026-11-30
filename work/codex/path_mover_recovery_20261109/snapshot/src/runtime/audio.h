// XACT3 audio from the original Data/audio (plain files): wave banks (.xwb v46), sound banks (.xsb format 43)
// and XAudio2 playback. Layouts: docs/AUDIO_FORMAT.md (reference: MonoGame 3.8.1 Xact readers, reimplemented).
#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "bres.h"

namespace hw {

struct WaveEntry {
    enum class Codec { Pcm, Xma, Adpcm, Wma } codec = Codec::Pcm;
    uint32_t channels = 0, rate = 0, blockAlign = 0, bits = 0;  // blockAlign: bytes (ADPCM: (n + 22) * channels)
    uint32_t samples = 0;           // per channel (flagsAndDuration >> 4)
    uint32_t offset = 0, length = 0;  // within the wave-data region
    uint32_t loopStart = 0, loopLength = 0;  // samples; loopLength 0 = no loop region
};

struct WaveBank {
    std::string name;
    std::vector<WaveEntry> entries;
    Bytes data;  // entry-wave-data region
    const uint8_t* Wave(const WaveEntry& e) const { return data.data() + e.offset; }
};
WaveBank LoadWaveBank(const std::filesystem::path& path);  // throws std::runtime_error

struct CueSound {
    float volumeDb = 0;   // sound volume
    float pitch = 0;      // semitones
    struct Track {
        int bank = 0, track = 0;  // bank: index into SoundBank::waveBanks
    };
    struct Play {
        std::vector<Track> choices;  // one is played (play-wave variations pick among several)
        float time = 0;              // event timestamp (s)
        int loopCount = 0;           // 255 = infinite
    };
    std::vector<Play> plays;  // simple sound: one; complex: one per play-wave event
    std::vector<std::string> unsupported;  // events not interpreted (observable, never silently dropped)
};

struct SoundBank {
    std::string name;
    std::vector<std::string> waveBanks;
    std::map<std::string, std::vector<CueSound>> cues;  // cue -> variations
};
SoundBank LoadSoundBank(const std::filesystem::path& path);  // throws std::runtime_error

// MS-ADPCM -> interleaved 16-bit PCM. Returns samples per channel decoded.
std::vector<int16_t> DecodeAdpcm(const uint8_t* src, size_t size, uint32_t channels, uint32_t blockAlign,
                                 uint32_t maxSamples);
// The wave as 16-bit PCM (PCM passthrough, ADPCM decoded). Throws for XMA/xWMA.
std::vector<int16_t> WavePcm(const WaveBank& bank, const WaveEntry& e);
void WriteWav(const std::filesystem::path& path, const std::vector<int16_t>& pcm, uint32_t channels, uint32_t rate);

// CLI: writes wave BANK:INDEX of Data/audio/BANK.xwb as 16-bit PCM WAV and prints its format. Exit code.
int ExportWaveCommand(const std::filesystem::path& dataDir, const std::string& spec, const std::filesystem::path& out);

// All banks under Data/audio, cue lookup and playback through XAudio2.
class Audio {
public:
    explicit Audio(const std::filesystem::path& dataDir);  // loads banks; playback starts lazily
    ~Audio();
    bool PlayCue(const std::string& cue);  // false (and a log line) if unknown or unplayable
    void StopAll();
    void Update(float dt);                 // delayed play events
    // Volume per sound bank ("BGM", "Se", "Voice": the options' BGM / SE / voice volumes), linear gain 0..2 (1 = unity),
    // applied to new and playing sounds of that bank.
    void SetGroupGain(const std::string& bank, float gain);
    float GroupGain(const std::string& bank) const;
    int Check() const;                     // prints coverage; returns unresolved-cue count

    const std::vector<SoundBank>& SoundBanks() const { return soundBanks_; }
    const WaveBank* FindWaveBank(const std::string& name) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::vector<SoundBank> soundBanks_;
    std::map<std::string, WaveBank> waveBanks_;
};

}  // namespace hw
