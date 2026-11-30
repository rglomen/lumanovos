/* whoami - oturumdaki kullanici */
#include "lum.h"

int main(void) {
    struct user u;
    int uid = getuid();
    if (user_by_uid(uid, &u) == 0) printf("%s (uid %d%s)\n", u.name, uid, u.admin ? ", yonetici" : "");
    else printf("uid %d\n", uid);
    return 0;
}
