/*
 * jeu.c : casse-brique à 2 joueurs (TP4 étape 4, DE10-Nano + carte TELECRAN)
 *
 * Boucle d'une frame (annexe 1 du sujet) :
 *   read(/dev/sprites)            -> attend la frame suivante (IRQ de frame)
 *   read(/dev/encoder0, encoder1) -> déplacement de chaque raquette
 *   logique du jeu                -> balle, briques, tirs, bombes, vies
 *   pwrite(/dev/sprites)          -> écrit les 64 sprites
 *   pwrite(COMMIT)                -> appliqué au prochain blanking
 *
 * Sprites :  0 barre de mode | 1-2 raquettes | 3-4 vies J1/J2
 *            5-10 projectiles (tirs, bombes) | 11-12 explosions J1/J2
 *            13-62 briques | 63 balle
 *
 * Règles :   chaque joueur a des vies. On perd une vie si la balle passe
 *            derrière sa raquette ou si un tir touche sa raquette ; une bombe
 *            explose au contact et fait perdre 2 vies. À 0 vie, on a perdu.
 *            Le joueur 1 sert au début ; après une balle perdue, c'est le
 *            joueur qui l'a perdue qui sert (la balle reste collée à sa raquette).
 *
 * Modes :    1 Normal : briques seulement
 *            2 Tirs   : les briques tirent sur les raquettes
 *            3 Bombes : tirs + bombes qui suivent la raquette et explosent
 *
 * Menu :     au lancement, un écran de choix s'affiche sur l'HDMI : 3 cases
 *            (1 Normal, 2 Tirs, 3 Bombes). On tourne un encodeur pour choisir ;
 *            si on ne touche plus à rien pendant 2,5 s, la barre blanche sous la
 *            case se remplit et la partie démarre. À la fin d'une partie, on
 *            revient au menu.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <signal.h>

/* ---- Écran et registres de l'IP sprites ---- */
#define W          1280
#define H          720
#define N_SPRITES  64
#define REG_CTRL   0x400          /* écrire 1 : COMMIT */
#define REG_BG     0x40C          /* couleur du fond   */
#define VISIBLE    0x80000000u

/* ---- Numéros de sprites ---- */
#define SPR_MODE    0
#define SPR_PAD1    1
#define SPR_PAD2    2
#define SPR_LIVES1  3
#define SPR_LIVES2  4
#define SPR_PROJ0   5             /* 5..10 */
#define N_PROJ      6
#define SPR_BOOM1   11
#define SPR_BOOM2   12
#define SPR_BRICK0  13            /* 13..62 */
#define SPR_BALL    63            /* le plus grand numéro : dessinée devant tout */

/* ---- Réglages du jeu ---- */
#define PAD_W       16
#define PAD_H       120
#define PAD_MARGIN  40
#define PAD_GAIN    8             /* pixels par pas d'encodeur */
#define PAD_ACCEL   2             /* bonus quand on tourne vite */
#define ENC_INVERT  0             /* mettre 1 si les raquettes vont à l'envers */
#define BALL_SIZE   16
#define BRICK_COLS  5
#define BRICK_ROWS  10
#define BRICK_W     48
#define BRICK_H     56
#define BRICK_GAP   8

#define SHOT_W      14            /* tir : petit trait jaune rapide */
#define SHOT_H      6
#define SHOT_SPEED  6
#define BOMB_SIZE   22            /* bombe : gros carré clignotant, lent, à tête chercheuse */
#define BOMB_SPEED  4
#define BOMB_DAMAGE 2
#define BOOM_W      90            /* explosion autour de la raquette */
#define BOOM_H      200
#define BOOM_FRAMES 30
#define HIT_FRAMES  60            /* invincibilité après un coup (la raquette clignote) */

/* ---- Couleurs (RGB 24 bits) ---- */
#define COL_BG      0x101030
#define COL_PAD1    0x00FF40
#define COL_PAD2    0xFF4040
#define COL_BALL    0xFFFFFF
#define COL_SHOT    0xFFFF00
#define COL_BOMB_A  0xFF2000
#define COL_BOMB_B  0x400000
#define COL_BOOM_A  0xFF8000
#define COL_BOOM_B  0xFFFF80

