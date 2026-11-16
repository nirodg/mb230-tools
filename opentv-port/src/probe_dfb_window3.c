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
typedef DFBResult (*LayerSetCoopFn)(void*, int);
typedef DFBResult (*GetWindowFn)(void*, unsigned int, void**);

static DFBErrorStringFn pErr;
static const char *E(DFBResult r){ return pErr?pErr(r):"?"; }

int main(void){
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

    for(unsigned int lid=0; lid<=2; lid++){
        void *layer=NULL; r=getLayer(dfb,lid,&layer);
        printf("=== Layer %u r=%d %s layer=%p ===\n", lid, r, E(r), layer);
        if(r||!layer) continue;
        unsigned long *lv=(unsigned long*)layer;
        LayerSetCoopFn setCoop=(LayerSetCoopFn)lv[11];
        CreateWindowFn createWindow=(CreateWindowFn)lv[33];
        GetWindowFn getWindow=(GetWindowFn)lv[34];
        for(unsigned int id=0; id<=3; id++){
            void *w=NULL; r=getWindow(layer,id,&w);
            printf("  GetWindow(%u)=%d %s w=%p\n",id,r,E(r),w);
        }
        /* try admin coop - may fail or be risky; just test */
        if(setCoop){ r=setCoop(layer,3); printf("  coop(admin=3)=%d %s\n",r,E(r)); }
        uint32_t d[64]; memset(d,0,sizeof(d));
        d[0]=0x0f; d[2]=80; d[3]=80; d[4]=400; d[5]=250;
        void *win=NULL; r=createWindow(layer,d,&win);
        printf("  CreateWindow(flags=0xf)=%d %s win=%p\n",r,E(r),win);
    }
    printf("done\n");
    return 0;
}
