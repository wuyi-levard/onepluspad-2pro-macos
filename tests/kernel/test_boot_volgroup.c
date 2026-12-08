// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host behavioural tests for paired boot volume-group attribution policy.

#include <assert.h>
#include <stddef.h>
#include <stdint.h>

#include "k27_volgroup_policy.h"
#include "k27_apfs_volgroup_policy.h"

/* Flag bit values matching XNU bsd/sys/mount.h and bsd/sys/mount_internal.h. */
#define TEST_MNT_RDONLY          0x00000001u
#define TEST_MNT_UNION           0x00000020u
#define TEST_MNT_LOCAL           0x00001000u
#define TEST_MNT_ROOTFS          0x00004000u
#define TEST_MNTK_SYSTEM         0x00000040u
#define TEST_MNTK_SYSTEMDATA     0x08000000u

static void
test_volattr_mountflags_and_volgroup_cap(void)
{
	/* Upper SystemOS root mount: raw mnt_flag lacks MNT_ROOTFS, visflags supplies it. */
	uint32_t upper_raw = TEST_MNT_RDONLY | TEST_MNT_LOCAL | TEST_MNT_UNION;
	uint32_t upper_vis = TEST_MNT_RDONLY | TEST_MNT_LOCAL | TEST_MNT_ROOTFS;
	uint32_t out_flags = k27_volattr_mountflags(upper_raw, upper_vis, TEST_MNT_ROOTFS);
	assert((out_flags & TEST_MNT_ROOTFS) != 0);
	assert((out_flags & TEST_MNT_UNION) != 0); /* Only MNT_ROOTFS is ORed in, preserving other flags. */
	assert(k27_volattr_has_boot_volgroup(TEST_MNTK_SYSTEM, upper_vis,
	    TEST_MNT_ROOTFS, TEST_MNTK_SYSTEM, TEST_MNTK_SYSTEMDATA));

	/* Lower sealed-OS root mount: has MNT_ROOTFS and MNTK_SYSTEM. */
	uint32_t lower_flags = TEST_MNT_RDONLY | TEST_MNT_LOCAL | TEST_MNT_ROOTFS;
	assert(k27_volattr_mountflags(lower_flags, lower_flags, TEST_MNT_ROOTFS) == lower_flags);
	assert(k27_volattr_has_boot_volgroup(TEST_MNTK_SYSTEM, lower_flags,
	    TEST_MNT_ROOTFS, TEST_MNTK_SYSTEM, TEST_MNTK_SYSTEMDATA));

	/* Paired Data volume: has MNTK_SYSTEM | MNTK_SYSTEMDATA without MNT_ROOTFS. */
	uint32_t data_flags = TEST_MNT_LOCAL;
	assert((k27_volattr_mountflags(data_flags, data_flags, TEST_MNT_ROOTFS) & TEST_MNT_ROOTFS) == 0);
	assert(k27_volattr_has_boot_volgroup(TEST_MNTK_SYSTEM | TEST_MNTK_SYSTEMDATA, data_flags,
	    TEST_MNT_ROOTFS, TEST_MNTK_SYSTEM, TEST_MNTK_SYSTEMDATA));

	/* Non-root system mounts (e.g. devfs / VM with MNTK_SYSTEM alone) must NOT advertise VOL_GROUPS. */
	assert(!k27_volattr_has_boot_volgroup(TEST_MNTK_SYSTEM, TEST_MNT_LOCAL,
	    TEST_MNT_ROOTFS, TEST_MNTK_SYSTEM, TEST_MNTK_SYSTEMDATA));

	/* Root mount without MNTK_SYSTEM (before Data pairing) must NOT advertise VOL_GROUPS. */
	assert(!k27_volattr_has_boot_volgroup(0, upper_vis,
	    TEST_MNT_ROOTFS, TEST_MNTK_SYSTEM, TEST_MNTK_SYSTEMDATA));

	/* Ordinary external/DMG APFS volumes must NOT advertise VOL_GROUPS. */
	assert(!k27_volattr_has_boot_volgroup(0, TEST_MNT_LOCAL,
	    TEST_MNT_ROOTFS, TEST_MNTK_SYSTEM, TEST_MNTK_SYSTEMDATA));
}

static void
test_apfs_volgroup_pairing_guards(void)
{
	const char *sys_uuid = "8846FE78-2910-4297-AF97-D59BB6F8FC16";
	const char *data_uuid = "8748FE31-7E7F-4BFA-A7E2-7A4F5E14D0F6";

	/* Pairing requires two distinct, non-empty, non-nil UUIDs. */
	assert(k27_apfs_can_pair_uuids(sys_uuid, data_uuid));
	assert(!k27_apfs_can_pair_uuids(NULL, data_uuid));
	assert(!k27_apfs_can_pair_uuids(sys_uuid, NULL));
	assert(!k27_apfs_can_pair_uuids("", data_uuid));
	assert(!k27_apfs_can_pair_uuids(sys_uuid, ""));
	assert(!k27_apfs_can_pair_uuids(K27_APFS_NIL_UUID, data_uuid));
	assert(!k27_apfs_can_pair_uuids(sys_uuid, K27_APFS_NIL_UUID));
	assert(!k27_apfs_can_pair_uuids(data_uuid, data_uuid));

	/* RoleValue non-overwrite guard: write only when absent or 0 (NONE). */
	assert(k27_apfs_should_set_role(0, 0));
	assert(k27_apfs_should_set_role(1, K27_APFS_VOL_ROLE_NONE));
	assert(!k27_apfs_should_set_role(1, K27_APFS_VOL_ROLE_SYSTEM));
	assert(!k27_apfs_should_set_role(1, K27_APFS_VOL_ROLE_DATA));

	/* VolGroupUUID non-overwrite guard: write only when absent, empty, or nil UUID. */
	assert(k27_apfs_should_set_volgroup_uuid(NULL));
	assert(k27_apfs_should_set_volgroup_uuid(""));
	assert(k27_apfs_should_set_volgroup_uuid(K27_APFS_NIL_UUID));
	assert(!k27_apfs_should_set_volgroup_uuid(data_uuid));
}