/* ---- Options ---- */
enum { MODE_NORMAL = 1, MODE_TIRS = 2, MODE_BOMBES = 3 };
static int opt_mode  = MODE_NORMAL;   /* choisi dans le menu à l'écran */
static int opt_lives = 5;
static int opt_speed = 7;             /* vitesse horizontale de la balle */

/* ---- Menu à l'écran ---- */
#define MENU_BOX_W    300
#define MENU_BOX_H    320
#define MENU_GAP      60
#define MENU_Y        170
#define MENU_STEP     3               /* pas d'encodeur pour changer de case */
#define MENU_WAIT     150             /* frames sans bouger avant de lancer (2,5 s) */
#define END_FRAMES    180             /* écran de victoire (3 s) */

enum { ST_MENU, ST_GAME, ST_END };
static int state = ST_MENU;
static int menu_sel = 1, menu_acc, menu_timer, end_timer, winner;

struct rect { int x, y, w, h; };

struct proj {                     /* tir ou bombe */
    int active, bomb;
    int target;                   /* 1 ou 2 : joueur visé */
    struct rect r;
    int vx, vy;
};

static uint32_t regs[N_SPRITES][4];   /* copie locale des registres des sprites */
static volatile sig_atomic_t running = 1;

static void on_sigint(int s) { (void)s; running = 0; }

static void sprite(int k, int x, int y, int w, int h, uint32_t rgb, int visible)
{
    if (w <= 0 || h <= 0) visible = 0;
    regs[k][0] = ((uint32_t)(y & 0xFFFF) << 16) | (uint16_t)x;
    regs[k][1] = ((uint32_t)h << 16) | (uint16_t)w;
    regs[k][2] = (visible ? VISIBLE : 0) | (rgb & 0xFFFFFF);
    regs[k][3] = 0;
}

static int overlap(struct rect a, struct rect b)
{
    return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}

static int32_t read_encoder(int fd)
{
    int32_t d = 0;
    if (read(fd, &d, sizeof(d)) != sizeof(d))
        return 0;
    return ENC_INVERT ? -d : d;
}

static void write_reg(int fd, uint32_t off, uint32_t val)
{
    if (pwrite(fd, &val, sizeof(val), off) != sizeof(val))
        perror("pwrite");
}

static void commit(int fd)
{
    if (pwrite(fd, regs, sizeof(regs), 0) != sizeof(regs))
        perror("pwrite sprites");
    write_reg(fd, REG_CTRL, 1);
}

/* ---- État du jeu ---- */
static struct rect pad1, pad2, ball;
static int vx, vy, lives1, lives2, pause_frames, server;
static int hit1, hit2;                  /* frames d'invincibilité restantes */
static int boom1, boom2;                /* frames d'explosion restantes */
static int frame_no;
static int brick_alive[BRICK_COLS * BRICK_ROWS];
static struct proj proj[N_PROJ];

static struct rect brick_rect(int i)
{
    int total_w = BRICK_COLS * BRICK_W + (BRICK_COLS - 1) * BRICK_GAP;
    int total_h = BRICK_ROWS * BRICK_H + (BRICK_ROWS - 1) * BRICK_GAP;
    struct rect r = {
        (W - total_w) / 2 + (i % BRICK_COLS) * (BRICK_W + BRICK_GAP),
        (H - total_h) / 2 + (i / BRICK_COLS) * (BRICK_H + BRICK_GAP),
        BRICK_W, BRICK_H
    };
    return r;
}

static uint32_t brick_color(int i)
{
    static const uint32_t pal[] = { 0xFFC000, 0x00C0FF, 0xFF60C0, 0x80FF60, 0xFFFF40 };
    return pal[(i / BRICK_COLS) % 5];
}

static void reset_bricks(void)
{
    for (int i = 0; i < BRICK_COLS * BRICK_ROWS; i++)
        brick_alive[i] = 1;
}

/* Colle la balle devant la raquette du serveur (à chaque frame de pause) */
static void stick_ball(void)
{
    struct rect p = (server == 1) ? pad1 : pad2;
    ball.x = (server == 1) ? p.x + p.w + 2 : p.x - BALL_SIZE - 2;
    ball.y = p.y + p.h / 2 - BALL_SIZE / 2;
}

/* Le joueur 'who' (1 ou 2) sert : la balle reste sur sa raquette pendant 'frames' */
static void serve(int who, int frames)
{
    server = who;
    stick_ball();
    vx = (who == 1 ? 1 : -1) * opt_speed;
    vy = (rand() % 2) ? 3 : -3;
    pause_frames = frames;
}

