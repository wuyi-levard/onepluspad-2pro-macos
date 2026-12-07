// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host tests for the menu policy (BootHandoff.h), the button state machine
// (ButtonsLogic.h) and, when UNIXNU_TOML_SRC names upstream UniXNUPkg's Toml.c,
// that the generated unixnu.toml samples parse with the firmware's parser.
// The mailbox record format itself is tested with stage 0 (tests/boot).
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../BootHandoff.h"
#include "../ButtonsLogic.h"
#include "../PickerLang.h"

#ifdef UNIXNU_TOML_SRC
#include <stdarg.h>
#include <stddef.h>
typedef void      VOID;
typedef char      CHAR8;
typedef uint16_t  CHAR16;
typedef uint8_t   UINT8;
typedef uint32_t  UINT32;
typedef uint64_t  UINT64;
typedef int64_t   INT64;
typedef size_t    UINTN;
typedef ptrdiff_t INTN;
typedef uint8_t   BOOLEAN;
typedef uint64_t  EFI_STATUS;
#define TRUE  ((BOOLEAN)1)
#define FALSE ((BOOLEAN)0)
#define IN
#define OUT
#define OPTIONAL
#define CONST const
#define STATIC static
#define EFIAPI
#define EFI_SUCCESS           0ULL
#define EFI_INVALID_PARAMETER 0x8000000000000002ULL
#define EFI_OUT_OF_RESOURCES  0x8000000000000009ULL
#define EFI_COMPROMISED_DATA  0x8000000000000021ULL
#define EFI_ERROR(s)          (((s) & 0x8000000000000000ULL) != 0)

static inline void *AllocatePool(UINTN n) { return malloc(n ? n : 1); }
static inline void *AllocateZeroPool(UINTN n) { return calloc(1, n ? n : 1); }
static inline void *ReallocatePool(UINTN old_n, UINTN new_n, void *old_p)
{
    void *p = calloc(1, new_n ? new_n : 1);
    if (p && old_p && old_n) {
        memcpy(p, old_p, old_n < new_n ? old_n : new_n);
    }
    free(old_p);
    return p;
}
static inline void FreePool(void *p) { free(p); }
static inline void *CopyMem(void *d, const void *s, UINTN n) { return memcpy(d, s, n); }
static inline void *ZeroMem(void *d, UINTN n) { return memset(d, 0, n); }
static inline INTN AsciiStrCmp(const char *a, const char *b) { return strcmp(a, b); }
static inline INTN AsciiStrnCmp(const char *a, const char *b, UINTN n) { return strncmp(a, b, n); }
static inline UINTN AsciiSPrint(char *out, UINTN sz, const char *fmt, ...)
{
    (void)fmt;
    va_list ap;
    va_start(ap, fmt);
    unsigned line = va_arg(ap, unsigned);
    const char *msg = va_arg(ap, const char *);
    va_end(ap);
    int r = snprintf(out, sz, "line %u: %s", line, msg ? msg : "");
    return r > 0 ? (UINTN)r : 0;
}

typedef enum {
    TomlString,
    TomlInteger,
    TomlBoolean,
    TomlArray,
    TomlTable
} TOML_TYPE;

typedef struct TOML_NODE TOML_NODE;
struct TOML_NODE {
    TOML_TYPE  Type;
    CHAR8     *Key;
    UINTN      Line;
    CHAR8     *String;
    INT64      Integer;
    BOOLEAN    Boolean;
    BOOLEAN    Defined;
    BOOLEAN    TableArray;
    TOML_NODE *Child;
    TOML_NODE *LastChild;
    TOML_NODE *Next;
};

#define UNIXNU_INTERNAL_H_
#include UNIXNU_TOML_SRC
typedef int8_t    INT8;
typedef uint16_t  UINT16;
#else
#include <stddef.h>
typedef uint16_t  CHAR16;
typedef char      CHAR8;
typedef uint8_t   UINT8;
typedef int8_t    INT8;
typedef uint16_t  UINT16;
typedef uint32_t  UINT32;
typedef size_t    UINTN;
#define CONST  const
#define STATIC static
#define IN
#endif

#include "../PickerIcons.h"
#include "../PickerFont.h"
#include "../PickerI18n.h"

