/*
 * spr_test.c : test de l'IP sprites depuis l'espace utilisateur (mmap de /dev/mem).
 * Affiche un fond, 2 raquettes, une rangée de briques, et fait rebondir une balle.
 * TP4 étape 3f - à lancer en root sur la DE10-Nano.
 */
#include <stdio.h>
#include <stdint.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>

#define LW_BRIDGE_BASE 0xFF200000
#define SPRITES_OFFSET 0x8000
#define MAP_SPAN       0x10000

/* Registres (index en mots de 32 bits) */
#define SPR_POS(k)    ((k) * 4 + 0)
#define SPR_SIZE(k)   ((k) * 4 + 1)
#define SPR_COLOR(k)  ((k) * 4 + 2)
#define REG_CTRL      0x100      /* octet 0x400 */
#define REG_IRQ       0x101      /* octet 0x404 */
#define REG_FRAME     0x102      /* octet 0x408 */
#define REG_BG        0x103      /* octet 0x40C */

#define VISIBLE       0x80000000u
#define W 1280
#define H 720

static volatile uint32_t *spr;

static void set_sprite(int k, int x, int y, int w, int h, uint32_t rgb)
{
    spr[SPR_POS(k)]   = ((uint32_t)y << 16) | (uint16_t)x;
    spr[SPR_SIZE(k)]  = ((uint32_t)h << 16) | (uint16_t)w;
    spr[SPR_COLOR(k)] = VISIBLE | (rgb & 0xFFFFFF);
}

static void wait_next_frame(void)
{
    uint32_t f = spr[REG_FRAME];
    while (spr[REG_FRAME] == f)
        usleep(500);
}

int main(void)
{
    int fd = open("/dev/mem", O_RDWR | O_SYNC);
    if (fd < 0) { perror("open /dev/mem"); return 1; }

    volatile uint8_t *lw = mmap(NULL, MAP_SPAN, PROT_READ | PROT_WRITE, MAP_SHARED, fd, LW_BRIDGE_BASE);
    if (lw == MAP_FAILED) { perror("mmap"); return 1; }
    spr = (volatile uint32_t *)(lw + SPRITES_OFFSET);

    printf("FRAME = %u (doit augmenter de ~60 par seconde)\n", spr[REG_FRAME]);
    sleep(1);
    printf("FRAME = %u\n", spr[REG_FRAME]);

    /* Fond bleu nuit, raquettes, briques */
    spr[REG_BG] = 0x101030;
    set_sprite(0, 40, 300, 16, 120, 0x00FF00);           /* raquette gauche (vert) */
    set_sprite(1, W - 56, 300, 16, 120, 0xFF4040);       /* raquette droite (rouge) */
    for (int i = 0; i < 12; i++)                          /* 12 briques au centre */
        set_sprite(3 + i, 560 + (i % 3) * 56, 120 + (i / 3) * 130, 48, 110,
                   (i % 2) ? 0xFFC000 : 0x00C0FF);

    /* Balle qui rebondit, mise à jour une fois par frame */
    int bx = 200, by = 100, dx = 6, dy = 4;
    printf("Balle en mouvement pendant 20 s...\n");
    for (int n = 0; n < 20 * 60; n++) {
        bx += dx; by += dy;
        if (bx < 0 || bx > W - 20) dx = -dx;
        if (by < 0 || by > H - 20) dy = -dy;
        set_sprite(15, bx, by, 20, 20, 0xFFFFFF);        /* balle (blanc), sprite 15 = devant tout */
        spr[REG_CTRL] = 1;                                /* COMMIT */
        wait_next_frame();
    }
    printf("Fin. FRAME = %u\n", spr[REG_FRAME]);
    return 0;
}
