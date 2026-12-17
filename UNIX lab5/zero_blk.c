#include <linux/module.h>
#include <linux/init.h>
#include <linux/blkdev.h>
#include <linux/blk-mq.h>
#include <linux/highmem.h>
#include <linux/version.h>

#define DEVICE_NAME "zero_blk"

static unsigned int size_mb = 64;
module_param(size_mb, uint, 0444);
MODULE_PARM_DESC(size_mb, "Virtual size of the block device in MiB (default: 64)");

static int major;
static struct blk_mq_tag_set tag_set;
static struct gendisk *zero_disk;

static blk_status_t zero_queue_rq(struct blk_mq_hw_ctx *hctx,
				  const struct blk_mq_queue_data *bd)
{
	struct request *rq = bd->rq;
	struct req_iterator iter;
	struct bio_vec bvec;

	blk_mq_start_request(rq);

	if (req_op(rq) != REQ_OP_READ) {
		blk_mq_end_request(rq, BLK_STS_NOTSUPP);
		return BLK_STS_OK;
	}

	rq_for_each_segment(bvec, rq, iter) {
		void *buf = bvec_kmap_local(&bvec);
		memset(buf, 0, bvec.bv_len);
		kunmap_local(buf);
	}

	blk_mq_end_request(rq, BLK_STS_OK);
	return BLK_STS_OK;
}

static const struct blk_mq_ops zero_mq_ops = {
	.queue_rq = zero_queue_rq,
};

static const struct block_device_operations zero_blk_fops = {
	.owner = THIS_MODULE,
};

static int __init zero_blk_init(void)
{
	int ret;
	sector_t capacity;

	if (size_mb == 0) {
		pr_err("%s: size_mb must be greater than 0\n", DEVICE_NAME);
		return -EINVAL;
	}

	major = register_blkdev(0, DEVICE_NAME);
	if (major < 0) {
		pr_err("%s: register_blkdev failed (%d)\n", DEVICE_NAME, major);
		return major;
	}

	memset(&tag_set, 0, sizeof(tag_set));
	tag_set.ops = &zero_mq_ops;
	tag_set.nr_hw_queues = 1;
	tag_set.queue_depth = 128;
	tag_set.numa_node = NUMA_NO_NODE;
	tag_set.cmd_size = 0;
	tag_set.flags = 0;

	ret = blk_mq_alloc_tag_set(&tag_set);
	if (ret) {
		pr_err("%s: blk_mq_alloc_tag_set failed (%d)\n", DEVICE_NAME, ret);
		goto err_unregister;
	}

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 9, 0)
	{
		struct queue_limits lim = {
			.logical_block_size = SECTOR_SIZE,
			.physical_block_size = SECTOR_SIZE,
		};
		zero_disk = blk_mq_alloc_disk(&tag_set, &lim, NULL);
	}
#else
	zero_disk = blk_mq_alloc_disk(&tag_set, NULL);
#endif
	if (IS_ERR(zero_disk)) {
		ret = PTR_ERR(zero_disk);
		pr_err("%s: blk_mq_alloc_disk failed (%d)\n", DEVICE_NAME, ret);
		goto err_tag_set;
	}

	zero_disk->major = major;
	zero_disk->first_minor = 0;
	zero_disk->minors = 1;
	zero_disk->flags |= GENHD_FL_NO_PART;
	zero_disk->fops = &zero_blk_fops;
	snprintf(zero_disk->disk_name, sizeof(zero_disk->disk_name), "%s0", DEVICE_NAME);

	capacity = (sector_t)size_mb * (1024 * 1024 / SECTOR_SIZE);
	set_capacity(zero_disk, capacity);
	set_disk_ro(zero_disk, 1);

	ret = add_disk(zero_disk);
	if (ret) {
		pr_err("%s: add_disk failed (%d)\n", DEVICE_NAME, ret);
		goto err_disk;
	}

	pr_info("%s: loaded (/dev/%s0, %u MiB, read-only)\n",
		DEVICE_NAME, DEVICE_NAME, size_mb);
	return 0;

err_disk:
	put_disk(zero_disk);
err_tag_set:
	blk_mq_free_tag_set(&tag_set);
err_unregister:
	unregister_blkdev(major, DEVICE_NAME);
	return ret;
}

static void __exit zero_blk_exit(void)
{
	del_gendisk(zero_disk);
	put_disk(zero_disk);
	blk_mq_free_tag_set(&tag_set);
	unregister_blkdev(major, DEVICE_NAME);
	pr_info("%s: unloaded\n", DEVICE_NAME);
}

module_init(zero_blk_init);
module_exit(zero_blk_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Mamedov Nail");
MODULE_DESCRIPTION("Read-only block device emulating /dev/zero via blk-mq");
