// SPDX-License-Identifier: GPL-2.0
/*
 * Driver de l'IP sprites (TP4 étape 3, DE10-Nano).
 * /dev/sprites :
 *   read()   bloque jusqu'à la prochaine frame et renvoie son numéro (u32)
 *   pwrite() écrit les registres de l'IP (offset = adresse du registre en octets)
 *   poll()   pour l'intégrer dans une boucle d'événements
 * Structure reprise de l'annexe 1 du sujet.
 */
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/mod_devicetable.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/miscdevice.h>
#include <linux/fs.h>
#include <linux/uaccess.h>
#include <linux/wait.h>
#include <linux/poll.h>
#include <linux/slab.h>
#include <linux/atomic.h>

MODULE_LICENSE("GPL");
MODULE_AUTHOR("FAYYAZ TURGUT - ENSEA");
MODULE_DESCRIPTION("Driver de l'IP sprites (TP4)");

#define SPR_SPAN  0x800          /* 2 Ko de registres */
#define REG_IRQ   0x404
#define IRQ_ACK   BIT(0)         /* écrire 1 : acquitte l'IRQ de frame */
#define IRQ_EN    BIT(1)         /* 1 : IRQ activée */

struct game_dev {
    void __iomem *regs;
    wait_queue_head_t wq;
    atomic_t frame;              /* compteur de frames (incrémenté dans le handler) */
    struct miscdevice misc;
};

struct game_file {               /* une par open() */
    struct game_dev *dev;
    u32 last_seen;
};

static irqreturn_t frame_irq_handler(int irq, void *dev_id)
{
    struct game_dev *dev = dev_id;

    iowrite32(IRQ_EN | IRQ_ACK, dev->regs + REG_IRQ);   /* acquitte, IRQ toujours activée */
    ioread32(dev->regs + REG_IRQ);                      /* l'écriture est partie avant de sortir (IRQ niveau) */
    atomic_inc(&dev->frame);
    wake_up_interruptible(&dev->wq);
    return IRQ_HANDLED;
}

static int game_open(struct inode *i, struct file *f)
{
    struct game_dev *dev = container_of(f->private_data, struct game_dev, misc);
    struct game_file *gf = kzalloc(sizeof(*gf), GFP_KERNEL);

    if (!gf)
        return -ENOMEM;
    gf->dev = dev;
    gf->last_seen = atomic_read(&dev->frame);            /* le 1er read() attend la frame suivante */
    f->private_data = gf;
    return 0;
}

static int game_release(struct inode *i, struct file *f)
{
    kfree(f->private_data);
    return 0;
}

static ssize_t game_read(struct file *f, char __user *buf, size_t len, loff_t *off)
{
    struct game_file *gf = f->private_data;
    struct game_dev *dev = gf->dev;
    u32 cur;

    if (len < sizeof(cur))
        return -EINVAL;

    if (atomic_read(&dev->frame) == gf->last_seen) {
        if (f->f_flags & O_NONBLOCK)
            return -EAGAIN;
        if (wait_event_interruptible(dev->wq, atomic_read(&dev->frame) != gf->last_seen))
            return -ERESTARTSYS;                         /* Ctrl-C pendant l'attente */
    }
    cur = atomic_read(&dev->frame);
    gf->last_seen = cur;
    return copy_to_user(buf, &cur, sizeof(cur)) ? -EFAULT : sizeof(cur);
}

/* pwrite(fd, buf, len, offset) : écrit len octets de registres à partir de offset */
static ssize_t game_write(struct file *f, const char __user *buf, size_t len, loff_t *off)
{
    struct game_file *gf = f->private_data;
    loff_t pos = *off;
    size_t done = 0;
    u32 words[64];

    if ((pos & 3) || (len & 3))                          /* accès 32 bits alignés uniquement */
        return -EINVAL;
    if (pos < 0 || pos >= SPR_SPAN)
        return -ENOSPC;
    if (len > SPR_SPAN - pos)
        len = SPR_SPAN - pos;

    while (done < len) {
        size_t chunk = min_t(size_t, len - done, sizeof(words));
        size_t i;

        if (copy_from_user(words, buf + done, chunk))
            return -EFAULT;
        for (i = 0; i < chunk / 4; i++)
            iowrite32(words[i], gf->dev->regs + pos + done + i * 4);
        done += chunk;
    }
    *off = pos + done;
    return done;
}

static __poll_t game_poll(struct file *f, poll_table *wait)
{
    struct game_file *gf = f->private_data;

    poll_wait(f, &gf->dev->wq, wait);
    return (atomic_read(&gf->dev->frame) != gf->last_seen) ? EPOLLIN | EPOLLRDNORM : 0;
}

static const struct file_operations game_fops = {
    .owner   = THIS_MODULE,
    .open    = game_open,
    .release = game_release,
    .read    = game_read,
    .write   = game_write,
    .poll    = game_poll,
    .llseek  = default_llseek,
};

static int sprites_probe(struct platform_device *pdev)
{
    struct game_dev *dev;
    int irq, ret;

    dev = devm_kzalloc(&pdev->dev, sizeof(*dev), GFP_KERNEL);
    if (!dev)
        return -ENOMEM;

    dev->regs = devm_platform_ioremap_resource(pdev, 0);
    if (IS_ERR(dev->regs))
        return PTR_ERR(dev->regs);

    irq = platform_get_irq(pdev, 0);
    if (irq < 0)
        return irq;

    init_waitqueue_head(&dev->wq);
    atomic_set(&dev->frame, 0);
    platform_set_drvdata(pdev, dev);

    /* État connu : IRQ désactivée et acquittée avant d'installer le handler */
    iowrite32(IRQ_ACK, dev->regs + REG_IRQ);

    ret = devm_request_irq(&pdev->dev, irq, frame_irq_handler, 0, dev_name(&pdev->dev), dev);
    if (ret)
        return ret;

    dev->misc.minor = MISC_DYNAMIC_MINOR;
    dev->misc.name  = "sprites";
    dev->misc.fops  = &game_fops;
    dev->misc.mode  = 0666;
    ret = misc_register(&dev->misc);
    if (ret)
        return ret;

    /* Tout est prêt : on active l'IRQ de frame */
    iowrite32(IRQ_EN | IRQ_ACK, dev->regs + REG_IRQ);

    dev_info(&pdev->dev, "probe OK, irq %d -> /dev/sprites\n", irq);
    return 0;
}

static void sprites_remove(struct platform_device *pdev)
{
    struct game_dev *dev = platform_get_drvdata(pdev);

    iowrite32(IRQ_ACK, dev->regs + REG_IRQ);             /* coupe l'IRQ */
    misc_deregister(&dev->misc);
    dev_info(&pdev->dev, "remove : %d frames comptées\n", atomic_read(&dev->frame));
}

static const struct of_device_id sprites_dt_ids[] = {
    { .compatible = "nca,sprites" },
    { /* fin de table */ }
};
MODULE_DEVICE_TABLE(of, sprites_dt_ids);

static struct platform_driver sprites_platform = {
    .probe  = sprites_probe,
    .remove = sprites_remove,
    .driver = {
        .name = "nca-sprites",
        .of_match_table = sprites_dt_ids,
    },
};

module_platform_driver(sprites_platform);