static void test_handoff_menu_policy(void)
{
    const char *triple_ids[] = { "macos", "linux", "android", "reset", "shutdown", "fastboot" };
    const char *single_ids[] = { "macos", "reset", "shutdown", "fastboot" };

    /* Absent handoff keeps unixnu.toml's default and countdown. */
    struct boot_menu_decision d = boot_apply_handoff_policy(triple_ids, 6, 0, 3, NULL);
    assert(d.default_index == 0 && d.menu_countdown_sec == 3 && d.notice == NULL);

    /* One-shot Linux selects index 1 and boots immediately without countdown. */
    struct stage0_record h;
    memset(&h, 0, sizeof(h));
    h.target = STAGE0_ID_LINUX;
    d = boot_apply_handoff_policy(triple_ids, 6, 0, 3, &h);
    assert(d.default_index == 1 && d.menu_countdown_sec == 0 && d.notice == NULL);

    /* One-shot Linux on a macOS-only layout pauses at the menu with an explanation. */
    d = boot_apply_handoff_policy(single_ids, 4, 0, 0, &h);
    assert(d.default_index == 0 && d.menu_countdown_sec == -1 && d.notice != NULL);

    /* Volume key held at boot forces the menu even on a single-OS (timeout=0) layout. */
    memset(&h, 0, sizeof(h));
    h.target = STAGE0_ID_NONE;
    h.keys   = STAGE0_KEY_VOL_DOWN;
    d = boot_apply_handoff_policy(single_ids, 4, 0, 0, &h);
    assert(d.default_index == 0 && d.menu_countdown_sec == -1 && d.notice == NULL);

    /* Explicit STAGE0_ID_MENU request forces the menu on Mac-style timeout=0 multi-OS. */
    memset(&h, 0, sizeof(h));
    h.target = STAGE0_ID_MENU;
    d = boot_apply_handoff_policy(triple_ids, 6, 2, 0, &h);
    assert(d.default_index == 2 && d.menu_countdown_sec == -1 && d.notice == NULL);

    /* A request that stage 0 could not clear pauses at the menu with an explanation
     * and never switches default_index to the uncleared request target. */
    memset(&h, 0, sizeof(h));
    h.flags  = STAGE0_HF_REQ_CLEAR_ERR;
    h.target = STAGE0_ID_LINUX;
    d = boot_apply_handoff_policy(triple_ids, 6, 0, 0, &h);
    assert(d.default_index == 0 && d.menu_countdown_sec == -1 && d.notice != NULL);

    /* Two consecutive unconfirmed boot attempts pause automatic boot for that OS,
     * while an unaffected OS can still boot normally. */
    memset(&h, 0, sizeof(h));
    h.target                      = STAGE0_ID_MACOS;
    h.attempts[STAGE0_ID_MACOS]   = 2U;
    d = boot_apply_handoff_policy(triple_ids, 6, 0, 0, &h);
    assert(d.default_index == 0 && d.menu_countdown_sec == -1 && d.notice != NULL);
    assert(strstr(d.notice, "macOS") != NULL);

    h.target = STAGE0_ID_LINUX;
    d = boot_apply_handoff_policy(triple_ids, 6, 0, 3, &h);
    assert(d.default_index == 1 && d.menu_countdown_sec == 0 && d.notice == NULL);

    /* Android is not counted and never pauses at the menu. */
    memset(&h, 0, sizeof(h));
    h.attempts[STAGE0_ID_ANDROID] = 2U;
    d = boot_apply_handoff_policy(triple_ids, 6, 2, 3, &h);
    assert(d.default_index == 2 && d.menu_countdown_sec == 3 && d.notice == NULL);

    /* All four wait (-1) cases resolve to bounded auto-targets; not-installed and
     * clear_err never target the requested OS. */
    struct boot_auto_target at;

    memset(&h, 0, sizeof(h));
    h.attempts[STAGE0_ID_LINUX] = 2U;
    d = boot_apply_handoff_policy(triple_ids, 6, 1, 3, &h);
    assert(d.menu_countdown_sec == -1);
    at = boot_select_auto_target(triple_ids, 6, d.default_index, 0ULL, &h, 0, STAGE0_OS_ALL_MASK);
    assert(at.kind == BOOT_AUTO_ENTRY && at.entry_index == 0U);

    memset(&h, 0, sizeof(h));
    h.target = STAGE0_ID_LINUX;
    d = boot_apply_handoff_policy(single_ids, 4, 0, 0, &h);
    assert(d.menu_countdown_sec == -1 && d.default_index == 0U);
    at = boot_select_auto_target(single_ids, 4, d.default_index, 0ULL, &h, 0, STAGE0_OS_MACOS);
    assert(at.kind == BOOT_AUTO_ENTRY && at.entry_index == 0U);

    memset(&h, 0, sizeof(h));
    h.flags  = STAGE0_HF_REQ_CLEAR_ERR;
    h.target = STAGE0_ID_LINUX;
    d = boot_apply_handoff_policy(triple_ids, 6, 0, 3, &h);
    assert(d.menu_countdown_sec == -1 && d.default_index == 0U);
    at = boot_select_auto_target(triple_ids, 6, d.default_index, 0ULL, &h, 0, STAGE0_OS_ALL_MASK);
    assert(at.kind == BOOT_AUTO_ENTRY && at.entry_index == 0U);

    memset(&h, 0, sizeof(h));
    h.target = STAGE0_ID_MENU;
    d = boot_apply_handoff_policy(triple_ids, 6, 0, 0, &h);
    assert(d.menu_countdown_sec == -1);
    at = boot_select_auto_target(triple_ids, 6, d.default_index, 0ULL, &h, 0, STAGE0_OS_ALL_MASK);
    assert(at.kind == BOOT_AUTO_ENTRY && at.entry_index == 0U);
}

static int bm_sdam_read8(void *ctx, stage0_u8 reg, stage0_u8 *val)
{
    const stage0_u8 *buf = (const stage0_u8 *)ctx;
    if (reg >= 128U) return -1;
    *val = buf[reg];
    return 0;
}

static int bm_sdam_write8(void *ctx, stage0_u8 reg, stage0_u8 val)
{
    stage0_u8 *buf = (stage0_u8 *)ctx;
    if (reg < 0x40U || reg >= 128U) return -1;
    buf[reg] = val;
    return 0;
}

static void emit_handoff_from_sdam(
    volatile void *mailbox,
    const struct stage0_sdam_io *sdam,
    const struct stage0_in *in,
    const struct stage0_out *out,
    stage0_u32 flags)
{
    struct stage0_guard g;
    (void)stage0_sdam_guard_read(sdam, &g);
    stage0_emit_handoff(mailbox, in, out, flags, &g);
}

