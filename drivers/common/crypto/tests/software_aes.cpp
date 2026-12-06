// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <cassert>
#include <cstdint>
#include <cstring>
#include <vector>
#include "NativeAES.cpp"

bool IOAESAccelerator::start(IOService *p) { return IOService::start(p); }
IOWorkLoop *IOAESAccelerator::getWorkLoop() const { return nullptr; }
IOReturn IOAESAccelerator::callPlatformFunction(const OSSymbol *, bool, void *, void *, void *, void *)
{
    return kIOReturnUnsupported;
}
const char *IOAESAccelerator::getAlgorithmName() { return nullptr; }
IOReturn IOAESAccelerator::performAES(void *, void *, task_t, unsigned long long, IOAESIV *,
                                      IOAESOperation, IOAESKeyData *, IOAESCompletion, void *)
{
    return kIOReturnUnsupported;
}
IOReturn IOAESAccelerator::performAES(IOMemoryDescriptor *, IOMemoryDescriptor *, unsigned long long,
                                      IOAESIV *, IOAESOperation, IOAESKeyData *, unsigned long long,
                                      unsigned long long, IOAESCompletion, void *)
{
    return kIOReturnUnsupported;
}
bool IOAESAccelerator::isKeySupported(unsigned) { return false; }
unsigned IOAESAccelerator::getSupportedOptions() { return 0; }
IOReturn IOAESAccelerator::performAESQuantum(IOAESAcceleratorCommand *) { return kIOReturnUnsupported; }
void IOAESAccelerator::completeAESQuantum(IOAESAcceleratorCommand *) {}
IOReturn IOAESAccelerator::performImmediateAES(IOAESAcceleratorCommand *) { return kIOReturnUnsupported; }
void IOAESAccelerator::disableHardwareKey(unsigned) {}
void IOAESAccelerator::createSpecialKeys() {}
IOReturn IOAESAccelerator::_queueLocked(IOAESAcceleratorCommand *) { return kIOReturnUnsupported; }
void IOAESAccelerator::_startCommand() {}
void IOAESAccelerator::_completeAES(IOAESAcceleratorCommand *) {}

namespace {
void setChipId(uint64_t chip)
{
    gHasChosen = true;
    gChosenChipId.data.resize(sizeof(chip));
    std::memcpy(gChosenChipId.data.data(), &chip, sizeof(chip));
}

void expectedDerivedKey(const char *label, size_t labelBytes, uint64_t chip, unsigned bits, IOAESKeyData &out)
{
    uint8_t digest[SHA256_DIGEST_LENGTH];
    SHA256_CTX ctx;
    SHA256_Init(&ctx);
    SHA256_Update(&ctx, label, labelBytes);
    SHA256_Update(&ctx, &chip, sizeof(chip));
    SHA256_Final(digest, &ctx);

    std::memset(&out, 0, sizeof(out));
    out.bits = bits;
    std::memcpy(out.bytes, digest, bits / 8);
}

void expectedDerivedCiphertext(const char *label, size_t labelBytes, uint64_t chip, unsigned bits,
                               const uint8_t *plain, size_t bytes, const uint8_t ivIn[16],
                               std::vector<uint8_t> &cipherOut, uint8_t ivOut[16])
{
    IOAESKeyData raw{};
    expectedDerivedKey(label, labelBytes, chip, bits, raw);
    cipherOut.assign(bytes, 0);
    std::memcpy(ivOut, ivIn, 16);
    assert(cbc(plain, cipherOut.data(), bytes, ivOut, raw, IOAESEncrypt) == 0);
}
}  // namespace

