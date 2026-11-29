#include "AudioDecrypt.h"

#include <cstring>

#ifdef __WIIU__
#include <openssl/evp.h>
#else
#include "Aes.h"
#endif

namespace App {

const uint8_t kAudioIv[16] = { 0x72, 0xe0, 0x67, 0xfb, 0xdd, 0xcb, 0xcf, 0x77, 0xeb, 0xe8, 0xbc, 0x64, 0x3f, 0x63, 0x0d, 0x93 };

void audioCounter(uint64_t offset, uint8_t counter[16])
{
    uint64_t add = offset / 16;
    unsigned carry = 0;
    for (int i = 15; i >= 0; --i) {
        unsigned sum = kAudioIv[i] + static_cast<unsigned>(add & 0xff) + carry;
        counter[i] = static_cast<uint8_t>(sum);
        carry = sum >> 8;
        add >>= 8;
    }
}

AudioDecrypt::AudioDecrypt(const uint8_t key[16])
{
    memcpy(m_key, key, sizeof(m_key));
#ifdef __WIIU__
    m_context = EVP_CIPHER_CTX_new();
    m_valid = m_context != nullptr;
#else
    m_context = new Aes(m_key, sizeof(m_key));
    m_valid = static_cast<Aes*>(m_context)->valid();
#endif
}

AudioDecrypt::~AudioDecrypt()
{
    memset(m_key, 0, sizeof(m_key));
#ifdef __WIIU__
    if (m_context)
        EVP_CIPHER_CTX_free(static_cast<EVP_CIPHER_CTX*>(m_context));
#else
    delete static_cast<Aes*>(m_context);
#endif
}

void AudioDecrypt::apply(uint64_t offset, uint8_t* data, size_t size)
{
    if (!m_valid || !size)
        return;
    uint8_t counter[16];
    audioCounter(offset, counter);
    size_t skip = static_cast<size_t>(offset % 16);
#ifdef __WIIU__
    auto* context = static_cast<EVP_CIPHER_CTX*>(m_context);
    int out = 0;
    if (EVP_EncryptInit_ex(context, EVP_aes_128_ctr(), nullptr, m_key, counter) != 1) {
        m_valid = false;
        return;
    }
    uint8_t discard[16];
    if (skip)
        EVP_EncryptUpdate(context, discard, &out, discard, static_cast<int>(skip));
    while (size) {
        int part = size > (1u << 30) ? (1 << 30) : static_cast<int>(size);
        EVP_EncryptUpdate(context, data, &out, data, part);
        data += part;
        size -= static_cast<size_t>(part);
    }
#else
    const Aes& aes = *static_cast<Aes*>(m_context);
    uint8_t stream[16];
    while (size) {
        aes.encryptBlock(counter, stream);
        for (size_t i = skip; i < 16 && size; ++i, --size)
            *data++ ^= stream[i];
        skip = 0;
        for (int i = 15; i >= 0 && !++counter[i]; --i) { }
    }
    memset(stream, 0, sizeof(stream));
#endif
}

} // namespace App