static void test_launcher_and_darwin_fallback_guard(void)
{
    const char *triple_ids[] = { "macos", "linux", "android", "reset", "shutdown", "fastboot" };
    stage0_u8 mailbox[STAGE0_MAILBOX_BYTES];
    stage0_u8 sdam_regs[128];
    struct stage0_sdam_io sdam = { bm_sdam_read8, bm_sdam_write8, sdam_regs, 0x60U };
    struct stage0_guard g;
    struct stage0_record h;
    struct stage0_in in_uefi = { 1, 1, 1, STAGE0_MODE_NORMAL, STAGE0_ID_NONE, 0U };
    struct stage0_out out_uefi;

    /* 1. UniXNULaunchDxe plan:
     *    - 1st failure (prior=0 -> after=1): 30 s cold reset (BOOT_LAUNCHER_COLD_RESET);
     *    - 2nd consecutive failure (prior=1 -> after=2): 30 s wait then terminal state;
     *    - After 2 hangs of UniXNU.efi (prior=2): skip UniXNU.efi, try UniXNU.prev.efi;
     *    - After 2 hangs of UniXNU.prev.efi too (prior=4): skip both, enter terminal state. */
    struct boot_launcher_plan p0 = boot_launcher_plan_for(0U);
    assert(p0.try_primary == 1 && p0.try_prev == 1 && p0.on_timeout == BOOT_LAUNCHER_COLD_RESET);

    struct boot_launcher_plan p1 = boot_launcher_plan_for(1U);
    assert(p1.try_primary == 1 && p1.try_prev == 1 && p1.on_timeout == BOOT_LAUNCHER_TERMINAL);

    struct boot_launcher_plan p2 = boot_launcher_plan_for(2U);
    assert(p2.try_primary == 0 && p2.try_prev == 1 && p2.on_timeout == BOOT_LAUNCHER_TERMINAL);

    struct boot_launcher_plan p4 = boot_launcher_plan_for(4U);
    assert(p4.try_primary == 0 && p4.try_prev == 0 && p4.on_timeout == BOOT_LAUNCHER_TERMINAL);

    /* 2. BOOT.BIN -> BOOT.PREV.BIN fallback lifecycle across simulated warm resets: */
    memset(mailbox, 0, sizeof(mailbox));
    memset(sdam_regs, 0, sizeof(sdam_regs));
    sdam_regs[0x44] = 0x04U;
    stage0_decide(&in_uefi, &out_uefi);

    /* Boot 1: primary BOOT.BIN selected and recorded (attempts: boot_bin=1, macos=1). */
    assert(stage0_sdam_guard_note_launcher(&sdam) == 1U);
    assert(stage0_sdam_guard_read(&sdam, &g) == 1 && g.launcher == 1U && g.boot_bin == 0U);
    assert(boot_darwin_select_bundle(0U) == BOOT_DARWIN_TRY_PRIMARY);
    assert(boot_darwin_record_attempt(&sdam, 0) == 0);
    assert(stage0_sdam_guard_read(&sdam, &g) == 1 && g.launcher == 0U &&
           g.boot_bin == 1U && g.macos == 1U);

    /* Boot 2 (after 1st XNU hang): primary BOOT.BIN tried a 2nd time (attempts: boot_bin=2, macos=2). */
    emit_handoff_from_sdam(mailbox, &sdam, &in_uefi, &out_uefi, STAGE0_HF_HAVE_ANDROID);
    assert(stage0_handoff_consume(mailbox, &h) == 1);
    struct boot_menu_decision d = boot_apply_handoff_policy_ex(triple_ids, 6, 0, 0, &h, 1);
    assert(d.default_index == 0 && d.menu_countdown_sec == 0 && d.notice == NULL);
    assert(boot_darwin_select_bundle(h.attempts[STAGE0_ATTEMPT_BOOT_BIN]) == BOOT_DARWIN_TRY_PRIMARY);
    assert(boot_darwin_record_attempt(&sdam, 0) == 0);

    /* Boot 3 (after 2nd XNU hang):
     *   - Without BOOT.PREV.BIN: menu pauses immediately!
     *   - With BOOT.PREV.BIN: menu allows boot with fallback notice, DarwinLoader selects BOOT.PREV.BIN! */
    emit_handoff_from_sdam(mailbox, &sdam, &in_uefi, &out_uefi, STAGE0_HF_HAVE_ANDROID);
    assert(stage0_handoff_consume(mailbox, &h) == 1);
    assert(h.attempts[STAGE0_ATTEMPT_BOOT_BIN] == 2U && h.attempts[STAGE0_ID_MACOS] == 2U);

    struct boot_menu_decision d_no_prev = boot_apply_handoff_policy_ex(triple_ids, 6, 0, 0, &h, 0);
    assert(d_no_prev.menu_countdown_sec == -1 && d_no_prev.notice != NULL);

    struct boot_menu_decision d_with_prev = boot_apply_handoff_policy_ex(triple_ids, 6, 0, 0, &h, 1);
    assert(d_with_prev.default_index == 0 && d_with_prev.menu_countdown_sec == 0);
    assert(d_with_prev.notice != NULL && strstr(d_with_prev.notice, "previous BOOT.BIN") != NULL);
    assert(boot_darwin_select_bundle(h.attempts[STAGE0_ATTEMPT_BOOT_BIN]) == BOOT_DARWIN_USE_PREV);
    assert(boot_darwin_record_attempt(&sdam, 1) == 0);

    /* Suppose BOOT.PREV.BIN ALSO hangs twice (Boot 3 above -> macos=3, Boot 4 below -> macos=4): */
    emit_handoff_from_sdam(mailbox, &sdam, &in_uefi, &out_uefi, STAGE0_HF_HAVE_ANDROID);
    assert(stage0_handoff_consume(mailbox, &h) == 1);
    d_with_prev = boot_apply_handoff_policy_ex(triple_ids, 6, 0, 0, &h, 1);
    assert(d_with_prev.menu_countdown_sec == 0);
    assert(boot_darwin_select_bundle(h.attempts[STAGE0_ATTEMPT_BOOT_BIN]) == BOOT_DARWIN_USE_PREV);
    assert(boot_darwin_record_attempt(&sdam, 1) == 0);

    /* Boot 5: both BOOT.BIN and BOOT.PREV.BIN failed twice -> menu pauses automatic boot! */
    emit_handoff_from_sdam(mailbox, &sdam, &in_uefi, &out_uefi, STAGE0_HF_HAVE_ANDROID);
    assert(stage0_handoff_consume(mailbox, &h) == 1);
    assert(h.attempts[STAGE0_ID_MACOS] == 4U);
    d_with_prev = boot_apply_handoff_policy_ex(triple_ids, 6, 0, 0, &h, 1);
    assert(d_with_prev.menu_countdown_sec == -1 && d_with_prev.notice != NULL &&
           strstr(d_with_prev.notice, "macOS failed twice") != NULL);

    /* Once Linux/macOS clears attempts, stage0_sdam_guard_clear resets everything to 0. */
    assert(stage0_sdam_guard_note_linux(&sdam) == 1U);
    assert(stage0_sdam_guard_read(&sdam, &g) == 1 && g.linux_os == 1U);
    assert(stage0_sdam_guard_clear(&sdam) == 0);
    emit_handoff_from_sdam(mailbox, &sdam, &in_uefi, &out_uefi, STAGE0_HF_HAVE_ANDROID);
    assert(stage0_handoff_consume(mailbox, &h) == 1);
    assert(h.attempts[0] == 0U && h.attempts[2] == 0U && h.attempts[3] == 0U);
    d_with_prev = boot_apply_handoff_policy_ex(triple_ids, 6, 0, 0, &h, 1);
    assert(d_with_prev.menu_countdown_sec == 0 && d_with_prev.notice == NULL);
}

