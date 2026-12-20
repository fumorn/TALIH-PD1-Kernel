#define SUSFS_MAGIC 0xFAFAFAFA

#ifndef KSU_SUSFS_DEF_H
#define KSU_SUSFS_DEF_H

#include <linux/bits.h>

/********/
/* ENUM */
/********/
/* shared with userspace ksu_susfs tool */
#define CMD_SUSFS_ADD_SUS_PATH 0x55550
#define CMD_SUSFS_ADD_SUS_MOUNT 0x55560
#define CMD_SUSFS_ADD_SUS_KSTAT 0x55570
#define CMD_SUSFS_UPDATE_SUS_KSTAT 0x55571
#define CMD_SUSFS_ADD_SUS_KSTAT_STATICALLY 0x55572
#define CMD_SUSFS_ADD_TRY_UMOUNT 0x55580
#define CMD_SUSFS_SET_UNAME 0x55590
#define CMD_SUSFS_ENABLE_LOG 0x555a0
#define CMD_SUSFS_SET_CMDLINE_OR_BOOTCONFIG 0x555b0
#define CMD_SUSFS_ADD_OPEN_REDIRECT 0x555c0
#define CMD_SUSFS_RUN_UMOUNT_FOR_CURRENT_MNT_NS 0x555d0
#define CMD_SUSFS_SHOW_VERSION 0x555e1
#define CMD_SUSFS_SHOW_ENABLED_FEATURES 0x555e2
#define CMD_SUSFS_SHOW_VARIANT 0x555e3
#define CMD_SUSFS_SHOW_SUS_SU_WORKING_MODE 0x555e4
#define CMD_SUSFS_IS_SUS_SU_READY 0x555f0
#define CMD_SUSFS_SUS_SU 0x60000

#define SUSFS_MAX_LEN_PATHNAME 256 // 256 should address many paths already unless you are doing some strange experimental stuff, then set your own desired length
#define SUSFS_FAKE_CMDLINE_OR_BOOTCONFIG_SIZE 4096

#define TRY_UMOUNT_DEFAULT 0 /* used by susfs_try_umount() */
#define TRY_UMOUNT_DETACH 1 /* used by susfs_try_umount() */

#define SUS_SU_DISABLED 0
#define SUS_SU_WITH_OVERLAY 1 /* deprecated */
#define SUS_SU_WITH_HOOKS 2

#define DEFAULT_SUS_MNT_ID 100000 /* used by mount->mnt_id */
#define DEFAULT_SUS_MNT_ID_FOR_KSU_PROC_UNSHARE 1000000 /* used by vfsmount->susfs_mnt_id_backup */
#define DEFAULT_SUS_MNT_GROUP_ID 1000 /* used by mount->mnt_group_id */

/*
 * Flags live in inode->i_mapping->flags, as an `unsigned long', rather than in
 * inode->i_state.
 *
 * inode->i_state is the VFS lifetime/dirty state and is rebuilt from scratch
 * whenever an inode is allocated, and FUSE in particular keeps its own state
 * in the embedded struct inode of fs/fuse/fuse_i.h:struct fuse_inode. Writing
 * our bits there would be neither safe nor visible through a FUSE lookup.
 * address_space->flags is per-mapping, survives for as long as the inode is
 * hashed, and is the same place v2.4.0 uses.
 *
 * On 4.14 enum mapping_flags in include/linux/pagemap.h only occupies bits
 * 0..5, so 33..39 are free. The numbers match v2.4.0 so the two can be read
 * side by side.
 *
 * mount->mnt.susfs_mnt_id_backup => storing original mnt_id of normal mounts or custom sus mnt_id of sus mounts
 * task_struct->susfs_last_fake_mnt_id => storing last valid fake mnt_id
 * task_struct->susfs_task_state => storing flag 'TASK_STRUCT_'
 */

#define AS_FLAGS_SUS_PATH        33
#define AS_FLAGS_SUS_MOUNT       34
#define AS_FLAGS_SUS_KSTAT       35
#define AS_FLAGS_OPEN_REDIRECT   36
#define AS_FLAGS_SUS_MAP         39

#define TASK_STRUCT_NON_ROOT_USER_APP_PROC BIT(24)

#ifdef CONFIG_KSU_SUSFS_SUS_MOUNT
#include <linux/jump_label.h>
extern struct static_key_true susfs_is_hide_sus_mnts_for_non_su_procs_enabled;
extern bool susfs_is_current_ksu_domain(void);
#endif

