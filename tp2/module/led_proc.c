#include <linux/module.h>
#include <linux/init.h>
#include <linux/io.h>
#include <linux/timer.h>
#include <linux/jiffies.h>
#include <linux/proc_fs.h>
#include <linux/uaccess.h>
#include <linux/kernel.h>

#define GPIO1_BASE  0xFF709000
#define GPIO1_SIZE  0x1000
#define GPIO_DR     0x00
#define GPIO_DDR    0x04
#define LED_BIT     (1 << 24)

static void __iomem *gpio;
static struct timer_list led_timer;
static int period_ms = 500;
static struct proc_dir_entry *proc_entry;

/* Q2 : paramètre pour choisir le nom du fichier /proc */
static char *proc_name = "led_period";
module_param(proc_name, charp, 0444);
MODULE_PARM_DESC(proc_name, "Nom du fichier dans /proc");

static void led_timer_cb(struct timer_list *t)
{
    writel(readl(gpio + GPIO_DR) ^ LED_BIT, gpio + GPIO_DR);
    mod_timer(&led_timer, jiffies + msecs_to_jiffies(period_ms));
}

/* Q4 : read -> renvoie la période actuelle */
static ssize_t period_read(struct file *f, char __user *ubuf,
                           size_t count, loff_t *ppos)
{
    char buf[16];
    int len = scnprintf(buf, sizeof(buf), "%d\n", period_ms);
    return simple_read_from_buffer(ubuf, count, ppos, buf, len);
}

/* Q3 : write -> change la période */
static ssize_t period_write(struct file *f, const char __user *ubuf,
                            size_t count, loff_t *ppos)
{
    char buf[16];
    long val;
    int ret;

    if (count >= sizeof(buf))
        return -EINVAL;
    if (copy_from_user(buf, ubuf, count))
        return -EFAULT;
    buf[count] = '\0';

    ret = kstrtol(buf, 10, &val);
    if (ret)
        return ret;
    if (val < 10 || val > 10000)        /* entre 10 ms et 10 s */
        return -EINVAL;

    period_ms = val;
    mod_timer(&led_timer, jiffies + msecs_to_jiffies(period_ms));
    pr_info("Nouvelle periode : %d ms\n", period_ms);
    return count;
}

/* Q1 : opérations du fichier procfs */
static const struct proc_ops period_ops = {
    .proc_read  = period_read,
    .proc_write = period_write,
};

static int __init led_init(void)
{
    gpio = ioremap(GPIO1_BASE, GPIO1_SIZE);
    if (!gpio)
        return -ENOMEM;
    writel(readl(gpio + GPIO_DDR) | LED_BIT, gpio + GPIO_DDR);

    timer_setup(&led_timer, led_timer_cb, 0);
    mod_timer(&led_timer, jiffies + msecs_to_jiffies(period_ms));

    proc_entry = proc_create(proc_name, 0666, NULL, &period_ops);
    if (!proc_entry) {
        timer_delete_sync(&led_timer);
        iounmap(gpio);
        return -ENOMEM;
    }

    pr_info("LED proc : /proc/%s (%d ms)\n", proc_name, period_ms);
    return 0;
}

static void __exit led_exit(void)
{
    proc_remove(proc_entry);
    timer_delete_sync(&led_timer);
    writel(readl(gpio + GPIO_DR) & ~LED_BIT, gpio + GPIO_DR);
    iounmap(gpio);
    pr_info("LED proc arrete\n");
}

module_init(led_init);
module_exit(led_exit);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("LED HPS : periode reglable via procfs");
