#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/printk.h>
#include <linux/proc_fs.h>
#include <linux/uaccess.h>
#include <linux/version.h>
#include <linux/timekeeping.h>
#include <linux/time.h>

#define PROCFS_NAME "tsulab"
#define TOMSK_UTC_OFFSET (7 * 3600)

static struct proc_dir_entry *proc_file;

static ssize_t procfile_read(struct file *file, char __user *buffer,
			     size_t buffer_length, loff_t *offset)
{
	char message[128];
	int msg_len;
	size_t length;
	time64_t now;
	time64_t next_new_year;
	s64 diff;
	struct tm tm_now;
	long long days, hours, minutes, seconds;

	if (*offset != 0)
		return 0;

	now = ktime_get_real_seconds();
	time64_to_tm(now, TOMSK_UTC_OFFSET, &tm_now);

	next_new_year = mktime64(tm_now.tm_year + 1901, 1, 1, 0, 0, 0) - TOMSK_UTC_OFFSET;
	diff = next_new_year - now;
	if (diff < 0)
		diff = 0;

	days = diff / 86400;
	hours = (diff % 86400) / 3600;
	minutes = (diff % 3600) / 60;
	seconds = diff % 60;

	msg_len = snprintf(message, sizeof(message),
			   "Time until New Year (Tomsk, UTC+7): %lld seconds (%lldd %lldh %lldm %llds)\n",
			   (long long)diff, days, hours, minutes, seconds);

	length = min((size_t)msg_len, buffer_length);

	if (copy_to_user(buffer, message, length))
		return -EFAULT;

	*offset += length;
	return length;
}

#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 6, 0)
static const struct proc_ops proc_file_ops = {
	.proc_read = procfile_read,
};
#else
static const struct file_operations proc_file_ops = {
	.read = procfile_read,
};
#endif

static int __init tsulab_init(void)
{
	pr_info("Welcome to the Tomsk State University\n");

	proc_file = proc_create(PROCFS_NAME, 0644, NULL, &proc_file_ops);
	if (!proc_file) {
		pr_err("Failed to create /proc/%s\n", PROCFS_NAME);
		return -ENOMEM;
	}

	return 0;
}

static void __exit tsulab_exit(void)
{
	proc_remove(proc_file);
	pr_info("Tomsk State University forever!\n");
}

module_init(tsulab_init);
module_exit(tsulab_exit);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("TSU OS Lab 3 kernel module");
