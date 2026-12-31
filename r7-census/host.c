#include <hsa/hsa.h>
#include <hsa/hsa_ext_amd.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdbool.h>
#include <time.h>
#include <inttypes.h>
static unsigned expected[4];
#if (defined(R7_MATRIX) + defined(R7_FMA) + defined(R7_SIMD)) > 1
#error Choose one probe variant
#elif defined(R7_MATRIX)
#include "matrix_host.h"
#define PROBE_NAME "matrix_census"
enum { WORDS = MATRIX_WORDS };
#elif defined(R7_FMA)
#include "fp_reference.h"
#define PROBE_NAME "fp_census"
enum { WORDS = 4 };
#elif defined(R7_SIMD)
#define PROBE_NAME "simd_census"
enum { WORDS = 2 };
#else
#error "Select a probe"
#endif
static double stamp(void){
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC,&t)) abort();
    return t.tv_sec+t.tv_nsec*1e-9;
}
static void stage(const char *name,int round){
    printf("mono=%.6f stage=%s trial=%d\n",stamp(),name,round);
}
/* stdout is unbuffered. Keep the entry marker even if ROCr never returns. */
static void loader_mark(const char *point){
    printf("loader=%s mono=%.6f\n",point,stamp());
}
#define CHECK(x) do { hsa_status_t e_=(x); if(e_!=HSA_STATUS_SUCCESS){ const char *why=NULL; hsa_status_string(e_,&why);fprintf(stderr,"line %d: %s: 0x%x %s\n",__LINE__,#x,e_,why?why:"unknown");exit(2); } } while(0)
#define REQUIRE(v) do{if(!(v)){fprintf(stderr,"line %d: required %s\n",__LINE__,#v);exit(3);}}while(0)
static hsa_agent_t gpu,cpu;
static unsigned matches=0, ncu=0;
static hsa_region_t mem;
static hsa_status_t agent(hsa_agent_t a,void *unused){
    hsa_device_type_t type; char name[64]={0};
    CHECK(hsa_agent_get_info(a,HSA_AGENT_INFO_DEVICE,&type));
    if(type==HSA_DEVICE_TYPE_CPU){cpu=a;return HSA_STATUS_SUCCESS;}
    if(type!=HSA_DEVICE_TYPE_GPU)return HSA_STATUS_SUCCESS;
    CHECK(hsa_agent_get_info(a,HSA_AGENT_INFO_NAME,name));
    if(strcmp(name,"gfx906")!=0)return HSA_STATUS_SUCCESS;
    uint32_t bus=0,dom=0;
    CHECK(hsa_agent_get_info(a,(hsa_agent_info_t)HSA_AMD_AGENT_INFO_BDFID,&bus));
    CHECK(hsa_agent_get_info(a,(hsa_agent_info_t)HSA_AMD_AGENT_INFO_DOMAIN,&dom));
    if(dom!=0 || bus!=0x2f00)return HSA_STATUS_SUCCESS;
    CHECK(hsa_agent_get_info(a,(hsa_agent_info_t)HSA_AMD_AGENT_INFO_COMPUTE_UNIT_COUNT,&ncu));
    printf("gfx906 domain=%u bdf=%04x HSA_CUs=%u\n",dom,bus,ncu);
    if(dom==0 && bus==0x2f00){gpu=a;matches++;}
    return HSA_STATUS_SUCCESS;
}
static hsa_status_t region(hsa_region_t r,void *unused){
    hsa_region_segment_t seg;uint32_t f;bool ok;
    CHECK(hsa_region_get_info(r,HSA_REGION_INFO_SEGMENT,&seg));
    if(seg!=HSA_REGION_SEGMENT_GLOBAL)return HSA_STATUS_SUCCESS;
    CHECK(hsa_region_get_info(r,HSA_REGION_INFO_GLOBAL_FLAGS,&f));
    CHECK(hsa_region_get_info(r,HSA_REGION_INFO_RUNTIME_ALLOC_ALLOWED,&ok));
    if(ok && (f&HSA_REGION_GLOBAL_FLAG_KERNARG) && (f&HSA_REGION_GLOBAL_FLAG_FINE_GRAINED))mem=r;
    return HSA_STATUS_SUCCESS;
}
static void qerror(hsa_status_t e,hsa_queue_t *q,void *ud){fprintf(stderr,"HSA queue error %x\n",e);_Exit(4);}
static uint32_t answer(uint32_t i){
    uint32_t v=i^0x9e3779b9u;
    for(uint32_t k=0;k<24;k++)v=(v^(v>>13))*0x85ebca6bu+k;
    return v;
}
enum { N=64*4096 };
#ifdef R7_MATRIX
_Static_assert(N==AREA*COPIES && N*WORDS==INPUT_BASE, "matrix grid/ABI mismatch");
enum { BUFFER_WORDS = INPUT_BASE+MATRIX_INPUTS };
#else
enum { BUFFER_WORDS = N*WORDS };
#endif

