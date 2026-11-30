/* gtkolay: GTK3 olay test araci (Linux/musl). libgtk-3'u dlopen ile yukler,
 * bir pencere acar ve gelen her GDK olayini yazar. X sunucusu hata ayiklama icin. */
#include <dlfcn.h>
#include <stdio.h>
#include <stdint.h>

typedef void *(*fn_p)();
static int (*p_printf)(const char *, ...) = printf;

static int on_event(void *w, void *ev, void *d) {
    (void)w; (void)d;
    int type = *(int *)ev;
    if (type == 31) {           /* GDK_SCROLL */
        uint32_t t = *(uint32_t *)((char *)ev + 20);
        int dir = *(int *)((char *)ev + 44);
        double x = *(double *)((char *)ev + 24), y = *(double *)((char *)ev + 32);
        p_printf("gtkolay: SCROLL yon=%d t=%u x=%.0f y=%.0f\n", dir, t, x, y);
    } else if (type != 3 && type != 2) {
        p_printf("gtkolay: olay %d\n", type);
    }
    fflush(stdout);
    return 0;
}

int main(void) {
    void *g = dlopen("libgtk-3.so.0", RTLD_NOW | RTLD_GLOBAL);
    if (!g) { printf("dlopen: %s\n", dlerror()); return 1; }
    void (*gtk_init)(int *, char ***) = dlsym(g, "gtk_init");
    void *(*gtk_window_new)(int) = dlsym(g, "gtk_window_new");
    void (*gtk_widget_add_events)(void *, int) = dlsym(g, "gtk_widget_add_events");
    unsigned long (*g_signal_connect_data)(void *, const char *, void *, void *, void *, int) = dlsym(g, "g_signal_connect_data");
    void (*gtk_widget_show_all)(void *) = dlsym(g, "gtk_widget_show_all");
    void (*gtk_window_set_default_size)(void *, int, int) = dlsym(g, "gtk_window_set_default_size");
    void (*gtk_main)(void) = dlsym(g, "gtk_main");
    gtk_init(0, 0);
    void *w = gtk_window_new(0);
    gtk_window_set_default_size(w, 300, 200);
    gtk_widget_add_events(w, (1 << 8) | (1 << 9) | (1 << 21) | (1 << 23));   /* press/release/scroll/smooth */
    g_signal_connect_data(w, "event", (void *)on_event, 0, 0, 0);
    gtk_widget_show_all(w);
    printf("gtkolay: hazir\n");
    fflush(stdout);
    gtk_main();
    return 0;
}
