#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/printk.h>
#include <linux/proc_fs.h>
#include <linux/uaccess.h>
#include <linux/version.h>
#include <linux/workqueue.h>
#include <linux/slab.h>
#include <linux/delay.h>
#include <linux/mutex.h>
#include <linux/random.h>
#include <linux/atomic.h>

#define PROCFS_NAME "tsulab"
#define NUM_WORKS 4
#define MAX_ACTIVE_WORKS 2

enum work_state {
	WORK_QUEUED,
	WORK_RUNNING,
	WORK_DONE,
	WORK_CANCELED
};

struct lab_work {
	struct work_struct work;
	unsigned int id;
	unsigned int stages;
	unsigned int completed;
	unsigned int delay_ms;
	enum work_state state;
};

static struct workqueue_struct *tsulab_wq;
static struct proc_dir_entry *proc_file;
static struct lab_work *works[NUM_WORKS];
static DEFINE_MUTEX(state_mutex);
static atomic_t stopping = ATOMIC_INIT(0);

static const char *state_to_str(enum work_state state)
{
	switch (state) {
	case WORK_QUEUED:
		return "queued";
	case WORK_RUNNING:
		return "running";
	case WORK_DONE:
		return "done";
	case WORK_CANCELED:
		return "canceled";
	default:
		return "unknown";
	}
}

static void lab_work_handler(struct work_struct *work)
{
	struct lab_work *item = container_of(work, struct lab_work, work);
	unsigned int stage;

	mutex_lock(&state_mutex);
	if (atomic_read(&stopping)) {
		item->state = WORK_CANCELED;
		mutex_unlock(&state_mutex);
		pr_info("tsulab: work %u canceled before start\n", item->id);
		return;
	}
	item->state = WORK_RUNNING;
	mutex_unlock(&state_mutex);

	for (stage = 0; stage < item->stages; ++stage) {
		if (atomic_read(&stopping)) {
			mutex_lock(&state_mutex);
			item->state = WORK_CANCELED;
			mutex_unlock(&state_mutex);
			pr_info("tsulab: work %u canceled at stage %u/%u\n",
				item->id, stage, item->stages);
			return;
		}

		pr_info("tsulab: work %u: stage %u/%u (delay %u ms)\n",
			item->id, stage + 1, item->stages, item->delay_ms);

		msleep(item->delay_ms);

		mutex_lock(&state_mutex);
		item->completed = stage + 1;
		mutex_unlock(&state_mutex);
	}

	mutex_lock(&state_mutex);
	item->state = WORK_DONE;
	mutex_unlock(&state_mutex);

	pr_info("tsulab: work %u finished (%u/%u stages)\n",
		item->id, item->stages, item->stages);
}

static ssize_t procfile_read(struct file *file, char __user *buffer,
			     size_t buffer_length, loff_t *offset)
{
	char message[512];
	int pos = 0;
	int i;
	size_t length;

	if (*offset != 0)
		return 0;

	mutex_lock(&state_mutex);
	pos += scnprintf(message + pos, sizeof(message) - pos,
			 "Workqueue: tsulab_queue (max_active=%d)\n",
			 MAX_ACTIVE_WORKS);

	for (i = 0; i < NUM_WORKS; ++i) {
		if (!works[i])
			continue;
		pos += scnprintf(message + pos, sizeof(message) - pos,
				 "work %u: %s (%u/%u stages, %u ms/stage)\n",
				 works[i]->id,
				 state_to_str(works[i]->state),
				 works[i]->completed,
				 works[i]->stages,
				 works[i]->delay_ms);
	}
	mutex_unlock(&state_mutex);

	length = min((size_t)pos, buffer_length);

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
	int i;

	atomic_set(&stopping, 0);

	tsulab_wq = alloc_workqueue("tsulab_queue", WQ_UNBOUND, MAX_ACTIVE_WORKS);
	if (!tsulab_wq) {
		pr_err("tsulab: failed to allocate workqueue\n");
		return -ENOMEM;
	}

	for (i = 0; i < NUM_WORKS; ++i) {
		works[i] = kmalloc(sizeof(*works[i]), GFP_KERNEL);
		if (!works[i]) {
			pr_err("tsulab: failed to allocate work %d\n", i + 1);
			goto err_alloc;
		}
		works[i]->id = i + 1;
		works[i]->stages = 3 + (get_random_u32() % 4);
		works[i]->completed = 0;
		works[i]->delay_ms = 1000 + (get_random_u32() % 1500);
		works[i]->state = WORK_QUEUED;
		INIT_WORK(&works[i]->work, lab_work_handler);
	}

	proc_file = proc_create(PROCFS_NAME, 0444, NULL, &proc_file_ops);
	if (!proc_file) {
		pr_err("tsulab: failed to create /proc/%s\n", PROCFS_NAME);
		goto err_alloc;
	}

	for (i = 0; i < NUM_WORKS; ++i)
		queue_work(tsulab_wq, &works[i]->work);

	pr_info("tsulab: module loaded, %d works queued\n", NUM_WORKS);
	return 0;

err_alloc:
	for (i = 0; i < NUM_WORKS; ++i) {
		kfree(works[i]);
		works[i] = NULL;
	}
	destroy_workqueue(tsulab_wq);
	tsulab_wq = NULL;
	return -ENOMEM;
}

static void __exit tsulab_exit(void)
{
	int i;

	if (proc_file) {
		proc_remove(proc_file);
		proc_file = NULL;
	}

	atomic_set(&stopping, 1);

	for (i = 0; i < NUM_WORKS; ++i) {
		if (!works[i])
			continue;
		if (cancel_work_sync(&works[i]->work)) {
			mutex_lock(&state_mutex);
			works[i]->state = WORK_CANCELED;
			mutex_unlock(&state_mutex);
		}
	}

	if (tsulab_wq) {
		flush_workqueue(tsulab_wq);
		destroy_workqueue(tsulab_wq);
		tsulab_wq = NULL;
	}

	for (i = 0; i < NUM_WORKS; ++i) {
		if (!works[i])
			continue;
		pr_info("tsulab: summary - work %u: %s (%u/%u stages)\n",
			works[i]->id,
			state_to_str(works[i]->state),
			works[i]->completed,
			works[i]->stages);
		kfree(works[i]);
		works[i] = NULL;
	}

	pr_info("tsulab: module unloaded cleanly\n");
}

module_init(tsulab_init);
module_exit(tsulab_exit);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("TSU OS Lab 4 workqueue kernel module");
