/* df - disk kullanimi */
#include "lum.h"

int main(void) {
    struct lum_fsinfo fi;
    fsinfo(&fi);
    char t[16], u[16], f[16];
    format_size(fi.total_blocks * fi.block_size, t, sizeof t);
    format_size((fi.total_blocks - fi.free_blocks) * fi.block_size, u, sizeof u);
    format_size(fi.free_blocks * fi.block_size, f, sizeof f);
    printf("Dosya sistemi  Boyut      Dolu       Bos        Blok(bos/toplam)  Inode(bos)\n");
    printf("%-14s %-10s %-10s %-10s %lu/%lu        %lu\n", fi.label, t, u, f,
           fi.free_blocks, fi.total_blocks, fi.free_inodes);
    printf("Aygit: %s%s\n", fi.device, fi.live ? "  (CANLI MOD: RAM kopyasi, degisiklikler kalici degil)" : "");
    return 0;
}