static void
test_volgroup_volfs_dispatch(void)
{
	const int sys_id = 16777221;
	const int data_id = 16777224;
	const int other_id = 788529160;
	const uint64_t sys_font_ino = 1152921500311915982ULL;
	const uint64_t data_font_ino = 482688ULL;

	/* Pairing requires two distinct, non-zero volfs IDs. */
	assert(k27_volgroup_can_pair_volfsids(sys_id, data_id));
	assert(!k27_volgroup_can_pair_volfsids(0, data_id));
	assert(!k27_volgroup_can_pair_volfsids(sys_id, 0));
	assert(!k27_volgroup_can_pair_volfsids(sys_id, sys_id));

	/* Pre-lookup redirect: ino 2 on Data (!realfsid) resolves to System root '/'. */
	assert(k27_volgroup_redirect_volfsid(data_id, 2ULL, 0, sys_id, data_id) == sys_id);
	/* FSOPT_ISREALFSID (realfsid != 0) must stay on Data ('/System/Volumes/Data'). */
	assert(k27_volgroup_redirect_volfsid(data_id, 2ULL, 1, sys_id, data_id) == 0);
	/* System root ino 2, non-root inodes, unrelated mounts, or unpaired state stay put. */
	assert(k27_volgroup_redirect_volfsid(sys_id, 2ULL, 0, sys_id, data_id) == 0);
	assert(k27_volgroup_redirect_volfsid(data_id, sys_font_ino, 0, sys_id, data_id) == 0);
	assert(k27_volgroup_redirect_volfsid(data_id, data_font_ino, 0, sys_id, data_id) == 0);
	assert(k27_volgroup_redirect_volfsid(other_id, 2ULL, 0, sys_id, data_id) == 0);
	assert(k27_volgroup_redirect_volfsid(data_id, 2ULL, 0, 0, data_id) == 0);

	/* Post-ENOENT peer fallback: cross once between Data and System when !realfsid. */
	assert(k27_volgroup_fallback_volfsid(data_id, K27_APFS_SYSTEM_OBJ_ID_MARK, 0, 0, sys_id, data_id) == sys_id);
	assert(k27_volgroup_fallback_volfsid(sys_id, K27_APFS_MIN_USER_INO_NUM, 0, 0, sys_id, data_id) == data_id);
	/* Never loop after already crossing once. */
	assert(k27_volgroup_fallback_volfsid(data_id, 0, 0, 1, sys_id, data_id) == 0);
	assert(k27_volgroup_fallback_volfsid(sys_id, 0, 0, 1, sys_id, data_id) == 0);
	/* Never cross volumes under FSOPT_ISREALFSID. */
	assert(k27_volgroup_fallback_volfsid(data_id, 1, 0, 0, sys_id, data_id) == 0);
	assert(k27_volgroup_fallback_volfsid(sys_id, 1, 0, 0, sys_id, data_id) == 0);
	/* Never affect unrelated mounts or unpaired boot state. */
	assert(k27_volgroup_fallback_volfsid(other_id, 0, 0, 0, sys_id, data_id) == 0);
	assert(k27_volgroup_fallback_volfsid(data_id, 0, 0, 0, 0, 0) == 0);

	/* Namespace filtering: System volume inodes (>= 0x0FFFFFFF00000000) only fall back to System. */
	assert(k27_volgroup_fallback_volfsid(data_id, 0x0FFFFFFF00008DCEULL, 0, 0, sys_id, data_id) == sys_id);
	assert(k27_volgroup_fallback_volfsid(sys_id, 0x0FFFFFFF00008DCEULL, 0, 0, sys_id, data_id) == 0);
	/* Data volume inodes (>= 16 && < 0x0FFFFFFF00000000) only fall back to Data. */
	assert(k27_volgroup_fallback_volfsid(sys_id, 482688ULL, 0, 0, sys_id, data_id) == data_id);
	assert(k27_volgroup_fallback_volfsid(data_id, 482688ULL, 0, 0, sys_id, data_id) == 0);
	/* Reserved inodes must NOT fall back (they belong to the current volume). */
	assert(k27_volgroup_fallback_volfsid(data_id, 2ULL, 0, 0, sys_id, data_id) == 0);
	assert(k27_volgroup_fallback_volfsid(sys_id, 3ULL, 0, 0, sys_id, data_id) == 0);
}

int
main(void)
{
	test_volattr_mountflags_and_volgroup_cap();
	test_apfs_volgroup_pairing_guards();
	test_volgroup_volfs_dispatch();
	return 0;
}
