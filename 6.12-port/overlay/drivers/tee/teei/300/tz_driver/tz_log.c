// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2015-2019, MICROTRUST Incorporated
 * Copyright (C) 2015 Google, Inc.
 *
 */

#define IMSG_TAG "[tz_log]"
#include <imsg_log.h>

#include <linux/platform_device.h>
#include <linux/notifier.h>
#include <linux/panic_notifier.h>
#include <linux/slab.h>
#include <linux/mm.h>
#include <linux/log2.h>
#include <asm/page.h>
#include <linux/debugfs.h>
#include <linux/seq_file.h>
#include <linux/workqueue.h>
#include <linux/jiffies.h>
#include <linux/io.h>
#include <linux/ktime.h>
#include <linux/string.h>

#include <teei_client_main.h>
#ifdef CONFIG_MTK_TEE_SANITY
#include <tee_sanity.h>
#endif
#include "tz_log.h"

#include "log_perf.h"

struct tz_log_state *g_tz_log_state;

extern int teei_fixed_addr;
extern u64 teei_diag_vfs_pa;

#define TEEI_FIXED_TLOG_PA	0xbfc40000UL

#ifdef CONFIG_MICROTRUST_TZ_LOG
static struct completion teei_log_comp;

int init_tlog_comp_fn(void)
{
	init_completion(&teei_log_comp);

	return 0;
}

void teei_notify_log_fn(void)
{
	complete(&teei_log_comp);
}
#endif

static int teei_dump_count;

u64 teei_diag_smc_ns;

#define TEEI_ATF_LOG_PA		0xbfe00000ULL
#define TEEI_ATF_LOG_SIZE	0x40000
#define TEEI_TLOG_PRINT_MAX	32768

static struct delayed_work teei_dump_work;
static u32 teei_printed_end;
static u32 teei_printed_total;
static u32 teei_atf_end;
static u64 teei_atf_hash;
static bool teei_atf_hash_valid;
static void *teei_atf_map;
static int teei_atf_printed;
static bool teei_atf_map_tried;

static u64 teei_hash_bytes(const void *p, size_t len)
{
	const u8 *b = p;
	u64 h = 1469598103934665603ULL;
	size_t i;

	for (i = 0; i < len; i++) {
		h ^= b[i];
		h *= 1099511628211ULL;
	}
	return h;
}

static void teei_print_block(const char *tag, const u8 *buf, int len)
{
	char line[201];
	int i, n = 0;

	for (i = 0; i < len; i++) {
		u8 c = buf[i];

		if (c == '\n') {
			line[n] = '\0';
			if (n)
				pr_err("[%s] %s\n", tag, line);
			n = 0;
			continue;
		}
		if (c == '\r')
			continue;
		line[n++] = (c >= 0x20 && c < 0x7e) ? c : '.';
		if (n == 200) {
			line[n] = '\0';
			pr_err("[%s] %s\n", tag, line);
			n = 0;
		}
	}
	if (n) {
		line[n] = '\0';
		pr_err("[%s] %s\n", tag, line);
	}
}

static void teei_dump_atf(void)
{
	u8 *p;
	u32 end;
	u64 h;

	if (!teei_atf_map) {
		if (teei_atf_map_tried)
			return;
		teei_atf_map_tried = true;
		teei_atf_map = memremap(TEEI_ATF_LOG_PA, TEEI_ATF_LOG_SIZE,
					 MEMREMAP_WB);
		pr_err("[612_atf] memremap 0x%llx -> %px\n",
			TEEI_ATF_LOG_PA, teei_atf_map);
		if (!teei_atf_map)
			return;
	}
	p = teei_atf_map;
	h = teei_hash_bytes(p, TEEI_ATF_LOG_SIZE);
	if (teei_atf_hash_valid && h == teei_atf_hash)
		return;
	teei_atf_hash = h;
	teei_atf_hash_valid = true;
	end = TEEI_ATF_LOG_SIZE;
	while (end > 0 && p[end - 1] == 0)
		end--;
	pr_err("[612_atf] changed t=%dms end=0x%x hash=0x%llx\n",
		teei_dump_count, end, h);
	if (end > teei_atf_end && teei_atf_printed < 8000) {
		u32 start = teei_atf_end;
		u32 n;

		if (end - start > 1200)
			start = end - 1200;
		n = end - start;
		teei_print_block("612_atf", p + start, n);
		teei_atf_printed += n;
		teei_atf_end = end;
	}
}