static void test_incident_replay_and_failure_fallback(void)
{
    const char *triple_ids[] = { "macos", "linux", "android", "reset", "shutdown", "fastboot" };
    stage0_u8 mailbox[STAGE0_MAILBOX_BYTES];
    stage0_u8 sdam_regs[128];
    struct stage0_sdam_io sdam = { bm_sdam_read8, bm_sdam_write8, sdam_regs, 0x60U };
    struct stage0_guard g;
    struct stage0_record h;
    struct stage0_in in;
    struct stage0_out out;
    stage0_u32 flags;

    /* 1. Incident replay: one-shot LINUX request fails before StartImage -> count + cold reset;
     *    next boot has cleared request and boots default macOS. */
    memset(mailbox, 0, sizeof(mailbox));
    memset(sdam_regs, 0, sizeof(sdam_regs));
    assert(stage0_sdam_request_write(&sdam, STAGE0_ID_LINUX) == 0);

    in = (struct stage0_in){ 1, 1, 1, STAGE0_MODE_NORMAL, STAGE0_ID_LINUX, 0U };
    stage0_decide(&in, &out);
    flags = stage0_finalize_decision(&in, &out, stage0_sdam_request_clear(&sdam));
    emit_handoff_from_sdam(mailbox, &sdam, &in, &out, flags);
    assert(stage0_handoff_consume(mailbox, &h) == 1);

    struct boot_menu_decision d = boot_apply_handoff_policy_ex(triple_ids, 6, 0, 3, &h, 0);
    assert(d.default_index == 1U && d.menu_countdown_sec == 0);
    assert(boot_record_entry_failure(&sdam, "linux", 0) == 0);
    assert(stage0_sdam_guard_read(&sdam, &g) == 1 && g.linux_os == 1U);
    assert(boot_decide_after_failure("linux", 1U, d.default_index, 0, 0) == BOOT_FAIL_COLD_RESET);

    /* Next boot: request is clear, default macOS is bootable and selected. */
    in = (struct stage0_in){ 1, 1, 1, STAGE0_MODE_NORMAL, STAGE0_ID_NONE, 0U };
    stage0_decide(&in, &out);
    flags = stage0_finalize_decision(&in, &out, 0);
    emit_handoff_from_sdam(mailbox, &sdam, &in, &out, flags);
    assert(stage0_handoff_consume(mailbox, &h) == 1);
    assert(h.target == STAGE0_ID_NONE && h.attempts[STAGE0_ID_LINUX] == 1U);
    d = boot_apply_handoff_policy_ex(triple_ids, 6, 0, 3, &h, 0);
    assert(d.default_index == 0U && d.menu_countdown_sec == 3);
    struct boot_auto_target at = boot_select_auto_target(triple_ids, 6, d.default_index, 0ULL, &h, 0, STAGE0_OS_ALL_MASK);
    assert(at.kind == BOOT_AUTO_ENTRY && at.entry_index == 0U);

    /* 2. Default linux failing twice pauses linux and switches auto target to macos -> android -> terminal. */
    assert(boot_record_entry_failure(&sdam, "linux", 0) == 0);
    assert(stage0_sdam_guard_read(&sdam, &g) == 1 && g.linux_os == 2U);
    /* Already-counted post-StartImage failure does not double-count. */
    assert(boot_record_entry_failure(&sdam, "linux", 1) == 0);
    assert(stage0_sdam_guard_read(&sdam, &g) == 1 && g.linux_os == 2U);

    emit_handoff_from_sdam(mailbox, &sdam, &in, &out, STAGE0_HF_HAVE_ANDROID);
    assert(stage0_handoff_consume(mailbox, &h) == 1);
    d = boot_apply_handoff_policy_ex(triple_ids, 6, 1, 3, &h, 0);
    assert(d.default_index == 1U && d.menu_countdown_sec == -1 && d.notice != NULL);

    /* Paused default linux fails manually -> menu fallback (no infinite reset loop). */
    assert(boot_decide_after_failure("linux", 1U, d.default_index, 0, 1) == BOOT_FAIL_MENU_FALLBACK);
    at = boot_select_auto_target(triple_ids, 6, d.default_index, (1ULL << 1), &h, 0, STAGE0_OS_ALL_MASK);
    assert(at.kind == BOOT_AUTO_ENTRY && at.entry_index == 0U);

    /* Non-default macOS fails -> menu fallback, counter increments once, next target is Android. */
    assert(boot_decide_after_failure("macos", 0U, d.default_index, 0, 0) == BOOT_FAIL_MENU_FALLBACK);
    assert(boot_record_entry_failure(&sdam, "macos", 0) == 0);
    assert(stage0_sdam_guard_read(&sdam, &g) == 1 && g.macos == 1U && g.boot_bin == 1U);
    at = boot_select_auto_target(triple_ids, 6, d.default_index, (1ULL << 0) | (1ULL << 1), &h, 0, STAGE0_OS_ALL_MASK);
    assert(at.kind == BOOT_AUTO_ENTRY && at.entry_index == 2U);

    /* Action failure (android/fastboot) is uncounted and falls back to menu; once no OS remains -> terminal. */
    assert(boot_record_entry_failure(&sdam, "android", 0) == 0);
    assert(stage0_sdam_guard_read(&sdam, &g) == 1 && g.macos == 1U && g.linux_os == 2U);
    assert(boot_decide_after_failure("android", 2U, 2U, 1, 0) == BOOT_FAIL_MENU_FALLBACK);
    at = boot_select_auto_target(triple_ids, 6, d.default_index, (1ULL << 0) | (1ULL << 1) | (1ULL << 2), &h, 0, STAGE0_OS_ALL_MASK);
    assert(at.kind == BOOT_AUTO_TERMINAL);
    assert(boot_terminal_action_for(BOOT_VBUS_PRESENT) == BOOT_TERMINAL_FASTBOOT);
    assert(boot_terminal_action_for(BOOT_VBUS_UNKNOWN) == BOOT_TERMINAL_FASTBOOT);
    assert(boot_terminal_action_for(BOOT_VBUS_ABSENT) == BOOT_TERMINAL_SHUTDOWN);
}

static void test_terminal_and_launcher_outcomes(void)
{
    assert(boot_terminal_action_for(BOOT_VBUS_PRESENT) == BOOT_TERMINAL_FASTBOOT);
    assert(boot_terminal_action_for(BOOT_VBUS_UNKNOWN) == BOOT_TERMINAL_FASTBOOT);
    assert(boot_terminal_action_for(BOOT_VBUS_ABSENT) == BOOT_TERMINAL_SHUTDOWN);

    /* 1st launcher failure always cold-resets after 30 s regardless of VBUS. */
    assert(boot_launcher_timeout_outcome(0U, BOOT_VBUS_PRESENT) == BOOT_OUTCOME_COLD_RESET);
    assert(boot_launcher_timeout_outcome(0U, BOOT_VBUS_ABSENT) == BOOT_OUTCOME_COLD_RESET);
    assert(boot_launcher_timeout_outcome(0U, BOOT_VBUS_UNKNOWN) == BOOT_OUTCOME_COLD_RESET);

    /* From the 2nd consecutive failure onward, timeout enters Fastboot or shuts down. */
    for (stage0_u32 prior = 1U; prior <= 4U; ++prior) {
        assert(boot_launcher_timeout_outcome(prior, BOOT_VBUS_PRESENT) == BOOT_OUTCOME_FASTBOOT);
        assert(boot_launcher_timeout_outcome(prior, BOOT_VBUS_UNKNOWN) == BOOT_OUTCOME_FASTBOOT);
        assert(boot_launcher_timeout_outcome(prior, BOOT_VBUS_ABSENT) == BOOT_OUTCOME_SHUTDOWN);
    }
}

