// SPDX-License-Identifier: BSD-2-Clause-Patent
// Serves com.apple.driver.FairPlayIOKit's by-name lookups of root serial-number, /chosen/unique-device-id, and
// /product/product-id when XNU's virt_fairplay_property_lookup() matches the exact (node, key) pair and caller kext.
// /chosen/unique-chip-id (an immutable 8-byte little-endian u64 set by boot/darwin/DarwinBundle.c) is hashed with
// domain-separated SHA-256 to derive serial-number and unique-device-id; product-id is extracted at build time from
// the pinned Apple DeviceTree component so no Apple bytes are committed.
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IORegistryEntry.h>
#include <libkern/c++/OSData.h>
#include <libkern/crypto/sha2.h>
#include <string.h>

#include "FairPlayIdentity.h"
#include "FairPlayProductId.h"

extern "C" void virt_set_fairplay_property_fallback(OSObject *(*hook)(unsigned kind));

namespace {
static_assert(sizeof(kFairPlayProductId) == kFairPlayProductIdBytes, "FairPlay product-id must be 20 bytes");

OSData *gCachedAnswers[kFairPlayPropCount] = {};

bool readChipId(uint64_t *chipOut)
{
    uint64_t chip = 0;
    if (IORegistryEntry *chosen = IORegistryEntry::fromPath("/chosen", gIODTPlane)) {
        OSData *data = OSDynamicCast(OSData, chosen->getProperty("unique-chip-id"));
        const void *bytes = data ? data->getBytesNoCopy() : nullptr;
        if (bytes && data->getLength() == sizeof(chip))
            memcpy(&chip, bytes, sizeof(chip));
        chosen->release();
    }
    if (!chip)
        return false;
    *chipOut = chip;
    return true;
}

// Objects returned by IORegistryEntry::getProperty() are borrowed; publish each OSData once with release semantics
// and read with acquire semantics so weakly-ordered ARM64 readers always observe initialized OSData state.
OSData *cachedAnswer(unsigned kind)
{
    if (kind < kFairPlayPropSerial || kind > kFairPlayPropProductId)
        return nullptr;
    const size_t slot = static_cast<size_t>(kind - 1);
    if (OSData *ready = __atomic_load_n(&gCachedAnswers[slot], __ATOMIC_ACQUIRE))
        return ready;

    OSData *made = nullptr;
    if (kind == kFairPlayPropProductId) {
        made = OSData::withBytes(kFairPlayProductId, sizeof(kFairPlayProductId));
    } else {
        uint64_t chip = 0;
        if (!readChipId(&chip))
            return nullptr;
        const bool isSerial = kind == kFairPlayPropSerial;
        const char *label = isSerial ? kFairPlaySerialLabel : kFairPlayDeviceIdLabel;
        const size_t labelBytes = (isSerial ? sizeof(kFairPlaySerialLabel) : sizeof(kFairPlayDeviceIdLabel)) - 1;
        uint8_t digest[SHA256_DIGEST_LENGTH];
        SHA256_CTX ctx;
        SHA256_Init(&ctx);
        SHA256_Update(&ctx, label, labelBytes);
        SHA256_Update(&ctx, &chip, sizeof(chip));
        SHA256_Final(digest, &ctx);

        uint8_t value[kFairPlaySerialBytes];
        const unsigned length = isSerial ? static_cast<unsigned>(kFairPlaySerialBytes)
                                         : static_cast<unsigned>(kFairPlayDeviceIdBytes);
        if (isSerial)
            fairplaySerialFromDigest(digest, value);
        else
            fairplayDeviceIdFromDigest(digest, value);
        made = OSData::withBytes(value, length);
    }

    if (!made)
        return nullptr;
    OSData *expected = nullptr;
    if (!__atomic_compare_exchange_n(&gCachedAnswers[slot], &expected, made, false,
                                     __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        made->release();
        return expected;
    }
    return made;
}

OSObject *fairplayPropertyFallback(unsigned kind)
{
    return cachedAnswer(kind);
}

struct FairPlayFallbackRegistration {
    FairPlayFallbackRegistration() { virt_set_fairplay_property_fallback(&fairplayPropertyFallback); }
    ~FairPlayFallbackRegistration() { virt_set_fairplay_property_fallback(nullptr); }
} gFairPlayFallbackRegistration;
}  // namespace
