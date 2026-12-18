#include <platform/psci_runtime.h>
#include <lk/fdt.h>
#include <stdio.h>
#include <stdlib.h>
static unsigned p,f;
static void V(const char*n,int ok){if(ok){++p;printf("PASS  %s\n",n);}else{++f;printf("FAIL  %s\n",n);}}
static lk_u64 call(void*c,lk_u32 fn,lk_u64 a,lk_u64 b,lk_u64 d){(void)c;(void)a;(void)b;(void)d;if(fn==PSCI_VERSION)return 0x00010000;if(fn==PSCI_FEATURES)return 0;return ~(lk_u64)0;}
int main(int argc,char**argv){const char*path=argc>1?argv[1]:"build/tests/fixtures/chopin-live.fdt";FILE*fp=fopen(path,"rb");if(!fp){perror(path);return 2;}fseek(fp,0,SEEK_END);long n=ftell(fp);rewind(fp);unsigned char*b=malloc(n);fread(b,1,n,fp);fclose(fp);struct lk_fdt t;struct lk_psci_info info;if(lk_fdt_open(b,n,&t))return 2;int rc=lk_psci_runtime_parse(&t,&info);V("PSCI parse 8 CPUs SMC",rc==0&&info.cpus==8&&info.conduit==1);struct lk_psci_query q;rc=lk_psci_query_version(&info,call,0,&q);V("PSCI version/features",rc==0&&q.version==0x10000);lk_u64 args[3];rc=lk_psci_prepare_cpu_on(&info,5,0x40000000,0x1234,args);V("CPU_ON args prepared, not executed",rc==0&&args[0]==info.mpidr[5]&&args[1]==0x40000000);V("bad CPU index rejected",lk_psci_prepare_cpu_on(&info,8,1,2,args)!=0);free(b);printf("SUMMARY pass=%u fail=%u\n",p,f);return f?1:0;}