static void new_game(void)
{
    lives1 = lives2 = opt_lives;
    hit1 = hit2 = boom1 = boom2 = 0;
    memset(proj, 0, sizeof(proj));
    reset_bricks();
    serve(1, 120);                      /* le joueur 1 commence, 2 s pour viser */
    printf("=== Nouvelle partie : %d vies chacun ===\n", opt_lives);
}

static void bounce_on_pad(struct rect pad, int dir)
{
    int centre = (ball.y + BALL_SIZE / 2) - (pad.y + pad.h / 2);
    vx = dir * opt_speed;
    vy = centre / 8;                    /* plus on tape loin du centre, plus l'angle est fort */
    if (vy == 0)
        vy = (rand() % 2) ? 1 : -1;
}

/* Le joueur 'who' perd 'n' vies (sauf s'il est encore invincible) */
static void lose_life(int who, int n, const char *why)
{
    int *lives = (who == 1) ? &lives1 : &lives2;
    int *hit   = (who == 1) ? &hit1   : &hit2;
    if (*hit > 0)
        return;
    *lives -= n;
    if (*lives < 0) *lives = 0;
    *hit = HIT_FRAMES;
    printf("J%d touché (%s) : vies %d - %d\n", who, why, lives1, lives2);
}

/* ---- Tirs et bombes ---- */
static void fire(int bomb)
{
    int slot = -1, n_alive = 0, pick;
    for (int i = 0; i < N_PROJ; i++)
        if (!proj[i].active) { slot = i; break; }
    if (slot < 0)
        return;

    /* tir depuis une brique encore en vie, choisie au hasard */
    for (int i = 0; i < BRICK_COLS * BRICK_ROWS; i++)
        n_alive += brick_alive[i];
    if (n_alive == 0)
        return;
    pick = rand() % n_alive;
    for (int i = 0; i < BRICK_COLS * BRICK_ROWS; i++) {
        if (!brick_alive[i] || pick-- > 0)
            continue;
        struct rect b = brick_rect(i);
        struct proj *p = &proj[slot];
        int target = 1 + rand() % 2;
        int sz_w = bomb ? BOMB_SIZE : SHOT_W;
        int sz_h = bomb ? BOMB_SIZE : SHOT_H;
        p->active = 1;
        p->bomb = bomb;
        p->target = target;
        p->r.w = sz_w;
        p->r.h = sz_h;
        p->r.y = b.y + b.h / 2 - sz_h / 2;
        p->r.x = (target == 1) ? b.x - sz_w : b.x + b.w;
        p->vx = (target == 1 ? -1 : 1) * (bomb ? BOMB_SPEED : SHOT_SPEED);
        p->vy = 0;
        break;
    }
}

static void update_proj(void)
{
    /* cadence de tir selon le mode */
    if (opt_mode >= MODE_TIRS && frame_no % (opt_mode == MODE_BOMBES ? 70 : 90) == 0)
        fire(0);
    if (opt_mode == MODE_BOMBES && frame_no % 150 == 75)
        fire(1);

    for (int i = 0; i < N_PROJ; i++) {
        struct proj *p = &proj[i];
        if (!p->active)
            continue;
        struct rect pad = (p->target == 1) ? pad1 : pad2;

        if (p->bomb) {                  /* la bombe suit la raquette visée */
            int dy = (pad.y + pad.h / 2) - (p->r.y + p->r.h / 2);
            p->vy = (dy > 2) ? 2 : (dy < -2) ? -2 : 0;
        }
        p->r.x += p->vx;
        p->r.y += p->vy;

        if (overlap(p->r, pad)) {
            p->active = 0;
            if (p->bomb) {
                if (p->target == 1) boom1 = BOOM_FRAMES; else boom2 = BOOM_FRAMES;
                lose_life(p->target, BOMB_DAMAGE, "BOMBE");
            } else {
                lose_life(p->target, 1, "tir");
            }
        } else if (p->r.x + p->r.w < 0 || p->r.x > W) {
            p->active = 0;              /* raté : sort de l'écran */
        }
    }
}

