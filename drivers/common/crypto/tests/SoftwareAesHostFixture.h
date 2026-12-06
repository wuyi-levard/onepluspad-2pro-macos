// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <openssl/evp.h>
#include <vector>

using IOReturn = int32_t;
using IOByteCount = size_t;
using IOOptionBits = uint32_t;
using mach_vm_address_t = uintptr_t;
using task_t = void *;

constexpr IOReturn kIOReturnSuccess = 0;
constexpr IOReturn kIOReturnNoMemory = static_cast<IOReturn>(0xe00002bd);
constexpr IOReturn kIOReturnBadArgument = static_cast<IOReturn>(0xe00002c2);
constexpr IOReturn kIOReturnUnsupported = static_cast<IOReturn>(0xe00002c7);
constexpr IOReturn kIOReturnIOError = static_cast<IOReturn>(0xe00002ca);

constexpr IOOptionBits kIODirectionIn = 1;
constexpr IOOptionBits kIODirectionOut = 2;
constexpr IOOptionBits kIODirectionInOut = 3;

inline int gKernelTaskMarker = 0;
inline task_t kernel_task = &gKernelTaskMarker;

#define OSDeclareDefaultStructors(name)
#define OSDefineMetaClassAndStructors(name, base)
#define OSDynamicCast(type, obj) dynamic_cast<type *>(obj)

class OSObject {
public:
    int refs = 1;
    virtual ~OSObject() = default;
    void retain() { ++refs; }
    virtual void release() { if (--refs == 0) delete this; }
};

class OSSymbol : public OSObject {};
class IOWorkLoop : public OSObject {};

class OSData final : public OSObject {
public:
    std::vector<uint8_t> data;
    size_t getLength() const { return data.size(); }
    const void *getBytesNoCopy() const { return data.empty() ? nullptr : data.data(); }
};

struct IORegistryPlane {};
inline const IORegistryPlane gDTPlane{};
inline const IORegistryPlane *gIODTPlane = &gDTPlane;

inline OSData gChosenChipId;
inline bool gHasChosen = true;
inline unsigned gFromPathCalls = 0;

class IORegistryEntry : public OSObject {
public:
    static IORegistryEntry *fromPath(const char *path, const IORegistryPlane *)
    {
        ++gFromPathCalls;
        if (!gHasChosen || std::strcmp(path, "/chosen") != 0)
            return nullptr;
        return new IORegistryEntry;
    }
    OSObject *getProperty(const char *key) const
    {
        if (std::strcmp(key, "unique-chip-id") == 0 && !gChosenChipId.data.empty())
            return &gChosenChipId;
        return nullptr;
    }
};

class IOService : public IORegistryEntry {
    // Match OriginalAESABI.h static_assert(sizeof(IOService) == 0x88).
    unsigned char pad_[0x88 - sizeof(IORegistryEntry)]{};
public:
    virtual bool start(IOService *) { return true; }
    virtual IOWorkLoop *getWorkLoop() const { return nullptr; }
    virtual IOReturn callPlatformFunction(const OSSymbol *, bool, void *, void *, void *, void *)
    {
        return kIOReturnUnsupported;
    }
    bool setProperty(const char *, bool) { return true; }
    void registerService() {}
};

class IOMemoryDescriptor : public OSObject {
public:
    std::vector<uint8_t> owned_;
    uint8_t *ptr_ = nullptr;
    size_t len_ = 0;

    static IOMemoryDescriptor *withAddressRange(mach_vm_address_t address, size_t length, IOOptionBits, task_t)
    {
        auto *d = new IOMemoryDescriptor;
        d->ptr_ = reinterpret_cast<uint8_t *>(address);
        d->len_ = length;
        return d;
    }
    size_t getLength() const { return len_; }
    IOReturn prepare() { return kIOReturnSuccess; }
    IOReturn complete() { return kIOReturnSuccess; }
    IOByteCount readBytes(size_t offset, void *dst, size_t n) const
    {
        if (offset > len_ || n > len_ - offset)
            return 0;
        std::memcpy(dst, ptr_ + offset, n);
        return n;
    }
    IOByteCount writeBytes(size_t offset, const void *src, size_t n)
    {
        if (offset > len_ || n > len_ - offset)
            return 0;
        std::memcpy(ptr_ + offset, src, n);
        return n;
    }
};

class IOBufferMemoryDescriptor final : public IOMemoryDescriptor {
public:
    static IOBufferMemoryDescriptor *withCapacity(size_t capacity, IOOptionBits)
    {
        auto *d = new IOBufferMemoryDescriptor;
        d->owned_.assign(capacity, 0);
        d->ptr_ = d->owned_.data();
        d->len_ = capacity;
        return d;
    }
};

