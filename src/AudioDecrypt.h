// AES-128-CTR over an audio file as the CDN serves it: a fixed IV, a 128-bit big-endian counter,
// and decryption from byte 0. Any offset can be decrypted alone, since its counter is the IV plus
// offset / 16 and the first offset % 16 bytes of that block's keystream are thrown away. OpenSSL
// does it on the console and App::Aes on the Mac. The IV and the counter follow librespot's
// audio decrypt.
#pragma once

#include <cstddef>
#include <cstdint>

namespace App {

extern const uint8_t kAudioIv[16];

// The counter block for a file offset.
void audioCounter(uint64_t offset, uint8_t counter[16]);

class AudioDecrypt {
public:
    explicit AudioDecrypt(const uint8_t key[16]);
    ~AudioDecrypt();
    AudioDecrypt(const AudioDecrypt&) = delete;
    AudioDecrypt& operator=(const AudioDecrypt&) = delete;

    bool valid() const { return m_valid; }
    // data holds the file's bytes from offset on, decrypted in place.
    void apply(uint64_t offset, uint8_t* data, size_t size);

private:
    uint8_t m_key[16];
    bool m_valid { false };
    void* m_context { nullptr };
};

} // namespace App
