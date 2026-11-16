#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <stdint.h>

typedef int DFBResult;
typedef DFBResult (*DFBInitFn)(int *argc, char **argv[]);
typedef DFBResult (*DFBCreateFn)(void **interface);
typedef const char* (*DFBErrorStringFn)(DFBResult result);
typedef DFBResult (*GetLayerFn)(void*, unsigned int, void**);
typedef DFBResult (*CreateWindowFn)(void*, void*, void**);
typedef DFBResult (*GenericFn)();

static DFBErrorStringFn pErr;
static const char *E(DFBResult r){ return pErr?pErr(r):"?"; }

static void dump(const char *name, void *obj, int n){
    unsigned long *p=(unsigned long*)obj;
    printf("%s=%p\n", name, obj);
    for(int i=0;i<n;i++) printf("  %s[%02d]=0x%08lx\n", name, i, p[i]);
    fflush(stdout);
}

int main(int argc,char**argv){
    int hold=(argc>1)?atoi(argv[1]):10;
    unsigned int lid=(argc>2)?(unsigned int)atoi(argv[2]):0;
    setenv("DFBARGS","system=fbdev,wm=sawman,no-cursor,no-sighandler,module-dir=/vendor/lib/dfb/directfb-1.7-1",0);
    void *lib=dlopen("/vendor/lib/dfb/libdirectfb-1.7.so.1",RTLD_NOW|RTLD_GLOBAL);
    if(!lib){ printf("dlopen %s\n", dlerror()); return 2; }
    DFBInitFn pInit=dlsym(lib,"DirectFBInit");
    DFBCreateFn pCreate=dlsym(lib,"DirectFBCreate");
    pErr=dlsym(lib,"DirectFBErrorString");
    int ac=1; char *avv[]={"probe",NULL}; char **av=avv;
    DFBResult r=pInit(&ac,&av);
    void *dfb=NULL; r=pCreate(&dfb);
    if(r||!dfb) return 1;
    GetLayerFn getLayer=(GetLayerFn)(((unsigned long*)dfb)[14]);
    void *layer=NULL; r=getLayer(dfb,lid,&layer);
    printf("GetDisplayLayer(%u)=%d %s layer=%p\n",lid,r,E(r),layer);
    if(r||!layer) return 1;
    unsigned long *lv=(unsigned long*)layer;
    CreateWindowFn createWindow=(CreateWindowFn)lv[33];

    uint32_t d[64]; memset(d,0,sizeof(d));
    d[0]=0x0f; d[2]=80; d[3]=80; d[4]=600; d[5]=350;
    void *win=NULL; r=createWindow(layer,d,&win);
    printf("CreateWindow=%d %s win=%p\n",r,E(r),win);
    if(r||!win) return 1;
    dump("win", win, 56);

    unsigned long *wv=(unsigned long*)win;
    /* try common window ops by guessing slots later; for now just dump and sleep */
    printf("holding %ds (window created, undrawn)\n", hold); fflush(stdout); sleep(hold);
    printf("done\n");
    return 0;
}