int main()
{
    constexpr uint64_t kChip = 0x1122334455667788ULL;
    setChipId(kChip);
    gFromPathCalls = 0;

    auto *aes = new NativeAES;
    assert(aes->start(nullptr));
    assert(native_aes_kat_status == 1 && native_aes_interface_status == 1 && native_aes_registered == 1);
    assert(gFromPathCalls == 1);

    // Allowed UID1-parented local selectors and refused shared/raw hardware selectors.
    assert(aes->isKeySupported(0));
    assert(aes->isKeySupported(0x899));
    assert(aes->isKeySupported(0x89c));
    assert(aes->isKeySupported(0x8a4));
    for (unsigned refused : {0x8a1u, 1000u, 1001u, 2000u, 2001u, 0x89au})
        assert(!aes->isKeySupported(refused));

    // Cross-chunk (4160 B > 4096 B) round-trip and exact domain-separated SHA-256 derivation without extra IORegistry lookups.
    std::vector<uint8_t> plain(4160), out899(4160), out8a4(4160), out89c128(4160), out89c256(4160), back(4160);
    for (size_t i = 0; i < plain.size(); ++i)
        plain[i] = static_cast<uint8_t>((i * 37 + 11) & 0xff);
    IOAESIV iv0{};
    for (unsigned i = 0; i < 16; ++i)
        iv0.bytes[i] = static_cast<uint8_t>(0xa0 + i);

    auto runCase = [&](unsigned selector, unsigned bits, const char *label, size_t labelBytes,
                       std::vector<uint8_t> &cipher) {
        IOAESKeyData key{};
        key.bits = bits;
        key.selector = selector;
        IOAESIV iv = iv0;
        assert(aes->performAES(plain.data(), cipher.data(), kernel_task, plain.size(), &iv,
                               IOAESEncrypt, &key, nullptr, nullptr) == kIOReturnSuccess);

        std::vector<uint8_t> expected;
        uint8_t expectedIv[16]{};
        expectedDerivedCiphertext(label, labelBytes, kChip, bits, plain.data(), plain.size(),
                                  iv0.bytes, expected, expectedIv);
        assert(cipher == expected);
        assert(std::memcmp(iv.bytes, expectedIv, 16) == 0);

        IOAESIV decIv = iv0;
        assert(aes->performAES(cipher.data(), back.data(), kernel_task, cipher.size(), &decIv,
                               IOAESDecrypt, &key, nullptr, nullptr) == kIOReturnSuccess);
        assert(back == plain);
        assert(std::memcmp(decIv.bytes, expectedIv, 16) == 0);
    };

    runCase(0x899, 128, "UniXNU software AES key 0x899", sizeof("UniXNU software AES key 0x899"), out899);
    runCase(0x8a4, 128, "UniXNU software AES key 0x8a4", sizeof("UniXNU software AES key 0x8a4"), out8a4);
    runCase(0x89c, 128, "UniXNU software AES key 0x89c", sizeof("UniXNU software AES key 0x89c"), out89c128);
    runCase(0x89c, 256, "UniXNU software AES key 0x89c-256", sizeof("UniXNU software AES key 0x89c-256"), out89c256);
    assert(out899 != out8a4 && out899 != out89c128 && out8a4 != out89c128 && out89c128 != out89c256);
    assert(gFromPathCalls == 1);

    // 0x89c AES-128 key must not be a prefix of the 0x89c AES-256 key.
    IOAESKeyData k128{}, k256{};
    expectedDerivedKey("UniXNU software AES key 0x89c", sizeof("UniXNU software AES key 0x89c"), kChip, 128, k128);
    expectedDerivedKey("UniXNU software AES key 0x89c-256", sizeof("UniXNU software AES key 0x89c-256"), kChip, 256, k256);
    assert(std::memcmp(k128.bytes, k256.bytes, 16) != 0);

    // Wrong key lengths for FairPlay selectors and shared/raw selectors fail closed without touching the output buffer.
    std::vector<uint8_t> sentinel(64, 0x5a), dst = sentinel;
    auto expectUnsupported = [&](NativeAES *provider, unsigned selector, unsigned bits) {
        IOAESKeyData key{};
        key.bits = bits;
        key.selector = selector;
        IOAESIV iv = iv0;
        uint32_t before = native_aes_unsupported_key;
        assert(provider->performAES(plain.data(), dst.data(), kernel_task, dst.size(), &iv,
                                    IOAESEncrypt, &key, nullptr, nullptr) == kIOReturnUnsupported);
        assert(native_aes_unsupported_key == before + 1);
        assert(dst == sentinel);
    };
    expectUnsupported(aes, 0x899, 256);
    expectUnsupported(aes, 0x89c, 192);
    expectUnsupported(aes, 0x8a1, 128);
    expectUnsupported(aes, 2000, 128);

    // Non-128-bit 0x8a4 keeps the upstream fallback key so AppleImage4 cannot fail.
    {
        IOAESKeyData key{};
        key.bits = 256;
        key.selector = 0x8a4;
        IOAESIV iv = iv0;
        std::vector<uint8_t> c256(64), p256(64);
        assert(aes->performAES(plain.data(), c256.data(), kernel_task, 64, &iv,
                               IOAESEncrypt, &key, nullptr, nullptr) == kIOReturnSuccess);
        iv = iv0;
        assert(aes->performAES(c256.data(), p256.data(), kernel_task, 64, &iv,
                               IOAESDecrypt, &key, nullptr, nullptr) == kIOReturnSuccess);
        assert(std::memcmp(p256.data(), plain.data(), 64) == 0);
    }
    aes->release();

    // Distinct chip ID yields distinct ciphertext.
    setChipId(0x8877665544332211ULL);
    auto *aesOther = new NativeAES;
    assert(aesOther->start(nullptr));
    std::vector<uint8_t> otherChip(4160);
    {
        IOAESKeyData key{};
        key.bits = 128;
        key.selector = 0x899;
        IOAESIV iv = iv0;
        assert(aesOther->performAES(plain.data(), otherChip.data(), kernel_task, plain.size(), &iv,
                                    IOAESEncrypt, &key, nullptr, nullptr) == kIOReturnSuccess);
        assert(otherChip != out899);
    }
    aesOther->release();

    // Absent, short, overlong, or all-zero unique-chip-id disables FairPlay selectors (isKeySupported=false & performAES fails)
    // while keeping 0x8a4 functional via the upstream fallback so boot never panics.
    auto checkNoChip = [&]() {
        auto *noChip = new NativeAES;
        assert(noChip->start(nullptr));
        assert(noChip->isKeySupported(0));
        assert(noChip->isKeySupported(0x8a4));
        assert(!noChip->isKeySupported(0x899));
        assert(!noChip->isKeySupported(0x89c));
        expectUnsupported(noChip, 0x899, 128);
        expectUnsupported(noChip, 0x89c, 128);

        IOAESKeyData key{};
        key.bits = 128;
        key.selector = 0x8a4;
        IOAESIV iv = iv0;
        std::vector<uint8_t> c(64), p(64);
        assert(noChip->performAES(plain.data(), c.data(), kernel_task, 64, &iv,
                                  IOAESEncrypt, &key, nullptr, nullptr) == kIOReturnSuccess);
        iv = iv0;
        assert(noChip->performAES(c.data(), p.data(), kernel_task, 64, &iv,
                                  IOAESDecrypt, &key, nullptr, nullptr) == kIOReturnSuccess);
        assert(std::memcmp(p.data(), plain.data(), 64) == 0);
        noChip->release();
    };

    gHasChosen = true;
    gChosenChipId.data.assign(8, 0);
    checkNoChip();

    gChosenChipId.data = {1, 2, 3, 4};
    checkNoChip();

    gChosenChipId.data.assign(16, 1);
    checkNoChip();

    gHasChosen = false;
    checkNoChip();

    return 0;
}