/*
 * Whether SUS_PATH / SUS_KSTAT hiding applies to the current task.
 *
 * Hiding is scoped by the live uid, not by TASK_STRUCT_NON_ROOT_USER_APP_PROC:
 * a process that switches to an app uid without exec'ing (setuid/run-as and
 * similar) never gets that flag and would otherwise bypass every check. Every
 * uid >= 10000 is an app uid on Android, including secondary users and
 * isolated processes.
 *
 * SystemUI must keep reading the ROM's own permission XML:
 *
 *   /system/system_ext/etc/permissions/LineageParts.xml
 *   /system/system_ext/etc/permissions/LineageSettingsProvider.xml
 *
 * Otherwise lineageglobalactions never registers on the binder and every
 * construction of GlobalActionsDialogLite throws, which took SystemUI down
 * 175 times. The filter compares the appId (uid % 100000), so SystemUI and
 * uid 1000 are exempt on every user, not only on user 0.
 *
 * Scope note: only the inode-hiding path is filtered. ksu_handle_umount_from_zygote()
 * still runs for these uids, because hiding the KernelSU mounts from SystemUI
 * is still wanted; it is reading the ROM's own permission XML that must work.
 */
struct susfs_uid_filter_entry {
	uid_t start;
	uid_t end;
};

#define SUSFS_UID_FILTER_MAX 32
extern struct susfs_uid_filter_entry susfs_uid_filter[SUSFS_UID_FILTER_MAX];
extern int susfs_uid_filter_count;

static inline bool susfs_uid_is_hidden_uid(uid_t uid)
{
	uid_t appid = uid % 100000;
	int i;

	for (i = 0; i < susfs_uid_filter_count; i++) {
		if (appid >= susfs_uid_filter[i].start && appid <= susfs_uid_filter[i].end)
			return true;
	}
	return false;
}

/*
 * Hiding applies to every app process, whether or not KernelSU authorized it.
 *
 * The live uid is the only test. TASK_STRUCT_NON_ROOT_USER_APP_PROC is set at
 * execve() time and is never cleared, so a process that starts as an app and
 * raises its credentials to root keeps it forever; requiring it also lets a
 * process that becomes an app uid without a fresh execve() escape the hiding.
 *
 * The uid >= 10000 test is what keeps root and the system services out of this.
 * It is deliberately the only exemption: an allowlisted app still counts as an
 * app here. Granting root access says the user trusts that app to run privileged
 * commands, not that the app may enumerate which root tooling is installed, and
 * a detector that happens to sit on the allowlist would otherwise read every
 * registered path. susfs_uid_filter covers the system uids that must read the
 * ROM's own files.
 */
#define SUSFS_HIDE_APPLIES() \
	(unlikely(current_uid().val >= 10000) && \
	 !susfs_uid_is_hidden_uid(current_uid().val))

#define SUSFS_IS_INODE_SUS_MAP(inode) \
	unlikely(inode && inode->i_mapping && \
		 test_bit(AS_FLAGS_SUS_MAP, &inode->i_mapping->flags))

#define SUSFS_ENABLED_FEATURES_SIZE 8192
#define MAGIC_MOUNT_WORKDIR "/debug_ramdisk/workdir"
#define DATA_ADB_UMOUNT_FOR_ZYGOTE_SYSTEM_PROCESS "/data/adb/susfs_umount_for_zygote_system_process"
#define DATA_ADB_NO_AUTO_ADD_SUS_BIND_MOUNT "/data/adb/susfs_no_auto_add_sus_bind_mount"
#define DATA_ADB_NO_AUTO_ADD_SUS_KSU_DEFAULT_MOUNT "/data/adb/susfs_no_auto_add_sus_ksu_default_mount"
#define DATA_ADB_NO_AUTO_ADD_TRY_UMOUNT_FOR_BIND_MOUNT "/data/adb/susfs_no_auto_add_try_umount_for_bind_mount"

#endif // #ifndef KSU_SUSFS_DEF_H

/* added for ReSukiSU main dispatch */
#define CMD_SUSFS_SET_ANDROID_DATA_ROOT_PATH 0x55551
#define CMD_SUSFS_SET_SDCARD_ROOT_PATH 0x55552
#define CMD_SUSFS_ADD_SUS_PATH_LOOP 0x55553
#define CMD_SUSFS_HIDE_SUS_MNTS_FOR_NON_SU_PROCS 0x55561
#define CMD_SUSFS_UMOUNT_FOR_ZYGOTE_ISO_SERVICE 0x55562
#define CMD_SUSFS_ENABLE_AVC_LOG_SPOOFING 0x60010
#define CMD_SUSFS_ADD_SUS_MAP 0x60020

/*
 * Reverse-direction OPEN_REDIRECT lookups. Declared here for the same reason
 * as susfs_is_inode_sus_path(): fs/namei.c and fs/proc/task_mmu.c include only
 * susfs_def.h.
 */
#ifdef CONFIG_KSU_SUSFS_OPEN_REDIRECT
struct inode;
int susfs_open_redirect_spoof_readlink(struct inode *inode, char __user *buffer,
				       int buflen);
int susfs_open_redirect_spoof_show_map_vma(struct inode *inode, const char **out_name);
#endif