static void update(int32_t d1, int32_t d2)
{
    frame_no++;
    if (hit1 > 0) hit1--;
    if (hit2 > 0) hit2--;
    if (boom1 > 0) boom1--;
    if (boom2 > 0) boom2--;

    /* Raquettes : gain + accélération (plus on tourne vite, plus ça va loin) */
    pad1.y += d1 * PAD_GAIN + d1 * abs(d1) * PAD_ACCEL;
    pad2.y += d2 * PAD_GAIN + d2 * abs(d2) * PAD_ACCEL;
    if (pad1.y < 0) pad1.y = 0;
    if (pad2.y < 0) pad2.y = 0;
    if (pad1.y > H - PAD_H) pad1.y = H - PAD_H;
    if (pad2.y > H - PAD_H) pad2.y = H - PAD_H;

    if (pause_frames > 0) {             /* la balle suit la raquette du serveur */
        pause_frames--;
        stick_ball();
        return;
    }

    update_proj();

    /* Balle */
    ball.x += vx;
    ball.y += vy;
    if (ball.y < 0)             { ball.y = 0;             vy = -vy; }
    if (ball.y > H - BALL_SIZE) { ball.y = H - BALL_SIZE; vy = -vy; }

    if (vx < 0 && overlap(ball, pad1)) bounce_on_pad(pad1, +1);
    if (vx > 0 && overlap(ball, pad2)) bounce_on_pad(pad2, -1);

    /* Briques : une seule par frame, rebond sur l'axe le moins enfoncé */
    for (int i = 0; i < BRICK_COLS * BRICK_ROWS; i++) {
        struct rect b = brick_rect(i);
        if (!brick_alive[i] || !overlap(ball, b))
            continue;
        brick_alive[i] = 0;
        int ox = (vx > 0) ? ball.x + BALL_SIZE - b.x : b.x + b.w - ball.x;
        int oy = (vy > 0) ? ball.y + BALL_SIZE - b.y : b.y + b.h - ball.y;
        if (ox < oy) vx = -vx; else vy = -vy;
        break;
    }

    /* Balle perdue : le joueur perd une vie et sert */
    if (ball.x + BALL_SIZE < 0) {
        hit1 = 0;                       /* une balle perdue compte toujours */
        lose_life(1, 1, "balle perdue");
        serve(1, 60);
    } else if (ball.x > W) {
        hit2 = 0;
        lose_life(2, 1, "balle perdue");
        serve(2, 60);
    }

    /* Toutes les briques cassées : on remet le mur */
    int left = 0;
    for (int i = 0; i < BRICK_COLS * BRICK_ROWS; i++)
        left += brick_alive[i];
    if (left == 0)
        reset_bricks();

    /* Fin de partie */
    if (lives1 == 0 || lives2 == 0) {
        winner = lives1 ? 1 : 2;
        printf("*** Victoire du joueur %d ! Retour au menu. ***\n", winner);
        state = ST_END;
        end_timer = END_FRAMES;
    }
}

static void draw(void)
{
    memset(regs, 0, sizeof(regs));

    /* Barre de mode en haut au centre : 1, 2 ou 3 fois plus longue */
    sprite(SPR_MODE, W / 2 - 60, 12, opt_mode * 40, 20, 0xFFFFFF, 1);

    /* Raquettes : clignotent en blanc quand elles viennent d'être touchées */
    sprite(SPR_PAD1, pad1.x, pad1.y, PAD_W, PAD_H,
           (hit1 && (frame_no & 4)) ? 0xFFFFFF : COL_PAD1, 1);
    sprite(SPR_PAD2, pad2.x, pad2.y, PAD_W, PAD_H,
           (hit2 && (frame_no & 4)) ? 0xFFFFFF : COL_PAD2, 1);

    /* Vies : une barre par joueur, 30 px par vie */
    sprite(SPR_LIVES1, 100, 12, lives1 * 30 - 10, 20, COL_PAD1, lives1 > 0);
    sprite(SPR_LIVES2, W - 100 - (lives2 * 30 - 10), 12, lives2 * 30 - 10, 20, COL_PAD2, lives2 > 0);

    /* Tirs et bombes */
    for (int i = 0; i < N_PROJ; i++) {
        struct proj *p = &proj[i];
        uint32_t c = p->bomb ? ((frame_no & 8) ? COL_BOMB_A : COL_BOMB_B) : COL_SHOT;
        sprite(SPR_PROJ0 + i, p->r.x, p->r.y, p->r.w, p->r.h, c, p->active);
    }

    /* Explosions autour de la raquette touchée par une bombe */
    uint32_t cb = (frame_no & 2) ? COL_BOOM_A : COL_BOOM_B;
    sprite(SPR_BOOM1, pad1.x + PAD_W / 2 - BOOM_W / 2, pad1.y + PAD_H / 2 - BOOM_H / 2,
           BOOM_W, BOOM_H, cb, boom1 > 0);
    sprite(SPR_BOOM2, pad2.x + PAD_W / 2 - BOOM_W / 2, pad2.y + PAD_H / 2 - BOOM_H / 2,
           BOOM_W, BOOM_H, cb, boom2 > 0);

    for (int i = 0; i < BRICK_COLS * BRICK_ROWS; i++) {
        struct rect b = brick_rect(i);
        sprite(SPR_BRICK0 + i, b.x, b.y, b.w, b.h, brick_color(i), brick_alive[i]);
    }

    sprite(SPR_BALL, ball.x, ball.y, BALL_SIZE, BALL_SIZE, COL_BALL, 1);
}