inline void *IOMalloc(size_t n) { return std::malloc(n); }
inline void IOFree(void *p, size_t) { std::free(p); }
inline void IOLog(const char *, ...) {}

inline void cc_clear(size_t n, void *p)
{
    volatile uint8_t *b = static_cast<volatile uint8_t *>(p);
    for (size_t i = 0; i < n; ++i)
        b[i] = 0;
}

struct aes_encrypt_ctx {
    uint8_t key[32];
    size_t keyLen;
};

struct aes_decrypt_ctx {
    uint8_t key[32];
    size_t keyLen;
};

inline const EVP_CIPHER *hostAesCbcCipher(size_t keyLen)
{
    if (keyLen == 16)
        return EVP_aes_128_cbc();
    if (keyLen == 24)
        return EVP_aes_192_cbc();
    if (keyLen == 32)
        return EVP_aes_256_cbc();
    return nullptr;
}

inline int aes_encrypt_key(const unsigned char *key, int keyLen, aes_encrypt_ctx *ctx)
{
    if (!hostAesCbcCipher(static_cast<size_t>(keyLen)))
        return -1;
    std::memcpy(ctx->key, key, static_cast<size_t>(keyLen));
    ctx->keyLen = static_cast<size_t>(keyLen);
    return 0;
}

inline int aes_decrypt_key(const unsigned char *key, int keyLen, aes_decrypt_ctx *ctx)
{
    if (!hostAesCbcCipher(static_cast<size_t>(keyLen)))
        return -1;
    std::memcpy(ctx->key, key, static_cast<size_t>(keyLen));
    ctx->keyLen = static_cast<size_t>(keyLen);
    return 0;
}

inline int aes_encrypt_cbc(const unsigned char *in, const unsigned char *iv, unsigned blocks,
                           unsigned char *out, const aes_encrypt_ctx *ctx)
{
    const EVP_CIPHER *cipher = hostAesCbcCipher(ctx->keyLen);
    if (!cipher)
        return -1;
    EVP_CIPHER_CTX *evp = EVP_CIPHER_CTX_new();
    int len = 0, fin = 0;
    bool ok = evp && EVP_EncryptInit_ex(evp, cipher, nullptr, ctx->key, iv) == 1 &&
              EVP_CIPHER_CTX_set_padding(evp, 0) == 1 &&
              EVP_EncryptUpdate(evp, out, &len, in, static_cast<int>(blocks * 16)) == 1 &&
              EVP_EncryptFinal_ex(evp, out + len, &fin) == 1;
    EVP_CIPHER_CTX_free(evp);
    return ok ? 0 : -1;
}

inline int aes_decrypt_cbc(const unsigned char *in, const unsigned char *iv, unsigned blocks,
                           unsigned char *out, const aes_decrypt_ctx *ctx)
{
    const EVP_CIPHER *cipher = hostAesCbcCipher(ctx->keyLen);
    if (!cipher)
        return -1;
    EVP_CIPHER_CTX *evp = EVP_CIPHER_CTX_new();
    int len = 0, fin = 0;
    bool ok = evp && EVP_DecryptInit_ex(evp, cipher, nullptr, ctx->key, iv) == 1 &&
              EVP_CIPHER_CTX_set_padding(evp, 0) == 1 &&
              EVP_DecryptUpdate(evp, out, &len, in, static_cast<int>(blocks * 16)) == 1 &&
              EVP_DecryptFinal_ex(evp, out + len, &fin) == 1;
    EVP_CIPHER_CTX_free(evp);
    return ok ? 0 : -1;
}

struct HostCryptoFuncs {
    void *ccaes_cbc_encrypt;
    void *ccaes_cbc_decrypt;
};
inline HostCryptoFuncs gHostCryptoFuncs{reinterpret_cast<void *>(1), reinterpret_cast<void *>(1)};
inline HostCryptoFuncs *g_crypto_funcs = &gHostCryptoFuncs;

constexpr size_t SHA256_DIGEST_LENGTH = 32;
struct SHA256_CTX {
    EVP_MD_CTX *md;
};

inline void SHA256_Init(SHA256_CTX *ctx)
{
    ctx->md = EVP_MD_CTX_new();
    EVP_DigestInit_ex(ctx->md, EVP_sha256(), nullptr);
}

inline void SHA256_Update(SHA256_CTX *ctx, const void *data, size_t len)
{
    EVP_DigestUpdate(ctx->md, data, len);
}

inline void SHA256_Final(void *digest, SHA256_CTX *ctx)
{
    unsigned int outLen = 0;
    EVP_DigestFinal_ex(ctx->md, static_cast<unsigned char *>(digest), &outLen);
    EVP_MD_CTX_free(ctx->md);
    ctx->md = nullptr;
}
