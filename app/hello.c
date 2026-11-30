/* hello - ilk kullanici programi */
#include "lum.h"

int main(int argc, char **argv) {
    printf("Merhaba LumanovOS! Ben pid %d, ring 3'te calisiyorum.\n", getpid());
    for (int i = 0; i < argc; i++) printf("  argv[%d] = \"%s\"\n", i, argv[i]);
    return 0;
}