static void test_erhai_buttons_logic(void)
{
    /* boards/erhai/board.toml [input]: KPDPWR 0x80, RESIN (vol_up) 0x40, GPIO6 (vol_down, active-low) 0x01. */
    const struct erhai_btn_board erhai = { 0x80U, 0x40U, 0x00U, 0x01U, 0x00U };

    assert(erhai_buttons_decode(0x00U, 0x01U, &erhai) == 0U);
    assert(erhai_buttons_decode(0x80U, 0x01U, &erhai) == ERHAI_BTN_POWER);
    assert(erhai_buttons_decode(0x40U, 0x01U, &erhai) == ERHAI_BTN_VOL_UP);
    assert(erhai_buttons_decode(0x00U, 0x00U, &erhai) == ERHAI_BTN_VOL_DOWN);
    assert(erhai_buttons_decode(0xC0U, 0x00U, &erhai) == (ERHAI_BTN_POWER | ERHAI_BTN_VOL_UP | ERHAI_BTN_VOL_DOWN));

    /* Power and Volume Up held from Stage 0 into UEFI must not fire spurious Up or Enter. */
    struct erhai_btn_state st;
    erhai_buttons_init(&st, ERHAI_BTN_POWER | ERHAI_BTN_VOL_UP);
    assert(erhai_buttons_step(&st, ERHAI_BTN_POWER | ERHAI_BTN_VOL_UP) == ERHAI_BTN_EVENT_NONE);
    assert(erhai_buttons_step(&st, 0U) == ERHAI_BTN_EVENT_NONE);
    assert(erhai_buttons_step(&st, 0U) == ERHAI_BTN_EVENT_NONE);

    /* Single noisy bounce does not fire; 2 consecutive matching samples emit Up / Down. */
    assert(erhai_buttons_step(&st, ERHAI_BTN_VOL_UP) == ERHAI_BTN_EVENT_NONE);
    assert(erhai_buttons_step(&st, 0U) == ERHAI_BTN_EVENT_NONE);
    assert(erhai_buttons_step(&st, ERHAI_BTN_VOL_UP) == ERHAI_BTN_EVENT_NONE);
    assert(erhai_buttons_step(&st, ERHAI_BTN_VOL_UP) == ERHAI_BTN_EVENT_UP);
    assert(erhai_buttons_step(&st, 0U) == ERHAI_BTN_EVENT_NONE);
    assert(erhai_buttons_step(&st, 0U) == ERHAI_BTN_EVENT_NONE);

    assert(erhai_buttons_step(&st, ERHAI_BTN_VOL_DOWN) == ERHAI_BTN_EVENT_NONE);
    assert(erhai_buttons_step(&st, ERHAI_BTN_VOL_DOWN) == ERHAI_BTN_EVENT_DOWN);
    assert(erhai_buttons_step(&st, 0U) == ERHAI_BTN_EVENT_NONE);
    assert(erhai_buttons_step(&st, 0U) == ERHAI_BTN_EVENT_NONE);

    /* Short power tap (< 50 polls) emits Enter on release. */
    assert(erhai_buttons_step(&st, ERHAI_BTN_POWER) == ERHAI_BTN_EVENT_NONE);
    assert(erhai_buttons_step(&st, ERHAI_BTN_POWER) == ERHAI_BTN_EVENT_NONE);
    for (int i = 0; i < 5; ++i) {
        assert(erhai_buttons_step(&st, ERHAI_BTN_POWER) == ERHAI_BTN_EVENT_NONE);
    }
    assert(erhai_buttons_step(&st, 0U) == ERHAI_BTN_EVENT_NONE);
    assert(erhai_buttons_step(&st, 0U) == ERHAI_BTN_EVENT_ENTER);

    /* Long power hold (>= 50 polls, hardware reset) must not emit Enter on release. */
    assert(erhai_buttons_step(&st, ERHAI_BTN_POWER) == ERHAI_BTN_EVENT_NONE);
    assert(erhai_buttons_step(&st, ERHAI_BTN_POWER) == ERHAI_BTN_EVENT_NONE);
    for (unsigned i = 0; i < ERHAI_BTN_POWER_HOLD_TICKS + 2U; ++i) {
        assert(erhai_buttons_step(&st, ERHAI_BTN_POWER) == ERHAI_BTN_EVENT_NONE);
    }
    assert(erhai_buttons_step(&st, 0U) == ERHAI_BTN_EVENT_NONE);
    assert(erhai_buttons_step(&st, 0U) == ERHAI_BTN_EVENT_NONE);

    /* Volume Up + Volume Down chord emits Escape once and suppresses staggered release. */
    assert(erhai_buttons_step(&st, ERHAI_BTN_VOL_BOTH) == ERHAI_BTN_EVENT_NONE);
    assert(erhai_buttons_step(&st, ERHAI_BTN_VOL_BOTH) == ERHAI_BTN_EVENT_ESC);
    assert(erhai_buttons_step(&st, ERHAI_BTN_VOL_UP) == ERHAI_BTN_EVENT_NONE);
    assert(erhai_buttons_step(&st, ERHAI_BTN_VOL_UP) == ERHAI_BTN_EVENT_NONE);
    assert(erhai_buttons_step(&st, 0U) == ERHAI_BTN_EVENT_NONE);
    assert(erhai_buttons_step(&st, 0U) == ERHAI_BTN_EVENT_NONE);
}

#ifdef UNIXNU_TOML_SRC
static void verify_toml_file(const char *path, const char *expected_default, int64_t expected_timeout, size_t expected_entries)
{
    FILE *fp = fopen(path, "rb");
    assert(fp != NULL);
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    assert(sz > 0);
    fseek(fp, 0, SEEK_SET);
    char *buf = malloc((size_t)sz + 1);
    assert(buf != NULL);
    assert(fread(buf, 1, (size_t)sz, fp) == (size_t)sz);
    buf[sz] = '\0';
    fclose(fp);

    TOML_NODE *root = NULL;
    char err[160] = {0};
    EFI_STATUS st = TomlParse(buf, (UINTN)sz, &root, err, sizeof(err));
    assert(!EFI_ERROR(st) && root != NULL && err[0] == '\0');
    assert(TomlGetInteger(root, "version", 0) == 1);

    TOML_NODE *boot = TomlGet(root, "boot");
    assert(boot != NULL);
    const char *def = TomlGetString(boot, "default", "");
    assert(strcmp(def, expected_default) == 0);
    assert(TomlGetInteger(boot, "timeout", -99) == expected_timeout);
    assert(TomlGetInteger(boot, "fallback_timeout", -99) == 15);

    TOML_NODE *entries = TomlGet(root, "entry");
    assert(entries != NULL && TomlCount(entries) == expected_entries);

    TomlFree(root);
    free(buf);
}
#endif

