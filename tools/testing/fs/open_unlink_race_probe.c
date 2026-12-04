/* Concurrent open/close versus unlink; no Wine or application code involved. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

static pthread_barrier_t start;
static atomic_uint opened, removed, errors;
static atomic_int done;
static const char *path = "/tmp/open-unlink-race.tmp";
static unsigned rounds = 20000;

static void *reader(void *arg)
{
    unsigned id = (unsigned)(unsigned long)arg;
    pthread_barrier_wait(&start);
    while (!atomic_load(&done)) {
        int fd = open(path, O_RDONLY);
        if (fd < 0) {
            if (errno != ENOENT) atomic_fetch_add(&errors, 1);
            sched_yield();
            continue;
        }
        unsigned n = atomic_fetch_add(&opened, 1);
        if ((n + id) % 2 == 0) sched_yield();
        if (close(fd)) atomic_fetch_add(&errors, 1);
    }
    return NULL;
}

int main(int argc, char **argv)
{
    pthread_t threads[4];
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc > 1) rounds = strtoul(argv[1], NULL, 10);
    if (!rounds) return 2;
    mkdir("/tmp", 0700);
    unlink(path);
    if (pthread_barrier_init(&start, NULL, 5)) return 2;
    for (unsigned i = 0; i < 4; i++)
        if (pthread_create(&threads[i], NULL, reader, (void *)(unsigned long)i)) return 2;
    pthread_barrier_wait(&start);
    for (unsigned i = 0; i < rounds; i++) {
        /* Only this thread creates names, isolating the handle lifetime race
         * from concurrent pathname creation. Readers may legitimately miss it. */
        int fd = open(path, O_CREAT | O_RDWR, 0600);
        if (fd < 0) atomic_fetch_add(&errors, 1);
        else if (close(fd)) atomic_fetch_add(&errors, 1);
        sched_yield();
        if (!unlink(path)) atomic_fetch_add(&removed, 1);
        else atomic_fetch_add(&errors, 1);
        if (i % 1000 == 0)
            printf("OPEN_UNLINK progress=%u opened=%u removed=%u errors=%u\n",
                   i, opened, removed, errors);
    }
    atomic_store(&done, 1);
    for (unsigned i = 0; i < 4; i++) pthread_join(threads[i], NULL);
    pthread_barrier_destroy(&start);
    int passed = !errors && opened && removed == rounds;
    printf("OPEN_UNLINK %s opened=%u removed=%u expected=%u errors=%u\n",
           passed ? "PASS" : "FAIL", opened, removed, rounds, errors);
    return passed ? 0 : 1;
}
