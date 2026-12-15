/* Compile against the configured Wine 11 Unix parser. See ../README.md.
 * Use the real wait and disable routines without depending on codec timing. */
#include "wg_parser.c"

static struct wg_parser parser;
static struct wg_parser_stream stream;
static pthread_cond_t ready = PTHREAD_COND_INITIALIZER;
static int started;

static void *read_one(void *arg)
{
    GstBuffer *buf;
    pthread_mutex_lock(&parser.mutex);
    started = 1;
    pthread_cond_signal(&ready);
    buf = wait_parser_stream_buffer(&parser, &stream);
    pthread_mutex_unlock(&parser.mutex);
    return buf;
}

int main(void)
{
    wg_parser_stream_t handle = (ULONG_PTR)&stream;
    pthread_t reader;
    int i;
    void *result;

    stream.parser = &parser;
    pthread_mutex_init(&parser.mutex, NULL);
    pthread_cond_init(&stream.event_cond, NULL);
    pthread_cond_init(&stream.event_empty_cond, NULL);

    for (i = 0; i < 1000; ++i)
    {
        started = 0;
        stream.enabled = true;
        pthread_mutex_lock(&parser.mutex);
        if (pthread_create(&reader, NULL, read_one, NULL)) return 1;
        while (!started) pthread_cond_wait(&ready, &parser.mutex);
        /* The reader releases this mutex only once it is in the buffer wait. */
        pthread_mutex_unlock(&parser.mutex);
        if (wg_parser_stream_disable(&handle)) return 2;
        if (pthread_join(reader, &result) || result || stream.enabled) return 3;
    }
    pthread_cond_destroy(&ready);
    pthread_cond_destroy(&stream.event_cond);
    pthread_cond_destroy(&stream.event_empty_cond);
    pthread_mutex_destroy(&parser.mutex);
    printf("%d blocked GStreamer buffer reads cancelled\n", i);
    return 0;
}
