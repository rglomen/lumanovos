/* =============================================================================
 *  firefox - LumanovOS Mozilla Firefox ESR baslaticisi (/bin/firefox)
 *
 *  Dock veya terminalden cagrildiginda X11 sunucusunun (:0) calistigindan emin
 *  olur, LumanovOS masaustuyle uyumlu profil ayarlarini hazirlar ve Linux ABI
 *  uzerinden /usr/lib/firefox-esr/firefox-esr ikilisini baslatir.
 * ============================================================================= */
#include "lum.h"

static const char user_js[] =
    "user_pref(\"browser.tabs.remote.autostart\", false);\n"
    "user_pref(\"browser.tabs.remote.separateFileUriProcess\", false);\n"
    "user_pref(\"browser.tabs.remote.separatePrivilegedContentProcess\", false);\n"
    "user_pref(\"extensions.webextensions.remote\", false);\n"
    "user_pref(\"fission.autostart\", false);\n"
    "user_pref(\"layers.acceleration.disabled\", true);\n"
    "user_pref(\"gfx.webrender.software\", true);\n"
    "user_pref(\"gfx.xrender.enabled\", false);\n"
    "user_pref(\"widget.wayland.enabled\", false);\n"
    "user_pref(\"browser.tabs.inTitlebar\", 0);\n"
    "user_pref(\"security.sandbox.content.level\", 0);\n"
    "user_pref(\"security.sandbox.gmp.level\", 0);\n"
    "user_pref(\"media.cubeb.sandbox\", false);\n"
    "user_pref(\"media.navigator.enabled\", false);\n"
    "user_pref(\"media.peerconnection.enabled\", false);\n"
    "user_pref(\"dom.ipc.processCount\", 1);\n"
    "user_pref(\"javascript.options.wasm_signal_handlers\", false);\n"
    "user_pref(\"javascript.options.baselinejit\", true);\n"
    "user_pref(\"javascript.options.ion\", true);\n"
    "user_pref(\"javascript.options.wasm_baselinejit\", false);\n"
    "user_pref(\"javascript.options.wasm_optimizingjit\", false);\n"
    "user_pref(\"toolkit.telemetry.enabled\", false);\n"
    "user_pref(\"toolkit.telemetry.unified\", false);\n"
    "user_pref(\"datareporting.healthreport.uploadEnabled\", false);\n"
    "user_pref(\"datareporting.policy.dataSubmissionEnabled\", false);\n"
    "user_pref(\"app.shield.optoutstudies.enabled\", false);\n"
    "user_pref(\"browser.shell.checkDefaultBrowser\", false);\n"
    "user_pref(\"browser.startup.homepage_override.mstone\", \"ignore\");\n"
    "user_pref(\"browser.startup.homepage\", \"https://example.com/\");\n"
    "user_pref(\"startup.homepage_welcome_url\", \"\");\n"
    "user_pref(\"startup.homepage_welcome_url.additional\", \"\");\n"
    "user_pref(\"browser.aboutwelcome.enabled\", false);\n"
    "user_pref(\"browser.newtabpage.enabled\", false);\n"
    "user_pref(\"network.dns.disableIPv6\", true);\n";

int main(int argc, char **argv) {
    struct lum_procinfo procs[64];
    int np = ps(procs, 64);
    bool has_x11 = false, has_ff = false;
    for (int i = 0; i < np; i++) {
        if (!strcmp(procs[i].name, "xsunucu")) has_x11 = true;
        if (!strcmp(procs[i].name, "firefox-esr")) has_ff = true;
    }

    if (has_ff && argc <= 1)
        return 0;

    if (!has_x11) {
        char *xargv[] = {"xsunucu", 0};
        spawn(LUM_BIN "xsunucu", xargv, SPAWN_DETACH);
        sleep_ms(150);
    }

    const char *home = home_dir();
    if (!home || !home[0]) home = "/home/lumanov";

    char moz_dir[128], prof_dir[160], ujs_path[192], lock1[192], lock2[192];
    snprintf(moz_dir, sizeof moz_dir, "%s/.mozilla", home);
    snprintf(prof_dir, sizeof prof_dir, "%s/.mozilla/default", home);
    snprintf(ujs_path, sizeof ujs_path, "%s/user.js", prof_dir);
    snprintf(lock1, sizeof lock1, "%s/lock", prof_dir);
    snprintf(lock2, sizeof lock2, "%s/.parentlock", prof_dir);

    mkdir("/tmp");
    mkdir(moz_dir);
    mkdir(prof_dir);

    if (!has_ff) {
        unlink(lock1);
        unlink(lock2);
    }

    int fd = open(ujs_path, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd >= 0) {
        write(fd, user_js, sizeof(user_js) - 1);
        close(fd);
    }

    const char *url = (argc > 1 && argv[1] && argv[1][0]) ? argv[1] : "https://example.com/";
    char *ff_argv[] = {"firefox-esr", "--no-remote", "-profile", prof_dir, (char *)url, 0};
    int pid = spawn("/usr/lib/firefox-esr/firefox-esr", ff_argv, SPAWN_DETACH);
    if (pid < 0) {
        printf("firefox: /usr/lib/firefox-esr/firefox-esr baslatilamadi (%d)\n", pid);
        return 1;
    }
    return 0;
}
