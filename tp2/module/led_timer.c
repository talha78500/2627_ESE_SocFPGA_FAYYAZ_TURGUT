#include <linux/module.h>
#include <linux/init.h>
#include <linux/io.h>
#include <linux/timer.h>
#include <linux/jiffies.h>

#define GPIO1_BASE  0xFF709000
#define GPIO1_SIZE  0x1000
#define GPIO_DR     0x00
#define GPIO_DDR    0x04
#define LED_BIT     (1 << 24)

static void __iomem *gpio;
static struct timer_list led_timer;
static int period_ms = 500;

static void led_timer_cb(struct timer_list *t)
{
    u32 val = readl(gpio + GPIO_DR);
    writel(val ^ LED_BIT, gpio + GPIO_DR);              /* inverse la LED */
    mod_timer(&led_timer, jiffies + msecs_to_jiffies(period_ms));
}

static int __init led_init(void)
{
    gpio = ioremap(GPIO1_BASE, GPIO1_SIZE);
    if (!gpio)
        return -ENOMEM;

    writel(readl(gpio + GPIO_DDR) | LED_BIT, gpio + GPIO_DDR);

    timer_setup(&led_timer, led_timer_cb, 0);
    mod_timer(&led_timer, jiffies + msecs_to_jiffies(period_ms));
    pr_info("LED timer demarre (%d ms)\n", period_ms);
    return 0;
}

static void __exit led_exit(void)
{
    timer_delete_sync(&led_timer);                      /* supprime le timer */
    writel(readl(gpio + GPIO_DR) & ~LED_BIT, gpio + GPIO_DR);
    iounmap(gpio);
    pr_info("LED timer arrete\n");
}

module_init(led_init);
module_exit(led_exit);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Clignotement de la LED HPS avec un timer");