/* ---- Menu à l'écran (dessiné avec des sprites) ---- */
static int next_spr;                    /* prochain sprite libre pendant le menu */

static void rect_spr(int x, int y, int w, int h, uint32_t rgb)
{
    if (next_spr < N_SPRITES)
        sprite(next_spr++, x, y, w, h, rgb, 1);
}

/* Chiffre 1, 2 ou 3 en "7 segments" : 60 x 100 px, traits de 12 px */
static void digit(int n, int x, int y, uint32_t c)
{
    const int L = 60, T = 12, M = 44;
    int a = n != 1, b = 1, cc = n != 2, d = n != 1, e = n == 2, g = n != 1;
    if (a)  rect_spr(x, y, L, T, c);
    if (b)  rect_spr(x + L - T, y, T, M + T, c);
    if (cc) rect_spr(x + L - T, y + M, T, M + T, c);
    if (d)  rect_spr(x, y + 2 * M, L, T, c);
    if (e)  rect_spr(x, y + M, T, M + T, c);
    if (g)  rect_spr(x, y + M, L, T, c);
}

static int box_x(int i) { return (W - 3 * MENU_BOX_W - 2 * MENU_GAP) / 2 + i * (MENU_BOX_W + MENU_GAP); }

static void draw_menu(void)
{
    static const uint32_t box_col[3] = { 0x103810, 0x383810, 0x401010 };
    memset(regs, 0, sizeof(regs));
    next_spr = 0;

    /* cadre blanc autour de la case choisie (sprite le plus bas : derrière) */
    int sx = box_x(menu_sel - 1);
    rect_spr(sx - 10, MENU_Y - 10, MENU_BOX_W + 20, MENU_BOX_H + 20, 0xFFFFFF);

    for (int i = 0; i < 3; i++)         /* les 3 cases */
        rect_spr(box_x(i), MENU_Y, MENU_BOX_W, MENU_BOX_H, box_col[i]);

    /* barre de lancement sous la case choisie : se remplit si on ne bouge plus */
    int fill = MENU_BOX_W * menu_timer / MENU_WAIT;
    if (fill > 0)
        rect_spr(sx, MENU_Y + MENU_BOX_H + 30, fill, 20, 0xFFFFFF);

    for (int i = 0; i < 3; i++)         /* numéros 1, 2, 3 */
        digit(i + 1, box_x(i) + MENU_BOX_W / 2 - 30, MENU_Y + 30, 0xFFFFFF);

    /* Icônes */
    int y0 = MENU_Y + 175;
    int x;
    /* 1 Normal : 3 briques et une balle */
    x = box_x(0);
    rect_spr(x + 45,  y0, 60, 40, 0xFFC000);
    rect_spr(x + 120, y0, 60, 40, 0x00C0FF);
    rect_spr(x + 195, y0, 60, 40, 0xFF60C0);
    rect_spr(x + 140, y0 + 80, 20, 20, COL_BALL);

    /* 2 Tirs : une brique qui tire 3 traits jaunes qui défilent */
    x = box_x(1);
    rect_spr(x + 220, y0 + 20, 50, 60, 0x00C0FF);
    for (int k = 0; k < 3; k++) {
        int off = (frame_no * 3 + k * 60) % 180;
        rect_spr(x + 185 - off, y0 + 10 + k * 30, 30, 8, COL_SHOT);
    }

    /* 3 Bombes : explosion + bombe clignotante + un tir */
    x = box_x(2);
    rect_spr(x + 70, y0 - 10, 120, 120, (frame_no & 8) ? COL_BOOM_A : 0x602000);
    rect_spr(x + 105, y0 + 25, 50, 50, (frame_no & 8) ? COL_BOMB_B : COL_BOMB_A);
    rect_spr(x + 210, y0 + 40, 30, 8, COL_SHOT);
    rect_spr(x + 210, y0 + 80, 30, 8, COL_SHOT);
}