static void test_installed_os_inventory_and_filtering(void)
{
    /* 1. Probe combinations -> installed-os bitmap. */
    struct boot_os_probe p;
    memset(&p, 0, sizeof(p));
    assert(boot_compute_installed_os(NULL) == 0U);
    assert(boot_compute_installed_os(&p) == 0U);

    /* Android depends solely on Stage 0 have_android flag. */
    p.have_android = 1;
    assert(boot_compute_installed_os(&p) == STAGE0_OS_ANDROID);

    /* macOS counts if any of RAM bundle, BOOT.BIN, or BOOT.PREV.BIN is present. */
    memset(&p, 0, sizeof(p));
    p.has_macos_bin = 1;
    assert(boot_compute_installed_os(&p) == STAGE0_OS_MACOS);
    memset(&p, 0, sizeof(p));
    p.has_macos_prev = 1;
    assert(boot_compute_installed_os(&p) == STAGE0_OS_MACOS);
    memset(&p, 0, sizeof(p));
    p.has_macos_ram = 1;
    assert(boot_compute_installed_os(&p) == STAGE0_OS_MACOS);

    /* Linux requires partition + all 4 files (vmlinuz, initrd, dtb, cmdline); missing any one drops it. */
    memset(&p, 0, sizeof(p));
    p.has_linux_part = p.has_linux_kernel = p.has_linux_initrd = p.has_linux_dtb = p.has_linux_cmdline = 1;
    assert(boot_compute_installed_os(&p) == STAGE0_OS_LINUX);
    for (int drop = 0; drop < 5; ++drop) {
        struct boot_os_probe q = p;
        if (drop == 0) q.has_linux_part = 0;
        if (drop == 1) q.has_linux_kernel = 0;
        if (drop == 2) q.has_linux_initrd = 0;
        if (drop == 3) q.has_linux_dtb = 0;
        if (drop == 4) q.has_linux_cmdline = 0;
        assert(boot_compute_installed_os(&q) == 0U);
    }

    /* All three present. */
    p.have_android = 1;
    p.has_macos_bin = 1;
    assert(boot_compute_installed_os(&p) == STAGE0_OS_ALL_MASK);

    /* 2. Menu filtering and default index adjustment. */
    const char *triple_ids[] = { "macos", "linux", "android", "reset", "shutdown", "fastboot" };
    unsigned keep[6];
    unsigned def = 2U; /* android */
    unsigned n = boot_filter_installed_indices(triple_ids, 6, STAGE0_OS_MACOS | STAGE0_OS_ANDROID, &def, keep);
    assert(n == 5U && def == 1U);
    assert(strcmp(triple_ids[keep[0]], "macos") == 0);
    assert(strcmp(triple_ids[keep[1]], "android") == 0);
    assert(strcmp(triple_ids[keep[2]], "reset") == 0);

    /* Dropped default resets to 0. */
    def = 1U; /* linux */
    n = boot_filter_installed_indices(triple_ids, 6, STAGE0_OS_MACOS | STAGE0_OS_ANDROID, &def, keep);
    assert(n == 5U && def == 0U);

    /* No OS installed leaves only utility actions; auto-target enters terminal. */
    def = 0U;
    n = boot_filter_installed_indices(triple_ids, 6, 0U, &def, keep);
    assert(n == 3U && def == 0U);
    const char *filtered_none[3] = { triple_ids[keep[0]], triple_ids[keep[1]], triple_ids[keep[2]] };
    struct boot_auto_target at = boot_select_auto_target(filtered_none, n, def, 0ULL, NULL, 0, 0U);
    assert(at.kind == BOOT_AUTO_TERMINAL);

    /* Auto-target never selects an OS missing from installed_os even if still listed. */
    at = boot_select_auto_target(triple_ids, 6, 1U, 0ULL, NULL, 0, STAGE0_OS_ANDROID);
    assert(at.kind == BOOT_AUTO_ENTRY && at.entry_index == 2U);

    /* 3. 03:43 incident replay: linux_rootfs partition exists but /boot/erhai is empty.
     *    Linux is absent from the inventory and filtered out of the menu; a one-shot
     *    STAGE0_ID_LINUX request is treated as "not installed" and bounded auto-target
     *    resumes to default macOS. */
    memset(&p, 0, sizeof(p));
    p.have_android   = 1;
    p.has_macos_bin  = 1;
    p.has_linux_part = 1; /* partition present, all 4 files missing */
    stage0_u32 inv = boot_compute_installed_os(&p);
    assert(inv == (STAGE0_OS_MACOS | STAGE0_OS_ANDROID));
    assert(!stage0_os_installed(inv, STAGE0_ID_LINUX));

    def = 0U;
    n = boot_filter_installed_indices(triple_ids, 6, inv, &def, keep);
    assert(n == 5U && def == 0U);
    const char *filtered_ids[6];
    for (unsigned i = 0U; i < n; ++i) {
        filtered_ids[i] = triple_ids[keep[i]];
        assert(strcmp(filtered_ids[i], "linux") != 0);
    }

    struct stage0_record h;
    memset(&h, 0, sizeof(h));
    h.flags  = STAGE0_HF_HAVE_ANDROID | STAGE0_HF_REQ_CLEARED;
    h.target = STAGE0_ID_LINUX;
    struct boot_menu_decision d = boot_apply_handoff_policy_ex(filtered_ids, n, def, 3, &h, 0);
    assert(d.default_index == 0U && d.menu_countdown_sec == -1 && d.notice != NULL);
    assert(strstr(d.notice, "not installed") != NULL);

    at = boot_select_auto_target(filtered_ids, n, d.default_index, 0ULL, &h, 0, inv);
    assert(at.kind == BOOT_AUTO_ENTRY && at.entry_index == 0U);
    assert(strcmp(filtered_ids[at.entry_index], "macos") == 0);
}

static size_t test_rle_decoded_len(const uint8_t *data, uint32_t len)
{
    size_t out = 0;
    uint32_t i = 0;
    while (i < len) {
        uint8_t tag = data[i++];
        if (tag < 0x80U) {
            uint32_t cnt = (uint32_t)tag + 1U;
            assert(i + cnt <= len);
            i += cnt;
            out += cnt;
        } else {
            assert(i < len);
            uint32_t cnt = (uint32_t)(tag - 0x80U) + 2U;
            i += 1U;
            out += cnt;
        }
    }
    return out;
}

static int test_font_has_cp(const PICKER_FONT *font, uint16_t cp)
{
    size_t lo = 0, hi = font->GlyphCount;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2U;
        uint16_t cur = font->Glyphs[mid].Codepoint;
        if (cur == cp) return 1;
        if (cur < cp) lo = mid + 1U;
        else hi = mid;
    }
    return 0;
}

struct mock_sdam_fault {
    stage0_u8 regs[128];
    int       fail_read;
    int       fail_read_at;  /* 1-based read call to fail, 0 = disabled */
    int       fail_write;
    int       fail_write_at; /* 1-based write call to fail, 0 = disabled */
    int       corrupt_write;
    unsigned  reads;
    unsigned  writes;
};

