/*
 * Concurrent guest fault metadata regression. The same libc-free i386 ELF
 * runs on Linux and in Boxedwine, without a Wine filesystem or demo code.
 *
 * The clone flags and child stack follow the Linux pthread ABI supported by
 * Boxedwine. Allocate the TLS selector with set_thread_area instead of assuming
 * the host kernel's selector number. The worker itself does not use TLS.
 * Each of 16 threads faults on its own page 256 times and checks both si_addr
 * and saved CR2 against the address in its saved EAX. No sleeps hide races.
 */
/* Independent i386 Linux signal ABI test: no libc or allocator. */
typedef unsigned int u32;
static volatile u32 ready,done,failures,deliveries;
static u32 pages;
struct tls_desc {u32 entry,base,limit,flags;} tls[16];
static u32 tids[16], tls_storage[16];
static struct tls_desc parent_tls;
struct mismatch {u32 expected,seen,cr2,code;} errors[16];
struct action {u32 handler,flags,restorer,mask[2];} action;
static int sys3(int n,int a,int b,int c) {
 int r;__asm__ volatile("int $0x80":"=a"(r):"a"(n),"b"(a),"c"(b),"d"(c):"memory");return r;
}
static void exit_all(int status) {sys3(252,status,0,0);for(;;){}}
static void yield(void){sys3(158,0,0,0);}
static void line(const char *s){u32 n=0;while(s[n])++n;sys3(4,1,(int)s,n);}
static void number(u32 v){char b[12];u32 n=0,j;char t;do{b[n++]=(char)('0'+v%10);v/=10;}while(v);for(j=0;j<n/2;++j){t=b[j];b[j]=b[n-1-j];b[n-1-j]=t;}b[n]=0;line(b);}
static void hex(u32 v){char b[9];u32 i;for(i=0;i<8;++i)b[i]="0123456789abcdef"[(v>>(28-i*4))&15];b[8]=0;line(b);}
int syscall6(int n,int a,int b,int c,int d,int e,int f);
int start_thread(void *stack,u32 index,struct tls_desc *tls,u32 *tid);
void worker(u32 index);
void restore(void);
__asm__(
 ".text\n.global syscall6\nsyscall6:\npush %ebp\npush %edi\npush %esi\npush %ebx\n"
 "mov 20(%esp),%eax\nmov 24(%esp),%ebx\nmov 28(%esp),%ecx\nmov 32(%esp),%edx\nmov 36(%esp),%esi\nmov 40(%esp),%edi\nmov 44(%esp),%ebp\nint $0x80\npop %ebx\npop %esi\npop %edi\npop %ebp\nret\n"
 ".global start_thread\nstart_thread:\nmov 4(%esp),%ecx\nsub $16,%ecx\nmov 8(%esp),%eax\nmov %eax,12(%ecx)\nmovl $worker,8(%ecx)\npush %ebx\npush %esi\npush %edi\npush %ebp\n"
 "mov $120,%eax\nmov $0x3d0f00,%ebx\nmov 32(%esp),%edx\nmov 28(%esp),%esi\nmov %edx,%edi\nint $0x80\ntest %eax,%eax\njz 1f\npop %ebp\npop %edi\npop %esi\npop %ebx\nret\n"
 "1: add $8,%esp\njmp *(%esp)\n"
 ".global restore\nrestore:\nmov $173,%eax\nint $0x80\n"
 ".global _start\n_start:\ncall run\nmov %eax,%ebx\nmov $252,%eax\nint $0x80\n");

static void handler(int signal,u32 *info,u32 *context) {
 u32 expected=context[16],cr2=context[26]; /* i386 ucontext: saved EAX and CR2 */
 u32 pc=context[19];
 if(*(unsigned short *)pc!=0x008b || expected<pages || expected>=pages+16*4096){line("UNEXPECTED FAULT\n");exit_all(2);}
 if(signal!=11 || info[0]!=11 || info[2]!=2 || info[3]!=expected || cr2!=expected){
  u32 i=__sync_fetch_and_add(&failures,1);
  if(i<16) errors[i]=(struct mismatch){expected,info[3],cr2,info[2]};
 }
 __sync_fetch_and_add(&deliveries,1);
 context[19]+=2;
}
void worker(u32 index) {
 u32 round;
 for(round=0;round<256;++round){
  u32 address=pages+index*4096;
  __sync_add_and_fetch(&ready,1);
  while(__atomic_load_n(&ready,__ATOMIC_ACQUIRE)<(round+1)*16)yield();
  __asm__ volatile("mov (%%eax),%%eax":"+a"(address)::"memory");
 }
 __sync_add_and_fetch(&done,1);
 sys3(1,0,0,0);for(;;){}
}
int run(void) {
 u32 i;int result;
 pages=(u32)syscall6(192,0,16*4096,0,0x22,-1,0);
 if(pages>=0xfffff000u)return 2;
 action.handler=(u32)handler;action.flags=0x04000004;action.restorer=(u32)restore;
 result=syscall6(174,11,(int)&action,0,8,0,0);if(result){line("SIGACTION FAIL\n");return 2;}
 parent_tls=(struct tls_desc){0xffffffffu,(u32)&tls_storage[0],0xfffff,0x51};
 result=sys3(243,(int)&parent_tls,0,0);
 if(result){line("TLS FAIL errno=");number((u32)-result);line("\n");return 2;}
 for(i=0;i<16;++i){
  u32 stack=(u32)syscall6(192,0,128*1024,3,0x22,-1,0);
  if(stack>=0xfffff000u)return 2;
  tls[i]=(struct tls_desc){parent_tls.entry,(u32)&tls_storage[i],0xfffff,0x51};
  result=start_thread((void *)(stack+128*1024),i,&tls[i],&tids[i]);
  if(result<0){line("CLONE FAIL errno=");number((u32)-result);line("\n");return 2;}
 }
 while(__atomic_load_n(&done,__ATOMIC_ACQUIRE)!=16)yield();
 for(i=0;i<failures && i<16;++i){line("expected=");hex(errors[i].expected);line(" seen=");hex(errors[i].seen);line(" cr2=");hex(errors[i].cr2);line(" code=");number(errors[i].code);line("\n");}
 line(failures || deliveries!=4096 ? "SIGINFO FAIL failures=" : "SIGINFO PASS failures=");number(failures);line(" deliveries=");number(deliveries);line(" expected=4096\n");
 return failures || deliveries!=4096;
}
