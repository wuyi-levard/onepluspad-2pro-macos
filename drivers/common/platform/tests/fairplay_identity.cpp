// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <cassert>
#include <cstdint>
#include <cstring>

#include "FairPlayIdentityHostFixture.h"

namespace {
using FallbackFn = OSObject *(*)(unsigned kind);
FallbackFn gRegisteredFallback = nullptr;
}  // namespace

extern "C" void virt_set_fairplay_property_fallback(FallbackFn hook)
{
    gRegisteredFallback = hook;
}

#include "../FairPlayIdentity.cpp"

namespace {
void clearCache()
{
    for (auto &slot : gCachedAnswers) {
        OSData *cur = __atomic_exchange_n(&slot, nullptr, __ATOMIC_ACQ_REL);
        if (cur)
            cur->release();
    }
}

void setChipId(uint64_t chip)
{
    gHasChosen = true;
    gChosenChipId.data.resize(sizeof(chip));
    std::memcpy(gChosenChipId.data.data(), &chip, sizeof(chip));
}
}  // namespace

int main()
{
    // Static registration installs the callback before any service starts.
    assert(gRegisteredFallback == &fairplayPropertyFallback);

    // Out-of-range kinds are rejected.
    assert(gRegisteredFallback(0) == nullptr);
    assert(gRegisteredFallback(4) == nullptr);

    // Missing, short, overlong, or all-zero unique-chip-id fails closed for derived properties.
    gHasChosen = false;
    assert(gRegisteredFallback(kFairPlayPropSerial) == nullptr);
    assert(gRegisteredFallback(kFairPlayPropUniqueDeviceId) == nullptr);

    gHasChosen = true;
    gChosenChipId.data.assign(8, 0);
    assert(gRegisteredFallback(kFairPlayPropSerial) == nullptr);
    assert(gRegisteredFallback(kFairPlayPropUniqueDeviceId) == nullptr);

    gChosenChipId.data = {1, 2, 3, 4};
    assert(gRegisteredFallback(kFairPlayPropSerial) == nullptr);

    gChosenChipId.data.assign(16, 1);
    assert(gRegisteredFallback(kFairPlayPropSerial) == nullptr);

    // product-id comes from FairPlayProductId.h (20 bytes) and stays cached across lookups.
    OSObject *prod1 = gRegisteredFallback(kFairPlayPropProductId);
    OSObject *prod2 = gRegisteredFallback(kFairPlayPropProductId);
    auto *prodData = OSDynamicCast(OSData, prod1);
    assert(prodData && prod1 == prod2 && prodData->getLength() == kFairPlayProductIdBytes);
    assert(std::memcmp(prodData->getBytesNoCopy(), kFairPlayProductId, kFairPlayProductIdBytes) == 0);

    // Non-zero 8-byte unique-chip-id derives deterministic 32-byte zero-padded 10-char serial and 16-byte UDID.
    constexpr uint64_t kChip = 0x0102030405060708ULL;
    setChipId(kChip);

    OSObject *ser1 = gRegisteredFallback(kFairPlayPropSerial);
    OSObject *ser2 = gRegisteredFallback(kFairPlayPropSerial);
    auto *serData = OSDynamicCast(OSData, ser1);
    assert(serData && ser1 == ser2 && serData->getLength() == kFairPlaySerialBytes);

    const auto *serBytes = static_cast<const uint8_t *>(serData->getBytesNoCopy());
    for (size_t i = 0; i < kFairPlaySerialChars; ++i)
        assert(std::strchr(kFairPlaySerialAlphabet, static_cast<int>(serBytes[i])) != nullptr);
    for (size_t i = kFairPlaySerialChars; i < kFairPlaySerialBytes; ++i)
        assert(serBytes[i] == 0);

    OSObject *udid1 = gRegisteredFallback(kFairPlayPropUniqueDeviceId);
    OSObject *udid2 = gRegisteredFallback(kFairPlayPropUniqueDeviceId);
    auto *udidData = OSDynamicCast(OSData, udid1);
    assert(udidData && udid1 == udid2 && udidData->getLength() == kFairPlayDeviceIdBytes);

    // Verify exact SHA-256(label_without_nul || le64(chip)) via OpenSSL.
    uint8_t digest[SHA256_DIGEST_LENGTH]{};
    SHA256_CTX ctx;
    SHA256_Init(&ctx);
    SHA256_Update(&ctx, kFairPlayDeviceIdLabel, sizeof(kFairPlayDeviceIdLabel) - 1);
    SHA256_Update(&ctx, &kChip, sizeof(kChip));
    SHA256_Final(digest, &ctx);
    assert(std::memcmp(udidData->getBytesNoCopy(), digest, kFairPlayDeviceIdBytes) == 0);

    uint8_t firstSerial[kFairPlaySerialBytes];
    std::memcpy(firstSerial, serBytes, sizeof(firstSerial));
    clearCache();

    // Changing unique-chip-id produces a different derived serial.
    setChipId(0x8877665544332211ULL);
    auto *otherSerial = OSDynamicCast(OSData, gRegisteredFallback(kFairPlayPropSerial));
    assert(otherSerial && otherSerial->getLength() == kFairPlaySerialBytes);
    assert(std::memcmp(otherSerial->getBytesNoCopy(), firstSerial, kFairPlaySerialChars) != 0);

    clearCache();

    // Registration destructor clears the kernel hook so unloading cannot leave a dangling pointer.
    {
        FairPlayFallbackRegistration reg;
        assert(gRegisteredFallback == &fairplayPropertyFallback);
    }
    assert(gRegisteredFallback == nullptr);
    return 0;
}