static int fault_sdam_read8(void *ctx, stage0_u8 reg, stage0_u8 *out)
{
    struct mock_sdam_fault *m = (struct mock_sdam_fault *)ctx;
    m->reads++;
    if (m->fail_read || (m->fail_read_at > 0 && (int)m->reads == m->fail_read_at) || reg >= 128U) return -1;
    *out = m->regs[reg];
    return 0;
}

static int fault_sdam_write8(void *ctx, stage0_u8 reg, stage0_u8 val)
{
    struct mock_sdam_fault *m = (struct mock_sdam_fault *)ctx;
    m->writes++;
    if (m->fail_write || (m->fail_write_at > 0 && (int)m->writes == m->fail_write_at) || reg >= 128U) return -1;
    m->regs[reg] = m->corrupt_write ? (stage0_u8)(val ^ 0x55U) : val;
    return 0;
}

static void test_picker_sdam_lang(void)
{
    struct mock_sdam_fault m;
    memset(&m, 0, sizeof(m));
    struct stage0_sdam_io sdam = { fault_sdam_read8, fault_sdam_write8, &m, 0x50U };
    unsigned lang = 99U;

    /* Offset bounds: 0x45..0x7E valid for 2 bytes. */
    assert(!picker_sdam_lang_valid_offset(0x44U));
    assert(picker_sdam_lang_valid_offset(0x45U));
    assert(picker_sdam_lang_valid_offset(0x7EU));
    assert(!picker_sdam_lang_valid_offset(0x7FU));
    assert(picker_sdam_lang_read(&sdam, 0x44U, &lang) == PICKER_SDAM_ERR_IO);
    assert(picker_sdam_lang_write(&sdam, 0x7FU, PICKER_SDAM_LANG_ZH) == PICKER_SDAM_ERR_IO);

    /* Empty slot reads as UNSET (default EN). */
    assert(picker_sdam_lang_read(&sdam, 0x72U, &lang) == 0 && lang == PICKER_SDAM_LANG_UNSET);

    /* Write ZH -> {0x02, 0xFD}, read back ZH. */
    assert(picker_sdam_lang_write(&sdam, 0x72U, PICKER_SDAM_LANG_ZH) == 0);
    assert(m.regs[0x72] == 0x02U && m.regs[0x73] == 0xFDU && m.writes == 2U);
    assert(picker_sdam_lang_read(&sdam, 0x72U, &lang) == 0 && lang == PICKER_SDAM_LANG_ZH);

    /* Re-writing identical language is a no-op (zero SPMI writes). */
    assert(picker_sdam_lang_write(&sdam, 0x72U, PICKER_SDAM_LANG_ZH) == 0);
    assert(m.writes == 2U);

    /* Toggle to EN -> {0x01, 0xFE}, read back EN. */
    assert(picker_sdam_lang_write(&sdam, 0x72U, PICKER_SDAM_LANG_EN) == 0);
    assert(m.regs[0x72] == 0x01U && m.regs[0x73] == 0xFEU && m.writes == 4U);
    assert(picker_sdam_lang_read(&sdam, 0x72U, &lang) == 0 && lang == PICKER_SDAM_LANG_EN);

    /* Invalid enum rejected. */
    assert(picker_sdam_lang_write(&sdam, 0x72U, PICKER_SDAM_LANG_UNSET) == PICKER_SDAM_ERR_IO);
    assert(picker_sdam_lang_write(&sdam, 0x72U, 3U) == PICKER_SDAM_ERR_IO);

    /*
     * Inject an actual fault on the 2nd write8 call inside picker_sdam_lang_write
     * to verify complement-first write ordering (reg+1 written, reg interrupted),
     * safe UNSET decode on read, and clean recovery on the next write.
     */
    m.regs[0x72] = 0x00U;
    m.regs[0x73] = 0x00U;
    m.writes = 0U;
    m.fail_write_at = 2;
    assert(picker_sdam_lang_write(&sdam, 0x72U, PICKER_SDAM_LANG_ZH) == PICKER_SDAM_ERR_IO);
    m.fail_write_at = 0;
    assert(m.regs[0x72] == 0x00U && m.regs[0x73] == 0xFDU);
    assert(picker_sdam_lang_read(&sdam, 0x72U, &lang) == 0 && lang == PICKER_SDAM_LANG_UNSET);
    assert(picker_sdam_lang_write(&sdam, 0x72U, PICKER_SDAM_LANG_ZH) == 0);
    assert(m.regs[0x72] == 0x02U && m.regs[0x73] == 0xFDU);

    /* Interrupt EN transition after reg+1: leaves {0x02, 0xFE}, recovers cleanly. */
    m.writes = 0U;
    m.fail_write_at = 2;
    assert(picker_sdam_lang_write(&sdam, 0x72U, PICKER_SDAM_LANG_EN) == PICKER_SDAM_ERR_IO);
    m.fail_write_at = 0;
    assert(m.regs[0x72] == 0x02U && m.regs[0x73] == 0xFEU);
    assert(picker_sdam_lang_read(&sdam, 0x72U, &lang) == 0 && lang == PICKER_SDAM_LANG_UNSET);
    assert(picker_sdam_lang_write(&sdam, 0x72U, PICKER_SDAM_LANG_EN) == 0);
    assert(m.regs[0x72] == 0x01U && m.regs[0x73] == 0xFEU);

    /* True foreign bytes (including unreachable {0x01,0x00}/{0x02,0x00}) refuse with 0 writes. */
    const stage0_u8 foreign_cases[][2] = {
        { 0x01U, 0x00U },
        { 0x02U, 0x00U },
        { 0xAAU, 0x55U },
        { 0x03U, 0xFCU },
        { 0x00U, 0x01U },
        { 0xFFU, 0xFFU },
        { 0xB1U, 0xB2U },
    };
    for (unsigned i = 0; i < sizeof(foreign_cases) / sizeof(foreign_cases[0]); ++i) {
        unsigned before_writes = m.writes;
        m.regs[0x72] = foreign_cases[i][0];
        m.regs[0x73] = foreign_cases[i][1];
        assert(picker_sdam_lang_read(&sdam, 0x72U, &lang) == 0 && lang == PICKER_SDAM_LANG_UNSET);
        assert(picker_sdam_lang_write(&sdam, 0x72U, PICKER_SDAM_LANG_EN) == PICKER_SDAM_ERR_FOREIGN);
        assert(m.writes == before_writes);
        assert(m.regs[0x72] == foreign_cases[i][0] && m.regs[0x73] == foreign_cases[i][1]);
    }

    /* I/O failure (initial read, write, verification readback) and readback mismatch return -1. */
    m.regs[0x72] = 0x00U;
    m.regs[0x73] = 0x00U;
    m.fail_read = 1;
    assert(picker_sdam_lang_read(&sdam, 0x72U, &lang) == PICKER_SDAM_ERR_IO);
    assert(picker_sdam_lang_write(&sdam, 0x72U, PICKER_SDAM_LANG_ZH) == PICKER_SDAM_ERR_IO);
    m.fail_read = 0;
    m.reads = 0U;
    m.fail_read_at = 3; /* fail verification readback after both writes succeed */
    assert(picker_sdam_lang_write(&sdam, 0x72U, PICKER_SDAM_LANG_ZH) == PICKER_SDAM_ERR_IO);
    m.fail_read_at = 0;
    m.regs[0x72] = 0x00U;
    m.regs[0x73] = 0x00U;
    m.fail_write = 1;
    assert(picker_sdam_lang_write(&sdam, 0x72U, PICKER_SDAM_LANG_ZH) == PICKER_SDAM_ERR_IO);
    m.fail_write = 0;
    m.corrupt_write = 1;
    assert(picker_sdam_lang_write(&sdam, 0x72U, PICKER_SDAM_LANG_ZH) == PICKER_SDAM_ERR_IO);
    m.corrupt_write = 0;
}

