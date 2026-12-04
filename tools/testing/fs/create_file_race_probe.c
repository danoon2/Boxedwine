#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
/* Simultaneous creators must share one inode and one set of contents. */
static int exclusive;
static pthread_barrier_t gate;
static struct { int fd, error; unsigned long long ino; } slots[4];
static unsigned rounds=1000, bad_open, bad_inode, bad_data, bad_unlink;
static const char *path="/tmp/create-file-race.tmp";
static void *creator(void *arg) {
    unsigned id=(unsigned)(unsigned long)arg;
    for(unsigned n=0;n<rounds;n++) {
        pthread_barrier_wait(&gate);
        struct stat st;unsigned char byte=0xa0+id;
        slots[id].error=0;slots[id].ino=0;
        slots[id].fd=open(path,O_CREAT|O_RDWR|(exclusive?O_EXCL:0),0600);
        if(slots[id].fd<0)slots[id].error=errno;
        else if(fstat(slots[id].fd,&st))slots[id].error=errno;
        else {slots[id].ino=st.st_ino;if(pwrite(slots[id].fd,&byte,1,id)!=1)slots[id].error=errno?errno:EIO;}
        pthread_barrier_wait(&gate);
        pthread_barrier_wait(&gate);
        if(slots[id].fd>=0)close(slots[id].fd);
        pthread_barrier_wait(&gate);
    }
    return NULL;
}
int main(int argc,char **argv) {
    pthread_t threads[4];setvbuf(stdout,NULL,_IONBF,0);
    if(argc>1)rounds=strtoul(argv[1],NULL,10);
    if(!rounds)return 2;
    if(argc>2) { if(strcmp(argv[2],"exclusive"))return 2; exclusive=1; }
    alarm(120);mkdir("/tmp",0700);unlink(path);
    if(pthread_barrier_init(&gate,NULL,5))return 2;
    for(unsigned i=0;i<4;i++)if(pthread_create(&threads[i],NULL,creator,(void *)(unsigned long)i))return 2;
    for(unsigned n=0;n<rounds;n++) {
        pthread_barrier_wait(&gate);pthread_barrier_wait(&gate);
        unsigned successes=0;
        for(unsigned i=0;i<4;i++) {
            if(exclusive) {
                if(slots[i].fd>=0) {
                    unsigned char got=0;
                    successes++;
                    if(slots[i].error || pread(slots[i].fd,&got,1,i)!=1 || got!=0xa0+i)bad_data++;
                } else if(slots[i].error!=EEXIST)bad_open++;
                continue;
            }
            if(slots[i].error)bad_open++;
            if(slots[i].ino!=slots[0].ino) {
                if(bad_inode<10)printf("CREATE inode round=%u thread=%u expected=%llu actual=%llu\n",n,i,slots[0].ino,slots[i].ino);
                bad_inode++;
            }
            if(slots[i].fd>=0) {
                unsigned char got[4]={0};const unsigned char expected[4]={0xa0,0xa1,0xa2,0xa3};
                if(pread(slots[i].fd,got,4,0)!=4 || memcmp(got,expected,4))bad_data++;
            }
        }
        if(exclusive && successes!=1)bad_open++;
        if(unlink(path))bad_unlink++;
        pthread_barrier_wait(&gate);pthread_barrier_wait(&gate);
    }
    for(unsigned i=0;i<4;i++)pthread_join(threads[i],NULL);
    alarm(0);pthread_barrier_destroy(&gate);
    unsigned errors=bad_open+bad_inode+bad_data+bad_unlink;
    printf("CREATE %s rounds=%u exclusive=%d open=%u inode=%u data=%u unlink=%u\n",errors?"FAIL":"PASS",rounds,exclusive,bad_open,bad_inode,bad_data,bad_unlink);
    return errors?1:0;
}
