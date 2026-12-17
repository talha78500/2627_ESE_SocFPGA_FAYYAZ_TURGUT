// SPDX-License-Identifier: GPL-2.0
/*
 * Driver pour l'IP encoder_avalon (TP4, DE10-Nano + carte TELECRAN).
 * Un seul driver pour les deux encodeurs : probe() est appelée une fois
 * par noeud "nca,encoder" du device-tree, ce qui crée /dev/encoder0 et /dev/encoder1.
 */
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/mod_devicetable.h>
#include <linux/io.h>
#include <linux/miscdevice.h>
#include <linux/fs.h>
#include <linux/uaccess.h>
#include <linux/idr.h>              // TP4 : IDA pour numéroter les encodeurs

MODULE_LICENSE("GPL");
MODULE_AUTHOR("FAYYAZ TURGUT - ENSEA");
MODULE_DESCRIPTION("Driver de l'IP encoder_avalon (TP4)");

// TP4 : distributeur de numéros (0, 1, ...). Le seul objet global, et il est
// protégé en interne : deux probe() en parallèle ne recevront jamais le même numéro.
static DEFINE_IDA(encoder_ida);

// TP4 : tout l'état d'UN encodeur est rangé ici, une structure par device.
// Aucune variable globale pour l'état : c'est ce qui rend le driver réentrant.
struct encoder_dev {
    struct miscdevice miscdev;
    void __iomem *regs;
    int id;                         // 0 ou 1
    char name[16];                  // "encoder0" / "encoder1"
};

static struct encoder_dev *file_to_encoder(struct file *file)
{
    return container_of(file->private_data, struct encoder_dev, miscdev);
}

// TP4 : read() renvoie le delta en BINAIRE (un int32 signé de 4 octets).
// La lecture du registre est destructive (l'IP remet le delta à 0) : on ne lit
// donc le registre qu'une fois par appel, sans simple_read_from_buffer (qui ferait
// relire le registre lors du 2e read d'un "cat").
static ssize_t encoder_read(struct file *file, char __user *buffer, size_t len, loff_t *offset)
{
    struct encoder_dev *dev = file_to_encoder(file);
    s32 delta;

    if (len < sizeof(delta))
        return -EINVAL;

    delta = (s32)ioread32(dev->regs);

    if (copy_to_user(buffer, &delta, sizeof(delta)))
        return -EFAULT;

    return sizeof(delta);
}

static const struct file_operations encoder_fops = {
    .owner = THIS_MODULE,
    .read  = encoder_read,          // TP4 : pas de .write, le fichier est en lecture seule
};

static int encoder_probe(struct platform_device *pdev)
{
    struct encoder_dev *dev;
    int ret;

    dev = devm_kzalloc(&pdev->dev, sizeof(*dev), GFP_KERNEL);
    if (!dev)
        return -ENOMEM;

    dev->regs = devm_platform_ioremap_resource(pdev, 0);
    if (IS_ERR(dev->regs))
        return PTR_ERR(dev->regs);

    // TP4 : on vide le delta accumulé depuis le démarrage (lecture = remise à zéro)
    ioread32(dev->regs);

    // TP4 : numéro unique pour cet encodeur, puis nom du fichier /dev
    dev->id = ida_alloc(&encoder_ida, GFP_KERNEL);
    if (dev->id < 0)
        return dev->id;
    snprintf(dev->name, sizeof(dev->name), "encoder%d", dev->id);

    platform_set_drvdata(pdev, dev);

    dev->miscdev.minor = MISC_DYNAMIC_MINOR;
    dev->miscdev.name  = dev->name;
    dev->miscdev.fops  = &encoder_fops;
    dev->miscdev.mode  = 0444;      // TP4 : lisible par tous (pas besoin d'être root)

    ret = misc_register(&dev->miscdev);
    if (ret) {
        dev_err(&pdev->dev, "misc_register a échoué (%d)\n", ret);
        ida_free(&encoder_ida, dev->id);
        return ret;
    }

    dev_info(&pdev->dev, "probe OK -> /dev/%s\n", dev->name);
    return 0;
}

static void encoder_remove(struct platform_device *pdev)
{
    struct encoder_dev *dev = platform_get_drvdata(pdev);

    misc_deregister(&dev->miscdev);
    ida_free(&encoder_ida, dev->id);  // TP4 : on rend le numéro
    dev_info(&pdev->dev, "remove /dev/%s\n", dev->name);
}

static const struct of_device_id encoder_dt_ids[] = {
    { .compatible = "nca,encoder" },
    { /* fin de table */ }
};
MODULE_DEVICE_TABLE(of, encoder_dt_ids);

static struct platform_driver encoder_platform = {
    .probe  = encoder_probe,
    .remove = encoder_remove,
    .driver = {
        .name = "nca-encoder",
        .of_match_table = encoder_dt_ids,
    },
};

module_platform_driver(encoder_platform);