#ifdef R7_FMA
/* Only called after the item IDs and all integer results have been checked. */
static void check_fp(const uint32_t *out, int trial, unsigned p){
    unsigned different=0, errors=0, seen[4]={0};
    for (unsigned i=0; i<N; ++i){
        const uint32_t *r=out+WORDS*i;
        struct fp_result ref=reference(i,r[1],p);
        unsigned se=r[0]>>5, cu=r[0]&15, value=r[p==23 ? 2 : 3];
        if (value!=ref.fused){
            if (!errors) fprintf(stderr,
                "first FP mismatch: item=%u SE=%u CU=%u got=%08x expected=%08x\n",
                i,se,cu,value,ref.fused);
            ++errors;
        } else if (ref.fused!=ref.split){
            ++different;
            seen[se] |= 1u << cu;
        }
    }
    printf("fp trial=%d bits=%d errors=%u/%u fused_distinct=%u witness=%04x,%04x,%04x,%04x\n",
           trial,p==23 ? 32 : 16,errors,N,different,seen[0],seen[1],seen[2],seen[3]);
    REQUIRE(!errors);
    for (int j=0;j<4;++j) REQUIRE(seen[j]==expected[j]);
}
#endif

static int finish_code(int fd, hsa_code_object_reader_t rdr, hsa_executable_t exe){
    CHECK(hsa_executable_destroy(exe));
    CHECK(hsa_code_object_reader_destroy(rdr));
    REQUIRE(close(fd)==0);
    stage("shutdown",0);CHECK(hsa_shut_down());
    stage("finished",0);return 0;
}

