#pragma once
/* Ses: suruculer (HD Audio, AC97) tek bir DMA tamponunu 48 kHz / 16 bit /
 * stereo calar. Sistem sesleri kernelde tamsayi aritmetigiyle sentezlenir. */
#include <stdbool.h>
#include <stdint.h>

struct snd_drv {
    char name[40];
    int  (*start)(void *buf, uint32_t bytes);   /* buf: fiziksel = sanal */
    void (*stop)(void);
    bool cyclic;                        /* tampon donguyle calar: sure bitince durdurulmali */
};

void    snd_register(struct snd_drv *d);
void    hda_init(void);
void    ac97_init(void);
void    sound_start(void);              /* sentez tamponu + durdurma gorevi */
void    sound_play(int id);             /* SOUND_* */
void    sound_set_volume(int v);        /* 0..100 */
void    sound_set_mute(bool m);
int64_t sound_syscall(uint64_t op, uint64_t a);
