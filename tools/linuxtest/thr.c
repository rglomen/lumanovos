/* LumanovOS Linux katmani testi: pthread, mutex, cond, join, TLS */
#include <pthread.h>
#include <stdio.h>
#include <unistd.h>
#include <sys/syscall.h>
static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t c = PTHREAD_COND_INITIALIZER;
static long total;
static int ready;
static __thread int tls_val;
static void *worker(void *arg) {
    long id = (long)arg;
    tls_val = (int)id * 100;
    for (int i = 0; i < 100000; i++) { pthread_mutex_lock(&m); total++; pthread_mutex_unlock(&m); }
    pthread_mutex_lock(&m); ready++; pthread_cond_signal(&c); pthread_mutex_unlock(&m);
    return (void *)(long)(tls_val + (int)syscall(SYS_gettid) * 0);
}
int main(void) {
    pthread_t t[4];
    for (long i = 0; i < 4; i++) if (pthread_create(&t[i], 0, worker, (void *)(i + 1))) { printf("pthread_create HATA\n"); return 1; }
    pthread_mutex_lock(&m); while (ready < 4) pthread_cond_wait(&c, &m); pthread_mutex_unlock(&m);
    long sum = 0;
    for (int i = 0; i < 4; i++) { void *r; pthread_join(t[i], &r); sum += (long)r; }
    printf("thr: toplam=%ld (beklenen 400000) tls_toplam=%ld (beklenen 1000) pid=%d\n", total, sum, getpid());
    return total == 400000 && sum == 1000 ? 0 : 1;
}
