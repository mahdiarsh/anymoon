#pragma once
#include <windows.h>
#include <mmsystem.h>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace tv {

inline std::vector<uint8_t> base64DecodeSimple(std::string_view in) {
    static constexpr int8_t kDec[256] = {
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63,
        52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-2,-1,-1,
        -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,
        15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
        -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,
        41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1
    };
    std::vector<uint8_t> out;
    out.reserve((in.size() * 3) / 4);
    uint32_t acc = 0;
    int bits = 0;
    for (unsigned char ch : in) {
        int8_t v = kDec[ch];
        if (v == -2) break;
        if (v < 0) continue;
        acc = (acc << 6) | static_cast<uint32_t>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<uint8_t>((acc >> bits) & 0xFFu));
        }
    }
    return out;
}

class MicPlayer {
public:
    MicPlayer() = default;
    ~MicPlayer() { close(); }

    void playBase64Pcm16(std::string_view b64, uint32_t sampleRate = 16000) {
        if (b64.empty() || b64.size() > 131072) return;
        auto pcm = base64DecodeSimple(b64);
        if (pcm.size() < 2) return;
        // Align to 16-bit sample boundary
        if (pcm.size() & 1u) pcm.pop_back();
        playPcm16(pcm.data(), pcm.size(), sampleRate);
    }

    void playPcm16(const uint8_t* pcm, size_t bytes, uint32_t sampleRate = 16000) {
        if (!pcm || bytes < 2 || bytes > 65536) return;
        if (sampleRate < 8000 || sampleRate > 48000) sampleRate = 16000;
        std::lock_guard lock(mu_);
        if (!hwo_ || rate_ != sampleRate) {
            closeLocked();
            WAVEFORMATEX wfx{};
            wfx.wFormatTag = WAVE_FORMAT_PCM;
            wfx.nChannels = 1;
            wfx.nSamplesPerSec = sampleRate;
            wfx.wBitsPerSample = 16;
            wfx.nBlockAlign = 2;
            wfx.nAvgBytesPerSec = sampleRate * 2;
            if (waveOutOpen(&hwo_, WAVE_MAPPER, &wfx, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
                hwo_ = nullptr;
                return;
            }
            rate_ = sampleRate;
        }
        // Reclaim finished buffers and pick a free slot
        Slot* chosen = nullptr;
        for (size_t i = 0; i < kSlotCount; ++i) {
            Slot& s = slots_[(nextIdx_ + i) % kSlotCount];
            if (s.prepared && (s.hdr.dwFlags & WHDR_DONE)) {
                waveOutUnprepareHeader(hwo_, &s.hdr, sizeof(WAVEHDR));
                s.prepared = false;
            }
            if (!s.prepared && !chosen) {
                chosen = &s;
                nextIdx_ = (nextIdx_ + i + 1) % kSlotCount;
            }
        }
        if (!chosen) return; // Queue full (backpressure: drop oldest chunk instead of building latency)
        chosen->data.assign(pcm, pcm + bytes);
        std::memset(&chosen->hdr, 0, sizeof(WAVEHDR));
        chosen->hdr.lpData = reinterpret_cast<LPSTR>(chosen->data.data());
        chosen->hdr.dwBufferLength = static_cast<DWORD>(chosen->data.size());
        if (waveOutPrepareHeader(hwo_, &chosen->hdr, sizeof(WAVEHDR)) != MMSYSERR_NOERROR) {
            return;
        }
        chosen->prepared = true;
        if (waveOutWrite(hwo_, &chosen->hdr, sizeof(WAVEHDR)) != MMSYSERR_NOERROR) {
            waveOutUnprepareHeader(hwo_, &chosen->hdr, sizeof(WAVEHDR));
            chosen->prepared = false;
        }
    }

    void close() {
        std::lock_guard lock(mu_);
        closeLocked();
    }

private:
    static constexpr size_t kSlotCount = 12;
    struct Slot {
        WAVEHDR hdr{};
        std::vector<uint8_t> data;
        bool prepared = false;
    };

    void closeLocked() {
        if (!hwo_) return;
        waveOutReset(hwo_);
        for (auto& s : slots_) {
            if (s.prepared) {
                waveOutUnprepareHeader(hwo_, &s.hdr, sizeof(WAVEHDR));
                s.prepared = false;
            }
            s.data.clear();
        }
        waveOutClose(hwo_);
        hwo_ = nullptr;
        rate_ = 0;
    }

    std::mutex mu_;
    HWAVEOUT hwo_ = nullptr;
    uint32_t rate_ = 0;
    size_t nextIdx_ = 0;
    Slot slots_[kSlotCount]{};
};

inline MicPlayer& sharedMicPlayer() {
    static MicPlayer player;
    return player;
}

} // namespace tv
