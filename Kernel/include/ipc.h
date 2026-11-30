#pragma once
/* IPC: paylasilan bellek bolgeleri ve mesaj kapilari (portlar).
 * Pencere sunucusu ile uygulamalar bunlarla konusur. */
#include <stdbool.h>
#include <stdint.h>
#include "abi.h"

#define SHM_BASE 0x0000500000000000ULL     /* kullanici adres alaninda paylasilan bolgeler */
#define FB_BASE  0x0000400000000000ULL     /* ekran tamponu (pencere sunucusu) */

int64_t shm_syscall(uint64_t op, uint64_t a, uint64_t b);
int64_t port_syscall(uint64_t op, uint64_t a, uint64_t b, uint64_t c);
/* kernelden (kesme baglaminda da) mesaj gonder; mouse=true ise ayni tusla
 * bekleyen son fare mesajiyla birlestirilir */
int     port_post(int port, const void *data, int len, bool merge_mouse);
bool    port_has_msg(int id);
void   *port_wait_chan(int id);
void    ipc_task_exit(int pid, int code);