static int test_notice_is_mapped(const char *notice)
{
    if (!notice || !notice[0]) return 0;
    for (unsigned n = 0; n < sizeof(gPickerNoticeMap) / sizeof(gPickerNoticeMap[0]); ++n) {
        if (strcmp(notice, gPickerNoticeMap[n].English) == 0) {
            return 1;
        }
    }
    return 0;
}

static void test_picker_assets_and_i18n(void)
{
    /* Verify every OS and utility icon decodes cleanly to exact W*H pixels. */
    for (unsigned i = 0; i < PickerIconCount; ++i) {
        const PICKER_ICON *ic = &gPickerOsIcons[i];
        assert(ic->Width == PICKER_OS_ICON_SIZE && ic->Height == PICKER_OS_ICON_SIZE);
        assert(test_rle_decoded_len(ic->Data, ic->DataLen) == (size_t)ic->Width * ic->Height);
    }
    for (unsigned i = 0; i < PickerUtilCount; ++i) {
        const PICKER_ICON *ic = &gPickerUtilIcons[i];
        assert(ic->Width == PICKER_UTIL_ICON_SIZE && ic->Height == PICKER_UTIL_ICON_SIZE);
        assert(test_rle_decoded_len(ic->Data, ic->DataLen) == (size_t)ic->Width * ic->Height);
    }

    /* Verify both font faces are strictly sorted, bounds-safe, and RLE-valid. */
    const PICKER_FONT *faces[2] = { &gPickerFontLarge, &gPickerFontSmall };
    for (unsigned f = 0; f < 2; ++f) {
        const PICKER_FONT *font = faces[f];
        assert(font->GlyphCount >= 95U);
        for (unsigned g = 0; g < font->GlyphCount; ++g) {
            const PICKER_GLYPH *gl = &font->Glyphs[g];
            if (g > 0) {
                assert(font->Glyphs[g - 1].Codepoint < gl->Codepoint);
            }
            if (gl->Width > 0 && gl->Height > 0) {
                assert((uint64_t)gl->DataOffset + gl->DataLen <= font->DataSize);
                size_t expected_packed = ((size_t)gl->Width * gl->Height + 1U) / 2U;
                assert(test_rle_decoded_len(font->Data + gl->DataOffset, gl->DataLen) == expected_packed);
            }
        }
        /* Full printable ASCII coverage. */
        for (uint16_t cp = 0x20U; cp <= 0x7EU; ++cp) {
            assert(test_font_has_cp(font, cp));
        }
        /* Every codepoint in EN/ZH UI strings and notice translations exists in both faces. */
        for (unsigned l = 0; l < 2; ++l) {
            for (unsigned s = 0; s < PICKER_STR_COUNT; ++s) {
                const CHAR16 *p = PickerStr((PICKER_LANG)l, (PICKER_STR_ID)s);
                for (; *p != 0; ++p) {
                    assert(test_font_has_cp(font, *p));
                }
            }
        }
        for (unsigned n = 0; n < sizeof(gPickerNoticeMap) / sizeof(gPickerNoticeMap[0]); ++n) {
            for (const CHAR16 *p = gPickerNoticeMap[n].Chinese; *p != 0; ++p) {
                assert(test_font_has_cp(font, *p));
            }
        }
    }

    /* Cross-check all 6 BootHandoff.h policy notices against gPickerNoticeMap. */
    assert(test_notice_is_mapped(boot_entry_pause_notice("macos")));
    assert(test_notice_is_mapped(boot_entry_pause_notice("linux")));
    assert(test_notice_is_mapped(boot_entry_pause_notice("other")));
    {
        const char *ids[2] = { "macos", "android" };
        struct stage0_record ho;
        struct boot_menu_decision d;

        memset(&ho, 0, sizeof(ho));
        ho.flags = STAGE0_HF_REQ_CLEAR_ERR;
        d = boot_apply_handoff_policy_ex(ids, 2U, 0U, 3, &ho, 0);
        assert(test_notice_is_mapped(d.notice));

        memset(&ho, 0, sizeof(ho));
        ho.target = STAGE0_ID_LINUX;
        d = boot_apply_handoff_policy_ex(ids, 2U, 0U, 3, &ho, 0);
        assert(test_notice_is_mapped(d.notice));

        memset(&ho, 0, sizeof(ho));
        ho.attempts[STAGE0_ATTEMPT_BOOT_BIN] = BOOT_GUARD_PAUSE_ATTEMPTS;
        d = boot_apply_handoff_policy_ex(ids, 2U, 0U, 3, &ho, 1);
        assert(test_notice_is_mapped(d.notice));
    }
}

int main(int argc, char **argv)
{
    test_handoff_menu_policy();
    test_incident_replay_and_failure_fallback();
    test_launcher_and_darwin_fallback_guard();
    test_terminal_and_launcher_outcomes();
    test_erhai_buttons_logic();
    test_installed_os_inventory_and_filtering();
    test_picker_sdam_lang();
    test_picker_assets_and_i18n();

#ifdef UNIXNU_TOML_SRC
    if (argc == 5) {
        verify_toml_file(argv[1], "macos", 0, 4);
        verify_toml_file(argv[2], "macos", 3, 5);
        verify_toml_file(argv[3], "macos", 3, 5);
        verify_toml_file(argv[4], "macos", 3, 6);
    }
#else
    (void)argc;
    (void)argv;
#endif
    return 0;
}
