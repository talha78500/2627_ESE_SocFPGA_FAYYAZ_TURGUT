#include <linux/module.h>
#include <linux/init.h>
#include <linux/io.h>

#define GPIO1_BASE  0xFF709000
#define GPIO1_SIZE  0x1000
#define GPIO_DR     0x00        /* registre de données */
#define GPIO_DDR    0x04        /* registre de direction */
#define LED_BIT     (1 << 24)

static void __iomem *gpio;

static int __init led_init(void)
{
    gpio = ioremap(GPIO1_BASE, GPIO1_SIZE);
    if (!gpio)
        return -ENOMEM;

    writel(readl(gpio + GPIO_DDR) | LED_BIT, gpio + GPIO_DDR);  /* sortie */
    writel(readl(gpio + GPIO_DR)  | LED_BIT, gpio + GPIO_DR);   /* LED ON */
    pr_info("LED allumee\n");
    return 0;
}

static void __exit led_exit(void)
{
    writel(readl(gpio + GPIO_DR) & ~LED_BIT, gpio + GPIO_DR);  /* LED OFF */
    iounmap(gpio);
    pr_info("LED eteinte\n");
}

module_init(led_init);
module_exit(led_exit);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Allume la LED HPS au chargement, l'eteint au dechargement");
