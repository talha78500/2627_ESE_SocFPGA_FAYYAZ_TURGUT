#include <stdio.h>
#include <stdint.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>

#define GPIO1_BASE 0xFF709000
#define MAP_SIZE   0x1000
#define LED_BIT    (1 << 24)

int main(void)
{
    int fd = open("/dev/mem", O_RDWR | O_SYNC);
    if (fd < 0) {
        perror("open /dev/mem");
        return 1;
    }

    volatile uint32_t *gpio = mmap(NULL, MAP_SIZE, PROT_READ | PROT_WRITE,
                                   MAP_SHARED, fd, GPIO1_BASE);
    if (gpio == MAP_FAILED) {
        perror("mmap");
        close(fd);
        return 1;
    }

    gpio[1] |= LED_BIT;            /* DDR (offset 0x04) : pin 24 en sortie */

    while (1) {
        gpio[0] |= LED_BIT;        /* DR (offset 0x00) : LED allumée */
        usleep(500000);
        gpio[0] &= ~LED_BIT;       /* DR : LED éteinte */
        usleep(500000);
    }

    munmap((void *)gpio, MAP_SIZE);
    close(fd);
    return 0;
}