int main(int argc,char **argv){
    REQUIRE(argc==2 && getuid()!=0 && geteuid()!=0);
    char *end=NULL;
    unsigned long enabled=strtoul(argv[1],&end,0);
    REQUIRE(end!=argv[1] && !*end && enabled>0 && enabled<=15);
    for(unsigned se=0;se<4;se++) expected[se]=(enabled & (1u<<se)) ? 0xffffu : 0x7fffu;
    REQUIRE(!getenv("HSA_OVERRIDE_GFX_VERSION") && !getenv("HSA_CU_MASK"));
    setbuf(stdout,NULL);
    stage("init",0); CHECK(hsa_init());
    stage("enumerate",0); CHECK(hsa_iterate_agents(agent,NULL));
    REQUIRE(matches==1 && cpu.handle && ncu==60u+__builtin_popcount((unsigned)enabled));
    stage("load-code",0);
    CHECK(hsa_agent_iterate_regions(cpu,region,NULL));REQUIRE(mem.handle);
    int fd=open(PROBE_NAME ".hsaco",O_RDONLY); REQUIRE(fd>=0);
    hsa_code_object_reader_t rdr; hsa_executable_t exe; hsa_executable_symbol_t sym;
    CHECK(hsa_code_object_reader_create_from_file(fd,&rdr));
    CHECK(hsa_executable_create_alt(HSA_PROFILE_FULL,HSA_DEFAULT_FLOAT_ROUNDING_MODE_DEFAULT,NULL,&exe));
    loader_mark("load-enter");
    CHECK(hsa_executable_load_agent_code_object(exe,gpu,rdr,NULL,NULL));
    loader_mark("load-ok");
    loader_mark("freeze-enter");
    CHECK(hsa_executable_freeze(exe,NULL));
    loader_mark("freeze-ok");
    CHECK(hsa_executable_get_symbol_by_name(exe,PROBE_NAME ".kd",&gpu,&sym));
    uint64_t kernel=0; uint32_t size=0,priv=0,group=0;
    CHECK(hsa_executable_symbol_get_info(sym,HSA_EXECUTABLE_SYMBOL_INFO_KERNEL_OBJECT,&kernel));
    CHECK(hsa_executable_symbol_get_info(sym,HSA_EXECUTABLE_SYMBOL_INFO_KERNEL_KERNARG_SEGMENT_SIZE,&size));
    CHECK(hsa_executable_symbol_get_info(sym,HSA_EXECUTABLE_SYMBOL_INFO_KERNEL_PRIVATE_SEGMENT_SIZE,&priv));
    CHECK(hsa_executable_symbol_get_info(sym,HSA_EXECUTABLE_SYMBOL_INFO_KERNEL_GROUP_SEGMENT_SIZE,&group));
    REQUIRE(kernel && size<=4096 && size>=8 && priv==0 && group==0);
    loader_mark("symbol-ok");
    stage("allocate",0);
    uint32_t *out=NULL;void *args=NULL;
    CHECK(hsa_memory_allocate(mem,BUFFER_WORDS*sizeof(uint32_t),(void**)&out));
    CHECK(hsa_memory_allocate(mem,4096,&args));
    CHECK(hsa_amd_agents_allow_access(1,&gpu,NULL,out));
    CHECK(hsa_amd_agents_allow_access(1,&gpu,NULL,args));
    memset(args,0,4096);memcpy(args,&out,sizeof(out));
#ifdef R7_MATRIX
    matrix_prepare(out+INPUT_BASE);
#endif
    hsa_queue_t *q=NULL;hsa_signal_t signal;
    stage("create-queue",0);
    CHECK(hsa_queue_create(gpu,128,HSA_QUEUE_TYPE_MULTI,qerror,NULL,0,0,&q));
    stage("queue-ready",0);
    uint64_t hz; CHECK(hsa_system_get_info(HSA_SYSTEM_INFO_TIMESTAMP_FREQUENCY,&hz));
    REQUIRE(hz>0 && hz<=UINT64_MAX/2);
    CHECK(hsa_signal_create(1,0,NULL,&signal));
    uint32_t affinity[2]={0};
    CHECK(hsa_amd_queue_cu_get_mask(q,64,affinity));
    printf("default_mask=%08x%08x\n",affinity[1],affinity[0]);
    REQUIRE(affinity[0]==UINT32_MAX && affinity[1]==(UINT32_MAX>>(64-ncu)));
    for(int trial=1;trial<=3;trial++){
        stage("prepare",trial);
        memset(out,0xff,N*WORDS*sizeof(uint32_t));
        hsa_signal_store_screlease(signal,1);
        hsa_kernel_dispatch_packet_t pkt={0};
        pkt.setup=1u<<HSA_KERNEL_DISPATCH_PACKET_SETUP_DIMENSIONS;
        pkt.workgroup_size_x=64;pkt.workgroup_size_y=pkt.workgroup_size_z=1;
        pkt.grid_size_x=N;pkt.grid_size_y=pkt.grid_size_z=1;
        pkt.kernel_object=kernel;pkt.kernarg_address=args;pkt.completion_signal=signal;
        uint64_t idx=hsa_queue_add_write_index_relaxed(q,1);
        hsa_kernel_dispatch_packet_t *slot=(hsa_kernel_dispatch_packet_t *)q->base_address+(idx&(q->size-1));
        memcpy((char*)slot+4,(char*)&pkt+4,sizeof(pkt)-4);
        uint32_t header=HSA_PACKET_TYPE_KERNEL_DISPATCH<<HSA_PACKET_HEADER_TYPE | HSA_FENCE_SCOPE_SYSTEM<<HSA_PACKET_HEADER_SCACQUIRE_FENCE_SCOPE | HSA_FENCE_SCOPE_SYSTEM<<HSA_PACKET_HEADER_SCRELEASE_FENCE_SCOPE;
        __atomic_store_n((uint32_t*)slot,header|((uint32_t)pkt.setup<<16),__ATOMIC_RELEASE);
        stage("submit",trial);
        hsa_signal_store_screlease(q->doorbell_signal,idx);
        stage("wait",trial);
        const double deadline=stamp()+2.0;
        hsa_signal_value_t done;
        do {
            double left=deadline-stamp();
            REQUIRE(left>0);
            done=hsa_signal_wait_scacquire(signal,HSA_SIGNAL_CONDITION_LT,1,(uint64_t)(left*hz),HSA_WAIT_STATE_BLOCKED);
        } while(done>0 && stamp()<deadline);
        printf("mono=%.6f trial=%d completion=%" PRId64 "\n",stamp(),trial,(int64_t)done);
        REQUIRE(done==0);
        stage("verify",trial);
        uint32_t mask[4]={0},errors=0,bad=0,n=0;
        uint32_t hits[4][16]={{0}};
        uint32_t waves[4][4][16]={0};
        uint32_t group_slice=0;
        for(uint32_t i=0;i<N;i++){
            uint32_t id=out[i*WORDS];
            /* One 64-item workgroup is a wave on gfx906. Do not count lanes as waves. */
            uint32_t simd=id&3u;
            if(!(i&63u)) group_slice=id;
            if(id!=group_slice) bad++;
            id>>=4; /* omit SIMD and pipe from the existing SE/SH/CU decoding */
            if(!(i&63u) && id<128 && !(id&16)) waves[id>>5][simd][id&15]++;
            out[i*WORDS]=id; /* keep the CU-format ID for CPU numerical checks */
            if(id>=128 || (id&16))bad++;
            else { mask[id>>5]|=1u<<(id&15); hits[id>>5][id&15]++; }
            if(answer(i)!=out[WORDS*i+1])errors++;
        }
        for(int j=0;j<4;j++)n+=__builtin_popcount(mask[j]);
        printf("round=%d se_masks=%04x,%04x,%04x,%04x unique=%u invalid_ids=%u integer_errors=%u/%u\n",trial,mask[0],mask[1],mask[2],mask[3],n,bad,errors,N);
        for(unsigned se=0;se<4;se++){
            printf("SE%u items:",se);
            for(unsigned cu=0;cu<16;cu++)printf(" %u",hits[se][cu]);
            putchar(10);
        }
        REQUIRE(!errors && !bad);
        for(int j=0;j<4;j++) REQUIRE(mask[j]==expected[j]);
        for(unsigned se=0;se<4;se++)for(unsigned simd=0;simd<4;simd++){
            printf("simd trial=%d se=%u unit=%u waves:",trial,se,simd);
            for(unsigned cu=0;cu<16;cu++) printf(" %u",waves[se][simd][cu]);
            putchar(10);
            for(unsigned cu=0;cu<16;cu++) REQUIRE((waves[se][simd][cu]>0)==((expected[se]>>cu)&1));
        }
#if defined(R7_FMA)
        check_fp(out,trial,23);
        check_fp(out,trial,10);
#elif defined(R7_MATRIX)
        REQUIRE(matrix_check(out,trial));
#endif
    }
    stage("destroy-queue",0);
    CHECK(hsa_queue_destroy(q));
    stage("free-resources",0);
    CHECK(hsa_signal_destroy(signal));
    CHECK(hsa_memory_free(args));CHECK(hsa_memory_free(out));
    return finish_code(fd,rdr,exe);
}
