// SPDX-License-Identifier: BSD-2-Clause-Patent
#import "CounterHeap.h"

#include <algorithm>

constexpr NSUInteger entryBytes = sizeof(MTL4TimestampHeapEntry);

@implementation AdrenoCounterHeap

@synthesize label = _label, count = _count, type = _type;

- (instancetype)initWithDevice:(AdrenoDevice *)device descriptor:(MTL4CounterHeapDescriptor *)descriptor {
    if (!(self = [super init])) return nil;
    _count = descriptor.count;
    _type = descriptor.type;
    if (_count > device->_gpu->limits.maxBufferBytes / entryBytes) return nil;
    const MTLResourceOptions options = MTLResourceStorageModeShared | MTLResourceHazardTrackingModeUntracked;
    _entries = (AdrenoBuffer *)[device newBufferWithLength:_count * entryBytes options:options];
    return _entries ? self : nil;
}

- (BOOL)has:(NSRange)range { return range.location <= _count && range.length <= _count - range.location; }
- (uint64_t)addressOf:(NSUInteger)index { return _entries->_address + index * entryBytes; }

- (NSData *)resolveCounterRange:(NSRange)range {
    if (![self has:range]) return nil;
    NSMutableData *resolved = [NSMutableData dataWithLength:range.length * entryBytes];
    const auto *entries = static_cast<const uint64_t *>(_entries.contents) + range.location;
    std::transform(entries, entries + range.length, static_cast<uint64_t *>(resolved.mutableBytes), adreno::nanoseconds);
    return resolved;
}
- (void)resolve:(NSRange)range to:(uint64_t)address in:(Recording &)recording {
    if (!range.length) return;
    adreno::Device *gpu = recording.device->_gpu;
    if (!adreno::canConvert(gpu)) return recording.failWithoutMemoryFor(@"a pipeline");
    recording.upkeep.retain(_entries);
    recording.hazards.wait(bit(UnitTransfer), bit(UnitCompute));       // for caches without older entries
    recording.recordBarrier();
    adreno::waitForTimestamps(recording.commands());
    constexpr NSUInteger maxPerDispatch = 65535 * adreno::conversionThreads;        // Turnip's max_workgroup_count[0]
    for (NSUInteger done = 0; done < range.length;) {
        const uint32_t count = uint32_t(std::min(range.length - done, maxPerDispatch));
        const adreno::CopiedRows rows = {.from = [self addressOf:range.location + done], .to = address + done * entryBytes};
        recording.conversions++;
        adreno::convert(gpu, recording.commands(), adreno::Conversion::Nanoseconds, recording.upkeep.copy(&rows, sizeof rows).address, count, 1);
        done += count;
    }
}
- (void)invalidateCounterRange:(NSRange)range {
    memset(static_cast<char *>(_entries.contents) + range.location * entryBytes, 0, range.length * entryBytes);
}

@end
