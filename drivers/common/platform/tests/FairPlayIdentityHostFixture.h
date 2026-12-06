// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <openssl/evp.h>
#include <vector>

#define OSDynamicCast(type, obj) dynamic_cast<type *>(obj)

class OSObject {
public:
    int refs = 1;
    virtual ~OSObject() = default;
    void retain() { ++refs; }
    virtual void release() { if (--refs == 0) delete this; }
};

class OSData final : public OSObject {
public:
    std::vector<uint8_t> data;
    static OSData *withBytes(const void *bytes, unsigned int length)
    {
        auto *d = new OSData;
        const auto *p = static_cast<const uint8_t *>(bytes);
        d->data.assign(p, p + length);
        return d;
    }
    size_t getLength() const { return data.size(); }
    const void *getBytesNoCopy() const { return data.empty() ? nullptr : data.data(); }
};

struct IORegistryPlane {};
inline const IORegistryPlane gDTPlane{};
inline const IORegistryPlane *gIODTPlane = &gDTPlane;

inline OSData gChosenChipId;
inline bool gHasChosen = true;

class IORegistryEntry : public OSObject {
public:
    static IORegistryEntry *fromPath(const char *path, const IORegistryPlane *)
    {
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

constexpr size_t SHA256_DIGEST_LENGTH = 32;
struct SHA256_CTX {
    EVP_MD_CTX *md = nullptr;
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
