/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * Freestanding PMIC SDAM2 2-byte language preference codec with foreign-byte
 * protection, shared by UniXNULib (ErhaiBootBridge.c) and host unit tests.
 *
 * Encoding at [reg, reg+1] inside PMIC SDAM2 nvmem (0x45..0x7f):
 *   - {0x00, 0x00} or invalid complement: unset (default English).
 *   - {0x01, 0xFE}: English.
 *   - {0x02, 0xFD}: Simplified Chinese.
 *
 * Foreign-byte guard: writes refuse to overwrite any non-zero bytes that are
 * not already a valid language pair, mirroring stage0_sdam_stage_write().
 */
#ifndef PICKER_LANG_H
#define PICKER_LANG_H

#if defined(__has_include)
#  if __has_include("../../boot/stage0/handoff.h")
#    include "../../boot/stage0/handoff.h"
#  elif __has_include("stage0_handoff.h")
#    include "stage0_handoff.h"
#  else
#    include "../../../../package/UniXNUPkg/Library/UniXNULib/stage0_handoff.h"
#  endif
#else
#  include "stage0_handoff.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define PICKER_SDAM_ERR_IO       (-1)
#define PICKER_SDAM_ERR_FOREIGN  (-2)

enum picker_sdam_lang {
    PICKER_SDAM_LANG_UNSET = 0u,
    PICKER_SDAM_LANG_EN    = 1u,
    PICKER_SDAM_LANG_ZH    = 2u
};

static inline int picker_sdam_lang_valid_offset(stage0_u8 reg)
{
    return stage0_sdam_stage_valid_offset(reg);
}

static inline unsigned picker_sdam_lang_decode(stage0_u8 b0, stage0_u8 b1)
{
    stage0_u8 val = 0u;
    if (!stage0_pair_decode(b0, b1, &val)) {
        return PICKER_SDAM_LANG_UNSET;
    }
    if (val == PICKER_SDAM_LANG_EN || val == PICKER_SDAM_LANG_ZH) {
        return (unsigned)val;
    }
    return PICKER_SDAM_LANG_UNSET;
}

/*
 * Accept only the exact 7 states reachable by complement-first writes starting
 * from {0, 0}: clean empty {0, 0}, valid pairs {1, ~1}/{2, ~2}, and the four
 * 1-byte torn-write intermediates ({0, ~1}, {0, ~2}, {1, ~2}, {2, ~1}) if
 * power drops between writing reg+1 and reg. Any other bytes are refused.
 */
static inline int picker_sdam_lang_is_ours_or_empty(stage0_u8 b0, stage0_u8 b1)
{
    if (b0 == 0u && b1 == 0u) {
        return 1;
    }
    int b0_ours = (b0 == 0u ||
                   b0 == PICKER_SDAM_LANG_EN ||
                   b0 == PICKER_SDAM_LANG_ZH);
    int b1_inv  = (b1 == (stage0_u8)(~PICKER_SDAM_LANG_EN) ||
                   b1 == (stage0_u8)(~PICKER_SDAM_LANG_ZH));
    return b0_ours && b1_inv;
}

static inline int picker_sdam_lang_read(
    const struct stage0_sdam_io *io,
    stage0_u8 reg,
    unsigned *out_lang)
{
    if (!io || !io->read8 || !out_lang || !picker_sdam_lang_valid_offset(reg)) {
        return PICKER_SDAM_ERR_IO;
    }
    stage0_u8 b0 = 0u;
    stage0_u8 b1 = 0u;
    if (io->read8(io->ctx, reg, &b0) != 0 ||
        io->read8(io->ctx, (stage0_u8)(reg + 1u), &b1) != 0) {
        return PICKER_SDAM_ERR_IO;
    }
    *out_lang = picker_sdam_lang_decode(b0, b1);
    return 0;
}

/*
 * Persist lang (PICKER_SDAM_LANG_EN or PICKER_SDAM_LANG_ZH) at [reg, reg+1].
 * Returns:
 *    0 on success (including no-op if already stored),
 *    PICKER_SDAM_ERR_IO (-1) on invalid arguments or I/O / read-back error,
 *    PICKER_SDAM_ERR_FOREIGN (-2) if the slot holds foreign bytes.
 */
static inline int picker_sdam_lang_write(
    const struct stage0_sdam_io *io,
    stage0_u8 reg,
    unsigned lang)
{
    if (!io || !io->read8 || !io->write8 || !picker_sdam_lang_valid_offset(reg)) {
        return PICKER_SDAM_ERR_IO;
    }
    if (lang != PICKER_SDAM_LANG_EN && lang != PICKER_SDAM_LANG_ZH) {
        return PICKER_SDAM_ERR_IO;
    }
    stage0_u8 cur0 = 0u;
    stage0_u8 cur1 = 0u;
    if (io->read8(io->ctx, reg, &cur0) != 0 ||
        io->read8(io->ctx, (stage0_u8)(reg + 1u), &cur1) != 0) {
        return PICKER_SDAM_ERR_IO;
    }
    if (!picker_sdam_lang_is_ours_or_empty(cur0, cur1)) {
        return PICKER_SDAM_ERR_FOREIGN;
    }

    stage0_u8 pair[2];
    stage0_pair_encode((stage0_u8)lang, pair);
    if (cur0 == pair[0] && cur1 == pair[1]) {
        return 0;
    }

    /* Write complement first, then value, then verify both bytes on read-back. */
    if (io->write8(io->ctx, (stage0_u8)(reg + 1u), pair[1]) != 0 ||
        io->write8(io->ctx, reg, pair[0]) != 0) {
        return PICKER_SDAM_ERR_IO;
    }
    stage0_u8 rb0 = 0u;
    stage0_u8 rb1 = 0u;
    if (io->read8(io->ctx, reg, &rb0) != 0 ||
        io->read8(io->ctx, (stage0_u8)(reg + 1u), &rb1) != 0) {
        return PICKER_SDAM_ERR_IO;
    }
    return (rb0 == pair[0] && rb1 == pair[1]) ? 0 : PICKER_SDAM_ERR_IO;
}

#ifdef __cplusplus
}
#endif

#endif /* PICKER_LANG_H */
