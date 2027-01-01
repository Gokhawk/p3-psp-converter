// atracdenc_wav.cpp: the sound reader of atracdenc for make_xmb.py, in place of its libsndfile one: a 16-bit PCM WAV file goes in,
// writing (atracdenc's decoder) is not needed. The interface is atracdenc's src/wav.h, so this file is LGPL 2.1 like it.
#include "wav.h"
#include "utf8_file.h"
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace {
class Wav : public IPCMProviderImpl {
    FILE *f;
    uint32_t channels = 0, rate = 0, frames = 0, at = 0;

public:
    explicit Wav(const std::string &path) : f(NAtracDEnc::FOpenUtf8(path, "rb")) {
        uint8_t h[16];
        if (!f || fread(h, 1, 12, f) != 12 || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4))
            throw std::runtime_error("not a WAV file: " + path);
        while (fread(h, 1, 8, f) == 8) {
            uint32_t size = h[4] | h[5] << 8 | h[6] << 16 | (uint32_t)h[7] << 24;
            if (!memcmp(h, "data", 4) && channels) {
                frames = size / (2 * channels);
                return;
            }
            long next = ftell(f) + size + (size & 1);
            if (!memcmp(h, "fmt ", 4)) {
                if (fread(h, 1, 16, f) != 16 || h[0] != 1 || h[14] != 16)
                    break;
                channels = h[2];
                rate = h[4] | h[5] << 8 | h[6] << 16;
            }
            fseek(f, next, SEEK_SET);
        }
        throw std::runtime_error("not a 16-bit PCM WAV file: " + path);
    }
    ~Wav() override { if (f) fclose(f); }
    size_t GetChannelsNum() const override { return channels; }
    size_t GetSampleRate() const override { return rate; }
    size_t GetTotalSamples() const override { return frames; }
    size_t Read(TPCMBuffer &buf, size_t n) override {
        if (n > frames - at)
            n = frames - at;
        std::vector<uint8_t> b(n * channels * 2);
        n = n ? fread(b.data(), channels * 2, n, f) : 0;
        for (size_t i = 0; i < n * channels; i++)
            buf[0][i] = (int16_t)(b[2 * i] | b[2 * i + 1] << 8) / 32768.f;
        at += n;
        return n;
    }
    size_t Write(const TPCMBuffer &, size_t) override { return 0; }
};
}  // namespace

IPCMProviderImpl *CreatePCMIOReadImpl(const std::string &path) { return new Wav(path); }
IPCMProviderImpl *CreatePCMIOWriteImpl(const std::string &, int, int) { throw std::runtime_error("writing WAV is not built in"); }
