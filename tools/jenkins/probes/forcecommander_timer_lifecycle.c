/* Guest-only diagnostic. Never run this executable directly on the host.
 * Loads the exact original/candidate SMUSH DLL and exercises its real timer
 * entry points, with a deliberately blocked callback and real Win32 waits.
 * The watchdog has a bound; production waits have no arbitrary timeout.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <string.h>

typedef int (__cdecl *start_fn)(int,int);
typedef void (__cdecl *stop_fn)(void);
typedef int (__cdecl *add_fn)(void*,int,int,void*);
typedef void (__cdecl *cancel_fn)(int);
static BYTE *module;
static HANDLE entered,release_callback,callback_finished,operation_done,operation_started;
static volatile LONG in_callback,release_while_active;
static int timer_id,mode;
static cancel_fn cancel_timer;
static stop_fn stop_worker,release_module;

static __declspec(noreturn) void fail(const char *message) {
    printf("PROBE_ERROR %s winerr=%lu\n",message,GetLastError());
    fflush(stdout);ExitProcess(3);
}
static DWORD WINAPI watchdog(void *ignored) {
    (void)ignored;Sleep(30000);fail("watchdog expired");
}
static void __cdecl callback(int id,void *context) {
    (void)context;
    InterlockedExchange(&in_callback,1);
    if(mode==3)cancel_timer(id); /* Recursive mutex: no self-cancel deadlock. */
    SetEvent(entered);
    if(WaitForSingleObject(release_callback,15000)!=WAIT_OBJECT_0)
        fail("callback release wait");
    InterlockedExchange(&in_callback,0);
    SetEvent(callback_finished);
}
static int __cdecl release_service(void *value) {
    if(value!=(void*)0x12345678)fail("unexpected memory service handle");
    if(in_callback)InterlockedExchange(&release_while_active,1);
    return 0;
}
static DWORD WINAPI operation(void *ignored) {
    (void)ignored;SetEvent(operation_started);
    if(mode==0)cancel_timer(timer_id);
    else if(mode==1)stop_worker();
    else release_module();
    SetEvent(operation_done);return 0;
}
int main(int argc,char **argv) {
    start_fn start;add_fn add;
    HANDLE worker,duplicate,op;DWORD early,joined;
    void *table[4]={0,0,0,(void*)release_service};
    int expected_block,i,bad=0;
    if(argc!=3){fprintf(stderr,"usage: guest-probe dll cancel|stop|release|selfcancel|immediate|refcount\n");return 3;}
    mode=!strcmp(argv[2],"cancel")?0:!strcmp(argv[2],"stop")?1:!strcmp(argv[2],"release")?2:!strcmp(argv[2],"selfcancel")?3:!strcmp(argv[2],"immediate")?4:!strcmp(argv[2],"refcount")?5:-1;
    if(mode<0)return 3;
    CreateThread(0,0,watchdog,0,0,0);
    /* Exercise loader rebasing, including the old absolute operand relocations
       replaced by relative branch instructions in the candidate. */
    /* Wine may already have a module at the preferred address; that also
       forces rebasing. The loaded base below is the authoritative check. */
    VirtualAlloc((void*)0x10000000,0x55000,MEM_RESERVE,PAGE_NOACCESS);
    module=(BYTE*)LoadLibraryA(argv[1]);
    if(!module)fail("LoadLibrary");
    if(module==(BYTE*)0x10000000)fail("DLL was not rebased");
    printf("MODULE base=%p mode=%s\n",module,argv[2]);fflush(stdout);
    start=(start_fn)(module+0x13430);stop_worker=(stop_fn)(module+0x13560);
    add=(add_fn)(module+0x135b0);cancel_timer=(cancel_fn)(module+0x13620);
    release_module=(stop_fn)(module+0x13410);
    /* Suppress unrelated cooperative job dispatch in this isolated fixture.
       The actual OS worker and timer callback dispatch are unmodified. */
    *(DWORD*)(module+0x28b58)=1;
    *(void***)(module+0x288a0)=table;
    *(void**)(module+0x28810)=(void*)0x12345678;
    if(mode>=4) {
        for(i=0;i<(mode==4?50:1);++i) {
            if(start(0,0)!=0)fail("stress start");
            worker=*(HANDLE*)(module+0x28b30);
            if(!DuplicateHandle(GetCurrentProcess(),worker,GetCurrentProcess(),&duplicate,0,FALSE,DUPLICATE_SAME_ACCESS))fail("stress duplicate");
            if(mode==5) {
                if(start(0,0)!=0)fail("second reference start");
                stop_worker();
                if(*(DWORD*)(module+0x28b50)!=1||WaitForSingleObject(duplicate,0)!=WAIT_TIMEOUT)fail("first release stopped shared worker");
            }
            stop_worker();
            if(WaitForSingleObject(duplicate,0)!=WAIT_OBJECT_0)++bad;
            if(WaitForSingleObject(duplicate,5000)!=WAIT_OBJECT_0)fail("stress worker drain");
            CloseHandle(duplicate);
        }
        printf("STOPS_WITH_LIVE_WORKER=%d cycles=%d\nPROBE_%s %s\n",bad,i,bad?"FAIL":"PASS",argv[2]);
        return bad?2:0;
    }
    entered=CreateEventA(0,TRUE,FALSE,0);
    release_callback=CreateEventA(0,TRUE,mode==3,0);
    callback_finished=CreateEventA(0,TRUE,FALSE,0);
    operation_done=CreateEventA(0,TRUE,FALSE,0);
    operation_started=CreateEventA(0,TRUE,FALSE,0);
    if(start(0,0)!=0)fail("start failed");
    cancel_timer(0);cancel_timer(-1);cancel_timer(20); /* Original no-op bounds. */
    timer_id=add((void*)callback,19886,2,0);
    if(timer_id<=0)fail("register callback");
    if(WaitForSingleObject(entered,5000)!=WAIT_OBJECT_0)fail("callback not entered");
    worker=*(HANDLE*)(module+0x28b30);
    if(!DuplicateHandle(GetCurrentProcess(),worker,GetCurrentProcess(),&duplicate,0,FALSE,DUPLICATE_SAME_ACCESS))
        fail("duplicate worker handle");
    if(mode==3) {
        if(WaitForSingleObject(callback_finished,5000)!=WAIT_OBJECT_0)fail("self-cancel did not finish");
        stop_worker();
        if(WaitForSingleObject(duplicate,0)!=WAIT_OBJECT_0)fail("self-cancel worker join");
        printf("PROBE_PASS selfcancel\n");return 0;
    }
    op=CreateThread(0,0,operation,0,0,0);
    if(!op)fail("operation thread");
    if(WaitForSingleObject(operation_started,5000)!=WAIT_OBJECT_0)fail("operation did not start");
    early=WaitForSingleObject(operation_done,300);
    expected_block=(early==WAIT_TIMEOUT);
    printf("BLOCKED_UNTIL_CALLBACK_FINISHED=%d callback_active=%ld release_while_active=%ld\n",expected_block,in_callback,release_while_active);fflush(stdout);
    SetEvent(release_callback);
    if(WaitForSingleObject(op,10000)!=WAIT_OBJECT_0)fail("operation did not finish");
    if(mode==0)stop_worker();
    joined=WaitForSingleObject(duplicate,0);
    printf("WORKER_JOINED_ON_RETURN=%d callback_active=%ld release_while_active=%ld\n",joined==WAIT_OBJECT_0,in_callback,release_while_active);fflush(stdout);
    /* Drain original negative-control worker too before process cleanup. */
    if(WaitForSingleObject(duplicate,5000)!=WAIT_OBJECT_0)fail("worker did not drain");
    CloseHandle(duplicate);CloseHandle(op);
    if(!expected_block||joined!=WAIT_OBJECT_0||in_callback||release_while_active){printf("PROBE_FAIL lifecycle contract\n");return 2;}
    printf("PROBE_PASS %s\n",argv[2]);return 0;
}
