#include <stdio.h>
#include <stdint.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>

#define LW_BRIDGE_BASE 0xFF200000
#define LW_BRIDGE_SPAN 0x8000
#define ENC0_OFFSET    0x6000   /* avalon_encoder_0 : encodeur gauche */
#define ENC1_OFFSET    0x7000   /* avalon_encoder_1 : encodeur droit  */

int main(void)
{
    int fd = open("/dev/mem", O_RDWR | O_SYNC);
    if (fd < 0) { perror("open"); return 1; }

    volatile uint8_t *lw = mmap(NULL, LW_BRIDGE_SPAN, PROT_READ, MAP_SHARED, fd, LW_BRIDGE_BASE);
    if (lw == MAP_FAILED) { perror("mmap"); return 1; }

    volatile int32_t *enc0 = (volatile int32_t *)(lw + ENC0_OFFSET);
    volatile int32_t *enc1 = (volatile int32_t *)(lw + ENC1_OFFSET);
    int32_t pos0 = 0, pos1 = 0;

    printf("Tourne les encodeurs (Ctrl+C pour quitter)\n");
    while (1) {
        int32_t d0 = *enc0;          /* chaque lecture renvoie le delta et le remet à 0 */
        int32_t d1 = *enc1;
        if (d0 || d1) {
            pos0 += d0;
            pos1 += d1;
            printf("gauche : delta %+4d  pos %6d   |   droit : delta %+4d  pos %6d\n",
                   d0, pos0, d1, pos1);
        }
        usleep(100000);              /* 100 ms */
    }
}