static void update_menu(int32_t d1, int32_t d2)
{
    frame_no++;
    menu_acc += d1 + d2;                /* les deux encodeurs peuvent choisir */
    if (menu_acc >= MENU_STEP || menu_acc <= -MENU_STEP) {
        int old = menu_sel;
        menu_sel += (menu_acc > 0) ? 1 : -1;
        if (menu_sel < 1) menu_sel = 1;
        if (menu_sel > 3) menu_sel = 3;
        menu_acc = 0;
        if (menu_sel != old)
            menu_timer = 0;
    }
    if (d1 || d2)
        menu_timer = 0;                 /* on bouge encore : on attend */
    else if (++menu_timer >= MENU_WAIT) {
        opt_mode = menu_sel;
        printf("-> mode %s, %d vies\n",
               opt_mode == 1 ? "Normal" : opt_mode == 2 ? "Tirs" : "Bombes", opt_lives);
        new_game();
        state = ST_GAME;
        menu_timer = 0;
    }
}

/* Écran de fin : grand rectangle de la couleur du gagnant qui clignote */
static void draw_end(void)
{
    memset(regs, 0, sizeof(regs));
    next_spr = 1;
    uint32_t c = (winner == 1) ? COL_PAD1 : COL_PAD2;
    sprite(0, W / 2 - 250, H / 2 - 120, 500, 240, (frame_no & 16) ? c : 0xFFFFFF, 1);
    digit(winner, W / 2 - 30, H / 2 - 50, 0x000000);   /* numéro du gagnant */
}

int main(void)
{
    int fs = open("/dev/sprites", O_RDWR);
    int e0 = open("/dev/encoder0", O_RDONLY);
    int e1 = open("/dev/encoder1", O_RDONLY);
    if (fs < 0 || e0 < 0 || e1 < 0) {
        perror("open (/dev/sprites, /dev/encoder0, /dev/encoder1 : drivers chargés ?)");
        return 1;
    }

    signal(SIGINT, on_sigint);
    srand(1234);

    pad1 = (struct rect){ PAD_MARGIN, H / 2 - PAD_H / 2, PAD_W, PAD_H };
    pad2 = (struct rect){ W - PAD_MARGIN - PAD_W, H / 2 - PAD_H / 2, PAD_W, PAD_H };
    ball = (struct rect){ 0, 0, BALL_SIZE, BALL_SIZE };
    printf("Casse-brique 2 joueurs : choisis le mode à l'écran en tournant un encodeur.\n"
           "Ctrl+C pour quitter.\n");

    write_reg(fs, REG_BG, COL_BG);
    read_encoder(e0);                   /* vide les deltas accumulés pendant le menu */
    read_encoder(e1);

    uint32_t frame, last = 0;
    unsigned missed = 0;

    while (running) {
        if (read(fs, &frame, sizeof(frame)) != sizeof(frame))
            break;                      /* interrompu par Ctrl+C */
        if (last && frame != last + 1)
            missed += frame - last - 1;
        last = frame;

        int32_t d1 = read_encoder(e0), d2 = read_encoder(e1);
        switch (state) {
        case ST_MENU:
            update_menu(d1, d2);
            draw_menu();
            break;
        case ST_GAME:
            update(d1, d2);
            draw();
            break;
        case ST_END:
            frame_no++;
            draw_end();
            if (--end_timer <= 0) {
                state = ST_MENU;
                menu_timer = 0;
            }
            break;
        }
        commit(fs);
    }

    memset(regs, 0, sizeof(regs));      /* efface l'écran en quittant */
    write_reg(fs, REG_BG, 0x000000);
    commit(fs);
    printf("\nFin. Frames manquées : %u\n", missed);
    close(fs); close(e0); close(e1);
    return 0;
}