static void teei_dump_log_now(void)
{
	struct tz_log_state *s = g_tz_log_state;

	if (s && s->log) {
		struct log_rb *log = s->log;
		u8 *base = (u8 *)log;
		u32 put = READ_ONCE(log->put);
		u32 alloc = READ_ONCE(log->alloc);
		u32 sz = READ_ONCE(log->sz);
		u32 end = TZ_LOG_SIZE;
		u32 vfs_nz = 0;
		u64 vfs_h = 0;
		long long t = -1;

		if (teei_diag_smc_ns)
			t = (ktime_get_ns() - teei_diag_smc_ns) / 1000000LL;
		while (end > 0 && base[end - 1] == 0)
			end--;
		if (teei_diag_vfs_pa) {
			u8 *vp = phys_to_virt(teei_diag_vfs_pa);
			int k;

			for (k = 0; k < 4096; k++) {
				if (vp[k])
					vfs_nz++;
			}
			vfs_h = teei_hash_bytes(vp, 4096);
		}
		if (teei_dump_count < 120 || end != teei_printed_end)
			pr_err("[612_tee] t=%lldms p=%d put=0x%x alloc=0x%x sz=0x%x end=0x%x vfs_nz=%u vfs_h=0x%llx\n",
			       t, teei_dump_count, put, alloc, sz, end,
			       vfs_nz, vfs_h);
		if (end > teei_printed_end &&
		    teei_printed_total < TEEI_TLOG_PRINT_MAX) {
			u32 start = teei_printed_end;
			u32 n = end - start;

			if (n > 4000)
				n = 4000;
			if (teei_printed_total + n > TEEI_TLOG_PRINT_MAX)
				n = TEEI_TLOG_PRINT_MAX - teei_printed_total;
			teei_print_block("612_tee", base + start, n);
			teei_printed_total += n;
			teei_printed_end = start + n;
		}
	}
	teei_dump_atf();
}

static void teei_dump_work_fn(struct work_struct *work)
{
	teei_dump_log_now();
	teei_dump_count++;
	if (teei_dump_count < 600)
		schedule_delayed_work(&teei_dump_work, msecs_to_jiffies(5));
}

void teei_start_log_dump_timer(void)
{
	teei_dump_count = 0;
	teei_printed_end = 0;
	teei_printed_total = 0;
	teei_atf_end = 0;
	teei_atf_hash_valid = false;
	teei_atf_printed = 0;
	teei_atf_map_tried = false;
	INIT_DELAYED_WORK(&teei_dump_work, teei_dump_work_fn);
	schedule_delayed_work(&teei_dump_work, msecs_to_jiffies(5));
}

static int __tz_driver_read_logs(struct tz_log_state *s, char *buffer,
				uint32_t get, unsigned int cnt)
{
	struct log_rb *log = s->log;
	int i = 0;
	size_t mask = log->sz - 1;

	for (i = 0; i < cnt;)
		buffer[i++] = log->data[get++ & mask];

	return i;
}

int tz_driver_read_logs(char *buffer, unsigned long count)
{
	struct tz_log_state *local_s = NULL;
	uint32_t get = 0;
	uint32_t put = 0;
	uint32_t alloc = 0;
	int read_chars = 0;
	struct log_rb *log = NULL;
	unsigned int real_cnt = 0;

	local_s = g_tz_log_state;
	log = local_s->log;

	get = local_s->read_get;
	put = log->put;

	if (put != get) {

		alloc = log->alloc;

		if ((alloc - get) > log->sz) {
			IMSG_INFO("log overflow.\n");
			get = alloc - log->sz;
		}

		if ((put - get) > (unsigned int)count)
			real_cnt = (unsigned int)count;
		else
			real_cnt = put - get;

		read_chars = __tz_driver_read_logs(local_s,
					buffer, get, real_cnt);

		get += read_chars;
	}

	local_s->read_get = get;
	return read_chars;

}

#ifdef CONFIG_MICROTRUST_TZ_LOG
int teei_log_fn(void *work)
{
	int retVal = 0;
	struct tz_log_state *s;
	unsigned long flags;

	s = g_tz_log_state;

	while (1) {
		retVal = wait_for_completion_interruptible(&teei_log_comp);
		if (retVal != 0)
			continue;
		spin_lock_irqsave(&s->lock, flags);
		spin_unlock_irqrestore(&s->lock, flags);
	}

	return NOTIFY_OK;
}
#endif

static int tz_log_panic_notify(struct notifier_block *nb,
				   unsigned long action, void *data)
{
#if 0
	struct tz_log_state *s;

	/*
	 * Don't grab the spin lock to hold up the panic notifier, even
	 * though this is racy.
	 */
	s = container_of(nb, struct tz_log_state, panic_notifier);
	IMSG_INFO("tz log panic notifier\n");
	tz_driver_dump_logs(s);
#endif
	return NOTIFY_OK;
}

#ifdef ENABLED_TEEI_BOOT_LOG
static struct tz_log_state *get_tz_log_state(void)
{
	struct tz_driver_state *drv_state = get_tz_drv_state();
	struct platform_device *pdev = drv_state->tz_log_pdev;

	return pdev->dev.platform_data;
}

static void *boot_log_seq_start(struct seq_file *f, loff_t *pos)
{
	struct tz_log_state *s = get_tz_log_state();
	struct boot_log_rb *log = s->boot_log;

	if (*pos >= log->put)
		return NULL;

	return (void *)log;
}

static void *boot_log_seq_next(struct seq_file *f, void *v, loff_t *pos)
{
	struct boot_log_rb *log = v;

	if (*pos >= log->put)
		return NULL;

	*pos = log->get;
	return v;
}

