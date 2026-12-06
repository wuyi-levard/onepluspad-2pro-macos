// SPDX-License-Identifier: BSD-2-Clause-Patent
// Pure formatting rules for FairPlayIOKit-only device identity fallback.
// Property wire sizes follow XNU iokit/Kernel/IOPlatformExpert.cpp (32-byte zero-padded serial-number),
// Apple's post-2021 randomized 10-character serial format (0-9, A-Z excluding I and O), and
// FairPlayIOKit's _getDeviceProperty buffer sizes (16-byte /chosen/unique-device-id, 20-byte /product/product-id).
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

static constexpr unsigned kFairPlayPropSerial = 1;
static constexpr unsigned kFairPlayPropUniqueDeviceId = 2;
static constexpr unsigned kFairPlayPropProductId = 3;
static constexpr size_t kFairPlayPropCount = 3;

static constexpr size_t kFairPlaySerialBytes = 32;
static constexpr size_t kFairPlaySerialChars = 10;
static constexpr size_t kFairPlayDeviceIdBytes = 16;
static constexpr size_t kFairPlayProductIdBytes = 20;

static constexpr char kFairPlaySerialLabel[] = "UniXNU FairPlay serial-number";
static constexpr char kFairPlayDeviceIdLabel[] = "UniXNU FairPlay unique-device-id";
static constexpr char kFairPlaySerialAlphabet[] = "0123456789ABCDEFGHJKLMNPQRSTUVWXYZ";

static inline void fairplaySerialFromDigest(const uint8_t digest[32], uint8_t out[kFairPlaySerialBytes])
{
    memset(out, 0, kFairPlaySerialBytes);
    constexpr size_t kAlphabetLen = sizeof(kFairPlaySerialAlphabet) - 1;
    for (size_t i = 0; i < kFairPlaySerialChars; ++i)
        out[i] = static_cast<uint8_t>(kFairPlaySerialAlphabet[digest[i] % kAlphabetLen]);
}

static inline void fairplayDeviceIdFromDigest(const uint8_t digest[32], uint8_t out[kFairPlayDeviceIdBytes])
{
    memcpy(out, digest, kFairPlayDeviceIdBytes);
}