static void boot_log_seq_stop(struct seq_file *f, void *v)
{
}

static int boot_log_read_line(struct boot_log_rb *log, char *out)
{
	int put = log->put;
	int get = log->get;
	int i;
	char c = '\0';
	size_t max_to_read = min((size_t)(put - get),
				(size_t)TZ_LINE_BUFFER_SIZE - 1);

	size_t mask = log->sz - 1;

	for (i = 0; i < max_to_read && c != '\n';)
		out[i++] = c = log->data[get++ & mask];
	out[i] = '\0';

	return i;
}

static int boot_log_seq_show(struct seq_file *f, void *v)
{
	struct boot_log_rb *log = v;
	char line_buffer[TZ_LINE_BUFFER_SIZE];
	uint32_t read_chars;

	read_chars = boot_log_read_line(log, line_buffer);

	if (read_chars) {
		seq_printf(f, "%s", line_buffer);
		log->get += read_chars;
	}

	return 0;
}

static const struct seq_operations boot_log_seq_ops = {
	.start = boot_log_seq_start,
	.next = boot_log_seq_next,
	.stop = boot_log_seq_stop,
	.show = boot_log_seq_show
};

static int boot_log_open(struct inode *inode, struct file *file)
{
	struct tz_log_state *s = get_tz_log_state();
	struct boot_log_rb *log = s->boot_log;

	log->get = 0;

	return seq_open(file, &boot_log_seq_ops);
};

static const struct file_operations boot_log_fops = {
	.open = boot_log_open,
	.read = seq_read,
	.llseek = seq_lseek,
	.release = seq_release
};

static struct dentry *root_entry;
static int tz_log_debugfs_init(void)
{
	root_entry = debugfs_create_dir("tz_log", NULL);
	if (!root_entry) {
		IMSG_WARN("Can not create tz_log debugfs\n");
		return -1;
	}

	debugfs_create_file("boot_log", 0444, root_entry, NULL, &boot_log_fops);

	return 0;
}


#endif

int tz_log_probe(struct platform_device *pdev)
{
	struct tz_log_state *s;
	int result;

	IMSG_DEBUG("%s\n", __func__);

	s = kzalloc(sizeof(*s), GFP_KERNEL);
	if (!s) {
		result = -ENOMEM;
		goto error_alloc_state;
	}

	g_tz_log_state = s;

	spin_lock_init(&s->lock);
	s->dev = &pdev->dev;
	s->get = 0;
	s->read_get = 0;
	if (teei_fixed_addr) {
		s->log = (struct log_rb *)phys_to_virt(TEEI_FIXED_TLOG_PA);
		s->log_pages = virt_to_page(phys_to_virt(TEEI_FIXED_TLOG_PA));
		memset(s->log, 0, TZ_LOG_SIZE);
	} else {
		s->log_pages = alloc_pages(GFP_KERNEL | __GFP_ZERO | GFP_DMA,
					   get_order(TZ_LOG_SIZE));
		if (!s->log_pages) {
			result = -ENOMEM;
			goto error_alloc_log;
		}
		s->log = page_address(s->log_pages);
	}

	s->boot_log_pages = alloc_pages(GFP_KERNEL | __GFP_ZERO | GFP_DMA,
				   get_order(TZ_LOG_SIZE));
	if (!s->boot_log_pages) {
		result = -ENOMEM;
		goto error_alloc_boot_log;
	}
	s->boot_log = page_address(s->boot_log_pages);

	s->boot_log->put = 0;
	s->boot_log->sz = rounddown_pow_of_two(
				TZ_LOG_SIZE - sizeof(struct boot_log_rb));

	s->panic_notifier.notifier_call = tz_log_panic_notify;
	result = atomic_notifier_chain_register(&panic_notifier_list,
						&s->panic_notifier);
	if (result < 0) {
		IMSG_ERROR("failed to register panic notifier\n");
		goto error_panic_notifier;
	}
	platform_device_add_data(pdev, s, sizeof(struct tz_log_state));

#ifdef ENABLED_TEEI_BOOT_LOG
	tz_log_debugfs_init();
#endif

	return 0;

error_panic_notifier:
	__free_pages(s->boot_log_pages, get_order(TZ_LOG_SIZE));
error_alloc_boot_log:
	if (!teei_fixed_addr)
		__free_pages(s->log_pages, get_order(TZ_LOG_SIZE));
error_alloc_log:
	kfree(s);
	g_tz_log_state = NULL;
error_alloc_state:
	return result;
}

int tz_log_remove(struct platform_device *pdev)
{
	struct tz_log_state *s = dev_get_platdata(&pdev->dev);

	IMSG_DEBUG("%s\n", __func__);

	atomic_notifier_chain_unregister(&panic_notifier_list,
					 &s->panic_notifier);

	if (!teei_fixed_addr)
		__free_pages(s->log_pages, get_order(TZ_LOG_SIZE));
	__free_pages(s->boot_log_pages, get_order(TZ_LOG_SIZE));
	kfree(s);
	g_tz_log_state = NULL;

	return 0;
}
